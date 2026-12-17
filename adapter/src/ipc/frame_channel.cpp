#include <vector/frame_channel.hpp>

#include <algorithm>
#include <cmath>

namespace vector_platform {
namespace {

template<typename T, size_t Size>
bool finite(const std::array<T, Size>& values) {
    return std::ranges::all_of(values, [](T value) { return std::isfinite(value); });
}

template<size_t Size>
bool terminated(const std::array<char, Size>& text) {
    return std::ranges::find(text, '\0') != text.end();
}

bool receipt_space(const Channel& channel) {
    return channel.receipt_write - channel.receipt_read < queue_capacity;
}

void reply(Channel& channel, const Receipt& receipt) {
    channel.receipts[channel.receipt_write % queue_capacity] = receipt;
    ++channel.receipt_write;
}

Result validate(const Channel& channel, const Command& command) {
    if (!command.id || command.reserved) {
        return Result::invalid;
    }
    if (command.session != channel.session || !command.generation
        || command.generation != channel.snapshot.generation) {
        return Result::stale;
    }
    switch (command.kind) {
    case CommandKind::restart:
        return channel.capabilities & Capability::restart ? Result::pending : Result::unsupported;
    case CommandKind::load_level:
        if (command.level.front() == '\0' || !terminated(command.level)) {
            return Result::invalid;
        }
        return channel.capabilities & Capability::load_level ? Result::pending : Result::unsupported;
    case CommandKind::select_location:
        return channel.capabilities & Capability::select_location ? Result::pending : Result::unsupported;
    case CommandKind::return_to_menu:
        return channel.capabilities & Capability::return_to_menu ? Result::pending : Result::unsupported;
    default:
        return Result::unsupported;
    }
}

}

void initialize(Channel& channel, uint64_t session, uint32_t pid, uint64_t creation,
                uint64_t frequency, uint32_t capabilities) noexcept {
    channel = {};
    channel.magic = ipc_magic;
    channel.version = ipc_version;
    channel.size = sizeof(Channel);
    channel.producer_bits = 32;
    channel.session = session;
    channel.process_creation = creation;
    channel.qpc_frequency = frequency;
    channel.pid = pid;
    channel.capabilities = capabilities;
    channel.active = (session && pid && creation && frequency) ? 1u : 0u;
}

bool publish(Channel& channel, const Snapshot& snapshot) noexcept {
    const auto& previous = channel.snapshot;
    if (!channel.active || !(channel.capabilities & Capability::capture)
        || snapshot.sequence <= previous.sequence || !snapshot.generation
        || snapshot.generation < previous.generation || !snapshot.qpc_ticks
        || snapshot.qpc_ticks < previous.qpc_ticks || snapshot.state == FrameState::unknown
        || snapshot.state > FrameState::dead || snapshot.point_count > pose_capacity
        || !terminated(snapshot.level) || !terminated(snapshot.animation)
        || !finite(snapshot.anchor)) {
        return false;
    }
    if (snapshot.state == FrameState::playing
        && (!snapshot.point_count || !snapshot.level.front() || !snapshot.animation.front())) {
        return false;
    }
    for (uint32_t index = 0; index < snapshot.point_count; ++index) {
        if (!finite(snapshot.points[index])) {
            return false;
        }
    }
    channel.snapshot = snapshot;
    return true;
}

bool renew(Channel& channel, uint64_t session, uint64_t now) noexcept {
    if (!channel.active || session != channel.session || !now || now < channel.heartbeat) {
        return false;
    }
    channel.heartbeat = now;
    return true;
}

bool expire(Channel& channel, uint64_t now) noexcept {
    if (!channel.active || !channel.heartbeat || now < channel.heartbeat
        || (now - channel.heartbeat) / channel.qpc_frequency < lease_seconds) {
        return false;
    }
    channel.active = 0;
    return true;
}

bool enqueue(Channel& channel, const Command& command) noexcept {
    if (!channel.active || command.session != channel.session
        || channel.write_position - channel.read_position >= queue_capacity) {
        return false;
    }
    channel.commands[channel.write_position % queue_capacity] = command;
    ++channel.write_position;
    return true;
}

void CommandPump::frame(Channel& channel, GameCommands& game) noexcept {
    if (session_ != channel.session) {
        *this = CommandPump{};
        session_ = channel.session;
    }
    if (!receipt_space(channel)) {
        return;
    }
    if (pending_.id) {
        const auto status = channel.active ? game.poll(pending_) : Result::expired;
        if (status != Result::pending && status != Result::called) {
            last_.result = status;
            reply(channel, last_);
            pending_ = {};
        }
        return;
    }
    if (channel.read_position == channel.write_position) {
        return;
    }
    const auto command = channel.commands[channel.read_position % queue_capacity];
    ++channel.read_position;
    if (channel.active && command.id && command.id == last_id_ && command.session == last_.session
        && command.generation == last_.generation) {
        reply(channel, last_);
        return;
    }
    auto status = channel.active ? validate(channel, command) : Result::expired;
    if (status == Result::pending) {
        if (command.id <= last_id_) {
            status = Result::stale;
        } else {
            last_id_ = command.id;
            status = game.execute(command);
            last_ = {command.id, command.session, command.generation, status, 0};
            if (status == Result::called || status == Result::pending) {
                pending_ = command;
            }
        }
    }
    reply(channel, {command.id, command.session, command.generation, status, 0});
}

}