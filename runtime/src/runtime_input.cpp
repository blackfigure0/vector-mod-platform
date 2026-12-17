#include "runtime_mod.hpp"

namespace vmod {

vmod_status VMOD_CALL Runtime::Mod::register_action(void* context, vmod_string id, uint32_t key,
                                                vmod_callback callback, void* userdata, vmod_token* token) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!(mod.runtime.capabilities_ & VMOD_CAP_ACTIONS)) {
            return VMOD_NOT_SUPPORTED;
        }
        const auto identifier = checked(id, 96);
        if (!local_id(identifier) || !callback || key > 254) {
            return VMOD_INVALID_ARGUMENT;
        }
        Entry entry{};
        entry.owner = &mod;
        entry.kind = action;
        entry.value = key;
        entry.id = identifier;
        entry.callback = callback;
        entry.userdata = userdata;
        return mod.runtime.add(std::move(entry), token);
    });
}

vmod_status VMOD_CALL Runtime::Mod::remove(void* context, vmod_token token) {
    return call(context, [&](Mod& mod) {
        for (auto& entry : mod.runtime.entries_) {
            if (entry.owner == &mod && entry.token == token) {
                mod.runtime.erase(entry);
                return VMOD_OK;
            }
        }
        return VMOD_NOT_FOUND;
    });
}

vmod_status VMOD_CALL Runtime::Mod::message(void* context, vmod_string title, vmod_string text) {
    return call(context, [&](Mod& mod) {
        if (!mod.runtime.presentation_.message) {
            return VMOD_NOT_SUPPORTED;
        }
        mod.runtime.presentation_.message(checked(title, 256), checked(text));
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::sample_input(void* context, const vmod_input_request* request,
                                              vmod_input_sample* sample) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& read = mod.runtime.presentation_.sample_input;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_INPUT) || !read) {
            return VMOD_NOT_SUPPORTED;
        }
        if (!request || !sample || request->controllers > 15) {
            return VMOD_INVALID_ARGUMENT;
        }
        *sample = {};
        read(*request, *sample);
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::route_input(void* context, uint32_t mode, uint32_t actions) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& route = runtime.presentation_.route_input;
        if (!(runtime.capabilities_ & VMOD_CAP_INPUT) || !route) {
            return VMOD_NOT_SUPPORTED;
        }
        if (mode > VMOD_INPUT_CUSTOM_BACKGROUND || actions > VMOD_INPUT_ALL_ACTIONS
            || (mode < VMOD_INPUT_CUSTOM && actions)) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.input_owner_ && runtime.input_owner_ != &mod) {
            return VMOD_DUPLICATE;
        }
        if (mode == runtime.input_mode_ && actions == runtime.input_actions_) {
            return VMOD_OK;
        }
        if (const auto status = route(mode, actions); status != VMOD_OK) {
            return status;
        }
        runtime.input_owner_ = mode == VMOD_INPUT_PASS ? nullptr : &mod;
        runtime.input_mode_ = mode;
        runtime.input_actions_ = actions;
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::routed_input(void* context, uint32_t* mode, uint32_t* actions) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!(mod.runtime.capabilities_ & VMOD_CAP_INPUT)) {
            return VMOD_NOT_SUPPORTED;
        }
        if (!mode || !actions) {
            return VMOD_INVALID_ARGUMENT;
        }
        *mode = mod.runtime.input_mode_;
        *actions = mod.runtime.input_actions_;
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::save_settings(void* context, vmod_string values) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SAVE_SETTINGS) || !mod.config.save_settings) {
            return VMOD_NOT_SUPPORTED;
        }
        mod.config.settings = mod.config.save_settings(checked(values));
        return VMOD_OK;
    }, "save_settings");
}

vmod_status VMOD_CALL Runtime::Mod::set_player_model(void* context, const vmod_player_model* model) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_player_model;
        if (!(runtime.capabilities_ & VMOD_CAP_PLAYER_MODEL) || !set) {
            return VMOD_NOT_SUPPORTED;
        }
        if (model && !valid_model(model->body, model->layers)) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.player_model_owner_ && runtime.player_model_owner_ != &mod) {
            return VMOD_DUPLICATE;
        }
        if (!model && !runtime.player_model_owner_) {
            return VMOD_OK;
        }
        const auto result = set(model);
        if (result == VMOD_OK) {
            runtime.player_model_owner_ = model ? &mod : nullptr;
        }
        return result;
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_game_profile(void* context, vmod_game_profile* profile) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& get = mod.runtime.presentation_.get_game_profile;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_TWEAKS) || !get) {
            return VMOD_NOT_SUPPORTED;
        }
        if (!profile) {
            return VMOD_INVALID_ARGUMENT;
        }
        *profile = {};
        return get(*profile);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_tweaks(void* context, uint32_t flags, vmod_string reserved_profile) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_tweaks;
        if (!(runtime.capabilities_ & VMOD_CAP_TWEAKS) || !set) {
            return VMOD_NOT_SUPPORTED;
        }
        static_cast<void>(checked(reserved_profile, 0));
        const auto allowed = VMOD_TWEAK_BACKGROUND_PLAY | VMOD_TWEAK_HIDE_TUTORIALS
            | ((runtime.capabilities_ & VMOD_CAP_SKIP_INTRO) ? VMOD_TWEAK_SKIP_INTRO : 0)
            | ((runtime.capabilities_ & VMOD_CAP_GAMEPLAY_BUTTONS) ? VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS : 0)
            | ((runtime.capabilities_ & VMOD_CAP_FAST_LOADING) ? VMOD_TWEAK_FAST_LOADING : 0);
        if (flags & ~allowed) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.tweaks_owner_ && runtime.tweaks_owner_ != &mod) {
            return VMOD_DUPLICATE;
        }
        const bool enabled = flags != 0;
        if (!enabled && !runtime.tweaks_owner_) {
            return VMOD_OK;
        }
        const auto result = set(runtime.effective_tweaks(flags), {});
        if (result == VMOD_OK) {
            runtime.tweaks_owner_ = enabled ? &mod : nullptr;
            runtime.tweak_flags_ = flags;
            runtime.tweaks_pending_ = false;
        }
        return result;
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_tutorial_suppression(void* context, uint32_t enabled) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        if (!(runtime.capabilities_ & VMOD_CAP_TUTORIAL_SUPPRESSION) || !runtime.presentation_.set_tweaks) {
            return VMOD_NOT_SUPPORTED;
        }
        if (enabled > 1) return VMOD_INVALID_ARGUMENT;
        const bool previous = mod.suppress_tutorials;
        const auto previous_flags = runtime.effective_tweaks(runtime.tweak_flags_);
        mod.suppress_tutorials = enabled != 0;
        if (!runtime.tweaks_pending_ && runtime.effective_tweaks(runtime.tweak_flags_) == previous_flags) {
            return VMOD_OK;
        }
        const auto result = runtime.apply_tweaks();
        if (result != VMOD_OK) mod.suppress_tutorials = previous;
        return result;
    });
}

}