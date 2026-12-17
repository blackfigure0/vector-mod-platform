#pragma once

#include "core/game.hpp"

namespace vector_platform::game {

Address hunter_indicator_center_binding(Address image, Address scene, Address actor) noexcept;

class HunterIndicator final {
public:
    explicit HunterIndicator(Address image) noexcept : image_(image) {}
    ~HunterIndicator() { after_draw(); }
    HunterIndicator(const HunterIndicator&) = delete;
    HunterIndicator& operator=(const HunterIndicator&) = delete;

    void set_hidden(bool hidden) noexcept { hidden_ = hidden; }
    void before_draw(const Root&) noexcept;
    void after_draw() noexcept;

private:
    Address image_;
    Address hidden_sprite_{};
    bool hidden_{};
};

}