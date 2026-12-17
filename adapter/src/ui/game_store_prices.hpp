#pragma once

#include "core/game.hpp"

#include <string>
#include <vector>

namespace vector_platform::game {

class StorePrices final {
public:
    using Exchange = bool (*)(Address, uint32_t, uint32_t) noexcept;
    explicit StorePrices(Address image, Exchange exchange = nullptr) noexcept;
    void frame() noexcept;
    void clear() noexcept;

private:
    struct Catalog {
        Address manager;
        Address sentinel;
        Address root;
        bool operator==(const Catalog&) const = default;
    };

    struct Item {
        Address address;
        std::string name;
        uint32_t price;
    };

    Catalog catalog() const noexcept;
    std::optional<std::vector<Item>> collect(const Catalog& catalog) const;

    Address image_;
    Exchange exchange_;
    bool restoring_{};
    Catalog source_{};
    std::vector<Item> saved_;
};

}