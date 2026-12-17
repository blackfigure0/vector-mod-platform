#ifndef VMOD_RUNTIME_HPP
#define VMOD_RUNTIME_HPP

#include <vmod/abi/v1.h>

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

namespace vmod {

using Settings = std::map<std::string, std::string, std::less<>>;
using PackageDiagnostic = std::function<void(std::string_view, std::string_view, std::string_view)>;

struct ModConfig {
    std::string id;
    std::filesystem::path resources;
    Settings settings;
    std::function<Settings(std::string_view)> save_settings = {};
};

struct RuntimePresentation {
    std::function<void(std::string_view)> log;
    std::function<void(std::string_view, std::string_view)> message;
    size_t button_limit = 256;
    std::function<void(const vmod_input_request&, vmod_input_sample&)> sample_input = {};
    std::function<vmod_status(uint32_t, uint32_t)> route_input = {};
    std::function<vmod_status(const vmod_player_model*)> set_player_model = {};
    std::function<vmod_status(vmod_game_profile&)> get_game_profile = {};
    std::function<vmod_status(uint32_t, std::string_view)> set_tweaks = {};
    std::function<vmod_status(vmod_scene_frame&)> get_scene_frame = {};
    std::function<vmod_status(uint32_t, vmod_scene_mesh&)> get_scene_mesh = {};
    std::function<vmod_status(uint64_t, uint32_t, std::string_view, vmod_token&)> request_scene = {};
    std::function<vmod_status(vmod_token, uint32_t&)> poll_scene = {};
    std::function<vmod_status(uint64_t, uint32_t)> set_scene_control = {};
    std::function<vmod_status()> release_scene = {};
    std::function<vmod_status(const vmod_scene_draw*)> draw_scene = {};
    std::function<vmod_status(vmod_scene_actor&)> get_scene_actor = {};
    std::function<vmod_status(uint64_t, uint32_t)> scene_actor_action = {};
    std::function<vmod_status(uint64_t, const double*)> set_scene_camera = {};
    std::function<std::array<char, 5>()> menu_language = {};
    uintptr_t game_window = 0;
    std::function<vmod_status(const vmod_population*)> set_population = {};
    std::function<vmod_status(bool)> set_store_prices = {};
    std::function<vmod_status(uint64_t, std::span<const vmod_remote_actor>)> draw_remote_actors = {};
    std::function<vmod_status(uint64_t, float)> set_local_aim = {};
    std::function<vmod_status(const vmod_local_pose*)> set_local_pose = {};
    std::function<vmod_status(uint64_t, std::span<const vmod_hunter_projectile>)> draw_hunter_projectiles = {};
    std::function<vmod_status(const vmod_scene_draw*, const vmod_draw_label_style*)> draw_styled_scene = {};
    std::function<vmod_status(vmod_menu_surface&)> get_menu_surface = {};
    std::function<vmod_status(uint32_t)> invoke_store_action = {};
    std::function<vmod_status(uint64_t, uint64_t, std::span<const vmod_hunter_effect>)> set_hunter_effects = {};
    std::function<vmod_status(uint64_t, std::span<const vmod_remote_actor>, float)> draw_remote_actors_with_opacity = {};
    std::function<vmod_status(const vmod_scene_draw*, const vmod_draw_label_style*, uint32_t, float)> draw_styled_scene_with_opacity = {};
    std::function<vmod_status(uint64_t, float)> set_local_run_speed = {};
    std::function<vmod_status(vmod_scene_awards&)> get_scene_awards = {};
    std::function<vmod_status(int32_t)> set_camera_view_percent = {};
    std::function<vmod_status(uint64_t, std::span<const vmod_remote_actor>, std::span<const float>)>
        draw_remote_actors_with_opacities = {};
    std::function<vmod_status(const vmod_scene_draw*, const vmod_draw_label_style*, std::span<const vmod_polygon_opacity>)>
        draw_styled_scene_with_polygon_opacities = {};
    std::function<vmod_status(bool)> set_hunter_indicator_hidden = {};
    std::function<vmod_status(bool)> set_trick_access = {};
    std::function<vmod_status(uint64_t, uint32_t, vmod_simulation_entity&)> get_simulation_entity = {};
    std::function<vmod_status(const vmod_simulation_scene*)> set_simulation_scene = {};
    std::function<vmod_status(uint64_t, uint32_t, vmod_simulation_runner&)> get_simulation_runner = {};
    std::function<vmod_status(uint64_t, uint32_t, uint32_t&)> get_simulation_model_runner = {};
    std::function<vmod_status(uint64_t, uint32_t, vmod_simulation_model&, std::span<vmod_simulation_point>)> get_simulation_model = {};
};

struct Button {
    vmod_token token;
    std::string label;
    uint32_t position = 1;
    std::string image;
    float image_width = 1, image_height = 1;
};

enum class MenuScreen : uint32_t { main, options, store };

struct MenuControl {
    uint32_t kind;
    uint32_t action;
    std::string text;
    float x;
    float y;
    float width;
    float height{};
    float font_size{};
    uint32_t artwork{};
    uint32_t flags{};
    uint32_t rgba{};
    std::string image;
    float image_width = 1, image_height = 1;
    bool operator==(const MenuControl&) const = default;
};

struct MenuPage {
    std::string title;
    std::vector<MenuControl> controls;
    vmod_menu_callback callback;
    void* userdata;
    uint32_t flags{};
    bool styled{};
    bool operator==(const MenuPage&) const = default;
};

class Runtime final {
public:
    explicit Runtime(RuntimePresentation presentation,
                     uint64_t capabilities = VMOD_CAP_LAUNCHER_UI | VMOD_CAP_ACTIONS);
    ~Runtime();
    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    vmod_status start(ModConfig config, vmod_start_fn start, vmod_stop_fn stop);
    vmod_status stop(std::string_view id) noexcept;
    bool shutdown() noexcept;
    void publish(const vmod_event& event) noexcept;
    [[nodiscard]] bool has_subscribers(uint32_t event) const noexcept;
    void activate(vmod_token token) noexcept;
    void invoke_key(uint32_t key) noexcept;
    [[nodiscard]] uint32_t menu_input() const noexcept { return menu_input_actions_; }
    [[nodiscard]] std::vector<Button> buttons(bool options = false) const;
    [[nodiscard]] std::vector<Button> buttons(MenuScreen screen) const;
    [[nodiscard]] uint64_t button_revision() const noexcept { return button_revision_; }
    void set_menu_available(bool available) noexcept;
    void menu_action(uint32_t action, std::string_view text = {}, bool committed_edit = false) noexcept;
    [[nodiscard]] const std::optional<MenuPage>& menu_page() const noexcept { return menu_page_; }
    [[nodiscard]] uint64_t menu_revision() const noexcept { return menu_revision_; }

private:
    struct Mod;
    enum class DrawKind { plain, styled, composited, grouped };
    enum class RemoteActorDrawKind { plain, composited, individual };
    struct Entry {
        Mod* owner = nullptr;
        vmod_token token = 0;
        uint32_t kind = 0;
        uint32_t value = 0;
        std::string id;
        std::string label;
        uint32_t position = 1;
        std::string image;
        float image_width = 1, image_height = 1;
        vmod_callback callback = nullptr;
        vmod_event_callback event_callback = nullptr;
        void* userdata = nullptr;
    };

    [[nodiscard]] bool owner_thread() const noexcept;
    vmod_status add(Entry entry, vmod_token* token);
    void erase(Entry& entry) noexcept;
    void invoke(Entry& entry, const vmod_event* event = nullptr) noexcept;
    void close_menu_page() noexcept;
    void remove_registrations(Mod& mod) noexcept;
    void release_tweaks(Mod& mod) noexcept;
    vmod_status release_presentation(Mod& mod, bool report_failure) noexcept;
    vmod_status clear_scene_draw();
    vmod_status clear_remote_actors();
    void diagnose(const Mod& mod, std::string_view operation, vmod_status status,
                  std::string_view reason, uint64_t identity = 0) const noexcept;
    uint32_t effective_tweaks(uint32_t flags) const noexcept;
    vmod_status apply_tweaks() noexcept;

    RuntimePresentation presentation_;
    uint64_t capabilities_;
    uint64_t button_revision_ = 0;
    std::array<size_t, 3> button_counts_{};
    Mod* menu_owner_ = nullptr;
    Mod* population_owner_ = nullptr;
    Mod* store_prices_owner_ = nullptr;
    Mod* remote_actors_owner_ = nullptr;
    RemoteActorDrawKind remote_actors_kind_ = RemoteActorDrawKind::plain;
    Mod* hunter_projectiles_owner_ = nullptr;
    Mod* hunter_effects_owner_ = nullptr;
    Mod* run_speed_owner_ = nullptr;
    Mod* camera_view_owner_ = nullptr;
    Mod* hunter_indicator_owner_ = nullptr;
    Mod* trick_access_owner_ = nullptr;
    std::optional<MenuPage> menu_page_;
    uint64_t menu_revision_ = 0;
    bool menu_available_ = false;
    Mod* input_owner_ = nullptr;
    Mod* menu_input_owner_ = nullptr;
    uint32_t menu_input_actions_ = 0;
    uint32_t next_artwork_ = VMOD_MENU_ART_RESOURCE;
    Mod* player_model_owner_ = nullptr;
    Mod* tweaks_owner_ = nullptr;
    uint32_t tweak_flags_ = 0;
    bool tweaks_pending_ = false;
    Mod* scene_owner_ = nullptr;
    Mod* simulation_owner_ = nullptr;
    Mod* draw_owner_ = nullptr;
    DrawKind draw_kind_ = DrawKind::plain;
    uint32_t input_mode_ = VMOD_INPUT_PASS;
    uint32_t input_actions_ = 0;
    std::thread::id thread_ = std::this_thread::get_id();
    std::vector<std::unique_ptr<Mod>> mods_;
    static constexpr size_t registration_limit = 256;
    std::array<Entry, registration_limit> entries_{};
    std::array<std::array<uint64_t, (registration_limit + 63) / 64>, VMOD_EVENT_SCENE_BEFORE_DRAW + 1> subscriptions_{};
    std::array<size_t, VMOD_EVENT_SCENE_BEFORE_DRAW + 1> subscription_counts_{};
    vmod_token next_token_ = 1;
    uint64_t last_sequence_ = 0;
    uint64_t generation_ = 0;
    uint32_t dispatch_depth_ = 0;
    bool closed_ = false;
};

}

#endif