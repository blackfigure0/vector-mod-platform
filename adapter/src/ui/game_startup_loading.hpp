#ifndef VECTOR_ADAPTER_GAME_STARTUP_LOADING_HPP
#define VECTOR_ADAPTER_GAME_STARTUP_LOADING_HPP

#include "core/game.hpp"

namespace vector_platform::game {

class StartupLoading final {
public:
    explicit StartupLoading(Address image) noexcept : image_(image) {}
    [[nodiscard]] bool supported() const noexcept;
    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    void before_draw(const Root& view) noexcept;

private:
    [[nodiscard]] Address active_preloader(const Root& view) const noexcept;
    [[nodiscard]] bool resource_pending(Address preloader, uint32_t& loaded) const noexcept;
    void advance_resources(Address preloader, const Root& view) noexcept;
    void finish_loading_fade(Address preloader) const noexcept;
    void suspend() noexcept;

    Address image_;
    bool enabled_ = false;
    bool advancing_ = false;
    bool suspended_ = false;
};

}

#endif