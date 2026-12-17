#pragma once

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <thread>

namespace vector_platform {

enum class FrameWork : unsigned { capture, update, callbacks, local_pose, pose_native, pose_recapture,
    scene_capture, simulation, remote_draw, draw_submit, count };

struct FrameMeasurement {
    uint64_t begin{}, end{}, cycles{}, generation{}, dropped{};
    uint32_t state{}, points{}, cycle_valid{};
    std::array<uint64_t, static_cast<unsigned>(FrameWork::count)> ticks{};
    std::array<uint32_t, static_cast<unsigned>(FrameWork::count)> calls{}, units{};
};

template<std::size_t Capacity>
class FrameMeasurements {
public:
    bool push(const FrameMeasurement& value) noexcept {
        const auto write = write_.load(std::memory_order_relaxed);
        const auto next = (write + 1) % Capacity;
        if (next == read_.load(std::memory_order_acquire)) return false;
        values_[write] = value;
        write_.store(next, std::memory_order_release);
        return true;
    }
    bool pop(FrameMeasurement& value) noexcept {
        const auto read = read_.load(std::memory_order_relaxed);
        if (read == write_.load(std::memory_order_acquire)) return false;
        value = values_[read];
        read_.store((read + 1) % Capacity, std::memory_order_release);
        return true;
    }
private:
    static_assert(Capacity > 1);
    std::array<FrameMeasurement, Capacity> values_{};
    std::atomic<std::size_t> read_{}, write_{};
};

class FrameMetrics {
public:
    FrameMetrics() = default;
    ~FrameMetrics();
    void start(const std::filesystem::path& output);
    void begin() noexcept;
    void context(uint64_t generation, uint32_t state, uint32_t points) noexcept;
    void add(FrameWork work, uint64_t ticks, uint32_t units) noexcept;
    bool enabled() const noexcept { return queue_ != nullptr; }
    static uint64_t clock() noexcept;
private:
    void write(std::stop_token stop, const std::filesystem::path& output);
    std::unique_ptr<FrameMeasurements<4096>> queue_;
    FrameMeasurement current_{};
    uint64_t cycles_{}, dropped_{}, samples_{}, frequency_{};
    bool cycles_valid_{};
    std::jthread writer_;
};

FrameMetrics& frame_metrics() noexcept;
void start_frame_metrics();

class FrameWorkScope {
public:
    explicit FrameWorkScope(FrameWork work, uint32_t units = 0) noexcept
        : work_(work), units_(units), begin_(frame_metrics().enabled() ? FrameMetrics::clock() : 0) {}
    ~FrameWorkScope() { if (begin_) frame_metrics().add(work_, FrameMetrics::clock() - begin_, units_); }
private:
    FrameWork work_;
    uint32_t units_;
    uint64_t begin_;
};

}