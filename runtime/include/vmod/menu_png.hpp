#ifndef VMOD_MENU_PNG_HPP
#define VMOD_MENU_PNG_HPP

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>

namespace vmod {

inline constexpr size_t menu_png_size_limit = 4 * 1024 * 1024;
using MenuPngHeader = std::array<uint8_t, 24>;

inline bool menu_png_matches(std::span<const uint8_t> bytes, float width, float height) noexcept {
    constexpr std::array<uint8_t, 16> signature_and_ihdr{137, 80, 78, 71, 13, 10, 26, 10,
                                                         0, 0, 0, 13, 'I', 'H', 'D', 'R'};
    if (bytes.size() < MenuPngHeader{}.size()
        || !std::equal(signature_and_ihdr.begin(), signature_and_ihdr.end(), bytes.begin())) return false;
    const auto dimension = [&](size_t offset) {
        return (uint32_t{bytes[offset]} << 24) | (uint32_t{bytes[offset + 1]} << 16)
            | (uint32_t{bytes[offset + 2]} << 8) | bytes[offset + 3];
    };
    const auto actual_width = dimension(16);
    const auto actual_height = dimension(20);
    return actual_width > 0 && actual_width <= 2048 && actual_height > 0 && actual_height <= 2048
        && static_cast<float>(actual_width) == width && static_cast<float>(actual_height) == height;
}

}

#endif