#include <vmod/sdk.hpp>

namespace {

void VMOD_CALL click(void*) noexcept {}

}

extern "C" vmod_status VMOD_CALL vmod_start(const vmod_api* api) noexcept {
    if (!vmod::bool_setting(*api, "show-button").value_or(false)) return VMOD_INVALID_ARGUMENT;
    char label[96]{};
    uint32_t size = 0;
    const auto status = api->get_setting(api->context, vmod::view("label"), label, sizeof(label), &size);
    if (status != VMOD_OK) return status;
    vmod_token token{};
    const auto registered = api->add_button(api->context, vmod::view("test"), {label, size - 1}, click, nullptr, &token);
    return vmod::bool_setting(*api, "reject-start").value_or(false) ? VMOD_START_FAILED : registered;
}

extern "C" void VMOD_CALL vmod_stop() noexcept {}