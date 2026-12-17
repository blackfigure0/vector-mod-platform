#include "game_trick_access.hpp"
#include "hooks/thread_pause.hpp"

#include <bit>
#include <string_view>

namespace vector_platform::game {
namespace {

constexpr Address purchase_query = 0x1020C0;
constexpr Address locked_query = 0x64590;

ImagePatch pointer(Address slot, Address original, Address replacement) noexcept {
    using Bytes = std::array<uint8_t, sizeof(Address)>;
    return {slot, std::bit_cast<Bytes>(original), std::bit_cast<Bytes>(replacement), false};
}

bool starts_with(Address begin, Address end, std::string_view prefix) noexcept {
    std::array<char, 6> value{};
    return end >= begin && end - begin >= prefix.size() && prefix.size() <= value.size()
        && read(begin, value.data(), prefix.size())
        && std::string_view(value.data(), prefix.size()) == prefix;
}

}

std::atomic<TrickAccess*> TrickAccess::owner_ = nullptr;

TrickAccess::TrickAccess(Address image) noexcept : image_(image), sites_{{
    {ImagePatch::call(image + 0x126BB, image + purchase_query, reinterpret_cast<Address>(purchased))},
    {ImagePatch::call(image + 0x136B4, image + purchase_query, reinterpret_cast<Address>(purchased))},
    {ImagePatch::call(image + 0x13F93, image + purchase_query, reinterpret_cast<Address>(purchased))},
    {ImagePatch::call(image + 0xB398C, image + purchase_query, reinterpret_cast<Address>(purchased))},
    {ImagePatch::call(image + 0xC4D5E, image + purchase_query, reinterpret_cast<Address>(purchased))},
    {ImagePatch::call(image + 0xDFDA7, image + purchase_query, reinterpret_cast<Address>(purchased))},
    {pointer(image + 0x24CBA4, image + locked_query, reinterpret_cast<Address>(item_locked))}
}} {}

bool __fastcall TrickAccess::purchased(Address shop, Address, NativeString item, NativeString group) noexcept {
    const auto& owner = *owner_.load(std::memory_order_acquire);
    const bool available = owner.enabled_.load(std::memory_order_acquire)
        && group.end >= group.begin && group.end - group.begin == 5
        && starts_with(group.begin, group.end, "TRICK") && starts_with(item.begin, item.end, "TRICK_");
    const bool original = reinterpret_cast<bool (__thiscall*)(Address, NativeString, NativeString)>(
        owner.image_ + purchase_query)(shop, item, group);
    return original || available;
}

bool __fastcall TrickAccess::item_locked(Address item, Address) noexcept {
    const auto& owner = *owner_.load(std::memory_order_acquire);
    const auto name = get<NativeString>(item + 8);
    if (owner.enabled_.load(std::memory_order_acquire) && starts_with(name.begin, name.end, "TRICK_")) return false;
    return reinterpret_cast<bool (__thiscall*)(Address)>(owner.image_ + locked_query)(item);
}

vmod_status TrickAccess::set_enabled(bool enabled) noexcept {
    auto* expected = static_cast<TrickAccess*>(nullptr);
    if (!owner_.compare_exchange_strong(expected, this) && expected != this) return VMOD_DUPLICATE;
    if (!enabled) enabled_.store(false, std::memory_order_release);
    try {
        return patch(enabled);
    } catch (...) {
        return VMOD_START_FAILED;
    }
}

vmod_status TrickAccess::patch(bool enabled) {
    std::array<Address, 7> addresses{};
    std::array<Site*, 7> changes{};
    size_t count = 0;
    for (auto& site : sites_) {
        if (site.owned != enabled) {
            addresses[count] = site.patch.address();
            changes[count++] = &site;
        }
    }
    if (!count) {
        enabled_.store(enabled, std::memory_order_release);
        return VMOD_OK;
    }
    const ThreadPause pause(std::span(addresses).first(count));
    for (const auto* site : std::span(changes).first(count)) {
        if (!site->patch.matches(site->owned)) return VMOD_DUPLICATE;
    }
    for (size_t index = 0; index < count; ++index) {
        auto& site = *changes[index];
        if (site.patch.replace(enabled)) {
            site.owned = enabled;
            continue;
        }
        if (site.patch.matches(enabled)) static_cast<void>(site.patch.replace(!enabled));
        site.owned = site.patch.matches(true);
        while (index) {
            auto& previous = *changes[--index];
            static_cast<void>(previous.patch.replace(!enabled));
            previous.owned = previous.patch.matches(true);
        }
        return VMOD_START_FAILED;
    }
    enabled_.store(enabled, std::memory_order_release);
    return VMOD_OK;
}

}