#include "runtime_mod.hpp"

namespace vmod {

vmod_status VMOD_CALL Runtime::Mod::log(void* context, vmod_string text) {
    return call(context, [&](Mod& mod) {
        if (mod.runtime.presentation_.log) {
            mod.runtime.presentation_.log(checked(text));
        }
        return VMOD_OK;
    });
}

vmod_status VMOD_CALL Runtime::Mod::setting(void* context, vmod_string key, char* output,
                                        uint32_t capacity, uint32_t* size) {
    return call(context, [&](Mod& mod) -> vmod_status {
        const auto value = mod.config.settings.find(checked(key, 64));
        return value == mod.config.settings.end()
            ? VMOD_NOT_FOUND : copy_text(value->second, output, capacity, size);
    });
}

vmod_status VMOD_CALL Runtime::Mod::resource(void* context, vmod_string path, char* output,
                                         uint32_t capacity, uint32_t* size) {
    return call(context, [&](Mod& mod) -> vmod_status {
        std::filesystem::path file;
        const auto status = resolve_resource(mod.config.resources, path, file);
        if (status != VMOD_OK) return status;
        const auto utf8 = file.u8string();
        return copy_text({reinterpret_cast<const char*>(utf8.data()), utf8.size()}, output, capacity, size);
    });
}

vmod_status VMOD_CALL Runtime::Mod::subscribe(void* context, uint32_t event, vmod_event_callback callback,
                                          void* userdata, vmod_token* token) {
    return call(context, [&](Mod& mod) -> vmod_status {
        if (!callback || event < VMOD_EVENT_LAUNCHER_READY || event > VMOD_EVENT_SCENE_BEFORE_DRAW) {
            return VMOD_INVALID_ARGUMENT;
        }
        const auto needed = event == VMOD_EVENT_LAUNCHER_READY ? VMOD_CAP_LAUNCHER_UI : VMOD_CAP_GAME_UI;
        uint64_t capability = needed;
        if (event == VMOD_EVENT_FRAME) capability = VMOD_CAP_INPUT | VMOD_CAP_PLAYER_MODEL | VMOD_CAP_SCENE;
        if (event == VMOD_EVENT_SCENE_BEFORE_DRAW) capability = VMOD_CAP_SCENE_BEFORE_DRAW;
        if (!(mod.runtime.capabilities_ & capability)) {
            return VMOD_NOT_SUPPORTED;
        }
        Entry entry{};
        entry.owner = &mod;
        entry.kind = subscription;
        entry.value = event;
        entry.event_callback = callback;
        entry.userdata = userdata;
        return mod.runtime.add(std::move(entry), token);
    });
}

}