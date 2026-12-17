#include "frame_metrics.hpp"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <stdexcept>
#include <string>

namespace vector_platform {

FrameMetrics& frame_metrics() noexcept {
    static FrameMetrics value;
    return value;
}

uint64_t FrameMetrics::clock() noexcept {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return static_cast<uint64_t>(value.QuadPart);
}

FrameMetrics::~FrameMetrics() {
    if (writer_.joinable()) { writer_.request_stop(); writer_.join(); }
}

void FrameMetrics::start(const std::filesystem::path& output) {
    if (enabled()) throw std::runtime_error("Frame metrics already started");
    LARGE_INTEGER frequency{};
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0)
        throw std::runtime_error("Frame metrics clock unavailable");
    frequency_ = static_cast<uint64_t>(frequency.QuadPart);
    std::filesystem::create_directories(output.parent_path());
    std::ofstream probe(output, std::ios::trunc);
    if (!probe) throw std::runtime_error("Cannot create frame metrics output");
    probe.close();
    queue_ = std::make_unique<FrameMeasurements<4096>>();
    writer_ = std::jthread([this, output](std::stop_token stop) { write(stop, output); });
}

void start_frame_metrics() {
    if (frame_metrics().enabled()) return;
    wchar_t directory[32768]{};
    const auto size = GetEnvironmentVariableW(L"VECTOR_FRAME_METRICS", directory, 32768);
    if (!size) return;
    if (size >= 32768) throw std::runtime_error("Frame metrics directory is too long");
    const std::filesystem::path root(directory);
    if (!root.is_absolute()) throw std::runtime_error("Frame metrics directory must be absolute");
    frame_metrics().start(root / ("frames-" + std::to_string(GetCurrentProcessId()) + ".csv"));
}

void FrameMetrics::begin() noexcept {
    if (!enabled() || samples_ >= 108000) return;
    const auto now = clock();
    ULONG64 cycles{};
    const bool valid = QueryThreadCycleTime(GetCurrentThread(), &cycles) != 0;
    if (current_.begin) {
        current_.end = now;
        current_.cycle_valid = valid && cycles_valid_ && cycles >= cycles_;
        current_.cycles = current_.cycle_valid ? cycles - cycles_ : 0;
        current_.dropped = dropped_;
        if (!queue_->push(current_)) ++dropped_;
        ++samples_;
    }
    current_ = {};
    current_.begin = now;
    cycles_ = cycles;
    cycles_valid_ = valid;
}

void FrameMetrics::context(uint64_t generation, uint32_t state, uint32_t points) noexcept {
    if (!enabled()) return;
    current_.generation = generation;
    current_.state = state;
    current_.points = points;
}

void FrameMetrics::add(FrameWork work, uint64_t ticks, uint32_t units) noexcept {
    if (!enabled() || !current_.begin || samples_ >= 108000) return;
    const auto index = static_cast<unsigned>(work);
    current_.ticks[index] += ticks;
    ++current_.calls[index];
    current_.units[index] += units;
}

void FrameMetrics::write(std::stop_token stop, const std::filesystem::path& output) {
    std::ofstream stream(output, std::ios::trunc);
    stream << "begin_qpc,end_qpc,frequency,cycles,cycle_valid,generation,state,points,dropped";
    constexpr std::array names{"capture", "update", "callbacks", "local_pose", "pose_native", "pose_recapture",
        "scene_capture", "simulation", "remote_draw", "draw_submit"};
    for (const auto* name : names) stream << ',' << name << "_us," << name << "_calls," << name << "_units";
    stream << '\n' << std::fixed << std::setprecision(3);
    while (true) {
        FrameMeasurement value;
        while (queue_->pop(value)) {
            stream << value.begin << ',' << value.end << ',' << frequency_ << ',' << value.cycles << ','
                << value.cycle_valid << ',' << value.generation << ',' << value.state << ',' << value.points << ',' << value.dropped;
            for (unsigned index = 0; index < names.size(); ++index)
                stream << ',' << static_cast<double>(value.ticks[index]) * 1000000. / static_cast<double>(frequency_)
                    << ',' << value.calls[index] << ',' << value.units[index];
            stream << '\n';
        }
        stream.flush();
        if (!stream) { OutputDebugStringA("Vector Platform: frame metrics writer failed"); return; }
        if (stop.stop_requested()) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
}

}