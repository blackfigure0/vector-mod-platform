#include "game_phantom_composite.hpp"
#include "game_gl.hpp"

#include <array>
#include <limits>
#include <new>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr GLuint position_attribute = 0;

constexpr const char* vertex_source =
    "attribute vec2 position; "
    "void main() { gl_Position = vec4(position, 0.0, 1.0); }";
constexpr const char* fragment_source =
    "#ifdef GL_ES\n#ifdef GL_FRAGMENT_PRECISION_HIGH\nprecision highp float;\n#else\nprecision mediump float;\n#endif\n#endif\n"
    "uniform sampler2D backdrop; uniform vec2 origin; uniform vec2 extent; "
    "void main() { gl_FragColor = vec4(texture2D(backdrop, (gl_FragCoord.xy - origin) / extent).rgb, 1.0); }";
constexpr GLfloat quad[]{-1.f, -1.f, 1.f, -1.f, -1.f, 1.f, 1.f, 1.f};

}

struct PhantomComposite::Renderer {
    struct ColorFormat {
        GLenum channels, type;
        GLint internal_format;
        bool operator==(const ColorFormat&) const = default;
    };

    struct TextureBinding {
        explicit TextureBinding(const gl::Api& api, GLuint texture, bool sampling = false) noexcept
            : api(api), previous_unit(api.integer(gl::active_texture)), restore_sampler(sampling && api.bind_sampler) {
            api.activate_texture(gl::texture_unit_zero);
            previous_texture = api.integer(GL_TEXTURE_BINDING_2D);
            if (restore_sampler) {
                previous_sampler = api.integer(gl::sampler_binding);
                api.bind_sampler(0, 0);
            }
            api.bind_texture(GL_TEXTURE_2D, texture);
        }
        ~TextureBinding() {
            api.bind_texture(GL_TEXTURE_2D, previous_texture);
            if (restore_sampler) api.bind_sampler(0, previous_sampler);
            api.activate_texture(previous_unit);
        }
        const gl::Api& api;
        GLint previous_unit;
        bool restore_sampler;
        GLint previous_texture{};
        GLint previous_sampler{};
    };

    struct BlendPass {
        BlendPass(const gl::Api& api, bool desktop) noexcept
            : api(api), program(api.integer(gl::current_program)), buffer(api.integer(gl::array_buffer_binding)),
              vertex_buffer(attribute(gl::attribute_buffer)), vertex_size(attribute(gl::attribute_size)),
              vertex_type(attribute(gl::attribute_type)), vertex_stride(attribute(gl::attribute_stride)),
              vertex_normalized(attribute(gl::attribute_normalized)), vertex_enabled(attribute(gl::attribute_enabled)),
              source_rgb(api.integer(gl::blend_source_rgb)), destination_rgb(api.integer(gl::blend_destination_rgb)),
              source_alpha(api.integer(gl::blend_source_alpha)), destination_alpha(api.integer(gl::blend_destination_alpha)),
              equation_rgb(api.integer(gl::blend_equation_rgb)), equation_alpha(api.integer(gl::blend_equation_alpha)) {
            api.get_attribute_pointer(position_attribute, gl::attribute_pointer, &vertex_pointer);
            api.get_float(gl::blend_color, color.data());
            api.get_boolean(GL_COLOR_WRITEMASK, color_channels.data());
            for (size_t i = 0; i < states.size(); ++i) {
                enabled[i] = api.is_enabled(states[i]) != GL_FALSE;
                api.disable(states[i]);
            }
            if (desktop) {
                alpha_test = api.is_enabled(GL_ALPHA_TEST) != GL_FALSE;
                color_logic = api.is_enabled(GL_COLOR_LOGIC_OP) != GL_FALSE;
                api.disable(GL_ALPHA_TEST);
                api.disable(GL_COLOR_LOGIC_OP);
            }
            api.enable(GL_BLEND);
            api.color_mask(GL_TRUE, GL_TRUE, GL_TRUE, GL_FALSE);
        }

        ~BlendPass() {
            if (!vertex_enabled) api.disable_attribute(position_attribute);
            api.bind_buffer(gl::array_buffer, vertex_buffer);
            api.attribute(position_attribute, vertex_size ? vertex_size : 4, vertex_type, static_cast<GLboolean>(vertex_normalized),
                          vertex_stride, vertex_pointer);
            api.bind_buffer(gl::array_buffer, buffer);
            api.use_program(program);
            api.constant_blend(color[0], color[1], color[2], color[3]);
            api.blend_function(source_rgb, destination_rgb, source_alpha, destination_alpha);
            api.blend_equation(equation_rgb, equation_alpha);
            api.color_mask(color_channels[0], color_channels[1], color_channels[2], color_channels[3]);
            for (size_t i = 0; i < states.size(); ++i) {
                if (enabled[i]) api.enable(states[i]);
                else api.disable(states[i]);
            }
            if (alpha_test) api.enable(GL_ALPHA_TEST);
            if (color_logic) api.enable(GL_COLOR_LOGIC_OP);
        }

        GLint attribute(GLenum name) const noexcept {
            GLint value{};
            api.get_attribute(position_attribute, name, &value);
            return value;
        }

        const gl::Api& api;
        GLint program, buffer, vertex_buffer, vertex_size, vertex_type, vertex_stride, vertex_normalized, vertex_enabled;
        GLint source_rgb, destination_rgb, source_alpha, destination_alpha, equation_rgb, equation_alpha;
        void* vertex_pointer{};
        std::array<GLfloat, 4> color{};
        std::array<GLboolean, 4> color_channels{};
        static constexpr std::array<GLenum, 7> states{
            GL_BLEND, GL_DEPTH_TEST, GL_STENCIL_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, gl::sample_alpha_to_coverage,
            gl::sample_coverage
        };
        std::array<bool, states.size()> enabled{};
        bool alpha_test{}, color_logic{};
    };

    void release() noexcept {
        if (!context.handle || gl::current_context() != context) return;
        if (texture) api.delete_textures(1, &texture);
        if (program) api.delete_program(program);
        if (vertex_buffer) api.delete_buffers(1, &vertex_buffer);
        if (resolve_framebuffer) api.delete_framebuffers(1, &resolve_framebuffer);
    }

    bool prepare() noexcept {
        const auto current = gl::current_context();
        if (!current.handle || !current.library) return false;
        if (context == current) return program && texture && vertex_buffer;
        context = current;
        texture = program = vertex_buffer = resolve_framebuffer = 0;
        width = height = 0;
        resolve_ready = false;
        if (!api.load(context.library, context.desktop)) return false;
        if (api.load_framebuffer_resolve(context.library, context.desktop)) api.gen_framebuffers(1, &resolve_framebuffer);
        program = api.program(vertex_source, fragment_source, {{position_attribute, "position"}});
        if (program) {
            const auto previous_program = api.integer(gl::current_program);
            api.use_program(program);
            api.uniform_integer(api.uniform_location(program, "backdrop"), 0);
            origin = api.uniform_location(program, "origin");
            extent = api.uniform_location(program, "extent");
            api.use_program(previous_program);
            api.gen_textures(1, &texture);
            api.gen_buffers(1, &vertex_buffer);
            if (vertex_buffer) {
                const auto previous = api.integer(gl::array_buffer_binding);
                api.bind_buffer(gl::array_buffer, vertex_buffer);
                api.buffer_data(gl::array_buffer, sizeof(quad), quad, gl::static_draw);
                api.bind_buffer(gl::array_buffer, previous);
            }
        }
        maximum_size = api.integer(GL_MAX_TEXTURE_SIZE);
        return program && texture && vertex_buffer;
    }

    ColorFormat backdrop_format() const noexcept {
        switch (api.integer(GL_ALPHA_BITS)) {
        case 0:
            if (api.integer(GL_GREEN_BITS) == 6) {
                return {GL_RGB, gl::unsigned_short_565, context.desktop ? static_cast<GLint>(gl::rgb565) : GL_RGB};
            }
            return {GL_RGB, GL_UNSIGNED_BYTE, context.desktop ? GL_RGB8 : GL_RGB};
        case 1:
            return {GL_RGBA, gl::unsigned_short_5551, context.desktop ? GL_RGB5_A1 : GL_RGBA};
        case 4:
            return {GL_RGBA, gl::unsigned_short_4444, context.desktop ? GL_RGBA4 : GL_RGBA};
        default:
            return {GL_RGBA, GL_UNSIGNED_BYTE, context.desktop ? GL_RGBA8 : GL_RGBA};
        }
    }

    bool prepare_backdrop(GLint w, GLint h, ColorFormat format) noexcept {
        if (width == w && height == h && format == texture_format) return true;
        {
            const TextureBinding binding(api, texture);
            const auto unpack = context.desktop ? api.integer(gl::unpack_buffer_binding) : 0;
            if (unpack) api.bind_buffer(gl::unpack_buffer, 0);
            api.texture_image(GL_TEXTURE_2D, 0, format.internal_format, w, h, 0, format.channels, format.type, nullptr);
            if (unpack) api.bind_buffer(gl::unpack_buffer, unpack);
            api.texture_parameter(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            api.texture_parameter(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            api.texture_parameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, gl::clamp_to_edge);
            api.texture_parameter(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, gl::clamp_to_edge);
            if (api.get_error() != GL_NO_ERROR) {
                width = height = 0;
                resolve_ready = false;
                return false;
            }
        }
        width = w;
        height = h;
        texture_format = format;
        if (resolve_framebuffer) {
            api.bind_framebuffer(gl::draw_framebuffer, resolve_framebuffer);
            api.attach_texture(gl::draw_framebuffer, gl::color_attachment, GL_TEXTURE_2D, texture, 0);
            resolve_ready = api.framebuffer_status(gl::draw_framebuffer) == gl::framebuffer_complete;
            api.bind_framebuffer(gl::draw_framebuffer, target.framebuffer);
            if (api.get_error() != GL_NO_ERROR) resolve_ready = false;
        }
        return true;
    }

    bool capture() noexcept {
        captured = false;
        if (!prepare() || !gl::current_target(api, context, target)) return false;
        const auto& mapped = target.mapped;
        if (mapped.width > maximum_size || mapped.height > maximum_size) return false;
        if (mapped.x > std::numeric_limits<GLint>::max() - mapped.width
            || mapped.y > std::numeric_limits<GLint>::max() - mapped.height) {
            return false;
        }
        if (resolve_framebuffer && api.framebuffer_status(gl::draw_framebuffer) != gl::framebuffer_complete) return false;
        if (!prepare_backdrop(mapped.width, mapped.height, backdrop_format())) return false;
        const auto previous_read = resolve_framebuffer ? api.integer(gl::read_framebuffer_binding) : target.framebuffer;
        if (previous_read != target.framebuffer) api.bind_framebuffer(gl::read_framebuffer, target.framebuffer);
        captured = resolve_ready && resolve_backdrop();
        if (!captured) {
            const TextureBinding binding(api, texture);
            const auto& visible = target.visible;
            api.copy_image(GL_TEXTURE_2D, 0, visible.x - mapped.x, visible.y - mapped.y, visible.x, visible.y,
                           visible.width, visible.height);
            captured = api.get_error() == GL_NO_ERROR;
        }
        if (previous_read != target.framebuffer) api.bind_framebuffer(gl::read_framebuffer, previous_read);
        return captured;
    }

    bool resolve_backdrop() const noexcept {
        api.bind_framebuffer(gl::draw_framebuffer, resolve_framebuffer);
        const auto& visible = target.visible;
        const auto x = visible.x - target.mapped.x;
        const auto y = visible.y - target.mapped.y;
        const bool scissored = api.is_enabled(GL_SCISSOR_TEST) != GL_FALSE;
        if (scissored) api.disable(GL_SCISSOR_TEST);
        api.blit(visible.x, visible.y, visible.x + visible.width, visible.y + visible.height, x, y,
                 x + visible.width, y + visible.height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        if (scissored) api.enable(GL_SCISSOR_TEST);
        api.bind_framebuffer(gl::draw_framebuffer, target.framebuffer);
        return api.get_error() == GL_NO_ERROR;
    }

    void blend(float opacity) noexcept {
        if (!std::exchange(captured, false)) return;
        GLint current[4]{};
        api.get_integer(GL_VIEWPORT, current);
        const auto& viewport = target.viewport;
        if (current[0] != viewport.x || current[1] != viewport.y || current[2] != viewport.width
            || current[3] != viewport.height || api.integer(gl::framebuffer_binding) != target.framebuffer) {
            return;
        }
        const TextureBinding texture_binding(api, texture, true);
        const BlendPass blend_pass(api, context.desktop);
        api.use_program(program);
        const GLfloat offset[2]{static_cast<GLfloat>(target.mapped.x), static_cast<GLfloat>(target.mapped.y)};
        const GLfloat size[2]{static_cast<GLfloat>(width), static_cast<GLfloat>(height)};
        api.uniform_vector2(origin, 1, offset);
        api.uniform_vector2(extent, 1, size);
        api.bind_buffer(gl::array_buffer, vertex_buffer);
        api.attribute(position_attribute, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
        api.enable_attribute(position_attribute);
        api.constant_blend(0.f, 0.f, 0.f, 1.f - opacity);
        api.blend_equation(gl::add_blend, gl::add_blend);
        api.blend_function(gl::constant_alpha, gl::inverse_constant_alpha, GL_ZERO, GL_ONE);
        api.draw_arrays(GL_TRIANGLE_STRIP, 0, 4);
    }

    gl::Context context;
    gl::Api api;
    gl::DrawTarget target;
    GLuint program{}, texture{}, vertex_buffer{}, resolve_framebuffer{};
    GLint width{}, height{}, maximum_size{};
    GLint origin{-1}, extent{-1};
    ColorFormat texture_format{};
    bool resolve_ready{};
    bool captured{};
};

PhantomComposite::PhantomComposite(StackCall stack_call) noexcept
    : stack_call_(stack_call), renderer_(new (std::nothrow) Renderer) {}

PhantomComposite::~PhantomComposite() {
    if (renderer_ && renderer_->context.handle) {
        call([](void* context) noexcept {
            static_cast<Renderer*>(context)->release();
            return true;
        }, renderer_.get());
    }
}

bool PhantomComposite::call(NativeStackCallback callback, void* context) const noexcept {
    return stack_call_ ? stack_call_(callback, context) : callback(context);
}

bool PhantomComposite::available() noexcept {
    return renderer_ && call([](void* context) noexcept {
        return static_cast<Renderer*>(context)->prepare();
    }, renderer_.get());
}

bool PhantomComposite::capture() noexcept {
    return renderer_ && call([](void* context) noexcept {
        return static_cast<Renderer*>(context)->capture();
    }, renderer_.get());
}

void PhantomComposite::blend(float opacity) noexcept {
    if (!renderer_) return;
    struct Blend {
        Renderer& renderer;
        float opacity;
    };
    Blend blend{*renderer_, opacity};
    call([](void* context) noexcept {
        const auto& blend = *static_cast<Blend*>(context);
        blend.renderer.blend(blend.opacity);
        return true;
    }, &blend);
}

}