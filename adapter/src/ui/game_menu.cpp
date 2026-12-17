#include "menu_native.hpp"

namespace vector_platform::game {
using namespace menu_native;

namespace {
bool same_page(const std::optional<vmod::MenuPage>& left, const std::optional<vmod::MenuPage>& right) {
    if (!left || !right) return left.has_value() == right.has_value();
    if (left->callback != right->callback || left->userdata != right->userdata) return false;
    const auto left_id = left->flags >> VMOD_MENU_PAGE_ID_SHIFT;
    const auto right_id = right->flags >> VMOD_MENU_PAGE_ID_SHIFT;
    return left_id || right_id ? left_id == right_id : left->title == right->title;
}

}

namespace menu_native {
std::optional<OptionsFooter> options_footer(Address image, Address screen) noexcept {
    const auto credits = get(screen + 0x268);
    const auto caption = get(screen + 0x160);
    const auto menu = get(screen + menu_bindings.stock_submenu);
    const auto normal = get(credits + 0xF8);
    if (get(credits) != image + 0x249AB4 || get(caption) != image + 0x248BAC
        || get(menu) != image + 0x248E04 || get(normal) != image + 0x24A324
        || get(normal + menu_bindings.node_parent) != menu || get(caption + menu_bindings.node_parent) != menu) return {};
    const auto center = get<Point>(normal + menu_bindings.node_position);
    const auto sprite_scale = get<Point>(normal + menu_bindings.node_scale);
    const auto menu_scale = get<Point>(menu + menu_bindings.node_scale);
    const auto origin = get<Point>(menu + menu_bindings.node_position);
    const auto anchor = get<Point>(menu + menu_bindings.node_anchor);
    const OptionsFooter result{
        {origin.x + anchor.x + (center.x - anchor.x) * menu_scale.x,
         origin.y + anchor.y + (center.y - anchor.y) * menu_scale.y},
        {sprite_scale.x * menu_scale.x, sprite_scale.y * menu_scale.y}, caption};
    if (!std::isfinite(result.center.x) || !std::isfinite(result.center.y)
        || !std::isfinite(result.scale.x) || !std::isfinite(result.scale.y)
        || result.scale.x <= 0 || result.scale.y <= 0) return {};
    return result;
}

}

Menu::~Menu() { clear(); }

long Menu::count() const noexcept {
    return static_cast<long>(std::ranges::count_if(widgets_, [](const auto& widget) { return widget.token != 0; }));
}

std::array<char, 5> Menu::language() const noexcept {
    std::array<char, 5> code{'e', 'n', 'g', 0, 0};
    const auto localization = menu_bindings.localization.at(image_)();
    const auto table = get(image_ + menu_bindings.localization_table);
    const auto current = read_value<uint32_t>(localization + menu_bindings.language_index);
    if (table && current && *current < 64) {
        const auto word = get(table + *current * menu_bindings.language_entry_size + menu_bindings.language_code);
        if (word) {
            std::array<char, 5> candidate{};
            if (read(word, candidate.data(), 4) && candidate[0]) code = candidate;
        }
    }
    return code;
}

vmod_status Menu::surface(vmod_menu_surface& output) const noexcept {
    const auto view = context(image_);
    const auto kind = view.options_menu ? MenuScreen::options : view.store_menu ? MenuScreen::store : MenuScreen::main;
    const auto screen = view.options_menu ? view.options_menu : view.store_menu ? view.store_menu : view.main_menu;
    if (view.pending || !screen) return VMOD_NOT_FOUND;
    const auto frame = layout(screen, kind);
    if (!frame) return VMOD_NOT_FOUND;
    output.screen = kind == MenuScreen::options ? VMOD_MENU_SCREEN_OPTIONS
        : kind == MenuScreen::store ? VMOD_MENU_SCREEN_STORE : VMOD_MENU_SCREEN_MAIN;
    output.width = frame->width;
    output.height = frame->height;
    std::array<wchar_t, 16> profile_name{};
    const auto length = GetEnvironmentVariableW(profile_variable, profile_name.data(),
                                                 static_cast<DWORD>(profile_name.size()));
    if (length && length < profile_name.size()) {
        auto profile = std::wstring_view(profile_name.data(), length);
        if (profile.starts_with(L"player-")) {
            profile.remove_prefix(7);
            if (!profile.empty() && profile.size() <= 2 && std::ranges::all_of(profile,
                    [](wchar_t symbol) { return symbol >= L'0' && symbol <= L'9'; })) {
                for (const auto symbol : profile) output.profile_slot = output.profile_slot * 10 + (symbol - L'0');
            }
        }
    }
    if (selected_profile_entry(image_)) {
        const auto manager = get(image_ + menu_bindings.profile_manager);
        const auto profile = menu_bindings.active_profile.at(image_)(manager);
        if (const auto balance = read_value<std::array<int32_t, 2>>(profile + menu_bindings.profile_balance);
            profile && balance) {
            const auto [stars, coins] = *balance;
            if (stars >= 0 && coins >= 0) {
                output.stars = static_cast<uint32_t>(stars);
                output.coins = static_cast<uint32_t>(coins);
                output.has_balance = 1;
            }
        }
    }
    return VMOD_OK;
}

vmod_status Menu::store_action(uint32_t action) noexcept {
    const auto view = context(image_);
    const auto store = view.store_menu;
    if (view.pending || !store) return VMOD_NOT_FOUND;
    if (action == VMOD_STORE_BACK) {
        menu_bindings.store_back.at(image_)(store, 0);
        return VMOD_OK;
    }
    const auto begin = get(store + 0x134);
    const auto end = get(store + 0x138);
    const auto entry = begin + (action - VMOD_STORE_GADGETS) * sizeof(Address);
    if (!begin || entry < begin || entry >= end || !get(entry)) return VMOD_NOT_FOUND;
    const auto item = get(entry);
    menu_bindings.store_select.at(image_)(store, item);
    return VMOD_OK;
}

bool Menu::matches(Address screen, MenuScreen kind, uint64_t button_revision, uint64_t page_revision) const noexcept {
    if (drawn_phase_ != update_phase_) return false;
    if (screen != screen_ || kind != kind_ || button_revision != button_revision_ || page_revision != page_revision_) return false;
    if (!layer_) return true;
    const auto current = layout(screen, kind);
    const auto parent = kind == MenuScreen::options && !page_ ? get(screen + menu_bindings.stock_submenu) : menu_parent(screen, kind);
    if (kind == MenuScreen::options && !page_ && !hidden_nodes_.empty()) {
        const auto footer = options_footer(image_, screen);
        if (footer && get<uint8_t>(footer->caption + menu_bindings.node_visible)) return false;
    }
    return current && parent == get(layer_ + menu_bindings.node_parent) && current->signature() == layout_;
}

void Menu::synchronize(Address screen, MenuScreen kind, uint64_t button_revision,
                       std::span<const vmod::Button> buttons, uint64_t page_revision,
                       const std::optional<vmod::MenuPage>& page) {
    const bool same_screen = screen && screen == screen_ && kind == kind_;
    if (!same_screen) cancel_transition();
    const auto frame = transition_.frame(MenuTransition::Clock::now(), same_screen && !same_page(page_, page));
    if (!set_shade(get(screen + menu_bindings.node_parent), frame.opacity)) {
        cancel_transition();
    } else if (!frame.apply) {
        return;
    }
    apply_page(screen, kind, button_revision, buttons, page_revision, page);
    transition_.applied(MenuTransition::Clock::now());
}

bool Menu::set_shade(Address root, uint8_t opacity) noexcept {
    if (!opacity) {
        remove_layer(image_, shade_);
        return true;
    }
    if (!shade_) {
        if (!root) return false;
        constexpr std::array<uint8_t, 4> black{};
        shade_ = menu_bindings.create_color_layer.at(image_)(black.data());
        if (!shade_) return false;
        menu_bindings.retain.at(image_)(shade_);
        add(root, shade_, 100000);
    }
    const auto color_protocol = shade_ + 0x108;
    menu_bindings.set_opacity.of(color_protocol)(color_protocol, opacity);
    return true;
}

bool Menu::cover_native_reveal(Address transition) const noexcept {
    if (get(transition) != image_ + 0x24AC04) return false;
    const auto overlay = menu_bindings.child_by_tag.at(image_)(transition, 0xFADEFADE);
    if (get(overlay) != image_ + 0x248FE4) return false;
    const auto protocol = overlay + 0x108;
    menu_bindings.set_opacity.of(protocol)(protocol, 255);
    return true;
}

void Menu::apply_page(Address screen, MenuScreen kind, uint64_t button_revision,
                      std::span<const vmod::Button> buttons, uint64_t page_revision,
                      const std::optional<vmod::MenuPage>& page) {
    if (matches(screen, kind, button_revision, page_revision)) return;
    const bool same_screen = screen == screen_ && kind == kind_;
    const auto current = same_screen && page && page_ ? layout(screen, kind) : std::nullopt;
    if (current && layer_ && get(layer_ + menu_bindings.node_parent) == parent_ && current->signature() == layout_
        && update_labels(*page)) {
        page_revision_ = page_revision;
        button_revision_ = button_revision;
        return;
    }

    const bool same_page = current && page->callback == page_->callback && page->userdata == page_->userdata
        && (page->flags >> VMOD_MENU_PAGE_ID_SHIFT) == (page_->flags >> VMOD_MENU_PAGE_ID_SHIFT);
    const auto edit_action = same_page && edit_ ? widgets_[edit_->widget].action : 0;
    auto saved_edit = edit_action ? std::exchange(edit_, std::nullopt) : std::nullopt;
    clear_widgets();
    drawn_phase_ = update_phase_;
    screen_ = screen;
    kind_ = kind;
    page_revision_ = page_revision;
    button_revision_ = button_revision;
    if (!screen || (!page && buttons.empty())) return;

    menu_bindings.retain.at(image_)(screen_);
    screen_retained_ = true;
    try {
        if (page ? (page->styled ? show_styled_page(*page) : show_page(*page)) : build(screen, buttons)) {
            if (saved_edit) {
                const auto widget = std::ranges::find_if(widgets_, [&](const Widget& candidate) {
                    return candidate.kind == VMOD_MENU_EDIT && candidate.action == edit_action;
                });
                if (widget != widgets_.end()) {
                    saved_edit->widget = widget - widgets_.begin();
                    edit_ = std::move(saved_edit);
                    refresh_edit();
                    refresh_draft_buttons();
                }
            }
            return;
        }
    } catch (...) {
        clear();
        throw;
    }
    clear();
    throw std::runtime_error("Could not construct native mod controls");
}

void Menu::clear() noexcept {
    cancel_transition();
    clear_widgets();
}

void Menu::cancel_transition() noexcept {
    pressed.store(0);
    transition_.reset();
    remove_layer(image_, shade_);
}

void Menu::update_phase(int phase, uint64_t now_ms) noexcept {
    update_phase_ = phase;
    now_ms_ = now_ms;
    for (const auto& dots : waiting_) {
        if (!dots.visible) continue;
        for (unsigned i = 0; i < waiting::count; ++i) {
            const auto lift = waiting::lift(now_ms - dots.start_ms, i);
            position(dots.nodes[i], {dots.first_x + i * dots.spacing, dots.baseline + lift * dots.height});
        }
    }
}

bool Menu::hide_stock(bool keep_background) {
    if (kind_ != MenuScreen::main) {
        const auto touch = read_value<uint8_t>(screen_ + menu_bindings.stock_touch_enabled);
        const auto keypad = read_value<uint8_t>(screen_ + menu_bindings.stock_keypad_enabled);
        if (!touch || !keypad) return false;
        options_input_ = {*touch, *keypad};
    }
    hidden_nodes_.reserve(128);
    stock_hidden_ = true;
    if (keep_background && kind_ == MenuScreen::main) {
        const auto begin = get(screen_ + 0x134);
        const auto end = get(screen_ + 0x138);
        if (begin && end == begin + 5 * sizeof(Address)) {
            for (Address entry = begin; entry < end; entry += sizeof(Address)) {
                const auto button = get(entry);
                if (!button) continue;
                const auto menu = get(button + menu_bindings.node_parent);
                if (menu && menu != parent_ && menu != screen_ && !std::ranges::any_of(hidden_nodes_,
                    [menu](const auto& hidden) { return hidden.first == menu; }))
                    hide_child(image_, menu, hidden_nodes_);
                if (const auto caption = native_caption(image_, parent_, get<Point>(button + menu_bindings.node_position)))
                    hide_child(image_, caption, hidden_nodes_);
                for (const auto field : {0xF8, 0xFC, 0x100, 0x104, 0x108}) {
                    const auto sprite = get(button + field);
                    auto ancestor = get(sprite + menu_bindings.node_parent);
                    for (unsigned depth = 0; ancestor && ancestor != parent_ && depth < 8; ++depth)
                        ancestor = get(ancestor + menu_bindings.node_parent);
                    if (sprite && ancestor == parent_ && !std::ranges::any_of(hidden_nodes_,
                        [sprite](const auto& hidden) { return hidden.first == sprite; }))
                        hide_child(image_, sprite, hidden_nodes_);
                }
                hide_child(image_, button, hidden_nodes_);
            }
        }
        return true;
    }
    if (kind_ != MenuScreen::main) {
        menu_bindings.set_touch_enabled.of(screen_)(screen_, false);
        menu_bindings.set_keypad_enabled.of(screen_)(screen_, false);
    }
    hide_children(image_, screen_, layer_, kind_ == MenuScreen::main ? parent_ : 0, hidden_nodes_);
    if (kind_ == MenuScreen::main) hide_children(image_, parent_, layer_, 0, hidden_nodes_);
    return true;
}

void Menu::restore_stock() noexcept {
    if (!stock_hidden_ && hidden_nodes_.empty()) return;
    for (const auto& [node, visible] : hidden_nodes_) {
        *reinterpret_cast<uint8_t*>(node + menu_bindings.node_visible) = visible;
        menu_bindings.release.at(image_)(node);
    }
    if (stock_hidden_ && kind_ != MenuScreen::main && get(screen_ + menu_bindings.node_parent)) {
        menu_bindings.set_touch_enabled.of(screen_)(screen_, options_input_[0] != 0);
        menu_bindings.set_keypad_enabled.of(screen_)(screen_, options_input_[1] != 0);
    }
    hidden_nodes_.clear();
    stock_hidden_ = false;
}

#ifdef VECTOR_PERSONAL_DEBUG
void Menu::debug_frame(uintptr_t handle, unsigned selection, bool available, uint64_t generation,
                       std::span<const SelectionCard> selection_cards) {
    static vmod::DebugSession debug("ui");
    static uint64_t next{}, command_id{}, last_focus{};
    if (!debug.enabled()) return;
    const auto window = reinterpret_cast<HWND>(handle);
    const bool focused = GetForegroundWindow() == window;
    if (debug_key_release_at_ && (focused || debug.now() >= debug_key_release_at_)) {
        SendMessageW(window, RegisterWindowMessageW(L"VectorPlatform.Debug.Key.1"), debug_menu_key_, 0);
        debug_key_release_at_ = 0;
        debug.emit("menu_key_release", {{"key", debug_menu_key_}, {"focused", focused}});
    }
    if (debug_pointer_release_at_ && (focused || debug.now() >= debug_pointer_release_at_)) {
        if (!PostMessageW(window, RegisterWindowMessageW(L"VectorPlatform.Debug.Pointer.1"), WM_LBUTTONUP, debug_pointer_position_))
            throw std::runtime_error("Cannot queue the personal debug pointer release");
        debug_pointer_release_at_ = 0;
        debug.emit("pointer_release", {{"focused", focused}});
    }
    if (focused && !last_focus) {
        debug.write("leader.json", {{"client", debug.slot()}});
        debug.emit("human_takeover");
    }
    last_focus = focused;
    if (debug.now() < next) return;
    next = debug.now() + 100;
    using Json = vmod::DebugSession::Json;
    Json controls = Json::array();
    const auto frame = layout(screen_, kind_);
    std::string signature = std::to_string(screen_) + ":" + std::to_string(selection) + ":" + std::to_string(generation) + ":"
        + (page_ ? page_->title : "native") + ":" + std::to_string(editing());
    for (size_t index = 0; frame && index < widgets_.size(); ++index) {
        const auto& widget = widgets_[index];
        if (!widget.item) continue;
        const auto point = get<Point>(widget.item + menu_bindings.node_position);
        const auto x = (frame->scale.x * (point.x - frame->anchor.x) + frame->position.x + frame->anchor.x) / frame->width;
        const auto y = 1.f - (frame->scale.y * (point.y - frame->anchor.y) + frame->position.y + frame->anchor.y) / frame->height;
        auto text = widget.kind == VMOD_MENU_EDIT ? "<edit>" : widget.text;
        if (text.size() == 9 && text[4] == '-') text = "<lobby code>";
        controls.push_back({{"index", index}, {"action", widget.action}, {"kind", widget.kind},
            {"text", text}, {"flags", widget.flags}, {"x", x}, {"y", y}});
        signature += ":" + std::to_string(widget.action) + ":" + std::to_string(widget.flags) + ":" + text;
    }
    Json native_cards = Json::array();
    for (const auto& card : selection_cards) {
        native_cards.push_back({{"key", card.key}, {"x", card.x}, {"y", card.y}, {"selected", card.selected}});
        signature += ":" + card.key + ":" + std::to_string(card.selected);
    }
    const auto view = std::to_string(std::hash<std::string>{}(signature));
    debug.publish({{"view", view}, {"title", page_ ? page_->title : "native"}, {"screen", unsigned(kind_)},
        {"controls", controls}, {"focused", focused}, {"transitioning", transitioning() || !available}, {"editing", editing()},
        {"selection", selection}, {"selection_cards", native_cards}, {"generation", generation}, {"window", handle}});
    auto command = debug.read("input-" + std::to_string(debug.slot()) + ".json", 600);
    if (command.empty() || command.value("id", uint64_t{}) == command_id) return;
    command_id = command.value("id", uint64_t{});
    const bool before_takeover = command.value("stamp", uint64_t{}) <= debug_cancelled_at_.load();
    if (focused || before_takeover || transitioning() || !available || command.value("view", "") != view) {
        debug.emit("input_suppressed", {{"reason", focused ? "human_focus" : before_takeover ? "pre_takeover_command" : "stale_view"}, {"id", command_id}});
        return;
    }
    const auto kind = command.value("kind", "");
    if (kind == "click") {
        const auto x = command.value("x", -1.), y = command.value("y", -1.);
        if (!(x >= 0 && x <= 1 && y >= 0 && y <= 1)) return;
        RECT rect{};
        if (!GetClientRect(window, &rect)) return;
        const auto position = MAKELPARAM(static_cast<unsigned>(x * rect.right), static_cast<unsigned>(y * rect.bottom));
        const auto pointer = RegisterWindowMessageW(L"VectorPlatform.Debug.Pointer.1");
        if (!PostMessageW(window, pointer, WM_MOUSEMOVE, position)) throw std::runtime_error("Cannot queue the personal debug pointer move");
        if (GetForegroundWindow() == window) return;
        debug_pointer_pending_ = true;
        if (!PostMessageW(window, pointer, WM_LBUTTONDOWN, position)
            || !PostMessageW(window, pointer, WM_MOUSEMOVE, position))
            throw std::runtime_error("Cannot queue the personal debug pointer press");
        debug_pointer_position_ = position;
        debug_pointer_release_at_ = debug.now() + 80;
        debug.emit("pointer_press", {{"id", command_id}, {"x", x}, {"y", y}});
    } else if (kind == "key") {
        const auto key = command.value("key", 0u);
        if (key != VK_ESCAPE && key != VK_RETURN && key != VK_F6 && key != VK_F7 && key != VK_LEFT && key != VK_RIGHT) return;
        SendMessageW(window, RegisterWindowMessageW(L"VectorPlatform.Debug.Key.1"), key, 1);
        debug_menu_key_ = key;
        debug_key_release_at_ = debug.now() + 80;
        debug.emit("key_input", {{"id", command_id}, {"key", key}});
    } else if (kind == "text" && editing()) {
        const auto text = command.value("text", std::string{});
        if (text.size() > 128) return;
        SendMessageW(window, WM_CHAR, 1, 0);
        SendMessageW(window, WM_CHAR, 8, 0);
        for (const auto code : vmod::windows::utf16(text).value_or(L"")) {
            if (GetForegroundWindow() == window) return;
            SendMessageW(window, WM_CHAR, code, 0);
        }
        SendMessageW(window, WM_CHAR, 13, 0);
        debug.emit("edit_input", {{"id", command_id}, {"characters", text.size()}});
    }
}
#endif

}