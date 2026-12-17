#ifndef VECTOR_ADAPTER_GAME_ROUND_HPP
#define VECTOR_ADAPTER_GAME_ROUND_HPP

#include "core/game.hpp"
#include "hooks/call_site.hpp"
#include "actors/game_actor.hpp"
#include "game_round_timing.hpp"
#include <vmod/abi/v1.h>

namespace vector_platform::game {

bool gameplay_pause_visible(Address image, Address scene) noexcept;
bool gameplay_pause_active(Address image, Address scene) noexcept;

class RoundControl final {
public:
    using RestartPreparation = bool (*)(void*) noexcept;
    RoundControl(Address image, SceneActor& actor, RestartPreparation prepare_restart = nullptr, void* restart_context = nullptr)
        : image_(image), actor_(actor), prepare_restart_(prepare_restart), restart_context_(restart_context),
        pause_restart_(image + 0xA28D0, image + 0xB6510, reinterpret_cast<Address>(on_pause_restart_requested)),
        resume_countdown_(image + 0xB6631, image + 0xD8220, reinterpret_cast<Address>(on_resume_countdown)),
        pause_exit_(image + 0xA2901, image + 0xA7160, reinterpret_cast<Address>(on_pause_exit_requested)) {}
    ~RoundControl() { clear(); }
    RoundControl(const RoundControl&) = delete;
    RoundControl& operator=(const RoundControl&) = delete;

    vmod_status set(Address scene, uint32_t flags, bool simulation_hold = false) noexcept;
    bool clear() noexcept;
    void before_restart() noexcept;
    void after_restart() noexcept;
    void synchronize(Address scene) noexcept;
    bool held() const noexcept { return simulation_hold_ || (flags_ & VMOD_SCENE_HOLD) != 0; }
    bool allows_pause() const noexcept { return (flags_ & VMOD_SCENE_LOCK_RESTART) == 0; }
    void caught() noexcept { if (scene_) observe_terminal(VMOD_SCENE_DEAD); }
    uint32_t terminal() const noexcept { return terminal_; }
    uint32_t elapsed() const noexcept { return elapsed_; }
    vmod_status present_result(const Root&, uint32_t state, uint32_t elapsed) noexcept;

private:
    bool attach(Address scene) noexcept;
    void enforce_pause() const noexcept;
    void update_scene(Address scene, float elapsed) noexcept;
    bool cancel_resume_countdown(Address counter) noexcept;
    void observe_terminal(uint32_t state) noexcept;
    bool can_advance_hunter(Address scene) const noexcept;

    static void __fastcall on_update(Address scene, void*, float elapsed) noexcept;
    static void __fastcall on_restart(Address scene, void*) noexcept;
    static void __fastcall on_resume_countdown(Address counter, void*) noexcept;
    static void __fastcall on_restart_requested(Address scene, void*, Address argument) noexcept;
    static void __fastcall on_pause_restart_requested(Address scene, void*, Address argument) noexcept;
    static void __fastcall on_dispatch(Address scene, void*, Address argument) noexcept;
    static void __fastcall on_pause_exit_requested(Address menu, void*) noexcept;
    static void __fastcall died(Address scene, void*, float elapsed) noexcept;
    static void __fastcall died_with_argument(Address scene, void*, Address argument) noexcept;
    static void __fastcall finished(Address scene, void*, float elapsed) noexcept;
    static void __fastcall finished_with_argument(Address scene, void*, Address argument) noexcept;

    Address image_;
    SceneActor& actor_;
    RestartPreparation prepare_restart_{};
    void* restart_context_{};
    Address scene_{};
    Address restart_button_{};
    bool restoration_pending_ = false;
    CallSite pause_restart_;
    CallSite resume_countdown_;
    CallSite pause_exit_;
    std::array<Address, 0x204 / sizeof(Address)> table_{};
    uint32_t flags_{};
    bool simulation_hold_{};
    uint32_t terminal_{};
    uint32_t elapsed_{};
    uint8_t saved_pause_{};
    uint8_t saved_menu_{};
    static thread_local RoundControl* bound_;
    static thread_local Address resume_image_;
    HunterRoundTiming hunter_timing_;
};

}

#endif