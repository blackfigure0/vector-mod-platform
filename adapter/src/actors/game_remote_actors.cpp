#include "game_remote_actors.hpp"
#include "game_wardrobe.hpp"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr auto visit_slot = 1u + 0x130u / sizeof(Address);
constexpr unsigned capture_attempt_limit = 8;

using Method = void (__thiscall*)(Address);
using FlagMethod = void (__thiscall*)(Address, uint32_t);

constexpr std::array required_names{
    "NHip_1", "NHip_2", "NStomach", "NChest", "NNeck", "NShoulder_1", "NShoulder_2",
    "NKnee_1", "NKnee_2", "NAnkle_1", "NAnkle_2", "NToe_1", "NHeel_1", "NToeTip_1", "NToeS_1",
    "NHeel_2", "NToe_2", "NToeTip_2", "NToeS_2", "NElbow_1", "NElbow_2", "NWrist_1", "NWrist_2",
    "NKnuckles_1", "NFingertips_1", "NKnucklesS_1", "NKnuckles_2", "NFingertips_2", "NKnucklesS_2",
    "NHead", "NTop", "NChestS_1", "NChestS_2", "NStomachS_1", "NStomachS_2",
    "NChestF", "NStomachF", "NPelvisF", "NHeadS_1", "NHeadS_2", "NHeadF", "NPivot"};

struct Range {
    Address start;
    Address end;
    Address capacity;
};

bool valid_range(const Range& range, size_t limit) noexcept {
    return range.start && range.end > range.start && range.end <= range.capacity
        && range.end - range.start <= limit;
}

std::string node_name(Address node) {
    const auto name = get<Range>(node + 0x40);
    if (!valid_range(name, 96)) return {};
    std::string result(name.end - name.start, '\0');
    if (!read(name.start, result.data(), result.size())) return {};
    return result;
}

int point_index(const vmod_remote_actor& pose, std::string_view name) noexcept {
    for (uint32_t index = 0; index < pose.point_count; ++index) {
        if (name == pose.names[index]) return static_cast<int>(index);
    }
    return -1;
}

bool is_scene_helper(std::string_view name) noexcept {
    return name == "COM" || name == "Camera" || name == "DetectorH" || name == "DetectorV";
}

Address owned_parent(Address node) noexcept {
    Address parent{};
    std::memcpy(&parent, reinterpret_cast<const void*>(node + 0xAC), sizeof(parent));
    return parent;
}

}

thread_local RemoteActors* RemoteActors::grouped_{};

RemoteActors::RemoteActors(Address image, PhantomComposite& composite, PhantomComposite::StackCall stack_call) noexcept
    : image_(image), composite_(composite), native_model_(image), renderer_(image, composite, stack_call) {}

bool RemoteActors::attach_group(Address& group) noexcept {
    if (grouped_ && grouped_ != this) return false;
    using Constructor = Address (__cdecl*)();
    using Add = void (__thiscall*)(Address, Address, int);
    group = reinterpret_cast<Constructor>(image_ + 0x32C30)();
    if (!group) return false;
    reinterpret_cast<Method>(image_ + 0x38310)(group);
    const auto table = get(group);
    if (!original_table_) {
        if (!table || !read(table - sizeof(Address), group_table_.data(), sizeof(group_table_))
            || group_table_[visit_slot] != image_ + 0x37B80) {
            detach_group(group);
            return false;
        }
        original_table_ = table;
        group_table_[visit_slot] = reinterpret_cast<Address>(&visit_group);
    }
    if (table != original_table_) {
        detach_group(group);
        return false;
    }
    *reinterpret_cast<Address*>(group) = reinterpret_cast<Address>(group_table_.data() + 1);
    const auto order = get<int>(get(binding_.actor + 8) + 0xA4);
    reinterpret_cast<Add>(image_ + 0x364F0)(binding_.parent, group, order);
    if (get(group + 0xAC) != binding_.parent) {
        detach_group(group);
        return false;
    }
    grouped_ = this;
    return true;
}

void RemoteActors::detach_group(Address& owned_group) noexcept {
    if (const auto group = std::exchange(owned_group, 0)) {
        if (original_table_ && get(group) == reinterpret_cast<Address>(group_table_.data() + 1)) {
            *reinterpret_cast<Address*>(group) = original_table_;
        }
        if (get(group + 0xAC)) reinterpret_cast<FlagMethod>(image_ + 0x372D0)(group, 1);
        reinterpret_cast<Method>(image_ + 0x38300)(group);
    }
}

void __fastcall RemoteActors::visit_group(Address node, void*) noexcept {
    const auto owner = grouped_;
    if (!owner || node != owner->group_) return;
    owner->render();
}

void RemoteActors::render() noexcept {
    items_.clear();
    for (const auto slot : order_) {
        const auto& graph = graphs_[slot];
        if (!graph.object || !graph.visible) continue;
        items_.push_back({graph.object, slot, graph.native || graph.pose_requires_native, individual_ ? graph.opacity : 1.f});
    }
    const bool shared = !individual_ && opacity_ < 1.f;
    const auto result = renderer_.render(items_, shared, opacity_);
    if (result == RemoteRenderResult::complete) return;
    for (auto& item : items_) {
        if (item.native) continue;
        make_native(graphs_[item.slot], item.slot);
        apply(graphs_[item.slot]);
        item.native = true;
    }
    if (result == RemoteRenderResult::failed
        || renderer_.render(items_, shared, opacity_) != RemoteRenderResult::complete) render_status_ = VMOD_START_FAILED;
}

RemoteActors::Binding RemoteActors::binding(const Root& view, uint64_t generation) const noexcept {
    const auto actor = local_player(image_, view);
    const auto source = get(actor + 8);
    const auto parent = get(source + 0xAC);
    if (!actor || !parent || get(source + 0xB9C) != actor || !get(parent)) return {};
    return {view.root, view.scene, view.manager, actor, parent, generation};
}

void RemoteActors::synchronize(const Root& view, uint64_t generation) noexcept {
    const auto& cached = rejection_binding_.generation ? rejection_binding_ : binding_;
    if (cached.generation && (view.pending || cached.generation != generation || cached.root != view.root
        || cached.scene != view.scene || cached.manager != view.manager)) clear();
}

vmod_status RemoteActors::draw(const Root& view, uint64_t generation, std::span<const vmod_remote_actor> poses,
                              const SceneActor& effects, float opacity, std::span<const float> opacities) noexcept {
    if (poses.empty() || opacity == 0.f) {
        clear_models();
        return VMOD_OK;
    }
    if (const auto status = std::exchange(render_status_, VMOD_OK); status != VMOD_OK) {
        clear_models();
        return status;
    }
    const bool individual = !opacities.empty();
    const bool translucent = (!individual && opacity < 1.f) || std::ranges::any_of(opacities, [](float value) {
        return value > 0.f && value < 1.f;
    });
    if (translucent && !renderer_.translucency_available() && !composite_.available()) return VMOD_NOT_SUPPORTED;
    const auto current = binding(view, generation);
    if (rejection_binding_ != current) {
        clear();
        rejection_binding_ = current;
    }
    if (binding_ != current || (group_ && owned_parent(group_) != current.parent)) clear_models();
    binding_ = current;
    if (!binding_.generation) return VMOD_NOT_FOUND;
    individual_ = individual;
    opacity_ = opacity;

    try {
        if (rejection_count_ && std::ranges::any_of(poses, [&](const auto& pose) { return rejected(pose); })) {
            clear_models();
            return VMOD_NOT_SUPPORTED;
        }
        order_.reserve(graphs_.size());
        items_.reserve(graphs_.size());
        if (!group_ && !attach_group(group_)) {
            clear_models();
            return VMOD_NOT_SUPPORTED;
        }
        for (auto& graph : graphs_) {
            graph.visible = graph.object && std::ranges::any_of(poses, [&](const auto& pose) {
                return pose.player == graph.player;
            });
        }
        sweep();
        double height = 0.;
        for (size_t index = 0; index < poses.size(); ++index) {
            const auto& pose = poses[index];
            auto graph = std::ranges::find_if(graphs_, [&](const Graph& current) {
                return current.object && current.player == pose.player;
            });
            if (graph == graphs_.end()) graph = std::ranges::find(graphs_, Address{0}, &Graph::object);
            if (graph == graphs_.end()) {
                clear_models();
                return VMOD_LIMIT;
            }
            const auto slot = static_cast<size_t>(graph - graphs_.begin());
            if (graph->object && (graph->rgb != pose.rgb || graph->outfit.body != pose.body
                                  || graph->outfit.layers != pose.layers)) retire(*graph, slot);
            if (!graph->object && !create(*graph, slot, pose)) {
                clear_models();
                return VMOD_NOT_SUPPORTED;
            }
            if (!map_pose(*graph, pose)) {
                remember_rejection(pose);
                clear_models();
                return VMOD_NOT_SUPPORTED;
            }
            graph->opacity = individual ? opacities[index] : opacity;
            position(*graph, pose);
            const bool shock = pose.flags & VMOD_REMOTE_SHOCK;
            if (shock) make_native(*graph, slot);
            const bool captured = graph->native && graph->capturable;
            if (captured) capture(*graph, slot);
            graph->pose_requires_native = false;
            if (graph->native) {
                if (!captured) apply(*graph);
            } else {
                if (!height) height = native_model_.height();
                graph->pose_requires_native = std::ranges::any_of(graph->nodes, [](const Node& node) {
                    return node.derived && node.point_index < 0;
                }) || !graph->model.skin(graph->positions, height, renderer_.nodes(slot));
                if (graph->pose_requires_native) apply(*graph);
            }
            graph->visible = true;
            if (!shock) graph->shocked = false;
            else if (!graph->shocked) graph->shocked = effects.shock_model(view, graph->object);
        }
        return VMOD_OK;
    } catch (...) {
        clear_models();
        return VMOD_START_FAILED;
    }
}

bool RemoteActors::rejected(const vmod_remote_actor& pose) const noexcept {
    return std::ranges::any_of(std::span(rejected_).first(rejection_count_), [&](const RejectedPose& entry) {
        return !entry.names.empty() && entry.player == pose.player && entry.rgb == pose.rgb
            && entry.outfit.body == pose.body && entry.outfit.layers == pose.layers
            && entry.names.size() == pose.point_count
            && std::memcmp(entry.names.data(), pose.names, entry.names.size() * sizeof(entry.names[0])) == 0;
    });
}

void RemoteActors::remember_rejection(const vmod_remote_actor& pose) {
    RejectedPose entry{pose.player, pose.rgb, {pose.body, pose.layers}, {}};
    entry.names.resize(pose.point_count);
    std::memcpy(entry.names.data(), pose.names, entry.names.size() * sizeof(entry.names[0]));
    rejected_[next_rejection_] = std::move(entry);
    next_rejection_ = (next_rejection_ + 1) % rejected_.size();
    rejection_count_ = std::min(rejection_count_ + 1, rejected_.size());
}

bool RemoteActors::map_pose(Graph& graph, const vmod_remote_actor& pose) {
    const std::span names(pose.names, pose.point_count);
    static_assert(sizeof(graph.pose_layout[0]) == sizeof(pose.names[0]));
    if (graph.pose_layout.size() == names.size()
        && std::memcmp(graph.pose_layout.data(), names.data(), names.size_bytes()) == 0) return true;
    if (!std::ranges::all_of(required_names, [&](auto name) { return point_index(pose, name) >= 0; })) return false;
    for (auto& node : graph.nodes) {
        node.point_index = point_index(pose, node.name);
        if (node.point_index < 0 && !is_scene_helper(node.name) && !node.derived) return false;
    }
    graph.pose_layout.resize(pose.point_count);
    std::memcpy(graph.pose_layout.data(), names.data(), names.size_bytes());
    graph.pivot_index = point_index(pose, "NPivot");
    return true;
}

bool RemoteActors::create(Graph& graph, size_t slot, const vmod_remote_actor& pose) {
    if (pose.body == VMOD_MODEL_INFECTED && pose.layers == 0 && pose.rgb == 0) {
        const auto ready = std::ranges::find_if(prepared_, [](const Graph& item) { return item.object != 0; });
        if (ready != prepared_.end()) {
            graph = std::move(*ready);
            *ready = {};
            graph.player = pose.player;
            using Add = void (__thiscall*)(Address, Address, int);
            const auto order = get<int>(get(binding_.actor + 8) + 0xA4);
            reinterpret_cast<Add>(image_ + 0x364F0)(group_, graph.object, order);
            if (get(graph.object + 0xAC) != group_) return false;
            order_.push_back(static_cast<uint8_t>(slot));
            return true;
        }
    }
    if (!construct(graph, pose, group_)) return false;
    order_.push_back(static_cast<uint8_t>(slot));
    return true;
}

bool RemoteActors::construct(Graph& graph, const vmod_remote_actor& pose, Address parent) {
    graph.outfit = {pose.body, pose.layers};
    graph.player = pose.player;
    graph.rgb = pose.rgb;
    graph.object = construct_player_model(image_, binding_.actor, parent, pose.rgb, graph.outfit);
    if (!graph.object || get(graph.object + 0xAC) != parent) return false;

    const auto range = get<Range>(graph.object + 0x174);
    if (!valid_range(range, sizeof(Address) * VMOD_SCENE_POINTS) || (range.end - range.start) % sizeof(Address)) {
        return false;
    }
    graph.nodes.reserve((range.end - range.start) / sizeof(Address));
    std::array<Address, VMOD_SCENE_POINTS> derived{};
    size_t derived_count = 0;
    if (pose.body == VMOD_MODEL_INFECTED && pose.layers == 0) {
        const auto macros = get<Range>(graph.object + 0x168);
        if (macros.start != macros.end) {
            if (!valid_range(macros, sizeof(derived)) || (macros.end - macros.start) % sizeof(Address)) return false;
            derived_count = (macros.end - macros.start) / sizeof(Address);
            if (!read(macros.start, derived.data(), derived_count * sizeof(Address))) return false;
        }
    }
    for (Address entry = range.start; entry < range.end; entry += sizeof(Address)) {
        const auto address = get(entry);
        auto name = node_name(address);
        NodePosition position{};
        if (name.empty() || !read(address, position.data(), sizeof(position))) return false;
        const bool generated = std::find(derived.begin(), derived.begin() + derived_count, address)
            != derived.begin() + derived_count;
        graph.nodes.push_back({address, std::move(name), position, -1, generated});
    }
    if (!std::ranges::all_of(required_names, [&](std::string_view name) {
            return std::ranges::any_of(graph.nodes, [&](const Node& node) { return node.name == name; });
        })) return false;

    const auto pivot = std::ranges::find(graph.nodes, "NPivot", &Node::name)->pivot_offset;
    for (auto& node : graph.nodes) {
        for (size_t axis = 0; axis < pivot.size(); ++axis) node.pivot_offset[axis] -= pivot[axis];
    }
    graph.positions.resize(graph.nodes.size());
    graph.native = true;
    graph.capturable = renderer_.available();
    graph.capture_attempts = 0;
    return true;
}

void RemoteActors::position(Graph& graph, const vmod_remote_actor& pose) noexcept {
    const auto& pivot = pose.points[graph.pivot_index];
    const bool planar = pose.flags & VMOD_REMOTE_PLANAR_POSE;
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        const auto& node = graph.nodes[index];
        auto& position = graph.positions[index];
        if (node.point_index >= 0) {
            std::ranges::copy(pose.points[node.point_index], position.begin());
        } else {
            for (size_t axis = 0; axis < position.size(); ++axis) position[axis] = pivot[axis] + node.pivot_offset[axis];
        }
        if (planar) position[2] = node.pivot_offset[2];
    }
}

void RemoteActors::apply(const Graph& graph) noexcept {
    for (size_t index = 0; index < graph.nodes.size(); ++index) {
        std::memcpy(reinterpret_cast<void*>(graph.nodes[index].address), graph.positions[index].data(),
                    sizeof(graph.positions[index]));
    }
    reinterpret_cast<Method>(image_ + 0x96BD0)(graph.object);
    reinterpret_cast<Method>(image_ + 0x93BF0)(graph.object);
    reinterpret_cast<FlagMethod>(image_ + 0x972F0)(graph.object, 1);
}

void RemoteActors::capture(Graph& graph, size_t slot) {
    apply(graph);
    const auto result = native_model_.capture(graph.object, graph.model);
    if (result == CaptureResult::retry && ++graph.capture_attempts < capture_attempt_limit) return;
    if (result != CaptureResult::ready) {
        graph.capturable = false;
        return;
    }
    const auto textures = native_model_.textures(graph.object);
    const std::array names{native_model_.texture_name(textures[0]), native_model_.texture_name(textures[1])};
    if (!names[0] || !names[1]) {
        graph.capturable = ++graph.capture_attempts < capture_attempt_limit;
        return;
    }
    graph.capturable = false;
    renderer_.assign(slot, graph.model, names);
    graph.native = false;
}

void RemoteActors::make_native(Graph& graph, size_t slot) noexcept {
    graph.capturable = false;
    if (graph.native) return;
    graph.native = true;
    renderer_.release(slot);
}

void RemoteActors::detach(Graph& graph, size_t slot) noexcept {
    if (slot < graphs_.size()) renderer_.release(slot);
    std::erase(order_, static_cast<uint8_t>(slot));
    if (const auto object = std::exchange(graph.object, 0)) {
        if (get(object + 0xAC)) reinterpret_cast<FlagMethod>(image_ + 0x372D0)(object, 1);
        reinterpret_cast<Method>(image_ + 0x38300)(object);
    }
    graph.nodes.clear();
    graph.pose_layout.clear();
    graph.positions.clear();
    graph.model = {};
    graph.visible = false;
    graph.shocked = false;
    graph.native = true;
    graph.capturable = false;
    graph.capture_attempts = 0;
}

void RemoteActors::retire(Graph& graph, size_t slot) noexcept {
    if (preparing_ && graph.object && !graph.shocked && graph.outfit.body == VMOD_MODEL_INFECTED
        && graph.outfit.layers == 0 && graph.rgb == 0) {
        const auto ready = std::ranges::find(prepared_, Address{0}, &Graph::object);
        if (ready != prepared_.end()) {
            renderer_.release(slot);
            std::erase(order_, static_cast<uint8_t>(slot));
            if (get(graph.object + 0xAC)) reinterpret_cast<FlagMethod>(image_ + 0x372D0)(graph.object, 0);
            graph.pose_layout.clear();
            graph.visible = graph.shocked = graph.pose_requires_native = false;
            graph.native = true;
            graph.capturable = renderer_.available();
            graph.capture_attempts = 0;
            graph.model = {};
            *ready = std::move(graph);
            graph = {};
            return;
        }
    }
    detach(graph, slot);
}

vmod_status RemoteActors::prepare_infected(const Root& view, uint64_t generation) noexcept {
    const auto current = binding(view, generation);
    if (view.pending || !current.generation || !current.actor) return VMOD_NOT_FOUND;
    if (binding_ != current) clear();
    binding_ = current;
    rejection_binding_ = current;
    preparing_ = true;
    const auto active = std::ranges::count_if(graphs_, [](const Graph& graph) {
        return graph.object && graph.outfit.body == VMOD_MODEL_INFECTED && graph.outfit.layers == 0 && graph.rgb == 0;
    });
    const auto ready = std::ranges::count_if(prepared_, [](const Graph& graph) { return graph.object != 0; });
    if (active + ready >= VMOD_REMOTE_ACTOR_LIMIT) return VMOD_OK;
    const auto slot = std::ranges::find(prepared_, Address{0}, &Graph::object);
    if (slot == prepared_.end()) return VMOD_OK;
    try {
        const vmod_remote_actor pose{.body = VMOD_MODEL_INFECTED};
        if (!construct(*slot, pose, binding_.parent)) {
            detach(*slot, graphs_.size());
            return VMOD_NOT_SUPPORTED;
        }
        reinterpret_cast<FlagMethod>(image_ + 0x372D0)(slot->object, 0);
        return active + ready + 1 >= VMOD_REMOTE_ACTOR_LIMIT ? VMOD_OK : VMOD_LIMIT;
    } catch (...) {
        clear();
        return VMOD_START_FAILED;
    }
}


void RemoteActors::sweep() noexcept {
    for (size_t slot = 0; slot < graphs_.size(); ++slot) {
        if (!graphs_[slot].visible) retire(graphs_[slot], slot);
    }
}

void RemoteActors::clear_models() noexcept {
    for (size_t slot = 0; slot < graphs_.size(); ++slot) retire(graphs_[slot], slot);
    detach_group(group_);
    if (grouped_ == this) grouped_ = nullptr;
    original_table_ = 0;
    individual_ = false;
    render_status_ = VMOD_OK;
}

void RemoteActors::clear() noexcept {
    preparing_ = false;
    clear_models();
    for (auto& graph : prepared_) detach(graph, graphs_.size());
    binding_ = {};
    for (auto& entry : rejected_) entry.names.clear();
    rejection_binding_ = {};
    next_rejection_ = 0;
    rejection_count_ = 0;
}

}