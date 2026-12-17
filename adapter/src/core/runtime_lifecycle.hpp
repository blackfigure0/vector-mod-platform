#ifndef VECTOR_ADAPTER_RUNTIME_LIFECYCLE_HPP
#define VECTOR_ADAPTER_RUNTIME_LIFECYCLE_HPP

#include <cstdint>
#include <type_traits>

namespace vector_platform {

class RuntimeLifecycle final {
public:
    template<class Start, class Cleanup>
    [[nodiscard]] bool ensure(uint32_t thread, Start&& start, Cleanup&& cleanup) noexcept {
        static_assert(std::is_nothrow_invocable_r_v<bool, Start>);
        static_assert(std::is_nothrow_invocable_r_v<bool, Cleanup>);
        if (!thread || (owner_ && thread != owner_)) {
            return false;
        }
        if (state_ == State::pending) {
            owner_ = thread;
            state_ = State::starting;
            const auto started = start();
            state_ = started && state_ == State::starting ? State::ready : State::stop_pending;
        }
        if (state_ == State::stop_pending) {
            shutdown(thread, cleanup);
        }
        return state_ == State::ready;
    }

    template<class Cleanup>
    void shutdown(uint32_t thread, Cleanup&& cleanup) noexcept {
        static_assert(std::is_nothrow_invocable_r_v<bool, Cleanup>);
        if (!thread || (owner_ && thread != owner_) || state_ == State::stopping || state_ == State::stopped) {
            return;
        }
        if (state_ == State::starting || state_ == State::cancelled_start) {
            state_ = State::cancelled_start;
            return;
        }
        owner_ = thread;
        state_ = State::stopping;
        state_ = cleanup() ? State::stopped : State::stop_pending;
    }

private:
    enum class State { pending, starting, cancelled_start, ready, stop_pending, stopping, stopped };

    uint32_t owner_ = 0;
    State state_ = State::pending;
};

}

#endif