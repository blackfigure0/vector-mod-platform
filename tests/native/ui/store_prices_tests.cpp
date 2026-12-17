#include "ui/game_store_prices.hpp"

#include <array>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

using vector_platform::game::Address;
using vector_platform::game::StorePrices;

template<class Value>
void put(void* object, size_t offset, Value value) {
    std::memcpy(static_cast<unsigned char*>(object) + offset, &value, sizeof(value));
}

void check(bool value, const char* description) {
    if (!value) {
        std::cerr << description << '\n';
        std::exit(EXIT_FAILURE);
    }
}

struct Fixture {
    std::vector<unsigned char> image = std::vector<unsigned char>(0x2E2414);
    std::array<Address, 7> manager{};
    std::array<Address, 4> sentinel{};
    std::array<Address, 8> category{};
    std::array<Address, 3> items{};
    std::array<Address, 3> addresses{};
    std::array<Address, 16> trick{};
    std::array<Address, 16> gear{};
    std::array<Address, 16> gadget{};

    Fixture() {
        put(image.data(), 0x2E2410, reinterpret_cast<Address>(manager.data()));
        manager[6] = reinterpret_cast<Address>(sentinel.data());
        sentinel[1] = reinterpret_cast<Address>(category.data());
        category[7] = reinterpret_cast<Address>(items.data());
        items = {reinterpret_cast<Address>(addresses.data()), reinterpret_cast<Address>(addresses.data() + addresses.size()),
                 reinterpret_cast<Address>(addresses.data() + addresses.size())};
        addresses = {reinterpret_cast<Address>(trick.data()), reinterpret_cast<Address>(gear.data()),
                     reinterpret_cast<Address>(gadget.data())};
        stock(trick, "TRICK_RUN", 125);
        stock(gear, "GEAR_CAP", 75);
        stock(gadget, "GADGET_SHOCK", 0);
    }

    [[nodiscard]] Address base() const { return reinterpret_cast<Address>(image.data()); }

    template<size_t Size>
    void stock(std::array<Address, 16>& item, const char (&name)[Size], uint32_t amount) const {
        item[0] = base() + 0x24CBA4;
        item[1] = 3;
        item[2] = reinterpret_cast<Address>(name);
        item[3] = item[2] + Size - 1;
        item[4] = item[3] + 1;
        item[15] = amount;
    }
};

}

int main() {
    {
        Fixture stock;
        static int writes{};
        StorePrices retry(stock.base(), [](Address address, uint32_t before, uint32_t after) noexcept {
            auto& value = *reinterpret_cast<uint32_t*>(address);
            ++writes;
            if (writes == 2 || writes == 3 || writes == 7 || value != before) return false;
            value = after;
            return true;
        });
        retry.frame();
        check(stock.trick[15] == 0 && stock.gear[15] == 75, "Injected apply and rollback failure");
        retry.clear();
        check(stock.trick[15] == 125 && writes == 4, "Retry only the failed rollback");
        retry.frame();
        stock.gear[1] = 2;
        retry.clear();
        check(writes == 6, "Invalid catalog must defer restoration");
        stock.gear[1] = 3;
        retry.clear();
        check(stock.gear[15] == 75 && stock.trick[15] == 0, "Partial restoration");
        retry.clear();
        retry.clear();
        check(stock.trick[15] == 125 && writes == 9, "Restore unresolved entries exactly once");
    }
    Fixture game;
    StorePrices prices(game.base());

    game.gear[1] = 2;
    prices.frame();
    check(game.trick[15] == 125 && game.gear[15] == 75, "Validate full catalog before changing prices");

    game.gear[1] = 3;
    prices.frame();
    check(game.trick[15] == 0 && game.gear[15] == 0 && game.gadget[15] == 0,
          "Make the original stock catalog temporarily free");
    prices.clear();
    check(game.trick[15] == 125 && game.gear[15] == 75 && game.gadget[15] == 0,
          "Restore the prices owned by this session");

    prices.frame();
    game.gear[15] = 26;
    prices.frame();
    prices.clear();
    check(game.trick[15] == 125 && game.gear[15] == 26, "Leave an externally updated price intact");

    prices.frame();
    std::array<Address, 4> replacement{};
    replacement[1] = reinterpret_cast<Address>(game.category.data());
    game.manager[6] = reinterpret_cast<Address>(replacement.data());
    prices.clear();
    check(game.trick[15] == 0 && game.gear[15] == 0, "Never apply old prices to a replaced catalog");
}