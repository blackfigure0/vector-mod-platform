#ifndef VMOD_SDK_HPP
#define VMOD_SDK_HPP

#include <vmod/abi/v1.h>

#include <cstddef>
#include <limits>
#include <optional>
#include <string_view>
#include <utility>

namespace vmod {

inline vmod_string view(std::string_view text) noexcept {
    if (text.size() > std::numeric_limits<uint32_t>::max()) {
        return {nullptr, 1};
    }
    return {text.data(), static_cast<uint32_t>(text.size())};
}

namespace detail {

struct CapabilityExtent {
    uint64_t mask;
    size_t end;
};

#define VMOD_CAPABILITY_EXTENT(mask, member) {mask, offsetof(vmod_api, member) + sizeof(vmod_api::member)}
inline constexpr CapabilityExtent capability_extents[]{
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_LAUNCHER_UI | VMOD_CAP_GAME_UI, add_button),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_ACTIONS, register_action),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_INPUT, routed_input),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SAVE_SETTINGS, save_settings),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_OPTIONS_UI, add_options_button),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_PLAYER_MODEL, set_player_model),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO | VMOD_CAP_GAMEPLAY_BUTTONS | VMOD_CAP_FAST_LOADING,
                           set_tweaks),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SCENE, draw_scene),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SCENE_ACTORS, set_scene_camera),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_MENU_PAGE, get_menu_language),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_GAME_WINDOW, get_game_window),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_STORE_UI, add_store_button),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_POPULATION, set_population),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_STORE_PRICES, set_store_prices),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_NATIVE_ACTORS, draw_remote_actors),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_LOCAL_AIM, set_local_aim),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_HUNTER_PROJECTILES, draw_hunter_projectiles),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_STYLED_HUD, draw_styled_scene),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_STYLED_MENU, invoke_store_action),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_HUNTER_EFFECTS, set_hunter_effects),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_TUTORIAL_SUPPRESSION, set_tutorial_suppression),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_MENU_LAYOUT, set_menu_input),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_INPUT_BINDINGS, read_input_bindings),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SCENE_OPACITY, draw_styled_scene_with_opacity),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_LOCAL_POSE, set_local_pose),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_LOCAL_RUN_SPEED, set_local_run_speed),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SCENE_BEFORE_DRAW, subscribe),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SCENE_AWARDS, get_scene_awards),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_CAMERA_VIEW, set_camera_view_percent),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_PLAYER_OPACITY, draw_styled_scene_with_polygon_opacities),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_HUNTER_INDICATOR, set_hunter_indicator_hidden),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_TRICK_ACCESS, set_trick_access),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_INFECTED_OUTFIT, scene_actor_action),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_INFECTED_MODEL_PREPARE, scene_actor_action),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_SCENE, set_simulation_scene),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_RUNNERS, get_simulation_runner),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_RESULT, scene_actor_action),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_EFFECTS, set_simulation_scene),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_MODEL_RUNNERS, get_simulation_model_runner),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_ACTOR_STATE, set_simulation_scene),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_SIMULATED_MODEL_POINTS, get_simulation_model),
    VMOD_CAPABILITY_EXTENT(VMOD_CAP_PREDICTED_ITEM_EFFECTS, set_simulation_scene),
};
#undef VMOD_CAPABILITY_EXTENT

}

inline bool supports(const vmod_api* api, uint64_t capabilities) noexcept {
    if (!api || api->abi_version != VMOD_ABI_VERSION || api->size < offsetof(vmod_api, sample_input)
        || (api->capabilities & capabilities) != capabilities) {
        return false;
    }
    if (api->size >= sizeof(vmod_api)) return true;
    for (const auto& requirement : detail::capability_extents) {
        if ((capabilities & requirement.mask) && api->size < requirement.end) return false;
    }
    return true;
}

inline std::optional<bool> bool_setting(const vmod_api& api, std::string_view key) noexcept {
    char value[6]{};
    uint32_t size = 0;
    if (api.get_setting(api.context, view(key), value, sizeof(value), &size) != VMOD_OK) {
        return std::nullopt;
    }
    if (size == 5 && std::string_view(value, 4) == "true") {
        return true;
    }
    if (size == 6 && std::string_view(value, 5) == "false") {
        return false;
    }
    return std::nullopt;
}

class Registration final {
public:
    Registration() = default;
    Registration(const vmod_api& api, vmod_token token) noexcept : api_(&api), token_(token) {}
    Registration(const Registration&) = delete;
    Registration& operator=(const Registration&) = delete;

    Registration(Registration&& other) noexcept
        : api_(std::exchange(other.api_, nullptr)), token_(other.token_) {}

    Registration& operator=(Registration&& other) noexcept {
        if (this != &other) {
            reset();
            api_ = std::exchange(other.api_, nullptr);
            token_ = other.token_;
        }
        return *this;
    }

    ~Registration() { reset(); }

    void reset() noexcept {
        if (const auto* api = std::exchange(api_, nullptr)) {
            api->remove(api->context, token_);
        }
    }

private:
    const vmod_api* api_ = nullptr;
    vmod_token token_ = 0;
};

}

#endif