#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "game_round.hpp"

#include <chrono>
#include <utility>

namespace vector_platform::game {
namespace {

constexpr Address scene_table = 0x2584EC;
constexpr Address update = 0xB6450;
constexpr Address restart = 0xB1590;
constexpr Address restart_requested = 0xB6510;
constexpr Address button_table = 0x249AB4;
constexpr Address button_target = 0xE8;
constexpr Address button_callback = 0xEC;
constexpr Address dispatch = 0xB1700;
constexpr Address death = 0xB6090;
constexpr Address death_with_argument = 0xB0610;
constexpr Address finish = 0xB6100;
constexpr Address finish_with_argument = 0xB0640;
constexpr Address pause_button = 0xB62B0;
constexpr Address unschedule = 0x37AD0;
constexpr Address finish_selector = 0xB0551;
constexpr Address death_selector = 0xB0559;

constexpr Address pause_field = 0x108;
constexpr Address menu_field = 0x109;
constexpr Address timer_field = 0x10C;
constexpr Address pause_menu_field = 0x1B0;
constexpr Address resume_counter_field = 0x1CC;
constexpr Address resume_counter_table = 0x25A0DC;
constexpr Address resume_counter_start = 0xD8220;
constexpr Address resume_counter_tick = 0xD8240;
constexpr Address visible_field = 0xD3;

void set_byte(Address scene, Address offset, uint8_t value) noexcept {
    *reinterpret_cast<uint8_t*>(scene + offset) = value;
}

using SceneMethod = void (__thiscall*)(Address);
using SceneArgument = void (__thiscall*)(Address, Address);
using SceneUpdate = void (__thiscall*)(Address, float);

}

thread_local RoundControl* RoundControl::bound_{};
thread_local Address RoundControl::resume_image_{};

bool gameplay_pause_visible(Address image, Address scene) noexcept {
    if (!is_track_scene(image, scene)) return false;
    const auto dialog = get(scene + pause_menu_field);
    return dialog && get<uint8_t>(dialog + visible_field);
}

bool gameplay_pause_active(Address image, Address scene) noexcept {
    if (!is_track_scene(image, scene)) return false;
    if (gameplay_pause_visible(image, scene)) return true;
    const auto counter = get(scene + resume_counter_field);
    if (get(counter) != image + resume_counter_table || get(counter + 0x110) != scene) return false;
    const auto backdrop = get(counter + 0x114), label = get(counter + 0x118);
    return get(backdrop + 0xAC) == counter && get(label + 0xAC) == counter
        && (get<uint8_t>(backdrop + visible_field) || get<uint8_t>(label + visible_field));
}

bool RoundControl::attach(Address scene) noexcept {
    if (!scene || bound_ || get(scene) != image_ + scene_table
        || !read(image_ + scene_table - sizeof(Address), table_.data(), sizeof(table_))) return false;
    const auto swap = [this](Address slot, Address expected, auto replacement) {
        auto& method = table_[slot / sizeof(Address) + 1];
        if (method != image_ + expected) return false;
        method = reinterpret_cast<Address>(replacement);
        return true;
    };
    if (!swap(0x1A0, update, on_update) || !swap(0x1AC, finish_with_argument, finished_with_argument)
        || !swap(0x1B0, finish, finished) || !swap(0x1B4, death_with_argument, died_with_argument)
        || !swap(0x1B8, death, died) || !swap(0x1BC, restart, on_restart)
        || !swap(0x1C0, dispatch, on_dispatch)) return false;

    const auto button = get(scene + 0x1D0);
    if (get(button) != image_ + button_table || get(button + button_target) != scene
        || get(button + button_callback) != image_ + restart_requested
        || !pause_restart_.current() || !resume_countdown_.current() || !pause_exit_.current()) return false;
    resume_image_ = image_;
    restoration_pending_ = true;
    if (!pause_restart_.install() || !resume_countdown_.install() || !pause_exit_.install()) {
        clear();
        return false;
    }
    restart_button_ = button;
    *reinterpret_cast<Address*>(button + button_callback) = reinterpret_cast<Address>(on_restart_requested);
    reinterpret_cast<SceneMethod>(image_ + 0x38310)(scene);
    scene_ = scene;
    saved_pause_ = get<uint8_t>(scene_ + pause_field);
    saved_menu_ = get<uint8_t>(scene_ + menu_field);
    const auto table = reinterpret_cast<Address>(table_.data() + 1);
    bound_ = this;
    set_extended_track_table(scene_, table, reinterpret_cast<Address>(on_restart_requested));
    *reinterpret_cast<Address*>(scene_) = table;
    return true;
}

vmod_status RoundControl::set(Address scene, uint32_t flags, bool simulation_hold) noexcept {
    if (!flags && !simulation_hold) {
        return clear() ? VMOD_OK : VMOD_START_FAILED;
    }
    synchronize(scene);
    if (!scene_ && restoration_pending_) return VMOD_START_FAILED;
    if (!scene_ && !attach(scene)) return VMOD_NOT_SUPPORTED;
    if (get(scene_) != reinterpret_cast<Address>(table_.data() + 1)) return VMOD_DUPLICATE;
    const auto previous_flags = flags_;
    const bool releasing_hold = (previous_flags & VMOD_SCENE_HOLD) && !(flags & VMOD_SCENE_HOLD);
    flags_ = flags;
    simulation_hold_ = simulation_hold;
    if (releasing_hold && (previous_flags & VMOD_SCENE_LOCK_RESTART)) set_byte(scene_, pause_field, 0);
    if ((previous_flags & VMOD_SCENE_LOCK_RESTART) && !(flags & VMOD_SCENE_LOCK_RESTART))
        set_byte(scene_, pause_field, gameplay_pause_active(image_, scene_) ? 1 : 0);
    if (held()) hunter_timing_.reset();
    enforce_pause();
    return VMOD_OK;
}

bool RoundControl::clear() noexcept {
    const auto scene = std::exchange(scene_, 0);
    const auto flags = flags_;
    flags_ = terminal_ = elapsed_ = 0;
    simulation_hold_ = false;
    hunter_timing_.reset();
    if (scene) {
        if (get(restart_button_ + button_callback) == reinterpret_cast<Address>(on_restart_requested))
            *reinterpret_cast<Address*>(restart_button_ + button_callback) = image_ + restart_requested;
        restart_button_ = 0;
        if (get(scene) == reinterpret_cast<Address>(table_.data() + 1)) {
            if ((flags & (VMOD_SCENE_HOLD | VMOD_SCENE_LOCK_RESTART)) == (VMOD_SCENE_HOLD | VMOD_SCENE_LOCK_RESTART))
                set_byte(scene, pause_field, saved_pause_);
            set_byte(scene, menu_field, saved_menu_);
            *reinterpret_cast<Address*>(scene) = image_ + scene_table;
        }
        set_extended_track_table(0, 0);
        bound_ = nullptr;
    }
    if (restoration_pending_) {
        const auto pause_restored = pause_restart_.restore();
        const auto resume_restored = resume_countdown_.restore();
        const auto exit_restored = pause_exit_.restore();
        restoration_pending_ = !pause_restored || !resume_restored || !exit_restored;
    }
    if (scene) reinterpret_cast<SceneMethod>(image_ + 0x38300)(scene);
    return !restoration_pending_;
}

void RoundControl::synchronize(Address scene) noexcept {
    if ((scene_ && scene_ != scene) || (!scene_ && restoration_pending_)) clear();
}

void RoundControl::before_restart() noexcept {
    if (!scene_) return;
    actor_.clear_run_speed();
    terminal_ = elapsed_ = 0;
    hunter_timing_.reset();
    set_byte(scene_, menu_field, 0);
}

void RoundControl::after_restart() noexcept {
    if (!scene_) return;
    set_byte(scene_, pause_field, 1);
    reinterpret_cast<SceneArgument>(image_ + pause_button)(scene_, 0);
    enforce_pause();
}

void RoundControl::enforce_pause() const noexcept {
    set_byte(scene_, menu_field, 0);
    if ((flags_ & (VMOD_SCENE_HOLD | VMOD_SCENE_LOCK_RESTART)) == (VMOD_SCENE_HOLD | VMOD_SCENE_LOCK_RESTART))
        set_byte(scene_, pause_field, 1);
}

bool RoundControl::cancel_resume_countdown(Address counter) noexcept {
    if (!scene_ || get(counter) != image_ + resume_counter_table || get(counter + 0x110) != scene_) return false;
    const auto backdrop = get(counter + 0x114);
    const auto label = get(counter + 0x118);
    if (get(backdrop + 0xAC) != counter || get(label + 0xAC) != counter) return false;
    if (!get<uint8_t>(backdrop + visible_field) && !get<uint8_t>(label + visible_field)) return true;
    reinterpret_cast<SceneArgument>(image_ + 0x37AD0)(counter, image_ + resume_counter_tick);
    for (const auto node : {backdrop, label}) {
        reinterpret_cast<void (__thiscall*)(Address, uint32_t)>(get(get(node) + 0x68))(node, 0);
    }
    const auto view = context(image_);
    if (view.scene == scene_ && !view.pending && get<uint8_t>(scene_ + pause_field)
        && !get<uint8_t>(get(scene_ + pause_menu_field) + visible_field)) {
        const auto profile = reinterpret_cast<Address (__cdecl*)()>(image_ + 0x7B9D0)();
        if (get<uint8_t>(profile + 0xF3)) {
            const auto menu = get(scene_ + pause_menu_field);
            reinterpret_cast<void (__thiscall*)(Address, uint32_t)>(get(get(menu) + 0x68))(menu, 1);
        } else {
            reinterpret_cast<SceneArgument>(image_ + pause_button)(scene_, 0);
            const auto sound = reinterpret_cast<Address (__cdecl*)()>(image_ + 0xCE040)();
            reinterpret_cast<SceneMethod>(image_ + 0xCDF90)(sound);
        }
    }
    return true;
}

void __fastcall RoundControl::on_resume_countdown(Address counter, void*) noexcept {
    if (bound_ && (bound_->flags_ & VMOD_SCENE_LOCK_RESTART) && bound_->cancel_resume_countdown(counter)) return;
    reinterpret_cast<SceneMethod>(resume_image_ + resume_counter_start)(counter);
}

void RoundControl::update_scene(Address scene, float elapsed) noexcept {
    const auto native_pause = get<uint8_t>(scene + pause_field);
    const uint8_t simulation_pause = held() || (!(flags_ & VMOD_SCENE_LOCK_RESTART) && native_pause);
    if (simulation_pause != native_pause) set_byte(scene, pause_field, simulation_pause);
    reinterpret_cast<SceneUpdate>(image_ + update)(scene, elapsed);

    const auto view = context(image_);
    if (bound_ == this && scene_ == scene && view.scene == scene && !view.pending && simulation_pause != native_pause && get<uint8_t>(scene + pause_field) == simulation_pause) {
        set_byte(scene, pause_field, native_pause);
    }
}

vmod_status RoundControl::present_result(const Root& root, uint32_t state, uint32_t elapsed) noexcept {
    if (!scene_ || root.scene != scene_ || root.pending) return VMOD_NOT_FOUND;
    if (!held() || (flags_ & VMOD_SCENE_LOCK_RESTART) || (state != VMOD_SCENE_DEAD && state != VMOD_SCENE_FINISHED)) return VMOD_NOT_SUPPORTED;
    if (gameplay_pause_active(image_, scene_)) return VMOD_LIMIT;
    if (terminal_) return terminal_ == state ? VMOD_OK : VMOD_INVALID_ARGUMENT;
    terminal_ = state; elapsed_ = elapsed;
    *reinterpret_cast<uint32_t*>(scene_ + timer_field) = elapsed;
    reinterpret_cast<SceneUpdate>(image_ + (state == VMOD_SCENE_FINISHED ? finish : death))(scene_, 0.f);
    return VMOD_OK;
}

void RoundControl::observe_terminal(uint32_t state) noexcept {
    for (const auto selector : {finish_selector, death_selector})
        reinterpret_cast<SceneArgument>(image_ + unschedule)(scene_, image_ + selector);
    if (terminal_) return;
    actor_.clear_run_speed();
    elapsed_ = get<uint32_t>(scene_ + timer_field);
    terminal_ = state;
    hunter_timing_.reset();
}

bool RoundControl::can_advance_hunter(Address scene) const noexcept {
    if (bound_ != this || scene_ != scene || held() || terminal_ || !actor_.hunter_active()
        || get(scene) != reinterpret_cast<Address>(table_.data() + 1)) return false;
    const auto view = context(image_);
    return view.scene == scene && !view.pending;
}

void __fastcall RoundControl::on_update(Address scene, void*, float elapsed) noexcept {
    auto& owner = *bound_;
    if (owner.can_advance_hunter(scene)) {
        const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto steps = owner.hunter_timing_.advance(now);
        for (int index = 0; index < steps.count; ++index) {
            if (!owner.can_advance_hunter(scene)) break;
            owner.update_scene(scene, static_cast<float>(HunterRoundTiming::step_seconds));
            if (bound_ != &owner || owner.scene_ != scene) break;
            const auto view = context(owner.image_);
            if (view.scene != scene || view.pending) break;
            owner.actor_.update(scene, steps.first_time + index * HunterRoundTiming::step_seconds);
        }
        return;
    }
    owner.hunter_timing_.reset();
    owner.update_scene(scene, elapsed);
    const auto view = context(owner.image_);
    if (bound_ == &owner && owner.scene_ == scene && view.scene == scene && !view.pending)
        owner.actor_.update(scene);
}

void __fastcall RoundControl::on_restart(Address scene, void*) noexcept {
    const auto& owner = *bound_;
    if (!(owner.flags_ & VMOD_SCENE_LOCK_RESTART)) {
        const auto image = owner.image_;
        if (owner.prepare_restart_ && !owner.prepare_restart_(owner.restart_context_)) return;
        owner.actor_.clear_run_speed();
        reinterpret_cast<SceneMethod>(image + restart)(scene);
    }
}

void __fastcall RoundControl::on_restart_requested(Address scene, void*, Address argument) noexcept {
    const auto* owner = bound_;
    if (owner && owner->scene_ == scene && (owner->flags_ & VMOD_SCENE_LOCK_RESTART)) return;
    const auto image = owner ? owner->image_ : find_image().image;
    if (image) reinterpret_cast<SceneArgument>(image + restart_requested)(scene, argument);
}

void __fastcall RoundControl::on_pause_restart_requested(Address scene, void*, Address argument) noexcept {
    const auto* owner = bound_;
    if (owner && owner->scene_ == scene && (owner->flags_ & VMOD_SCENE_LOCK_RESTART)) {
        set_byte(scene, pause_field, owner->held() ? 1 : 0);
        set_byte(scene, menu_field, 0);
        return;
    }
    on_restart_requested(scene, nullptr, argument);
}

void __fastcall RoundControl::on_dispatch(Address scene, void*, Address argument) noexcept {
    const auto& owner = *bound_;
    if (!(owner.flags_ & VMOD_SCENE_LOCK_RESTART)) {
        reinterpret_cast<SceneArgument>(owner.image_ + dispatch)(scene, argument);
    }
}

void __fastcall RoundControl::on_pause_exit_requested(Address menu, void*) noexcept {
    if (bound_ && bound_->simulation_hold_ && return_to_main_menu(bound_->image_)) return;
    reinterpret_cast<SceneMethod>(resume_image_ + 0xA7160)(menu);
}

void __fastcall RoundControl::died(Address, void*, float) noexcept {
    bound_->observe_terminal(VMOD_SCENE_DEAD);
}

void __fastcall RoundControl::died_with_argument(Address, void*, Address) noexcept {
    bound_->observe_terminal(VMOD_SCENE_DEAD);
}

void __fastcall RoundControl::finished(Address, void*, float) noexcept {
    bound_->observe_terminal(VMOD_SCENE_FINISHED);
}

void __fastcall RoundControl::finished_with_argument(Address, void*, Address) noexcept {
    bound_->observe_terminal(VMOD_SCENE_FINISHED);
}

}