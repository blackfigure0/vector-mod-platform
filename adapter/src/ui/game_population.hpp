#pragma once

#include "core/game.hpp"

#include <vmod/abi/v1.h>
#include <vmod/abi/population.h>
#include <vector>
#include <string>

namespace vector_platform::game {

struct SelectionCard {
    std::string key;
    float x{}, y{};
    bool selected{};
};

std::vector<SelectionCard> inspect_selection(Address image, const Root& view);

class Population final {
public:
    explicit Population(Address image) noexcept : image_(image) {}
    ~Population() { clear(); }
    Population(const Population&) = delete;
    Population& operator=(const Population&) = delete;

    vmod_status set(const vmod_population* value) noexcept;
    void frame() noexcept;
    void clear() noexcept;

private:
    struct Badge {
        Address icon = 0;
        Address label = 0;
        Address score = 0;
        uint8_t score_visibility = 0;
    };

    struct Screen {
        Address node = 0;
        std::array<Badge, VMOD_POPULATION_LEVEL_COUNT> badges{};
        bool ready = false;
    };

    void detach(Screen& screen) noexcept;
    void update(Screen& screen) noexcept;

    Address image_;
    Address texture_ = 0;
    bool dirty_ = false;
    std::optional<vmod_population> counts_;
    std::vector<Screen> screens_;
};

}