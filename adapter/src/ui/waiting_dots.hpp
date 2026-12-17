#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace vector_platform::game::waiting {

inline constexpr std::string_view suffix = "…";
inline constexpr unsigned count = 3;

constexpr float lift(uint64_t elapsed_ms, unsigned index) noexcept {
    constexpr unsigned cycle_ms = 1050, stagger_ms = 145, jump_ms = 420;
    const auto time = static_cast<float>(elapsed_ms % cycle_ms) - static_cast<float>(index * stagger_ms);
    const auto progress = std::clamp(time / jump_ms, 0.f, 1.f);
    return 4.f * progress * (1.f - progress);
}

constexpr float spacing(float size) noexcept { return size * (10.f / 29.f); }
constexpr float height(float size) noexcept { return size * (8.f / 29.f); }

}