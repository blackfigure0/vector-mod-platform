#ifndef VECTOR_ADAPTER_GAME_SCENE_HPP
#define VECTOR_ADAPTER_GAME_SCENE_HPP

#include "game_capture.hpp"
#include "rendering/game_draw.hpp"
#include "ui/hunter/game_hunter_effects.hpp"
#include "rendering/game_native_draw.hpp"
#include "actors/game_remote_actors.hpp"
#include "game_round.hpp"
#include "simulation/game_simulation.hpp"
#include "simulation/game_simulation_runners.hpp"

#include <string_view>

namespace vector_platform::game {

class Scene final : public GameCommands {
public:
    Scene(World& world, HWND window)
        : world_(world), capture_(world.base()), draw_(window), composite_(run_on_native_stack),
          native_draw_(world.base(), composite_),
          actor_(world.base()), round_(world.base(), actor_, [](void* context) noexcept { return static_cast<Scene*>(context)->native_restart(); }, this),
          remote_(world.base(), composite_, run_on_native_stack), hunter_effects_(world.base()), simulation_(world.base()), simulation_runners_(world.base()) {}
    void capture(const Snapshot&, double seconds) noexcept;
    void tick(uint64_t generation) noexcept;
    Result execute(const Command&) noexcept override;
    Result poll(const Command& command) noexcept override { return world_.poll(command); }
    void present(const Root& root);
    bool busy() const noexcept { return result_ == Result::called || (result_ == Result::pending && command_.id); }
    vmod_status read_frame(vmod_scene_frame& frame) const noexcept {
        if (restart_status_ != VMOD_OK) return restart_status_;
        return generation_ ? capture_.read_frame(frame) : VMOD_NOT_FOUND;
    }
    vmod_status read_awards(vmod_scene_awards& awards) noexcept { return capture_.read_awards(awards); }
    vmod_status read_mesh(uint32_t revision, vmod_scene_mesh& mesh) const noexcept {
        return capture_.read_mesh(revision, mesh);
    }
    vmod_status request(uint64_t, uint32_t, std::string_view, vmod_token&) noexcept;
    vmod_status poll(vmod_token, uint32_t&) const noexcept;
    vmod_status control(uint64_t, uint32_t flags) noexcept;
    vmod_status draw(const vmod_scene_draw* frame, const vmod_draw_label_style* styles = nullptr,
                     std::span<const vmod_polygon_opacity> opacity_groups = {});
    vmod_status draw_remote(uint64_t generation, std::span<const vmod_remote_actor>, float opacity = 1.f,
                            std::span<const float> opacities = {}) noexcept;
    vmod_status draw_hunter_projectiles(uint64_t generation, std::span<const vmod_hunter_projectile>) noexcept;
    vmod_status set_hunter_effects(uint64_t generation, uint64_t scope,
                                  std::span<const vmod_hunter_effect>) noexcept;
    vmod_status release() noexcept;
    vmod_status read_actor(vmod_scene_actor& actor) noexcept;
    vmod_status actor_action(uint64_t generation, uint32_t action) noexcept;
    vmod_status prepare_infected(uint64_t generation) noexcept;
    vmod_status set_local_aim(uint64_t generation, float weight) noexcept;
    vmod_status set_local_pose(const vmod_local_pose*) noexcept;
    bool run_speed_available() const noexcept { return actor_.run_speed_available(); }
    vmod_status set_local_run_speed(uint64_t generation, float multiplier) noexcept;
    bool restore_run_speed_hook() noexcept { return actor_.restore_run_speed_hook(); }
    vmod_status set_camera(uint64_t generation, const double* position) noexcept;
    vmod_status simulation_entity(uint64_t generation, uint32_t index, vmod_simulation_entity&);
    vmod_status simulation_model(uint64_t generation, uint32_t index, vmod_simulation_model&,
                                 std::span<vmod_simulation_point>);
    vmod_status simulation_runner(uint64_t generation, uint32_t index, vmod_simulation_runner&);
    vmod_status simulation_model_runner(uint64_t generation, uint32_t entity, uint32_t& runner);
    vmod_status simulate(const vmod_simulation_scene*);

private:
    uint32_t simulated_state(const Root&) const noexcept;
    bool release_simulation(const Root&) noexcept;
    bool native_restart() noexcept;
    World& world_;
    SceneCapture capture_;
    SceneDraw draw_;
    PhantomComposite composite_;
    NativeSceneDraw native_draw_;
    SceneActor actor_;
    RoundControl round_;
    RemoteActors remote_;
    HunterEffects hunter_effects_;
    SimulatedScene simulation_;
    SimulatedRunners simulation_runners_;
    Command command_{};
    Result result_ = Result::ready;
    uint64_t generation_{};
    uint64_t pose_sequence_{};
    uint32_t control_flags_{};
    uint32_t confirmed_state_{}, confirmed_ticks_{}, confirmed_delay_{};
    vmod_status restart_status_{VMOD_OK};
    vmod_token next_ = 1;
    bool observable_{};
};

}

#endif