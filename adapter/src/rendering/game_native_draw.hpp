#ifndef VECTOR_ADAPTER_GAME_NATIVE_DRAW_HPP
#define VECTOR_ADAPTER_GAME_NATIVE_DRAW_HPP

#include "core/game.hpp"
#include "game_phantom_composite.hpp"
#include "game_polygon_batch.hpp"

#include <vmod/abi/v1.h>

#include <span>
#include <string>
#include <vector>

namespace vector_platform::game {

class NativeSceneDraw final {
public:
    NativeSceneDraw(Address image, PhantomComposite& composite) : image_(image), composite_(composite) {}
    ~NativeSceneDraw() { clear(); }
    NativeSceneDraw(const NativeSceneDraw&) = delete;
    NativeSceneDraw& operator=(const NativeSceneDraw&) = delete;

    bool submit(const Root&, const vmod_scene_frame&, const vmod_scene_draw&, const vmod_draw_label_style*,
                std::span<const vmod_polygon_opacity>);
    void synchronize(const Root&, uint64_t generation) noexcept;
    void clear() noexcept;

private:
    struct Label {
        Address node{};
        Address period{};
        float first_x{}, spacing{}, jump{};
        uint64_t started_ms{};
        std::string text;
        vmod_draw_point position{};
        std::array<uint8_t, 3> color{};
        uint8_t opacity{};
        float outline{};
        uint32_t raster_size{};
    };

    bool attach(Address scene);
    bool update_label(Label&, const vmod_draw_label&, const vmod_draw_label_style&);
    void paint() noexcept;
    static void __fastcall draw(Address layer, void*) noexcept;

    Address image_{};
    PhantomComposite& composite_;
    Address scene_{};
    Address layer_{};
    Address original_table_{};
    uint64_t generation_{};
    std::array<Address, 0x1C4 / sizeof(Address)> table_{};
    std::vector<vmod_draw_point> points_;
    std::vector<vmod_draw_polygon> polygons_;
    PolygonBatch polygon_batch_;
    std::array<Label, VMOD_DRAW_LABELS> labels_{};
    uint32_t label_count_{};
    std::array<vmod_polygon_opacity, VMOD_REMOTE_ACTOR_LIMIT> opacity_groups_{};
    size_t opacity_group_count_{};
    static thread_local NativeSceneDraw* bound_;
};

}

#endif