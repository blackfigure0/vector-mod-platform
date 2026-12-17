#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_startup_loading.hpp"
#include "core/game_preloader_bindings.hpp"

#include <array>
#include <chrono>

namespace vector_platform::game {
namespace {

namespace binding = preloader_binding;
constexpr Address load_resource = 0xA9850;
constexpr Address retain = 0x38310;
constexpr Address release = 0x38300;
constexpr Address sprite_table = 0x24A324;
constexpr Address color_protocol_table = 0x2491CC;
constexpr Address set_color_opacity = 0x33460;
constexpr Address color_opacity_field = 0x68;
constexpr uint8_t fade_completion_opacity = 250;
constexpr uint32_t maximum_resources = 4096;
constexpr unsigned maximum_extra_steps = 64;
constexpr auto frame_budget = std::chrono::milliseconds(8);
constexpr std::array<uint8_t, 10> loader_entry{0x56, 0x8B, 0xF1, 0x57, 0x8B, 0xBE, 0x34, 0x01, 0, 0};

struct NativeString {
    Address begin;
    Address end;
    Address capacity;
};
static_assert(sizeof(NativeString) == 12);

class PreloaderReference final {
public:
    PreloaderReference(Address image, Address preloader) noexcept : image_(image), preloader_(preloader) {
        reinterpret_cast<void (__thiscall*)(Address)>(image_ + retain)(preloader_);
    }
    ~PreloaderReference() {
        reinterpret_cast<void (__thiscall*)(Address)>(image_ + release)(preloader_);
    }
    PreloaderReference(const PreloaderReference&) = delete;
    PreloaderReference& operator=(const PreloaderReference&) = delete;

private:
    Address image_;
    Address preloader_;
};

bool readable_resource_name(Address entry) noexcept {
    NativeString name{};
    std::array<char, 1024> text{};
    if (!read(entry, &name, sizeof(name)) || !name.begin || name.end <= name.begin
        || name.capacity <= name.end || name.end - name.begin >= text.size()) return false;
    const auto length = name.end - name.begin;
    return read(name.begin, text.data(), length + 1) && text[length] == '\0';
}

}

bool StartupLoading::supported() const noexcept {
    std::array<uint8_t, loader_entry.size()> bytes{};
    return read(image_ + load_resource, bytes.data(), bytes.size()) && bytes == loader_entry;
}

Address StartupLoading::active_preloader(const Root& view) const noexcept {
    if (!view.director || !view.root || view.pending || get(view.root) != image_ + binding::root_table
        || get(view.director + binding::running_scene) != view.root || read_value(view.director + binding::pending_scene) != Address{0}) return 0;
    const auto children = get(get(view.root + binding::node_children) + binding::child_array);
    std::array<Address, 3> list{};
    if (!read(children, list.data(), sizeof(list)) || !list[2] || list[0] > 64 || list[0] > list[1]) return 0;
    for (Address index = 0; index < list[0]; ++index) {
        const auto node = get(list[2] + index * sizeof(Address));
        if (node && get(node) == image_ + binding::preloader_table && get(node + binding::parent) == view.root
            && get<uint8_t>(node + binding::visible) == 1) return node;
    }
    return 0;
}

bool StartupLoading::resource_pending(Address preloader, uint32_t& loaded) const noexcept {
    uint32_t count{};
    uint8_t finished{};
    uint32_t progress_total{};
    uint32_t progress_loaded{};
    std::array<Address, 3> resources{};
    if (!read(preloader + binding::resource_count, &count, sizeof(count))
        || !read(preloader + binding::loaded_resources, &loaded, sizeof(loaded))
        || !read(preloader + binding::progress_total, &progress_total, sizeof(progress_total))
        || !read(preloader + binding::progress_loaded, &progress_loaded, sizeof(progress_loaded))
        || !read(preloader + binding::finished, &finished, sizeof(finished))
        || !read(preloader + binding::resources, resources.data(), sizeof(resources))) return false;
    return !finished && loaded > 0 && loaded < count && count <= maximum_resources
        && resources[0] && resources[1] >= resources[0] && resources[2] >= resources[1]
        && resources[1] - resources[0] == count * sizeof(NativeString)
        && progress_total > 0 && progress_total <= count && progress_loaded < progress_total
        && get(get(preloader + 0x114)) == image_ + sprite_table
        && get(get(preloader + 0x114) + 0xAC) == preloader
        && readable_resource_name(resources[0] + loaded * sizeof(NativeString));
}

void StartupLoading::finish_loading_fade(Address preloader) const noexcept {
    uint32_t count{};
    uint32_t loaded{};
    uint8_t finished{};
    if (!read(preloader + binding::resource_count, &count, sizeof(count))
        || !read(preloader + binding::loaded_resources, &loaded, sizeof(loaded))
        || !read(preloader + binding::finished, &finished, sizeof(finished))
        || !count || count > maximum_resources || loaded != count || finished != 1) return;
    const auto overlay = get(preloader + binding::overlay);
    if (!overlay || get(overlay) != image_ + 0x248FE4 || get(overlay + binding::parent) != preloader
        || get<uint8_t>(overlay + binding::visible) != 1) return;
    const auto protocol = overlay + 0x108;
    if (get(protocol) != image_ + color_protocol_table
        || get(image_ + color_protocol_table + 0xC) != image_ + set_color_opacity) return;
    const auto opacity = read_value<uint8_t>(protocol + color_opacity_field);
    if (!opacity || *opacity >= fade_completion_opacity) return;
    using Opacity = void (__thiscall*)(Address, uint8_t);
    reinterpret_cast<Opacity>(image_ + set_color_opacity)(protocol, fade_completion_opacity);
}

void StartupLoading::suspend() noexcept {
    if (!suspended_) {
        suspended_ = true;
        OutputDebugStringA("Vector fast loading suspended after a native loader conflict or unexpected progress; restart to retry.\n");
    }
}

void StartupLoading::advance_resources(Address preloader, const Root& view) noexcept {
    const auto deadline = std::chrono::steady_clock::now() + frame_budget;
    for (unsigned step = 0; step < maximum_extra_steps; ++step) {
        uint32_t loaded{};
        if (!enabled_ || active_preloader(view) != preloader || !resource_pending(preloader, loaded)) break;
        if (!supported()) {
            suspend();
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) break;
        using Callback = void (__thiscall*)(Address, float);
        reinterpret_cast<Callback>(image_ + load_resource)(preloader, 0.0f);
        uint32_t next{};
        if (active_preloader(view) != preloader) break;
        if (!read(preloader + binding::loaded_resources, &next, sizeof(next)) || next != loaded + 1) {
            suspend();
            break;
        }
        if (std::chrono::steady_clock::now() >= deadline) break;
    }
}

void StartupLoading::before_draw(const Root& view) noexcept {
    if (!enabled_ || advancing_ || suspended_) return;
    const auto preloader = active_preloader(view);
    if (!preloader) return;
    if (!supported()) {
        suspend();
        return;
    }
    advancing_ = true;
    {
        const PreloaderReference reference(image_, preloader);
        uint32_t loaded{};
        if (resource_pending(preloader, loaded)) advance_resources(preloader, view);
        else finish_loading_fade(preloader);
    }
    advancing_ = false;
}

}