#pragma once

#include "hooks/call_site.hpp"
#include "core/game.hpp"

#include <vmod/abi/v1.h>
#include <array>
#include <atomic>

namespace vector_platform::game {

class TrickAccess final {
public:
    explicit TrickAccess(Address image) noexcept;
    [[nodiscard]] vmod_status set_enabled(bool enabled) noexcept;

private:
    struct NativeString { Address begin, end, capacity; };
    static_assert(sizeof(NativeString) == 12);
    struct Site { ImagePatch patch; bool owned = false; };

    static bool __fastcall purchased(Address shop, Address, NativeString item, NativeString group) noexcept;
    static bool __fastcall item_locked(Address item, Address) noexcept;
    vmod_status patch(bool enabled);

    Address image_;
    std::array<Site, 7> sites_;
    std::atomic<bool> enabled_ = false;
    static std::atomic<TrickAccess*> owner_;
};

}