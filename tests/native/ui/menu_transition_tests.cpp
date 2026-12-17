#include "ui/menu_transition.hpp"

#include <chrono>
#include <iostream>
#include <stdexcept>

namespace {
using namespace std::chrono_literals;
using vector_platform::game::MenuTransition;

void expect(MenuTransition::Frame frame, uint8_t opacity, bool apply) {
    if (frame.opacity != opacity || frame.apply != apply) {
        throw std::runtime_error("Unexpected opacity or mount permission");
    }
}

void covers_before_switch_and_reveals_after_mount() {
    const auto start = MenuTransition::Time{};
    MenuTransition change;
    expect(change.frame(start, false), 0, true);
    expect(change.frame(start, true), 1, false);
    expect(change.frame(start + 125ms, true), 128, false);
    expect(change.frame(start + 249ms, true), 254, false);
    expect(change.frame(start + 250ms, true), 255, true);
    expect(change.frame(start + 300ms, true), 255, true);
    change.applied(start + 300ms);
    expect(change.frame(start + 300ms, false), 255, true);
    expect(change.frame(start + 425ms, false), 128, true);
    expect(change.frame(start + 550ms, false), 0, true);
}

void new_page_waits_for_reveal_but_native_scene_change_cancels_it() {
    const auto start = MenuTransition::Time{};
    MenuTransition change;
    expect(change.frame(start, true), 1, false);
    expect(change.frame(start + 250ms, true), 255, true);
    change.applied(start + 250ms);
    expect(change.frame(start + 375ms, true), 128, false);
    expect(change.frame(start + 500ms, true), 1, false);
    change.reset();
    expect(change.frame(start + 501ms, false), 0, true);
}
}

int main() {
    try {
        covers_before_switch_and_reveals_after_mount();
        new_page_waits_for_reveal_but_native_scene_change_cancels_it();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}