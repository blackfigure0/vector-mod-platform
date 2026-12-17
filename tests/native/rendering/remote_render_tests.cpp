#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "actors/game_remote_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <numbers>

#define CHECK(value) do { if (!(value)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #value); std::exit(1); } } while (false)

using namespace vector_platform::game;

namespace {

Address texture_test_image{};
constexpr size_t texture_test_image_size = 0x200000;
unsigned texture_resolutions{};
unsigned native_visits{};

void __fastcall count_native_visit(Address, Address) { ++native_visits; }

void failed_translucency_preserves_completed_work_and_reports_retry_boundaries() {
    const auto image = reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x40000,
        MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(image);
    const uint8_t opcode = 0xE9;
    const auto displacement = static_cast<int32_t>(reinterpret_cast<Address>(&count_native_visit) - image - 0x37B80 - 5);
    std::memcpy(reinterpret_cast<void*>(image + 0x37B80), &opcode, sizeof(opcode));
    std::memcpy(reinterpret_cast<void*>(image + 0x37B81), &displacement, sizeof(displacement));
    {
        PhantomComposite composite;
        RemoteRenderer renderer(image, composite, nullptr);
        const std::array opaque{RemoteDrawItem{1, 0, true, 1.f}};
        const std::array phantom{RemoteDrawItem{2, 1, true, .5f}};
        native_visits = 0;
        CHECK(renderer.render(phantom, false, 1.f) == RemoteRenderResult::retry_native);
        CHECK(native_visits == 0);
        CHECK(renderer.render(opaque, false, 1.f) == RemoteRenderResult::complete);
        CHECK(native_visits == 1);
        const std::array mixed{opaque[0], phantom[0]};
        CHECK(renderer.render(mixed, false, 1.f) == RemoteRenderResult::failed);
        CHECK(native_visits == 2);
    }
    CHECK(VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE));
}

uint32_t __fastcall virtual_texture_name(Address texture, Address) { return get<uint32_t>(texture + 0x24); }
uint32_t __cdecl physical_texture_name(uint32_t name) {
    ++texture_resolutions;
    return name == 74 ? 10 : 0;
}

void model_textures_use_physical_names_and_reject_unresolved_names() {
    texture_test_image = reinterpret_cast<Address>(VirtualAlloc(nullptr, texture_test_image_size,
        MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(texture_test_image);
    const auto write = [](Address offset, const auto& value) {
        std::memcpy(reinterpret_cast<void*>(texture_test_image + offset), &value, sizeof(value));
    };
    const auto jump = [&](Address offset, Address target) {
        write(offset, uint8_t{0xE9});
        write(offset + 1, static_cast<int32_t>(target - texture_test_image - offset - 5));
    };
    jump(0x22550, reinterpret_cast<Address>(&virtual_texture_name));
    jump(0x1CDC89, reinterpret_cast<Address>(&physical_texture_name));
    write(0xF0000, texture_test_image + 0xF1000);
    write(0xF101C, texture_test_image + 0x22550);
    write(0xF0024, uint32_t{74});
    texture_resolutions = 0;
    NativeModel model(texture_test_image);
    CHECK(model.texture_name(texture_test_image + 0xF0000) == 10 && texture_resolutions == 1);
    write(0xF0024, uint32_t{99});
    CHECK(model.texture_name(texture_test_image + 0xF0000) == 0 && texture_resolutions == 2);
    CHECK(model.texture_name(0) == 0 && texture_resolutions == 2);
    CHECK(VirtualFree(reinterpret_cast<void*>(texture_test_image), 0, MEM_RELEASE));
    texture_test_image = 0;
}

using Pass = RemotePassKind;

RemotePlanItem gpu(float opacity, gl::PixelRect rect) { return {false, opacity, rect}; }
RemotePlanItem native(float opacity) { return {true, opacity, {}}; }

std::vector<std::vector<uint16_t>> members(const RemotePlan& plan) {
    std::vector<std::vector<uint16_t>> result;
    for (const auto& pass : plan.passes) {
        result.emplace_back(plan.members.begin() + pass.first, plan.members.begin() + pass.first + pass.count);
    }
    return result;
}

std::array<gl::VertexAttribute, 2> attribute_state;
GLint bound_buffer{};

void WINAPI attribute_integer(GLuint index, GLenum property, GLint* output) {
    CHECK(index < attribute_state.size());
    const auto& state = attribute_state[index];
    switch (property) {
    case gl::attribute_buffer: *output = state.buffer; break;
    case gl::attribute_size: *output = state.size; break;
    case gl::attribute_type: *output = state.type; break;
    case gl::attribute_stride: *output = state.stride; break;
    case gl::attribute_normalized: *output = state.normalized; break;
    case gl::attribute_enabled: *output = state.enabled; break;
    default: CHECK(false);
    }
}

void WINAPI attribute_pointer(GLuint index, GLenum property, void** output) {
    CHECK(index < attribute_state.size() && property == gl::attribute_pointer);
    *output = attribute_state[index].pointer;
}

void WINAPI buffer_integer(GLenum property, GLint* output) {
    CHECK(property == gl::array_buffer_binding);
    *output = bound_buffer;
}

void WINAPI bind_buffer(GLenum target, GLuint buffer) {
    CHECK(target == gl::array_buffer);
    bound_buffer = static_cast<GLint>(buffer);
}

void WINAPI set_attribute(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void* pointer) {
    CHECK(index < attribute_state.size());
    attribute_state[index] = {bound_buffer, size, static_cast<GLint>(type), stride, normalized,
                              attribute_state[index].enabled, const_cast<void*>(pointer)};
}

void WINAPI enable_attribute(GLuint index) { attribute_state[index].enabled = GL_TRUE; }
void WINAPI disable_attribute(GLuint index) { attribute_state[index].enabled = GL_FALSE; }

void renderer_restores_vertex_pointer_layouts_and_their_buffers() {
    std::array<float, 12> client_vertices{};
    attribute_state = {{{17, 3, GL_FLOAT, 24, GL_FALSE, GL_TRUE, reinterpret_cast<void*>(16)},
                        {0, 4, GL_UNSIGNED_BYTE, 12, GL_TRUE, GL_FALSE, client_vertices.data()}}};
    const auto expected = attribute_state;
    gl::Api api;
    api.get_attribute = &attribute_integer;
    api.get_attribute_pointer = &attribute_pointer;
    api.get_integer = &buffer_integer;
    api.bind_buffer = &bind_buffer;
    api.attribute = &set_attribute;
    api.enable_attribute = &enable_attribute;
    api.disable_attribute = &disable_attribute;
    std::array<gl::VertexAttribute, 2> saved;
    for (GLuint index = 0; index < saved.size(); ++index) saved[index].capture(api, index);
    bound_buffer = 92;
    for (GLuint index = 0; index < saved.size(); ++index) {
        set_attribute(index, 4, GL_FLOAT, GL_FALSE, 48, nullptr);
        enable_attribute(index);
    }
    for (GLuint index = 0; index < saved.size(); ++index) saved[index].restore(api, index);
    CHECK(attribute_state == expected);
    CHECK(bound_buffer == 92);
}

void viewport_inside_drawable_is_used_as_is() {
    gl::DrawTarget target{};
    const gl::PixelRect drawable{0, 0, 1920, 1080};
    CHECK(gl::resolve_target({0, 0, 1280, 720}, 0, &drawable, false, target));
    CHECK(target.mapped == (gl::PixelRect{0, 0, 1280, 720}) && target.visible == target.mapped);
}

void layers_preserve_depth_only_for_constant_non_strict_planes() {
    std::array<float, 16> matrix{};
    matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.f;
    CHECK(supports_layer_depth(matrix, true, GL_LEQUAL));
    CHECK(supports_layer_depth(matrix, true, GL_GEQUAL));
    CHECK(supports_layer_depth(matrix, true, GL_ALWAYS));
    CHECK(!supports_layer_depth(matrix, true, GL_LESS));
    CHECK(!supports_layer_depth(matrix, true, GL_GREATER));
    matrix[2] = .25f;
    CHECK(!supports_layer_depth(matrix, true, GL_LEQUAL));
    CHECK(supports_layer_depth(matrix, false, GL_LEQUAL));
    matrix[2] = 0.f;
    matrix[7] = .25f;
    CHECK(!supports_layer_depth(matrix, true, GL_LEQUAL));
    matrix[7] = 0.f;
    matrix[15] = 0.f;
    CHECK(!supports_layer_depth(matrix, true, GL_LEQUAL));
}

void oversized_embedded_viewport_maps_to_the_surface() {
    gl::DrawTarget target{};
    const gl::PixelRect drawable{0, 0, 1438, 873};
    CHECK(gl::resolve_target({0, 0, 1920, 1080}, 0, &drawable, false, target));
    CHECK(target.viewport == (gl::PixelRect{0, 0, 1920, 1080}));
    CHECK(target.mapped == (gl::PixelRect{0, 0, 1438, 873}) && target.visible == target.mapped);
    CHECK(!gl::resolve_target({10, 0, 1920, 1080}, 0, &drawable, false, target));
}

void oversized_desktop_viewport_keeps_its_mapping() {
    gl::DrawTarget target{};
    const gl::PixelRect drawable{0, 0, 1438, 873};
    CHECK(gl::resolve_target({0, 0, 1920, 1080}, 0, &drawable, true, target));
    CHECK(target.mapped == (gl::PixelRect{0, 0, 1920, 1080}));
    CHECK(target.visible == (gl::PixelRect{0, 0, 1438, 873}));
}

void framebuffer_targets_use_the_viewport() {
    gl::DrawTarget target{};
    const gl::PixelRect drawable{0, 0, 100, 100};
    CHECK(gl::resolve_target({0, 0, 512, 256}, 7, &drawable, false, target));
    CHECK(target.framebuffer == 7 && target.mapped == (gl::PixelRect{0, 0, 512, 256}));
    CHECK(gl::resolve_target({0, 0, 512, 256}, 0, nullptr, false, target));
    CHECK(!gl::resolve_target({0, 0, 0, 256}, 0, nullptr, false, target));
}

void opaque_actors_share_one_direct_pass() {
    RemotePlan plan;
    const std::array items{gpu(1.f, {}), native(1.f), gpu(1.f, {})};
    plan_remote_passes(items, false, true, plan);
    CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::direct);
    CHECK(members(plan)[0] == (std::vector<uint16_t>{0, 1, 2}));
}

void separate_phantoms_share_one_layer() {
    RemotePlan plan;
    const std::array items{gpu(.5f, {0, 0, 10, 10}), gpu(.25f, {20, 0, 10, 10}), gpu(.75f, {40, 0, 10, 10})};
    plan_remote_passes(items, false, true, plan);
    CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::layer);
    CHECK(members(plan)[0] == (std::vector<uint16_t>{0, 1, 2}));
}

void rgba_targets_preserve_native_alpha_by_using_backdrop_copies() {
    RemotePlan plan;
    const std::array items{gpu(.5f, {0, 0, 10, 10}), gpu(.25f, {20, 0, 10, 10})};
    plan_remote_passes(items, false, supports_layer_alpha(8, GL_TRUE), plan);
    CHECK(plan.passes.size() == 2);
    CHECK(std::ranges::all_of(plan.passes, [](const RemotePass& pass) { return pass.kind == Pass::copy; }));
    const std::array shared{gpu(.5f, {0, 0, 10, 10}), gpu(.5f, {5, 0, 10, 10})};
    plan_remote_passes(shared, true, supports_layer_alpha(8, GL_TRUE), plan);
    CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::copy && plan.passes[0].count == 2);
    for (const auto [bits, writes] : {std::pair{0, GL_TRUE}, std::pair{8, GL_FALSE}}) {
        plan_remote_passes(items, false, supports_layer_alpha(bits, static_cast<GLboolean>(writes)), plan);
        CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::layer && plan.passes[0].count == 2);
    }
}

void overlapping_phantoms_keep_their_order_in_separate_layers() {
    RemotePlan plan;
    const std::array items{gpu(.5f, {0, 0, 10, 10}), gpu(.5f, {5, 5, 10, 10}), gpu(.5f, {40, 0, 10, 10})};
    plan_remote_passes(items, false, true, plan);
    CHECK(plan.passes.size() == 2 && plan.passes[0].kind == Pass::layer && plan.passes[1].kind == Pass::layer);
    CHECK(members(plan)[0] == (std::vector<uint16_t>{0}));
    CHECK(members(plan)[1] == (std::vector<uint16_t>{1, 2}));
}

void phantom_over_an_earlier_opaque_actor_is_drawn_after_it() {
    RemotePlan plan;
    const std::array items{gpu(1.f, {0, 0, 10, 10}), gpu(.5f, {5, 5, 10, 10}), gpu(.5f, {40, 0, 10, 10}),
                           gpu(1.f, {60, 0, 10, 10})};
    plan_remote_passes(items, false, true, plan);
    CHECK(plan.passes.size() == 3);
    CHECK(plan.passes[0].kind == Pass::direct && members(plan)[0] == (std::vector<uint16_t>{0}));
    CHECK(plan.passes[1].kind == Pass::layer && members(plan)[1] == (std::vector<uint16_t>{1, 2}));
    CHECK(plan.passes[2].kind == Pass::direct && members(plan)[2] == (std::vector<uint16_t>{3}));
    const std::array separate{gpu(1.f, {0, 0, 10, 10}), gpu(.5f, {40, 0, 10, 10}), gpu(1.f, {45, 5, 10, 10})};
    plan_remote_passes(separate, false, true, plan);
    CHECK(plan.passes.size() == 2);
    CHECK(plan.passes[0].kind == Pass::layer && members(plan)[0] == (std::vector<uint16_t>{1}));
    CHECK(plan.passes[1].kind == Pass::direct && members(plan)[1] == (std::vector<uint16_t>{0, 2}));
}

void native_or_unlayered_phantoms_use_copies() {
    RemotePlan plan;
    const std::array items{gpu(.5f, {0, 0, 10, 10}), native(.5f), gpu(.5f, {40, 0, 10, 10})};
    plan_remote_passes(items, false, true, plan);
    CHECK(plan.passes.size() == 3);
    CHECK(plan.passes[0].kind == Pass::layer && plan.passes[1].kind == Pass::copy && plan.passes[2].kind == Pass::layer);
    CHECK(plan.passes[1].opacity == .5f);
    plan_remote_passes(items, false, false, plan);
    CHECK(plan.passes.size() == 3 && std::ranges::all_of(plan.passes, [](const RemotePass& pass) {
        return pass.kind == Pass::copy && pass.count == 1;
    }));
}

void hidden_and_offscreen_phantoms_are_skipped() {
    RemotePlan plan;
    const std::array items{gpu(0.f, {0, 0, 10, 10}), gpu(.5f, {}), native(0.f), gpu(1.f, {})};
    plan_remote_passes(items, false, true, plan);
    CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::direct && members(plan)[0] == (std::vector<uint16_t>{3}));
}

void shared_opacity_composites_once() {
    RemotePlan plan;
    const std::array items{gpu(.5f, {0, 0, 10, 10}), gpu(.5f, {5, 5, 10, 10}), gpu(.5f, {})};
    plan_remote_passes(items, true, true, plan);
    CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::layer && plan.passes[0].opacity == .5f);
    CHECK(members(plan)[0] == (std::vector<uint16_t>{0, 1}));
    const std::array mixed{gpu(.5f, {0, 0, 10, 10}), native(.5f)};
    plan_remote_passes(mixed, true, true, plan);
    CHECK(plan.passes.size() == 1 && plan.passes[0].kind == Pass::copy && members(plan)[0] == (std::vector<uint16_t>{0, 1}));
}

void bounds_projection_is_conservative() {
    std::array<float, 16> matrix{};
    matrix[0] = 2.f / 1280.f;
    matrix[5] = 2.f / 720.f;
    matrix[10] = 1.f;
    matrix[12] = -1.f;
    matrix[13] = -1.f;
    matrix[15] = 1.f;
    const gl::PixelRect mapped{0, 0, 1280, 720};
    const auto rect = project_bounds({100.25f, 50.5f, 200.75f, 300.f}, matrix, mapped);
    CHECK(rect.x <= 100 && rect.y <= 50 && rect.x + rect.width >= 201 && rect.y + rect.height >= 300);
    CHECK(rect.x >= 98 && rect.y >= 48 && rect.x + rect.width <= 203 && rect.y + rect.height <= 302);
    const auto scaled = project_bounds({0.f, 0.f, 1280.f, 720.f}, matrix, {0, 0, 640, 360});
    CHECK(scaled.x == -1 && scaled.y == -1 && scaled.width == 642 && scaled.height == 362);
    matrix[15] = 0.f;
    CHECK(project_bounds({0.f, 0.f, 1.f, 1.f}, matrix, mapped) == mapped);
}

struct NativeSprite {
    std::array<std::array<float, 2>, 4> local;
};

std::array<float, 2> capsule_end(std::span<const float> nodes, const ModelCapsule& capsule, bool second) {
    const std::array a{nodes[2 * capsule.first], nodes[2 * capsule.first + 1]};
    const std::array b{nodes[2 * capsule.second], nodes[2 * capsule.second + 1]};
    if (!second) return {a[0] + (b[0] - a[0]) * capsule.first_margin, a[1] + (b[1] - a[1]) * capsule.first_margin};
    return {b[0] + (a[0] - b[0]) * capsule.second_margin, b[1] + (a[1] - b[1]) * capsule.second_margin};
}

QuadCorners native_segment(std::span<const float> nodes, const ModelCapsule& capsule, const NativeSprite& sprite) {
    const auto first = capsule_end(nodes, capsule, false);
    const auto second = capsule_end(nodes, capsule, true);
    const double dx = second[0] - first[0], dy = second[1] - first[1];
    const auto length = std::hypot(dx, dy);
    const auto degrees = std::acos(dx / length) * 180. / std::numbers::pi * (first[1] - second[1] > 0 ? 1. : -1.);
    const auto radians = -degrees * std::numbers::pi / 180.;
    const auto scale = length * .01;
    QuadCorners corners{};
    for (size_t corner = 0; corner < 4; ++corner) {
        const auto x = sprite.local[corner][0] * scale, y = static_cast<double>(sprite.local[corner][1]);
        corners[corner] = {static_cast<float>(first[0] + x * std::cos(radians) - y * std::sin(radians)),
                           static_cast<float>(first[1] + x * std::sin(radians) + y * std::cos(radians))};
    }
    return corners;
}

QuadCorners native_cap(std::span<const float> nodes, const ModelCapsule& capsule, bool second, float radius) {
    const auto center = capsule_end(nodes, capsule, second);
    return {{{center[0] - radius, center[1] - radius}, {center[0] + radius, center[1] - radius},
             {center[0] - radius, center[1] + radius}, {center[0] + radius, center[1] + radius}}};
}

ModelDescription description() {
    ModelDescription result;
    result.primary_count = 3;
    result.secondary = {{{0, .25}, {2, .75}}};
    result.capsules = {{0, 1, .1f, .2f}, {1, 3, 0.f, 0.f}};
    result.order = {ModelPart::fill, ModelPart::first_batch, ModelPart::second_batch};
    result.triangles = {{{0, 1, 3}}, {{1, 2, 3}}};
    result.fill = {1, 2, 3};
    result.blend = {1, 0x303};
    ModelQuad first_cap{0, VertexRole::first_cap};
    ModelQuad hidden{1, VertexRole::second_cap, true};
    ModelQuad second_cap{1, VertexRole::second_cap};
    result.batches[0] = {first_cap, hidden, second_cap};
    ModelQuad segment{0, VertexRole::segment};
    ModelQuad other{1, VertexRole::segment};
    result.batches[1] = {segment, other};
    for (auto& batch : result.batches) {
        for (auto& quad : batch) {
            quad.coordinates = {{{0.f, 1.f}, {1.f, 1.f}, {0.f, 0.f}, {1.f, 0.f}}};
            quad.colors.fill({0, 0, 0, 255});
        }
    }
    return result;
}

void skinning_reproduces_native_secondary_nodes_and_flips_height() {
    const SkinnedModel model(description());
    const std::array<NodePosition, 3> primary{{{10., 20., 5.}, {30., 60., 5.}, {-50., 100., 5.}}};
    std::array<float, 8> nodes{};
    model.skin(primary, 720., nodes);
    CHECK(nodes[0] == 10.f && nodes[1] == 700.f && nodes[4] == -50.f && nodes[5] == 620.f);
    CHECK(nodes[6] == static_cast<float>(10. * .25 + -50. * .75));
    CHECK(nodes[7] == static_cast<float>(720. - (20. * .25 + 100. * .75)));
}

void collapsed_segments_require_native_rendering_and_recover_with_the_next_pose() {
    auto source = description();
    source.batches[1][0].shape = {{{0.f, -2.f}, {1.f, -2.f}, {0.f, 2.f}, {1.f, 2.f}}};
    const SkinnedModel model(source);
    std::array<NodePosition, 3> primary{{{10., 20., 0.}, {10., 20., 0.}, {30., 40., 0.}}};
    std::array<float, 8> nodes{};
    CHECK(!model.skin(primary, 720., nodes));
    primary[1][0] = 50.;
    CHECK(model.skin(primary, 720., nodes));
}

void fitted_quads_follow_native_sprite_transforms() {
    const auto source = description();
    const NativeSprite segment{{{{-3.f, -4.5f}, {103.f, -4.5f}, {-3.f, 4.5f}, {103.f, 4.5f}}}};
    const std::array<float, 8> reference{0.f, 0.f, 40.f, 30.f, 80.f, -20.f, 50.f, 90.f};
    std::array<float, 8> rotated{};
    for (size_t node = 0; node < 4; ++node) {
        const auto x = reference[2 * node], y = reference[2 * node + 1];
        rotated[2 * node] = 300.f + x * std::cos(2.3f) - y * std::sin(2.3f);
        rotated[2 * node + 1] = 200.f + x * std::sin(2.3f) + y * std::cos(2.3f);
    }
    for (const auto& capsule : source.capsules) {
        ModelQuad quad{0, VertexRole::segment};
        CHECK(SkinnedModel::fit(reference, capsule, native_segment(reference, capsule, segment), quad));
        const auto expected = native_segment(rotated, capsule, segment);
        for (size_t corner = 0; corner < 4; ++corner) {
            std::array<float, 2> placed{};
            CHECK(SkinnedModel::place(rotated, capsule, quad, corner, placed));
            CHECK(std::abs(placed[0] - expected[corner][0]) < 1e-3f && std::abs(placed[1] - expected[corner][1]) < 1e-3f);
        }
        for (const bool second : {false, true}) {
            ModelQuad cap{0, second ? VertexRole::second_cap : VertexRole::first_cap};
            CHECK(SkinnedModel::fit(reference, capsule, native_cap(reference, capsule, second, 6.f), cap));
            const auto cap_expected = native_cap(rotated, capsule, second, 6.f);
            for (size_t corner = 0; corner < 4; ++corner) {
                std::array<float, 2> placed{};
                CHECK(SkinnedModel::place(rotated, capsule, cap, corner, placed));
                CHECK(std::abs(placed[0] - cap_expected[corner][0]) < 1e-3f);
                CHECK(std::abs(placed[1] - cap_expected[corner][1]) < 1e-3f);
            }
        }
    }
    const ModelCapsule degenerate{0, 1, .5f, .5f};
    ModelQuad quad{0, VertexRole::segment};
    CHECK(!SkinnedModel::fit(reference, degenerate, {}, quad));
}

void template_keeps_draw_order_and_skips_hidden_quads() {
    auto source = description();
    const std::array<float, 8> reference{0.f, 0.f, 40.f, 30.f, 80.f, -20.f, 50.f, 90.f};
    const NativeSprite segment{{{{-3.f, -4.5f}, {103.f, -4.5f}, {-3.f, 4.5f}, {103.f, 4.5f}}}};
    for (auto& batch : source.batches) {
        for (auto& quad : batch) {
            const auto& capsule = source.capsules[quad.capsule];
            const auto corners = quad.role == VertexRole::segment ? native_segment(reference, capsule, segment)
                : native_cap(reference, capsule, quad.role == VertexRole::second_cap, 6.f);
            CHECK(SkinnedModel::fit(reference, capsule, corners, quad));
        }
    }
    const SkinnedModel model(source);
    CHECK(model.valid() && model.node_count() == 4);
    CHECK(model.vertices().size() == 6 + 4 * 4 && model.indices().size() == 6 + 4 * 6);
    CHECK(model.vertices()[0].reference[3] == static_cast<float>(VertexRole::node));
    CHECK(model.vertices()[0].color == (std::array<uint8_t, 4>{1, 2, 3, 255}));
    CHECK(model.vertices()[6].surface[2] == 0.f && model.vertices()[14].surface[2] == 1.f);
    CHECK(model.indices()[6] == 6 && model.indices()[7] == 7 && model.indices()[8] == 8 && model.indices()[9] == 9);
    const auto bounds = model.bounds(reference);
    for (const auto& batch : source.batches) {
        for (const auto& quad : batch) {
            if (quad.hidden) continue;
            for (size_t corner = 0; corner < 4; ++corner) {
                std::array<float, 2> placed{};
                CHECK(SkinnedModel::place(reference, source.capsules[quad.capsule], quad, corner, placed));
                CHECK(placed[0] >= bounds.left && placed[0] <= bounds.right);
                CHECK(placed[1] >= bounds.bottom && placed[1] <= bounds.top);
            }
        }
    }
}

void visible_bounds_exclude_helpers_and_cover_rotated_extended_capsules() {
    ModelDescription source;
    source.primary_count = 3;
    source.capsules = {{0, 1, -.75f, -.3f}};
    source.triangles = {{{0, 1, 0}}};
    for (const auto role : {VertexRole::first_cap, VertexRole::second_cap, VertexRole::segment}) {
        ModelQuad quad{0, role};
        quad.shape = role == VertexRole::segment
            ? QuadCorners{{{-.2f, -4.f}, {1.3f, -4.f}, {-.2f, 6.f}, {1.3f, 6.f}}}
            : QuadCorners{{{-7.f, -5.f}, {8.f, -5.f}, {-7.f, 9.f}, {8.f, 9.f}}};
        source.batches[0].push_back(quad);
    }
    ModelQuad hidden{0, VertexRole::first_cap, true};
    hidden.shape.fill({1.e6f, -1.e6f});
    source.batches[0].push_back(hidden);
    const SkinnedModel model(source);
    for (unsigned frame = 0; frame < 64; ++frame) {
        const auto angle = static_cast<float>(frame) * .17f;
        const auto length = 2.f + frame * .5f;
        const std::array<float, 6> nodes{100.f, 50.f, 100.f + length * std::cos(angle), 50.f + length * std::sin(angle),
                                        1.e6f, -1.e6f};
        const auto bounds = model.bounds(nodes);
        CHECK(bounds.left > -100.f && bounds.right < 300.f && bounds.bottom > -150.f && bounds.top < 250.f);
        for (const auto& quad : source.batches[0]) {
            if (quad.hidden) continue;
            for (size_t corner = 0; corner < 4; ++corner) {
                std::array<float, 2> point{};
                CHECK(SkinnedModel::place(nodes, source.capsules[0], quad, corner, point));
                CHECK(point[0] >= bounds.left && point[0] <= bounds.right);
                CHECK(point[1] >= bounds.bottom && point[1] <= bounds.top);
            }
        }
        auto different_helper = nodes;
        different_helper[4] = -1.e7f;
        different_helper[5] = 1.e7f;
        const auto other = model.bounds(different_helper);
        CHECK(bounds.left == other.left && bounds.right == other.right && bounds.bottom == other.bottom && bounds.top == other.top);
    }
}

}

namespace vector_platform::game {

bool read(Address address, void* output, size_t size) noexcept {
    if (!texture_test_image || address < texture_test_image || address - texture_test_image >= texture_test_image_size
        || size > texture_test_image_size - (address - texture_test_image)) return false;
    std::memcpy(output, reinterpret_cast<const void*>(address), size);
    return true;
}

struct PhantomComposite::Renderer {};
PhantomComposite::PhantomComposite(StackCall call) noexcept : stack_call_(call) {}
PhantomComposite::~PhantomComposite() = default;
bool PhantomComposite::available() noexcept { return false; }
bool PhantomComposite::capture() noexcept { return false; }
void PhantomComposite::blend(float) noexcept {}

}

int main() {
    failed_translucency_preserves_completed_work_and_reports_retry_boundaries();
    model_textures_use_physical_names_and_reject_unresolved_names();
    layers_preserve_depth_only_for_constant_non_strict_planes();
    renderer_restores_vertex_pointer_layouts_and_their_buffers();
    viewport_inside_drawable_is_used_as_is();
    oversized_embedded_viewport_maps_to_the_surface();
    oversized_desktop_viewport_keeps_its_mapping();
    framebuffer_targets_use_the_viewport();
    opaque_actors_share_one_direct_pass();
    separate_phantoms_share_one_layer();
    rgba_targets_preserve_native_alpha_by_using_backdrop_copies();
    overlapping_phantoms_keep_their_order_in_separate_layers();
    phantom_over_an_earlier_opaque_actor_is_drawn_after_it();
    native_or_unlayered_phantoms_use_copies();
    hidden_and_offscreen_phantoms_are_skipped();
    shared_opacity_composites_once();
    bounds_projection_is_conservative();
    skinning_reproduces_native_secondary_nodes_and_flips_height();
    collapsed_segments_require_native_rendering_and_recover_with_the_next_pose();
    fitted_quads_follow_native_sprite_transforms();
    template_keeps_draw_order_and_skips_hidden_quads();
    visible_bounds_exclude_helpers_and_cover_rotated_extended_capsules();
}