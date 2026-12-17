#pragma once

#include <windows.h>
#include <cstdint>

namespace vector_platform {

class UpdateChannel final {
    struct Shared {
        LONG version, phase, command, menu, ready, interrupted;
    };
    static_assert(sizeof(Shared) == 24);
    Shared* state_{};

public:
    UpdateChannel() noexcept {
        wchar_t name[96]{};
        const auto size = GetEnvironmentVariableW(L"VECTOR_UPDATE_CHANNEL", name, 96);
        if (!size || size >= 96) return;
        const auto mapping = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
        if (!mapping) return;
        auto* view = static_cast<Shared*>(MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, sizeof(Shared)));
        CloseHandle(mapping);
        if (view && view->version == 1) state_ = view;
        else if (view) UnmapViewOfFile(view);
    }

    UpdateChannel(const UpdateChannel&) = delete;
    UpdateChannel& operator=(const UpdateChannel&) = delete;
    ~UpdateChannel() { if (state_) UnmapViewOfFile(state_); }

    void click() noexcept {
        if (state_) InterlockedCompareExchange(&state_->command, 1, 0);
    }

    int frame(HWND window, bool main, bool healthy) noexcept {
        if (!state_) return 0;
        InterlockedExchange(&state_->menu, main);
        if (main) InterlockedCompareExchange(&state_->ready, healthy ? 1 : -1, 0);
        const auto phase = InterlockedCompareExchange(&state_->phase, 0, 0);
        if (!main && phase >= 2 && phase <= 13) InterlockedExchange(&state_->interrupted, 1);
        if (phase == 16 && InterlockedCompareExchange(&state_->phase, 0, 16) == 16) {
            if (!main || !PostMessageW(window, WM_CLOSE, 0, 0)) InterlockedExchange(&state_->phase, 14);
            else InterlockedExchange(&state_->command, 2);
        }
        return main ? phase : 0;
    }
};

}