#include "game_capture.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vmod/debug_session.hpp>

namespace vector_platform::game {
namespace {

using Matrix = std::array<float, 6>;

constexpr Address model_layer_table = 0x25685C;
constexpr Address tick_offset = 0x10C;
constexpr Address pause_offset = 0x108;
constexpr std::array<Address, 2> award_list_offsets{0x44, 0x60};
constexpr Address bonus_table = 0x254CA8;
constexpr Address bonus_kind_offset = 0x70;
constexpr Address trick_table = 0x246954;
constexpr Address item_center_offset = 0x78;
constexpr Address trick_origin_offset = 0xF0;
constexpr Address trick_item_offset = 0x1BC;
constexpr uint32_t max_native_awards = 512;

bool finite_coordinate(double value) noexcept {
    return std::abs(value) <= 1e7;
}

bool valid_node_name(std::string_view name) noexcept {
    return !name.empty() && std::ranges::all_of(name, [](char character) {
        return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z')
            || (character >= '0' && character <= '9') || character == '_' || character == '-';
    });
}

Matrix compose(Matrix outer, Matrix inner) noexcept {
    const auto [a, b, c, d, x, y] = outer;
    const auto [e, f, g, h, u, v] = inner;
    return {a*e+c*f, b*e+d*f, a*g+c*h, b*g+d*h, a*u+c*v+x, b*u+d*v+y};
}

std::optional<Matrix> transform(Address layer, Address root) noexcept {
    Matrix matrix{1, 0, 0, 1, 0, 0};
    Address node = layer;
    for (unsigned depth = 0; node && depth < 24; ++depth) {
        const auto current = read_value<Matrix>(node + 0x54);
        if (!current || !std::ranges::all_of(*current, finite_coordinate)) return {};
        matrix = compose(*current, matrix);
        if (node == root) return matrix;
        node = get(node + 0xAC);
    }
    return {};
}

}

void SceneCapture::capture(const Snapshot& snapshot, const Root& view, double seconds,
                           uint32_t terminal, uint32_t elapsed, bool allows_pause) noexcept {
    captured_actor_ = 0;
    const bool same_level = frame_.generation == snapshot.generation;
    if (!same_level || snapshot.state == FrameState::loading || snapshot.state == FrameState::menu) frame_ = {};
    frame_.sequence = snapshot.sequence;
    frame_.generation = snapshot.generation;
    frame_.seconds = seconds;
    frame_.state = static_cast<uint32_t>(snapshot.state);
    std::ranges::copy(snapshot.level, frame_.level);
    std::ranges::copy(snapshot.animation, frame_.animation);
    if (snapshot.state == FrameState::playing || snapshot.state == FrameState::dead) {
        if (terminal) frame_.state = terminal;
        else if (snapshot.state == FrameState::playing && allows_pause && get<uint8_t>(view.scene + pause_offset))
            frame_.state = VMOD_SCENE_PAUSED;
        const auto ticks = terminal ? std::optional{elapsed} : read_value<uint32_t>(view.scene + tick_offset);
        if (!ticks) {
            fail("tick_unavailable");
            report_capture(false);
            frame_ = {};
            return;
        }
        frame_.elapsed_ticks = *ticks;
        failure_reason_ = "none";
        const auto captured = capture_pose(view);
        if (!captured && !terminal) {
            frame_.point_count = frame_.mesh_revision = 0;
        }
        report_capture(captured);
    }
}

bool SceneCapture::capture_pose(const Root& view) noexcept {
    if (view.pending) return fail("scene_pending");
    const auto actor = local_player(image_, view);
    if (!actor) return fail("actor_unavailable");
    const auto object = get(actor + 8);
    const auto layer = get(object + 0xB98);
    if (get(layer) != image_ + model_layer_table) return fail("model_layer_unavailable");
    const auto layout = Layout{object, layer, get<Range>(object + 0x174),
                               get<Range>(get(layer + 0x108)), get<Range>(object + 0x1BC)};
    if (!mesh_.revision || layout_ != layout) {
        if (!read_layout(layout)) return false;
    }

    const auto design = get<std::array<float, 2>>(view.director + 0x90);
    const auto matrix = transform(layer, view.root);
    if (!matrix || !std::ranges::all_of(design, [](float extent) { return extent >= 100 && extent <= 16384; })) {
        return fail("transform_invalid");
    }
    const auto position = read_value<std::array<double, 2>>(get(object + 0x204));
    if (!position || !std::ranges::all_of(*position, finite_coordinate)) return fail("anchor_invalid");
    frame_.anchor[0] = static_cast<float>((*position)[0]);
    frame_.anchor[1] = static_cast<float>((*position)[1]);
    if (!pose_memory_.read(std::span(nodes_).first(mesh_.point_count))) return fail("pose_memory_unreadable");
    const auto positions = pose_memory_.positions();
    for (uint32_t index = 0; index < mesh_.point_count; ++index) {
        const auto& point = positions[index];
        if (!std::ranges::all_of(point, finite_coordinate)) {
            return fail("coordinate_invalid");
        }
        std::ranges::transform(point, frame_.points[index], [](double axis) { return static_cast<float>(axis); });
        if (std::string_view(mesh_.names[index]) == "NPivot") {
            frame_.anchor[0] = frame_.points[index][0];
            frame_.anchor[1] = frame_.points[index][1];
        }
    }
    std::ranges::copy(design, frame_.design);
    std::ranges::copy(*matrix, frame_.transform);
    frame_.point_count = mesh_.point_count;
    frame_.mesh_revision = mesh_.revision;
    captured_actor_ = actor;
    body_position_ = {static_cast<float>((*position)[0]), static_cast<float>((*position)[1])};
    return true;
}

vmod_status SceneCapture::read_awards(vmod_scene_awards& output) noexcept {
    if (!captured_actor_ || !frame_.point_count) return VMOD_NOT_FOUND;
    if (award_actor_ != captured_actor_ || awards_.generation != frame_.generation
        || frame_.elapsed_ticks < awards_.tick) {
        award_actor_ = captured_actor_;
        award_counts_ = {};
        awards_ = {};
    }
    if (awards_.sequence == frame_.sequence) {
        output = awards_;
        return VMOD_OK;
    }
    vmod_scene_awards updated{frame_.generation, frame_.sequence, frame_.elapsed_ticks, 0,
        {body_position_[0], body_position_[1]}, {}};
    for (size_t kind = 0; kind < award_list_offsets.size(); ++kind) {
        const auto source = read_value<Range>(captured_actor_ + award_list_offsets[kind]);
        if (!source) continue;
        const auto& list = *source;
        if (list.first > list.last || list.last > list.capacity
            || (list.last - list.first) % sizeof(Address)) continue;
        const auto count = static_cast<uint32_t>((list.last - list.first) / sizeof(Address));
        if (count > max_native_awards) continue;
        auto& previous = award_counts_[kind];
        if (count < previous) previous = 0;
        for (; previous < count && updated.count < VMOD_SCENE_AWARD_CAPACITY; ++previous) {
            const auto object = get(list.first + previous * sizeof(Address));
            vmod_scene_award award{};
            if (kind == 0) {
                if (get(object) != image_ + bonus_table
                    || read_value<uint32_t>(object + bonus_kind_offset) != 0
                    || !read(get(object + item_center_offset), award.site, sizeof(award.site))) continue;
                award.kind = VMOD_SCENE_AWARD_CUBE;
            } else {
                if (get(object) != image_ + trick_table) continue;
                std::array<double, 2> site{};
                const auto item = get<Range>(object + trick_item_offset);
                if (!item.first || item.first >= item.last || item.last > item.capacity
                    || item.last - item.first >= sizeof(award.item)
                    || !read(item.first, award.item, item.last - item.first)
                    || !read(object + trick_origin_offset, site.data(), sizeof(site))) continue;
                award.kind = VMOD_SCENE_AWARD_TRICK;
                award.site[0] = static_cast<float>(site[0]);
                award.site[1] = static_cast<float>(site[1]);
            }
            if (!std::ranges::all_of(award.site, finite_coordinate)) continue;
            updated.awards[updated.count++] = award;
        }
    }
    awards_ = output = updated;
    return VMOD_OK;
}

bool SceneCapture::read_layout(Layout layout) noexcept {
    failure_reason_ = "layout_invalid";
    std::memset(&mesh_, 0, sizeof(mesh_));
    const auto addresses = [](Range range, std::span<Address> output) -> std::optional<size_t> {
        if (range.first > range.last || range.last > range.capacity
            || (range.last - range.first) % sizeof(Address) != 0) return {};
        const auto bytes = range.last - range.first;
        if (bytes > output.size_bytes() || (bytes && !read(range.first, output.data(), bytes))) return {};
        return bytes / sizeof(Address);
    };
    std::array<Address, VMOD_SCENE_POINTS> all_nodes{};
    const auto node_count = addresses(layout.nodes, all_nodes);
    const auto triangle_count = addresses(layout.triangles, primitives_);
    if (!node_count || !*node_count || !triangle_count) return false;

    const auto node_end = all_nodes.begin() + *node_count;
    auto& mesh = mesh_;
    const auto index_of = [&](Address node) -> std::optional<uint16_t> {
        const auto reject = [&](std::string_view reason) -> std::optional<uint16_t> {
            failure_reason_ = reason;
            return {};
        };
        if (!node || std::find(all_nodes.begin(), node_end, node) == node_end) return reject("node_reference_invalid");
        const auto end = nodes_.begin() + mesh.point_count;
        const auto found = std::find(nodes_.begin(), end, node);
        if (found != end) return static_cast<uint16_t>(found - nodes_.begin());
        if (end == nodes_.end()) return reject("node_capacity_exceeded");
        const auto name = get<Range>(node + 0x40);
        if (!name.first || name.last <= name.first || name.last > name.capacity || name.last - name.first > 64)
            return reject("node_name_range_invalid");
        auto& text = mesh.names[mesh.point_count];
        if (!read(name.first, text, name.last - name.first) || !valid_node_name(text)) return reject("node_name_invalid");
        const auto known = std::span(mesh.names).first(mesh.point_count);
        if (std::ranges::any_of(known, [&text](const auto& existing) {
                return std::string_view(text) == existing;
            })) return reject("node_name_duplicate");
        *end = node;
        return static_cast<uint16_t>(mesh.point_count++);
    };
    for (size_t i = 0; i < *triangle_count; ++i) {
        const auto primitive = get<std::array<Address, 3>>(primitives_[i]);
        auto& triangle = mesh.triangles[mesh.triangle_count];
        for (size_t j = 0; j < primitive.size(); ++j) {
            const auto index = index_of(primitive[j]);
            if (!index) return false;
            triangle.points[j] = *index;
        }
        ++mesh.triangle_count;
    }
    const auto capsule_count = addresses(layout.capsules, primitives_);
    if (!capsule_count || (!*triangle_count && !*capsule_count)) return false;
    for (size_t i = 0; i < *capsule_count; ++i) {
        const auto capsule = primitives_[i];
        const auto ends = get<std::array<Address, 2>>(capsule);
        const auto margins = get<std::array<double, 2>>(capsule + 0xB8);
        const auto radius = get<double>(capsule + 0xD0);
        if (!(radius >= 0 && radius <= 1000) || !(std::abs(margins[0]) <= 1000)
            || !(std::abs(margins[1]) <= 1000)) return false;
        const auto start = index_of(ends[0]);
        const auto end = index_of(ends[1]);
        if (!start || !end) return false;
        if (radius != 0) {
            mesh.capsules[mesh.capsule_count++] = {*start, *end, static_cast<float>(radius),
                                                 static_cast<float>(margins[0]), static_cast<float>(margins[1])};
        }
    }
    for (auto current = all_nodes.begin(); current != node_end; ++current) {
        if (!index_of(*current)) return false;
    }
    if (!mesh.point_count) return false;
    if (++revision_ == 0) ++revision_;
    mesh.revision = revision_;
    layout_ = layout;
    failure_reason_ = "none";
    return true;
}

void SceneCapture::report_capture(bool captured) noexcept {
    static const bool enabled = GetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", nullptr, 0) != 0;
    if (!enabled) return;
    if (!captured) {
        ++capture_failures_;
        last_failure_reason_ = failure_reason_;
    }
    const auto now = GetTickCount64();
    if (now < next_capture_report_) return;
    next_capture_report_ = now + 1000;
    try {
        static vmod::DebugSession debug("capture");
        if (!debug.enabled()) return;
        debug.emit("capture_status", {{"captured", captured}, {"reason", failure_reason_},
            {"failures", capture_failures_}, {"last_failure_reason", last_failure_reason_},
            {"generation", frame_.generation}, {"sequence", frame_.sequence}, {"scene", frame_.state},
            {"tick", frame_.elapsed_ticks}, {"points", frame_.point_count}, {"mesh", frame_.mesh_revision},
            {"animation", std::string_view(frame_.animation, std::find(std::begin(frame_.animation), std::end(frame_.animation), '\0'))}});
        capture_failures_ = 0;
    } catch (const std::exception& error) {
        if (!std::exchange(capture_report_error_, true)) OutputDebugStringA(error.what());
    }
}

vmod_status SceneCapture::read_frame(vmod_scene_frame& output) const noexcept {
    if (!frame_.sequence) return VMOD_NOT_FOUND;
    output = frame_;
    return VMOD_OK;
}

size_t SceneCapture::pose_pivot_index() const noexcept {
    const auto names = std::span(mesh_.names).first(frame_.point_count);
    const auto pivot = std::ranges::find_if(names, [](const auto& name) { return std::string_view(name) == "NPivot"; });
    return static_cast<size_t>(pivot - names.begin());
}

vmod_status SceneCapture::read_mesh(uint32_t revision, vmod_scene_mesh& output) const noexcept {
    if (!revision || frame_.mesh_revision != revision || mesh_.revision != revision) return VMOD_NOT_FOUND;
    output = mesh_;
    return VMOD_OK;
}

}