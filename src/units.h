#ifndef UNITS_H
#define UNITS_H

#include <stdbool.h>
#include <stdint.h>

#include "astar.h"
#include "map.h"

#define MAX_UNITS 1024
#define UNIT_FIXED_DT (1.0f / 60.0f)
#define UNIT_PATH_FADE_SEC 2.5f
#define UNIT_MAX_TRACERS 512
#define UNIT_MAX_DECALS 4096
#define UNIT_MAX_PARTICLES 1024
#define UNIT_MAX_AUDIO_EVENTS 128

#define FOG_UNEXPLORED 0u
#define FOG_EXPLORED   1u
#define FOG_VISIBLE    2u
#define MAX_AIRSTRIKES 8

typedef enum {
    UNIT_SOLDIER = 0,
    UNIT_TANK = 1,
    UNIT_SUPPLY = 2,
    UNIT_MG = 3,
    UNIT_SNIPER = 4,
    UNIT_ARTILLERY = 5,
    UNIT_MEDIC = 6,
    UNIT_GRENADIER = 7,
    UNIT_SCOUT = 8,
    UNIT_AT = 9,
    UNIT_LIGHT_TANK = 10,
    UNIT_HEAVY_TANK = 11,
    UNIT_HEAVY_ARTY = 12,
    UNIT_DRONE = 13,
    UNIT_KIND_COUNT = 14
} unit_kind_t;

typedef enum {
    UNIT_STATE_IDLE = 0,
    UNIT_STATE_MOVING = 1,
    UNIT_STATE_ROUTED = 2
} unit_state_t;

typedef enum {
    INJURY_NONE = 0,
    INJURY_LIGHT = 1,
    INJURY_HEAVY = 2
} injury_level_t;

typedef enum {
    PSYCH_STEADY = 0,
    PSYCH_PINNED = 1,
    PSYCH_ROUTED = 2
} psych_state_t;

typedef enum {
    DECAL_TRACK = 0,
    DECAL_BLOOD_POOL = 1,
    DECAL_CORPSE = 2,
    DECAL_WRECK = 3
} decal_kind_t;

typedef enum {
    PARTICLE_BLOOD = 0,
    PARTICLE_SPARK = 1,
    PARTICLE_SMOKE = 2,
    PARTICLE_DEBRIS = 3,
    PARTICLE_HEAL = 4
} particle_kind_t;

typedef enum {
    AUDIO_EVT_STEP = 0,
    AUDIO_EVT_FIRE = 1,
    AUDIO_EVT_HIT = 2,
    AUDIO_EVT_PSYCH = 3,
    AUDIO_EVT_COLLAPSE = 4,
    AUDIO_EVT_WEATHER = 5,
    AUDIO_EVT_RELOAD = 6,
    AUDIO_EVT_IMPACT = 7,
    AUDIO_EVT_ACTION = 8,
    AUDIO_EVT_AIR = 9
} audio_evt_kind_t;

typedef enum {
    WEATHER_CLEAR = 0,
    WEATHER_RAIN = 1,
    WEATHER_FOG = 2,
    WEATHER_STORM = 3,
    WEATHER_COUNT = 4
} weather_kind_t;

typedef struct {
    uint8_t kind;             /* weather_kind_t */
    bool auto_weather;
    bool auto_temp;
    uint8_t manual_temp_step; /* 0=AUTO, 1=+12C, 2=-3C, 3=-12C */
    float weather_timer;
    float temp_timer;
    float lightning_flash;
    float lightning_cd;
} weather_state_t;

typedef struct {
    float x0, y0;
    float x1, y1;
    float life;
    float max_life;
    uint8_t kind;    /* 0=rifle, 1=cannon, 2=mg, 3=sniper, 4=artillery */
    uint8_t faction;
} tracer_t;

typedef struct {
    float x, y;
    float age;
    float smoke_timer;
    uint8_t kind;    /* decal_kind_t */
    uint8_t dir;     /* 0..7 */
    uint8_t faction;
    uint8_t terrain;
    uint8_t subtype; /* blood_pool: 0=full, 1=drip; wreck: 0=tank, 1=supply, 2=arty */
} decal_t;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float life;
    float max_life;
    uint8_t kind; /* particle_kind_t */
    uint32_t color;
} particle_t;

typedef struct {
    float wx, wy;
    uint8_t kind;      /* audio_evt_kind_t */
    uint8_t subtype;   /* terrain for STEP, weapon for FIRE/HIT, bldg for COLLAPSE, weather for WEATHER, faction for AIR */
    uint8_t flag;      /* is_vehicle for STEP, is_kill/bounce for HIT, thunder for WEATHER, flyover for AIR */
    uint8_t intensity; /* 0 or 128 = 1.0x nominal; 36..255 damage-altered amplitude scale */
} audio_event_t;

typedef struct {
    float x, y;
    float vx, vy;
    float target_x, target_y;
    float warning_timer;
    float bomb_cd;
    float drop_x[4];
    float drop_y[4];
    uint8_t faction;
    uint8_t bombs_left;
    bool active;
    bool flyover_sound_sent;
} airstrike_t;

typedef struct {
    float x, y;
    float vx, vy;
    float theta;
    float anim_phase;
    float stuck_timer;
    float fire_cd;
    float path_fade;
    float suppression;
    float track_accum;
    float blood_drip_accum;
    float heal_fx_timer;
    float cover_seek_cd;
    float recoil;
    float stray_shot_cd;
    float retreat_override_cd;
    float retreat_repath_cd;
    float post_x, post_y;
    float hp, hp_max;
    float supply, supply_max;
    float cargo_supply, cargo_supply_max;
    float morale;
    float ammo_accum;
    float cargo_ammo_accum;
    int last_step_half;
    int16_t target_id;
    int8_t garrison_bldg;
    int8_t enter_bldg;
    int8_t target_bldg;
    uint16_t ammo, ammo_max;
    uint16_t cargo_ammo, cargo_ammo_max;
    uint16_t reload_base_ms;
    uint16_t frags;
    uint16_t shots_fired;
    uint16_t xp;
    uint8_t rank;
    uint8_t kind;
    uint8_t faction;
    uint8_t facing;
    uint8_t state;
    uint8_t psych_state;
    uint8_t retreat_fail_count;
    uint8_t retreat_leg_state; /* 0=none, 1=active leg, 2=failed in A* */
    bool retreating;
    bool retreat_manual;
    bool survival_saved;
    bool selected;
    bool active;
    bool path_pending;
    bool path_truncated;
    bool has_post;
    bool reload_sound_armed;
    uint32_t map_gen_seen;
    int16_t goal_tx, goal_ty;
    float goal_ox, goal_oy;
    uint16_t wp_idx, wp_count;
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
} unit_t;

typedef struct {
    unit_t units[MAX_UNITS];
    int active_count;
    int32_t cell_head[MAP_MAX_CELLS];
    int32_t unit_next[MAX_UNITS];

    tracer_t tracers[UNIT_MAX_TRACERS];
    int tracer_head;
    int tracer_count;
    decal_t decals[UNIT_MAX_DECALS];
    int decal_head;
    int decal_count;
    particle_t particles[UNIT_MAX_PARTICLES];
    int particle_head;
    int particle_count;
    audio_event_t audio_events[UNIT_MAX_AUDIO_EVENTS];
    int audio_event_count;

    weather_state_t weather;
    bool ai_enabled;
    bool pvp_mode;
    float ai_attack_timer;
    bool ai_has_contact;
    float ai_contact_x;
    float ai_contact_y;
    float ai_recon_timer;

    uint8_t fog[2][MAP_MAX_CELLS];
    uint8_t fog_best_vr[2][MAP_MAX_CELLS];
    int fog_w;
    int fog_h;
    bool fog_enabled;
    float fog_timer;

    airstrike_t airstrikes[MAX_AIRSTRIKES];
    float air_cd[2];
    uint32_t bounty_earned[2];
    uint32_t kia_by_faction[2];
    uint32_t promotions_by_faction[2];

    uint32_t fx_rng;
    uint64_t total_astar_queries;
    uint64_t total_astar_expansions;
    uint64_t total_shots_fired;
    uint64_t total_casualties;
    double last_astar_us;
    double avg_astar_us;
    float move_marker_x;
    float move_marker_y;
    float move_marker_timer;
} unit_world_t;

bool unit_is_vehicle(unit_kind_t k);
bool unit_is_air(unit_kind_t k);
bool unit_is_armored(unit_kind_t k);
float unit_vision_range(unit_kind_t k);
injury_level_t unit_injury_level(const unit_t* u);
uint8_t unit_rank_from_xp(uint16_t xp);
float unit_radius(unit_kind_t k);
float unit_base_speed(unit_kind_t k);
float unit_attack_range(unit_kind_t k);
float unit_min_attack_range(unit_kind_t k);
float unit_supply_aura_range(unit_kind_t k);
float unit_heal_aura_range(unit_kind_t k);
float unit_fire_cooldown(unit_kind_t k);
uint16_t unit_effective_reload_ms(const unit_t* u);
float unit_damage_mult(const unit_t* u);
float unit_damage_taken_mult(const unit_t* u);
float unit_supp_taken_mult(const unit_t* u);
float unit_precision(const unit_t* u);
uint32_t unit_kill_bounty(unit_kind_t k);
const char* unit_kind_name(unit_kind_t k);
const char* unit_rank_name(uint8_t rank);
const char* unit_psych_name(uint8_t psych);
const char* units_weather_name(const unit_world_t* w, const map_t* m);

void units_init(unit_world_t* w);
int units_spawn(unit_world_t* w, const map_t* m, unit_kind_t kind, uint8_t faction, float wx, float wy);
void units_spawn_demo_army(unit_world_t* w, map_t* m, int count, uint32_t seed);

void units_order_move(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, int gx, int gy);
void units_order_move_list(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    uint8_t faction, const uint16_t* ids, int count, int gx, int gy, bool set_marker);
void units_order_building_interact(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, int bldg_id);
void units_order_building_interact_list(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    uint8_t faction, const uint16_t* ids, int count, int bldg_id, bool set_marker);
void units_eject_garrison_selected(unit_world_t* w, map_t* m);
void units_eject_garrison_list(unit_world_t* w, map_t* m, uint8_t faction, const uint16_t* ids, int count);
void units_order_all_cross_map(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q);
bool units_find_nearest_repair(const unit_world_t* w, const map_t* m, const unit_t* u, int* out_tx, int* out_ty);
int units_order_retreat_to_repair(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q);
int units_order_retreat_to_repair_list(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    uint8_t faction, const uint16_t* ids, int count);
void units_cycle_weather(unit_world_t* w);
void units_cycle_temperature(unit_world_t* w, map_t* m);

void units_tick(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, float dt);
void units_clear_audio_events(unit_world_t* w);
void units_update_fog(unit_world_t* w, const map_t* m);
uint8_t units_tile_fog(const unit_world_t* w, uint8_t faction, int tx, int ty);
uint8_t units_bldg_fog(const unit_world_t* w, uint8_t faction, const building_t* b);
bool units_call_airstrike(unit_world_t* w, const map_t* m, uint8_t faction, float tx, float ty);

void units_debug_fire_selected(unit_world_t* w);
void units_debug_wound_selected(unit_world_t* w, path_queue_t* q, float damage);
void units_debug_suppress_selected(unit_world_t* w, float morale_delta);
void units_debug_drain_supply_selected(unit_world_t* w);

#endif
