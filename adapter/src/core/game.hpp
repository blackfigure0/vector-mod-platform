#ifndef VECTOR_ADAPTER_GAME_HPP
#define VECTOR_ADAPTER_GAME_HPP

#include <vector/frame_channel.hpp>
#include "actors/game_pose_memory.hpp"

#include <array>
#include <cstdint>
#include <optional>

namespace vector_platform::game {

using Address = uintptr_t;
constexpr uint32_t frame_site = 0x22404;
constexpr uint32_t frame_original = 0x13B7C0;
constexpr uint32_t update_site = 0x22858;
constexpr uint32_t update_original = 0x223C0;

struct ImageSearch {
    Address image = 0;
    bool ambiguous = false;
};

[[nodiscard]] ImageSearch find_image() noexcept;
bool return_to_main_menu(Address image) noexcept;
bool read(Address address, void* data, size_t size) noexcept;

template<typename Value = Address>
[[nodiscard]] std::optional<Value> read_value(Address address) noexcept {
    Value value{};
    if (!read(address, &value, sizeof(value))) return std::nullopt;
    return value;
}

template<typename Value = Address>
Value get(Address address) noexcept {
    Value value{};
    return read(address, &value, sizeof(value)) ? value : Value{};
}

struct Root {
    Address director;
    Address root;
    Address pending;
    Address main_menu;
    Address options_menu;
    Address store_menu;
    Address scene;
    Address manager;
    Address main_game;
    bool menu_fading;
    bool menu_obscured;

    Address ready_main_menu() const noexcept { return menu_fading ? 0 : main_menu; }
};

Root context(Address image) noexcept;
bool track_selection_ready(Address image, const Root& view) noexcept;
unsigned debug_selection_screen(Address image, const Root& view) noexcept;
bool is_track_scene(Address image, Address scene) noexcept;
void set_extended_track_table(Address scene, Address table, Address restart_callback = 0) noexcept;
bool is_track_restart_callback(Address image, Address scene, Address callback) noexcept;
[[nodiscard]] Address selected_profile_entry(Address image) noexcept;
[[nodiscard]] Address local_player(Address image, const Root& view) noexcept;

class World final : public GameCommands {
public:
    explicit World(Address image) : image_(image) {}
    [[nodiscard]] std::optional<Snapshot> capture(uint64_t ticks) noexcept;
    Result execute(const Command& command) noexcept override;
    Result poll(const Command& command) noexcept override;
    [[nodiscard]] Address base() const noexcept { return image_; }
    void scene_restarted() noexcept { ++generation_; }

private:
    Address image_;
    PoseMemory pose_memory_;
    Address root_ = 0;
    Address scene_ = 0;
    Address manager_ = 0;
    uint64_t generation_ = 0;
    uint64_t sequence_ = 0;
    uint32_t polls_ = 0;
    Address command_root_ = 0;
    Address command_scene_ = 0;
    Address command_manager_ = 0;
    bool loading_ = false;
};

}

#endif