#pragma once

#include "core/game.hpp"
#include <vmod/abi/v1.h>

#include <vector>
#include <span>

namespace vector_platform::game {

class SimulatedScene final {
public:
    explicit SimulatedScene(Address image) : image_(image) {}
    vmod_status entity(const Root&, uint64_t generation, uint32_t index, vmod_simulation_entity&);
    vmod_status model(const Root&, uint64_t generation, uint32_t index, vmod_simulation_model&,
                      std::span<vmod_simulation_point>);
    vmod_status model_runner(const Root&, uint64_t generation, uint32_t entity, uint32_t& runner);
    vmod_status apply(const Root&, uint64_t generation, const vmod_simulation_scene&);
    vmod_status pose(const Root&, const vmod_scene_frame&, std::span<const Address>, const vmod_local_pose&);
    bool clear(const Root&) noexcept;
    bool project_actor(const Root&, vmod_scene_actor&) const noexcept;
    bool active() const noexcept { return active_; }
    uint64_t generation() const noexcept { return generation_; }
    uint64_t sequence() const noexcept { return sequence_; }
    uint32_t ticks() const noexcept { return ticks_; }
    uint32_t state() const noexcept { return state_; }
    const std::array<char, 128>& animation() const noexcept { return animation_; }

private:
    using Position = std::array<double, 3>;
    struct Node { Address address; std::array<Position, 2> original; char name[65]{}; };
    struct RenderPart { Address address; uint8_t visible; };
    struct Model {
        Address owner{}, object{};
        vmod_simulation_model description{};
        std::vector<Node> nodes;
        std::array<RenderPart, 3> parts{};
        uint8_t visible{};
    };
    struct Layer {
        Address wrapper{}, node{};
        std::array<uint8_t, 20> easing{};
        float scale{};
    };
    bool prepare(const Root&, uint64_t generation);
    bool current(const Root&) const noexcept;
    bool model_current(const Model&) const noexcept;
    bool nodes_current(const Model&) const;
    void refresh_camera() const noexcept;
    Address image_, root_{}, scene_{}, manager_{}, camera_{};
    uint64_t generation_{}, sequence_{};
    std::vector<Model> models_;
    std::vector<Layer> layers_;
    std::vector<Address> scene_layers_;
    Position camera_position_{};
    std::array<char, 128> animation_{};
    uint32_t ticks_{}, state_{VMOD_SCENE_PLAYING};
    uint32_t original_ticks_{};
    float zoom_{};
    bool active_{}, ready_{};
    vmod_simulation_actor actor_state_{};
    bool actor_state_present_{};
};

}