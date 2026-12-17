#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "actors/game_remote_actors.hpp"
#include "actors/game_wardrobe.hpp"
#include "gameplay/game_capture.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string_view>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

using namespace vector_platform::game;

namespace {

constexpr std::array skeleton{
    "NHip_1", "NHip_2", "NStomach", "NChest", "NNeck", "NShoulder_1", "NShoulder_2",
    "NKnee_1", "NKnee_2", "NAnkle_1", "NAnkle_2", "NToe_1", "NHeel_1", "NToeTip_1", "NToeS_1",
    "NHeel_2", "NToe_2", "NToeTip_2", "NToeS_2", "NElbow_1", "NElbow_2", "NWrist_1", "NWrist_2",
    "NKnuckles_1", "NFingertips_1", "NKnucklesS_1", "NKnuckles_2", "NFingertips_2", "NKnucklesS_2",
    "NHead", "NTop", "NChestS_1", "NChestS_2", "NStomachS_1", "NStomachS_2",
    "NChestF", "NStomachF", "NPelvisF", "NHeadS_1", "NHeadS_2", "NHeadF", "NPivot"};
constexpr std::array scene_nodes{"COM", "Camera", "DetectorH", "DetectorV"};
constexpr size_t image_size = 0x340000;
Address image{};
unsigned refreshes{}, removals{}, constructions{}, groups{}, releases{};
bool fail_construction{};
constexpr Address group_nodes = 0xF8000;
constexpr Address group_table = 0xF9004;

template<class Value>
void store(Address address, const Value& value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

bool group_node(Address node) { return node >= image + group_nodes && node < image + group_table; }

void __fastcall refresh(Address object, Address) {
    ++refreshes;
    const auto range = get<std::array<Address, 3>>(object + 0x168);
    if (!range[0]) return;
    const auto head = get<std::array<double, 3>>(object + 0x1000 + 29 * 0x100);
    for (Address entry = range[0]; entry < range[1]; entry += sizeof(Address)) {
        auto position = head;
        for (size_t axis = 0; axis < position.size(); ++axis) position[axis] += axis + 1;
        store(get(entry), position);
    }
}
void __fastcall visible(Address, Address, uint32_t) {}
void __fastcall release(Address object, Address) { if (!group_node(object)) ++releases; }
void __fastcall retain(Address, Address) {}
void __fastcall remove(Address object, Address, uint32_t) {
    store(object + 0xAC, Address{});
    if (!group_node(object)) ++removals;
}
Address __cdecl create_node() {
    const auto node = image + group_nodes + (groups++ % 8) * 0x100;
    std::memset(reinterpret_cast<void*>(node), 0, 0x100);
    store(node, image + group_table);
    return node;
}
void __fastcall add_child(Address parent, Address, Address child, int) { store(child + 0xAC, parent); }

class Fixture final {
public:
    Fixture() {
        image = reinterpret_cast<Address>(VirtualAlloc(nullptr, image_size,
            MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
        CHECK(image);
        refreshes = removals = constructions = groups = releases = 0;
        fail_construction = false;
        jump(0x96BD0, reinterpret_cast<Address>(refresh));
        jump(0x93BF0, reinterpret_cast<Address>(refresh));
        jump(0x972F0, reinterpret_cast<Address>(visible));
        jump(0x372D0, reinterpret_cast<Address>(remove));
        jump(0x38300, reinterpret_cast<Address>(release));
        jump(0x32C30, reinterpret_cast<Address>(create_node));
        jump(0x38310, reinterpret_cast<Address>(retain));
        jump(0x364F0, reinterpret_cast<Address>(add_child));
        store(image + group_table + 0x130, image + 0x37B80);
        store(image + 0xE2008, image + 0xE0000);
        store(image + 0xE00AC, image + 0xE3000);
        store(image + 0xE0B9C, image + 0xE2000);
        store(image + 0xE3000, image + 0xE3000);
        pose.player = 7;
        pose.body = VMOD_MODEL_RUNNER;
        pose.layers = VMOD_MODEL_SCARF | VMOD_MODEL_SHIRT;
        pose.names = names;
        pose.points = points;
        for (const auto name : skeleton) add(name);
    }

    ~Fixture() {
        CHECK(VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE));
        image = 0;
    }

    void add(std::string_view name) {
        const auto index = pose.point_count++;
        std::memcpy(names[index], name.data(), name.size());
        points[index][0] = static_cast<float>(100 + index);
        points[index][1] = static_cast<float>(200 + index);
        points[index][2] = static_cast<float>(index);
    }

    void complete_clothing() {
        add("Scarf-Node195");
        add("Node206");
    }

    Root view{.root = 1, .scene = 2, .manager = 3};
    vmod_remote_actor pose{};
    char names[VMOD_SCENE_POINTS][65]{};
    float points[VMOD_SCENE_POINTS][3]{};

private:
    static void __fastcall add_child(Address parent, Address, Address object, int) {
        store(object + 0xAC, parent);
    }
    void jump(Address offset, Address target) {
        store(image + offset, uint8_t{0xE9});
        store(image + offset + 1, static_cast<int32_t>(target - image - offset - 5));
    }
};

Address model_node(size_t index) { return image + 0xE5000 + (constructions - 1) * 0x20000 + index * 0x100; }

void missing_clothing_rejects_the_old_outfit_pose() {
    Fixture fixture;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
    CHECK(refreshes == 0 && removals == 1);
    fixture.complete_clothing();
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(refreshes == 2);
    const auto scarf = get<std::array<double, 3>>(model_node(skeleton.size()));
    CHECK(scarf[0] == fixture.points[skeleton.size()][0]);
    CHECK(scarf[1] == fixture.points[skeleton.size()][1]);
}

void active_models_rebind_when_the_local_model_parent_changes() {
    Fixture fixture;
    fixture.complete_clothing();
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    const auto replacement = image + 0xE3100;
    store(replacement, replacement);
    store(image + 0xE00AC, replacement);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == 2 && removals == 1);
    CHECK(get(get(image + 0xE40AC + (constructions - 1) * 0x20000) + 0xAC) == replacement);
}

void active_models_release_a_lost_local_binding_and_recover() {
    Fixture fixture;
    fixture.complete_clothing();
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    store(image + 0xE0B9C, Address{});
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_FOUND);
    CHECK(removals == 1);
    store(image + 0xE0B9C, image + 0xE2000);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == 2);
}

void changed_pose_layout_cannot_keep_a_frozen_scarf() {
    Fixture fixture;
    fixture.complete_clothing();
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    fixture.points[skeleton.size()][0] += 30;
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(get<double>(model_node(skeleton.size())) == fixture.points[skeleton.size()][0]);
    fixture.pose.point_count = static_cast<uint32_t>(skeleton.size());
    const auto previous_refreshes = refreshes;
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
    CHECK(refreshes == previous_refreshes && removals == 1);
}

void missing_shirt_is_rejected_even_when_the_scarf_is_complete() {
    Fixture fixture;
    fixture.add("Scarf-Node195");
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
    CHECK(refreshes == 0);
}

void rejected_layouts_avoid_reconstruction_and_recover_with_current_coordinates() {
    Fixture fixture;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
    CHECK(constructions == 1 && removals == 1);
    for (unsigned frame = 0; frame < 20; ++frame) {
        CHECK(actors.draw(fixture.view, 0, {}, effects, 1.f, {}) == VMOD_OK);
        fixture.points[0][0] += 3.f;
        CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
    }
    CHECK(constructions == 1 && refreshes == 0 && removals == 1);
    fixture.complete_clothing();
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == 2 && refreshes == 2);
    CHECK(get<double>(model_node(0)) == fixture.points[0][0]);
    for (unsigned frame = 0; frame < 20; ++frame) {
        fixture.points[skeleton.size()][0] += .25f;
        CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
        CHECK(get<double>(model_node(skeleton.size())) == fixture.points[skeleton.size()][0]);
    }
    CHECK(constructions == 2 && refreshes == 42);
}

void rejection_identity_includes_names_recipe_color_and_player() {
    Fixture fixture;
    fixture.complete_clothing();
    std::memcpy(fixture.names[skeleton.size()], "MissingScarf", sizeof("MissingScarf"));
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    const auto draw = [&] { return actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}); };
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == 1);
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == 1);
    ++fixture.pose.player;
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == 2);
    ++fixture.pose.rgb;
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == 3);
    fixture.pose.layers = VMOD_MODEL_SHIRT;
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == 4);
    fixture.pose.body = VMOD_MODEL_HUNTER;
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == 5);
    fixture.pose.body = VMOD_MODEL_RUNNER;
    std::memcpy(fixture.names[skeleton.size()], "Scarf-Node195", sizeof("Scarf-Node195"));
    CHECK(draw() == VMOD_OK && constructions == 6);
}

void rejection_cache_resets_at_binding_changes_and_explicit_release() {
    Fixture fixture;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    const auto draw = [&](uint64_t generation) {
        return actors.draw(fixture.view, generation, {&fixture.pose, 1}, effects, 1.f, {});
    };
    CHECK(draw(1) == VMOD_NOT_SUPPORTED && constructions == 1);
    CHECK(draw(1) == VMOD_NOT_SUPPORTED && constructions == 1);
    CHECK(draw(2) == VMOD_NOT_SUPPORTED && constructions == 2);
    actors.clear();
    CHECK(draw(2) == VMOD_NOT_SUPPORTED && constructions == 3);
    ++fixture.view.scene;
    CHECK(draw(2) == VMOD_NOT_SUPPORTED && constructions == 4);
    actors.synchronize(fixture.view, 3);
    CHECK(draw(3) == VMOD_NOT_SUPPORTED && constructions == 5);
    fixture.view.pending = 1;
    actors.synchronize(fixture.view, 3);
    fixture.view.pending = 0;
    CHECK(draw(3) == VMOD_NOT_SUPPORTED && constructions == 6);
    const auto parent = image + 0xE3100;
    store(parent, parent);
    store(image + 0xE00AC, parent);
    CHECK(draw(3) == VMOD_NOT_SUPPORTED && constructions == 7);
}

void temporary_construction_failure_is_retried() {
    Fixture fixture;
    fixture.complete_clothing();
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    fail_construction = true;
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
    CHECK(constructions == 1);
    fail_construction = false;
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == 2 && refreshes == 2);
}

void rejected_layout_cache_is_bounded_and_eviction_retries() {
    Fixture fixture;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    const auto draw = [&] { return actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}); };
    for (unsigned index = 0; index < VMOD_REMOTE_ACTOR_LIMIT + 1; ++index) {
        fixture.pose.rgb = index;
        CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == index + 1);
    }
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == VMOD_REMOTE_ACTOR_LIMIT + 1);
    fixture.pose.rgb = 0;
    CHECK(draw() == VMOD_NOT_SUPPORTED && constructions == VMOD_REMOTE_ACTOR_LIMIT + 2);
}

void name_padding_changes_preserve_pose_updates_and_recovery() {
    Fixture fixture;
    fixture.complete_clothing();
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    const auto draw = [&] { return actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}); };
    CHECK(draw() == VMOD_OK);
    for (unsigned index = 0; index < fixture.pose.point_count; ++index) {
        const auto first_padding = std::strlen(fixture.names[index]) + 1;
        std::memset(fixture.names[index] + first_padding, 0x7f, sizeof(fixture.names[index]) - first_padding);
        fixture.points[index][0] += 9.f;
    }
    CHECK(draw() == VMOD_OK && constructions == 1 && refreshes == 4);
    CHECK(get<double>(model_node(skeleton.size())) == fixture.points[skeleton.size()][0]);
    fixture.pose.point_count = static_cast<uint32_t>(skeleton.size());
    CHECK(draw() == VMOD_NOT_SUPPORTED);
    fixture.pose.point_count += 2;
    CHECK(draw() == VMOD_OK && constructions == 2 && refreshes == 6);
}

void infected_native_macros_follow_the_skeleton_during_a_mesh_transition() {
    Fixture fixture;
    fixture.pose.body = VMOD_MODEL_INFECTED;
    fixture.pose.layers = 0;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.prepare_infected(fixture.view, 1) == VMOD_LIMIT);
    CHECK(constructions == 1);
    CHECK(actors.draw(fixture.view, 0, {}, effects, 1.f, {}) == VMOD_OK);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == 1);
    const auto generated = get<std::array<double, 3>>(model_node(skeleton.size()));
    for (size_t axis = 0; axis < 3; ++axis) CHECK(generated[axis] == fixture.points[29][axis] + axis + 1);
    fixture.add("MacroNode209");
    fixture.add("MacroNode211");
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK((get<std::array<double, 3>>(model_node(skeleton.size())) == generated));
    fixture.pose.point_count = static_cast<uint32_t>(skeleton.size());
    fixture.points[29][0] += 37;
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(get<double>(model_node(skeleton.size())) == generated[0] + 37);
    CHECK(constructions == 1);
    CHECK(actors.draw(fixture.view, 0, {}, effects, 1.f, {}) == VMOD_OK);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == 1);
    fixture.names[0][0] = 'X';
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_NOT_SUPPORTED);
}

void prepared_infected_models_are_bounded_reused_and_released_with_the_scene() {
    Fixture fixture;
    fixture.pose.body = VMOD_MODEL_INFECTED;
    fixture.pose.layers = 0;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    for (unsigned index = 0; index < VMOD_REMOTE_ACTOR_LIMIT; ++index) {
        CHECK(actors.prepare_infected(fixture.view, 1)
            == (index + 1 == VMOD_REMOTE_ACTOR_LIMIT ? VMOD_OK : VMOD_LIMIT));
    }
    CHECK(constructions == VMOD_REMOTE_ACTOR_LIMIT);
    CHECK(actors.prepare_infected(fixture.view, 1) == VMOD_OK);
    auto other = fixture.pose;
    other.player += 1;
    const std::array poses{fixture.pose, other};
    CHECK(actors.draw(fixture.view, 1, poses, effects, 1.f, {}) == VMOD_OK);
    CHECK(actors.prepare_infected(fixture.view, 1) == VMOD_OK);
    CHECK(actors.draw(fixture.view, 0, {}, effects, 1.f, {}) == VMOD_OK);
    CHECK(actors.draw(fixture.view, 1, poses, effects, 1.f, {}) == VMOD_OK);
    CHECK(constructions == VMOD_REMOTE_ACTOR_LIMIT && releases == 0);
    auto pending = fixture.view;
    pending.pending = true;
    actors.synchronize(pending, 1);
    CHECK(releases == VMOD_REMOTE_ACTOR_LIMIT);
    CHECK(actors.prepare_infected(pending, 1) == VMOD_NOT_FOUND);
    CHECK(actors.prepare_infected(fixture.view, 2) == VMOD_LIMIT);
    CHECK(constructions == VMOD_REMOTE_ACTOR_LIMIT + 1);
    actors.clear();
    CHECK(releases == VMOD_REMOTE_ACTOR_LIMIT + 1);
}

void captured_hunter_graph_renders_while_the_local_spectator_is_hidden() {
    Fixture fixture;
    const auto actor = image + 0xE2000;
    const auto parent = image + 0xE3000;
    const auto source = construct_player_model(image, actor, parent, 0, {VMOD_MODEL_HUNTER, 0});
    const auto layer = image + 0xE1000;
    store(actor + 8, source);
    store(source + 0xB9C, actor);
    store(source + 0xB98, layer);
    store(layer, image + 0x25685C);
    store(layer + 0x54, std::array<float, 6>{1, 0, 0, 1, 0, 0});
    store(layer + 0xAC, parent);
    store(layer + 0xD3, uint8_t{0});
    store(parent + 0x54, std::array<float, 6>{1, 0, 0, 1, 0, 0});
    store(image + 0xE0090, std::array<float, 2>{800, 600});
    store(source + 0x204, model_node(0));
    store(layer + 0x108, image + 0xE1200);
    store(image + 0xE1200, std::array{image + 0xE1240, image + 0xE1244, image + 0xE1244});
    store(image + 0xE1240, image + 0xE1280);
    store(image + 0xE1280, std::array{model_node(0), model_node(1), model_node(2)});
    fixture.view = {.director = image + 0xE0000, .root = parent, .scene = parent, .manager = 3};
    SceneCapture capture(image);
    vector_platform::Snapshot snapshot{};
    snapshot.sequence = snapshot.generation = 1;
    snapshot.state = vector_platform::FrameState::dead;
    capture.capture(snapshot, fixture.view, 1., VMOD_SCENE_DEAD, 10);
    auto frame = std::make_unique<vmod_scene_frame>();
    auto mesh = std::make_unique<vmod_scene_mesh>();
    CHECK(capture.read_frame(*frame) == VMOD_OK);
    CHECK(capture.read_mesh(frame->mesh_revision, *mesh) == VMOD_OK);
    CHECK(frame->point_count == skeleton.size() + 2 + scene_nodes.size());
    fixture.pose.body = VMOD_MODEL_HUNTER;
    fixture.pose.layers = 0;
    fixture.pose.names = mesh->names;
    fixture.pose.points = frame->points;
    fixture.pose.point_count = frame->point_count;
    PhantomComposite composite;
    RemoteActors actors(image, composite);
    SceneActor effects(image);
    CHECK(actors.draw(fixture.view, 1, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(refreshes == 2);
    CHECK(get<uint8_t>(layer + 0xD3) == 0);
    CHECK(actors.draw(fixture.view, 2, {&fixture.pose, 1}, effects, 1.f, {}) == VMOD_OK);
    CHECK(refreshes == 4 && removals == 1);
}

}

namespace vector_platform::game {

bool read(Address address, void* data, size_t bytes) noexcept {
    if (address < image || address - image >= image_size || bytes > image_size - (address - image)) return false;
    std::memcpy(data, reinterpret_cast<const void*>(address), bytes);
    return true;
}

Address local_player(Address, const Root&) noexcept { return image + 0xE2000; }

Address construct_player_model(Address, Address, Address parent, uint32_t, const vmod_player_model& outfit) {
    ++constructions;
    if (fail_construction) return 0;
    const auto object = image + 0xE4000 + (constructions - 1) * 0x20000;
    store(object + 0xAC, parent);
    size_t count{};
    const auto add = [&](std::string_view name) {
        const auto node = object + 0x1000 + count * 0x100;
        const auto text = object + 0x10000 + count * 96;
        std::memcpy(reinterpret_cast<void*>(text), name.data(), name.size());
        const std::array range{text, text + name.size(), text + name.size()};
        store(node + 0x40, range);
        store(object + 0x800 + count * sizeof(Address), node);
        ++count;
    };
    for (const auto name : skeleton) add(name);
    if (outfit.body == VMOD_MODEL_HUNTER || outfit.body == VMOD_MODEL_INFECTED) {
        add("MacroNode209");
        add("MacroNode211");
    } else {
        add("Scarf-Node195");
        add("Node206");
    }
    for (const auto name : scene_nodes) add(name);
    const auto start = object + 0x800;
    const std::array range{start, start + count * sizeof(Address), start + count * sizeof(Address)};
    store(object + 0x174, range);
    if (outfit.body == VMOD_MODEL_INFECTED) {
        const auto macros = start + skeleton.size() * sizeof(Address);
        store(object + 0x168, std::array{macros, macros + 2 * sizeof(Address), macros + 2 * sizeof(Address)});
    } else {
        store(object + 0x168, std::array<Address, 3>{});
    }
    return object;
}

SceneActor::SceneActor(Address address) noexcept
    : image_(address), aim_(address), run_speed_hook_(0, ImagePatch::Call{}, ImagePatch::Call{}, true) {}
void SceneActor::clear() noexcept {}
bool SceneActor::shock_model(const Root&, Address) const noexcept { return false; }
void AimVisual::clear() noexcept {}
struct PhantomComposite::Renderer {};
PhantomComposite::PhantomComposite(StackCall call) noexcept : stack_call_(call) {}
PhantomComposite::~PhantomComposite() = default;
bool PhantomComposite::available() noexcept { return false; }
bool PhantomComposite::capture() noexcept { return false; }
void PhantomComposite::blend(float) noexcept {}

}

int main() {
    active_models_rebind_when_the_local_model_parent_changes();
    active_models_release_a_lost_local_binding_and_recover();
    missing_clothing_rejects_the_old_outfit_pose();
    changed_pose_layout_cannot_keep_a_frozen_scarf();
    missing_shirt_is_rejected_even_when_the_scarf_is_complete();
    infected_native_macros_follow_the_skeleton_during_a_mesh_transition();
    prepared_infected_models_are_bounded_reused_and_released_with_the_scene();
    captured_hunter_graph_renders_while_the_local_spectator_is_hidden();
    rejected_layouts_avoid_reconstruction_and_recover_with_current_coordinates();
    rejection_identity_includes_names_recipe_color_and_player();
    rejection_cache_resets_at_binding_changes_and_explicit_release();
    temporary_construction_failure_is_retried();
    rejected_layout_cache_is_bounded_and_eviction_retries();
    name_padding_changes_preserve_pose_updates_and_recovery();
}