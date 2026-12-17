#ifndef VMOD_ABI_V1_H
#define VMOD_ABI_V1_H

#include <stdint.h>
#include <vmod/abi/population.h>
#include <vmod/abi/scene.h>

#if defined(_WIN32)
#define VMOD_CALL __cdecl
#else
#define VMOD_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define VMOD_ABI_VERSION 1u

typedef int32_t vmod_status;
enum {
    VMOD_OK = 0,
    VMOD_INVALID_ARGUMENT = 1,
    VMOD_NOT_SUPPORTED = 2,
    VMOD_NOT_FOUND = 3,
    VMOD_LIMIT = 4,
    VMOD_DUPLICATE = 5,
    VMOD_STOPPED = 6,
    VMOD_BUFFER_TOO_SMALL = 7,
    VMOD_START_FAILED = 8
};

typedef struct vmod_event {
    uint32_t size;
    uint32_t kind;
    uint64_t generation;
    uint64_t sequence;
} vmod_event;

enum {
    VMOD_EVENT_LAUNCHER_READY = 1,
    VMOD_EVENT_MAIN_MENU_READY = 2,
    VMOD_EVENT_LEVEL_LOADING = 3,
    VMOD_EVENT_LEVEL_READY = 4,
    VMOD_EVENT_LEVEL_UNLOADED = 5,
    VMOD_EVENT_PLAYER_SPAWNED = 6,
    VMOD_EVENT_PLAYER_DIED = 7,
    VMOD_EVENT_FRAME = 8,
    VMOD_EVENT_SCENE_BEFORE_DRAW = 9
};
enum {
    VMOD_CAP_LAUNCHER_UI = 1,
    VMOD_CAP_GAME_UI = 2,
    VMOD_CAP_ACTIONS = 4,
    VMOD_CAP_INPUT = 8,
    VMOD_CAP_SAVE_SETTINGS = 16,
    VMOD_CAP_OPTIONS_UI = 32,
    VMOD_CAP_PLAYER_MODEL = 64,
    VMOD_CAP_TWEAKS = 128,
    VMOD_CAP_SCENE = 256,
    VMOD_CAP_SCENE_ACTORS = 512,
    VMOD_CAP_MENU_PAGE = 1024,
    VMOD_CAP_GAME_WINDOW = 2048,
    VMOD_CAP_STORE_UI = 4096,
    VMOD_CAP_POPULATION = 8192,
    VMOD_CAP_STORE_PRICES = 16384,
    VMOD_CAP_NATIVE_ACTORS = 32768,
    VMOD_CAP_HUNTER_PROJECTILES = 65536,
    VMOD_CAP_LOCAL_AIM = 131072,
    VMOD_CAP_STYLED_HUD = 262144,
    VMOD_CAP_STYLED_MENU = 524288,
    VMOD_CAP_HUNTER_EFFECTS = 33554432,
    VMOD_CAP_SKIP_INTRO = 134217728,
    VMOD_CAP_TUTORIAL_SUPPRESSION = 268435456,
    VMOD_CAP_MENU_LAYOUT = 536870912,
    VMOD_CAP_GAMEPLAY_BUTTONS = 1073741824
};

#define VMOD_CAP_FAST_LOADING (UINT64_C(1) << 31)
#define VMOD_CAP_LOCAL_RUN_SPEED (UINT64_C(1) << 34)
#define VMOD_CAP_INPUT_BINDINGS (UINT64_C(1) << 35)
#define VMOD_CAP_SCENE_OPACITY (UINT64_C(1) << 36)
#define VMOD_CAP_SCENE_BEFORE_DRAW (UINT64_C(1) << 38)
#define VMOD_CAP_SCENE_AWARDS (UINT64_C(1) << 39)
#define VMOD_CAP_INFECTED_OUTFIT (UINT64_C(1) << 40)
#define VMOD_CAP_CAMERA_VIEW (UINT64_C(1) << 41)
#define VMOD_CAP_PLAYER_OPACITY (UINT64_C(1) << 42)
#define VMOD_CAP_HUNTER_INDICATOR (UINT64_C(1) << 43)
#define VMOD_CAP_MENU_EDIT_ON_CLICK (UINT64_C(1) << 44)
#define VMOD_CAP_ROUND_OUTFIT_READY (UINT64_C(1) << 45)
#define VMOD_CAP_NATIVE_PLANAR_ACTORS (UINT64_C(1) << 46)
#define VMOD_CAP_TRICK_ACCESS (UINT64_C(1) << 47)
#define VMOD_CAP_INFECTED_MODEL_PREPARE (UINT64_C(1) << 48)
#define VMOD_CAP_SIMULATED_SCENE (UINT64_C(1) << 49)
#define VMOD_CAP_SIMULATED_RUNNERS (UINT64_C(1) << 50)
#define VMOD_CAP_SIMULATED_RESULT (UINT64_C(1) << 51)
#define VMOD_CAP_SIMULATED_EFFECTS (UINT64_C(1) << 52)
#define VMOD_CAP_SIMULATED_MODEL_RUNNERS (UINT64_C(1) << 53)
#define VMOD_CAP_SIMULATED_ACTOR_STATE (UINT64_C(1) << 54)
#define VMOD_CAP_SIMULATED_MODEL_POINTS (UINT64_C(1) << 55)
#define VMOD_CAP_PREDICTED_ITEM_EFFECTS (UINT64_C(1) << 56)

enum { VMOD_CAMERA_VIEW_MIN_PERCENT = 0, VMOD_CAMERA_VIEW_MAX_PERCENT = 30 };

enum { VMOD_BINDING_KEYBOARD = 0, VMOD_BINDING_CONTROLLER_COUNT = 4, VMOD_BINDING_LIMIT = 32 };

typedef struct vmod_input_binding {
    uint32_t device;
    uint32_t code;
} vmod_input_binding;

typedef struct vmod_action_binding {
    vmod_input_binding primary;
    vmod_input_binding alternate;
} vmod_action_binding;
#define VMOD_CAP_LOCAL_POSE (UINT64_C(1) << 37)

enum {
    VMOD_INPUT_PASS = 0, VMOD_INPUT_ALIASES = 1, VMOD_INPUT_CUSTOM = 2, VMOD_INPUT_CUSTOM_BACKGROUND = 3
};
enum {
    VMOD_INPUT_UP = 1, VMOD_INPUT_LEFT = 2, VMOD_INPUT_DOWN = 4, VMOD_INPUT_RIGHT = 8,
    VMOD_INPUT_SPRINT = 16, VMOD_INPUT_SHOOT = 32, VMOD_INPUT_CROUCH = 64, VMOD_INPUT_ALL_ACTIONS = 127
};

typedef struct vmod_input_request {
    uint32_t keyboard[8];
    uint32_t controllers;
} vmod_input_request;

typedef struct vmod_input_sample {
    uint32_t keyboard[8];
    uint32_t controllers[4];
    uint32_t focused;
    uint32_t playing;
    uint32_t focus_generation;
} vmod_input_sample;

enum {
    VMOD_MODEL_RUNNER = 0, VMOD_MODEL_HUNTER = 1, VMOD_MODEL_HELPER = 2, VMOD_MODEL_GIRL = 3,
    VMOD_MODEL_INFECTED = 4
};
enum {
    VMOD_MODEL_CAP = 4, VMOD_MODEL_SHIRT = 8, VMOD_MODEL_LAYER_2 = 16,
    VMOD_MODEL_SHORTS = 32, VMOD_MODEL_SCARF = 64, VMOD_MODEL_TAIL = 128
};

typedef struct vmod_player_model {
    uint32_t body;
    uint32_t layers;
} vmod_player_model;

enum {
    VMOD_TWEAK_BACKGROUND_PLAY = 1,
    VMOD_TWEAK_HIDE_TUTORIALS = 2,
    VMOD_TWEAK_SKIP_INTRO = 4,
    VMOD_TWEAK_HIDE_GAMEPLAY_BUTTONS = 16,
    VMOD_TWEAK_FAST_LOADING = 32
};

typedef struct vmod_game_profile {
    char installation[65];
    char file_id[11];
} vmod_game_profile;

typedef struct vmod_string {
    const char* data;
    uint32_t size;
} vmod_string;

typedef uint64_t vmod_token;
typedef void (VMOD_CALL *vmod_event_callback)(void*, const vmod_event*);
typedef void (VMOD_CALL *vmod_callback)(void*);

enum {
    VMOD_MENU_LABEL = 0,
    VMOD_MENU_BUTTON = 1,
    VMOD_MENU_EDIT = 2
};

typedef struct vmod_menu_control {
    uint32_t kind;
    uint32_t action;
    vmod_string text;
    float x;
    float y;
    float width;
} vmod_menu_control;

typedef void (VMOD_CALL *vmod_menu_callback)(void*, uint32_t action, vmod_string text);

typedef struct vmod_menu_page {
    vmod_string title;
    const vmod_menu_control* controls;
    uint32_t count;
    vmod_menu_callback callback;
    void* userdata;
} vmod_menu_page;

enum {
    VMOD_MENU_ART_DEFAULT, VMOD_MENU_ART_NONE, VMOD_MENU_ART_ACTION, VMOD_MENU_ART_BACK,
    VMOD_MENU_ART_FORWARD, VMOD_MENU_ART_DROPDOWN, VMOD_MENU_ART_DROPDOWN_UP, VMOD_MENU_ART_DROPDOWN_DOWN,
    VMOD_MENU_ART_DROPDOWN_ROW, VMOD_MENU_ART_DROPDOWN_END, VMOD_MENU_ART_SHOP_GEAR,
    VMOD_MENU_ART_SHOP_GADGETS, VMOD_MENU_ART_SHOP_TRICKS, VMOD_MENU_ART_SHOP_CARD,
    VMOD_MENU_ART_SHOP_SELECTED, VMOD_MENU_ART_SHOP_EMPTY, VMOD_MENU_ART_SHOP_PRICE, VMOD_MENU_ART_SHOP_COIN,
    VMOD_MENU_ART_SHOP_BUY, VMOD_MENU_ART_SCROLL_LINE, VMOD_MENU_ART_SCROLL_THUMB,
    VMOD_MENU_ART_GEAR_CAP, VMOD_MENU_ART_GEAR_SHORTS, VMOD_MENU_ART_GEAR_SCARF,
    VMOD_MENU_ART_MODE_CLASSIC, VMOD_MENU_ART_MODE_HUNTER, VMOD_MENU_ART_MAIN_ACTION, VMOD_MENU_ART_PLAYERS, VMOD_MENU_ART_RESOURCE = 1024
};
enum { VMOD_MENU_LEGACY_FRAME = 1, VMOD_MENU_NO_BACK = 2, VMOD_MENU_NAVIGATE = 4, VMOD_MENU_CUSTOM_BACK = 8,
       VMOD_MENU_MAIN_BACKGROUND = 16, VMOD_MENU_COMMIT_EDIT_ON_CLICK = 32 };
enum { VMOD_MENU_PREVIOUS = 0xfffffff0u, VMOD_MENU_NEXT = 0xfffffff1u, VMOD_MENU_BACK = 0xfffffff2u };

enum { VMOD_MENU_PAGE_ID_SHIFT = 16 };
enum { VMOD_MENU_DISABLED = 1, VMOD_MENU_ALIGN_LEFT = 2, VMOD_MENU_ALIGN_RIGHT = 4, VMOD_MENU_PRIMARY = 8,
       VMOD_MENU_ACCEPTS_DRAFT = 16 };
enum { VMOD_MENU_SCREEN_NONE, VMOD_MENU_SCREEN_MAIN, VMOD_MENU_SCREEN_OPTIONS, VMOD_MENU_SCREEN_STORE };
enum { VMOD_STORE_BACK = 1, VMOD_STORE_GADGETS, VMOD_STORE_TRICKS };

typedef struct vmod_styled_menu_control {
    uint32_t kind, action;
    vmod_string text;
    float x, y, width, height, font_size;
    uint32_t artwork, flags, rgba;
} vmod_styled_menu_control;

typedef struct vmod_styled_menu_page {
    vmod_string title;
    const vmod_styled_menu_control* controls;
    uint32_t count;
    vmod_menu_callback callback;
    void* userdata;
    uint32_t flags;
} vmod_styled_menu_page;

typedef struct vmod_menu_surface {
    uint32_t screen;
    float width, height;
    uint32_t stars, coins, has_balance;
    uint32_t profile_slot;
} vmod_menu_surface;

typedef struct vmod_menu_artwork {
    vmod_string resource;
    float width, height;
} vmod_menu_artwork;

typedef struct vmod_menu_entry {
    uint32_t screen, position;
    vmod_string id, label;
    uint32_t artwork;
} vmod_menu_entry;

typedef struct vmod_api {
    uint32_t abi_version;
    uint32_t size;
    uint64_t capabilities;
    void* context;
    vmod_status (VMOD_CALL *log)(void*, vmod_string);
    vmod_status (VMOD_CALL *get_setting)(void*, vmod_string, char*, uint32_t, uint32_t*);
    vmod_status (VMOD_CALL *resource_path)(void*, vmod_string, char*, uint32_t, uint32_t*);
    vmod_status (VMOD_CALL *subscribe)(void*, uint32_t, vmod_event_callback, void*, vmod_token*);
    vmod_status (VMOD_CALL *add_button)(void*, vmod_string, vmod_string, vmod_callback, void*, vmod_token*);
    vmod_status (VMOD_CALL *register_action)(void*, vmod_string, uint32_t, vmod_callback, void*, vmod_token*);
    vmod_status (VMOD_CALL *remove)(void*, vmod_token);
    vmod_status (VMOD_CALL *show_message)(void*, vmod_string, vmod_string);

    vmod_status (VMOD_CALL *sample_input)(void*, const vmod_input_request*, vmod_input_sample*);
    vmod_status (VMOD_CALL *route_input)(void*, uint32_t mode, uint32_t actions);
    vmod_status (VMOD_CALL *routed_input)(void*, uint32_t* mode, uint32_t* actions);
    vmod_status (VMOD_CALL *save_settings)(void*, vmod_string json_object);
    vmod_status (VMOD_CALL *add_options_button)(void*, vmod_string, vmod_string, vmod_callback, void*, vmod_token*);

    vmod_status (VMOD_CALL *set_player_model)(void*, const vmod_player_model*);

    vmod_status (VMOD_CALL *get_game_profile)(void*, vmod_game_profile*);
    vmod_status (VMOD_CALL *set_tweaks)(void*, uint32_t flags, vmod_string reserved_profile);

    vmod_status (VMOD_CALL *get_scene_frame)(void*, vmod_scene_frame*);
    vmod_status (VMOD_CALL *get_scene_mesh)(void*, uint32_t revision, vmod_scene_mesh*);
    vmod_status (VMOD_CALL *request_scene)(void*, uint64_t generation, uint32_t kind,
                                          vmod_string level, vmod_token*);
    vmod_status (VMOD_CALL *poll_scene)(void*, vmod_token, uint32_t* result);
    vmod_status (VMOD_CALL *set_scene_control)(void*, uint64_t generation, uint32_t flags);

    vmod_status (VMOD_CALL *draw_scene)(void*, const vmod_scene_draw*);
    vmod_status (VMOD_CALL *get_scene_actor)(void*, vmod_scene_actor*);
    vmod_status (VMOD_CALL *scene_actor_action)(void*, uint64_t generation, uint32_t action);

    vmod_status (VMOD_CALL *set_scene_camera)(void*, uint64_t generation, const double* target_xyz);

    vmod_status (VMOD_CALL *show_menu_page)(void*, const vmod_menu_page*);

    vmod_status (VMOD_CALL *get_menu_language)(void*, char language[5]);

    vmod_status (VMOD_CALL *get_game_window)(void*, uintptr_t* window);
    vmod_status (VMOD_CALL *add_store_button)(void*, vmod_string, vmod_string, vmod_callback, void*, vmod_token*);

    vmod_status (VMOD_CALL *set_population)(void*, const vmod_population*);

    vmod_status (VMOD_CALL *set_store_prices)(void*, uint32_t free_items);

    vmod_status (VMOD_CALL *draw_remote_actors)(void*, uint64_t generation, const vmod_remote_actor*, uint32_t count);

    vmod_status (VMOD_CALL *set_local_aim)(void*, uint64_t generation, float weight);

    vmod_status (VMOD_CALL *draw_hunter_projectiles)(void*, uint64_t generation,
                                                   const vmod_hunter_projectile*, uint32_t count);

    vmod_status (VMOD_CALL *draw_styled_scene)(void*, const vmod_scene_draw*, const vmod_draw_label_style*);
    vmod_status (VMOD_CALL *show_styled_menu_page)(void*, const vmod_styled_menu_page*);
    vmod_status (VMOD_CALL *get_menu_surface)(void*, vmod_menu_surface*);
    vmod_status (VMOD_CALL *invoke_store_action)(void*, uint32_t action);
    vmod_status (VMOD_CALL *set_hunter_effects)(void*, uint64_t generation, uint64_t scope,
                                               const vmod_hunter_effect*, uint32_t count);
    vmod_status (VMOD_CALL *set_tutorial_suppression)(void*, uint32_t enabled);
    vmod_status (VMOD_CALL *register_menu_art)(void*, const vmod_menu_artwork*, uint32_t*);
    vmod_status (VMOD_CALL *add_menu_entry)(void*, const vmod_menu_entry*, vmod_callback, void*, vmod_token*);
    vmod_status (VMOD_CALL *set_menu_input)(void*, uint32_t actions);
    vmod_status (VMOD_CALL *publish_input_bindings)(void*, const vmod_action_binding*, uint32_t count);
    vmod_status (VMOD_CALL *read_input_bindings)(void*, vmod_string publisher, vmod_action_binding*, uint32_t count);
    vmod_status (VMOD_CALL *draw_remote_actors_with_opacity)(void*, uint64_t generation,
                                                             const vmod_remote_actor*, uint32_t count, float opacity);
    vmod_status (VMOD_CALL *draw_styled_scene_with_opacity)(void*, const vmod_scene_draw*,
        const vmod_draw_label_style*, uint32_t phantom_polygons, float opacity);
    vmod_status (VMOD_CALL *set_local_pose)(void*, const vmod_local_pose*);
    vmod_status (VMOD_CALL *set_local_run_speed)(void*, uint64_t generation, float multiplier);
    vmod_status (VMOD_CALL *get_scene_awards)(void*, vmod_scene_awards*);
    vmod_status (VMOD_CALL *set_camera_view_percent)(void*, int32_t percent);
    vmod_status (VMOD_CALL *draw_remote_actors_with_opacities)(void*, uint64_t generation,
        const vmod_remote_actor*, uint32_t count, const float* opacities);
    vmod_status (VMOD_CALL *draw_styled_scene_with_polygon_opacities)(void*, const vmod_scene_draw*,
        const vmod_draw_label_style*, const vmod_polygon_opacity*, uint32_t count);
    vmod_status (VMOD_CALL *set_hunter_indicator_hidden)(void*, uint32_t hidden);
    vmod_status (VMOD_CALL *set_trick_access)(void*, uint32_t enabled);
    vmod_status (VMOD_CALL *get_simulation_entity)(void*, uint64_t generation, uint32_t index, vmod_simulation_entity*);
    vmod_status (VMOD_CALL *set_simulation_scene)(void*, const vmod_simulation_scene*);
    vmod_status (VMOD_CALL *get_simulation_runner)(void*, uint64_t generation, uint32_t index, vmod_simulation_runner*);
    vmod_status (VMOD_CALL *get_simulation_model_runner)(void*, uint64_t generation, uint32_t entity, uint32_t* runner);
    vmod_status (VMOD_CALL *get_simulation_model)(void*, uint64_t generation, uint32_t index,
                                                vmod_simulation_model*, vmod_simulation_point*, uint32_t capacity);
} vmod_api;

typedef vmod_status (VMOD_CALL *vmod_start_fn)(const vmod_api*);
typedef void (VMOD_CALL *vmod_stop_fn)(void);

#ifdef __cplusplus
}
#endif

#endif