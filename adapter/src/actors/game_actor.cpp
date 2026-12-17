#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_actor.hpp"
#include "gameplay/game_capture.hpp"
#include "core/native_bindings.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <utility>

extern "C" const float* __fastcall vector_run_velocity(uintptr_t definition, uintptr_t controller) noexcept {
    return vector_platform::game::SceneActor::run_velocity(definition, controller);
}

#if defined(_MSC_VER)
extern "C" __declspec(naked) void vector_run_velocity_hook() {
    __asm {
        mov edx, esi
        jmp vector_run_velocity
    }
}
#else
extern "C" __attribute__((naked)) void vector_run_velocity_hook() {
    __asm__("movl %esi, %edx\njmp @vector_run_velocity@8");
}
#endif

namespace vector_platform::game {
namespace {

constexpr Address human_table = 0x256794;
constexpr Address layer_table = 0x25685C;
constexpr Address update_method = 0x91110;
constexpr Address config_offset = 0x38;
constexpr Address run_velocity_call = 0x8CDCD;
constexpr Address animation_velocity = 0xE580;
constexpr Address velocity_offset = 0x50;
using Method = void (__thiscall*)(Address);
using ActorMethod = void (__thiscall*)(Address, Address);

struct Range {
    Address begin, end, capacity;
};

using Collide = void (__thiscall*)(Address, Address, int, int, int, int);

struct ActorBindings {
    NativeFunction<void (__thiscall*)(Address, Range, int, int)> animate{0x90D90};
    NativeFunction<void (__thiscall*)(Range*, const char*, uint32_t)> make_string{0x1450};
    NativeFunction<ActorMethod> shock{0x8DEF0};
    NativeFunction<Collide> collide{0x8BBF0};
    NativeFunction<ActorMethod> lose{0x7BB40};
    NativeFunction<Method> refresh_camera{0x46F30};
    NativeFunction<Method> refresh_layer{0x111D40};
    NativeFunction<void (__thiscall*)(Address, unsigned)> delete_actor{0x90150};
    Address animate_return = 0x90E67;
    Address collide_return = 0x8BE38;
    Address model = 8;
    Address controller = 0x2C;
    Address controller_owner = 8;
    Address current_animation = 0x10;
    Address animation_name = 0x74;
    Address active = 0x27;
    Address can_contact = 0xB8;
    Address bot_updates = 0x84;
    Address actor_status = 0xC;
    Address blocked = 8;
    Address control_disabled = 0x6C;
    Address input_allowed = 0x81;
    Address reactions_allowed = 0x83;
    Address first_frame = 0x24;
    Address advanced_frame = 0x34;
    Address frame_subdivisions = 0x30;
    Address facing = 0x70;
    Address contact_intervals = 0x94;
    Address interval_first = 8;
    Address interval_last = 10;
    Address interval_protected = 0xD;
    Address scene_camera = 0x11C;
    Address camera_position = 0x10;
    Address model_layer = 0xB98;
    Address layer_visible = 0xD3;
};

constexpr ActorBindings actor_bindings{};

template<typename Value>
void store(Address address, Value value) noexcept {
    std::memcpy(reinterpret_cast<void*>(address), &value, sizeof(value));
}

template<size_t Limit>
size_t entries(Address field, std::array<Address, Limit>& result) noexcept {
    const auto data = get<Range>(field);
    if (!data.begin || data.end < data.begin || data.capacity < data.end
        || data.capacity - data.begin > sizeof(result) || (data.end - data.begin) % sizeof(Address)
        || !read(data.begin, result.data(), data.end - data.begin)) return 0;
    return (data.end - data.begin) / sizeof(Address);
}

bool contains_actor(Address manager, Address actor) noexcept {
    std::array<Address, 64> data{};
    const auto sample = std::span(data).first(entries(manager, data));
    return std::ranges::find(sample, actor) != sample.end();
}

bool named(Address name, std::string_view expected) noexcept {
    const auto range = get<Range>(name);
    std::array<char, 24> bytes{};
    return range.begin && range.end >= range.begin && range.capacity >= range.end
        && range.end - range.begin == expected.size() && expected.size() <= bytes.size()
        && read(range.begin, bytes.data(), expected.size()) && std::string_view(bytes.data(), expected.size()) == expected;
}

std::optional<bool> cutscene(Address controller) noexcept {
    const auto range = read_value<Range>(controller + actor_bindings.animation_name);
    if (!range || range->end < range->begin) return {};
    if (range->end - range->begin < 2) return false;
    std::array<char, 2> prefix{};
    if (!read(range->begin, prefix.data(), prefix.size())) return {};
    return (prefix[0] == 'C' || prefix[0] == 'c') && (prefix[1] == 'S' || prefix[1] == 's');
}

struct AnimationState {
    uint32_t predicates = VMOD_CONTACT_UNKNOWN;
    uint32_t window{};
};

AnimationState animation_state(Address actor, Address controller) noexcept {
    if (!actor || !controller || get(controller + actor_bindings.controller_owner) != actor) return {};
    const auto status = read_value(actor + actor_bindings.actor_status);
    const auto active = read_value<uint8_t>(actor + actor_bindings.active);
    const auto contact = read_value<uint8_t>(actor + actor_bindings.can_contact);
    if (!status || !active || !contact) return {};
    const auto blocked = *status ? read_value<uint8_t>(*status + actor_bindings.blocked) : std::optional<uint8_t>{0};
    const auto first = read_value<int32_t>(controller + actor_bindings.first_frame);
    const auto advanced = read_value<int32_t>(controller + actor_bindings.advanced_frame);
    const auto disabled = read_value<uint32_t>(actor + actor_bindings.control_disabled);
    const auto input = read_value<uint8_t>(controller + actor_bindings.input_allowed);
    const auto reactions = read_value<uint8_t>(controller + actor_bindings.reactions_allowed);
    const auto in_cutscene = cutscene(controller);
    if (!blocked || !first || !advanced || !disabled || !input || !reactions || !in_cutscene) return {};

    AnimationState state;
    state.predicates = *active && *contact ? VMOD_CONTACT_ACTIVE : 0u;
    if (*blocked) state.predicates |= VMOD_CONTACT_BLOCKED;
    if (*in_cutscene) state.predicates |= VMOD_CONTACT_CUTSCENE;
    const auto animation = get(controller + actor_bindings.current_animation);
    const auto frame = static_cast<int64_t>(*first) + std::max<int64_t>(0, static_cast<int64_t>(*advanced) - 2);
    const bool can_control = !*disabled && *input && *reactions;
    std::array<Address, 512> intervals{};
    const auto count = animation ? entries(animation + actor_bindings.contact_intervals, intervals) : 0;
    for (const auto interval : std::span(intervals).first(count)) {
        if (!interval) continue;
        const auto begin = read_value<int16_t>(interval + actor_bindings.interval_first);
        const auto end = read_value<int16_t>(interval + actor_bindings.interval_last);
        if (!begin || !end) return {};
        if (frame < *begin || frame > *end) continue;
        const auto protected_frame = read_value<uint8_t>(interval + actor_bindings.interval_protected);
        if (!protected_frame) return {};
        if (*protected_frame) state.predicates |= VMOD_CONTACT_PROTECTED;
        if (!can_control || state.window) continue;
        const auto keys = get(interval + 0x1C);
        std::array<Address, 128> data{};
        for (const auto key : std::span(data).first(entries(keys, data))) {
            if (key && get<uint32_t>(key + 0x0C) == 2) {
                const auto reactions = get<Range>(get(key + 4));
                if (reactions.begin && reactions.end > reactions.begin && reactions.end <= reactions.capacity) {
                    state.window = 1;
                    break;
                }
            }
        }
    }
    return state;
}

class ReactionSearch {
public:
    Address find(Address configuration) noexcept {
        std::array<Address, 512> animations{};
        for (auto animation : std::span(animations).first(entries(configuration + 0x14, animations))) {
            if (!named(animation, "Jump") && !named(animation, "Fly")
                && !named(animation, "CollisionToFly")) continue;
            std::array<Address, 512> intervals{};
            for (auto interval : std::span(intervals).first(entries(animation + actor_bindings.contact_intervals, intervals))) {
                if (const auto result = visit(interval, 0)) return result;
            }
        }
        return 0;
    }

private:
    Address visit(Address address, unsigned depth) noexcept {
        const auto seen = std::span(visited_).first(count_);
        if (address < 0x10000 || depth > 5 || count_ == visited_.size()
            || std::ranges::find(seen, address) != seen.end()) return 0;
        visited_[count_++] = address;
        if (named(address + 4, "FlyObjectCollision")) {
            const auto first = get<int16_t>(address + 0x10);
            if ((first == 1 || first == 12) && get<uint8_t>(address + 0x30) <= 1
                && !get<uint8_t>(address + 0x70)) return address;
        }
        for (Address offset = 0; offset < 0x30; offset += sizeof(Address)) {
            std::array<Address, 128> children{};
            for (const auto list : {get(address + offset), address + offset}) {
                for (const auto child : std::span(children).first(entries(list, children))) {
                    if (const auto result = visit(child, depth + 1)) return result;
                }
            }
        }
        return 0;
    }

    std::array<Address, 4096> visited_{};
    size_t count_{};
};

bool supports_animation(Address base) noexcept {
    constexpr std::array<uint8_t, 5> prefix{0x55, 0x8B, 0xEC, 0x6A, 0xFF};
    constexpr std::array<uint8_t, 3> suffix{0xC2, 0x14, 0x00};
    return get<std::array<uint8_t, 5>>(base + actor_bindings.animate.rva) == prefix
        && get<std::array<uint8_t, 3>>(base + actor_bindings.animate_return) == suffix;
}

double seconds() noexcept {
    LARGE_INTEGER counter{}, frequency{};
    if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&counter) || frequency.QuadPart <= 0) {
        return 0;
    }
    return static_cast<double>(counter.QuadPart) / static_cast<double>(frequency.QuadPart);
}

void capture_motion(Address controller, vmod_scene_actor& actor) noexcept {
    const auto first = read_value<uint32_t>(controller + actor_bindings.first_frame);
    const auto advanced = read_value<uint32_t>(controller + actor_bindings.advanced_frame);
    const auto middle = read_value<uint32_t>(controller + actor_bindings.frame_subdivisions);
    const auto facing = read_value<uint32_t>(controller + actor_bindings.facing);
    if (!first || !advanced || !middle || !facing) return;
    actor.direction = *facing == 1 ? 1 : -1;
    const auto range = get<Range>(controller + 0x3C);
    if (!range.begin || range.begin >= range.end || range.end > range.capacity || *middle >= 16) return;
    const auto [begin, end, limit] = get<Range>(get(range.begin));
    if (!begin || begin > end || end > limit || (end - begin) % 24) return;
    const auto remaining = (end - begin) / 24;
    const auto divisions = *middle + 1;
    const auto frame = static_cast<uint64_t>(*first) + (*advanced > 2 ? *advanced - 2 : 0) + (remaining != 0);
    if (remaining >= divisions || !frame || frame > UINT16_MAX) return;
    actor.motion_frame = static_cast<uint32_t>(frame);
    actor.motion_step = divisions - remaining;
    actor.motion_divisions = divisions;
}

}

thread_local SceneActor* SceneActor::run_speed_owner_{};

SceneActor::SceneActor(Address image) noexcept
    : image_(image), aim_(image),
      run_speed_hook_(ImagePatch::call(image + run_velocity_call, image + animation_velocity,
          reinterpret_cast<Address>(&vector_run_velocity_hook))) {}

bool SceneActor::run_speed_available() const noexcept {
    constexpr std::array<uint8_t, 4> getter{0x8D, 0x41, 0x50, 0xC3};
    return get<std::array<uint8_t, 4>>(image_ + animation_velocity) == getter && run_speed_hook_.matches(false);
}

vmod_status SceneActor::set_run_speed(float multiplier) noexcept {
    if (multiplier == 1.f) {
        clear_run_speed();
        return VMOD_OK;
    }
    const auto view = context(image_);
    const auto actor = local_player(image_, view);
    if (view.pending || !actor || !is_track_scene(image_, view.scene)) return VMOD_NOT_FOUND;
    if (run_speed_owner_ && run_speed_owner_ != this) return VMOD_DUPLICATE;
    if (!run_speed_hook_.matches(true) && (!run_speed_available() || !run_speed_hook_.replace(true)))
        return VMOD_NOT_SUPPORTED;
    speed_actor_ = actor;
    run_multiplier_ = multiplier;
    run_speed_owner_ = this;
    return VMOD_OK;
}

void SceneActor::clear_run_speed() noexcept {
    if (run_speed_owner_ == this) run_speed_owner_ = nullptr;
    speed_actor_ = 0;
    run_multiplier_ = 1.f;
}

bool SceneActor::restore_run_speed_hook() noexcept {
    clear_run_speed();
    return !run_speed_hook_.matches(true) || run_speed_hook_.replace(false);
}

const float* SceneActor::run_velocity(Address definition, Address controller) noexcept {
    const auto velocity = definition + velocity_offset;
    auto* owner = run_speed_owner_;
    if (owner && get(controller + actor_bindings.controller_owner) == owner->speed_actor_ && named(definition, "RunForward")) {
        auto native = get<std::array<float, 3>>(velocity);
        if (native[0] > 0.f && std::isfinite(native[0]) && native[1] == 0.f && native[2] == 0.f) {
            native[0] *= owner->run_multiplier_;
            owner->run_velocity_ = native;
            return owner->run_velocity_.data();
        }
    }
    return reinterpret_cast<const float*>(velocity);
}

thread_local SceneActor* SceneActor::bound_{};

std::optional<SceneActor::Bot> SceneActor::find_bot(const Root& view) const noexcept {
    std::array<Address, 64> models{};
    std::optional<Bot> result;
    for (const auto model : std::span(models).first(entries(view.manager, models))) {
        const auto configuration = get(model + config_offset);
        if (get(model) != image_ + human_table || !named(configuration + 0x20, "Hunter")
            || read_value<uint8_t>(configuration + 0x44) != 0) continue;
        if (result) return {};
        const auto attack = get(get(model + 0x10) + 0x20);
        const auto targets = read_value<Range>(attack + 4);
        const auto object = get(model + actor_bindings.model);
        const auto layer = get(object + actor_bindings.model_layer);
        if (get(attack) != model || !targets || targets->begin > targets->end || targets->end > targets->capacity
            || targets->capacity - targets->begin > 4096 || get(object + 0xB9C) != model
            || get(layer) != image_ + layer_table) return {};
        const auto active = read_value<uint8_t>(model + actor_bindings.active);
        const auto updates = read_value<uint8_t>(model + actor_bindings.bot_updates);
        const auto contact = read_value<uint8_t>(model + actor_bindings.can_contact);
        const auto visible = read_value<uint8_t>(layer + actor_bindings.layer_visible);
        if (!active || !updates || !contact || !visible) return {};
        result = Bot{model, view.manager, attack, layer, targets->begin, targets->end,
                     {*active, *updates, *contact, *visible}};
    }
    return result;
}

bool SceneActor::shock_model(const Root& view, Address object) const noexcept {
    const auto bot = find_bot(view);
    constexpr std::array<uint8_t, 5> entry{0x55, 0x8B, 0xEC, 0x6A, 0xFF};
    if (!bot || !object || get<std::array<uint8_t, 5>>(image_ + actor_bindings.shock.rva) != entry) return false;
    actor_bindings.shock.at(image_)(bot->attack, object);
    return true;
}

bool SceneActor::disable_bot(const Root& view) noexcept {
    if (bot_.actor) return bot_.manager == view.manager && contains_actor(view.manager, bot_.actor);
    const auto bot = find_bot(view);
    if (!bot || bound_ || !read(image_ + human_table - sizeof(Address), bot_table_.data(), sizeof(bot_table_))
        || bot_table_[1] != image_ + actor_bindings.delete_actor.rva || bot_table_[1 + 0x14 / sizeof(Address)] != image_ + update_method) {
        return false;
    }
    bot_ = *bot;
    bot_table_[1] = reinterpret_cast<Address>(&bot_delete);
    bot_table_[1 + 0x14 / sizeof(Address)] = reinterpret_cast<Address>(&bot_update);
    bound_ = this;
    store(bot_.actor, reinterpret_cast<Address>(bot_table_.data() + 1));
    store<uint8_t>(bot_.actor + actor_bindings.active, 0);
    store<uint8_t>(bot_.actor + actor_bindings.bot_updates, 0);
    store<uint8_t>(bot_.actor + actor_bindings.can_contact, 0);
    store<uint8_t>(bot_.layer + actor_bindings.layer_visible, 0);
    store(bot_.attack + 8, bot_.begin);
    return true;
}

void SceneActor::restore_bot() noexcept {
    const auto bot = std::exchange(bot_, {});
    if (!bot.actor) return;
    if (get(bot.actor) == reinterpret_cast<Address>(bot_table_.data() + 1)) {
        store(bot.actor, image_ + human_table);
        store(bot.actor + actor_bindings.active, bot.saved[0]);
        store(bot.actor + actor_bindings.bot_updates, bot.saved[1]);
        store(bot.actor + actor_bindings.can_contact, bot.saved[2]);
        if (get(get(bot.actor + actor_bindings.model) + 0xB98) == bot.layer) store(bot.layer + actor_bindings.layer_visible, bot.saved[3]);
        const auto targets = read_value<Range>(bot.attack + 4);
        if (get(bot.attack) == bot.actor && targets && targets->begin <= bot.end && bot.end <= targets->capacity) {
            store(bot.attack + 8, bot.end);
        }
    }
    if (bound_ == this) bound_ = nullptr;
}

void __fastcall SceneActor::bot_delete(Address actor, void*, unsigned flags) noexcept {
    auto* const owner = bound_;
    if (!owner) return;
    const auto image = owner->image_;
    if (owner->bot_.actor == actor) owner->restore_bot();
    actor_bindings.delete_actor.at(image)(actor, flags);
}

void __fastcall SceneActor::bot_update(Address, void*, float) noexcept {}

bool SceneActor::animate(Address player, const char* name, int frame) noexcept {
    if (!player || !supports_animation(image_)) return false;
    Range text{};
    actor_bindings.make_string.at(image_)(&text, name, 0);
    if (!text.begin) return false;
    actor_bindings.animate.at(image_)(player, text, 0, frame);
    return true;
}

vmod_status SceneActor::aim(float weight) noexcept {
    if (!std::isfinite(weight) || weight < 0 || weight > 1) return VMOD_INVALID_ARGUMENT;
    if (!weight) {
        aim_.clear();
        return VMOD_OK;
    }
    const auto view = context(image_);
    const auto local = local_player(image_, view);
    if (!local || view.pending || !is_track_scene(image_, view.scene)) {
        aim_.clear();
        return VMOD_NOT_FOUND;
    }
    return aim_.set(get(local + actor_bindings.model), weight) ? VMOD_OK : VMOD_NOT_SUPPORTED;
}

vmod_status SceneActor::pose(const SceneCapture& capture, const vmod_local_pose& pose) noexcept {
    const auto& frame = capture.frame();
    if (frame.state != VMOD_SCENE_PLAYING || frame.generation != pose.generation || frame.sequence != pose.sequence
        || frame.mesh_revision != pose.mesh_revision || frame.point_count != pose.point_count) return VMOD_NOT_FOUND;
    const auto view = context(image_);
    if (view.pending || !is_track_scene(image_, view.scene) || read_value<uint8_t>(view.scene + 0x108) != 0) return VMOD_NOT_FOUND;
    const auto local = local_player(image_, view);
    if (!local) return VMOD_NOT_FOUND;
    const auto controller = get(local + actor_bindings.controller);
    const auto state = animation_state(local, controller);
    if ((state.predicates & (VMOD_CONTACT_ACTIVE | VMOD_CONTACT_BLOCKED | VMOD_CONTACT_CUTSCENE))
        != VMOD_CONTACT_ACTIVE) return VMOD_NOT_SUPPORTED;
    const auto animation = get(controller + actor_bindings.current_animation);
    const auto model = get(local + actor_bindings.model);
    const auto nodes = capture.pose_nodes(model);
    if (!animation || nodes.size() != pose.point_count || !named(controller + actor_bindings.animation_name, frame.animation)) return VMOD_NOT_FOUND;
    return aim_.pose(model, local, controller, animation, nodes, capture.pose_pivot_index(), pose, frame)
        ? VMOD_OK : VMOD_NOT_SUPPORTED;
}

vmod_status SceneActor::action(uint32_t action) noexcept {
    if (action == VMOD_ACTOR_BOT_ENABLE) {
        restore_bot();
        return VMOD_OK;
    }
    const auto view = context(image_);
    const auto local = local_player(image_, view);
    if (!local || view.pending) return VMOD_NOT_FOUND;
    if (action == VMOD_ACTOR_BOT_DISABLE) return disable_bot(view) ? VMOD_OK : VMOD_NOT_SUPPORTED;
    if (action == VMOD_ACTOR_SPRINT) {
        return animation_state(local, get(local + actor_bindings.controller)).window && animate(local, "RunFastFromRun", 16)
            ? VMOD_OK : VMOD_NOT_SUPPORTED;
    }
    if (action == VMOD_ACTOR_HIT) {
        aim_.clear_pose();
        const auto state = animation_state(local, get(local + actor_bindings.controller));
        if ((state.predicates & (VMOD_CONTACT_ACTIVE | VMOD_CONTACT_BLOCKED | VMOD_CONTACT_CUTSCENE))
            != VMOD_CONTACT_ACTIVE) return VMOD_NOT_SUPPORTED;
        constexpr std::array<uint8_t, 5> prefix{0x55, 0x8B, 0xEC, 0x6A, 0xFF};
        constexpr std::array<uint8_t, 3> suffix{0xC2, 0x14, 0x00};
        if (get<std::array<uint8_t, 5>>(image_ + actor_bindings.collide.rva) != prefix
            || get<std::array<uint8_t, 3>>(image_ + actor_bindings.collide_return) != suffix) return VMOD_NOT_SUPPORTED;
        const std::unique_ptr<ReactionSearch> search(new (std::nothrow) ReactionSearch);
        if (!search) return VMOD_LIMIT;
        const auto reaction = search->find(get(local + config_offset));
        if (!reaction) return VMOD_NOT_SUPPORTED;
        actor_bindings.collide.at(image_)(get(local + actor_bindings.controller), reaction, 0, 0, 0, 0);
        return VMOD_OK;
    }
    if (!bot_.actor || !contains_actor(view.manager, bot_.actor) || get(bot_.attack) != bot_.actor) {
        return VMOD_NOT_SUPPORTED;
    }
    constexpr std::array<uint8_t, 5> attack{0x55, 0x8B, 0xEC, 0x6A, 0xFF};
    constexpr std::array<uint8_t, 6> loss{0x55, 0x8B, 0xEC, 0x56, 0x8B, 0x75};
    if (get<std::array<uint8_t, 5>>(image_ + actor_bindings.shock.rva) != attack
        || get<std::array<uint8_t, 6>>(image_ + actor_bindings.lose.rva) != loss) return VMOD_NOT_SUPPORTED;
    if (!managed_electricity_) actor_bindings.shock.at(image_)(bot_.attack, local);
    actor_bindings.lose.at(image_)(view.main_game, local);
    return VMOD_OK;
}

vmod_status SceneActor::read_state(vmod_scene_actor& output) noexcept {
    const auto view = context(image_);
    const auto local = local_player(image_, view);
    if (!local || view.pending) return VMOD_NOT_FOUND;
    const auto controller = get(local + actor_bindings.controller);
    const auto metadata = animation_state(local, controller);
    output.can_disable_bot = (bot_.actor && bot_.manager == view.manager) || find_bot(view).has_value();
    output.run_window = metadata.window;
    output.flags = metadata.predicates;
    if (get(controller + actor_bindings.controller_owner) == local) capture_motion(controller, output);
    const auto camera = get<std::array<double, 3>>(get(view.scene + actor_bindings.scene_camera) + 0x10);
    std::ranges::copy(camera, output.camera);
    if (last_scene_ == view.scene) {
        output.contact_count = count_;
        for (uint32_t i = 0; i < count_; ++i) output.contacts[i] = contact_[(next_tick_ - count_ + i) % contact_.size()];
    }
    return VMOD_OK;
}

void SceneActor::update(Address scene, double sample_time) noexcept {
    const auto view = context(image_);
    if (view.scene != scene || view.pending) return;
    if (last_scene_ != scene) {
        last_scene_ = scene;
        next_tick_ = count_ = native_tick_ = 0;
    }
    const auto tick = read_value<uint32_t>(scene + 0x10C);
    if (!tick || *tick == native_tick_ || !bot_.actor) return;
    native_tick_ = *tick;
    const auto local = local_player(image_, view);
    if (!local) return;
    const auto object = get(local + actor_bindings.model);
    const auto coords = read_value<std::array<double, 2>>(get(object + 0x204));
    if (!coords || !std::ranges::all_of(*coords, [](double v) { return std::abs(v) <= 1e7; })) return;
    const auto flags = animation_state(local, get(local + actor_bindings.controller)).predicates;
    contact_[next_tick_ % contact_.size()] = {sample_time > 0. ? sample_time : seconds(),
        (*coords)[0], (*coords)[1], next_tick_, flags};
    ++next_tick_;
    count_ = std::min<uint32_t>(count_ + 1, VMOD_CONTACT_CAPACITY);
}

void SceneActor::refresh_camera(const Camera& camera) const noexcept {
    actor_bindings.refresh_camera.at(image_)(camera.native);
    std::array<Address, 128> layers{};
    for (const auto layer : std::span(layers).first(entries(camera.manager + 0x14, layers))) {
        if (layer) actor_bindings.refresh_layer.at(image_)(layer);
    }
}

void SceneActor::restore_camera() noexcept {
    const auto saved = std::exchange(camera_, {});
    if (!saved.scene) return;
    const auto view = context(image_);
    const auto local = local_player(image_, view);
    if (!local || view.scene != saved.scene || view.manager != saved.manager || get(local + actor_bindings.model) != saved.object
        || get(saved.object + actor_bindings.model_layer) != saved.layer || get(saved.scene + actor_bindings.scene_camera) != saved.native) return;
    store(saved.layer + actor_bindings.layer_visible, saved.visible);
    store(saved.native + actor_bindings.camera_position, saved.position);
    refresh_camera(saved);
}

vmod_status SceneActor::camera(const double* position) noexcept {
    if (!position) {
        restore_camera();
        return VMOD_OK;
    }
    const auto view = context(image_);
    const auto local = local_player(image_, view);
    const auto object = get(local + actor_bindings.model);
    const auto layer = get(object + actor_bindings.model_layer);
    const auto native = get(view.scene + actor_bindings.scene_camera);
    if (!local || !layer || !native || get(layer) != image_ + layer_table) return VMOD_NOT_FOUND;
    if (camera_.native != native || camera_.scene != view.scene || camera_.layer != layer) {
        restore_camera();
        const auto original = read_value<std::array<double, 3>>(native + actor_bindings.camera_position);
        const auto visible = read_value<uint8_t>(layer + actor_bindings.layer_visible);
        if (!original || !visible) return VMOD_NOT_FOUND;
        camera_ = {view.scene, view.manager, object, layer, native, *original, *visible};
    }
    store<uint8_t>(layer + actor_bindings.layer_visible, 0);
    store(native + actor_bindings.camera_position, std::array{position[0], position[1], position[2]});
    refresh_camera(camera_);
    return VMOD_OK;
}

void SceneActor::clear() noexcept {
    clear_run_speed();
    managed_electricity_ = false;
    aim_.clear();
    restore_camera();
    restore_bot();
    last_scene_ = 0;
    next_tick_ = native_tick_ = count_ = 0;
}

}