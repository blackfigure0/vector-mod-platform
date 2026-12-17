#ifndef VECTOR_ADAPTER_BOOTSTRAP_ATTEMPT_HPP
#define VECTOR_ADAPTER_BOOTSTRAP_ATTEMPT_HPP

#include <atomic>

namespace vector_platform {

class BootstrapAttempt final {
public:
    explicit BootstrapAttempt(std::atomic_flag& busy) noexcept : busy_(busy), acquired_(!busy_.test_and_set()) {}
    ~BootstrapAttempt() { if (acquired_) busy_.clear(); }
    BootstrapAttempt(const BootstrapAttempt&) = delete;
    BootstrapAttempt& operator=(const BootstrapAttempt&) = delete;
    explicit operator bool() const noexcept { return acquired_; }

private:
    std::atomic_flag& busy_;
    bool acquired_;
};

}

#endif