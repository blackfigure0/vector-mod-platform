#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "gameplay/game_tweaks.hpp"
#include "gameplay/game_trick_access.hpp"
#include <vmod/runtime.hpp>
#include <vmod/sdk.hpp>

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include "ui/game_startup_loading.hpp"
#include <vector>
#include <string_view>
#include "ui/gameplay_buttons.hpp"
#include <map>

#define CHECK(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using vector_platform::game::Address;
using vector_platform::game::Tweaks;

struct NativeString {
    Address start;
    Address end;
    Address capacity;

    explicit NativeString(std::string_view value)
        : start(reinterpret_cast<Address>(value.data())), end(start + value.size()), capacity(end + 1) {}
};

constexpr std::array<Address, 6> purchase_sites{0x126BB, 0x136B4, 0x13F93, 0xB398C, 0xC4D5E, 0xDFDA7};
constexpr Address scene = 0x1234;
constexpr Address shop = 0x5678;
unsigned purchases = 0;
unsigned dismissals = 0;
unsigned simulation_frames = 0;
bool game_purchased = false;
bool clock_scaled = false;
Address startup_preloader = 0;
unsigned resource_preparations = 0;
unsigned logo_skips = 0;
unsigned logo_phase = 0;
uint8_t startup_opacity = 0;

void __fastcall prepare_startup_resources(Address object, Address, float delta) {
    CHECK(object == startup_preloader && delta == 0.0f && logo_phase == 0);
    *reinterpret_cast<unsigned*>(object + 0x130) = 187;
    ++resource_preparations;
}

void __fastcall begin_startup_loading(Address object, Address, float delta) {
    CHECK(object == startup_preloader && delta == 0.0f && logo_phase == 0);
    CHECK(*reinterpret_cast<unsigned*>(object + 0x130) == 187);
    logo_phase = 1;
}

void __fastcall set_startup_opacity(Address object, Address, uint8_t value) {
    CHECK(object == *reinterpret_cast<Address*>(startup_preloader + 0x150) + 0x108);
    CHECK((logo_phase == 1 && value == 250) || (logo_phase == 2 && value == 0));
    startup_opacity = value;
}

void __fastcall finish_startup_logo(Address object, Address, float delta) {
    CHECK(object == startup_preloader && delta == 0.0f && logo_phase == 1 && startup_opacity == 250);
    for (const auto offset : {0x120, 0x124}) {
        const auto node = *reinterpret_cast<Address*>(object + offset);
        *reinterpret_cast<Address*>(node + 0xAC) = 0;
    }
    logo_phase = 2;
}

void __fastcall finish_startup_fade(Address object, Address, float delta) {
    CHECK(object == startup_preloader && delta == 0.0f && logo_phase == 2 && startup_opacity == 0);
    logo_phase = 0;
    ++logo_skips;
}

bool __fastcall locked(Address, Address) { return true; }

bool __fastcall purchase(Address object, Address, NativeString item, NativeString group) {
    CHECK(object == shop && item.end - item.start == 7 && group.end > group.start);
    CHECK(std::string_view(reinterpret_cast<const char*>(item.start), 7) == "TRICK_A"
          || std::string_view(reinterpret_cast<const char*>(item.start), 7) == "CLOTH_A");
    ++purchases;
    return game_purchased;
}

void __fastcall dismiss(Address object, Address) {
    CHECK(object == scene);
    ++dismissals;
}

Address __cdecl get_clock() { return 0x8888; }

void __fastcall clock_scale(Address object, Address, bool fast) {
    CHECK(object == 0x8888 && !fast);
    clock_scaled = true;
}

void __fastcall simulate(Address object, Address, float delta) {
    CHECK(object == scene && delta == 0.125f);
    ++simulation_frames;
}

class Image final {
public:
    Image() : base(reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT,
                                                           PAGE_EXECUTE_READWRITE))) {
        CHECK(base);
        put<uint16_t>(0x10DD7, 0x2074);
        put<uint16_t>(0xB32D7, 0x0E75);
        put(0x246944, base + 0x12A50);
        put(0x12E10, std::array<uint8_t, 3>{0xc2, 4, 0});
        put(0x24CB94, base + 0x64680);
        put(0x24CB9C, base + 0x645E0);
        put(0x24CBA4, base + 0x64590);
        call(0xB6461, 0xB1550, 0xE8);
        call(0xA9B8A, 0x101100, 0xE8);
        put(0x101100, std::array<uint8_t, 4>{0x8B, 0x41, 0x48, 0xC3});
        for (const auto site : purchase_sites) {
            call(site, 0x1020C0, 0xE8);
        }
        jump(0x64680, locked);
        jump(0x645E0, locked);
        jump(0x64590, locked);
        jump(0x1020C0, purchase);
        jump(0xB1550, simulate);
        jump(0xB2960, dismiss);
        jump(0x4AFE0, get_clock);
        jump(0x4BEA0, clock_scale);
        jump(0xA83C0, prepare_startup_resources);
        jump(0xA9A40, begin_startup_loading);
        jump(0xA8FD0, finish_startup_logo);
        jump(0xA8F70, finish_startup_fade);
        jump(0x2F2200, set_startup_opacity);
        put(0x2E3944, base + 0x2F0000);
        const auto records = base + 0x2F0020;
        put(0x2F0000, std::array<Address, 4>{records, records + 48, records + 48, 0});
        put(0x2F002C, NativeString("01"));
        put(0x2F0044, NativeString("1"));
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base), 0x300000);
    }

    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    template<typename T>
    void put(Address offset, const T& value) {
        std::memcpy(reinterpret_cast<void*>(base + offset), &value, sizeof(value));
    }

    template<typename T>
    T get(Address offset) const {
        T value{};
        std::memcpy(&value, reinterpret_cast<void*>(base + offset), sizeof(value));
        return value;
    }

    Address target(Address site) const {
        return base + site + 5 + get<Address>(site + 1);
    }

    void call(Address site, Address target, uint8_t opcode) {
        put(site, opcode);
        put(site + 1, target - (site + 5));
    }

    bool map_locked(Address slot) const {
        return reinterpret_cast<bool (__thiscall*)(Address)>(get<Address>(slot))(0);
    }

    bool item_locked(std::string_view name) const {
        struct Item {
            Address header[2]{};
            NativeString name;
        } item{{}, NativeString(name)};
        return reinterpret_cast<bool (__thiscall*)(Address)>(get<Address>(0x24CBA4))(
            reinterpret_cast<Address>(&item));
    }

    bool is_purchased(Address site, std::string_view group, std::string_view item = "TRICK_A") const {
        return reinterpret_cast<bool (__thiscall*)(Address, NativeString, NativeString)>(target(site))(
            shop, NativeString(item), NativeString(group));
    }

    void tutorial_frame() const {
        reinterpret_cast<void (__thiscall*)(Address, float)>(target(0xB6461))(scene, 0.125f);
    }

    void show_startup_logo(unsigned resources = 0, Address preloader = 0x2F1800) {
        startup_preloader = base + preloader;
        put(0x2E1668, base + 0x2F1200);
        put(0x2F1270, base + 0x2F1000);
        put<Address>(0x2F1274, 0);
        put(0x2F1000, base + 0x24A124);
        put(0x2F10A8, base + 0x2F1400);
        put(0x2F1414, base + 0x2F1500);
        put(0x2F1500, std::array<Address, 3>{1, 1, base + 0x2F1600});
        put(0x2F1600, startup_preloader);
        put(preloader, base + 0x257674);
        put(preloader + 0xAC, base + 0x2F1000);
        put<uint8_t>(preloader + 0xD3, 1);
        put(preloader + 0x130, resources);
        put<unsigned>(preloader + 0x134, 0);
        put<uint8_t>(preloader + 0x154, 0);
        put(preloader + 0x120, base + 0x2F1A00);
        put(preloader + 0x124, base + 0x2F1C00);
        put(preloader + 0x150, base + 0x2F1E00);
        put(0x2F1AAC, startup_preloader);
        put(0x2F1CAC, startup_preloader);
        put(0x2F1EAC, startup_preloader);
        put(0x2F1F08, base + 0x2F2100);
        put(0x2F210C, base + 0x2F2200);
    }

    const Address base;

private:
    template<class Function>
    void jump(Address site, Function function) {
        call(site, reinterpret_cast<Address>(function) - base, 0xE9);
    }
};

void background_and_tutorials(Image& image, Tweaks& tweaks) {
    constexpr auto both = VMOD_TWEAK_BACKGROUND_PLAY | VMOD_TWEAK_HIDE_TUTORIALS;
    image.put<uint16_t>(0xB32D7, 0x0E76);
    CHECK(tweaks.request(both, {}) == VMOD_DUPLICATE);
    CHECK(image.get<uint16_t>(0x10DD7) == 0x2074);
    CHECK(image.get<Address>(0x246944) == image.base + 0x12A50);
    image.put<uint16_t>(0xB32D7, 0x0E75);
    CHECK(tweaks.request(both, {}) == VMOD_OK);
    CHECK(image.get<uint16_t>(0x10DD7) == 0x20EB && image.get<uint16_t>(0xB32D7) == 0x0EEB);
    CHECK(image.get<Address>(0x246944) == image.base + 0x12E10);

    image.put<Address>(0x2E1108, 1);
    image.put<Address>(0x2E3164, scene + 1);
    image.tutorial_frame();
    CHECK(!dismissals && !clock_scaled && simulation_frames == 1);
    image.put<Address>(0x2E3164, scene);
    image.tutorial_frame();
    CHECK(dismissals == 1 && clock_scaled && simulation_frames == 2 && !image.get<Address>(0x2E1108));
    clock_scaled = false;
    image.tutorial_frame();
    CHECK(dismissals == 1 && !clock_scaled && simulation_frames == 3);
    CHECK(tweaks.request(0, {}) == VMOD_OK);
    CHECK(image.get<uint16_t>(0x10DD7) == 0x2074 && image.get<uint16_t>(0xB32D7) == 0x0E75);
    CHECK(image.target(0xB6461) == image.base + 0xB1550);
    CHECK(image.get<Address>(0x246944) == image.base + 0x12A50);
}

void normal_progress_queries_are_preserved(Image& image, Tweaks& tweaks) {
    CHECK(tweaks.request(0, "01") == VMOD_INVALID_ARGUMENT);
    CHECK(tweaks.request(VMOD_TWEAK_BACKGROUND_PLAY, "1") == VMOD_INVALID_ARGUMENT);
    CHECK(image.get<uint16_t>(0x10DD7) == 0x2074);
    for (uint32_t flags = 0; flags < 8; ++flags) {
        CHECK(tweaks.request(flags, {}) == VMOD_OK);
        CHECK(image.map_locked(0x24CB94) && image.map_locked(0x24CB9C));
        CHECK(image.item_locked("TRICK_A") && image.item_locked("CLOTH_A"));
        CHECK(image.get<Address>(0x24CB94) == image.base + 0x64680);
        CHECK(image.get<Address>(0x24CB9C) == image.base + 0x645E0);
        CHECK(image.get<Address>(0x24CBA4) == image.base + 0x64590);
        for (const auto site : purchase_sites) {
            CHECK(image.target(site) == image.base + 0x1020C0);
            game_purchased = false;
            CHECK(!image.is_purchased(site, "TRICK"));
            game_purchased = true;
            CHECK(image.is_purchased(site, "TRICK"));
        }
        CHECK(tweaks.stop());
    }
    CHECK(purchases == 96);
    game_purchased = false;
}

void game_profile_query_remains_available(Image& image, Tweaks& tweaks) {
    vmod_game_profile profile{};
    CHECK(tweaks.get_profile(profile) == VMOD_OK);
    CHECK(std::string_view(profile.file_id) == "01");
    CHECK(std::string_view(profile.installation) == std::string(64, 'a'));
    image.put<Address>(0x2F000C, 1);
    CHECK(tweaks.get_profile(profile) == VMOD_OK && std::string_view(profile.file_id) == "1");
    image.put<Address>(0x2F000C, static_cast<Address>(-1));
    CHECK(tweaks.get_profile(profile) == VMOD_NOT_FOUND);
}

void startup_intro(Image& image, Tweaks& tweaks) {
    CHECK(tweaks.request(VMOD_TWEAK_FAST_LOADING, {}) == VMOD_NOT_SUPPORTED);
    std::array<uint32_t, 19> profile{};
    const auto read_intro = [&] {
        return reinterpret_cast<int (__thiscall*)(Address)>(image.target(0xA9B8A))(
            reinterpret_cast<Address>(profile.data()));
    };
    CHECK(read_intro() == 0);
    image.put<uint8_t>(0xA9B8A, 0xE9);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_DUPLICATE);
    CHECK(image.get<uint8_t>(0xA9B8A) == 0xE9);
    image.put<uint8_t>(0xA9B8A, 0xE8);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(read_intro() == 2 && profile.back() == 0);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(tweaks.request(0, {}) == VMOD_OK);
    CHECK(read_intro() == 0);
    profile.back() = 1;
    CHECK(read_intro() == 1);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(read_intro() == 2 && profile.back() == 1);
    CHECK(tweaks.stop());
    CHECK(read_intro() == 1);
}

void startup_logo(Image& image, Tweaks& tweaks) {
    image.show_startup_logo();
    CHECK(tweaks.request(0, {}) == VMOD_OK);
    CHECK(!resource_preparations && !logo_skips);
    image.put<uint8_t>(0xA9B8A, 0xE9);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_DUPLICATE);
    CHECK(!resource_preparations && !logo_skips);
    image.put<uint8_t>(0xA9B8A, 0xE8);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(resource_preparations == 1 && logo_skips == 1 && startup_opacity == 0);
    CHECK(image.get<Address>(0x2F1AAC) == 0 && image.get<Address>(0x2F1CAC) == 0);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(resource_preparations == 1 && logo_skips == 1);

    image.show_startup_logo(187);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(resource_preparations == 1 && logo_skips == 2);

    image.show_startup_logo();
    image.put(0x2F1274, image.base + 0x2F1000);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    image.put<Address>(0x2F1274, 0);
    image.put<unsigned>(0x2F1934, 1);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    image.put<unsigned>(0x2F1934, 0);
    image.put<uint8_t>(0x2F1954, 1);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    image.put<uint8_t>(0x2F1954, 0);
    image.put<Address>(0x2F1AAC, 0);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    image.put(0x2F1AAC, startup_preloader);
    image.put(0x2F1800, image.base + 0x25571C);
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(resource_preparations == 1 && logo_skips == 2);
    CHECK(tweaks.stop());
    CHECK(image.target(0xA9B8A) == image.base + 0x101100);
    image.put<Address>(0x2E1668, 0);
}

void startup_logo_requires_a_readable_completion_flag(Image& image, Tweaks& tweaks) {
    constexpr Address page = 0x2F5000;
    image.show_startup_logo(0, page - 0x154);
    const auto before_preparations = resource_preparations;
    const auto before_skips = logo_skips;
    auto* const flags = reinterpret_cast<void*>(image.base + page);
    DWORD original{}, ignored{};
    CHECK(VirtualProtect(flags, 1, PAGE_NOACCESS, &original));
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(resource_preparations == before_preparations && logo_skips == before_skips);
    CHECK(VirtualProtect(flags, 1, original, &ignored));
    CHECK(tweaks.request(VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(resource_preparations == before_preparations + 1 && logo_skips == before_skips + 1);
    CHECK(tweaks.stop());
    image.put<Address>(0x2E1668, 0);
}

const vmod_api* consumer_api{};

vmod_status VMOD_CALL start_consumer(const vmod_api* api) {
    consumer_api = api;
    return VMOD_OK;
}

void shared_tutorial_policy_uses_owned_native_patches(Image& image, Tweaks& tweaks) {
    vmod::Runtime runtime({.set_tweaks = [&](uint32_t flags, std::string_view profile) {
        return tweaks.request(flags, profile);
    }}, VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO | VMOD_CAP_TUTORIAL_SUPPRESSION);
    CHECK(runtime.start({"tutorial.multiplayer", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* multiplayer = consumer_api;
    const auto original = image.base + 0x12A50;
    const auto hidden = image.base + 0x12E10;
    CHECK(image.get<Address>(0x246944) == original);
    image.put<uint8_t>(0xB6461, 0xE9);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_DUPLICATE);
    CHECK(image.get<Address>(0x246944) == original);
    image.put<uint8_t>(0xB6461, 0xE8);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_OK);
    CHECK(image.get<Address>(0x246944) == hidden);
    const auto before = dismissals;
    image.put<Address>(0x2E1108, 1);
    image.put<Address>(0x2E3164, scene);
    image.tutorial_frame();
    CHECK(dismissals == before + 1 && !image.get<Address>(0x2E1108));
    CHECK(runtime.start({"tutorial.tweaks", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* preferences = consumer_api;
    CHECK(preferences->set_tweaks(preferences->context, VMOD_TWEAK_BACKGROUND_PLAY, {}) == VMOD_OK);
    CHECK(image.get<Address>(0x246944) == hidden && image.get<uint16_t>(0x10DD7) == 0x20EB);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 0) == VMOD_OK);
    CHECK(image.get<Address>(0x246944) == original && image.get<uint16_t>(0x10DD7) == 0x20EB);
    CHECK(preferences->set_tweaks(preferences->context, VMOD_TWEAK_HIDE_TUTORIALS, {}) == VMOD_OK);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_OK);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 0) == VMOD_OK);
    CHECK(image.get<Address>(0x246944) == hidden);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_OK);
    CHECK(runtime.stop("tutorial.tweaks") == VMOD_OK);
    CHECK(image.get<Address>(0x246944) == hidden && image.get<uint16_t>(0x10DD7) == 0x2074);
    CHECK(runtime.stop("tutorial.multiplayer") == VMOD_OK);
    CHECK(image.get<Address>(0x246944) == original);
    CHECK(image.target(0xB6461) == image.base + 0xB1550);
}


void multiplayer_trick_access_is_temporary_and_preserves_other_items(Image& image) {
    vector_platform::game::TrickAccess access(image.base);
    CHECK(access.set_enabled(false) == VMOD_OK);
    CHECK(!image.is_purchased(purchase_sites.front(), "TRICK"));
    const auto first_target = image.target(purchase_sites.front());
    image.put<uint8_t>(purchase_sites.back(), 0x90);
    CHECK(access.set_enabled(true) == VMOD_DUPLICATE);
    CHECK(image.target(purchase_sites.front()) == first_target);
    CHECK(image.item_locked("TRICK_A"));
    image.put<uint8_t>(purchase_sites.back(), 0xE8);
    CHECK(access.set_enabled(true) == VMOD_OK);
    const auto before = purchases;
    for (const auto site : purchase_sites) CHECK(image.is_purchased(site, "TRICK"));
    CHECK(purchases == before + purchase_sites.size());
    CHECK(!image.item_locked("TRICK_A") && image.item_locked("CLOTH_A"));
    CHECK(!image.is_purchased(purchase_sites.front(), "TRICKS"));
    CHECK(!image.is_purchased(purchase_sites.front(), "CLOTH"));
    CHECK(!image.is_purchased(purchase_sites.front(), "GADGET"));
    CHECK(!image.is_purchased(purchase_sites.front(), "TRICK", "CLOTH_A"));
    game_purchased = true;
    CHECK(image.is_purchased(purchase_sites.front(), "CLOTH"));
    game_purchased = false;
    CHECK(access.set_enabled(true) == VMOD_OK);
    image.put<uint8_t>(purchase_sites.back(), 0x90);
    CHECK(access.set_enabled(false) == VMOD_DUPLICATE);
    CHECK(!image.is_purchased(purchase_sites.front(), "TRICK"));
    CHECK(image.item_locked("TRICK_A"));
    CHECK(image.get<uint8_t>(purchase_sites.back()) == 0x90);
    image.put<uint8_t>(purchase_sites.back(), 0xE8);
    CHECK(access.set_enabled(false) == VMOD_OK);
    for (const auto site : purchase_sites) CHECK(image.target(site) == image.base + 0x1020C0);
    CHECK(image.get<Address>(0x24CBA4) == image.base + 0x64590);
    CHECK(access.set_enabled(true) == VMOD_OK);
    CHECK(!image.item_locked("TRICK_A"));
    CHECK(access.set_enabled(false) == VMOD_OK);
}

}

namespace startup {
#define CHECK_STARTUP(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using namespace vector_platform::game;

StartupLoading* active_loading{};
Root active_view{};
std::vector<uint32_t> resource_order;
bool stall{};
bool transition{};
bool disable{};
bool reenter{};
bool slow{};
bool detach{};
bool reenter_fade{};
unsigned opacity_calls{};
unsigned retained{};

void __fastcall retain_preloader(Address preloader, Address) {
    ++*reinterpret_cast<unsigned*>(preloader + 0xC);
    ++retained;
}

void __fastcall release_preloader(Address preloader, Address) {
    CHECK_STARTUP(get<unsigned>(preloader + 0xC) > 0);
    --*reinterpret_cast<unsigned*>(preloader + 0xC);
    --retained;
}

void __fastcall set_opacity(Address protocol, Address, uint8_t value) {
    ++opacity_calls;
    if (reenter_fade && opacity_calls == 1) active_loading->before_draw(active_view);
    *reinterpret_cast<uint8_t*>(protocol + 0x68) = value;
}

void __fastcall load_resource(Address preloader, Address, float delta) {
    auto& loaded = *reinterpret_cast<uint32_t*>(preloader + 0x134);
    CHECK_STARTUP(delta == 0 && loaded < get<uint32_t>(preloader + 0x130));
    resource_order.push_back(loaded);
    if (reenter) active_loading->before_draw(active_view);
    if (slow) Sleep(12);
    if (detach) {
        *reinterpret_cast<Address*>(preloader + 0xAC) = 0;
        --*reinterpret_cast<unsigned*>(preloader + 0xC);
        CHECK_STARTUP(get<unsigned>(preloader + 0xC) > 0);
    }
    if (!stall) ++loaded;
    if (!stall) ++*reinterpret_cast<uint32_t*>(preloader + 0x13C);
    if (disable) active_loading->set_enabled(false);
    if (transition) *reinterpret_cast<Address*>(active_view.director + 0x74) = active_view.root;
}

class Image final {
public:
    Image() : base(reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT,
                                                         PAGE_EXECUTE_READWRITE))) {
        CHECK_STARTUP(base);
        constexpr std::array<uint8_t, 12> entry{0x56, 0x8B, 0xF1, 0x57, 0x8B, 0xBE, 0x34, 0x01, 0, 0, 0x5F, 0x5E};
        put(0xA9850, entry);
        put<uint8_t>(0xA985C, 0xE9);
        put<Address>(0xA985D, reinterpret_cast<Address>(load_resource) - (base + 0xA9861));
        jump(0x38310, retain_preloader);
        jump(0x38300, release_preloader);
        jump(0x33460, set_opacity);
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base), 0x300000);
    }

    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }

    template<typename T> void put(Address offset, const T& value) {
        std::memcpy(reinterpret_cast<void*>(base + offset), &value, sizeof(value));
    }

    template<class Function> void jump(Address offset, Function function) {
        put<uint8_t>(offset, 0xE9);
        put<Address>(offset + 1, reinterpret_cast<Address>(function) - (base + offset + 5));
    }

    void prepare() {
        std::memset(reinterpret_cast<void*>(base + 0x2F0000), 0, 0x10000);
        active_view = {.director = base + 0x2F0000, .root = base + 0x2F1000};
        put(0x2F0070, active_view.root);
        put(0x2F1000, base + 0x24A124);
        put(0x2F10A8, base + 0x2F2000);
        put(0x2F2014, base + 0x2F2100);
        put(0x2F2100, std::array<Address, 3>{1, 1, base + 0x2F2200});
        put(0x2F2200, preloader());
        put(0x2F3000, base + 0x257674);
        put<unsigned>(0x2F300C, 1);
        put(0x2F30AC, active_view.root);
        put<uint8_t>(0x2F30D3, 1);
        put<uint32_t>(0x2F3130, 187);
        put<uint32_t>(0x2F3134, 1);
        put<uint32_t>(0x2F3138, 187);
        put<uint32_t>(0x2F313C, 1);
        put(0x2F3114, base + 0x2F7000);
        put(0x2F7000, base + 0x24A324);
        put(0x2F70AC, preloader());
        put(0x2F3144, std::array<Address, 3>{base + 0x2F4000, base + 0x2F4000 + 187 * 12,
                                          base + 0x2F4000 + 187 * 12});
        put(0x2F3150, base + 0x2F5000);
        put(0x2F5000, base + 0x248FE4);
        put(0x2F50AC, preloader());
        put<uint8_t>(0x2F50D3, 1);
        put(0x2F5108, base + 0x2491CC);
        put(0x2491D8, base + 0x33460);
        constexpr char resource[] = "Graphics/test.png";
        put(0x2F8000, resource);
        for (Address index = 0; index < 187; ++index) {
            put(0x2F4000 + index * 12, std::array<Address, 3>{base + 0x2F8000,
                base + 0x2F8000 + sizeof(resource) - 1, base + 0x2F8000 + sizeof(resource)});
        }
        resource_order.clear();
        stall = transition = disable = reenter = slow = detach = reenter_fade = false;
        opacity_calls = retained = 0;
    }

    Address preloader() const { return base + 0x2F3000; }
    const Address base;
};

void resources_advance_in_order_without_finalizing_or_reentering(Image& image, StartupLoading& loading) {
    image.prepare();
    loading.before_draw(active_view);
    CHECK_STARTUP(resource_order.empty());
    loading.set_enabled(true);
    reenter = true;
    loading.before_draw(active_view);
    CHECK_STARTUP(!resource_order.empty() && resource_order.size() <= 64);
    for (unsigned frame = 0; frame < 187 && get<uint32_t>(image.preloader() + 0x134) < 187; ++frame) {
        loading.before_draw(active_view);
    }
    CHECK_STARTUP(resource_order.size() == 186);
    for (uint32_t index = 0; index < resource_order.size(); ++index) CHECK_STARTUP(resource_order[index] == index + 1);
    loading.before_draw(active_view);
    CHECK_STARTUP(resource_order.size() == 186 && !get<uint8_t>(image.preloader() + 0x154));
}

void invalid_or_inactive_startup_states_do_not_advance(Image& image, StartupLoading& loading) {
    for (unsigned scenario = 0; scenario < 10; ++scenario) {
        image.prepare();
        loading.set_enabled(true);
        switch (scenario) {
        case 0: image.put<uint32_t>(0x2F3134, 0); break;
        case 1: image.put<uint32_t>(0x2F3134, 187); break;
        case 2: image.put<uint8_t>(0x2F3154, 1); break;
        case 3: image.put<Address>(0x2F0074, active_view.root); break;
        case 4: image.put<Address>(0x2F1000, 0); break;
        case 5: image.put<Address>(0x2F30AC, 0); break;
        case 6: image.put<Address>(0x2F3148, image.base + 0x2F4000 + 186 * 12); break;
        case 7: image.put<uint32_t>(0x2F3130, 4097); break;
        case 8: image.put<Address>(0x2F10A8, 1); break;
        case 9: image.put<Address>(0x2F3000, image.base + 0x25571C); break;
        }
        loading.before_draw(active_view);
        CHECK_STARTUP(resource_order.empty());
    }
}

void budgets_disable_and_unexpected_progress_stop_extra_work(Image& image, StartupLoading& loading) {
    for (unsigned scenario = 0; scenario < 4; ++scenario) {
        image.prepare();
        loading.set_enabled(true);
        slow = scenario == 0;
        disable = scenario == 1;
        transition = scenario == 2;
        stall = scenario == 3;
        loading.before_draw(active_view);
        CHECK_STARTUP(resource_order.size() == 1);
        if (disable || stall) {
            loading.before_draw(active_view);
            CHECK_STARTUP(resource_order.size() == 1);
            if (stall) {
                loading.set_enabled(true);
                loading.before_draw(active_view);
                CHECK_STARTUP(resource_order.size() == 1);
            }
        }
    }
    image.prepare();
    loading.set_enabled(false);
    loading.before_draw(active_view);
    CHECK_STARTUP(resource_order.empty());
}

void changed_native_entry_is_not_called_or_reenabled_by_policy_reapplication(Image& image) {
    image.prepare();
    StartupLoading loading(image.base);
    active_loading = &loading;
    loading.set_enabled(true);
    image.jump(0xA9850, load_resource);
    loading.before_draw(active_view);
    CHECK_STARTUP(resource_order.empty());
    const std::array<uint8_t, 10> original{0x56, 0x8B, 0xF1, 0x57, 0x8B, 0xBE, 0x34, 0x01, 0, 0};
    image.put(0xA9850, original);
    loading.set_enabled(true);
    loading.before_draw(active_view);
    CHECK_STARTUP(resource_order.empty());
    CHECK_STARTUP(retained == 0);
}

void final_fade_reentry_uses_one_native_setter(Image& image) {
    image.prepare();
    StartupLoading loading(image.base);
    active_loading = &loading;
    loading.set_enabled(true);
    image.put<uint32_t>(0x2F3134, 187);
    image.put<uint8_t>(0x2F3154, 1);
    reenter_fade = true;
    loading.before_draw(active_view);
    CHECK_STARTUP(opacity_calls == 1 && retained == 0);
}

void unreadable_queue_entries_and_invalid_progress_are_not_passed_to_native_loading(Image& image) {
    for (unsigned scenario = 0; scenario < 9; ++scenario) {
        image.prepare();
        StartupLoading loading(image.base);
        active_loading = &loading;
        loading.set_enabled(true);
        switch (scenario) {
        case 0: image.put<Address>(0x2F400C, 1); break;
        case 1: image.put<Address>(0x2F4010, image.base + 0x2F8000); break;
        case 2: image.put<Address>(0x2F4014, image.base + 0x2F8000); break;
        case 3: image.put<char>(0x2F8011, 'x'); break;
        case 4: image.put<uint32_t>(0x2F3138, 0); break;
        case 5: image.put<uint32_t>(0x2F313C, 187); break;
        case 6: image.put<Address>(0x2F7000, 0); break;
        case 7: image.put<Address>(0x2F70AC, 0); break;
        case 8: image.put(0x2F3144, std::array<Address, 3>{1, 1 + 187 * 12, 1 + 187 * 12}); break;
        }
        loading.before_draw(active_view);
        CHECK_STARTUP(resource_order.empty() && retained == 0);
    }
}

void detached_preloader_remains_alive_until_the_extra_callback_returns(Image& image) {
    image.prepare();
    StartupLoading loading(image.base);
    active_loading = &loading;
    loading.set_enabled(true);
    detach = true;
    loading.before_draw(active_view);
    CHECK_STARTUP(resource_order.size() == 1 && retained == 0);
    CHECK_STARTUP(get<unsigned>(image.preloader() + 0xC) == 0);
}

void repeated_policy_and_scene_changes_release_preloader_ownership(Image& image) {
    StartupLoading loading(image.base);
    active_loading = &loading;
    for (unsigned cycle = 0; cycle < 1000; ++cycle) {
        image.prepare();
        loading.set_enabled(true);
        loading.before_draw(active_view);
        CHECK_STARTUP(!resource_order.empty() && retained == 0 && get<unsigned>(image.preloader() + 0xC) == 1);
        const auto completed = resource_order.size();
        loading.set_enabled(false);
        loading.before_draw(active_view);
        CHECK_STARTUP(resource_order.size() == completed && retained == 0);
        loading.set_enabled(true);
        image.put(0x2F0074, active_view.root);
        loading.before_draw(active_view);
        CHECK_STARTUP(resource_order.size() == completed && retained == 0);
    }
}

void final_fade_does_not_rewind_native_progress_between_frames(Image& image) {
    const auto previous_loading = active_loading;
    for (const uint8_t initial : {0, 249, 250, 251, 254, 255}) {
        image.prepare();
        StartupLoading loading(image.base);
        active_loading = &loading;
        loading.set_enabled(true);
        image.put<uint32_t>(0x2F3134, 187);
        image.put<uint8_t>(0x2F3154, 1);
        image.put<uint8_t>(0x2F5170, initial);
        for (unsigned frame = 0; frame < 6; ++frame) {
            const auto before = get<uint8_t>(image.base + 0x2F5170);
            loading.before_draw(active_view);
            const auto after = get<uint8_t>(image.base + 0x2F5170);
            CHECK_STARTUP(after >= before);
            if (after < 255) image.put<uint8_t>(0x2F5170, after + 1);
        }
        CHECK_STARTUP(get<uint8_t>(image.base + 0x2F5170) == 255);
        CHECK_STARTUP(opacity_calls == (initial < 250 ? 1u : 0u));
    }
    active_loading = previous_loading;
}

void final_fade_waits_for_native_completion_and_leaves_scene_scheduling_native(Image& image, StartupLoading& loading) {
    for (unsigned scenario = 0; scenario < 8; ++scenario) {
        image.prepare();
        loading.set_enabled(true);
        image.put<uint32_t>(0x2F3134, 187);
        image.put<uint8_t>(0x2F3154, 1);
        switch (scenario) {
        case 0: image.put<uint8_t>(0x2F3154, 0); break;
        case 1: image.put<Address>(0x2F5000, 0); break;
        case 2: image.put<Address>(0x2F50AC, 0); break;
        case 3: image.put<uint8_t>(0x2F50D3, 0); break;
        case 4: loading.set_enabled(false); break;
        case 6:
            image.put(0x2F5108, image.base + 0x2F6000);
            image.put(0x2F600C, image.base + 0x33460);
            break;
        case 7: image.put(0x2491D8, reinterpret_cast<Address>(set_opacity)); break;
        }
        loading.before_draw(active_view);
        CHECK_STARTUP(get<uint8_t>(image.base + 0x2F5170) == (scenario == 5 ? 250 : 0));
        CHECK_STARTUP(resource_order.empty() && !get(active_view.director + 0x74));
    }
}

}

int run(int argc, char** argv) {
    Image image;
    if (argc == 2) {
        const std::string_view selected(argv[1]);
        if (selected == "changed-entry") changed_native_entry_is_not_called_or_reenabled_by_policy_reapplication(image);
        else if (selected == "fade-reentry") final_fade_reentry_uses_one_native_setter(image);
        else if (selected == "queue-entry") unreadable_queue_entries_and_invalid_progress_are_not_passed_to_native_loading(image);
        else if (selected == "detachment") detached_preloader_remains_alive_until_the_extra_callback_returns(image);
        else CHECK_STARTUP(false);
        return 0;
    }
    StartupLoading loading(image.base);
    active_loading = &loading;
    CHECK_STARTUP(loading.supported());
    image.put<uint8_t>(0xA9850, 0x90);
    CHECK_STARTUP(!loading.supported());
    image.put<uint8_t>(0xA9850, 0x56);
    resources_advance_in_order_without_finalizing_or_reentering(image, loading);
    invalid_or_inactive_startup_states_do_not_advance(image, loading);
    final_fade_waits_for_native_completion_and_leaves_scene_scheduling_native(image, loading);
    final_fade_does_not_rewind_native_progress_between_frames(image);
    budgets_disable_and_unexpected_progress_stop_extra_work(image, loading);
    changed_native_entry_is_not_called_or_reenabled_by_policy_reapplication(image);
    final_fade_reentry_uses_one_native_setter(image);
    unreadable_queue_entries_and_invalid_progress_are_not_passed_to_native_loading(image);
    detached_preloader_remains_alive_until_the_extra_callback_returns(image);
    repeated_policy_and_scene_changes_release_preloader_ownership(image);
    return 0;
}
}

namespace buttons {
#define CHECK_BUTTONS(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using namespace vector_platform::game;

std::map<Address, unsigned> references;
unsigned cancelled{};

void __fastcall retain_menu(Address item, Address) {
    CHECK_BUTTONS(references.contains(item) && references[item]);
    ++references[item];
}

void __fastcall release_menu(Address item, Address) {
    CHECK_BUTTONS(references.contains(item) && references[item] > 1);
    --references[item];
}

void __fastcall cancel_menu_touch(Address interface, Address, Address, Address) {
    const auto menu = interface - 0xE4;
    CHECK_BUTTONS(get<uint32_t>(menu + 0x114) == 1);
    CHECK_BUTTONS(get(menu + 0x118));
    *reinterpret_cast<uint32_t*>(menu + 0x114) = 0;
    ++cancelled;
}

class Image final {
public:
    Image() : base(reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x310000,
        MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))) {
        CHECK_BUTTONS(base);
        jump(0x38310, retain_menu);
        jump(0x38300, release_menu);
        jump(0x33860, cancel_menu_touch);
    }

    ~Image() { CHECK_BUTTONS(VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE)); }

    Address node(Address offset) const { return base + offset; }

    template<typename T>
    void put(Address offset, T value) {
        std::memcpy(reinterpret_cast<void*>(base + offset), &value, sizeof(value));
    }

    Root level(Address offset = 0x2F0000) {
        const auto scene = node(offset);
        const auto root = node(offset + 0x1000);
        const auto menu = node(offset + 0x2000);
        put(offset, node(0x2584EC));
        put(offset + 0xAC, root);
        put(offset + 0x1AC, menu);
        put(offset + 0x1D0, node(offset + 0x3000));
        put(offset + 0x1D4, node(offset + 0x4000));
        put(offset + 0x1000, node(0x24A124));
        put(offset + 0x20AC, scene);
        put(offset + 0x2000, node(0x24920C));
        put<uint8_t>(offset + 0x20D3, 1);
        put<uint8_t>(offset + 0x2110, 1);
        put<uint32_t>(offset + 0x2114, 0);
        put<Address>(offset + 0x2118, 0);
        for (const auto [field, callback] : {std::pair{0x3000, 0xB6510}, std::pair{0x4000, 0xB62B0}}) {
            put(offset + field, node(0x249AB4));
            put(offset + field + 0xAC, menu);
            put(offset + field + 0xE8, scene);
            put(offset + field + 0xEC, node(callback));
            put<uint8_t>(offset + field + 0xD3, 1);
            put<uint8_t>(offset + field + 0xE5, 1);
        }
        for (const auto [button, art] : {std::pair{0x3000, 0x5000}, std::pair{0x4000, 0x6000}}) {
            put(offset + button + 0xF8, node(offset + art));
            put(offset + button + 0xFC, node(offset + art + 0x200));
            put(offset + button + 0x104, node(offset + art + 0x200));
            for (const auto state : {0, 0x200}) {
                put(offset + art + state, node(0x24A000));
                put(offset + art + state + 0xAC, scene);
                put<uint8_t>(offset + art + state + 0xD3, state == 0 ? 1 : 0);
                references[node(offset + art + state)] = 1;
            }
        }
        CHECK_BUTTONS(!references.contains(menu) || references[menu] == 1);
        references[menu] = 1;
        return {.root = root, .scene = scene};
    }

    const Address base;

private:
    template<typename Function>
    void jump(Address offset, Function function) {
        put<uint8_t>(offset, 0xE9);
        put<Address>(offset + 1, reinterpret_cast<Address>(function) - (base + offset + 5));
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base + offset), 5);
    }
};

bool visible(Address menu) { return get<uint8_t>(menu + 0xD3) != 0; }
bool enabled(Address menu) { return get<uint8_t>(menu + 0x110) != 0; }

void hides_before_first_draw_and_preserves_native_child_policy() {
    Image image;
    const auto view = image.level();
    const auto menu = get(view.scene + 0x1AC);
    GameplayButtons buttons(image.base);
    buttons.before_draw(view);
    CHECK_BUTTONS(visible(menu) && enabled(menu) && references[menu] == 1);
    buttons.set_hidden(true);
    buttons.before_draw(view);
    CHECK_BUTTONS(!visible(menu) && !enabled(menu) && references[menu] == 2);
    for (unsigned frame = 0; frame < 2000; ++frame) buttons.before_draw(view);
    CHECK_BUTTONS(references[menu] == 2);
    const auto restart = get(view.scene + 0x1D0);
    const auto pause = get(view.scene + 0x1D4);
    CHECK_BUTTONS(get<uint8_t>(restart + 0xD3) && get<uint8_t>(pause + 0xD3));
    *reinterpret_cast<uint8_t*>(restart + 0xD3) = 0;
    *reinterpret_cast<uint8_t*>(restart + 0xE5) = 0;
    buttons.set_hidden(false);
    CHECK_BUTTONS(visible(menu) && enabled(menu) && references[menu] == 1);
    CHECK_BUTTONS(!get<uint8_t>(restart + 0xD3) && !get<uint8_t>(restart + 0xE5));
    CHECK_BUTTONS(get<uint8_t>(pause + 0xD3) && get<uint8_t>(pause + 0xE5));
}

void outgoing_menu_stays_hidden_until_the_fade_finishes() {
    Image image;
    const auto outgoing = image.level();
    const auto incoming = image.level(0x2F8000);
    const auto old_menu = get(outgoing.scene + 0x1AC);
    const auto new_menu = get(incoming.scene + 0x1AC);
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    buttons.before_draw(outgoing);
    const auto fade = image.node(0x300000);
    image.put(0x300000, image.node(0x24AC04));
    image.put(0x3000E4, incoming.root);
    image.put(0x3000E8, outgoing.root);
    auto transition = incoming;
    transition.root = fade;
    buttons.before_draw(transition);
    CHECK_BUTTONS(!visible(old_menu) && !visible(new_menu));
    CHECK_BUTTONS(references[old_menu] == 2 && references[new_menu] == 2);
    buttons.before_draw(incoming);
    CHECK_BUTTONS(visible(old_menu) && !visible(new_menu));
    CHECK_BUTTONS(references[old_menu] == 1 && references[new_menu] == 2);
    buttons.before_draw({});
    CHECK_BUTTONS(visible(new_menu) && references[new_menu] == 1);
}

void cancels_a_claimed_touch_without_leaving_an_invisible_activation() {
    Image image;
    const auto view = image.level();
    const auto menu = get(view.scene + 0x1AC);
    image.put<uint32_t>(0x2F2114, 1);
    image.put(0x2F2118, get(view.scene + 0x1D4));
    const auto before = cancelled;
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    buttons.before_draw(view);
    CHECK_BUTTONS(cancelled == before + 1);
    CHECK_BUTTONS(!get<uint32_t>(menu + 0x114) && !get(menu + 0x118));
    CHECK_BUTTONS(!visible(menu) && !enabled(menu));
    buttons.before_draw(view);
    CHECK_BUTTONS(cancelled == before + 1);
}

void rejects_foreign_or_incomplete_buttons_and_supports_extended_scenes() {
    Image image;
    auto view = image.level();
    const auto menu = get(view.scene + 0x1AC);
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    image.put<Address>(0x2F40EC, 1);
    buttons.before_draw(view);
    CHECK_BUTTONS(visible(menu) && references[menu] == 1);
    image.put(0x2F40EC, image.node(0xB62B0));
    image.put<Address>(0x2F20AC, 0);
    buttons.before_draw(view);
    CHECK_BUTTONS(visible(menu) && references[menu] == 1);
    image.put(0x2F20AC, view.scene);
    image.put<Address>(0x2F0000, 42);
    set_extended_track_table(view.scene, 42, 43);
    image.put(0x2F30EC, Address{43});
    buttons.before_draw(view);
    CHECK_BUTTONS(!visible(menu) && references[menu] == 2);
    buttons.set_hidden(false);
    set_extended_track_table(0, 0);
}

void repeated_replacement_and_stop_restore_exact_original_state() {
    Image image;
    for (unsigned iteration = 0; iteration < 10000; ++iteration) {
        const auto view = image.level();
        const auto menu = get(view.scene + 0x1AC);
        image.put<uint8_t>(0x2F20D3, static_cast<uint8_t>(iteration % 2));
        image.put<uint8_t>(0x2F2110, static_cast<uint8_t>((iteration / 2) % 2));
        {
            GameplayButtons buttons(image.base);
            buttons.set_hidden(true);
            buttons.before_draw(view);
            CHECK_BUTTONS(!visible(menu) && !enabled(menu) && references[menu] == 2);
            buttons.set_hidden(false);
            buttons.set_hidden(false);
            buttons.set_hidden(true);
            buttons.before_draw(view);
        }
        CHECK_BUTTONS(visible(menu) == (iteration % 2 != 0));
        CHECK_BUTTONS(enabled(menu) == ((iteration / 2) % 2 != 0));
        CHECK_BUTTONS(references[menu] == 1);
    }
}

void stale_scene_fields_do_not_write_to_a_released_menu() {
    Image image;
    const auto view = image.level();
    const auto menu = get(view.scene + 0x1AC);
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    buttons.before_draw(view);
    buttons.before_draw({});
    CHECK_BUTTONS(references[menu] == 1);
    DWORD original{};
    CHECK_BUTTONS(VirtualProtect(reinterpret_cast<void*>(menu), 0x1000, PAGE_NOACCESS, &original));
    buttons.before_draw(view);
    buttons.before_draw({});
    buttons.set_hidden(false);
    DWORD replaced{};
    CHECK_BUTTONS(VirtualProtect(reinterpret_cast<void*>(menu), 0x1000, original, &replaced));
    CHECK_BUTTONS(references[menu] == 1 && visible(menu) && enabled(menu));
}

void sibling_art_is_absent_during_draw_and_restored_before_native_updates() {
    Image image;
    const auto view = image.level();
    const auto restart_art = get(get(view.scene + 0x1D0) + 0xF8);
    const auto pause_art = get(get(view.scene + 0x1D4) + 0xF8);
    CHECK_BUTTONS(get(restart_art + 0xAC) == view.scene && get(pause_art + 0xAC) == view.scene);
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    for (unsigned frame = 0; frame < 10000; ++frame) {
        buttons.before_draw(view);
        CHECK_BUTTONS(!visible(restart_art) && !visible(pause_art));
        CHECK_BUTTONS(references[restart_art] == 2 && references[pause_art] == 2);
        buttons.after_draw();
        CHECK_BUTTONS(visible(restart_art) && visible(pause_art));
        CHECK_BUTTONS(references[restart_art] == 1 && references[pause_art] == 1);
    }
    *reinterpret_cast<uint8_t*>(restart_art + 0xD3) = 0;
    buttons.before_draw(view);
    buttons.set_hidden(false);
    CHECK_BUTTONS(!visible(restart_art) && visible(pause_art));
    CHECK_BUTTONS(references[restart_art] == 1 && references[pause_art] == 1);
}

void pending_draw_retains_sprites_after_their_menu_detaches() {
    Image image;
    const auto view = image.level();
    const auto art = get(get(view.scene + 0x1D0) + 0xF8);
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    buttons.before_draw(view);
    CHECK_BUTTONS(references[art] == 2 && !visible(art));
    *reinterpret_cast<Address*>(art + 0xAC) = 0;
    buttons.after_draw();
    CHECK_BUTTONS(references[art] == 1 && visible(art));
    buttons.before_draw({});
}

void replacement_buttons_in_the_same_menu_use_their_current_images() {
    Image image;
    const auto view = image.level();
    const auto menu = get(view.scene + 0x1AC);
    const auto previous = get(view.scene + 0x1D0);
    GameplayButtons buttons(image.base);
    buttons.set_hidden(true);
    buttons.before_draw(view);
    buttons.after_draw();
    image.put<Address>(0x2F30AC, 0);
    const auto replacement = image.node(0x2F7000);
    const auto art = image.node(0x2F9000);
    image.put(0x2F01D0, replacement);
    image.put(0x2F7000, image.node(0x249AB4));
    image.put(0x2F70AC, menu);
    image.put(0x2F70E8, view.scene);
    image.put(0x2F70EC, image.node(0xB6510));
    image.put(0x2F70F8, art);
    image.put(0x2F9000, image.node(0x24A000));
    image.put(0x2F90AC, view.scene);
    image.put<uint8_t>(0x2F90D3, 1);
    references[art] = 1;
    DWORD original{};
    CHECK_BUTTONS(VirtualProtect(reinterpret_cast<void*>(previous), 0x1000, PAGE_NOACCESS, &original));
    buttons.before_draw(view);
    CHECK_BUTTONS(!visible(art) && references[art] == 2);
    buttons.after_draw();
    CHECK_BUTTONS(visible(art) && references[art] == 1);
    DWORD replaced{};
    CHECK_BUTTONS(VirtualProtect(reinterpret_cast<void*>(previous), 0x1000, original, &replaced));
}

}

int run() {
    hides_before_first_draw_and_preserves_native_child_policy();
    outgoing_menu_stays_hidden_until_the_fade_finishes();
    cancels_a_claimed_touch_without_leaving_an_invisible_activation();
    rejects_foreign_or_incomplete_buttons_and_supports_extended_scenes();
    repeated_replacement_and_stop_restore_exact_original_state();
    stale_scene_fields_do_not_write_to_a_released_menu();
    sibling_art_is_absent_during_draw_and_restored_before_native_updates();
    pending_draw_retains_sprites_after_their_menu_detaches();
    replacement_buttons_in_the_same_menu_use_their_current_images();
    return 0;
}
}

int main(int argc, char** argv) {
    if (argc == 2) return startup::run(argc, argv);
    const auto buttons_result = buttons::run();
    const auto startup_result = startup::run(argc, argv);
    Image image;
    Tweaks tweaks(image.base, std::string(64, 'a'));
    background_and_tutorials(image, tweaks);
    startup_intro(image, tweaks);
    shared_tutorial_policy_uses_owned_native_patches(image, tweaks);
    startup_logo(image, tweaks);
    startup_logo_requires_a_readable_completion_flag(image, tweaks);
    normal_progress_queries_are_preserved(image, tweaks);
    game_profile_query_remains_available(image, tweaks);
    multiplayer_trick_access_is_temporary_and_preserves_other_items(image);
    return (startup_result) | buttons_result;
}