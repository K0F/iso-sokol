#ifndef UNITS_H
#define UNITS_H

#include <stdbool.h>
#include <stdint.h>

#include "astar.h"
#include "map.h"

#define MAX_UNITS 1024
#define UNIT_FIXED_DT (1.0f / 60.0f)

typedef enum {
    UNIT_SOLDIER = 0,
    UNIT_TANK = 1,
    UNIT_SUPPLY = 2,
    UNIT_KIND_COUNT = 3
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

typedef struct {
    float x, y;
    float vx, vy;
    float theta;
    float anim_phase;
    float stuck_timer;
    float hp, hp_max;
    float supply, supply_max;
    float cargo_supply, cargo_supply_max;
    float morale;
    float ammo_accum;
    float cargo_ammo_accum;
    uint16_t ammo, ammo_max;
    uint16_t cargo_ammo, cargo_ammo_max;
    uint16_t xp;
    uint8_t rank;
    uint8_t kind;
    uint8_t faction;
    uint8_t facing;
    uint8_t state;
    bool selected;
    bool active;
    bool path_pending;
    bool path_truncated;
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
    uint64_t total_astar_queries;
    uint64_t total_astar_expansions;
    double last_astar_us;
    double avg_astar_us;
    float move_marker_x;
    float move_marker_y;
    float move_marker_timer;
} unit_world_t;

injury_level_t unit_injury_level(const unit_t* u);
uint8_t unit_rank_from_xp(uint16_t xp);
float unit_radius(unit_kind_t k);
float unit_base_speed(unit_kind_t k);
const char* unit_kind_name(unit_kind_t k);
const char* unit_rank_name(uint8_t rank);

void units_init(unit_world_t* w);
int units_spawn(unit_world_t* w, const map_t* m, unit_kind_t kind, uint8_t faction, float wx, float wy);
void units_spawn_demo_army(unit_world_t* w, const map_t* m, int count, uint32_t seed);

void units_order_move(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q, int gx, int gy);
void units_order_all_cross_map(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q);
void units_tick(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q, float dt);

void units_debug_fire_selected(unit_world_t* w);
void units_debug_wound_selected(unit_world_t* w, path_queue_t* q, float damage);
void units_debug_suppress_selected(unit_world_t* w, float morale_delta);
void units_debug_drain_supply_selected(unit_world_t* w);

#endif
