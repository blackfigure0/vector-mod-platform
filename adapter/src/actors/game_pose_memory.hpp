#ifndef VECTOR_ADAPTER_GAME_POSE_MEMORY_HPP
#define VECTOR_ADAPTER_GAME_POSE_MEMORY_HPP

#include <vector/frame_channel.hpp>

#include <array>
#include <memory>
#include <span>

namespace vector_platform::game {

class PoseMemory final {
public:
    using Position = std::array<double, 3>;
    PoseMemory();
    ~PoseMemory();
    PoseMemory(const PoseMemory&) = delete;
    PoseMemory& operator=(const PoseMemory&) = delete;

    bool read(std::span<const uintptr_t> nodes) noexcept;
    std::span<const Position> positions() const noexcept;

private:
    struct Storage;
    std::unique_ptr<Storage> storage_;
    size_t count_{};
};

}

#endif