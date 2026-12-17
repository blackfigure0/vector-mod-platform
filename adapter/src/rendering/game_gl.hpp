#ifndef VECTOR_ADAPTER_GAME_GL_HPP
#define VECTOR_ADAPTER_GAME_GL_HPP

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <gl/GL.h>

#include <cstdint>
#include <initializer_list>
#include <utility>

namespace vector_platform::game::gl {

constexpr GLenum texture_unit_zero = 0x84C0;
constexpr GLenum active_texture = 0x84E0;
constexpr GLenum clamp_to_edge = 0x812F;
constexpr GLenum vertex_shader = 0x8B31;
constexpr GLenum fragment_shader = 0x8B30;
constexpr GLenum compile_status = 0x8B81;
constexpr GLenum link_status = 0x8B82;
constexpr GLenum current_program = 0x8B8D;
constexpr GLenum array_buffer = 0x8892;
constexpr GLenum element_array_buffer = 0x8893;
constexpr GLenum array_buffer_binding = 0x8894;
constexpr GLenum element_array_buffer_binding = 0x8895;
constexpr GLenum static_draw = 0x88E4;
constexpr GLenum dynamic_draw = 0x88E8;
constexpr GLenum framebuffer = 0x8D40;
constexpr GLenum framebuffer_binding = 0x8CA6;
constexpr GLenum read_framebuffer_binding = 0x8CAA;
constexpr GLenum read_framebuffer = 0x8CA8;
constexpr GLenum draw_framebuffer = 0x8CA9;
constexpr GLenum color_attachment = 0x8CE0;
constexpr GLenum framebuffer_complete = 0x8CD5;
constexpr GLenum unpack_buffer = 0x88EC;
constexpr GLenum unpack_buffer_binding = 0x88EF;
constexpr GLenum sampler_binding = 0x8919;
constexpr GLenum rgb565 = 0x8D62;
constexpr GLenum unsigned_short_565 = 0x8363;
constexpr GLenum unsigned_short_5551 = 0x8034;
constexpr GLenum unsigned_short_4444 = 0x8033;
constexpr GLenum attribute_buffer = 0x889F;
constexpr GLenum attribute_enabled = 0x8622;
constexpr GLenum attribute_size = 0x8623;
constexpr GLenum attribute_stride = 0x8624;
constexpr GLenum attribute_type = 0x8625;
constexpr GLenum attribute_normalized = 0x886A;
constexpr GLenum attribute_pointer = 0x8645;
constexpr GLenum blend_color = 0x8005;
constexpr GLenum constant_alpha = 0x8003;
constexpr GLenum inverse_constant_alpha = 0x8004;
constexpr GLenum blend_equation_rgb = 0x8009;
constexpr GLenum blend_equation_alpha = 0x883D;
constexpr GLenum blend_source_rgb = 0x80C9;
constexpr GLenum blend_destination_rgb = 0x80C8;
constexpr GLenum blend_source_alpha = 0x80CB;
constexpr GLenum blend_destination_alpha = 0x80CA;
constexpr GLenum add_blend = 0x8006;
constexpr GLenum sample_alpha_to_coverage = 0x809E;
constexpr GLenum sample_coverage = 0x80A0;
constexpr GLenum sample_buffers = 0x80A8;
constexpr GLenum vertex_texture_units = 0x8B4C;
constexpr GLenum combined_texture_units = 0x8B4D;
constexpr GLenum unsigned_short_indices = 0x1403;

struct Api {
    decltype(&glGetIntegerv) get_integer{};
    decltype(&glGetError) get_error{};
    decltype(&glGetFloatv) get_float{};
    decltype(&glGetBooleanv) get_boolean{};
    decltype(&glGetString) get_string{};
    decltype(&glIsEnabled) is_enabled{};
    decltype(&glEnable) enable{};
    decltype(&glDisable) disable{};
    decltype(&glBindTexture) bind_texture{};
    decltype(&glGenTextures) gen_textures{};
    decltype(&glDeleteTextures) delete_textures{};
    decltype(&glTexImage2D) texture_image{};
    decltype(&glTexSubImage2D) texture_sub_image{};
    decltype(&glTexParameteri) texture_parameter{};
    decltype(&glCopyTexSubImage2D) copy_image{};
    decltype(&glDrawArrays) draw_arrays{};
    decltype(&glDrawElements) draw_elements{};
    decltype(&glColorMask) color_mask{};
    decltype(&glDepthMask) depth_mask{};
    decltype(&glViewport) viewport{};
    decltype(&glScissor) scissor{};
    decltype(&glClearColor) clear_color{};
    decltype(&glClear) clear{};
    void (WINAPI* activate_texture)(GLenum){};
    GLuint (WINAPI* create_shader)(GLenum){};
    void (WINAPI* shader_source)(GLuint, GLsizei, const char* const*, const GLint*){};
    void (WINAPI* compile_shader)(GLuint){};
    void (WINAPI* get_shader)(GLuint, GLenum, GLint*){};
    void (WINAPI* delete_shader)(GLuint){};
    GLuint (WINAPI* create_program)(){};
    void (WINAPI* attach_shader)(GLuint, GLuint){};
    void (WINAPI* bind_attribute)(GLuint, GLuint, const char*){};
    void (WINAPI* link_program)(GLuint){};
    void (WINAPI* get_program)(GLuint, GLenum, GLint*){};
    void (WINAPI* use_program)(GLuint){};
    void (WINAPI* delete_program)(GLuint){};
    GLint (WINAPI* uniform_location)(GLuint, const char*){};
    void (WINAPI* uniform_integer)(GLint, GLint){};
    void (WINAPI* uniform_vector2)(GLint, GLsizei, const GLfloat*){};
    void (WINAPI* uniform_matrix4)(GLint, GLsizei, GLboolean, const GLfloat*){};
    void (WINAPI* bind_buffer)(GLenum, GLuint){};
    void (WINAPI* gen_buffers)(GLsizei, GLuint*){};
    void (WINAPI* delete_buffers)(GLsizei, const GLuint*){};
    void (WINAPI* buffer_data)(GLenum, intptr_t, const void*, GLenum){};
    void (WINAPI* buffer_sub_data)(GLenum, intptr_t, intptr_t, const void*){};
    void (WINAPI* get_attribute)(GLuint, GLenum, GLint*){};
    void (WINAPI* get_attribute_pointer)(GLuint, GLenum, void**){};
    void (WINAPI* attribute)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*){};
    void (WINAPI* enable_attribute)(GLuint){};
    void (WINAPI* disable_attribute)(GLuint){};
    void (WINAPI* constant_blend)(GLfloat, GLfloat, GLfloat, GLfloat){};
    void (WINAPI* blend_function)(GLenum, GLenum, GLenum, GLenum){};
    void (WINAPI* blend_equation)(GLenum, GLenum){};
    void (WINAPI* bind_sampler)(GLuint, GLuint){};
    void (WINAPI* gen_framebuffers)(GLsizei, GLuint*){};
    void (WINAPI* delete_framebuffers)(GLsizei, const GLuint*){};
    void (WINAPI* bind_framebuffer)(GLenum, GLuint){};
    void (WINAPI* attach_texture)(GLenum, GLenum, GLenum, GLuint, GLint){};
    GLenum (WINAPI* framebuffer_status)(GLenum){};
    void (WINAPI* blit)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum){};

    bool load(HMODULE library, bool desktop) noexcept;
    bool load_framebuffer_objects(HMODULE library) noexcept;
    bool load_framebuffer_resolve(HMODULE library, bool desktop) noexcept;
    bool has_extension(const char* name) const noexcept;
    GLint integer(GLenum name) const noexcept;
    GLuint program(const char* vertex, const char* fragment,
                   std::initializer_list<std::pair<GLuint, const char*>> attributes) const noexcept;

private:
    GLuint shader(GLenum kind, const char* source) const noexcept;
};

struct PixelRect {
    GLint x{}, y{}, width{}, height{};
    bool empty() const noexcept { return width <= 0 || height <= 0; }
    bool operator==(const PixelRect&) const = default;
};

struct VertexAttribute {
    GLint buffer{}, size{}, type{}, stride{}, normalized{}, enabled{};
    void* pointer{};

    void capture(const Api&, GLuint index) noexcept;
    void restore(const Api&, GLuint index) const noexcept;
    bool operator==(const VertexAttribute&) const = default;
};

PixelRect intersect(const PixelRect&, const PixelRect&) noexcept;
PixelRect unite(const PixelRect&, const PixelRect&) noexcept;
bool overlaps(const PixelRect&, const PixelRect&) noexcept;

struct DrawTarget {
    GLint framebuffer{};
    PixelRect viewport;
    PixelRect mapped;
    PixelRect visible;
};

bool resolve_target(const PixelRect& viewport, GLint framebuffer, const PixelRect* drawable, bool desktop,
                    DrawTarget& target) noexcept;

struct Context {
    HMODULE library{};
    void* handle{};
    bool desktop{};
    bool operator==(const Context&) const = default;
};

Context current_context() noexcept;
bool drawable_size(const Context&, GLint& width, GLint& height) noexcept;
bool current_target(const Api&, const Context&, DrawTarget&) noexcept;

}

#endif