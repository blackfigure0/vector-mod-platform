#ifndef VMOD_ABI_SCENE_H
#define VMOD_ABI_SCENE_H

#include <stdint.h>
#include <stddef.h>

enum {
    VMOD_SCENE_UNKNOWN = 0, VMOD_SCENE_MENU = 1, VMOD_SCENE_LOADING = 2,
    VMOD_SCENE_PLAYING = 3, VMOD_SCENE_PAUSED = 4, VMOD_SCENE_DEAD = 5,
    VMOD_SCENE_FINISHED = 6
};
enum {
    VMOD_SCENE_RESTART = 1, VMOD_SCENE_LOAD = 2, VMOD_SCENE_RETURN = 3, VMOD_SCENE_SELECT_LOCATION = 4
};
enum {
    VMOD_SCENE_PENDING = 0, VMOD_SCENE_CALLED = 1, VMOD_SCENE_READY = 2,
    VMOD_SCENE_UNSUPPORTED = 3, VMOD_SCENE_STALE = 4, VMOD_SCENE_INVALID = 5,
    VMOD_SCENE_FAILED = 6, VMOD_SCENE_EXPIRED = 7
};
enum {
    VMOD_SCENE_LOCK_RESTART = 1, VMOD_SCENE_HOLD = 2
};
enum {
    VMOD_SCENE_POINTS = 128, VMOD_SCENE_PRIMITIVES = 1024, VMOD_DRAW_VERTICES = 16384,
    VMOD_DRAW_POLYGONS = 2048, VMOD_DRAW_LABELS = 64
};

enum { VMOD_SIMULATION_HUMAN = 1, VMOD_SIMULATION_PRIMITIVE = 2, VMOD_SIMULATION_ANIMATED_PRIMITIVE = 3,
       VMOD_SIMULATION_MODEL_LIMIT = 128, VMOD_SIMULATION_POINTS = 512 };

typedef struct vmod_simulation_model {
    uint64_t generation;
    uint32_t id;
    uint32_t kind;
    char name[65];
    uint32_t point_count;
} vmod_simulation_model;

typedef struct vmod_simulation_point {
    char name[65];
    float position[3];
} vmod_simulation_point;

typedef struct vmod_simulation_entity {
    uint64_t generation;
    uint32_t id;
    uint32_t kind;
    char name[65];
    uint32_t point_count;
    char names[VMOD_SCENE_POINTS][65];
    float points[VMOD_SCENE_POINTS][3];
} vmod_simulation_entity;

typedef struct vmod_simulation_pose {
    uint32_t entity;
    uint32_t point_count;
    const char (*names)[65];
    const float (*points)[3];
    const float (*previous)[3];
    uint32_t visible;
} vmod_simulation_pose;

enum {
    VMOD_SIMULATION_PLATFORM = 1, VMOD_SIMULATION_TRAPEZOID = 2, VMOD_SIMULATION_TRIGGER = 3,
    VMOD_SIMULATION_AREA = 4, VMOD_SIMULATION_SPAWN = 5, VMOD_SIMULATION_MODEL = 6,
    VMOD_SIMULATION_ITEM = 7, VMOD_SIMULATION_IMAGE = 8, VMOD_SIMULATION_CAMERA = 9,
    VMOD_SIMULATION_ANIMATION = 10, VMOD_SIMULATION_PARTICLE = 11, VMOD_SIMULATION_RUNNER_LIMIT = 8192
};

enum { VMOD_SIMULATION_RUNNER_VISIBLE = 1, VMOD_SIMULATION_ITEM_CONFIRMED = 2, VMOD_SIMULATION_TRICK_CONFIRMED = 4,
       VMOD_SIMULATION_TRICK_ACTIVE = 8, VMOD_SIMULATION_ITEM_PREDICTED = 16 };

typedef struct vmod_simulation_runner {
    uint64_t generation;
    uint32_t id, kind;
    double position[2];
} vmod_simulation_runner;

typedef struct vmod_simulation_runner_pose {
    uint32_t runner, flags;
    double position[2];
    float color[4];
} vmod_simulation_runner_pose;

enum { VMOD_SIMULATION_EFFECT_LIMIT = VMOD_SIMULATION_RUNNER_LIMIT + 512 };

typedef struct vmod_simulation_effect {
    uint64_t sequence;
    uint32_t runner, age_ticks;
    char sound[128];
} vmod_simulation_effect;

typedef struct vmod_simulation_actor {
    uint32_t flags, run_window;
    int32_t direction;
    uint32_t motion_frame, motion_step, motion_divisions;
} vmod_simulation_actor;

typedef struct vmod_simulation_scene {
    uint32_t size;
    uint64_t generation;
    uint64_t sequence;
    uint32_t elapsed_ticks;
    uint32_t state;
    char animation[128];
    uint32_t model_count;
    const vmod_simulation_pose* models;
    double camera[3];
    float zoom;
    uint32_t reserved_alignment;
    uint32_t runner_count;
    const vmod_simulation_runner_pose* runners;
    uint32_t confirmed_state, confirmed_ticks, confirmed_outcome_delay;
    uint32_t reserved_result_alignment;
    uint32_t effect_count;
    const vmod_simulation_effect* effects;
    uint32_t actor_state_present;
    vmod_simulation_actor actor;
} vmod_simulation_scene;

#define VMOD_SIMULATION_SCENE_V1_SIZE ((uint32_t)offsetof(vmod_simulation_scene, runner_count))
#define VMOD_SIMULATION_SCENE_RUNNERS_SIZE ((uint32_t)offsetof(vmod_simulation_scene, effect_count))
#define VMOD_SIMULATION_SCENE_EFFECTS_SIZE ((uint32_t)offsetof(vmod_simulation_scene, actor_state_present))

typedef struct vmod_scene_frame {
    uint64_t sequence;
    uint64_t generation;
    double seconds;
    uint32_t state;
    uint32_t point_count;
    uint32_t mesh_revision;
    uint32_t elapsed_ticks;
    char level[64];
    char animation[128];
    float anchor[2];
    float points[VMOD_SCENE_POINTS][3];
    float design[2];
    float transform[6];
} vmod_scene_frame;

typedef struct vmod_scene_triangle {
    uint16_t points[3];
} vmod_scene_triangle;

typedef struct vmod_scene_capsule {
    uint16_t start;
    uint16_t end;
    float radius;
    float start_margin;
    float end_margin;
} vmod_scene_capsule;

typedef struct vmod_scene_mesh {
    uint32_t revision;
    uint32_t point_count;
    uint32_t triangle_count;
    uint32_t capsule_count;
    char names[VMOD_SCENE_POINTS][65];
    vmod_scene_triangle triangles[VMOD_SCENE_PRIMITIVES];
    vmod_scene_capsule capsules[VMOD_SCENE_PRIMITIVES];
} vmod_scene_mesh;

typedef struct vmod_draw_point {
    float x;
    float y;
} vmod_draw_point;

typedef struct vmod_draw_polygon {
    uint32_t first;
    uint32_t count;
    float rgba[4];
} vmod_draw_polygon;

typedef struct vmod_polygon_opacity {
    uint32_t first;
    uint32_t count;
    float opacity;
} vmod_polygon_opacity;

typedef struct vmod_draw_label {
    vmod_draw_point position;
    float font_size;
    char text[97];
} vmod_draw_label;

typedef struct vmod_draw_label_style {
    float rgba[4];
    vmod_draw_point anchor;
    float max_width;
    float outline;
    uint32_t raster_size;
    char extended_text[512];
} vmod_draw_label_style;

typedef struct vmod_scene_draw {
    uint64_t generation;
    uint32_t point_count;
    uint32_t polygon_count;
    uint32_t label_count;
    const vmod_draw_point* points;
    const vmod_draw_polygon* polygons;
    const vmod_draw_label* labels;
} vmod_scene_draw;

enum { VMOD_REMOTE_SHOCK = 1, VMOD_REMOTE_PLANAR_POSE = 2, VMOD_REMOTE_ACTOR_LIMIT = 17 };
enum { VMOD_HUNTER_PROJECTILE_LIMIT = 16, VMOD_HUNTER_PROJECTILE_FRAMES = 16 };

typedef struct vmod_hunter_projectile {
    float x;
    float y;
    uint32_t frame;
} vmod_hunter_projectile;

enum {
    VMOD_HUNTER_CHARGE = 1, VMOD_HUNTER_CATCH = 2,
    VMOD_HUNTER_EFFECT_SOUND = 1, VMOD_HUNTER_EFFECT_LIMIT = 9, VMOD_HUNTER_EFFECT_BONES = 6
};

typedef struct vmod_hunter_effect {
    uint32_t actor;
    uint32_t epoch;
    uint32_t event;
    uint32_t kind;
    float age;
    uint32_t flags;
    float origin[2];
    float points[VMOD_HUNTER_EFFECT_BONES][2];
} vmod_hunter_effect;

typedef struct vmod_remote_actor {
    uint32_t player;
    uint32_t rgb;
    uint32_t body;
    uint32_t layers;
    uint32_t flags;
    uint32_t point_count;
    const char (*names)[65];
    const float (*points)[3];
} vmod_remote_actor;

enum {
    VMOD_ACTOR_BOT_ENABLE = 1, VMOD_ACTOR_BOT_DISABLE = 2, VMOD_ACTOR_SPRINT = 3,
    VMOD_ACTOR_CAUGHT = 4, VMOD_ACTOR_HIT = 5, VMOD_ACTOR_HUNTER_OUTFIT = 6, VMOD_ACTOR_RESTORE_OUTFIT = 7,
    VMOD_ACTOR_INFECTED_OUTFIT = 8, VMOD_ACTOR_ROUND_OUTFIT_READY = 9,
    VMOD_ACTOR_PREPARE_INFECTED_MODELS = 10, VMOD_ACTOR_SIMULATION_RESULT = 11
};
enum {
    VMOD_CONTACT_ACTIVE = 1, VMOD_CONTACT_BLOCKED = 2, VMOD_CONTACT_PROTECTED = 4,
    VMOD_CONTACT_CUTSCENE = 8, VMOD_CONTACT_UNKNOWN = 128, VMOD_CONTACT_CAPACITY = 96
};

typedef struct vmod_contact_sample {
    double seconds;
    double x, y;
    uint32_t tick;
    uint32_t flags;
} vmod_contact_sample;

typedef struct vmod_scene_actor {
    uint32_t can_disable_bot;
    uint32_t run_window;
    uint32_t flags;
    uint32_t contact_count;
    uint32_t motion_frame;
    uint32_t motion_step;
    uint32_t motion_divisions;
    int32_t direction;
    uint32_t body;
    uint32_t layers;
    double camera[3];
    vmod_contact_sample contacts[VMOD_CONTACT_CAPACITY];
} vmod_scene_actor;

typedef struct vmod_local_pose {
    uint64_t generation, sequence;
    uint32_t mesh_revision, point_count;
    const float (*points)[3];
} vmod_local_pose;

enum { VMOD_SCENE_AWARD_CUBE = 1, VMOD_SCENE_AWARD_TRICK = 2, VMOD_SCENE_AWARD_CAPACITY = 8 };

typedef struct vmod_scene_award {
    uint32_t kind;
    float site[2];
    char item[48];
} vmod_scene_award;

typedef struct vmod_scene_awards {
    uint64_t generation, sequence;
    uint32_t tick, count;
    float position[2];
    vmod_scene_award awards[VMOD_SCENE_AWARD_CAPACITY];
} vmod_scene_awards;

#endif