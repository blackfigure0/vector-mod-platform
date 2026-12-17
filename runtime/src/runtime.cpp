#include "runtime_mod.hpp"

namespace vmod {

Runtime::Runtime(RuntimePresentation presentation, uint64_t capabilities)
    : presentation_(std::move(presentation)), capabilities_(capabilities | VMOD_CAP_INPUT_BINDINGS) {}

Runtime::~Runtime() { shutdown(); }

void Runtime::diagnose(const Mod& mod, std::string_view operation, vmod_status status,
                       std::string_view reason, uint64_t identity) const noexcept {
    if (!presentation_.log) return;
    try {
        std::string message = "Vector Platform: mod=";
        message += std::string_view(mod.config.id).substr(0, 96);
        message += " operation=";
        message += operation.substr(0, 96);
        message += " generation=" + std::to_string(generation_);
        message += " identity=" + std::to_string(identity);
        message += " status=" + std::to_string(status);
        message += " reason=";
        for (const auto character : reason.substr(0, 192)) {
            message += static_cast<unsigned char>(character) < 32 ? ' ' : character;
        }
        message += '\n';
        presentation_.log(message);
    } catch (...) {
        std::fputs("Vector Platform: unable to log a mod failure\n", stderr);
    }
}

uint32_t Runtime::effective_tweaks(uint32_t flags) const noexcept {
    const auto suppressed = std::ranges::any_of(mods_, [](const auto& mod) {
        return mod->enabled && mod->suppress_tutorials;
    });
    return flags | (suppressed ? VMOD_TWEAK_HIDE_TUTORIALS : 0);
}

vmod_status Runtime::apply_tweaks() noexcept {
    try {
        const auto status = presentation_.set_tweaks(effective_tweaks(tweak_flags_), {});
        if (status == VMOD_OK) tweaks_pending_ = false;
        return status;
    } catch (...) {
        return VMOD_START_FAILED;
    }
}

bool Runtime::owner_thread() const noexcept {
    return thread_ == std::this_thread::get_id();
}

vmod_status Runtime::start(ModConfig config, vmod_start_fn start_mod, vmod_stop_fn stop_mod) {
    if (!owner_thread() || closed_ || dispatch_depth_) {
        return VMOD_STOPPED;
    }
    if (!start_mod || !local_id(config.id)) {
        return VMOD_INVALID_ARGUMENT;
    }
    if (mods_.size() >= 64) {
        return VMOD_LIMIT;
    }
    if (std::ranges::any_of(mods_, [&](const auto& mod) { return mod->config.id == config.id; })) {
        return VMOD_DUPLICATE;
    }
    if (!config.resources.empty()) {
        config.resources = std::filesystem::canonical(config.resources);
    }
    mods_.push_back(std::unique_ptr<Mod>(new Mod{*this, std::move(config), stop_mod}));
    auto& mod = *mods_.back();
    vmod_status result = VMOD_START_FAILED;
    try {
        result = start_mod(&mod.api);
    } catch (const std::exception& error) {
        diagnose(mod, "vmod_start", VMOD_START_FAILED, error.what());
    } catch (...) {
        diagnose(mod, "vmod_start", VMOD_START_FAILED, "Unknown exception");
    }
    if (result != VMOD_OK) {
        stop(mod.config.id);
    }
    return result;
}

void Runtime::remove_registrations(Mod& mod) noexcept {
    for (auto& entry : entries_) {
        if (entry.owner != &mod) continue;
        erase(entry);
    }
    if (menu_owner_ == &mod) close_menu_page();
    if (menu_input_owner_ == &mod) {
        menu_input_owner_ = nullptr;
        menu_input_actions_ = 0;
    }
    mod.artworks.clear();
    mod.input_binding_count = 0;
}

void Runtime::release_tweaks(Mod& mod) noexcept {
    if (tweaks_owner_ != &mod && !mod.suppress_tutorials) return;
    if (tweaks_owner_ == &mod) {
        tweaks_owner_ = nullptr;
        tweak_flags_ = 0;
    }
    mod.suppress_tutorials = false;
    const auto status = apply_tweaks();
    tweaks_pending_ = status != VMOD_OK;
    if (tweaks_pending_) diagnose(mod, "release_tweaks", status, "Pending restoration");
}

vmod_status Runtime::stop(std::string_view id) noexcept {
    if (!owner_thread() || dispatch_depth_) return VMOD_STOPPED;
    const auto it = std::ranges::find_if(mods_, [&](const auto& mod) { return mod->config.id == id; });
    if (it == mods_.end()) return VMOD_NOT_FOUND;

    auto& mod = **it;
    const bool first_stop = std::exchange(mod.enabled, false);
    if (!first_stop && !mod.release_pending) return VMOD_OK;
    if (first_stop) remove_registrations(mod);

    const auto status = release_presentation(mod, first_stop);
    mod.release_pending = status != VMOD_OK;
    if (first_stop && mod.stop) {
        try {
            mod.stop();
        } catch (const std::exception& error) {
            diagnose(mod, "vmod_stop", VMOD_START_FAILED, error.what());
            return VMOD_START_FAILED;
        } catch (...) {
            diagnose(mod, "vmod_stop", VMOD_START_FAILED, "Unknown exception");
            return VMOD_START_FAILED;
        }
    }
    return status;
}

bool Runtime::shutdown() noexcept {
    if (!owner_thread() || dispatch_depth_) return false;
    closed_ = true;
    if (tweaks_pending_) static_cast<void>(apply_tweaks());
    for (auto it = mods_.rbegin(); it != mods_.rend(); ++it) {
        stop((*it)->config.id);
    }
    return !tweaks_pending_ && std::ranges::none_of(mods_, [](const auto& mod) { return mod->release_pending; });
}

vmod_status Runtime::add(Entry entry, vmod_token* token) {
    if (!token) {
        return VMOD_INVALID_ARGUMENT;
    }
    Entry* available = nullptr;
    for (auto& current : entries_) {
        if (!current.owner && !available) {
            available = &current;
        }
        if (current.owner == entry.owner && current.kind == entry.kind
            && !entry.id.empty() && current.id == entry.id
            && (entry.kind != button || current.value == entry.value)) {
            return VMOD_DUPLICATE;
        }
    }
    if (!available) {
        return VMOD_LIMIT;
    }
    if (entry.kind == button) {
        if (button_counts_[entry.value] >= presentation_.button_limit) {
            return VMOD_LIMIT;
        }
        ++button_revision_;
        ++button_counts_[entry.value];
    }
    entry.token = next_token_++;
    *token = entry.token;
    *available = std::move(entry);
    if (available->kind == subscription) {
        const auto index = static_cast<size_t>(available - entries_.data());
        subscriptions_[available->value][index / 64] |= uint64_t{1} << (index % 64);
        ++subscription_counts_[available->value];
    }
    return VMOD_OK;
}

void Runtime::erase(Entry& entry) noexcept {
    if (entry.kind == button) {
        ++button_revision_;
        --button_counts_[entry.value];
    } else if (entry.kind == subscription) {
        const auto index = static_cast<size_t>(&entry - entries_.data());
        subscriptions_[entry.value][index / 64] &= ~(uint64_t{1} << (index % 64));
        --subscription_counts_[entry.value];
    }
    entry = {};
}

void Runtime::invoke(Entry& entry, const vmod_event* event) noexcept {
    auto* const owner = entry.owner;
    const auto operation = event ? "event_callback" : entry.kind == button ? "button_callback" : "action_callback";
    const auto identity = event ? event->kind : entry.token;
    ++dispatch_depth_;
    bool failed = false;
    try {
        if (event) {
            entry.event_callback(entry.userdata, event);
        } else {
            entry.callback(entry.userdata);
        }
    } catch (const std::exception& error) {
        diagnose(*owner, operation, VMOD_START_FAILED, error.what(), identity);
        failed = true;
    } catch (...) {
        diagnose(*owner, operation, VMOD_START_FAILED, "Unknown exception", identity);
        failed = true;
    }
    --dispatch_depth_;
    if (failed) {
        stop(owner->config.id);
    }
}

bool Runtime::has_subscribers(uint32_t event) const noexcept {
    return owner_thread() && !closed_ && event < subscription_counts_.size() && subscription_counts_[event] != 0;
}

void Runtime::publish(const vmod_event& event) noexcept {
    if (!owner_thread() || closed_ || dispatch_depth_ || event.size != sizeof(vmod_event)
        || event.generation == 0 || event.generation < generation_
        || event.sequence <= last_sequence_) {
        return;
    }
    generation_ = event.generation;
    last_sequence_ = event.sequence;
    if (event.kind == VMOD_EVENT_FRAME) {
        if (tweaks_pending_) static_cast<void>(apply_tweaks());
        for (const auto& mod : mods_) {
            if (mod->release_pending) mod->release_pending = release_presentation(*mod, false) != VMOD_OK;
        }
    }
    if (event.kind >= subscriptions_.size()) return;
    const auto end_token = next_token_;
    if (subscription_counts_[event.kind] > sparse_subscription_limit) {
        for (auto& entry : entries_) {
            if (entry.kind == subscription && entry.value == event.kind && entry.token < end_token) {
                invoke(entry, &event);
            }
        }
        return;
    }
    for (size_t word = 0; word < subscriptions_[event.kind].size(); ++word) {
        auto slots = subscriptions_[event.kind][word];
        while (slots) {
            const auto index = word * 64 + std::countr_zero(slots);
            slots &= slots - 1;
            auto& entry = entries_[index];
            if (entry.kind == subscription && entry.value == event.kind && entry.token < end_token) {
                invoke(entry, &event);
            }
        }
    }
}

void Runtime::activate(vmod_token token) noexcept {
    if (!owner_thread() || closed_ || dispatch_depth_) {
        return;
    }
    for (auto& entry : entries_) {
        if (entry.kind == button && entry.token == token) {
            invoke(entry);
            return;
        }
    }
}

void Runtime::invoke_key(uint32_t key) noexcept {
    if (!owner_thread() || closed_ || dispatch_depth_ || !key) {
        return;
    }
    const auto end_token = next_token_;
    for (auto& entry : entries_) {
        if (entry.kind == action && entry.value == key && entry.token < end_token) {
            invoke(entry);
        }
    }
}

std::vector<Button> Runtime::buttons(bool options) const {
    return buttons(options ? MenuScreen::options : MenuScreen::main);
}

std::vector<Button> Runtime::buttons(MenuScreen screen) const {
    std::vector<Button> buttons;
    if (owner_thread() && !closed_) {
        for (const auto& entry : entries_) {
            if (entry.kind == button && entry.value == static_cast<uint32_t>(screen)) {
                buttons.push_back({entry.token, entry.label, entry.position, entry.image, entry.image_width, entry.image_height});
            }
        }
    }
    std::ranges::stable_sort(buttons, {}, &Button::position);
    return buttons;
}

void Runtime::close_menu_page() noexcept {
    if (menu_page_) {
        menu_page_.reset();
        menu_owner_ = nullptr;
        ++menu_revision_;
    }
}

void Runtime::set_menu_available(bool available) noexcept {
    if (!owner_thread() || closed_) return;
    menu_available_ = available;
    if (!available) menu_action(0);
}

void Runtime::menu_action(uint32_t action_id, std::string_view text, bool committed_edit) noexcept {
    if (!owner_thread() || closed_ || dispatch_depth_ || !menu_page_) return;
    const bool navigation = ((menu_page_->flags & VMOD_MENU_NAVIGATE)
        && (action_id == VMOD_MENU_PREVIOUS || action_id == VMOD_MENU_NEXT))
        || ((menu_page_->flags & VMOD_MENU_CUSTOM_BACK) && action_id == VMOD_MENU_BACK);
    if (action_id && !navigation && std::ranges::none_of(menu_page_->controls, [&](const MenuControl& control) {
            return control.action == action_id && (!(control.flags & VMOD_MENU_DISABLED)
                || (committed_edit && (control.flags & VMOD_MENU_ACCEPTS_DRAFT)));
        })) return;
    auto* const owner = menu_owner_;
    const auto callback = menu_page_->callback;
    auto* const userdata = menu_page_->userdata;
    if (!action_id) close_menu_page();
    ++dispatch_depth_;
    bool failed = false;
    try {
        callback(userdata, action_id, {text.empty() ? "" : text.data(), static_cast<uint32_t>(text.size())});
    } catch (const std::exception& error) {
        diagnose(*owner, "menu_callback", VMOD_START_FAILED, error.what(), action_id);
        failed = true;
    } catch (...) {
        diagnose(*owner, "menu_callback", VMOD_START_FAILED, "Unknown exception", action_id);
        failed = true;
    }
    --dispatch_depth_;
    if (failed) stop(owner->config.id);
}

}