#include "input/game_input.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <utility>
#include <vector>

namespace {

using vector_platform::game::Input;
using KeyEvent = std::pair<UINT, WPARAM>;

std::vector<KeyEvent> keys;
std::vector<UINT> pointer_events;

void check(bool condition, const char* message) {
    if (!condition) {
        std::fputs(message, stderr);
        std::abort();
    }
}

LRESULT CALLBACK game_window(HWND window, UINT message, WPARAM key, LPARAM data) {
    if (message == WM_LBUTTONDOWN || message == WM_LBUTTONUP) {
        pointer_events.push_back(message);
        return 0;
    }
    if (message == WM_KEYDOWN || message == WM_KEYUP || message == WM_CHAR) {
        keys.emplace_back(message, key);
        return 0;
    }
    return DefWindowProcW(window, message, key, data);
}

void pump(HWND window) {
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {
        DispatchMessageW(&message);
    }
}

void key(HWND window, UINT message, WPARAM code) {
    SendMessageW(window, message, code, 1);
}

}

int main() {
    const auto instance = GetModuleHandleW(nullptr);
    constexpr wchar_t name[] = L"VectorPlatformInputTest";
    WNDCLASSW type{};
    type.lpfnWndProc = game_window;
    type.hInstance = instance;
    type.lpszClassName = name;
    check(RegisterClassW(&type) != 0, "Register test window");
    const auto window = CreateWindowExW(0, name, L"", WS_OVERLAPPED, 0, 0, 100, 100,
                                        nullptr, nullptr, instance, nullptr);
    const auto other = CreateWindowExW(0, name, L"", WS_OVERLAPPED, 0, 0, 100, 100,
                                       nullptr, nullptr, instance, nullptr);
    check(window && other, "Create test windows");

    Input input(window);
    check(input.attach(), "Attach input");
    key(window, WM_KEYDOWN, VK_UP);
    key(window, WM_KILLFOCUS, 0);
    check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, VK_UP}}, "Pass-through preserves stock focus handling");
    keys.clear();
    check(input.route(VMOD_INPUT_ALIASES, 0) == VMOD_OK, "Enable aliases");
    pump(window);

    constexpr std::array letters{'W', 'A', 'S', 'D'};
    constexpr std::array arrows{VK_UP, VK_LEFT, VK_DOWN, VK_RIGHT};
    for (size_t index = 0; index < letters.size(); ++index) {
        key(window, WM_KEYDOWN, letters[index]);
        key(window, WM_KEYDOWN, arrows[index]);
        key(window, WM_KEYUP, letters[index]);
        key(window, WM_KEYUP, arrows[index]);
        check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, arrows[index]}, {WM_KEYUP, arrows[index]}},
              "A letter and its arrow must share one logical hold");
        keys.clear();
    }

    key(window, WM_KEYDOWN, 'W');
    key(window, WM_SYSKEYUP, 'W');
    check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, VK_UP}, {WM_KEYUP, VK_UP}},
          "Release aliases when Alt is pressed afterwards");
    keys.clear();

    key(window, WM_CHAR, 'w');
    key(other, WM_KEYDOWN, 'W');
    check(keys == std::vector<KeyEvent>{{WM_CHAR, 'w'}, {WM_KEYDOWN, 'W'}}, "Preserve text and other windows");
    keys.clear();

    key(window, WM_KEYDOWN, 'W');
    check(input.route(VMOD_INPUT_CUSTOM_BACKGROUND, VMOD_INPUT_RIGHT | VMOD_INPUT_SHOOT) == VMOD_OK, "Route custom input");
    pump(window);
    key(window, WM_KEYDOWN, VK_LEFT);
    key(window, WM_KEYDOWN, 'Q');
    key(window, WM_KEYDOWN, VK_ESCAPE);
    check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, VK_UP}, {WM_KEYUP, VK_UP}, {WM_KEYDOWN, VK_RIGHT},
                                       {WM_KEYDOWN, VK_ESCAPE}}, "Route movement while preserving menu input");
    keys.clear();

    key(window, WM_KILLFOCUS, 0);
    vmod_input_sample sample{};
    input.sample({}, sample);
    check(sample.focus_generation > 0 && keys.empty(), "Background mode preserves holds across focus loss");

    input.stop();
    pump(window);
    key(window, WM_KEYDOWN, 'A');
    check(keys == std::vector<KeyEvent>{{WM_KEYUP, VK_RIGHT}, {WM_KEYDOWN, 'A'}}, "Release and restore on stop");
    keys.clear();

    SetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", L"input-ownership-test");
    Input debug(window);
    check(debug.attach(), "Attach personal debug input");
    bool cancelled = false;
    debug.on_focus([](void* context) noexcept { *static_cast<bool*>(context) = true; }, &cancelled);
    check(debug.route(VMOD_INPUT_CUSTOM_BACKGROUND, VMOD_INPUT_RIGHT) == VMOD_OK, "Hold a bot direction");
    pump(window);
    debug.menu_mode(true, false);
    key(window, WM_KEYDOWN, VK_RETURN);
    const auto pointer = RegisterWindowMessageW(L"VectorPlatform.Debug.Pointer.1");
    PostMessageW(window, pointer, WM_LBUTTONDOWN, MAKELPARAM(10, 10));
    pump(window);
    key(window, WM_SETFOCUS, 0);
    PostMessageW(window, pointer, WM_LBUTTONUP, MAKELPARAM(10, 10));
    PostMessageW(window, pointer, WM_LBUTTONDOWN, MAKELPARAM(10, 10));
    pump(window);
    check(pointer_events == std::vector<UINT>{WM_LBUTTONDOWN, WM_LBUTTONUP}, "Human focus releases the scoped pointer exactly once");
    check(cancelled && debug.next_menu_key() == 0, "Human focus cancels pending automation and menu keys");
    check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, VK_RIGHT}, {WM_KEYUP, VK_RIGHT}}, "Human focus immediately releases the bot hold");
    debug.menu_mode(false, false);
    keys.clear();
    key(window, WM_KEYDOWN, 'W');
    key(window, WM_KEYUP, 'W');
    check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, VK_UP}, {WM_KEYUP, VK_UP}}, "Human movement resumes through normal aliases");
    keys.clear();
    debug.native_selection(true);
    const auto debug_key = RegisterWindowMessageW(L"VectorPlatform.Debug.Key.1");
    SendMessageW(window, debug_key, VK_RIGHT, 1);
    key(window, WM_SETFOCUS, 0);
    SendMessageW(window, debug_key, VK_RIGHT, 0);
    check(keys == std::vector<KeyEvent>{{WM_KEYDOWN, VK_RIGHT}, {WM_KEYUP, VK_RIGHT}}, "Human focus releases native selector input exactly once");
    debug.stop();
    pump(window);
    SetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", nullptr);

    DestroyWindow(other);
    DestroyWindow(window);
}