#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include <vector/windows_channel.hpp>

#include <new>
#include <stdexcept>
#include <string>
#include <system_error>

namespace vector_platform {
namespace {

[[noreturn]] void windows_error(const char* operation) {
    throw std::system_error(GetLastError(), std::system_category(), operation);
}

uint64_t file_time(FILETIME time) {
    return uint64_t(time.dwHighDateTime) << 32 | time.dwLowDateTime;
}

}

ChannelLock::ChannelLock(void* mutex, Channel* channel, uint32_t timeout_ms) noexcept
    : mutex_(mutex) {
    const auto status = WaitForSingleObject(mutex_, timeout_ms);
    if (status == WAIT_OBJECT_0) {
        channel_ = channel;
    } else if (status == WAIT_ABANDONED) {

        channel->active = 0;
        ReleaseMutex(mutex_);
    }
}

ChannelLock::~ChannelLock() {
    if (channel_) {
        ReleaseMutex(mutex_);
    }
}

WindowsChannel::WindowsChannel(std::wstring_view name, uint64_t session, uint32_t capabilities) {
    if (!name.starts_with(L"Local\\VectorPlatform-")
        || name.size() != std::wstring_view(L"Local\\VectorPlatform-").size() + 32) {
        throw std::invalid_argument("expected a per-session mapping name");
    }
    const std::wstring base(name);
    const auto lock_name = base + L"-lock";
    const auto mapping_name = base + L"-data";
    try {
        mutex_ = CreateMutexW(nullptr, TRUE, lock_name.c_str());
        if (!mutex_ || GetLastError() == ERROR_ALREADY_EXISTS) {
            windows_error("CreateMutexW");
        }
        struct Unlock {
            HANDLE mutex;
            ~Unlock() { ReleaseMutex(mutex); }
        } unlock{mutex_};
        mapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                      0, sizeof(Channel), mapping_name.c_str());
        if (!mapping_ || GetLastError() == ERROR_ALREADY_EXISTS) {
            windows_error("CreateFileMappingW");
        }
        channel_ = static_cast<Channel*>(MapViewOfFile(mapping_, FILE_MAP_WRITE, 0, 0, sizeof(Channel)));
        if (!channel_) {
            windows_error("MapViewOfFile");
        }
        FILETIME creation{}, exit{}, kernel{}, user{};
        LARGE_INTEGER frequency{}, counter{};
        if (!GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user)
            || !QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&counter)) {
            windows_error("initialize channel identity");
        }
        auto& channel = *::new (channel_) Channel{};
        initialize(channel, session, GetCurrentProcessId(), file_time(creation),
                   static_cast<uint64_t>(frequency.QuadPart), capabilities);
        if (!renew(channel, session, static_cast<uint64_t>(counter.QuadPart))) {
            throw std::invalid_argument("invalid channel identity");
        }
    } catch (...) {
        close();
        throw;
    }
}

WindowsChannel::~WindowsChannel() {
    {
        ChannelLock lock(mutex_, channel_, 50);
        if (auto* channel = lock.get()) {
            channel->active = 0;
        }
    }
    close();
}

ChannelLock WindowsChannel::try_lock() noexcept {
    return ChannelLock(mutex_, channel_, 0);
}

void WindowsChannel::close() noexcept {
    if (channel_) {
        UnmapViewOfFile(channel_);
    }
    if (mapping_) {
        CloseHandle(mapping_);
    }
    if (mutex_) {
        CloseHandle(mutex_);
    }
}

}