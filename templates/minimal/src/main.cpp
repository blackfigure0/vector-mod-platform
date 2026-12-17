#include <vmod/sdk.hpp>

extern "C" vmod_status VMOD_CALL vmod_start(const vmod_api* api) noexcept {
    if (!vmod::supports(api, 0)) {
        return VMOD_NOT_SUPPORTED;
    }
    return api->log(api->context, vmod::view("Mod started"));
}

extern "C" void VMOD_CALL vmod_stop() noexcept {}