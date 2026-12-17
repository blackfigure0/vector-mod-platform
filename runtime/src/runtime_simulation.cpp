#include "runtime_mod.hpp"

namespace vmod {

vmod_status VMOD_CALL Runtime::Mod::publish_input_bindings(void* context, const vmod_action_binding* input,
                                                        uint32_t count) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!count || count > VMOD_BINDING_LIMIT || !input) return VMOD_INVALID_ARGUMENT;
        const std::span bindings(input, count);
        if (!std::ranges::all_of(bindings, [&](const auto& binding) {
            return vmod::valid_binding(binding.primary) && vmod::valid_binding(binding.alternate);
        })) return VMOD_INVALID_ARGUMENT;
        std::ranges::copy(bindings, mod.input_bindings.begin());
        mod.input_binding_count = count;
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::read_input_bindings(void* context, vmod_string publisher,
                                                     vmod_action_binding* output, uint32_t count) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!count || count > VMOD_BINDING_LIMIT || !output) return VMOD_INVALID_ARGUMENT;
        const auto id = checked(publisher, 64);
        const auto& mods = mod.runtime.mods_;
        const auto source = std::ranges::find_if(mods, [&](const auto& candidate) {
            return candidate->enabled && candidate->config.id == id;
        });
        if (source == mods.end() || !(*source)->input_binding_count) return VMOD_NOT_FOUND;
        if ((*source)->input_binding_count < count) return VMOD_INVALID_ARGUMENT;
        std::copy_n((*source)->input_bindings.begin(), count, output);
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_local_run_speed(void* context, uint64_t generation, float multiplier) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_local_run_speed;
        if (!(runtime.capabilities_ & VMOD_CAP_LOCAL_RUN_SPEED) || !set) return VMOD_NOT_SUPPORTED;
        if (!(multiplier >= .25f && multiplier <= 2.f) || (!generation && multiplier != 1.f))
            return VMOD_INVALID_ARGUMENT;
        if (runtime.run_speed_owner_ && runtime.run_speed_owner_ != &mod) return VMOD_DUPLICATE;
        if (multiplier == 1.f && !runtime.run_speed_owner_) return VMOD_OK;
        const auto status = set(generation, multiplier);
        if (status == VMOD_OK) runtime.run_speed_owner_ = multiplier == 1.f ? nullptr : &mod;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_scene_awards(void* context, vmod_scene_awards* awards) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& read = mod.runtime.presentation_.get_scene_awards;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SCENE_AWARDS) || !read) return VMOD_NOT_SUPPORTED;
        if (!awards) return VMOD_INVALID_ARGUMENT;
        return read(*awards);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_camera_view_percent(void* context, int32_t percent) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_camera_view_percent;
        if (!(runtime.capabilities_ & VMOD_CAP_CAMERA_VIEW) || !set) return VMOD_NOT_SUPPORTED;
        if (percent < VMOD_CAMERA_VIEW_MIN_PERCENT || percent > VMOD_CAMERA_VIEW_MAX_PERCENT) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.camera_view_owner_ && runtime.camera_view_owner_ != &mod) return VMOD_DUPLICATE;
        if (!percent && !runtime.camera_view_owner_) return VMOD_OK;
        const auto status = set(percent);
        if (status == VMOD_OK) runtime.camera_view_owner_ = percent ? &mod : nullptr;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_hunter_indicator_hidden(void* context, uint32_t hidden) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set_hidden = runtime.presentation_.set_hunter_indicator_hidden;
        if (!(runtime.capabilities_ & VMOD_CAP_HUNTER_INDICATOR) || !set_hidden) return VMOD_NOT_SUPPORTED;
        if (hidden > 1) return VMOD_INVALID_ARGUMENT;
        auto& owner = runtime.hunter_indicator_owner_;
        if (owner && owner != &mod) return VMOD_DUPLICATE;
        if (!hidden && !owner) return VMOD_OK;
        const auto status = set_hidden(hidden != 0);
        if (status == VMOD_OK) owner = hidden ? &mod : nullptr;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_trick_access(void* context, uint32_t enabled) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set_access = runtime.presentation_.set_trick_access;
        if (!(runtime.capabilities_ & VMOD_CAP_TRICK_ACCESS) || !set_access) return VMOD_NOT_SUPPORTED;
        if (enabled > 1) return VMOD_INVALID_ARGUMENT;
        auto& owner = runtime.trick_access_owner_;
        if (owner && owner != &mod) return VMOD_DUPLICATE;
        if (!enabled && !owner) return VMOD_OK;
        const auto status = set_access(enabled != 0);
        if (status == VMOD_OK) owner = enabled ? &mod : nullptr;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_simulation_entity(void* context, uint64_t generation, uint32_t index, vmod_simulation_entity* entity) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& get = mod.runtime.presentation_.get_simulation_entity;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SIMULATED_SCENE) || !get) return VMOD_NOT_SUPPORTED;
        if (mod.runtime.scene_owner_ && mod.runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (!generation || !entity || index >= VMOD_SIMULATION_MODEL_LIMIT) return VMOD_INVALID_ARGUMENT;
        return get(generation, index, *entity);
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_simulation_model(void* context, uint64_t generation, uint32_t index,
                                                    vmod_simulation_model* model, vmod_simulation_point* points, uint32_t capacity) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& get = mod.runtime.presentation_.get_simulation_model;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SIMULATED_MODEL_POINTS) || !get) return VMOD_NOT_SUPPORTED;
        if (mod.runtime.scene_owner_ && mod.runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (!generation || !model || index >= VMOD_SIMULATION_MODEL_LIMIT || capacity > VMOD_SIMULATION_POINTS
            || (capacity && !points)) return VMOD_INVALID_ARGUMENT;
        return get(generation, index, *model, std::span(points, capacity));
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_simulation_runner(void* context, uint64_t generation, uint32_t index, vmod_simulation_runner* runner) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& get = mod.runtime.presentation_.get_simulation_runner;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SIMULATED_RUNNERS) || !get) return VMOD_NOT_SUPPORTED;
        if (mod.runtime.scene_owner_ && mod.runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (!generation || !runner || index >= VMOD_SIMULATION_RUNNER_LIMIT) return VMOD_INVALID_ARGUMENT;
        return get(generation, index, *runner);
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_simulation_model_runner(void* context, uint64_t generation, uint32_t entity, uint32_t* runner) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& get = mod.runtime.presentation_.get_simulation_model_runner;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SIMULATED_MODEL_RUNNERS) || !get) return VMOD_NOT_SUPPORTED;
        if (mod.runtime.scene_owner_ && mod.runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (!generation || !runner || !entity || entity > VMOD_SIMULATION_MODEL_LIMIT) return VMOD_INVALID_ARGUMENT;
        return get(generation, entity, *runner);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_simulation_scene(void* context, const vmod_simulation_scene* scene) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_simulation_scene;
        if (!(runtime.capabilities_ & VMOD_CAP_SIMULATED_SCENE) || !set) return VMOD_NOT_SUPPORTED;
        if (runtime.scene_owner_ && runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (scene) {
            if ((scene->size != sizeof(vmod_simulation_scene) && scene->size != VMOD_SIMULATION_SCENE_V1_SIZE
                && scene->size != VMOD_SIMULATION_SCENE_RUNNERS_SIZE && scene->size != VMOD_SIMULATION_SCENE_EFFECTS_SIZE) || !scene->generation || !scene->sequence ||
                scene->model_count == 0 || scene->model_count > VMOD_SIMULATION_MODEL_LIMIT || !scene->models ||
                !std::memchr(scene->animation, 0, sizeof(scene->animation)) ||
                (scene->state != VMOD_SCENE_PLAYING && scene->state != VMOD_SCENE_DEAD && scene->state != VMOD_SCENE_FINISHED) ||
                !std::ranges::all_of(scene->camera, [](double axis) { return std::abs(axis) <= 1e7; }) ||
                !std::isfinite(scene->zoom) || scene->zoom < .1f || scene->zoom > 1.3f) return VMOD_INVALID_ARGUMENT;
            const auto models = std::span(scene->models, scene->model_count);
            for (std::size_t index = 0; index < models.size(); ++index) {
                const auto& pose = models[index];
                if (!pose.entity || !pose.point_count || pose.point_count > VMOD_SIMULATION_POINTS ||
                    !pose.names || !pose.points || !pose.previous || pose.visible > 1 ||
                    std::ranges::any_of(models.first(index), [&](const auto& prior) { return pose.entity == prior.entity; }))
                    return VMOD_INVALID_ARGUMENT;
                if (pose.point_count > VMOD_SCENE_POINTS && !(runtime.capabilities_ & VMOD_CAP_SIMULATED_MODEL_POINTS))
                    return VMOD_NOT_SUPPORTED;
                for (uint32_t point = 0; point < pose.point_count; ++point) {
                    if (!pose.names[point][0] || !std::memchr(pose.names[point], 0, sizeof(pose.names[point])) ||
                        !std::ranges::all_of(pose.points[point], [](float axis) { return std::abs(axis) <= 1e7f; }) ||
                        !std::ranges::all_of(pose.previous[point], [](float axis) { return std::abs(axis) <= 1e7f; }))
                        return VMOD_INVALID_ARGUMENT;
                    for (uint32_t prior = 0; prior < point; ++prior)
                        if (std::strcmp(pose.names[prior], pose.names[point]) == 0) return VMOD_INVALID_ARGUMENT;
                }
            }
            if (scene->size >= VMOD_SIMULATION_SCENE_RUNNERS_SIZE) {
                if ((scene->confirmed_state && scene->confirmed_state != VMOD_SCENE_PLAYING && scene->confirmed_state != VMOD_SCENE_DEAD
                    && scene->confirmed_state != VMOD_SCENE_FINISHED) || scene->confirmed_ticks > scene->elapsed_ticks
                    || scene->confirmed_outcome_delay > 360000) return VMOD_INVALID_ARGUMENT;
                if (scene->runner_count > VMOD_SIMULATION_RUNNER_LIMIT || (scene->runner_count &&
                    (!scene->runners || !(runtime.capabilities_ & VMOD_CAP_SIMULATED_RUNNERS)))) return VMOD_INVALID_ARGUMENT;
                const auto runners = std::span(scene->runners, scene->runner_count);
                std::vector<bool> identifiers(VMOD_SIMULATION_RUNNER_LIMIT + 1);
                for (const auto& runner : runners) {
                    if ((runner.flags & VMOD_SIMULATION_ITEM_PREDICTED)
                        && !(runtime.capabilities_ & VMOD_CAP_PREDICTED_ITEM_EFFECTS)) return VMOD_NOT_SUPPORTED;
                    if (!runner.runner || runner.runner > VMOD_SIMULATION_RUNNER_LIMIT || identifiers[runner.runner]
                        || (runner.flags & ~(VMOD_SIMULATION_RUNNER_VISIBLE | VMOD_SIMULATION_ITEM_CONFIRMED | VMOD_SIMULATION_TRICK_CONFIRMED | VMOD_SIMULATION_TRICK_ACTIVE | VMOD_SIMULATION_ITEM_PREDICTED))
                        || !std::ranges::all_of(runner.position, [](double axis) { return std::abs(axis) <= 1e7; })
                        || !std::ranges::all_of(runner.color, [](float channel) { return std::isfinite(channel) && channel >= 0 && channel <= 1; }))
                        return VMOD_INVALID_ARGUMENT;
                    identifiers[runner.runner] = true;
                }
            }
            if (scene->size >= VMOD_SIMULATION_SCENE_EFFECTS_SIZE) {
                if (scene->effect_count > VMOD_SIMULATION_EFFECT_LIMIT || (scene->effect_count &&
                    (!scene->effects || !(runtime.capabilities_ & VMOD_CAP_SIMULATED_EFFECTS)))) return VMOD_INVALID_ARGUMENT;
                std::set<uint64_t> sequences;
                std::set<uint32_t> runners;
                for (const auto& effect : std::span(scene->effects, scene->effect_count)) {
                    if (!effect.sequence || !sequences.insert(effect.sequence).second || effect.runner > VMOD_SIMULATION_RUNNER_LIMIT
                        || !std::memchr(effect.sound, 0, sizeof(effect.sound))) return VMOD_INVALID_ARGUMENT;
                    if (effect.runner) {
                        if (effect.sound[0] || !runners.insert(effect.runner).second) return VMOD_INVALID_ARGUMENT;
                    } else {
                        const std::string_view sound(effect.sound);
                        if (sound.empty() || !std::ranges::all_of(sound, [](unsigned char ch) {
                            return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' || ch == '.' || ch == '-';
                        }) || !sound.ends_with(".wav") || sound.find("..") != sound.npos) return VMOD_INVALID_ARGUMENT;
                    }
                }
            }
            if (scene->size == sizeof(vmod_simulation_scene)) {
                if (scene->actor_state_present > 1) return VMOD_INVALID_ARGUMENT;
                if (scene->actor_state_present) {
                    if (!(runtime.capabilities_ & VMOD_CAP_SIMULATED_ACTOR_STATE)) return VMOD_NOT_SUPPORTED;
                    const auto& actor = scene->actor;
                    if ((actor.flags & ~(VMOD_CONTACT_ACTIVE | VMOD_CONTACT_BLOCKED | VMOD_CONTACT_PROTECTED | VMOD_CONTACT_CUTSCENE))
                        || actor.run_window > 1 || (actor.direction != -1 && actor.direction != 1)
                        || actor.motion_step > actor.motion_divisions) return VMOD_INVALID_ARGUMENT;
                }
            }
        }
        if (scene) { runtime.simulation_owner_ = &mod; runtime.scene_owner_ = &mod; }
        const auto status = set(scene);
        if (status == VMOD_OK) {
            runtime.simulation_owner_ = scene ? &mod : nullptr;
            if (scene) runtime.scene_owner_ = &mod;
        }
        return status;
    });
}

}