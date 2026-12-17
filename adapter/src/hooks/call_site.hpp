#ifndef VECTOR_ADAPTER_CALL_SITE_HPP
#define VECTOR_ADAPTER_CALL_SITE_HPP

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace vector_platform::game {

enum class IndirectTransfer : uint8_t { call = 0x15, jump = 0x25 };

class ImagePatch final {
public:
    using Call = std::array<uint8_t, 5>;
    using Bytes = std::array<uint8_t, 7>;

    template<size_t Size>
    ImagePatch(uintptr_t address, const std::array<uint8_t, Size>& original,
               const std::array<uint8_t, Size>& replacement, bool executable) noexcept
        : address_(address), size_(Size), offset_(0), count_(Size), executable_(executable) {
        static_assert(Size > 0 && Size <= Bytes{}.size());
        std::ranges::copy(original, original_.begin());
        std::ranges::copy(replacement, replacement_.begin());
    }

    static ImagePatch call(uintptr_t address, uintptr_t original, uintptr_t replacement) noexcept;
    static ImagePatch branch(uintptr_t address, uint8_t opcode, uint8_t distance) noexcept;
    static ImagePatch indirect(uintptr_t address, IndirectTransfer transfer, uintptr_t original_slot,
                               uintptr_t replacement_slot) noexcept;
    [[nodiscard]] uintptr_t address() const noexcept { return address_; }
    [[nodiscard]] bool matches(bool installed) const noexcept;
    [[nodiscard]] bool replace(bool install) noexcept;

private:
    uintptr_t address_;
    size_t size_;
    size_t offset_;
    size_t count_;
    bool executable_;
    Bytes original_{};
    Bytes replacement_{};
};

class CallSite final {
public:
    CallSite(uintptr_t address, uintptr_t original, uintptr_t replacement) noexcept
        : patch_(ImagePatch::call(address, original, replacement)) {}
    [[nodiscard]] bool current() const noexcept { return patch_.matches(false); }
    [[nodiscard]] bool install() noexcept { return patch_.replace(true); }
    [[nodiscard]] bool restore() noexcept { return current() || patch_.replace(false); }

private:
    ImagePatch patch_;
};

}

#endif