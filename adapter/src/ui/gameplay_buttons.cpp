#include "gameplay_buttons.hpp"

#include <algorithm>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address menu_table = 0x24920C;
constexpr Address item_table = 0x249AB4;
constexpr Address fade_table = 0x24AC04;
constexpr Address hud_menu_field = 0x1AC;
constexpr Address restart_field = 0x1D0;
constexpr Address pause_field = 0x1D4;
constexpr Address restart_callback = 0xB6510;
constexpr Address pause_callback = 0xB62B0;
constexpr Address parent_field = 0xAC;
constexpr Address visible_field = 0xD3;
constexpr Address enabled_field = 0x110;
constexpr Address touch_state_field = 0x114;
constexpr Address selected_item_field = 0x118;
constexpr Address touch_interface = 0xE4;
constexpr Address cancel_touch = 0x33860;
constexpr Address retain = 0x38310;
constexpr Address release = 0x38300;

void set_byte(Address item, Address field, uint8_t value) noexcept {
    *reinterpret_cast<uint8_t*>(item + field) = value;
}

}

Address GameplayButtons::find_menu(Address scene) const noexcept {
    if (!is_track_scene(image_, scene)) return 0;
    const auto menu = get(scene + hud_menu_field);
    if (get(menu) != image_ + menu_table || !get(menu + parent_field)) return 0;
    const auto valid_item = [&](Address field, Address callback) {
        const auto item = get(scene + field);
        return get(item) == image_ + item_table && get(item + parent_field) == menu
            && get(item + 0xE8) == scene && (field == restart_field
                ? is_track_restart_callback(image_, scene, get(item + 0xEC))
                : get(item + 0xEC) == image_ + callback);
    };
    return valid_item(restart_field, restart_callback) && valid_item(pause_field, pause_callback) ? menu : 0;
}

bool GameplayButtons::rendered(Address item, Address root) const noexcept {
    if (!root) return false;
    const bool fading = get(root) == image_ + fade_table;
    const auto incoming = fading ? get(root + 0xE4) : 0;
    const auto outgoing = fading ? get(root + 0xE8) : 0;
    for (unsigned depth = 0; item && depth < 16; ++depth) {
        if (item == root || item == incoming || item == outgoing) return true;
        item = get(item + parent_field);
    }
    return false;
}

void GameplayButtons::hide(HiddenMenu& menu) const noexcept {
    const auto visible = get<uint8_t>(menu.item + visible_field);
    const auto enabled = get<uint8_t>(menu.item + enabled_field);
    if (visible) menu.visible = visible;
    if (enabled) menu.enabled = enabled;
    set_byte(menu.item, visible_field, 0);
    set_byte(menu.item, enabled_field, 0);
    if (get<uint32_t>(menu.item + touch_state_field) == 1) {
        const auto selected = get(menu.item + selected_item_field);
        if (get(selected) == image_ + item_table && get(selected + parent_field) == menu.item) {
            using Cancel = void (__thiscall*)(Address, Address, Address);
            reinterpret_cast<Cancel>(image_ + cancel_touch)(menu.item + touch_interface, 0, 0);
        }
        *reinterpret_cast<uint32_t*>(menu.item + touch_state_field) = 0;
        *reinterpret_cast<Address*>(menu.item + selected_item_field) = 0;
    }
}

void GameplayButtons::restore(HiddenMenu& menu) const noexcept {
    if (!menu.item) return;
    const auto saved = std::exchange(menu, {});
    set_byte(saved.item, visible_field, saved.visible);
    set_byte(saved.item, enabled_field, saved.enabled);
    reinterpret_cast<void (__thiscall*)(Address)>(image_ + release)(saved.item);
}

void GameplayButtons::hide_sprites(const HiddenMenu& menu) noexcept {
    const auto hud = get(menu.item + parent_field);
    for (const auto button : menu.buttons) {
        if (get(button) != image_ + item_table || get(button + parent_field) != menu.item) continue;
        for (const auto field : sprite_fields_) {
            const auto sprite = get(button + field);
            const auto parent = get(sprite + parent_field);
            if (!sprite || !get(sprite) || !parent || (parent != button && parent != hud)) continue;
            if (std::ranges::any_of(draw_sprites_, [sprite](const DrawSprite& saved) { return saved.item == sprite; })) continue;
            const auto free = std::ranges::find(draw_sprites_, Address{}, &DrawSprite::item);
            if (free == draw_sprites_.end()) continue;
            reinterpret_cast<void (__thiscall*)(Address)>(image_ + retain)(sprite);
            *free = {sprite, get<uint8_t>(sprite + visible_field)};
            set_byte(sprite, visible_field, 0);
        }
    }
}

void GameplayButtons::after_draw() noexcept {
    for (auto& sprite : draw_sprites_) {
        if (!sprite.item) continue;
        const auto saved = std::exchange(sprite, {});
        set_byte(saved.item, visible_field, saved.visible);
        reinterpret_cast<void (__thiscall*)(Address)>(image_ + release)(saved.item);
    }
}

void GameplayButtons::set_hidden(bool hidden) noexcept {
    hidden_ = hidden;
    if (!hidden) {
        after_draw();
        for (auto& menu : menus_) restore(menu);
    }
}

void GameplayButtons::before_draw(const Root& view) noexcept {
    after_draw();
    if (!hidden_) return;
    const auto current = find_menu(view.scene);
    for (auto& menu : menus_) {
        if (menu.item && menu.item != current && !rendered(menu.item, view.root)) restore(menu);
    }
    if (current) {
        auto menu = std::ranges::find(menus_, current, &HiddenMenu::item);
        if (menu == menus_.end()) {
            menu = std::ranges::find(menus_, Address{}, &HiddenMenu::item);
            if (menu != menus_.end()) {
                reinterpret_cast<void (__thiscall*)(Address)>(image_ + retain)(current);
                *menu = {current, get<uint8_t>(current + visible_field), get<uint8_t>(current + enabled_field), {}};
            }
        }
        if (menu != menus_.end()) {
            menu->buttons = {get(view.scene + restart_field), get(view.scene + pause_field)};
        }
    }
    for (auto& menu : menus_) {
        if (menu.item) {
            hide(menu);
            hide_sprites(menu);
        }
    }
}

}