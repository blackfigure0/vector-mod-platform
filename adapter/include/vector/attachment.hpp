#ifndef VECTOR_ATTACHMENT_HPP
#define VECTOR_ATTACHMENT_HPP

#include <cstdint>
#include <cstddef>
#include <string>

namespace vector_platform {

inline constexpr wchar_t session_variable[] = L"VECTOR_PLATFORM_SESSION";
inline constexpr wchar_t data_variable[] = L"VECTOR_PLATFORM_DATA";
inline constexpr wchar_t profile_variable[] = L"VECTOR_PLATFORM_PROFILE";
inline constexpr wchar_t mods_variable[] = L"VECTOR_PLATFORM_MODS";
inline constexpr wchar_t camera_view_percent_variable[] = L"VECTOR_PLATFORM_CAMERA_VIEW_PERCENT";
inline constexpr wchar_t attach_message_name[] = L"VectorPlatform.Attach.920AECE4";
inline constexpr wchar_t adapter_filename[] = L"vector-adapter.dll";

std::wstring channel_name(std::wstring_view token);
uint64_t channel_session(std::wstring_view token);
std::wstring report_name(uint32_t pid);

enum class BootstrapPhase : long {
    failed = -1,
    waiting_callback = 0,
    callback_entered = 1,
    hooks_installed = 2,
    verifying_installation = 3,
    searching_image = 4,
    waiting_image = 5,
    image_verified = 6,
    preparing_adapter = 7,
    starting_runtime = 8,
    runtime_ready = 9
};

inline constexpr const char* bootstrap_phase_name(long phase) noexcept {
    switch (static_cast<BootstrapPhase>(phase)) {
    case BootstrapPhase::failed: return "failed";
    case BootstrapPhase::waiting_callback: return "waiting_callback";
    case BootstrapPhase::callback_entered: return "callback_entered";
    case BootstrapPhase::hooks_installed: return "hooks_installed";
    case BootstrapPhase::verifying_installation: return "verifying_installation";
    case BootstrapPhase::searching_image: return "searching_image";
    case BootstrapPhase::waiting_image: return "waiting_image";
    case BootstrapPhase::image_verified: return "image_verified";
    case BootstrapPhase::preparing_adapter: return "preparing_adapter";
    case BootstrapPhase::starting_runtime: return "starting_runtime";
    case BootstrapPhase::runtime_ready: return "runtime_ready";
    default: return "unknown";
    }
}

struct BootstrapReport {
    volatile long phase;
    volatile long captures;
    volatile long updates;
    volatile long frame_thread;
    volatile long owner_thread;
    volatile long scene;
    volatile long menu;
    volatile long menu_buttons;
    volatile long menu_committed;
    volatile long menu_failed;
    wchar_t token[33];
    char error[512];
};

#if defined(_WIN32)
static_assert(sizeof(BootstrapReport) == 620);
static_assert(offsetof(BootstrapReport, token) == 40 && offsetof(BootstrapReport, error) == 106);
#endif

}

#endif