#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "ui/game_menu.hpp"
#include <vmod/binding_label.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>

#define CHECK(expression) do { if (!(expression)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::abort(); } } while (false)

using namespace vector_platform::game;

namespace {

struct Point { float x, y; };
struct Range { Address begin, end, limit; };
struct Children { Address count, capacity, items; };
struct Node {
    std::array<unsigned char, 0x300> bytes{};
    std::array<unsigned char, 0x20> holder{};
    Children array{};
    std::vector<Address> children;
    Address sprite{};
    Address texture{};
    std::array<uint8_t, 3> color{255, 255, 255};
    Address click{};
    Address click_target{};
    std::array<Address, 3> states{};
    std::string text;
    int references = 0;
    bool alive = true;
};

Address image{};
bool fail_sprite{};
bool fail_label{};
bool fail_png_decode{};
bool fail_png_upload{};
unsigned png_uploads{};
std::vector<int> decoded_png_sizes;
uint32_t expected_texture_format{};
std::map<Address, std::unique_ptr<Node>> nodes;
std::vector<Address> created_items;
std::vector<Address> created_labels;
std::string localized_back;
unsigned native_strings{};

template<class Value> void put(Address address, Value value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

void refresh(Address address) {
    auto& node = *nodes.at(address);
    node.array = {node.children.size(), node.children.size(), reinterpret_cast<Address>(node.children.data())};
}

Address make() {
    auto node = std::make_unique<Node>();
    const auto address = reinterpret_cast<Address>(node->bytes.data());
    put(address, image + 0x2D0000);
    put(address + 0xA8, reinterpret_cast<Address>(node->holder.data()));
    put(reinterpret_cast<Address>(node->holder.data()) + 0x14, reinterpret_cast<Address>(&node->array));
    put(address + 0x20, Point{1, 1});
    put(address + 0x4C, Point{100, 60});
    put(address + 0xE8, image + 0x2D1000);
    put<uint8_t>(address + 0xD3, 1);
    nodes.emplace(address, std::move(node));
    return address;
}

void __fastcall retain_node(Address address, Address) {
    auto& node = *nodes.at(address);
    CHECK(node.alive);
    ++node.references;
}

void __fastcall release_node(Address address, Address) {
    auto& node = *nodes.at(address);
    CHECK(node.alive && node.references > 0);
    if (--node.references) return;
    node.alive = false;
    for (const auto child : node.children) {
        put<Address>(child + 0xAC, 0);
        release_node(child, 0);
    }
    node.children.clear();
    if (node.texture) release_node(node.texture, 0);
    refresh(address);
}

void __fastcall add_node(Address parent, Address, Address child, int draw_order) {
    CHECK(nodes.at(parent)->alive);
    retain_node(child, 0);
    nodes.at(parent)->children.push_back(child);
    put(child + 0xAC, parent);
    put(child + 0xA4, draw_order);
    refresh(parent);
}

void __fastcall remove_node(Address address, Address, bool) {
    const auto parent = get(address + 0xAC);
    CHECK(parent && nodes.at(parent)->alive);
    std::erase(nodes.at(parent)->children, address);
    refresh(parent);
    put<Address>(address + 0xAC, 0);
    release_node(address, 0);
}

void __fastcall position_node(Address address, Address, const Point* point) {
    const auto& node = *nodes.at(address);
    CHECK(node.alive);
    if (node.sprite) CHECK(nodes.at(node.sprite)->alive);
    put(address + 0x2C, *point);
}
void __fastcall anchor_node(Address address, Address, const Point* point) {
    put(address + 0x3C, *point);
}
void __fastcall scale_node_x(Address address, Address, float value) {
    put(address + 0x20, value);
    if (const auto sprite = nodes.at(address)->sprite) put(sprite + 0x20, value);
}
void __fastcall scale_node_y(Address address, Address, float value) {
    put(address + 0x24, value);
}
void __fastcall scale_node_uniform(Address address, Address, float value) {
    put(address + 0x20, Point{value, value});
    if (const auto sprite = nodes.at(address)->sprite) put(sprite + 0x20, Point{value, value});
}
Address __cdecl create_node() { return make(); }
Address __cdecl create_dim(const uint8_t* rgba) {
    CHECK(rgba[0] == 0 && rgba[1] == 0 && rgba[2] == 0 && rgba[3] == 120);
    return make();
}
Address __cdecl create_menu() {
    const auto menu = make();
    put<int>(menu + 0x100, -128);
    return menu;
}
void __fastcall set_touch_priority(Address menu, Address, int priority) {
    CHECK(get(menu + 0xAC) == 0);
    put(menu + 0x100, priority);
}
Address __cdecl create_sprite(const char*) { return fail_sprite ? 0 : make(); }
Address __cdecl allocate_image(size_t) {
    const auto node = make();
    retain_node(node, 0);
    return node;
}
Address __fastcall initialize_image(Address node, Address) { return node; }
bool __fastcall decode_png(Address, Address, const uint8_t* bytes, int size, int, int, int, int) {
    CHECK(size >= 8 && bytes[0] == 137 && bytes[1] == 80);
    decoded_png_sizes.push_back(size);
    return !fail_png_decode;
}
bool __fastcall upload_png(Address texture, Address, Address png) {
    CHECK(nodes.at(png)->alive && get<uint32_t>(image + 0x2E1D90) == expected_texture_format);
    ++png_uploads;
    if (fail_png_upload) release_node(texture, 0);
    return !fail_png_upload;
}
Address __cdecl sprite_from_texture(Address texture) {
    CHECK(nodes.at(texture)->alive && nodes.at(texture)->references > 0);
    const auto sprite = make();
    nodes.at(sprite)->texture = texture;
    retain_node(texture, 0);
    return sprite;
}
void __fastcall tint_node(Address protocol, Address, const uint8_t* color) {
    std::copy_n(color, 3, nodes.at(protocol - 0xE8)->color.begin());
}
void __fastcall opacity_node(Address, Address, uint8_t) {}
void __fastcall native_fade_opacity(Address protocol, Address, uint8_t value) {
    put<uint8_t>(protocol + 0x68, value);
}
Address __fastcall native_fade_child(Address transition, Address, int tag) {
    CHECK(static_cast<uint32_t>(tag) == 0xFADEFADE);
    const auto& children = nodes.at(transition)->children;
    return children.empty() ? 0 : children.front();
}
Address __cdecl create_item(Address normal, Address selected, Address disabled, Address click, uint32_t, Address target) {
    const auto item = make();
    nodes.at(item)->states = {normal, selected, disabled};
    nodes.at(item)->click = click;
    nodes.at(item)->click_target = target;
    created_items.push_back(item);
    return item;
}
void set_label(Address label, const char* text) {
    nodes.at(label)->text = text;
    put(label + 0x4C, Point{12.f * static_cast<float>(std::strlen(text)), 60.f});
}
Address __cdecl create_label(const char* text, const char*, float) {
    if (fail_label) return 0;
    const auto label = make();
    set_label(label, text);
    if (std::string_view(text) == ".") put(label + 0x4C, Point{32.f, 60.f});
    created_labels.push_back(label);
    return label;
}
void __fastcall change_label(Address protocol, Address, const char* text) { set_label(protocol - 0x1B0, text); }
void __fastcall set_item_enabled(Address item, Address, bool enabled) { put(item + 0x200, enabled); }
Address __cdecl localization() { return image; }
Address __cdecl atlas_cache() { return 0; }
char font_name[] = "test-font";
char skin_name[] = "test";
void __fastcall read_font(Address, Address, Range* range) {
    const auto begin = reinterpret_cast<Address>(font_name);
    *range = {begin, begin + std::strlen(font_name), begin + sizeof(font_name)};
}
void __fastcall make_string(Range* output, Address, const char* begin, const char* end) {
    const std::string_view value(begin, end);
    auto* text = new char[value.size() + 1]{};
    std::memcpy(text, value.data(), value.size());
    const auto start = reinterpret_cast<Address>(text);
    *output = {start, start + value.size(), start + value.size() + 1};
    ++native_strings;
}
void __cdecl free_string(Address start) {
    if (start == reinterpret_cast<Address>(font_name)) return;
    CHECK(native_strings > 0);
    --native_strings;
    delete[] reinterpret_cast<char*>(start);
}
Range* __fastcall read_localized_text(Address instance, Address, Range* output, Range key) {
    CHECK(instance == image && std::string_view(reinterpret_cast<const char*>(key.begin)) == "ctrl_back");
    free_string(key.begin);
    make_string(output, 0, localized_back.data(), localized_back.data() + localized_back.size());
    return output;
}

template<class Function> void jump(Address offset, Function function) {
    put<uint8_t>(image + offset, 0xE9);
    put<Address>(image + offset + 1, reinterpret_cast<Address>(function) - (image + offset + 5));
}

void install() {
    const auto table = image + 0x2D0000;
    put(table + 0xA4, reinterpret_cast<Address>(&add_node));
    put(image + 0x248E04 + 0xA4, reinterpret_cast<Address>(&add_node));
    put(table + 0x3C, reinterpret_cast<Address>(&position_node));
    put(table + 0x54, reinterpret_cast<Address>(&anchor_node));
    put(table + 0x178, reinterpret_cast<Address>(&set_touch_priority));
    put(table + 0x170, reinterpret_cast<Address>(&set_item_enabled));
    put(table + 0x24, reinterpret_cast<Address>(&scale_node_x));
    put(table + 0x2C, reinterpret_cast<Address>(&scale_node_y));
    put(table + 0x34, reinterpret_cast<Address>(&scale_node_uniform));
    put(image + 0x249AB4 + 0x24, reinterpret_cast<Address>(&scale_node_x));
    put(image + 0x249AB4 + 0x2C, reinterpret_cast<Address>(&scale_node_y));
    put(image + 0x249AB4 + 0x34, reinterpret_cast<Address>(&scale_node_uniform));
    put(image + 0x249AB4 + 0x3C, reinterpret_cast<Address>(&position_node));
    put(image + 0x248BAC + 0x3C, reinterpret_cast<Address>(&position_node));
    put(image + 0x2D1000, reinterpret_cast<Address>(&tint_node));
    put(image + 0x2D1000 + 0xC, reinterpret_cast<Address>(&opacity_node));
    put(image + 0x248BAC + 0x24, reinterpret_cast<Address>(&scale_node_x));
    put(image + 0x248BAC + 0x2C, reinterpret_cast<Address>(&scale_node_y));
    put(image + 0x248BAC + 0x34, reinterpret_cast<Address>(&scale_node_uniform));
    jump(0x38310, retain_node);
    jump(0x36820, native_fade_child);
    jump(0x38300, release_node);
    jump(0x372D0, remove_node);
    jump(0x32C30, create_node);
    jump(0x32CD0, create_dim);
    jump(0x33950, create_menu);
    jump(0x3BFB0, create_sprite);
    jump(0x1E92A0, allocate_image);
    jump(0x2A3D0, initialize_image);
    jump(0x2D080, decode_png);
    jump(0x42120, initialize_image);
    jump(0x42920, upload_png);
    jump(0x3BFD0, sprite_from_texture);
    jump(0x34450, create_item);
    jump(0x32130, create_label);
    jump(0x325A0, change_label);
    jump(0x75030, localization);
    jump(0x755F0, read_font);
    jump(0x1240, make_string);
    jump(0x75A10, read_localized_text);
    jump(0x1ED3C0, free_string);
    jump(0x40BB0, atlas_cache);
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(image), 0x300000);
}

struct MainMenu {
    Address screen = make();
    Address parent = make();
    std::array<Address, 5> stock{};
    std::array<Address, 5> captions{};

    MainMenu() {
        retain_node(screen, 0);
        add_node(screen, 0, parent, 0);
        put(screen + 0x118, parent);
        put(screen + 0x124, Point{1360, 768});
        const auto suffix = reinterpret_cast<Address>(skin_name);
        put(screen + 0x160, Range{suffix, suffix + std::strlen(skin_name), suffix + sizeof(skin_name)});
        for (size_t index = 0; index < stock.size(); ++index) {
            const auto sprite = make();
            stock[index] = make();
            put(stock[index], image + 0x249AB4);
            nodes.at(stock[index])->sprite = sprite;
            put(stock[index] + 0xF8, sprite);
            add_node(parent, 0, sprite, 0);
            add_node(parent, 0, stock[index], 0);
            put(stock[index] + 0x2C, Point{320.f, 430.f - 100.f * index});
            captions[index] = make();
            put(captions[index], image + 0x248BAC);
            put(captions[index] + 0x2C, get<Point>(stock[index] + 0x2C));
            add_node(parent, 0, captions[index], 5);
        }
        const auto begin = reinterpret_cast<Address>(stock.data());
        put(screen + 0x134, Range{begin, begin + sizeof(stock), begin + sizeof(stock)});
    }

    void restored() const {
        for (size_t index = 0; index < stock.size(); ++index) {
            const auto point = get<Point>(stock[index] + 0x2C);
            CHECK(point.x == 320.f && point.y == 430.f - 100.f * index);
            const auto caption = get<Point>(captions[index] + 0x2C);
            CHECK(caption.x == point.x && caption.y == point.y);
        }
    }

    void captions_follow_buttons() const {
        for (size_t index = 0; index < stock.size(); ++index) {
            const auto button = get<Point>(stock[index] + 0x2C);
            const auto caption = get<Point>(captions[index] + 0x2C);
            CHECK(caption.x == button.x && caption.y == button.y);
        }
    }
};

const std::array buttons{vmod::Button{1, "Multiplayer", 5}};

void press_item(Address item) {
    const auto& node = *nodes.at(item);
    reinterpret_cast<void (__fastcall*)(Address, Address, Address)>(node.click)(node.click_target, 0, item);
}

void default_back_uses_stock_text_and_retains_the_native_action() {
    for (const bool styled : {false, true}) {
        for (const std::string_view stock : {"Takaisin", " ", "ctrl_back"}) {
            MainMenu native;
            const auto item_count = created_items.size();
            localized_back = stock;
            {
                Menu menu(image);
                vmod::MenuPage page{"Options", {}, nullptr, nullptr};
                page.styled = styled;
                menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
                CHECK(native_strings == 0);
                CHECK(created_items.size() == item_count + 1);
                CHECK(nodes.at(created_labels.back())->text == (stock == "Takaisin" ? stock : "Back"));
                press_item(created_items.back());
                const auto click = menu.consume_click().action;
                CHECK(click && !click->token && !click->action);
                const auto escape = menu.key(27);
                CHECK(escape && !escape->token && !escape->action);
            }
            release_node(native.screen, 0);
        }
    }
    localized_back.clear();
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void translated_text_fits_and_realigns_without_moving_the_action() {
    MainMenu native;
    put(native.screen + 0x124, Point{960, 720});
    put(native.parent + 0x20, Point{1.25f, .9f});
    {
        Menu menu(image);
        vmod::MenuPage page{"Options", {}, nullptr, nullptr};
        page.styled = true;
        page.flags = VMOD_MENU_NO_BACK;
        vmod::MenuControl edit{};
        edit.kind = VMOD_MENU_EDIT;
        edit.action = 42;
        edit.x = edit.y = .5f;
        edit.width = .16f;
        edit.height = 58.f;
        edit.font_size = 32.f;
        edit.flags = VMOD_MENU_ALIGN_LEFT | VMOD_MENU_PRIMARY;
        edit.text = "Ändern";
        page.controls.push_back(edit);
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
        const auto item = created_items.back();
        const auto label = created_labels.back();
        const auto center = get<Point>(item + 0x2C);
        const auto hit_scale = get<Point>(item + 0x20);
        const auto width = 960.f * edit.width / 1.25f;
        const auto close_to = [](float a, float b) { return std::abs(a - b) < .001f; };
        const auto rendered = [&] { return get<float>(label + 0x4C) * get<float>(label + 0x20); };
        const auto left_aligned = [&] {
            return close_to(get<float>(label + 0x2C) - rendered() * .5f, center.x - width * .5f);
        };
        const auto right_aligned = [&] {
            return close_to(get<float>(label + 0x2C) + rendered() * .5f, center.x + width * .5f);
        };
        CHECK(left_aligned() && close_to(hit_scale.x * 636.f, width));
        const auto primary = menu.key(L'\r');
        CHECK(primary && primary->action == edit.action);
        press_item(item);
        CHECK(!menu.consume_click().action && menu.editing() && left_aligned());
        for (const auto letter : std::wstring(100, L'ä')) menu.key(letter);
        CHECK(left_aligned() && close_to(rendered(), width));
        CHECK(!menu.key(27) && !menu.editing() && left_aligned());
        CHECK(nodes.at(label)->text == edit.text && rendered() < width);

        page.controls.front().text = "Bearbeiten Sie den vollständigen Namen aus den gespeicherten Einstellungen";
        page.controls.front().flags = VMOD_MENU_ALIGN_RIGHT | VMOD_MENU_PRIMARY;
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 2, page);
        CHECK(created_items.back() == item && created_labels.back() == label);
        CHECK(right_aligned() && close_to(rendered(), width));
        CHECK(get<Point>(item + 0x2C).x == center.x && get<Point>(item + 0x20).x == hit_scale.x);
        press_item(item);
        CHECK(!menu.consume_click().action && menu.editing());
        menu.key(L'Q');
        CHECK(right_aligned() && rendered() < width);
        const auto entered = menu.key(L'\r');
        CHECK(entered && entered->action == edit.action && entered->text == "Q");
        CHECK(right_aligned() && close_to(rendered(), width));

        page.controls.front().flags = VMOD_MENU_PRIMARY;
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 3, page);
        CHECK(close_to(get<float>(label + 0x2C), center.x) && close_to(rendered(), width * .86f));
        CHECK(get<float>(item + 0x20) == hit_scale.x);
    }
    release_node(native.screen, 0);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void clicking_submit_delivers_the_draft_before_the_action() {
    MainMenu native;
    {
        Menu menu(image);
        vmod::MenuPage page{"Join", {}, nullptr, nullptr};
        page.styled = true;
        page.flags = VMOD_MENU_NO_BACK | VMOD_MENU_CUSTOM_BACK | VMOD_MENU_COMMIT_EDIT_ON_CLICK;
        vmod::MenuControl edit{};
        edit.kind = VMOD_MENU_EDIT;
        edit.action = 11;
        edit.text = "Old code";
        edit.x = edit.y = .5f;
        edit.width = .3f;
        edit.height = 58.f;
        edit.font_size = 32.f;
        auto submit = edit;
        submit.kind = VMOD_MENU_BUTTON;
        submit.action = 12;
        submit.y = .7f;
        submit.text = "Join";
        submit.flags = VMOD_MENU_DISABLED | VMOD_MENU_ACCEPTS_DRAFT;
        page.controls = {edit, submit};
        const auto first = created_items.size();
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
        const auto field = created_items[first];
        const auto button = created_items[first + 1];
        CHECK(!get<bool>(button + 0x200));
        press_item(field);
        menu.consume_click();
        CHECK(menu.editing() && get<bool>(button + 0x200));
        menu.key(L'\u042F');
        press_item(button);
        const auto click = menu.consume_click();
        CHECK(click.edit && click.edit->action == 11 && click.edit->text == "\xD0\xAF");
        CHECK(click.action && click.action->action == 12 && !menu.editing());
        CHECK(!get<bool>(button + 0x200));
        press_item(field);
        menu.consume_click();
        menu.key(L'X');
        menu.key(0xDC00);
        menu.key(0xD83D);
        menu.key(0xDE80);
        menu.key(0xD83D);
        const auto emoji = menu.key(L'\r');
        CHECK(emoji && emoji->text == "X\xF0\x9F\x9A\x80");
        CHECK(!vmod::windows::utf16("\xc0\x80"));
        CHECK(!vmod::windows::utf8(std::wstring(1, 0xD800)));
        CHECK(vmod::windows::utf16("")->empty());
        press_item(field);
        menu.consume_click();
        menu.key(L'X');
        CHECK(!menu.key(27) && !menu.editing() && !get<bool>(button + 0x200));
        const auto back = menu.key(27);
        CHECK(back && back->action == VMOD_MENU_BACK);
    }
    release_node(native.screen, 0);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void native_button_artwork_tracks_hit_bounds_across_resolutions() {
    const std::array resolutions{Point{800, 600}, Point{1024, 768}, Point{1152, 864}, Point{1280, 720},
        Point{1280, 768}, Point{1280, 800}, Point{1280, 960}, Point{1280, 1024}, Point{1360, 768},
        Point{1366, 768}, Point{1440, 900}, Point{1600, 900}, Point{1600, 1200}, Point{1680, 1050},
        Point{1920, 1080}, Point{1920, 1200}};
    for (const auto resolution : resolutions) {
        MainMenu native;
        put(native.screen + 0x124, resolution);
        {
            Menu menu(image);
            menu.synchronize(native.screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
            for (const auto item : native.stock) {
                const auto drawn = get<Point>(nodes.at(item)->sprite + 0x20);
                const auto interactive = get<Point>(item + 0x20);
                CHECK(drawn.x == interactive.x && drawn.y == interactive.y);
                CHECK(198 * drawn.y < resolution.y * .49f / 5);
            }
        }
        for (const auto item : native.stock) {
            CHECK(get<float>(nodes.at(item)->sprite + 0x24) == 1);
        }
        release_node(native.screen, 0);
    }
}

void unprepared_reveal_uses_the_native_cover_without_owning_it() {
    const auto transition = make();
    const auto overlay = make();
    retain_node(transition, 0);
    add_node(transition, 0, overlay, 2);
    const auto protocol = image + 0x2D2000;
    put(protocol + 0xC, reinterpret_cast<Address>(&native_fade_opacity));
    put(overlay + 0x108, protocol);
    put<uint8_t>(overlay + 0x170, 246);
    Menu menu(image);
    CHECK(!menu.cover_native_reveal(transition));
    put(transition, image + 0x24AC04);
    CHECK(!menu.cover_native_reveal(transition));
    CHECK(get<uint8_t>(overlay + 0x170) == 246);
    put(overlay, image + 0x248FE4);
    CHECK(menu.cover_native_reveal(transition));
    CHECK(get<uint8_t>(overlay + 0x170) == 255);
    CHECK(nodes.at(transition)->references == 1 && nodes.at(overlay)->references == 1);
    native_fade_opacity(overlay + 0x108, 0, 220);
    menu.clear();
    CHECK(get<uint8_t>(overlay + 0x170) == 220);
    release_node(transition, 0);
    CHECK(!nodes.at(overlay)->alive);
}

void update_press_and_verification_keep_their_layout() {
    MainMenu native;
    Menu menu(image);
    const auto first_item = created_items.size();
    const auto offer = created_labels.size();
    menu.update_phase(1, 0);
    menu.synchronize(native.screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
    CHECK(nodes.at(created_labels.at(offer))->text == "Update available");
    const auto item = created_items.at(first_item);
    const auto [normal, pressed, inactive] = nodes.at(item)->states;
    const auto [r, g, b] = nodes.at(pressed)->color;
    CHECK(r == g && g == b && r < 255);
    CHECK(get<float>(pressed + 0x20) < get<float>(normal + 0x20));
    CHECK(get<float>(item + 0x20) == get<float>(normal + 0x20));
    press_item(item);
    const auto click = menu.consume_click();
    CHECK(click.action && click.action->update && !menu.consume_click().action);

    const auto first = created_labels.size();
    menu.update_phase(13, 1000);
    menu.synchronize(native.screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
    const auto caption = created_labels.at(first);
    CHECK(nodes.at(caption)->text == "Verifying");
    const auto origin = get<Point>(caption + 0x2C);
    const auto count = created_labels.size();
    const auto uploads = png_uploads;
    for (size_t i = 0; i < 3; ++i) {
        const auto dot = created_labels.at(first + 1 + i);
        CHECK(nodes.at(dot)->text == ".");
        CHECK(get<float>(dot + 0x20) == get<float>(caption + 0x20));
        const auto base = get<Point>(dot + 0x2C);
        CHECK(base.x > get<Point>(created_labels.at(first + i) + 0x2C).x);
        menu.update_phase(13, 1210 + i * 145);
        const auto top = get<Point>(dot + 0x2C);
        CHECK(top.x == base.x && top.y > origin.y);
        if (!i) CHECK(get<Point>(created_labels.at(first + 3) + 0x2C).y == origin.y);
    }
    menu.update_phase(13, 2050);
    for (size_t i = 1; i <= 3; ++i) CHECK(get<Point>(created_labels.at(first + i) + 0x2C).y == origin.y);
    CHECK(menu.matches(native.screen, vmod::MenuScreen::main, 1, 0));
    CHECK(get<Point>(caption + 0x2C).x == origin.x && get<Point>(caption + 0x2C).y == origin.y);
    CHECK(created_labels.size() == count && png_uploads == uploads);
    menu.clear();
    menu.update_phase(13, 2260);
    CHECK(!nodes.at(created_labels.at(first + 1))->alive);
    native.restored();
    release_node(native.screen, 0);
}

void styled_waits_animate_without_resubmitting_the_page() {
    MainMenu native;
    Menu menu(image);
    vmod::MenuPage page{"Multiplayer", {}, nullptr, nullptr};
    page.styled = true;
    page.flags = VMOD_MENU_NO_BACK;
    vmod::MenuControl heading{};
    heading.kind = VMOD_MENU_LABEL;
    heading.text = "Servers";
    heading.x = heading.y = .5f;
    heading.width = .6f;
    heading.font_size = 30;
    heading.flags = VMOD_MENU_ALIGN_LEFT;
    heading.rgba = 0xb5deefff;
    page.controls.push_back(heading);
    auto capture = heading;
    capture.kind = VMOD_MENU_BUTTON;
    capture.action = 5;
    capture.flags = 0;
    capture.height = 52.f;
    capture.artwork = VMOD_MENU_ART_ACTION;
    capture.text = "...";
    page.controls.push_back(capture);
    auto edit = capture;
    edit.action = 6;
    edit.kind = VMOD_MENU_EDIT;
    edit.text = "Keep…";
    page.controls.push_back(edit);
    const auto first = created_labels.size();
    uint64_t revision = 0;
    const auto sync = [&] {
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, ++revision, page);
    };
    menu.update_phase(0, 1000);
    sync();
    const auto label = created_labels.at(first);
    const auto start = get<Point>(label + 0x2C);
    const auto capture_dot = created_labels.at(first + 2);
    CHECK(nodes.at(capture_dot)->text == ".");
    CHECK(nodes.at(created_labels.back())->text == "Keep…");
    const auto next = created_labels.size();
    page.controls[0].text = "Servers…";
    sync();
    const auto dot = created_labels.at(next);
    CHECK(created_labels.size() == next + 3 && nodes.at(label)->text == "Servers");
    CHECK(get<Point>(label + 0x2C).x == start.x);
    CHECK(nodes.at(dot)->color == nodes.at(label)->color);
    menu.update_phase(0, 1210);
    CHECK(get<Point>(dot + 0x2C).y > start.y);
    CHECK(get<Point>(capture_dot + 0x2C).y == get<Point>(dot + 0x2C).y);
    CHECK(get<Point>(label + 0x2C).y == start.y);
    page.controls[0].text = "Servers";
    sync();
    CHECK(!get<uint8_t>(dot + 0xD3) && get<Point>(label + 0x2C).x == start.x);
    page.controls[0].text = "Серверы…";
    sync();
    CHECK(get<uint8_t>(dot + 0xD3) && created_labels.size() == next + 3);
    CHECK(nodes.at(label)->text == "Серверы" && get<Point>(dot + 0x2C).y == start.y);
    menu.clear();
    menu.update_phase(0, 1500);
    CHECK(!nodes.at(dot)->alive && !nodes.at(capture_dot)->alive);
    release_node(native.screen, 0);
}

void native_transition_keeps_stock_sprites_alive_until_positions_are_restored() {
    MainMenu native;
    Menu menu(image);
    menu.synchronize(native.screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
    CHECK(menu.count() == 1);
    native.captions_follow_buttons();
    release_node(native.screen, 0);
    menu.clear();
    native.restored();
    CHECK(!nodes.at(native.screen)->alive);
    CHECK(!nodes.at(native.parent)->alive);
    menu.clear();
}

void partial_construction_restores_stock_and_releases_the_screen() {
    MainMenu native;
    Menu menu(image);
    fail_sprite = true;
    bool failed = false;
    try {
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
    } catch (const std::runtime_error&) {
        failed = true;
    }
    fail_sprite = false;
    CHECK(failed && menu.count() == 0);
    native.restored();
    CHECK(nodes.at(native.screen)->references == 1);
    release_node(native.screen, 0);
    CHECK(!nodes.at(native.screen)->alive);
}

void rebuild_and_destruction_balance_native_ownership() {
    MainMenu native;
    {
        Menu menu(image);
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
        menu.synchronize(native.screen, vmod::MenuScreen::main, 2, buttons, 0, std::nullopt);
        CHECK(nodes.at(native.screen)->references == 2);
        release_node(native.screen, 0);
    }
    native.restored();
    CHECK(!nodes.at(native.screen)->alive);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void hidden_page_restores_visibility_before_releasing_its_screen() {
    MainMenu native;
    Menu menu(image);
    const vmod::MenuPage page{"Room", {}, nullptr, nullptr};
    menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
    CHECK(get<uint8_t>(native.stock[0] + 0xD3) == 0);
    release_node(native.screen, 0);
    menu.clear();
    CHECK(get<uint8_t>(native.stock[0] + 0xD3) == 1);
    CHECK(!nodes.at(native.screen)->alive);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void multiplayer_overlay_preserves_the_native_background_and_restores_buttons() {
    MainMenu native;
    const auto background = make();
    add_node(native.parent, 0, background, -1);
    const auto stock_menu = make();
    const auto sprite_batch = make();
    const auto logo = make();
    add_node(native.parent, 0, sprite_batch, 0);
    add_node(sprite_batch, 0, logo, 1);
    add_node(native.parent, 0, stock_menu, 1);
    for (const auto item : native.stock) {
        const auto sprite = nodes.at(item)->sprite;
        retain_node(sprite, 0);
        remove_node(sprite, 0, false);
        add_node(sprite_batch, 0, sprite, 1);
        release_node(sprite, 0);
    }
    for (const auto item : native.stock) {
        retain_node(item, 0);
        remove_node(item, 0, false);
        add_node(stock_menu, 0, item, 1);
        release_node(item, 0);
    }
    {
        Menu menu(image);
        vmod::MenuPage page{"Multiplayer", {}, nullptr, nullptr};
        page.styled = true;
        page.flags = VMOD_MENU_MAIN_BACKGROUND | VMOD_MENU_NO_BACK;
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
        CHECK(get<uint8_t>(background + 0xD3) == 1);
        CHECK(get<uint8_t>(stock_menu + 0xD3) == 0);
        CHECK(get<uint8_t>(logo + 0xD3) == 1);
        CHECK(get<uint8_t>(native.parent + 0xD3) == 1);
        for (size_t index = 0; index < native.stock.size(); ++index) {
            CHECK(get<uint8_t>(native.stock[index] + 0xD3) == 0);
            CHECK(get<uint8_t>(nodes.at(native.stock[index])->sprite + 0xD3) == 0);
            CHECK(get<uint8_t>(native.captions[index] + 0xD3) == 0);
        }
        menu.clear();
        CHECK(get<uint8_t>(stock_menu + 0xD3) == 1);
        for (size_t index = 0; index < native.stock.size(); ++index) {
            CHECK(get<uint8_t>(native.stock[index] + 0xD3) == 1);
            CHECK(get<uint8_t>(nodes.at(native.stock[index])->sprite + 0xD3) == 1);
            CHECK(get<uint8_t>(native.captions[index] + 0xD3) == 1);
        }
    }
    release_node(native.screen, 0);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void population_badge_uses_the_original_alpha_icon_and_releases_its_texture() {
    MainMenu native;
    const auto uploads_before = png_uploads;
    const auto format_before = get<uint32_t>(image + 0x2E1D90);
    expected_texture_format = 3;
    {
        Menu menu(image);
        vmod::MenuPage page{"Players", {}, nullptr, nullptr};
        page.styled = true;
        page.flags = VMOD_MENU_NO_BACK;
        vmod::MenuControl badge{};
        badge.kind = VMOD_MENU_LABEL;
        badge.artwork = VMOD_MENU_ART_PLAYERS;
        badge.x = badge.y = .5f;
        badge.width = .1f;
        badge.height = 44;
        page.controls.push_back(badge);
        menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
        CHECK(png_uploads == uploads_before + 1);
        CHECK(get<uint32_t>(image + 0x2E1D90) == format_before);
    }
    expected_texture_format = 0;
    release_node(native.screen, 0);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
}

void required_frame_resources_fail_without_retaining_a_partial_page() {
    for (const bool missing_label : {false, true}) {
        MainMenu native;
        Menu menu(image);
        vmod::MenuPage page{"Frame", {}, nullptr, nullptr};
        page.styled = true;
        page.flags = VMOD_MENU_LEGACY_FRAME | VMOD_MENU_NO_BACK;
        fail_sprite = !missing_label;
        fail_label = missing_label;
        bool rejected = false;
        try {
            menu.synchronize(native.screen, vmod::MenuScreen::main, 1, {}, 1, page);
        } catch (const std::runtime_error&) {
            rejected = true;
        }
        fail_sprite = fail_label = false;
        CHECK(rejected && nodes.at(native.screen)->references == 1);
        CHECK(get<uint8_t>(native.stock[0] + 0xD3) == 1);
        native.restored();
        menu.clear();
        release_node(native.screen, 0);
        CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
    }
}

struct OptionsMenu {
    Address screen = make();
    Address menu = make();
    Address credits = make();
    Address normal = make();
    Address caption = make();

    OptionsMenu() {
        retain_node(screen, 0);
        add_node(screen, 0, menu, 0);
        add_node(screen, 0, credits, 0);
        add_node(menu, 0, normal, 0);
        add_node(menu, 0, caption, 0);
        put(menu, image + 0x248E04);
        put(credits, image + 0x249AB4);
        put(normal, image + 0x24A324);
        put(caption, image + 0x248BAC);
        put(screen + 0x120, menu);
        put(screen + 0x268, credits);
        put(credits + 0xF8, normal);
        put(screen + 0x160, caption);
        put(menu + 0x20, Point{.625f, .625f});
        put(menu + 0x3C, Point{640, 480});
        put(normal + 0x2C, Point{1434, -134});
        put(screen + 0x134, Point{1280, 960});
        const auto suffix = reinterpret_cast<Address>(skin_name);
        put(screen + 0x19C, Range{suffix, suffix + std::strlen(skin_name), suffix + sizeof(skin_name)});
    }
};

void text_only_options_entries_preserve_the_native_credits_caption() {
    OptionsMenu native;
    const std::array entries{vmod::Button{1, "Plain Options entry", 0}};
    {
        Menu menu(image);
        menu.synchronize(native.screen, vmod::MenuScreen::options, 1, entries, 0, std::nullopt);
        CHECK(get<uint8_t>(native.caption + 0xD3) == 1);
        CHECK(menu.matches(native.screen, vmod::MenuScreen::options, 1, 0));
    }
    release_node(native.screen, 0);
}

void navigation_labels_distinguish_the_numeric_keypad() {
    const vmod::Localization catalog;
    const vmod::Translator translator(catalog, "eng");
    const auto label = [&](uint32_t key) {
        return vmod::binding_label({VMOD_BINDING_KEYBOARD, key}, translator);
    };
    CHECK(label(VK_LEFT) != label(VK_NUMPAD4));
    CHECK(label(VK_RIGHT) != label(VK_NUMPAD6));
    CHECK(label(VK_UP) != label(VK_NUMPAD8));
    CHECK(label(VK_DOWN) != label(VK_NUMPAD2));
    CHECK(label(VK_DELETE) != label(VK_DECIMAL));
    CHECK(label(VK_INSERT) != label(VK_NUMPAD0));
}

void main_shortcuts_stack_beside_updates(const std::string& resource) {
    MainMenu native;
    Menu menu(image);
    const auto screen = native.screen;
    const std::array entries{vmod::Button{2, "Discord", 0, resource, 166, 166},
                             buttons.front(), vmod::Button{3, "Community", 5, resource, 166, 166}};
    const auto center = [](Address item) { return get<Point>(item + 0x2C); };
    menu.synchronize(screen, vmod::MenuScreen::main, 1, buttons, 0, std::nullopt);
    const auto original = center(created_items.back());
    for (const int phase : {0, 1, 13, 16, 0}) {
        const auto first = created_items.size();
        menu.update_phase(phase, 0);
        menu.synchronize(screen, vmod::MenuScreen::main, 2, entries, 0, std::nullopt);
        const bool update = phase == 1 || phase == 13;
        CHECK(menu.count() == 3 && created_items.size() == first + 3 + update);
        const auto middle = center(created_items.back());
        CHECK(middle.x == original.x && middle.y == original.y);
        for (size_t slot = 0; slot < (update ? 3u : 2u); ++slot) {
            const auto item = created_items.at(first + slot);
            const auto point = center(item);
            CHECK(std::abs(point.x - (1292.f - 100.f * slot)) < .01f && std::abs(point.y - 68.f) < .01f);
            press_item(item);
            const auto action = menu.consume_click().action;
            CHECK(action && !menu.consume_click().action);
            CHECK(action->update == (slot == 2));
            CHECK(action->token == (slot == 0 ? 2 : slot == 1 ? 3 : 0));
        }
    }
    menu.clear();
    native.restored();
    release_node(screen, 0);
}

void options_resources_decode_from_files_and_balance_texture_ownership(bool measure) {
    const auto directory = std::filesystem::temp_directory_path()
        / ("vmod-menu-png-test-" + std::to_string(GetCurrentProcessId()) + "-" + std::to_string(GetTickCount64()));
    std::filesystem::create_directories(directory);
    const auto path = directory / std::filesystem::path(u8"menu-\u0418\u043a\u043e\u043d\u043a\u0430.png");
    constexpr std::array<uint8_t, 24> png{137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 'I', 'H', 'D', 'R',
                                           0, 0, 0, 166, 0, 0, 0, 166};
    const auto write_png = [&](std::span<const uint8_t> bytes) {
        CHECK(std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), bytes.size()));
    };
    write_png(png);
    const auto name = path.u8string();
    const std::string resource(reinterpret_cast<const char*>(name.data()), name.size());
    const std::array entries{vmod::Button{1, "Controls", 0, resource, 166, 166}};
    OptionsMenu native;
    const auto screen = native.screen;
    put<uint32_t>(image + 0x2E1D90, 5);
    for (const auto failure : {0, 1, 2}) {
        fail_png_decode = failure == 1;
        fail_png_upload = failure == 2;
        Menu menu(image);
        bool failed = false;
        try {
            menu.synchronize(screen, vmod::MenuScreen::options, 1, entries, 0, std::nullopt);
        } catch (const std::runtime_error&) {
            failed = true;
        }
        CHECK(failed == (failure != 0));
        CHECK(get<uint32_t>(image + 0x2E1D90) == 5);
        if (!failure) {
            CHECK(menu.count() == 1 && png_uploads == 4);
            const auto added_layer = get(get(created_items.back() + 0xAC) + 0xAC);
            CHECK(get<int>(get(created_items.back() + 0xAC) + 0x100) > -128);
            CHECK(get(added_layer + 0xAC) == native.menu);
            CHECK(get<int>(added_layer + 0xA4) > 3 && get<int>(added_layer + 0xA4) < 40000);
            CHECK(menu.matches(screen, vmod::MenuScreen::options, 1, 0));
            CHECK(get<uint8_t>(native.caption + 0xD3) == 0);
            CHECK(get<uint8_t>(native.normal + 0xD3) == 1);
            put<uint8_t>(native.caption + 0xD3, 1);
            CHECK(!menu.matches(screen, vmod::MenuScreen::options, 1, 0));
            menu.synchronize(screen, vmod::MenuScreen::options, 1, entries, 0, std::nullopt);
            CHECK(get<uint8_t>(native.caption + 0xD3) == 0);
            CHECK(menu.matches(screen, vmod::MenuScreen::options, 1, 0));
            const auto& states = nodes.at(created_items.back())->states;
            CHECK(states[0] != states[1] && states[1] != states[2]);
            Address shared_texture{};
            for (const auto state : states) {
                const auto point = get<Point>(state + 0x2C);
                CHECK(point.x == 1013.125f && point.y == 96.25f);
                CHECK(nodes.at(state)->children.size() == 1);
                const auto glyph = nodes.at(state)->children.front();
                const auto glyph_point = get<Point>(glyph + 0x2C);
                CHECK(glyph_point.x == 98.5f && glyph_point.y == 98.5f);
                const auto texture = nodes.at(glyph)->texture;
                if (!shared_texture) shared_texture = texture;
                CHECK(texture == shared_texture);
            }
            CHECK(nodes.at(shared_texture)->references == 3);
        }
        menu.clear();
        CHECK(get<uint8_t>(native.caption + 0xD3) == 1);
        CHECK(nodes.at(screen)->references == 1);
    }
    fail_png_decode = fail_png_upload = false;
    {
        Menu menu(image);
        const auto expect_failure = [&](std::string_view reason) {
            try {
                menu.synchronize(screen, vmod::MenuScreen::options, 1, entries, 0, std::nullopt);
                CHECK(false);
            } catch (const std::runtime_error& error) {
                const std::string_view message(error.what());
                CHECK(message.starts_with("Could not realize menu artwork "));
                CHECK(message.ends_with(reason));
            }
            CHECK(menu.count() == 0 && get<uint8_t>(native.caption + 0xD3) == 1);
            CHECK(nodes.at(screen)->references == 1);
        };
        CHECK(std::filesystem::remove(path));
        expect_failure("could not open PNG");
        auto mismatched = png;
        ++mismatched[19];
        write_png(mismatched);
        expect_failure("PNG header or dimensions changed");
        auto replaced = std::vector(png.begin(), png.end());
        replaced.push_back(1);
        write_png(replaced);
        const auto decoded_before = decoded_png_sizes.size();
        menu.synchronize(screen, vmod::MenuScreen::options, 1, entries, 0, std::nullopt);
        CHECK(menu.count() == 1);
        CHECK(decoded_png_sizes.at(decoded_before) == replaced.size());
        write_png(png);
    }
    if (measure) {
        constexpr unsigned mounts = 100;
        const auto uploads_before = png_uploads;
        const auto begin = std::chrono::steady_clock::now();
        for (unsigned mount = 0; mount < mounts; ++mount) {
            Menu menu(image);
            menu.synchronize(screen, vmod::MenuScreen::options, 1, entries, 0, std::nullopt);
            CHECK(menu.count() == 1);
        }
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        std::printf("Options artwork: %u mounts, %u texture uploads, %.3f ms\n", mounts, png_uploads - uploads_before,
                    std::chrono::duration<double, std::milli>(elapsed).count());
    }
    {
        const std::array pair{entries.front(), vmod::Button{2, "Tweaks", 1, resource, 166, 166}};
        Menu menu(image);
        const auto first_item = created_items.size();
        menu.synchronize(screen, vmod::MenuScreen::options, 1, pair, 0, std::nullopt);
        CHECK(menu.count() == 2 && get<uint8_t>(native.caption + 0xD3) == 0);
        CHECK(get<Point>(created_items[first_item] + 0x2C).x == 890.f);
        CHECK(get<Point>(created_items[first_item + 1] + 0x2C).x == 1013.125f);
        const auto native_point = get<Point>(native.normal + 0x2C);
        CHECK(native_point.x == 1434 && native_point.y == -134);
        menu.synchronize(screen, vmod::MenuScreen::options, 2, {}, 0, std::nullopt);
        CHECK(menu.count() == 0 && get<uint8_t>(native.caption + 0xD3) == 1);
        put<uint8_t>(native.caption + 0xD3, 0);
        menu.synchronize(screen, vmod::MenuScreen::options, 3, entries, 0, std::nullopt);
        menu.clear();
        CHECK(get<uint8_t>(native.caption + 0xD3) == 0);
    }
    release_node(screen, 0);
    CHECK(std::ranges::all_of(nodes, [](const auto& entry) { return entry.second->references == 0; }));
    main_shortcuts_stack_beside_updates(resource);
    std::filesystem::remove(path);
    std::filesystem::remove(directory);
}

}

namespace vector_platform::game {
bool read(Address address, void* output, size_t size) noexcept {
    SIZE_T copied{};
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), output, size, &copied) && copied == size;
}
Root context(Address) noexcept { return {}; }
Address selected_profile_entry(Address) noexcept { return 0; }
}

int main(int argc, char** argv) {
    image = reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(image);
    install();
    navigation_labels_distinguish_the_numeric_keypad();
    default_back_uses_stock_text_and_retains_the_native_action();
    translated_text_fits_and_realigns_without_moving_the_action();
    clicking_submit_delivers_the_draft_before_the_action();
    native_button_artwork_tracks_hit_bounds_across_resolutions();
    unprepared_reveal_uses_the_native_cover_without_owning_it();
    native_transition_keeps_stock_sprites_alive_until_positions_are_restored();
    partial_construction_restores_stock_and_releases_the_screen();
    rebuild_and_destruction_balance_native_ownership();
    hidden_page_restores_visibility_before_releasing_its_screen();
    required_frame_resources_fail_without_retaining_a_partial_page();
    multiplayer_overlay_preserves_the_native_background_and_restores_buttons();
    text_only_options_entries_preserve_the_native_credits_caption();
    options_resources_decode_from_files_and_balance_texture_ownership(argc == 2 && std::string_view(argv[1]) == "--measure");
    population_badge_uses_the_original_alpha_icon_and_releases_its_texture();
    update_press_and_verification_keep_their_layout();
    styled_waits_animate_without_resubmitting_the_page();
    VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE);
}