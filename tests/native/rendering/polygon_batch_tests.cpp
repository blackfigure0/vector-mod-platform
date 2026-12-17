#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "rendering/game_polygon_batch.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

using namespace vector_platform::game;

namespace {

struct Vertex {
    vmod_draw_point position;
    std::array<float, 4> color;
};

Address image{};
unsigned lookups{}, uses{}, matrices{}, draws{};
bool missing_shader{};
const void* positions{};
const void* colors{};
std::vector<Vertex> submitted;

Address __cdecl cache() { return image + 0x300000; }
Address __fastcall shader(Address object, Address, const char* name) {
    CHECK(object == image + 0x300000 && std::string_view(name) == "ShaderPositionColor");
    ++lookups;
    return missing_shader ? 0 : image + 0x300004;
}
void __fastcall use(Address object, Address) { CHECK(object == image + 0x300004); ++uses; }
void __fastcall matrix(Address object, Address) { CHECK(object == image + 0x300004); ++matrices; }
void __cdecl enable(uint32_t flags) { CHECK(flags == 3); }
void __cdecl attribute(uint32_t index, int size, uint32_t type, uint8_t normalized, int stride, const void* pointer) {
    CHECK(index < 2 && size == (index ? 4 : 2) && type == 0x1406 && !normalized && stride == sizeof(Vertex));
    if (index) colors = pointer;
    else positions = pointer;
}
void __cdecl draw(uint32_t mode, int first, int count) {
    CHECK(mode == 4 && first == 0 && count > 0 && count % 3 == 0);
    CHECK(static_cast<const char*>(colors) - static_cast<const char*>(positions) == offsetof(Vertex, color));
    submitted.resize(count);
    std::memcpy(submitted.data(), positions, count * sizeof(Vertex));
    ++draws;
}

void jump(Address offset, Address target) {
    *reinterpret_cast<uint8_t*>(image + offset) = 0xE9;
    const auto relative = static_cast<int32_t>(target - image - offset - 5);
    std::memcpy(reinterpret_cast<void*>(image + offset + 1), &relative, sizeof(relative));
}

void preserves_fan_vertices_colors_and_order() {
    const std::array points{vmod_draw_point{1.25f, -2.5f}, vmod_draw_point{3.5f, 4.75f},
        vmod_draw_point{5.f, 6.f}, vmod_draw_point{7.f, 8.f}, vmod_draw_point{9.f, 10.f}};
    const std::array polygons{vmod_draw_polygon{0, 4, {.58f, .035f, .13f, .78f}},
        vmod_draw_polygon{1, 3, {1.f, .26f, .33f, .72f}},
        vmod_draw_polygon{2, 3, {.86f, .08f, .20f, 0.f}}};
    PolygonBatch batch;
    CHECK(batch.prepare(points, polygons));
    CHECK(batch.paint(image, 0, 3));
    CHECK(submitted.size() == 12 && lookups == 1 && draws == 1 && uses == 1 && matrices == 1);
    const std::array indices{0, 1, 2, 0, 2, 3, 1, 2, 3, 2, 3, 4};
    for (size_t index = 0; index < indices.size(); ++index) {
        CHECK(!std::memcmp(&submitted[index].position, &points[indices[index]], sizeof(vmod_draw_point)));
        CHECK(!std::memcmp(submitted[index].color.data(), polygons[index < 6 ? 0 : index < 9 ? 1 : 2].rgba, sizeof(Vertex::color)));
    }
    CHECK(batch.paint(image, 1, 1));
    CHECK(submitted.size() == 3 && submitted[0].position.x == points[1].x && lookups == 1);
    CHECK(!batch.paint(image, 2, 2));
    CHECK(!batch.paint(image, std::numeric_limits<size_t>::max(), 1));
    CHECK(!batch.paint(image, 0, std::numeric_limits<size_t>::max()));
    CHECK(batch.paint(image, 0, 0));
    CHECK(draws == 2 && *reinterpret_cast<uint32_t*>(image + 0x2E166C) == 2);
    CHECK(batch.prepare(points, std::span(polygons).first(1)));
    CHECK(batch.paint(image, 0, 1) && submitted.size() == 6);
    CHECK(!batch.paint(image, 1, 1));
    batch.clear();
    CHECK(!batch.paint(image, 0, 1));
    CHECK(batch.prepare(points, polygons));
    missing_shader = true;
    const auto previous_draws = draws;
    CHECK(!batch.paint(image, 0, 3) && draws == previous_draws);
    missing_shader = false;
    CHECK(batch.paint(image, 0, 3) && lookups == 3);
    auto invalid = polygons;
    invalid[1].first = UINT32_MAX;
    CHECK(!batch.prepare(points, invalid) && !batch.paint(image, 0, 1));
    invalid = polygons;
    invalid[0].count = 2;
    CHECK(!batch.prepare(points, invalid));
    CHECK(batch.prepare({}, {}) && batch.paint(image, 0, 0) && !batch.paint(image, 0, 1));
}

}

int main() {
    image = reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x310000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(image);
    jump(0x3BB60, reinterpret_cast<Address>(cache));
    jump(0x1E2B0, reinterpret_cast<Address>(shader));
    jump(0x283F0, reinterpret_cast<Address>(use));
    jump(0x27970, reinterpret_cast<Address>(matrix));
    jump(0x1239E0, reinterpret_cast<Address>(enable));
    jump(0x1C71C6, reinterpret_cast<Address>(attribute));
    jump(0x1C71BC, reinterpret_cast<Address>(draw));
    preserves_fan_vertices_colors_and_order();
    CHECK(VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE));
}