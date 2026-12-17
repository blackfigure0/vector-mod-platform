#include "game_hunter_effects.hpp"

#include <algorithm>
#include <cstdio>
#include <chrono>
#include <utility>

namespace vector_platform::game {
namespace {

struct Point { float x; float y; };
using GetCache = Address (__cdecl*)();
using LoadAtlas = void (__thiscall*)(Address, const char*);
using GetFrame = Address (__thiscall*)(Address, const char*);
using CreateSprite = Address (__cdecl*)(Address);
using Position = void (__thiscall*)(Address, const Point*);
using Method = void (__thiscall*)(Address);
using Add = void (__thiscall*)(Address, Address, int);
using Remove = void (__thiscall*)(Address, bool);

template<class Function>
Function method(Address node, Address offset) noexcept {
    return reinterpret_cast<Function>(get(get(node) + offset));
}

void visibility(Address sprite, bool visible) noexcept {
    *reinterpret_cast<uint8_t*>(sprite + 0xD3) = static_cast<uint8_t>(visible);
}

}

void HunterEffects::synchronize(const Root& root, uint64_t generation) noexcept {
    if (generation_ && (generation != generation_ || scene_ != root.scene || root.pending)) clear();
}

void HunterEffects::hide(Slot& slot) noexcept {
    if (const auto sprite = std::exchange(slot.visible, 0)) visibility(sprite, false);
}

void HunterEffects::clear() noexcept {
    for (auto& slot : slots_) {
        for (const auto sprite : slot.sprites) {
            if (!sprite) continue;
            if (get(sprite + 0xAC)) reinterpret_cast<Remove>(image_ + 0x372D0)(sprite, true);
            reinterpret_cast<Method>(image_ + 0x38300)(sprite);
        }
        slot = {};
    }
    clear_electricity();
    if (const auto parent = std::exchange(parent_, 0)) reinterpret_cast<Method>(image_ + 0x38300)(parent);
    scene_ = generation_ = 0;
}

bool HunterEffects::bind(const Root& root, uint64_t generation, float height) noexcept {
    synchronize(root, generation);
    const auto player = local_player(image_, root);
    const auto model = get(player + 8);
    const auto parent = get(model + 0xAC);
    if (root.pending || !player || !model || !parent || get(model + 0xB9C) != player || height < 100) return false;
    if (parent_ && parent_ != parent) clear();
    scene_ = root.scene;
    if (!parent_) {
        reinterpret_cast<Method>(image_ + 0x38310)(parent);
        parent_ = parent;
    }
    generation_ = generation;
    return true;
}

void HunterEffects::release_electric_slot(ElectricSlot& slot) noexcept {
    for (const auto node : slot.nodes) {
        if (!node) continue;
        if (get(node + 0xAC)) reinterpret_cast<Remove>(image_ + 0x372D0)(node, true);
        reinterpret_cast<Method>(image_ + 0x38300)(node);
    }
    slot = {};
}

void HunterEffects::clear_electricity() noexcept {
    for (auto& slot : electric_slots_) release_electric_slot(slot);
    const auto release = [this](auto& frames) {
        for (auto& graphic : frames) {
            if (graphic) reinterpret_cast<Method>(image_ + 0x38300)(std::exchange(graphic, 0));
        }
    };
    release(hand_frames_);
    release(catch_frames_);
    electric_scope_ = 0;
    electric_ready_ = false;
    audio_ = 0;
    sounds_ = {};
    next_sound_ = 0;
}

void HunterEffects::release_electricity() noexcept {
    clear_electricity();
    const auto projectiles_empty = std::ranges::all_of(slots_, [](const auto& slot) {
        return std::ranges::all_of(slot.sprites, [](Address sprite) { return !sprite; });
    });
    if (projectiles_empty) clear();
}

bool HunterEffects::prepare_electricity() noexcept {
    if (electric_ready_) return true;
    constexpr std::array<uint8_t, 5> protected_entry{0x55, 0x8B, 0xEC, 0x6A, 0xFF};
    constexpr std::array<uint8_t, 8> display_entry{0x55, 0x8B, 0xEC, 0x56, 0x57, 0x8B, 0x7D, 0x08};
    for (const auto offset : {0x40BB0, 0x40060, 0x40C30, 0x3BF00, 0xCE040, 0xCDA50, 0xCDDC0}) {
        if (get<std::array<uint8_t, 5>>(image_ + offset) != protected_entry) return false;
    }
    if (get<std::array<uint8_t, 8>>(image_ + 0x3CA50) != display_entry
        || get<uint16_t>(image_ + 0x1F0BD0) != 0x25FF || get<uint16_t>(image_ + 0x1F0B60) != 0x25FF) return false;
    const auto cache = reinterpret_cast<GetCache>(image_ + 0x40BB0)();
    if (!cache) return false;
    const auto load = [this, cache](auto& frames, const char* atlas, const char* prefix) {
        reinterpret_cast<LoadAtlas>(image_ + 0x40060)(cache, atlas);
        for (std::size_t index = 0; index < frames.size(); ++index) {
            if (frames[index]) continue;
            char name[48]{};
            std::snprintf(name, sizeof(name), "%s_%u.png", prefix, static_cast<unsigned>(index + 1));
            frames[index] = reinterpret_cast<GetFrame>(image_ + 0x40C30)(cache, name);
            if (!frames[index]) return false;
            reinterpret_cast<Method>(image_ + 0x38310)(frames[index]);
        }
        return true;
    };
    if (!load(hand_frames_, "lightning_hands.plist", "lightning_hands")
        || !load(catch_frames_, "lightning_paraliz_v2.plist", "lightning_paraliz_v2")) return false;
    audio_ = reinterpret_cast<GetCache>(image_ + 0xCE040)();
    if (!audio_) return false;
    using Preload = void (__thiscall*)(Address, const char*);
    reinterpret_cast<Preload>(image_ + 0xCDDC0)(audio_, "enemy_charge.wav");
    reinterpret_cast<Preload>(image_ + 0xCDDC0)(audio_, "enemy_discharge.wav");
    electric_ready_ = true;
    return true;
}

void HunterEffects::sound(const vmod_scene_frame& frame, const vmod_hunter_effect& effect) noexcept {
    const SoundEvent event{electric_scope_, effect.actor, effect.epoch, effect.event, effect.kind};
    if (std::ranges::find(sounds_, event) != sounds_.end()) return;
    sounds_[next_sound_++ % sounds_.size()] = event;
    if (!(effect.flags & VMOD_HUNTER_EFFECT_SOUND) || effect.age > .25f) return;
    const auto gain = hunter_sound_gain(frame, effect.origin);
    if (get<uint8_t>(image_ + 0x2E3364)) return;
    using GlobalVolume = int (__cdecl*)(int);
    const auto volume = reinterpret_cast<GlobalVolume>(image_ + 0x1F0B60)(0);
    if (gain <= 0 || volume <= 0) return;
    const auto now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    const auto charge = effect.kind == VMOD_HUNTER_CHARGE;
    if (!sound_budget_.reserve(now, charge ? 17661. / 22050. : 16461. / 22050.)) return;
    using Play = int (__thiscall*)(Address, const char*, bool);
    const auto voice = reinterpret_cast<Play>(image_ + 0xCDA50)(audio_,
        charge ? "enemy_charge.wav" : "enemy_discharge.wav", false);
    if (voice < 0) return;
    using VoiceVolume = int (__cdecl*)(int, int, int);
    reinterpret_cast<VoiceVolume>(image_ + 0x1F0BD0)(voice, 3, static_cast<int>(volume * gain));
}

vmod_status HunterEffects::electricity(const Root& root, const vmod_scene_frame& frame, uint64_t scope,
                                      std::span<const vmod_hunter_effect> effects) noexcept {
    if (!bind(root, frame.generation, frame.design[1])) return VMOD_NOT_FOUND;
    if (electric_scope_ != scope) {
        clear_electricity();
        electric_scope_ = scope;
    }
    if (!prepare_electricity()) return VMOD_NOT_SUPPORTED;
    for (auto& slot : electric_slots_) slot.used = false;
    for (const auto& effect : effects) {
        if (effect.kind == VMOD_HUNTER_CATCH && effect.age >= .96f) continue;
        auto slot = std::ranges::find_if(electric_slots_, [&](const auto& item) {
            return item.actor == effect.actor && item.epoch == effect.epoch && item.kind == effect.kind;
        });
        if (slot == electric_slots_.end()) slot = std::ranges::find_if(electric_slots_, [&](const auto& item) {
            return !item.used && !std::ranges::any_of(effects, [&](const auto& pending) {
                return pending.actor == item.actor && pending.epoch == item.epoch && pending.kind == item.kind;
            });
        });
        if (slot == electric_slots_.end()) return VMOD_LIMIT;
        if (slot->actor != effect.actor || slot->epoch != effect.epoch || slot->kind != effect.kind) {
            for (const auto node : slot->nodes) if (node) visibility(node, false);
        }
        slot->actor = effect.actor;
        slot->epoch = effect.epoch;
        slot->event = effect.event;
        slot->kind = effect.kind;
        slot->used = true;
        const auto charge = effect.kind == VMOD_HUNTER_CHARGE;
        const auto graphic = charge ? hand_frames_[hunter_effect_frame(effect.kind, effect.age)]
                                    : catch_frames_[hunter_effect_frame(effect.kind, effect.age)];
        for (std::size_t index = 0; index < slot->nodes.size(); ++index) {
            auto& node = slot->nodes[index];
            if (charge && index >= 2) { if (node) visibility(node, false); continue; }
            if (!node) {
                node = reinterpret_cast<CreateSprite>(image_ + 0x3BF00)(graphic);
                if (!node) return VMOD_NOT_SUPPORTED;
                reinterpret_cast<Method>(image_ + 0x38310)(node);
                reinterpret_cast<Add>(image_ + 0x364F0)(parent_, node, charge ? 400 : 300);
            } else {
                using Display = void (__thiscall*)(Address, Address);
                reinterpret_cast<Display>(image_ + 0x3CA50)(node, graphic);
            }
            const auto rotation = charge ? 0.f : static_cast<float>((effect.event * 1664525u
                + effect.actor * 1013904223u + static_cast<uint32_t>(index) * 2246822519u) % 360);
            using Rotation = void (__thiscall*)(Address, float);
            method<Rotation>(node, 0x70)(node, rotation);
            const Point position{effect.points[index][0], frame.design[1] - effect.points[index][1]};
            method<Position>(node, 0x3C)(node, &position);
            visibility(node, true);
        }
        sound(frame, effect);
    }
    for (auto& slot : electric_slots_) {
        if (!slot.used) for (const auto node : slot.nodes) if (node) visibility(node, false);
    }
    return VMOD_OK;
}

Address HunterEffects::sprite(Slot& slot, uint32_t frame, int order) noexcept {
    if (slot.sprites[frame]) return slot.sprites[frame];
    const auto cache = reinterpret_cast<GetCache>(image_ + 0x40BB0)();
    if (!cache) return 0;
    if (!loaded_) {
        reinterpret_cast<LoadAtlas>(image_ + 0x40060)(cache, "lightning_hands.plist");
        loaded_ = true;
    }
    char name[32]{};
    if (std::snprintf(name, sizeof(name), "lightning_hands_%u.png", frame + 1) <= 0) return 0;
    const auto graphic = reinterpret_cast<GetFrame>(image_ + 0x40C30)(cache, name);
    if (!graphic) return 0;
    const auto node = reinterpret_cast<CreateSprite>(image_ + 0x3BF00)(graphic);
    if (!node) return 0;
    reinterpret_cast<Method>(image_ + 0x38310)(node);
    reinterpret_cast<Add>(image_ + 0x364F0)(parent_, node, order);
    slot.sprites[frame] = node;
    return node;
}

vmod_status HunterEffects::projectiles(const Root& root, uint64_t generation, float height,
                                       std::span<const vmod_hunter_projectile> projectiles) noexcept {
    synchronize(root, generation);
    if (projectiles.empty()) {
        for (auto& slot : slots_) hide(slot);
        return VMOD_OK;
    }
    if (!bind(root, generation, height)) { clear(); return VMOD_NOT_FOUND; }
    const auto model = get(local_player(image_, root) + 8);
    const auto order = std::min(get<int>(model + 0xA4), 100000) + 1;
    for (std::size_t index = 0; index < projectiles.size(); ++index) {
        auto& slot = slots_[index];
        const auto& shot = projectiles[index];
        const auto node = sprite(slot, shot.frame, order);
        if (!node) {
            for (auto& item : slots_) hide(item);
            return VMOD_NOT_SUPPORTED;
        }
        if (slot.visible != node) {
            hide(slot);
            slot.visible = node;
        }
        const Point position{shot.x, height - shot.y};
        method<Position>(node, 0x3C)(node, &position);
        visibility(node, true);
    }
    for (auto& slot : std::span(slots_).subspan(projectiles.size())) hide(slot);
    return VMOD_OK;
}

}