#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "hooks/call_site.hpp"
#include "core/bootstrap_attempt.hpp"
#include "core/game.hpp"
#include "gameplay/game_camera_view.hpp"
#include "ui/hunter/game_hunter_indicator.hpp"
#include "input/game_input.hpp"
#include "ui/game_menu.hpp"
#include <vmod/windows_text.hpp>
#include "ipc/update_channel.hpp"
#include "ui/game_population.hpp"
#include "gameplay/game_scene.hpp"
#include "ui/game_store_prices.hpp"
#include "gameplay/game_trick_access.hpp"
#include "gameplay/game_tweaks.hpp"
#include "actors/game_wardrobe.hpp"
#include "hooks/native_exception_chain.hpp"
#include "core/runtime_lifecycle.hpp"
#include "hooks/native_buffer_upload.hpp"
#include "hooks/native_music_player.hpp"
#include "hooks/thread_pause.hpp"
#include <vector/attachment.hpp>
#include <vector/camera_view_percent.hpp>
#include <vector/game_build.hpp>
#include <vector/windows_channel.hpp>
#include <vmod/modules.hpp>
#include <vmod/debug_session.hpp>
#include "diagnostics/frame_metrics.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <fstream>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>

extern "C" {
extern uintptr_t vector_frame_original;
extern uintptr_t vector_update_original;
extern uintptr_t vector_update_resume;
void vector_frame_hook();
void vector_update_hook();
}

namespace {
using namespace vector_platform;
using namespace vector_platform::game;

constexpr auto available = Capability::capture | Capability::restart | Capability::load_level
    | Capability::return_to_menu | Capability::select_location;
std::atomic<BootstrapReport*> startup_report = nullptr;
std::atomic_flag bootstrap_busy = ATOMIC_FLAG_INIT;

void report_phase(BootstrapReport& report, BootstrapPhase phase) noexcept {
    InterlockedExchange(&report.phase, static_cast<long>(phase));
}

void debug_log(std::string_view text) {
    static vmod::DebugSession debug("runtime");
    if (debug.enabled()) debug.emit("message", {{"text", text}});
    auto message = std::string(text);
    run_on_native_stack([](void* context) noexcept {
        OutputDebugStringA(static_cast<const std::string*>(context)->c_str());
        return true;
    }, &message);
}

uint64_t clock_ticks() noexcept {
    LARGE_INTEGER ticks{};
    return QueryPerformanceCounter(&ticks) ? static_cast<uint64_t>(ticks.QuadPart) : 0;
}

void message(HWND window, std::string_view title, std::string_view content) {
    const auto body = vmod::windows::utf16(content);
    const auto heading = vmod::windows::utf16(title);
    if (!body || !heading) throw std::invalid_argument("Invalid UTF-8 message");
    MessageBoxW(window, body->c_str(), heading->c_str(), MB_OK);
}

std::wstring environment(const wchar_t* name, const wchar_t* fallback = nullptr) {
    const auto size = GetEnvironmentVariableW(name, nullptr, 0);
    if (!size && fallback && GetLastError() == ERROR_ENVVAR_NOT_FOUND) return fallback;
    if (!size || size > 32767) {
        throw std::runtime_error("Missing adapter session configuration");
    }
    std::wstring text(size, L'\0');
    if (GetEnvironmentVariableW(name, text.data(), size) != size - 1) {
        throw std::runtime_error("Cannot read adapter session configuration");
    }
    text.pop_back();
    return text;
}

bool installed_infected_outfit() {
    std::ifstream archive("level_xml.dz", std::ios::binary);
    std::array<unsigned char, 9> header{};
    if (!archive.read(reinterpret_cast<char*>(header.data()), header.size())
        || std::memcmp(header.data(), "DTRZ", 4) != 0) return false;
    const auto members = static_cast<unsigned>(header[4]) | (static_cast<unsigned>(header[5]) << 8);
    std::array<char, 256> filename{};
    for (unsigned index = 0; index < members; ++index) {
        if (!archive.getline(filename.data(), filename.size(), '\0')) return false;
        if (std::string_view(filename.data()) == "infected.xml") return true;
    }
    return false;
}

class Adapter final {
public:
    Adapter(Address image, HWND window, std::wstring_view name, uint64_t session, std::string_view installation,
            bool camera_view_override)
        : window_(window), world_(image), scene_(world_, window), hunter_indicator_(image), trick_access_(image), menu_(image), input_(window),
          population_(image), store_prices_(image), wardrobe_(image), tweaks_(image, installation),
          prepared_(vmod::prepare_packages(environment(data_variable), environment(profile_variable),
              [this](auto id, auto operation, auto reason) { package_diagnostic(id, operation, reason); },
              environment(mods_variable, L""))),
          channel_(name, session, 0),
          capture_(image + frame_site, image + frame_original, reinterpret_cast<Address>(vector_frame_hook)),
          update_(image + update_site, image + update_original, reinterpret_cast<Address>(vector_update_hook)),
          camera_view_override_(camera_view_override) { start_frame_metrics(); }

    bool install_hooks() noexcept {
        const auto image = world_.base();
        if (!capture_.current() || !update_.current()) {
            return false;
        }
        vector_frame_original = image + frame_original;
        vector_update_original = image + update_original;
        vector_update_resume = image + update_site + game::ImagePatch::Call{}.size();
        if (!capture_.install()) {
            static_cast<void>(capture_.restore());
            return false;
        }
        if (!update_.install()) {
            static_cast<void>(update_.restore());
            static_cast<void>(capture_.restore());
            return false;
        }
        return true;
    }

    void attach_input() noexcept {
        input_.on_focus([](void* menu) noexcept { static_cast<Menu*>(menu)->cancel_automation(); }, &menu_);
        input_available_ = input_.attach();
    }

    void capture() noexcept {
        if (!ensure_runtime()) {
            return;
        }
        prepare_native_menu_reveal();
        const auto view = context(world_.base());
        tweaks_.before_draw(view);
        hunter_indicator_.before_draw(view);
        sampled_ = false;
        if (auto lock = channel_.try_lock(); auto* channel = lock.get()) {
            sampled_ = publish_current(*channel);
        }
        if (sampled_) {
            if (round_outfit_generation_ && round_outfit_generation_ != snapshot_.generation) restore_outfit();
            wardrobe_.frame(snapshot_.state == FrameState::playing);
        }
        if (sampled_ && frequency_ && snapshot_.generation == generation_ && generation_
            && (snapshot_.state == FrameState::playing || snapshot_.state == FrameState::dead || snapshot_.state == FrameState::paused)
            && runtime_->has_subscribers(VMOD_EVENT_SCENE_BEFORE_DRAW)) {
            scene_.capture(snapshot_, static_cast<double>(snapshot_.qpc_ticks) / static_cast<double>(frequency_));
            const FrameWorkScope metrics(FrameWork::callbacks);
            runtime_->publish({sizeof(vmod_event), VMOD_EVENT_SCENE_BEFORE_DRAW, generation_, ++event_sequence_});
        }
    }

    void update() noexcept {
        if (!ensure_runtime()) {
            return;
        }
        tweaks_.after_draw();
        hunter_indicator_.after_draw();
        const auto now = clock_ticks();
        bool detach = false;
        if (auto lock = channel_.try_lock(); auto* channel = lock.get()) {
            if (!channel->active || expire(*channel, now)) {
                detach = true;
            } else {
                channel->capabilities = available;
                if (!sampled_) {
                    publish_current(*channel);
                }
                frequency_ = channel->qpc_frequency;
                if (pump_.busy() || !scene_.busy()) pump_.frame(*channel, scene_);
            }
        }
        sampled_ = false;
        if (detach) {
            stop();
            return;
        }
        try {
            if (frequency_ && snapshot_.sequence) {
                scene_.capture(snapshot_, static_cast<double>(snapshot_.qpc_ticks) / static_cast<double>(frequency_));
            }
            if (!pump_.busy()) scene_.tick(snapshot_.generation);
            present();
        } catch (const std::exception& error) {
            OutputDebugStringA(error.what());
            if (auto* report = startup_report.load()) {
                InterlockedExchange(&report->menu_failed, 1);
            }
        }
    }

private:
    void prepare_native_menu_reveal() noexcept {
        const auto view = context(world_.base());
        if (!view.menu_fading || view.menu_obscured) return;
        const auto screen = view.options_menu ? vmod::MenuScreen::options
            : view.store_menu ? vmod::MenuScreen::store : vmod::MenuScreen::main;
        const auto surface = view.options_menu ? view.options_menu : view.store_menu ? view.store_menu : view.main_menu;
        if (!surface || menu_.matches(surface, screen, runtime_->button_revision(), runtime_->menu_revision())) return;
        if (!menu_.cover_native_reveal(view.root)) {
            OutputDebugStringA("Vector Platform: native menu reveal cover is unavailable");
            if (auto* report = startup_report.load()) InterlockedExchange(&report->menu_failed, 1);
        }
    }

    bool ensure_runtime() noexcept {
        return lifecycle_.ensure(GetCurrentThreadId(),
            [this]() noexcept { return start_runtime(); },
            [this]() noexcept { return release_resources(); });
    }

    void package_diagnostic(std::string_view id, std::string_view operation, std::string_view reason) {
        std::string warning(id.substr(0, 96));
        warning += ' ';
        warning += operation;
        warning += ' ';
        warning += reason.substr(0, 160);
        for (auto& character : warning) {
            if (static_cast<unsigned char>(character) < 32) character = ' ';
        }
        const auto debug = "Vector Platform: " + warning + '\n';
        if (runtime_) debug_log(debug);
        else OutputDebugStringA(debug.c_str());
        if (package_warnings_.size() + warning.size() + 2 <= 440) {
            if (!package_warnings_.empty()) package_warnings_ += "; ";
            package_warnings_ += warning;
        } else {
            ++omitted_package_warnings_;
        }
    }

    bool start_runtime() noexcept {
        try {
            if (auto* report = startup_report.load()) report_phase(*report, BootstrapPhase::starting_runtime);
            const bool infected_outfit = prepare_infected_outfit();
            runtime_.emplace(vmod::RuntimePresentation{
                .log = debug_log,
                .message = [window = window_](auto title, auto content) { message(window, title, content); },
                .button_limit = Menu::limit,
                .sample_input = [this](const auto& request, auto& sample) {
                    input_.sample(request, sample);
                    sample.playing = state_ == FrameState::playing;
                },
                .route_input = [this](auto mode, auto actions) { return input_.route(mode, actions); },
                .set_player_model = [this](const auto* model) { return set_personal_outfit(model); },
                .get_game_profile = [this](auto& profile) { return tweaks_.get_profile(profile); },
                .set_tweaks = [this](auto flags, auto profile) { return tweaks_.request(flags, profile); },
                .get_scene_frame = [this](auto& frame) { return scene_.read_frame(frame); },
                .get_scene_mesh = [this](auto revision, auto& mesh) { return scene_.read_mesh(revision, mesh); },
                .request_scene = [this](auto generation, auto kind, auto level, auto& token) {
                    const auto status = scene_.request(generation, kind, level, token);
                    if (status == VMOD_OK && (kind == VMOD_SCENE_LOAD || kind == VMOD_SCENE_RETURN)) restore_outfit();
                    return status;
                },
                .poll_scene = [this](auto token, auto& result) { return scene_.poll(token, result); },
                .set_scene_control = [this](auto generation, auto flags) {
                    const auto status = scene_.control(generation, flags);
                    if (!flags) restore_outfit();
                    return status;
                },
                .release_scene = [this] {
                    const auto status = scene_.release();
                    restore_outfit();
                    return status;
                },
                .draw_scene = [this](const auto* frame) { return scene_.draw(frame); },
                .get_scene_actor = [this](auto& actor) {
                    const auto status = scene_.read_actor(actor);
                    if (personal_outfit_) {
                        actor.body = personal_outfit_->body;
                        actor.layers = personal_outfit_->layers;
                    }
                    return status;
                },
                .scene_actor_action = [this](auto generation, auto action) {
                    if (action == VMOD_ACTOR_PREPARE_INFECTED_MODELS) {
                        if (!generation || generation != snapshot_.generation)
                            return static_cast<vmod_status>(VMOD_NOT_FOUND);
                        const auto status = wardrobe_.prepare_infected();
                        return status == VMOD_OK ? scene_.prepare_infected(generation) : status;
                    }
                    if (action == VMOD_ACTOR_ROUND_OUTFIT_READY)
                        return generation == snapshot_.generation ? wardrobe_.ready() : static_cast<vmod_status>(VMOD_NOT_FOUND);
                    if (action == VMOD_ACTOR_HUNTER_OUTFIT || action == VMOD_ACTOR_INFECTED_OUTFIT
                        || action == VMOD_ACTOR_RESTORE_OUTFIT) {
                        if (generation != snapshot_.generation) return static_cast<vmod_status>(VMOD_NOT_FOUND);
                        if (action == VMOD_ACTOR_RESTORE_OUTFIT) {
                            return restore_outfit();
                        }
                        const auto body = action == VMOD_ACTOR_INFECTED_OUTFIT ? VMOD_MODEL_INFECTED : VMOD_MODEL_HUNTER;
                        const vmod_player_model outfit{static_cast<uint32_t>(body), 0};
                        const auto status = wardrobe_.request(&outfit);
                        if (status == VMOD_OK) round_outfit_generation_ = generation;
                        return status;
                    }
                    return scene_.actor_action(generation, action);
                },
                .set_scene_camera = [this](auto generation, const auto* position) {
                    return scene_.set_camera(generation, position);
                },
                .menu_language = [this] { return menu_.language(); },
                .game_window = reinterpret_cast<uintptr_t>(window_),
                .set_population = [this](const auto* values) { return population_.set(values); },
                .set_store_prices = [this](bool enabled) {
                    free_store_items_ = enabled;
                    if (!enabled) store_prices_.clear();
                    return static_cast<vmod_status>(VMOD_OK);
                },
                .draw_remote_actors = [this](auto generation, auto actors) { return scene_.draw_remote(generation, actors); },
                .set_local_aim = [this](auto generation, float weight) { return scene_.set_local_aim(generation, weight); },
                .set_local_pose = [this](const auto* pose) { return scene_.set_local_pose(pose); },
                .draw_hunter_projectiles = [this](auto generation, auto shots) {
                    return scene_.draw_hunter_projectiles(generation, shots);
                },
                .draw_styled_scene = [this](const auto* frame, const auto* styles) {
                    return scene_.draw(frame, styles);
                },
                .get_menu_surface = [this](auto& surface) { return menu_.surface(surface); },
                .invoke_store_action = [this](auto action) { return menu_.store_action(action); },
                .set_hunter_effects = [this](auto generation, auto scope, auto effects) {
                    return scene_.set_hunter_effects(generation, scope, effects);
                },
                .draw_remote_actors_with_opacity = [this](auto generation, auto actors, float opacity) {
                    return scene_.draw_remote(generation, actors, opacity);
                },
                .draw_styled_scene_with_opacity = [this](const auto* frame, const auto* styles, auto phantom_polygons,
                                                       float opacity) {
                    const vmod_polygon_opacity group{0, phantom_polygons, opacity};
                    return scene_.draw(frame, styles, phantom_polygons ? std::span{&group, 1} : std::span<const vmod_polygon_opacity>{});
                },
                .set_local_run_speed = [this](auto generation, auto multiplier) {
                    return scene_.set_local_run_speed(generation, multiplier);
                },
                .get_scene_awards = [this](auto& awards) { return scene_.read_awards(awards); },
                .set_camera_view_percent = [image = world_.base()](int32_t percent) {
                    install_camera_view(image, percent);
                    return VMOD_OK;
                },
                .draw_remote_actors_with_opacities = [this](auto generation, auto actors, auto opacities) {
                    return scene_.draw_remote(generation, actors, 1.f, opacities);
                },
                .draw_styled_scene_with_polygon_opacities = [this](const auto* frame, const auto* styles, auto groups) {
                    return scene_.draw(frame, styles, groups);
                },
                .set_hunter_indicator_hidden = [this](bool hidden) {
                    hunter_indicator_.set_hidden(hidden);
                    return VMOD_OK;
                },
                .set_trick_access = [this](bool enabled) { return trick_access_.set_enabled(enabled); },
                .get_simulation_entity = [this](auto generation, auto index, auto& entity) {
                    return scene_.simulation_entity(generation, index, entity);
                },
                .set_simulation_scene = [this](const auto* frame) { return scene_.simulate(frame); },
                .get_simulation_runner = [this](auto generation, auto index, auto& runner) {
                    return scene_.simulation_runner(generation, index, runner);
                },
                .get_simulation_model_runner = [this](auto generation, auto entity, auto& runner) {
                    return scene_.simulation_model_runner(generation, entity, runner);
                },
                .get_simulation_model = [this](auto generation, auto index, auto& model, auto points) {
                    return scene_.simulation_model(generation, index, model, points);
                }},
                VMOD_CAP_GAME_UI | VMOD_CAP_OPTIONS_UI | VMOD_CAP_SAVE_SETTINGS | VMOD_CAP_PLAYER_MODEL
                    | VMOD_CAP_TWEAKS | VMOD_CAP_SKIP_INTRO | VMOD_CAP_GAMEPLAY_BUTTONS | VMOD_CAP_FAST_LOADING | VMOD_CAP_TUTORIAL_SUPPRESSION | VMOD_CAP_SCENE | VMOD_CAP_SCENE_ACTORS
                    | VMOD_CAP_MENU_PAGE | VMOD_CAP_GAME_WINDOW | VMOD_CAP_STORE_UI
                    | VMOD_CAP_POPULATION | VMOD_CAP_STORE_PRICES | VMOD_CAP_NATIVE_ACTORS | VMOD_CAP_SCENE_BEFORE_DRAW
                    | VMOD_CAP_HUNTER_PROJECTILES | VMOD_CAP_LOCAL_AIM | VMOD_CAP_LOCAL_POSE | VMOD_CAP_STYLED_HUD | VMOD_CAP_STYLED_MENU | VMOD_CAP_MENU_LAYOUT
                    | VMOD_CAP_HUNTER_EFFECTS | VMOD_CAP_SCENE_OPACITY | VMOD_CAP_SCENE_AWARDS | VMOD_CAP_PLAYER_OPACITY
                    | VMOD_CAP_TRICK_ACCESS | VMOD_CAP_HUNTER_INDICATOR | VMOD_CAP_MENU_EDIT_ON_CLICK | VMOD_CAP_ROUND_OUTFIT_READY | VMOD_CAP_NATIVE_PLANAR_ACTORS
                    | VMOD_CAP_SIMULATED_SCENE | VMOD_CAP_SIMULATED_RUNNERS | VMOD_CAP_SIMULATED_RESULT | VMOD_CAP_SIMULATED_EFFECTS | VMOD_CAP_SIMULATED_MODEL_RUNNERS | VMOD_CAP_SIMULATED_ACTOR_STATE | VMOD_CAP_SIMULATED_MODEL_POINTS | VMOD_CAP_PREDICTED_ITEM_EFFECTS
                    | (scene_.run_speed_available() ? VMOD_CAP_LOCAL_RUN_SPEED : 0)
                    | (infected_outfit ? VMOD_CAP_INFECTED_OUTFIT | VMOD_CAP_INFECTED_MODEL_PREPARE : 0)
                    | (camera_view_override_ ? 0 : VMOD_CAP_CAMERA_VIEW)
                    | (input_available_ ? VMOD_CAP_INPUT : 0));
            vmod::start_packages(*runtime_, std::move(prepared_),
                [this](auto id, auto operation, auto reason) { package_diagnostic(id, operation, reason); });
            if (auto* report = startup_report.load()) {
                if (omitted_package_warnings_) {
                    package_warnings_ += "; " + std::to_string(omitted_package_warnings_) + " more in debugger output";
                }
                std::strncpy(report->error, package_warnings_.c_str(), sizeof(report->error) - 1);
                report_phase(*report, BootstrapPhase::runtime_ready);
            }
            return true;
        } catch (const std::exception& error) {
            if (auto* report = startup_report.load()) {
                std::strncpy(report->error, error.what(), sizeof(report->error) - 1);
                InterlockedExchange(&report->phase, -1);
            }
            return false;
        }
    }

    bool prepare_infected_outfit() {
        if (installed_infected_outfit()) return true;
        const auto multiplayer = std::ranges::find_if(prepared_, [](const auto& mod) {
            return mod.configuration.id == "vector.multiplayer";
        });
        if (multiplayer == prepared_.end() || multiplayer->configuration.resources.empty()) return false;

        namespace fs = std::filesystem;
        std::error_code error;
        const auto resources = fs::canonical(multiplayer->configuration.resources, error);
        if (error) return false;
        const auto archive = fs::canonical(resources / "infection" / "infected.dz", error);
        if (error == std::errc::no_such_file_or_directory) return false;
        const auto relative = archive.lexically_relative(resources);
        if (!error && !relative.empty() && !relative.is_absolute() && *relative.begin() != ".."
            && fs::is_regular_file(archive, error) && game::mount_infected_outfit(world_.base(), archive)) {
            return true;
        }
        package_diagnostic(multiplayer->configuration.id, "load_infected_outfit",
                           "Cannot mount the Infection outfit archive");
        return false;
    }

    vmod_status set_personal_outfit(const vmod_player_model* model) noexcept {
        if (!round_outfit_generation_) {
            const auto status = wardrobe_.request(model);
            if (status != VMOD_OK) return status;
        }
        if (model) personal_outfit_ = *model;
        else personal_outfit_.reset();
        return VMOD_OK;
    }

    vmod_status restore_outfit() noexcept {
        if (!round_outfit_generation_) return VMOD_OK;
        const auto status = wardrobe_.request(personal_outfit_ ? &*personal_outfit_ : nullptr);
        if (status == VMOD_OK) round_outfit_generation_ = 0;
        return status;
    }

    bool publish_current(Channel& channel) noexcept {
        const auto snapshot = world_.capture(clock_ticks());
        if (!snapshot || !publish(channel, *snapshot)) return false;
        snapshot_ = *snapshot;
        return true;
    }

    void emit(uint32_t event) noexcept {
        runtime_->publish({sizeof(vmod_event), event, snapshot_.generation, ++event_sequence_});
    }

    void present() {
        const auto view = context(world_.base());
        const auto main_menu = view.ready_main_menu();
        if (auto* report = startup_report.load()) {
            InterlockedExchange(&report->scene, view.root != 0);
            InterlockedExchange(&report->menu, main_menu != 0);
        }
        const auto previous = state_;
        const bool new_world = generation_ != snapshot_.generation;
        const bool menu_entered = main_menu && main_menu != main_menu_;
        main_menu_ = main_menu;
        state_ = snapshot_.state;
        generation_ = snapshot_.generation;
        if (previous == FrameState::playing && new_world && state_ != FrameState::playing) {
            emit(VMOD_EVENT_LEVEL_UNLOADED);
        }
        if (state_ == FrameState::loading && previous != FrameState::loading) {
            emit(VMOD_EVENT_LEVEL_LOADING);
        } else if (state_ == FrameState::playing && (previous != FrameState::playing || new_world)) {
            emit(VMOD_EVENT_LEVEL_READY);
            emit(VMOD_EVENT_PLAYER_SPAWNED);
        } else if (state_ == FrameState::dead && previous != FrameState::dead) {
            emit(VMOD_EVENT_PLAYER_DIED);
        }
        begin_menu(view);
        if (free_store_items_) store_prices_.frame();
        else store_prices_.clear();
        population_.frame();
        if (menu_entered && generation_) {
            emit(VMOD_EVENT_MAIN_MENU_READY);
        }
        if (generation_) {
            const FrameWorkScope metrics(FrameWork::callbacks);
            emit(VMOD_EVENT_FRAME);
        }
        const bool available = main_menu && !view.menu_fading && !view.menu_obscured && !view.pending
            && !view.options_menu && !view.store_menu && !runtime_->menu_page() && !menu_.transitioning();
        menu_.update_phase(updates_.frame(window_, available, package_warnings_.empty()), GetTickCount64());
        finish_menu(context(world_.base()));
        if (generation_) {
            scene_.present(view);
        }
        if (auto* report = startup_report.load()) {
            InterlockedExchange(&report->menu_buttons, menu_screen_ == vmod::MenuScreen::main ? menu_.count() : 0);
            InterlockedExchange(&report->menu_committed, main_menu_ != 0);
        }
    }

    bool prepare_menu(const Root& view) {
        if (view.menu_obscured) {
            input_.menu_mode(false, false);
            runtime_->set_menu_available(false);
            menu_.cancel_transition();
            return false;
        }
        const auto screen = view.options_menu ? vmod::MenuScreen::options
            : view.store_menu ? vmod::MenuScreen::store : vmod::MenuScreen::main;
        const auto surface = view.options_menu ? view.options_menu : view.store_menu ? view.store_menu : view.main_menu;
        if (surface != menu_surface_ || screen != menu_screen_) {
            input_.menu_mode(false, false);
            runtime_->set_menu_available(false);
            menu_.clear();
            menu_surface_ = surface;
            menu_screen_ = screen;
        }
        runtime_->set_menu_available(surface != 0);
        return surface != 0;
    }

    uint32_t menu_actions_ = 0;
#ifdef VECTOR_PERSONAL_DEBUG
    uint64_t next_debug_selection_{};
    std::vector<SelectionCard> debug_selection_;
#endif

    void begin_menu(const Root& view) {
        const auto track_selection = track_selection_ready(world_.base(), view);
        input_.track_selection(track_selection);
#ifdef VECTOR_PERSONAL_DEBUG
        static const bool debug = GetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", nullptr, 0) != 0;
        if (debug) input_.native_selection(debug_selection_screen(world_.base(), view) != 0);
#endif
        if (input_.take_track_escape() && track_selection) {
            vmod_token token{};
            if (scene_.request(generation_, VMOD_SCENE_RETURN, {}, token) != VMOD_OK)
                OutputDebugStringA("Vector Platform: could not return from track selection\n");
        }
        if (!prepare_menu(view)) return;
        if (view.menu_fading) {
            input_.menu_mode(false, false);
            menu_.cancel_transition();
            return;
        }
        const auto dispatch_keys = [this] {
            while (const auto key = input_.next_menu_key()) {
                if (const auto click = menu_.key(key)) dispatch_menu_click(*click);
            }
        };
        if (menu_.editing()) dispatch_keys();
        const auto clicks = menu_.consume_click();
        if (clicks.edit) dispatch_menu_click(*clicks.edit);
        if (clicks.action) dispatch_menu_click(*clicks.action, clicks.edit.has_value());
        const auto actions = runtime_->menu_input();
        const auto pressed = actions & ~menu_actions_;
        menu_actions_ = actions;
        if (pressed & VMOD_INPUT_LEFT) {
            if (const auto click = menu_.key(0xf001)) dispatch_menu_click(*click);
        }
        if (pressed & VMOD_INPUT_RIGHT) {
            if (const auto click = menu_.key(0xf002)) dispatch_menu_click(*click);
        }
        dispatch_keys();
    }

    void finish_menu(const Root& view) {
        if (!prepare_menu(view)) {
#ifdef VECTOR_PERSONAL_DEBUG
            static const bool debug = GetEnvironmentVariableW(L"VECTOR_DEBUG_SESSION", nullptr, 0) != 0;
            if (debug && GetTickCount64() >= next_debug_selection_) {
                next_debug_selection_ = GetTickCount64() + 100;
                debug_selection_ = inspect_selection(world_.base(), view);
            }
            menu_.debug_frame(reinterpret_cast<uintptr_t>(window_), debug_selection_screen(world_.base(), view),
                              !view.pending && !view.menu_obscured, generation_, debug_selection_);
#endif
            return;
        }
        const auto buttons = runtime_->button_revision();
        const auto page = runtime_->menu_revision();
        if (menu_.transitioning() || !menu_.matches(menu_surface_, menu_screen_, buttons, page)) {
            menu_.synchronize(menu_surface_, menu_screen_, buttons, runtime_->buttons(menu_screen_), page, runtime_->menu_page());
        }
        input_.menu_mode(menu_.transitioning() || runtime_->menu_page().has_value(), menu_.editing());
#ifdef VECTOR_PERSONAL_DEBUG
        menu_.debug_frame(reinterpret_cast<uintptr_t>(window_), 0, true, generation_);
#endif
    }

    void dispatch_menu_click(const MenuClick& click, bool committed_edit = false) noexcept {
        if (click.update) updates_.click();
        else if (click.token) runtime_->activate(click.token);
        else runtime_->menu_action(click.action, click.text, committed_edit);
    }

    void stop() noexcept {
        lifecycle_.shutdown(GetCurrentThreadId(), [this]() noexcept { return release_resources(); });
    }

    bool release_resources() noexcept {
        hunter_indicator_.after_draw();
        input_.menu_mode(false, false);
        menu_.clear();
        if (runtime_ && !runtime_->shutdown()) return false;
        if (scene_.release() != VMOD_OK) return false;
        input_.stop();
        const auto tricks_stopped = trick_access_.set_enabled(false) == VMOD_OK;
        const auto tweaks_stopped = tweaks_.stop();
        const auto run_speed_stopped = scene_.restore_run_speed_hook();
        if (!wardrobe_.stop() || !tweaks_stopped || !run_speed_stopped || !tricks_stopped) {
            return false;
        }
        auto lock = channel_.try_lock();
        auto* channel = lock.get();
        if (!channel) {
            return false;
        }
        const bool update_restored = update_.restore();
        const bool capture_restored = capture_.restore();
        if (update_restored && capture_restored) {
            channel->capabilities = 0;
            return true;
        } else {
            OutputDebugStringA("Vector Platform: frame calls changed before shutdown");
            return false;
        }
    }

    RuntimeLifecycle lifecycle_;
    HWND window_;
    World world_;
    vector_platform::game::Scene scene_;
    HunterIndicator hunter_indicator_;
    TrickAccess trick_access_;
    UpdateChannel updates_;
    Menu menu_;
    Input input_;
    Population population_;
    StorePrices store_prices_;
    Wardrobe wardrobe_;
    std::optional<vmod_player_model> personal_outfit_;
    uint64_t round_outfit_generation_ = 0;
    Tweaks tweaks_;
    std::optional<vmod::Runtime> runtime_;
    std::string package_warnings_;
    unsigned omitted_package_warnings_ = 0;
    std::vector<vmod::PreparedMod> prepared_;
    WindowsChannel channel_;
    CommandPump pump_;
    CallSite capture_;
    CallSite update_;
    bool camera_view_override_;
    bool input_available_ = false;
    bool free_store_items_ = false;
    bool sampled_ = false;
    Snapshot snapshot_{};
    Address main_menu_ = 0;
    Address menu_surface_ = 0;
    vmod::MenuScreen menu_screen_ = vmod::MenuScreen::main;
    FrameState state_ = FrameState::unknown;
    uint64_t generation_ = 0;
    uint64_t event_sequence_ = 0;
    uint64_t frequency_ = 0;

};

std::atomic<Adapter*> adapter = nullptr;

void attach(HWND window, std::wstring_view token, BootstrapReport& report) {
    std::array<wchar_t, 32768> executable{};
    if (!GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()))) {
        throw std::runtime_error("Cannot identify the current Vector process");
    }
    report_phase(report, BootstrapPhase::verifying_installation);
    const auto installation = verify_game(executable.data());
    HMODULE module = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                            reinterpret_cast<LPCWSTR>(&attach), &module)) {
        throw std::runtime_error("Cannot retain the frame callback's owner");
    }
    const auto executable_base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    install_native_exception_chain_repair(executable_base);
    install_native_music_player_repair(executable_base);
    report_phase(report, BootstrapPhase::searching_image);
    const auto search = find_image();
    if (search.ambiguous) throw std::runtime_error("Multiple mapped Vector images match the required signatures");
    if (!search.image) {
        report_phase(report, BootstrapPhase::waiting_image);
        return;
    }
    const auto image = search.image;
    report_phase(report, BootstrapPhase::image_verified);
    report_phase(report, BootstrapPhase::preparing_adapter);
    const auto camera_option = environment(camera_view_percent_variable, L"");
    if (!camera_option.empty()) {
        const auto camera_percent = parse_camera_view_percent(camera_option);
        if (!camera_percent) throw std::runtime_error("Invalid camera view percentage in adapter session");
        install_camera_view(image, *camera_percent);
    }
    install_native_buffer_upload_repair(image);
    auto candidate = std::make_unique<Adapter>(image, window, channel_name(token), channel_session(token),
                                               installation_key(installation.image), !camera_option.empty());
    candidate->attach_input();
    bool installed = false;
    {
        const std::array sites{image + frame_site, image + update_site};
        ThreadPause pause(sites);
        installed = candidate->install_hooks();
        if (installed) {
            startup_report.store(&report);
            InterlockedExchange(&report.owner_thread, static_cast<LONG>(GetCurrentThreadId()));
            report_phase(report, BootstrapPhase::hooks_installed);
            adapter.store(candidate.release());
        }
    }
    if (!installed) {
        throw std::runtime_error("Vector's original frame calls changed or could not be patched");
    }
}

void attach_reported(HWND window) noexcept {
    BootstrapAttempt attempt(bootstrap_busy);
    if (!attempt || adapter.load()) return;
    try {
        const auto name = report_name(GetCurrentProcessId());
        const auto handle = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name.c_str());
        if (!handle) {
            return;
        }
        auto* report = static_cast<BootstrapReport*>(MapViewOfFile(handle, FILE_MAP_WRITE, 0, 0, sizeof(BootstrapReport)));
        CloseHandle(handle);
        if (!report) {
            return;
        }
        if (InterlockedCompareExchange(&report->phase, 0, 0) != static_cast<long>(BootstrapPhase::failed)) {
            try {
                report_phase(*report, BootstrapPhase::callback_entered);
                const auto token = environment(session_variable);
                if (token != std::wstring_view(report->token, 32)) {
                    throw std::runtime_error("The Vector process does not own this launch session");
                }
                attach(window, token, *report);
            } catch (const std::exception& error) {
                std::strncpy(report->error, error.what(), sizeof(report->error) - 1);
                InterlockedExchange(&report->phase, -1);
            }
        }
        if (startup_report.load() != report) {
            UnmapViewOfFile(report);
        }
    } catch (...) {
        OutputDebugStringA("Vector Platform: invalid bootstrap identity");
    }
}
}

extern "C" void __cdecl vector_capture_tick() noexcept {
    if (auto* report = startup_report.load()) {
        InterlockedIncrement(&report->captures);
    }
    if (auto* active = adapter.load()) {
        vector_platform::frame_metrics().begin();
        const vector_platform::FrameWorkScope metrics(vector_platform::FrameWork::capture);
        active->capture();
    }
}

extern "C" void __cdecl vector_update_tick() noexcept {
    if (auto* report = startup_report.load()) {
        InterlockedIncrement(&report->updates);
        InterlockedExchange(&report->frame_thread, static_cast<LONG>(GetCurrentThreadId()));
    }
    if (auto* active = adapter.load()) {
        const vector_platform::FrameWorkScope metrics(vector_platform::FrameWork::update);
        active->update();
    }
}

extern "C" __declspec(dllexport) LRESULT CALLBACK VectorAdapterHook(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION && lparam && !adapter.load()) {
        const auto* message = reinterpret_cast<const CWPSTRUCT*>(lparam);
        if (message->message == RegisterWindowMessageW(vector_platform::attach_message_name)
            && message->wParam == GetCurrentProcessId()) {
            attach_reported(message->hwnd);
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}