#ifndef VECTOR_ADAPTER_GAME_PNG_HPP
#define VECTOR_ADAPTER_GAME_PNG_HPP

#include "core/game.hpp"
#include <span>

namespace vector_platform::game {

enum class PngTextureFormat : uint32_t { rgba = 0, alpha = 3 };

[[nodiscard]] Address create_owned_png_texture(Address image, std::span<const uint8_t> data,
                                              PngTextureFormat format) noexcept;

}

#endif