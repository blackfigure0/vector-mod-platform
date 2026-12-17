#ifndef VECTOR_ADAPTER_GAMEPLAY_BUTTONS_HPP
#define VECTOR_ADAPTER_GAMEPLAY_BUTTONS_HPP

#include "core/game.hpp"

namespace vector_platform::game {

class GameplayButtons final {
public:
    explicit GameplayButtons(Address image) noexcept : image_(image) {}
    ~GameplayButtons() { set_hidden(false); }
    GameplayButtons(const GameplayButtons&) = delete;
    GameplayButtons& operator=(const GameplayButtons&) = delete;

    void set_hidden(bool hidden) noexcept;
    void before_draw(const Root& view) noexcept;
    void after_draw() noexcept;

private:
    struct HiddenMenu {
        Address item{};
        uint8_t visible{};
        uint8_t enabled{};
        std::array<Address, 2> buttons{};
    };

    struct DrawSprite {
        Address item{};
        uint8_t visible{};
    };

    Address find_menu(Address scene) const noexcept;
    bool rendered(Address item, Address root) const noexcept;
    void hide(HiddenMenu& menu) const noexcept;
    void hide_sprites(const HiddenMenu& menu) noexcept;
    void restore(HiddenMenu& menu) const noexcept;

    Address image_;
    bool hidden_ = false;
    std::array<HiddenMenu, 3> menus_{};
    static constexpr std::array<Address, 5> sprite_fields_{0xF8, 0xFC, 0x100, 0x104, 0x108};
    std::array<DrawSprite, 3 * 2 * sprite_fields_.size()> draw_sprites_{};
};

}

#endif