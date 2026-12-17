#ifndef VECTOR_ADAPTER_MENU_TRANSITION_HPP
#define VECTOR_ADAPTER_MENU_TRANSITION_HPP

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>

namespace vector_platform::game {

class MenuTransition {
public:
    using Clock = std::chrono::steady_clock;
    using Time = Clock::time_point;
    static constexpr auto half_duration = std::chrono::milliseconds{250};

    struct Frame {
        uint8_t opacity;
        bool apply;
    };

    Frame frame(Time now, bool page_changed) noexcept {
        if (phase_ == Phase::reveal && now - started_ >= half_duration) reset();
        if (phase_ == Phase::idle && page_changed) {
            phase_ = Phase::cover;
            started_ = now;
        }
        if (phase_ == Phase::idle) return {0, true};

        const auto progress = std::clamp((now - started_) / std::chrono::duration<double>(half_duration), 0.0, 1.0);
        if (phase_ == Phase::cover) {
            const auto opacity = static_cast<uint8_t>(std::max(1L, std::lround(255 * progress)));
            return {opacity, progress == 1.0};
        }
        return {static_cast<uint8_t>(std::lround(255 * (1.0 - progress))), !page_changed};
    }

    void applied(Time now) noexcept {
        if (phase_ == Phase::cover) {
            phase_ = Phase::reveal;
            started_ = now;
        }
    }

    bool active() const noexcept { return phase_ != Phase::idle; }
    void reset() noexcept { phase_ = Phase::idle; }

private:
    enum class Phase { idle, cover, reveal };
    Phase phase_ = Phase::idle;
    Time started_{};
};

}

#endif