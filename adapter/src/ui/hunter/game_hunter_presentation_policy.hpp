#pragma once

#include <vmod/abi/v1.h>

#include <algorithm>
#include <array>
#include <cmath>

namespace vector_platform::game {

inline uint32_t hunter_effect_frame(uint32_t kind, float age) noexcept {
    const auto period = static_cast<double>(kind == VMOD_HUNTER_CHARGE ? .05f : .01f);
    const auto frames = kind == VMOD_HUNTER_CHARGE ? 16u : 48u;
    return static_cast<uint32_t>(std::floor(static_cast<double>(age) / period)) % frames;
}

inline float hunter_sound_gain(const vmod_scene_frame& frame, const float origin[2]) noexcept {
    if (!(frame.design[0] >= 100 && frame.design[1] >= 100)) return 0;
    const auto& matrix = frame.transform;
    const auto y = frame.design[1] - origin[1];
    const auto x_screen = matrix[0] * origin[0] + matrix[2] * y + matrix[4];
    const auto y_screen = matrix[1] * origin[0] + matrix[3] * y + matrix[5];
    const auto x = (2 * x_screen - frame.design[0]) / frame.design[0];
    const auto vertical = (2 * y_screen - frame.design[1]) / frame.design[1];
    const auto distance = std::sqrt(x*x + vertical*vertical);
    return std::isfinite(distance) ? std::clamp((1.f - distance) * 4.f, 0.f, 1.f) : 0.f;
}

class HunterSoundBudget final {
public:
    bool reserve(double now, double duration) noexcept {
        if (!std::isfinite(now) || !std::isfinite(duration) || duration <= 0) return false;
        const auto free = std::ranges::find_if(until_, [now](double end) { return end <= now; });
        if (free == until_.end()) return false;
        *free = now + duration;
        return true;
    }

private:
    std::array<double, VMOD_HUNTER_EFFECT_LIMIT> until_{};
};

}