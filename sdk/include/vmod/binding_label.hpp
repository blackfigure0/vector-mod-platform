#pragma once

#include <vmod/controller_buttons.hpp>
#include <vmod/localization.hpp>
#include <vmod/windows_text.hpp>

namespace vmod {

inline std::string binding_label(vmod_input_binding binding, const Translator& translator) {
    if (!binding.code || !valid_binding(binding)) return translator.text("Unassigned");
    const auto code = binding.code;
    if (binding.device != VMOD_BINDING_KEYBOARD)
        return translator.format("Xbox {controller} {button}",
            {{"controller", std::to_string(binding.device)}, {"button", controller_name(code)}});
    if ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9')) return std::string(1, static_cast<char>(code));
    const auto scan = MapVirtualKeyW(code, MAPVK_VK_TO_VSC_EX);
    if (scan) {
        const bool navigation = (code >= VK_PRIOR && code <= VK_DOWN) || code == VK_INSERT || code == VK_DELETE;
        const auto extended = navigation || (scan >> 8) == 0xe0 ? 0x01000000 : 0;
        wchar_t name[64]{};
        const auto length = GetKeyNameTextW(static_cast<LONG>(((scan & 0xff) << 16) | extended), name, 64);
        if (length > 0) {
            auto text = windows::utf8({name, static_cast<size_t>(length)});
            if (text) return std::move(*text);
        }
    }
    return translator.format("Key {code}", {{"code", std::to_string(code)}});
}

}