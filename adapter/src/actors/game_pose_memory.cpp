#include "game_pose_memory.hpp"
#include "core/game.hpp"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <limits>
#include <numeric>

namespace vector_platform::game {

struct PoseMemory::Storage {
    struct Batch {
        Address begin;
        size_t bytes;
        size_t first;
        size_t last;
    };
    static constexpr size_t batch_bytes = 4096;
    static constexpr size_t maximum_gap_bytes = 256;
    std::array<Position, pose_capacity> positions;
    std::array<Address, pose_capacity> nodes;
    std::array<size_t, pose_capacity> order;
    std::array<Batch, pose_capacity> batches;
    std::array<std::byte, batch_bytes> bytes;
    size_t node_count{};
    size_t batch_count{};

    bool plan(std::span<const Address> requested) noexcept {
        if (requested.size() == node_count && (!node_count || !std::memcmp(requested.data(), nodes.data(), requested.size_bytes())))
            return true;
        if (std::ranges::any_of(requested, [](Address node) {
                return !node || node > std::numeric_limits<Address>::max() - sizeof(Position);
            })) return false;
        std::ranges::copy(requested, nodes.begin());
        node_count = requested.size();
        batch_count = 0;
        const auto indices = std::span(order).first(node_count);
        std::iota(indices.begin(), indices.end(), size_t{});
        std::sort(indices.begin(), indices.end(), [this](size_t left, size_t right) { return nodes[left] < nodes[right]; });
        for (size_t first = 0; first < node_count;) {
            const auto begin = nodes[order[first]];
            auto end = begin + sizeof(Position);
            auto last = first + 1;
            while (last < node_count) {
                const auto node = nodes[order[last]];
                if ((node > end && node - end > maximum_gap_bytes)
                    || node - begin > batch_bytes - sizeof(Position)) break;
                end = std::max(end, node + sizeof(Position));
                ++last;
            }
            batches[batch_count++] = {begin, end - begin, first, last};
            first = last;
        }
        return true;
    }
};

PoseMemory::PoseMemory() : storage_(std::make_unique<Storage>()) {}
PoseMemory::~PoseMemory() = default;

std::span<const PoseMemory::Position> PoseMemory::positions() const noexcept {
    return std::span(storage_->positions).first(count_);
}

bool PoseMemory::read(std::span<const uintptr_t> nodes) noexcept {
    count_ = 0;
    if (nodes.size() > pose_capacity) return false;
    auto& scratch = *storage_;
    if (!scratch.plan(nodes)) return false;
    if (scratch.batch_count == nodes.size()) {
        for (size_t index = 0; index < nodes.size(); ++index) {
            if (!game::read(nodes[index], scratch.positions[index].data(), sizeof(Position))) return false;
        }
        count_ = nodes.size();
        return true;
    }
    for (const auto& batch : std::span(scratch.batches).first(scratch.batch_count)) {
        if (batch.last - batch.first == 1 || !game::read(batch.begin, scratch.bytes.data(), batch.bytes)) {
            for (auto index = batch.first; index < batch.last; ++index) {
                const auto destination = scratch.order[index];
                if (!game::read(nodes[destination], scratch.positions[destination].data(), sizeof(Position))) return false;
            }
        } else {
            for (auto index = batch.first; index < batch.last; ++index) {
                const auto destination = scratch.order[index];
                std::memcpy(scratch.positions[destination].data(), scratch.bytes.data() + nodes[destination] - batch.begin,
                            sizeof(Position));
            }
        }
    }
    count_ = nodes.size();
    return true;
}

}