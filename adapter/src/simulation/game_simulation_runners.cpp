#include "game_simulation_runners.hpp"
#include "game_simulation_diagnostics.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace vector_platform::game {
namespace {

struct Range { Address first{}, last{}, capacity{}; };

std::optional<std::vector<Address>> runner_entries(Address source) {
    Range range{};
    if (!read(source, &range, sizeof(range)) || range.last < range.first || range.capacity < range.last
        || (range.last - range.first) % sizeof(Address) || range.last - range.first > VMOD_SIMULATION_RUNNER_LIMIT * sizeof(Address)) return {};
    std::vector<Address> result((range.last - range.first) / sizeof(Address));
    if (!result.empty() && (!range.first || !read(range.first, result.data(), result.size() * sizeof(Address)))) return {};
    return result;
}

std::string_view runner_class(Address image, Address table, std::array<char, 128>& text) {
    if (table < image || table >= image + 0x300000) return {};
    const auto locator = get(table - sizeof(Address));
    if (locator < image || locator >= image + 0x300000) return {};
    const auto descriptor = get(locator + 12);
    if (descriptor < image || descriptor >= image + 0x300000
        || !read(descriptor + 8, text.data(), text.size()) || !std::memchr(text.data(), 0, text.size())) return {};
    return text.data();
}

uint32_t runner_kind(std::string_view name) {
    if (name == ".?AVVisualRunner@@") return VMOD_SIMULATION_IMAGE;
    if (name == ".?AVParticleRunner@@") return VMOD_SIMULATION_PARTICLE;
    if (name == ".?AVPlatformRunner@@") return VMOD_SIMULATION_PLATFORM;
    if (name == ".?AVTrapezoidRunner@@") return VMOD_SIMULATION_TRAPEZOID;
    if (name == ".?AVTriggerRunner@@") return VMOD_SIMULATION_TRIGGER;
    if (name == ".?AVCameraRunner@@") return VMOD_SIMULATION_CAMERA;
    if (name == ".?AVSpawnRunner@@") return VMOD_SIMULATION_SPAWN;
    if (name == ".?AVModelPrimitive@@" || name == ".?AVModelPrimitiveAN@@") return VMOD_SIMULATION_MODEL;
    if (name == ".?AVItemScoreRunner@@" || name == ".?AVCoinRunner@@") return VMOD_SIMULATION_ITEM;
    if (name == ".?AVAreaRunner@@" || name == ".?AVAreaTrickRunner@@" || name == ".?AVAreaCatchRunner@@"
        || name == ".?AVAreaHelpRunner@@") return VMOD_SIMULATION_AREA;
    if (name == ".?AVAnimationRunner@@" || name == ".?AVAnimationVectorRunner@@") return VMOD_SIMULATION_ANIMATION;
    return 0;
}

}

bool SimulatedRunners::current(const Root& root) const noexcept {
    if (!generation_ || root.pending || root.root != root_ || root.scene != scene_ || root.manager != manager_
        || !is_track_scene(image_, scene_) || get(manager_ + 0x20) != level_) return false;
    const auto range = get<Range>(level_ + 0x38);
    return range.first == registry_ && range.last >= range.first && range.last <= range.capacity
        && (range.last - range.first) % sizeof(Address) == 0 && (range.last - range.first) / sizeof(Address) == runners_.size();
}

bool SimulatedRunners::owned(std::size_t index) const noexcept {
    const auto& runner = runners_[index];
    return get(registry_ + index * sizeof(Address)) == runner.object && get(runner.object) == runner.table
        && (!runner.visual || get(runner.object + (runner.description.kind == VMOD_SIMULATION_IMAGE ? 0x80 : 0xA0)) == runner.visual);
}

bool SimulatedRunners::prepare(const Root& root, uint64_t generation) {
    if (generation_ == generation && current(root)) return true;
    if (!clear(root) || !generation || root.pending || !root.scene || !is_track_scene(image_, root.scene)) return false;
    const auto level = get(root.manager + 0x20);
    const auto entries = runner_entries(level + 0x38);
    if (!entries || entries->empty()) return false;
    std::vector<Runner> prepared;
    for (const auto object : *entries) {
        Runner runner; runner.object = object; runner.table = get(object);
        std::array<char, 128> text{};
        const auto name = runner_class(image_, runner.table, text);
        const auto kind = runner_kind(name);
        if (!kind || !read(object + 0x18, runner.description.position, sizeof(runner.description.position))
            || !std::ranges::all_of(runner.description.position, [](double axis) { return std::abs(axis) <= 1e7; })) return false;
        runner.description.generation = generation; runner.description.id = static_cast<uint32_t>(prepared.size() + 1); runner.description.kind = kind;
        runner.coin = name == ".?AVCoinRunner@@";
        runner.trick = name == ".?AVAreaTrickRunner@@";
        if (kind == VMOD_SIMULATION_IMAGE || kind == VMOD_SIMULATION_ITEM) {
            runner.visual = get(object + (kind == VMOD_SIMULATION_IMAGE ? 0x80 : 0xA0));
            if (!runner.visual || !get(runner.visual) || !read(runner.visual + 0xD3, &runner.visible, sizeof(runner.visible))) return false;
        }
        if (kind == VMOD_SIMULATION_IMAGE && (!read(object + 0xB8, runner.color.data(), sizeof(runner.color))
            || !std::ranges::all_of(runner.color, [](float value) { return std::isfinite(value) && value >= 0 && value <= 255; }))) return false;
        prepared.push_back(runner);
    }
    root_ = root.root; scene_ = root.scene; manager_ = root.manager; level_ = level; generation_ = generation;
    registry_ = get(level + 0x38); runners_ = std::move(prepared);
    return true;
}

vmod_status SimulatedRunners::entity(const Root& root, uint64_t generation, uint32_t index, vmod_simulation_runner& output) {
    if (!prepare(root, generation)) return VMOD_NOT_SUPPORTED;
    if (index >= runners_.size()) return VMOD_NOT_FOUND;
    if (!owned(index)) return VMOD_NOT_FOUND;
    output = runners_[index].description;
    return VMOD_OK;
}

vmod_status SimulatedRunners::validate(const Root& root, uint64_t generation, std::span<const vmod_simulation_runner_pose> poses, Address actor) {
    if (!prepare(root, generation) || poses.size() != runners_.size()) return VMOD_NOT_FOUND;
    std::array<std::optional<std::vector<Address>>, 3> collected;
    for (const auto& pose : poses) {
        if (!pose.runner || pose.runner > runners_.size() || !owned(pose.runner - 1)) return VMOD_NOT_FOUND;
        const auto& runner = runners_[pose.runner - 1];
        if ((pose.flags & VMOD_SIMULATION_ITEM_PREDICTED) && runner.description.kind != VMOD_SIMULATION_ITEM)
            return VMOD_NOT_SUPPORTED;
        if ((pose.flags & VMOD_SIMULATION_TRICK_ACTIVE) && !runner.trick) return VMOD_NOT_SUPPORTED;
        if (runner.trick && (runner.trick_active || (pose.flags & VMOD_SIMULATION_TRICK_ACTIVE))
            && (!actor || get(actor) != image_ + 0x256794)) return VMOD_NOT_FOUND;
        const auto reward = pose.flags & (VMOD_SIMULATION_ITEM_CONFIRMED | VMOD_SIMULATION_TRICK_CONFIRMED);
        if (reward) {
            if ((reward == VMOD_SIMULATION_ITEM_CONFIRMED ? runner.description.kind != VMOD_SIMULATION_ITEM
                : reward != VMOD_SIMULATION_TRICK_CONFIRMED || !runner.trick)
                || !actor || get(actor) != image_ + 0x256794) {
                report_simulation_rejection("reward_binding", VMOD_NOT_SUPPORTED, {{"runner", pose.runner},
                    {"kind", runner.description.kind}, {"flags", pose.flags}, {"trick", runner.trick},
                    {"actor_valid", actor && get(actor) == image_ + 0x256794}, {"generation", generation}});
                return VMOD_NOT_SUPPORTED;
            }
            auto& history = collected[runner.trick ? 2 : runner.coin ? 1 : 0];
            if (!history) history = runner_entries(actor + (runner.trick ? 0x60 : runner.coin ? 0x50 : 0x44));
            if (!history) {
                report_simulation_rejection("reward_history", VMOD_NOT_SUPPORTED,
                    {{"runner", pose.runner}, {"coin", runner.coin}, {"trick", runner.trick}, {"generation", generation}});
                return VMOD_NOT_SUPPORTED;
            }
        }
        if (runner.description.kind != VMOD_SIMULATION_IMAGE
            && std::ranges::any_of(pose.color, [](float value) { return value != 1.f; })) {
            report_simulation_rejection("runner_color", VMOD_NOT_SUPPORTED, {{"runner", pose.runner},
                {"kind", runner.description.kind}, {"color", pose.color}, {"generation", generation}});
            return VMOD_NOT_SUPPORTED;
        }
    }
    return VMOD_OK;
}

void SimulatedRunners::move(const Runner& runner, const double* position) const {
    if (runner.description.kind == VMOD_SIMULATION_MODEL) {
        std::memcpy(reinterpret_cast<void*>(runner.object + 0x18), position, sizeof(double) * 2);
        return;
    }
    if (runner.description.kind == VMOD_SIMULATION_MODEL) return;
    const std::array delta{position[0] - get<double>(runner.object + 0x18), position[1] - get<double>(runner.object + 0x20)};
    if (delta[0] || delta[1]) reinterpret_cast<void (__thiscall*)(Address, const double*)>(get(runner.table + 0x14))(runner.object, delta.data());
}

void SimulatedRunners::color(const Runner& runner, const float* channels) const {
    if (runner.description.kind != VMOD_SIMULATION_IMAGE) return;
    const auto current = get<std::array<float, 4>>(runner.object + 0xB8);
    if (std::equal(channels, channels + 4, current.begin())) return;
    reinterpret_cast<void (__thiscall*)(Address, float, float, float, float)>(image_ + 0x114320)
        (runner.object, channels[0], channels[1], channels[2], channels[3]);
}

void SimulatedRunners::visibility(const Runner& runner, bool visible) const {
    if (runner.visual && get<uint8_t>(runner.visual + 0xD3) != static_cast<uint8_t>(visible))
        reinterpret_cast<void (__thiscall*)(Address, uint32_t)>(get(get(runner.visual) + 0x68))(runner.visual, visible ? 1u : 0u);
}

void SimulatedRunners::confirm_trick(const Runner& runner, Address actor) const {
    const auto active = reinterpret_cast<Address*>(image_ + 0x2E110C);
    const auto previous = *active;
    *active = runner.object;
    try { reinterpret_cast<void (__cdecl*)(Address)>(image_ + 0x13D40)(actor); }
    catch (...) { *active = previous; throw; }
    *active = previous;
    const auto collected = runner_entries(actor + 0x60);
    if (!collected || std::ranges::find(*collected, runner.object) == collected->end())
        throw std::runtime_error("Vector rejected the confirmed trick presentation");
}

void SimulatedRunners::apply(std::span<const vmod_simulation_runner_pose> poses, Address actor) {
    active_ = true;
    std::array<std::optional<std::vector<Address>>, 3> collected;
    for (const auto& pose : poses) {
        auto& runner = runners_[pose.runner - 1];
        const auto pickup = (pose.flags & (VMOD_SIMULATION_ITEM_PREDICTED | VMOD_SIMULATION_ITEM_CONFIRMED)) != 0;
        if (!runner.pickup_playing || !pickup) move(runner, pose.position);
        std::array<float, 4> channels;
        for (std::size_t channel = 0; channel < channels.size(); ++channel) channels[channel] = pose.color[channel] * 255.f;
        color(runner, channels.data());
        bool already_collected{};
        if (pose.flags & VMOD_SIMULATION_ITEM_CONFIRMED) {
            auto& history = collected[runner.coin ? 1 : 0];
            if (!history) history = runner_entries(actor + (runner.coin ? 0x50 : 0x44));
            if (!history) throw std::runtime_error("Native item history changed during simulated presentation");
            already_collected = std::ranges::find(*history, runner.object) != history->end();
        }
        if (runner.pickup_playing && !pickup) {
            reinterpret_cast<void (__thiscall*)(Address)>(get(runner.table + 4))(runner.object);
            runner.pickup_playing = false;
        }
        if (!runner.pickup_playing) {
            visibility(runner, (pickup && !already_collected) || (pose.flags & VMOD_SIMULATION_RUNNER_VISIBLE) != 0);
            if (pickup && !already_collected) {
                reinterpret_cast<void (__thiscall*)(Address)>(get(runner.table + 0x30))(runner.object);
                runner.pickup_playing = true;
            }
        }
        const auto trick_active = (pose.flags & VMOD_SIMULATION_TRICK_ACTIVE) != 0;
        if (runner.trick && trick_active != runner.trick_active) {
            reinterpret_cast<void (__thiscall*)(Address, Address)>(get(runner.table + (trick_active ? 0x38 : 0x3C)))(runner.object, actor);
            runner.trick_active = trick_active;
        }
        if (pose.flags & (VMOD_SIMULATION_ITEM_CONFIRMED | VMOD_SIMULATION_TRICK_CONFIRMED)) {
            auto& history = collected[runner.trick ? 2 : runner.coin ? 1 : 0];
            if (!history) history = runner_entries(actor + (runner.trick ? 0x60 : runner.coin ? 0x50 : 0x44));
            if (!history) throw std::runtime_error("Native item history changed during simulated presentation");
            if (std::ranges::find(*history, runner.object) == history->end()) {
                if (runner.trick) confirm_trick(runner, actor);
                else {
                    reinterpret_cast<void (__thiscall*)(Address, Address)>(get(runner.table + 0x34))(runner.object, actor);
                }
                history->push_back(runner.object);
            }
        }
    }
}

vmod_status SimulatedRunners::validate_effects(std::span<const vmod_simulation_effect> effects, Address source) const {
    for (const auto& effect : effects) {
        if (!effect.runner) continue;
        if (effect.runner > runners_.size() || !owned(effect.runner - 1)) return VMOD_NOT_FOUND;
        const auto kind = runners_[effect.runner - 1].description.kind;
        if (kind != VMOD_SIMULATION_ANIMATION && kind != VMOD_SIMULATION_PARTICLE) {
            report_simulation_rejection("effect_kind", VMOD_NOT_SUPPORTED, {{"runner", effect.runner}, {"kind", kind}});
            return VMOD_NOT_SUPPORTED;
        }
        if (kind == VMOD_SIMULATION_PARTICLE && !source) return VMOD_NOT_FOUND;
    }
    return VMOD_OK;
}

void SimulatedRunners::effects(std::span<const vmod_simulation_effect> effects, Address source) {
    active_ = true;
    for (const auto& effect : effects) {
        if (!effect.runner) {
            if (effect.sequence <= sound_sequence_) continue;
            sound_sequence_ = effect.sequence;
            if (effect.age_ticks > 15 || get<uint8_t>(image_ + 0x2E3364)) continue;
            const auto audio = reinterpret_cast<Address (__cdecl*)()>(image_ + 0xCE040)();
            if (!audio || reinterpret_cast<int (__thiscall*)(Address, const char*, bool)>(image_ + 0xCDA50)(audio, effect.sound, false) < 0)
                throw std::runtime_error("Vector could not play an authoritative sound");
            continue;
        }
        auto& runner = runners_[effect.runner - 1];
        if (effect.sequence < runner.effect_sequence) continue;
        if (effect.sequence > runner.effect_sequence) {
            if (runner.description.kind == VMOD_SIMULATION_PARTICLE) {
                reinterpret_cast<void (__thiscall*)(Address, Address)>(image_ + 0xA23D0)(runner.object, source);
            } else reinterpret_cast<void (__thiscall*)(Address)>(get(runner.table + 0x2C))(runner.object);
            runner.effect_sequence = effect.sequence; runner.effect_age = 0; runner.effect_done = false;
        }
        for (unsigned step = 0; step < 16 && !runner.effect_done && runner.effect_age < effect.age_ticks; ++step) {
            runner.effect_done = reinterpret_cast<bool (__thiscall*)(Address)>(get(runner.table + 8))(runner.object);
            ++runner.effect_age;
        }
    }
}

bool SimulatedRunners::restore_values() noexcept {
    try {
        for (std::size_t index = 0; index < runners_.size(); ++index) if (owned(index)) {
            const auto& runner = runners_[index];
            if (runner.trick && get(image_ + 0x2E110C) == runner.object)
                *reinterpret_cast<Address*>(image_ + 0x2E110C) = 0;
            if (runner.effect_sequence || runner.pickup_playing)
                reinterpret_cast<void (__thiscall*)(Address)>(get(runner.table + 4))(runner.object);
            move(runner, runner.description.position); color(runner, runner.color.data()); visibility(runner, runner.visible != 0);
        }
        return true;
    } catch (...) { return false; }
}

bool SimulatedRunners::clear(const Root& root) noexcept {
    if (active_ && current(root)) {
        if (!restore_values()) return false;
    }
    runners_.clear(); root_ = scene_ = manager_ = level_ = registry_ = 0; generation_ = sound_sequence_ = 0; active_ = false;
    return true;
}

}