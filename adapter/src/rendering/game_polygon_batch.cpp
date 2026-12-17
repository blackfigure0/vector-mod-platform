#include "game_polygon_batch.hpp"
#include "core/native_bindings.hpp"

#include <cstddef>
#include <cstring>

namespace vector_platform::game {
namespace {

constexpr NativeFunction<Address (__cdecl*)()> shader_cache{0x3BB60};
constexpr NativeFunction<Address (__thiscall*)(Address, const char*)> find_shader{0x1E2B0};
constexpr NativeFunction<void (__thiscall*)(Address)> use_shader{0x283F0};
constexpr NativeFunction<void (__thiscall*)(Address)> shader_matrices{0x27970};
constexpr NativeFunction<void (__cdecl*)(uint32_t)> enable_attributes{0x1239E0};
constexpr NativeFunction<void (__cdecl*)(uint32_t, int, uint32_t, uint8_t, int, const void*)> attribute{0x1C71C6};
constexpr NativeFunction<void (__cdecl*)(uint32_t, int, int)> draw_arrays{0x1C71BC};
constexpr Address draw_count = 0x2E166C;
constexpr uint32_t float_attribute = 0x1406;
constexpr uint32_t triangles = 4;

static_assert(sizeof(vmod_draw_polygon::rgba) == sizeof(std::array<float, 4>));

}

bool PolygonBatch::prepare(std::span<const vmod_draw_point> points, std::span<const vmod_draw_polygon> polygons) {
    offsets_.clear();
    if (points.size() > VMOD_DRAW_VERTICES || polygons.size() > VMOD_DRAW_POLYGONS) return false;
    size_t count = 0;
    for (const auto& polygon : polygons) {
        if (polygon.count < 3 || polygon.count > 64 || polygon.first > points.size()
            || polygon.count > points.size() - polygon.first) return false;
        count += (polygon.count - 2) * 3;
    }
    if (vertices_.size() < count) vertices_.resize(count);
    offsets_.resize(polygons.size() + 1);
    auto* vertex = vertices_.data();
    auto* offset = offsets_.data();
    for (const auto& polygon : polygons) {
        *offset++ = static_cast<uint32_t>(vertex - vertices_.data());
        const auto* corners = points.data() + polygon.first;
        const auto emit = [&](const vmod_draw_point& corner) {
            vertex->position = corner;
            std::memcpy(vertex->color.data(), polygon.rgba, sizeof(polygon.rgba));
            ++vertex;
        };
        for (uint32_t index = 1; index + 1 < polygon.count; ++index) {
            emit(corners[0]);
            emit(corners[index]);
            emit(corners[index + 1]);
        }
    }
    *offset = static_cast<uint32_t>(count);
    return true;
}

bool PolygonBatch::paint(Address image, size_t first, size_t count) noexcept {
    if (!count) return true;
    if (first >= offsets_.size() || count >= offsets_.size() - first) return false;
    if (!shader_) {
        const auto cache = shader_cache.at(image)();
        if (!cache) return false;
        shader_ = find_shader.at(image)(cache, "ShaderPositionColor");
        if (!shader_) return false;
    }
    use_shader.at(image)(shader_);
    shader_matrices.at(image)(shader_);
    enable_attributes.at(image)(3);
    const auto* start = vertices_.data() + offsets_[first];
    attribute.at(image)(0, 2, float_attribute, 0, sizeof(Vertex), &start->position);
    attribute.at(image)(1, 4, float_attribute, 0, sizeof(Vertex), start->color.data());
    draw_arrays.at(image)(triangles, 0, static_cast<int>(offsets_[first + count] - offsets_[first]));
    ++*reinterpret_cast<uint32_t*>(image + draw_count);
    return true;
}

void PolygonBatch::clear() noexcept {
    vertices_.clear();
    offsets_.clear();
    shader_ = 0;
}

}