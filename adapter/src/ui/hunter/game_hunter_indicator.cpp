#include "game_hunter_indicator.hpp"
#include "core/native_bindings.hpp"

#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address scene_indicator = 0x1BC;
constexpr Address target_actor = 0x00;
constexpr Address local_actor = 0x04;
constexpr Address local_center = 0x08;
constexpr Address target_center = 0x0C;
constexpr Address indicator_sprite = 0x38;
constexpr Address sprite_table = 0x24A324;
constexpr Address sprite_parent = 0xAC;
constexpr Address sprite_visible = 0xD3;
constexpr NativeFunction<void (__thiscall*)(Address)> retain{0x38310};
constexpr NativeFunction<void (__thiscall*)(Address)> release{0x38300};

struct Indicator {
    Address native{};
    Address sprite{};
};

Indicator find_indicator(Address image, Address scene) noexcept {
    if (!is_track_scene(image, scene)) return {};
    const auto indicator = get(scene + scene_indicator);
    const auto sprite = get(indicator + indicator_sprite);
    if (get(sprite) != image + sprite_table || get(sprite + sprite_parent) != scene) return {};
    return {indicator, sprite};
}

}

Address hunter_indicator_center_binding(Address image, Address scene, Address actor) noexcept {
    const auto indicator = find_indicator(image, scene).native;
    if (!indicator || !actor) return 0;
    if (get(indicator + local_actor) == actor) return indicator + local_center;
    if (get(indicator + target_actor) == actor) return indicator + target_center;
    return 0;
}

void HunterIndicator::before_draw(const Root& view) noexcept {
    after_draw();
    if (!hidden_) return;
    const auto sprite = find_indicator(image_, view.scene).sprite;
    if (!sprite || get<uint8_t>(sprite + sprite_visible) != 1) return;
    retain.at(image_)(sprite);
    hidden_sprite_ = sprite;
    *reinterpret_cast<uint8_t*>(sprite + sprite_visible) = 0;
}

void HunterIndicator::after_draw() noexcept {
    if (!hidden_sprite_) return;
    const auto sprite = std::exchange(hidden_sprite_, 0);
    *reinterpret_cast<uint8_t*>(sprite + sprite_visible) = 1;
    release.at(image_)(sprite);
}

}