#ifndef VECTOR_CAMERA_VIEW_PERCENT_HPP
#define VECTOR_CAMERA_VIEW_PERCENT_HPP

#include <optional>
#include <string_view>

namespace vector_platform {

constexpr int minimum_camera_view_percent = -75;
constexpr int maximum_camera_view_percent = 100;

constexpr std::optional<int> parse_camera_view_percent(std::wstring_view text) noexcept {
    const bool negative = text.starts_with(L'-');
    if (negative || text.starts_with(L'+')) text.remove_prefix(1);
    if (text.empty()) return std::nullopt;
    const int limit = negative ? -minimum_camera_view_percent : maximum_camera_view_percent;
    int magnitude = 0;
    for (const auto digit : text) {
        if (digit < L'0' || digit > L'9') return std::nullopt;
        magnitude = magnitude * 10 + static_cast<int>(digit - L'0');
        if (magnitude > limit) return std::nullopt;
    }
    return negative ? -magnitude : magnitude;
}

constexpr float camera_render_scale(int percent) noexcept {
    return 100.0f / static_cast<float>(100 + percent);
}

}

#endif