#include "game_camera_view.hpp"

#include "hooks/call_site.hpp"
#include "hooks/thread_pause.hpp"
#include <vector/camera_view_percent.hpp>

#include <cstring>

extern "C" {
extern float vector_camera_view_scale;
void vector_camera_view_initial_scale();
void vector_camera_view_scale_store();
}

namespace vector_platform::game {
namespace {

constexpr Address initial_scale_instruction = 0x119383;
constexpr std::array<uint8_t, 7> initial_scale_bytes{0xC7, 0x04, 0x24, 0, 0, 0x80, 0x3F};
constexpr std::array<uint8_t, 5> scale_store_bytes{0xF3, 0x0F, 0x11, 0x1C, 0x24};
constexpr Address eased_scale_store = 0x1194C8;
constexpr Address immediate_scale_first_store = 0x1195B9;
constexpr Address immediate_scale_second_store = 0x1195F0;
constexpr Address advance_scale_call = 0x1193AA;
constexpr Address advance_scale_method = 0x119420;
constexpr Address native_target_scale = 0x04;
constexpr Address easing_active = 0x0C;
constexpr Address render_node = 0x18;
constexpr Address node_scale = 0x20;
constexpr Address set_scale_slot = 0x34;

using AdvanceScale = void (__thiscall*)(Address);
using SetScale = void (__thiscall*)(Address, float);
AdvanceScale native_advance_scale{};
bool camera_hooks_installed = false;

template<typename Value>
Value native_field(Address address) noexcept {
    return *reinterpret_cast<const Value*>(address);
}

void __fastcall advance_camera_scale(Address layer, Address) noexcept {
    const bool easing = native_field<uint8_t>(layer + easing_active) != 0;
    native_advance_scale(layer);
    if (easing) return;
    const auto node = native_field<Address>(layer + render_node);
    const auto scale = native_field<float>(layer + native_target_scale) * vector_camera_view_scale;
    if (native_field<float>(node + node_scale) == scale) return;
    const auto table = native_field<Address>(node);
    native_field<SetScale>(table + set_scale_slot)(node, scale);
}

template<size_t Size>
ImagePatch replace_store(Address site, const std::array<uint8_t, Size>& store, Address hook) noexcept {
    std::array<uint8_t, Size> call{};
    call.fill(0x90);
    call.front() = 0xE8;
    const auto relative = static_cast<uint32_t>(hook - (site + ImagePatch::Call{}.size()));
    std::memcpy(call.data() + 1, &relative, sizeof(relative));
    return {site, store, call, true};
}

}

void install_camera_view(Address image, int percent) {
    const auto scale = camera_render_scale(percent);
    if (camera_hooks_installed) {
        vector_camera_view_scale = scale;
        return;
    }
    if (!percent) return;
    const auto store_hook = reinterpret_cast<Address>(vector_camera_view_scale_store);
    std::array patches{
        replace_store(image + initial_scale_instruction, initial_scale_bytes,
                      reinterpret_cast<Address>(vector_camera_view_initial_scale)),
        replace_store(image + eased_scale_store, scale_store_bytes, store_hook),
        replace_store(image + immediate_scale_first_store, scale_store_bytes, store_hook),
        replace_store(image + immediate_scale_second_store, scale_store_bytes, store_hook),
        ImagePatch::call(image + advance_scale_call, image + advance_scale_method,
                         reinterpret_cast<Address>(advance_camera_scale))
    };
    const std::array sites{image + initial_scale_instruction, image + initial_scale_instruction + 3,
                           image + eased_scale_store, image + immediate_scale_first_store,
                           image + immediate_scale_second_store, image + advance_scale_call};
    ThreadPause pause(sites);
    if (!std::ranges::all_of(patches, [](const auto& patch) { return patch.matches(false); })) {
        throw std::runtime_error("Vector's camera scale operations do not match the supported image");
    }
    native_advance_scale = reinterpret_cast<AdvanceScale>(image + advance_scale_method);
    vector_camera_view_scale = scale;
    for (auto& patch : patches) {
        if (patch.replace(true)) continue;
        for (auto& applied : patches) {
            if (!applied.matches(false) && !applied.replace(false)) __fastfail(FAST_FAIL_FATAL_APP_EXIT);
        }
        vector_camera_view_scale = 1.0f;
        throw std::runtime_error("Cannot install Vector's camera view adjustment");
    }
    camera_hooks_installed = true;
}

}