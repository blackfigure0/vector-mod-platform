#pragma once

#include "core/game.hpp"

#include <vmod/abi/v1.h>

#include <chrono>
#include <filesystem>
#include <memory>

namespace vector_platform::game {

Address construct_player_model(Address image, Address actor, Address parent, uint32_t color,
                               const vmod_player_model& model);
bool mount_infected_outfit(Address image, const std::filesystem::path& archive);

class Wardrobe final {
public:
    explicit Wardrobe(Address image) noexcept;
    ~Wardrobe();
    Wardrobe(const Wardrobe&) = delete;
    Wardrobe& operator=(const Wardrobe&) = delete;

    vmod_status request(const vmod_player_model* model) noexcept;
    vmod_status ready() const noexcept;
    vmod_status prepare_infected() noexcept;
    void frame(bool playing) noexcept;
    bool stop() noexcept;

private:
    struct Player {
        Address root;
        Address scene;
        Address manager;
        Address actor;
        Address object;
        bool operator==(const Player&) const = default;
    };

    void update(bool playing);
    void defer(const char* diagnostic) noexcept;
    void clear() noexcept;

    struct Storage;
    Address image_;
    std::unique_ptr<Storage> storage_;
    Player player_{};
    std::optional<vmod_player_model> requested_;
    std::optional<vmod_player_model> active_;
    Address retained_original_model_ = 0;
    std::chrono::steady_clock::time_point retry_at_{};
};

}