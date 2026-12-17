#pragma once

#include <vmod/abi/v1.h>
#include <array>
#include <bit>
#include <string_view>

namespace vmod {

inline constexpr std::array<std::string_view, 18> controller_names{
    "DPadUp", "DPadDown", "DPadLeft", "DPadRight", "Start", "Back", "LS", "RS", "LB", "RB",
    "", "", "A", "B", "X", "Y", "LT", "RT"
};

constexpr std::string_view controller_name(uint32_t mask) noexcept {
    if (!std::has_single_bit(mask)) return {};
    const auto bit = static_cast<size_t>(std::countr_zero(mask));
    return bit < controller_names.size() ? controller_names[bit] : std::string_view{};
}

constexpr bool valid_binding(vmod_input_binding binding) noexcept {
    if (binding.device == VMOD_BINDING_KEYBOARD) return binding.code < 256;
    return binding.device <= VMOD_BINDING_CONTROLLER_COUNT && !controller_name(binding.code).empty();
}

}