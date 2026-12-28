#ifndef ASTAR_H
#define ASTAR_H

#include <stdbool.h>
#include <stdint.h>

#include "map.h"

#define ASTAR_MIN_TERRAIN_COST 75u
#define ASTAR_MAX_WAYPOINTS 256
#define PATH_QUEUE_CAP 2048
#define PATH_QUEUE_MAX_UNITS 1024

typedef enum {
    ASTAR_OK = 0,
    ASTAR_PARTIAL = 1,
    ASTAR_NO_PATH = 2
} astar_status_t;

typedef enum {
    ASTAR_MODE_EXACT = 0,
    ASTAR_MODE_PARTIAL = 1
} astar_mode_t;

typedef struct {
    float x;
    float y;
} astar_wp_t;

typedef struct {
    astar_status_t status;
    uint16_t count;
    bool truncated;
    uint32_t total_cost;
    uint32_t expansions;
    int16_t resolved_gx;
    int16_t resolved_gy;
} astar_result_t;

typedef struct {
    uint32_t f;
    uint32_t h;
    int32_t cell;
} astar_heap_node_t;

typedef struct astar_ctx {
    uint32_t g_score[MAP_MAX_CELLS];
    int32_t parent[MAP_MAX_CELLS];
    uint32_t stamp[MAP_MAX_CELLS];
    uint8_t state[MAP_MAX_CELLS];
    int32_t heap_pos[MAP_MAX_CELLS];
    astar_heap_node_t heap[MAP_MAX_CELLS];
    int32_t raw_cells[MAP_MAX_CELLS];
    uint32_t raw_g[MAP_MAX_CELLS];
    int32_t bfs_queue[MAP_MAX_CELLS];
    uint32_t bfs_stamp[MAP_MAX_CELLS];
    uint32_t gen;
    uint32_t bfs_gen;
} astar_ctx_t;

typedef struct {
    uint16_t unit_id;
    int16_t gx;
    int16_t gy;
    float sub_ox;
    float sub_oy;
    bool priority;
    bool is_vehicle;
    bool active;
} path_req_t;

typedef struct {
    path_req_t slots[PATH_QUEUE_CAP];
    int32_t unit_slot[PATH_QUEUE_MAX_UNITS];
    int16_t prev[PATH_QUEUE_CAP];
    int16_t next[PATH_QUEUE_CAP];
    int16_t prio_head;
    int16_t prio_tail;
    int16_t norm_head;
    int16_t norm_tail;
    uint32_t head;
    uint32_t tail;
    uint32_t count;
} path_queue_t;

typedef struct {
    int16_t tx;
    int16_t ty;
    float sub_ox;
    float sub_oy;
} goal_slot_t;

void astar_ctx_init(astar_ctx_t* ctx);
bool astar_find_nearest_passable(const map_t* m, int tx, int ty, int max_radius, int* out_tx, int* out_ty);
bool astar_segment_clear(const map_t* m, float x0, float y0, float x1, float y1);
bool astar_los_clear(const map_t* m, float x0, float y0, float x1, float y1);
bool astar_los_clear_ex(const map_t* m, float x0, float y0, float x1, float y1, int ignore_bldg_a, int ignore_bldg_b);
astar_result_t astar_find_path(
    astar_ctx_t* ctx, const map_t* m,
    int sx, int sy, int gx, int gy,
    astar_mode_t mode, bool smooth,
    astar_wp_t* out_wps, uint16_t max_out);
astar_result_t astar_find_path_ex(
    astar_ctx_t* ctx, const map_t* m,
    int sx, int sy, int gx, int gy,
    astar_mode_t mode, bool smooth, bool is_vehicle,
    astar_wp_t* out_wps, uint16_t max_out);

void path_queue_init(path_queue_t* q);
void path_queue_enqueue(
    path_queue_t* q, uint16_t unit_id,
    int16_t gx, int16_t gy, float sub_ox, float sub_oy, bool priority);
void path_queue_enqueue_ex(
    path_queue_t* q, uint16_t unit_id,
    int16_t gx, int16_t gy, float sub_ox, float sub_oy, bool priority, bool is_vehicle);
bool path_queue_pop(path_queue_t* q, path_req_t* out_req);
void path_queue_cancel_unit(path_queue_t* q, uint16_t unit_id);

int astar_assign_goal_slots(
    astar_ctx_t* ctx, const map_t* m,
    int gx, int gy,
    const bool* is_infantry, int unit_count,
    goal_slot_t* out_slots);

#endif
