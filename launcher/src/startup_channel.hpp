#ifndef VECTOR_LAUNCHER_STARTUP_CHANNEL_HPP
#define VECTOR_LAUNCHER_STARTUP_CHANNEL_HPP

#include <vector/frame_channel.hpp>

namespace vector_platform {

enum class StartupChannelState { invalid, stopped, pending, ready };

inline StartupChannelState refresh_startup_channel(Channel& channel, uint64_t session,
                                                  uint32_t pid, uint64_t creation, uint64_t now) noexcept {
    if (channel.magic != ipc_magic || channel.version != ipc_version || channel.size != sizeof(Channel)
        || channel.producer_bits != 32 || channel.pid != pid || channel.session != session
        || channel.process_creation != creation || !channel.qpc_frequency) {
        return StartupChannelState::invalid;
    }
    if (!renew(channel, session, now)) return StartupChannelState::stopped;
    return channel.capabilities ? StartupChannelState::ready : StartupChannelState::pending;
}

}

#endif