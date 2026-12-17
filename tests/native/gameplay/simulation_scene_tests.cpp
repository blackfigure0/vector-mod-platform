#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "simulation/game_simulation.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <limits>
#include <string_view>
#include <string>
#include <algorithm>
#include <chrono>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

namespace vector_platform::game {
uint64_t pose_test_reads{};
bool read(Address address, void* data, size_t size) noexcept {
    ++pose_test_reads;
    SIZE_T copied{};
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &copied) && copied == size;
}
bool is_track_scene(Address image, Address scene) noexcept { return get(scene) == image + 0x2584EC; }
}

using namespace vector_platform::game;

namespace {
bool benchmark_pose{};
uint32_t pose_points = 120;

template<class Value> void store(Address address, const Value& value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

void jump(Address site, Address target) {
    const std::array<uint8_t, 1> move{0xB8}; store(site, move);
    store(site + 1, static_cast<uint32_t>(target));
    const std::array<uint8_t, 2> transfer{0xFF, 0xE0}; store(site + 5, transfer);
}

void __fastcall set_scale(Address node, void*, float scale) { store(node + 0x20, scale); }
void __fastcall set_zoom(Address wrapper, void*, float zoom, uint32_t) {
    store(wrapper + 4, zoom);
    set_scale(get(wrapper + 0x18), nullptr, zoom);
}

void __fastcall set_model_visible(Address model, void*, uint32_t visible) {
    for (const auto offset : {0xB90, 0xB94, 0xB98}) store<uint8_t>(get(model + offset) + 0xD3, static_cast<uint8_t>(visible));
}

struct Image {
    Address base = reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x500000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    Address cursor = base + 0x300000;
    Image() { CHECK(base); }
    ~Image() { VirtualFree(reinterpret_cast<void*>(base), 0, MEM_RELEASE); }
    Address object(size_t bytes = 0xC00) { const auto result = cursor; cursor += bytes + 32; return result; }
    void text(Address field, std::string_view value) {
        const auto text = object(value.size());
        std::memcpy(reinterpret_cast<void*>(text), value.data(), value.size());
        store(field, std::array<Address, 3>{text, text + value.size(), text + value.size()});
    }
    void list(Address field, std::initializer_list<Address> values) {
        const auto data = object(values.size() * sizeof(Address));
        std::memcpy(reinterpret_cast<void*>(data), values.begin(), values.size() * sizeof(Address));
        store(field, std::array<Address, 3>{data, data + values.size() * sizeof(Address), data + values.size() * sizeof(Address)});
    }
    Address node(std::string_view name, double x) {
        const auto result = object(0x100);
        text(result + 0x40, name);
        store(result, std::array<double, 6>{x, 20, 30, x - 1, 19, 29});
        return result;
    }
};

void complete_models_are_applied_together_and_restored() {
    Image image;
    const auto scene = image.object(), manager = image.object(), camera = image.object(), level = image.object();
    const auto human = image.object(), primitive = image.object(), human_model = image.object(), primitive_model = image.object();
    const auto human_profile = image.object(), layer = image.object(), render = image.object(), render_table = image.object();
    const auto pivot = image.node("NPivot", 1), center = image.node("COM", 2), prop_pivot = image.node("NPivot", 3);
    store(scene, image.base + 0x2584EC); store(scene + 0x11C, camera); store<uint32_t>(scene + 0x10C, 17);
    store(camera + 0x10, std::array<double, 3>{5, 6, 7});
    image.list(manager, {human}); store(manager + 0x20, level); image.list(level + 0x94, {primitive});
    image.list(level + 0x38, {image.object(), primitive + 0x28});
    image.list(manager + 0x14, {image.object()}); image.list(camera, {layer});
    store(human, image.base + 0x256794); store(human + 8, human_model); store(human + 0x38, human_profile);
    image.text(human_profile + 0x20, "Player");
    store(primitive, image.base + 0x256CD0); store(primitive + 8, primitive_model);
    for (const auto model : {human_model, primitive_model}) { store(model, image.base + 0x256A3C); store<uint8_t>(model + 0xD3, 1); }
    for (const auto model : {human_model, primitive_model}) {
        for (const auto offset : {0xB90, 0xB94, 0xB98}) {
            const auto part = image.object(); store(model + offset, part);
            store(part, image.base + (offset == 0xB98 ? 0x25685C : 0x2486FC));
            store<uint8_t>(part + 0xD3, model == primitive_model && offset != 0xB94 ? 1 : 0);
        }
    }
    image.list(human_model + 0x174, {pivot, center}); image.list(primitive_model + 0x174, {prop_pivot});
    store(layer + 0x18, render); store(layer + 4, .75f); store(render, render_table); store(render + 0x20, .75f);
    store(render_table + 0x34, reinterpret_cast<Address>(set_scale));
    for (const auto offset : {0x96BD0, 0x93BF0, 0x46F30, 0x111D40}) store<uint8_t>(image.base + offset, 0xC3);
    jump(image.base + 0x1194F0, reinterpret_cast<Address>(set_zoom));
    jump(image.base + 0x972F0, reinterpret_cast<Address>(set_model_visible));
    const Root root{.scene = scene, .manager = manager};
    SimulatedScene simulation(image.base);
    auto entity = std::make_unique<vmod_simulation_entity>();
    CHECK(simulation.entity(root, 5, 0, *entity) == VMOD_OK);
    CHECK(entity->generation == 5 && entity->id == 1 && entity->kind == VMOD_SIMULATION_HUMAN);
    CHECK(std::string_view(entity->name) == "Player" && entity->point_count == 2);
    CHECK(simulation.entity(root, 5, 1, *entity) == VMOD_OK && entity->kind == VMOD_SIMULATION_ANIMATED_PRIMITIVE);
    CHECK(simulation.entity(root, 5, 2, *entity) == VMOD_NOT_FOUND);
    uint32_t runner{};
    CHECK(simulation.model_runner(root, 5, 1, runner) == VMOD_NOT_FOUND);
    CHECK(simulation.model_runner(root, 5, 2, runner) == VMOD_OK && runner == 2);
    CHECK(simulation.model_runner(root, 5, 3, runner) == VMOD_NOT_FOUND);
    store(prop_pivot, std::array<double, 3>{9000, 8000, 7000});
    CHECK(simulation.model_runner(root, 5, 2, runner) == VMOD_OK && runner == 2);
    store(prop_pivot, std::array<double, 3>{3, 20, 30});
    char names[2][65]{"COM", "NPivot"};
    float points[2][3]{{200, 201, 202}, {100, 101, 102}}, before[2][3]{{190, 191, 192}, {90, 91, 92}};
    char prop_names[1][65]{"NPivot"};
    float prop_points[1][3]{{300, 301, 302}}, prop_before[1][3]{{290, 291, 292}};
    std::array poses{vmod_simulation_pose{1, 2, names, points, before, 1}, vmod_simulation_pose{2, 1, prop_names, prop_points, prop_before, 0}};
    vmod_simulation_scene frame{};
    frame.size = sizeof(frame); frame.generation = 5; frame.sequence = 20; frame.elapsed_ticks = 120;
    frame.model_count = 2; frame.models = poses.data(); frame.state = VMOD_SCENE_PLAYING; frame.zoom = .5f;
    frame.camera[0] = 1000; frame.camera[1] = 2000; std::memcpy(frame.animation, "RunForward", 11);
    prop_names[0][0] = 'X';
    CHECK(simulation.apply(root, 5, frame) == VMOD_NOT_SUPPORTED && !simulation.active());
    CHECK(get<double>(pivot) == 1 && get<uint32_t>(scene + 0x10C) == 17);
    for (const auto offset : {0xB90, 0xB94, 0xB98}) CHECK(get<uint8_t>(get(human_model + offset) + 0xD3) == 0);
    prop_names[0][0] = 'N';
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK && simulation.active());
    CHECK(get<double>(pivot) == 100 && get<double>(center) == 200 && get<double>(prop_pivot) == 300);
    CHECK(get<double>(pivot + 0x18) == 90 && get<uint8_t>(primitive_model + 0xD3) == 0);
    CHECK(get<double>(camera + 0x10) == 1000 && get<uint32_t>(scene + 0x10C) == 120 && get<float>(render + 0x20) == .5f);
    for (const auto offset : {0xB90, 0xB94, 0xB98}) {
        CHECK(get<uint8_t>(get(human_model + offset) + 0xD3) == 1);
        CHECK(get<uint8_t>(get(primitive_model + offset) + 0xD3) == 0);
    }
    poses[0].visible = 0; ++frame.sequence;
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK && get<uint8_t>(human_model + 0xD3) == 0);
    for (const auto offset : {0xB90, 0xB94, 0xB98}) CHECK(get<uint8_t>(get(human_model + offset) + 0xD3) == 0);
    poses[0].visible = 1; ++frame.sequence;
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK);
    vmod_scene_frame captured{};
    captured.generation = 5; captured.sequence = 23; captured.mesh_revision = 7;
    captured.point_count = 2; captured.state = VMOD_SCENE_PLAYING;
    const std::array local_nodes{pivot, center};
    float cosmetic[2][3]{{110, 111, 112}, {210, 211, 212}};
    vmod_local_pose local_pose{5, 23, 7, 2, cosmetic};
    CHECK(simulation.pose(root, captured, local_nodes, local_pose) == VMOD_OK);
    CHECK(get<double>(pivot) == 110 && get<double>(pivot + 0x18) == 100);
    CHECK(get<double>(prop_pivot) == 300 && simulation.ticks() == 120);
    const std::array rendered_nodes{center, pivot};
    CHECK(simulation.pose(root, captured, rendered_nodes, local_pose) == VMOD_OK);
    CHECK(get<double>(center) == 110 && get<double>(pivot) == 210);
    CHECK(simulation.pose(root, captured, local_nodes, local_pose) == VMOD_OK);
    const std::array foreign_nodes{pivot, prop_pivot};
    CHECK(simulation.pose(root, captured, foreign_nodes, local_pose) == VMOD_NOT_FOUND);
    const std::array repeated_nodes{pivot, pivot};
    CHECK(simulation.pose(root, captured, repeated_nodes, local_pose) == VMOD_NOT_FOUND);
    CHECK(get<double>(pivot) == 110 && get<double>(center) == 210 && get<double>(prop_pivot) == 300);
    cosmetic[1][2] = std::numeric_limits<float>::quiet_NaN();
    cosmetic[0][0] = 900;
    CHECK(simulation.pose(root, captured, local_nodes, local_pose) == VMOD_INVALID_ARGUMENT);
    CHECK(get<double>(pivot) == 110);
    cosmetic[1][2] = 212;
    ++local_pose.mesh_revision;
    CHECK(simulation.pose(root, captured, local_nodes, local_pose) == VMOD_NOT_FOUND);
    CHECK(get<double>(pivot) == 110);
    CHECK(simulation.apply(root, 6, frame) == VMOD_NOT_FOUND);
    frame.actor_state_present = 1; frame.actor = {VMOD_CONTACT_ACTIVE | VMOD_CONTACT_PROTECTED, 1, -1, 12, 2, 3};
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK);
    vmod_scene_actor actor{}; actor.body = VMOD_MODEL_HELPER; actor.layers = VMOD_MODEL_CAP;
    actor.camera[0] = 123; actor.can_disable_bot = 1; actor.contact_count = 2;
    CHECK(simulation.project_actor(root, actor));
    CHECK(actor.flags == (VMOD_CONTACT_ACTIVE | VMOD_CONTACT_PROTECTED) && actor.run_window == 1 && actor.direction == -1);
    CHECK(actor.motion_frame == 12 && actor.motion_step == 2 && actor.motion_divisions == 3 && actor.contact_count == 0);
    CHECK(actor.body == VMOD_MODEL_HELPER && actor.layers == VMOD_MODEL_CAP && actor.camera[0] == 123 && actor.can_disable_bot == 1);
    auto other = root; other.pending = 1;
    CHECK(!simulation.project_actor(other, actor));
    other = root;
    other.root = image.object();
    CHECK(!simulation.project_actor(other, actor));
    frame.size = VMOD_SIMULATION_SCENE_EFFECTS_SIZE; frame.actor_state_present = 2;
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK);
    actor.run_window = 0;
    CHECK(!simulation.project_actor(root, actor) && actor.run_window == 0);
    CHECK(simulation.clear(root) && !simulation.active());
    CHECK(!simulation.project_actor(root, actor));
    CHECK(get<double>(pivot) == 1 && get<double>(pivot + 0x18) == 0 && get<double>(prop_pivot) == 3);
    CHECK(get<uint8_t>(primitive_model + 0xD3) == 1 && get<uint32_t>(scene + 0x10C) == 17);
    CHECK(get<double>(camera + 0x10) == 5 && get<float>(render + 0x20) == .75f && get<float>(layer + 4) == .75f);
    for (const auto offset : {0xB90, 0xB94, 0xB98}) {
        CHECK(get<uint8_t>(get(human_model + offset) + 0xD3) == 0);
        CHECK(get<uint8_t>(get(primitive_model + offset) + 0xD3) == (offset == 0xB94 ? 0 : 1));
    }
    frame.size = sizeof(frame); frame.actor_state_present = 0;
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK);
    const auto replacement = image.node("COM", 42);
    image.list(human_model + 0x174, {pivot, replacement});
    store(center, 777.);
    local_pose.mesh_revision = captured.mesh_revision;
    CHECK(simulation.pose(root, captured, local_nodes, local_pose) == VMOD_NOT_FOUND);
    CHECK(simulation.clear(root));
    CHECK(get<double>(center) == 777 && get<double>(replacement) == 42 && get<double>(pivot) == 1);
    image.list(human_model + 0x174, {pivot, center});
    CHECK(simulation.apply(root, 5, frame) == VMOD_OK);
    const auto new_render = image.object();
    store(new_render, render_table); store(new_render + 0x20, .8f);
    store(layer + 0x18, new_render); store(layer + 4, .8f);
    store(render + 0x20, .3f);
    CHECK(simulation.clear(root));
    CHECK(get<float>(render + 0x20) == .3f && get<float>(layer + 4) == .8f && get<float>(new_render + 0x20) == .8f);
    std::vector<Address> large_nodes{prop_pivot};
    for (unsigned index = 1; index <= VMOD_SIMULATION_POINTS; ++index) large_nodes.push_back(image.node("Bone" + std::to_string(index), index));
    const auto node_array = image.object(large_nodes.size() * sizeof(Address));
    std::memcpy(reinterpret_cast<void*>(node_array), large_nodes.data(), large_nodes.size() * sizeof(Address));
    uint64_t generation = 6;
    for (const auto count : {145u, 241u, 512u}) {
        ++generation;
        const auto end = node_array + count * sizeof(Address);
        store(primitive_model + 0x174, std::array<Address, 3>{node_array, end, end});
        CHECK(simulation.entity(root, generation, 0, *entity) == VMOD_OK && entity->point_count == 2);
        std::memset(entity.get(), 0x5A, sizeof(*entity));
        const auto untouched = *entity;
        CHECK(simulation.entity(root, generation, 1, *entity) == VMOD_LIMIT);
        CHECK(std::memcmp(entity.get(), &untouched, sizeof(*entity)) == 0);
        vmod_simulation_model metadata{};
        CHECK(simulation.model(root, generation, 1, metadata, {}) == VMOD_OK && metadata.point_count == count);
        CHECK(metadata.generation == generation && metadata.id == 2 && metadata.kind == VMOD_SIMULATION_ANIMATED_PRIMITIVE);
        std::vector<vmod_simulation_point> nodes(count);
        std::memset(nodes.data(), 0x5A, nodes.size() * sizeof(nodes[0]));
        const auto saved = nodes;
        CHECK(simulation.model(root, generation, 1, metadata, std::span(nodes).first(count - 1)) == VMOD_LIMIT);
        CHECK(std::memcmp(nodes.data(), saved.data(), nodes.size() * sizeof(nodes[0])) == 0);
        CHECK(simulation.model(root, generation, 2, metadata, nodes) == VMOD_NOT_FOUND);
        CHECK(simulation.model(root, generation, 1, metadata, nodes) == VMOD_OK);
        CHECK(std::string_view(nodes.back().name) == "Bone" + std::to_string(count - 1));
        CHECK(nodes.back().position[0] == count - 1);
        auto model_names = std::make_unique<char[][65]>(count);
        auto current = std::make_unique<float[][3]>(count), previous = std::make_unique<float[][3]>(count);
        for (uint32_t index = 0; index < count; ++index) {
            std::memcpy(model_names[index], nodes[index].name, sizeof(nodes[index].name));
            for (unsigned axis = 0; axis < 3; ++axis) {
                current[index][axis] = nodes[index].position[axis] + 100;
                previous[index][axis] = nodes[index].position[axis] + 90;
            }
        }
        poses[1] = {2, count, model_names.get(), current.get(), previous.get(), 1};
        frame.generation = generation; frame.size = sizeof(frame); frame.actor_state_present = 0;
        CHECK(simulation.apply(root, generation, frame) == VMOD_OK && simulation.active());
        CHECK(get<double>(large_nodes[count - 1]) == count + 99);
        CHECK(get<double>(large_nodes[count - 1] + 0x18) == count + 89);
        CHECK(simulation.clear(root) && !simulation.active());
        CHECK(get<double>(large_nodes[count - 1]) == count - 1);
        CHECK(get<double>(large_nodes[count - 1] + 0x18) == count - 2);
    }
    const auto end = node_array + large_nodes.size() * sizeof(Address);
    store(primitive_model + 0x174, std::array<Address, 3>{node_array, end, end});
    vmod_simulation_model metadata{};
    CHECK(simulation.model(root, ++generation, 1, metadata, {}) == VMOD_NOT_SUPPORTED && !simulation.active());

    image.list(primitive_model + 0x174, {prop_pivot});
    const uint32_t count = pose_points;
    const auto actor_nodes = std::span(large_nodes).subspan(1, count);
    const auto actor_begin = node_array + sizeof(Address);
    const auto actor_end = actor_begin + count * sizeof(Address);
    store(human_model + 0x174, std::array<Address, 3>{actor_begin, actor_end, actor_end});
    CHECK(simulation.entity(root, ++generation, 0, *entity) == VMOD_OK);
    poses[0] = {1, count, entity->names, entity->points, entity->points, 1};
    poses[1] = {2, 1, prop_names, prop_points, prop_before, 1};
    frame.generation = generation;
    CHECK(simulation.apply(root, generation, frame) == VMOD_OK);
    captured.generation = generation; captured.point_count = count;
    local_pose = {generation, captured.sequence, captured.mesh_revision, count, entity->points};
    for (uint32_t index = 0; index < count; ++index) entity->points[index][0] += 13;
    std::vector<double> costs;
    uint64_t reads = 0;
    const auto iterations = benchmark_pose ? 4000 : 2;
    for (int iteration = 0; iteration < iterations + 100; ++iteration) {
        const auto before_reads = pose_test_reads;
        const auto begin = std::chrono::steady_clock::now();
        CHECK(simulation.pose(root, captured, actor_nodes, local_pose) == VMOD_OK);
        const auto end_time = std::chrono::steady_clock::now();
        if (iteration >= 100) {
            costs.push_back(std::chrono::duration<double, std::micro>(end_time - begin).count());
            reads += pose_test_reads - before_reads;
        }
    }
    for (uint32_t index = 0; index < count; ++index) {
        CHECK(get<double>(actor_nodes[index]) == entity->points[index][0]);
        CHECK(get<double>(actor_nodes[index] + 0x18) == entity->points[index][0]);
    }
    auto invalid_nodes = std::vector<Address>(actor_nodes.begin(), actor_nodes.end());
    invalid_nodes.back() = invalid_nodes.front();
    CHECK(simulation.pose(root, captured, invalid_nodes, local_pose) == VMOD_NOT_FOUND);
    entity->points[count - 1][0] = std::numeric_limits<float>::infinity();
    entity->points[0][0] += 100;
    CHECK(simulation.pose(root, captured, actor_nodes, local_pose) == VMOD_INVALID_ARGUMENT);
    CHECK(get<double>(actor_nodes[0]) == entity->points[0][0] - 100);
    entity->points[count - 1][0] = static_cast<float>(get<double>(actor_nodes.back()));
    const auto protected_page = actor_nodes.back() & ~Address{4095};
    for (const DWORD protection : {PAGE_READONLY, PAGE_NOACCESS, PAGE_READWRITE | PAGE_GUARD}) {
        DWORD previous_protection{};
        CHECK(VirtualProtect(reinterpret_cast<void*>(protected_page), 4096, protection, &previous_protection));
        CHECK(simulation.pose(root, captured, actor_nodes, local_pose) == VMOD_NOT_FOUND);
        CHECK(get<double>(actor_nodes[0]) == entity->points[0][0] - 100);
        DWORD replaced{};
        CHECK(VirtualProtect(reinterpret_cast<void*>(protected_page), 4096, previous_protection, &replaced));
    }
    CHECK(simulation.pose(root, captured, actor_nodes, local_pose) == VMOD_OK);
    CHECK(get<double>(actor_nodes[0]) == entity->points[0][0]);
    if (benchmark_pose) {
        std::ranges::sort(costs);
        std::printf("{\"path\":\"local_aim_or_crouch_pose\",\"points\":%u,\"samples\":%zu,\"p50_us\":%.3f,\"p95_us\":%.3f,\"p99_us\":%.3f,\"reads_per_update\":%.1f}\n",
            count, costs.size(), costs[costs.size() * 50 / 100], costs[costs.size() * 95 / 100],
            costs[costs.size() * 99 / 100], static_cast<double>(reads) / costs.size());
    }
    CHECK(simulation.clear(root));
}

}

int main(int argc, char** argv) {
    benchmark_pose = argc > 1 && std::string_view(argv[1]) == "--benchmark";
    if (argc > 2) pose_points = static_cast<uint32_t>(std::stoul(argv[2]));
    CHECK(pose_points == 58 || pose_points == 120);
    complete_models_are_applied_together_and_restored();
}