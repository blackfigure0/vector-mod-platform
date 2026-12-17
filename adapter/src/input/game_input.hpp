#pragma once

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <Xinput.h>
#include <vmod/abi/v1.h>

#include <atomic>
#include <array>

namespace vector_platform::game {

class Input final {
public:
    explicit Input(HWND window) noexcept : window_(window) {}
    ~Input();
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    bool attach() noexcept;
    void on_focus(void (*callback)(void*) noexcept, void* context) noexcept { focus_callback_ = callback; focus_context_ = context; }
    void stop() noexcept;
    void sample(const vmod_input_request& request, vmod_input_sample& output) const noexcept;
    vmod_status route(uint32_t mode, uint32_t actions) noexcept;
    void menu_mode(bool active, bool editing) noexcept;
    void track_selection(bool active) noexcept { track_selection_ = active; }
    void native_selection(bool active) noexcept { native_selection_ = active; }
    bool take_track_escape() noexcept { return track_escape_.exchange(false); }
    [[nodiscard]] wchar_t next_menu_key() noexcept;

private:
    using ReadController = DWORD (WINAPI*)(DWORD, XINPUT_STATE*);

    static LRESULT CALLBACK dispatch(HWND, UINT, WPARAM, LPARAM, UINT_PTR, DWORD_PTR) noexcept;
    static LRESULT CALLBACK queued_input(int, WPARAM, LPARAM) noexcept;
    void translate_pointer(MSG&) noexcept;
    LRESULT receive(UINT message, WPARAM key, LPARAM data) noexcept;
    void synchronize() noexcept;
    void apply_directions(uint32_t directions) noexcept;
    void detach() noexcept;
    bool wake() noexcept;
    void enqueue_menu_key(wchar_t code) noexcept;
    void paste_menu_text() noexcept;

    HWND window_;
    UINT wake_message_ = 0;
    UINT debug_key_message_ = 0;
    UINT debug_pointer_message_ = 0;
    HHOOK debug_queue_hook_{};
    DWORD debug_focus_time_{};
    bool debug_pointer_down_ = false;
    LPARAM debug_pointer_position_{};
    std::array<std::atomic<uint64_t>, 256> debug_keys_{};
    HMODULE xinput_ = nullptr;
    ReadController read_controller_ = nullptr;
    std::atomic<uint32_t> desired_{0};
    std::atomic<uint32_t> focus_generation_{0};
    std::atomic<bool> queued_{false};
    std::atomic<bool> attached_{false};
    std::atomic<bool> stopped_{false};
    std::atomic<uint32_t> menu_mode_{0};
    std::atomic<bool> track_selection_{false};
    std::atomic<bool> native_selection_{false};
    std::array<bool, 256> debug_held_keys_{};
    std::atomic<bool> track_escape_{false};
    std::atomic<uint32_t> key_read_{0};
    std::atomic<uint32_t> key_write_{0};
    std::array<wchar_t, 256> menu_keys_{};

    uint32_t mode_ = VMOD_INPUT_PASS;
    uint32_t physical_ = 0;
    uint32_t delivered_ = 0;
    void (*focus_callback_)(void*) noexcept = nullptr;
    void* focus_context_ = nullptr;
};

}