#ifndef VECTOR_ADAPTER_GAME_ROUND_TIMING_HPP
#define VECTOR_ADAPTER_GAME_ROUND_TIMING_HPP

#include <algorithm>
#include <cmath>

namespace vector_platform::game {

class HunterRoundTiming final {
public:
    static constexpr double step_seconds = 1. / 60.;
    static constexpr int maximum_steps = 4;

    struct Steps {
        int count{};
        double first_time{};
    };

    Steps advance(double now) noexcept {
        if (!std::isfinite(now) || now <= 0.) {
            reset();
            return {};
        }
        if (!next_time_ || now < previous_time_) next_time_ = now;
        previous_time_ = now;
        if (next_time_ > now) return {};

        const auto first = now - next_time_ > maximum_backlog_seconds
            ? now - (maximum_steps - 1) * step_seconds : next_time_;
        const auto count = std::min(maximum_steps,
            1 + static_cast<int>((now - first) / step_seconds + 1e-7));
        next_time_ = first + count * step_seconds;
        return {count, first};
    }

    void reset() noexcept { next_time_ = previous_time_ = 0.; }

private:
    static constexpr double maximum_backlog_seconds = .25;
    double next_time_{};
    double previous_time_{};
};

}

#endif