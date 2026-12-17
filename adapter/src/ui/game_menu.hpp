#ifndef VECTOR_ADAPTER_GAME_MENU_HPP
#define VECTOR_ADAPTER_GAME_MENU_HPP

#include "core/game.hpp"
#include "waiting_dots.hpp"
#include "menu_transition.hpp"
#include <vmod/runtime.hpp>

#include <array>
#include <atomic>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace vector_platform::game {

struct SelectionCard;

struct MenuClick {
    vmod_token token = 0;
    uint32_t action = 0;
    std::string text;
    bool update = false;
};

struct MenuPointerInput {
    std::optional<MenuClick> edit;
    std::optional<MenuClick> action;
};

class Menu final {
public:
    static constexpr size_t limit = 4;

    explicit Menu(Address image) : image_(image) {}
    ~Menu();
    void synchronize(Address menu, vmod::MenuScreen screen, uint64_t button_revision,
                     std::span<const vmod::Button> buttons, uint64_t page_revision,
                     const std::optional<vmod::MenuPage>& page);
    void update_phase(int phase, uint64_t now_ms) noexcept;
    void clear() noexcept;
    void cancel_transition() noexcept;
    [[nodiscard]] bool cover_native_reveal(Address transition) const noexcept;
    [[nodiscard]] bool matches(Address menu, vmod::MenuScreen screen, uint64_t button_revision,
                               uint64_t page_revision) const noexcept;
    [[nodiscard]] long count() const noexcept;
    [[nodiscard]] bool navigating() const noexcept { return !navigation_.empty(); }
    [[nodiscard]] bool editing() const noexcept { return edit_.has_value(); }
    [[nodiscard]] bool transitioning() const noexcept { return transition_.active(); }
    [[nodiscard]] std::array<char, 5> language() const noexcept;
    vmod_status surface(vmod_menu_surface&) const noexcept;
    vmod_status store_action(uint32_t) noexcept;
    MenuPointerInput consume_click();
    std::optional<MenuClick> key(wchar_t code);
#ifdef VECTOR_PERSONAL_DEBUG
    void debug_frame(uintptr_t window, unsigned selection = 0, bool available = true, uint64_t generation = 0,
                     std::span<const SelectionCard> selection_cards = {});
#endif
    void cancel_automation() noexcept;

private:
    struct Widget {
        Address item = 0;
        Address label = 0;
        float label_scale = 0;
        float label_width = 0;
        vmod_token token = 0;
        uint32_t kind = VMOD_MENU_LABEL;
        uint32_t action = 0;
        std::string text;
        uint32_t flags = 0;
        Address decoration = 0;
        std::array<Address, 3> images{};
        std::optional<std::array<float, 2>> label_center;
        std::optional<size_t> waiting_index;
    };

    struct Edit {
        size_t widget;
        std::wstring value;
        bool select_all = true;
        wchar_t high_surrogate{};
    };

    bool set_shade(Address root, uint8_t opacity) noexcept;
    void clear_widgets() noexcept;
    void apply_page(Address screen, vmod::MenuScreen kind, uint64_t button_revision,
                    std::span<const vmod::Button> buttons, uint64_t page_revision,
                    const std::optional<vmod::MenuPage>& page);
    bool build(Address screen, std::span<const vmod::Button> buttons);
    bool show_page(const vmod::MenuPage& page);
    bool show_styled_page(const vmod::MenuPage& page);
    bool layout_widget(Widget& widget, const vmod::MenuControl& control);
    bool layout_wait(Widget& widget, uint32_t color);
    static void place_widget_label(const Widget& widget);
    bool update_labels(const vmod::MenuPage& page);
    void write_label(const Widget& widget, const std::string& text);
    void refresh_edit();
    std::optional<MenuClick> finish_edit(bool commit);
    bool widget_enabled(const Widget& widget) const noexcept;
    void refresh_draft_buttons();
    bool hide_stock(bool keep_background = false);
    void restore_stock() noexcept;

    Address image_;
    MenuTransition transition_;
    Address shade_ = 0;
    Address layer_ = 0;
    Address screen_ = 0;
    bool screen_retained_ = false;
    Address parent_ = 0;
    vmod::MenuScreen kind_ = vmod::MenuScreen::main;
    uint64_t button_revision_ = 0;
    uint64_t page_revision_ = 0;
    std::array<float, 8> layout_{};
    struct StockPosition { Address node; float x, y, scale_x, scale_y; };
    std::vector<StockPosition> stock_positions_;
    std::vector<Address> navigation_;
    size_t focus_ = 0;
    std::vector<Widget> widgets_;
    std::optional<vmod::MenuPage> page_;
    std::optional<Edit> edit_;
    std::vector<std::pair<Address, uint8_t>> hidden_nodes_;
    std::array<uint8_t, 2> options_input_{};
    int update_phase_{}, drawn_phase_{};
    Address update_item_{};
    struct WaitingDots {
        std::array<Address, waiting::count> nodes{};
        uint64_t start_ms{};
        float first_x{}, baseline{}, spacing{}, height{};
        bool visible{};
    };
    std::vector<WaitingDots> waiting_;
    uint64_t now_ms_{};
    bool stock_hidden_ = false;
    std::atomic<bool> debug_pointer_pending_ = false;
    std::atomic<uint64_t> debug_cancelled_at_{};
    uint64_t debug_pointer_release_at_{};
    intptr_t debug_pointer_position_{};
    uint64_t debug_key_release_at_{};
    unsigned debug_menu_key_{};
};

}

#endif