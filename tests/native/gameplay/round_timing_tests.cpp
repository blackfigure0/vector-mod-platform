#include "gameplay/game_round_timing.hpp"

#include <cmath>
#include <iostream>
#include <limits>
#include <stdexcept>
#include "ui/hunter/game_hunter_presentation_policy.hpp"
#include <cstdlib>

namespace {

using vector_platform::game::HunterRoundTiming;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void simulation_rate_is_independent_of_callback_rate() {
    for (const auto rate : {20, 25, 30, 60, 144}) {
        HunterRoundTiming timing;
        int ticks = 0;
        double previous_sample = 0.;
        for (int frame = 0; frame <= rate * 10; ++frame) {
            const auto now = 1000. + static_cast<double>(frame) / rate;
            const auto steps = timing.advance(now);
            require(steps.count >= 0 && steps.count <= HunterRoundTiming::maximum_steps,
                "Simulation work exceeded its per-callback bound");
            for (int step = 0; step < steps.count; ++step) {
                const auto sample = steps.first_time + step * HunterRoundTiming::step_seconds;
                require(sample > previous_sample, "Contact samples must advance monotonically");
                require(sample <= now + 1e-8, "Simulation must not run ahead of wall time");
                previous_sample = sample;
                ++ticks;
            }
        }
        require(std::abs(ticks - 601) <= 1, "Ten wall seconds must advance about 600 simulation ticks");
    }
}

void a_long_stall_has_bounded_recovery() {
    HunterRoundTiming timing;
    require(timing.advance(1000.).count == 1, "First callback must initialize one step");
    const auto recovered = timing.advance(1060.);
    require(recovered.count == HunterRoundTiming::maximum_steps, "Long stall must be bounded");
    require(recovered.first_time >= 1060. - .051, "Old accumulated debt must be discarded");
    require(timing.advance(1060.).count == 0, "Recovery must not replay the discarded debt");
}

void pause_restart_and_new_scene_start_without_old_debt() {
    HunterRoundTiming timing;
    timing.advance(1000.);
    timing.reset();
    require(timing.advance(1200.).count == 1, "Reset must discard paused-scene time");
    timing.reset();
    require(timing.advance(1200.001).count == 1, "Restart must begin with a fresh step");
}

void invalid_or_reversed_time_cannot_create_unbounded_work() {
    HunterRoundTiming timing;
    timing.advance(1000.);
    for (const auto invalid : {0., -1., std::numeric_limits<double>::infinity(),
                              std::numeric_limits<double>::quiet_NaN()}) {
        require(timing.advance(invalid).count == 0, "Invalid clock must not simulate");
        require(timing.advance(1000.).count == 1, "Invalid clock must reset accumulated time");
    }
    require(timing.advance(900.).count == 1, "A reversed clock must rebase safely");
    require(timing.advance(900.).count == 0, "Same timestamp must not advance twice");
}

}

namespace presentation {
using namespace vector_platform::game;

void require(bool condition) {
    if (!condition) std::abort();
}

int run() {
    require(hunter_effect_frame(VMOD_HUNTER_CHARGE, 0) == 0);
    require(hunter_effect_frame(VMOD_HUNTER_CHARGE, .051f) == 1);
    require(hunter_effect_frame(VMOD_HUNTER_CHARGE, .801f) == 0);
    require(hunter_effect_frame(VMOD_HUNTER_CATCH, .481f) == 0);
    require(hunter_effect_frame(VMOD_HUNTER_CATCH, .951f) == 47);
    vmod_scene_frame scene{};
    scene.design[0] = 1000;
    scene.design[1] = 600;
    scene.transform[0] = scene.transform[3] = 1;
    float point[]{500, 300};
    require(hunter_sound_gain(scene, point) == 1);
    point[0] = 1000;
    require(hunter_sound_gain(scene, point) == 0);
    point[0] = 937.5f;
    require(std::abs(hunter_sound_gain(scene, point) - .5f) < .001f);
    scene.transform[4] = -500;
    point[0] = 1000;
    require(hunter_sound_gain(scene, point) == 1);
    point[0] = std::numeric_limits<float>::quiet_NaN();
    require(hunter_sound_gain(scene, point) == 0);
    HunterSoundBudget budget;
    for (unsigned index = 0; index < VMOD_HUNTER_EFFECT_LIMIT; ++index) require(budget.reserve(10, .801));
    require(!budget.reserve(10.8, .801));
    require(budget.reserve(10.802, .747));
    require(!budget.reserve(10, std::numeric_limits<double>::quiet_NaN()));
    return 0;
}
}

int main() {
    const auto presentation_result = presentation::run();
    try {
        simulation_rate_is_independent_of_callback_rate();
        a_long_stall_has_bounded_recovery();
        pause_restart_and_new_scene_start_without_old_debt();
        invalid_or_reversed_time_cannot_create_unbounded_work();
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return (1) | presentation_result;
    }
    return presentation_result;
}