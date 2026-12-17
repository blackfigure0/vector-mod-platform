#ifndef VECTOR_ADAPTER_GAME_AIM_HPP
#define VECTOR_ADAPTER_GAME_AIM_HPP

#include "core/game.hpp"

#include <span>
#include <vmod/abi/scene.h>

namespace vector_platform::game {

class AimVisual final {
public:
    explicit AimVisual(Address image) noexcept : image_(image) {}
    ~AimVisual() { clear(); }
    AimVisual(const AimVisual&) = delete;
    AimVisual& operator=(const AimVisual&) = delete;

    bool set(Address model, float weight) noexcept;
    bool pose(Address model, Address actor, Address controller, Address animation,
              std::span<const Address> nodes, size_t pivot_index, const vmod_local_pose&, const vmod_scene_frame&) noexcept;
    void clear_pose() noexcept;
    void clear() noexcept;

private:
    using Position = std::array<double, 3>;
    struct PoseNode { Address address; Position position; };
    bool bind(Address model) noexcept;
    static void __fastcall visit(Address model, void*) noexcept;
    void draw(Address model) noexcept;
    void draw_pose(Address model) noexcept;

    Address image_;
    Address model_{};
    std::array<Address, 0x1C4 / sizeof(Address)> table_{};
    float weight_{};
    bool visiting_{};
    Address actor_{}, controller_{}, animation_{};
    size_t pose_size_{}, pivot_index_{};
    Position captured_pivot_{};
    std::array<PoseNode, VMOD_SCENE_POINTS> pose_{};
    static thread_local AimVisual* bound_;
};

}

#endif