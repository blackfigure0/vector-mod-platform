#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "ui/game_population.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#define CHECK(expression) do { if (!(expression)) { std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::abort(); } } while (false)

using namespace vector_platform::game;

namespace {

Address image{};
Root current{};
struct Point { float x, y; };
struct Range { Address begin, end, limit; };
struct Children { Address count, capacity, items; };
struct Node {
    std::array<unsigned char, 0x300> bytes{};
    std::array<unsigned char, 0x20> holder{};
    Children array{};
    std::vector<Address> children;
    std::string text;
    int references = 1;
};
std::map<Address, std::unique_ptr<Node>> nodes;

template<class Value> void put(Address address, Value value) {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

void refresh(Address address) {
    auto& node = *nodes.at(address);
    node.array = {node.children.size(), node.children.size(), reinterpret_cast<Address>(node.children.data())};
}

Address make(Address table = 0) {
    auto node = std::make_unique<Node>();
    const auto address = reinterpret_cast<Address>(node->bytes.data());
    put(address, table);
    put(address + 0xA8, reinterpret_cast<Address>(node->holder.data()));
    put(reinterpret_cast<Address>(node->holder.data()) + 0x14, reinterpret_cast<Address>(&node->array));
    put<uint8_t>(address + 0xD3, 1);
    put(address + 0x20, Point{1, 1});
    put(address + 0x54, std::array<float, 6>{1, 0, 0, 1, 0, 0});
    nodes.emplace(address, std::move(node));
    return address;
}

void attach(Address parent, Address child) {
    nodes.at(parent)->children.push_back(child);
    ++nodes.at(child)->references;
    put(child + 0xAC, parent);
    refresh(parent);
}

void __fastcall retain_node(Address node, Address) { ++nodes.at(node)->references; }
void __fastcall release_node(Address node, Address) { CHECK(--nodes.at(node)->references >= 0); }
void __fastcall add_node(Address parent, Address, Address child, int) { attach(parent, child); }
void __fastcall position_node(Address node, Address, const Point* point) { put(node + 0x2C, *point); }
void __fastcall scale_node(Address node, Address, float scale) { put(node + 0x20, Point{scale, scale}); }
void __fastcall remove_node(Address node, Address, bool) {
    const auto parent = get(node + 0xAC);
    CHECK(parent);
    auto& list = nodes.at(parent)->children;
    std::erase(list, node);
    refresh(parent);
    put<Address>(node + 0xAC, 0);
    release_node(node, 0);
}
Address __cdecl allocate_node(size_t) { return make(); }
Address __fastcall initialize_node(Address node, Address) { return node; }
bool __fastcall load_image(Address, Address, const uint8_t*, int, int, int, int, int) { return true; }
bool __fastcall load_texture(Address, Address, Address) { return true; }
Address __cdecl font_manager() { return image; }
char font_name[] = "test-font";
void __fastcall read_font(Address, Address, Range* range) {
    const auto begin = reinterpret_cast<Address>(font_name);
    *range = {begin, begin + std::strlen(font_name), begin + sizeof(font_name)};
}
void __cdecl free_string(Address) {}
Address __cdecl create_icon(Address) {
    const auto result = make(image + 0x24A324);
    nodes.at(result)->references = 0;
    return result;
}
Address __cdecl create_label(const char* text, const char*, float size) {
    const auto result = make(image + 0x248BAC);
    nodes.at(result)->references = 0;
    nodes.at(result)->text = text;
    CHECK(size <= 88);
    CHECK(std::ranges::all_of(nodes.at(result)->text, [](char value) { return value >= '0' && value <= '9'; }));
    return result;
}

void jump(Address offset, Address target) {
    put<uint8_t>(image + offset, 0xE9);
    put<int32_t>(image + offset + 1, static_cast<int32_t>(target - (image + offset + 5)));
}

void install() {
    for (const auto table : {0x24A324, 0x248BAC}) {
        put(image + table + 0xA4, reinterpret_cast<Address>(&add_node));
        put(image + table + 0x3C, reinterpret_cast<Address>(&position_node));
        put(image + table + 0x34, reinterpret_cast<Address>(&scale_node));
    }
    jump(0x38310, reinterpret_cast<Address>(&retain_node));
    jump(0x38300, reinterpret_cast<Address>(&release_node));
    jump(0x372D0, reinterpret_cast<Address>(&remove_node));
    jump(0x1E92A0, reinterpret_cast<Address>(&allocate_node));
    jump(0x2A3D0, reinterpret_cast<Address>(&initialize_node));
    jump(0x42120, reinterpret_cast<Address>(&initialize_node));
    jump(0x2D080, reinterpret_cast<Address>(&load_image));
    jump(0x42920, reinterpret_cast<Address>(&load_texture));
    jump(0x75030, reinterpret_cast<Address>(&font_manager));
    jump(0x755F0, reinterpret_cast<Address>(&read_font));
    jump(0x1ED3C0, reinterpret_cast<Address>(&free_string));
    jump(0x3BFD0, reinterpret_cast<Address>(&create_icon));
    jump(0x32130, reinterpret_cast<Address>(&create_label));
    FlushInstructionCache(GetCurrentProcess(), reinterpret_cast<void*>(image), 0x300000);
}

Address location_screen(Address root) {
    const auto screen = make(image + 0x259BDC);
    attach(root, screen);
    const auto scroller = make(image + 0x2552EC);
    put(screen + 0x140, scroller);
    const auto layer = make();
    put(scroller + 0x114, layer);
    for (unsigned index = 0; index < 3; ++index) {
        const auto card = make(image + 0x24A324);
        put(card + 0x4C, Point{2048, 768});
        put(card + 0x2C, Point{2048.f * index, 0});
        put(card + 0x54, std::array<float, 6>{1, 0, 0, 1, 2048.f * index, 0});
        put<float>(card + 0x40, 384);
        attach(layer, card);
    }
    return screen;
}

unsigned active_badges() {
    return static_cast<unsigned>(std::ranges::count_if(nodes, [](const auto& entry) {
        return !entry.second->text.empty() && get(entry.first + 0xAC) != 0;
    }));
}

void counts_survive_both_sides_of_the_native_fade() {
    const auto outgoing = make(image + 0x24A124);
    const auto first = location_screen(outgoing);
    current.root = outgoing;
    Population population(image);
    vmod_population counts{};
    counts.levels[0] = 1;
    CHECK(population.set(&counts) == VMOD_OK);
    population.frame();
    CHECK(active_badges() == 1 && nodes.at(first)->references == 3);
    const auto incoming = make(image + 0x24A124);
    location_screen(incoming);
    const auto fade = make();
    put(fade + 0xE4, incoming);
    put(fade + 0xE8, outgoing);
    current.root = fade;
    current.menu_fading = true;
    current.menu_obscured = true;
    population.frame();
    CHECK(active_badges() == 2);
    population.frame();
    CHECK(active_badges() == 2);
    current.root = incoming;
    current.menu_fading = false;
    current.menu_obscured = false;
    population.frame();
    CHECK(active_badges() == 1 && nodes.at(first)->references == 2);
    counts.levels[0] = 8;
    population.set(&counts);
    population.frame();
    CHECK(active_badges() == 1);
    CHECK(std::ranges::any_of(nodes, [](const auto& entry) { return entry.second->text == "8" && get(entry.first + 0xAC); }));
    population.set(nullptr);
    population.frame();
    CHECK(active_badges() == 0);
}

void native_selection_reports_visible_geometry_and_selected_identity() {
    const auto root = make(image + 0x24A124);
    put(root + 0x4C, Point{2048, 768});
    const auto screen = location_screen(root);
    const auto scroller = get(screen + 0x140);
    const auto layer = get(scroller + 0x114);
    attach(screen, scroller);
    attach(scroller, layer);
    Root view{};
    view.root = root;
    const auto cards = inspect_selection(image, view);
    CHECK(cards.size() == 3 && cards[0].key == "DOWNTOWN" && cards[0].selected);
    CHECK(cards[0].x == .5f && cards[0].y == .5f && !cards[1].selected);
    put<uint8_t>(scroller + 0xD3, 0);
    CHECK(inspect_selection(image, view).empty());
    put<uint8_t>(scroller + 0xD3, 1);
    view.pending = root;
    CHECK(inspect_selection(image, view).empty());
}

}

namespace vector_platform::game {
bool read(Address address, void* output, size_t size) noexcept {
    SIZE_T copied{};
    return address && ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<void*>(address), output, size, &copied) && copied == size;
}
Root context(Address) noexcept { return current; }
}

int main() {
    image = reinterpret_cast<Address>(VirtualAlloc(nullptr, 0x300000, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE));
    CHECK(image);
    install();
    counts_survive_both_sides_of_the_native_fade();
    native_selection_reports_visible_geometry_and_selected_identity();
    VirtualFree(reinterpret_cast<void*>(image), 0, MEM_RELEASE);
}