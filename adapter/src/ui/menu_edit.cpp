#include "menu_native.hpp"

namespace vector_platform::game {
using namespace menu_native;

void Menu::refresh_edit() {
    auto& widget = widgets_[edit_->widget];
    const auto text = vmod::windows::utf8(edit_->value).value();
    write_label(widget, edit_->select_all ? "[ " + text + " ]" : text + "|");
}

bool Menu::widget_enabled(const Widget& widget) const noexcept {
    return !(widget.flags & VMOD_MENU_DISABLED) || (edit_ && (widget.flags & VMOD_MENU_ACCEPTS_DRAFT));
}

void Menu::refresh_draft_buttons() {
    for (const auto& widget : widgets_) {
        if (widget.item && (widget.flags & VMOD_MENU_ACCEPTS_DRAFT))
            menu_bindings.set_item_enabled.of(widget.item)(widget.item, widget_enabled(widget));
    }
}

std::optional<MenuClick> Menu::finish_edit(bool commit) {
    if (!edit_) return {};
    const auto& widget = widgets_[edit_->widget];
    auto text = commit ? vmod::windows::utf8(edit_->value).value() : std::string{};
    edit_.reset();
    write_label(widget, widget.text);
    refresh_draft_buttons();
    if (commit) return MenuClick{0, widget.action, std::move(text)};
    return {};
}

MenuPointerInput Menu::consume_click() {
    const auto item = pressed.exchange(0);
    if (item) debug_pointer_pending_ = false;
    if (!item || transitioning()) return {};
    if (item == update_item_) return {{}, MenuClick{0, 0, {}, true}};
    for (size_t index = 0; index < widgets_.size(); ++index) {
        const auto& widget = widgets_[index];
        if (widget.item != item) continue;
        if (!widget_enabled(widget)) return {};
        const bool commit = page_ && (page_->flags & VMOD_MENU_COMMIT_EDIT_ON_CLICK);
        if (commit && edit_ && edit_->widget == index) return {};
        auto edit = finish_edit(commit);
        if (widget.kind == VMOD_MENU_EDIT) {
            auto decoded = vmod::windows::utf16(widget.text);
            if (!decoded) {
                OutputDebugStringA("Vector Platform: invalid UTF-8 in menu edit field\n");
                return {std::move(edit), {}};
            }
            edit_ = Edit{index, std::move(*decoded)};
            refresh_edit();
            refresh_draft_buttons();
            return {std::move(edit), {}};
        }
        return {std::move(edit), MenuClick{widget.token, widget.action, {}}};
    }
    return {};
}

void Menu::cancel_automation() noexcept {
    debug_cancelled_at_ = GetTickCount64();
    if (debug_pointer_pending_.exchange(false)) pressed = 0;
}

std::optional<MenuClick> Menu::key(wchar_t code) {
    if (transitioning()) return {};
    if (!page_ && !navigation_.empty()) {
        if (code == 0xf001 || code == 0xf003) focus_ = (focus_ + navigation_.size() - 1) % navigation_.size();
        else if (code == 0xf002 || code == 0xf004) focus_ = (focus_ + 1) % navigation_.size();
        else if (code == L' ' || code == L'\r') {
            const auto node = navigation_[focus_];
            const auto widget = std::ranges::find(widgets_, node, &Widget::item);
            if (widget != widgets_.end()) return MenuClick{widget->token};
            menu_bindings.activate_item.of(node)(node);
        }
        for (size_t index = 0; index < navigation_.size(); ++index) {
            const auto& selection = index == focus_ ? menu_bindings.select_item : menu_bindings.unselect_item;
            selection.of(navigation_[index])(navigation_[index]);
        }
        return {};
    }
    if (!page_) return {};
    if (!edit_ && code == 27 && (page_->flags & VMOD_MENU_CUSTOM_BACK))
        return MenuClick{0, static_cast<uint32_t>(VMOD_MENU_BACK)};
    if (!edit_ && (page_->flags & VMOD_MENU_NAVIGATE) && (code == 0xf001 || code == 0xf002)) {
        return MenuClick{0, static_cast<uint32_t>(code == 0xf001 ? VMOD_MENU_PREVIOUS : VMOD_MENU_NEXT)};
    }
    if (!edit_ && (code == L' ' || code == L'\r')) {
        const auto primary = std::ranges::find_if(widgets_, [](const Widget& widget) {
            return (widget.flags & VMOD_MENU_PRIMARY) && !(widget.flags & VMOD_MENU_DISABLED);
        });
        if (primary != widgets_.end()) return MenuClick{primary->token, primary->action};
    }
    if (!edit_) return code == 27 ? std::optional<MenuClick>{MenuClick{}} : std::nullopt;
    auto& edit = *edit_;
    const auto high = std::exchange(edit.high_surrogate, wchar_t{});
    if (code >= 0xD800 && code <= 0xDBFF) {
        edit.high_surrogate = code;
        return {};
    }
    if (code == L'\r' || code == 27) {
        return finish_edit(code == L'\r');
    } else if (code == 1) {
        edit.select_all = true;
        refresh_edit();
    } else if (code == L'\b') {
        if (edit.select_all) edit.value.clear();
        else if (!edit.value.empty()) {
            const auto last = edit.value.back();
            edit.value.pop_back();
            if (last >= 0xDC00 && last <= 0xDFFF && !edit.value.empty()
                && edit.value.back() >= 0xD800 && edit.value.back() <= 0xDBFF) edit.value.pop_back();
        }
        edit.select_all = false;
        refresh_edit();
    } else if (code >= 32 && code != 127) {
        const bool pair = code >= 0xDC00 && code <= 0xDFFF;
        if (pair && !high) return {};
        if (edit.select_all) edit.value.clear();
        edit.select_all = false;
        if (edit.value.size() + (pair ? 2 : 1) > 128) return {};
        if (pair) edit.value.push_back(high);
        edit.value.push_back(code);
        refresh_edit();
    }
    return {};
}

}