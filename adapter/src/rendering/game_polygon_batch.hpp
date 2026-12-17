#ifndef VECTOR_ADAPTER_GAME_POLYGON_BATCH_HPP
#define VECTOR_ADAPTER_GAME_POLYGON_BATCH_HPP

#include "core/game.hpp"
#include <vmod/abi/scene.h>

#include <array>
#include <span>
#include <vector>

namespace vector_platform::game {

class PolygonBatch final {
public:
    bool prepare(std::span<const vmod_draw_point>, std::span<const vmod_draw_polygon>);
    bool paint(Address image, size_t first, size_t count) noexcept;
    void clear() noexcept;

private:
    struct Vertex {
        vmod_draw_point position;
        std::array<float, 4> color;
    };

    std::vector<Vertex> vertices_;
    std::vector<uint32_t> offsets_;
    Address shader_{};
};

}

#endif