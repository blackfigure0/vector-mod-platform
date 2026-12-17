#include "menu_native.hpp"

namespace vector_platform::game {
using namespace menu_native;

namespace {
bool waiting_text(uint32_t kind, std::string_view text) noexcept {
    return (kind == VMOD_MENU_LABEL && text.ends_with(waiting::suffix))
        || (kind == VMOD_MENU_BUTTON && text == "...");
}

std::string caption_text(uint32_t kind, const std::string& text) {
    if (!waiting_text(kind, text)) return text;
    return text.size() == waiting::suffix.size() ? " " : text.substr(0, text.size() - waiting::suffix.size());
}

constexpr uint8_t footer_normal_png[]{
#include "vector_options_footer_normal.inc"
};
constexpr uint8_t footer_pressed_png[]{
#include "vector_options_footer_pressed.inc"
};
constexpr uint8_t footer_disabled_png[]{
#include "vector_options_footer_activate.inc"
};

constexpr uint8_t square_png[]{
#include "vector_square_icon.inc"
};

constexpr uint8_t update_png[]{
#include "vector_update_icon.inc"
};

constexpr uint8_t population_png[]{
#include "vector_population_icon.inc"
};

Address png_sprite(Address image, std::span<const uint8_t> bytes, PngTextureFormat format = PngTextureFormat::rgba) {
    const auto texture = create_owned_png_texture(image, bytes, format);
    if (!texture) return 0;
    const auto sprite = menu_bindings.sprite_from_texture.at(image)(texture);
    menu_bindings.release.at(image)(texture);
    return sprite;
}

class MenuArtTexture final {
public:
    MenuArtTexture(Address image, std::string_view name, float width, float height) : image_(image), name_(name) {
        const std::filesystem::path path(
            std::u8string_view(reinterpret_cast<const char8_t*>(name.data()), name.size()));
        std::ifstream stream(path, std::ios::binary | std::ios::ate);
        if (!stream) fail("could not open PNG");
        const auto size = stream.tellg();
        if (size <= 0 || size > static_cast<std::streamoff>(vmod::menu_png_size_limit)) fail("invalid file size");
        std::vector<uint8_t> bytes(static_cast<size_t>(size));
        stream.seekg(0);
        if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))) {
            fail("could not read PNG");
        }
        if (!vmod::menu_png_matches(bytes, width, height)) fail("PNG header or dimensions changed");
        texture_ = create_owned_png_texture(image_, bytes, PngTextureFormat::rgba);
        if (!texture_) fail("could not create PNG texture");
    }

    MenuArtTexture(const MenuArtTexture&) = delete;
    MenuArtTexture& operator=(const MenuArtTexture&) = delete;
    ~MenuArtTexture() { menu_bindings.release.at(image_)(texture_); }

    Address sprite() const {
        const auto node = menu_bindings.sprite_from_texture.at(image_)(texture_);
        if (!node) fail("could not create PNG sprite");
        return node;
    }

private:
    [[noreturn]] void fail(const char* reason) const {
        throw std::runtime_error("Could not realize menu artwork " + std::string(name_) + ": " + reason);
    }

    Address image_;
    std::string_view name_;
    Address texture_ = 0;
};

std::optional<std::string> skin(Address menu, MenuScreen kind) {
    const auto offset = screen_bindings(kind).skin_name;
    const auto name = get<GameString>(menu + offset);
    std::array<char, 41> value{};
    if (!name.start || name.end < name.start || name.end - name.start >= value.size()
        || !read(name.start, value.data(), name.end - name.start)) return {};
    std::string result(value.data(), name.end - name.start);
    if (!std::ranges::all_of(result, [](char ch) {
            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_';
        })) return {};
    return result;
}

void load_atlases(Address image, const std::string& skin_name) {
    const auto cache = menu_bindings.atlas_cache.at(image)();
    if (!cache) return;
    for (const auto* prefix : {"common_content1", "common_content2", "info_plate_content", "shop_content"}) {
        const auto name = prefix + skin_name + ".plist";
        menu_bindings.load_atlas.at(image)(cache, name.c_str());
    }
}

class OwnedGameString final {
public:
    explicit OwnedGameString(Address image) : image_(image) {}
    ~OwnedGameString() {
        if (value.start) {
            menu_bindings.free_string.at(image_)(value.start);
        }
    }
    OwnedGameString(const OwnedGameString&) = delete;
    OwnedGameString& operator=(const OwnedGameString&) = delete;

    GameString value{};

private:
    Address image_;
};

class Font final {
public:
    explicit Font(Address image) : font_(image) {
        const auto localization = menu_bindings.localization.at(image)();
        if (localization) menu_bindings.read_font.at(image)(localization, &font_.value);
    }
    Font(const Font&) = delete;
    Font& operator=(const Font&) = delete;

    const char* name() const { return reinterpret_cast<const char*>(font_.value.start); }

private:
    OwnedGameString font_;
};

class Layer final {
public:
    Layer(Address image, Address& root, int touch_priority = native_menu_touch_priority) : image_(image), root_(root) {
        root_ = menu_bindings.create_layer.at(image_)();
        if (!root_) return;
        menu_bindings.retain.at(image_)(root_);
        menu_ = menu_bindings.create_menu.at(image_)();
        if (menu_) {
            menu_bindings.set_touch_priority.of(menu_)(menu_, touch_priority);
            position(menu_, {});
            add(root_, menu_, 10);
        }
    }

    explicit operator bool() const noexcept { return root_ && menu_; }

    Address square_button(Point center, Point factor, const vmod::Button* icon = nullptr) {
        std::optional<MenuArtTexture> artwork;
        if (icon) artwork.emplace(image_, icon->image, icon->image_width, icon->image_height);
        const auto background = icon ? std::span<const uint8_t>(square_png) : std::span<const uint8_t>(update_png);
        std::array<Address, 3> sprites{};
        for (auto& sprite : sprites) {
            sprite = png_sprite(image_, background);
            if (!sprite) return 0;
            add(root_, sprite, 1);
            position(sprite, center);
            scale(sprite, factor);
            if (icon) {
                const auto glyph = artwork->sprite();
                const auto fit = 120.f / std::max(icon->image_width, icon->image_height);
                add(sprite, glyph, 1);
                position(glyph, {96.f, 96.f});
                scale(glyph, {fit, fit});
            }
        }
        const auto item = make_button(sprites, center, factor);
        tint(sprites[1], 0xadadadff);
        scale(sprites[1], {factor.x * .95f, factor.y * .95f});
        return item;
    }

    Address footer_button(const vmod::Button& button, Point center, Point factor) {
        const std::array<std::span<const uint8_t>, 3> backgrounds{footer_normal_png, footer_pressed_png, footer_disabled_png};
        const MenuArtTexture artwork(image_, button.image, button.image_width, button.image_height);
        const auto fit = std::min(166.f / button.image_width, 166.f / button.image_height);
        std::array<Address, 3> sprites{};
        for (size_t index = 0; index < sprites.size(); ++index) {
            const auto background = png_sprite(image_, backgrounds[index]);
            if (!background) return 0;
            add(root_, background, 1);
            position(background, center);
            scale(background, factor);
            const auto glyph = artwork.sprite();
            add(background, glyph, 1);
            position(glyph, {98.5f, 98.5f});
            scale(glyph, {fit, fit});
            sprites[index] = background;
        }
        return make_button(sprites, center, factor);
    }

    Address button(const std::array<const char*, 3>& parts, const std::string& skin_name,
                   Point center, Point factor, bool file = false, std::array<Address, 3>* states = nullptr) {
        std::array<Address, 3> sprites{};
        for (size_t index = 0; index < parts.size(); ++index) {
            sprites[index] = sprite(parts[index], skin_name, center, factor, 1, file);
            if (!sprites[index]) return 0;
            if (file && std::string_view(parts[0]) == parts[1] && index)
                tint(sprites[index], index == 1 ? 0xb5deefff : 0xffffff66);
        }
        if (states) *states = sprites;
        return make_button(sprites, center, factor);
    }

    bool dim(const Layout& frame) {
        const std::array<uint8_t, 4> black{0, 0, 0, 120};
        const auto shade = menu_bindings.create_color_layer.at(image_)(black.data());
        if (!shade) return false;
        add(root_, shade, 0);
        const auto natural = get<Point>(shade + menu_bindings.node_size);
        if (!(natural.x > 0 && natural.y > 0)) return false;
        const Point origin{};
        menu_bindings.set_anchor.of(shade)(shade, &origin);
        position(shade, frame.at(0, 1));
        scale(shade, {frame.width / (frame.scale.x * natural.x), frame.height / (frame.scale.y * natural.y)});
        return true;
    }

    Address population(Point center, Point factor) {
        const auto node = png_sprite(image_, population_png, PngTextureFormat::alpha);
        if (node) {
            add(root_, node, 2);
            position(node, center);
            scale(node, factor);
        }
        return node;
    }

    Address label(const std::string& text, const Font& font, Point center, float factor, float width) {
        const auto node = menu_bindings.create_label.at(image_)(text.empty() ? " " : text.c_str(), font.name(), native_label_font_size);
        if (node) {
            add(root_, node, 40);
            position(node, center);
            fit_label(node, factor, width);
        }
        return node;
    }

    Address sprite(const char* part, const std::string& skin_name, Point center, Point factor, int order,
                   bool file = false) {
        const auto name = file ? std::string(part) : part + skin_name + ".png";
        const auto node = (file ? menu_bindings.sprite_file : menu_bindings.sprite_frame).at(image_)(name.c_str());
        if (node) {
            add(root_, node, order);
            position(node, center);
            scale(node, factor);
        }
        return node;
    }

    Address art_sprite(const MenuArtTexture& artwork, Point center, Point factor, int order) {
        const auto node = artwork.sprite();
        add(root_, node, order);
        position(node, center);
        scale(node, factor);
        return node;
    }

    Address art_button(const MenuArtTexture& artwork, Point center, Point factor, std::array<Address, 3>& states) {
        for (auto& state : states) state = art_sprite(artwork, center, factor, 1);
        tint(states[1], 0xb5deefff);
        tint(states[2], 0xffffff66);
        return make_button(states, center, factor);
    }

private:
    Address make_button(const std::array<Address, 3>& sprites, Point center, Point factor) {
        const auto item = menu_bindings.create_item.at(image_)(
            sprites[0], sprites[1], sprites[2], reinterpret_cast<Address>(&click), 0, root_);
        if (item) {
            add(menu_, item, 1);
            position(item, center);
            scale(item, factor);
        }
        return item;
    }

    Address image_;
    Address& root_;
    Address menu_ = 0;
};

constexpr std::array main_art{"mainMenu_shop", "mainMenu_shop_pressed", "mainMenu_shop_activ"};
constexpr std::array action_art{"button1", "button1_pressed", "button1_activ"};

struct Art {
    Point size{636, 198};
    std::array<const char*, 3> parts{};
    bool file{};
};

constexpr Art menu_art(uint32_t art) {
    switch (art) {
    case VMOD_MENU_ART_NONE: return {};
    case VMOD_MENU_ART_PLAYERS: return {{512, 512}, {}};
    case VMOD_MENU_ART_MAIN_ACTION: return {{636, 198}, main_art};
    case VMOD_MENU_ART_BACK: return {{166, 166}, {"backButton", "backButton_pressed", "backButton_activ"}};
    case VMOD_MENU_ART_FORWARD: return {{166, 166}, {"playButton", "playButton_pressed", "playButton_activ"}};
    case VMOD_MENU_ART_DROPDOWN: return {{800, 140}, {"Graphics/GUI/Dropdown_2.png", "Graphics/GUI/Dropdown_2-2.png",
                                                      "Graphics/GUI/Dropdown_2.png"}, true};
    case VMOD_MENU_ART_DROPDOWN_UP: return {{44, 41}, {"Graphics/GUI/Dropdown_arrowup.png"}, true};
    case VMOD_MENU_ART_DROPDOWN_DOWN: return {{44, 41}, {"Graphics/GUI/Dropdown_arrowdown.png"}, true};
    case VMOD_MENU_ART_DROPDOWN_ROW: return {{800, 129}, {"Graphics/GUI/Dropdown_bg.png", "Graphics/GUI/Dropdown_1-2.png",
                                                          "Graphics/GUI/Dropdown_bg.png"}, true};
    case VMOD_MENU_ART_DROPDOWN_END: return {{800, 129}, {"Graphics/GUI/Dropdown_1_end.png", "Graphics/GUI/Dropdown_1-2.png",
                                                          "Graphics/GUI/Dropdown_1_end.png"}, true};
    case VMOD_MENU_ART_SHOP_GEAR: return {{92, 92}, {"shop_clothes"}};
    case VMOD_MENU_ART_SHOP_GADGETS: return {{92, 92}, {"shop_gadgets"}};
    case VMOD_MENU_ART_SHOP_TRICKS: return {{92, 92}, {"shop_tricks"}};
    case VMOD_MENU_ART_SHOP_CARD: return {{386, 346}, {"shopPlate", "shopPlate", "shopPlate"}};
    case VMOD_MENU_ART_SHOP_SELECTED: return {{104, 104}, {"tickCorner_down"}};
    case VMOD_MENU_ART_SHOP_EMPTY: return {{394, 346}, {"emptyShopPlate"}};
    case VMOD_MENU_ART_SHOP_PRICE: return {{380, 100}, {"shopPlateTop"}};
    case VMOD_MENU_ART_SHOP_COIN: return {{50, 50}, {"shopCoinsIcon"}};
    case VMOD_MENU_ART_SHOP_BUY: return {{166, 166}, {"coins_button", "coins_button_pressed", "coins_button"}};
    case VMOD_MENU_ART_SCROLL_LINE: return {{1930, 22}, {"slider_line"}};
    case VMOD_MENU_ART_SCROLL_THUMB: return {{113, 29}, {"slider"}};
    case VMOD_MENU_ART_MODE_CLASSIC: return {{512, 512}, {"storymode.png", "storymode_select.png", "storymode_select.png"}, true};
    case VMOD_MENU_ART_MODE_HUNTER: return {{512, 512}, {"huntermode.png", "huntermode.png", "huntermode.png"}, true};
    case VMOD_MENU_ART_GEAR_CAP: return {{256, 226}, {"SHOP_GEAR_CAP.png"}, true};
    case VMOD_MENU_ART_GEAR_SHORTS: return {{256, 226}, {"SHOP_GEAR_SHORTS.png"}, true};
    case VMOD_MENU_ART_GEAR_SCARF: return {{256, 226}, {"SHOP_GEAR_SCARF.png"}, true};
    default: return {{636, 198}, action_art};
    }
}

Art control_art(const vmod::MenuControl& control) {
    if (!control.image.empty()) return {{control.image_width, control.image_height}, {}};
    if (control.kind != VMOD_MENU_LABEL && control.artwork == VMOD_MENU_ART_NONE) return menu_art(VMOD_MENU_ART_ACTION);
    if (control.kind == VMOD_MENU_LABEL && control.artwork == VMOD_MENU_ART_DEFAULT) return {};
    return menu_art(control.artwork);
}

Point styled_size(const Layout& frame, const vmod::MenuControl& control, const Art& art) noexcept {
    return {frame.parent_width(control.width) / art.size.x,
            std::max(control.height, 1.0f) * frame.reference_scale() / (art.size.y * frame.scale.y)};
}

float styled_label_width(const Layout& frame, const vmod::MenuControl& control) noexcept {
    const bool centered = !(control.flags & (VMOD_MENU_ALIGN_LEFT | VMOD_MENU_ALIGN_RIGHT));
    const bool action_frame = control.kind != VMOD_MENU_LABEL && (control.artwork == VMOD_MENU_ART_DEFAULT
        || control.artwork == VMOD_MENU_ART_ACTION || control.artwork == VMOD_MENU_ART_MAIN_ACTION);
    return frame.parent_width(control.width * (centered && action_frame ? action_caption_width : 1.f));
}

Point button_scale(const Layout& frame, float width, float height) {
    return {frame.width * width / (636.0f * frame.scale.x), frame.height * height / (198.0f * frame.scale.y)};
}

std::string back_text(Address image) {
    constexpr char key[] = "ctrl_back";
    constexpr auto fallback = "Back";
    const auto localization = menu_bindings.localization.at(image)();
    if (!localization) return fallback;

    OwnedGameString caption(image);
    GameString owned_key{};
    menu_bindings.make_string.at(image)(&owned_key, key, key + sizeof(key) - 1);
    menu_bindings.read_localized_text.at(image)(localization, &caption.value, owned_key);
    const auto [start, end, limit] = caption.value;
    std::array<char, 256> buffer{};
    if (!start || end <= start || end >= limit || end - start > buffer.size()
        || !read(start, buffer.data(), end - start)) return fallback;
    const std::string_view text(buffer.data(), end - start);
    if (text.find_first_not_of(" \t\r\n") == std::string_view::npos
        || text.find('\0') != std::string_view::npos || text == key) return fallback;
    return std::string(text);
}

}

void Menu::clear_widgets() noexcept {
    pressed.store(0);
    restore_stock();
    for (const auto& saved : stock_positions_) {
        position(saved.node, {saved.x, saved.y});
        if (get(saved.node) == image_ + 0x249AB4) scale_native_button(saved.node, {saved.scale_x, saved.scale_y});
        else scale(saved.node, {saved.scale_x, saved.scale_y});
        menu_bindings.release.at(image_)(saved.node);
    }
    stock_positions_.clear();
    navigation_.clear();
    focus_ = 0;
    update_item_ = 0;
    waiting_.clear();
    widgets_.clear();
    edit_.reset();
    page_.reset();
    remove_layer(image_, layer_);
    if (screen_retained_) {
        menu_bindings.release.at(image_)(screen_);
        screen_retained_ = false;
    }
    screen_ = 0;
    parent_ = 0;
}

bool Menu::build(Address screen, std::span<const vmod::Button> buttons) {
    const auto frame = layout(screen, kind_);
    const auto suffix = skin(screen, kind_);
    if (!frame || !suffix || buttons.size() > limit) return false;
    load_atlases(image_, *suffix);
    Font font(image_);
    const auto touch_priority = native_menu_touch_priority + (kind_ == MenuScreen::options ? 1 : 0);
    Layer layer(image_, layer_, touch_priority);
    if (!font.name() || !layer) return false;

    const auto first = kind_ == MenuScreen::main ? get(get(screen + 0x134)) : 0;
    if (kind_ == MenuScreen::main && !first) return false;

    if (first) {
        const auto begin = get(screen + 0x134);
        const auto end = get(screen + 0x138);
        if (!begin || end < begin || (end - begin) % sizeof(Address) || (end - begin) / sizeof(Address) != 5) return false;
        constexpr float side = 88.f, gap = 12.f, inset = 24.f + side / 2;
        const auto unit = frame->reference_scale();
        const auto factor = side * unit / 192.f;
        const Point square_scale{factor / frame->scale.x, factor / frame->scale.y};
        size_t icons = 0;
        const auto next_center = [&] {
            const auto offset = inset + static_cast<float>(icons) * (side + gap);
            return frame->at(1.f - offset * unit / frame->width, 1.f - inset * unit / frame->height);
        };
        for (const auto& button : buttons) {
            if (button.image.empty()) continue;
            const auto item = layer.square_button(next_center(), square_scale, &button);
            if (!item) return false;
            widgets_.push_back({item, 0, 0, 0, button.token, VMOD_MENU_BUTTON, 0, button.label});
            ++icons;
        }
        if (update_phase_ > 0 && update_phase_ != 16) {
            const auto center = next_center();
            update_item_ = layer.square_button(center, square_scale);
            if (!update_item_) return false;
            const bool russian = std::string_view(language().data(), 3) == "rus";
            std::string status;
            if (update_phase_ == 1) status = russian ? "Доступно обновление" : "Update available";
            if (update_phase_ >= 2 && update_phase_ <= 12)
                status = std::to_string((update_phase_ - 2) * 10) + (russian ? "%   Отмена" : "%   Cancel");
            if (update_phase_ == 13) status = russian ? "Проверка…" : "Verifying…";
            if (update_phase_ == 14) status = russian ? "Перезапустить" : "Restart";
            if (update_phase_ == 15) status = russian ? "Ошибка. Повторить" : "Failed. Retry";
            if (update_phase_ == 17) status = russian ? "Обновите установщик" : "New setup required";
            if (update_phase_ == 18) status = russian ? "Версия восстановлена" : "Update rolled back";
            if (!status.empty()) {
                const auto dx = unit / frame->scale.x;
                const auto size = frame->label_scale(29.f);
                const Point origin{center.x - 210.f * dx, center.y};
                Widget caption{};
                caption.text = status;
                caption.label_scale = size;
                caption.label_width = 310.f * dx;
                caption.label_center = std::array{origin.x, origin.y};
                caption.label = layer.label(caption_text(caption.kind, status), font, origin, size, caption.label_width);
                if (!caption.label || !layout_wait(caption, 0)) return false;
            }
        }
        const auto total = 5 + buttons.size() - icons;
        const auto stock = get<Point>(first + menu_bindings.node_scale);
        if (!(stock.x > 0) || !(stock.y > 0) || !std::isfinite(stock.x) || !std::isfinite(stock.y)) return false;
        std::array<Address, 5> captions{};
        for (size_t index = 0; index < captions.size(); ++index) {
            const auto node = get(begin + static_cast<Address>(index * sizeof(Address)));
            if (!node) return false;
            captions[index] = native_caption(image_, frame->parent, get<Point>(node + menu_bindings.node_position));
            if (!captions[index]) return false;
        }
        const auto caption_scale = get<float>(captions.front() + 0x24);
        if (!(caption_scale > 0) || !std::isfinite(caption_scale)) return false;
        const auto step = std::min(frame->height * .102f, frame->height * .49f / static_cast<float>(total - 1));
        const auto shrink = std::min(1.f, step * .84f / (198.f * stock.y * frame->scale.y));
        size_t row = 0;
        size_t added = 0;
        for (size_t native = 0; native <= 5; ++native) {
            while (added < buttons.size() && buttons[added].position == native) {
                const auto& button = buttons[added++];
                if (!button.image.empty()) continue;
                const auto center = frame->at(.5f, .365f + step * static_cast<float>(row++) / frame->height);
                const auto item = layer.button(main_art, *suffix, center, {stock.x * shrink, stock.y * shrink});
                const auto preferred = caption_scale * shrink;
                const auto label = layer.label(button.label, font, center, preferred, 580.f * stock.x * shrink);
                if (!item || !label) return false;
                widgets_.push_back({item, label, preferred, 580.f * stock.x * shrink, button.token, VMOD_MENU_BUTTON, 0, button.label});
                navigation_.push_back(item);
            }
            if (native == 5) break;
            const auto node = get(begin + static_cast<Address>(native * sizeof(Address)));
            if (!node) return false;
            const auto old = get<Point>(node + menu_bindings.node_position);
            const auto caption = captions[native];
            const auto old_caption = get<Point>(caption + menu_bindings.node_position);
            const auto old_scale = get<Point>(node + menu_bindings.node_scale);
            const auto old_caption_scale = get<Point>(caption + menu_bindings.node_scale);
            stock_positions_.push_back({node, old.x, old.y, old_scale.x, old_scale.y});
            menu_bindings.retain.at(image_)(node);
            stock_positions_.push_back({caption, old_caption.x, old_caption.y, old_caption_scale.x, old_caption_scale.y});
            menu_bindings.retain.at(image_)(caption);
            const auto center = frame->at(.5f, .365f + step * static_cast<float>(row++) / frame->height);
            position(node, center);
            position(caption, center);
            scale_native_button(node, {old_scale.x * shrink, old_scale.y * shrink});
            scale(caption, {old_caption_scale.x * shrink, old_caption_scale.y * shrink});
            navigation_.push_back(node);
        }
    } else {
        const auto icon_count = std::ranges::count_if(buttons, [](const auto& button) { return !button.image.empty(); });
        const auto footer = kind_ == MenuScreen::options && icon_count ? options_footer(image_, screen) : std::nullopt;
        if (kind_ == MenuScreen::options && icon_count && !footer) return false;
        size_t icon_index = 0;
        for (size_t index = 0; index < buttons.size(); ++index) {
            const auto& button = buttons[index];
            Point center = frame->at(.5f + .25f * static_cast<float>(index), .90f);
            Point factor = button_scale(*frame, .25f, 64.f * frame->reference_scale() / frame->height);
            Address item{};
            Address label{};
            if (kind_ == MenuScreen::options && !button.image.empty()) {
                center = footer->center;
                center.x -= (icon_count - icon_index++) * 197.f * footer->scale.x;
                item = layer.footer_button(button, center, footer->scale);
            } else {
                item = layer.button(action_art, *suffix, center, factor);
                label = layer.label(button.label, font, center, frame->label_scale(27.f), frame->parent_width(.23f));
            }
            if (!item) return false;
            widgets_.push_back({item, label, 0, 0, button.token, VMOD_MENU_BUTTON, 0, button.label});
        }
        if (footer) hide_child(image_, footer->caption, hidden_nodes_);
    }
    parent_ = frame->parent;
    layout_ = frame->signature();
    if (kind_ == MenuScreen::options) {
        parent_ = get(screen + menu_bindings.stock_submenu);
        const auto factor = get<Point>(parent_ + menu_bindings.node_scale);
        if (!parent_ || !std::isfinite(factor.x) || !std::isfinite(factor.y) || factor.x <= 0 || factor.y <= 0) return false;
        const Point inverse{1.f / factor.x, 1.f / factor.y};
        const auto origin = get<Point>(parent_ + menu_bindings.node_position);
        const auto anchor = get<Point>(parent_ + menu_bindings.node_anchor);
        const auto layer_anchor = get<Point>(layer_ + menu_bindings.node_anchor);
        position(layer_, {(layer_anchor.x - anchor.x) * (inverse.x - 1.f) - origin.x * inverse.x,
                          (layer_anchor.y - anchor.y) * (inverse.y - 1.f) - origin.y * inverse.y});
        scale(layer_, inverse);
    }
    add(parent_, layer_, 40);
    return true;
}

bool Menu::show_page(const vmod::MenuPage& page) {
    const auto frame = layout(screen_, kind_);
    const auto suffix = skin(screen_, kind_);
    if (!frame || !suffix) return false;
    load_atlases(image_, *suffix);
    Font font(image_);
    Layer layer(image_, layer_);
    if (!font.name() || !layer) return false;

    const auto xscale = frame->width / frame->scale.x;
    const auto yscale = frame->height / frame->scale.y;
    layer.sprite("up_line", *suffix, frame->at(.5f, .05f), {xscale / 2048.0f, yscale * .18f / 308.0f}, -1);
    layer.sprite("down_line", *suffix, frame->at(.5f, .95f), {xscale / 2048.0f, yscale * .18f / 323.0f}, -1);
    layer.sprite("title_underline", *suffix, frame->at(.5f, .115f), {xscale * .9f / 2048.0f, yscale * .02f / 54.0f}, 2);
    if (!layer.label(page.title, font, frame->at(.5f, .077f), yscale * .052f / native_label_font_size, xscale * .85f)) return false;

    widgets_.reserve(page.controls.size() + 1);
    for (const auto& control : page.controls) {
        const auto center = frame->at(control.x, control.y);
        const auto actionable = control.kind != VMOD_MENU_LABEL;
        const auto factor = button_scale(*frame, control.width, .062f);
        const auto width = xscale * control.width * (actionable ? action_caption_width : 1.f);
        const auto text_scale = yscale * (actionable ? .029f : .031f) / native_label_font_size;
        const auto item = actionable ? layer.button(action_art, *suffix, center, factor) : 0;
        const auto label = layer.label(control.text, font, center, text_scale, width);
        if (!label || (actionable && !item)) return false;
        widgets_.push_back({item, label, text_scale, width, 0, control.kind, control.action, control.text});
    }

    const auto text = back_text(image_);
    const auto center = frame->at(.10f, .947f);
    const auto factor = button_scale(*frame, .14f, .071f);
    const auto text_scale = yscale * .029f / native_label_font_size;
    const auto width = xscale * .12f;
    const auto item = layer.button(action_art, *suffix, center, factor);
    const auto label = layer.label(text, font, center, text_scale, width);
    if (!item || !label) return false;
    widgets_.push_back({item, label, text_scale, width, 0, VMOD_MENU_BUTTON, 0, text});

    parent_ = frame->parent;
    layout_ = frame->signature();
    add(parent_, layer_, 40);
    if (!hide_stock()) return false;
    page_ = page;
    return true;
}

bool Menu::show_styled_page(const vmod::MenuPage& page) {
    const auto frame = layout(screen_, kind_);
    const auto suffix = skin(screen_, kind_);
    if (!frame || !suffix) return false;
    load_atlases(image_, *suffix);
    Font font(image_);
    Layer layer(image_, layer_);
    if (!font.name() || !layer) return false;
    const bool main_background = (page.flags & VMOD_MENU_MAIN_BACKGROUND) != 0;
    if (main_background && (kind_ != MenuScreen::main || !layer.dim(*frame))) return false;
    const auto unit = frame->reference_scale();
    const auto decoration = [&](const char* name, Point center, Point dimensions, Point natural, int order) {
        return layer.sprite(name, *suffix, frame->at(center.x, center.y),
            {dimensions.x / (natural.x * frame->scale.x), dimensions.y / (natural.y * frame->scale.y)}, order) != 0;
    };
    const auto heading = [&](const std::string& text, Point center, float width, float size) {
        return layer.label(text, font, frame->at(center.x, center.y), frame->label_scale(size), frame->parent_width(width)) != 0;
    };
    if (page.flags & VMOD_MENU_LEGACY_FRAME) {
        if (!decoration("up_line", {.5f, .098f}, {frame->width, frame->height * .196f}, {2048, 308}, -1)
            || !decoration("down_line", {.5f, .899f}, {frame->width, frame->height * .202f}, {2048, 323}, -1)
            || !decoration("title_underline", {.5f, .287f}, {frame->width * .75f, 27.f * unit}, {2048, 54}, 2)
            || !heading(page.title, {.5f, .248f}, .76f, 48.f)) return false;
        vmod_menu_surface current{};
        if (surface(current) == VMOD_OK && current.has_balance) {
            if (!decoration("InfoPlate_BG", {.775f, .1f}, {frame->width * .45f, frame->height * .085f}, {928, 100}, 2)
                || !decoration("InfoPlate_star_btn", {.615f, .1f}, {47.f * unit, 47.f * unit}, {73, 73}, 2)
                || !decoration("InfoPlate_money_btn", {.735f, .1f}, {47.f * unit, 47.f * unit}, {73, 73}, 2)
                || !heading(std::to_string(current.stars), {.675f, .1f}, .077f, 35.f)
                || !heading(std::to_string(current.coins), {.798f, .1f}, .082f, 35.f)) return false;
        }
    }

    widgets_.reserve(page.controls.size() + 1);
    for (const auto& control : page.controls) {
        auto art = control_art(control);
        const auto center = frame->at(control.x, control.y);
        const auto factor = styled_size(*frame, control, art);
        Widget widget{};
        widget.kind = control.kind;
        widget.action = control.action;
        widget.text = control.text;
        widget.flags = control.flags;
        const auto clickable = control.kind != VMOD_MENU_LABEL;
        if (control.artwork == VMOD_MENU_ART_PLAYERS && !clickable) {
            widget.decoration = layer.population(center, factor);
            if (!widget.decoration) return false;
        } else if (!control.image.empty()) {
            const MenuArtTexture artwork(image_, control.image, control.image_width, control.image_height);
            if (clickable) {
                widget.item = layer.art_button(artwork, center, factor, widget.images);
                if (!widget.item) return false;
            } else {
                widget.decoration = layer.art_sprite(artwork, center, factor, 2);
            }
        } else if (clickable) {
            for (auto& part : art.parts) if (!part) part = art.parts.front();
            if (!art.parts.front()) return false;
            widget.item = layer.button(art.parts, *suffix, center, factor, art.file, &widget.images);
            if (!widget.item) return false;
        } else if (art.parts.front()) {
            widget.decoration = layer.sprite(art.parts.front(), *suffix, center, factor, 2, art.file);
            if (!widget.decoration) return false;
        }
        if (control.font_size > 0) {
            widget.label_scale = frame->label_scale(control.font_size);
            widget.label_width = styled_label_width(*frame, control);
            widget.label = layer.label(caption_text(control.kind, control.text), font, center, widget.label_scale, widget.label_width);
            if (!widget.label) return false;
        }
        if (!layout_widget(widget, control)) return false;
        widgets_.push_back(std::move(widget));
    }
    if (!(page.flags & VMOD_MENU_NO_BACK)) {
        const auto art = menu_art(VMOD_MENU_ART_BACK);
        const auto text = back_text(image_);
        const auto point = frame->at(.085f, .9f);
        const auto item = layer.button(art.parts, *suffix, point,
            {80.f * unit / (art.size.x * frame->scale.x), 80.f * unit / (art.size.y * frame->scale.y)});
        const auto text_scale = frame->label_scale(27.f);
        const auto width = frame->parent_width(.2f);
        const auto label = layer.label(text, font, frame->at(.22f, .9f), text_scale, width);
        if (!item || !label) return false;
        widgets_.push_back({item, label, text_scale, width, 0, VMOD_MENU_BUTTON, 0, text});
    }
    parent_ = frame->parent;
    layout_ = frame->signature();
    add(parent_, layer_, 40);
    if (!hide_stock(main_background)) return false;
    page_ = page;
    return true;
}

bool Menu::layout_widget(Widget& widget, const vmod::MenuControl& control) {
    widget.flags = control.flags;
    const auto frame = layout(screen_, kind_);
    if (!frame) return false;
    const auto art = control_art(control);
    const auto center = frame->at(control.x, control.y);
    const auto factor = styled_size(*frame, control, art);
    const auto rgba = control.artwork == VMOD_MENU_ART_NONE && widget.item ? 0xFFFFFF00u : control.rgba;
    if (widget.item) {
        position(widget.item, center);
        scale(widget.item, factor);
        for (const auto image : widget.images) tint(image, rgba);
        menu_bindings.set_item_enabled.of(widget.item)(widget.item, widget_enabled(widget));
    }
    if (widget.decoration) {
        position(widget.decoration, center);
        scale(widget.decoration, factor);
        tint(widget.decoration, control.rgba);
    }
    if (widget.label) {
        widget.label_scale = frame->label_scale(control.font_size);
        widget.label_width = styled_label_width(*frame, control);
        widget.label_center = std::array{center.x, center.y};
        tint(widget.label, control.rgba);
        if (!layout_wait(widget, control.rgba)) return false;
    }
    return true;
}

bool Menu::layout_wait(Widget& widget, uint32_t color) {
    if (!waiting_text(widget.kind, widget.text)) {
        if (widget.waiting_index) {
            auto& dots = waiting_[*widget.waiting_index];
            dots.visible = false;
            for (auto node : dots.nodes) *reinterpret_cast<uint8_t*>(node + menu_bindings.node_visible) = 0;
        }
        place_widget_label(widget);
        return true;
    }

    if (!widget.waiting_index) {
        Font font(image_);
        if (!font.name()) return false;
        widget.waiting_index = waiting_.size();
        auto& dots = waiting_.emplace_back();
        for (auto& node : dots.nodes) {
            node = menu_bindings.create_label.at(image_)(".", font.name(), native_label_font_size);
            if (!node) return false;
            add(layer_, node, 40);
        }
    }
    auto& dots = waiting_[*widget.waiting_index];
    if (!dots.visible) dots.start_ms = now_ms_;
    dots.visible = true;
    const bool standalone = widget.text.size() == waiting::suffix.size();
    const auto width = standalone ? 0.f : get<float>(widget.label + menu_bindings.node_size);
    const auto advance = waiting::spacing(native_label_font_size);
    const auto natural = width + waiting::count * advance;
    const auto factor = std::min(widget.label_scale, widget.label_width / natural);
    const auto [x, y] = *widget.label_center;
    const float align = widget.flags & VMOD_MENU_ALIGN_LEFT ? -1.f : widget.flags & VMOD_MENU_ALIGN_RIGHT ? 1.f : 0.f;
    const auto left = x + align * (widget.label_width - natural * factor) * .5f - natural * factor * .5f;
    scale(widget.label, {factor, factor});
    position(widget.label, {left + width * factor * .5f, y});
    dots.spacing = advance * factor;
    dots.first_x = left + width * factor + (standalone ? dots.spacing * .5f : 0.f);
    dots.baseline = y;
    dots.height = waiting::height(native_label_font_size * factor);
    for (unsigned i = 0; i < waiting::count; ++i) {
        const auto node = dots.nodes[i];
        *reinterpret_cast<uint8_t*>(node + menu_bindings.node_visible) = 1;
        tint(node, color);
        scale(node, {factor, factor});
        position(node, {dots.first_x + i * dots.spacing, y + dots.height * waiting::lift(now_ms_ - dots.start_ms, i)});
    }
    return true;
}

bool Menu::update_labels(const vmod::MenuPage& page) {
    if (page.title != page_->title || page.styled != page_->styled || page.flags != page_->flags
        || page.callback != page_->callback || page.userdata != page_->userdata
        || !std::ranges::equal(page.controls, page_->controls,
            [&](const auto& a, const auto& b) {
                if (a.kind != b.kind || a.action != b.action || a.image != b.image) return false;
                if (page.styled) return a.artwork == b.artwork && (a.font_size > 0) == (b.font_size > 0);
                return a.x == b.x && a.y == b.y && a.width == b.width;
            })) return false;
    for (size_t index = 0; index < page.controls.size(); ++index) {
        auto& widget = widgets_[index];
        if (widget.text == page.controls[index].text) {
            if (page.styled && !layout_widget(widget, page.controls[index])) return false;
            continue;
        }
        widget.text = page.controls[index].text;
        if (!edit_ || edit_->widget != index) write_label(widget, page.styled ? caption_text(widget.kind, widget.text) : widget.text);
        if (page.styled && !layout_widget(widget, page.controls[index])) return false;
    }
    page_ = page;
    return true;
}

void Menu::place_widget_label(const Widget& widget) {
    const auto rendered = fit_label(widget.label, widget.label_scale, widget.label_width);
    if (!widget.label_center) return;
    const auto [x, y] = *widget.label_center;
    const auto padding = (widget.label_width - rendered) * .5f;
    auto aligned = x;
    if (widget.flags & VMOD_MENU_ALIGN_LEFT) aligned -= padding;
    if (widget.flags & VMOD_MENU_ALIGN_RIGHT) aligned += padding;
    position(widget.label, {aligned, y});
}

void Menu::write_label(const Widget& widget, const std::string& text) {
    if (!widget.label) return;
    menu_bindings.set_label_text.at(image_)(widget.label + menu_bindings.label_text_protocol, text.empty() ? " " : text.c_str());
    place_widget_label(widget);
}

}