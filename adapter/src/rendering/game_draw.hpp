#ifndef VECTOR_ADAPTER_GAME_DRAW_HPP
#define VECTOR_ADAPTER_GAME_DRAW_HPP

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "core/game.hpp"
#include <vmod/abi/v1.h>

#include <vector>

namespace vector_platform::game {

class SceneDraw final {
public:
    explicit SceneDraw(HWND game) : game_(game) {}
    ~SceneDraw() { clear(); }
    SceneDraw(const SceneDraw&) = delete;
    SceneDraw& operator=(const SceneDraw&) = delete;
    vmod_status submit(const vmod_scene_draw*, const vmod_scene_frame&, const vmod_draw_label_style*);
    void synchronize(const Root&, uint64_t generation);
    void clear() noexcept;
    bool ready() const noexcept { return available_; }

private:
    bool make_window() noexcept;
    bool resize(HDC screen, LONG width, LONG height) noexcept;
    void present(RECT client, POINT origin, HDC screen);
    void paint_geometry(float scale, float x, float y);
    void paint_labels(float scale, float x, float y);
    void free_bitmap() noexcept;

    HWND game_, window_{};
    HDC surface_{};
    HBITMAP bitmap_{};
    HGDIOBJ previous_{};
    LONG width_{}, height_{};
    uint64_t generation_{}, sequence_{};
    vmod_scene_frame projection_{};
    std::vector<vmod_draw_point> points_;
    std::vector<vmod_draw_polygon> polygons_;
    std::vector<vmod_draw_label> labels_;
    std::vector<vmod_draw_label_style> styles_;
    bool available_{true};
};

}

#endif