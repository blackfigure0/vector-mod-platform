#include "game_gl.hpp"

#include <algorithm>
#include <string_view>

namespace vector_platform::game::gl {
namespace {

constexpr int egl_draw_surface = 0x3059;
constexpr int egl_width = 0x3057;
constexpr int egl_height = 0x3056;

template<class Function>
bool resolve(Function& function, HMODULE library, const char* name) noexcept {
    function = reinterpret_cast<Function>(GetProcAddress(library, name));
    if (function || !library || library != GetModuleHandleW(L"opengl32.dll")) return function != nullptr;
    const auto get_proc = reinterpret_cast<PROC (WINAPI*)(LPCSTR)>(GetProcAddress(library, "wglGetProcAddress"));
    if (!get_proc) return false;
    const auto address = reinterpret_cast<uintptr_t>(get_proc(name));
    if (address < 4 || address == static_cast<uintptr_t>(-1)) return false;
    function = reinterpret_cast<Function>(address);
    return true;
}

struct Egl {
    HMODULE module{};
    HMODULE renderer{};
    void* (WINAPI* current_context)(){};
    void* (WINAPI* current_display)(){};
    void* (WINAPI* current_surface)(int){};
    unsigned (WINAPI* query_surface)(void*, void*, int, int*){};
};

struct Wgl {
    HMODULE module{};
    void* (WINAPI* current_context)(){};
    HDC (WINAPI* current_device)(){};
};

const Egl& egl() noexcept {
    static Egl bound{};
    if (bound.module) return bound;
    Egl candidate{};
    candidate.module = GetModuleHandleW(L"libEGLMarmalade.dll");
    candidate.renderer = GetModuleHandleW(L"libGLESv2Marmalade.dll");
    if (!candidate.module || !candidate.renderer || !resolve(candidate.current_context, candidate.module, "eglGetCurrentContext")) {
        return bound;
    }
    resolve(candidate.current_display, candidate.module, "eglGetCurrentDisplay");
    resolve(candidate.current_surface, candidate.module, "eglGetCurrentSurface");
    resolve(candidate.query_surface, candidate.module, "eglQuerySurface");
    bound = candidate;
    return bound;
}

const Wgl& wgl() noexcept {
    static Wgl bound{};
    if (bound.module) return bound;
    Wgl candidate{};
    candidate.module = GetModuleHandleW(L"opengl32.dll");
    if (!candidate.module || !resolve(candidate.current_context, candidate.module, "wglGetCurrentContext")) return bound;
    resolve(candidate.current_device, candidate.module, "wglGetCurrentDC");
    bound = candidate;
    return bound;
}


}

PixelRect intersect(const PixelRect& left, const PixelRect& right) noexcept {
    const auto x = std::max(left.x, right.x);
    const auto y = std::max(left.y, right.y);
    const auto right_edge = std::min(left.x + left.width, right.x + right.width);
    const auto top_edge = std::min(left.y + left.height, right.y + right.height);
    if (right_edge <= x || top_edge <= y) return {};
    return {x, y, right_edge - x, top_edge - y};
}

PixelRect unite(const PixelRect& left, const PixelRect& right) noexcept {
    if (left.empty()) return right;
    if (right.empty()) return left;
    const auto x = std::min(left.x, right.x);
    const auto y = std::min(left.y, right.y);
    return {x, y, std::max(left.x + left.width, right.x + right.width) - x,
            std::max(left.y + left.height, right.y + right.height) - y};
}

bool overlaps(const PixelRect& left, const PixelRect& right) noexcept {
    return !intersect(left, right).empty();
}

void VertexAttribute::capture(const Api& api, GLuint index) noexcept {
    api.get_attribute(index, attribute_buffer, &buffer);
    api.get_attribute(index, attribute_size, &size);
    api.get_attribute(index, attribute_type, &type);
    api.get_attribute(index, attribute_stride, &stride);
    api.get_attribute(index, attribute_normalized, &normalized);
    api.get_attribute(index, attribute_enabled, &enabled);
    api.get_attribute_pointer(index, attribute_pointer, &pointer);
}

void VertexAttribute::restore(const Api& api, GLuint index) const noexcept {
    const auto previous = api.integer(array_buffer_binding);
    api.bind_buffer(array_buffer, static_cast<GLuint>(buffer));
    api.attribute(index, size, static_cast<GLenum>(type), static_cast<GLboolean>(normalized), stride, pointer);
    if (enabled) api.enable_attribute(index);
    else api.disable_attribute(index);
    api.bind_buffer(array_buffer, static_cast<GLuint>(previous));
}

bool resolve_target(const PixelRect& viewport, GLint framebuffer, const PixelRect* drawable, bool desktop,
                    DrawTarget& target) noexcept {
    if (viewport.empty() || viewport.x < 0 || viewport.y < 0) return false;
    target = {framebuffer, viewport, viewport, viewport};
    if (framebuffer || !drawable) return true;
    if (intersect(viewport, *drawable) == viewport) return true;
    if (desktop) {
        target.visible = intersect(viewport, *drawable);
        return !target.visible.empty();
    }
    if (viewport.x || viewport.y) return false;
    target.mapped = target.visible = intersect(viewport, *drawable);
    return !target.mapped.empty();
}

bool Api::load(HMODULE library, bool desktop) noexcept {
    if (!(resolve(get_integer, library, "glGetIntegerv")
        && resolve(get_error, library, "glGetError")
        && resolve(get_float, library, "glGetFloatv")
        && resolve(get_boolean, library, "glGetBooleanv")
        && resolve(get_string, library, "glGetString")
        && resolve(is_enabled, library, "glIsEnabled")
        && resolve(enable, library, "glEnable") && resolve(disable, library, "glDisable")
        && resolve(bind_texture, library, "glBindTexture") && resolve(gen_textures, library, "glGenTextures")
        && resolve(delete_textures, library, "glDeleteTextures")
        && resolve(texture_image, library, "glTexImage2D")
        && resolve(texture_sub_image, library, "glTexSubImage2D")
        && resolve(texture_parameter, library, "glTexParameteri")
        && resolve(copy_image, library, "glCopyTexSubImage2D")
        && resolve(draw_arrays, library, "glDrawArrays")
        && resolve(draw_elements, library, "glDrawElements")
        && resolve(color_mask, library, "glColorMask")
        && resolve(depth_mask, library, "glDepthMask")
        && resolve(viewport, library, "glViewport")
        && resolve(scissor, library, "glScissor")
        && resolve(clear_color, library, "glClearColor")
        && resolve(clear, library, "glClear")
        && resolve(activate_texture, library, "glActiveTexture")
        && resolve(create_shader, library, "glCreateShader")
        && resolve(shader_source, library, "glShaderSource")
        && resolve(compile_shader, library, "glCompileShader")
        && resolve(get_shader, library, "glGetShaderiv")
        && resolve(delete_shader, library, "glDeleteShader")
        && resolve(create_program, library, "glCreateProgram")
        && resolve(attach_shader, library, "glAttachShader")
        && resolve(bind_attribute, library, "glBindAttribLocation")
        && resolve(link_program, library, "glLinkProgram")
        && resolve(get_program, library, "glGetProgramiv")
        && resolve(use_program, library, "glUseProgram")
        && resolve(delete_program, library, "glDeleteProgram")
        && resolve(uniform_location, library, "glGetUniformLocation")
        && resolve(uniform_integer, library, "glUniform1i")
        && resolve(uniform_vector2, library, "glUniform2fv")
        && resolve(uniform_matrix4, library, "glUniformMatrix4fv")
        && resolve(bind_buffer, library, "glBindBuffer")
        && resolve(gen_buffers, library, "glGenBuffers")
        && resolve(delete_buffers, library, "glDeleteBuffers")
        && resolve(buffer_data, library, "glBufferData")
        && resolve(buffer_sub_data, library, "glBufferSubData")
        && resolve(get_attribute, library, "glGetVertexAttribiv")
        && resolve(get_attribute_pointer, library, "glGetVertexAttribPointerv")
        && resolve(attribute, library, "glVertexAttribPointer")
        && resolve(enable_attribute, library, "glEnableVertexAttribArray")
        && resolve(disable_attribute, library, "glDisableVertexAttribArray")
        && resolve(constant_blend, library, "glBlendColor")
        && resolve(blend_function, library, "glBlendFuncSeparate")
        && resolve(blend_equation, library, "glBlendEquationSeparate"))) {
        return false;
    }
    bind_sampler = nullptr;
    if (desktop) resolve(bind_sampler, library, "glBindSampler");
    return true;
}

bool Api::load_framebuffer_objects(HMODULE library) noexcept {
    return resolve(gen_framebuffers, library, "glGenFramebuffers")
        && resolve(delete_framebuffers, library, "glDeleteFramebuffers")
        && resolve(bind_framebuffer, library, "glBindFramebuffer")
        && resolve(attach_texture, library, "glFramebufferTexture2D")
        && resolve(framebuffer_status, library, "glCheckFramebufferStatus");
}

bool Api::load_framebuffer_resolve(HMODULE library, bool desktop) noexcept {
    if (!desktop && !has_extension("GL_ANGLE_framebuffer_blit")) return false;
    return load_framebuffer_objects(library)
        && resolve(blit, library, desktop ? "glBlitFramebuffer" : "glBlitFramebufferANGLE");
}

bool Api::has_extension(const char* name) const noexcept {
    const auto extensions = reinterpret_cast<const char*>(get_string(GL_EXTENSIONS));
    if (!extensions) return false;
    const std::string_view list(extensions);
    const std::string_view wanted(name);
    for (size_t start = 0; start < list.size();) {
        const auto end = std::min(list.find(' ', start), list.size());
        if (list.substr(start, end - start) == wanted) return true;
        start = end + 1;
    }
    return false;
}

GLint Api::integer(GLenum name) const noexcept {
    GLint value{};
    get_integer(name, &value);
    return value;
}

GLuint Api::shader(GLenum kind, const char* source) const noexcept {
    const auto result = create_shader(kind);
    if (!result) return 0;
    shader_source(result, 1, &source, nullptr);
    compile_shader(result);
    GLint compiled{};
    get_shader(result, compile_status, &compiled);
    if (compiled) return result;
    delete_shader(result);
    return 0;
}

GLuint Api::program(const char* vertex_source, const char* fragment_source,
                    std::initializer_list<std::pair<GLuint, const char*>> attributes) const noexcept {
    const auto vertex = shader(vertex_shader, vertex_source);
    const auto fragment = shader(fragment_shader, fragment_source);
    GLuint result = 0;
    if (vertex && fragment) {
        if (const auto candidate = create_program()) {
            attach_shader(candidate, vertex);
            attach_shader(candidate, fragment);
            for (const auto& [location, name] : attributes) bind_attribute(candidate, location, name);
            link_program(candidate);
            GLint linked{};
            get_program(candidate, link_status, &linked);
            if (linked) result = candidate;
            else delete_program(candidate);
        }
    }
    if (vertex) delete_shader(vertex);
    if (fragment) delete_shader(fragment);
    return result;
}

Context current_context() noexcept {
    const auto& embedded = egl();
    if (embedded.current_context) {
        if (const auto handle = embedded.current_context()) return {embedded.renderer, handle, false};
    }
    const auto& desktop = wgl();
    if (!desktop.current_context) return {};
    const auto handle = desktop.current_context();
    return handle ? Context{desktop.module, handle, true} : Context{};
}

bool drawable_size(const Context& context, GLint& width, GLint& height) noexcept {
    if (!context.desktop) {
        const auto& embedded = egl();
        if (!embedded.current_display || !embedded.current_surface || !embedded.query_surface) return false;
        const auto display = embedded.current_display();
        const auto surface = embedded.current_surface(egl_draw_surface);
        int values[2]{};
        if (!display || !surface || !embedded.query_surface(display, surface, egl_width, &values[0])
            || !embedded.query_surface(display, surface, egl_height, &values[1])) {
            return false;
        }
        width = values[0];
        height = values[1];
        return width > 0 && height > 0;
    }
    const auto& desktop = wgl();
    const auto device = desktop.current_device ? desktop.current_device() : nullptr;
    const auto window = device ? WindowFromDC(device) : nullptr;
    RECT client{};
    if (!window || !GetClientRect(window, &client)) return false;
    width = client.right - client.left;
    height = client.bottom - client.top;
    return width > 0 && height > 0;
}

bool current_target(const Api& api, const Context& context, DrawTarget& target) noexcept {
    GLint viewport[4]{};
    api.get_integer(GL_VIEWPORT, viewport);
    const auto framebuffer = api.integer(framebuffer_binding);
    PixelRect drawable{};
    const bool known = !framebuffer && drawable_size(context, drawable.width, drawable.height);
    return resolve_target({viewport[0], viewport[1], viewport[2], viewport[3]}, framebuffer, known ? &drawable : nullptr,
                          context.desktop, target);
}

}