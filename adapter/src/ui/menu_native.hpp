#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_menu.hpp"
#include <vmod/windows_text.hpp>
#include "rendering/game_png.hpp"
#include "game_population.hpp"
#include "core/native_bindings.hpp"

#include <vector/attachment.hpp>
#include <vmod/menu_png.hpp>
#include <vmod/debug_session.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <utility>

namespace vector_platform::game {
namespace menu_native {

using vmod::MenuScreen;

constexpr int native_menu_touch_priority = -128;
constexpr float reference_menu_width = 1360.f;
constexpr float reference_menu_height = 768.f;
constexpr float native_label_font_size = 60.f;
constexpr float action_caption_width = .86f;
struct Point {
    float x;
    float y;
};

struct Layout {
    Address parent;
    float width;
    float height;
    Point scale;
    Point position;
    Point anchor;

    Point at(float x, float y) const noexcept {
        return {anchor.x + (width * x - position.x - anchor.x) / scale.x,
                anchor.y + (height * (1.0f - y) - position.y - anchor.y) / scale.y};
    }

    std::array<float, 8> signature() const noexcept {
        return {width, height, scale.x, scale.y, position.x, position.y, anchor.x, anchor.y};
    }

    float parent_width(float fraction) const noexcept {
        return width * fraction / scale.x;
    }

    float reference_scale() const noexcept {
        return std::min(width / reference_menu_width, height / reference_menu_height);
    }

    float label_scale(float reference_size) const noexcept {
        return reference_size * reference_scale() / (native_label_font_size * scale.y);
    }
};

struct GameString {
    Address start{};
    Address end{};
    Address limit{};
};
static_assert(sizeof(GameString) == 12 && std::is_trivially_copyable_v<GameString>);

using Constructor = Address (__cdecl*)();
using ColorLayer = Address (__cdecl*)(const uint8_t*);
using Method = void (__thiscall*)(Address);
using Add = void (__thiscall*)(Address, Address, int);
using Position = void (__thiscall*)(Address, const Point*);
using Scale = void (__thiscall*)(Address, float);
using Flag = void (__thiscall*)(Address, bool);
using TouchPriority = void (__thiscall*)(Address, int);
using Opacity = void (__thiscall*)(Address, uint8_t);
using Tint = void (__thiscall*)(Address, const uint8_t*);
using ReadFont = void (__thiscall*)(Address, GameString*);
using MakeString = void (__thiscall*)(GameString*, const char*, const char*);
using ReadLocalizedText = GameString* (__thiscall*)(Address, GameString*, GameString);
using FreeString = void (__cdecl*)(Address);
using Sprite = Address (__cdecl*)(const char*);
using SpriteFromTexture = Address (__cdecl*)(Address);
using Label = Address (__cdecl*)(const char*, const char*, float);
using SetText = void (__thiscall*)(Address, const char*);
using Item = Address (__cdecl*)(Address, Address, Address, Address, uint32_t, Address);
using Atlas = void (__thiscall*)(Address, const char*);
using Call = void (__thiscall*)(Address, Address);
using ChildByTag = Address (__thiscall*)(Address, int);
using ActiveProfile = Address (__thiscall*)(Address);

struct MenuBindings {
    NativeFunction<SpriteFromTexture> sprite_from_texture{0x3BFD0};
    NativeFunction<Method> release{0x38300};
    NativeFunction<Method> retain{0x38310};
    NativeFunction<Flag> remove_from_parent{0x372D0};
    NativeFunction<Constructor> atlas_cache{0x40BB0};
    NativeFunction<Atlas> load_atlas{0x40060};
    NativeFunction<Constructor> localization{0x75030};
    NativeFunction<ReadFont> read_font{0x755F0};
    NativeFunction<MakeString> make_string{0x1240};
    NativeFunction<ReadLocalizedText> read_localized_text{0x75A10};
    NativeFunction<FreeString> free_string{0x1ED3C0};
    NativeFunction<Constructor> create_layer{0x32C30};
    NativeFunction<Constructor> create_menu{0x33950};
    NativeFunction<ColorLayer> create_color_layer{0x32CD0};
    NativeFunction<Label> create_label{0x32130};
    NativeFunction<Item> create_item{0x34450};
    NativeFunction<ActiveProfile> active_profile{0x106240};
    NativeFunction<Call> store_back{0xC00B0};
    NativeFunction<Call> store_select{0xC6360};
    NativeFunction<ChildByTag> child_by_tag{0x36820};
    NativeFunction<SetText> set_label_text{0x325A0};
    NativeFunction<Sprite> sprite_file{0x3BE60};
    NativeFunction<Sprite> sprite_frame{0x3BFB0};

    NativeMethodSlot<Add> add_child{0xA4};
    NativeMethodSlot<Position> set_position{0x3C};
    NativeMethodSlot<Position> set_anchor{0x54};
    NativeMethodSlot<Scale> scale_x{0x24};
    NativeMethodSlot<Scale> scale_y{0x2C};
    NativeMethodSlot<Scale> scale_uniform{0x34};
    NativeMethodSlot<Tint> set_color{0};
    NativeMethodSlot<Opacity> set_opacity{0xC};
    NativeMethodSlot<TouchPriority> set_touch_priority{0x178};
    NativeMethodSlot<Flag> set_item_enabled{0x170};
    NativeMethodSlot<Flag> set_touch_enabled{0x16C};
    NativeMethodSlot<Flag> set_keypad_enabled{0x190};
    NativeMethodSlot<Method> activate_item{0x158};
    NativeMethodSlot<Method> select_item{0x15C};
    NativeMethodSlot<Method> unselect_item{0x160};

    Address stock_main_parent = 0x118;
    Address stock_submenu = 0x120;
    Address node_scale = 0x20;
    Address node_position = 0x2C;
    Address node_anchor = 0x3C;
    Address node_size = 0x4C;
    Address node_parent = 0xAC;
    Address node_visible = 0xD3;
    Address label_text_protocol = 0x1B0;
    Address stock_touch_enabled = 0xF0;
    Address stock_keypad_enabled = 0xF2;
    Address localization_table = 0x2E2938;
    Address language_index = 0x10;
    Address language_entry_size = 0x30;
    Address language_code = 0x10;
    Address profile_manager = 0x2E3944;
    Address profile_balance = 0xC;
};

struct ScreenBindings {
    Address dimensions;
    Address skin_name;
};

inline constexpr MenuBindings menu_bindings{};
inline constexpr ScreenBindings main_screen{0x124, 0x160};
inline constexpr ScreenBindings options_screen{0x134, 0x19C};
inline constexpr ScreenBindings store_screen{0x118, 0x14C};
constexpr Address main_screen_anchor = 0x12C;

inline const ScreenBindings& screen_bindings(MenuScreen screen) noexcept {
    if (screen == MenuScreen::main) return main_screen;
    if (screen == MenuScreen::options) return options_screen;
    return store_screen;
}

inline std::atomic<Address> pressed{};

inline void __fastcall click(Address, Address, Address sender) noexcept {
    pressed.store(sender);
}

inline void add(Address parent, Address child, int draw_order) {
    menu_bindings.add_child.of(parent)(parent, child, draw_order);
}

inline void remove_layer(Address image, Address& layer) noexcept {
    if (!layer) return;
    if (get(layer + menu_bindings.node_parent)) menu_bindings.remove_from_parent.at(image)(layer, true);
    menu_bindings.release.at(image)(layer);
    layer = 0;
}

inline void position(Address node, Point point) {
    menu_bindings.set_position.of(node)(node, &point);
}

inline void scale(Address node, Point factor) {
    menu_bindings.scale_x.of(node)(node, factor.x);
    menu_bindings.scale_y.of(node)(node, factor.y);
}

inline void scale_native_button(Address node, Point factor) {
    menu_bindings.scale_uniform.of(node)(node, factor.y);
    menu_bindings.scale_x.of(node)(node, factor.x);
}

inline float fit_label(Address node, float preferred, float width) {
    const auto measured = get<float>(node + menu_bindings.node_size);
    const bool measurable = std::isfinite(measured) && measured > 0.f;
    const auto scale = measurable ? std::min(preferred, width / measured) : preferred;
    menu_bindings.scale_uniform.of(node)(node, scale);
    return measurable ? std::min(width, measured * scale) : 0.f;
}

inline void tint(Address node, uint32_t rgba) {
    if (!node) return;
    if (!rgba) rgba = UINT32_MAX;
    const std::array color{static_cast<uint8_t>(rgba >> 24), static_cast<uint8_t>(rgba >> 16),
                           static_cast<uint8_t>(rgba >> 8)};
    const auto protocol = node + 0xE8;
    menu_bindings.set_color.of(protocol)(protocol, color.data());
    menu_bindings.set_opacity.of(protocol)(protocol, static_cast<uint8_t>(rgba));
}

inline Address menu_parent(Address screen, MenuScreen kind) {
    return kind == MenuScreen::main ? get(screen + menu_bindings.stock_main_parent) : screen;
}

inline std::optional<Layout> layout(Address screen, MenuScreen kind) noexcept {
    const auto parent = menu_parent(screen, kind);
    if (!parent) return {};
    const auto dimension = screen_bindings(kind).dimensions;
    const auto anchor = kind == MenuScreen::main ? screen + main_screen_anchor : parent + menu_bindings.node_anchor;
    const auto size = read_value<Point>(screen + dimension);
    const auto scale = read_value<Point>(parent + menu_bindings.node_scale);
    const auto position = read_value<Point>(parent + menu_bindings.node_position);
    const auto layout_anchor = read_value<Point>(anchor);
    if (!size || !scale || !position || !layout_anchor) return {};
    const Layout result{parent, size->x, size->y, *scale, *position, *layout_anchor};
    const auto extent = [](float value) { return std::isfinite(value) && value > 0.0f; };
    if (!extent(result.width) || !extent(result.height) || !extent(result.scale.x) || !extent(result.scale.y)
        || !std::isfinite(result.position.x) || !std::isfinite(result.position.y)
        || !std::isfinite(result.anchor.x) || !std::isfinite(result.anchor.y)) return {};
    return result;
}

inline void hide_child(Address image, Address node, std::vector<std::pair<Address, uint8_t>>& hidden) {
    menu_bindings.retain.at(image)(node);
    auto& visible = *reinterpret_cast<uint8_t*>(node + menu_bindings.node_visible);
    hidden.emplace_back(node, visible);
    visible = 0;
}

inline void hide_children(Address image, Address parent, Address layer, Address nested,
                   std::vector<std::pair<Address, uint8_t>>& hidden) {
    const auto array = get(get(parent + 0xA8) + 0x14);
    const auto list = get<std::array<Address, 3>>(array);
    if (!list[2] || list[0] > list[1] || list[0] > 64) return;
    for (Address index = 0; index < list[0]; ++index) {
        const auto node = get(list[2] + index * sizeof(Address));
        if (node && node != layer && node != nested) hide_child(image, node, hidden);
    }
}

inline Address native_caption(Address image, Address parent, Point center) noexcept {
    const auto array = get(get(parent + 0xA8) + 0x14);
    const auto list = get<std::array<Address, 3>>(array);
    if (!list[2] || list[0] > list[1] || list[0] > 64) return 0;
    Address result = 0;
    for (Address index = 0; index < list[0]; ++index) {
        const auto node = get(list[2] + index * sizeof(Address));
        if (get(node) != image + 0x248BAC) continue;
        const auto point = get<Point>(node + menu_bindings.node_position);
        if (std::abs(point.x - center.x) > .5f || std::abs(point.y - center.y) > .5f) continue;
        if (result) return 0;
        result = node;
    }
    return result;
}

struct OptionsFooter {
    Point center;
    Point scale;
    Address caption;
};

std::optional<OptionsFooter> options_footer(Address image, Address screen) noexcept;

}
}