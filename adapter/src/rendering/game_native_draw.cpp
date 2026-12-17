#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_native_draw.hpp"
#include "ui/waiting_dots.hpp"
#include "gameplay/game_round.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <span>
#include <string_view>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr auto draw_slot = 1u + 0x12Cu / sizeof(Address);
constexpr auto font = "Fonts/Play-Bold.ttf";
constexpr vmod_draw_label_style default_style{{1, 1, 1, 1}, {.5f, .5f}, 0, 1, 32, {}};

struct Color { float red, green, blue, alpha; };
using Constructor = Address (__cdecl*)();
using Method = void (__thiscall*)(Address);
using Remove = void (__thiscall*)(Address, bool);
using Add = void (__thiscall*)(Address, Address, int);
using Position = void (__thiscall*)(Address, const vmod_draw_point*);
using Scale = void (__thiscall*)(Address, float);
using Tint = void (__thiscall*)(Address, const uint8_t*);
using Opacity = void (__thiscall*)(Address, uint8_t);
using SetText = void (__thiscall*)(Address, const char*);
using CreateLabel = Address (__cdecl*)(const char*, const char*, float);
using Fill = void (__cdecl*)(const vmod_draw_point*, uint32_t, Color);

template<class Function>
Function method(Address node, Address offset) noexcept {
    return reinterpret_cast<Function>(get(get(node) + offset));
}

void position(Address node, vmod_draw_point point) noexcept {
    method<Position>(node, 0x3C)(node, &point);
}

bool finite(float value) noexcept {
    return (std::bit_cast<uint32_t>(value) & 0x7F800000u) != 0x7F800000u;
}

}

thread_local NativeSceneDraw* NativeSceneDraw::bound_{};

bool NativeSceneDraw::attach(Address scene) {
    if (bound_) return false;
    layer_ = reinterpret_cast<Constructor>(image_ + 0x32C30)();
    if (!layer_) return false;
    reinterpret_cast<Method>(image_ + 0x38310)(layer_);
    original_table_ = get(layer_);
    if (!original_table_ || !read(original_table_ - sizeof(Address), table_.data(), sizeof(table_))
        || !table_[draw_slot]) {
        clear();
        return false;
    }
    table_[draw_slot] = reinterpret_cast<Address>(&draw);
    *reinterpret_cast<Address*>(layer_) = reinterpret_cast<Address>(table_.data() + 1);
    position(layer_, {});
    reinterpret_cast<Add>(image_ + 0x364F0)(scene, layer_, 100000);
    scene_ = scene;
    bound_ = this;
    return true;
}

bool NativeSceneDraw::update_label(Label& label, const vmod_draw_label& view, const vmod_draw_label_style& style) {
    std::string_view text(style.extended_text[0] ? style.extended_text : view.text);
    const bool animated = text.size() > waiting::suffix.size() && text.ends_with(waiting::suffix);
    if (animated) text.remove_suffix(waiting::suffix.size());
    const auto raster = static_cast<float>(style.raster_size);
    const auto create = [&](const char* value) {
        const auto node = reinterpret_cast<CreateLabel>(image_ + 0x32130)(value, font, raster);
        if (node) {
            reinterpret_cast<Method>(image_ + 0x38310)(node);
            constexpr vmod_draw_point origin{};
            reinterpret_cast<Position>(image_ + 0x37430)(node, &origin);
        }
        return node;
    };
    const bool changed = label.text != text;
    if (changed) label.text = text;
    if (!label.node || label.raster_size != style.raster_size) {
        const auto node = create(label.text.c_str());
        if (!node) return false;
        if (label.node) reinterpret_cast<Method>(image_ + 0x38300)(label.node);
        if (label.period) reinterpret_cast<Method>(image_ + 0x38300)(std::exchange(label.period, 0));
        label.node = node;
        label.raster_size = style.raster_size;
    } else if (changed) {
        reinterpret_cast<SetText>(image_ + 0x325A0)(label.node + 0x1B0, label.text.c_str());
    }
    const auto width = get<float>(label.node + 0x4C);
    const auto height = get<float>(label.node + 0x50);
    const auto total = width + (animated ? waiting::spacing(raster) * waiting::count : 0.f);
    auto scale = view.font_size / raster;
    if (style.max_width > 0 && total > 0) scale = std::min(scale, style.max_width / total);
    method<Scale>(label.node, 0x34)(label.node, scale);
    label.position = {view.position.x - total * scale * style.anchor.x,
                      view.position.y - height * scale * style.anchor.y};
    if (animated) {
        if (!label.period) label.period = create(".");
        if (!label.period) return false;
        if (!label.spacing) label.started_ms = GetTickCount64();
        method<Scale>(label.period, 0x34)(label.period, scale);
        label.first_x = label.position.x + (width - get<float>(label.period + 0x4C) * .5f) * scale;
        label.spacing = waiting::spacing(raster * scale);
        label.jump = waiting::height(raster * scale);
    } else {
        label.spacing = 0.f;
    }
    const auto component = [](float value) { return static_cast<uint8_t>(std::lround(value * 255.f)); };
    for (size_t i = 0; i < label.color.size(); ++i) label.color[i] = component(style.rgba[i]);
    label.opacity = component(style.rgba[3]);
    label.outline = style.outline;
    return true;
}

bool NativeSceneDraw::submit(const Root& root, const vmod_scene_frame& frame, const vmod_scene_draw& draw,
                             const vmod_draw_label_style* styles, std::span<const vmod_polygon_opacity> opacity_groups) {
    synchronize(root, frame.generation);
    if (root.pending || !is_track_scene(image_, root.scene) || frame.design[1] < 100
        || draw.generation != frame.generation) return false;
    if (!layer_ && !attach(root.scene)) return false;
    std::ranges::copy(opacity_groups, opacity_groups_.begin());
    opacity_group_count_ = opacity_groups.size();
    generation_ = frame.generation;
    points_.resize(draw.point_count);
    polygons_.clear();
    if (draw.polygon_count) polygons_.assign(draw.polygons, draw.polygons + draw.polygon_count);
    const auto& matrix = frame.transform;
    for (uint32_t index = 0; index < draw.point_count; ++index) {
        const auto& p = draw.points[index];
        const auto y = frame.design[1] - p.y;
        const vmod_draw_point projected{matrix[0] * p.x + matrix[2] * y + matrix[4],
                                       matrix[1] * p.x + matrix[3] * y + matrix[5]};
        if (!finite(projected.x) || !finite(projected.y)) {
            clear();
            return false;
        }
        points_[index] = projected;
    }
    if (!polygon_batch_.prepare(points_, polygons_)) {
        clear();
        return false;
    }
    for (uint32_t index = 0; index < draw.label_count; ++index) {
        if (!update_label(labels_[index], draw.labels[index], styles ? styles[index] : default_style)) {
            clear();
            return false;
        }
    }
    label_count_ = draw.label_count;
    return true;
}

void NativeSceneDraw::paint() noexcept {
    if (gameplay_pause_visible(image_, scene_)) return;
    const auto fill = reinterpret_cast<Fill>(image_ + 0x23310);
    const auto paint_polygon = [&](const vmod_draw_polygon& batch) {
        const auto& rgba = batch.rgba;
        fill(points_.data() + batch.first, batch.count, {rgba[0], rgba[1], rgba[2], rgba[3]});
    };
    const std::span polygons(polygons_);
    const auto paint_range = [&](size_t first, size_t count) {
        if (count > 1 && polygon_batch_.paint(image_, first, count)) return;
        for (const auto& batch : polygons.subspan(first, count)) paint_polygon(batch);
    };
    size_t next = 0;
    for (const auto& group : std::span(opacity_groups_).first(opacity_group_count_)) {
        paint_range(next, group.first - next);
        if (group.opacity > 0.f) {
            const bool captured = group.opacity < 1.f && composite_.capture();
            paint_range(group.first, group.count);
            if (captured) composite_.blend(group.opacity);
        }
        next = group.first + group.count;
    }
    paint_range(next, polygons.size() - next);
    constexpr std::array<uint8_t, 3> shadow{0, 0, 0};
    constexpr std::array offsets{vmod_draw_point{-1.f, -1.f}, vmod_draw_point{-1.f, 1.f},
                                 vmod_draw_point{1.f, -1.f}, vmod_draw_point{1.f, 1.f}};
    const auto tint = reinterpret_cast<Tint>(image_ + 0x3C920);
    const auto opacity = reinterpret_cast<Opacity>(image_ + 0x3CB70);
    const auto visit = reinterpret_cast<Method>(image_ + 0x37B80);
    for (uint32_t index = 0; index < label_count_; ++index) {
        const auto& label = labels_[index];
        if (!label.opacity) continue;
        const auto draw_glyphs = [&](Address node, vmod_draw_point point) {
            const auto sprite = node + 0xE8;
            if (get<uint8_t>(sprite + 0xC2) != label.opacity) opacity(sprite, label.opacity);
            if (label.outline > 0) {
                tint(sprite, shadow.data());
                for (const auto& offset : offsets) {
                    position(node, {point.x + offset.x * label.outline, point.y + offset.y * label.outline});
                    visit(node);
                }
            }
            tint(sprite, label.color.data());
            position(node, point);
            visit(node);
        };
        draw_glyphs(label.node, label.position);
        if (label.spacing > 0) {
            const auto elapsed = GetTickCount64() - label.started_ms;
            for (unsigned i = 0; i < waiting::count; ++i)
                draw_glyphs(label.period, {label.first_x + i * label.spacing,
                    label.position.y + label.jump * waiting::lift(elapsed, i)});
        }
    }
}

void __fastcall NativeSceneDraw::draw(Address layer, void*) noexcept {
    if (const auto owner = bound_; owner && owner->layer_ == layer) owner->paint();
}

void NativeSceneDraw::synchronize(const Root& root, uint64_t generation) noexcept {
    if (layer_ && (generation != generation_ || root.pending || scene_ != root.scene)) clear();
}

void NativeSceneDraw::clear() noexcept {
    if (const auto layer = std::exchange(layer_, 0)) {
        if (original_table_ && get(layer) == reinterpret_cast<Address>(table_.data() + 1)) {
            *reinterpret_cast<Address*>(layer) = original_table_;
        }
        if (get(layer + 0xAC)) reinterpret_cast<Remove>(image_ + 0x372D0)(layer, true);
        reinterpret_cast<Method>(image_ + 0x38300)(layer);
    }
    for (auto& label : labels_) {
        if (!label.node) continue;
        if (label.period) reinterpret_cast<Method>(image_ + 0x38300)(label.period);
        reinterpret_cast<Method>(image_ + 0x38300)(label.node);
        label = {};
    }
    points_.clear();
    polygons_.clear();
    polygon_batch_.clear();
    label_count_ = 0;
    opacity_group_count_ = 0;
    generation_ = scene_ = original_table_ = 0;
    if (bound_ == this) bound_ = nullptr;
}

}