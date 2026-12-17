#include "game_draw.hpp"
#include <vmod/windows_text.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr auto paint_class = L"VectorPlatform.ScenePresentation";
constexpr auto transparent_color = RGB(1, 2, 3);
constexpr vmod_draw_label_style default_style{{1, 1, 1, 1}, {.5f, 0.f}, 0, 1, 32, {}};

LRESULT CALLBACK overlay_message(HWND window, UINT message, WPARAM word, LPARAM value) noexcept {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(window, message, word, value);
}

class Screen {
public:
    Screen() : dc_(GetDC(nullptr)) {}
    ~Screen() { if (dc_) ReleaseDC(nullptr, dc_); }
    HDC get() const noexcept { return dc_; }
    Screen(const Screen&) = delete;
    Screen& operator=(const Screen&) = delete;
private:
    HDC dc_{};
};

COLORREF rgb(const float* rgba) noexcept {
    return RGB(static_cast<BYTE>(255.f * rgba[0]), static_cast<BYTE>(255.f * rgba[1]),
               static_cast<BYTE>(255.f * rgba[2]));
}

LONG pixel(float value) noexcept {
    return std::isfinite(value) ? static_cast<LONG>(std::clamp(value, -1000000.f, 1000000.f)) : 0;
}

}

vmod_status SceneDraw::submit(const vmod_scene_draw* frame, const vmod_scene_frame& scene,
                              const vmod_draw_label_style* styles) {
    if (!frame) {
        clear();
        return VMOD_OK;
    }
    if (frame->generation != scene.generation || !(scene.design[0] >= 100 && scene.design[1] >= 100)) {
        return VMOD_NOT_FOUND;
    }
    const auto copy = [](auto& output, const auto* input, uint32_t count) {
        output.clear();
        if (count) output.assign(input, input + count);
    };
    copy(points_, frame->points, frame->point_count);
    copy(polygons_, frame->polygons, frame->polygon_count);
    copy(labels_, frame->labels, frame->label_count);
    copy(styles_, styles, styles ? frame->label_count : 0);
    projection_ = scene;
    generation_ = frame->generation;
    return VMOD_OK;
}

bool SceneDraw::make_window() noexcept {
    if (window_) return true;
    HINSTANCE instance{};
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            reinterpret_cast<LPCWSTR>(&overlay_message), &instance)) return false;
    const WNDCLASSEXW description{sizeof(WNDCLASSEXW), 0, overlay_message, 0, 0, instance, nullptr, nullptr,
                                nullptr, nullptr, paint_class, nullptr};
    if (!RegisterClassExW(&description) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    window_ = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
                              paint_class, L"", WS_POPUP, 0, 0, 0, 0, game_, nullptr, instance, nullptr);
    return window_ != nullptr;
}

void SceneDraw::synchronize(const Root& view, uint64_t generation) {
    if (generation != generation_ || view.pending || !view.scene || (polygons_.empty() && labels_.empty())) {
        clear();
        return;
    }
    RECT client{};
    POINT origin{};
    if (!IsWindowVisible(game_) || GetForegroundWindow() != game_ || IsIconic(game_)
        || !GetClientRect(game_, &client) || !ClientToScreen(game_, &origin)) {
        if (window_ && IsWindowVisible(window_)) ShowWindow(window_, SW_HIDE);
        sequence_ = 0;
        available_ = true;
        return;
    }
    if (sequence_ == projection_.sequence && window_ && IsWindowVisible(window_)) return;
    available_ = make_window();
    if (!available_) return;
    const Screen screen;
    available_ = screen.get() && resize(screen.get(), client.right, client.bottom);
    if (available_) {
        present(client, origin, screen.get());
        sequence_ = projection_.sequence;
        if (available_ && !IsWindowVisible(window_)) ShowWindow(window_, SW_SHOWNOACTIVATE);
    }
}

bool SceneDraw::resize(HDC screen, LONG width, LONG height) noexcept {
    if (width <= 0 || height <= 0 || width > 8192 || height > 8192 || uint64_t(width) * height > 24 * 1024 * 1024) {
        return false;
    }
    if (bitmap_ && width_ == width && height_ == height) return true;
    free_bitmap();
    if (!surface_) surface_ = CreateCompatibleDC(screen);
    if (!surface_) return false;
    bitmap_ = CreateCompatibleBitmap(screen, width, height);
    if (!bitmap_) return false;
    previous_ = SelectObject(surface_, bitmap_);
    if (!previous_ || previous_ == HGDI_ERROR) {
        DeleteObject(std::exchange(bitmap_, nullptr));
        previous_ = nullptr;
        return false;
    }
    width_ = width;
    height_ = height;
    return true;
}

void SceneDraw::present(RECT client, POINT origin, HDC screen) {
    const auto brush = CreateSolidBrush(transparent_color);
    if (!brush) {
        available_ = false;
        return;
    }
    FillRect(surface_, &client, brush);
    DeleteObject(brush);
    const auto scale = std::min(static_cast<float>(width_) / projection_.design[0],
                                static_cast<float>(height_) / projection_.design[1]);
    const auto x = (static_cast<float>(width_) - projection_.design[0] * scale) * .5f;
    const auto y = (static_cast<float>(height_) - projection_.design[1] * scale) * .5f;
    paint_geometry(scale, x, y);
    paint_labels(scale, x, y);
    SIZE size{width_, height_};
    POINT source{};
    available_ = UpdateLayeredWindow(window_, screen, &origin, &size, surface_, &source, transparent_color,
                                     nullptr, ULW_COLORKEY) != FALSE;
}

void SceneDraw::paint_geometry(float scale, float x, float y) {
    const auto pen = SelectObject(surface_, GetStockObject(NULL_PEN));
    const auto& m = projection_.transform;
    HBRUSH brush{};
    HGDIOBJ previous_brush{};
    COLORREF current{};
    for (const auto& polygon : polygons_) {
        std::array<POINT, 64> shape{};
        for (uint32_t i = 0; i < polygon.count; ++i) {
            const auto point = points_[polygon.first + i];
            const auto height = projection_.design[1] - point.y;
            const auto px = m[0] * point.x + m[2] * height + m[4];
            const auto py = projection_.design[1] - (m[1] * point.x + m[3] * height + m[5]);
            shape[i] = {pixel(x + px * scale), pixel(y + py * scale)};
        }
        const auto tint = rgb(polygon.rgba);
        if (!brush || current != tint) {
            const auto next = CreateSolidBrush(tint);
            if (!next) continue;
            const auto previous = SelectObject(surface_, next);
            if (brush) DeleteObject(brush);
            else previous_brush = previous;
            brush = next;
            current = tint;
        }
        Polygon(surface_, shape.data(), static_cast<int>(polygon.count));
    }
    if (brush) {
        SelectObject(surface_, previous_brush);
        DeleteObject(brush);
    }
    SelectObject(surface_, pen);
}

void SceneDraw::paint_labels(float scale, float x, float y) {
    SetBkMode(surface_, TRANSPARENT);
    SetTextAlign(surface_, TA_LEFT | TA_BOTTOM);
    for (size_t index = 0; index < labels_.size(); ++index) {
        const auto& label = labels_[index];
        const auto& style = styles_.empty() ? default_style : styles_[index];
        if (style.rgba[3] <= 0) continue;
        const auto decoded = vmod::windows::utf16(style.extended_text[0] ? style.extended_text : label.text);
        if (!decoded || decoded->empty()) continue;
        const auto& text = *decoded;
        const auto make_font = [](long size) {
            return CreateFontW(-std::clamp(size, 1L, 240L), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY,
                DEFAULT_PITCH, L"Segoe UI");
        };
        auto font = make_font(pixel(label.font_size * scale));
        if (!font) continue;
        const auto previous = SelectObject(surface_, font);
        const auto length = static_cast<int>(text.size());
        SIZE bounds{};
        GetTextExtentPoint32W(surface_, text.data(), length, &bounds);
        if (style.max_width > 0 && static_cast<float>(bounds.cx) > style.max_width * scale) {
            const auto next = make_font(pixel(label.font_size * scale * style.max_width * scale /
                static_cast<float>(bounds.cx)));
            if (next) {
                SelectObject(surface_, next);
                DeleteObject(std::exchange(font, next));
                GetTextExtentPoint32W(surface_, text.data(), length, &bounds);
            }
        }
        const auto px = pixel(x + label.position.x * scale - static_cast<float>(bounds.cx) * style.anchor.x);
        const auto py = pixel(y + (projection_.design[1] - label.position.y) * scale
            + static_cast<float>(bounds.cy) * style.anchor.y);
        if (style.outline > 0) {
            const auto offset = std::max(1L, pixel(scale * style.outline));
            SetTextColor(surface_, RGB(0, 0, 0));
            for (const auto corner : {POINT{-offset, -offset}, POINT{-offset, offset}, POINT{offset, -offset}, POINT{offset, offset}}) {
                TextOutW(surface_, px + corner.x, py + corner.y, text.data(), length);
            }
        }
        const auto channel = [&](size_t i) { return static_cast<BYTE>(255.f * style.rgba[i] * style.rgba[3]); };
        SetTextColor(surface_, RGB(channel(0), channel(1), channel(2)));
        TextOutW(surface_, px, py, text.data(), length);
        SelectObject(surface_, previous);
        DeleteObject(font);
    }
}

void SceneDraw::free_bitmap() noexcept {
    if (bitmap_) {
        SelectObject(surface_, previous_);
        DeleteObject(std::exchange(bitmap_, nullptr));
    }
    previous_ = nullptr;
}

void SceneDraw::clear() noexcept {
    if (window_) DestroyWindow(std::exchange(window_, nullptr));
    free_bitmap();
    if (surface_) DeleteDC(std::exchange(surface_, nullptr));
    generation_ = sequence_ = 0;
    points_.clear();
    polygons_.clear();
    labels_.clear();
    styles_.clear();
    available_ = true;
}

}