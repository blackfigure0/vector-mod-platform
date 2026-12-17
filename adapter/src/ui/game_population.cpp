#include "game_population.hpp"
#include "rendering/game_png.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <span>
#include <string_view>

namespace vector_platform::game {
namespace {

constexpr Address location_dialog = 0x259BDC;
constexpr Address track_dialog = 0x259DDC;
constexpr Address sprite_table = 0x24A324;
constexpr Address label_table = 0x248BAC;
constexpr Address track_scroller_table = 0x25474C;
constexpr Address plate_table = 0x25456C;
constexpr std::size_t levels_per_location = 20;
constexpr std::size_t story_levels = 11;
constexpr std::array locations{"DOWNTOWN", "CONSTRUCTION", "TECHPARK"};
constexpr uint8_t icon_png[] = {
#include "vector_population_icon.inc"
};

struct Point { float x; float y; };
struct Range { Address start; Address end; Address limit; };
struct Children { Address count; Address capacity; Address items; };

struct Card {
    Address parent;
    Address score;
    float width;
    float y;
    unsigned population;
    bool location;
};

using Constructor = Address (__cdecl*)();
using Method = void (__thiscall*)(Address);
using Add = void (__thiscall*)(Address, Address, int);
using Remove = void (__thiscall*)(Address, bool);
using Position = void (__thiscall*)(Address, const Point*);
using Scale = void (__thiscall*)(Address, float);
using FontName = void (__thiscall*)(Address, Range*);
using FreeString = void (__cdecl*)(Address);
using CreateLabel = Address (__cdecl*)(const char*, const char*, float);
using CreateSprite = Address (__cdecl*)(Address);

template<class Function>
Function method(Address node, Address offset) noexcept {
    return reinterpret_cast<Function>(get(get(node) + offset));
}

void retain(Address image, Address node) noexcept {
    reinterpret_cast<Method>(image + 0x38310)(node);
}

void release(Address image, Address node) noexcept {
    reinterpret_cast<Method>(image + 0x38300)(node);
}

void add(Address image, Address parent, Address child, Point point) noexcept {
    retain(image, child);
    method<Add>(parent, 0xA4)(parent, child, 30);
    method<Position>(child, 0x3C)(child, &point);
}

Children children(Address parent) noexcept {
    const auto values = get<Children>(get(get(parent + 0xA8) + 0x14));
    return values.items && values.count <= values.capacity && values.count <= 128 ? values : Children{};
}

std::optional<std::size_t> level_index(Address name) noexcept {
    const auto range = get<Range>(name);
    std::array<char, 32> text{};
    if (!range.start || range.end < range.start || range.limit < range.end || range.end - range.start >= text.size()
        || !read(range.start, text.data(), range.end - range.start)) return {};
    const auto size = range.end - range.start;
    constexpr auto upper = [](char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c; };
    std::transform(text.begin(), text.begin() + size, text.begin(), upper);
    const std::string_view value(text.data(), size);
    for (std::size_t location = 0; location < locations.size(); ++location) {
        const std::string_view prefix(locations[location]);
        if (!value.starts_with(prefix)) continue;
        const auto suffix = value.substr(prefix.size());
        const bool story = suffix.starts_with("_STORY_");
        const bool bonus = suffix.starts_with("_BONUS_");
        if ((!story && !bonus) || suffix.size() != 9 || suffix[7] < '0' || suffix[7] > '9'
            || suffix[8] < '0' || suffix[8] > '9') return {};
        const auto number = static_cast<unsigned>((suffix[7] - '0') * 10 + (suffix[8] - '0'));
        const auto limit = story ? story_levels : levels_per_location - story_levels;
        if (!number || number > limit) return {};
        return location * levels_per_location + (story ? 0 : story_levels) + number - 1;
    }
    return {};
}

std::size_t location_cards(Address image, Address screen, const vmod_population& counts,
                           std::span<Card> cards) noexcept {
    struct Art { float x; Address node; Point size; };
    std::array<Art, locations.size()> images{};
    std::size_t found = 0;
    const auto scroller = get(screen + 0x140);
    if (get(scroller) != image + 0x2552EC) return 0;
    const auto layer = get(scroller + 0x114);
    const auto nodes = children(layer);
    for (Address index = 0; index < nodes.count; ++index) {
        const auto node = get(nodes.items + index * sizeof(Address));
        if (get(node) != image + sprite_table) continue;
        const auto size = get<Point>(node + 0x4C);
        const auto x = get<float>(node + 0x2C);
        if (!(size.x >= 1000 && size.x <= 4096 && size.y >= 300 && size.y <= 2048) || !std::isfinite(x)) continue;
        if (found == images.size()) return 0;
        images[found++] = {x, node, size};
    }
    if (found != images.size()) return 0;
    std::ranges::sort(images, {}, &Art::x);
    for (std::size_t i = 0; i < images.size(); ++i) {
        const auto [x, node, size] = images[i];
        const auto image_y = get<float>(node + 0x30);
        const auto scale = get<float>(node + 0x24);
        const auto anchor = get<float>(node + 0x40);
        auto row = size.y * .14f;
        for (Address index = 0; index < nodes.count; ++index) {
            const auto label = get(nodes.items + index * sizeof(Address));
            if (get(label) != image + label_table) continue;
            const auto position = get<Point>(label + 0x2C);
            if (std::abs(position.x - x) < 1 && position.y < image_y && scale > 0) {
                const auto preferred = anchor + (position.y - image_y) / scale;
                if (std::isfinite(preferred)) row = preferred;
                break;
            }
        }
        unsigned count = 0;
        for (const auto level : std::span(counts.levels).subspan(i * levels_per_location, levels_per_location)) {
            count += level;
        }
        cards[i] = {node, 0, size.x, row, std::min(count, 65535u), true};
    }
    return found;
}

std::size_t track_cards(Address image, Address screen, const vmod_population& counts,
                        std::span<Card> cards) noexcept {
    std::size_t found = 0;
    for (const auto field : {0x180, 0x184}) {
        const auto scroller = get(screen + field);
        if (get(scroller) != image + track_scroller_table) continue;
        const auto table = get<Range>(scroller + 0x21C);
        if (!table.start || table.end < table.start || table.end > table.limit
            || (table.end - table.start) % sizeof(Address) || table.end - table.start > 64 * sizeof(Address)) continue;
        for (auto at = table.start; at != table.end && found < cards.size(); at += sizeof(Address)) {
            const auto node = get(at);
            if (get(node) != image + plate_table) continue;
            const auto level = level_index(node + 0x138);
            if (!level) continue;
            const auto background = get(node + 0x108);
            const auto score = get(node + 0x118);
            if (get(background) != image + sprite_table || get(score) != image + label_table
                || get(score + 0xAC) != node) continue;
            const auto size = get<Point>(background + 0x4C);
            const auto row = get<float>(score + 0x30);
            if (!(size.x >= 100 && size.x <= 4096 && size.y >= 100 && size.y <= 4096) || !std::isfinite(row)) continue;
            cards[found++] = {node, score, size.x, row, counts.levels[*level], false};
        }
    }
    return found;
}

Address icon_texture(Address image) noexcept {
    return create_owned_png_texture(image, icon_png, PngTextureFormat::alpha);
}

class Font final {
public:
    explicit Font(Address image) noexcept : image_(image) {
        const auto localization = reinterpret_cast<Constructor>(image + 0x75030)();
        if (localization) reinterpret_cast<FontName>(image + 0x755F0)(localization, &name_);
    }
    ~Font() {
        if (name_.start) reinterpret_cast<FreeString>(image_ + 0x1ED3C0)(name_.start);
    }
    const char* name() const noexcept { return reinterpret_cast<const char*>(name_.start); }
private:
    Address image_;
    Range name_{};
};

}

std::vector<SelectionCard> inspect_selection(Address image, const Root& view) {
    std::vector<SelectionCard> result;
    if (view.pending || view.menu_fading || view.menu_obscured || get(view.root) != image + 0x24A124) return result;
    const auto extent = get<Point>(view.root + 0x4C);
    if (!(extent.x > 0 && extent.y > 0 && extent.x < 65536 && extent.y < 65536)) return result;
    const auto root_children = children(view.root);
    for (Address index = 0; index < root_children.count; ++index) {
        const auto dialog = get(root_children.items + index * sizeof(Address));
        const bool location = get(dialog) == image + location_dialog;
        if ((!location && get(dialog) != image + track_dialog) || !get<uint8_t>(dialog + 0xD3)) continue;
        std::array<Card, VMOD_POPULATION_LEVEL_COUNT> cards{};
        const vmod_population counts{};
        const auto count = location ? location_cards(image, dialog, counts, cards) : track_cards(image, dialog, counts, cards);
        for (size_t card_index = 0; card_index < count; ++card_index) {
            const auto& card = cards[card_index];
            const auto sprite = location ? card.parent : get(card.parent + 0x108);
            const auto size = get<Point>(sprite + 0x4C);
            Point point{size.x * .5f, size.y * .5f};
            bool visible = false;
            auto node = sprite;
            for (unsigned depth = 0; node && depth < 24; ++depth) {
                const auto matrix = read_value<std::array<float, 6>>(node + 0x54);
                if (!matrix || !get<uint8_t>(node + 0xD3)) break;
                const auto [a, b, c, d, x, y] = *matrix;
                point = {a * point.x + c * point.y + x, b * point.x + d * point.y + y};
                if (!std::isfinite(point.x) || !std::isfinite(point.y)) break;
                if (node == view.root) { visible = true; break; }
                node = get(node + 0xAC);
            }
            if (!visible) continue;
            point = {point.x / extent.x, 1.f - point.y / extent.y};
            if (point.y <= 0 || point.y >= 1) continue;
            std::string key;
            if (location) key = locations[card_index];
            else if (const auto level = level_index(card.parent + 0x138)) {
                const auto number = *level % levels_per_location;
                const auto ordinal = number < story_levels ? number + 1 : number - story_levels + 1;
                key = std::string(locations[*level / levels_per_location]) + (number < story_levels ? "_STORY_" : "_BONUS_")
                    + (ordinal < 10 ? "0" : "") + std::to_string(ordinal);
            }
            if (!key.empty()) result.push_back({std::move(key), point.x, point.y, std::abs(point.x - .5f) < .05f});
        }
    }
    return result;
}

vmod_status Population::set(const vmod_population* value) noexcept {
    if (!value) {
        dirty_ = counts_.has_value();
        counts_.reset();
    } else if (!counts_ || !std::ranges::equal(counts_->levels, value->levels)) {
        dirty_ = true;
        counts_ = *value;
    }
    return VMOD_OK;
}

void Population::detach(Screen& screen) noexcept {
    for (auto& badge : screen.badges) {
        if (badge.score) {
            *reinterpret_cast<uint8_t*>(badge.score + 0xD3) = badge.score_visibility;
            release(image_, badge.score);
        }
        for (const auto node : {badge.label, badge.icon}) {
            if (!node) continue;
            if (get(node + 0xAC)) reinterpret_cast<Remove>(image_ + 0x372D0)(node, true);
            release(image_, node);
        }
        badge = {};
    }
}

void Population::clear() noexcept {
    for (auto& screen : screens_) {
        detach(screen);
        release(image_, screen.node);
    }
    screens_.clear();
    if (texture_) release(image_, texture_);
    texture_ = 0;
    dirty_ = false;
    counts_.reset();
}

void Population::frame() noexcept {
    const auto view = context(image_);
    if (!counts_ || !view.root) {
        for (auto& screen : screens_) {
            detach(screen);
            release(image_, screen.node);
        }
        screens_.clear();
        return;
    }
    std::array<Address, 4> roots{view.root, view.pending, 0, 0};
    if (view.menu_fading) {
        roots[2] = get(view.root + 0xE4);
        roots[3] = get(view.root + 0xE8);
    }
    for (auto at = screens_.begin(); at != screens_.end();) {
        const auto parent = get(at->node + 0xAC);
        if (!parent || std::ranges::find(roots, parent) == roots.end()) {
            detach(*at);
            release(image_, at->node);
            at = screens_.erase(at);
        } else ++at;
    }
    for (const auto root : roots) {
        if (get(root) != image_ + 0x24A124) continue;
        const auto nodes = children(root);
        for (Address index = 0; index < nodes.count; ++index) {
            const auto node = get(nodes.items + index * sizeof(Address));
            const auto table = get(node);
            if ((table != image_ + location_dialog && table != image_ + track_dialog)
                || get(node + 0xAC) != root) continue;
            if (std::ranges::none_of(screens_, [&](const Screen& screen) { return screen.node == node; }) && screens_.size() < 4) {
                retain(image_, node);
                screens_.push_back(Screen{node});
            }
        }
    }
    for (auto& screen : screens_) {
        if (dirty_ || !screen.ready) update(screen);
    }
    dirty_ = false;
}

void Population::update(Screen& screen) noexcept {
    detach(screen);
    std::array<Card, VMOD_POPULATION_LEVEL_COUNT> cards{};
    const auto count = get(screen.node) == image_ + location_dialog
        ? location_cards(image_, screen.node, *counts_, cards) : track_cards(image_, screen.node, *counts_, cards);
    screen.ready = count != 0;
    if (!count) {
        screen.ready = false;
        return;
    }
    if (!texture_) texture_ = icon_texture(image_);
    const Font font(image_);
    if (!font.name()) return;
    for (std::size_t i = 0; i < count; ++i) {
        const auto& card = cards[i];
        auto& badge = screen.badges[i];
        if (card.score) {
            retain(image_, card.score);
            badge.score = card.score;
            badge.score_visibility = get<uint8_t>(card.score + 0xD3);
            *reinterpret_cast<uint8_t*>(card.score + 0xD3) = 0;
        }
        if (!card.population) continue;
        std::array<char, 6> text{};
        const auto digits = std::to_chars(text.data(), text.data() + text.size() - 1, card.population).ptr - text.data();
        const auto diameter = card.location ? 112.f : 140.f;
        const auto size = card.location ? 64.f : 88.f;
        const auto gap = card.location ? 12.f : 16.f;
        const auto width = size * .64f * static_cast<float>(digits);
        const auto available = card.width * (card.location ? .26f : .45f);
        const auto scale = std::min(1.f, available / ((card.location ? diameter * .5f : diameter) + gap + width));
        const auto icon_width = diameter * scale;
        const auto x = card.location ? std::max(card.width * .10f, icon_width * .5f + 8.f)
            : 32.f + (icon_width - card.width) * .5f;
        badge.icon = texture_ ? reinterpret_cast<CreateSprite>(image_ + 0x3BFD0)(texture_) : 0;
        if (badge.icon) {
            add(image_, card.parent, badge.icon, {x, card.y});
            method<Scale>(badge.icon, 0x34)(badge.icon, icon_width / 512.f);
        }
        badge.label = reinterpret_cast<CreateLabel>(image_ + 0x32130)(text.data(), font.name(), size * scale);
        if (badge.label) {
            add(image_, card.parent, badge.label, {x + icon_width * .5f + (gap + width * .5f) * scale, card.y});
        }
    }
}

}