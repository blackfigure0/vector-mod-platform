#include "game_remote_renderer.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>
#include <optional>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address native_visit = 0x37B80;
constexpr Address matrix_get = 0x13B6C0;
constexpr Address matrix_multiply = 0x13AFA0;
constexpr uint32_t modelview_stack = 0x1700;
constexpr uint32_t projection_stack = 0x1701;

constexpr GLuint reference_attribute = 0;
constexpr GLuint shape_attribute = 1;
constexpr GLuint surface_attribute = 2;
constexpr GLuint color_attribute = 3;
constexpr GLuint quad_attribute = 0;
constexpr GLuint opacity_attribute = 1;
constexpr size_t actor_attributes = 4;
constexpr size_t texture_units = 3;
constexpr GLint node_texels = SkinnedModel::node_limit / 2;
constexpr GLenum rgba32f = 0x8814;
constexpr size_t slot_vertices = SkinnedModel::vertex_limit;
constexpr size_t quad_floats = 30;
constexpr float pixel_limit = 1.e8f;

static_assert(RemoteRenderer::slots * slot_vertices <= 65536);
static_assert(RemoteRenderer::node_stride == static_cast<size_t>(node_texels) * 4);

using Method = void (__thiscall*)(Address);
using MatrixGet = void (__cdecl*)(uint32_t, float*);
using MatrixMultiply = float* (__cdecl*)(float*, const float*, const float*);

constexpr const char* actor_vertex_source = R"(#ifdef GL_ES
precision highp float;
varying lowp vec4 v_color;
varying mediump vec2 v_uv;
varying lowp float v_kind;
#else
varying vec4 v_color;
varying vec2 v_uv;
varying float v_kind;
#endif
attribute vec4 a_reference;
attribute vec4 a_shape;
attribute vec3 a_surface;
attribute vec4 a_color;
uniform mat4 u_projection;
uniform sampler2D u_nodes;
uniform vec2 u_node_scale;
vec2 node(float index) {
    float texel = floor(index * 0.5);
    vec4 pair = texture2DLod(u_nodes, vec2((texel + 0.5) * u_node_scale.x, (a_reference.z + 0.5) * u_node_scale.y), 0.0);
    return index - texel * 2.0 < 0.5 ? pair.xy : pair.zw;
}
void main() {
    vec2 first = node(a_reference.x);
    vec2 position = first;
    if (a_reference.w < 2.5) {
        vec2 second = node(a_reference.y);
        vec2 start = first + (second - first) * a_shape.x;
        vec2 end = second + (first - second) * a_shape.y;
        if (a_reference.w < 0.5) {
            position = start + a_shape.zw;
        } else if (a_reference.w < 1.5) {
            position = end + a_shape.zw;
        } else {
            vec2 span = end - start;
            position = start + span * a_shape.z + vec2(-span.y, span.x) * (a_shape.w / length(span));
        }
    }
    v_color = a_color;
    v_uv = a_surface.xy;
    v_kind = a_surface.z;
    gl_Position = u_projection * vec4(position, 0.0, 1.0);
}
)";

constexpr const char* actor_fragment_source = R"(#ifdef GL_ES
precision lowp float;
#endif
uniform sampler2D u_texture0;
uniform sampler2D u_texture1;
varying vec4 v_color;
varying vec2 v_uv;
varying float v_kind;
void main() {
    vec4 first = texture2D(u_texture0, v_uv);
    vec4 second = texture2D(u_texture1, v_uv);
    vec4 texel = v_kind < 0.5 ? first : second;
    gl_FragColor = v_kind < 1.5 ? v_color * texel : v_color;
}
)";

constexpr const char* composite_vertex_source = R"(#ifdef GL_ES
precision highp float;
#endif
attribute vec4 a_quad;
attribute float a_opacity;
uniform vec2 u_plane;
varying vec2 v_uv;
varying float v_opacity;
void main() {
    v_uv = a_quad.zw;
    v_opacity = a_opacity;
    gl_Position = vec4(a_quad.xy, u_plane.x, 1.0);
}
)";

constexpr const char* composite_fragment_source = R"(#ifdef GL_ES
#ifdef GL_FRAGMENT_PRECISION_HIGH
precision highp float;
#else
precision mediump float;
#endif
#endif
uniform sampler2D u_layer;
varying vec2 v_uv;
varying float v_opacity;
void main() {
    gl_FragColor = texture2D(u_layer, v_uv) * v_opacity;
}
)";

bool overlapping(const RemotePlanItem& left, const RemotePlanItem& right) noexcept {
    return left.requires_copy || right.requires_copy || gl::overlaps(left.rect, right.rect);
}

void drain_errors(const gl::Api& api) noexcept {
    for (int attempt = 0; attempt < 16 && api.get_error() != GL_NO_ERROR; ++attempt) {}
}

}

void plan_remote_passes(std::span<const RemotePlanItem> items, bool shared, bool layered, RemotePlan& plan) {
    plan.passes.clear();
    plan.members.clear();
    const auto emit = [&](RemotePassKind kind, std::span<const uint16_t> members, float opacity) {
        if (members.empty()) return;
        if (kind == RemotePassKind::direct && !plan.passes.empty() && plan.passes.back().kind == RemotePassKind::direct) {
            plan.passes.back().count = static_cast<uint16_t>(plan.passes.back().count + members.size());
        } else {
            plan.passes.push_back({kind, static_cast<uint16_t>(plan.members.size()), static_cast<uint16_t>(members.size()), opacity});
        }
        plan.members.insert(plan.members.end(), members.begin(), members.end());
    };
    if (shared) {
        std::array<uint16_t, RemoteRenderer::slots> members{};
        size_t count = 0;
        bool native = false;
        float opacity = 1.f;
        for (size_t index = 0; index < items.size() && count < members.size(); ++index) {
            const auto& item = items[index];
            if (!(item.opacity > 0.f)) continue;
            if (layered && !item.requires_copy && item.rect.empty()) continue;
            native = native || item.requires_copy;
            opacity = item.opacity;
            members[count++] = static_cast<uint16_t>(index);
        }
        const auto kind = opacity >= 1.f ? RemotePassKind::direct : layered && !native ? RemotePassKind::layer : RemotePassKind::copy;
        emit(kind, std::span(members).first(count), opacity);
        return;
    }
    std::array<uint16_t, RemoteRenderer::slots> layer{};
    std::array<uint16_t, RemoteRenderer::slots> direct{};
    size_t layer_count = 0, direct_count = 0;
    const auto flush = [&] {
        emit(RemotePassKind::layer, std::span(layer).first(layer_count), 1.f);
        emit(RemotePassKind::direct, std::span(direct).first(direct_count), 1.f);
        layer_count = direct_count = 0;
    };
    for (size_t index = 0; index < items.size(); ++index) {
        const auto& item = items[index];
        const auto member = static_cast<uint16_t>(index);
        if (!(item.opacity > 0.f)) continue;
        if (item.opacity >= 1.f) {
            if (direct_count < direct.size()) direct[direct_count++] = member;
            continue;
        }
        if (item.requires_copy || !layered) {
            flush();
            emit(RemotePassKind::copy, std::span(&member, 1), item.opacity);
            continue;
        }
        if (item.rect.empty()) continue;
        const auto conflicts = [&](std::span<const uint16_t> members) {
            return std::ranges::any_of(members, [&](uint16_t other) { return overlapping(item, items[other]); });
        };
        if (conflicts(std::span(layer).first(layer_count)) || conflicts(std::span(direct).first(direct_count))) flush();
        if (layer_count < layer.size()) layer[layer_count++] = member;
    }
    flush();
}

gl::PixelRect project_bounds(const WorldBounds& bounds, const std::array<float, 16>& matrix, const gl::PixelRect& mapped) noexcept {
    float left = pixel_limit, bottom = pixel_limit, right = -pixel_limit, top = -pixel_limit;
    for (const auto x : {bounds.left, bounds.right}) {
        for (const auto y : {bounds.bottom, bounds.top}) {
            const auto clip_x = matrix[0] * x + matrix[4] * y + matrix[12];
            const auto clip_y = matrix[1] * x + matrix[5] * y + matrix[13];
            const auto clip_w = matrix[3] * x + matrix[7] * y + matrix[15];
            if (!(clip_w > 0.f)) return mapped;
            const auto pixel_x = static_cast<float>(mapped.x) + (clip_x / clip_w + 1.f) * .5f * static_cast<float>(mapped.width);
            const auto pixel_y = static_cast<float>(mapped.y) + (clip_y / clip_w + 1.f) * .5f * static_cast<float>(mapped.height);
            if (!std::isfinite(pixel_x) || !std::isfinite(pixel_y)) return mapped;
            left = std::min(left, pixel_x);
            right = std::max(right, pixel_x);
            bottom = std::min(bottom, pixel_y);
            top = std::max(top, pixel_y);
        }
    }
    const auto edge = [](float value) { return static_cast<GLint>(std::clamp(value, -pixel_limit, pixel_limit)); };
    const auto x = edge(std::floor(left)) - 1;
    const auto y = edge(std::floor(bottom)) - 1;
    return {x, y, edge(std::ceil(right)) + 1 - x, edge(std::ceil(top)) + 1 - y};
}

bool supports_layer_depth(const std::array<float, 16>& matrix, bool depth_test, GLenum function) noexcept {
    if (!depth_test) return true;
    return (function == GL_LEQUAL || function == GL_GEQUAL || function == GL_ALWAYS)
        && matrix[2] == 0.f && matrix[6] == 0.f && matrix[3] == 0.f && matrix[7] == 0.f
        && matrix[15] > 0.f && std::isfinite(matrix[14] / matrix[15]);
}

bool supports_layer_alpha(GLint alpha_bits, GLboolean alpha_write) noexcept {
    return alpha_bits == 0 || alpha_write == GL_FALSE;
}

struct RemoteRenderer::Device {
    gl::Context context;
    gl::Api api;
    GLuint program{}, composite{};
    GLint projection{-1};
    GLint composite_plane{-1};
    GLuint vertices{}, indices{}, nodes{};
    GLuint layer_framebuffer{}, layer_texture{};
    GLint layer_width{}, layer_height{}, maximum_size{};
    bool ready{}, layers{}, layer_complete{}, split_framebuffers{};
    std::array<uint64_t, slots> uploaded{};
    uint64_t uploaded_indices{};

    bool prepare() noexcept {
        const auto current = gl::current_context();
        if (!current.handle || !current.library) return false;
        if (context == current) return ready;
        *this = Device{};
        context = current;
        if (!api.load(context.library, context.desktop)) return false;
        drain_errors(api);
        if (api.integer(gl::vertex_texture_units) < 1 || api.integer(gl::combined_texture_units) < static_cast<GLint>(texture_units)
            || (!context.desktop && !api.has_extension("GL_OES_texture_float"))) {
            return false;
        }
        program = api.program(actor_vertex_source, actor_fragment_source,
                              {{reference_attribute, "a_reference"}, {shape_attribute, "a_shape"},
                               {surface_attribute, "a_surface"}, {color_attribute, "a_color"}});
        composite = api.program(composite_vertex_source, composite_fragment_source,
                                {{quad_attribute, "a_quad"}, {opacity_attribute, "a_opacity"}});
        if (!program) return false;
        const auto previous_program = api.integer(gl::current_program);
        api.use_program(program);
        api.uniform_integer(api.uniform_location(program, "u_texture0"), 0);
        api.uniform_integer(api.uniform_location(program, "u_texture1"), 1);
        api.uniform_integer(api.uniform_location(program, "u_nodes"), 2);
        const GLfloat scale[2]{1.f / static_cast<GLfloat>(node_texels), 1.f / static_cast<GLfloat>(slots)};
        api.uniform_vector2(api.uniform_location(program, "u_node_scale"), 1, scale);
        projection = api.uniform_location(program, "u_projection");
        if (composite) {
            api.use_program(composite);
            api.uniform_integer(api.uniform_location(composite, "u_layer"), 0);
            composite_plane = api.uniform_location(composite, "u_plane");
        }
        api.use_program(previous_program);

        const auto previous_array = api.integer(gl::array_buffer_binding);
        api.gen_buffers(1, &vertices);
        api.gen_buffers(1, &indices);
        api.bind_buffer(gl::array_buffer, vertices);
        api.buffer_data(gl::array_buffer, static_cast<intptr_t>(slots * slot_vertices * sizeof(ModelVertex)), nullptr, gl::static_draw);
        api.bind_buffer(gl::array_buffer, previous_array);

        const auto previous_unit = api.integer(gl::active_texture);
        api.activate_texture(gl::texture_unit_zero);
        const auto previous_texture = api.integer(GL_TEXTURE_BINDING_2D);
        const auto unpack = context.desktop ? api.integer(gl::unpack_buffer_binding) : 0;
        if (unpack) api.bind_buffer(gl::unpack_buffer, 0);
        api.gen_textures(1, &nodes);
        api.bind_texture(GL_TEXTURE_2D, nodes);
        api.texture_image(GL_TEXTURE_2D, 0, context.desktop ? static_cast<GLint>(rgba32f) : GL_RGBA, node_texels,
                          static_cast<GLsizei>(slots), 0, GL_RGBA, GL_FLOAT, nullptr);
        for (const auto [name, value] : {std::pair{GL_TEXTURE_MIN_FILTER, GL_NEAREST}, std::pair{GL_TEXTURE_MAG_FILTER, GL_NEAREST},
                                         std::pair{GL_TEXTURE_WRAP_S, static_cast<int>(gl::clamp_to_edge)},
                                         std::pair{GL_TEXTURE_WRAP_T, static_cast<int>(gl::clamp_to_edge)}}) {
            api.texture_parameter(GL_TEXTURE_2D, name, value);
        }
        if (composite && api.load_framebuffer_objects(context.library)) {
            api.gen_framebuffers(1, &layer_framebuffer);
            api.gen_textures(1, &layer_texture);
            api.bind_texture(GL_TEXTURE_2D, layer_texture);
            for (const auto [name, value] : {std::pair{GL_TEXTURE_MIN_FILTER, GL_NEAREST}, std::pair{GL_TEXTURE_MAG_FILTER, GL_NEAREST},
                                             std::pair{GL_TEXTURE_WRAP_S, static_cast<int>(gl::clamp_to_edge)},
                                             std::pair{GL_TEXTURE_WRAP_T, static_cast<int>(gl::clamp_to_edge)}}) {
                api.texture_parameter(GL_TEXTURE_2D, name, value);
            }
            layers = layer_framebuffer && layer_texture && composite_plane >= 0;
            split_framebuffers = context.desktop || api.has_extension("GL_ANGLE_framebuffer_blit");
        }
        api.bind_texture(GL_TEXTURE_2D, previous_texture);
        if (unpack) api.bind_buffer(gl::unpack_buffer, unpack);
        api.activate_texture(previous_unit);
        maximum_size = api.integer(GL_MAX_TEXTURE_SIZE);
        ready = projection >= 0 && vertices && indices && nodes && api.get_error() == GL_NO_ERROR;
        return ready;
    }

    void release() noexcept {
        if (!context.handle || gl::current_context() != context) return;
        if (program) api.delete_program(program);
        if (composite) api.delete_program(composite);
        if (vertices) api.delete_buffers(1, &vertices);
        if (indices) api.delete_buffers(1, &indices);
        if (nodes) api.delete_textures(1, &nodes);
        if (layer_texture) api.delete_textures(1, &layer_texture);
        if (layer_framebuffer) api.delete_framebuffers(1, &layer_framebuffer);
        *this = Device{};
    }

    bool prepare_layer(const gl::PixelRect& size) noexcept {
        if (!layers || size.width > maximum_size || size.height > maximum_size) return false;
        if (layer_width == size.width && layer_height == size.height) return layer_complete;
        const auto previous_unit = api.integer(gl::active_texture);
        api.activate_texture(gl::texture_unit_zero);
        const auto previous_texture = api.integer(GL_TEXTURE_BINDING_2D);
        const auto unpack = context.desktop ? api.integer(gl::unpack_buffer_binding) : 0;
        if (unpack) api.bind_buffer(gl::unpack_buffer, 0);
        drain_errors(api);
        api.bind_texture(GL_TEXTURE_2D, layer_texture);
        api.texture_image(GL_TEXTURE_2D, 0, context.desktop ? GL_RGBA8 : GL_RGBA, size.width, size.height, 0, GL_RGBA,
                          GL_UNSIGNED_BYTE, nullptr);
        api.bind_texture(GL_TEXTURE_2D, previous_texture);
        if (unpack) api.bind_buffer(gl::unpack_buffer, unpack);
        api.activate_texture(previous_unit);
        const auto previous_framebuffer = api.integer(gl::framebuffer_binding);
        const auto previous_read = split_framebuffers ? api.integer(gl::read_framebuffer_binding) : previous_framebuffer;
        api.bind_framebuffer(gl::framebuffer, layer_framebuffer);
        api.attach_texture(gl::framebuffer, gl::color_attachment, GL_TEXTURE_2D, layer_texture, 0);
        layer_complete = api.framebuffer_status(gl::framebuffer) == gl::framebuffer_complete;
        api.bind_framebuffer(gl::framebuffer, previous_framebuffer);
        if (previous_read != previous_framebuffer) api.bind_framebuffer(gl::read_framebuffer, previous_read);
        layer_complete = layer_complete && api.get_error() == GL_NO_ERROR;
        layer_width = size.width;
        layer_height = size.height;
        return layer_complete;
    }
};

struct RemoteRenderer::Frame {
    struct Range {
        uint32_t first{}, count{};
    };

    struct Saved {
        GLint program{}, array_buffer{}, element_buffer{}, active_unit{};
        std::array<GLint, texture_units> textures{};
        std::array<GLint, texture_units> samplers{};
        std::array<gl::VertexAttribute, actor_attributes> attributes{};
        GLboolean blend{};
        std::array<GLint, 4> blend_factors{};
        bool layer{};
        GLint framebuffer{}, read_framebuffer{};
        std::array<GLint, 4> scissor{};
        std::array<GLfloat, 4> clear_color{};
        std::array<GLboolean, 4> color_mask{};
        std::array<GLint, 2> equations{};
        GLboolean scissor_test{}, cull_face{};
        GLboolean depth_test{}, depth_write{};
    };

    RemoteRenderer* owner{};
    std::span<const RemoteDrawItem> items;
    std::array<float, 16> matrix{};
    gl::DrawTarget target{};
    bool targeted{}, layered{}, uploaded{}, failed{}, started{};
    std::vector<Range> ranges;
    std::vector<uint16_t> indices;
    std::vector<std::pair<uint16_t, uint64_t>> index_key;
    uint64_t index_revision{};
    std::vector<RemotePlanItem> plan_items;
    RemotePlan plan;
    std::vector<ModelVertex> upload;
    std::vector<GLfloat> quads;
    size_t rows{};
    size_t pass{}, pass_end{};
    std::span<const uint16_t> members;
    Saved saved{};
    bool actor_state{};
    std::array<GLuint, 2> bound_textures{};
    std::optional<std::array<uint32_t, 2>> bound_blend;

    void reserve() {
        ranges.resize(slots);
        indices.reserve(slots * SkinnedModel::index_limit);
        index_key.reserve(slots);
        plan_items.reserve(slots);
        plan.passes.reserve(slots * 2);
        plan.members.reserve(slots * 2);
        upload.resize(slot_vertices);
        quads.resize(slots * quad_floats);
    }
};

RemoteRenderer::RemoteRenderer(Address image, PhantomComposite& composite, PhantomComposite::StackCall stack_call) noexcept
    : image_(image), composite_(composite), stack_call_(stack_call) {
    try {
        auto device = std::make_unique<Device>();
        auto frame = std::make_unique<Frame>();
        frame->reserve();
        nodes_.assign(slots * node_stride, 0.f);
        device_ = std::move(device);
        frame_ = std::move(frame);
        frame_->owner = this;
    } catch (...) {
        device_.reset();
        frame_.reset();
        nodes_.clear();
    }
}

RemoteRenderer::~RemoteRenderer() {
    if (device_ && device_->context.handle) {
        call([](void* device) noexcept {
            static_cast<Device*>(device)->release();
            return true;
        }, device_.get());
    }
}

bool RemoteRenderer::call(NativeStackCallback callback, void* context) const noexcept {
    return stack_call_ ? stack_call_(callback, context) : callback(context);
}

bool RemoteRenderer::available() noexcept {
    return device_ && frame_ && call([](void* device) noexcept { return static_cast<Device*>(device)->prepare(); }, device_.get());
}

bool RemoteRenderer::translucency_available() noexcept {
    return device_ && frame_ && call([](void* device) noexcept {
        auto& self = *static_cast<Device*>(device);
        return self.prepare() && self.layers;
    }, device_.get());
}

void RemoteRenderer::assign(size_t slot, const SkinnedModel& model, std::array<uint32_t, 2> textures) noexcept {
    models_[slot] = &model;
    texture_names_[slot] = textures;
    revisions_[slot] = next_revision_++;
}

void RemoteRenderer::release(size_t slot) noexcept {
    models_[slot] = nullptr;
    revisions_[slot] = 0;
}

std::span<float> RemoteRenderer::nodes(size_t slot) noexcept {
    return std::span(nodes_).subspan(slot * node_stride, node_stride);
}

void RemoteRenderer::visit(Address object) const noexcept {
    reinterpret_cast<Method>(image_ + native_visit)(object);
}

bool RemoteRenderer::projection(std::array<float, 16>& matrix) const noexcept {
    std::array<float, 16> modelview{}, projection{};
    reinterpret_cast<MatrixGet>(image_ + matrix_get)(modelview_stack, modelview.data());
    reinterpret_cast<MatrixGet>(image_ + matrix_get)(projection_stack, projection.data());
    reinterpret_cast<MatrixMultiply>(image_ + matrix_multiply)(matrix.data(), projection.data(), modelview.data());
    return std::ranges::all_of(matrix, [](float value) { return std::isfinite(value); });
}

void RemoteRenderer::build_indices(std::span<const RemoteDrawItem> items) noexcept {
    auto& frame = *frame_;
    bool same = true;
    size_t position = 0;
    for (const auto& item : items) {
        if (item.native) continue;
        const std::pair key{item.slot, revisions_[item.slot]};
        same = same && position < frame.index_key.size() && frame.index_key[position] == key;
        ++position;
    }
    if (same && position == frame.index_key.size()) return;
    frame.index_key.clear();
    frame.indices.clear();
    for (const auto& item : items) {
        if (item.native) continue;
        frame.index_key.emplace_back(item.slot, revisions_[item.slot]);
        auto& range = frame.ranges[item.slot];
        range.first = static_cast<uint32_t>(frame.indices.size());
        const auto base = static_cast<uint16_t>(item.slot * slot_vertices);
        for (const auto index : models_[item.slot]->indices()) frame.indices.push_back(static_cast<uint16_t>(base + index));
        range.count = static_cast<uint32_t>(frame.indices.size()) - range.first;
    }
    ++frame.index_revision;
}

namespace {

using Frame = RemoteRenderer::Frame;
using Device = RemoteRenderer::Device;

bool upload(Frame& frame, Device& device, const std::array<const SkinnedModel*, RemoteRenderer::slots>& models,
            const std::array<uint64_t, RemoteRenderer::slots>& revisions, std::span<const float> nodes) noexcept {
    if (frame.uploaded) return !frame.failed;
    frame.uploaded = true;
    frame.failed = !device.prepare();
    if (frame.failed) return false;
    auto& api = device.api;
    drain_errors(api);
    const auto array_buffer = api.integer(gl::array_buffer_binding);
    const auto element_buffer = api.integer(gl::element_array_buffer_binding);
    bool bound_vertices = false;
    for (size_t slot = 0; slot < models.size(); ++slot) {
        if (!models[slot] || device.uploaded[slot] == revisions[slot]) continue;
        const auto vertices = models[slot]->vertices();
        std::copy(vertices.begin(), vertices.end(), frame.upload.begin());
        for (auto& vertex : std::span(frame.upload).first(vertices.size())) vertex.reference[2] = static_cast<float>(slot);
        if (!bound_vertices) api.bind_buffer(gl::array_buffer, device.vertices);
        bound_vertices = true;
        api.buffer_sub_data(gl::array_buffer, static_cast<intptr_t>(slot * slot_vertices * sizeof(ModelVertex)),
                            static_cast<intptr_t>(vertices.size() * sizeof(ModelVertex)), frame.upload.data());
        device.uploaded[slot] = revisions[slot];
    }
    if (bound_vertices) api.bind_buffer(gl::array_buffer, array_buffer);
    if (device.uploaded_indices != frame.index_revision) {
        api.bind_buffer(gl::element_array_buffer, device.indices);
        api.buffer_data(gl::element_array_buffer, static_cast<intptr_t>(frame.indices.size() * sizeof(uint16_t)),
                        frame.indices.data(), gl::static_draw);
        api.bind_buffer(gl::element_array_buffer, element_buffer);
        device.uploaded_indices = frame.index_revision;
    }
    if (frame.rows) {
        const auto unit = api.integer(gl::active_texture);
        api.activate_texture(gl::texture_unit_zero + 2);
        const auto texture = api.integer(GL_TEXTURE_BINDING_2D);
        const auto unpack = device.context.desktop ? api.integer(gl::unpack_buffer_binding) : 0;
        if (unpack) api.bind_buffer(gl::unpack_buffer, 0);
        api.bind_texture(GL_TEXTURE_2D, device.nodes);
        api.texture_sub_image(GL_TEXTURE_2D, 0, 0, 0, node_texels, static_cast<GLsizei>(frame.rows), GL_RGBA, GL_FLOAT,
                              nodes.data());
        api.bind_texture(GL_TEXTURE_2D, texture);
        if (unpack) api.bind_buffer(gl::unpack_buffer, unpack);
        api.activate_texture(unit);
    }
    frame.failed = api.get_error() != GL_NO_ERROR;
    if (frame.failed) {
        device.uploaded.fill(0);
        device.uploaded_indices = 0;
    }
    return !frame.failed;
}

void save(Frame& frame, const gl::Api& api, bool layer) noexcept {
    auto& saved = frame.saved;
    saved.program = api.integer(gl::current_program);
    saved.array_buffer = api.integer(gl::array_buffer_binding);
    saved.element_buffer = api.integer(gl::element_array_buffer_binding);
    saved.active_unit = api.integer(gl::active_texture);
    for (size_t unit = 0; unit < texture_units; ++unit) {
        api.activate_texture(gl::texture_unit_zero + static_cast<GLenum>(unit));
        saved.textures[unit] = api.integer(GL_TEXTURE_BINDING_2D);
        if (api.bind_sampler) {
            saved.samplers[unit] = api.integer(gl::sampler_binding);
            api.bind_sampler(static_cast<GLuint>(unit), 0);
        }
    }
    for (size_t index = 0; index < actor_attributes; ++index) {
        saved.attributes[index].capture(api, static_cast<GLuint>(index));
    }
    saved.blend = api.is_enabled(GL_BLEND);
    saved.blend_factors = {api.integer(gl::blend_source_rgb), api.integer(gl::blend_destination_rgb),
                           api.integer(gl::blend_source_alpha), api.integer(gl::blend_destination_alpha)};
    saved.layer = layer;
    if (layer) {
        saved.framebuffer = api.integer(gl::framebuffer_binding);
        saved.read_framebuffer = saved.framebuffer;
        saved.scissor_test = api.is_enabled(GL_SCISSOR_TEST);
        api.get_integer(GL_SCISSOR_BOX, saved.scissor.data());
        api.get_float(GL_COLOR_CLEAR_VALUE, saved.clear_color.data());
        api.get_boolean(GL_COLOR_WRITEMASK, saved.color_mask.data());
        saved.equations = {api.integer(gl::blend_equation_rgb), api.integer(gl::blend_equation_alpha)};
        saved.cull_face = api.is_enabled(GL_CULL_FACE);
        saved.depth_test = api.is_enabled(GL_DEPTH_TEST);
        api.get_boolean(GL_DEPTH_WRITEMASK, &saved.depth_write);
    }
    frame.actor_state = false;
}

void restore(Frame& frame, const Device& device) noexcept {
    const auto& api = device.api;
    const auto& saved = frame.saved;
    for (size_t index = 0; index < actor_attributes; ++index) {
        saved.attributes[index].restore(api, static_cast<GLuint>(index));
    }
    api.bind_buffer(gl::array_buffer, saved.array_buffer);
    api.bind_buffer(gl::element_array_buffer, saved.element_buffer);
    for (size_t unit = texture_units; unit-- > 0;) {
        api.activate_texture(gl::texture_unit_zero + static_cast<GLenum>(unit));
        api.bind_texture(GL_TEXTURE_2D, saved.textures[unit]);
        if (api.bind_sampler) api.bind_sampler(static_cast<GLuint>(unit), saved.samplers[unit]);
    }
    api.activate_texture(saved.active_unit);
    api.use_program(saved.program);
    if (saved.blend) api.enable(GL_BLEND);
    else api.disable(GL_BLEND);
    api.blend_function(saved.blend_factors[0], saved.blend_factors[1], saved.blend_factors[2], saved.blend_factors[3]);
    if (saved.layer) {
        api.blend_equation(saved.equations[0], saved.equations[1]);
        if (saved.cull_face) api.enable(GL_CULL_FACE);
        if (saved.scissor_test) api.enable(GL_SCISSOR_TEST);
        else api.disable(GL_SCISSOR_TEST);
    }
}

void actor_state(Frame& frame, const Device& device) noexcept {
    if (frame.actor_state) return;
    const auto& api = device.api;
    api.use_program(device.program);
    api.uniform_matrix4(device.projection, 1, GL_FALSE, frame.matrix.data());
    api.bind_buffer(gl::array_buffer, device.vertices);
    constexpr auto stride = static_cast<GLsizei>(sizeof(ModelVertex));
    api.attribute(reference_attribute, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ModelVertex, reference)));
    api.attribute(shape_attribute, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ModelVertex, shape)));
    api.attribute(surface_attribute, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<const void*>(offsetof(ModelVertex, surface)));
    api.attribute(color_attribute, 4, GL_UNSIGNED_BYTE, GL_TRUE, stride, reinterpret_cast<const void*>(offsetof(ModelVertex, color)));
    for (GLuint index = 0; index < actor_attributes; ++index) api.enable_attribute(index);
    api.bind_buffer(gl::element_array_buffer, device.indices);
    api.activate_texture(gl::texture_unit_zero + 2);
    api.bind_texture(GL_TEXTURE_2D, device.nodes);
    frame.bound_textures = {};
    frame.bound_blend.reset();
    frame.actor_state = true;
}

}

struct RemoteRenderer::Draw {
    static void draw_members(Frame& frame, const Device& device, std::span<const uint16_t> members) noexcept {
        const auto& owner = *frame.owner;
        const auto& api = device.api;
        actor_state(frame, device);
        size_t index = 0;
        while (index < members.size()) {
            const auto slot = frame.items[members[index]].slot;
            const auto textures = owner.texture_names_[slot];
            const auto blend = owner.models_[slot]->description().blend;
            auto range = frame.ranges[slot];
            size_t next = index + 1;
            while (next < members.size()) {
                const auto other = frame.items[members[next]].slot;
                const auto& following = frame.ranges[other];
                if (following.first != range.first + range.count || owner.texture_names_[other] != textures
                    || owner.models_[other]->description().blend != blend) {
                    break;
                }
                range.count += following.count;
                ++next;
            }
            for (size_t unit = 0; unit < textures.size(); ++unit) {
                if (frame.bound_textures[unit] == textures[unit]) continue;
                api.activate_texture(gl::texture_unit_zero + static_cast<GLenum>(unit));
                api.bind_texture(GL_TEXTURE_2D, textures[unit]);
                frame.bound_textures[unit] = textures[unit];
            }
            if (!frame.bound_blend || *frame.bound_blend != blend) {
                if (blend[0] == GL_ONE && blend[1] == GL_ZERO) {
                    api.disable(GL_BLEND);
                } else {
                    api.enable(GL_BLEND);
                    api.blend_function(blend[0], blend[1], blend[0], blend[1]);
                }
                frame.bound_blend = blend;
            }
            api.draw_elements(GL_TRIANGLES, static_cast<GLsizei>(range.count), GL_UNSIGNED_SHORT,
                              reinterpret_cast<const void*>(static_cast<uintptr_t>(range.first) * sizeof(uint16_t)));
            index = next;
        }
    }

    static void composite(Frame& frame, const Device& device, const RemotePass& pass) noexcept {
        const auto& api = device.api;
        const auto& saved = frame.saved;
        const auto& target = frame.target;
        const auto& mapped = target.mapped;
        const auto members = std::span(frame.plan.members).subspan(pass.first, pass.count);
        api.bind_framebuffer(gl::framebuffer, device.layer_framebuffer);
        api.disable(GL_DEPTH_TEST);
        api.viewport(target.viewport.x - mapped.x, target.viewport.y - mapped.y, target.viewport.width, target.viewport.height);
        api.color_mask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        api.disable(GL_SCISSOR_TEST);
        api.clear_color(0.f, 0.f, 0.f, 0.f);
        api.clear(GL_COLOR_BUFFER_BIT);
        if (saved.scissor_test) {
            api.enable(GL_SCISSOR_TEST);
            api.scissor(saved.scissor[0] - mapped.x, saved.scissor[1] - mapped.y, saved.scissor[2], saved.scissor[3]);
        }
        draw_members(frame, device, members);
        api.bind_framebuffer(gl::framebuffer, saved.framebuffer);
        if (saved.read_framebuffer != saved.framebuffer) api.bind_framebuffer(gl::read_framebuffer, saved.read_framebuffer);
        api.viewport(target.viewport.x, target.viewport.y, target.viewport.width, target.viewport.height);
        api.scissor(saved.scissor[0], saved.scissor[1], saved.scissor[2], saved.scissor[3]);
        api.color_mask(saved.color_mask[0], saved.color_mask[1], saved.color_mask[2], saved.color_mask[3]);
        api.clear_color(saved.clear_color[0], saved.clear_color[1], saved.clear_color[2], saved.clear_color[3]);
        if (saved.depth_test) api.enable(GL_DEPTH_TEST);
        api.depth_mask(GL_FALSE);

        size_t count = 0;
        const auto add = [&](const gl::PixelRect& rect, float opacity) {
            const auto visible = gl::intersect(rect, target.visible);
            if (visible.empty()) return;
            const auto u0 = static_cast<GLfloat>(visible.x - mapped.x) / static_cast<GLfloat>(mapped.width);
            const auto u1 = static_cast<GLfloat>(visible.x + visible.width - mapped.x) / static_cast<GLfloat>(mapped.width);
            const auto v0 = static_cast<GLfloat>(visible.y - mapped.y) / static_cast<GLfloat>(mapped.height);
            const auto v1 = static_cast<GLfloat>(visible.y + visible.height - mapped.y) / static_cast<GLfloat>(mapped.height);
            const std::array<std::array<GLfloat, 2>, 6> corners{{{u0, v0}, {u1, v0}, {u0, v1}, {u0, v1}, {u1, v0}, {u1, v1}}};
            auto* out = frame.quads.data() + count * quad_floats;
            for (const auto& [u, v] : corners) {
                *out++ = u * 2.f - 1.f;
                *out++ = v * 2.f - 1.f;
                *out++ = u;
                *out++ = v;
                *out++ = opacity;
            }
            ++count;
        };
        if (pass.opacity < 1.f) {
            gl::PixelRect rect{};
            for (const auto member : members) rect = gl::unite(rect, frame.plan_items[member].rect);
            add(rect, pass.opacity);
        } else {
            for (const auto member : members) add(frame.plan_items[member].rect, frame.plan_items[member].opacity);
        }
        frame.actor_state = false;
        if (!count) {
            api.depth_mask(saved.depth_write);
            return;
        }
        api.use_program(device.composite);
        const GLfloat plane[2]{saved.depth_test ? frame.matrix[14] / frame.matrix[15] : 0.f, 0.f};
        api.uniform_vector2(device.composite_plane, 1, plane);
        api.bind_buffer(gl::array_buffer, 0);
        constexpr auto stride = static_cast<GLsizei>(5 * sizeof(GLfloat));
        api.attribute(quad_attribute, 4, GL_FLOAT, GL_FALSE, stride, frame.quads.data());
        api.attribute(opacity_attribute, 1, GL_FLOAT, GL_FALSE, stride, frame.quads.data() + 4);
        api.enable_attribute(quad_attribute);
        api.enable_attribute(opacity_attribute);
        api.activate_texture(gl::texture_unit_zero);
        api.bind_texture(GL_TEXTURE_2D, device.layer_texture);
        api.enable(GL_BLEND);
        api.blend_equation(gl::add_blend, gl::add_blend);
        api.blend_function(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        if (saved.cull_face) api.disable(GL_CULL_FACE);
        api.draw_arrays(GL_TRIANGLES, 0, static_cast<GLsizei>(count * 6));
        if (saved.cull_face) api.enable(GL_CULL_FACE);
        api.depth_mask(saved.depth_write);
        if (saved.depth_test && saved.depth_write) {
            api.color_mask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            frame.actor_state = false;
            draw_members(frame, device, members);
            api.color_mask(saved.color_mask[0], saved.color_mask[1], saved.color_mask[2], saved.color_mask[3]);
        }
        frame.actor_state = false;
    }

    static bool prepare(Frame& frame) noexcept {
        auto& owner = *frame.owner;
        return upload(frame, *owner.device_, owner.models_, owner.revisions_, owner.nodes_);
    }

    static bool passes(void* context) noexcept {
        auto& frame = *static_cast<Frame*>(context);
        if (!prepare(frame)) return false;
        auto& device = *frame.owner->device_;
        const auto passes = std::span(frame.plan.passes).subspan(frame.pass, frame.pass_end - frame.pass);
        const bool layer = std::ranges::any_of(passes, [](const RemotePass& pass) { return pass.kind == RemotePassKind::layer; });
        save(frame, device.api, layer);
        if (layer && device.split_framebuffers) frame.saved.read_framebuffer = device.api.integer(gl::read_framebuffer_binding);
        for (const auto& pass : passes) {
            if (pass.kind == RemotePassKind::layer) composite(frame, device, pass);
            else draw_members(frame, device, std::span(frame.plan.members).subspan(pass.first, pass.count));
        }
        restore(frame, device);
        return true;
    }

    static bool run(void* context) noexcept {
        auto& frame = *static_cast<Frame*>(context);
        if (!prepare(frame)) return false;
        auto& device = *frame.owner->device_;
        save(frame, device.api, false);
        draw_members(frame, device, frame.members);
        restore(frame, device);
        return true;
    }

    static bool upload_only(void* context) noexcept {
        return prepare(*static_cast<Frame*>(context));
    }

    static bool target(void* context) noexcept {
        auto& frame = *static_cast<Frame*>(context);
        if (!prepare(frame)) return false;
        auto& device = *frame.owner->device_;
        auto& api = device.api;
        frame.targeted = gl::current_target(api, device.context, frame.target);
        const bool compatible = supports_layer_depth(frame.matrix, api.is_enabled(GL_DEPTH_TEST) != GL_FALSE,
                                                      static_cast<GLenum>(api.integer(GL_DEPTH_FUNC)));
        std::array<GLboolean, 4> color_mask{};
        api.get_boolean(GL_COLOR_WRITEMASK, color_mask.data());
        frame.layered = frame.targeted && device.layers && compatible
            && supports_layer_alpha(api.integer(GL_ALPHA_BITS), color_mask[3])
            && api.is_enabled(GL_STENCIL_TEST) == GL_FALSE && api.integer(gl::sample_buffers) == 0
            && api.is_enabled(gl::sample_alpha_to_coverage) == GL_FALSE && api.is_enabled(gl::sample_coverage) == GL_FALSE
            && api.integer(gl::blend_equation_rgb) == gl::add_blend && api.integer(gl::blend_equation_alpha) == gl::add_blend
            && (!device.context.desktop || (api.is_enabled(GL_ALPHA_TEST) == GL_FALSE && api.is_enabled(GL_COLOR_LOGIC_OP) == GL_FALSE))
            && device.prepare_layer(frame.target.mapped);
        return true;
    }
};

RemoteRenderResult RemoteRenderer::render(std::span<const RemoteDrawItem> items, bool shared, float shared_opacity) noexcept {
    if (!frame_ || !device_) {
        if (std::ranges::any_of(items, [](const RemoteDrawItem& item) { return !item.native; })) return RemoteRenderResult::retry_native;
        const bool grouped = shared && shared_opacity < 1.f && composite_.capture();
        if (shared && shared_opacity < 1.f && !grouped) return RemoteRenderResult::failed;
        for (const auto& item : items) {
            if (!shared && !(item.opacity > 0.f)) continue;
            const bool captured = !shared && item.opacity < 1.f && composite_.capture();
            if (!shared && item.opacity < 1.f && !captured) return RemoteRenderResult::failed;
            visit(item.object);
            if (captured) composite_.blend(item.opacity);
        }
        if (grouped) composite_.blend(shared_opacity);
        return RemoteRenderResult::complete;
    }
    auto& frame = *frame_;
    frame.items = items;
    frame.uploaded = frame.failed = frame.targeted = frame.layered = frame.started = false;
    frame.rows = 0;
    bool gpu = false;
    bool translucent = shared && shared_opacity < 1.f;
    for (const auto& item : items) {
        if (!item.native) {
            gpu = true;
            frame.rows = std::max(frame.rows, static_cast<size_t>(item.slot) + 1);
        }
        if (!shared && item.opacity > 0.f && item.opacity < 1.f) translucent = true;
    }
    if (gpu) {
        if (!projection(frame.matrix)) return RemoteRenderResult::retry_native;
        build_indices(items);
        if (!call(translucent ? Draw::target : Draw::upload_only, &frame)) return RemoteRenderResult::retry_native;
    }
    frame.plan_items.clear();
    for (const auto& item : items) {
        const bool copy = item.native || models_[item.slot]->description().blend != std::array<uint32_t, 2>{GL_ONE, GL_ONE_MINUS_SRC_ALPHA};
        RemotePlanItem entry{copy, shared ? shared_opacity : item.opacity, {}};
        if (!item.native && frame.layered) {
            const auto bounds = models_[item.slot]->bounds(nodes(item.slot));
            entry.rect = gl::intersect(project_bounds(bounds, frame.matrix, frame.target.mapped), frame.target.visible);
        }
        frame.plan_items.push_back(entry);
    }
    plan_remote_passes(frame.plan_items, shared, frame.layered, frame.plan);
    if (execute(frame, gpu)) return RemoteRenderResult::complete;
    return frame.started ? RemoteRenderResult::failed : RemoteRenderResult::retry_native;
}

bool RemoteRenderer::execute(Frame& frame, bool gpu) noexcept {
    const auto& passes = frame.plan.passes;
    const auto gl_only = [&](const RemotePass& pass) {
        if (pass.kind == RemotePassKind::layer) return true;
        if (pass.kind != RemotePassKind::direct) return false;
        const auto members = std::span(frame.plan.members).subspan(pass.first, pass.count);
        return std::ranges::none_of(members, [&](uint16_t member) { return frame.items[member].native; });
    };
    if (gpu && !frame.uploaded && !passes.empty() && !gl_only(passes.front()) && !call(Draw::upload_only, &frame)) return false;
    size_t index = 0;
    while (index < passes.size()) {
        size_t end = index;
        while (end < passes.size() && gl_only(passes[end])) ++end;
        if (end > index) {
            frame.pass = index;
            frame.pass_end = end;
            if (!call(Draw::passes, &frame)) return false;
            frame.started = true;
            index = end;
            continue;
        }
        const auto& pass = passes[index++];
        const bool captured = pass.kind == RemotePassKind::copy && composite_.capture();
        if (pass.kind == RemotePassKind::copy && !captured) return false;
        const auto members = std::span(frame.plan.members).subspan(pass.first, pass.count);
        size_t member = 0;
        while (member < members.size()) {
            const auto& item = frame.items[members[member]];
            if (item.native) {
                visit(item.object);
                frame.started = true;
                ++member;
                continue;
            }
            size_t next = member + 1;
            while (next < members.size() && !frame.items[members[next]].native) ++next;
            frame.members = members.subspan(member, next - member);
            if (!call(Draw::run, &frame)) return false;
            frame.started = true;
            member = next;
        }
        if (captured) composite_.blend(pass.opacity);
    }
    return true;
}

}