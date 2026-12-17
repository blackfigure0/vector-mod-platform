#include "runtime_mod.hpp"

namespace vmod {

vmod_status VMOD_CALL Runtime::Mod::get_scene_frame(void* context, vmod_scene_frame* frame) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& read = mod.runtime.presentation_.get_scene_frame;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SCENE) || !read) return VMOD_NOT_SUPPORTED;
        if (!frame) return VMOD_INVALID_ARGUMENT;
        *frame = {};
        return read(*frame);
    });
}

vmod_status VMOD_CALL Runtime::Mod::get_scene_mesh(void* context, uint32_t revision, vmod_scene_mesh* mesh) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& read = mod.runtime.presentation_.get_scene_mesh;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SCENE) || !read) return VMOD_NOT_SUPPORTED;
        if (!revision || !mesh) return VMOD_INVALID_ARGUMENT;
        std::memset(mesh, 0, sizeof(*mesh));
        return read(revision, *mesh);
    });
}

vmod_status VMOD_CALL Runtime::Mod::request_scene(void* context, uint64_t generation, uint32_t kind,
                                               vmod_string level, vmod_token* token) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& request = runtime.presentation_.request_scene;
        if (!(runtime.capabilities_ & VMOD_CAP_SCENE) || !request) return VMOD_NOT_SUPPORTED;
        const auto name = checked(level, 63);
        if (!generation || !token || kind < VMOD_SCENE_RESTART || kind > VMOD_SCENE_SELECT_LOCATION
            || name.empty() == (kind == VMOD_SCENE_LOAD)) return VMOD_INVALID_ARGUMENT;
        if (runtime.scene_owner_ && runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        *token = 0;
        const auto status = request(generation, kind, name, *token);
        if (status == VMOD_OK) runtime.scene_owner_ = &mod;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::poll_scene(void* context, vmod_token token, uint32_t* result) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& poll = runtime.presentation_.poll_scene;
        if (!(runtime.capabilities_ & VMOD_CAP_SCENE) || !poll) return VMOD_NOT_SUPPORTED;
        if (!token || !result) return VMOD_INVALID_ARGUMENT;
        if (runtime.scene_owner_ != &mod) return VMOD_NOT_FOUND;
        return poll(token, *result);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_scene_control(void* context, uint64_t generation, uint32_t flags) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_scene_control;
        if (!(runtime.capabilities_ & VMOD_CAP_SCENE) || !set) return VMOD_NOT_SUPPORTED;
        constexpr auto allowed = VMOD_SCENE_LOCK_RESTART | VMOD_SCENE_HOLD;
        if ((flags && !generation) || (flags & ~allowed)) return VMOD_INVALID_ARGUMENT;
        if (runtime.scene_owner_ && runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (!flags && !runtime.scene_owner_) return VMOD_OK;
        const auto status = set(generation, flags);
        if (status == VMOD_OK && flags) runtime.scene_owner_ = &mod;
        return status;
    });
}

bool Runtime::Mod::valid_draw(const vmod_scene_draw& scene) {
    if (!scene.generation || scene.point_count > VMOD_DRAW_VERTICES || scene.polygon_count > VMOD_DRAW_POLYGONS
        || scene.label_count > VMOD_DRAW_LABELS || (scene.point_count && !scene.points)
        || (scene.polygon_count && !scene.polygons) || (scene.label_count && !scene.labels)) return false;
    const auto valid_point = [](const vmod_draw_point& point) {
        return std::abs(point.x) <= 1e7f && std::abs(point.y) <= 1e7f;
    };
    for (uint32_t i = 0; i < scene.point_count; ++i) {
        if (!valid_point(scene.points[i])) return false;
    }
    for (uint32_t i = 0; i < scene.polygon_count; ++i) {
        const auto& polygon = scene.polygons[i];
        if (polygon.count < 3 || polygon.count > 64 || polygon.first > scene.point_count
            || polygon.count > scene.point_count - polygon.first
            || !std::ranges::all_of(polygon.rgba, [](float value) { return value >= 0 && value <= 1; })) {
            return false;
        }
    }
    for (uint32_t i = 0; i < scene.label_count; ++i) {
        const auto& label = scene.labels[i];
        if (!valid_point(label.position) || !(label.font_size >= 6 && label.font_size <= 120)
            || std::ranges::find(label.text, '\0') == std::end(label.text)) return false;
    }
    return true;
}

bool Runtime::Mod::valid_label_styles(const vmod_scene_draw& scene, const vmod_draw_label_style* styles) {
    if (!styles) return true;
    const auto unit = [](float value) { return value >= 0 && value <= 1; };
    return std::ranges::all_of(std::span(styles, scene.label_count), [&](const auto& style) {
        return std::ranges::all_of(style.rgba, unit) && unit(style.anchor.x) && unit(style.anchor.y)
            && style.max_width >= 0 && style.max_width <= 1e7f && style.outline >= 0 && style.outline <= 16
            && (style.raster_size == 32 || style.raster_size == 64 || style.raster_size == 128)
            && std::ranges::find(style.extended_text, '\0') != std::end(style.extended_text);
    });
}

vmod_status Runtime::Mod::submit_scene(void* context, const vmod_scene_draw* scene,
                                    const vmod_draw_label_style* styles, bool styled,
                                    uint32_t phantom_polygons, float opacity,
                                    std::span<const vmod_polygon_opacity> groups) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& presentation = runtime.presentation_;
        const auto capability = styled ? VMOD_CAP_STYLED_HUD : VMOD_CAP_SCENE;
        if (!(runtime.capabilities_ & capability) ||
            !(styled ? static_cast<bool>(presentation.draw_styled_scene) : static_cast<bool>(presentation.draw_scene))) {
            return VMOD_NOT_SUPPORTED;
        }
        if (scene && (!valid_draw(*scene) || !valid_label_styles(*scene, styles))) return VMOD_INVALID_ARGUMENT;
        if (!(opacity >= 0.f && opacity <= 1.f) || (phantom_polygons && (!scene || phantom_polygons > scene->polygon_count))) {
            return VMOD_INVALID_ARGUMENT;
        }
        const bool composite = phantom_polygons && opacity < 1.f;
        if (composite && (!(runtime.capabilities_ & VMOD_CAP_SCENE_OPACITY)
            || !presentation.draw_styled_scene_with_opacity)) return VMOD_NOT_SUPPORTED;
        if (!groups.empty()) {
            if (!(runtime.capabilities_ & VMOD_CAP_PLAYER_OPACITY)
                || !presentation.draw_styled_scene_with_polygon_opacities) return VMOD_NOT_SUPPORTED;
            if (!scene) return VMOD_INVALID_ARGUMENT;
            uint32_t end = 0;
            for (const auto& group : groups) {
                if (group.first < end || group.first > scene->polygon_count || !group.count
                    || group.count > scene->polygon_count - group.first
                    || !(group.opacity >= 0.f && group.opacity <= 1.f)) return VMOD_INVALID_ARGUMENT;
                end = group.first + group.count;
            }
        }
        if (runtime.draw_owner_ && runtime.draw_owner_ != &mod) return VMOD_DUPLICATE;
        if (!scene && !runtime.draw_owner_) return VMOD_OK;
        const auto status = !scene ? runtime.clear_scene_draw()
            : !groups.empty() ? presentation.draw_styled_scene_with_polygon_opacities(scene, styles, groups)
            : composite ? presentation.draw_styled_scene_with_opacity(scene, styles, phantom_polygons, opacity)
            : styled ? presentation.draw_styled_scene(scene, styles) : presentation.draw_scene(scene);
        if (status == VMOD_OK) {
            runtime.draw_owner_ = scene ? &mod : nullptr;
            runtime.draw_kind_ = !groups.empty() ? DrawKind::grouped
                : composite ? DrawKind::composited : styled ? DrawKind::styled : DrawKind::plain;
        }
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::draw_scene(void* context, const vmod_scene_draw* scene) {
    return submit_scene(context, scene, nullptr, false);
}

vmod_status VMOD_CALL Runtime::Mod::draw_styled_scene(void* context, const vmod_scene_draw* scene,
                                                   const vmod_draw_label_style* styles) {
    return submit_scene(context, scene, styles, true);
}

vmod_status VMOD_CALL Runtime::Mod::draw_styled_scene_with_opacity(void* context, const vmod_scene_draw* scene,
        const vmod_draw_label_style* styles, uint32_t phantom_polygons, float opacity) {
    return submit_scene(context, scene, styles, true, phantom_polygons, opacity);
}

vmod_status VMOD_CALL Runtime::Mod::draw_styled_scene_with_polygon_opacities(void* context, const vmod_scene_draw* scene,
        const vmod_draw_label_style* styles, const vmod_polygon_opacity* groups, uint32_t count) {
    if (count > VMOD_REMOTE_ACTOR_LIMIT || (count && !groups)) return VMOD_INVALID_ARGUMENT;
    return submit_scene(context, scene, styles, true, 0, 1.f,
        count ? std::span{groups, count} : std::span<const vmod_polygon_opacity>{});
}

vmod_status VMOD_CALL Runtime::Mod::get_scene_actor(void* context, vmod_scene_actor* actor) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto& get = mod.runtime.presentation_.get_scene_actor;
        if (!(mod.runtime.capabilities_ & VMOD_CAP_SCENE_ACTORS) || !get) return VMOD_NOT_SUPPORTED;
        if (!actor) return VMOD_INVALID_ARGUMENT;
        *actor = {};
        return get(*actor);
    });
}

vmod_status VMOD_CALL Runtime::Mod::scene_actor_action(void* context, uint64_t generation, uint32_t kind) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& apply = runtime.presentation_.scene_actor_action;
        if (!(runtime.capabilities_ & VMOD_CAP_SCENE_ACTORS) || !apply) return VMOD_NOT_SUPPORTED;
        if (!generation || kind < VMOD_ACTOR_BOT_ENABLE || kind > VMOD_ACTOR_SIMULATION_RESULT) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (kind == VMOD_ACTOR_INFECTED_OUTFIT && !(runtime.capabilities_ & VMOD_CAP_INFECTED_OUTFIT)) {
            return VMOD_NOT_SUPPORTED;
        }
        if (kind == VMOD_ACTOR_PREPARE_INFECTED_MODELS && !(runtime.capabilities_ & VMOD_CAP_INFECTED_MODEL_PREPARE)) {
            return VMOD_NOT_SUPPORTED;
        }
        if (kind == VMOD_ACTOR_ROUND_OUTFIT_READY && !(runtime.capabilities_ & VMOD_CAP_ROUND_OUTFIT_READY)) {
            return VMOD_NOT_SUPPORTED;
        }
        if (kind == VMOD_ACTOR_SIMULATION_RESULT && !(runtime.capabilities_ & VMOD_CAP_SIMULATED_RESULT)) return VMOD_NOT_SUPPORTED;
        if (runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        return apply(generation, kind);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_scene_camera(void* context, uint64_t generation, const double* target) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_scene_camera;
        if (!(runtime.capabilities_ & VMOD_CAP_SCENE_ACTORS) || !set) return VMOD_NOT_SUPPORTED;
        if (target && (!generation || !std::ranges::all_of(std::span(target, 3),
                [](double value) { return std::abs(value) <= 1e7; }))) return VMOD_INVALID_ARGUMENT;
        if (runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        return set(generation, target);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_local_aim(void* context, uint64_t generation, float weight) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_local_aim;
        if (!(runtime.capabilities_ & VMOD_CAP_LOCAL_AIM) || !set) return VMOD_NOT_SUPPORTED;
        if (!std::isfinite(weight) || weight < 0 || weight > 1 || (weight && !generation)) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        return set(generation, weight);
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_local_pose(void* context, const vmod_local_pose* pose) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_local_pose;
        if (!(runtime.capabilities_ & VMOD_CAP_LOCAL_POSE) || !set) return VMOD_NOT_SUPPORTED;
        if (runtime.scene_owner_ != &mod) return VMOD_DUPLICATE;
        if (pose && (!pose->generation || !pose->sequence || !pose->mesh_revision || !pose->points
                     || !pose->point_count || pose->point_count > VMOD_SCENE_POINTS)) return VMOD_INVALID_ARGUMENT;
        return set(pose);
    });
}

vmod_status VMOD_CALL Runtime::Mod::draw_hunter_projectiles(void* context, uint64_t generation,
                                                         const vmod_hunter_projectile* data, uint32_t count) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& draw = runtime.presentation_.draw_hunter_projectiles;
        if (!(runtime.capabilities_ & VMOD_CAP_HUNTER_PROJECTILES) || !draw) return VMOD_NOT_SUPPORTED;
        if (count > VMOD_HUNTER_PROJECTILE_LIMIT || (count && (!generation || !data))) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.hunter_projectiles_owner_ && runtime.hunter_projectiles_owner_ != &mod) return VMOD_DUPLICATE;
        if (!count && !runtime.hunter_projectiles_owner_) return VMOD_OK;
        const auto shots = count ? std::span(data, count) : std::span<const vmod_hunter_projectile>{};
        if (!std::ranges::all_of(shots, [](const auto& shot) {
                return std::abs(shot.x) <= 1e7f && std::abs(shot.y) <= 1e7f
                    && shot.frame < VMOD_HUNTER_PROJECTILE_FRAMES;
            })) return VMOD_INVALID_ARGUMENT;
        const auto status = draw(generation, shots);
        if (status == VMOD_OK) runtime.hunter_projectiles_owner_ = generation ? &mod : nullptr;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_hunter_effects(void* context, uint64_t generation, uint64_t scope,
                                                   const vmod_hunter_effect* data, uint32_t count) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& apply = runtime.presentation_.set_hunter_effects;
        if (!(runtime.capabilities_ & VMOD_CAP_HUNTER_EFFECTS) || !apply) return VMOD_NOT_SUPPORTED;
        if (count > VMOD_HUNTER_EFFECT_LIMIT || (count && !data)
            || (generation == 0) != (scope == 0) || (!generation && count)) return VMOD_INVALID_ARGUMENT;
        if (runtime.hunter_effects_owner_ && runtime.hunter_effects_owner_ != &mod) return VMOD_DUPLICATE;
        const auto effects = count ? std::span(data, count) : std::span<const vmod_hunter_effect>{};
        unsigned hands = 0;
        for (std::size_t index = 0; index < effects.size(); ++index) {
            const auto& effect = effects[index];
            if (!effect.actor || effect.actor > UINT16_MAX || !effect.event || !effect.epoch
                || (effect.kind != VMOD_HUNTER_CHARGE && effect.kind != VMOD_HUNTER_CATCH)
                || !(effect.age >= 0.f && effect.age <= 86400.f) || effect.flags > VMOD_HUNTER_EFFECT_SOUND
                || !(std::abs(effect.origin[0]) <= 1e7f && std::abs(effect.origin[1]) <= 1e7f)) return VMOD_INVALID_ARGUMENT;
            if (effect.kind == VMOD_HUNTER_CHARGE && ++hands > 1 && !(runtime.capabilities_ & VMOD_CAP_SIMULATED_EFFECTS)) return VMOD_INVALID_ARGUMENT;
            for (std::size_t prior = 0; prior < index; ++prior) {
                if (effects[prior].actor == effect.actor && effects[prior].kind == effect.kind) return VMOD_INVALID_ARGUMENT;
            }
            for (const auto& point : effect.points) {
                if (!(std::abs(point[0]) <= 1e7f && std::abs(point[1]) <= 1e7f)) return VMOD_INVALID_ARGUMENT;
            }
        }
        const auto status = apply(generation, scope, effects);
        if (status == VMOD_OK) runtime.hunter_effects_owner_ = generation ? &mod : nullptr;
        return status;
    });
}

}