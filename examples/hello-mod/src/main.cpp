#include <vmod/sdk.hpp>

namespace {

const vmod_api* api = nullptr;
vmod::Registration ready;
vmod::Registration button;
vmod::Registration action;

void VMOD_CALL greet(void*) noexcept {
    api->show_message(api->context, vmod::view("Hello Mod"), vmod::view("Hello from a Vector mod."));
}

void VMOD_CALL action_pressed(void*) noexcept {
    api->log(api->context, vmod::view("example.hello.greet action"));
}

void VMOD_CALL on_ready(void*, const vmod_event*) noexcept {
    if (!vmod::bool_setting(*api, "show-button").value_or(false)) {
        return;
    }
    button.reset();
    vmod_token token{};
    if (api->add_button(api->context, vmod::view("greet"), vmod::view("Say hello"),
                        greet, nullptr, &token) == VMOD_OK) {
        button = vmod::Registration(*api, token);
    }
}

}

extern "C" vmod_status VMOD_CALL vmod_start(const vmod_api* host) noexcept {
    const bool in_game = vmod::supports(host, VMOD_CAP_GAME_UI);
    if (!in_game && !vmod::supports(host, VMOD_CAP_LAUNCHER_UI)) {
        return VMOD_NOT_SUPPORTED;
    }
    api = host;
    vmod_token token{};
    const auto event = in_game ? VMOD_EVENT_MAIN_MENU_READY : VMOD_EVENT_LAUNCHER_READY;
    const auto subscribed = api->subscribe(api->context, event, on_ready, nullptr, &token);
    if (subscribed != VMOD_OK) {
        return subscribed;
    }
    ready = vmod::Registration(*api, token);
    if (!vmod::supports(host, VMOD_CAP_ACTIONS)) {
        return VMOD_OK;
    }
    constexpr uint32_t f2 = 0x71;
    const auto registered = api->register_action(api->context, vmod::view("greet"),
                                                 f2, action_pressed, nullptr, &token);
    if (registered == VMOD_OK) {
        action = vmod::Registration(*api, token);
    }
    return registered;
}

extern "C" void VMOD_CALL vmod_stop() noexcept {
    action.reset();
    button.reset();
    ready.reset();
    api = nullptr;
}