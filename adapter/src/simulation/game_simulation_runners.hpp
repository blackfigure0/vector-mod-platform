#pragma once

#include "core/game.hpp"
#include <vmod/abi/v1.h>
#include <span>
#include <vector>

namespace vector_platform::game {

class SimulatedRunners final {
public:
    explicit SimulatedRunners(Address image) : image_(image) {}
    vmod_status entity(const Root&, uint64_t generation, uint32_t index, vmod_simulation_runner&);
    vmod_status validate(const Root&, uint64_t generation, std::span<const vmod_simulation_runner_pose>, Address actor);
    void apply(std::span<const vmod_simulation_runner_pose>, Address actor);
    vmod_status validate_effects(std::span<const vmod_simulation_effect>, Address source) const;
    void effects(std::span<const vmod_simulation_effect>, Address source);
    bool clear(const Root&) noexcept;

private:
    struct Runner {
        Address object{}, table{}, visual{};
        vmod_simulation_runner description{};
        std::array<float, 4> color{};
        uint8_t visible{};
        bool coin{}, trick{}, trick_active{}, pickup_playing{};
        uint64_t effect_sequence{};
        uint32_t effect_age{};
        bool effect_done{};
    };
    bool prepare(const Root&, uint64_t generation);
    bool current(const Root&) const noexcept;
    bool owned(std::size_t index) const noexcept;
    void move(const Runner&, const double* position) const;
    void color(const Runner&, const float* channels) const;
    void visibility(const Runner&, bool visible) const;
    void confirm_trick(const Runner&, Address actor) const;
    bool restore_values() noexcept;
    Address image_, root_{}, scene_{}, manager_{}, level_{}, registry_{};
    uint64_t generation_{};
    uint64_t sound_sequence_{};
    std::vector<Runner> runners_;
    bool active_{};
};

}