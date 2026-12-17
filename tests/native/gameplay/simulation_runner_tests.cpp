#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "simulation/game_simulation_runners.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <stdexcept>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

namespace vector_platform::game {
bool read(Address address, void* data, size_t size) noexcept {
    SIZE_T copied{};
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &copied) && copied == size;
}
bool is_track_scene(Address image, Address scene) noexcept { return get(scene) == image + 0x2584EC; }
}

using namespace vector_platform::game;

namespace {

template<class Value> void store(Address address, const Value& value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

unsigned collections{}, moves{};
unsigned pickup_animations{};
void __fastcall animate_pickup(Address, void*) { ++pickup_animations; }
void __fastcall reset_pickup(Address, void*) {}
unsigned tricks{};
Address trick_image{};
unsigned trick_presentations{};
unsigned trick_entries{}, trick_exits{};
void __fastcall enter_trick(Address area, void*, Address actor) {
    CHECK(actor); ++trick_entries; store(trick_image + 0x2E110C, area);
}
void __fastcall leave_trick(Address, void*, Address actor) {
    CHECK(actor); ++trick_exits; store<Address>(trick_image + 0x2E110C, 0);
}
unsigned effect_starts{}, effect_updates{}, effect_resets{}, sounds{};
void __fastcall start_effect(Address object, void*) { ++effect_starts; store<uint32_t>(object + 0x100, 0); }
uint32_t __fastcall update_effect(Address object, void*) {
    ++effect_updates;
    const auto age = get<uint32_t>(object + 0x100) + 1; store(object + 0x100, age);
    return age >= 4 ? 0x101u : 0x100u;
}
void __fastcall reset_effect(Address, void*) { ++effect_resets; }
void __fastcall start_particle(Address object, void*, Address source) { CHECK(source); start_effect(object, nullptr); }
Address __cdecl audio() { return 1; }
int __fastcall sound(Address instance, void*, const char* name, bool loop) {
    CHECK(instance == 1 && std::strcmp(name, "step1.wav") == 0 && !loop); ++sounds; return 0;
}
void __fastcall collect_trick(Address actor, void*, Address area) {
    const auto end = get(actor + 0x64);
    CHECK(end < get(actor + 0x68));
    store(end, area); store(actor + 0x64, end + sizeof(Address)); ++tricks;
}
void __cdecl present_trick(Address actor) {
    ++trick_presentations;
    collect_trick(actor, nullptr, get(trick_image + 0x2E110C));
}
void __fastcall move_runner(Address runner, void*, const double* delta) {
    store(runner + 0x18, get<double>(runner + 0x18) + delta[0]);
    store(runner + 0x20, get<double>(runner + 0x20) + delta[1]);
    ++moves;
}
void __fastcall set_visible(Address node, void*, uint32_t visible) { store<uint8_t>(node + 0xD3, static_cast<uint8_t>(visible)); }
void __fastcall set_color(Address runner, void*, float r, float g, float b, float a) {
    store(runner + 0xB8, std::array{r, g, b, a});
}
void __fastcall collect(Address item, void*, Address actor) {
    const auto list = get(actor + 0x44);
    const auto end = get(actor + 0x48);
    CHECK(end < get(actor + 0x4C));
    store(end, item); store(actor + 0x48, end + sizeof(Address));
    CHECK(get(list) == item); ++collections;
}

struct Image {
    Address base = reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x500000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    Address cursor = base + 0x300000;
    Address metadata = base + 0x2D0000;
    Image() { CHECK(base); }
    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    Address object(size_t bytes = 0x400) { const auto result = cursor; cursor += bytes + 32; return result; }
    void type(Address table, std::string_view name) {
        const auto locator = metadata, descriptor = metadata + 0x40; metadata += 0x200;
        store(table - 4, locator); store(locator + 12, descriptor);
        std::memcpy(reinterpret_cast<void*>(descriptor + 8), name.data(), name.size());
        store(table + 0x14, reinterpret_cast<Address>(move_runner));
    }
    void list(Address field, std::initializer_list<Address> entries) {
        const auto first = object(entries.size() * sizeof(Address));
        std::memcpy(reinterpret_cast<void*>(first), entries.begin(), entries.size() * sizeof(Address));
        store(field, std::array{first, first + entries.size() * sizeof(Address), first + entries.size() * sizeof(Address)});
    }
    void jump(Address offset, Address target) {
        store<uint8_t>(base + offset, 0xB8); store(base + offset + 1, target);
        store(base + offset + 5, std::array<uint8_t, 2>{0xFF, 0xE0});
    }
};

void projections_validate_ownership_restore_visuals_and_commit_rewards_once() {
    Image image;
    const auto scene = image.object(), manager = image.object(), level = image.object(), actor = image.object();
    const auto visual = image.object(), item = image.object(), visual_node = image.object(), item_node = image.object();
    const auto visual_table = image.base + 0x25CA18, item_table = image.base + 0x254CA8, node_table = image.base + 0x2486FC;
    image.type(visual_table, ".?AVVisualRunner@@"); image.type(item_table, ".?AVItemScoreRunner@@");
    store(item_table + 4, reinterpret_cast<Address>(reset_pickup));
    store(item_table + 0x30, reinterpret_cast<Address>(animate_pickup));
    store(item_table + 0x34, reinterpret_cast<Address>(collect)); store(node_table + 0x68, reinterpret_cast<Address>(set_visible));
    store(scene, image.base + 0x2584EC); store(manager + 0x20, level);
    store(actor, image.base + 0x256794);
    const auto rewards = image.object(); store(actor + 0x44, std::array{rewards, rewards, rewards + 8});
    store(visual, visual_table); store(item, item_table); store(visual + 0x80, visual_node); store(item + 0xA0, item_node);
    store(visual_node, node_table); store(item_node, node_table);
    store<uint8_t>(visual_node + 0xD3, 1); store<uint8_t>(item_node + 0xD3, 1);
    store(visual + 0x18, std::array{10., 20.}); store(item + 0x18, std::array{30., 40.});
    store(visual + 0xB8, std::array{255.f, 255.f, 255.f, 255.f});
    image.list(level + 0x38, {visual, item});
    store<uint8_t>(image.base + 0x114320, 0xB8);
    store(image.base + 0x114321, reinterpret_cast<Address>(set_color));
    store(image.base + 0x114325, std::array<uint8_t, 2>{0xFF, 0xE0});
    const Root root{.scene = scene, .manager = manager};
    SimulatedRunners runners(image.base);
    vmod_simulation_runner identity{};
    CHECK(runners.entity(root, 5, 0, identity) == VMOD_OK && identity.kind == VMOD_SIMULATION_IMAGE && identity.position[0] == 10);
    CHECK(runners.entity(root, 5, 1, identity) == VMOD_OK && identity.kind == VMOD_SIMULATION_ITEM);
    CHECK(runners.entity(root, 5, 2, identity) == VMOD_NOT_FOUND);
    std::array poses{vmod_simulation_runner_pose{1, VMOD_SIMULATION_RUNNER_VISIBLE, {50, 60}, {1, .5f, 0, 1}},
        vmod_simulation_runner_pose{2, VMOD_SIMULATION_ITEM_CONFIRMED, {30, 40}, {1, 1, 1, 1}}};
    CHECK(runners.validate(root, 5, poses, 0) == VMOD_NOT_SUPPORTED && moves == 0);
    CHECK(runners.validate(root, 5, poses, actor) == VMOD_OK);
    poses[1].flags = VMOD_SIMULATION_ITEM_PREDICTED;
    CHECK(runners.validate(root, 5, poses, 0) == VMOD_OK);
    runners.apply(poses, 0);
    CHECK(collections == 0 && pickup_animations == 1 && get<uint8_t>(item_node + 0xD3) == 1);
    store<uint8_t>(item_node + 0xD3, 0);
    runners.apply(poses, 0);
    CHECK(pickup_animations == 1 && get<uint8_t>(item_node + 0xD3) == 0);
    poses[1].flags = VMOD_SIMULATION_RUNNER_VISIBLE;
    runners.apply(poses, 0);
    CHECK(collections == 0 && get<uint8_t>(item_node + 0xD3) == 1);
    poses[1].flags = VMOD_SIMULATION_ITEM_PREDICTED;
    runners.apply(poses, 0);
    CHECK(collections == 0 && pickup_animations == 2);
    store<uint8_t>(item_node + 0xD3, 0);
    poses[1].flags |= VMOD_SIMULATION_ITEM_CONFIRMED;
    runners.apply(poses, actor);
    CHECK(get<double>(visual + 0x18) == 50 && get<float>(visual + 0xBC) == 127.5f);
    CHECK(get<uint8_t>(item_node + 0xD3) == 0 && collections == 1);
    runners.apply(poses, actor); CHECK(collections == 1 && moves == 1);
    CHECK(runners.clear(root));
    CHECK(get<double>(visual + 0x18) == 10 && get<float>(visual + 0xBC) == 255 && get<uint8_t>(item_node + 0xD3) == 1);
    CHECK(runners.entity(root, 5, 0, identity) == VMOD_OK && runners.validate(root, 5, poses, actor) == VMOD_OK);
    runners.apply(poses, actor); CHECK(collections == 1 && pickup_animations == 2);
    const auto replacement = image.object(); store(replacement, visual_table); store(replacement + 0x18, 123.);
    store(get(level + 0x38), replacement);
    CHECK(runners.validate(root, 5, poses, actor) == VMOD_NOT_FOUND);
    CHECK(runners.clear(root) && get<double>(replacement + 0x18) == 123.);
}

void confirmed_tricks_present_once_and_survive_rebinding() {
    Image image;
    const auto scene = image.object(), manager = image.object(), level = image.object(), actor = image.object(), area = image.object();
    const auto table = image.base + 0x246954;
    image.type(table, ".?AVAreaTrickRunner@@");
    store(table + 0x38, reinterpret_cast<Address>(enter_trick));
    store(table + 0x3C, reinterpret_cast<Address>(leave_trick));
    store(scene, image.base + 0x2584EC); store(manager + 0x20, level); store(actor, image.base + 0x256794); store(area, table);
    const auto rewards = image.object(); store(actor + 0x60, std::array{rewards, rewards, rewards + 8});
    image.list(level + 0x38, {area});
    store<uint8_t>(image.base + 0x90240, 0xB8); store(image.base + 0x90241, reinterpret_cast<Address>(collect_trick));
    store(image.base + 0x90245, std::array<uint8_t, 2>{0xFF, 0xE0});
    image.jump(0x13D40, reinterpret_cast<Address>(present_trick));
    trick_image = image.base; trick_presentations = 0;
    store<Address>(image.base + 0x2E110C, 123);
    const Root root{.scene = scene, .manager = manager};
    SimulatedRunners runners(image.base);
    std::array poses{vmod_simulation_runner_pose{1, VMOD_SIMULATION_ITEM_CONFIRMED, {10, 0}, {1, 1, 1, 1}}};
    CHECK(runners.validate(root, 9, poses, actor) == VMOD_NOT_SUPPORTED);
    poses[0].flags = VMOD_SIMULATION_TRICK_ACTIVE;
    CHECK(runners.validate(root, 9, poses, 0) == VMOD_NOT_FOUND);
    CHECK(runners.validate(root, 9, poses, actor) == VMOD_OK);
    runners.apply(poses, actor); runners.apply(poses, actor);
    CHECK(trick_entries == 1 && get(image.base + 0x2E110C) == area);
    poses[0].flags = 0;
    CHECK(runners.validate(root, 9, poses, 0) == VMOD_NOT_FOUND);
    runners.apply(poses, actor);
    CHECK(trick_exits == 1 && get(image.base + 0x2E110C) == 0);
    store<Address>(image.base + 0x2E110C, 123);
    poses[0].flags = VMOD_SIMULATION_TRICK_CONFIRMED;
    CHECK(runners.validate(root, 9, poses, actor) == VMOD_OK);
    tricks = 0; runners.apply(poses, actor); runners.apply(poses, actor);
    CHECK(tricks == 1 && trick_presentations == 1 && get(image.base + 0x2E110C) == 123);
    CHECK(runners.clear(root) && get<double>(area + 0x18) == 0);
    CHECK(runners.validate(root, 9, poses, actor) == VMOD_OK); runners.apply(poses, actor);
    CHECK(tricks == 1 && trick_presentations == 1 && runners.clear(root));
}

void model_runner_positions_do_not_translate_the_already_projected_nodes() {
    Image image;
    const auto scene = image.object(), manager = image.object(), level = image.object(), model_runner = image.object();
    const auto table = image.base + 0x256CF8;
    image.type(table, ".?AVModelPrimitiveAN@@");
    store(scene, image.base + 0x2584EC); store(manager + 0x20, level); store(model_runner, table);
    image.list(level + 0x38, {model_runner});
    const Root root{.scene = scene, .manager = manager};
    SimulatedRunners runners(image.base);
    vmod_simulation_runner identity{};
    CHECK(runners.entity(root, 3, 0, identity) == VMOD_OK);
    const std::array poses{vmod_simulation_runner_pose{1, VMOD_SIMULATION_RUNNER_VISIBLE, {100, 200}, {1, 1, 1, 1}}};
    CHECK(runners.validate(root, 3, poses, 0) == VMOD_OK);
    moves = 0;
    runners.apply(poses, 0);
    CHECK(get<double>(model_runner + 0x18) == 100 && get<double>(model_runner + 0x20) == 200 && moves == 0);
    CHECK(runners.clear(root) && get<double>(model_runner + 0x18) == 0 && moves == 0);
}

void native_effects_advance_by_authoritative_age_without_repeated_starts_or_audio() {
    Image image;
    const auto scene = image.object(), manager = image.object(), level = image.object(), animation = image.object(), particle = image.object();
    const auto animation_table = image.base + 0x246434, particle_table = image.base + 0x2574CC;
    image.type(animation_table, ".?AVAnimationRunner@@"); image.type(particle_table, ".?AVParticleRunner@@");
    for (const auto table : {animation_table, particle_table}) {
        store(table + 4, reinterpret_cast<Address>(reset_effect)); store(table + 8, reinterpret_cast<Address>(update_effect));
        store(table + 0x2C, reinterpret_cast<Address>(start_effect));
    }
    store(scene, image.base + 0x2584EC); store(manager + 0x20, level); store(animation, animation_table); store(particle, particle_table);
    image.list(level + 0x38, {animation, particle});
    image.jump(0xA23D0, reinterpret_cast<Address>(start_particle)); image.jump(0xCE040, reinterpret_cast<Address>(audio));
    image.jump(0xCDA50, reinterpret_cast<Address>(sound));
    const Root root{.scene = scene, .manager = manager};
    SimulatedRunners runners(image.base); vmod_simulation_runner identity{};
    CHECK(runners.entity(root, 3, 0, identity) == VMOD_OK);
    std::array effects{vmod_simulation_effect{1, 1, 2, {}}, vmod_simulation_effect{2, 2, 1, {}}, vmod_simulation_effect{3, 0, 0, "step1.wav"}};
    CHECK(runners.validate_effects(effects, 0) == VMOD_NOT_FOUND);
    CHECK(runners.validate_effects(effects, animation) == VMOD_OK);
    effect_starts = effect_updates = effect_resets = sounds = 0;
    runners.effects(effects, animation); CHECK(effect_starts == 2 && effect_updates == 3 && sounds == 1);
    runners.effects(effects, animation); CHECK(effect_starts == 2 && effect_updates == 3 && sounds == 1);
    effects[0].age_ticks = effects[1].age_ticks = 100;
    runners.effects(effects, animation); CHECK(effect_updates == 8 && effect_starts == 2);
    effects[2].sequence = 4; effects[2].age_ticks = 16;
    runners.effects(effects, animation); CHECK(sounds == 1);
    effects[2].sequence = 5; effects[2].age_ticks = 0; store<uint8_t>(image.base + 0x2E3364, 1);
    runners.effects(effects, animation); CHECK(sounds == 1);
    store<uint8_t>(image.base + 0x2E3364, 0); runners.effects(effects, animation); CHECK(sounds == 1);
    effects[2].sequence = 6; runners.effects(effects, animation); CHECK(sounds == 2);
    CHECK(runners.clear(root) && effect_resets == 2);

    auto menu = root;
    menu.root = image.object();
    CHECK(runners.entity(root, 4, 0, identity) == VMOD_OK);
    runners.effects(effects, animation);
    CHECK(runners.clear(menu) && effect_resets == 2);
    CHECK(runners.entity(root, 5, 0, identity) == VMOD_OK);
    runners.effects(effects, animation);
    store<Address>(scene, 0);
    CHECK(runners.clear(root) && effect_resets == 2);
}

}

int main() {
    projections_validate_ownership_restore_visuals_and_commit_rewards_once();
    confirmed_tricks_present_once_and_survive_rebinding();
    model_runner_positions_do_not_translate_the_already_projected_nodes();
    native_effects_advance_by_authoritative_age_without_repeated_starts_or_audio();
}