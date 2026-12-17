#include "runtime_mod.hpp"

namespace vmod {

vmod_status VMOD_CALL Runtime::Mod::set_population(void* context, const vmod_population* value) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_population;
        if (!(runtime.capabilities_ & VMOD_CAP_POPULATION) || !set) return VMOD_NOT_SUPPORTED;
        if (runtime.population_owner_ && runtime.population_owner_ != &mod) return VMOD_DUPLICATE;
        if (!value && !runtime.population_owner_) return VMOD_OK;
        const auto status = set(value);
        if (status == VMOD_OK) runtime.population_owner_ = value ? &mod : nullptr;
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::set_store_prices(void* context, uint32_t enabled) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& set = runtime.presentation_.set_store_prices;
        if (!(runtime.capabilities_ & VMOD_CAP_STORE_PRICES) || !set) return VMOD_NOT_SUPPORTED;
        if (enabled > 1) return VMOD_INVALID_ARGUMENT;
        if (runtime.store_prices_owner_ && runtime.store_prices_owner_ != &mod) return VMOD_DUPLICATE;
        if (!enabled && !runtime.store_prices_owner_) return VMOD_OK;
        const auto status = set(enabled != 0);
        if (status == VMOD_OK) runtime.store_prices_owner_ = enabled ? &mod : nullptr;
        return status;
    });
}

bool Runtime::Mod::valid_remote_actor(const vmod_remote_actor& actor, uint64_t capabilities) noexcept {
    const bool valid_appearance = actor.body == VMOD_MODEL_INFECTED
        ? (capabilities & VMOD_CAP_INFECTED_OUTFIT) && actor.layers == 0 : valid_model(actor.body, actor.layers);
    const auto allowed_flags = VMOD_REMOTE_SHOCK
        | ((capabilities & VMOD_CAP_NATIVE_PLANAR_ACTORS) ? VMOD_REMOTE_PLANAR_POSE : 0);
    if (actor.player > 65535 || actor.rgb > 0xFFFFFF || actor.flags & ~allowed_flags
        || !actor.point_count || actor.point_count > VMOD_SCENE_POINTS || !actor.names || !actor.points
        || !valid_appearance) return false;
    for (uint32_t index = 0; index < actor.point_count; ++index) {
        if (!actor.names[index][0] || !std::memchr(actor.names[index], 0, sizeof(actor.names[index]))
            || !std::ranges::all_of(actor.points[index], [](float value) { return std::abs(value) <= 1e7f; })) {
            return false;
        }
    }
    return true;
}

vmod_status Runtime::Mod::submit_remote_actors(void* context, uint64_t generation,
                                            const vmod_remote_actor* actors, uint32_t count, float opacity,
                                            const float* opacities, bool individual) {
    return call(context, [&](Mod& mod) -> vmod_status {
        auto& runtime = mod.runtime;
        const auto& presentation = runtime.presentation_;
        const auto& draw = presentation.draw_remote_actors;
        if (!(runtime.capabilities_ & VMOD_CAP_NATIVE_ACTORS) || !draw) return VMOD_NOT_SUPPORTED;
        if (!(opacity >= 0.f && opacity <= 1.f)) return VMOD_INVALID_ARGUMENT;
        if (opacity < 1.f && (!(runtime.capabilities_ & VMOD_CAP_SCENE_OPACITY)
            || !presentation.draw_remote_actors_with_opacity)) return VMOD_NOT_SUPPORTED;
        if (individual && (!(runtime.capabilities_ & VMOD_CAP_PLAYER_OPACITY)
            || !presentation.draw_remote_actors_with_opacities)) return VMOD_NOT_SUPPORTED;
        if (count > VMOD_REMOTE_ACTOR_LIMIT || (count && (!generation || !actors || (individual && !opacities)))) {
            return VMOD_INVALID_ARGUMENT;
        }
        const auto actor_opacities = opacities ? std::span{opacities, count} : std::span<const float>{};
        if (!std::ranges::all_of(actor_opacities, [](float value) { return value >= 0.f && value <= 1.f; })) {
            return VMOD_INVALID_ARGUMENT;
        }
        if (runtime.remote_actors_owner_ && runtime.remote_actors_owner_ != &mod) return VMOD_DUPLICATE;
        if (!count && !runtime.remote_actors_owner_) return VMOD_OK;
        const auto records = count ? std::span{actors, count} : std::span<const vmod_remote_actor>{};
        for (uint32_t index = 0; index < count; ++index) {
            if (!valid_remote_actor(records[index], runtime.capabilities_) || std::ranges::any_of(records.first(index),
                    [&](const auto& prior) { return prior.player == records[index].player; })) return VMOD_INVALID_ARGUMENT;
        }
        const auto status = !count ? runtime.clear_remote_actors()
            : individual ? presentation.draw_remote_actors_with_opacities(generation, records, actor_opacities)
            : opacity < 1.f ? presentation.draw_remote_actors_with_opacity(generation, records, opacity)
                            : draw(generation, records);
        if (status == VMOD_OK) {
            runtime.remote_actors_owner_ = count ? &mod : nullptr;
            runtime.remote_actors_kind_ = individual ? RemoteActorDrawKind::individual
                : opacity < 1.f ? RemoteActorDrawKind::composited : RemoteActorDrawKind::plain;
        }
        return status;
    });
}

vmod_status VMOD_CALL Runtime::Mod::draw_remote_actors(void* context, uint64_t generation,
                                                    const vmod_remote_actor* actors, uint32_t count) {
    return submit_remote_actors(context, generation, actors, count, 1.f);
}

vmod_status VMOD_CALL Runtime::Mod::draw_remote_actors_with_opacity(void* context, uint64_t generation,
        const vmod_remote_actor* actors, uint32_t count, float opacity) {
    return submit_remote_actors(context, generation, actors, count, opacity);
}

vmod_status VMOD_CALL Runtime::Mod::draw_remote_actors_with_opacities(void* context, uint64_t generation,
        const vmod_remote_actor* actors, uint32_t count, const float* opacities) {
    return submit_remote_actors(context, generation, actors, count, 1.f, opacities, true);
}

}