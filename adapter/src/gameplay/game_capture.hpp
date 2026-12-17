#ifndef VECTOR_ADAPTER_GAME_CAPTURE_HPP
#define VECTOR_ADAPTER_GAME_CAPTURE_HPP

#include "core/game.hpp"
#include <algorithm>
#include <span>
#include <string_view>
#include <vmod/abi/v1.h>

namespace vector_platform::game {

class SceneCapture final {
public:
    explicit SceneCapture(Address image) : image_(image) {}
    void capture(const Snapshot&, const Root&, double seconds, uint32_t terminal, uint32_t elapsed,
                 bool allows_pause = true) noexcept;
    vmod_status read_frame(vmod_scene_frame&) const noexcept;
    vmod_status read_awards(vmod_scene_awards&) noexcept;
    const vmod_scene_frame& frame() const noexcept { return frame_; }
    void simulated(uint32_t tick, uint32_t state, const std::array<char, 128>& animation) noexcept {
        frame_.elapsed_ticks = tick; frame_.state = state;
        std::ranges::copy(animation, frame_.animation);
    }
    bool recapture_simulated(const Root& root, uint32_t tick, uint32_t state, const std::array<char, 128>& animation) noexcept {
        if (!capture_pose(root)) return false;
        simulated(tick, state, animation);
        return true;
    }
    std::span<const Address> pose_nodes(Address model) const noexcept {
        return model == layout_.object ? std::span(nodes_).first(frame_.point_count) : std::span<const Address>{};
    }
    std::span<const Address> local_pose_nodes() const noexcept { return std::span(nodes_).first(frame_.point_count); }
    Address local_actor() const noexcept { return captured_actor_; }
    size_t pose_pivot_index() const noexcept;
    vmod_status read_mesh(uint32_t revision, vmod_scene_mesh&) const noexcept;
    std::string_view failure_reason() const noexcept { return failure_reason_; }

private:
    struct Range {
        Address first;
        Address last;
        Address capacity;
        bool operator==(const Range&) const = default;
    };
    struct Layout {
        Address object;
        Address layer;
        Range nodes;
        Range triangles;
        Range capsules;
        bool operator==(const Layout&) const = default;
    };

    bool read_layout(Layout) noexcept;
    bool capture_pose(const Root&) noexcept;
    bool fail(std::string_view reason) noexcept { failure_reason_ = reason; return false; }
    void report_capture(bool captured) noexcept;

    Address image_;
    std::string_view failure_reason_ = "none";
    std::string_view last_failure_reason_ = "none";
    uint64_t next_capture_report_{};
    uint32_t capture_failures_{};
    bool capture_report_error_{};
    PoseMemory pose_memory_;
    Layout layout_{};
    uint32_t revision_{};
    vmod_scene_frame frame_{};
    vmod_scene_mesh mesh_{};
    Address captured_actor_{};
    Address award_actor_{};
    std::array<float, 2> body_position_{};
    std::array<uint32_t, 2> award_counts_{};
    vmod_scene_awards awards_{};
    std::array<Address, VMOD_SCENE_POINTS> nodes_{};
    std::array<Address, VMOD_SCENE_PRIMITIVES> primitives_{};
};

}

#endif