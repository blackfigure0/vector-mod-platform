#include "game_remote_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
#include <optional>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address model_table = 0x256A3C;
constexpr Address fill_layer_table = 0x25685C;
constexpr Address sprite_batch_table = 0x2486FC;
constexpr Address sprite_table = 0x24A324;
constexpr Address empty_draw = 0x1000;
constexpr Address refresh_geometry = 0x96BD0;
constexpr Address refresh_layers = 0x93BF0;
constexpr Address shared_director = 0x22F80;
constexpr Address director_win_size = 0x22570;
constexpr Address shared_shader_cache = 0x3BB60;
constexpr Address program_for_key = 0x1E2B0;
constexpr Address texture_color_shader_key = 0x248D9C;
constexpr Address resolve_texture_name = 0x1CDC89;

constexpr Address draw_slot = 0x12C;
constexpr Address update_transform_slot = 0x144;
constexpr Address parent_transform_slot = 0x148;
constexpr Address shader_program_slot = 0x100;
constexpr Address texture_name_slot = 0x1C;

constexpr Address node_children = 0xA8;
constexpr Address node_z_order = 0xA4;
constexpr Address node_arrival = 0xC4;
constexpr Address node_visible = 0xD3;
constexpr Address node_vertex_z = 0x28;
constexpr Address node_camera = 0x9C;
constexpr Address node_grid = 0xA0;

constexpr Address model_primary_nodes = 0x174;
constexpr Address model_secondary_nodes = 0x168;
constexpr Address model_capsules = 0x1BC;
constexpr Address model_capsule_sprites = 0x22C;
constexpr std::array<Address, 2> model_batches{0xB90, 0xB94};
constexpr Address model_fill = 0xB98;
constexpr size_t capsule_sprite_stride = 12;
constexpr size_t capsule_sprite_capacity = (0xB90 - model_capsule_sprites) / capsule_sprite_stride;

constexpr Address node_skin = 0x7C;
constexpr Address skin_sources = 0x0;
constexpr Address skin_count = 0x10;
constexpr Address skin_weights = 0x14;

constexpr Address capsule_first = 0x0;
constexpr Address capsule_second = 0x4;
constexpr Address capsule_margins = 0xB8;

constexpr Address batch_atlas = 0xE8;
constexpr Address batch_blend = 0xEC;
constexpr Address atlas_total = 0x24;
constexpr Address atlas_texture = 0x2C;
constexpr Address atlas_quads = 0x30;
constexpr Address sprite_atlas = 0xEC;
constexpr Address sprite_index = 0xF0;
constexpr Address sprite_batch = 0xF4;
constexpr Address fill_triangles = 0x108;
constexpr Address fill_color = 0x110;

constexpr size_t quad_vertex_size = 24;
constexpr size_t native_quad_size = quad_vertex_size * 4;
constexpr float corner_tolerance = 0.05f;
constexpr float minimum_span = 0.01f;
constexpr double depth_probe = 37.5;
constexpr float node_tolerance = 0.001f;

using Method = void (__thiscall*)(Address);
using AddressMethod = Address (__thiscall*)(Address);
using NameMethod = uint32_t (__thiscall*)(Address);
using TransformMethod = const float* (__thiscall*)(Address, float*);
using SizeMethod = const float* (__thiscall*)(Address, float*);
using KeyMethod = Address (__thiscall*)(Address, const char*);
using Singleton = Address (__cdecl*)();
using ResolveTexture = uint32_t (__cdecl*)(uint32_t);

using NativeQuad = std::array<std::byte, native_quad_size>;

struct Range {
    Address start;
    Address end;
    Address capacity;
};

template<class Value>
std::optional<std::vector<Value>> read_vector(Address vector, size_t limit) {
    const auto range = get<Range>(vector);
    if (!range.start && !range.end) return std::vector<Value>{};
    if (!range.start || range.end < range.start || range.end > range.capacity || (range.end - range.start) % sizeof(Value)) {
        return std::nullopt;
    }
    const auto count = (range.end - range.start) / sizeof(Value);
    if (count > limit) return std::nullopt;
    std::vector<Value> values(count);
    if (count && !read(range.start, values.data(), count * sizeof(Value))) return std::nullopt;
    return values;
}

std::optional<std::vector<Address>> read_children(Address node, size_t limit) {
    const auto array = get(node + node_children);
    if (!array) return std::vector<Address>{};
    const auto data = get(array + 0x14);
    const auto count = get<uint32_t>(data);
    if (!data || count > limit) return std::nullopt;
    std::vector<Address> children(count);
    if (count && !read(get(data + 8), children.data(), count * sizeof(Address))) return std::nullopt;
    return children;
}

Address virtual_method(Address object, Address slot) noexcept {
    return get(get(object) + slot);
}

std::array<float, 2> corner_position(const NativeQuad& quad, size_t corner) noexcept {
    std::array<float, 3> position{};
    std::memcpy(position.data(), quad.data() + corner * quad_vertex_size, sizeof(position));
    return {position[0], position[1]};
}

float corner_depth(const NativeQuad& quad, size_t corner) noexcept {
    float depth{};
    std::memcpy(&depth, quad.data() + corner * quad_vertex_size + 8, sizeof(depth));
    return depth;
}

bool hidden_quad(const NativeQuad& quad) noexcept {
    for (size_t corner = 0; corner < 4; ++corner) {
        const auto position = corner_position(quad, corner);
        if (position[0] != 0.f || position[1] != 0.f || corner_depth(quad, corner) != 0.f) return false;
    }
    return true;
}

void copy_surface(const NativeQuad& native, ModelQuad& quad) noexcept {
    for (size_t corner = 0; corner < 4; ++corner) {
        const auto base = native.data() + corner * quad_vertex_size;
        std::memcpy(quad.colors[corner].data(), base + 12, 4);
        std::memcpy(quad.coordinates[corner].data(), base + 16, 8);
    }
}

bool same_surface(const NativeQuad& left, const NativeQuad& right) noexcept {
    for (size_t corner = 0; corner < 4; ++corner) {
        if (std::memcmp(left.data() + corner * quad_vertex_size + 12, right.data() + corner * quad_vertex_size + 12, 12)) {
            return false;
        }
    }
    return true;
}

std::array<float, 2> node_at(std::span<const float> nodes, uint16_t index) noexcept {
    return {nodes[2u * index], nodes[2u * index + 1]};
}

std::vector<PlanarPoint> transformed(std::span<const PlanarPoint> points, double angle, double scale, bool mirrored,
                                     PlanarPoint shift) {
    PlanarPoint center{};
    for (const auto& point : points) {
        center.x += point.x;
        center.y += point.y;
    }
    center.x /= static_cast<double>(points.size());
    center.y /= static_cast<double>(points.size());
    const auto cosine = std::cos(angle) * scale;
    const auto sine = std::sin(angle) * scale;
    std::vector<PlanarPoint> result;
    result.reserve(points.size());
    for (const auto& point : points) {
        const auto x = (mirrored ? center.x - point.x : point.x - center.x);
        const auto y = point.y - center.y;
        result.push_back({center.x + shift.x + x * cosine - y * sine, center.y + shift.y + x * sine + y * cosine});
    }
    return result;
}

void skin_nodes(const ModelDescription& description, std::span<const NodePosition> primary, double height,
                std::span<float> nodes) noexcept {
    const auto count = description.primary_count;
    for (size_t index = 0; index < count; ++index) {
        nodes[2 * index] = static_cast<float>(primary[index][0]);
        nodes[2 * index + 1] = static_cast<float>(height - primary[index][1]);
    }
    for (size_t index = 0; index < description.secondary.size(); ++index) {
        double x = 0., y = 0.;
        for (const auto& blend : description.secondary[index]) {
            x += primary[blend.source][0] * blend.weight;
            y += primary[blend.source][1] * blend.weight;
        }
        nodes[2 * (count + index)] = static_cast<float>(x);
        nodes[2 * (count + index) + 1] = static_cast<float>(height - y);
    }
}

}

SkinnedModel::SkinnedModel(ModelDescription description) : description_(std::move(description)) {
    build();
}

void SkinnedModel::build() {
    vertices_.clear();
    indices_.clear();
    capsule_bounds_.assign(description_.capsules.size(), {});
    fill_nodes_.clear();
    const auto& capsules = description_.capsules;
    for (const auto part : description_.order) {
        if (part == ModelPart::fill) {
            for (const auto& triangle : description_.triangles) {
                for (const auto node : triangle.nodes) {
                    if (std::ranges::find(fill_nodes_, node) == fill_nodes_.end()) fill_nodes_.push_back(node);
                    indices_.push_back(static_cast<uint16_t>(vertices_.size()));
                    ModelVertex vertex{};
                    vertex.reference = {static_cast<float>(node), static_cast<float>(node), 0.f,
                                        static_cast<float>(VertexRole::node)};
                    vertex.surface = {0.f, 0.f, static_cast<float>(SurfaceKind::solid)};
                    vertex.color = {description_.fill[0], description_.fill[1], description_.fill[2], 0xFF};
                    vertices_.push_back(vertex);
                }
            }
            continue;
        }
        const auto slot = part == ModelPart::first_batch ? 0u : 1u;
        for (const auto& quad : description_.batches[slot]) {
            if (quad.hidden) continue;
            const auto& capsule = capsules[quad.capsule];
            auto& shape_bounds = capsule_bounds_[quad.capsule][static_cast<size_t>(quad.role)];
            const auto base = static_cast<uint16_t>(vertices_.size());
            for (size_t corner = 0; corner < 4; ++corner) {
                ModelVertex vertex{};
                vertex.reference = {static_cast<float>(capsule.first), static_cast<float>(capsule.second), 0.f,
                                    static_cast<float>(quad.role)};
                vertex.shape = {capsule.first_margin, capsule.second_margin, quad.shape[corner][0], quad.shape[corner][1]};
                vertex.surface = {quad.coordinates[corner][0], quad.coordinates[corner][1], static_cast<float>(slot)};
                vertex.color = quad.colors[corner];
                vertices_.push_back(vertex);
                const auto& shape = quad.shape[corner];
                if (!shape_bounds.visible) {
                    shape_bounds = {shape[0], shape[1], shape[0], shape[1], true};
                } else {
                    shape_bounds.left = std::min(shape_bounds.left, shape[0]);
                    shape_bounds.right = std::max(shape_bounds.right, shape[0]);
                    shape_bounds.bottom = std::min(shape_bounds.bottom, shape[1]);
                    shape_bounds.top = std::max(shape_bounds.top, shape[1]);
                }
            }
            for (const auto offset : {0, 1, 2, 3, 2, 1}) indices_.push_back(static_cast<uint16_t>(base + offset));
        }
    }
    if (vertices_.size() > vertex_limit || indices_.size() > index_limit || node_count() > node_limit) {
        vertices_.clear();
        indices_.clear();
    }
}

bool SkinnedModel::skin(std::span<const NodePosition> primary, double height, std::span<float> nodes) const noexcept {
    skin_nodes(description_, primary, height, nodes);
    for (size_t index = 0; index < capsule_bounds_.size(); ++index) {
        if (!capsule_bounds_[index][static_cast<size_t>(VertexRole::segment)].visible) continue;
        const auto& capsule = description_.capsules[index];
        const auto a = node_at(nodes, capsule.first), b = node_at(nodes, capsule.second);
        const float dx = b[0] + (a[0] - b[0]) * capsule.second_margin - (a[0] + (b[0] - a[0]) * capsule.first_margin);
        const float dy = b[1] + (a[1] - b[1]) * capsule.second_margin - (a[1] + (b[1] - a[1]) * capsule.first_margin);
        const float squared = dx * dx + dy * dy;
        if (!(squared > 0.f) || !std::isfinite(squared)) return false;
    }
    return true;
}

WorldBounds SkinnedModel::bounds(std::span<const float> nodes) const noexcept {
    WorldBounds result{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                       std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest()};
    const auto include = [&](float left, float bottom, float right, float top) {
        result.left = std::min(result.left, left);
        result.bottom = std::min(result.bottom, bottom);
        result.right = std::max(result.right, right);
        result.top = std::max(result.top, top);
    };
    for (const auto node : fill_nodes_) {
        const auto point = node_at(nodes, node);
        include(point[0], point[1], point[0], point[1]);
    }
    for (size_t index = 0; index < capsule_bounds_.size(); ++index) {
        const auto& capsule = description_.capsules[index];
        const auto& shapes = capsule_bounds_[index];
        const auto a = node_at(nodes, capsule.first), b = node_at(nodes, capsule.second);
        const std::array first{a[0] + (b[0] - a[0]) * capsule.first_margin, a[1] + (b[1] - a[1]) * capsule.first_margin};
        const std::array second{b[0] + (a[0] - b[0]) * capsule.second_margin, b[1] + (a[1] - b[1]) * capsule.second_margin};
        for (size_t cap = 0; cap < 2; ++cap) {
            const auto& shape = shapes[cap];
            if (!shape.visible) continue;
            const auto& center = cap ? second : first;
            include(center[0] + shape.left, center[1] + shape.bottom, center[0] + shape.right, center[1] + shape.top);
        }
        const auto& segment = shapes[static_cast<size_t>(VertexRole::segment)];
        if (!segment.visible) continue;
        const float dx = second[0] - first[0], dy = second[1] - first[1];
        const auto length = std::sqrt(dx * dx + dy * dy);
        if (!(length > 0.f)) continue;
        const auto across_x = -dy / length, across_y = dx / length;
        const auto x0 = dx * segment.left, x1 = dx * segment.right;
        const auto y0 = dy * segment.left, y1 = dy * segment.right;
        const auto u0 = across_x * segment.bottom, u1 = across_x * segment.top;
        const auto v0 = across_y * segment.bottom, v1 = across_y * segment.top;
        include(first[0] + std::min(x0, x1) + std::min(u0, u1), first[1] + std::min(y0, y1) + std::min(v0, v1),
                first[0] + std::max(x0, x1) + std::max(u0, u1), first[1] + std::max(y0, y1) + std::max(v0, v1));
    }
    return {result.left - 1.f, result.bottom - 1.f, result.right + 1.f, result.top + 1.f};
}

bool SkinnedModel::place(std::span<const float> nodes, const ModelCapsule& capsule, const ModelQuad& quad, size_t corner,
                         std::array<float, 2>& position) noexcept {
    const auto a = node_at(nodes, capsule.first);
    const auto b = node_at(nodes, capsule.second);
    const std::array first{a[0] + (b[0] - a[0]) * capsule.first_margin, a[1] + (b[1] - a[1]) * capsule.first_margin};
    const std::array second{b[0] + (a[0] - b[0]) * capsule.second_margin, b[1] + (a[1] - b[1]) * capsule.second_margin};
    const auto& shape = quad.shape[corner];
    if (quad.role == VertexRole::first_cap) {
        position = {first[0] + shape[0], first[1] + shape[1]};
        return true;
    }
    if (quad.role == VertexRole::second_cap) {
        position = {second[0] + shape[0], second[1] + shape[1]};
        return true;
    }
    const std::array span{second[0] - first[0], second[1] - first[1]};
    const auto length = std::sqrt(span[0] * span[0] + span[1] * span[1]);
    if (!(length > 0.f)) return false;
    const auto across = shape[1] / length;
    position = {first[0] + span[0] * shape[0] + -span[1] * across, first[1] + span[1] * shape[0] + span[0] * across};
    return true;
}

bool SkinnedModel::fit(std::span<const float> nodes, const ModelCapsule& capsule, const QuadCorners& corners,
                       ModelQuad& quad) noexcept {
    const auto a = node_at(nodes, capsule.first);
    const auto b = node_at(nodes, capsule.second);
    const std::array first{a[0] + (b[0] - a[0]) * capsule.first_margin, a[1] + (b[1] - a[1]) * capsule.first_margin};
    const std::array second{b[0] + (a[0] - b[0]) * capsule.second_margin, b[1] + (a[1] - b[1]) * capsule.second_margin};
    const auto& anchor = quad.role == VertexRole::second_cap ? second : first;
    if (quad.role != VertexRole::segment) {
        for (size_t corner = 0; corner < 4; ++corner) {
            quad.shape[corner] = {corners[corner][0] - anchor[0], corners[corner][1] - anchor[1]};
        }
        return true;
    }
    const double span_x = static_cast<double>(second[0]) - first[0];
    const double span_y = static_cast<double>(second[1]) - first[1];
    const auto squared = span_x * span_x + span_y * span_y;
    if (squared < static_cast<double>(minimum_span) * minimum_span) return false;
    const auto length = std::sqrt(squared);
    for (size_t corner = 0; corner < 4; ++corner) {
        const double x = static_cast<double>(corners[corner][0]) - first[0];
        const double y = static_cast<double>(corners[corner][1]) - first[1];
        quad.shape[corner] = {static_cast<float>((x * span_x + y * span_y) / squared),
                              static_cast<float>((y * span_x - x * span_y) / length)};
    }
    return true;
}

struct NativeModel::Layout {
    std::vector<Address> primary;
    std::vector<double> depth;
    std::vector<Address> secondary;
    ModelDescription description;
    std::array<std::vector<Address>, 2> sprites;
    std::array<Address, 2> atlases{};
};

struct NativeModel::Sample {
    std::array<std::vector<NativeQuad>, 2> quads;
    std::vector<PlanarPoint> secondary;
};

double NativeModel::height() const noexcept {
    const auto director = reinterpret_cast<Singleton>(image_ + shared_director)();
    if (!director) return 0.;
    float size[2]{};
    const auto result = reinterpret_cast<SizeMethod>(image_ + director_win_size)(director, size);
    return result ? static_cast<double>(result[1]) : 0.;
}

uint32_t NativeModel::texture_name(Address texture) const noexcept {
    if (!texture) return 0;
    const auto name = reinterpret_cast<NameMethod>(virtual_method(texture, texture_name_slot))(texture);
    return reinterpret_cast<ResolveTexture>(image_ + resolve_texture_name)(name);
}

std::array<Address, 2> NativeModel::textures(Address object) const noexcept {
    std::array<Address, 2> result{};
    for (size_t slot = 0; slot < result.size(); ++slot) {
        result[slot] = get(get(get(object + model_batches[slot]) + batch_atlas) + atlas_texture);
    }
    return result;
}

bool NativeModel::identity_node(Address node) const noexcept {
    if (!node || get<uint8_t>(node + node_visible) != 1 || get<float>(node + node_vertex_z) != 0.f || get(node + node_camera)
        || get(node + node_grid)) {
        return false;
    }
    float storage[6]{};
    const auto transform = reinterpret_cast<TransformMethod>(virtual_method(node, parent_transform_slot))(node, storage);
    if (!transform) return false;
    constexpr std::array<float, 6> identity{1.f, 0.f, 0.f, 1.f, 0.f, 0.f};
    return std::equal(identity.begin(), identity.end(), transform);
}

bool NativeModel::read_batch(Address object, size_t slot, Layout& layout) const {
    const auto batch = get(object + model_batches[slot]);
    const auto atlas = get(batch + batch_atlas);
    const auto total = get<uint32_t>(atlas + atlas_total);
    if (get(batch) != image_ + sprite_batch_table || !atlas || !get(atlas + atlas_texture) || !get(atlas + atlas_quads)
        || !total || total > SkinnedModel::vertex_limit / 4) {
        return false;
    }
    const auto expected = reinterpret_cast<KeyMethod>(image_ + program_for_key)(
        reinterpret_cast<Singleton>(image_ + shared_shader_cache)(), reinterpret_cast<const char*>(image_ + texture_color_shader_key));
    if (!expected || reinterpret_cast<AddressMethod>(virtual_method(batch, shader_program_slot))(batch) != expected) return false;
    const auto blend = std::array{get<uint32_t>(batch + batch_blend), get<uint32_t>(batch + batch_blend + 4)};
    if (slot && blend != layout.description.blend) return false;
    layout.description.blend = blend;
    const auto sprites = read_children(batch, total);
    if (!sprites || sprites->size() != total) return false;
    auto& quads = layout.description.batches[slot];
    quads.assign(total, {});
    std::vector<bool> seen(total);
    for (const auto sprite : *sprites) {
        const auto index = get<uint32_t>(sprite + sprite_index);
        const auto grandchildren = read_children(sprite, 0);
        if (get(sprite) != image_ + sprite_table || get(sprite + sprite_atlas) != atlas || get(sprite + sprite_batch) != batch
            || index >= total || seen[index] || !grandchildren) {
            return false;
        }
        seen[index] = true;
        bool owned = false;
        for (size_t capsule = 0; capsule < layout.description.capsules.size() && !owned; ++capsule) {
            const auto base = object + model_capsule_sprites + capsule * capsule_sprite_stride;
            for (const auto [offset, role] : {std::pair{0u, VertexRole::first_cap}, std::pair{4u, VertexRole::segment},
                                              std::pair{8u, VertexRole::second_cap}}) {
                if (get(base + offset) != sprite) continue;
                quads[index].capsule = static_cast<uint16_t>(capsule);
                quads[index].role = role;
                owned = true;
                break;
            }
        }
        if (!owned) return false;
    }
    layout.sprites[slot] = *sprites;
    layout.atlases[slot] = atlas;
    return true;
}

bool NativeModel::read_layout(Address object, Layout& layout) const {
    if (get(object) != image_ + model_table || virtual_method(object, draw_slot) != image_ + empty_draw || !identity_node(object)) {
        return false;
    }
    const auto primary = read_vector<Address>(object + model_primary_nodes, SkinnedModel::node_limit);
    const auto secondary = read_vector<Address>(object + model_secondary_nodes, SkinnedModel::node_limit);
    if (!primary || !secondary || primary->empty() || primary->size() + secondary->size() > SkinnedModel::node_limit) return false;
    layout.primary = *primary;
    layout.secondary = *secondary;
    auto& description = layout.description;
    description.primary_count = primary->size();
    std::vector<std::pair<Address, uint16_t>> lookup;
    for (size_t index = 0; index < primary->size(); ++index) lookup.emplace_back((*primary)[index], static_cast<uint16_t>(index));
    for (size_t index = 0; index < secondary->size(); ++index) {
        lookup.emplace_back((*secondary)[index], static_cast<uint16_t>(primary->size() + index));
    }
    std::ranges::sort(lookup);
    const auto find = [&](Address node) -> std::optional<uint16_t> {
        const auto found = std::ranges::upper_bound(lookup, std::pair{node, std::numeric_limits<uint16_t>::max()});
        if (found == lookup.begin() || std::prev(found)->first != node) return std::nullopt;
        return std::prev(found)->second;
    };
    for (const auto node : *secondary) {
        const auto skin = get(node + node_skin);
        const auto sources = read_vector<Address>(get(skin + skin_sources), SkinnedModel::node_limit);
        const auto weights = read_vector<float>(get(skin + skin_weights), SkinnedModel::node_limit);
        const auto count = get<int32_t>(skin + skin_count);
        if (!skin || !sources || !weights || count < 0 || static_cast<size_t>(count) > sources->size()
            || static_cast<size_t>(count) > weights->size()) {
            return false;
        }
        auto& blends = description.secondary.emplace_back();
        for (int32_t index = 0; index < count; ++index) {
            const auto source = find((*sources)[index]);
            if (!source || *source >= primary->size() || !std::isfinite((*weights)[index])) return false;
            blends.push_back({*source, static_cast<double>((*weights)[index])});
        }
    }
    const auto capsules = read_vector<Address>(object + model_capsules, capsule_sprite_capacity);
    if (!capsules || capsules->empty()) return false;
    for (const auto capsule : *capsules) {
        const auto first = find(get(capsule + capsule_first));
        const auto second = find(get(capsule + capsule_second));
        const auto margins = get<std::array<double, 2>>(capsule + capsule_margins);
        if (!capsule || !first || !second || !std::isfinite(margins[0]) || !std::isfinite(margins[1])) return false;
        description.capsules.push_back({*first, *second, static_cast<float>(margins[0]), static_cast<float>(margins[1])});
    }
    const auto fill = get(object + model_fill);
    const auto children = read_children(object, 3);
    if (!children || children->size() != 3 || get(fill) != image_ + fill_layer_table || !identity_node(fill)) return false;
    std::vector<std::pair<Address, ModelPart>> parts;
    for (const auto child : *children) {
        if (child == fill) parts.emplace_back(child, ModelPart::fill);
        else if (child == get(object + model_batches[0])) parts.emplace_back(child, ModelPart::first_batch);
        else if (child == get(object + model_batches[1])) parts.emplace_back(child, ModelPart::second_batch);
        else return false;
        if (!identity_node(child)) return false;
    }
    std::ranges::stable_sort(parts, [](const auto& left, const auto& right) {
        const auto left_z = get<int32_t>(left.first + node_z_order), right_z = get<int32_t>(right.first + node_z_order);
        return left_z < right_z || (left_z == right_z && get<uint32_t>(left.first + node_arrival) < get<uint32_t>(right.first + node_arrival));
    });
    if (parts[0].second == parts[1].second || parts[1].second == parts[2].second || parts[0].second == parts[2].second) return false;
    for (size_t index = 0; index < parts.size(); ++index) description.order[index] = parts[index].second;
    const auto fill_children = read_children(fill, 0);
    if (!fill_children || !read_batch(object, 0, layout) || !read_batch(object, 1, layout)) return false;
    const auto triangles = read_vector<Address>(get(fill + fill_triangles), SkinnedModel::index_limit / 3);
    if (!triangles) return false;
    for (const auto triangle : *triangles) {
        const auto corners = get<std::array<Address, 3>>(triangle);
        ModelTriangle entry{};
        for (size_t corner = 0; corner < corners.size(); ++corner) {
            const auto node = find(corners[corner]);
            if (!triangle || !node) return false;
            entry.nodes[corner] = *node;
        }
        description.triangles.push_back(entry);
    }
    description.fill = get<std::array<uint8_t, 3>>(fill + fill_color);
    return true;
}

void NativeModel::write_primary(const Layout& layout, std::span<const PlanarPoint> positions, double depth_shift) const noexcept {
    for (size_t index = 0; index < layout.primary.size(); ++index) {
        const auto shift = depth_shift * (static_cast<double>(index % 3) - 1.);
        const std::array position{positions[index].x, positions[index].y, layout.depth[index] + shift};
        std::memcpy(reinterpret_cast<void*>(layout.primary[index]), position.data(), sizeof(position));
    }
}

void NativeModel::refresh(Address object) const noexcept {
    reinterpret_cast<Method>(image_ + refresh_geometry)(object);
    reinterpret_cast<Method>(image_ + refresh_layers)(object);
}

bool NativeModel::sample(Address object, const Layout& layout, std::span<const PlanarPoint> primary, double depth_shift,
                         Sample& sample) const {
    write_primary(layout, primary, depth_shift);
    refresh(object);
    for (size_t slot = 0; slot < 2; ++slot) {
        for (const auto sprite : layout.sprites[slot]) {
            reinterpret_cast<Method>(virtual_method(sprite, update_transform_slot))(sprite);
        }
        auto& quads = sample.quads[slot];
        quads.resize(layout.description.batches[slot].size());
        if (!read(get(layout.atlases[slot] + atlas_quads), quads.data(), quads.size() * native_quad_size)) return false;
    }
    sample.secondary.clear();
    for (const auto node : layout.secondary) sample.secondary.push_back({get<double>(node), get<double>(node + 8)});
    return true;
}

CaptureResult NativeModel::capture(Address object, SkinnedModel& model) const {
    Layout layout;
    if (!read_layout(object, layout)) return CaptureResult::unsupported;
    std::vector<PlanarPoint> reference;
    for (const auto node : layout.primary) {
        reference.push_back({get<double>(node), get<double>(node + 8)});
        layout.depth.push_back(get<double>(node + 16));
    }
    const std::array poses{reference, transformed(reference, 2.3, 1.0, false, {17.5, -11.25}),
                           transformed(reference, -0.9, 1.25, true, {-6.0, 9.5})};
    std::array<Sample, 3> samples;
    bool sampled = true;
    for (size_t pose = 0; pose < poses.size() && sampled; ++pose) {
        sampled = sample(object, layout, poses[pose], pose == 1 ? depth_probe : 0., samples[pose]);
    }
    write_primary(layout, reference, 0.);
    refresh(object);
    if (!sampled) return CaptureResult::unsupported;

    auto& description = layout.description;
    const auto height = this->height();
    const auto node_count = description.primary_count + description.secondary.size();
    std::array<std::vector<float>, 3> nodes;
    for (size_t pose = 0; pose < poses.size(); ++pose) {
        nodes[pose].resize(2 * node_count);
        std::vector<NodePosition> positions;
        for (const auto& point : poses[pose]) positions.push_back({point.x, point.y, 0.});
        skin_nodes(description, positions, height, nodes[pose]);
        for (size_t index = 0; index < description.secondary.size(); ++index) {
            const auto& native = samples[pose].secondary[index];
            const auto offset = 2 * (description.primary_count + index);
            if (!(std::abs(static_cast<float>(native.x) - nodes[pose][offset]) <= node_tolerance)
                || !(std::abs(static_cast<float>(height - native.y) - nodes[pose][offset + 1]) <= node_tolerance)) {
                return CaptureResult::unsupported;
            }
        }
    }
    for (size_t slot = 0; slot < 2; ++slot) {
        auto& quads = description.batches[slot];
        for (size_t index = 0; index < quads.size(); ++index) {
            auto& quad = quads[index];
            const auto& reference_quad = samples[0].quads[slot][index];
            quad.hidden = hidden_quad(reference_quad);
            for (size_t pose = 1; pose < poses.size(); ++pose) {
                const auto& other = samples[pose].quads[slot][index];
                if (hidden_quad(other) != quad.hidden || !same_surface(reference_quad, other)) return CaptureResult::unsupported;
            }
            if (quad.hidden) continue;
            copy_surface(reference_quad, quad);
            QuadCorners corners{};
            for (size_t corner = 0; corner < 4; ++corner) {
                if (corner_depth(reference_quad, corner) != 0.f) return CaptureResult::unsupported;
                corners[corner] = corner_position(reference_quad, corner);
            }
            const auto& capsule = description.capsules[quad.capsule];
            if (!SkinnedModel::fit(nodes[0], capsule, corners, quad)) return CaptureResult::retry;
            for (size_t pose = 1; pose < poses.size(); ++pose) {
                for (size_t corner = 0; corner < 4; ++corner) {
                    std::array<float, 2> predicted{};
                    const auto actual = corner_position(samples[pose].quads[slot][index], corner);
                    if (!SkinnedModel::place(nodes[pose], capsule, quad, corner, predicted)
                        || !(std::abs(predicted[0] - actual[0]) <= corner_tolerance)
                        || !(std::abs(predicted[1] - actual[1]) <= corner_tolerance)) {
                        return CaptureResult::unsupported;
                    }
                }
            }
        }
    }
    SkinnedModel candidate(std::move(description));
    if (!candidate.valid()) return CaptureResult::unsupported;
    model = std::move(candidate);
    return CaptureResult::ready;
}

}