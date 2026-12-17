#ifndef VECTOR_FRAME_CHANNEL_HPP
#define VECTOR_FRAME_CHANNEL_HPP

#include <array>
#include <cstdint>
#include <type_traits>

namespace vector_platform {

constexpr uint32_t ipc_magic = 0x50494d56;
constexpr uint32_t ipc_version = 1;
constexpr uint32_t queue_capacity = 16;
constexpr uint32_t pose_capacity = 128;
constexpr uint32_t lease_seconds = 3;

enum class FrameState : uint32_t { unknown, menu, loading, playing, paused, dead };
enum class CommandKind : uint32_t { restart = 1, load_level = 2, return_to_menu = 3, select_location = 4 };
enum class Result : uint32_t {
    pending, called, ready, unsupported, stale, invalid, failed, expired
};
enum Capability : uint32_t { capture = 1, restart = 2, load_level = 4, return_to_menu = 8, select_location = 16 };

struct alignas(8) Snapshot {
    uint64_t sequence;
    uint64_t generation;
    uint64_t qpc_ticks;
    FrameState state;
    uint32_t point_count;
    std::array<char, 64> level;
    std::array<char, 128> animation;
    std::array<float, 2> anchor;
    std::array<std::array<float, 3>, pose_capacity> points;
};

struct alignas(8) Command {
    uint64_t id;
    uint64_t session;
    uint64_t generation;
    CommandKind kind;
    uint32_t reserved;
    std::array<char, 64> level;
};

struct alignas(8) Receipt {
    uint64_t id;
    uint64_t session;
    uint64_t generation;
    Result result;
    uint32_t reserved;
};

struct alignas(8) Channel {
    uint32_t magic;
    uint32_t version;
    uint32_t size;
    uint32_t producer_bits;
    uint64_t session;
    uint64_t process_creation;
    uint64_t qpc_frequency;
    uint64_t heartbeat;
    uint32_t pid;
    uint32_t capabilities;
    uint32_t read_position;
    uint32_t write_position;
    uint32_t receipt_read;
    uint32_t receipt_write;
    uint32_t active;
    uint32_t reserved;
    Snapshot snapshot;
    std::array<Command, queue_capacity> commands;
    std::array<Receipt, queue_capacity> receipts;
};

static_assert(std::is_standard_layout_v<Channel> && std::is_trivially_copyable_v<Channel>);
static_assert(sizeof(Snapshot) == 1768 && sizeof(Command) == 96 && sizeof(Receipt) == 32);
static_assert(sizeof(Channel) == 3896);

void initialize(Channel&, uint64_t session, uint32_t pid, uint64_t creation,
                uint64_t frequency, uint32_t capabilities) noexcept;
bool publish(Channel&, const Snapshot&) noexcept;
bool renew(Channel&, uint64_t session, uint64_t now) noexcept;
bool expire(Channel&, uint64_t now) noexcept;
bool enqueue(Channel&, const Command&) noexcept;

class GameCommands {
public:
    virtual ~GameCommands() = default;
    virtual Result execute(const Command&) noexcept = 0;
    virtual Result poll(const Command&) noexcept = 0;
};

class CommandPump final {
public:
    void frame(Channel&, GameCommands&) noexcept;
    bool busy() const noexcept { return pending_.id != 0; }

private:
    uint64_t session_ = 0;
    uint64_t last_id_ = 0;
    Command pending_{};
    Receipt last_{};
};

}

#endif