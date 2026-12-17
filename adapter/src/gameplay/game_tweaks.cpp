#include "game_tweaks.hpp"
#include "core/game_preloader_bindings.hpp"
#include "core/native_bindings.hpp"
#include "hooks/thread_pause.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <span>

namespace vector_platform::game {
namespace {

constexpr uint32_t background = VMOD_TWEAK_BACKGROUND_PLAY;
constexpr uint32_t tutorials = VMOD_TWEAK_HIDE_TUTORIALS;
constexpr uint32_t skip_intro = VMOD_TWEAK_SKIP_INTRO;
constexpr Address intro_state = 0x101100;
using StartupCallback = void (__thiscall*)(Address, float);
constexpr NativeFunction<StartupCallback> startup_prepare_resources{0xA83C0};
constexpr NativeFunction<StartupCallback> startup_begin_loading{0xA9A40};
constexpr NativeFunction<StartupCallback> startup_finish_logo{0xA8FD0};
constexpr NativeFunction<StartupCallback> startup_finish_fade{0xA8F70};
constexpr Address help_enter = 0x12A50;
constexpr Address no_help = 0x12E10;
constexpr Address active_help = 0x2E1108;
constexpr Address current_scene = 0x2E3164;
constexpr Address scene_update = 0xB1550;
constexpr Address dismiss_help = 0xB2960;
constexpr Address clock_get = 0x4AFE0;
constexpr Address clock_scale = 0x4BEA0;

ImagePatch pointer(Address slot, Address original, Address replacement) noexcept {
    using Bytes = std::array<uint8_t, sizeof(Address)>;
    return {slot, std::bit_cast<Bytes>(original), std::bit_cast<Bytes>(replacement), false};
}

bool valid_profile_id(std::string_view id) noexcept {
    return !id.empty() && id.size() <= 10
        && std::ranges::all_of(id, [](char digit) { return digit >= '0' && digit <= '9'; });
}

}

std::atomic<Tweaks*> Tweaks::owner_ = nullptr;

Tweaks::Tweaks(Address image, std::string_view installation) noexcept
    : image_(image), gameplay_buttons_(image), startup_loading_(image), sites_{{
        {background, ImagePatch::branch(image + 0x10DD7, 0x74, 0x20)},
        {background, ImagePatch::branch(image + 0xB32D7, 0x75, 0x0E)},
        {tutorials, pointer(image + 0x246944, image + help_enter, image + no_help)},
        {tutorials, ImagePatch::call(image + 0xB6461, image + scene_update, reinterpret_cast<Address>(tutorial_update))},
        {skip_intro, ImagePatch::call(image + 0xA9B8A, image + intro_state, reinterpret_cast<Address>(startup_intro_state))}
    }} {
    std::ranges::copy(installation.substr(0, installation_.size() - 1), installation_.begin());
}

std::array<char, 11> Tweaks::active_profile() const noexcept {
    const auto entry = selected_profile_entry(image_);
    if (!entry) {
        return {};
    }
    const auto id = get<NativeString>(entry + sizeof(NativeString));
    std::array<char, 11> value{};
    if (!id.begin || id.end <= id.begin || id.capacity <= id.end || id.end - id.begin >= value.size()
        || !read(id.begin, value.data(), id.end - id.begin)
        || !valid_profile_id({value.data(), id.end - id.begin})) {
        return {};
    }
    return value;
}

vmod_status Tweaks::get_profile(vmod_game_profile& profile) const noexcept {
    const auto id = active_profile();
    if (!id.front()) {
        return VMOD_NOT_FOUND;
    }
    std::ranges::copy(installation_, profile.installation);
    std::ranges::copy(id, profile.file_id);
    return VMOD_OK;
}

void __fastcall Tweaks::tutorial_update(Address scene, Address, float delta) noexcept {
    const auto& owner = *owner_.load(std::memory_order_acquire);
    const auto image = owner.image_;
    if (owner.suppress_tutorials_.load(std::memory_order_acquire) && scene
        && get(image + active_help) && get(image + current_scene) == scene) {
        reinterpret_cast<void (__thiscall*)(Address)>(image + dismiss_help)(scene);
        const auto clock = reinterpret_cast<Address (__cdecl*)()>(image + clock_get)();
        if (clock) {
            reinterpret_cast<void (__thiscall*)(Address, bool)>(image + clock_scale)(clock, false);
        }
        *reinterpret_cast<Address*>(image + active_help) = 0;
    }
    reinterpret_cast<void (__thiscall*)(Address, float)>(image + scene_update)(scene, delta);
}

void Tweaks::publish(uint32_t flags) noexcept {
    suppress_tutorials_.store((flags & tutorials) != 0, std::memory_order_release);
}

int __fastcall Tweaks::startup_intro_state(Address, Address) noexcept {
    return 2;
}

void Tweaks::skip_startup_logo() const {
    namespace binding = preloader_binding;
    const auto director = get(image_ + binding::director_instance);
    const auto root = get(director + binding::running_scene);
    if (get(root) != image_ + binding::root_table || read_value(director + binding::pending_scene) != Address{0}) {
        return;
    }
    const auto children = get(get(root + binding::node_children) + binding::child_array);
    const auto list = get<std::array<Address, 3>>(children);
    if (!list[2] || list[0] > 64 || list[0] > list[1]) {
        return;
    }
    for (Address index = 0; index < list[0]; ++index) {
        const auto preloader = get(list[2] + index * sizeof(Address));
        if (get(preloader) != image_ + binding::preloader_table || get(preloader + binding::parent) != root
            || get<uint8_t>(preloader + binding::visible) != 1
            || read_value<uint32_t>(preloader + binding::loaded_resources) != 0
            || read_value<uint8_t>(preloader + binding::finished) != 0) {
            continue;
        }
        const auto count = read_value<uint32_t>(preloader + binding::resource_count);
        const auto logo = get(preloader + binding::logo);
        const auto backdrop = get(preloader + binding::backdrop);
        const auto overlay = get(preloader + binding::overlay);
        if (!count || !logo || !backdrop || !overlay || get(logo + binding::parent) != preloader
            || get(backdrop + binding::parent) != preloader || get(overlay + binding::parent) != preloader) {
            return;
        }
        using Opacity = void (__thiscall*)(Address, uint8_t);
        const auto opacity_protocol = overlay + 0x108;
        const auto set_opacity = reinterpret_cast<Opacity>(get(get(opacity_protocol) + 0xC));
        if (!set_opacity) {
            return;
        }
        if (*count == 0) {
            startup_prepare_resources.at(image_)(preloader, 0.0f);
        }
        startup_begin_loading.at(image_)(preloader, 0.0f);
        set_opacity(opacity_protocol, 250);
        startup_finish_logo.at(image_)(preloader, 0.0f);
        set_opacity(opacity_protocol, 0);
        startup_finish_fade.at(image_)(preloader, 0.0f);
        return;
    }
}

vmod_status Tweaks::request(uint32_t flags, std::string_view reserved_profile) noexcept {
    if ((flags & ~(background | tutorials | skip_intro | VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS | VMOD_TWEAK_FAST_LOADING)) || !reserved_profile.empty()) {
        return VMOD_INVALID_ARGUMENT;
    }
    if ((flags & VMOD_TWEAK_FAST_LOADING) && !startup_loading_.supported()) return VMOD_NOT_SUPPORTED;
    auto* expected = static_cast<Tweaks*>(nullptr);
    if (!owner_.compare_exchange_strong(expected, this) && expected != this) {
        return VMOD_DUPLICATE;
    }
    try {
        const auto status = patch(flags);
        if (status == VMOD_OK) gameplay_buttons_.set_hidden((flags & VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS) != 0);
        if (status == VMOD_OK) startup_loading_.set_enabled((flags & VMOD_TWEAK_FAST_LOADING) != 0);
        if (status == VMOD_OK && (flags & skip_intro)) {
            skip_startup_logo();
        }
        return status;
    } catch (...) {
        return VMOD_START_FAILED;
    }
}

vmod_status Tweaks::patch(uint32_t flags) {
    std::array<Address, patch_site_count> addresses{};
    std::array<Site*, patch_site_count> changes{};
    size_t count = 0;
    for (auto& site : sites_) {
        if (site.owned != ((flags & site.feature) != 0)) {
            addresses[count] = site.patch.address();
            changes[count++] = &site;
        }
    }
    if (!count) {
        publish(flags);
        return VMOD_OK;
    }
    const ThreadPause pause(std::span(addresses).first(count));
    constexpr std::array<uint8_t, 3> return_from_help{0xC2, 4, 0};
    if ((flags & tutorials) && get<std::array<uint8_t, 3>>(image_ + no_help) != return_from_help) {
        return VMOD_DUPLICATE;
    }
    for (const auto* site : std::span(changes).first(count)) {
        if (!site->patch.matches(site->owned)) {
            return VMOD_DUPLICATE;
        }
    }
    for (size_t index = 0; index < count; ++index) {
        auto& site = *changes[index];
        if (site.patch.replace(!site.owned)) {
            site.owned = !site.owned;
            continue;
        }

        if (site.patch.matches(!site.owned) && !site.patch.replace(site.owned)) {
            site.owned = site.patch.matches(true);
        }
        while (index) {
            auto& previous = *changes[--index];
            static_cast<void>(previous.patch.replace(!previous.owned));
            previous.owned = previous.patch.matches(true);
        }
        return VMOD_START_FAILED;
    }
    publish(flags);
    return VMOD_OK;
}

bool Tweaks::stop() noexcept {
    startup_loading_.set_enabled(false);
    gameplay_buttons_.set_hidden(false);
    publish(0);
    std::array<Address, patch_site_count> addresses{};
    size_t count = 0;
    for (const auto& site : sites_) {
        if (site.owned) {
            addresses[count++] = site.patch.address();
        }
    }
    if (!count) {
        return true;
    }
    try {
        const ThreadPause pause(std::span(addresses).first(count));
        for (auto site = sites_.rbegin(); site != sites_.rend(); ++site) {
            if (!site->owned) {
                continue;
            }
            if (!site->patch.matches(true)) {
                site->owned = false;
                continue;
            }
            site->owned = !site->patch.replace(false);
        }
    } catch (...) {
        return false;
    }
    return std::ranges::none_of(sites_, &Site::owned);
}

}