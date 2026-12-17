#include "game_simulation.hpp"
#include "game_simulation_diagnostics.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <string_view>

namespace vector_platform::game {
namespace {

constexpr Address human_table = 0x256794;
constexpr Address primitive_table = 0x256C7C;
constexpr Address animated_primitive_table = 0x256CD0;
constexpr Address model_table = 0x256A3C;
constexpr std::array<Address, 3> render_parts{0xB90, 0xB94, 0xB98};
constexpr std::array<Address, 3> render_part_tables{0x2486FC, 0x2486FC, 0x25685C};
constexpr Address primary_nodes = 0x174;
constexpr Address node_name = 0x40;
constexpr Address current_position = 0;
constexpr Address previous_position = 0x18;
constexpr Address visible = 0xD3;
constexpr Address scene_camera = 0x11C;
constexpr Address camera_position = 0x10;
using Method = void (__thiscall*)(Address);

struct Range { Address begin{}, end{}, capacity{}; };

bool writable(Address address, std::size_t bytes) noexcept {
    MEMORY_BASIC_INFORMATION region{};
    if (!address || !VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region)) ||
        region.State != MEM_COMMIT || (region.Protect & PAGE_GUARD)) return false;
    const auto protection = region.Protect & 255;
    if (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY &&
        protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) return false;
    const auto offset = address - reinterpret_cast<Address>(region.BaseAddress);
    return offset < region.RegionSize && bytes <= region.RegionSize - offset;
}

class PoseRegion {
public:
    bool contains(Address address, std::size_t bytes) noexcept {
        if (address >= begin_ && address < end_ && bytes <= end_ - address) return true;
        MEMORY_BASIC_INFORMATION region{};
        if (!address || !VirtualQuery(reinterpret_cast<const void*>(address), &region, sizeof(region))
            || region.State != MEM_COMMIT || (region.Protect & PAGE_GUARD)) return false;
        const auto protection = region.Protect & 255;
        if (protection != PAGE_READWRITE && protection != PAGE_WRITECOPY
            && protection != PAGE_EXECUTE_READWRITE && protection != PAGE_EXECUTE_WRITECOPY) return false;
        begin_ = reinterpret_cast<Address>(region.BaseAddress);
        end_ = begin_ + region.RegionSize;
        return address >= begin_ && address < end_ && bytes <= end_ - address;
    }
private:
    Address begin_{}, end_{};
};

std::vector<Address> entries(Address source, std::size_t maximum) {
    const auto range = get<Range>(source);
    if (!range.begin || range.end < range.begin || range.end > range.capacity ||
        (range.end - range.begin) % sizeof(Address) || range.end - range.begin > maximum * sizeof(Address)) return {};
    std::vector<Address> result((range.end - range.begin) / sizeof(Address));
    if (!read(range.begin, result.data(), result.size() * sizeof(Address))) return {};
    return result;
}

std::vector<Address> models(Address manager) {
    auto result = entries(manager, VMOD_SIMULATION_MODEL_LIMIT);
    const auto primitives = entries(get(manager + 0x20) + 0x94, VMOD_SIMULATION_MODEL_LIMIT);
    result.insert(result.end(), primitives.begin(), primitives.end());
    if (result.size() > VMOD_SIMULATION_MODEL_LIMIT) return {};
    return result;
}

template<std::size_t Size> bool copy_name(Address source, char (&target)[Size]) noexcept {
    const auto range = get<Range>(source);
    if (!range.begin || range.end <= range.begin || range.end > range.capacity || range.end - range.begin >= Size) return false;
    std::memset(target, 0, Size);
    return read(range.begin, target, range.end - range.begin);
}

template<class Value> void store(Address address, const Value& value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

void refresh_model(Address image, Address model) noexcept {
    reinterpret_cast<Method>(image + 0x96BD0)(model);
    reinterpret_cast<Method>(image + 0x93BF0)(model);
}

}

bool SimulatedScene::current(const Root& root) const noexcept {
    return scene_ && root.root == root_ && root.scene == scene_ && root.manager == manager_ && !root.pending &&
        is_track_scene(image_, scene_) && get(scene_ + scene_camera) == camera_;
}

bool SimulatedScene::model_current(const Model& model) const noexcept {
    if (get(model.owner + 8) != model.object || get(model.object) != image_ + model_table) return false;
    for (std::size_t index = 0; index < render_parts.size(); ++index)
        if (get(model.object + render_parts[index]) != model.parts[index].address) return false;
    return true;
}

bool SimulatedScene::nodes_current(const Model& model) const {
    return std::ranges::equal(entries(model.object + primary_nodes, VMOD_SIMULATION_POINTS),
        model.nodes, {}, std::identity{}, &Node::address);
}

bool SimulatedScene::prepare(const Root& root, uint64_t generation) {
    if (!generation || root.pending || !root.scene || !is_track_scene(image_, root.scene)) return false;
    const auto owners = models(root.manager);
    if (generation_ == generation && current(root) && ready_) {
        const auto valid = std::ranges::equal(owners, models_, {}, std::identity{}, &Model::owner)
            && std::ranges::all_of(models_, [&](const Model& model) { return model_current(model) && nodes_current(model); })
            && std::ranges::equal(entries(camera_, 128), layers_, [](Address wrapper, const Layer& layer) {
                return wrapper == layer.wrapper && get(wrapper + 0x18) == layer.node;
            })
            && entries(root.manager + 0x14, 128) == scene_layers_;
        if (valid) return true;
    }
    if (!clear(root)) return false;
    root_ = root.root; scene_ = root.scene; manager_ = root.manager; camera_ = get(scene_ + scene_camera); generation_ = generation;
    original_ticks_ = get<uint32_t>(scene_ + 0x10C);
    if (!camera_ || !writable(camera_ + camera_position, sizeof(camera_position_)) || !writable(scene_ + 0x10C, 4) ||
        !read(camera_ + camera_position, camera_position_.data(), sizeof(camera_position_))) return false;
    for (const auto owner : owners) {
        const auto table = get(owner);
        const auto kind = table == image_ + human_table ? VMOD_SIMULATION_HUMAN : table == image_ + primitive_table
            ? VMOD_SIMULATION_PRIMITIVE : table == image_ + animated_primitive_table ? VMOD_SIMULATION_ANIMATED_PRIMITIVE : 0;
        if (!kind) return false;
        Model model;
        model.owner = owner; model.object = get(owner + 8);
        if (get(model.object) != image_ + model_table || !writable(model.object + visible, 1)) return false;
        model.description.generation = generation; model.description.id = static_cast<uint32_t>(models_.size() + 1);
        model.description.kind = kind;
        for (std::size_t index = 0; index < render_parts.size(); ++index) {
            const auto part = get(model.object + render_parts[index]);
            if (get(part) != image_ + render_part_tables[index] || !writable(part + visible, 1)) return false;
            model.parts[index] = {part, get<uint8_t>(part + visible)};
        }
        if (kind == VMOD_SIMULATION_HUMAN && !copy_name(get(owner + 0x38) + 0x20, model.description.name)) return false;
        const auto nodes = entries(model.object + primary_nodes, VMOD_SIMULATION_POINTS);
        if (nodes.empty()) return false;
        for (const auto node : nodes) {
            Node saved{node};
            if (!writable(node, sizeof(saved.original)) || !copy_name(node + node_name, saved.name) ||
                !read(node, saved.original.data(), sizeof(saved.original))) return false;
            model.nodes.push_back(saved);
        }
        model.description.point_count = static_cast<uint32_t>(model.nodes.size());
        model.visible = get<uint8_t>(model.object + visible);
        models_.push_back(std::move(model));
    }
    scene_layers_ = entries(root.manager + 0x14, 128);
    for (const auto wrapper : entries(camera_, 128)) {
        Layer layer;
        layer.wrapper = wrapper; layer.node = get(wrapper + 0x18);
        if (!layer.node || !writable(wrapper + 4, layer.easing.size()) || !read(wrapper + 4, layer.easing.data(), layer.easing.size()) ||
            !read(layer.node + 0x20, &layer.scale, sizeof(layer.scale))) return false;
        layers_.push_back(layer);
    }
    ready_ = !models_.empty() && !layers_.empty();
    return ready_;
}

vmod_status SimulatedScene::entity(const Root& root, uint64_t generation, uint32_t index, vmod_simulation_entity& output) {
    if (!prepare(root, generation)) return VMOD_NOT_SUPPORTED;
    if (index >= models_.size()) return VMOD_NOT_FOUND;
    const auto& model = models_[index];
    if (model.nodes.size() > VMOD_SCENE_POINTS) return VMOD_LIMIT;
    output = {};
    output.generation = model.description.generation; output.id = model.description.id; output.kind = model.description.kind;
    std::ranges::copy(model.description.name, output.name); output.point_count = model.description.point_count;
    for (std::size_t index = 0; index < model.nodes.size(); ++index) {
        std::ranges::copy(model.nodes[index].name, output.names[index]);
        for (std::size_t axis = 0; axis < 3; ++axis) output.points[index][axis] = static_cast<float>(model.nodes[index].original[0][axis]);
    }
    return VMOD_OK;
}

vmod_status SimulatedScene::model(const Root& root, uint64_t generation, uint32_t index, vmod_simulation_model& output,
                                  std::span<vmod_simulation_point> points) {
    if (points.size() > VMOD_SIMULATION_POINTS) return VMOD_INVALID_ARGUMENT;
    if (!prepare(root, generation)) return VMOD_NOT_SUPPORTED;
    if (index >= models_.size()) return VMOD_NOT_FOUND;
    const auto& model = models_[index];
    output = model.description;
    if (points.empty()) return VMOD_OK;
    if (points.size() < model.nodes.size()) return VMOD_LIMIT;
    for (std::size_t index = 0; index < model.nodes.size(); ++index) {
        std::ranges::copy(model.nodes[index].name, points[index].name);
        for (std::size_t axis = 0; axis < 3; ++axis) points[index].position[axis] = static_cast<float>(model.nodes[index].original[0][axis]);
    }
    return VMOD_OK;
}

vmod_status SimulatedScene::model_runner(const Root& root, uint64_t generation, uint32_t entity, uint32_t& runner) {
    if (!prepare(root, generation)) return VMOD_NOT_SUPPORTED;
    if (!entity || entity > models_.size()) return VMOD_NOT_FOUND;
    const auto& model = models_[entity - 1];
    if (model.description.kind == VMOD_SIMULATION_HUMAN) return VMOD_NOT_FOUND;
    const auto registry = entries(get(root.manager + 0x20) + 0x38, VMOD_SIMULATION_RUNNER_LIMIT);
    const auto found = std::ranges::find(registry, model.owner + 0x28);
    if (found == registry.end()) return VMOD_NOT_FOUND;
    runner = static_cast<uint32_t>(found - registry.begin() + 1);
    return VMOD_OK;
}

void SimulatedScene::refresh_camera() const noexcept {
    reinterpret_cast<Method>(image_ + 0x46F30)(camera_);
    for (const auto layer : scene_layers_) reinterpret_cast<Method>(image_ + 0x111D40)(layer);
}

vmod_status SimulatedScene::apply(const Root& root, uint64_t generation, const vmod_simulation_scene& frame) {
    if (frame.generation != generation || !prepare(root, generation)) return VMOD_NOT_FOUND;
    if (frame.sequence < sequence_ || frame.model_count != models_.size()) return VMOD_INVALID_ARGUMENT;
    std::vector<std::vector<std::size_t>> mapping;
    for (uint32_t index = 0; index < frame.model_count; ++index) {
        const auto& pose = frame.models[index];
        if (!pose.entity || pose.entity > models_.size()) return VMOD_NOT_FOUND;
        const auto& model = models_[pose.entity - 1];
        if (pose.point_count != model.nodes.size()) {
            report_simulation_rejection("model_point_count", VMOD_NOT_SUPPORTED,
                {{"entity", pose.entity}, {"submitted", pose.point_count}, {"native", model.nodes.size()}, {"generation", generation}});
            return VMOD_NOT_SUPPORTED;
        }
        std::vector<std::size_t> points;
        for (const auto& node : model.nodes) {
            const auto native_index = static_cast<std::size_t>(&node - model.nodes.data());
            uint32_t point{};
            for (; point < pose.point_count; ++point)
                if (std::string_view(model.nodes[native_index].name) == pose.names[point]) break;
            if (point == pose.point_count) {
                report_simulation_rejection("model_node_name", VMOD_NOT_SUPPORTED,
                    {{"entity", pose.entity}, {"missing_native_node", model.nodes[native_index].name}, {"generation", generation}});
                return VMOD_NOT_SUPPORTED;
            }
            points.push_back(point);
        }
        mapping.push_back(std::move(points));
    }
    const bool continuing = active_;
    active_ = true;
    for (uint32_t index = 0; index < frame.model_count; ++index) {
        const auto& pose = frame.models[index];
        const auto& model = models_[pose.entity - 1];
        for (std::size_t node = 0; node < model.nodes.size(); ++node) {
            const auto point = mapping[index][node];
            Position now{pose.points[point][0], pose.points[point][1], pose.points[point][2]};
            Position before{pose.previous[point][0], pose.previous[point][1], pose.previous[point][2]};
            store(model.nodes[node].address + current_position, now);
            store(model.nodes[node].address + previous_position, before);
        }
        store<uint8_t>(model.object + visible, static_cast<uint8_t>(pose.visible));
        reinterpret_cast<void (__thiscall*)(Address, uint32_t)>(image_ + 0x972F0)(model.object, pose.visible);
        refresh_model(image_, model.object);
    }
    if (frame.zoom != zoom_) {
        for (const auto& layer : layers_)
            reinterpret_cast<void (__thiscall*)(Address, float, uint32_t)>(image_ + 0x1194F0)(layer.wrapper, frame.zoom, continuing ? 0u : 1u);
        zoom_ = frame.zoom;
    }
    store(camera_ + camera_position, Position{frame.camera[0], frame.camera[1], frame.camera[2]});
    refresh_camera();
    sequence_ = frame.sequence; ticks_ = frame.elapsed_ticks; state_ = frame.state;
    store(scene_ + 0x10C, ticks_);
    std::ranges::copy(frame.animation, animation_.begin());
    actor_state_present_ = frame.size == sizeof(vmod_simulation_scene) && frame.actor_state_present;
    actor_state_ = actor_state_present_ ? frame.actor : vmod_simulation_actor{};
    active_ = true;
    return VMOD_OK;
}

bool SimulatedScene::project_actor(const Root& root, vmod_scene_actor& actor) const noexcept {
    if (!active_ || !actor_state_present_ || !current(root)) return false;
    actor.flags = actor_state_.flags;
    actor.run_window = actor_state_.run_window;
    actor.direction = actor_state_.direction;
    actor.motion_frame = actor_state_.motion_frame;
    actor.motion_step = actor_state_.motion_step;
    actor.motion_divisions = actor_state_.motion_divisions;
    actor.contact_count = 0;
    return true;
}

vmod_status SimulatedScene::pose(const Root& root, const vmod_scene_frame& frame, std::span<const Address> nodes,
                                 const vmod_local_pose& pose) {
    if (!active_ || !current(root) || frame.state != VMOD_SCENE_PLAYING || pose.generation != generation_
        || frame.generation != generation_ || pose.sequence != frame.sequence || pose.mesh_revision != frame.mesh_revision
        || !pose.point_count || pose.point_count > VMOD_SCENE_POINTS || nodes.size() != pose.point_count
        || frame.point_count != pose.point_count || !pose.points) return VMOD_NOT_FOUND;
    const auto model = std::ranges::find_if(models_, [&](const auto& candidate) {
        return candidate.description.kind == VMOD_SIMULATION_HUMAN
            && std::ranges::is_permutation(nodes, candidate.nodes, {}, std::identity{}, &Node::address);
    });
    const auto owners = models(root.manager);
    if (model == models_.end() || std::ranges::find(owners, model->owner) == owners.end()
        || !model_current(*model) || !nodes_current(*model)) return VMOD_NOT_FOUND;
    std::array<std::array<Position, 2>, VMOD_SCENE_POINTS> updated;
    PoseRegion region;
    for (std::size_t node = 0; node < nodes.size(); ++node) {
        if (!region.contains(nodes[node], sizeof(updated[node]))) return VMOD_NOT_FOUND;
        std::memcpy(updated[node].data(), reinterpret_cast<const void*>(nodes[node]), sizeof(updated[node]));
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const auto target = pose.points[node][axis];
            if (!std::isfinite(target)) return VMOD_INVALID_ARGUMENT;
            updated[node][1][axis] += target - updated[node][0][axis];
            updated[node][0][axis] = target;
        }
    }
    for (std::size_t node = 0; node < nodes.size(); ++node) store(nodes[node], updated[node]);
    refresh_model(image_, model->object);
    return VMOD_OK;
}

bool SimulatedScene::clear(const Root& root) noexcept {
    if (active_ && current(root)) {
        try {
            const auto owners = models(root.manager);
            for (const auto& model : models_) {
                if (std::ranges::find(owners, model.owner) == owners.end() || !model_current(model)) continue;
                const auto nodes = entries(model.object + primary_nodes, VMOD_SIMULATION_POINTS);
                for (const auto& node : model.nodes)
                    if (std::ranges::find(nodes, node.address) != nodes.end()) store(node.address, node.original);
                store<uint8_t>(model.object + visible, model.visible);
                for (const auto& part : model.parts) store<uint8_t>(part.address + visible, part.visible);
                refresh_model(image_, model.object);
            }
            const auto wrappers = entries(camera_, 128);
            for (const auto& layer : layers_) {
                if (std::ranges::find(wrappers, layer.wrapper) == wrappers.end() || get(layer.wrapper + 0x18) != layer.node) continue;
                std::memcpy(reinterpret_cast<void*>(layer.wrapper + 4), layer.easing.data(), layer.easing.size());
                reinterpret_cast<void (__thiscall*)(Address, float)>(get(get(layer.node) + 0x34))(layer.node, layer.scale);
            }
            store(camera_ + camera_position, camera_position_);
            store(scene_ + 0x10C, original_ticks_);
            scene_layers_ = entries(root.manager + 0x14, 128);
            refresh_camera();
        } catch (...) {
            return false;
        }
    }
    models_.clear(); layers_.clear(); scene_layers_.clear(); root_ = scene_ = manager_ = camera_ = 0;
    generation_ = sequence_ = 0; ticks_ = 0; active_ = ready_ = false; zoom_ = 0;
    return true;
}

}