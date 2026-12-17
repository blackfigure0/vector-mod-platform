#ifndef VECTOR_WINDOWS_CHANNEL_HPP
#define VECTOR_WINDOWS_CHANNEL_HPP

#include <vector/frame_channel.hpp>

#include <string_view>

namespace vector_platform {

class ChannelLock final {
public:
    ChannelLock(void* mutex, Channel* channel, uint32_t timeout_ms) noexcept;
    ~ChannelLock();
    ChannelLock(const ChannelLock&) = delete;
    ChannelLock& operator=(const ChannelLock&) = delete;

    [[nodiscard]] Channel* get() const noexcept { return channel_; }

private:
    void* mutex_;
    Channel* channel_ = nullptr;
};

class WindowsChannel final {
public:
    WindowsChannel(std::wstring_view name, uint64_t session, uint32_t capabilities);
    ~WindowsChannel();
    WindowsChannel(const WindowsChannel&) = delete;
    WindowsChannel& operator=(const WindowsChannel&) = delete;

    [[nodiscard]] ChannelLock try_lock() noexcept;

private:
    void close() noexcept;

    void* mutex_ = nullptr;
    void* mapping_ = nullptr;
    Channel* channel_ = nullptr;
};

}

#endif