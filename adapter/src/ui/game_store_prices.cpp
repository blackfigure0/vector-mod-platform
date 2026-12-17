#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_store_prices.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address catalog_manager = 0x2E2410;
constexpr Address item_table = 0x24CBA4;
constexpr Address price_offset = 0x3C;
constexpr uint32_t maximum_price = 1000000;
constexpr size_t maximum_groups = 32;
constexpr size_t maximum_group_items = 256;

struct NativeRange {
    Address start;
    Address end;
    Address limit;
};
static_assert(sizeof(NativeRange) == 12);

std::string stock_item_name(Address address) {
    std::array<char, 128> name{};
    const auto range = get<NativeRange>(address);
    if (!range.start || range.end <= range.start || range.limit < range.end
        || range.end - range.start > name.size()
        || !read(range.start, name.data(), range.end - range.start)) {
        return {};
    }
    const std::string_view value(name.data(), range.end - range.start);
    if (value.starts_with("TRICK_") || value.starts_with("GEAR_") || value.starts_with("GADGET_")) {
        return std::string(value);
    }
    return {};
}

bool writable_price(Address address) noexcept {
    MEMORY_BASIC_INFORMATION page{};
    if (address % sizeof(LONG)
        || !VirtualQuery(reinterpret_cast<const void*>(address), &page, sizeof(page))
        || page.State != MEM_COMMIT || (page.Protect & PAGE_GUARD)) {
        return false;
    }
    const auto offset = address - reinterpret_cast<Address>(page.BaseAddress);
    const auto protection = page.Protect & 0xff;
    return (protection == PAGE_READWRITE || protection == PAGE_WRITECOPY)
        && offset < page.RegionSize && sizeof(LONG) <= page.RegionSize - offset;
}

bool exchange_price(Address address, uint32_t from, uint32_t to) noexcept {
    return writable_price(address)
        && InterlockedCompareExchange(reinterpret_cast<volatile LONG*>(address),
            static_cast<LONG>(to), static_cast<LONG>(from)) == static_cast<LONG>(from);
}

}

StorePrices::StorePrices(Address image, Exchange exchange) noexcept
    : image_(image), exchange_(exchange ? exchange : exchange_price) {}

StorePrices::Catalog StorePrices::catalog() const noexcept {
    const auto manager = get(image_ + catalog_manager);
    const auto sentinel = get(manager + 0x18);
    return {manager, sentinel, get(sentinel + 4)};
}

std::optional<std::vector<StorePrices::Item>> StorePrices::collect(const Catalog& catalog) const {
    if (!catalog.manager || !catalog.sentinel || !catalog.root) {
        return std::nullopt;
    }
    std::array<Address, maximum_groups * 2 + 1> pending{catalog.root};
    std::array<Address, maximum_groups> visited{};
    size_t pending_count = 1;
    size_t visited_count = 0;
    std::vector<Item> result;
    while (pending_count) {
        const auto node = pending[--pending_count];
        if (!node || node == catalog.sentinel) {
            continue;
        }
        const auto prior = std::span(visited).first(visited_count);
        uint8_t color{};
        if (visited_count == visited.size() || std::ranges::find(prior, node) != prior.end()
            || !read(node, &color, sizeof(color)) || color > 1) {
            return std::nullopt;
        }
        visited[visited_count++] = node;
        Address left{}, right{};
        if (!read(node + 8, &left, sizeof(left)) || !read(node + 0xC, &right, sizeof(right)))
            return std::nullopt;
        pending[pending_count++] = left;
        pending[pending_count++] = right;

        const auto items = get<NativeRange>(get(node + 0x1C));
        const auto [begin, end, limit] = items;
        if (!begin || begin > end || end > limit || (end - begin) % sizeof(Address)
            || end - begin > maximum_group_items * sizeof(Address)) {
            return std::nullopt;
        }
        for (auto cursor = begin; cursor < end; cursor += sizeof(Address)) {
            const auto address = get(cursor);
            if (!address || get(address) != image_ + item_table || get<uint32_t>(address + 4) != 3) {
                return std::nullopt;
            }
            auto name = stock_item_name(address + 8);
            uint32_t price{};
            if (name.empty() || !read(address + price_offset, &price, sizeof(price)) || price > maximum_price) {
                return std::nullopt;
            }
            if (std::ranges::find(result, address, &Item::address) == result.end()) {
                result.push_back({address, std::move(name), price});
            }
        }
    }
    return result;
}

void StorePrices::frame() noexcept {
    const auto current = catalog();
    if (!restoring_ && current == source_) return;
    clear();
    if (restoring_) return;
    try {
        auto items = collect(current);
        if (!items || items->empty() || catalog() != current) {
            return;
        }
        std::erase_if(*items, [](const auto& item) { return item.price == 0; });
        saved_ = std::move(*items);
        source_ = current;
        for (size_t index = 0; index < saved_.size(); ++index) {
            const auto& item = saved_[index];
            if (catalog() != current || !exchange_(item.address + price_offset, item.price, 0)) {
                saved_.resize(index);
                clear();
                return;
            }
        }
    } catch (...) {
        OutputDebugStringA("Vector Platform: could not apply store prices\n");
    }
}

void StorePrices::clear() noexcept {
    restoring_ = !saved_.empty();
    if (restoring_) {
        try {
            const auto current = catalog();
            if (!current.manager || !current.sentinel) return;
            if (current.manager != source_.manager || current.sentinel != source_.sentinel) {
                saved_.clear();
            } else {
                const auto items = collect(current);
                if (!items || catalog() != current) return;
                std::erase_if(saved_, [&](const Item& item) {
                    const auto live = std::ranges::find(*items, item.address, &Item::address);
                    if (live == items->end() || live->name != item.name || live->price != 0) return true;
                    if (catalog() != current) return false;
                    if (exchange_(item.address + price_offset, 0, item.price)) return true;
                    OutputDebugStringA("Vector Platform: store price restoration pending\n");
                    return false;
                });
                if (!saved_.empty()) return;
            }
        } catch (...) {
            OutputDebugStringA("Vector Platform: could not restore store prices\n");
            return;
        }
    }
    source_ = {};
    restoring_ = false;
}

}