#ifndef VECTOR_ADAPTER_GAME_TWEAKS_HPP
#define VECTOR_ADAPTER_GAME_TWEAKS_HPP

#include "hooks/call_site.hpp"
#include "core/game.hpp"
#include "ui/gameplay_buttons.hpp"
#include "ui/game_startup_loading.hpp"

#include <vmod/abi/v1.h>

#include <array>
#include <atomic>
#include <string_view>

namespace vector_platform::game {

class Tweaks final {
public:
    Tweaks(Address image, std::string_view installation) noexcept;

    [[nodiscard]] vmod_status get_profile(vmod_game_profile& profile) const noexcept;
    [[nodiscard]] vmod_status request(uint32_t flags, std::string_view reserved_profile) noexcept;
    [[nodiscard]] bool stop() noexcept;
    void after_draw() noexcept { gameplay_buttons_.after_draw(); }
    void before_draw(const Root& view) noexcept {
        startup_loading_.before_draw(view);
        gameplay_buttons_.before_draw(view);
    }

private:
    struct NativeString {
        Address begin;
        Address end;
        Address capacity;
    };
    static_assert(sizeof(NativeString) == 12);

    struct Site {
        uint32_t feature;
        ImagePatch patch;
        bool owned = false;
    };

    static void __fastcall tutorial_update(Address scene, Address, float delta) noexcept;
    static int __fastcall startup_intro_state(Address profile, Address) noexcept;

    [[nodiscard]] std::array<char, 11> active_profile() const noexcept;
    void skip_startup_logo() const;
    [[nodiscard]] vmod_status patch(uint32_t flags);
    void publish(uint32_t flags) noexcept;

    static std::atomic<Tweaks*> owner_;

    Address image_;
    GameplayButtons gameplay_buttons_;
    StartupLoading startup_loading_;
    std::array<char, 65> installation_{};
    static constexpr size_t patch_site_count = 5;
    std::array<Site, patch_site_count> sites_;
    std::atomic<bool> suppress_tutorials_ = false;
};

}

#endif