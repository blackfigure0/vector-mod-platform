#ifndef VECTOR_ADAPTER_GAME_ACTOR_HPP
#define VECTOR_ADAPTER_GAME_ACTOR_HPP

#include "core/game.hpp"
#include "input/game_aim.hpp"
#include "hooks/call_site.hpp"
#include <vmod/abi/v1.h>

namespace vector_platform::game {

class SceneCapture;

class SceneActor final {
public:
    explicit SceneActor(Address image) noexcept;
    ~SceneActor() { clear(); }
    SceneActor(const SceneActor&) = delete;
    SceneActor& operator=(const SceneActor&) = delete;

    vmod_status read_state(vmod_scene_actor&) noexcept;
    vmod_status action(uint32_t action) noexcept;
    vmod_status aim(float weight) noexcept;
    vmod_status pose(const SceneCapture&, const vmod_local_pose&) noexcept;
    void clear_pose() noexcept { aim_.clear_pose(); }
    bool run_speed_available() const noexcept;
    vmod_status set_run_speed(float multiplier) noexcept;
    void clear_run_speed() noexcept;
    bool restore_run_speed_hook() noexcept;
    static const float* run_velocity(Address definition, Address controller) noexcept;
    vmod_status camera(const double* position) noexcept;
    void update(Address scene, double sample_time = 0.) noexcept;
    void clear() noexcept;
    bool shock_model(const Root&, Address object) const noexcept;
    bool hunter_active() const noexcept { return bot_.actor != 0; }
    void managed_electricity(bool value) noexcept { managed_electricity_ = value; }

private:
    bool managed_electricity_{};
    struct Bot {
        Address actor{}, manager{}, attack{}, layer{}, begin{}, end{};
        std::array<uint8_t, 4> saved{};
    };
    struct Camera {
        Address scene{}, manager{}, object{}, layer{}, native{};
        std::array<double, 3> position{};
        uint8_t visible{};
    };

    std::optional<Bot> find_bot(const Root& view) const noexcept;
    bool disable_bot(const Root& view) noexcept;
    void restore_bot() noexcept;
    void refresh_camera(const Camera&) const noexcept;
    void restore_camera() noexcept;
    bool animate(Address player, const char* name, int frame) noexcept;

    static void __fastcall bot_delete(Address actor, void*, unsigned flags) noexcept;
    static void __fastcall bot_update(Address actor, void*, float elapsed) noexcept;

    Address image_;
    AimVisual aim_;
    ImagePatch run_speed_hook_;
    Address speed_actor_{};
    float run_multiplier_ = 1.f;
    std::array<float, 3> run_velocity_{};
    Bot bot_{};
    Camera camera_{};
    std::array<Address, 9> bot_table_{};
    std::array<vmod_contact_sample, VMOD_CONTACT_CAPACITY> contact_{};
    Address last_scene_{};
    uint32_t next_tick_{}, native_tick_{}, count_{};
    static thread_local SceneActor* bound_;
    static thread_local SceneActor* run_speed_owner_;
};

}

#endif