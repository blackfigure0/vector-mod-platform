#ifndef VECTOR_ADAPTER_GAME_HUNTER_EFFECTS_HPP
#define VECTOR_ADAPTER_GAME_HUNTER_EFFECTS_HPP

#include "core/game.hpp"
#include "game_hunter_presentation_policy.hpp"

#include <vmod/abi/v1.h>

#include <span>

namespace vector_platform::game {

class HunterEffects final {
public:
    explicit HunterEffects(Address image) noexcept : image_(image) {}
    ~HunterEffects() { clear(); }
    HunterEffects(const HunterEffects&) = delete;
    HunterEffects& operator=(const HunterEffects&) = delete;

    vmod_status projectiles(const Root&, uint64_t generation, float height,
                            std::span<const vmod_hunter_projectile>) noexcept;
    void synchronize(const Root&, uint64_t generation) noexcept;
    void clear() noexcept;
    vmod_status electricity(const Root&, const vmod_scene_frame&, uint64_t scope,
                            std::span<const vmod_hunter_effect>) noexcept;
    void clear_electricity() noexcept;
    void release_electricity() noexcept;

private:
    static constexpr uint32_t frame_count = VMOD_HUNTER_PROJECTILE_FRAMES;
    struct Slot {
        std::array<Address, frame_count> sprites{};
        Address visible{};
    };

    Address sprite(Slot&, uint32_t frame, int order) noexcept;
    void hide(Slot&) noexcept;
    struct ElectricSlot {
        std::array<Address, VMOD_HUNTER_EFFECT_BONES> nodes{};
        uint32_t actor{}, epoch{}, event{}, kind{};
        bool used{};
    };
    struct SoundEvent {
        uint64_t scope{};
        uint32_t actor{}, epoch{}, event{}, kind{};
        bool operator==(const SoundEvent&) const = default;
    };
    bool prepare_electricity() noexcept;
    bool bind(const Root&, uint64_t generation, float height) noexcept;
    void release_electric_slot(ElectricSlot&) noexcept;
    void sound(const vmod_scene_frame&, const vmod_hunter_effect&) noexcept;

    Address image_{};
    Address scene_{};
    Address parent_{};
    uint64_t generation_{};
    std::array<Slot, VMOD_HUNTER_PROJECTILE_LIMIT> slots_{};
    bool loaded_{};
    std::array<ElectricSlot, VMOD_HUNTER_EFFECT_LIMIT> electric_slots_{};
    std::array<Address, 16> hand_frames_{};
    std::array<Address, 48> catch_frames_{};
    std::array<SoundEvent, 32> sounds_{};
    std::size_t next_sound_{};
    uint64_t electric_scope_{};
    Address audio_{};
    bool electric_ready_{};
    HunterSoundBudget sound_budget_;
};

}

#endif