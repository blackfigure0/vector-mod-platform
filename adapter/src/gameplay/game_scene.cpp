#include "game_scene.hpp"
#include "simulation/game_simulation_diagnostics.hpp"
#include "diagnostics/frame_metrics.hpp"

#include <algorithm>

namespace vector_platform::game {

void Scene::capture(const Snapshot& snapshot, double seconds) noexcept {
    const FrameWorkScope metrics(FrameWork::scene_capture);
    const auto root = context(world_.base());
    if (simulation_.generation() && (snapshot.generation != simulation_.generation() || root.pending ||
        (snapshot.state != FrameState::playing && snapshot.state != FrameState::paused))) {
        const bool still_attached = snapshot.generation == simulation_.generation()
            && snapshot.state != FrameState::menu && snapshot.state != FrameState::loading;
        if (!release_simulation(still_attached ? root : Root{})) return;
        control_flags_ = 0;
    }
    round_.synchronize(is_track_scene(world_.base(), root.scene) && !root.pending ? root.scene : 0);
    if (generation_ != snapshot.generation) { actor_.clear(); restart_status_ = VMOD_OK; }
    if (pose_sequence_ && (snapshot.state != FrameState::playing || snapshot.sequence - pose_sequence_ > 1)) {
        actor_.clear_pose();
        pose_sequence_ = 0;
    }
    if ((snapshot.state != FrameState::playing && snapshot.state != FrameState::paused) || round_.terminal())
        actor_.clear_run_speed();
    generation_ = snapshot.generation;
    capture_.capture(snapshot, root, seconds, round_.terminal(), round_.elapsed(), round_.allows_pause());
    if (simulation_.active()) capture_.simulated(simulation_.ticks(), simulated_state(root), simulation_.animation());
    frame_metrics().context(snapshot.generation, static_cast<uint32_t>(snapshot.state), capture_.frame().point_count);
}

uint32_t Scene::simulated_state(const Root& root) const noexcept {
    const auto state = simulation_.state();
    if (control_flags_ & VMOD_SCENE_LOCK_RESTART) return state;
    if (gameplay_pause_active(world_.base(), root.scene)) return VMOD_SCENE_PAUSED;
    return state == VMOD_SCENE_PAUSED ? VMOD_SCENE_PLAYING : state;
}

bool Scene::release_simulation(const Root& root) noexcept {
    if (!simulation_runners_.clear(root) || !simulation_.clear(root)) return false;
    confirmed_state_ = confirmed_ticks_ = confirmed_delay_ = 0;
    return true;
}

bool Scene::native_restart() noexcept {
    if (!simulation_.generation()) return true;
    if (!release_simulation(context(world_.base())) || !round_.clear()) {
        restart_status_ = VMOD_START_FAILED; return false;
    }
    control_flags_ = 0;
    actor_.clear(); remote_.clear(); hunter_effects_.clear(); native_draw_.clear(); draw_.clear();
    world_.scene_restarted();
    generation_ = 0;
    return true;
}

Result Scene::execute(const Command& command) noexcept {
    if (!release_simulation(context(world_.base()))) return Result::failed;
    control_flags_ = 0;
    draw_.clear();
    native_draw_.clear();
    remote_.clear();
    hunter_effects_.clear();
    actor_.clear();
    if (!round_.clear()) return Result::failed;
    return world_.execute(command);
}

void Scene::tick(uint64_t generation) noexcept {
    if (result_ == Result::called) {
        const auto status = world_.poll(command_);
        if (status != Result::pending) result_ = status;
        return;
    }
    if (result_ != Result::pending || !command_.id) return;
    if (!generation || command_.generation != generation) {
        result_ = Result::stale;
        return;
    }
    if (!release_simulation(context(world_.base()))) { result_ = Result::failed; return; }
    control_flags_ = 0;
    actor_.clear();
    draw_.clear();
    native_draw_.clear();
    remote_.clear();
    hunter_effects_.clear();
    if (command_.kind == CommandKind::restart) round_.before_restart();
    else if (!round_.clear()) {
        result_ = Result::failed;
        return;
    }
    result_ = world_.execute(command_);
    if (result_ == Result::called && command_.kind == CommandKind::restart) round_.after_restart();
}

void Scene::present(const Root& root) {
    remote_.synchronize(root, generation_);
    hunter_effects_.synchronize(root, generation_);
    native_draw_.synchronize(root, generation_);
    if (gameplay_pause_visible(world_.base(), root.scene)) draw_.clear();
    else draw_.synchronize(root, generation_);
}

vmod_status Scene::request(uint64_t generation, uint32_t kind, std::string_view level, vmod_token& token) noexcept {
    if (busy()) return VMOD_LIMIT;
    if (!generation || generation != generation_) return VMOD_NOT_FOUND;
    if (next_ == 0 || level.size() >= command_.level.size()) return VMOD_INVALID_ARGUMENT;
    command_ = {};
    command_.id = token = next_++;
    command_.generation = generation;
    command_.kind = static_cast<CommandKind>(kind);
    std::ranges::copy(level, command_.level.begin());
    observable_ = true;
    result_ = Result::pending;
    return VMOD_OK;
}

vmod_status Scene::poll(vmod_token token, uint32_t& result) const noexcept {
    if (!observable_ || command_.id != token) return VMOD_NOT_FOUND;
    result = static_cast<uint32_t>(result_);
    return VMOD_OK;
}

vmod_status Scene::control(uint64_t generation, uint32_t flags) noexcept {
    if (!flags && !simulation_.active()) {
        actor_.clear();
        const auto status = round_.set(0, 0);
        if (status == VMOD_OK) control_flags_ = 0;
        return status;
    }
    if (flags && generation != generation_) return VMOD_NOT_FOUND;
    const auto root = context(world_.base());
    if (root.pending || !is_track_scene(world_.base(), root.scene)) return VMOD_NOT_FOUND;
    const auto status = round_.set(root.scene, flags, simulation_.active());
    if (status == VMOD_OK) control_flags_ = flags;
    return status;
}

vmod_status Scene::draw(const vmod_scene_draw* frame, const vmod_draw_label_style* styles,
                        std::span<const vmod_polygon_opacity> opacity_groups) {
    const FrameWorkScope metrics(FrameWork::draw_submit);
    const bool translucent = std::ranges::any_of(opacity_groups, [](const auto& group) {
        return group.opacity > 0.f && group.opacity < 1.f;
    });
    vmod_scene_frame scene{};
    if (frame) {
        if (capture_.read_frame(scene) != VMOD_OK) return VMOD_NOT_FOUND;
        const auto root = context(world_.base());
        if (gameplay_pause_visible(world_.base(), root.scene)) {
            draw_.clear();
            return VMOD_OK;
        }
        if (translucent) {
            if (root.pending || !is_track_scene(world_.base(), root.scene) || frame->generation != scene.generation)
                return VMOD_NOT_FOUND;
            if (!composite_.available()) return VMOD_NOT_SUPPORTED;
        }
        if (native_draw_.submit(root, scene, *frame, styles, opacity_groups)) {
            draw_.clear();
            return VMOD_OK;
        }
    }
    native_draw_.clear();
    if (std::ranges::any_of(opacity_groups, [](const auto& group) { return group.opacity < 1.f; })) {
        return VMOD_NOT_SUPPORTED;
    }
    const auto status = draw_.submit(frame, scene, styles);
    if (status != VMOD_OK || !frame) return status;
    draw_.synchronize(context(world_.base()), generation_);
    if (!draw_.ready()) {
        draw_.clear();
        return VMOD_NOT_SUPPORTED;
    }
    return VMOD_OK;
}

vmod_status Scene::draw_remote(uint64_t generation, std::span<const vmod_remote_actor> actors, float opacity,
                               std::span<const float> opacities) noexcept {
    const FrameWorkScope metrics(FrameWork::remote_draw, static_cast<uint32_t>(actors.size()));
    if (!actors.empty() && generation != generation_) return VMOD_NOT_FOUND;
    return remote_.draw(context(world_.base()), generation, actors, actor_, opacity, opacities);
}

vmod_status Scene::draw_hunter_projectiles(uint64_t generation, std::span<const vmod_hunter_projectile> shots) noexcept {
    if (!generation) {
        hunter_effects_.clear();
        return VMOD_OK;
    }
    vmod_scene_frame frame{};
    if (generation != generation_ || capture_.read_frame(frame) != VMOD_OK) return VMOD_NOT_FOUND;
    return hunter_effects_.projectiles(context(world_.base()), generation, frame.design[1], shots);
}

vmod_status Scene::set_hunter_effects(uint64_t generation, uint64_t scope,
                                    std::span<const vmod_hunter_effect> effects) noexcept {
    if (!generation) {
        hunter_effects_.release_electricity();
        actor_.managed_electricity(false);
        return VMOD_OK;
    }
    vmod_scene_frame frame{};
    if (generation != generation_ || capture_.read_frame(frame) != VMOD_OK) return VMOD_NOT_FOUND;
    const auto status = hunter_effects_.electricity(context(world_.base()), frame, scope, effects);
    if (status == VMOD_OK) actor_.managed_electricity(true);
    else {
        hunter_effects_.release_electricity();
        actor_.managed_electricity(false);
    }
    return status;
}

vmod_status Scene::actor_action(uint64_t generation, uint32_t action) noexcept {
    if (!generation || generation != generation_) return VMOD_NOT_FOUND;
    if (action == VMOD_ACTOR_SIMULATION_RESULT) {
        if (!simulation_.active() || confirmed_delay_ || confirmed_state_ != simulation_.state()) return VMOD_NOT_SUPPORTED;
        return round_.present_result(context(world_.base()), confirmed_state_, confirmed_ticks_);
    }
    const auto status = actor_.action(action);
    if (status == VMOD_OK && action == VMOD_ACTOR_CAUGHT) round_.caught();
    return status;
}

vmod_status Scene::prepare_infected(uint64_t generation) noexcept {
    if (!generation || generation != generation_) return VMOD_NOT_FOUND;
    return remote_.prepare_infected(context(world_.base()), generation);
}

vmod_status Scene::set_local_aim(uint64_t generation, float weight) noexcept {
    if (weight && generation != generation_) return VMOD_NOT_FOUND;
    return actor_.aim(weight);
}

vmod_status Scene::set_local_pose(const vmod_local_pose* pose) noexcept {
    const FrameWorkScope metrics(FrameWork::local_pose, pose ? pose->point_count : 0);
    if (pose && simulation_.active()) {
        const auto root = context(world_.base());
        vmod_status status;
        try {
            const FrameWorkScope native_metrics(FrameWork::pose_native, pose->point_count);
            status = simulation_.pose(root, capture_.frame(), capture_.local_pose_nodes(), *pose);
        }
        catch (...) { return VMOD_START_FAILED; }
        if (status == VMOD_OK) {
            const FrameWorkScope recapture_metrics(FrameWork::pose_recapture);
            if (!capture_.recapture_simulated(root, simulation_.ticks(), simulated_state(root), simulation_.animation()))
                return VMOD_START_FAILED;
        }
        return status;
    }
    if (pose && pose->generation == generation_ && !round_.held() && !round_.terminal()) {
        const auto result = actor_.pose(capture_, *pose);
        if (result == VMOD_OK) {
            pose_sequence_ = pose->sequence;
            return result;
        }
        actor_.clear_pose();
        pose_sequence_ = 0;
        return result;
    }
    actor_.clear_pose();
    pose_sequence_ = 0;
    return pose ? VMOD_NOT_FOUND : VMOD_OK;
}

vmod_status Scene::set_local_run_speed(uint64_t generation, float multiplier) noexcept {
    if (generation && generation != generation_) return VMOD_NOT_FOUND;
    if (multiplier == 1.f) return actor_.set_run_speed(multiplier);
    vmod_scene_frame frame{};
    if (busy() || capture_.read_frame(frame) != VMOD_OK || frame.generation != generation
        || frame.state != VMOD_SCENE_PLAYING) return VMOD_NOT_FOUND;
    return actor_.set_run_speed(multiplier);
}

vmod_status Scene::set_camera(uint64_t generation, const double* position) noexcept {
    if (position && (generation != generation_ || !round_.held())) return VMOD_NOT_FOUND;
    return actor_.camera(position);
}

vmod_status Scene::release() noexcept {
    if (!release_simulation(context(world_.base()))) return VMOD_START_FAILED;
    control_flags_ = 0;
    remote_.clear();
    actor_.clear();
    observable_ = false;
    if (result_ == Result::pending) {
        result_ = Result::expired;
        command_ = {};
    }
    if (!round_.clear()) return VMOD_START_FAILED;
    restart_status_ = VMOD_OK;
    return VMOD_OK;
}

vmod_status Scene::simulation_entity(uint64_t generation, uint32_t index, vmod_simulation_entity& entity) {
    if (!generation || generation != generation_ || busy()) return VMOD_NOT_FOUND;
    return simulation_.entity(context(world_.base()), generation, index, entity);
}

vmod_status Scene::simulation_model(uint64_t generation, uint32_t index, vmod_simulation_model& model,
                                    std::span<vmod_simulation_point> points) {
    if (!generation || generation != generation_ || busy()) return VMOD_NOT_FOUND;
    return simulation_.model(context(world_.base()), generation, index, model, points);
}

vmod_status Scene::simulation_runner(uint64_t generation, uint32_t index, vmod_simulation_runner& runner) {
    if (!generation || generation != generation_ || busy()) return VMOD_NOT_FOUND;
    return simulation_runners_.entity(context(world_.base()), generation, index, runner);
}

vmod_status Scene::simulation_model_runner(uint64_t generation, uint32_t entity, uint32_t& runner) {
    if (!generation || generation != generation_ || busy()) return VMOD_NOT_FOUND;
    return simulation_.model_runner(context(world_.base()), generation, entity, runner);
}

vmod_status Scene::read_actor(vmod_scene_actor& actor) noexcept {
    const auto status = actor_.read_state(actor);
    if (status == VMOD_OK) simulation_.project_actor(context(world_.base()), actor);
    return status;
}

vmod_status Scene::simulate(const vmod_simulation_scene* frame) {
    const FrameWorkScope metrics(FrameWork::simulation, frame ? frame->model_count : 0);
    const auto root = context(world_.base());
    if (!frame) {
        if (!release_simulation(root)) return VMOD_START_FAILED;
        return round_.set(root.scene, control_flags_);
    }
    if (!generation_ || frame->generation != generation_ || busy() || root.pending ||
        !is_track_scene(world_.base(), root.scene)) return VMOD_NOT_FOUND;
    const auto held = round_.set(root.scene, control_flags_, true);
    if (held != VMOD_OK) return held;
    actor_.clear_pose();
    vmod_status status = VMOD_START_FAILED;
    try {
        const auto runners = frame->size >= VMOD_SIMULATION_SCENE_RUNNERS_SIZE
            ? std::span(frame->runners, frame->runner_count) : std::span<const vmod_simulation_runner_pose>{};
        const auto effects = frame->size >= VMOD_SIMULATION_SCENE_EFFECTS_SIZE
            ? std::span(frame->effects, frame->effect_count) : std::span<const vmod_simulation_effect>{};
        const auto source_nodes = capture_.local_pose_nodes();
        const auto pivot = capture_.pose_pivot_index();
        const auto source = pivot < source_nodes.size() ? source_nodes[pivot] : 0;
        status = runners.empty() ? VMOD_OK : simulation_runners_.validate(root, generation_, runners, capture_.local_actor());
        if (status == VMOD_OK) status = simulation_runners_.validate_effects(effects, source);
        if (status == VMOD_OK) status = simulation_.apply(root, generation_, *frame);
        if (status == VMOD_OK && !runners.empty()) simulation_runners_.apply(runners, capture_.local_actor());
        if (status == VMOD_OK && !effects.empty()) simulation_runners_.effects(effects, source);
    }
    catch (...) {
        if (release_simulation(root)) static_cast<void>(round_.set(root.scene, control_flags_));
        throw;
    }
    if (status != VMOD_OK) report_simulation_rejection("scene_submission", status,
        {{"generation", generation_}, {"sequence", frame->sequence}, {"ticks", frame->elapsed_ticks},
         {"models", frame->model_count}, {"runners", frame->runner_count}, {"effects", frame->effect_count},
         {"native_mesh_revision", capture_.frame().mesh_revision}, {"native_points", capture_.frame().point_count}});
    if (status != VMOD_OK && !simulation_.active()) {
        if (round_.set(root.scene, control_flags_) != VMOD_OK) return VMOD_START_FAILED;
    }
    if (status == VMOD_OK) {
        confirmed_state_ = frame->size >= VMOD_SIMULATION_SCENE_RUNNERS_SIZE ? frame->confirmed_state : 0;
        confirmed_ticks_ = frame->size >= VMOD_SIMULATION_SCENE_RUNNERS_SIZE ? frame->confirmed_ticks : 0;
        confirmed_delay_ = frame->size >= VMOD_SIMULATION_SCENE_RUNNERS_SIZE ? frame->confirmed_outcome_delay : 0;
    }
    if (status == VMOD_OK && !capture_.recapture_simulated(root, simulation_.ticks(), simulated_state(root), simulation_.animation())) {
        if (!release_simulation(root) || round_.set(root.scene, control_flags_) != VMOD_OK) return VMOD_START_FAILED;
        return VMOD_NOT_FOUND;
    }
    return status;
}

}