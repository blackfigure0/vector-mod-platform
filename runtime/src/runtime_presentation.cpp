#include <vmod/runtime.hpp>

#include <exception>

namespace vmod {

vmod_status Runtime::clear_scene_draw() {
    switch (draw_kind_) {
    case DrawKind::plain: return presentation_.draw_scene(nullptr);
    case DrawKind::styled: return presentation_.draw_styled_scene(nullptr, nullptr);
    case DrawKind::composited: return presentation_.draw_styled_scene_with_opacity(nullptr, nullptr, 0, 1.f);
    case DrawKind::grouped: return presentation_.draw_styled_scene_with_polygon_opacities(nullptr, nullptr, {});
    }
    return VMOD_NOT_SUPPORTED;
}

vmod_status Runtime::clear_remote_actors() {
    switch (remote_actors_kind_) {
    case RemoteActorDrawKind::plain: return presentation_.draw_remote_actors(0, {});
    case RemoteActorDrawKind::composited: return presentation_.draw_remote_actors_with_opacity(0, {}, 1.f);
    case RemoteActorDrawKind::individual: return presentation_.draw_remote_actors_with_opacities(0, {}, {});
    }
    return VMOD_NOT_SUPPORTED;
}

vmod_status Runtime::release_presentation(Mod& mod, bool report_failure) noexcept {
    ++dispatch_depth_;
    vmod_status result = VMOD_OK;
    const auto release = [&](Mod*& owner, std::string_view operation, auto restore) {
        if (owner != &mod) return;
        const auto failed = [&](vmod_status status, std::string_view reason) {
            if (result == VMOD_OK) result = status;
            if (report_failure) diagnose(mod, operation, status, reason);
        };
        try {
            const auto status = restore();
            if (status == VMOD_OK) owner = nullptr;
            else failed(status, "Pending restoration");
        } catch (const std::exception& error) {
            failed(VMOD_START_FAILED, error.what());
        } catch (...) {
            failed(VMOD_START_FAILED, "Unknown exception");
        }
    };

    release(population_owner_, "release_population", [&] { return presentation_.set_population(nullptr); });
    release(store_prices_owner_, "release_store_prices", [&] { return presentation_.set_store_prices(false); });
    release(remote_actors_owner_, "release_remote_actors", [&] { return clear_remote_actors(); });
    release(hunter_projectiles_owner_, "release_hunter_projectiles", [&] {
        return presentation_.draw_hunter_projectiles(0, {});
    });
    release(hunter_effects_owner_, "release_hunter_effects", [&] { return presentation_.set_hunter_effects(0, 0, {}); });
    release(run_speed_owner_, "release_run_speed", [&] { return presentation_.set_local_run_speed(0, 1.f); });
    release(camera_view_owner_, "release_camera_view", [&] { return presentation_.set_camera_view_percent(0); });
    release(hunter_indicator_owner_, "release_hunter_indicator", [&] {
        return presentation_.set_hunter_indicator_hidden(false);
    });
    release(trick_access_owner_, "release_trick_access", [&] {
        return presentation_.set_trick_access(false);
    });
    release(input_owner_, "release_input", [&] {
        const auto status = presentation_.route_input(VMOD_INPUT_PASS, 0);
        if (status == VMOD_OK) {
            input_mode_ = VMOD_INPUT_PASS;
            input_actions_ = 0;
        }
        return status;
    });
    release(player_model_owner_, "release_player_model", [&] { return presentation_.set_player_model(nullptr); });
    release_tweaks(mod);
    release(simulation_owner_, "release_simulated_scene", [&] { return presentation_.set_simulation_scene(nullptr); });
    if (simulation_owner_ != &mod) {
        release(scene_owner_, "release_scene", [&]() -> vmod_status {
            if (presentation_.release_scene) return presentation_.release_scene();
            if (presentation_.set_scene_control) return presentation_.set_scene_control(0, 0);
            return presentation_.set_simulation_scene ? VMOD_OK : VMOD_NOT_SUPPORTED;
        });
    }
    release(draw_owner_, "release_scene_draw", [&] { return clear_scene_draw(); });
    --dispatch_depth_;
    return result;
}

}