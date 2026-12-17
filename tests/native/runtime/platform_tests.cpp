#include <vector/frame_channel.hpp>
#include <vmod/runtime.hpp>
#include <vmod/sdk.hpp>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <chrono>
#include <fstream>
#include "core/runtime_lifecycle.hpp"

extern "C" int abi_from_c(void);

namespace {

#define CHECK(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #condition); std::abort(); \
} } while (false)

using namespace vector_platform;

class Game final : public GameCommands {
public:
    int calls = 0;
    Result execute(const Command&) noexcept override {
        ++calls;
        return Result::called;
    }
    Result poll(const Command&) noexcept override { return Result::ready; }
};

void command_contracts() {
    static_assert(offsetof(Channel, snapshot) == 80);
    static_assert(offsetof(Channel, commands) == 1848);
    static_assert(offsetof(Channel, receipts) == 3384);
    Channel channel{};
    initialize(channel, 8, 17, 1234, 100, capture | restart);
    CHECK(renew(channel, 8, 123));
    CHECK(!renew(channel, 7, 124));

    Snapshot frame{};
    frame.sequence = 1;
    frame.generation = 2;
    frame.qpc_ticks = 124;
    frame.state = FrameState::playing;
    CHECK(!publish(channel, frame));
    frame.point_count = 1;
    std::strcpy(frame.level.data(), "GAME_LEVEL");
    std::strcpy(frame.animation.data(), "Run");
    CHECK(publish(channel, frame));
    CHECK(!publish(channel, frame));
    ++frame.sequence;
    frame.points[0][2] = std::numeric_limits<float>::quiet_NaN();
    CHECK(!publish(channel, frame));
    CHECK(channel.snapshot.sequence == 1);

    Game game;
    CommandPump pump;
    Command command{1, 8, 1, CommandKind::restart, 0, {}};
    CHECK(enqueue(channel, command));
    pump.frame(channel, game);
    CHECK(game.calls == 0 && channel.receipts[0].result == Result::stale);
    command.generation = 2;
    CHECK(enqueue(channel, command));
    CHECK(enqueue(channel, command));
    pump.frame(channel, game);
    CHECK(game.calls == 1 && channel.receipts[1].result == Result::called);
    pump.frame(channel, game);
    CHECK(channel.receipts[2].result == Result::ready);
    pump.frame(channel, game);
    CHECK(game.calls == 1 && channel.receipts[3].result == Result::ready);
    command.id = 2;
    command.kind = CommandKind::load_level;
    std::strcpy(command.level.data(), "GAME_LEVEL");
    CHECK(enqueue(channel, command));
    pump.frame(channel, game);
    CHECK(channel.receipts[4].result == Result::unsupported);
    for (uint32_t index = 0; index < queue_capacity; ++index) {
        CHECK(enqueue(channel, command));
    }
    CHECK(!enqueue(channel, command));
    CHECK(!expire(channel, 422));
    CHECK(expire(channel, 423));
    pump.frame(channel, game);
    CHECK(channel.receipts[5].result == Result::expired);
    CHECK(!publish(channel, frame));
}

const vmod_api* api;
vmod_token button;
int presses;
int events;
int stops;

void VMOD_CALL click(void*) { ++presses; }

void VMOD_CALL became_ready(void*, const vmod_event*) { ++events; }

vmod_status VMOD_CALL start_mod(const vmod_api* table) {
    api = table;
    auto context = api->context;
    using vmod::view;
    CHECK(vmod::supports(api, VMOD_CAP_LAUNCHER_UI | VMOD_CAP_ACTIONS));
    CHECK(!vmod::supports(api, VMOD_CAP_GAME_UI));
    char value[8]{};
    uint32_t size{};
    CHECK(api->get_setting(context, view("show"), nullptr, 0, &size) == VMOD_BUFFER_TOO_SMALL);
    CHECK(size == 5);
    CHECK(api->get_setting(context, view("show"), value, sizeof value, &size) == VMOD_OK);
    CHECK(std::string_view(value) == "true");
    CHECK(api->resource_path(context, view("../elsewhere"), value, sizeof value, &size) == VMOD_INVALID_ARGUMENT);
    CHECK(api->subscribe(context, VMOD_EVENT_MAIN_MENU_READY, became_ready, nullptr, &button) == VMOD_NOT_SUPPORTED);
    CHECK(api->subscribe(context, VMOD_EVENT_LAUNCHER_READY, became_ready, nullptr, &button) == VMOD_OK);
    CHECK(api->subscribe(context, VMOD_EVENT_LAUNCHER_READY, became_ready, nullptr, &button) == VMOD_OK);
    CHECK(api->register_action(context, view("greet"), 0x71, click, nullptr, &button) == VMOD_OK);
    CHECK(api->add_button(context, view("hello"), view("Hello"), click, nullptr, &button) == VMOD_OK);
    vmod_token duplicate{};
    CHECK(api->add_button(context, view("hello"), view("Another"), click, nullptr, &duplicate) == VMOD_DUPLICATE);
    return VMOD_OK;
}

vmod_status VMOD_CALL fail_start(const vmod_api* table) {
    start_mod(table);
    return VMOD_START_FAILED;
}

void VMOD_CALL stop_mod() { ++stops; }

vmod_status VMOD_CALL start_input(const vmod_api* table) {
    api = table;
    CHECK(vmod::supports(table, VMOD_CAP_INPUT | VMOD_CAP_SAVE_SETTINGS | VMOD_CAP_OPTIONS_UI));
    CHECK(api->subscribe(api->context, VMOD_EVENT_FRAME, became_ready, nullptr, &button) == VMOD_OK);
    CHECK(api->add_options_button(api->context, vmod::view("controls"), vmod::view("Controls"),
                                  click, nullptr, &button) == VMOD_OK);
    return VMOD_OK;
}

const vmod_api* second_api;
vmod_status VMOD_CALL start_consumer(const vmod_api* table) {
    second_api = table;
    return VMOD_OK;
}

void before_draw_subscriptions_follow_host_support_and_owner_lifetime() {
    for (const bool supported : {false, true}) {
        vmod::Runtime runtime({}, VMOD_CAP_SCENE | (supported ? VMOD_CAP_SCENE_BEFORE_DRAW : 0));
        CHECK(runtime.start({"observer", {}, {}}, start_consumer, nullptr) == VMOD_OK);
        vmod_token token{};
        const auto status = second_api->subscribe(second_api->context, VMOD_EVENT_SCENE_BEFORE_DRAW, became_ready, nullptr, &token);
        CHECK(status == (supported ? VMOD_OK : VMOD_NOT_SUPPORTED));
        CHECK(runtime.has_subscribers(VMOD_EVENT_SCENE_BEFORE_DRAW) == supported);
        const auto previous = events;
        runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1});
        runtime.publish({sizeof(vmod_event), VMOD_EVENT_SCENE_BEFORE_DRAW, 1, 2});
        CHECK(events == previous + supported);
        CHECK(runtime.stop("observer") == VMOD_OK);
        CHECK(!runtime.has_subscribers(VMOD_EVENT_SCENE_BEFORE_DRAW));
    }
}

void input_contracts() {
    uint32_t applied_mode = VMOD_INPUT_PASS;
    uint32_t applied_actions = 0;
    vmod::Runtime runtime({
        .sample_input = [](const auto& request, auto& sample) { sample.keyboard[0] = request.keyboard[0]; },
        .route_input = [&](uint32_t mode, uint32_t actions) {
            applied_mode = mode;
            applied_actions = actions;
            return VMOD_OK;
        }
    }, VMOD_CAP_INPUT | VMOD_CAP_SAVE_SETTINGS | VMOD_CAP_OPTIONS_UI);
    CHECK(runtime.start({"input", {}, {}, [](std::string_view json) {
        CHECK(json == "{\"enabled\":true}");
        return vmod::Settings{{"enabled", "true"}};
    }}, start_input, nullptr) == VMOD_OK);
    CHECK(runtime.start({"consumer", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(runtime.buttons().empty() && runtime.buttons(true).size() == 1);
    const auto previous = events;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1});
    CHECK(events == previous + 1);

    vmod_input_request request{};
    request.keyboard[0] = 1u << 13;
    vmod_input_sample sample{};
    CHECK(api->sample_input(api->context, &request, &sample) == VMOD_OK);
    CHECK(sample.keyboard[0] == request.keyboard[0]);
    request.controllers = 16;
    CHECK(api->sample_input(api->context, &request, &sample) == VMOD_INVALID_ARGUMENT);

    const auto active = VMOD_INPUT_LEFT | VMOD_INPUT_SHOOT;
    CHECK(api->route_input(api->context, VMOD_INPUT_ALIASES, active) == VMOD_INVALID_ARGUMENT);
    CHECK(api->route_input(api->context, VMOD_INPUT_CUSTOM, active) == VMOD_OK);
    CHECK(applied_mode == VMOD_INPUT_CUSTOM && applied_actions == active);
    CHECK(second_api->route_input(second_api->context, VMOD_INPUT_ALIASES, 0) == VMOD_DUPLICATE);
    uint32_t mode = 0;
    uint32_t actions = 0;
    CHECK(second_api->routed_input(second_api->context, &mode, &actions) == VMOD_OK);
    CHECK(mode == VMOD_INPUT_CUSTOM && actions == active);
    CHECK(api->save_settings(api->context, vmod::view("{\"enabled\":true}")) == VMOD_OK);
    CHECK(vmod::bool_setting(*api, "enabled") == true);
    CHECK(runtime.stop("input") == VMOD_OK);
    CHECK(applied_mode == VMOD_INPUT_PASS && applied_actions == 0 && runtime.buttons(true).empty());
    CHECK(second_api->route_input(second_api->context, VMOD_INPUT_ALIASES, 0) == VMOD_OK);
}

void player_model_contracts() {
    std::optional<vmod_player_model> active;
    unsigned updates = 0;
    vmod::Runtime runtime({
        .set_player_model = [&](const vmod_player_model* model) {
            ++updates;
            active = model ? std::optional{*model} : std::nullopt;
            return VMOD_OK;
        }
    }, VMOD_CAP_PLAYER_MODEL);
    CHECK(runtime.start({"model.first", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* first = second_api;
    CHECK(runtime.start({"model.second", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(vmod::supports(first, VMOD_CAP_PLAYER_MODEL));
    auto earlier = *first;
    earlier.size = offsetof(vmod_api, set_player_model);
    earlier.capabilities |= VMOD_CAP_OPTIONS_UI;
    CHECK(vmod::supports(&earlier, VMOD_CAP_OPTIONS_UI));
    CHECK(!vmod::supports(&earlier, VMOD_CAP_PLAYER_MODEL));

    const vmod_player_model invalid{VMOD_MODEL_HUNTER, VMOD_MODEL_SCARF};
    CHECK(first->set_player_model(first->context, &invalid) == VMOD_INVALID_ARGUMENT);
    CHECK(updates == 0);
    const vmod_player_model missing_tail{VMOD_MODEL_GIRL, VMOD_MODEL_CAP};
    CHECK(first->set_player_model(first->context, &missing_tail) == VMOD_OK);
    const vmod_player_model runner{VMOD_MODEL_RUNNER, VMOD_MODEL_CAP | VMOD_MODEL_SCARF};
    CHECK(first->set_player_model(first->context, &runner) == VMOD_OK);
    CHECK(active && active->layers == runner.layers);
    CHECK(second_api->set_player_model(second_api->context, &runner) == VMOD_DUPLICATE);
    CHECK(second_api->set_player_model(second_api->context, nullptr) == VMOD_DUPLICATE);
    const auto previous = events;
    CHECK(first->subscribe(first->context, VMOD_EVENT_FRAME, became_ready, nullptr, &button) == VMOD_OK);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1});
    CHECK(events == previous + 1);
    CHECK(runtime.stop("model.first") == VMOD_OK);
    CHECK(!active);
    CHECK(second_api->set_player_model(second_api->context, &runner) == VMOD_OK);
}

void tweaks_contracts() {
    uint32_t flags = 0;
    std::string profile;
    vmod::Runtime runtime({
        .get_game_profile = [](vmod_game_profile& output) {
            output.file_id[0] = '1';
            return VMOD_OK;
        },
        .set_tweaks = [&](uint32_t active, std::string_view identifier) {
            flags = active;
            profile = identifier;
            return VMOD_OK;
        }
    }, VMOD_CAP_TWEAKS);
    CHECK(runtime.start({"tweaks.first", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* first = second_api;
    CHECK(runtime.start({"tweaks.second", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(vmod::supports(first, VMOD_CAP_TWEAKS));
    auto earlier = *first;
    earlier.size = offsetof(vmod_api, set_tweaks);
    CHECK(!vmod::supports(&earlier, VMOD_CAP_TWEAKS));
    vmod_game_profile selected{};
    CHECK(first->get_game_profile(first->context, nullptr) == VMOD_INVALID_ARGUMENT);
    CHECK(first->get_game_profile(first->context, &selected) == VMOD_OK);
    CHECK(std::string_view(selected.file_id) == "1");
    CHECK(first->set_tweaks(first->context, 4, {}) == VMOD_INVALID_ARGUMENT);
    CHECK(first->set_tweaks(first->context, 0, vmod::view("1x")) == VMOD_INVALID_ARGUMENT);
    CHECK(first->set_tweaks(first->context, VMOD_TWEAK_BACKGROUND_PLAY, vmod::view("01")) == VMOD_INVALID_ARGUMENT);
    CHECK(flags == 0 && profile.empty());
    CHECK(first->set_tweaks(first->context, VMOD_TWEAK_BACKGROUND_PLAY, {}) == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_BACKGROUND_PLAY && profile.empty());
    CHECK(first->set_tweaks(first->context, 0, vmod::view("01")) == VMOD_INVALID_ARGUMENT);
    CHECK(flags == VMOD_TWEAK_BACKGROUND_PLAY && profile.empty());
    CHECK(second_api->set_tweaks(second_api->context, 0, {}) == VMOD_DUPLICATE);
    CHECK(runtime.stop("tweaks.first") == VMOD_OK);
    CHECK(!flags && profile.empty());
    CHECK(second_api->set_tweaks(second_api->context, VMOD_TWEAK_HIDE_TUTORIALS, {}) == VMOD_OK);

    vmod::Runtime intro_runtime({.set_tweaks = [&](uint32_t active, std::string_view) {
        flags = active;
        return VMOD_OK;
    }}, VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO);
    CHECK(intro_runtime.start({"tweaks.intro", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(vmod::supports(second_api, VMOD_CAP_SKIP_INTRO));
    auto short_intro_api = *second_api;
    short_intro_api.size = offsetof(vmod_api, set_tweaks);
    CHECK(!vmod::supports(&short_intro_api, VMOD_CAP_SKIP_INTRO));
    CHECK(second_api->set_tweaks(second_api->context, VMOD_TWEAK_SKIP_INTRO, {}) == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_SKIP_INTRO);
    CHECK(second_api->set_tweaks(second_api->context, 8, {}) == VMOD_INVALID_ARGUMENT);
    CHECK(intro_runtime.stop("tweaks.intro") == VMOD_OK && flags == 0);
}

void gameplay_button_preferences_are_capability_gated_and_restored() {
    uint32_t flags{};
    unsigned calls{};
    bool refuse{};
    vmod::Runtime runtime({.set_tweaks = [&](uint32_t active, std::string_view) {
        ++calls;
        if (refuse) return static_cast<vmod_status>(VMOD_DUPLICATE);
        flags = active;
        return static_cast<vmod_status>(VMOD_OK);
    }}, VMOD_CAP_TWEAKS | VMOD_CAP_GAMEPLAY_BUTTONS);
    CHECK(runtime.start({"buttons.first", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* first = second_api;
    CHECK(vmod::supports(first, VMOD_CAP_GAMEPLAY_BUTTONS));
    auto earlier = *first;
    earlier.size = offsetof(vmod_api, set_tweaks);
    CHECK(!vmod::supports(&earlier, VMOD_CAP_GAMEPLAY_BUTTONS));
    CHECK(first->set_tweaks(first->context, VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS, {}) == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS);
    refuse = true;
    CHECK(first->set_tweaks(first->context, 0, {}) == VMOD_DUPLICATE);
    CHECK(flags == VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS);
    refuse = false;
    CHECK(runtime.stop("buttons.first") == VMOD_OK && flags == 0 && calls == 3);
    vmod::Runtime unsupported({.set_tweaks = [&](uint32_t, std::string_view) {
        ++calls;
        return static_cast<vmod_status>(VMOD_OK);
    }}, VMOD_CAP_TWEAKS);
    CHECK(unsupported.start({"buttons.unsupported", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(second_api->set_tweaks(second_api->context, VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS, {}) == VMOD_INVALID_ARGUMENT);
    CHECK(calls == 3);
}

void fast_loading_preferences_are_capability_gated_and_released() {
    uint32_t flags{};
    vmod::Runtime runtime({.set_tweaks = [&](uint32_t value, std::string_view) {
        flags = value;
        return static_cast<vmod_status>(VMOD_OK);
    }}, VMOD_CAP_TWEAKS | VMOD_CAP_FAST_LOADING);
    CHECK(runtime.start({"loading.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_FAST_LOADING));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_tweaks);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_FAST_LOADING));
    CHECK(owner->set_tweaks(owner->context, VMOD_TWEAK_FAST_LOADING, {}) == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_FAST_LOADING);
    CHECK(runtime.stop("loading.owner") == VMOD_OK && flags == 0);
    vmod::Runtime older({.set_tweaks = [](uint32_t, std::string_view) {
        return static_cast<vmod_status>(VMOD_OK);
    }}, VMOD_CAP_TWEAKS);
    CHECK(older.start({"loading.older", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(second_api->set_tweaks(second_api->context, VMOD_TWEAK_FAST_LOADING, {}) == VMOD_INVALID_ARGUMENT);
}

void local_run_speed_validates_requests_and_releases_its_owner() {
    float multiplier = 1.f;
    vmod::Runtime runtime({.set_local_run_speed = [&](uint64_t generation, float requested) -> vmod_status {
        if (requested != 1.f && generation != 10) return VMOD_NOT_FOUND;
        multiplier = requested;
        return VMOD_OK;
    }}, VMOD_CAP_LOCAL_RUN_SPEED);
    CHECK(runtime.start({"speed.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"speed.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_local_run_speed);
    CHECK(vmod::supports(owner, VMOD_CAP_LOCAL_RUN_SPEED));
    CHECK(!vmod::supports(&shorter, VMOD_CAP_LOCAL_RUN_SPEED));
    CHECK(!vmod::supports(owner, (UINT64_C(1) << 32) | (UINT64_C(1) << 33)));
    CHECK(owner->publish_input_bindings && owner->read_input_bindings && owner->set_local_pose);
    CHECK(owner->set_local_run_speed(owner->context, 10, 1.05f) == VMOD_OK);
    CHECK(owner->set_local_run_speed(owner->context, 0, 1.07f) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_local_run_speed(owner->context, 10, 2.01f) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_local_run_speed(owner->context, 10, std::numeric_limits<float>::quiet_NaN()) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_local_run_speed(owner->context, 9, 1.07f) == VMOD_NOT_FOUND);
    CHECK(other->set_local_run_speed(other->context, 0, 1.f) == VMOD_DUPLICATE);
    CHECK(multiplier == 1.05f);
    CHECK(owner->set_local_run_speed(owner->context, 10, 2.f) == VMOD_OK && multiplier == 2.f);
    CHECK(owner->set_local_run_speed(owner->context, 10, 1.5f) == VMOD_OK && multiplier == 1.5f);
    CHECK(owner->set_local_run_speed(owner->context, 10, .5f) == VMOD_OK && multiplier == .5f);
    CHECK(owner->set_local_run_speed(owner->context, 10, .24f) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_local_run_speed(owner->context, 10, 1.09f) == VMOD_OK && multiplier == 1.09f);
    CHECK(owner->set_local_run_speed(owner->context, 0, 1.f) == VMOD_OK && multiplier == 1.f);
    CHECK(other->set_local_run_speed(other->context, 10, 1.07f) == VMOD_OK && multiplier == 1.07f);
    CHECK(runtime.stop("speed.other") == VMOD_OK && multiplier == 1.f);
}

void camera_view_bounds_and_ownership_survive_mod_stop() {
    int applied = 0;
    vmod::Runtime runtime({.set_camera_view_percent = [&](int32_t percent) -> vmod_status {
        applied = percent;
        return VMOD_OK;
    }}, VMOD_CAP_CAMERA_VIEW);
    CHECK(runtime.start({"camera.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"camera.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_camera_view_percent);
    CHECK(vmod::supports(owner, VMOD_CAP_CAMERA_VIEW));
    CHECK(!vmod::supports(&shorter, VMOD_CAP_CAMERA_VIEW));
    CHECK(owner->set_camera_view_percent(owner->context, -1) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_camera_view_percent(owner->context, 31) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_camera_view_percent(owner->context, 30) == VMOD_OK && applied == 30);
    CHECK(other->set_camera_view_percent(other->context, 0) == VMOD_DUPLICATE && applied == 30);
    CHECK(runtime.stop("camera.owner") == VMOD_OK && applied == 0);
    CHECK(other->set_camera_view_percent(other->context, 1) == VMOD_OK && applied == 1);
    CHECK(other->set_camera_view_percent(other->context, 0) == VMOD_OK && applied == 0);
}

void hunter_indicator_visibility_is_released_with_its_owner() {
    bool hidden = false;
    vmod::Runtime runtime({.set_hunter_indicator_hidden = [&](bool value) -> vmod_status {
        hidden = value;
        return VMOD_OK;
    }}, VMOD_CAP_HUNTER_INDICATOR);
    CHECK(runtime.start({"indicator.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"indicator.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_HUNTER_INDICATOR));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_hunter_indicator_hidden);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_HUNTER_INDICATOR));
    CHECK(owner->set_hunter_indicator_hidden(owner->context, 2) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_hunter_indicator_hidden(owner->context, 1) == VMOD_OK && hidden);
    CHECK(other->set_hunter_indicator_hidden(other->context, 0) == VMOD_DUPLICATE && hidden);
    CHECK(runtime.stop("indicator.owner") == VMOD_OK && !hidden);
    CHECK(other->set_hunter_indicator_hidden(other->context, 1) == VMOD_OK && hidden);
    CHECK(other->set_hunter_indicator_hidden(other->context, 0) == VMOD_OK && !hidden);
}

void trick_access_is_released_with_its_owner() {
    bool available = false;
    vmod_status apply_status = VMOD_OK;
    vmod::Runtime runtime({.set_trick_access = [&](bool value) -> vmod_status {
        if (apply_status != VMOD_OK) return apply_status;
        available = value;
        return VMOD_OK;
    }}, VMOD_CAP_TRICK_ACCESS);
    CHECK(runtime.start({"tricks.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"tricks.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_TRICK_ACCESS));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_trick_access);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_TRICK_ACCESS));
    CHECK(owner->set_trick_access(owner->context, 2) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_trick_access(owner->context, 1) == VMOD_OK && available);
    CHECK(other->set_trick_access(other->context, 0) == VMOD_DUPLICATE && available);
    apply_status = VMOD_START_FAILED;
    CHECK(runtime.stop("tricks.owner") == VMOD_START_FAILED && available);
    CHECK(other->set_trick_access(other->context, 1) == VMOD_DUPLICATE);
    apply_status = VMOD_OK;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 1});
    CHECK(runtime.stop("tricks.owner") == VMOD_OK && !available);
    CHECK(other->set_trick_access(other->context, 1) == VMOD_OK && available);
    CHECK(other->set_trick_access(other->context, 0) == VMOD_OK && !available);
}

void simulated_scene_requires_complete_values_and_releases_native_ownership() {
    bool active{};
    unsigned scene_releases{};
    vmod_status release_status = VMOD_OK;
    vmod::Runtime runtime({
        .release_scene = [&]() -> vmod_status { ++scene_releases; return VMOD_OK; },
        .get_simulation_entity = [](uint64_t generation, uint32_t index, vmod_simulation_entity& entity) -> vmod_status {
            if (generation != 5 || index != 0) return VMOD_NOT_FOUND;
            entity.generation = 5; entity.id = 1; return VMOD_OK;
        },
        .set_simulation_scene = [&](const vmod_simulation_scene* frame) -> vmod_status {
            if (!frame && release_status != VMOD_OK) return release_status;
            active = frame != nullptr; return VMOD_OK;
        }
    }, VMOD_CAP_SIMULATED_SCENE);
    CHECK(runtime.start({"simulation.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"simulation.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_SIMULATED_SCENE));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_simulation_scene);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_SIMULATED_SCENE));
    auto entity = std::make_unique<vmod_simulation_entity>();
    CHECK(owner->get_simulation_entity(owner->context, 0, 0, entity.get()) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_entity(owner->context, 5, 0, entity.get()) == VMOD_OK && entity->id == 1);
    char names[1][65]{"NPivot"};
    float points[1][3]{{10, 20, 30}}, previous[1][3]{{9, 19, 29}};
    vmod_simulation_pose pose{1, 1, names, points, previous, 1};
    vmod_simulation_scene frame{};
    frame.size = sizeof(frame); frame.generation = 5; frame.sequence = 10;
    frame.state = VMOD_SCENE_PLAYING; frame.model_count = 1; frame.models = &pose; frame.zoom = .5f;
    frame.camera[0] = std::numeric_limits<double>::quiet_NaN();
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && !active);
    frame.camera[0] = 100;
    points[0][1] = std::numeric_limits<float>::infinity();
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && !active);
    points[0][1] = 20;
    frame.actor_state_present = 1; frame.actor.direction = 1;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_NOT_SUPPORTED && !active);
    frame.actor_state_present = 0;
    pose.point_count = 241;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_NOT_SUPPORTED && !active);
    pose.point_count = 1;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && active);
    CHECK(other->get_simulation_entity(other->context, 5, 0, entity.get()) == VMOD_DUPLICATE);
    CHECK(other->set_simulation_scene(other->context, nullptr) == VMOD_DUPLICATE && active);
    release_status = VMOD_START_FAILED;
    CHECK(runtime.stop("simulation.owner") == VMOD_START_FAILED && active);
    CHECK(scene_releases == 0);
    CHECK(other->set_simulation_scene(other->context, &frame) == VMOD_DUPLICATE);
    release_status = VMOD_OK;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 5, 11});
    CHECK(runtime.stop("simulation.owner") == VMOD_OK && !active);
    CHECK(scene_releases == 1);
    CHECK(other->get_simulation_entity(other->context, 5, 0, entity.get()) == VMOD_OK);
    CHECK(other->set_simulation_scene(other->context, &frame) == VMOD_OK && active);
    CHECK(other->set_simulation_scene(other->context, nullptr) == VMOD_OK && !active);
}

void large_simulated_models_require_a_complete_api_and_validate_before_projection() {
    unsigned queries{}, frames{};
    vmod::Runtime runtime({
        .release_scene = []() -> vmod_status { return VMOD_OK; },
        .set_simulation_scene = [&](const vmod_simulation_scene*) -> vmod_status { ++frames; return VMOD_OK; },
        .get_simulation_model = [&](uint64_t generation, uint32_t index, vmod_simulation_model& model,
                                    std::span<vmod_simulation_point> points) -> vmod_status {
            ++queries;
            if (generation != 5 || index) return VMOD_NOT_FOUND;
            model = {}; model.generation = generation; model.id = 1; model.point_count = 241;
            if (points.empty()) return VMOD_OK;
            if (points.size() < model.point_count) return VMOD_LIMIT;
            for (uint32_t index = 0; index < model.point_count; ++index) points[index].position[0] = static_cast<float>(index);
            return VMOD_OK;
        }
    }, VMOD_CAP_SIMULATED_SCENE | VMOD_CAP_SIMULATED_MODEL_POINTS);
    CHECK(runtime.start({"models.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"models.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_SIMULATED_MODEL_POINTS));
    auto shorter = *owner; shorter.size = offsetof(vmod_api, get_simulation_model);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_SIMULATED_MODEL_POINTS));
    vmod_simulation_model metadata{};
    std::vector<vmod_simulation_point> points(VMOD_SIMULATION_POINTS);
    CHECK(owner->get_simulation_model(owner->context, 0, 0, &metadata, nullptr, 0) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model(owner->context, 5, VMOD_SIMULATION_MODEL_LIMIT, &metadata, nullptr, 0) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model(owner->context, 5, 0, nullptr, nullptr, 0) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model(owner->context, 5, 0, &metadata, nullptr, 1) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model(owner->context, 5, 0, &metadata, points.data(), VMOD_SIMULATION_POINTS + 1) == VMOD_INVALID_ARGUMENT);
    CHECK(queries == 0);
    CHECK(owner->get_simulation_model(owner->context, 5, 0, &metadata, nullptr, 0) == VMOD_OK && metadata.point_count == 241);
    CHECK(owner->get_simulation_model(owner->context, 6, 0, &metadata, nullptr, 0) == VMOD_NOT_FOUND);
    CHECK(owner->get_simulation_model(owner->context, 5, 0, &metadata, points.data(), 241) == VMOD_OK && points[240].position[0] == 240);
    auto names = std::make_unique<char[][65]>(VMOD_SIMULATION_POINTS);
    auto positions = std::make_unique<float[][3]>(VMOD_SIMULATION_POINTS);
    for (unsigned index = 0; index < VMOD_SIMULATION_POINTS; ++index) std::snprintf(names[index], 65, "Bone%u", index);
    vmod_simulation_pose pose{1, VMOD_SIMULATION_POINTS, names.get(), positions.get(), positions.get(), 1};
    vmod_simulation_scene frame{}; frame.size = VMOD_SIMULATION_SCENE_V1_SIZE;
    frame.generation = 5; frame.sequence = 1; frame.state = VMOD_SCENE_PLAYING; frame.zoom = .5f;
    frame.model_count = 1; frame.models = &pose;
    positions[VMOD_SIMULATION_POINTS - 1][2] = std::numeric_limits<float>::quiet_NaN();
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && frames == 0);
    positions[VMOD_SIMULATION_POINTS - 1][2] = 30;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && frames == 1);
    const auto prior_queries = queries;
    CHECK(other->get_simulation_model(other->context, 5, 0, &metadata, nullptr, 0) == VMOD_DUPLICATE && queries == prior_queries);
    pose.point_count = VMOD_SIMULATION_POINTS + 1;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && frames == 1);
    CHECK(owner->set_simulation_scene(owner->context, nullptr) == VMOD_OK);
    CHECK(other->get_simulation_model(other->context, 5, 0, &metadata, nullptr, 0) == VMOD_DUPLICATE);
    CHECK(runtime.stop("models.owner") == VMOD_OK);
    CHECK(other->get_simulation_model(other->context, 5, 0, &metadata, nullptr, 0) == VMOD_OK);
}

void simulated_runners_preserve_v1_frames_and_validate_the_entire_projection() {
    unsigned calls{};
    vmod::Runtime runtime({
        .set_simulation_scene = [&](const vmod_simulation_scene*) -> vmod_status { ++calls; return VMOD_OK; },
        .get_simulation_runner = [](uint64_t generation, uint32_t index, vmod_simulation_runner& runner) -> vmod_status {
            if (generation != 5 || index) return VMOD_NOT_FOUND;
            runner.generation = generation; runner.id = 1; runner.kind = VMOD_SIMULATION_IMAGE; return VMOD_OK;
        },
        .get_simulation_model_runner = [](uint64_t generation, uint32_t entity, uint32_t& runner) -> vmod_status {
            if (generation != 5 || entity != 2) return VMOD_NOT_FOUND;
            runner = 7; return VMOD_OK;
        }
    }, VMOD_CAP_SIMULATED_SCENE | VMOD_CAP_SIMULATED_RUNNERS | VMOD_CAP_SIMULATED_EFFECTS | VMOD_CAP_SIMULATED_MODEL_RUNNERS | VMOD_CAP_SIMULATED_ACTOR_STATE);
    CHECK(runtime.start({"runners.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"runners.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    auto shorter = *owner; shorter.size = offsetof(vmod_api, get_simulation_runner);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_SIMULATED_RUNNERS));
    shorter = *owner; shorter.size = offsetof(vmod_api, get_simulation_model_runner);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_SIMULATED_MODEL_RUNNERS));
    shorter = *owner; shorter.size = offsetof(vmod_api, set_simulation_scene);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_SIMULATED_ACTOR_STATE));
    uint32_t model_runner{};
    CHECK(owner->get_simulation_model_runner(owner->context, 0, 2, &model_runner) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model_runner(owner->context, 5, 0, &model_runner) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model_runner(owner->context, 5, 2, nullptr) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_model_runner(owner->context, 5, 1, &model_runner) == VMOD_NOT_FOUND);
    CHECK(owner->get_simulation_model_runner(owner->context, 5, 2, &model_runner) == VMOD_OK && model_runner == 7);
    vmod_simulation_runner identity{};
    CHECK(owner->get_simulation_runner(owner->context, 0, 0, &identity) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->get_simulation_runner(owner->context, 5, 0, &identity) == VMOD_OK && identity.id == 1);
    char names[1][65]{"NPivot"}; float points[1][3]{{10, 20, 30}};
    vmod_simulation_pose model{1, 1, names, points, points, 1};
    vmod_simulation_scene frame{};
    frame.size = VMOD_SIMULATION_SCENE_V1_SIZE; frame.generation = 5; frame.sequence = 1;
    frame.state = VMOD_SCENE_PLAYING; frame.model_count = 1; frame.models = &model; frame.zoom = .5f;
    frame.runner_count = VMOD_SIMULATION_RUNNER_LIMIT + 1;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && calls == 1);
    CHECK(other->get_simulation_runner(other->context, 5, 0, &identity) == VMOD_DUPLICATE);
    CHECK(other->get_simulation_model_runner(other->context, 5, 2, &model_runner) == VMOD_DUPLICATE);
    frame.size = sizeof(frame);
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 1);
    vmod_simulation_runner_pose runner{1, VMOD_SIMULATION_RUNNER_VISIBLE, {10, 20}, {1, 1, 1, 1}};
    frame.runner_count = 1; frame.runners = &runner;
    runner.color[1] = std::numeric_limits<float>::quiet_NaN();
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 1);
    runner.color[1] = 1;
    const vmod_simulation_runner_pose duplicate[]{runner, runner}; frame.runners = duplicate; frame.runner_count = 2;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 1);
    frame.runners = &runner; frame.runner_count = 1;
    frame.confirmed_state = VMOD_SCENE_LOADING;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 1);
    frame.confirmed_state = VMOD_SCENE_PLAYING; frame.confirmed_ticks = 1;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 1);
    frame.elapsed_ticks = 3; frame.confirmed_outcome_delay = 360001;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 1);
    frame.confirmed_outcome_delay = 0;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && calls == 2);
    frame.size = VMOD_SIMULATION_SCENE_RUNNERS_SIZE; frame.effect_count = VMOD_SIMULATION_EFFECT_LIMIT + 1;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && calls == 3);
    frame.size = sizeof(frame);
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 3);
    vmod_simulation_effect effect{1, 0, 0, "step1.wav"}; frame.effect_count = 1; frame.effects = &effect;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && calls == 4);
    std::memcpy(effect.sound, "../bad.wav", 11);
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    std::memcpy(effect.sound, "step1.wav", 10);
    const vmod_simulation_effect repeated[]{effect, effect}; frame.effects = repeated; frame.effect_count = 2;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    frame.effects = &effect; frame.effect_count = 1;
    frame.actor_state_present = 2;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    frame.actor_state_present = 1; frame.actor = {VMOD_CONTACT_ACTIVE, 1, -1, 12, 2, 3};
    frame.actor.direction = 0;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    frame.actor.direction = -1; frame.actor.run_window = 2;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    frame.actor.run_window = 1; frame.actor.motion_step = 4;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    frame.actor.motion_step = 2; frame.actor.flags |= 0x80000000u;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_INVALID_ARGUMENT && calls == 4);
    frame.actor.flags = VMOD_CONTACT_ACTIVE;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && calls == 5);
    frame.size = VMOD_SIMULATION_SCENE_EFFECTS_SIZE; frame.actor_state_present = 2;
    CHECK(owner->set_simulation_scene(owner->context, &frame) == VMOD_OK && calls == 6);
    CHECK(owner->set_simulation_scene(owner->context, nullptr) == VMOD_OK);
}

void tutorial_suppression_contracts() {
    uint32_t flags{};
    std::string profile;
    vmod_status apply_status = VMOD_OK;
    vmod::Runtime runtime({.set_tweaks = [&](uint32_t active, std::string_view identifier) -> vmod_status {
        if (apply_status != VMOD_OK) return apply_status;
        flags = active;
        profile = identifier;
        return VMOD_OK;
    }}, VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO | VMOD_CAP_TUTORIAL_SUPPRESSION);
    CHECK(runtime.start({"tutorial.multiplayer", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* multiplayer = second_api;
    CHECK(vmod::supports(multiplayer, VMOD_CAP_TUTORIAL_SUPPRESSION));
    auto old = *multiplayer;
    old.size = offsetof(vmod_api, set_tutorial_suppression);
    CHECK(!vmod::supports(&old, VMOD_CAP_TUTORIAL_SUPPRESSION));
    old = *multiplayer;
    old.capabilities &= ~VMOD_CAP_TUTORIAL_SUPPRESSION;
    CHECK(!vmod::supports(&old, VMOD_CAP_TUTORIAL_SUPPRESSION));
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 2) == VMOD_INVALID_ARGUMENT);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS && profile.empty());
    CHECK(runtime.start({"tutorial.tweaks", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* tweaks = second_api;
    constexpr auto preferences = VMOD_TWEAK_BACKGROUND_PLAY | VMOD_TWEAK_SKIP_INTRO;
    CHECK(tweaks->set_tweaks(tweaks->context, preferences, {}) == VMOD_OK);
    CHECK(flags == (preferences | VMOD_TWEAK_HIDE_TUTORIALS) && profile.empty());
    CHECK(tweaks->set_tweaks(tweaks->context, preferences | VMOD_TWEAK_HIDE_TUTORIALS, {}) == VMOD_OK);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 0) == VMOD_OK);
    CHECK(flags == (preferences | VMOD_TWEAK_HIDE_TUTORIALS) && profile.empty());
    CHECK(tweaks->set_tweaks(tweaks->context, preferences, {}) == VMOD_OK);
    CHECK(flags == preferences);
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_OK);
    CHECK(tweaks->set_tweaks(tweaks->context, 0, {}) == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS && profile.empty());
    CHECK(tweaks->set_tweaks(tweaks->context, preferences, {}) == VMOD_OK);
    apply_status = VMOD_DUPLICATE;
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 0) == VMOD_DUPLICATE);
    CHECK(tweaks->set_tweaks(tweaks->context, 0, {}) == VMOD_DUPLICATE);
    apply_status = VMOD_OK;
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 0) == VMOD_OK);
    CHECK(flags == preferences && profile.empty());
    CHECK(multiplayer->set_tutorial_suppression(multiplayer->context, 1) == VMOD_OK);
    CHECK(runtime.stop("tutorial.tweaks") == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS && profile.empty());
    CHECK(runtime.start({"tutorial.second", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(other->set_tutorial_suppression(other->context, 1) == VMOD_OK);
    CHECK(runtime.stop("tutorial.multiplayer") == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS);
    apply_status = VMOD_START_FAILED;
    CHECK(runtime.stop("tutorial.second") == VMOD_OK);
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS);
    apply_status = VMOD_OK;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_MAIN_MENU_READY, 1, 1});
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 1, 2});
    CHECK(flags == 0 && profile.empty());
    CHECK(other->set_tutorial_suppression(other->context, 1) == VMOD_STOPPED);

    vmod::Runtime unsupported({.set_tweaks = [](uint32_t, std::string_view) { return VMOD_OK; }}, VMOD_CAP_TWEAKS);
    CHECK(unsupported.start({"tutorial.unsupported", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(second_api->set_tutorial_suppression(second_api->context, 1) == VMOD_NOT_SUPPORTED);
}

void tutorial_suppression_requests_are_idempotent_and_transactional() {
    unsigned calls{};
    uint32_t flags{};
    bool throwing{};
    vmod::Runtime runtime({.set_tweaks = [&](uint32_t active, std::string_view) -> vmod_status {
        ++calls;
        if (throwing) throw std::runtime_error("Backend failure");
        flags = active;
        return VMOD_OK;
    }}, VMOD_CAP_TWEAKS | VMOD_CAP_TUTORIAL_SUPPRESSION);
    CHECK(runtime.start({"tutorial.first", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* first = second_api;
    CHECK(first->set_tutorial_suppression(first->context, 0) == VMOD_OK && calls == 0);
    CHECK(first->set_tutorial_suppression(first->context, 1) == VMOD_OK && calls == 1);
    throwing = true;
    CHECK(first->set_tutorial_suppression(first->context, 1) == VMOD_OK && calls == 1);
    CHECK(runtime.start({"tutorial.second", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(other->set_tutorial_suppression(other->context, 1) == VMOD_OK && calls == 1);
    CHECK(first->set_tutorial_suppression(first->context, 0) == VMOD_OK && calls == 1);
    CHECK(other->set_tutorial_suppression(other->context, 0) == VMOD_START_FAILED && calls == 2);
    CHECK(flags == VMOD_TWEAK_HIDE_TUTORIALS);
    throwing = false;
    CHECK(runtime.stop("tutorial.second") == VMOD_OK && flags == 0 && calls == 3);
    CHECK(runtime.stop("tutorial.first") == VMOD_OK && calls == 3);
}

void scene_contracts() {
    vmod::Runtime runtime({}, VMOD_CAP_SCENE);
    CHECK(runtime.start({"scene.first", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(vmod::supports(second_api, VMOD_CAP_SCENE));
    auto earlier = *second_api;
    earlier.size = offsetof(vmod_api, get_scene_frame);
    CHECK(!vmod::supports(&earlier, VMOD_CAP_SCENE));
    CHECK(second_api->get_scene_frame);
    CHECK(second_api->request_scene);
    CHECK(second_api->get_scene_frame(second_api->context, nullptr) == VMOD_NOT_SUPPORTED);
    CHECK(runtime.stop("scene.first") == VMOD_OK);
    vmod_scene_frame frame{};
    CHECK(second_api->get_scene_frame(second_api->context, &frame) == VMOD_STOPPED);
}

void scene_ownership() {
    bool controlled = false;
    bool drawing = false;
    vmod::Runtime runtime({
        .request_scene = [](uint64_t, uint32_t, std::string_view, vmod_token& token) {
            token = 42;
            return VMOD_OK;
        },
        .poll_scene = [](vmod_token, uint32_t& result) {
            result = VMOD_SCENE_READY;
            return VMOD_OK;
        },
        .set_scene_control = [&](uint64_t, uint32_t flags) {
            controlled = flags != 0;
            return VMOD_OK;
        },
        .release_scene = [&] { controlled = false; return VMOD_OK; },
        .draw_scene = [&](const vmod_scene_draw* scene) {
            drawing = scene != nullptr;
            return VMOD_OK;
        },
        .draw_styled_scene = [&](const vmod_scene_draw* scene, const vmod_draw_label_style* styles) {
            if (!scene) {
                CHECK(!styles);
                drawing = false;
                return VMOD_OK;
            }
            CHECK(scene->label_count == 1 && styles);
            CHECK(styles[0].rgba[3] == .5f && styles[0].raster_size == 64);
            CHECK(std::string_view(styles[0].extended_text) == "Full-length label");
            drawing = true;
            return VMOD_OK;
        }
    }, VMOD_CAP_SCENE | VMOD_CAP_STYLED_HUD);
    CHECK(runtime.start({"scene.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"scene.reader", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    std::uint64_t ticket = 0;
    std::uint32_t result = 0;
    CHECK(owner->request_scene(owner->context, 1, VMOD_SCENE_LOAD, {}, &ticket) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->request_scene(owner->context, 1, VMOD_SCENE_SELECT_LOCATION, {}, &ticket) == VMOD_OK);
    CHECK(owner->request_scene(owner->context, 1, VMOD_SCENE_SELECT_LOCATION, vmod::view("unexpected"), &ticket) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->request_scene(owner->context, 1, VMOD_SCENE_RESTART, {}, &ticket) == VMOD_OK);
    CHECK(ticket == 42 && other->poll_scene(other->context, ticket, &result) == VMOD_NOT_FOUND);
    CHECK(owner->poll_scene(owner->context, ticket, &result) == VMOD_OK && result == VMOD_SCENE_READY);
    CHECK(owner->set_scene_control(owner->context, 1, VMOD_SCENE_HOLD) == VMOD_OK);
    CHECK(other->set_scene_control(other->context, 1, VMOD_SCENE_HOLD) == VMOD_DUPLICATE);
    CHECK(controlled);
    const vmod_draw_point points[]{{0,0},{1,0},{0,1}};
    vmod_draw_polygon polygon{0, 3, {0,0,0,1}};
    const vmod_scene_draw scene{1, 3, 1, 0, points, &polygon, nullptr};
    CHECK(owner->draw_scene(owner->context, &scene) == VMOD_OK && drawing);
    CHECK(other->draw_scene(other->context, &scene) == VMOD_DUPLICATE);
    const vmod_draw_label label{{22, 41}, 36, "Chaser"};
    const vmod_scene_draw styled{1, 0, 0, 1, nullptr, nullptr, &label};
    vmod_draw_label_style style{{1, .2f, .2f, .5f}, {.5f, .5f}, 240, 1, 64, "Full-length label"};
    CHECK(other->draw_styled_scene(other->context, &styled, &style) == VMOD_DUPLICATE);
    CHECK(owner->draw_styled_scene(owner->context, &styled, &style) == VMOD_OK && drawing);
    style.raster_size = 16;
    CHECK(owner->draw_styled_scene(owner->context, &styled, &style) == VMOD_INVALID_ARGUMENT);
    style.raster_size = 64;
    std::ranges::fill(style.extended_text, 'x');
    CHECK(owner->draw_styled_scene(owner->context, &styled, &style) == VMOD_INVALID_ARGUMENT);
    polygon.first = 1;
    CHECK(owner->draw_scene(owner->context, &scene) == VMOD_INVALID_ARGUMENT);
    CHECK(runtime.stop("scene.owner") == VMOD_OK);
    CHECK(!controlled && !drawing);
    CHECK(other->set_scene_control(other->context, 1, VMOD_SCENE_HOLD) == VMOD_OK);
}

void local_pose_requires_the_scene_owner_and_the_complete_api() {
    bool posing = false;
    unsigned calls = 0;
    vmod::Runtime runtime({
        .set_scene_control = [](uint64_t, uint32_t) { return VMOD_OK; },
        .release_scene = [&] { posing = false; return VMOD_OK; },
        .set_local_pose = [&](const vmod_local_pose* pose) {
            ++calls;
            posing = pose != nullptr;
            return VMOD_OK;
        }
    }, VMOD_CAP_SCENE | VMOD_CAP_LOCAL_POSE);
    CHECK(runtime.start({"pose.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"pose.reader", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_LOCAL_POSE | VMOD_CAP_SCENE));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_local_pose);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_LOCAL_POSE | VMOD_CAP_SCENE));
    CHECK(owner->set_scene_control(owner->context, 1, VMOD_SCENE_HOLD) == VMOD_OK);
    const float points[][3]{{1, 2, 3}};
    vmod_local_pose pose{1, 1, 1, 1, points};
    CHECK(other->set_local_pose(other->context, &pose) == VMOD_DUPLICATE);
    CHECK(owner->set_local_pose(owner->context, &pose) == VMOD_OK && posing);
    const auto accepted = calls;
    pose.point_count = VMOD_SCENE_POINTS + 1;
    CHECK(owner->set_local_pose(owner->context, &pose) == VMOD_INVALID_ARGUMENT);
    pose.point_count = 1;
    pose.sequence = 0;
    CHECK(owner->set_local_pose(owner->context, &pose) == VMOD_INVALID_ARGUMENT);
    CHECK(calls == accepted);
    CHECK(owner->set_local_pose(owner->context, nullptr) == VMOD_OK && !posing);
    pose.sequence = 1;
    CHECK(owner->set_local_pose(owner->context, &pose) == VMOD_OK && posing);
    CHECK(runtime.stop("pose.owner") == VMOD_OK && !posing);
    CHECK(owner->set_local_pose(owner->context, &pose) == VMOD_STOPPED);
}

void scene_label_capacity_accepts_full_frames_and_rejects_overflow() {
    std::vector<vmod_draw_label> labels(65);
    std::vector<vmod_draw_label_style> styles(65, {{1, 1, 1, 1}, {.5f, .5f}, 0, 1, 32, {}});
    for (std::size_t index = 0; index < labels.size(); ++index) {
        labels[index].font_size = 18;
        const auto text = "Label " + std::to_string(index + 1);
        std::ranges::copy(text, labels[index].text);
    }
    std::uint32_t received = 0;
    unsigned calls = 0;
    const auto receive = [&](const vmod_scene_draw* scene) {
        received = scene ? scene->label_count : 0;
        if (scene) {
            CHECK(std::string_view(scene->labels[scene->label_count - 1].text)
                  == "Label " + std::to_string(scene->label_count));
            ++calls;
        }
        return VMOD_OK;
    };
    vmod::Runtime runtime({
        .draw_scene = receive,
        .draw_styled_scene = [&](const vmod_scene_draw* scene, const vmod_draw_label_style*) { return receive(scene); }
    }, VMOD_CAP_SCENE | VMOD_CAP_STYLED_HUD);
    CHECK(runtime.start({"hud.capacity", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* api = second_api;
    vmod_scene_draw scene{1, 0, 0, 0, nullptr, nullptr, labels.data()};
    for (const auto count : {17u, 64u, 1u, 64u}) {
        scene.label_count = count;
        CHECK(api->draw_scene(api->context, &scene) == VMOD_OK && received == count);
        CHECK(api->draw_styled_scene(api->context, &scene, styles.data()) == VMOD_OK && received == count);
    }
    const auto accepted = calls;
    scene.label_count = 65;
    CHECK(api->draw_scene(api->context, &scene) == VMOD_INVALID_ARGUMENT);
    CHECK(api->draw_styled_scene(api->context, &scene, styles.data()) == VMOD_INVALID_ARGUMENT);
    CHECK(calls == accepted);
    CHECK(runtime.stop("hud.capacity") == VMOD_OK && received == 0);
}

struct MenuReceipt {
    uint32_t action = 0;
    std::string text;
    unsigned calls = 0;
};

void VMOD_CALL receive_menu(void* data, uint32_t action_id, vmod_string text) {
    auto& receipt = *static_cast<MenuReceipt*>(data);
    receipt = {action_id, std::string(text.data, text.size), receipt.calls + 1};
}

void menu_contracts() {
    constexpr auto capabilities = VMOD_CAP_MENU_PAGE | VMOD_CAP_GAME_WINDOW | VMOD_CAP_STORE_UI;
    vmod::Runtime runtime({.menu_language = [] { return std::array<char, 5>{'r','u','s',0,0}; },
                           .game_window = 123}, capabilities);
    CHECK(runtime.start({"menu.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"menu.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, capabilities));
    auto earlier = *owner;
    earlier.size = offsetof(vmod_api, add_store_button);
    CHECK(!vmod::supports(&earlier, capabilities));
    CHECK(vmod::supports(&earlier, VMOD_CAP_MENU_PAGE));
    uintptr_t window{};
    char language[5]{};
    CHECK(owner->get_game_window(owner->context, &window) == VMOD_OK && window == 123);
    CHECK(owner->get_menu_language(owner->context, language) == VMOD_OK && std::string_view(language) == "rus");
    vmod_token token{};
    CHECK(owner->add_store_button(owner->context, vmod::view("wardrobe"), vmod::view("Wardrobe"),
                                  click, nullptr, &token) == VMOD_OK);
    CHECK(runtime.buttons().empty() && runtime.buttons(vmod::MenuScreen::store).size() == 1);

    MenuReceipt receipt;
    std::string nickname = "Player";
    vmod_menu_control controls[]{{VMOD_MENU_EDIT, 1, vmod::view(nickname), .5f, .4f, .6f},
                                 {VMOD_MENU_BUTTON, 2, vmod::view("Host"), .5f, .6f, .6f}};
    const vmod_menu_page page{vmod::view("Multiplayer"), controls, 2, receive_menu, &receipt};
    CHECK(owner->show_menu_page(owner->context, &page) == VMOD_NOT_FOUND);
    runtime.set_menu_available(true);
    CHECK(owner->show_menu_page(owner->context, &page) == VMOD_OK);
    const auto revision = runtime.menu_revision();
    CHECK(owner->show_menu_page(owner->context, &page) == VMOD_OK && runtime.menu_revision() == revision);
    CHECK(other->show_menu_page(other->context, nullptr) == VMOD_DUPLICATE);
    nickname[0] = 'X';
    CHECK(runtime.menu_page()->controls[0].text == "Player");
    controls[1].action = 1;
    CHECK(owner->show_menu_page(owner->context, &page) == VMOD_INVALID_ARGUMENT);
    CHECK(runtime.menu_revision() == revision);
    runtime.menu_action(99);
    CHECK(receipt.calls == 0);
    runtime.menu_action(1, "Игрок");
    CHECK(receipt.calls == 1 && receipt.action == 1 && receipt.text == "Игрок");
    runtime.set_menu_available(false);
    CHECK(!runtime.menu_page() && receipt.calls == 2 && receipt.action == 0 && receipt.text.empty());

    runtime.set_menu_available(true);
    const vmod_menu_page embedded{vmod::view("Appearance"), nullptr, 0, receive_menu, &receipt};
    CHECK(other->show_menu_page(other->context, &embedded) == VMOD_OK);
    CHECK(runtime.stop("menu.other") == VMOD_OK && !runtime.menu_page());
    CHECK(receipt.calls == 2);
}

void presentation_ownership() {
    bool badges = false;
    bool free_store = false;
    bool drawing = false;
    constexpr auto capabilities = VMOD_CAP_POPULATION | VMOD_CAP_STORE_PRICES | VMOD_CAP_NATIVE_ACTORS
        | VMOD_CAP_INFECTED_OUTFIT | VMOD_CAP_NATIVE_PLANAR_ACTORS;
    vmod::Runtime runtime({
        .set_population = [&](const vmod_population* data) {
            badges = data != nullptr;
            return VMOD_OK;
        },
        .set_store_prices = [&](bool enabled) {
            free_store = enabled;
            return VMOD_OK;
        },
        .draw_remote_actors = [&](uint64_t generation, std::span<const vmod_remote_actor> actors) {
            CHECK(actors.empty() || generation == 1);
            drawing = !actors.empty();
            return VMOD_OK;
        }
    }, capabilities);
    CHECK(runtime.start({"presentation.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"presentation.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, capabilities));
    vmod_population population{};
    CHECK(owner->set_population(owner->context, &population) == VMOD_OK && badges);
    CHECK(other->set_population(other->context, nullptr) == VMOD_DUPLICATE);
    CHECK(owner->set_store_prices(owner->context, 3) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_store_prices(owner->context, 1) == VMOD_OK && free_store);
    CHECK(other->set_store_prices(other->context, 0) == VMOD_DUPLICATE);
    const char names[][65]{"NPivot"};
    const float points[][3]{{2, 4, 0}};
    const vmod_remote_actor model{7, 0xDEAD, VMOD_MODEL_RUNNER, 0, 0, 1, names, points};
    CHECK(owner->draw_remote_actors(owner->context, 1, &model, 1) == VMOD_OK && drawing);
    auto planar = model;
    planar.body = VMOD_MODEL_INFECTED;
    planar.flags = VMOD_REMOTE_PLANAR_POSE;
    CHECK(owner->draw_remote_actors(owner->context, 1, &planar, 1) == VMOD_OK && drawing);
    planar.flags |= 4;
    CHECK(owner->draw_remote_actors(owner->context, 1, &planar, 1) == VMOD_INVALID_ARGUMENT);
    CHECK(other->draw_remote_actors(other->context, 0, nullptr, 0) == VMOD_DUPLICATE);
    const vmod_remote_actor duplicates[]{model, model};
    CHECK(owner->draw_remote_actors(owner->context, 1, duplicates, 2) == VMOD_INVALID_ARGUMENT);
    CHECK(runtime.stop("presentation.owner") == VMOD_OK);
    CHECK(!badges && !free_store && !drawing);
}

void binding_publications_are_copied_and_disappear_on_stop() {
    vmod::Runtime runtime({});
    CHECK(runtime.start({"bindings.editor", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* editor = second_api;
    CHECK(runtime.start({"bindings.client", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* client = second_api;
    const auto publisher = vmod::view("bindings.editor");
    vmod_action_binding pair{{0, 9}, {1, 0x1000}};
    vmod_action_binding received{};
    CHECK(vmod::supports(editor, VMOD_CAP_INPUT_BINDINGS));
    CHECK(client->read_input_bindings(client->context, publisher, &received, 1) == VMOD_NOT_FOUND);
    CHECK(editor->publish_input_bindings(editor->context, &pair, 1) == VMOD_OK);
    pair.primary.code = 256;
    CHECK(editor->publish_input_bindings(editor->context, &pair, 1) == VMOD_INVALID_ARGUMENT);
    CHECK(client->read_input_bindings(client->context, publisher, &received, 1) == VMOD_OK);
    CHECK(received.primary.code == 9 && received.alternate.device == 1 && received.alternate.code == 0x1000);
    CHECK(runtime.stop("bindings.editor") == VMOD_OK);
    CHECK(client->read_input_bindings(client->context, publisher, &received, 1) == VMOD_NOT_FOUND);
}

void phantom_opacity_validates_scene_groups_and_keeps_draw_ownership() {
    float actor_opacity = 1.f;
    float group_opacity = 1.f;
    std::array<float, 2> separate_opacities{};
    bool cleared_individual_actors = false;
    bool cleared_polygon_groups = false;
    vmod::Runtime runtime({
        .draw_remote_actors = [](uint64_t, std::span<const vmod_remote_actor>) { return VMOD_OK; },
        .draw_styled_scene = [](const vmod_scene_draw*, const vmod_draw_label_style*) { return VMOD_OK; },
        .draw_remote_actors_with_opacity = [&](uint64_t, std::span<const vmod_remote_actor> actors, float opacity) {
            if (actors.empty()) {
                CHECK(opacity == 1.f);
                actor_opacity = 0.f;
                return VMOD_OK;
            }
            CHECK(actors.size() == 1);
            actor_opacity = opacity;
            return VMOD_OK;
        },
        .draw_styled_scene_with_opacity = [&](const vmod_scene_draw*, const vmod_draw_label_style*,
                                             uint32_t count, float opacity) {
            if (!count) {
                CHECK(opacity == 1.f);
                group_opacity = 0.f;
                return VMOD_OK;
            }
            CHECK(count == 1);
            group_opacity = opacity;
            return VMOD_OK;
        },
        .draw_remote_actors_with_opacities = [&](uint64_t, std::span<const vmod_remote_actor> actors,
                                                std::span<const float> opacities) {
            if (actors.empty()) {
                CHECK(opacities.empty());
                cleared_individual_actors = true;
                return VMOD_OK;
            }
            CHECK(actors.size() == 2 && actors[0].player == 7 && actors[1].player == 8);
            std::ranges::copy(opacities, separate_opacities.begin());
            return VMOD_OK;
        },
        .draw_styled_scene_with_polygon_opacities = [&](const vmod_scene_draw* scene, const vmod_draw_label_style*,
                                                       std::span<const vmod_polygon_opacity> groups) {
            if (!scene) {
                CHECK(groups.empty());
                cleared_polygon_groups = true;
                return VMOD_OK;
            }
            CHECK(groups.size() == 2 && groups[0].first == 0 && groups[1].first == 2);
            separate_opacities = {groups[0].opacity, groups[1].opacity};
            return VMOD_OK;
        }
    }, VMOD_CAP_NATIVE_ACTORS | VMOD_CAP_STYLED_HUD | VMOD_CAP_SCENE_OPACITY | VMOD_CAP_PLAYER_OPACITY);
    CHECK(runtime.start({"phantoms.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"phantoms.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    const char names[][65]{"NPivot"};
    const float points[][3]{{2, 4, 0}};
    const vmod_remote_actor actor{7, 0, VMOD_MODEL_RUNNER, 0, 0, 1, names, points};
    CHECK(owner->draw_remote_actors_with_opacity(owner->context, 1, &actor, 1, .5f) == VMOD_OK && actor_opacity == .5f);
    CHECK(other->draw_remote_actors_with_opacity(other->context, 1, &actor, 1, .2f) == VMOD_DUPLICATE);
    const vmod_draw_point triangle[]{{1, 2}, {3, 4}, {5, 7}};
    const vmod_draw_polygon polygon{0, 3, {0, 0, 0, 1}};
    const vmod_scene_draw draw{1, 3, 1, 0, triangle, &polygon, nullptr};
    CHECK(owner->draw_styled_scene_with_opacity(owner->context, &draw, nullptr, 2, .5f) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->draw_styled_scene_with_opacity(owner->context, &draw, nullptr, 1, .5f) == VMOD_OK && group_opacity == .5f);
    CHECK(other->draw_styled_scene(other->context, &draw, nullptr) == VMOD_DUPLICATE);
    CHECK(owner->draw_remote_actors(owner->context, 0, nullptr, 0) == VMOD_OK && actor_opacity == 0.f);
    CHECK(owner->draw_styled_scene(owner->context, nullptr, nullptr) == VMOD_OK && group_opacity == 0.f);
    CHECK(vmod::supports(owner, VMOD_CAP_PLAYER_OPACITY));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, draw_styled_scene_with_polygon_opacities);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_PLAYER_OPACITY));

    std::array actors{actor, actor};
    actors[1].player = 8;
    const std::array opacities{.5f, 1.f};
    const std::array invalid_opacities{.5f, 1.1f};
    CHECK(owner->draw_remote_actors_with_opacities(owner->context, 1, actors.data(), 2, nullptr) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->draw_remote_actors_with_opacities(owner->context, 1, actors.data(), 2, invalid_opacities.data()) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->draw_remote_actors_with_opacities(owner->context, 1, actors.data(), 2, opacities.data()) == VMOD_OK);
    CHECK(separate_opacities == opacities);
    CHECK(other->draw_remote_actors_with_opacities(other->context, 1, actors.data(), 2, opacities.data()) == VMOD_DUPLICATE);

    const std::array polygons{polygon, polygon, polygon};
    const vmod_scene_draw separated{1, 3, 3, 0, triangle, polygons.data(), nullptr};
    std::array<vmod_polygon_opacity, 2> groups{{{0, 2, .2f}, {1, 1, .8f}}};
    CHECK(owner->draw_styled_scene_with_polygon_opacities(owner->context, &separated, nullptr, groups.data(), 2) == VMOD_INVALID_ARGUMENT);
    groups[1].first = 3;
    CHECK(owner->draw_styled_scene_with_polygon_opacities(owner->context, &separated, nullptr, groups.data(), 2) == VMOD_INVALID_ARGUMENT);
    groups[0].count = 1;
    groups[1].first = 2;
    CHECK(owner->draw_styled_scene_with_polygon_opacities(owner->context, &separated, nullptr, groups.data(), 2) == VMOD_OK);
    CHECK((separate_opacities == std::array{.2f, .8f}));
    CHECK(other->draw_styled_scene_with_polygon_opacities(other->context, &separated, nullptr, groups.data(), 2) == VMOD_DUPLICATE);
    CHECK(runtime.stop("phantoms.owner") == VMOD_OK);
    CHECK(cleared_individual_actors && cleared_polygon_groups);
}

void failed_releases_keep_ownership_until_confirmed() {
    std::vector<std::string> diagnostics;
    std::vector<std::string_view> releases;
    bool reject = true;
    auto config = vmod::RuntimePresentation{
        .log = [&](std::string_view record) { diagnostics.emplace_back(record); },
        .route_input = [&](uint32_t mode, uint32_t) {
            if (mode != VMOD_INPUT_PASS) return VMOD_OK;
            releases.push_back("input");
            return reject ? VMOD_LIMIT : VMOD_OK;
        },
        .set_scene_control = [](uint64_t, uint32_t) { return VMOD_OK; },
        .release_scene = [&] {
            releases.push_back("control");
            return VMOD_OK;
        },
        .draw_scene = [](const vmod_scene_draw* draw) {
            CHECK(draw);
            return VMOD_OK;
        },
        .draw_styled_scene = [&](const vmod_scene_draw* draw, const vmod_draw_label_style*) {
            if (draw) return VMOD_OK;
            releases.push_back("styled draw");
            if (reject) throw std::runtime_error("Draw release failed");
            return VMOD_OK;
        }
    };
    constexpr auto capabilities = VMOD_CAP_INPUT | VMOD_CAP_SCENE | VMOD_CAP_STYLED_HUD | VMOD_CAP_STYLED_MENU;
    vmod::Runtime runtime(std::move(config), capabilities);
    const auto previous_stops = stops;
    CHECK(runtime.start({"release.owner", {}, {}}, start_consumer, stop_mod) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"release.other", {}, {}}, start_consumer, stop_mod) == VMOD_OK);
    const auto* other = second_api;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 5, 1});
    runtime.set_menu_available(true);
    MenuReceipt receipt;
    const vmod_styled_menu_page page{vmod::view("Settings"), nullptr, 0, receive_menu, &receipt, 0};
    const vmod_scene_draw draw{5, 0, 0, 0, nullptr, nullptr, nullptr};
    CHECK(owner->show_styled_menu_page(owner->context, &page) == VMOD_OK);
    CHECK(owner->route_input(owner->context, VMOD_INPUT_CUSTOM, VMOD_INPUT_LEFT) == VMOD_OK);
    CHECK(owner->set_scene_control(owner->context, 5, VMOD_SCENE_HOLD) == VMOD_OK);
    CHECK(owner->draw_styled_scene(owner->context, &draw, nullptr) == VMOD_OK);

    CHECK(runtime.stop("release.owner") == VMOD_LIMIT);
    CHECK((releases == std::vector<std::string_view>{"input", "control", "styled draw"}));
    CHECK(stops == previous_stops + 1 && !runtime.menu_page());
    CHECK(diagnostics.size() == 2 && diagnostics[0].find("operation=release_input generation=5") != std::string::npos
          && diagnostics[1].find("reason=Draw release failed") != std::string::npos);
    CHECK(owner->route_input(owner->context, VMOD_INPUT_PASS, 0) == VMOD_STOPPED);
    CHECK(other->route_input(other->context, VMOD_INPUT_ALIASES, 0) == VMOD_DUPLICATE);
    CHECK(other->draw_styled_scene(other->context, &draw, nullptr) == VMOD_DUPLICATE);
    CHECK(other->show_styled_menu_page(other->context, &page) == VMOD_OK);
    CHECK(other->set_scene_control(other->context, 5, VMOD_SCENE_HOLD) == VMOD_OK);
    uint32_t mode = 0, actions = 0;
    CHECK(other->routed_input(other->context, &mode, &actions) == VMOD_OK
          && mode == VMOD_INPUT_CUSTOM && actions == VMOD_INPUT_LEFT);
    CHECK(runtime.stop("release.owner") == VMOD_LIMIT && stops == previous_stops + 1 && diagnostics.size() == 2);

    reject = false;
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 5, 2});
    CHECK(runtime.stop("release.owner") == VMOD_OK);
    CHECK(other->routed_input(other->context, &mode, &actions) == VMOD_OK && mode == VMOD_INPUT_PASS && actions == 0);
    CHECK(other->route_input(other->context, VMOD_INPUT_ALIASES, 0) == VMOD_OK);
    CHECK(other->draw_styled_scene(other->context, &draw, nullptr) == VMOD_OK);
    reject = true;
    CHECK(!runtime.shutdown() && stops == previous_stops + 2);
    CHECK(!runtime.menu_page());
    reject = false;
    CHECK(runtime.shutdown() && runtime.shutdown() && stops == previous_stops + 2);
}

void VMOD_CALL throw_from_frame(void*, const vmod_event*) {
    throw std::runtime_error("Frame failure\n" + std::string(240, 'x'));
}

void callback_failure_identifies_the_owner_and_event_once() {
    std::vector<std::string> diagnostics;
    vmod::Runtime runtime({.log = [&](std::string_view record) { diagnostics.emplace_back(record); }}, VMOD_CAP_SCENE);
    const auto previous_stops = stops;
    const auto previous_events = events;
    CHECK(runtime.start({"callback.broken", {}, {}}, start_consumer, stop_mod) == VMOD_OK);
    const auto* broken = second_api;
    CHECK(runtime.start({"callback.sibling", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* sibling = second_api;
    vmod_token token{};
    CHECK(broken->subscribe(broken->context, VMOD_EVENT_FRAME, throw_from_frame, nullptr, &token) == VMOD_OK);
    CHECK(sibling->subscribe(sibling->context, VMOD_EVENT_FRAME, became_ready, nullptr, &token) == VMOD_OK);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 17, 1});
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_FRAME, 17, 2});
    CHECK(stops == previous_stops + 1 && events == previous_events + 2);
    CHECK(diagnostics.size() == 1);
    CHECK(diagnostics[0].starts_with("Vector Platform: mod=callback.broken operation=event_callback generation=17 identity=8 status=8 reason=Frame failure "));
    CHECK(diagnostics[0].size() < 320 && diagnostics[0].find('\n') == diagnostics[0].size() - 1);
}

void hunter_effect_contracts() {
    bool active = false;
    unsigned calls = 0;
    vmod::Runtime runtime({.set_hunter_effects = [&](uint64_t generation, uint64_t scope,
                                                   std::span<const vmod_hunter_effect> effects) {
        ++calls;
        if (generation == 99) return VMOD_NOT_FOUND;
        active = generation && scope;
        CHECK(effects.size() <= VMOD_HUNTER_EFFECT_LIMIT);
        return VMOD_OK;
    }}, VMOD_CAP_HUNTER_EFFECTS);
    CHECK(runtime.start({"effects.owner", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"effects.other", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    CHECK(vmod::supports(owner, VMOD_CAP_HUNTER_EFFECTS));
    auto shorter = *owner;
    shorter.size = offsetof(vmod_api, set_hunter_effects);
    CHECK(!vmod::supports(&shorter, VMOD_CAP_HUNTER_EFFECTS));
    shorter = *owner;
    shorter.capabilities = 0;
    CHECK(!vmod::supports(&shorter, VMOD_CAP_HUNTER_EFFECTS));
    shorter.capabilities = 0x1ffffff;
    CHECK(!vmod::supports(&shorter, VMOD_CAP_HUNTER_EFFECTS));
    vmod_hunter_effect effect{};
    effect.actor = effect.epoch = effect.event = 1;
    effect.kind = VMOD_HUNTER_CATCH;
    CHECK(owner->set_hunter_effects(owner->context, 99, 1, &effect, 1) == VMOD_NOT_FOUND);
    CHECK(!active);
    CHECK(owner->set_hunter_effects(owner->context, 1, 1, &effect, 1) == VMOD_OK && active);
    CHECK(other->set_hunter_effects(other->context, 0, 0, nullptr, 0) == VMOD_DUPLICATE);
    const auto valid_calls = calls;
    effect.age = std::numeric_limits<float>::quiet_NaN();
    CHECK(owner->set_hunter_effects(owner->context, 1, 1, &effect, 1) == VMOD_INVALID_ARGUMENT);
    effect.age = 0;
    const vmod_hunter_effect duplicate[]{effect, effect};
    CHECK(owner->set_hunter_effects(owner->context, 1, 1, duplicate, 2) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_hunter_effects(owner->context, 1, 1, nullptr, 1) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_hunter_effects(owner->context, 0, 1, nullptr, 0) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->set_hunter_effects(owner->context, 1, 1, &effect, VMOD_HUNTER_EFFECT_LIMIT + 1) == VMOD_INVALID_ARGUMENT);
    CHECK(calls == valid_calls);
    CHECK(runtime.stop("effects.owner") == VMOD_OK && !active);
    CHECK(other->set_hunter_effects(other->context, 1, 1, nullptr, 0) == VMOD_OK && active);
    CHECK(runtime.stop("effects.other") == VMOD_OK && !active);
    effect.kind = VMOD_HUNTER_CHARGE;
    std::array charges{effect, effect}; charges[1].actor = 2;
    CHECK(runtime.start({"effects.single", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(second_api->set_hunter_effects(second_api->context, 1, 1, charges.data(), 2) == VMOD_INVALID_ARGUMENT);
    vmod::Runtime simulated({.set_hunter_effects = [](uint64_t, uint64_t, std::span<const vmod_hunter_effect> effects) {
        return effects.size() <= 2 ? VMOD_OK : VMOD_NOT_SUPPORTED;
    }}, VMOD_CAP_HUNTER_EFFECTS | VMOD_CAP_SIMULATED_EFFECTS);
    CHECK(simulated.start({"effects.multiple", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    CHECK(second_api->set_hunter_effects(second_api->context, 1, 1, charges.data(), 2) == VMOD_OK);
    charges[1].actor = 1;
    CHECK(second_api->set_hunter_effects(second_api->context, 1, 1, charges.data(), 2) == VMOD_INVALID_ARGUMENT);
}

void runtime_contracts() {
    CHECK(abi_from_c() == VMOD_ABI_VERSION);
    vmod::Runtime runtime({});
    const vmod::ModConfig config{"example.mod", {}, {{"show", "true"}}};
    CHECK(runtime.start(config, start_mod, stop_mod) == VMOD_OK);
    CHECK(runtime.start(config, start_mod, stop_mod) == VMOD_DUPLICATE);
    CHECK(runtime.buttons().size() == 1);
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_LAUNCHER_READY, 1, 1});
    runtime.publish({sizeof(vmod_event), VMOD_EVENT_LAUNCHER_READY, 1, 1});
    CHECK(events == 2);
    runtime.activate(button);
    runtime.invoke_key(0x71);
    CHECK(presses == 2);
    CHECK(runtime.stop("example.mod") == VMOD_OK);
    CHECK(runtime.stop("example.mod") == VMOD_OK);
    CHECK(api->remove(api->context, button) == VMOD_STOPPED);
    runtime.activate(button);
    runtime.invoke_key(0x71);
    CHECK(runtime.buttons().empty() && presses == 2 && stops == 1);
    CHECK(runtime.start({"example.fail", {}, config.settings}, fail_start, stop_mod) == VMOD_START_FAILED);
    CHECK(runtime.buttons().empty() && stops == 2);
}

}

namespace {

void shortened_tables_require_the_last_entry_of_each_requested_capability() {
    constexpr auto pointer = sizeof(vmod_api::log);
    constexpr auto base = offsetof(vmod_api, sample_input);
    struct Requirement { uint64_t flag; size_t minimum; };
    constexpr Requirement requirements[]{
        {VMOD_CAP_LAUNCHER_UI, base},
        {VMOD_CAP_GAME_UI, base},
        {VMOD_CAP_ACTIONS, base},
        {VMOD_CAP_INPUT, offsetof(vmod_api, routed_input) + pointer},
        {VMOD_CAP_SAVE_SETTINGS, offsetof(vmod_api, save_settings) + pointer},
        {VMOD_CAP_OPTIONS_UI, offsetof(vmod_api, add_options_button) + pointer},
        {VMOD_CAP_PLAYER_MODEL, offsetof(vmod_api, set_player_model) + pointer},
        {VMOD_CAP_TWEAKS, offsetof(vmod_api, set_tweaks) + pointer},
        {VMOD_CAP_SKIP_INTRO, offsetof(vmod_api, set_tweaks) + pointer},
        {VMOD_CAP_GAMEPLAY_BUTTONS, offsetof(vmod_api, set_tweaks) + pointer},
        {VMOD_CAP_FAST_LOADING, offsetof(vmod_api, set_tweaks) + pointer},
        {VMOD_CAP_SCENE, offsetof(vmod_api, draw_scene) + pointer},
        {VMOD_CAP_SCENE_ACTORS, offsetof(vmod_api, set_scene_camera) + pointer},
        {VMOD_CAP_MENU_PAGE, offsetof(vmod_api, get_menu_language) + pointer},
        {VMOD_CAP_GAME_WINDOW, offsetof(vmod_api, get_game_window) + pointer},
        {VMOD_CAP_STORE_UI, offsetof(vmod_api, add_store_button) + pointer},
        {VMOD_CAP_POPULATION, offsetof(vmod_api, set_population) + pointer},
        {VMOD_CAP_STORE_PRICES, offsetof(vmod_api, set_store_prices) + pointer},
        {VMOD_CAP_NATIVE_ACTORS, offsetof(vmod_api, draw_remote_actors) + pointer},
        {VMOD_CAP_LOCAL_AIM, offsetof(vmod_api, set_local_aim) + pointer},
        {VMOD_CAP_HUNTER_PROJECTILES, offsetof(vmod_api, draw_hunter_projectiles) + pointer},
        {VMOD_CAP_STYLED_HUD, offsetof(vmod_api, draw_styled_scene) + pointer},
        {VMOD_CAP_STYLED_MENU, offsetof(vmod_api, invoke_store_action) + pointer},
        {VMOD_CAP_HUNTER_EFFECTS, offsetof(vmod_api, set_hunter_effects) + pointer},
        {VMOD_CAP_TUTORIAL_SUPPRESSION, offsetof(vmod_api, set_tutorial_suppression) + pointer},
        {VMOD_CAP_MENU_LAYOUT, offsetof(vmod_api, set_menu_input) + pointer},
        {VMOD_CAP_INPUT_BINDINGS, offsetof(vmod_api, read_input_bindings) + pointer},
        {VMOD_CAP_SCENE_OPACITY, offsetof(vmod_api, draw_styled_scene_with_opacity) + pointer},
        {VMOD_CAP_LOCAL_POSE, offsetof(vmod_api, set_local_pose) + pointer},
        {VMOD_CAP_LOCAL_RUN_SPEED, offsetof(vmod_api, set_local_run_speed) + pointer},
        {VMOD_CAP_SCENE_BEFORE_DRAW, base},
        {VMOD_CAP_SCENE_AWARDS, offsetof(vmod_api, get_scene_awards) + pointer},
        {VMOD_CAP_CAMERA_VIEW, offsetof(vmod_api, set_camera_view_percent) + pointer},
        {VMOD_CAP_INFECTED_OUTFIT, offsetof(vmod_api, scene_actor_action) + pointer},
        {VMOD_CAP_INFECTED_MODEL_PREPARE, offsetof(vmod_api, scene_actor_action) + pointer},
        {VMOD_CAP_PLAYER_OPACITY, offsetof(vmod_api, draw_styled_scene_with_polygon_opacities) + pointer},
        {VMOD_CAP_HUNTER_INDICATOR, offsetof(vmod_api, set_hunter_indicator_hidden) + pointer},
        {VMOD_CAP_TRICK_ACCESS, offsetof(vmod_api, set_trick_access) + pointer},
    };
    vmod_api api{.abi_version = VMOD_ABI_VERSION};
    for (const auto requirement : requirements) {
        api.size = static_cast<uint32_t>(requirement.minimum - 1);
        api.capabilities = requirement.flag;
        CHECK(!vmod::supports(&api, requirement.flag));
        ++api.size;
        CHECK(vmod::supports(&api, requirement.flag));
        CHECK(vmod::supports(&api, 0));
        api.capabilities = 0;
        CHECK(!vmod::supports(&api, requirement.flag));

        for (const auto other : requirements) {
            const auto mask = requirement.flag | other.flag;
            api.capabilities = mask;
            api.size = static_cast<uint32_t>(std::max(requirement.minimum, other.minimum) - 1);
            CHECK(!vmod::supports(&api, mask));
            ++api.size;
            CHECK(vmod::supports(&api, mask));
        }
    }
    api.abi_version = VMOD_ABI_VERSION + 1;
    CHECK(!vmod::supports(&api, 0));
    CHECK(!vmod::supports(nullptr, 0));
}

void menu_layout_contracts(bool measure) {
    const auto directory = std::filesystem::temp_directory_path()
        / ("vmod-menu-layout-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    std::filesystem::create_directories(directory);
    constexpr unsigned char png[]{137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82, 0, 0, 0, 1, 0, 0, 0, 1, 8, 6, 0, 0, 0, 31, 21, 196, 137, 0, 0, 0, 13, 73, 68, 65, 84, 120, 156, 99, 248, 255, 255, 255, 127, 0, 9, 251, 3, 253, 42, 134, 227, 138, 0, 0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130};
    std::ofstream(directory / "icon.png", std::ios::binary).write(reinterpret_cast<const char*>(png), sizeof(png));
    vmod::Runtime runtime({}, VMOD_CAP_MENU_LAYOUT | VMOD_CAP_STYLED_MENU);
    CHECK(runtime.start({"ui.owner", directory, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* owner = second_api;
    CHECK(runtime.start({"ui.other", directory, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* other = second_api;
    auto old = *owner;
    old.size = offsetof(vmod_api, set_menu_input);
    CHECK(!vmod::supports(&old, VMOD_CAP_MENU_LAYOUT));
    uint32_t artwork{};
    vmod_menu_artwork image{vmod::view("../icon.png"), 1, 1};
    CHECK(owner->register_menu_art(owner->context, &image, &artwork) == VMOD_INVALID_ARGUMENT);
    image.resource = vmod::view("missing.png");
    CHECK(owner->register_menu_art(owner->context, &image, &artwork) == VMOD_NOT_FOUND);
    image.resource = vmod::view("icon.png");
    CHECK(owner->register_menu_art(owner->context, &image, &artwork) == VMOD_OK);
    uint32_t duplicate{};
    CHECK(owner->register_menu_art(owner->context, &image, &duplicate) == VMOD_OK && duplicate == artwork);
    if (measure) {
        constexpr int submissions = 1000;
        const auto begin = std::chrono::steady_clock::now();
        for (int iteration = 0; iteration < submissions; ++iteration) {
            CHECK(owner->register_menu_art(owner->context, &image, &duplicate) == VMOD_OK && duplicate == artwork);
        }
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        std::printf("Duplicate artwork registration: %d submissions, %.3f ms\n", submissions,
                    std::chrono::duration<double, std::milli>(elapsed).count());
    }
    vmod_token token{};
    vmod_menu_entry entry{VMOD_MENU_SCREEN_OPTIONS, 1, vmod::view("settings"), vmod::view("Settings"), artwork};
    CHECK(other->add_menu_entry(other->context, &entry, click, nullptr, &token) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->add_menu_entry(owner->context, &entry, click, nullptr, &token) == VMOD_OK);
    CHECK(runtime.buttons(vmod::MenuScreen::options).front().image == (directory / "icon.png").string());
    CHECK(owner->set_menu_input(owner->context, VMOD_INPUT_LEFT) == VMOD_OK);
    CHECK(other->set_menu_input(other->context, VMOD_INPUT_RIGHT) == VMOD_DUPLICATE);
    CHECK(runtime.menu_input() == VMOD_INPUT_LEFT);
    runtime.set_menu_available(true);
    MenuReceipt receipt;
    const vmod_styled_menu_control control{VMOD_MENU_LABEL, 0, {}, .5f, .5f, .2f, 50, 0, artwork, 0, 0};
    const vmod_styled_menu_page page{vmod::view("Carousel"), &control, 1, receive_menu, &receipt, VMOD_MENU_NAVIGATE | VMOD_MENU_CUSTOM_BACK | VMOD_MENU_MAIN_BACKGROUND};
    CHECK(other->show_styled_menu_page(other->context, &page) == VMOD_INVALID_ARGUMENT);
    CHECK(owner->show_styled_menu_page(owner->context, &page) == VMOD_OK);
    CHECK(runtime.menu_page()->controls.front().image == (directory / "icon.png").string());
    auto changed = std::to_array(png);
    changed[19] = 2;
    std::ofstream(directory / "icon.png", std::ios::binary).write(reinterpret_cast<const char*>(changed.data()), changed.size());
    CHECK(owner->register_menu_art(owner->context, &image, &duplicate) == VMOD_INVALID_ARGUMENT);
    CHECK(std::filesystem::remove(directory / "icon.png"));
    CHECK(owner->register_menu_art(owner->context, &image, &duplicate) == VMOD_NOT_FOUND);
    runtime.menu_action(VMOD_MENU_NEXT);
    CHECK(receipt.calls == 1 && receipt.action == VMOD_MENU_NEXT);
    runtime.menu_action(VMOD_MENU_BACK);
    CHECK(receipt.calls == 2 && receipt.action == VMOD_MENU_BACK && runtime.menu_page());
    runtime.set_menu_available(false);
    CHECK(receipt.calls == 3 && receipt.action == 0 && !runtime.menu_page());
    CHECK(runtime.stop("ui.owner") == VMOD_OK);
    CHECK(runtime.menu_input() == 0 && !runtime.menu_page() && runtime.buttons(vmod::MenuScreen::options).empty());
    CHECK(owner->register_menu_art(owner->context, &image, &duplicate) == VMOD_STOPPED);
    CHECK(other->set_menu_input(other->context, VMOD_INPUT_RIGHT) == VMOD_OK);
    runtime.shutdown();
    std::filesystem::remove_all(directory);
}

void styled_menu_preserves_owned_text_and_revisions_after_rejected_changes() {
    vmod::Runtime runtime({}, VMOD_CAP_STYLED_MENU);
    CHECK(runtime.start({"ui.page", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* api = second_api;
    runtime.set_menu_available(true);
    std::string text = "Runner";
    std::array controls{
        vmod_styled_menu_control{VMOD_MENU_BUTTON, 1, vmod::view(text), .5f, .5f, .2f, 50, 20, VMOD_MENU_ART_NONE},
        vmod_styled_menu_control{VMOD_MENU_BUTTON, 2, vmod::view("Next"), .5f, .8f, .2f, 50, 20, VMOD_MENU_ART_NONE},
    };
    MenuReceipt receipt;
    vmod_styled_menu_page page{vmod::view("Store"), controls.data(), static_cast<uint32_t>(controls.size()),
                               receive_menu, &receipt, 0};
    const auto submit = [&] { return api->show_styled_menu_page(api->context, &page); };
    CHECK(submit() == VMOD_OK);
    const auto mounted_revision = runtime.menu_revision();
    CHECK(submit() == VMOD_OK && runtime.menu_revision() == mounted_revision);
    text.front() = 'S';
    CHECK(runtime.menu_page()->controls.front().text == "Runner");
    controls.back().action = controls.front().action;
    CHECK(submit() == VMOD_INVALID_ARGUMENT && runtime.menu_revision() == mounted_revision);
    controls.back().action = 2;
    controls.back().x = .6f;
    CHECK(submit() == VMOD_OK && runtime.menu_revision() == mounted_revision + 1);
    CHECK(runtime.menu_page()->controls.back().x == .6f && runtime.menu_page()->controls.front().text == "Sunner");
    page.title = vmod::view("Outfit");
    CHECK(submit() == VMOD_OK && runtime.menu_revision() == mounted_revision + 2);
    CHECK(runtime.menu_page()->title == "Outfit");
    CHECK(api->show_styled_menu_page(api->context, nullptr) == VMOD_OK && !runtime.menu_page());
}

void measure_styled_menu_submissions() {
    vmod::Runtime runtime({}, VMOD_CAP_STYLED_MENU);
    CHECK(runtime.start({"ui.measure", {}, {}}, start_consumer, nullptr) == VMOD_OK);
    const auto* api = second_api;
    runtime.set_menu_available(true);
    constexpr std::string_view text = "Store control text long enough to require an owned allocation";
    std::array<vmod_styled_menu_control, 48> controls{};
    for (uint32_t index = 0; index < controls.size(); ++index) {
        controls[index] = {VMOD_MENU_BUTTON, index + 1, vmod::view(text), .5f, .5f, .2f, 50, 20,
                           VMOD_MENU_ART_NONE, 0, 0xffffffff};
    }
    MenuReceipt receipt;
    vmod_styled_menu_page page{vmod::view("Store"), controls.data(), static_cast<uint32_t>(controls.size()),
                               receive_menu, &receipt, 0};
    CHECK(api->show_styled_menu_page(api->context, &page) == VMOD_OK);
    constexpr int submissions = 10000;
    for (const bool scrolling : {false, true}) {
        const auto revision = runtime.menu_revision();
        const auto begin = std::chrono::steady_clock::now();
        for (int iteration = 0; iteration < submissions; ++iteration) {
            if (scrolling) controls.back().x = iteration % 2 ? .4f : .6f;
            CHECK(api->show_styled_menu_page(api->context, &page) == VMOD_OK);
        }
        const auto elapsed = std::chrono::steady_clock::now() - begin;
        const auto revisions = runtime.menu_revision() - revision;
        CHECK(revisions == (scrolling ? submissions : 0));
        std::printf("%s styled Store: %d submissions, %llu revisions, %.3f ms\n", scrolling ? "Scrolling" : "Idle",
                    submissions, static_cast<unsigned long long>(revisions),
                    std::chrono::duration<double, std::milli>(elapsed).count());
    }
}

}

namespace lifecycle {
#define CHECK_LIFECYCLE(expression) do { if (!(expression)) { \
    std::fprintf(stderr, "line %d: %s\n", __LINE__, #expression); std::exit(EXIT_FAILURE); \
} } while (false)

namespace {

using vector_platform::RuntimeLifecycle;
constexpr uint32_t owner = 42;
constexpr uint32_t other_thread = 43;

void successful_start_runs_once_and_remains_on_owner_thread() {
    RuntimeLifecycle lifecycle;
    unsigned starts = 0;
    unsigned cleanups = 0;
    const auto start = [&]() noexcept { ++starts; return true; };
    const auto cleanup = [&]() noexcept { ++cleanups; return true; };
    CHECK_LIFECYCLE(!lifecycle.ensure(0, start, cleanup));
    CHECK_LIFECYCLE(lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(!lifecycle.ensure(other_thread, start, cleanup));
    lifecycle.shutdown(other_thread, cleanup);
    CHECK_LIFECYCLE(starts == 1 && cleanups == 0);
    lifecycle.shutdown(owner, cleanup);
    lifecycle.shutdown(owner, cleanup);
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(starts == 1 && cleanups == 1);
}

void nested_frame_during_start_cannot_observe_a_ready_runtime() {
    RuntimeLifecycle lifecycle;
    unsigned nested_starts = 0;
    const auto unexpected_start = [&]() noexcept { ++nested_starts; return true; };
    const auto cleanup = []() noexcept { return true; };
    const auto start = [&]() noexcept {
        CHECK_LIFECYCLE(!lifecycle.ensure(owner, unexpected_start, cleanup));
        CHECK_LIFECYCLE(!lifecycle.ensure(other_thread, unexpected_start, cleanup));
        return true;
    };
    CHECK_LIFECYCLE(lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(nested_starts == 0);
}

void failed_start_retries_only_cleanup_and_never_resumes_frames() {
    RuntimeLifecycle lifecycle;
    unsigned starts = 0;
    unsigned cleanups = 0;
    const auto start = [&]() noexcept { ++starts; return false; };
    const auto cleanup = [&]() noexcept { return ++cleanups == 3; };
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(starts == 1 && cleanups == 1);
    CHECK_LIFECYCLE(!lifecycle.ensure(other_thread, start, cleanup));
    CHECK_LIFECYCLE(cleanups == 1);
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(starts == 1 && cleanups == 3);
}

void nested_frames_and_shutdown_are_rejected_during_cleanup() {
    RuntimeLifecycle lifecycle;
    unsigned starts = 0;
    unsigned cleanups = 0;
    const auto start = [&]() noexcept { ++starts; return true; };
    const auto nested_cleanup = [&]() noexcept { ++cleanups; return true; };
    CHECK_LIFECYCLE(lifecycle.ensure(owner, start, nested_cleanup));
    const auto cleanup = [&]() noexcept {
        ++cleanups;
        CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, nested_cleanup));
        lifecycle.shutdown(owner, nested_cleanup);
        return false;
    };
    lifecycle.shutdown(owner, cleanup);
    CHECK_LIFECYCLE(starts == 1 && cleanups == 1);
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, nested_cleanup));
    CHECK_LIFECYCLE(starts == 1 && cleanups == 2);
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, nested_cleanup));
    CHECK_LIFECYCLE(cleanups == 2);
}

void stopping_before_initialization_prevents_later_startup() {
    RuntimeLifecycle lifecycle;
    unsigned starts = 0;
    const auto start = [&]() noexcept { ++starts; return true; };
    const auto cleanup = []() noexcept { return true; };
    lifecycle.shutdown(owner, cleanup);
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(starts == 0);
}

void stopping_during_start_waits_for_start_to_return() {
    RuntimeLifecycle lifecycle;
    unsigned cleanups = 0;
    const auto cleanup = [&]() noexcept { ++cleanups; return true; };
    const auto unexpected_start = []() noexcept { return true; };
    const auto start = [&]() noexcept {
        lifecycle.shutdown(owner, cleanup);
        CHECK_LIFECYCLE(!lifecycle.ensure(owner, unexpected_start, cleanup));
        CHECK_LIFECYCLE(cleanups == 0);
        return true;
    };
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, start, cleanup));
    CHECK_LIFECYCLE(cleanups == 1);
    CHECK_LIFECYCLE(!lifecycle.ensure(owner, unexpected_start, cleanup));
}

}

int run() {
    successful_start_runs_once_and_remains_on_owner_thread();
    nested_frame_during_start_cannot_observe_a_ready_runtime();
    failed_start_retries_only_cleanup_and_never_resumes_frames();
    nested_frames_and_shutdown_are_rejected_during_cleanup();
    stopping_before_initialization_prevents_later_startup();
    stopping_during_start_waits_for_start_to_return();
    return 0;
}
}

int main(int argc, char** argv) {
    const auto lifecycle_result = lifecycle::run();
    const bool measure = argc == 2 && std::string_view(argv[1]) == "--measure";
    shortened_tables_require_the_last_entry_of_each_requested_capability();
    menu_layout_contracts(measure);
    styled_menu_preserves_owned_text_and_revisions_after_rejected_changes();
    if (measure) measure_styled_menu_submissions();
    command_contracts();
    runtime_contracts();
    input_contracts();
    before_draw_subscriptions_follow_host_support_and_owner_lifetime();
    player_model_contracts();
    tweaks_contracts();
    fast_loading_preferences_are_capability_gated_and_released();
    local_run_speed_validates_requests_and_releases_its_owner();
    camera_view_bounds_and_ownership_survive_mod_stop();
    hunter_indicator_visibility_is_released_with_its_owner();
    trick_access_is_released_with_its_owner();
    simulated_scene_requires_complete_values_and_releases_native_ownership();
    large_simulated_models_require_a_complete_api_and_validate_before_projection();
    simulated_runners_preserve_v1_frames_and_validate_the_entire_projection();
    gameplay_button_preferences_are_capability_gated_and_restored();
    tutorial_suppression_contracts();
    tutorial_suppression_requests_are_idempotent_and_transactional();
    scene_contracts();
    scene_ownership();
    local_pose_requires_the_scene_owner_and_the_complete_api();
    scene_label_capacity_accepts_full_frames_and_rejects_overflow();
    menu_contracts();
    presentation_ownership();
    binding_publications_are_copied_and_disappear_on_stop();
    phantom_opacity_validates_scene_groups_and_keeps_draw_ownership();
    failed_releases_keep_ownership_until_confirmed();
    callback_failure_identifies_the_owner_and_event_once();
    hunter_effect_contracts();
    return lifecycle_result;
}