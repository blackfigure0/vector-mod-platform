#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "gameplay/game_round.hpp"
#include "gameplay/game_capture.hpp"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include "core/game.hpp"
#include <array>
#include <string>
#include <string_view>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

namespace {
unsigned speed_resets{};
}

namespace vector_platform::game {
SceneActor::SceneActor(Address image) noexcept
    : image_(image), aim_(image), run_speed_hook_(0, ImagePatch::Call{}, ImagePatch::Call{}, true) {}
void SceneActor::clear() noexcept {}
void SceneActor::clear_run_speed() noexcept { ++speed_resets; }
void SceneActor::update(Address, double) noexcept {}
void AimVisual::clear() noexcept {}
}

using namespace vector_platform::game;

namespace {
unsigned unscheduled{};
unsigned restart_requests{};
unsigned scheduled{};
unsigned simulation_paused{};
unsigned finished_results{}, failed_results{};
unsigned native_restarts{};
void __fastcall restart_scene(Address, Address) { ++native_restarts; }
void __fastcall finish_result(Address, Address, float) { ++finished_results; }
void __fastcall death_result(Address, Address, float) { ++failed_results; }
Address expected_profile{};
void __fastcall restart_requested(Address scene, Address, Address) {
    *reinterpret_cast<uint8_t*>(scene + 0x108) = 1;
    ++restart_requests;
}
void __fastcall retain(Address, Address) {}
void __fastcall release(Address, Address) {}
void __fastcall unschedule(Address, Address, Address) { ++unscheduled; }
void __fastcall update(Address scene, Address, float) {
    simulation_paused = get<uint8_t>(scene + 0x108);
    if (!simulation_paused) ++*reinterpret_cast<uint32_t*>(scene + 0x10C);
}
void __fastcall visible(Address node, Address, uint32_t value) {
    *reinterpret_cast<uint8_t*>(node + 0xD3) = static_cast<uint8_t>(value);
}
void __fastcall toggle_pause(Address scene, Address, Address) {
    *reinterpret_cast<uint8_t*>(scene + 0x108) = !get<uint8_t>(scene + 0x108);
}
void __fastcall start_counter(Address, Address) { ++scheduled; }
Address __cdecl profile() { return expected_profile; }
Address __cdecl sound() { return 1; }
void __fastcall restore_sound(Address, Address) {}

class Image {
public:
    Image() : base(reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x310000,
        MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE))) {
        CHECK(base);
        jump(0x38310, reinterpret_cast<Address>(retain));
        jump(0x38300, reinterpret_cast<Address>(release));
        jump(0x37AD0, reinterpret_cast<Address>(unschedule));
        jump(0xB6510, reinterpret_cast<Address>(restart_requested));
        jump(0xB1590, reinterpret_cast<Address>(restart_scene));
        jump(0xB6450, reinterpret_cast<Address>(update));
        jump(0xB6100, reinterpret_cast<Address>(finish_result));
        jump(0xB6090, reinterpret_cast<Address>(death_result));
        jump(0xB62B0, reinterpret_cast<Address>(toggle_pause));
        jump(0xD8220, reinterpret_cast<Address>(start_counter));
        jump(0x7B9D0, reinterpret_cast<Address>(profile));
        jump(0xCE040, reinterpret_cast<Address>(sound));
        jump(0xCDF90, reinterpret_cast<Address>(restore_sound));
        put<uint8_t>(0xB6631, 0xE8);
        put<int32_t>(0xB6632, 0xD8220 - 0xB6636);
        expected_profile = base + 0x2F9000;
        put<Address>(0x2E2A8C, base + 0x2F3000);
        put<Address>(0x2F30EC, scene());
        put<Address>(0x2F01CC, base + 0x2F4000);
        put<Address>(0x2F4000, base + 0x25A0DC);
        put<Address>(0x2F4110, scene());
        put<Address>(0x2F4114, base + 0x2F6000);
        put<Address>(0x2F4118, base + 0x2F7000);
        put<Address>(0x2F60AC, base + 0x2F4000);
        put<Address>(0x2F70AC, base + 0x2F4000);
        put<Address>(0x2F6000, base + 0x2F8000);
        put<Address>(0x2F7000, base + 0x2F8000);
        put<Address>(0x2F8000 + 0x68, reinterpret_cast<Address>(visible));
        put<Address>(0x2F01B0, base + 0x2F5000);
        put<Address>(0x2F5000, base + 0x2F8000);
        put<uint8_t>(0xA28D0, 0xE8);
        put<int32_t>(0xA28D1, 0xB6510 - 0xA28D5);
        put<uint8_t>(0xA2901, 0xE8);
        put<int32_t>(0xA2902, 0xA7160 - 0xA2906);
        put<Address>(0x2F01D0, base + 0x2F1000);
        put<Address>(0x2F1000, base + 0x249AB4);
        put<Address>(0x2F10E8, scene());
        put<Address>(0x2F10EC, base + 0xB6510);
        for (const auto [slot, method] : {std::pair{0x1A0, 0xB6450}, {0x1AC, 0xB0640},
             {0x1B0, 0xB6100}, {0x1B4, 0xB0610}, {0x1B8, 0xB6090}, {0x1BC, 0xB1590}, {0x1C0, 0xB1700}})
            put<Address>(0x2584EC + slot, base + method);
        put<Address>(0x2F0000, base + 0x2584EC);
        put<uint32_t>(0x2F010C, 120);
    }
    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    template<class T> void put(Address offset, T value) { std::memcpy(reinterpret_cast<void*>(base + offset), &value, sizeof(value)); }
    void jump(Address offset, Address target) {
        put<uint8_t>(offset, 0xE9);
        put<int32_t>(offset + 1, static_cast<int32_t>(target - base - offset - 5));
    }
    Address base;
    Address scene() const { return base + 0x2F0000; }
    void resume() {
        put<uint8_t>(0x2F0108, 1);
        put<uint8_t>(0x2F60D3, 1);
        put<uint8_t>(0x2F70D3, 1);
        const auto target = base + 0xB6636 + get<int32_t>(base + 0xB6632);
        reinterpret_cast<void (__thiscall*)(Address)>(target)(base + 0x2F4000);
    }
};

void native_finish_remains_available_while_restart_is_locked() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
    CHECK(get<uint8_t>(image.scene() + 0x109) == 0);
    const auto previous_speed_resets = speed_resets;
    const auto callback = get(get(image.scene()) + 0x1B0);
    reinterpret_cast<void (__thiscall*)(Address, float)>(callback)(image.scene(), .016f);
    CHECK(round.terminal() == VMOD_SCENE_FINISHED && round.elapsed() == 120);
    CHECK(speed_resets == previous_speed_resets + 1);
    CHECK(unscheduled == 2);
    round.clear();
    CHECK(get(image.scene()) == image.base + 0x2584EC);
}

void running_control_preserves_native_pause_and_release_unholds_the_countdown() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 0);
    image.put<uint8_t>(0x2F0108, 1);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(get<uint8_t>(image.scene() + 0x109) == 0);
}
void restart_buttons_do_not_pause_or_begin_a_restart_during_a_match() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    restart_requests = 0;
    const auto invoke = [&](Address callback) {
        reinterpret_cast<void (__thiscall*)(Address, Address)>(callback)(image.scene(), 0);
    };
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
    invoke(get(image.base + 0x2F10EC));
    const auto pause_callback = image.base + 0xA28D5 + get<int32_t>(image.base + 0xA28D1);
    image.put<uint8_t>(0x2F0108, 1);
    invoke(pause_callback);
    CHECK(!restart_requests && !get<uint8_t>(image.scene() + 0x108));
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    invoke(pause_callback);
    CHECK(!restart_requests && get<uint8_t>(image.scene() + 0x108));
    CHECK(round.set(image.scene(), VMOD_SCENE_HOLD) == VMOD_OK);
    invoke(get(image.base + 0x2F10EC));
    CHECK(restart_requests == 1);
    round.clear();
    CHECK(get(image.base + 0x2F10EC) == image.base + 0xB6510);
    CHECK(image.base + 0xA28D5 + get<int32_t>(image.base + 0xA28D1) == image.base + 0xB6510);
    invoke(get(image.base + 0x2F10EC));
    CHECK(restart_requests == 2);
}

void unsupported_restart_buttons_leave_the_scene_unmodified() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    image.put<Address>(0x2F10EC, 1);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_NOT_SUPPORTED);
    CHECK(get(image.scene()) == image.base + 0x2584EC);
    CHECK(get(image.base + 0x2F10EC) == 1);
    CHECK(image.base + 0xA28D5 + get<int32_t>(image.base + 0xA28D1) == image.base + 0xB6510);
}

void competitive_pause_menu_keeps_simulation_running_and_preserves_shared_hold() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
    image.put<uint8_t>(0x2F0108, 1);
    const auto tick = [&] {
        reinterpret_cast<void (__thiscall*)(Address, float)>(get(get(image.scene()) + 0x1A0))(image.scene(), .016f);
    };
    tick();
    CHECK(!simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 121);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    tick();
    CHECK(simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 121);
    round.clear();
    image.put<uint8_t>(0x2F0108, 1);
    tick();
    CHECK(simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 121);
}

void competitive_resume_skips_the_local_counter_and_restores_its_original_call() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    scheduled = 0;
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
    image.resume();
    CHECK(!scheduled && !get<uint8_t>(image.scene() + 0x108));
    CHECK(!get<uint8_t>(image.base + 0x2F60D3) && !get<uint8_t>(image.base + 0x2F70D3));
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    image.resume();
    CHECK(!scheduled && round.held());
    round.clear();
    image.resume();
    CHECK(scheduled == 1);
}

void free_roam_pause_tracks_the_owned_native_resume_countdown() {
    Image image;
    CHECK(!gameplay_pause_active(image.base, image.scene()));
    image.put<uint8_t>(0x2F50D3, 1);
    CHECK(gameplay_pause_active(image.base, image.scene()));
    image.put<uint8_t>(0x2F50D3, 0); image.put<uint8_t>(0x2F70D3, 1);
    CHECK(gameplay_pause_active(image.base, image.scene()));
    image.put<Address>(0x2F70AC, 0);
    CHECK(!gameplay_pause_active(image.base, image.scene()));
    image.put<Address>(0x2F70AC, image.base + 0x2F4000); image.put<uint8_t>(0x2F70D3, 0);
    CHECK(!gameplay_pause_active(image.base, image.scene()));
}

void free_roam_hold_preserves_native_pause_input_and_pauses_only_the_physics_update() {
    Image image; SceneActor actor(image.base); RoundControl round(image.base, actor);
    CHECK(round.set(image.scene(), VMOD_SCENE_HOLD) == VMOD_OK);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 0);
    const auto tick = [&] { reinterpret_cast<void (__thiscall*)(Address, float)>(get(get(image.scene()) + 0x1A0))(image.scene(), .016f); };
    tick(); CHECK(simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 120 && get<uint8_t>(image.scene() + 0x108) == 0);
    reinterpret_cast<void (__thiscall*)(Address, Address)>(image.base + 0xB62B0)(image.scene(), 0);
    image.put<uint8_t>(0x2F50D3, 1);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1 && gameplay_pause_active(image.base, image.scene()));
    tick(); CHECK(simulation_paused && get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(round.set(0, 0) == VMOD_OK && get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    image.put<uint8_t>(0x2F50D3, 0);
    CHECK(round.set(image.scene(), VMOD_SCENE_HOLD) == VMOD_OK && get<uint8_t>(image.scene() + 0x108) == 0);
    CHECK(round.set(0, 0) == VMOD_OK && get<uint8_t>(image.scene() + 0x108) == 0);
}

void foreign_resume_call_is_preserved_and_attachment_is_rejected() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    image.put<uint8_t>(0xB6631, 0x90);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_NOT_SUPPORTED);
    CHECK(get<uint8_t>(image.base + 0xB6631) == 0x90);
    CHECK(get(image.scene()) == image.base + 0x2584EC);
    CHECK(get(image.base + 0x2F10EC) == image.base + 0xB6510);
}

void external_simulation_keeps_native_pause_input_independent_from_physics_hold() {
    Image image; SceneActor actor(image.base); RoundControl round(image.base, actor);
    const auto tick = [&] { reinterpret_cast<void (__thiscall*)(Address, float)>(get(get(image.scene()) + 0x1A0))(image.scene(), .016f); };
    const auto pause = [&] { reinterpret_cast<void (__thiscall*)(Address, Address)>(image.base + 0xB62B0)(image.scene(), 0); };
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART, true) == VMOD_OK && round.held());
    CHECK(get<uint8_t>(image.scene() + 0x108) == 0);
    tick(); CHECK(simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 120);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 0);
    pause(); image.put<uint8_t>(0x2F50D3, 1);
    CHECK(gameplay_pause_active(image.base, image.scene()));
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART, true) == VMOD_OK);
    tick(); CHECK(simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 120);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1);
    pause(); image.put<uint8_t>(0x2F50D3, 0);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD, true) == VMOD_OK);
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART, true) == VMOD_OK && round.held());
    CHECK(get<uint8_t>(image.scene() + 0x108) == 0);
    CHECK(round.set(0, 0) == VMOD_OK && !round.held());
    tick(); CHECK(!simulation_paused && get<uint32_t>(image.scene() + 0x10C) == 121);
    CHECK(round.set(image.scene(), 0, true) == VMOD_OK && round.held());
    pause(); image.put<uint8_t>(0x2F50D3, 1);
    tick(); CHECK(simulation_paused && get<uint8_t>(image.scene() + 0x108) == 1);
    CHECK(round.set(0, 0) == VMOD_OK && !round.held());
    CHECK(get<uint8_t>(image.scene() + 0x108) == 1);
}

void scene_release_reports_and_retries_an_unrestored_call() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    const auto original = get<int32_t>(image.base + 0xB6632);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    const auto owned = get<int32_t>(image.base + 0xB6632);
    CHECK(owned != original);
    image.put<uint8_t>(0xB6631, 0x90);
    CHECK(round.set(0, 0) == VMOD_START_FAILED);
    CHECK(get<uint8_t>(image.base + 0xB6631) == 0x90);
    CHECK(get(image.scene()) == image.base + 0x2584EC && !round.held());
    image.put<uint8_t>(0xB6631, 0xE8);
    CHECK(round.set(0, 0) == VMOD_OK);
    CHECK(get<int32_t>(image.base + 0xB6632) == original);
    CHECK(round.set(0, 0) == VMOD_OK);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART) == VMOD_OK);
}

void authoritative_results_require_unlocked_held_scenes_and_wait_for_pause() {
    Image image;
    SceneActor actor(image.base);
    RoundControl round(image.base, actor);
    const Root root{.scene = image.scene()};
    finished_results = failed_results = 0;
    CHECK(round.present_result(root, VMOD_SCENE_FINISHED, 90) == VMOD_NOT_FOUND);
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    CHECK(round.present_result(root, VMOD_SCENE_FINISHED, 90) == VMOD_NOT_SUPPORTED);
    CHECK(round.set(image.scene(), VMOD_SCENE_HOLD) == VMOD_OK);
    image.put<uint8_t>(0x2F50D3, 1);
    CHECK(round.present_result(root, VMOD_SCENE_FINISHED, 90) == VMOD_LIMIT && !finished_results);
    image.put<uint8_t>(0x2F50D3, 0);
    CHECK(round.present_result(root, VMOD_SCENE_FINISHED, 90) == VMOD_OK && finished_results == 1);
    CHECK(round.terminal() == VMOD_SCENE_FINISHED && round.elapsed() == 90 && get<uint32_t>(image.scene() + 0x10C) == 90);
    CHECK(round.present_result(root, VMOD_SCENE_FINISHED, 91) == VMOD_OK && finished_results == 1 && round.elapsed() == 90);
    CHECK(round.present_result(root, VMOD_SCENE_DEAD, 90) == VMOD_INVALID_ARGUMENT && !failed_results);
    round.clear();
    CHECK(round.set(image.scene(), VMOD_SCENE_HOLD) == VMOD_OK);
    CHECK(round.present_result(root, VMOD_SCENE_DEAD, 60) == VMOD_OK && failed_results == 1);
    CHECK(round.elapsed() == 60);
}

void native_restart_waits_for_owned_simulation_restoration() {
    Image image; SceneActor actor(image.base);
    struct Preparation { RoundControl* round{}; unsigned calls{}; bool ready{}; } preparation;
    RoundControl round(image.base, actor, [](void* context) noexcept {
        auto& state = *static_cast<Preparation*>(context); ++state.calls;
        return state.ready && state.round->clear();
    }, &preparation);
    preparation.round = &round; native_restarts = 0;
    CHECK(round.set(image.scene(), VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD) == VMOD_OK);
    const auto invoke = [&] { reinterpret_cast<void (__thiscall*)(Address)>(get(get(image.scene()) + 0x1BC))(image.scene()); };
    invoke(); CHECK(!preparation.calls && !native_restarts);
    CHECK(round.set(image.scene(), VMOD_SCENE_HOLD) == VMOD_OK);
    invoke(); CHECK(preparation.calls == 1 && !native_restarts && round.held());
    preparation.ready = true; invoke();
    CHECK(preparation.calls == 2 && native_restarts == 1 && get(image.scene()) == image.base + 0x2584EC);
}
}

namespace scene_load {
#define CHECK_SCENE_LOAD(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using namespace vector_platform;
using namespace vector_platform::game;

struct NativeString {
    Address begin;
    Address end;
    Address capacity;
};

Address image_base{};
uint32_t expected_location{};
unsigned location_calls{};
unsigned load_calls{};
unsigned play_calls{};
Address __cdecl locations() { return image_base + 0x2F1C00; }
Address __cdecl create_locations() {
    CHECK_SCENE_LOAD(get<uint8_t>(locations() + 0xCC) == 0);
    *reinterpret_cast<Address*>(image_base + 0x2F1900) = image_base + 0x259BDC;
    ++play_calls;
    return image_base + 0x2F1500;
}
Address __cdecl location_fade(float seconds, Address root) {
    CHECK_SCENE_LOAD(seconds == 1.f && root == image_base + 0x2F1500);
    return image_base + 0x2F1400;
}
std::string expected_level;

Address __cdecl options() { return image_base + 0x2F1000; }
Address __cdecl settings() { return image_base + 0x2F1100; }
Address __cdecl main_game() { return image_base + 0x2F1200; }
Address __cdecl director() { return image_base + 0x2F1300; }

unsigned archive_calls{};
int archive_error{};

int __cdecl register_archive(const char* name) {
    CHECK_SCENE_LOAD(std::string_view(name) == "track_techno_2048.dz");
    ++archive_calls;
    if (archive_error) return archive_error;
    auto& count = *reinterpret_cast<uint32_t*>(image_base + 0x2E622C);
    CHECK_SCENE_LOAD(count < 32);
    *reinterpret_cast<Address*>(image_base + 0x2E61A8 + count * sizeof(Address)) = image_base + 0x2F2200 + count * 16;
    ++count;
    return 0;
}

void __fastcall set_location(Address object, Address, uint32_t location) {
    CHECK_SCENE_LOAD(object == settings() && location == expected_location);
    *reinterpret_cast<uint32_t*>(object + 0x84) = location;
    ++location_calls;
}

void __fastcall make_string(NativeString* value, Address, const char* text, uint32_t) {
    value->begin = reinterpret_cast<Address>(text);
    value->end = value->begin + std::strlen(text);
    value->capacity = value->end + 1;
}

void __fastcall set_track(Address object, Address, NativeString title) {
    CHECK_SCENE_LOAD(object == settings() && location_calls == 1);
    CHECK_SCENE_LOAD(get<uint32_t>(object + 0x84) == expected_location);
    CHECK_SCENE_LOAD(std::string_view(reinterpret_cast<const char*>(title.begin), title.end - title.begin) == expected_level);
}

void __fastcall prepare_game(Address object, Address) { CHECK_SCENE_LOAD(object == main_game()); }

Address __cdecl create_loader(bool loading, int destination) {
    CHECK_SCENE_LOAD(loading && destination == 0);
    CHECK_SCENE_LOAD(get<uint32_t>(settings() + 0x84) == expected_location);
    return image_base + 0x2F1400;
}

void __fastcall change_scene(Address object, Address, Address loader) {
    CHECK_SCENE_LOAD(object == director() && loader == image_base + 0x2F1400);
    ++load_calls;
}

class Image final {
public:
    Image() : base(reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT,
                                                         PAGE_EXECUTE_READWRITE))) {
        CHECK_SCENE_LOAD(base);
        image_base = base;
        jump(0x6BBD0, locations);
        jump(0xD77C0, create_locations);
        jump(0x456A0, location_fade);
        jump(0x11010, options);
        jump(0x4AFE0, settings);
        jump(0x7B9D0, main_game);
        jump(0x22F80, director);
        jump(0x4BDE0, set_location);
        jump(0x1450, make_string);
        jump(0x4BE10, set_track);
        jump(0x7B960, prepare_game);
        jump(0x1D8EAC, register_archive);
        jump(0xD8FE0, create_loader);
        jump(0x229C0, change_scene);
        put(0x2E1668, director());
        put(0x2E2970, main_game());
        put(0x2F1370, base + 0x2F1500);
        put(0x2F1500, base + 0x24A124);
        put(0x2E3944, base + 0x2F1600);
        const auto profiles = base + 0x2F1700;
        put(0x2F1600, std::array<Address, 4>{profiles, profiles + 24, profiles + 24, 0});
        FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(base), 0x300000);
    }

    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    Image(const Image&) = delete;
    Image& operator=(const Image&) = delete;

    template<typename T>
    void put(Address offset, const T& value) {
        std::memcpy(reinterpret_cast<void*>(base + offset), &value, sizeof(value));
    }

    void reset() {
        put<uint32_t>(0x2F1184, 0x10158EE1);
        put<uint8_t>(0x2F104C, 1);
        location_calls = load_calls = 0;
    }

    const Address base;

private:
    template<class Function>
    void jump(Address site, Function function) {
        put<uint8_t>(site, 0xE9);
        put<Address>(site + 1, reinterpret_cast<Address>(function) - (base + site + 5));
    }
};

Command load_command(std::string_view level) {
    Command command{};
    command.kind = CommandKind::load_level;
    CHECK_SCENE_LOAD(level.size() < command.level.size());
    std::memcpy(command.level.data(), level.data(), level.size());
    return command;
}

void direct_load_initializes_native_menu_location(Image& image) {
    constexpr std::array locations{"DOWNTOWN", "CONSTRUCTION", "TECHPARK"};
    for (uint32_t location = 0; location < locations.size(); ++location) {
        expected_location = location;
        for (const auto series : {"STORY", "BONUS"}) {
            expected_level = std::string(locations[location]) + '_' + series + "_01";
            image.reset();
            World world(image.base);
            CHECK_SCENE_LOAD(world.capture(1).has_value());
            CHECK_SCENE_LOAD(world.execute(load_command(expected_level)) == Result::called);
            CHECK_SCENE_LOAD(location_calls == 1 && load_calls == 1);
            CHECK_SCENE_LOAD(get<uint32_t>(settings() + 0x84) == location);
            CHECK_SCENE_LOAD(get<uint8_t>(options() + 0x4C) == 0);
        }
    }
    CHECK_SCENE_LOAD(archive_calls == 1 && get<uint32_t>(image.base + 0x2E622C) == 1);
}

void technology_park_archive_failure_retries_without_entering_a_broken_scene(Image& image) {
    expected_location = 2;
    expected_level = "TECHPARK_STORY_01";
    image.put<uint32_t>(0x2E622C, 32);
    image.reset();
    World cached(image.base); CHECK_SCENE_LOAD(cached.capture(1).has_value());
    CHECK_SCENE_LOAD(cached.execute(load_command(expected_level)) == Result::called && archive_calls == 1);
    image.put(0x2E61A8, std::array<Address, 32>{});
    image.reset();
    World full(image.base); CHECK_SCENE_LOAD(full.capture(1).has_value());
    CHECK_SCENE_LOAD(full.execute(load_command(expected_level)) == Result::failed && !load_calls && archive_calls == 1);
    image.put<uint32_t>(0x2E622C, 0);
    image.reset(); archive_error = 5;
    World failed(image.base); CHECK_SCENE_LOAD(failed.capture(1).has_value());
    CHECK_SCENE_LOAD(failed.execute(load_command(expected_level)) == Result::failed && !load_calls && archive_calls == 2);
    image.reset(); archive_error = 0;
    World recovered(image.base); CHECK_SCENE_LOAD(recovered.capture(1).has_value());
    CHECK_SCENE_LOAD(recovered.execute(load_command(expected_level)) == Result::called && load_calls == 1 && archive_calls == 3);
}

void rejected_load_preserves_native_settings(Image& image) {
    for (const auto level : {"DOWNTOWN_STORY_00", "DOWNTOWN_STORY_12", "DOWNTOWN_BONUS_10",
                             "DOWNTOWN_HUNTER_01", "TECHPARK_STORY_1", "UNKNOWN_STORY_01"}) {
        image.reset();
        World world(image.base);
        CHECK_SCENE_LOAD(world.capture(1).has_value());
        CHECK_SCENE_LOAD(world.execute(load_command(level)) == Result::invalid);
        CHECK_SCENE_LOAD(!location_calls && !load_calls);
        CHECK_SCENE_LOAD(get<uint32_t>(settings() + 0x84) == 0x10158EE1);
        CHECK_SCENE_LOAD(get<uint8_t>(options() + 0x4C) == 1);
    }
    image.reset();
    World world(image.base);
    CHECK_SCENE_LOAD(world.capture(1).has_value());
    image.put<Address>(0x2F1374, 1);
    CHECK_SCENE_LOAD(world.execute(load_command("DOWNTOWN_STORY_01")) == Result::stale);
    CHECK_SCENE_LOAD(!location_calls && !load_calls);
    CHECK_SCENE_LOAD(get<uint32_t>(settings() + 0x84) == 0x10158EE1);
}

void unreadable_pending_scene_cannot_authorize_a_load(Image& image) {
    constexpr Address page = 0x2F6000;
    const auto alternate_director = image.base + page - 0x74;
    image.reset();
    image.put(0x2E1668, alternate_director);
    image.put(page - sizeof(Address), image.base + 0x2F1500);
    image.put<Address>(page, 0);
    World world(image.base);
    CHECK_SCENE_LOAD(world.capture(1).has_value());

    auto* const pending = reinterpret_cast<void*>(image.base + page);
    DWORD original{}, ignored{};
    CHECK_SCENE_LOAD(VirtualProtect(pending, 1, PAGE_NOACCESS, &original));
    CHECK_SCENE_LOAD(!world.capture(2));
    CHECK_SCENE_LOAD(world.execute(load_command("DOWNTOWN_STORY_01")) == Result::stale);
    CHECK_SCENE_LOAD(!location_calls && !load_calls);
    CHECK_SCENE_LOAD(VirtualProtect(pending, 1, original, &ignored));
    CHECK_SCENE_LOAD(world.capture(3).has_value());
    image.put(0x2E1668, director());
}

void install_native_main_menu(Image& image) {
    const auto menu = image.base + 0x2F1900;
    const auto root = image.base + 0x2F1500;
    image.put<Address>(0x2F15A8, image.base + 0x2F1800);
    image.put<Address>(0x2F1814, image.base + 0x2F1830);
    image.put(0x2F1830, std::array<Address, 3>{1, 1, image.base + 0x2F1850});
    image.put<Address>(0x2F1850, menu);
    image.put<Address>(0x2F1900, image.base + 0x25571C);
    image.put<Address>(0x2F19AC, root);
    image.put<uint8_t>(0x2F19D3, 1);
}

void native_return_reuses_a_main_menu_that_is_already_ready(Image& image) {
    install_native_main_menu(image);
    image.put<Address>(0x2F1374, 0);
    World world(image.base);
    CHECK_SCENE_LOAD(world.capture(1)->state == FrameState::menu);
    const auto generation = world.capture(2)->generation;
    world.scene_restarted();
    CHECK_SCENE_LOAD(world.capture(3)->generation == generation + 1);
    CHECK_SCENE_LOAD(world.capture(4)->generation == generation + 1);
    Command command{};
    command.kind = CommandKind::return_to_menu;
    load_calls = 0;
    CHECK_SCENE_LOAD(world.execute(command) == Result::ready && !load_calls);
    image.put<Address>(0x2F1374, 1);
    CHECK_SCENE_LOAD(world.execute(command) == Result::stale && !load_calls);
    image.put<Address>(0x2F1374, 0);
}

void free_roam_opens_native_classic_location_selection(Image& image) {
    install_native_main_menu(image);
    image.put<uint8_t>(0x2F1CCC, 1);
    image.put<Address>(0x2F1374, 0);
    World world(image.base);
    CHECK_SCENE_LOAD(world.capture(1).has_value());
    Command command{};
    command.kind = CommandKind::select_location;
    play_calls = 0;
    CHECK_SCENE_LOAD(world.execute(command) == Result::called && play_calls == 1);
    CHECK_SCENE_LOAD(world.poll(command) == Result::pending);
    CHECK_SCENE_LOAD(world.poll(command) == Result::pending);
    CHECK_SCENE_LOAD(world.poll(command) == Result::ready);
    CHECK_SCENE_LOAD(world.capture(2).has_value());
    CHECK_SCENE_LOAD(world.execute(command) == Result::unsupported && play_calls == 1);
    CHECK_SCENE_LOAD(get<uint8_t>(options() + 0x4C) == 0);
}

void menu_lookup_preserves_visible_parented_nodes_and_partial_lists(Image& image) {
    install_native_main_menu(image);
    image.put<Address>(0x2F1374, 0);
    const auto menu = image.base + 0x2F1900;
    CHECK_SCENE_LOAD(context(image.base).main_menu == menu);
    image.put<uint8_t>(0x2F19D3, 0);
    CHECK_SCENE_LOAD(!context(image.base).main_menu);
    image.put<uint8_t>(0x2F19D3, 1);
    image.put<Address>(0x2F19AC, 0);
    CHECK_SCENE_LOAD(!context(image.base).main_menu);
    image.put<Address>(0x2F19AC, image.base + 0x2F1500);
    image.put(0x2F1830, std::array<Address, 3>{2, 2, image.base + 0x2F5FFC});
    image.put<Address>(0x2F5FFC, menu);
    DWORD original{}, ignored{};
    CHECK_SCENE_LOAD(VirtualProtect(reinterpret_cast<void*>(image.base + 0x2F6000), 0x1000, PAGE_NOACCESS, &original));
    CHECK_SCENE_LOAD(context(image.base).main_menu == menu);
    CHECK_SCENE_LOAD(VirtualProtect(reinterpret_cast<void*>(image.base + 0x2F6000), 0x1000, original, &ignored));
    image.put(0x2F1830, std::array<Address, 3>{65, 65, image.base + 0x2F1850});
    CHECK_SCENE_LOAD(!context(image.base).main_menu);
    install_native_main_menu(image);
}

void measure_context(Image& image) {
    constexpr unsigned iterations = 10000;
    for (const Address count : {Address{1}, Address{64}}) {
        install_native_main_menu(image);
        image.put<Address>(0x2F1374, 0);
        const auto menu = image.base + 0x2F1900;
        const auto items = image.base + 0x2F7000;
        for (Address index = 0; index < count; ++index) {
            const auto offset = 0x2F8000 + index * 0x100;
            const auto node = index + 1 == count ? menu : image.base + offset;
            image.put<Address>(0x2F7000 + index * sizeof(Address), node);
            if (node == menu) continue;
            image.put<Address>(offset, image.base + 0x24A124);
            image.put<Address>(offset + 0xAC, image.base + 0x2F1500);
            image.put<uint8_t>(offset + 0xD3, 1);
        }
        image.put(0x2F1830, std::array<Address, 3>{count, count, items});
        const auto begin = std::chrono::steady_clock::now();
        for (unsigned iteration = 0; iteration < iterations; ++iteration) CHECK_SCENE_LOAD(context(image.base).main_menu == menu);
        std::printf("menu_context_%u %.3f ns\n", static_cast<unsigned>(count),
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() / iterations);
    }
}

void install_playing_pose(Image& image, uint32_t count) {
    const auto scene = image.base + 0x2F9000;
    const auto actor = image.base + 0x2FB000;
    const auto object = image.base + 0x2F4000;
    const auto layer = image.base + 0x2F6000;
    image.put(0x2F1370, scene);
    image.put<Address>(0x2F1374, 0);
    image.put<Address>(0x2E2A8C, main_game());
    image.put(0x2F12EC, scene);
    image.put(0x2E3164, scene);
    image.put<uint8_t>(0x2F12F0, 0);
    image.put<Address>(0x2F9000, image.base + 0x2584EC);
    image.put<Address>(0x2E2970, image.base + 0x2FA000);
    const auto actor_list = image.base + 0x2FD000;
    image.put(0x2FA000, std::array<Address, 3>{actor_list, actor_list + sizeof(Address), actor_list + sizeof(Address)});
    image.put(0x2FD000, actor);
    image.put<Address>(0x2FA020, image.base + 0x2FC000);
    constexpr char level[] = "DOWNTOWN_STORY_01.xml";
    image.put(0x2FD100, level);
    image.put(0x2FC054, NativeString{image.base + 0x2FD100, image.base + 0x2FD100 + sizeof(level) - 1,
                                  image.base + 0x2FD100 + sizeof(level)});
    image.put<Address>(0x2FB000, image.base + 0x256794);
    image.put(0x2FB008, object);
    image.put<uint8_t>(0x2FB027, 1);
    image.put<Address>(0x2FB02C, image.base + 0x2FC400);
    image.put<Address>(0x2FB038, image.base + 0x2FC200);
    image.put<uint8_t>(0x2FC244, 1);
    image.put(0x2FC408, actor);
    constexpr char animation[] = "Run";
    image.put(0x2FD200, animation);
    image.put(0x2FC474, NativeString{image.base + 0x2FD200, image.base + 0x2FD200 + 3, image.base + 0x2FD200 + 4});
    image.put(0x2F4B9C, actor);
    image.put(0x2F4B98, layer);
    image.put<Address>(0x2F6000, image.base + 0x25685C);
    const auto node_list = image.base + 0x2FD300;
    image.put(0x2F4174, std::array<Address, 3>{node_list, node_list + count * sizeof(Address), node_list + count * sizeof(Address)});
    image.put<Address>(0x2F4204, image.base + 0x2FD800);
    image.put(0x2FD800, std::array<double, 2>{123., 234.});
    for (uint32_t index = 0; index < count; ++index) {
        image.put<Address>(0x2FD300 + index * sizeof(Address), image.base + 0x280000 + index * 256);
        image.put(0x280000 + index * 256, std::array<double, 3>{double(index), double(index + 1), double(index + 2)});
    }
}

void captured_pose_reads_current_coordinates_and_rejects_inaccessible_nodes(Image& image) {
    install_playing_pose(image, 42);
    World world(image.base);
    const auto first = world.capture(1);
    CHECK_SCENE_LOAD(first && first->state == FrameState::playing && first->point_count == 42);
    CHECK_SCENE_LOAD(first->points[41][0] == 41.f && first->anchor[0] == 123.f);
    image.put(0x280000, std::array<double, 3>{321., 654., 987.});
    const auto updated = world.capture(2);
    CHECK_SCENE_LOAD(updated && updated->points[0][0] == 321.f);
    DWORD previous{}, ignored{};
    CHECK_SCENE_LOAD(VirtualProtect(reinterpret_cast<void*>(image.base + 0x280000), 4096, PAGE_NOACCESS, &previous));
    CHECK_SCENE_LOAD(!world.capture(3));
    CHECK_SCENE_LOAD(VirtualProtect(reinterpret_cast<void*>(image.base + 0x280000), 4096, previous, &ignored));
    CHECK_SCENE_LOAD(world.capture(4)->points[0][0] == 321.f);
}

void sdk_capture_rebuilds_pose_values_after_failure_and_recovery(Image& image, bool measure) {
    install_playing_pose(image, 42);
    constexpr char player[] = "Player";
    image.put(0x2FD250, player);
    image.put(0x2FC220, NativeString{image.base + 0x2FD250, image.base + 0x2FD256, image.base + 0x2FD257});
    image.put<Address>(0x2F40AC, image.base + 0x2F9000);
    for (uint32_t index = 0; index < 42; ++index) {
        const auto text = index == 41 ? std::string("NPivot") : "N" + std::to_string(index);
        const auto address = image.base + 0x2D0000 + index * 80;
        std::memcpy(reinterpret_cast<void*>(address), text.data(), text.size());
        image.put(0x280040 + index * 256, NativeString{address, address + text.size(), address + text.size() + 1});
    }
    image.put(0x2F6054, std::array<float, 6>{1, 0, 0, 1, 0, 0});
    image.put<Address>(0x2F60AC, image.base + 0x2F9000);
    image.put(0x2F9054, std::array<float, 6>{1, 0, 0, 1, 0, 0});
    image.put(0x2F1390, std::array<float, 2>{800, 600});
    image.put<uint32_t>(0x2F910C, 10);
    image.put<Address>(0x2F6108, image.base + 0x2FD900);
    image.put(0x2FD900, std::array<Address, 3>{image.base + 0x2FD940, image.base + 0x2FD944, image.base + 0x2FD944});
    image.put<Address>(0x2FD940, image.base + 0x2FD980);
    image.put(0x2FD980, std::array<Address, 3>{image.base + 0x280000, image.base + 0x280100, image.base + 0x282900});
    World world(image.base);
    SceneCapture capture(image.base);
    auto snapshot = world.capture(1);
    CHECK_SCENE_LOAD(snapshot);
    capture.capture(*snapshot, context(image.base), 1., 0, 0);
    vmod_scene_frame frame{};
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 42 && frame.anchor[0] == 41.f);
    const auto revision = frame.mesh_revision;
    image.put<uint8_t>(0x2F9108, 1);
    capture.capture(*snapshot, context(image.base), 1.1, 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.state == VMOD_SCENE_PAUSED
        && frame.point_count == 42 && frame.mesh_revision == revision);
    capture.capture(*snapshot, context(image.base), 1.2, 0, 0, false);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.state == VMOD_SCENE_PLAYING);
    capture.capture(*snapshot, context(image.base), 1.3, VMOD_SCENE_FINISHED, 10);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.state == VMOD_SCENE_FINISHED);
    image.put<uint8_t>(0x2F9108, 0);
    capture.capture(*snapshot, context(image.base), 1.4, 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.state == VMOD_SCENE_PLAYING);
    image.put(0x280000, std::array<double, 3>{222., 333., 444.});
    snapshot = world.capture(2);
    CHECK_SCENE_LOAD(snapshot);
    capture.capture(*snapshot, context(image.base), 2., 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.points[0][0] == 222.f && frame.mesh_revision == revision);
    DWORD previous{}, ignored{};
    CHECK_SCENE_LOAD(VirtualProtect(reinterpret_cast<void*>(image.base + 0x280000), 4096, PAGE_NOACCESS, &previous));
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 3., 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 0);
    CHECK_SCENE_LOAD(VirtualProtect(reinterpret_cast<void*>(image.base + 0x280000), 4096, previous, &ignored));
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 4., 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 42 && frame.points[0][0] == 222.f);
    constexpr std::array extra_names{"MacroNode209", "MacroNode211", "Scarf-MacroNode194", "COM", "Camera", "DetectorH", "DetectorV"};
    for (size_t index = 0; index < extra_names.size(); ++index) {
        const auto point = 42 + index;
        const auto node = image.base + 0x280000 + point * 256;
        const auto address = image.base + 0x2D0000 + point * 80;
        const auto name = std::string_view(extra_names[index]);
        std::memcpy(reinterpret_cast<void*>(address), name.data(), name.size());
        image.put(0x2FD300 + point * sizeof(Address), node);
        image.put(0x280040 + point * 256, NativeString{address, address + name.size(), address + name.size() + 1});
        image.put(0x280000 + point * 256, std::array<double, 3>{double(point), double(point + 1), double(point + 2)});
    }
    const auto node_list = image.base + 0x2FD300;
    const auto node_end = node_list + (42 + extra_names.size()) * sizeof(Address);
    image.put(0x2F4174, std::array<Address, 3>{node_list, node_end, node_end});
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 5., 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 49 && frame.mesh_revision != revision);
    const auto outfit_revision = frame.mesh_revision;
    auto mesh = std::make_unique<vmod_scene_mesh>();
    CHECK_SCENE_LOAD(capture.read_mesh(outfit_revision, *mesh) == VMOD_OK);
    for (size_t index = 0; index < extra_names.size(); ++index) {
        CHECK_SCENE_LOAD(std::string_view(mesh->names[42 + index]) == extra_names[index]);
        CHECK_SCENE_LOAD(frame.points[42 + index][0] == float(42 + index));
    }
    const auto original_name = get<NativeString>(image.base + 0x282A40);
    image.put(0x282A40, get<NativeString>(image.base + 0x280040));
    image.put(0x2F4174, std::array<Address, 3>{node_list, node_end, node_end + sizeof(Address)});
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 5.1, 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 0);
    CHECK_SCENE_LOAD(capture.failure_reason() == "node_name_duplicate");
    image.put(0x282A40, original_name);
    image.put(0x2F4174, std::array<Address, 3>{node_list, node_end, node_end});
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 5.2, 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 49);
    CHECK_SCENE_LOAD(capture.failure_reason() == "none");
    const auto recovered_revision = frame.mesh_revision;
    image.put(0x282A00, std::array<double, 3>{333., 444., 555.});
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 6., VMOD_SCENE_DEAD, 10);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 49
        && frame.mesh_revision == recovered_revision && frame.points[42][0] == 333.f);
    image.put(0x2F4174, std::array<Address, 3>{node_list, node_list + 42 * sizeof(Address), node_end});
    ++snapshot->sequence;
    capture.capture(*snapshot, context(image.base), 7., 0, 0);
    CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 42 && frame.mesh_revision != outfit_revision);
    if (measure) {
        constexpr unsigned iterations = 10000;
        const auto begin = std::chrono::steady_clock::now();
        for (unsigned iteration = 0; iteration < iterations; ++iteration) {
            ++snapshot->sequence;
            capture.capture(*snapshot, context(image.base), 4., 0, 0);
            CHECK_SCENE_LOAD(capture.read_frame(frame) == VMOD_OK && frame.point_count == 42 && frame.points[0][0] == 222.f);
        }
        std::printf("sdk_pose_capture_42 %.3f ns\n",
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() / iterations);
    }
}

void measure_world_pose(Image& image) {
    constexpr unsigned iterations = 10000;
    for (const uint32_t count : {42u, 128u}) {
        install_playing_pose(image, count);
        World world(image.base);
        const auto begin = std::chrono::steady_clock::now();
        for (unsigned iteration = 0; iteration < iterations; ++iteration) {
            const auto frame = world.capture(iteration + 1);
            CHECK_SCENE_LOAD(frame && frame->point_count == count && frame->points[count - 1][0] == float(count - 1));
        }
        std::printf("world_pose_%u %.3f ns\n", count,
            std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - begin).count() / iterations);
    }
}

}

int run(int argc, char** argv) {
    const bool measure = argc == 2 && std::string_view(argv[1]) == "--measure";
    Image image;
    direct_load_initializes_native_menu_location(image);
    technology_park_archive_failure_retries_without_entering_a_broken_scene(image);
    rejected_load_preserves_native_settings(image);
    unreadable_pending_scene_cannot_authorize_a_load(image);
    native_return_reuses_a_main_menu_that_is_already_ready(image);
    free_roam_opens_native_classic_location_selection(image);
    Root result_view{};
    result_view.root = image.base + 0x2FE000;
    image.put(0x2FE000, image.base + 0x24BE0C);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 4);
    result_view.menu_fading = true;
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 0);
    result_view.menu_fading = false;
    image.put(0x2FE000, image.base + 0x24A124);
    image.put(0x2FE0A8, image.base + 0x2FE100);
    image.put(0x2FE114, image.base + 0x2FE140);
    image.put(0x2FE140, std::array<Address, 3>{1, 1, image.base + 0x2FE160});
    image.put(0x2FE160, image.base + 0x2FE200);
    image.put(0x2FE200, image.base + 0x24BE0C);
    image.put(0x2FE2AC, result_view.root);
    image.put<uint8_t>(0x2FE2D3, 1);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 4);
    image.put<uint8_t>(0x2FE2D3, 0);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 0);
    result_view.scene = image.base + 0x2FE400;
    image.put(0x2FE400, image.base + 0x2584EC);
    image.put(0x2FE5B0, image.base + 0x2FE600);
    image.put(0x2FE6AC, result_view.scene);
    image.put<uint8_t>(0x2FE6D3, 1);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 5);
    image.put(0x2FE6A8, image.base + 0x2FE700);
    image.put(0x2FE714, image.base + 0x2FE740);
    image.put(0x2FE740, std::array<Address, 3>{1, 1, image.base + 0x2FE760});
    image.put(0x2FE760, image.base + 0x2FE800);
    image.put(0x2FE800, image.base + 0x255DF4);
    image.put(0x2FE8AC, image.base + 0x2FE600);
    image.put<uint8_t>(0x2FE8D3, 1);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 6);
    image.put<uint8_t>(0x2FE6D3, 0);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 0);
    image.put(0x2FE200, image.base + 0x258CAC);
    image.put<uint8_t>(0x2FE2D3, 1);
    CHECK_SCENE_LOAD(debug_selection_screen(image.base, result_view) == 7);
    menu_lookup_preserves_visible_parented_nodes_and_partial_lists(image);
    if (measure) measure_context(image);
    captured_pose_reads_current_coordinates_and_rejects_inaccessible_nodes(image);
    sdk_capture_rebuilds_pose_values_after_failure_and_recovery(image, measure);
    if (measure) measure_world_pose(image);
    return 0;
}
}

int main(int argc, char** argv) {
    const auto scene_load_result = scene_load::run(argc, argv);
    restart_buttons_do_not_pause_or_begin_a_restart_during_a_match();
    unsupported_restart_buttons_leave_the_scene_unmodified();
    native_finish_remains_available_while_restart_is_locked();
    running_control_preserves_native_pause_and_release_unholds_the_countdown();
    competitive_pause_menu_keeps_simulation_running_and_preserves_shared_hold();
    competitive_resume_skips_the_local_counter_and_restores_its_original_call();
    foreign_resume_call_is_preserved_and_attachment_is_rejected();
    free_roam_pause_tracks_the_owned_native_resume_countdown();
    free_roam_hold_preserves_native_pause_input_and_pauses_only_the_physics_update();
    external_simulation_keeps_native_pause_input_independent_from_physics_hold();
    scene_release_reports_and_retries_an_unrestored_call();
    authoritative_results_require_unlocked_held_scenes_and_wait_for_pause();
    native_restart_waits_for_owned_simulation_restoration();
    return scene_load_result;
}