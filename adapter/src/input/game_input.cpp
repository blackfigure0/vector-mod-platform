#include "game_input.hpp"

#include <commctrl.h>
#include <hidusage.h>

#include <algorithm>
#include <array>
#include <bit>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr UINT_PTR subclass_id = 1;
constexpr std::array<uint32_t, 4> arrows{VK_UP, VK_LEFT, VK_DOWN, VK_RIGHT};
constexpr std::array<uint32_t, 4> aliases{'W', 'A', 'S', 'D'};
constexpr uint32_t movement = 0x0f;
constexpr uint32_t mode_shift = 8;

uint32_t direction_key(WPARAM code) noexcept {
    for (size_t index = 0; index < arrows.size(); ++index) {
        if (code == arrows[index]) {
            return 1u << index;
        }
        if (code == aliases[index]) {
            return 1u << (index + 4);
        }
    }
    return 0;
}

LPARAM key_data(uint32_t key, bool down) noexcept {
    const auto scan = MapVirtualKeyW(key, MAPVK_VK_TO_VSC) & 0xff;
    const auto release = down ? 0u : 0xc0000000u;
    return static_cast<LPARAM>(1u | (scan << 16) | 0x01000000u | release);
}

bool controller_packet(LPARAM data) noexcept {
    RAWINPUTHEADER header{};
    UINT size = sizeof(header);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(data), RID_HEADER, &header, &size,
                        sizeof(header)) != sizeof(header) || header.dwType != RIM_TYPEHID || !header.hDevice) {
        return false;
    }
    RID_DEVICE_INFO device{};
    device.cbSize = sizeof(device);
    size = sizeof(device);
    if (GetRawInputDeviceInfoW(header.hDevice, RIDI_DEVICEINFO, &device, &size) == UINT(-1)
        || device.dwType != RIM_TYPEHID || device.hid.usUsagePage != HID_USAGE_PAGE_GENERIC) {
        return false;
    }
    const auto usage = device.hid.usUsage;
    return usage == HID_USAGE_GENERIC_JOYSTICK || usage == HID_USAGE_GENERIC_GAMEPAD || usage == HID_USAGE_GENERIC_MULTI_AXIS_CONTROLLER;
}

}

Input::~Input() {
    detach();
    if (xinput_) {
        FreeLibrary(xinput_);
    }
}

bool Input::attach() noexcept {
    wake_message_ = RegisterWindowMessageW(L"VectorPlatform.Input.Synchronize.1");
#ifdef VECTOR_PERSONAL_DEBUG
    if (GetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", nullptr, 0)) {
        debug_key_message_ = RegisterWindowMessageW(L"VectorPlatform.Debug.Key.1");
        debug_pointer_message_ = RegisterWindowMessageW(L"VectorPlatform.Debug.Pointer.1");
    }
#endif
    if (!wake_message_ || GetWindowThreadProcessId(window_, nullptr) != GetCurrentThreadId()
        || !SetWindowSubclass(window_, dispatch, subclass_id, reinterpret_cast<DWORD_PTR>(this))) {
        return false;
    }
    attached_ = true;
    if (debug_pointer_message_) {
        debug_queue_hook_ = SetWindowsHookExW(WH_GETMESSAGE, queued_input, nullptr, GetCurrentThreadId());
        if (!debug_queue_hook_) {
            detach();
            return false;
        }
    }
    for (const auto name : {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"}) {
        if (const auto library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
            if (const auto function = GetProcAddress(library, "XInputGetState")) {
                xinput_ = library;
                read_controller_ = reinterpret_cast<ReadController>(function);
                break;
            }
            FreeLibrary(library);
        }
    }
    return true;
}

void Input::sample(const vmod_input_request& request, vmod_input_sample& output) const noexcept {
    output.focus_generation = focus_generation_.load();
    output.focused = GetForegroundWindow() == window_;
    for (size_t index = 0; index < std::size(request.keyboard); ++index) {
        auto requested = request.keyboard[index];
        while (requested) {
            const auto offset = std::countr_zero(requested);
            const auto key = static_cast<int>(index * 32 + offset);
            if (((!debug_key_message_ || output.focused) && (GetAsyncKeyState(key) & 0x8000))
                || (!output.focused && debug_key_message_ && debug_keys_[key] > GetTickCount64())) {
                output.keyboard[index] |= 1u << offset;
            }
            requested &= requested - 1;
        }
    }
    if (!read_controller_ || (debug_key_message_ && !output.focused)) {
        return;
    }
    for (DWORD slot = 0; slot < std::size(output.controllers); ++slot) {
        XINPUT_STATE state{};
        if ((request.controllers & (1u << slot)) && read_controller_(slot, &state) == ERROR_SUCCESS) {
            auto value = static_cast<uint32_t>(state.Gamepad.wButtons);
            if (state.Gamepad.bLeftTrigger >= XINPUT_GAMEPAD_TRIGGER_THRESHOLD) {
                value |= 0x10000;
            }
            if (state.Gamepad.bRightTrigger >= XINPUT_GAMEPAD_TRIGGER_THRESHOLD) {
                value |= 0x20000;
            }
            output.controllers[slot] = value;
        }
    }
}

vmod_status Input::route(uint32_t mode, uint32_t actions) noexcept {
    if (!attached_ || stopped_) {
        return VMOD_STOPPED;
    }
    const auto desired = (mode << mode_shift) | (actions & movement);
    desired_ = desired;
    return wake() ? VMOD_OK : VMOD_START_FAILED;
}

void Input::menu_mode(bool active, bool editing) noexcept {
    const auto mode = active ? editing ? 2u : 1u : 0u;
    if (menu_mode_.exchange(mode) != mode) {
        key_read_ = key_write_.load();
    }
}

wchar_t Input::next_menu_key() noexcept {
    const auto current = key_read_.load();
    if (current == key_write_.load()) return 0;
    const auto code = menu_keys_[current];
    key_read_ = (current + 1) % std::size(menu_keys_);
    return code;
}

void Input::enqueue_menu_key(wchar_t code) noexcept {
    const auto current = key_write_.load();
    const auto next = (current + 1) % std::size(menu_keys_);
    if (!code || next == key_read_.load()) return;
    menu_keys_[current] = code;
    key_write_ = next;
}

void Input::paste_menu_text() noexcept {
    if (!OpenClipboard(window_)) return;
    if (const auto clipboard = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* text = static_cast<const wchar_t*>(GlobalLock(clipboard))) {
            const auto capacity = std::min<size_t>(GlobalSize(clipboard) / sizeof(wchar_t), std::size(menu_keys_));
            for (size_t index = 0; index < capacity && text[index]; ++index) {
                if (text[index] >= 32 && text[index] != 127) enqueue_menu_key(text[index]);
            }
            GlobalUnlock(clipboard);
        }
    }
    CloseClipboard();
}

bool Input::wake() noexcept {
    if (queued_.exchange(true)) {
        return true;
    }
    if (PostMessageW(window_, wake_message_, 0, 0)) {
        return true;
    }
    queued_ = false;
    return false;
}

void Input::stop() noexcept {
    desired_ = 0;
    stopped_ = true;
    if (attached_) {
        static_cast<void>(wake());
    }
}

void Input::detach() noexcept {
    if (attached_.exchange(false)) {
        if (debug_queue_hook_) {
            UnhookWindowsHookEx(debug_queue_hook_);
            debug_queue_hook_ = nullptr;
        }
        RemoveWindowSubclass(window_, dispatch, subclass_id);
    }
}

LRESULT CALLBACK Input::dispatch(HWND, UINT message, WPARAM key, LPARAM data,
                                 UINT_PTR, DWORD_PTR reference) noexcept {
    return reinterpret_cast<Input*>(reference)->receive(message, key, data);
}

LRESULT CALLBACK Input::queued_input(int code, WPARAM removed, LPARAM data) noexcept {
    if (code == HC_ACTION && removed == PM_REMOVE) {
        auto& message = *reinterpret_cast<MSG*>(data);
        DWORD_PTR reference{};
        if (message.hwnd && GetWindowSubclass(message.hwnd, dispatch, subclass_id, &reference)) {
            auto& input = *reinterpret_cast<Input*>(reference);
            if (input.debug_pointer_message_ && message.message == input.debug_pointer_message_)
                input.translate_pointer(message);
        }
    }
    return CallNextHookEx(nullptr, code, removed, data);
}

void Input::translate_pointer(MSG& message) noexcept {
    const auto phase = static_cast<UINT>(message.wParam);
    message.message = WM_NULL;
    if (phase != WM_MOUSEMOVE && phase != WM_LBUTTONDOWN && phase != WM_LBUTTONUP) return;
    if (phase == WM_LBUTTONUP) {
        if (!debug_pointer_down_) return;
        debug_pointer_down_ = false;
    } else {
        if (GetForegroundWindow() == window_ || GetTickCount() - message.time > 600
            || (debug_focus_time_ && static_cast<int32_t>(message.time - debug_focus_time_) <= 0)) return;
        if (phase == WM_LBUTTONDOWN) {
            debug_pointer_down_ = true;
            debug_pointer_position_ = message.lParam;
        }
    }
    message.pt = {static_cast<short>(LOWORD(message.lParam)), static_cast<short>(HIWORD(message.lParam))};
    if (!ClientToScreen(window_, &message.pt)) return;
    message.message = phase;
    message.wParam = phase == WM_LBUTTONDOWN || (phase == WM_MOUSEMOVE && debug_pointer_down_) ? MK_LBUTTON : 0;
}

void Input::synchronize() noexcept {
    auto desired = desired_.load();
    auto mode = desired >> mode_shift;
    if (debug_key_message_ && mode == VMOD_INPUT_CUSTOM_BACKGROUND && GetForegroundWindow() == window_) {
        mode = VMOD_INPUT_ALIASES;
        desired = mode << mode_shift;
        desired_ = desired;
    }
    if (mode != mode_) {
        mode_ = mode;
        physical_ = 0;
        apply_directions(0);
    }
    if (mode_ >= VMOD_INPUT_CUSTOM) {
        const bool can_route = mode_ == VMOD_INPUT_CUSTOM_BACKGROUND || GetForegroundWindow() == window_;
        apply_directions(can_route ? desired & movement : 0);
    }
}

void Input::apply_directions(uint32_t directions) noexcept {
    const auto changed = delivered_ ^ directions;
    delivered_ = directions;
    for (size_t index = 0; index < arrows.size(); ++index) {
        const auto mask = 1u << index;
        if (changed & mask) {
            const bool down = (directions & mask) != 0;
            const auto key = arrows[index];
            DefSubclassProc(window_, down ? WM_KEYDOWN : WM_KEYUP, key, key_data(key, down));
        }
    }
}

LRESULT Input::receive(UINT message, WPARAM code, LPARAM data) noexcept {
    if (debug_key_message_ && message == debug_key_message_) {
        if (code != VK_ESCAPE && code != VK_RETURN && code != VK_F6 && code != VK_F7 && code != VK_LEFT && code != VK_RIGHT) return 0;
        const bool selector = code == VK_LEFT || code == VK_RIGHT;
        if (!data) {
            if (!debug_held_keys_[code]) return 0;
            debug_held_keys_[code] = false;
            return selector ? DefSubclassProc(window_, WM_KEYUP, code, key_data(static_cast<uint32_t>(code), false))
                : receive(WM_KEYUP, code, key_data(static_cast<uint32_t>(code), false));
        }
        if (GetForegroundWindow() == window_) return 0;
        if (selector && !native_selection_) return 0;
        debug_held_keys_[code] = true;
        debug_keys_[code] = GetTickCount64() + 160;
        return selector ? DefSubclassProc(window_, WM_KEYDOWN, code, key_data(static_cast<uint32_t>(code), true))
            : receive(WM_KEYDOWN, code, key_data(static_cast<uint32_t>(code), true));
    }
    if (message == WM_SETFOCUS) {
        debug_focus_time_ = GetTickCount();
        for (auto& key : debug_keys_) key = 0;
        ++focus_generation_;
        if (debug_key_message_) {
            for (unsigned key = 0; key < debug_held_keys_.size(); ++key) {
                if (std::exchange(debug_held_keys_[key], false))
                    DefSubclassProc(window_, WM_KEYUP, key, key_data(key, false));
            }
            if (std::exchange(debug_pointer_down_, false))
                DefSubclassProc(window_, WM_LBUTTONUP, 0, debug_pointer_position_);
            key_read_ = key_write_.load();
            if (focus_callback_) focus_callback_(focus_context_);
            if (mode_ == VMOD_INPUT_CUSTOM_BACKGROUND) {
                desired_ = VMOD_INPUT_ALIASES << mode_shift;
                synchronize();
            }
        }
    }
    if (message == WM_NCDESTROY) {
        detach();
        return DefSubclassProc(window_, message, code, data);
    }
    if (message == wake_message_) {
        queued_ = false;
        synchronize();
        if (stopped_) {
            detach();
        }
        return 0;
    }
    if (stopped_) {
        synchronize();
        detach();
        return DefSubclassProc(window_, message, code, data);
    }
    if (const auto menu = menu_mode_.load(); menu) {
        if (message == WM_KEYDOWN) {
            if (code == VK_ESCAPE && !(data & (1L << 30))) enqueue_menu_key(27);
            if (menu == 1) {
                if (code == VK_LEFT) enqueue_menu_key(0xf001);
                else if (code == VK_RIGHT) enqueue_menu_key(0xf002);
                else if (code == VK_UP) enqueue_menu_key(0xf003);
                else if (code == VK_DOWN) enqueue_menu_key(0xf004);
                else if ((code == VK_SPACE || code == VK_RETURN) && !(data & (1L << 30))) enqueue_menu_key(static_cast<wchar_t>(code));
            }
            return 0;
        }
        if (message == WM_MOUSEWHEEL && menu == 1) {
            enqueue_menu_key(GET_WHEEL_DELTA_WPARAM(code) > 0 ? 0xf001 : 0xf002);
            return 0;
        }
        if (message == WM_CHAR) {
            if (menu == 2 && code == 22) paste_menu_text();
            else if (menu == 2 && code != 27) enqueue_menu_key(static_cast<wchar_t>(code));
            return 0;
        }
    }
    if (track_selection_) {
        if (message == WM_KEYDOWN && code == VK_ESCAPE) {
            if (!(data & (1L << 30))) track_escape_ = true;
            return 0;
        }
        if ((message == WM_KEYUP && code == VK_ESCAPE) || (message == WM_CHAR && code == 27)) return 0;
    }
    if (message == WM_MOUSEWHEEL) {
        code = MAKEWPARAM(LOWORD(code), static_cast<WORD>(std::clamp<int>(GET_WHEEL_DELTA_WPARAM(code) * 4, -32768, 32767)));
    }
    if (message == WM_KEYDOWN || message == WM_KEYUP) {
        const bool down = message == WM_KEYDOWN;
        const auto bit = direction_key(code);
        if (mode_ >= VMOD_INPUT_CUSTOM && (bit || code == 'Q' || code == 'E' || code == 'I')) {
            return 0;
        }
        if (mode_ == VMOD_INPUT_ALIASES && bit) {
            physical_ = down ? (physical_ | bit) : (physical_ & ~bit);
            apply_directions((physical_ | (physical_ >> 4)) & movement);
            return 0;
        }
        if (mode_ == VMOD_INPUT_PASS && (bit & movement)) {
            delivered_ = down ? (delivered_ | bit) : (delivered_ & ~bit);
        }
    } else if (message == WM_SYSKEYUP && mode_ == VMOD_INPUT_ALIASES) {
        const auto bit = direction_key(code);
        if (physical_ & bit) {
            physical_ &= ~bit;
            apply_directions((physical_ | (physical_ >> 4)) & movement);
        }
    } else if (message == WM_INPUT && mode_ >= VMOD_INPUT_CUSTOM && controller_packet(data)) {

        return DefWindowProcW(window_, message, code, data);
    } else if (message == WM_KILLFOCUS) {
        ++focus_generation_;
        if (mode_ == VMOD_INPUT_ALIASES || mode_ == VMOD_INPUT_CUSTOM) {
            physical_ = 0;
            apply_directions(0);
        } else if (mode_ == VMOD_INPUT_PASS) {
            delivered_ = 0;
        }
    }
    return DefSubclassProc(window_, message, code, data);
}

}