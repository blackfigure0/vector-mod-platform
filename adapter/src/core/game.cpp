#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game.hpp"
#include "native_bindings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <string_view>

namespace vector_platform::game {
namespace {

constexpr auto main_table = 0x25571C;
constexpr auto options_table = 0x257034;
constexpr auto store_table = 0x259184;
constexpr auto root_table = 0x24A124;
constexpr auto fade_table = 0x24AC04;
constexpr auto track_scene_table = 0x2584EC;
constexpr auto human_table = 0x256794;
constexpr auto model_layer_table = 0x25685C;
thread_local Address extended_scene{};
thread_local Address extended_table{};
thread_local Address extended_restart_callback{};

struct GameString {
    Address start;
    Address end;
    Address limit;
};
static_assert(sizeof(GameString) == 12);

using GetObject = Address (__cdecl*)();
using ChangeScene = void (__thiscall*)(Address, Address);
using SceneMethod = void (__thiscall*)(Address);

struct SceneBindings {
    NativeFunction<Address (__cdecl*)(bool, int)> create_loader{0xD8FE0};
    NativeFunction<GetObject> director{0x22F80};
    NativeFunction<ChangeScene> change_scene{0x229C0};
    NativeFunction<GetObject> options{0x11010};
    NativeFunction<GetObject> track_settings{0x4AFE0};
    NativeFunction<void (__thiscall*)(Address, uint32_t)> set_location{0x4BDE0};
    NativeFunction<void (__thiscall*)(GameString*, const char*, uint32_t)> make_string{0x1450};
    NativeFunction<void (__thiscall*)(Address, GameString)> set_track{0x4BE10};
    NativeFunction<GetObject> profile{0x7B9D0};
    NativeFunction<SceneMethod> prepare_profile{0x7B960};
    NativeFunction<int (__cdecl*)(const char*)> register_archive{0x1D8EAC};
    NativeFunction<GetObject> location_settings{0x6BBD0};
    NativeFunction<GetObject> create_location_screen{0xD77C0};
    NativeFunction<Address (__cdecl*)(float, Address)> create_fade{0x456A0};
    NativeFunction<SceneMethod> restart{0xB1590};
    Address options_flag = 0x4C;
    Address location_flag = 0xCC;
    Address director_instance = 0x2E1668;
    Address running_scene = 0x70;
    Address pending_scene = 0x74;
    Address main_game_instance = 0x2E2A8C;
    Address track_scene = 0xEC;
    Address actor_manager = 0x2E2970;
    Address loss_state = 0xF0;
};

constexpr SceneBindings scene_bindings{};

bool prepare_location_assets(Address image, uint32_t location) {
    if (location != 2) return true;
    constexpr Address archives = 0x2E61A8;
    constexpr Address archive_count = 0x2E622C;
    constexpr uint32_t maximum_archives = 32;
    static thread_local Address mounted_image{}, mounted_archive{};
    const auto count = get<uint32_t>(image + archive_count);
    if (count > maximum_archives) return false;
    if (mounted_image == image && mounted_archive) {
        for (uint32_t index = 0; index < count; ++index)
            if (get(image + archives + index * sizeof(Address)) == mounted_archive) return true;
    }
    if (count == maximum_archives) return false;
    if (scene_bindings.register_archive.at(image)("track_techno_2048.dz") != 0
        || get<uint32_t>(image + archive_count) != count + 1) return false;
    mounted_image = image;
    mounted_archive = get(image + archives + count * sizeof(Address));
    return mounted_archive != 0;
}

template<size_t Size>
bool text(Address address, std::array<char, Size>& output) {
    const auto value = get<GameString>(address);
    return value.start && value.end > value.start && value.limit >= value.end
        && value.end - value.start < output.size()
        && read(value.start, output.data(), value.end - value.start);
}

template<size_t Size>
struct Addresses {
    std::array<Address, Size> entries{};
    uint32_t count = 0;
};

template<size_t Size>
Addresses<Size> vector(Address address) {
    const auto pointers = get<std::array<Address, 3>>(address);
    const auto [start, end, limit] = pointers;
    Addresses<Size> result;
    if (start && end >= start && limit >= end && (end - start) % sizeof(Address) == 0
        && end - start <= sizeof(result.entries) && read(start, result.entries.data(), end - start)) {
        result.count = static_cast<uint32_t>((end - start) / sizeof(Address));
    }
    return result;
}

Addresses<64> menu_children(Address root) {
    const auto children = get(get(root + 0xA8) + 0x14);
    const auto list = get<std::array<Address, 3>>(children);
    if (!list[2] || list[0] > 64 || list[0] > list[1]) {
        return {};
    }
    Addresses<64> result;
    result.count = static_cast<uint32_t>(list[0]);
    if (result.count && !read(list[2], result.entries.data(), result.count * sizeof(Address))) {
        for (uint32_t index = 0; index < result.count; ++index) {
            result.entries[index] = get(list[2] + index * sizeof(Address));
        }
    }
    return result;
}

struct MenuNodeState {
    Address table{};
    std::array<uint8_t, 0xA8> before_parent{};
    Address parent{};
    std::array<uint8_t, 0x23> before_visibility{};
    uint8_t visible{};
};

static_assert(offsetof(MenuNodeState, parent) == 0xAC);
static_assert(offsetof(MenuNodeState, visible) == 0xD3);
static_assert(sizeof(MenuNodeState) == 0xD4);

MenuNodeState menu_node_state(Address node) {
    MenuNodeState state{};
    if (node && !read(node, &state, sizeof(state))) {
        state.table = get(node);
        state.parent = get(node + 0xAC);
        state.visible = get<uint8_t>(node + 0xD3);
    }
    return state;
}

std::array<Address, 3> menus(Address image, Address root) {
    if (get(root) != image + root_table) return {};
    const auto children = menu_children(root);
    std::array<Address, 3> result{};
    for (uint32_t index = 0; index < children.count; ++index) {
        const auto node = children.entries[index];
        const auto state = menu_node_state(node);
        if (!node || state.parent != root || state.visible != 1) {
            continue;
        }
        const auto table = state.table;
        if (table == image + main_table) {
            result[0] = node;
        } else if (table == image + options_table && get(node + 0x120)) {
            result[1] = node;
        } else if (table == image + store_table && get(node + 0x120)) {
            result[2] = node;
        }
    }
    return result;
}

Address active_player(Address image, Address manager) {
    const auto actors = vector<64>(manager);
    Address result = 0;
    for (uint32_t index = 0; index < actors.count; ++index) {
        const auto actor = actors.entries[index];
        if (get(actor) == image + human_table && get<uint8_t>(get(actor + 0x38) + 0x44) == 1
            && get<uint8_t>(actor + 0x27)) {
            if (result) {
                return 0;
            }
            result = actor;
        }
    }
    return result;
}

bool capture_pose(Address image, Address actor, Snapshot& frame, PoseMemory& memory) {
    const auto object = get(actor + 8);
    const auto layer = get(object + 0xB98);
    const auto animation = get(actor + 0x2C);
    if (get(object + 0xB9C) != actor || get(layer) != image + model_layer_table
        || get(animation + 8) != actor || !text(animation + 0x74, frame.animation)) {
        return false;
    }
    const auto points = vector<pose_capacity>(object + 0x174);
    if (!points.count) {
        return false;
    }
    std::array<double, 2> position{};
    if (!read(get(object + 0x204), position.data(), sizeof(position))) {
        return false;
    }
    frame.anchor = {static_cast<float>(position[0]), static_cast<float>(position[1])};
    if (!memory.read(std::span(points.entries).first(points.count))) return false;
    const auto positions = memory.positions();
    for (uint32_t index = 0; index < points.count; ++index) {
        const auto& point = positions[index];
        std::ranges::transform(point, frame.points[index].begin(), [](double axis) {
            return static_cast<float>(axis);
        });
    }
    frame.point_count = points.count;
    return true;
}

bool matches_image(Address base) {
    constexpr std::array<uint8_t, 13> before{0x56,0x8B,0xF1,0xE8,0x98,0x6C,0xFF,0xFF,0x84,0xC0,0x0F,0x84,0x32};
    constexpr std::array<uint8_t, 7> after{0x8B,0x81,0x04,0x02,0x00,0x00,0xC3};
    return base && get<std::array<uint8_t, 13>>(base + 0x91110) == before
        && get<std::array<uint8_t, 7>>(base + 0x944D0) == after;
}

std::optional<uint32_t> level_location(std::string_view level) {
    constexpr std::array prefixes{"DOWNTOWN_", "CONSTRUCTION_", "TECHPARK_"};
    for (uint32_t location = 0; location < prefixes.size(); ++location) {
        const auto prefix = prefixes[location];
        const std::string_view area(prefix);
        if (!level.starts_with(area)) {
            continue;
        }
        const auto track = level.substr(area.size());
        for (const auto group : {"STORY_", "BONUS_"}) {
            const std::string_view series(group);
            if (!track.starts_with(series) || track.size() != series.size() + 2) {
                continue;
            }
            const auto number = track.substr(series.size());
            if (number[0] < '0' || number[0] > '9' || number[1] < '0' || number[1] > '9') {
                return std::nullopt;
            }
            const int index = 10 * (number[0] - '0') + number[1] - '0';
            if (index > 0 && index <= (series == "STORY_" ? 11 : 9)) return location;
            return std::nullopt;
        }
    }
    return std::nullopt;
}

bool change_scene(Address image, Address director, int destination) {
    const auto loader = scene_bindings.create_loader.at(image)(true, destination);
    if (!loader || scene_bindings.director.at(image)() != director) {
        return false;
    }
    scene_bindings.change_scene.at(image)(director, loader);
    return true;
}

bool load(Address image, Address director, const char* title, uint32_t location) {
    const auto options = scene_bindings.options.at(image)();
    if (!options) {
        return false;
    }
    *reinterpret_cast<uint8_t*>(options + scene_bindings.options_flag) = 0;
    const auto track = scene_bindings.track_settings.at(image)();
    if (!track) {
        return false;
    }
    scene_bindings.set_location.at(image)(track, location);
    GameString name{};
    scene_bindings.make_string.at(image)(&name, title, 0);
    scene_bindings.set_track.at(image)(track, name);
    const auto profile = scene_bindings.profile.at(image)();
    if (!profile) {
        return false;
    }
    scene_bindings.prepare_profile.at(image)(profile);
    if (!prepare_location_assets(image, location)) return false;
    return change_scene(image, director, 0);
}

bool select_location(Address image, const Root& view) {
    if (!view.ready_main_menu()) return false;
    const auto options = scene_bindings.options.at(image)();
    const auto locations = scene_bindings.location_settings.at(image)();
    if (!options || !locations) return false;
    *reinterpret_cast<uint8_t*>(options + scene_bindings.options_flag) = 0;
    *reinterpret_cast<uint8_t*>(locations + scene_bindings.location_flag) = 0;
    const auto scene = scene_bindings.create_location_screen.at(image)();
    if (!scene) return false;
    const auto transition = scene_bindings.create_fade.at(image)(1.f, scene);
    if (!transition) return false;
    scene_bindings.change_scene.at(image)(view.director, transition);
    return true;
}

bool visible_child(Address image, Address parent, Address dialog_table) noexcept {
    const auto children = menu_children(parent);
    for (uint32_t index = 0; index < children.count; ++index) {
        const auto state = menu_node_state(children.entries[index]);
        if (state.table == image + dialog_table && state.parent == parent && state.visible) return true;
    }
    return false;
}

bool selection_ready(Address image, const Root& view, Address dialog_table) noexcept {
    return !view.pending && !view.menu_fading && get(view.root) == image + root_table
        && visible_child(image, view.root, dialog_table);
}

bool level_matches(const std::array<char, 64>& filename, std::string_view level) {
    std::string_view actual(filename.data());
    if (actual.size() != level.size() + 4) {
        return false;
    }
    const auto upper = [](char letter) { return letter >= 'a' && letter <= 'z' ? letter - 'a' + 'A' : letter; };
    return std::ranges::equal(actual.substr(0, level.size()), level, {}, upper, upper)
        && std::ranges::equal(actual.substr(level.size()), std::string_view(".xml"), {}, upper, upper);
}

bool in_root(Address scene, Address root) {
    for (unsigned depth = 0; depth < 16 && scene; ++depth) {
        if (scene == root) {
            return true;
        }
        scene = get(scene + 0xAC);
    }
    return false;
}

bool frontend_ready(Address image, const Root& view) {
    return get(view.root) == image + root_table && !view.pending && selected_profile_entry(image);
}

}

bool read(Address address, void* data, size_t size) noexcept {
    SIZE_T received = 0;
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), data, size, &received)
        && received == size;
}

ImageSearch find_image() noexcept {
    const auto module = reinterpret_cast<Address>(GetModuleHandleW(L"Vector.s86"));
    if (matches_image(module)) {
        return {module};
    }
    Address address = 0;
    Address result = 0;
    MEMORY_BASIC_INFORMATION page{};
    while (VirtualQuery(reinterpret_cast<void*>(address), &page, sizeof(page))) {
        const auto region = reinterpret_cast<Address>(page.BaseAddress);
        const auto allocation = reinterpret_cast<Address>(page.AllocationBase);
        if (page.State == MEM_COMMIT && !(page.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            for (auto candidate : {region, allocation, region >= 0x1000 ? region - 0x1000 : 0}) {
                if (candidate != result && matches_image(candidate)) {
                    if (result) {
                        return {0, true};
                    }
                    result = candidate;
                }
            }
        }
        if (region + page.RegionSize <= address) {
            break;
        }
        address = region + page.RegionSize;
    }
    return {result};
}

Address selected_profile_entry(Address image) noexcept {
    constexpr Address manager_rva = 0x2E3944;
    constexpr size_t entry_size = 24;
    constexpr size_t max_profiles = 1024;
    const auto manager = get(image + manager_rva);
    const auto [start, end, capacity, selected] = get<std::array<Address, 4>>(manager);
    if (!start || end <= start || capacity < end || end - start > max_profiles * entry_size
        || (end - start) % entry_size || selected >= (end - start) / entry_size) {
        return 0;
    }
    return start + selected * entry_size;
}

Root context(Address image) noexcept {
    const auto director = get(image + scene_bindings.director_instance);
    std::array<Address, 2> scenes{};
    const bool have_scenes = director && read(director + scene_bindings.running_scene, scenes.data(), sizeof(scenes));
    const auto root = have_scenes ? scenes[0] : get(director + scene_bindings.running_scene);
    const auto pending = have_scenes ? std::optional{scenes[1]}
        : director ? read_value(director + scene_bindings.pending_scene) : std::optional<Address>{0};
    if (!pending) return {};
    const auto main = get(image + scene_bindings.main_game_instance);
    const bool fading = get(root) == image + fade_table;
    const auto menu_root = fading ? get(root + 0xE4) : root;

    const bool menu_obscured = *pending || (fading && !get<uint8_t>(menu_root + 0xD3));
    const auto [main_menu, options_menu, store_menu] = menu_obscured
        ? std::array<Address, 3>{} : menus(image, menu_root);
    return {director, root, *pending, main_menu, options_menu, store_menu, get(main + scene_bindings.track_scene),
            get(image + scene_bindings.actor_manager), main, fading, menu_obscured};
}

bool track_selection_ready(Address image, const Root& view) noexcept {
    constexpr Address track_dialog_table = 0x259DDC;
    return selection_ready(image, view, track_dialog_table);
}

unsigned debug_selection_screen(Address image, const Root& view) noexcept {
    if (!view.pending && !view.menu_fading && is_track_scene(image, view.scene)) {
        const auto pause = get(view.scene + 0x1B0);
        if (get(pause + 0xAC) == view.scene && get<uint8_t>(pause + 0xD3))
            return visible_child(image, pause, 0x255DF4) ? 6u : 5u;
    }
    if (!view.pending && !view.menu_fading && !view.menu_obscured && get(view.root) == image + 0x24BE0C) return 4;
    if (selection_ready(image, view, 0x259BDC)) return 1;
    if (selection_ready(image, view, 0x25A674)) return 3;
    if (selection_ready(image, view, 0x24BE0C)) return 4;
    if (selection_ready(image, view, 0x258CAC)) return 7;
    return track_selection_ready(image, view) ? 2u : 0u;
}

bool is_track_scene(Address image, Address scene) noexcept {
    const auto table = get(scene);
    return table == image + track_scene_table || (scene && scene == extended_scene && table == extended_table);
}

bool return_to_main_menu(Address image) noexcept {
    const auto view = context(image);
    return view.director && !view.pending && change_scene(image, view.director, 3);
}

void set_extended_track_table(Address scene, Address table, Address restart_callback) noexcept {
    extended_scene = scene;
    extended_table = table;
    extended_restart_callback = restart_callback;
}

bool is_track_restart_callback(Address image, Address scene, Address callback) noexcept {
    return callback == image + 0xB6510 || (scene && scene == extended_scene
        && extended_restart_callback && callback == extended_restart_callback);
}

Address local_player(Address image, const Root& view) noexcept {
    if (view.pending || !view.root || view.scene != get(image + 0x2E3164)
        || !is_track_scene(image, view.scene) || !in_root(view.scene, view.root)) {
        return 0;
    }
    const auto actors = vector<64>(view.manager);
    Address player = 0;
    for (uint32_t index = 0; index < actors.count; ++index) {
        const auto actor = actors.entries[index];
        std::array<char, 7> name{};
        if (get(actor) == image + human_table && text(get(actor + 0x38) + 0x20, name)
            && std::string_view(name.data()) == "Player") {
            const auto object = get(actor + 8);
            if (player || get(object + 0xB9C) != actor || get(get(object + 0xB98)) != image + model_layer_table
                || !in_root(object, view.scene)) {
                return 0;
            }
            player = actor;
        }
    }
    return player;
}

std::optional<Snapshot> World::capture(uint64_t ticks) noexcept {
    const auto view = context(image_);
    if (!view.root) {
        return std::nullopt;
    }
    if (view.root != root_ || view.scene != scene_ || view.manager != manager_) {
        root_ = view.root;
        scene_ = view.scene;
        manager_ = view.manager;
        ++generation_;
    }
    Snapshot frame{};
    frame.sequence = ++sequence_;
    frame.generation = generation_;
    frame.qpc_ticks = ticks;
    if (view.pending || loading_) {
        frame.state = FrameState::loading;
        return frame;
    }
    if (view.ready_main_menu()) {
        frame.state = FrameState::menu;
        return frame;
    }
    if (!is_track_scene(image_, view.scene) || !in_root(view.scene, view.root)
        || !text(get(view.manager + 0x20) + 0x54, frame.level)) {
        frame.state = frontend_ready(image_, view) ? FrameState::menu : FrameState::loading;
        return frame;
    }
    const auto loss = read_value<uint8_t>(view.main_game + scene_bindings.loss_state);
    if (!loss) return std::nullopt;
    if (*loss) {
        frame.state = FrameState::dead;
        return frame;
    }
    const auto actor = active_player(image_, view.manager);
    if (!actor || !capture_pose(image_, actor, frame, pose_memory_)) {
        return std::nullopt;
    }
    frame.state = FrameState::playing;
    return frame;
}

Result World::execute(const Command& command) noexcept {
    const auto view = context(image_);
    if (command.kind == CommandKind::return_to_menu && view.ready_main_menu()
        && !view.options_menu && !view.store_menu) return Result::ready;
    if (!view.director || view.pending || view.root != root_ || view.manager != manager_
        || view.scene != scene_) {
        return Result::stale;
    }
    if (command.kind == CommandKind::restart) {
        if (!is_track_scene(image_, view.scene) || !in_root(view.scene, view.root)) {
            return Result::unsupported;
        }
        scene_bindings.restart.at(image_)(view.scene);
    } else if (command.kind == CommandKind::load_level) {
        const std::string_view level(command.level.data());
        const auto location = level_location(level);
        if (!location) {
            return Result::invalid;
        }
        const bool current_track = is_track_scene(image_, view.scene) && in_root(view.scene, view.root);
        if (!frontend_ready(image_, view) && !current_track) {
            return Result::unsupported;
        }
        if (!load(image_, view.director, command.level.data(), *location)) {
            return Result::failed;
        }
    } else if (command.kind == CommandKind::select_location) {
        if (!select_location(image_, view)) return Result::unsupported;
    } else if (command.kind != CommandKind::return_to_menu) {
        return Result::unsupported;
    } else if (!change_scene(image_, view.director, 3)) {
        return Result::failed;
    }
    command_root_ = view.root;
    command_scene_ = view.scene;
    command_manager_ = view.manager;
    polls_ = 0;
    loading_ = true;
    return Result::called;
}

Result World::poll(const Command& command) noexcept {
    const auto view = context(image_);
    if (++polls_ > 900) {
        loading_ = false;
        return Result::failed;
    }
    if (command.kind == CommandKind::select_location) {
        constexpr Address location_dialog_table = 0x259BDC;
        if (polls_ < 3 || !selection_ready(image_, view, location_dialog_table)) return Result::pending;
        loading_ = false;
        return Result::ready;
    }
    if (command.kind == CommandKind::return_to_menu) {
        if (polls_ < 3 || !view.ready_main_menu()) {
            return Result::pending;
        }
        loading_ = false;
        return Result::ready;
    }
    if (polls_ < 3 || view.pending || !view.manager || !is_track_scene(image_, view.scene)
        || !in_root(view.scene, view.root) || !active_player(image_, view.manager)
        || read_value<uint8_t>(view.main_game + scene_bindings.loss_state) != 0) {
        return Result::pending;
    }
    if (command.kind == CommandKind::load_level) {
        if (view.root == command_root_ && view.scene == command_scene_ && view.manager == command_manager_) {
            return Result::pending;
        }
        std::array<char, 64> filename{};
        if (!text(get(view.manager + 0x20) + 0x54, filename)
            || !level_matches(filename, command.level.data())) {
            return Result::pending;
        }
    }
    loading_ = false;
    return Result::ready;
}

}