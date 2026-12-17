#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "call_site.hpp"
#include "core/game.hpp"

#include <cstring>

namespace vector_platform::game {
namespace {

ImagePatch::Call relative_call(uintptr_t address, uintptr_t target) noexcept {
    const auto distance = static_cast<uint32_t>(target - (address + 5));
    ImagePatch::Call bytes{0xE8};
    std::memcpy(bytes.data() + 1, &distance, sizeof(distance));
    return bytes;
}

std::array<uint8_t, 6> indirect_transfer(IndirectTransfer transfer, uintptr_t slot) noexcept {
    const auto address = static_cast<uint32_t>(slot);
    std::array<uint8_t, 6> bytes{0xFF, static_cast<uint8_t>(transfer)};
    std::memcpy(bytes.data() + 2, &address, sizeof(address));
    return bytes;
}

}

ImagePatch ImagePatch::call(uintptr_t address, uintptr_t original, uintptr_t replacement) noexcept {
    ImagePatch patch(address, relative_call(address, original), relative_call(address, replacement), true);
    patch.offset_ = 1;
    patch.count_ = 4;
    return patch;
}

ImagePatch ImagePatch::branch(uintptr_t address, uint8_t opcode, uint8_t distance) noexcept {
    ImagePatch patch(address, std::array{opcode, distance}, std::array{uint8_t{0xEB}, distance}, true);
    patch.count_ = 1;
    return patch;
}

ImagePatch ImagePatch::indirect(uintptr_t address, IndirectTransfer transfer, uintptr_t original_slot,
                                uintptr_t replacement_slot) noexcept {
    ImagePatch patch(address, indirect_transfer(transfer, original_slot),
                     indirect_transfer(transfer, replacement_slot), true);
    patch.offset_ = 2;
    patch.count_ = 4;
    return patch;
}

bool ImagePatch::matches(bool installed) const noexcept {
    Bytes bytes{};
    const auto& expected = installed ? replacement_ : original_;
    return read(address_, bytes.data(), size_) && bytes == expected;
}

bool ImagePatch::replace(bool install) noexcept {
    if (!matches(!install)) {
        return false;
    }
    auto* target = reinterpret_cast<void*>(address_ + offset_);
    DWORD protection = 0;
    if (!VirtualProtect(target, count_, executable_ ? PAGE_EXECUTE_READWRITE : PAGE_READWRITE, &protection)) {
        return false;
    }
    const auto& bytes = install ? replacement_ : original_;
    std::memcpy(target, bytes.data() + offset_, count_);
    const auto flushed = !executable_ || FlushInstructionCache(GetCurrentProcess(), target, count_);
    DWORD ignored = 0;
    const auto restored = VirtualProtect(target, count_, protection, &ignored)
        || VirtualProtect(target, count_, protection, &ignored);
    return flushed && restored && matches(install);
}

}