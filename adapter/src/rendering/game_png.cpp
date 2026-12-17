#include "game_png.hpp"

#include <limits>

namespace vector_platform::game {

Address create_owned_png_texture(Address image, std::span<const uint8_t> data, PngTextureFormat format) noexcept {
    if (data.empty() || data.size() > static_cast<size_t>(std::numeric_limits<int>::max())) return 0;
    using Allocate = Address (__cdecl*)(size_t);
    using Initialize = Address (__thiscall*)(Address);
    using Release = void (__thiscall*)(Address);
    using Decode = bool (__thiscall*)(Address, const uint8_t*, int, int, int, int, int);
    using Upload = bool (__thiscall*)(Address, Address);
    const auto allocate = reinterpret_cast<Allocate>(image + 0x1E92A0);
    const auto memory = allocate(0x24);
    if (!memory) return 0;
    const auto png = reinterpret_cast<Initialize>(image + 0x2A3D0)(memory);
    Address texture = 0;
    if (reinterpret_cast<Decode>(image + 0x2D080)(png, data.data(), static_cast<int>(data.size()), 1, 0, 0, 8)) {
        const auto storage = allocate(0x40);
        if (storage) {
            texture = reinterpret_cast<Initialize>(image + 0x42120)(storage);
            auto& default_format = *reinterpret_cast<uint32_t*>(image + 0x2E1D90);
            const auto saved = default_format;
            default_format = static_cast<uint32_t>(format);
            const auto loaded = reinterpret_cast<Upload>(image + 0x42920)(texture, png);
            default_format = saved;
            if (loaded) *reinterpret_cast<uint8_t*>(texture + 0x38) = 0;
            else texture = 0;
        }
    }
    reinterpret_cast<Release>(image + 0x38300)(png);
    return texture;
}

}