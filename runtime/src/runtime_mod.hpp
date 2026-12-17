#pragma once

#include <vmod/runtime.hpp>
#include <vmod/controller_buttons.hpp>
#include <vmod/menu_png.hpp>

#include <algorithm>
#include <set>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <span>
#include <stdexcept>
#include <utility>
#include <fstream>

namespace vmod {
namespace dispatch {

constexpr uint32_t subscription = 1;
constexpr uint32_t button = 2;
constexpr uint32_t action = 3;
constexpr size_t sparse_subscription_limit = 32;

inline std::string_view checked(vmod_string input, uint32_t limit = 4096) {
    if (input.size > limit || (!input.data && input.size != 0)) {
        throw std::invalid_argument("invalid string");
    }
    const std::string_view value = input.size ? std::string_view{input.data, input.size} : std::string_view{};
    if (value.find('\0') != std::string_view::npos) {
        throw std::invalid_argument("embedded zero");
    }
    return value;
}

inline vmod_status copy_text(std::string_view value, char* output, uint32_t capacity, uint32_t* size) {
    if (!size) {
        return VMOD_INVALID_ARGUMENT;
    }
    *size = static_cast<uint32_t>(value.size() + 1);
    if (!output || capacity < *size) {
        return VMOD_BUFFER_TOO_SMALL;
    }
    if (!value.empty()) {
        std::memcpy(output, value.data(), value.size());
    }
    output[value.size()] = '\0';
    return VMOD_OK;
}

inline bool inside(const std::filesystem::path& root, const std::filesystem::path& file) {
    const auto relative = file.lexically_relative(root);
    return !relative.empty() && !relative.is_absolute() && *relative.begin() != "..";
}

inline vmod_status resolve_resource(const std::filesystem::path& root, vmod_string input, std::filesystem::path& file) {
    const auto utf8_path = checked(input, 240);
    if (utf8_path.empty()) return VMOD_INVALID_ARGUMENT;
    const std::filesystem::path relative(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8_path.data()), utf8_path.size()));
    if (relative.has_root_path() || std::ranges::any_of(relative, [](const auto& part) { return part == ".."; })) {
        return VMOD_INVALID_ARGUMENT;
    }
    if (root.empty()) return VMOD_NOT_FOUND;
    std::error_code error;
    file = std::filesystem::canonical(root / relative, error);
    if (error || !inside(root, file) || !std::filesystem::is_regular_file(file, error)) return VMOD_NOT_FOUND;
    return VMOD_OK;
}

inline bool local_id(std::string_view id) {
    return !id.empty() && std::ranges::all_of(id, [](char ch) {
        return (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')
            || ch == '-' || ch == '_' || ch == '.';
    });
}

inline bool valid_model(uint32_t body, uint32_t layers) noexcept {
    constexpr auto top = VMOD_MODEL_SHIRT | VMOD_MODEL_LAYER_2;
    constexpr auto allowed = VMOD_MODEL_CAP | top | VMOD_MODEL_SHORTS | VMOD_MODEL_SCARF | VMOD_MODEL_TAIL;
    return body <= VMOD_MODEL_GIRL && !(layers & ~allowed) && (layers & top) != top
        && (body != VMOD_MODEL_HUNTER || !layers) && (body == VMOD_MODEL_GIRL || !(layers & VMOD_MODEL_TAIL));
}

}

using namespace dispatch;

struct Runtime::Mod {
    Runtime& runtime;
    ModConfig config;
    vmod_stop_fn stop;
    bool enabled = true;
    bool release_pending = false;
    bool suppress_tutorials = false;
    struct Artwork { std::string path; float width, height; MenuPngHeader header; };
    std::map<uint32_t, Artwork> artworks;
    std::array<vmod_action_binding, VMOD_BINDING_LIMIT> input_bindings{};
    uint32_t input_binding_count = 0;

    template<typename Function>
    static vmod_status call(void* context, Function function, std::string_view operation = {},
                            std::string_view caller = __builtin_FUNCTION()) noexcept {
        auto& mod = *static_cast<Mod*>(context);
        if (!mod.runtime.owner_thread() || !mod.enabled) {
            return VMOD_STOPPED;
        }
        try {
            return function(mod);
        } catch (const std::invalid_argument& error) {
            if (!operation.empty()) mod.runtime.diagnose(mod, operation, VMOD_INVALID_ARGUMENT, error.what());
            return VMOD_INVALID_ARGUMENT;
        } catch (const std::exception& error) {
            mod.runtime.diagnose(mod, operation.empty() ? caller : operation, VMOD_START_FAILED, error.what());
            return VMOD_START_FAILED;
        } catch (...) {
            mod.runtime.diagnose(mod, operation.empty() ? caller : operation,
                                 VMOD_START_FAILED, "Unknown exception");
            return VMOD_START_FAILED;
        }
    }

    static vmod_status VMOD_CALL log(void* context, vmod_string text);
    static vmod_status VMOD_CALL setting(void* context, vmod_string key, char* output,
                                        uint32_t capacity, uint32_t* size);
    static vmod_status VMOD_CALL resource(void* context, vmod_string path, char* output,
                                         uint32_t capacity, uint32_t* size);
    static vmod_status VMOD_CALL subscribe(void* context, uint32_t event, vmod_event_callback callback,
                                          void* userdata, vmod_token* token);
    static vmod_status VMOD_CALL add_button(void* context, vmod_string id, vmod_string label,
                                           vmod_callback callback, void* userdata, vmod_token* token);
    static vmod_status VMOD_CALL add_options_button(void* context, vmod_string id, vmod_string label,
                                                    vmod_callback callback, void* userdata, vmod_token* token);
    static vmod_status VMOD_CALL add_store_button(void* context, vmod_string id, vmod_string label,
                                                  vmod_callback callback, void* userdata, vmod_token* token);
    static vmod_status add_menu_button(void* context, vmod_string id, vmod_string label, vmod_callback callback,
                                       void* userdata, vmod_token* token, MenuScreen screen, uint64_t capability);
    static vmod_status VMOD_CALL register_menu_art(void* context, const vmod_menu_artwork* input, uint32_t* output);
    static vmod_status VMOD_CALL add_menu_entry(void* context, const vmod_menu_entry* input,
                                               vmod_callback callback, void* userdata, vmod_token* token);
    static vmod_status VMOD_CALL set_menu_input(void* context, uint32_t actions);
    static vmod_status VMOD_CALL show_menu_page(void* context, const vmod_menu_page* input);
    static vmod_status VMOD_CALL show_styled_menu_page(void* context, const vmod_styled_menu_page* input);
    static vmod_status VMOD_CALL get_menu_surface(void* context, vmod_menu_surface* output);
    static vmod_status VMOD_CALL invoke_store_action(void* context, uint32_t command);
    static vmod_status VMOD_CALL get_menu_language(void* context, char* output);
    static vmod_status VMOD_CALL get_game_window(void* context, uintptr_t* output);
    static vmod_status VMOD_CALL set_population(void* context, const vmod_population* value);
    static vmod_status VMOD_CALL set_store_prices(void* context, uint32_t enabled);
    static bool valid_remote_actor(const vmod_remote_actor& actor, uint64_t capabilities) noexcept;
    static vmod_status submit_remote_actors(void* context, uint64_t generation,
                                            const vmod_remote_actor* actors, uint32_t count, float opacity,
                                            const float* opacities = nullptr, bool individual = false);
    static vmod_status VMOD_CALL draw_remote_actors(void* context, uint64_t generation,
                                                    const vmod_remote_actor* actors, uint32_t count);
    static vmod_status VMOD_CALL draw_remote_actors_with_opacity(void* context, uint64_t generation,
        const vmod_remote_actor* actors, uint32_t count, float opacity);
    static vmod_status VMOD_CALL draw_remote_actors_with_opacities(void* context, uint64_t generation,
        const vmod_remote_actor* actors, uint32_t count, const float* opacities);
    static vmod_status VMOD_CALL register_action(void* context, vmod_string id, uint32_t key,
                                                vmod_callback callback, void* userdata, vmod_token* token);
    static vmod_status VMOD_CALL remove(void* context, vmod_token token);
    static vmod_status VMOD_CALL message(void* context, vmod_string title, vmod_string text);
    static vmod_status VMOD_CALL sample_input(void* context, const vmod_input_request* request,
                                              vmod_input_sample* sample);
    static vmod_status VMOD_CALL route_input(void* context, uint32_t mode, uint32_t actions);
    static vmod_status VMOD_CALL routed_input(void* context, uint32_t* mode, uint32_t* actions);
    static vmod_status VMOD_CALL save_settings(void* context, vmod_string values);
    static vmod_status VMOD_CALL set_player_model(void* context, const vmod_player_model* model);
    static vmod_status VMOD_CALL get_game_profile(void* context, vmod_game_profile* profile);
    static vmod_status VMOD_CALL set_tweaks(void* context, uint32_t flags, vmod_string reserved_profile);
    static vmod_status VMOD_CALL set_tutorial_suppression(void* context, uint32_t enabled);
    static vmod_status VMOD_CALL get_scene_frame(void* context, vmod_scene_frame* frame);
    static vmod_status VMOD_CALL get_scene_mesh(void* context, uint32_t revision, vmod_scene_mesh* mesh);
    static vmod_status VMOD_CALL request_scene(void* context, uint64_t generation, uint32_t kind,
                                               vmod_string level, vmod_token* token);
    static vmod_status VMOD_CALL poll_scene(void* context, vmod_token token, uint32_t* result);
    static vmod_status VMOD_CALL set_scene_control(void* context, uint64_t generation, uint32_t flags);
    static bool valid_draw(const vmod_scene_draw& scene);
    static bool valid_label_styles(const vmod_scene_draw& scene, const vmod_draw_label_style* styles);
    static vmod_status submit_scene(void* context, const vmod_scene_draw* scene,
                                    const vmod_draw_label_style* styles, bool styled,
                                    uint32_t phantom_polygons = 0, float opacity = 1.f,
                                    std::span<const vmod_polygon_opacity> groups = {});
    static vmod_status VMOD_CALL draw_scene(void* context, const vmod_scene_draw* scene);
    static vmod_status VMOD_CALL draw_styled_scene(void* context, const vmod_scene_draw* scene,
                                                   const vmod_draw_label_style* styles);
    static vmod_status VMOD_CALL draw_styled_scene_with_opacity(void* context, const vmod_scene_draw* scene,
        const vmod_draw_label_style* styles, uint32_t phantom_polygons, float opacity);
    static vmod_status VMOD_CALL draw_styled_scene_with_polygon_opacities(void* context, const vmod_scene_draw* scene,
        const vmod_draw_label_style* styles, const vmod_polygon_opacity* groups, uint32_t count);
    static vmod_status VMOD_CALL get_scene_actor(void* context, vmod_scene_actor* actor);
    static vmod_status VMOD_CALL scene_actor_action(void* context, uint64_t generation, uint32_t kind);
    static vmod_status VMOD_CALL set_scene_camera(void* context, uint64_t generation, const double* target);
    static vmod_status VMOD_CALL set_local_aim(void* context, uint64_t generation, float weight);
    static vmod_status VMOD_CALL set_local_pose(void* context, const vmod_local_pose* pose);
    static vmod_status VMOD_CALL draw_hunter_projectiles(void* context, uint64_t generation,
                                                         const vmod_hunter_projectile* data, uint32_t count);
    static vmod_status VMOD_CALL set_hunter_effects(void* context, uint64_t generation, uint64_t scope,
                                                   const vmod_hunter_effect* data, uint32_t count);
    static vmod_status VMOD_CALL publish_input_bindings(void* context, const vmod_action_binding* input,
                                                        uint32_t count);
    static vmod_status VMOD_CALL read_input_bindings(void* context, vmod_string publisher,
                                                     vmod_action_binding* output, uint32_t count);
    static vmod_status VMOD_CALL set_local_run_speed(void* context, uint64_t generation, float multiplier);
    static vmod_status VMOD_CALL get_scene_awards(void* context, vmod_scene_awards* awards);
    static vmod_status VMOD_CALL set_camera_view_percent(void* context, int32_t percent);
    static vmod_status VMOD_CALL set_hunter_indicator_hidden(void* context, uint32_t hidden);
    static vmod_status VMOD_CALL set_trick_access(void* context, uint32_t enabled);
    static vmod_status VMOD_CALL get_simulation_entity(void* context, uint64_t generation, uint32_t index, vmod_simulation_entity* entity);
    static vmod_status VMOD_CALL get_simulation_model(void* context, uint64_t generation, uint32_t index,
                                                    vmod_simulation_model* model, vmod_simulation_point* points, uint32_t capacity);
    static vmod_status VMOD_CALL get_simulation_runner(void* context, uint64_t generation, uint32_t index, vmod_simulation_runner* runner);
    static vmod_status VMOD_CALL get_simulation_model_runner(void* context, uint64_t generation, uint32_t entity, uint32_t* runner);
    static vmod_status VMOD_CALL set_simulation_scene(void* context, const vmod_simulation_scene* scene);

    vmod_api api{
        .abi_version = VMOD_ABI_VERSION,
        .size = sizeof(vmod_api),
        .capabilities = runtime.capabilities_,
        .context = this,
        .log = log,
        .get_setting = setting,
        .resource_path = resource,
        .subscribe = subscribe,
        .add_button = add_button,
        .register_action = register_action,
        .remove = remove,
        .show_message = message,
        .sample_input = sample_input,
        .route_input = route_input,
        .routed_input = routed_input,
        .save_settings = save_settings,
        .add_options_button = add_options_button,
        .set_player_model = set_player_model,
        .get_game_profile = get_game_profile,
        .set_tweaks = set_tweaks,
        .get_scene_frame = get_scene_frame,
        .get_scene_mesh = get_scene_mesh,
        .request_scene = request_scene,
        .poll_scene = poll_scene,
        .set_scene_control = set_scene_control,
        .draw_scene = draw_scene,
        .get_scene_actor = get_scene_actor,
        .scene_actor_action = scene_actor_action,
        .set_scene_camera = set_scene_camera,
        .show_menu_page = show_menu_page,
        .get_menu_language = get_menu_language,
        .get_game_window = get_game_window,
        .add_store_button = add_store_button,
        .set_population = set_population,
        .set_store_prices = set_store_prices,
        .draw_remote_actors = draw_remote_actors,
        .set_local_aim = set_local_aim,
        .draw_hunter_projectiles = draw_hunter_projectiles,
        .draw_styled_scene = draw_styled_scene,
        .show_styled_menu_page = show_styled_menu_page,
        .get_menu_surface = get_menu_surface,
        .invoke_store_action = invoke_store_action,
        .set_hunter_effects = set_hunter_effects,
        .set_tutorial_suppression = set_tutorial_suppression,
        .register_menu_art = register_menu_art,
        .add_menu_entry = add_menu_entry,
        .set_menu_input = set_menu_input,
        .publish_input_bindings = publish_input_bindings,
        .read_input_bindings = read_input_bindings,
        .draw_remote_actors_with_opacity = draw_remote_actors_with_opacity,
        .draw_styled_scene_with_opacity = draw_styled_scene_with_opacity,
        .set_local_pose = set_local_pose,
        .set_local_run_speed = set_local_run_speed,
        .get_scene_awards = get_scene_awards,
        .set_camera_view_percent = set_camera_view_percent,
        .draw_remote_actors_with_opacities = draw_remote_actors_with_opacities,
        .draw_styled_scene_with_polygon_opacities = draw_styled_scene_with_polygon_opacities,
        .set_hunter_indicator_hidden = set_hunter_indicator_hidden,
        .set_trick_access = set_trick_access,
        .get_simulation_entity = get_simulation_entity,
        .set_simulation_scene = set_simulation_scene,
        .get_simulation_runner = get_simulation_runner,
        .get_simulation_model_runner = get_simulation_model_runner,
        .get_simulation_model = get_simulation_model,
    };
};

}