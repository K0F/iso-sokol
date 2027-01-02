#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include <errno.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

#include "iso.h"
#include "map.h"
#include "astar.h"
#include "units.h"
#include "atlas.h"
#include "synth_audio.h"
#include "osc_audio.h"
#include "campaign.h"
#include "net.h"

#ifndef BENCH_MODE
static int g_tests_run = 0;
static int g_tests_failed = 0;

#define ASSERT_TRUE(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define ASSERT_EQ_INT(a, b) do { \
    long long _a = (long long)(a); \
    long long _b = (long long)(b); \
    if (_a != _b) { \
        fprintf(stderr, "FAIL %s:%d: %s (%lld) != %s (%lld)\n", \
                __FILE__, __LINE__, #a, _a, #b, _b); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define ASSERT_NEAR(a, b, eps) do { \
    double _a = (double)(a); \
    double _b = (double)(b); \
    if (fabs(_a - _b) > (eps)) { \
        fprintf(stderr, "FAIL %s:%d: %s (%.6f) != %s (%.6f) within %.6f\n", \
                __FILE__, __LINE__, #a, _a, #b, _b, (double)(eps)); \
        g_tests_failed++; \
        return; \
    } \
} while (0)

#define RUN_TEST(fn) do { \
    int _before = g_tests_failed; \
    g_tests_run++; \
    fn(); \
    if (g_tests_failed == _before) { \
        printf("PASS %s\n", #fn); \
    } \
} while (0)

static void test_iso_roundtrip_and_bounds(void) {
    const float pts[][2] = {
        { 0.0f, 0.0f },
        { 1.0f, 0.0f },
        { 0.0f, 1.0f },
        { 12.375f, 45.625f },
        { 127.5f, 127.5f },
        { 255.9f, 0.1f },
    };
    for (size_t i = 0; i < sizeof(pts) / sizeof(pts[0]); i++) {
        iso_vec2_t scr = iso_world_to_screen(pts[i][0], pts[i][1]);
        iso_vec2_t back = iso_screen_to_world(scr.x, scr.y);
        ASSERT_NEAR(back.x, pts[i][0], 1e-5);
        ASSERT_NEAR(back.y, pts[i][1], 1e-5);
    }

    ASSERT_NEAR(iso_world_to_screen(1.0f, 0.0f).x, 16.0f, 1e-5);
    ASSERT_NEAR(iso_world_to_screen(1.0f, 0.0f).y, 8.0f, 1e-5);
    ASSERT_NEAR(iso_world_to_screen(0.0f, 1.0f).x, -16.0f, 1e-5);
    ASSERT_NEAR(iso_world_to_screen(0.0f, 1.0f).y, 8.0f, 1e-5);
    ASSERT_TRUE(iso_depth_key(10.0f, 5.0f) < iso_depth_key(10.0f, 6.0f));

    iso_vec2_t cam = iso_world_to_screen(64.0f, 64.0f);
    iso_tile_bounds_t b = iso_visible_tile_bounds(cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 128, 128, 2);
    ASSERT_TRUE(b.min_tx >= 0 && b.max_tx < 128);
    ASSERT_TRUE(b.min_ty >= 0 && b.max_ty < 128);
    ASSERT_TRUE(b.min_tx <= 64 && b.max_tx >= 64);
    ASSERT_TRUE(b.min_ty <= 64 && b.max_ty >= 64);
    ASSERT_TRUE((b.max_tx - b.min_tx) < 127);

    // Clamping near corner (0,0)
    iso_vec2_t corner = iso_world_to_screen(0.5f, 0.5f);
    iso_tile_bounds_t bc = iso_visible_tile_bounds(corner.x, corner.y, 2.0f, 1280.0f, 720.0f, 128, 128, 2);
    ASSERT_EQ_INT(bc.min_tx, 0);
    ASSERT_EQ_INT(bc.min_ty, 0);
}

static void test_map_terrain_and_depots(void) {
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_ROAD), 75);
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_DEPOT), 75);
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_GRASS), 100);
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_SAND), 115);
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_MUD), 180);
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_WATER), 0);
    ASSERT_EQ_INT(terrain_move_cost(TERRAIN_ROCK), 0);

    ASSERT_NEAR(terrain_speed_mult(TERRAIN_ROAD), 1.33f, 1e-4);
    ASSERT_NEAR(terrain_speed_mult(TERRAIN_DEPOT), 1.15f, 1e-4);
    ASSERT_NEAR(terrain_speed_mult(TERRAIN_GRASS), 1.00f, 1e-4);
    ASSERT_NEAR(terrain_speed_mult(TERRAIN_SAND), 0.87f, 1e-4);
    ASSERT_NEAR(terrain_speed_mult(TERRAIN_MUD), 0.55f, 1e-4);
    ASSERT_NEAR(terrain_speed_mult(TERRAIN_WATER), 0.0f, 1e-4);
    ASSERT_NEAR(terrain_speed_mult(TERRAIN_ROCK), 0.0f, 1e-4);

    ASSERT_NEAR(terrain_supply_mult(TERRAIN_ROAD), 0.75f, 1e-4);
    ASSERT_NEAR(terrain_supply_mult(TERRAIN_DEPOT), 0.0f, 1e-4);
    ASSERT_NEAR(terrain_supply_mult(TERRAIN_GRASS), 1.00f, 1e-4);
    ASSERT_NEAR(terrain_supply_mult(TERRAIN_SAND), 1.25f, 1e-4);
    ASSERT_NEAR(terrain_supply_mult(TERRAIN_MUD), 1.70f, 1e-4);

    map_t* m = calloc(1, sizeof(map_t));
    ASSERT_TRUE(m != NULL);
    map_generate_demo(m, 128, 128, 42u);

    ASSERT_EQ_INT(m->w, 128);
    ASSERT_EQ_INT(m->h, 128);
    ASSERT_TRUE(m->depot_count >= 2);
    ASSERT_EQ_INT(map_get_terrain(m, -1, 0), TERRAIN_ROCK);
    ASSERT_EQ_INT(map_get_terrain(m, 128, 64), TERRAIN_ROCK);
    ASSERT_TRUE(!map_is_passable(m, -1, 0));

    int water_cnt = 0, road_cnt = 0, rock_cnt = 0, mud_cnt = 0, depot_cnt = 0;
    for (int y = 0; y < m->h; y++) {
        for (int x = 0; x < m->w; x++) {
            terrain_t t = map_get_terrain(m, x, y);
            if (t == TERRAIN_WATER) water_cnt++;
            else if (t == TERRAIN_ROAD) road_cnt++;
            else if (t == TERRAIN_ROCK) rock_cnt++;
            else if (t == TERRAIN_MUD) mud_cnt++;
            else if (t == TERRAIN_DEPOT) depot_cnt++;
        }
    }
    ASSERT_TRUE(water_cnt > 100);
    ASSERT_TRUE(road_cnt > 100);
    ASSERT_TRUE(rock_cnt > 40);
    ASSERT_TRUE(mud_cnt > 40);
    ASSERT_TRUE(depot_cnt >= 2);

    // Depot faction nearest lookup: near east (faction 1 depot), faction 0 must still choose west depot
    int dx = -1, dy = -1;
    ASSERT_TRUE(map_find_nearest_depot(m, 110.0f, 64.0f, 0, &dx, &dy));
    ASSERT_TRUE(dx < 64);
    ASSERT_TRUE(map_find_nearest_depot(m, 18.0f, 64.0f, 1, &dx, &dy));
    ASSERT_TRUE(dx > 64);

    // Generation bump only on actual change & depot maintenance
    uint32_t g0 = m->generation;
    terrain_t cur = map_get_terrain(m, 5, 5);
    map_set_terrain(m, 5, 5, cur);
    ASSERT_EQ_INT(m->generation, g0);
    map_set_terrain(m, 5, 5, (cur == TERRAIN_ROCK) ? TERRAIN_GRASS : TERRAIN_ROCK);
    ASSERT_EQ_INT(m->generation, g0 + 1);

    int prev_depots = m->depot_count;
    map_set_terrain(m, 6, 6, TERRAIN_DEPOT);
    ASSERT_EQ_INT(m->depot_count, prev_depots + 1);
    // Neutral depot matches both factions
    ASSERT_TRUE(map_find_nearest_depot(m, 6.5f, 6.5f, 1, &dx, &dy));
    ASSERT_EQ_INT(dx, 6);
    ASSERT_EQ_INT(dy, 6);
    map_set_terrain(m, 6, 6, TERRAIN_GRASS);
    ASSERT_EQ_INT(m->depot_count, prev_depots);

    free(m);
}

static void test_astar_optimality_and_weights(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);

    // 1. Flat grass 16x16: exact orthogonal & diagonal cost
    map_init(m, 16, 16, TERRAIN_GRASS);
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t r1 = astar_find_path(ctx, m, 2, 2, 10, 2, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r1.status, ASTAR_OK);
    ASSERT_EQ_INT(r1.total_cost, 8 * 100);
    ASSERT_EQ_INT(r1.count, 9);

    astar_result_t r2 = astar_find_path(ctx, m, 2, 2, 7, 7, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r2.status, ASTAR_OK);
    ASSERT_EQ_INT(r2.total_cost, 5 * 141);

    // 2. Road highway 1 row south: cheaper to step onto road (75/tile) than stay on grass (100/tile)
    map_init(m, 32, 16, TERRAIN_GRASS);
    for (int x = 1; x <= 28; x++) map_set_terrain(m, x, 9, TERRAIN_ROAD);
    astar_result_t r3 = astar_find_path(ctx, m, 2, 8, 27, 8, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r3.status, ASTAR_OK);
    ASSERT_TRUE(r3.total_cost < 2500u);
    int road_steps = 0;
    for (int i = 0; i < r3.count; i++) {
        if (map_get_terrain(m, (int)wps[i].x, (int)wps[i].y) == TERRAIN_ROAD) road_steps++;
    }
    ASSERT_TRUE(road_steps >= 20);

    // 3. Mud wall with narrow grass gap
    map_init(m, 20, 20, TERRAIN_GRASS);
    for (int y = 0; y < 20; y++) {
        if (y != 11) {
            map_set_terrain(m, 10, y, TERRAIN_MUD);
            map_set_terrain(m, 11, y, TERRAIN_MUD);
        }
    }
    astar_result_t r4 = astar_find_path(ctx, m, 8, 10, 13, 10, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r4.status, ASTAR_OK);
    for (int i = 0; i < r4.count; i++) {
        ASSERT_TRUE(map_get_terrain(m, (int)wps[i].x, (int)wps[i].y) != TERRAIN_MUD);
    }

    free(ctx);
    free(m);
}

static void test_astar_no_corner_cutting(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);

    map_init(m, 12, 12, TERRAIN_GRASS);
    map_set_terrain(m, 5, 4, TERRAIN_ROCK);
    map_set_terrain(m, 4, 5, TERRAIN_ROCK);

    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    for (int sm = 0; sm <= 1; sm++) {
        astar_result_t r = astar_find_path(ctx, m, 4, 4, 5, 5, ASTAR_MODE_EXACT, sm != 0, wps, ASTAR_MAX_WAYPOINTS);
        ASSERT_EQ_INT(r.status, ASTAR_OK);
        ASSERT_TRUE(r.total_cost > 141u);
        ASSERT_TRUE(r.count >= 3);
        for (int i = 0; i + 1 < r.count; i++) {
            int x0 = (int)floorf(wps[i].x), y0 = (int)floorf(wps[i].y);
            int x1 = (int)floorf(wps[i + 1].x), y1 = (int)floorf(wps[i + 1].y);
            ASSERT_TRUE(!(x0 == 4 && y0 == 4 && x1 == 5 && y1 == 5));
        }
    }

    free(ctx);
    free(m);
}

static void test_astar_unreachable_and_impassable_target(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);

    map_init(m, 20, 20, TERRAIN_GRASS);
    for (int y = 8; y <= 12; y++) {
        for (int x = 13; x <= 17; x++) {
            if (x != 15 || y != 10) map_set_terrain(m, x, y, TERRAIN_WATER);
        }
    }
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t re = astar_find_path(ctx, m, 2, 10, 15, 10, ASTAR_MODE_EXACT, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(re.status, ASTAR_NO_PATH);

    astar_result_t rp = astar_find_path(ctx, m, 2, 10, 15, 10, ASTAR_MODE_PARTIAL, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(rp.status, ASTAR_PARTIAL);
    ASSERT_TRUE(rp.count >= 2);
    int end_tx = (int)floorf(wps[rp.count - 1].x);
    int end_ty = (int)floorf(wps[rp.count - 1].y);
    ASSERT_TRUE(map_is_passable(m, end_tx, end_ty));
    ASSERT_EQ_INT(end_tx, 12);
    ASSERT_EQ_INT(end_ty, 10);

    map_set_terrain(m, 6, 6, TERRAIN_ROCK);
    astar_result_t rr = astar_find_path(ctx, m, 2, 6, 6, 6, ASTAR_MODE_EXACT, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(rr.status, ASTAR_OK);
    ASSERT_TRUE(map_is_passable(m, rr.resolved_gx, rr.resolved_gy));
    ASSERT_TRUE(abs(rr.resolved_gx - 6) + abs(rr.resolved_gy - 6) <= 2);

    free(ctx);
    free(m);
}

static void test_astar_gen_reset_and_wrap(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);
    map_init(m, 24, 24, TERRAIN_GRASS);
    for (int y = 4; y <= 18; y++) map_set_terrain(m, 12, y, TERRAIN_ROCK);

    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t ref = astar_find_path(ctx, m, 2, 10, 21, 10, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(ref.status, ASTAR_OK);

    for (int i = 0; i < 10000; i++) {
        astar_result_t r = astar_find_path(ctx, m, 2, 10, 21, 10, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
        ASSERT_EQ_INT(r.status, ASTAR_OK);
        ASSERT_EQ_INT(r.total_cost, ref.total_cost);
    }

    ctx->gen = UINT32_MAX - 2u;
    for (int i = 0; i < 10; i++) {
        astar_result_t r = astar_find_path(ctx, m, 2, 10, 21, 10, ASTAR_MODE_EXACT, false, wps, ASTAR_MAX_WAYPOINTS);
        ASSERT_EQ_INT(r.status, ASTAR_OK);
        ASSERT_EQ_INT(r.total_cost, ref.total_cost);
    }

    free(ctx);
    free(m);
}

static void test_astar_los_smoothing_preserves_cost_and_safety(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t ro = astar_find_path(ctx, m, 2, 2, 28, 15, ASTAR_MODE_EXACT, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(ro.status, ASTAR_OK);
    ASSERT_EQ_INT(ro.count, 2);

    map_init(m, 32, 20, TERRAIN_MUD);
    for (int x = 2; x <= 28; x++) {
        map_set_terrain(m, x, 3, TERRAIN_ROAD);
    }
    for (int y = 3; y <= 14; y++) {
        map_set_terrain(m, 2, y, TERRAIN_ROAD);
        map_set_terrain(m, 28, y, TERRAIN_ROAD);
    }
    astar_result_t rm = astar_find_path(ctx, m, 2, 14, 28, 14, ASTAR_MODE_EXACT, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(rm.status, ASTAR_OK);
    ASSERT_TRUE(rm.count >= 4);
    for (int i = 0; i < rm.count; i++) {
        ASSERT_EQ_INT(map_get_terrain(m, (int)floorf(wps[i].x), (int)floorf(wps[i].y)), TERRAIN_ROAD);
    }

    free(ctx);
    free(m);
}

static void test_astar_long_path_truncation(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);

    map_init(m, 256, 256, TERRAIN_GRASS);
    for (int y = 1; y < 255; y += 2) {
        int gap_x = ((y / 2) % 2 == 0) ? 254 : 1;
        for (int x = 0; x < 256; x++) {
            if (x != gap_x) map_set_terrain(m, x, y, TERRAIN_ROCK);
        }
    }
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t r = astar_find_path(ctx, m, 1, 0, 1, 254, ASTAR_MODE_EXACT, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r.status, ASTAR_OK);
    ASSERT_EQ_INT(r.count, ASTAR_MAX_WAYPOINTS);
    ASSERT_TRUE(r.truncated);
    for (int i = 0; i < r.count; i++) {
        ASSERT_TRUE(map_is_passable(m, (int)floorf(wps[i].x), (int)floorf(wps[i].y)));
    }

    free(ctx);
    free(m);
}

static void test_bfs_mixed_slots(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m != NULL && ctx != NULL);
    astar_ctx_init(ctx);

    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 10; y <= 20; y++) map_set_terrain(m, 14, y, TERRAIN_ROCK);
    map_set_terrain(m, 16, 15, TERRAIN_WATER);

    bool is_inf[20];
    for (int i = 0; i < 20; i++) is_inf[i] = (i % 3 != 0);
    goal_slot_t slots[20];
    int assigned = astar_assign_goal_slots(ctx, m, 16, 15, is_inf, 20, slots);
    ASSERT_EQ_INT(assigned, 20);

    for (int i = 0; i < 20; i++) {
        ASSERT_TRUE(map_in_bounds(m, slots[i].tx, slots[i].ty));
        ASSERT_TRUE(map_is_passable(m, slots[i].tx, slots[i].ty));
    }
    for (int i = 0; i < 20; i++) {
        if (!is_inf[i]) {
            ASSERT_NEAR(slots[i].sub_ox, 0.5f, 1e-4);
            ASSERT_NEAR(slots[i].sub_oy, 0.5f, 1e-4);
            for (int j = 0; j < 20; j++) {
                if (i == j) continue;
                ASSERT_TRUE(!(slots[i].tx == slots[j].tx && slots[i].ty == slots[j].ty));
            }
        }
    }
    int shared_inf_tiles = 0;
    for (int i = 0; i < 20; i++) {
        if (!is_inf[i]) continue;
        for (int j = i + 1; j < 20; j++) {
            if (!is_inf[j]) continue;
            if (slots[i].tx == slots[j].tx && slots[i].ty == slots[j].ty) {
                shared_inf_tiles++;
                float d = fabsf(slots[i].sub_ox - slots[j].sub_ox) + fabsf(slots[i].sub_oy - slots[j].sub_oy);
                ASSERT_TRUE(d > 0.2f);
            }
        }
    }
    ASSERT_TRUE(shared_inf_tiles > 0);

    free(ctx);
    free(m);
}

static void test_path_queue_dedup_and_priority(void) {
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    ASSERT_TRUE(q != NULL);
    path_queue_init(q);

    path_queue_enqueue(q, 5, 10, 10, 0.5f, 0.5f, false);
    path_queue_enqueue(q, 5, 22, 33, 0.28f, 0.72f, false);
    ASSERT_EQ_INT(q->count, 1);

    path_queue_enqueue(q, 1, 4, 4, 0.5f, 0.5f, false);
    path_queue_enqueue(q, 2, 9, 9, 0.5f, 0.5f, true);
    ASSERT_EQ_INT(q->count, 3);

    path_req_t req;
    ASSERT_TRUE(path_queue_pop(q, &req));
    ASSERT_EQ_INT(req.unit_id, 2);
    ASSERT_TRUE(req.priority);

    path_queue_cancel_unit(q, 1);
    ASSERT_EQ_INT(q->count, 1);

    ASSERT_TRUE(path_queue_pop(q, &req));
    ASSERT_EQ_INT(req.unit_id, 5);
    ASSERT_EQ_INT(req.gx, 22);
    ASSERT_EQ_INT(req.gy, 33);
    ASSERT_TRUE(!path_queue_pop(q, &req));

    free(q);
}

static void test_tactical_attributes_and_speed(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 16, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Injury thresholds and rank thresholds
    unit_t probe;
    memset(&probe, 0, sizeof(probe));
    probe.hp_max = 100.0f;
    probe.hp = 66.0f; ASSERT_EQ_INT(unit_injury_level(&probe), INJURY_NONE);
    probe.hp = 65.0f; ASSERT_EQ_INT(unit_injury_level(&probe), INJURY_LIGHT);
    probe.hp = 30.0f; ASSERT_EQ_INT(unit_injury_level(&probe), INJURY_LIGHT);
    probe.hp = 29.0f; ASSERT_EQ_INT(unit_injury_level(&probe), INJURY_HEAVY);
    ASSERT_EQ_INT(unit_rank_from_xp(0), 0);
    ASSERT_EQ_INT(unit_rank_from_xp(99), 0);
    ASSERT_EQ_INT(unit_rank_from_xp(100), 1);
    ASSERT_EQ_INT(unit_rank_from_xp(300), 2);
    ASSERT_EQ_INT(unit_rank_from_xp(700), 3);

    // Compare speed: healthy vs lightly wounded vs heavily wounded vs zero supply vs elite
    int u_healthy = units_spawn(w, m, UNIT_SOLDIER, 0, 2.5f, 2.5f);
    int u_light   = units_spawn(w, m, UNIT_SOLDIER, 0, 2.5f, 5.5f);
    int u_heavy   = units_spawn(w, m, UNIT_SOLDIER, 0, 2.5f, 8.5f);
    int u_nosup   = units_spawn(w, m, UNIT_SOLDIER, 0, 2.5f, 11.5f);
    int u_elite   = units_spawn(w, m, UNIT_SOLDIER, 0, 2.5f, 14.5f);
    ASSERT_TRUE(u_healthy >= 0 && u_elite >= 0);

    w->units[u_light].hp = 50.0f;
    w->units[u_heavy].hp = 20.0f;
    w->units[u_nosup].supply = 0.0f;
    w->units[u_elite].xp = 800;
    w->units[u_elite].rank = unit_rank_from_xp(800);

    int ids[5] = { u_healthy, u_light, u_heavy, u_nosup, u_elite };
    int ys[5]  = { 2, 5, 8, 11, 14 };
    for (int i = 0; i < 5; i++) {
        w->units[ids[i]].selected = true;
        units_order_move(w, m, astar, q, 25, ys[i]);
        w->units[ids[i]].selected = false;
    }

    float nosup_morale0 = w->units[u_nosup].morale;
    for (int t = 0; t < 120; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }

    ASSERT_TRUE(w->units[u_elite].x > w->units[u_healthy].x);
    ASSERT_TRUE(w->units[u_healthy].x > w->units[u_light].x);
    ASSERT_TRUE(w->units[u_light].x > w->units[u_heavy].x);
    ASSERT_TRUE(w->units[u_healthy].x > w->units[u_nosup].x);
    ASSERT_TRUE(w->units[u_nosup].morale < nosup_morale0);

    // Fire debug: consumes ammo without underflow, increments XP and rank
    w->units[u_healthy].selected = true;
    uint16_t ammo0 = w->units[u_healthy].ammo;
    for (int i = 0; i < 40; i++) units_debug_fire_selected(w);
    ASSERT_EQ_INT(w->units[u_healthy].ammo, 0);
    ASSERT_TRUE(ammo0 > 0);
    ASSERT_TRUE(w->units[u_healthy].xp >= 100);
    ASSERT_TRUE(w->units[u_healthy].rank >= 1);

    free(w); free(q); free(astar); free(m);
}

static void test_faction_depot_and_supply_isolation(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 20, TERRAIN_GRASS);
    map_add_depot(m, 8, 10, 0u);  // friendly depot
    map_add_depot(m, 22, 10, 1u); // enemy depot
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Faction-0 soldier next to enemy depot (21.5, 10.5)
    int s = units_spawn(w, m, UNIT_SOLDIER, 0, 21.0f, 10.5f);
    ASSERT_TRUE(s >= 0);
    w->units[s].supply = 30.0f;
    w->units[s].ammo = 5;
    w->units[s].hp = 50.0f;
    w->units[s].morale = 60.0f;

    // Tick 60 steps near enemy depot: MUST NOT resupply or heal from enemy depot
    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[s].supply, 30.0f, 1e-3);
    ASSERT_EQ_INT(w->units[s].ammo, 5);
    ASSERT_NEAR(w->units[s].hp, 50.0f, 1e-3);

    // Enemy supply truck adjacent MUST NOT resupply faction-0 soldier (test with ammo=0 so soldier doesn't shoot it)
    int enemy_truck = units_spawn(w, m, UNIT_SUPPLY, 1, 21.0f, 11.5f);
    ASSERT_TRUE(enemy_truck >= 0);
    w->units[s].ammo = 0;
    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[s].supply, 30.0f, 1e-3);
    ASSERT_EQ_INT(w->units[s].ammo, 0);
    w->units[s].ammo = 5;

    // Suppress morale below 20 -> must ROUT to friendly depot (8, 10), not enemy depot (22, 10)
    w->units[s].selected = true;
    units_debug_suppress_selected(w, -50.0f);
    ASSERT_TRUE(w->units[s].morale < 20.0f);
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[s].state, UNIT_STATE_ROUTED);
    ASSERT_EQ_INT(w->units[s].goal_tx, 8);
    ASSERT_EQ_INT(w->units[s].goal_ty, 10);

    // Simulate until soldier reaches friendly depot, heals, resupplies, and recovers morale >= 45
    for (int t = 0; t < 1800; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(fabsf(w->units[s].x - 8.5f) < 3.2f);
    ASSERT_TRUE(w->units[s].morale >= 45.0f);
    ASSERT_TRUE(w->units[s].state != UNIT_STATE_ROUTED);
    ASSERT_TRUE(w->units[s].supply > 80.0f);
    ASSERT_TRUE(w->units[s].ammo > 20);
    ASSERT_TRUE(w->units[s].hp > 80.0f);

    // Friendly mobile supply truck transfers cargo_supply & cargo_ammo away from depot
    int s2 = units_spawn(w, m, UNIT_SOLDIER, 0, 15.0f, 3.5f);
    int truck = units_spawn(w, m, UNIT_SUPPLY, 0, 16.0f, 3.5f);
    ASSERT_TRUE(s2 >= 0 && truck >= 0);
    w->units[s2].supply = 20.0f;
    w->units[s2].ammo = 2;
    float cargo_s0 = w->units[truck].cargo_supply;
    uint16_t cargo_a0 = w->units[truck].cargo_ammo;
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[s2].supply > 40.0f);
    ASSERT_TRUE(w->units[s2].ammo > 10);
    ASSERT_TRUE(w->units[truck].cargo_supply < cargo_s0);
    ASSERT_TRUE(w->units[truck].cargo_ammo < cargo_a0);

    free(w); free(q); free(astar); free(m);
}

static void test_unit_downed_cleanup(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 24, 24, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u = units_spawn(w, m, UNIT_SOLDIER, 0, 3.5f, 3.5f);
    ASSERT_TRUE(u >= 0);
    w->units[u].selected = true;
    units_order_move(w, m, astar, q, 20, 20);
    ASSERT_EQ_INT(q->count, 1);

    units_debug_wound_selected(w, q, 150.0f);
    ASSERT_TRUE(!w->units[u].active);
    ASSERT_TRUE(!w->units[u].selected);
    ASSERT_EQ_INT(q->count, 0);
    ASSERT_EQ_INT(w->active_count, 0);

    for (int t = 0; t < 10; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);

    free(w); free(q); free(astar); free(m);
}

static void test_unit_truncated_path_continuation(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    // 256x256 narrow serpentine corridor forcing >256 smoothed turns
    map_init(m, 256, 256, TERRAIN_GRASS);
    for (int y = 1; y < 255; y += 2) {
        int gap_x = ((y / 2) % 2 == 0) ? 254 : 1;
        for (int x = 0; x < 256; x++) {
            if (x != gap_x) map_set_terrain(m, x, y, TERRAIN_ROCK);
        }
    }
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u = units_spawn(w, m, UNIT_TANK, 0, 1.5f, 0.5f);
    ASSERT_TRUE(u >= 0);
    w->units[u].selected = true;
    units_order_move(w, m, astar, q, 1, 254);

    // Process initial path (may take several ticks due to expansion budget)
    for (int t = 0; t < 20; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (!w->units[u].path_pending && w->units[u].wp_count > 0) break;
    }
    ASSERT_TRUE(w->units[u].path_truncated);
    ASSERT_EQ_INT(w->units[u].wp_count, ASTAR_MAX_WAYPOINTS);

    // Teleport unit near the end of its first 256-wp segment and verify automatic re-enqueue!
    uint16_t near_end = (uint16_t)(w->units[u].wp_count - 3);
    w->units[u].wp_idx = near_end;
    w->units[u].x = w->units[u].wps[near_end].x;
    w->units[u].y = w->units[u].wps[near_end].y;
    uint64_t queries_before = w->total_astar_queries;

    for (int t = 0; t < 15; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(w->total_astar_queries > queries_before);
    ASSERT_TRUE(w->units[u].state == UNIT_STATE_MOVING);
    ASSERT_TRUE(w->units[u].y > 120.0f);

    free(w); free(q); free(astar); free(m);
}

static void test_live_obstacle_repath_and_pushout(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 24, 24, TERRAIN_GRASS);
    // Vertical river at x=12 with two bridges at y=6 and y=18
    for (int y = 0; y < 24; y++) {
        if (y != 6 && y != 18) map_set_terrain(m, 12, y, TERRAIN_WATER);
    }
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u = units_spawn(w, m, UNIT_TANK, 0, 5.5f, 6.5f);
    ASSERT_TRUE(u >= 0);
    w->units[u].selected = true;
    units_order_move(w, m, astar, q, 19, 6);
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    uint64_t q_before = w->total_astar_queries;

    // Block the y=6 bridge with rock while unit is approaching it
    map_set_terrain(m, 12, 6, TERRAIN_ROCK);
    for (int t = 0; t < 10; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->total_astar_queries > q_before);

    // Simulate enough ticks to detour around via y=18 bridge
    for (int t = 0; t < 1200; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[u].x > 14.0f);
    ASSERT_TRUE(map_is_passable(m, (int)floorf(w->units[u].x), (int)floorf(w->units[u].y)));

    // Paint rock directly on top of unit -> pushout to passable ground without NaN
    int utx = (int)floorf(w->units[u].x);
    int uty = (int)floorf(w->units[u].y);
    map_set_terrain(m, utx, uty, TERRAIN_ROCK);
    for (int t = 0; t < 5; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(isfinite(w->units[u].x) && isfinite(w->units[u].y));
    ASSERT_TRUE(map_is_passable(m, (int)floorf(w->units[u].x), (int)floorf(w->units[u].y)));

    free(w); free(q); free(astar); free(m);
}

static void test_500_unit_simulation_stability(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_generate_demo(m, 128, 128, 42u);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    units_spawn_demo_army(w, m, 500, 1337u);
    ASSERT_EQ_INT(w->active_count, 500);

    units_order_all_cross_map(w, m, astar, q);

    double d_init = 0.0;
    int init_west = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active || w->units[i].faction != 0u) continue;
        init_west++;
        float dx = ((float)w->units[i].goal_tx + 0.5f) - w->units[i].x;
        float dy = ((float)w->units[i].goal_ty + 0.5f) - w->units[i].y;
        d_init += sqrt((double)dx * dx + (double)dy * dy);
    }

    for (int t = 0; t < 600; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }

    ASSERT_TRUE(w->active_count > 0);
    ASSERT_TRUE(w->total_shots_fired > 0u);
    int surviving_west = 0;
    double d_end = 0.0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active) continue;
        const unit_t* u = &w->units[i];
        ASSERT_TRUE(isfinite(u->x) && isfinite(u->y) && isfinite(u->vx) && isfinite(u->vy));
        ASSERT_TRUE(u->x >= 0.0f && u->x < (float)m->w);
        ASSERT_TRUE(u->y >= 0.0f && u->y < (float)m->h);
        ASSERT_TRUE(u->garrison_bldg >= 0 || map_is_passable(m, (int)floorf(u->x), (int)floorf(u->y)));
        if (u->faction == 0u) {
            surviving_west++;
            float dx = ((float)u->goal_tx + 0.5f) - u->x;
            float dy = ((float)u->goal_ty + 0.5f) - u->y;
            d_end += sqrt((double)dx * dx + (double)dy * dy);
        }
    }
    ASSERT_TRUE(surviving_west > 0 && init_west > 0);
    ASSERT_TRUE((d_end / (double)surviving_west) < (d_init / (double)init_west) * 0.90);

    free(w); free(q); free(astar); free(m);
}
static void test_atlas_integrity(void) {
    atlas_t* a = calloc(1, sizeof(atlas_t));
    ASSERT_TRUE(a != NULL);
    atlas_generate(a);

    for (int i = 0; i < SPR_COUNT; i++) {
        const sprite_rect_t* r = &a->rects[i];
        ASSERT_TRUE(r->pw > 0 && r->ph > 0);
        ASSERT_TRUE(r->px >= 0 && r->py >= 0);
        ASSERT_TRUE(r->px + r->pw <= ATLAS_W && r->py + r->ph <= ATLAS_H);
        ASSERT_TRUE(r->u0 >= 0.0f && r->u0 < r->u1 && r->u1 <= 1.0f);
        ASSERT_TRUE(r->v0 >= 0.0f && r->v0 < r->v1 && r->v1 <= 1.0f);

        int opaque = 0;
        for (int y = r->py; y < r->py + r->ph; y++) {
            for (int x = r->px; x < r->px + r->pw; x++) {
                if ((a->pixels[y * ATLAS_W + x] >> 24) > 0u) opaque++;
            }
        }
        if (i != SPR_FONT_BASE) {
            ASSERT_TRUE(opaque > 0);
        }
    }

    // Verify exact native sprite dimensions from spec
    ASSERT_EQ_INT(a->rects[SPR_TILE_GRASS0].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_GRASS0].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_DEPOT].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_DEPOT].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROCK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROCK].ph, 24);
    for (int d = 0; d < 8; d++) {
        ASSERT_EQ_INT(a->rects[SPR_SOLDIER_WALK0_BASE + d].pw, 6);
        ASSERT_EQ_INT(a->rects[SPR_SOLDIER_WALK0_BASE + d].ph, 8);
        ASSERT_EQ_INT(a->rects[SPR_SOLDIER_WALK1_BASE + d].pw, 6);
        ASSERT_EQ_INT(a->rects[SPR_SOLDIER_WALK1_BASE + d].ph, 8);
        ASSERT_EQ_INT(a->rects[SPR_SOLDIER_CRAWL_BASE + d].pw, 6);
        ASSERT_EQ_INT(a->rects[SPR_SOLDIER_CRAWL_BASE + d].ph, 8);
    }
    for (int d = 0; d < 16; d++) {
        ASSERT_EQ_INT(a->rects[SPR_TANK_BASE + d].pw, 20);
        ASSERT_EQ_INT(a->rects[SPR_TANK_BASE + d].ph, 16);
        ASSERT_EQ_INT(a->rects[SPR_SUPPLY_BASE + d].pw, 18);
        ASSERT_EQ_INT(a->rects[SPR_SUPPLY_BASE + d].ph, 14);
    }
    ASSERT_EQ_INT(a->rects[SPR_ICON_LOW_SUPPLY].pw, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_LOW_SUPPLY].ph, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_ROUTED].pw, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_ROUTED].ph, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_INJURED].pw, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_INJURED].ph, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_PINNED].pw, 3);
    ASSERT_EQ_INT(a->rects[SPR_ICON_PINNED].ph, 3);

    // M2 decals: tracks, 3-stage blood pools, 4-frame corpse collapse, wrecks, Semplice 8px font
    for (int d = 0; d < 8; d++) {
        ASSERT_EQ_INT(a->rects[SPR_TRACK_BASE + d].pw, 10);
        ASSERT_EQ_INT(a->rects[SPR_TRACK_BASE + d].ph, 6);
    }
    ASSERT_EQ_INT(a->rects[SPR_BLOOD_POOL0].pw, 6);
    ASSERT_EQ_INT(a->rects[SPR_BLOOD_POOL0].ph, 4);
    ASSERT_EQ_INT(a->rects[SPR_BLOOD_POOL1].pw, 10);
    ASSERT_EQ_INT(a->rects[SPR_BLOOD_POOL1].ph, 6);
    ASSERT_EQ_INT(a->rects[SPR_BLOOD_POOL2].pw, 14);
    ASSERT_EQ_INT(a->rects[SPR_BLOOD_POOL2].ph, 8);
    for (int f = 0; f < 4; f++) {
        ASSERT_EQ_INT(a->rects[SPR_CORPSE_ANIM0 + f].pw, 8);
        ASSERT_EQ_INT(a->rects[SPR_CORPSE_ANIM0 + f].ph, 8);
    }
    ASSERT_EQ_INT(a->rects[SPR_WRECK_TANK].pw, 20);
    ASSERT_EQ_INT(a->rects[SPR_WRECK_TANK].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_WRECK_SUPPLY].pw, 18);
    ASSERT_EQ_INT(a->rects[SPR_WRECK_SUPPLY].ph, 14);

    // Verify Semplice Regular 8px proportional advances and valid glyph rects
    ASSERT_TRUE(a->font_adv['A' - 32] >= 4 && a->font_adv['A' - 32] <= 7);
    ASSERT_TRUE(a->font_adv['i' - 32] < a->font_adv['M' - 32]);
    ASSERT_TRUE(a->font_adv[' ' - 32] >= 2);
    for (int g = 1; g < 95; g++) {
        ASSERT_TRUE(a->rects[SPR_FONT_BASE + g].pw >= 1 && a->rects[SPR_FONT_BASE + g].ph >= 1);
    }

    // M3A sprites: terrains, mixed trees/stumps/props/scrap, 4 new units, 3-stage buildings
    ASSERT_EQ_INT(a->rects[SPR_TILE_FOREST_FLOOR].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_RUBBLE].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_TRENCH].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ICE].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TREE_BIRCH].pw, 22);
    ASSERT_EQ_INT(a->rects[SPR_TREE_BIRCH].ph, 26);
    ASSERT_EQ_INT(a->rects[SPR_TREE_STUMP].pw, 18);
    ASSERT_EQ_INT(a->rects[SPR_PROP_SCRAP0].pw, 24);
    for (int d = 0; d < 8; d++) {
        ASSERT_EQ_INT(a->rects[SPR_MG_WALK0_BASE + d].pw, 7);
        ASSERT_EQ_INT(a->rects[SPR_SNIPER_WALK0_BASE + d].pw, 6);
        ASSERT_EQ_INT(a->rects[SPR_MEDIC_WALK0_BASE + d].pw, 6);
    }
    for (int d = 0; d < 16; d++) {
        ASSERT_EQ_INT(a->rects[SPR_ARTY_BASE + d].pw, 20);
        ASSERT_EQ_INT(a->rects[SPR_ARTY_BASE + d].ph, 16);
    }
    ASSERT_EQ_INT(a->rects[SPR_BLDG_HOUSE0_OK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_HOUSE0_OK].ph, 34);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_HOUSE2_SHELL].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_BUNKER_SHELL].pw, 32);

    // M3A+ elevation cliff/embankment walls (16x14 each)
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_EARTH_L].pw, 16);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_EARTH_L].ph, 14);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_EARTH_R].pw, 16);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_EARTH_R].ph, 14);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_STONE_L].pw, 16);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_STONE_L].ph, 14);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_STONE_R].pw, 16);
    ASSERT_EQ_INT(a->rects[SPR_CLIFF_STONE_R].ph, 14);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_CANTEEN_OK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_WAREHOUSE_SHELL].pw, 56);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_WAREHOUSE_SHELL].ph, 38);

    // M3A++ 512x1024 atlas: anti-copy-paste terrain variants, 4 rocks, 4 trenches, 5 props, 4 new 3-stage buildings
    ASSERT_EQ_INT(ATLAS_H, 1024);
    ASSERT_EQ_INT(a->rects[SPR_TILE_GRASS2].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_GRASS3].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_MUD1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_MUD2].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_SAND1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_SAND2].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROAD2].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROAD3].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_FOREST_FLOOR1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_FOREST_FLOOR2].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_RUBBLE1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_RUBBLE2].ph, 16);
    ASSERT_EQ_INT(a->rects[SPR_TILE_WATER1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ICE1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROCK1].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROCK1].ph, 24);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROCK3].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_ROCK3].ph, 24);
    ASSERT_EQ_INT(a->rects[SPR_TILE_TRENCH_NS].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_TRENCH_EW].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_TILE_TRENCH_HUB].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_PROP_BUSH0].pw, 18);
    ASSERT_EQ_INT(a->rects[SPR_PROP_BUSH1].ph, 14);
    ASSERT_EQ_INT(a->rects[SPR_PROP_SANDBAGS].pw, 22);
    ASSERT_EQ_INT(a->rects[SPR_PROP_CRATER0].pw, 24);
    ASSERT_EQ_INT(a->rects[SPR_PROP_CRATER1].ph, 14);
    ASSERT_EQ_INT(a->rects[SPR_PROP_REEDS].pw, 18);
    ASSERT_EQ_INT(a->rects[SPR_PROP_POLE].pw, 10);
    ASSERT_EQ_INT(a->rects[SPR_PROP_POLE].ph, 26);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_CHURCH_OK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_CHURCH_SHELL].ph, 44);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_BARN_OK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_BARN_SHELL].ph, 28);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_CORNER0_OK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_CORNER1_SHELL].ph, 38);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_FACTORY_OK].pw, 56);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_FACTORY_SHELL].ph, 44);

    // M3B-1 sprites: 7 new unit classes, wrecks, recon drone & CAS aircraft inside y <= 620
    for (int d = 0; d < 8; d++) {
        ASSERT_EQ_INT(a->rects[SPR_GREN_WALK0_BASE + d].pw, 6);
        ASSERT_EQ_INT(a->rects[SPR_GREN_WALK0_BASE + d].ph, 8);
        ASSERT_EQ_INT(a->rects[SPR_SCOUT_WALK0_BASE + d].pw, 6);
        ASSERT_EQ_INT(a->rects[SPR_SCOUT_WALK0_BASE + d].ph, 8);
        ASSERT_EQ_INT(a->rects[SPR_AT_WALK0_BASE + d].pw, 7);
        ASSERT_EQ_INT(a->rects[SPR_AT_WALK0_BASE + d].ph, 8);
    }
    ASSERT_EQ_INT(a->rects[SPR_DRONE0].pw, 12);
    ASSERT_EQ_INT(a->rects[SPR_DRONE0].ph, 10);
    ASSERT_EQ_INT(a->rects[SPR_DRONE1].pw, 12);
    ASSERT_EQ_INT(a->rects[SPR_WRECK_DRONE].pw, 12);
    for (int d = 0; d < 16; d++) {
        ASSERT_EQ_INT(a->rects[SPR_LTANK_BASE + d].pw, 18);
        ASSERT_EQ_INT(a->rects[SPR_LTANK_BASE + d].ph, 14);
        ASSERT_EQ_INT(a->rects[SPR_HTANK_BASE + d].pw, 24);
        ASSERT_EQ_INT(a->rects[SPR_HTANK_BASE + d].ph, 18);
        ASSERT_EQ_INT(a->rects[SPR_HARTY_BASE + d].pw, 22);
        ASSERT_EQ_INT(a->rects[SPR_HARTY_BASE + d].ph, 18);
    }
    ASSERT_EQ_INT(a->rects[SPR_WRECK_LTANK].pw, 18);
    ASSERT_EQ_INT(a->rects[SPR_WRECK_HTANK].pw, 24);
    ASSERT_EQ_INT(a->rects[SPR_WRECK_HARTY].pw, 22);
    ASSERT_EQ_INT(a->rects[SPR_AIRCRAFT_E].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_AIRCRAFT_E].ph, 26);
    ASSERT_EQ_INT(a->rects[SPR_AIRCRAFT_W].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_SHADOW_AIRCRAFT].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_SHADOW_AIRCRAFT].ph, 20);
    ASSERT_EQ_INT(a->rects[SPR_AIR_MARKER].pw, 16);
    ASSERT_EQ_INT(a->rects[SPR_AIR_MARKER].ph, 10);
    ASSERT_TRUE(a->rects[SPR_AIRCRAFT_E].py + a->rects[SPR_AIRCRAFT_E].ph <= 624);

    // Smooth 3D terrain mesh 24x24 opaque square textures (33 tiles in y=622..674)
    for (int id = SPR_MESH_GRASS0; id <= SPR_MESH_CLIFF_STONE; id++) {
        const sprite_rect_t* r = &a->rects[id];
        ASSERT_EQ_INT(r->pw, 24);
        ASSERT_EQ_INT(r->ph, 24);
        ASSERT_TRUE(r->py >= 622 && r->py + r->ph <= 680);
        for (int yy = 0; yy < 24; yy++) {
            for (int xx = 0; xx < 24; xx++) {
                uint32_t px = a->pixels[(r->py + yy) * ATLAS_W + (r->px + xx)];
                ASSERT_EQ_INT((int)(px >> 24), 255);
            }
        }
    }

    // 9 new landscape detail prop sprites (y=680..720)
    const int prop_specs[9][3] = {
        { SPR_PROP_BOULDER0, 16, 12 }, { SPR_PROP_BOULDER1, 16, 12 },
        { SPR_PROP_LOG0, 18, 10 },     { SPR_PROP_LOG1, 18, 10 },
        { SPR_PROP_TALL_GRASS0, 16, 10 }, { SPR_PROP_TALL_GRASS1, 16, 10 },
        { SPR_PROP_HAYSTACK, 18, 14 }, { SPR_PROP_STONE_WALL, 22, 12 },
        { SPR_PROP_BRIDGE_POST, 8, 12 }
    };
    for (int k = 0; k < 9; k++) {
        const sprite_rect_t* r = &a->rects[prop_specs[k][0]];
        ASSERT_EQ_INT(r->pw, prop_specs[k][1]);
        ASSERT_EQ_INT(r->ph, prop_specs[k][2]);
        ASSERT_TRUE(r->py >= 680 && r->py + r->ph <= 720);
        int opaque = 0;
        for (int yy = 0; yy < r->ph; yy++) {
            for (int xx = 0; xx < r->pw; xx++) {
                if ((a->pixels[(r->py + yy) * ATLAS_W + (r->px + xx)] >> 24) > 0u) opaque++;
            }
        }
        ASSERT_TRUE(opaque >= 16);
    }

    // Verify pairwise non-overlap of all sprite rectangles
    for (int i = 0; i < SPR_COUNT; i++) {
        const sprite_rect_t* ri = &a->rects[i];
        for (int j = i + 1; j < SPR_COUNT; j++) {
            const sprite_rect_t* rj = &a->rects[j];
            bool sep = (ri->px + ri->pw <= rj->px) || (rj->px + rj->pw <= ri->px) ||
                       (ri->py + ri->ph <= rj->py) || (rj->py + rj->ph <= ri->py);
            ASSERT_TRUE(sep);
        }
    }

    free(a);
}
static void test_fix_requeue_while_pending_not_dropped(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Spawn 100 dummy blockers first to saturate 1 tick's path budget (64 paths/tick)
    for (int i = 0; i < 80; i++) {
        int id = units_spawn(w, m, UNIT_SOLDIER, 0, 1.5f + (float)(i % 10) * 0.4f, 1.5f + (float)(i / 10) * 0.4f);
        ASSERT_TRUE(id >= 0);
        w->units[id].selected = true;
    }
    units_order_move(w, m, astar, q, 28, 28); // queues 80 normal requests
    for (int i = 0; i < MAX_UNITS; i++) w->units[i].selected = false;

    // Now spawn our test unit right next to its OLD goal (5.5, 15.5) with old waypoints active
    int u = units_spawn(w, m, UNIT_TANK, 0, 5.45f, 15.5f);
    ASSERT_TRUE(u >= 0);
    w->units[u].state = UNIT_STATE_MOVING;
    w->units[u].wp_count = 1;
    w->units[u].wp_idx = 0;
    w->units[u].wps[0] = (astar_wp_t){ 5.5f, 15.5f };

    // Issue a NEW order to (26, 15) — queued behind 80 requests so path_pending stays true on tick 1
    w->units[u].selected = true;
    units_order_move(w, m, astar, q, 26, 15);
    ASSERT_TRUE(w->units[u].path_pending);

    // Tick once: unit is at 0.05 from old waypoint — must NOT drop to IDLE!
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[u].state, UNIT_STATE_MOVING);

    // Run 300 ticks: queue drains and unit must move well east toward x=26
    for (int t = 0; t < 300; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[u].x > 12.0f);

    free(w); free(q); free(astar); free(m);
}

static void test_fix_routed_no_depot_and_destroyed_depot(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    // (a) No friendly/neutral depot on map: pending manual move must be cancelled on ROUTED
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u1 = units_spawn(w, m, UNIT_SOLDIER, 0, 5.5f, 5.5f);
    ASSERT_TRUE(u1 >= 0);
    w->units[u1].selected = true;
    units_order_move(w, m, astar, q, 25, 25);
    ASSERT_EQ_INT(q->count, 1);
    units_debug_suppress_selected(w, -80.0f); // morale < 20
    // Trigger rout before queue processes u1: cancel stale move order
    // (Put 1 dummy priority item? No: morale update runs after process_path_queue,
    // so re-enqueue a stale pending request right before tick where morale is already <20?
    // Even simpler: saturate budget with 70 dummies so u1 stays queued during step 2!)
    for (int i = 0; i < 70; i++) {
        int d = units_spawn(w, m, UNIT_SOLDIER, 1, 2.5f, 20.5f);
        path_queue_enqueue(q, (uint16_t)d, 28, 28, 0.5f, 0.5f, true);
    }
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[u1].state, UNIT_STATE_ROUTED);
    ASSERT_TRUE(!w->units[u1].path_pending);
    ASSERT_EQ_INT(q->unit_slot[u1], -1);

    // (b) Destroyed depot retargeting: two faction-0 depots at (6,15) and (26,15)
    map_init(m, 32, 32, TERRAIN_GRASS);
    map_add_depot(m, 6, 15, 0u);
    map_add_depot(m, 26, 15, 0u);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u2 = units_spawn(w, m, UNIT_SOLDIER, 0, 14.5f, 15.5f);
    ASSERT_TRUE(u2 >= 0);
    w->units[u2].morale = 5.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[u2].state, UNIT_STATE_ROUTED);
    ASSERT_EQ_INT(w->units[u2].goal_tx, 6);
    units_tick(w, m, astar, q, UNIT_FIXED_DT); // path computed to (6,15)

    // Destroy depot at (6,15) by painting TERRAIN_ROCK
    map_set_terrain(m, 6, 15, TERRAIN_ROCK);
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[u2].goal_tx, 26);
    ASSERT_EQ_INT(w->units[u2].goal_ty, 15);

    free(w); free(q); free(astar); free(m);
}

static void test_fix_supply_truck_full_2_5_radius(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Distance = 2.10 <= 2.50, but tile delta |13 - 10| = 3 (> +/-2 spatial hash window!)
    int s = units_spawn(w, m, UNIT_SOLDIER, 0, 10.95f, 10.5f);
    int tr = units_spawn(w, m, UNIT_SUPPLY, 0, 13.05f, 10.5f);
    ASSERT_TRUE(s >= 0 && tr >= 0);
    w->units[s].supply = 20.0f;
    w->units[s].ammo = 2;

    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[s].supply > 30.0f);
    ASSERT_TRUE(w->units[s].ammo > 6);

    free(w); free(q); free(astar); free(m);
}

static void test_fix_diagonal_road_admissible_and_smoothed(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* ctx = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m && ctx);
    astar_ctx_init(ctx);

    map_init(m, 32, 32, TERRAIN_GRASS);
    // 20-tile wide diagonal road corridor (2,2)..(21,21)
    for (int i = 2; i <= 21; i++) {
        map_set_terrain(m, i, i, TERRAIN_ROAD);
        if (i + 1 <= 21) {
            map_set_terrain(m, i + 1, i, TERRAIN_ROAD);
            map_set_terrain(m, i, i + 1, TERRAIN_ROAD);
        }
    }

    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t r = astar_find_path(ctx, m, 2, 2, 21, 21, ASTAR_MODE_EXACT, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r.status, ASTAR_OK);
    // Must collapse straight diagonal road to exactly 2 endpoints (start & goal)
    ASSERT_EQ_INT(r.count, 2);
    // Exact scaled cost: 19 * 141 * 75 / 100 = 2009 (or 200925 / 100)
    ASSERT_EQ_INT(r.total_cost, (19u * 141u * 75u) / 100u);

    free(ctx); free(m);
}

static void test_fix_segment_repath_rock_corner_clip(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 20, 20, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u = units_spawn(w, m, UNIT_TANK, 0, 2.5f, 2.5f);
    ASSERT_TRUE(u >= 0);
    w->units[u].selected = true;
    units_order_move(w, m, astar, q, 12, 12);
    // Compute smoothed 2-point straight diagonal (2.5,2.5) -> (12.5,12.5)
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[u].wp_count, 2);
    uint64_t q_before = w->total_astar_queries;

    // Paint two rocks forming an exact diagonal corner barrier at (7,6) and (6,7)
    // Neither (6,6) nor (7,7) is rock, and 0.4-step sampling skips the corner!
    map_set_terrain(m, 7, 6, TERRAIN_ROCK);
    map_set_terrain(m, 6, 7, TERRAIN_ROCK);

    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->total_astar_queries > q_before);

    free(w); free(q); free(astar); free(m);
}
static void test_los_shoots_over_water_blocked_by_rock(void) {
    map_t* m = calloc(1, sizeof(map_t));
    ASSERT_TRUE(m != NULL);
    map_init(m, 24, 24, TERRAIN_GRASS);
    for (int y = 0; y < 24; y++) {
        map_set_terrain(m, 10, y, TERRAIN_WATER);
        map_set_terrain(m, 11, y, TERRAIN_WATER);
    }
    // Bullets must shoot cleanly across TERRAIN_WATER
    ASSERT_TRUE(astar_los_clear(m, 6.5f, 10.5f, 15.5f, 10.5f));
    ASSERT_TRUE(astar_los_clear(m, 6.5f, 6.5f, 15.5f, 15.5f));
    // TERRAIN_ROCK blocks LOS
    map_set_terrain(m, 12, 10, TERRAIN_ROCK);
    ASSERT_TRUE(!astar_los_clear(m, 6.5f, 10.5f, 15.5f, 10.5f));
    // Exact diagonal rock pair blocks diagonal sight
    map_set_terrain(m, 9, 8, TERRAIN_ROCK);
    map_set_terrain(m, 8, 9, TERRAIN_ROCK);
    ASSERT_TRUE(!astar_los_clear(m, 6.5f, 6.5f, 11.5f, 11.5f));
    free(m);
}

static void test_enemy_line_formation_and_return(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_generate_demo(m, 128, 128, 42u);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    units_spawn_demo_army(w, m, 300, 1337u);

    int f1_count = 0, f1_with_post = 0, f1_near_river = 0;
    int test_defender = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || u->faction != 1u) continue;
        f1_count++;
        if (u->has_post) f1_with_post++;
        if (u->x >= 52.0f && u->x <= 95.0f) f1_near_river++;
        if (test_defender < 0 && u->kind == UNIT_SOLDIER && u->has_post && u->garrison_bldg < 0) test_defender = i;
    }
    ASSERT_TRUE(f1_count >= 120);
    ASSERT_EQ_INT(f1_with_post, f1_count);
    ASSERT_TRUE(f1_near_river >= f1_count * 8 / 10);
    ASSERT_TRUE(test_defender >= 0);

    // Force defender into ROUTED -> retreats to East Depot -> rallies >= 45 -> enqueues return to post
    unit_t* d = &w->units[test_defender];
    int post_tx = (int)floorf(d->post_x);
    int post_ty = (int)floorf(d->post_y);
    d->morale = 10.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(d->state, UNIT_STATE_ROUTED);
    ASSERT_EQ_INT(d->psych_state, PSYCH_ROUTED);

    // Place near East depot and let rally
    d->x = (float)(m->w - 17) + 0.5f;
    d->y = (float)(m->h / 2) + 0.5f;
    d->morale = 44.5f;
    for (int t = 0; t < 30; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(d->state != UNIT_STATE_ROUTED);
    ASSERT_EQ_INT(d->goal_tx, post_tx);
    ASSERT_EQ_INT(d->goal_ty, post_ty);

    free(w); free(q); free(astar); free(m);
}

static void test_combat_ranges_ammo_morale_xp_and_casualties(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    ASSERT_NEAR(unit_attack_range(UNIT_SOLDIER), 5.5f, 1e-4);
    ASSERT_NEAR(unit_attack_range(UNIT_TANK), 9.0f, 1e-4);
    ASSERT_NEAR(unit_attack_range(UNIT_SUPPLY), 0.0f, 1e-4);
    ASSERT_NEAR(unit_supply_aura_range(UNIT_SUPPLY), 2.5f, 1e-4);

    map_init(m, 32, 24, TERRAIN_GRASS);
    for (int y = 0; y < 24; y++) map_set_terrain(m, 12, y, TERRAIN_WATER);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Tank at x=6 (range 9 -> reaches x=14 across water!), soldier at x=6 (range 5.5 -> cannot reach x=14)
    int t0 = units_spawn(w, m, UNIT_TANK, 0, 6.5f, 10.5f);
    int s0 = units_spawn(w, m, UNIT_SOLDIER, 0, 6.5f, 14.5f);
    int e1 = units_spawn(w, m, UNIT_SOLDIER, 1, 14.5f, 10.5f);
    ASSERT_TRUE(t0 >= 0 && s0 >= 0 && e1 >= 0);
    w->units[e1].ammo = 0; // target unarmed for controlled test

    uint16_t tank_ammo0 = w->units[t0].ammo;
    uint16_t sol_ammo0 = w->units[s0].ammo;
    for (int t = 0; t < 5; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[t0].ammo < tank_ammo0);      // tank fired across water
    ASSERT_EQ_INT(w->units[s0].ammo, sol_ammo0);      // soldier out of 5.5 range did not fire
    ASSERT_TRUE(w->tracer_count > 0);
    ASSERT_TRUE(w->units[e1].hp < w->units[e1].hp_max);
    ASSERT_TRUE(w->units[t0].xp > 0);

    // Place TERRAIN_ROCK blocking tank LOS -> tank must stop firing even after cooldown
    map_set_terrain(m, 10, 10, TERRAIN_ROCK);
    uint16_t tank_ammo1 = w->units[t0].ammo;
    for (int t = 0; t < 160; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[t0].ammo, tank_ammo1);

    // Clear rock -> tank resumes fire & finishes off e1 -> casualty cleaned up + corpse/blood spawned
    map_set_terrain(m, 10, 10, TERRAIN_GRASS);
    for (int t = 0; t < 900 && w->units[e1].active; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[e1].active);
    ASSERT_TRUE(w->total_casualties >= 1u);

    // Ammo == 0 stops firing cleanly without underflow (disarm t0 so only s0 is tested)
    w->units[t0].ammo = 0;
    int e2 = units_spawn(w, m, UNIT_SOLDIER, 1, 10.5f, 14.5f);
    ASSERT_TRUE(e2 >= 0);
    w->units[s0].ammo = 0;
    w->units[e2].ammo = 0;
    float e2_hp0 = w->units[e2].hp;
    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[s0].ammo, 0);
    ASSERT_NEAR(w->units[e2].hp, e2_hp0, 1e-4);

    free(w); free(q); free(astar); free(m);
}

static void test_psychology_pinning_death_shock_and_aura(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 24, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Soldier under high suppression becomes PSYCH_PINNED and moves much slower than steady soldier
    int s_steady = units_spawn(w, m, UNIT_SOLDIER, 0, 4.5f, 5.5f);
    int s_pinned = units_spawn(w, m, UNIT_SOLDIER, 0, 4.5f, 10.5f);
    ASSERT_TRUE(s_steady >= 0 && s_pinned >= 0);
    w->units[s_pinned].suppression = 85.0f;

    w->units[s_steady].selected = true; units_order_move(w, m, astar, q, 25, 5); w->units[s_steady].selected = false;
    w->units[s_pinned].selected = true; units_order_move(w, m, astar, q, 25, 10); w->units[s_pinned].selected = false;

    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[s_steady].psych_state, PSYCH_STEADY);
    ASSERT_EQ_INT(w->units[s_pinned].psych_state, PSYCH_PINNED);

    for (int t = 0; t < 90; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[s_steady].x > w->units[s_pinned].x + 0.8f);

    // Witnessing ally death within 4.5 tiles drops morale (victim closer to killer than witness)
    int victim = units_spawn(w, m, UNIT_SOLDIER, 0, 18.5f, 18.5f);
    int witness_alone = units_spawn(w, m, UNIT_SOLDIER, 0, 15.5f, 18.5f);
    int killer = units_spawn(w, m, UNIT_TANK, 1, 21.5f, 18.5f);
    ASSERT_TRUE(victim >= 0 && witness_alone >= 0 && killer >= 0);
    w->units[victim].hp = 10.0f;
    w->units[victim].ammo = 0;
    w->units[witness_alone].ammo = 0;
    w->units[witness_alone].morale = 80.0f;
    float m_before = w->units[witness_alone].morale;

    for (int t = 0; t < 15; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[victim].active);
    ASSERT_TRUE(w->units[witness_alone].morale < m_before - 5.0f);

    free(w); free(q); free(astar); free(m);
}

static void test_tracks_and_animated_gore_pools(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 24, TERRAIN_MUD);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Moving tank leaves DECAL_TRACK decals and step audio events
    int tk = units_spawn(w, m, UNIT_TANK, 0, 4.5f, 6.5f);
    ASSERT_TRUE(tk >= 0);
    w->units[tk].selected = true;
    units_order_move(w, m, astar, q, 20, 6);
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);

    int track_decals = 0;
    for (int i = 0; i < w->decal_count; i++) {
        if (w->decals[i].kind == DECAL_TRACK) track_decals++;
    }
    ASSERT_TRUE(track_decals >= 5);
    ASSERT_TRUE(w->audio_event_count > 0);

    // Killing a soldier spawns DECAL_CORPSE + DECAL_BLOOD_POOL + PARTICLE_BLOOD
    int s = units_spawn(w, m, UNIT_SOLDIER, 1, 10.5f, 15.5f);
    int k = units_spawn(w, m, UNIT_TANK, 0, 15.5f, 15.5f);
    ASSERT_TRUE(s >= 0 && k >= 0);
    w->units[s].hp = 10.0f;
    w->units[s].ammo = 0;
    for (int t = 0; t < 10; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[s].active);

    int corpses = 0, pools = 0, blood_p = 0;
    for (int i = 0; i < w->decal_count; i++) {
        if (w->decals[i].kind == DECAL_CORPSE) corpses++;
        if (w->decals[i].kind == DECAL_BLOOD_POOL) pools++;
    }
    for (int i = 0; i < w->particle_count; i++) {
        if (w->particles[i].kind == PARTICLE_BLOOD) blood_p++;
    }
    ASSERT_TRUE(corpses >= 1);
    ASSERT_TRUE(pools >= 1);
    ASSERT_TRUE(blood_p >= 3);

    // Killing a tank spawns DECAL_WRECK + PARTICLE_SPARK/SMOKE
    int et = units_spawn(w, m, UNIT_TANK, 1, 10.5f, 19.5f);
    int kt = units_spawn(w, m, UNIT_TANK, 0, 15.5f, 19.5f);
    ASSERT_TRUE(et >= 0 && kt >= 0);
    w->units[et].hp = 20.0f;
    w->units[et].ammo = 0;
    for (int t = 0; t < 10; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[et].active);
    int wrecks = 0;
    for (int i = 0; i < w->decal_count; i++) {
        if (w->decals[i].kind == DECAL_WRECK) wrecks++;
    }
    ASSERT_TRUE(wrecks >= 1);

    free(w); free(q); free(astar); free(m);
}

static void test_motion_line_fadeout(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int u = units_spawn(w, m, UNIT_SOLDIER, 0, 3.5f, 3.5f);
    ASSERT_TRUE(u >= 0);
    w->units[u].selected = true;
    units_order_move(w, m, astar, q, 25, 25);
    ASSERT_NEAR(w->units[u].path_fade, 1.0f, 1e-4);

    // Halfway (~1.25s = 75 ticks): roughly 0.5
    for (int t = 0; t < 75; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[u].path_fade > 0.35f && w->units[u].path_fade < 0.65f);

    // Past 2.5s (another 90 ticks): clamped cleanly at 0.0
    for (int t = 0; t < 90; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[u].path_fade, 0.0f, 1e-5);

    free(w); free(q); free(astar); free(m);
}
static void test_osc_packet_encoding_and_throttle(void) {
    uint8_t buf[128];
    size_t len = osc_encode_iffi(buf, sizeof(buf), "/iso/step", 2, -0.5f, 0.75f, 1);
    // "/iso/step\0" = 10 -> padded 12; ",iffi\0" = 6 -> padded 8; 4x4 bytes = 16 -> total 36
    ASSERT_EQ_INT(len, 36);
    ASSERT_EQ_INT(len % 4, 0);
    ASSERT_EQ_INT(memcmp(buf, "/iso/step\0\0\0", 12), 0);
    ASSERT_EQ_INT(memcmp(buf + 12, ",iffi\0\0\0", 8), 0);
    // Big-endian int32(2) at offset 20
    ASSERT_EQ_INT(buf[20], 0); ASSERT_EQ_INT(buf[21], 0);
    ASSERT_EQ_INT(buf[22], 0); ASSERT_EQ_INT(buf[23], 2);
    // Big-endian float32(-0.5f == 0xBF000000) at offset 24
    ASSERT_EQ_INT(buf[24], 0xBF); ASSERT_EQ_INT(buf[25], 0x00);
    ASSERT_EQ_INT(buf[26], 0x00); ASSERT_EQ_INT(buf[27], 0x00);
    // Big-endian int32(1) at offset 32
    ASSERT_EQ_INT(buf[35], 1);

    // Test /iso/fire encoding (,iff)
    size_t flen = osc_encode_iff(buf, sizeof(buf), "/iso/fire", 1, 0.0f, 1.0f);
    ASSERT_EQ_INT(flen, 32); // 12 + 8 + 12
    ASSERT_EQ_INT(flen % 4, 0);

    // Test burst rate-limiting with disabled socket (no network traffic, pure throttle & drain test)
    osc_audio_t audio;
    osc_audio_init(&audio, "127.0.0.1", 57120, false);
    audio.enabled = true; // exercise rate-limiter logic with sock_fd == -1 (dry count mode)
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(w != NULL);
    units_init(w);
    // Fill 60 simultaneous footstep events right at camera center (64,64)
    for (int i = 0; i < 60; i++) {
        w->audio_events[w->audio_event_count++] = (audio_event_t){
            .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_STEP, .subtype = TERRAIN_GRASS, .flag = 0u
        };
    }
    iso_vec2_t cam = iso_world_to_screen(64.0f, 64.0f);
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 10.0);
    ASSERT_EQ_INT(w->audio_event_count, 0);
    // Rate limiter must collapse 60 simultaneous steps at identical timestamp to 1 packet
    ASSERT_EQ_INT(audio.packets_sent, 1);

    // Off-screen distant event must be attenuated/skipped
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 2.0f, .wy = 2.0f, .kind = AUDIO_EVT_STEP, .subtype = TERRAIN_GRASS, .flag = 0u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 11.0);
    ASSERT_EQ_INT(audio.packets_sent, 1);

    // /iso/hit and /iso/psych encoding + short-buffer rejection
    size_t hlen = osc_encode_iffi(buf, sizeof(buf), "/iso/hit", 1, 0.25f, 0.9f, 1);
    ASSERT_EQ_INT(hlen, 36); // "/iso/hit\0" = 9 -> 12; ",iffi\0" = 6 -> 8; 16 bytes -> 36
    ASSERT_EQ_INT(hlen % 4, 0);
    size_t plen = osc_encode_iff(buf, sizeof(buf), "/iso/psych", 0, -0.75f, 0.8f);
    ASSERT_EQ_INT(plen, 32); // "/iso/psych\0" = 11 -> 12; ",iff\0" = 5 -> 8; 12 bytes -> 32
    ASSERT_EQ_INT(plen % 4, 0);
    ASSERT_EQ_INT(osc_encode_iff(buf, 10, "/iso/fire", 0, 0.0f, 1.0f), 0);
    ASSERT_EQ_INT(osc_encode_iffi(buf, 20, "/iso/hit", 1, 0.0f, 1.0f, 1), 0);

    // Independent hit throttle: soldier flesh hit must NOT suppress tank wreck explosion at same timestamp
    uint64_t sent_before = audio.packets_sent;
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_HIT, .subtype = 0u, .flag = 0u
    };
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_HIT, .subtype = 1u, .flag = 1u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 20.0);
    ASSERT_EQ_INT(audio.packets_sent, sent_before + 2u);

    // Throttle re-allows another step after 65ms window elapses
    sent_before = audio.packets_sent;
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_STEP, .subtype = TERRAIN_ROAD, .flag = 0u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 20.2);
    ASSERT_EQ_INT(audio.packets_sent, sent_before + 1u);

    // Near-edge event within earshot clamps pan and emits cleanly
    sent_before = audio.packets_sent;
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 74.0f, .wy = 54.0f, .kind = AUDIO_EVT_PSYCH, .subtype = 0u, .flag = 0u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 21.0);
    ASSERT_EQ_INT(audio.packets_sent, sent_before + 1u);

    // Enabling audio lazily after disabled init (--no-audio + [U]) opens a live UDP socket
    osc_audio_t lazy;
    osc_audio_init(&lazy, "127.0.0.1", 57120, false);
    ASSERT_TRUE(!lazy.enabled && lazy.sock_fd < 0);
    ASSERT_TRUE(osc_audio_set_enabled(&lazy, true));
    ASSERT_TRUE(lazy.enabled && lazy.sock_fd >= 0);
    ASSERT_TRUE(!osc_audio_set_enabled(&lazy, false));
    ASSERT_TRUE(!lazy.enabled);
    osc_audio_shutdown(&lazy);

    osc_audio_shutdown(&audio);
    free(w);
}

static void test_fix_audio_event_priority_over_steps(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Pre-fill the entire audio queue with low-priority footsteps (simulating off-screen march)
    for (int i = 0; i < UNIT_MAX_AUDIO_EVENTS; i++) {
        w->audio_events[w->audio_event_count++] = (audio_event_t){
            .wx = 1.0f, .wy = 1.0f, .kind = AUDIO_EVT_STEP, .subtype = TERRAIN_GRASS, .flag = 0u
        };
    }

    // Trigger cannon fire + soldier kill (HIT) + ally rout (PSYCH) while queue is full of STEP
    int killer = units_spawn(w, m, UNIT_TANK, 0, 10.5f, 15.5f);
    int victim = units_spawn(w, m, UNIT_SOLDIER, 1, 14.5f, 15.5f);
    int panicker = units_spawn(w, m, UNIT_SOLDIER, 1, 24.5f, 24.5f);
    ASSERT_TRUE(killer >= 0 && victim >= 0 && panicker >= 0);
    w->units[victim].hp = 10.0f;
    w->units[victim].ammo = 0;
    w->units[panicker].morale = 12.0f;
    w->units[panicker].ammo = 0;

    units_tick(w, m, astar, q, UNIT_FIXED_DT);

    bool has_fire = false, has_hit = false, has_psych = false;
    for (int i = 0; i < w->audio_event_count; i++) {
        if (w->audio_events[i].kind == AUDIO_EVT_FIRE) has_fire = true;
        if (w->audio_events[i].kind == AUDIO_EVT_HIT) has_hit = true;
        if (w->audio_events[i].kind == AUDIO_EVT_PSYCH) has_psych = true;
    }
    ASSERT_TRUE(has_fire);
    ASSERT_TRUE(has_hit);
    ASSERT_TRUE(has_psych);

    free(w); free(q); free(astar); free(m);
}

static void test_fix_psychology_aura_isolation_and_pinned_cadence(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 48, 48, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // A. Tank & veteran proximity (<= 4.5 tiles) mitigate ally death shock (-11)
    int v1 = units_spawn(w, m, UNIT_SOLDIER, 0, 12.5f, 8.5f);
    int w1 = units_spawn(w, m, UNIT_SOLDIER, 0, 9.5f, 8.5f);
    int k1 = units_spawn(w, m, UNIT_TANK, 1, 16.5f, 8.5f);

    int v2 = units_spawn(w, m, UNIT_SOLDIER, 0, 12.5f, 22.5f);
    int w2 = units_spawn(w, m, UNIT_SOLDIER, 0, 9.5f, 22.5f);
    int ally_tk = units_spawn(w, m, UNIT_TANK, 0, 6.5f, 22.5f);
    int k2 = units_spawn(w, m, UNIT_TANK, 1, 16.5f, 22.5f);

    int v3 = units_spawn(w, m, UNIT_SOLDIER, 0, 12.5f, 36.5f);
    int w3 = units_spawn(w, m, UNIT_SOLDIER, 0, 9.5f, 36.5f);
    int ally_vet = units_spawn(w, m, UNIT_SOLDIER, 0, 6.0f, 36.5f); // 3.5 tiles away (> old 2.0 radius!)
    int k3 = units_spawn(w, m, UNIT_TANK, 1, 16.5f, 36.5f);

    ASSERT_TRUE(v1 >= 0 && w1 >= 0 && k1 >= 0);
    ASSERT_TRUE(v2 >= 0 && w2 >= 0 && ally_tk >= 0 && k2 >= 0);
    ASSERT_TRUE(v3 >= 0 && w3 >= 0 && ally_vet >= 0 && k3 >= 0);

    w->units[v1].hp = 10.0f; w->units[v1].ammo = 0; w->units[w1].ammo = 0; w->units[w1].morale = 80.0f;
    w->units[v2].hp = 10.0f; w->units[v2].ammo = 0; w->units[w2].ammo = 0; w->units[w2].morale = 80.0f; w->units[ally_tk].ammo = 0;
    w->units[v3].hp = 10.0f; w->units[v3].ammo = 0; w->units[w3].ammo = 0; w->units[w3].morale = 80.0f;
    w->units[ally_vet].ammo = 0; w->units[ally_vet].xp = 2000; w->units[ally_vet].rank = unit_rank_from_xp(2000);

    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[v1].active && !w->units[v2].active && !w->units[v3].active);
    // Both tank-supported and veteran-supported witnesses must suffer noticeably less shock than lone witness
    ASSERT_TRUE(w->units[w2].morale > w->units[w1].morale + 3.0f);
    ASSERT_TRUE(w->units[w3].morale > w->units[w1].morale + 3.0f);

    // B. 3.5-tile ally radius & 1.5x isolation morale-loss multiplier under fire
    units_init(w);
    int iso = units_spawn(w, m, UNIT_SOLDIER, 0, 8.5f, 8.5f);
    int grp = units_spawn(w, m, UNIT_SOLDIER, 0, 30.5f, 30.5f);
    int buddy = units_spawn(w, m, UNIT_SOLDIER, 0, 33.5f, 30.5f); // 3.0 tiles away (<= 3.5, > old 2.0!)
    ASSERT_TRUE(iso >= 0 && grp >= 0 && buddy >= 0);
    w->units[iso].suppression = 70.0f; w->units[iso].supply = 0.0f; w->units[iso].morale = 70.0f;
    w->units[grp].suppression = 70.0f; w->units[grp].supply = 0.0f; w->units[grp].morale = 70.0f;

    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float loss_iso = 70.0f - w->units[iso].morale;
    float loss_grp = 70.0f - w->units[grp].morale;
    // iso loses 1.5 * 4.3 = 6.45/s; grp has buddy (+0.5) & no 1.5x = 3.8/s -> ratio > 1.55
    ASSERT_TRUE(loss_iso > loss_grp * 1.45f);

    // C. Pinned soldier fires at 1.7x slower cooldown than steady soldier
    units_init(w);
    int st = units_spawn(w, m, UNIT_SOLDIER, 0, 10.5f, 10.5f);
    int et1 = units_spawn(w, m, UNIT_SOLDIER, 1, 13.5f, 10.5f);
    int pn = units_spawn(w, m, UNIT_SOLDIER, 0, 10.5f, 25.5f);
    int et2 = units_spawn(w, m, UNIT_SOLDIER, 1, 13.5f, 25.5f);
    ASSERT_TRUE(st >= 0 && et1 >= 0 && pn >= 0 && et2 >= 0);
    w->units[et1].ammo = 0; w->units[et2].ammo = 0;
    w->units[pn].suppression = 85.0f;
    w->units[pn].psych_state = PSYCH_PINNED;

    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[st].fire_cd > 0.5f);
    ASSERT_NEAR(w->units[pn].fire_cd / w->units[st].fire_cd, 1.7f, 0.05);

    free(w); free(q); free(astar); free(m);
}

static void test_fix_track_orientation_water_and_fx_rings(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 32, TERRAIN_MUD);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // A. Tank moving East (+x) while firing South (+y) must orient track along East motion, NOT South target
    int tk = units_spawn(w, m, UNIT_TANK, 0, 6.5f, 10.5f);
    int tgt = units_spawn(w, m, UNIT_TANK, 1, 8.5f, 17.5f); // broadside (~7.28 tiles <= 9.0)
    ASSERT_TRUE(tk >= 0 && tgt >= 0);
    w->units[tgt].ammo = 0;
    w->units[tgt].hp = 500.0f;
    w->units[tgt].hp_max = 500.0f;
    w->units[tk].selected = true;
    units_order_move(w, m, astar, q, 24, 10);

    // Let tank accelerate East for 20 ticks, then force broadside shot + track emission on same tick
    w->units[tk].fire_cd = 5.0f;
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    int tracks_before = w->decal_count;
    ASSERT_TRUE(tracks_before > 0);
    uint8_t move_dir = w->decals[tracks_before - 1].dir;

    w->units[tk].fire_cd = 0.0f;
    w->units[tk].track_accum = 0.219f;
    uint64_t shots_before = w->total_shots_fired;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->total_shots_fired, shots_before + 1u);
    ASSERT_TRUE(w->decal_count > tracks_before);
    // Track emitted on the broadside firing tick MUST keep movement direction, not perpendicular firing angle
    ASSERT_EQ_INT(w->decals[w->decal_count - 1].kind, DECAL_TRACK);
    ASSERT_EQ_INT(w->decals[w->decal_count - 1].dir, move_dir);

    // B. No tracks emitted on TERRAIN_WATER (spawn on grass, then flood tile underneath)
    units_init(w);
    map_init(m, 16, 16, TERRAIN_GRASS);
    int wtk = units_spawn(w, m, UNIT_TANK, 0, 8.5f, 8.5f);
    ASSERT_TRUE(wtk >= 0);
    map_set_terrain(m, 8, 8, TERRAIN_WATER);
    w->units[wtk].vx = 3.0f;
    w->units[wtk].track_accum = 0.21f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->decal_count, 0);

    // C. Ring-buffer wraparound for decals[4096], particles[1024], and tracers[512]
    map_init(m, 32, 32, TERRAIN_GRASS);
    units_init(w);
    for (int i = 0; i < UNIT_MAX_DECALS; i++) {
        w->decals[i] = (decal_t){ .kind = DECAL_TRACK, .age = 9.0f };
    }
    w->decal_count = UNIT_MAX_DECALS;
    w->decal_head = UNIT_MAX_DECALS - 1;

    for (int i = 0; i < UNIT_MAX_PARTICLES; i++) {
        w->particles[i] = (particle_t){ .life = 5.0f, .max_life = 5.0f, .kind = PARTICLE_SMOKE, .color = 0x11111111u };
    }
    w->particle_count = UNIT_MAX_PARTICLES;

    for (int i = 0; i < UNIT_MAX_TRACERS; i++) {
        w->tracers[i] = (tracer_t){ .life = 5.0f, .max_life = 5.0f, .faction = 9u };
    }
    w->tracer_count = UNIT_MAX_TRACERS;

    // Two attackers fire & kill two soldiers in 1 tick -> spawns >= 2 tracers, >= 16 blood particles, >= 4 decals
    int a1 = units_spawn(w, m, UNIT_TANK, 0, 8.5f, 8.5f);
    int b1 = units_spawn(w, m, UNIT_SOLDIER, 1, 12.5f, 8.5f);
    int a2 = units_spawn(w, m, UNIT_TANK, 0, 8.5f, 18.5f);
    int b2 = units_spawn(w, m, UNIT_SOLDIER, 1, 12.5f, 18.5f);
    ASSERT_TRUE(a1 >= 0 && b1 >= 0 && a2 >= 0 && b2 >= 0);
    w->units[b1].hp = 10.0f; w->units[b1].ammo = 0;
    w->units[b2].hp = 10.0f; w->units[b2].ammo = 0;

    units_tick(w, m, astar, q, UNIT_FIXED_DT);

    ASSERT_EQ_INT(w->decal_count, UNIT_MAX_DECALS);
    ASSERT_TRUE(w->decal_head >= 1 && w->decal_head < 16); // wrapped cleanly past 0
    ASSERT_EQ_INT(w->particle_count, UNIT_MAX_PARTICLES);
    int replaced_p = 0;
    for (int i = 0; i < 16; i++) {
        if (w->particles[i].color != 0x11111111u) replaced_p++;
    }
    ASSERT_TRUE(replaced_p >= 6); // advanced around ring, not clobbering only slot 0!

    ASSERT_EQ_INT(w->tracer_count, UNIT_MAX_TRACERS);
    ASSERT_TRUE(w->tracers[0].faction != 9u);
    ASSERT_TRUE(w->tracers[1].faction != 9u); // slot 1 overwritten too, not only slot 0!

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_terrain_class_astar_and_cover(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m && astar);

    map_init(m, 32, 16, TERRAIN_GRASS);
    astar_ctx_init(astar);

    // Dense 8-tile wide, 12-tile tall forest band across y=2..13, x=10..17, open corridor at y=0..1 / y=14..15
    for (int y = 2; y <= 13; y++) {
        for (int x = 10; x <= 17; x++) {
            map_set_terrain(m, x, y, TERRAIN_FOREST);
        }
    }
    // Trench strip for cover check
    map_set_terrain(m, 5, 5, TERRAIN_TRENCH);
    map_set_terrain(m, 5, 6, TERRAIN_ROAD);

    astar_wp_t wps_inf[ASTAR_MAX_WAYPOINTS];
    astar_wp_t wps_veh[ASTAR_MAX_WAYPOINTS];
    astar_result_t r_inf = astar_find_path_ex(astar, m, 6, 8, 22, 8, ASTAR_MODE_EXACT, false, false, wps_inf, ASTAR_MAX_WAYPOINTS);
    astar_result_t r_veh = astar_find_path_ex(astar, m, 6, 8, 22, 8, ASTAR_MODE_EXACT, false, true,  wps_veh, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r_inf.status, ASTAR_OK);
    ASSERT_EQ_INT(r_veh.status, ASTAR_OK);

    int inf_forest_steps = 0, veh_forest_steps = 0;
    for (int i = 0; i < r_inf.count; i++) {
        if (map_get_terrain(m, (int)wps_inf[i].x, (int)wps_inf[i].y) == TERRAIN_FOREST) inf_forest_steps++;
    }
    for (int i = 0; i < r_veh.count; i++) {
        if (map_get_terrain(m, (int)wps_veh[i].x, (int)wps_veh[i].y) == TERRAIN_FOREST) veh_forest_steps++;
    }
    // Infantry cuts straight through forest; vehicle detours around dense forest
    ASSERT_TRUE(inf_forest_steps >= 6);
    ASSERT_TRUE(veh_forest_steps < inf_forest_steps);

    // Cover & exposure checks
    ASSERT_NEAR(map_tile_cover_dmg(m, 5, 5, false, false), 0.28f, 0.02); // trench direct infantry
    ASSERT_NEAR(map_tile_cover_dmg(m, 5, 5, false, true),  0.75f, 0.02); // trench vulnerable to indirect artillery
    ASSERT_NEAR(map_tile_cover_dmg(m, 5, 6, false, false), 1.20f, 0.02); // road exposed
    ASSERT_TRUE(map_tile_speed_mult(m, 12, 8, false) > map_tile_speed_mult(m, 12, 8, true) * 1.8f);

    free(astar); free(m);
}

static void test_m3a_forest_props_destruction_and_los(void) {
    map_t* m = calloc(1, sizeof(map_t));
    ASSERT_TRUE(m != NULL);
    map_init(m, 24, 16, TERRAIN_GRASS);

    // 4-tile standing forest wall at x=8..11, y=8 -> blocks LOS (> 2 standing intermediate forest tiles)
    for (int x = 8; x <= 11; x++) {
        map_set_terrain(m, x, 8, TERRAIN_FOREST);
        ASSERT_TRUE(map_tile_has_standing_tree(m, x, 8));
    }
    ASSERT_TRUE(!astar_los_clear_ex(m, 5.5f, 8.5f, 15.5f, 8.5f, -1, -1));
    ASSERT_NEAR(map_tile_cover_dmg(m, 9, 8, false, false), 0.48f, 0.02);

    // Blast two standing trees into stumps -> <= 2 standing trees left -> LOS opens & cover degrades
    ASSERT_TRUE(map_damage_prop(m, 9, 8, 100));
    ASSERT_TRUE(map_damage_prop(m, 10, 8, 100));
    ASSERT_EQ_INT(m->prop_kind[8 * m->w + 9], PROP_STUMP);
    ASSERT_TRUE(!map_tile_has_standing_tree(m, 9, 8));
    ASSERT_TRUE(astar_los_clear_ex(m, 5.5f, 8.5f, 15.5f, 8.5f, -1, -1));
    ASSERT_NEAR(map_tile_cover_dmg(m, 9, 8, false, false), 0.82f, 0.02);

    free(m);
}

static void test_m3a_buildings_stages_collapse_and_passability(void) {
    map_t* m = calloc(1, sizeof(map_t));
    ASSERT_TRUE(m != NULL);
    map_init(m, 24, 24, TERRAIN_GRASS);

    int b = map_add_building(m, 10, 10, BLDG_HOUSE, DEPOT_FACTION_NEUTRAL, 0u);
    ASSERT_TRUE(b >= 0);
    ASSERT_EQ_INT(m->bldg_at[10 * m->w + 10], b);
    ASSERT_TRUE(!map_is_passable(m, 10, 10));
    ASSERT_TRUE(!astar_los_clear_ex(m, 7.5f, 10.5f, 13.5f, 10.5f, -1, -1));
    // Ignoring building b allows LOS from/to garrisoned building
    ASSERT_TRUE(astar_los_clear_ex(m, 10.5f, 10.5f, 13.5f, 10.5f, b, -1));

    // 4 progressive stages: 0=INTACT (>70%), 1=DAMAGED (36..70%), 2=SHELL (1..35%), 3=COLLAPSED (0)
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[b]), 0);
    ASSERT_TRUE(!map_damage_building(m, b, 80.0f)); // 200 -> 120 (60%)
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[b]), 1);
    ASSERT_TRUE(!map_damage_building(m, b, 70.0f)); // 120 -> 50 (25%)
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[b]), 2);
    ASSERT_TRUE(!map_is_passable(m, 10, 10)); // shell still stands & is garrisonable

    uint32_t gen_before = m->generation;
    ASSERT_TRUE(map_damage_building(m, b, 80.0f)); // collapses!
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[b]), 3);
    ASSERT_TRUE(!m->buildings[b].active);
    ASSERT_EQ_INT(m->bldg_at[10 * m->w + 10], -1);
    ASSERT_EQ_INT(map_get_terrain(m, 10, 10), TERRAIN_RUBBLE);
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 10], PROP_SCRAP);
    ASSERT_TRUE(m->scrap[10 * m->w + 10] >= 30u);
    ASSERT_TRUE(map_is_passable(m, 10, 10));
    ASSERT_TRUE(m->generation > gen_before);
    ASSERT_TRUE(astar_los_clear_ex(m, 7.5f, 10.5f, 13.5f, 10.5f, -1, -1));

    // 2x2 Warehouse footprint check
    int wh = map_add_building(m, 14, 14, BLDG_WAREHOUSE, 1u, 0u);
    ASSERT_TRUE(wh >= 0);
    ASSERT_TRUE(!map_is_passable(m, 14, 14) && !map_is_passable(m, 15, 15));
    ASSERT_TRUE(map_damage_building(m, wh, 500.0f));
    ASSERT_TRUE(map_is_passable(m, 14, 14) && map_is_passable(m, 15, 15));

    free(m);
}

static void test_m3a_temperature_freeze_mud_and_river(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    ASSERT_TRUE(m && astar);

    map_init(m, 24, 16, TERRAIN_GRASS);
    astar_ctx_init(astar);
    map_set_terrain(m, 4, 4, TERRAIN_MUD);
    for (int y = 0; y < 16; y++) {
        map_set_terrain(m, 12, y, TERRAIN_WATER);
    }

    ASSERT_TRUE(!map_is_mud_frozen(m));
    ASSERT_TRUE(!map_is_river_frozen(m));
    ASSERT_TRUE(!map_is_passable(m, 12, 8));
    float mud_warm = map_tile_speed_mult(m, 4, 4, true);

    // -3 C: mud freezes (equilibrium ~0.42 >= 0.35), river stays liquid (< 0.70)
    for (int t = 0; t < 600; t++) map_update_temperature(m, -3.0f, 1.0f / 60.0f);
    ASSERT_TRUE(map_is_mud_frozen(m));
    ASSERT_TRUE(!map_is_river_frozen(m));
    ASSERT_TRUE(!map_is_passable(m, 12, 8));
    ASSERT_TRUE(map_tile_speed_mult(m, 4, 4, true) > mud_warm * 2.0f);

    // -12 C: river freezes solid (>= 0.70), map_update_temperature reports flip & A* crosses river
    bool flipped = false;
    for (int t = 0; t < 600; t++) {
        if (map_update_temperature(m, -12.0f, 1.0f / 60.0f)) flipped = true;
    }
    ASSERT_TRUE(flipped);
    ASSERT_TRUE(map_is_river_frozen(m));
    ASSERT_TRUE(map_is_passable(m, 12, 8));

    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t r = astar_find_path_ex(astar, m, 8, 8, 16, 8, ASTAR_MODE_EXACT, false, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r.status, ASTAR_OK);

    // Cracking ice turns tile back to impassable water and increments map generation
    uint32_t g0 = m->generation;
    map_break_ice(m, 12, 8, 0.5f);
    ASSERT_TRUE(m->generation > g0);
    ASSERT_TRUE(!map_is_passable(m, 12, 8));
    ASSERT_TRUE(map_is_passable(m, 12, 10)); // nearby unbroken ice still passable

    free(astar); free(m);
}

static void test_m3a_new_unit_classes_and_ballistics(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 40, 24, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    ASSERT_TRUE(!unit_is_vehicle(UNIT_SOLDIER) && !unit_is_vehicle(UNIT_MG) &&
                !unit_is_vehicle(UNIT_SNIPER) && !unit_is_vehicle(UNIT_MEDIC));
    ASSERT_TRUE(unit_is_vehicle(UNIT_TANK) && unit_is_vehicle(UNIT_ARTILLERY) && unit_is_vehicle(UNIT_SUPPLY));
    ASSERT_NEAR(unit_min_attack_range(UNIT_ARTILLERY), 4.0f, 1e-4);
    ASSERT_NEAR(unit_attack_range(UNIT_ARTILLERY), 14.5f, 1e-4);
    ASSERT_NEAR(unit_heal_aura_range(UNIT_MEDIC), 2.5f, 1e-4);

    // 1. MG heavy suppression & movement setup penalty (2.0x slower when moving >= 0.35)
    int mg_still = units_spawn(w, m, UNIT_MG, 0, 5.5f, 4.5f);
    int mg_move  = units_spawn(w, m, UNIT_MG, 0, 5.5f, 8.5f);
    int tg1 = units_spawn(w, m, UNIT_SOLDIER, 1, 11.5f, 4.5f);
    int tg2 = units_spawn(w, m, UNIT_SOLDIER, 1, 11.5f, 8.5f);
    ASSERT_TRUE(mg_still >= 0 && mg_move >= 0 && tg1 >= 0 && tg2 >= 0);
    w->units[tg1].ammo = 0; w->units[tg2].ammo = 0;
    w->units[mg_move].vx = 1.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[tg1].suppression >= 20.0f);
    ASSERT_TRUE(w->units[mg_move].fire_cd > w->units[mg_still].fire_cd * 1.8f);

    // 2. Sniper: high anti-infantry damage (44), bounces off heavy tank armor (~0.15x), fast in forest (0.90x)
    units_init(w);
    int sn1 = units_spawn(w, m, UNIT_SNIPER, 0, 4.5f, 4.5f);
    int e_inf = units_spawn(w, m, UNIT_SOLDIER, 1, 13.5f, 4.5f); // 9.0 tiles <= 10.5
    int sn2 = units_spawn(w, m, UNIT_SNIPER, 0, 4.5f, 12.5f);
    int e_tk  = units_spawn(w, m, UNIT_TANK, 1, 13.5f, 12.5f);
    ASSERT_TRUE(sn1 >= 0 && e_inf >= 0 && sn2 >= 0 && e_tk >= 0);
    w->units[e_inf].ammo = 0; w->units[e_tk].ammo = 0;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(100.0f - w->units[e_inf].hp >= 40.0f);
    ASSERT_TRUE(300.0f - w->units[e_tk].hp <= 3.0f); // bounced off heavy tank armor!

    // 3. Artillery: shoots INDIRECTLY OVER a solid rock wall at 11.0 tiles, ignores targets inside min_range (< 4.0)
    units_init(w);
    for (int y = 0; y < 24; y++) map_set_terrain(m, 14, y, TERRAIN_ROCK);
    int arty = units_spawn(w, m, UNIT_ARTILLERY, 0, 8.5f, 12.5f);
    int too_close = units_spawn(w, m, UNIT_SOLDIER, 1, 11.0f, 12.5f); // 2.5 < 4.0 min range
    int far_tgt   = units_spawn(w, m, UNIT_SOLDIER, 1, 19.5f, 12.5f); // 11.0 across rock wall!
    ASSERT_TRUE(arty >= 0 && too_close >= 0 && far_tgt >= 0);
    w->units[too_close].ammo = 0; w->units[far_tgt].ammo = 0;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[too_close].hp, 100.0f, 1e-3); // ignored inside min_range
    ASSERT_TRUE(w->units[far_tgt].hp < 100.0f);        // hit over rock wall!
    ASSERT_EQ_INT(w->tracers[w->tracer_count - 1].kind, 4);

    // 4. Medic heals wounded friendly infantry & auto-moves toward nearby wounded ally
    map_init(m, 32, 20, TERRAIN_GRASS);
    units_init(w);
    int med = units_spawn(w, m, UNIT_MEDIC, 0, 6.5f, 10.5f);
    int wnd = units_spawn(w, m, UNIT_SOLDIER, 0, 10.5f, 10.5f); // 4.0 tiles away (<= 6.0 auto-rush)
    ASSERT_TRUE(med >= 0 && wnd >= 0);
    w->units[wnd].hp = 40.0f;
    w->units[wnd].suppression = 50.0f;
    for (int t = 0; t < 240; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[wnd].hp > 60.0f);
    ASSERT_TRUE(w->units[med].x > 7.5f); // auto-rushed toward wounded soldier

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_garrison_capture_collapse_and_mixed_rmb(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 24, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // Empty enemy bunker (fac 1) -> mixed infantry+tank RMB: infantry enters & captures, tank does NOT attack it
    int bnk = map_add_building(m, 14, 10, BLDG_BUNKER, 1u, 0u);
    int hse = map_add_building(m, 14, 16, BLDG_HOUSE, DEPOT_FACTION_NEUTRAL, 0u);
    int cnt = map_add_building(m, 22, 10, BLDG_CANTEEN, 0u, 0u);
    ASSERT_TRUE(bnk >= 0 && hse >= 0 && cnt >= 0);

    // Mixed selection on neutral house: soldier enters, tank moves beside without setting target_bldg!
    int s0 = units_spawn(w, m, UNIT_SOLDIER, 0, 12.5f, 16.5f);
    int tk = units_spawn(w, m, UNIT_TANK, 0, 11.5f, 16.5f);
    ASSERT_TRUE(s0 >= 0 && tk >= 0);
    w->units[s0].selected = true;
    w->units[tk].selected = true;
    units_order_building_interact(w, m, astar, q, hse);
    ASSERT_EQ_INT(w->units[s0].enter_bldg, hse);
    ASSERT_EQ_INT(w->units[tk].target_bldg, -1); // safety: tank must NOT shoot house infantry is entering!

    for (int t = 0; t < 90; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[s0].garrison_bldg, hse);
    ASSERT_EQ_INT(m->buildings[hse].occupant_count, 1);
    ASSERT_EQ_INT(m->buildings[hse].faction, 0u);
    ASSERT_NEAR(m->buildings[hse].hp, m->buildings[hse].hp_max, 1e-3); // untouched by friendly tank!

    // [K] eject puts soldier cleanly on a passable adjacent tile
    units_eject_garrison_selected(w, m);
    ASSERT_EQ_INT(w->units[s0].garrison_bldg, -1);
    ASSERT_EQ_INT(m->buildings[hse].occupant_count, 0);
    ASSERT_TRUE(map_is_passable(m, (int)floorf(w->units[s0].x), (int)floorf(w->units[s0].y)));

    // Infantry captures empty enemy bunker (faction flips 1 -> 0) and gets +1.5 range bonus (5.5 + 1.5 = 7.0)
    w->units[tk].selected = false;
    w->units[s0].x = 12.8f; w->units[s0].y = 10.5f;
    units_order_building_interact(w, m, astar, q, bnk);
    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[s0].garrison_bldg, bnk);
    ASSERT_EQ_INT(m->buildings[bnk].faction, 0u);

    // Enemy soldier at 6.5 tiles (> 5.5 base range, <= 7.0 garrison range!) gets shot by garrisoned s0
    int e0 = units_spawn(w, m, UNIT_SOLDIER, 1, 21.0f, 10.5f);
    ASSERT_TRUE(e0 >= 0);
    w->units[e0].ammo = 0;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[e0].hp < 100.0f);

    // Collapse building with garrison inside -> 70% hp_max damage, survivor ejected onto TERRAIN_RUBBLE
    int e_tk = units_spawn(w, m, UNIT_TANK, 1, 10.5f, 10.5f);
    ASSERT_TRUE(e_tk >= 0);
    w->units[s0].hp = 100.0f;
    m->buildings[bnk].hp = 40.0f; // 1 tank shot collapses it
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!m->buildings[bnk].active);
    ASSERT_EQ_INT(map_get_terrain(m, 14, 10), TERRAIN_RUBBLE);
    ASSERT_EQ_INT(w->units[s0].garrison_bldg, -1);
    ASSERT_TRUE(w->units[s0].hp <= 35.0f); // suffered ~70% collapse trauma

    // Canteen 5.5-tile morale aura works when INTACT, disabled when reduced to SHELL (<= 35%)
    int tired = units_spawn(w, m, UNIT_SOLDIER, 0, 25.0f, 10.5f); // 3.0 tiles from canteen (22,10)
    ASSERT_TRUE(tired >= 0);
    w->units[tired].morale = 50.0f;
    w->units[tired].supply = 0.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[tired].morale > 50.05f); // canteen lifts morale even at 0 supply!
    m->buildings[cnt].hp = m->buildings[cnt].hp_max * 0.25f; // Stage 2 SHELL -> kitchen roof gone
    float m_shell0 = w->units[tired].morale;
    w->units[tired].supply = 0.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[tired].morale < m_shell0); // aura disabled in SHELL!

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_weather_cold_thaw_and_prop_crush(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(m && astar && q && w);

    map_init(m, 32, 28, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // 1. FOG cuts direct-fire range (0.65x -> soldier 5.5*0.65=3.575) but does NOT cut artillery range (14.5)
    w->weather.kind = WEATHER_FOG;
    w->weather.auto_weather = false;
    int s0 = units_spawn(w, m, UNIT_SOLDIER, 0, 6.5f, 3.5f);
    int e_mid = units_spawn(w, m, UNIT_SOLDIER, 1, 11.0f, 3.5f); // 4.5 tiles from s0 (> 3.575 fog), > 19 tiles from arty
    int arty = units_spawn(w, m, UNIT_ARTILLERY, 0, 6.5f, 23.5f);
    int e_far = units_spawn(w, m, UNIT_SOLDIER, 1, 19.5f, 23.5f); // 13.0 tiles from arty (<= 14.5!)
    ASSERT_TRUE(s0 >= 0 && e_mid >= 0 && arty >= 0 && e_far >= 0);
    w->units[e_mid].ammo = 0; w->units[e_far].ammo = 0;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[e_mid].hp, 100.0f, 1e-3); // blocked by fog!
    ASSERT_TRUE(w->units[e_far].hp < 100.0f);      // artillery unaffected!

    // 2. Deep freeze (-12 C) drains exposed morale while canteen shields it; thawing river ejects unit safely
    units_init(w);
    w->weather.kind = WEATHER_CLEAR;
    w->weather.auto_temp = false;
    m->temperature_c = -12.0f;
    m->freeze_level = 1.0f;
    for (int y = 0; y < 24; y++) map_set_terrain(m, 16, y, TERRAIN_WATER);

    int exposed = units_spawn(w, m, UNIT_SOLDIER, 0, 4.5f, 4.5f);
    int on_ice  = units_spawn(w, m, UNIT_SOLDIER, 0, 16.5f, 12.5f); // valid on frozen water!
    ASSERT_TRUE(exposed >= 0 && on_ice >= 0);
    w->units[exposed].morale = 70.0f;
    w->units[exposed].supply = 0.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float m_cold_drop = 70.0f - w->units[exposed].morale;
    ASSERT_TRUE(m_cold_drop > 0.025f); // cold + no supply drains noticeably faster than warm

    // Thaw river (+12 C) -> unit standing on water must be safely pushed onto passable shore
    w->weather.manual_temp_step = 1u; /* +12 C target */
    for (int t = 0; t < 900; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!map_is_river_frozen(m));
    ASSERT_TRUE(map_is_passable(m, (int)floorf(w->units[on_ice].x), (int)floorf(w->units[on_ice].y)));

    // 3. Heavy tank driving through forest crushes standing tree into PROP_STUMP
    map_init(m, 24, 16, TERRAIN_GRASS);
    units_init(w);
    map_set_terrain(m, 10, 8, TERRAIN_FOREST);
    ASSERT_TRUE(map_tile_has_standing_tree(m, 10, 8));
    int tk = units_spawn(w, m, UNIT_TANK, 0, 8.5f, 8.5f);
    ASSERT_TRUE(tk >= 0);
    w->units[tk].selected = true;
    units_order_move(w, m, astar, q, 10, 8);
    for (int t = 0; t < 240; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(m->prop_kind[8 * m->w + 10], PROP_STUMP);

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_osc_new_events_and_no_test_spawn(void) {
    uint8_t buf[128];
    // /iso/collapse ,iff (16 + 8 + 12 = 36 bytes)
    size_t clen = osc_encode_iff(buf, sizeof(buf), "/iso/collapse", 0, 0.25f, 0.9f);
    ASSERT_EQ_INT(clen, 36);
    ASSERT_EQ_INT(clen % 4, 0);

    // /iso/weather ,ifi -> use osc_encode_iffi or custom; spec uses [int kind, float intensity, int thunder]
    osc_audio_t audio;
    osc_audio_init(&audio, "127.0.0.1", 57120, false);
    ASSERT_EQ_INT(audio.sc_pid, -1); // init must NEVER spawn sclang
    audio.enabled = true;            // dry-count mode (sock_fd == -1)

    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(w != NULL);
    units_init(w);
    iso_vec2_t cam = iso_world_to_screen(64.0f, 64.0f);

    // Emit all 5 fire weapon kinds (rifle/cannon/mg/sniper/arty) + collapse + thunder at same timestamp
    for (uint8_t wk = 0; wk < 5u; wk++) {
        w->audio_events[w->audio_event_count++] = (audio_event_t){
            .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_FIRE, .subtype = wk, .flag = 0u
        };
    }
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_COLLAPSE, .subtype = 0u, .flag = 1u
    };
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 64.0f, .wy = 64.0f, .kind = AUDIO_EVT_WEATHER, .subtype = WEATHER_STORM, .flag = 1u
    };

    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 30.0);
    ASSERT_EQ_INT(w->audio_event_count, 0);
    // All 7 distinct event categories (5 weapons + collapse + weather thunder) emit independently!
    ASSERT_EQ_INT(audio.packets_sent, 7);

    // Direct weather helper emits cleanly without spawning sclang
    osc_audio_send_weather(&audio, WEATHER_RAIN, 0.7f, 0);
    ASSERT_EQ_INT(audio.packets_sent, 8);
    ASSERT_EQ_INT(audio.sc_pid, -1);

    osc_audio_shutdown(&audio);
    free(w);
}

static void test_m3a_fix_bldg_friendly_fire_and_capture(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    // 1. Mixed infantry + tank RMB on EMPTY enemy bunker: infantry enters, tank must NOT target it
    int bid = map_add_building(m, 14, 10, BLDG_BUNKER, 1u, 0u);
    ASSERT_TRUE(bid >= 0);
    int sol = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 10.5f);
    int tnk = units_spawn(w, m, UNIT_TANK, 0u, 10.5f, 10.5f);
    ASSERT_TRUE(sol >= 0 && tnk >= 0);
    w->units[sol].selected = true;
    w->units[tnk].selected = true;

    units_order_building_interact(w, m, astar, q, bid);
    ASSERT_EQ_INT(w->units[sol].enter_bldg, bid);
    ASSERT_EQ_INT(w->units[tnk].target_bldg, -1);

    // 2. Separate allied tank already targeting empty enemy bunker stops firing once friendly infantry captures it
    int tnk2 = units_spawn(w, m, UNIT_TANK, 0u, 8.5f, 10.5f);
    ASSERT_TRUE(tnk2 >= 0);
    w->units[tnk2].target_bldg = (int8_t)bid;
    w->units[tnk2].fire_cd = 1.5f;

    // Tick until soldier enters and captures bunker
    for (int t = 0; t < 120 && w->units[sol].garrison_bldg != bid; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_EQ_INT(w->units[sol].garrison_bldg, bid);
    ASSERT_EQ_INT(m->buildings[bid].faction, 0);
    ASSERT_EQ_INT(w->units[tnk2].target_bldg, -1);

    // Even if target_bldg is forced on a friendly building, step 4a must cancel it and deal zero damage
    float hp_before = m->buildings[bid].hp;
    w->units[tnk2].target_bldg = (int8_t)bid;
    w->units[tnk2].fire_cd = 0.0f;
    for (int t = 0; t < 60; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_EQ_INT(w->units[tnk2].target_bldg, -1);
    ASSERT_TRUE(fabsf(m->buildings[bid].hp - hp_before) < 1e-3f);

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_fix_arty_ice_crack_min_range_and_splash(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->weather.auto_temp = false;
    w->weather.manual_temp_step = 3u;
    m->temperature_c = -12.0f;
    m->freeze_level = 1.0f;

    // 1. Artillery shell on frozen river must crack multiple adjacent ice tiles (r ~ 1.25)
    for (int y = 8; y <= 14; y++) {
        for (int x = 16; x <= 20; x++) {
            map_set_terrain(m, x, y, TERRAIN_WATER);
        }
    }
    int arty = units_spawn(w, m, UNIT_ARTILLERY, 0u, 8.5f, 11.5f);
    int esol = units_spawn(w, m, UNIT_SOLDIER, 1u, 18.5f, 11.5f);
    ASSERT_TRUE(arty >= 0 && esol >= 0);
    w->units[arty].fire_cd = 0.0f;
    for (int t = 0; t < 20 && w->total_shots_fired == 0u; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(w->total_shots_fired > 0u);
    int broken = 0;
    for (int y = 9; y <= 13; y++) {
        for (int x = 16; x <= 20; x++) {
            if (m->ice_broken[y * m->w + x]) broken++;
        }
    }
    ASSERT_TRUE(broken >= 4);

    // 2. Friendly heavy splash beside a friendly-occupied building must NOT damage the friendly building
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->weather.auto_temp = false;
    w->weather.manual_temp_step = 1u;
    m->temperature_c = 12.0f;
    m->freeze_level = 0.0f;
    int fhouse = map_add_building(m, 15, 15, BLDG_HOUSE, 0u, 0u);
    int fsol = units_spawn(w, m, UNIT_SOLDIER, 0u, 14.5f, 15.5f);
    w->units[fsol].selected = true;
    units_order_building_interact(w, m, astar, q, fhouse);
    for (int t = 0; t < 60 && w->units[fsol].garrison_bldg != fhouse; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_EQ_INT(w->units[fsol].garrison_bldg, fhouse);
    w->units[fsol].ammo = 0u; /* only tank fires */
    int ftank = units_spawn(w, m, UNIT_TANK, 0u, 10.5f, 17.0f);
    int esol2 = units_spawn(w, m, UNIT_SOLDIER, 1u, 15.5f, 17.0f);
    ASSERT_TRUE(ftank >= 0 && esol2 >= 0);
    w->units[esol2].ammo = 0u; /* enemy must not shoot our house */
    w->units[ftank].fire_cd = 0.0f;
    float house_hp0 = m->buildings[fhouse].hp;
    for (int t = 0; t < 30 && w->total_shots_fired == 0u; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(w->total_shots_fired > 0u);
    ASSERT_TRUE(fabsf(m->buildings[fhouse].hp - house_hp0) < 1e-3f);

    // 3. Artillery inside min_range (< 4.0) given RMB on enemy bunker retreats to firing range
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ebnk = map_add_building(m, 16, 16, BLDG_BUNKER, 1u, 0u);
    int a2 = units_spawn(w, m, UNIT_ARTILLERY, 0u, 14.5f, 16.5f);
    ASSERT_TRUE(ebnk >= 0 && a2 >= 0);
    w->units[a2].selected = true;
    units_order_building_interact(w, m, astar, q, ebnk);
    ASSERT_TRUE(w->units[a2].state == UNIT_STATE_MOVING || w->units[a2].path_pending);
    for (int t = 0; t < 240; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    float adist = hypotf(w->units[a2].x - 16.5f, w->units[a2].y - 16.5f);
    ASSERT_TRUE(adist >= 3.9f);

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_fix_target_bldg_cancels_pending_path(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);

    int ebnk = map_add_building(m, 18, 12, BLDG_BUNKER, 1u, 0u);
    ASSERT_TRUE(ebnk >= 0);
    // Fill path queue with 70 priority requests ahead of tank so tank stays pending past step 1 (>64 budget)
    for (int d = 0; d < 70; d++) {
        int du = units_spawn(w, m, UNIT_SOLDIER, 0u, 2.5f + (float)(d % 8) * 0.6f, 2.5f + (float)(d / 8) * 0.6f);
        ASSERT_TRUE(du >= 0);
        w->units[du].path_pending = true;
        path_queue_enqueue_ex(q, (uint16_t)du, 28, 28, 0.5f, 0.5f, true, false);
    }
    int tnk = units_spawn(w, m, UNIT_TANK, 0u, 13.5f, 12.5f);
    ASSERT_TRUE(tnk >= 0);
    w->units[tnk].target_bldg = (int8_t)ebnk;
    w->units[tnk].state = UNIT_STATE_MOVING;
    w->units[tnk].path_pending = true;
    path_queue_enqueue_ex(q, (uint16_t)tnk, 17, 12, 0.5f, 0.5f, false, true);

    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[tnk].state, UNIT_STATE_IDLE);
    ASSERT_TRUE(!w->units[tnk].path_pending);
    ASSERT_EQ_INT(q->unit_slot[tnk], -1);

    free(w); free(q); free(astar); free(m);
}

static void test_m3a_fix_osc_shutdown_process_group(void) {
#ifdef _WIN32
    // Windows uses Win32 handles + Winsock2: verify clean socket open and shutdown
    osc_audio_t audio;
    osc_audio_init(&audio, "127.0.0.1", 57128, true);
    ASSERT_TRUE(audio.enabled);
    ASSERT_TRUE(audio.sock_fd >= 0);
    osc_audio_shutdown(&audio);
    ASSERT_TRUE(!audio.enabled);
    ASSERT_EQ_INT(audio.sock_fd, -1);
    ASSERT_EQ_INT(audio.sc_pid, -1);
#else
    // Leader dies immediately while grandchild stays alive in same process group (scsynth pattern)
    pid_t pid = fork();
    ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        (void)setpgid(0, 0);
        pid_t gc = fork();
        if (gc == 0) {
            signal(SIGTERM, SIG_IGN);
            sleep(15);
            _exit(0);
        }
        _exit(0);
    }
    (void)setpgid(pid, pid);
    struct timespec ts = { .tv_sec = 0, .tv_nsec = 80000000L }; /* 80ms: leader exits, grandchild alive */
    nanosleep(&ts, NULL);
    ASSERT_TRUE(kill(-pid, 0) == 0);

    osc_audio_t audio;
    osc_audio_init(&audio, "127.0.0.1", 57128, false);
    audio.sc_pid = (int)pid;
    osc_audio_shutdown(&audio);

    struct timespec ts2 = { .tv_sec = 0, .tv_nsec = 40000000L };
    nanosleep(&ts2, NULL);
    int alive = (kill(-pid, 0) == 0);
    if (alive) {
        (void)kill(-pid, SIGKILL);
        nanosleep(&ts2, NULL);
    }
    ASSERT_TRUE(!alive);
#endif
}

static void test_m3ap_elevation_astar_cliffs_and_los(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);

    // Build an east-side h=2 plateau from x=12..24, y=2..28, leaving a h=1 ramp ONLY at x=11, y=20..22
    for (int y = 2; y <= 28; y++) {
        for (int x = 12; x <= 24; x++) {
            map_set_height(m, x, y, 2u);
        }
    }
    for (int y = 20; y <= 22; y++) {
        map_set_height(m, 11, y, 1u);
    }

    // 1. Direct orthogonal and diagonal cliff |dh|==2 must NOT be traversable
    ASSERT_TRUE(!map_step_traversable(m, 11, 10, 12, 10));
    ASSERT_TRUE(!map_step_traversable(m, 11, 10, 12, 11));
    ASSERT_TRUE(map_step_traversable(m, 10, 21, 11, 21));
    ASSERT_TRUE(map_step_traversable(m, 11, 21, 12, 21));
    ASSERT_TRUE(!astar_segment_clear(m, 8.5f, 10.5f, 15.5f, 10.5f));

    // 2. A* from (8, 10) [h=0] to (16, 10) [h=2] must detour down to the y=20..22 ramp
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    astar_result_t r = astar_find_path_ex(astar, m, 8, 10, 16, 10, ASTAR_MODE_EXACT, true, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(r.status, ASTAR_OK);
    bool used_ramp = false;
    for (uint16_t i = 0; i < r.count; i++) {
        if (wps[i].y >= 19.5f) used_ramp = true;
        if (i > 0) {
            ASSERT_TRUE(astar_segment_clear(m, wps[i - 1].x, wps[i - 1].y, wps[i].x, wps[i].y));
        }
    }
    ASSERT_TRUE(used_ramp);

    // 3. Uphill climb cost exceeds flat cost, and vehicle uphill penalty exceeds infantry penalty
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_result_t flat_inf = astar_find_path_ex(astar, m, 4, 10, 10, 10, ASTAR_MODE_EXACT, false, false, wps, ASTAR_MAX_WAYPOINTS);
    astar_result_t flat_veh = astar_find_path_ex(astar, m, 4, 10, 10, 10, ASTAR_MODE_EXACT, false, true, wps, ASTAR_MAX_WAYPOINTS);
    for (int x = 6; x <= 7; x++) map_set_height(m, x, 10, 1u);
    for (int x = 8; x <= 11; x++) map_set_height(m, x, 10, 2u);
    astar_result_t up_inf = astar_find_path_ex(astar, m, 4, 10, 10, 10, ASTAR_MODE_EXACT, false, false, wps, ASTAR_MAX_WAYPOINTS);
    astar_result_t up_veh = astar_find_path_ex(astar, m, 4, 10, 10, 10, ASTAR_MODE_EXACT, false, true, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_TRUE(up_inf.total_cost > flat_inf.total_cost);
    ASSERT_TRUE((up_veh.total_cost - flat_veh.total_cost) > (up_inf.total_cost - flat_inf.total_cost));

    // 4. 3D Ridge LOS: h=2 ridge between two h=0 tiles blocks direct LOS, while h=2 crest sees down to h=0
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 4; y <= 24; y++) {
        map_set_height(m, 14, y, 1u);
        map_set_height(m, 15, y, 2u);
        map_set_height(m, 16, y, 1u);
    }
    ASSERT_TRUE(!astar_los_clear_ex(m, 10.5f, 12.5f, 20.5f, 12.5f, -1, -1));
    ASSERT_TRUE(astar_los_clear_ex(m, 15.5f, 12.5f, 20.5f, 12.5f, -1, -1));

    free(astar); free(m);
}

static void test_m3ap_demo_height_invariants_and_raycast(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    map_generate_demo(m, 128, 128, 42u);
    astar_ctx_init(astar);

    int h_counts[MAP_MAX_HEIGHT + 1];
    memset(h_counts, 0, sizeof(h_counts));
    for (int y = 0; y < m->h; y++) {
        for (int x = 0; x < m->w; x++) {
            uint8_t h = map_get_height(m, x, y);
            ASSERT_TRUE(h <= MAP_MAX_HEIGHT);
            h_counts[h]++;
            if (map_get_terrain(m, x, y) == TERRAIN_WATER) {
                ASSERT_EQ_INT(h, 0);
            }
        }
    }
    // Demo map must visibly use lowlands, urban terraces, AND elevated 4..8 ridges
    ASSERT_TRUE(h_counts[0] > 200);
    ASSERT_TRUE(h_counts[1] > 1500);
    ASSERT_TRUE(h_counts[2] > 1000);
    ASSERT_TRUE(h_counts[3] > 500);
    int high_tiles = 0, peak_tiles = 0, max_h = 0;
    for (int lvl = 0; lvl <= (int)MAP_MAX_HEIGHT; lvl++) {
        if (h_counts[lvl] > 0) max_h = lvl;
        if (lvl >= 4) high_tiles += h_counts[lvl];
        if (lvl >= 6) peak_tiles += h_counts[lvl];
    }
    ASSERT_TRUE(max_h >= 6);
    ASSERT_TRUE(high_tiles > 2000);
    ASSERT_TRUE(peak_tiles > 300);

    // Every ROAD/DEPOT must step smoothly (|dh| <= 1) along adjacent roads/depots
    for (int y = 0; y < m->h; y++) {
        for (int x = 0; x < m->w; x++) {
            terrain_t t = map_get_terrain(m, x, y);
            if (t != TERRAIN_ROAD && t != TERRAIN_DEPOT) continue;
            int h = (int)map_get_height(m, x, y);
            if (x + 1 < m->w) {
                terrain_t rt = map_get_terrain(m, x + 1, y);
                if (rt == TERRAIN_ROAD || rt == TERRAIN_DEPOT) {
                    ASSERT_TRUE(abs(h - (int)map_get_height(m, x + 1, y)) <= 1);
                }
            }
            if (y + 1 < m->h) {
                terrain_t dt = map_get_terrain(m, x, y + 1);
                if (dt == TERRAIN_ROAD || dt == TERRAIN_DEPOT) {
                    ASSERT_TRUE(abs(h - (int)map_get_height(m, x, y + 1)) <= 1);
                }
            }
        }
    }

    // Cast shadows precomputed on demo map with substantial hill shadow relief
    ASSERT_EQ_INT((int)m->light_generation, (int)m->generation);
    int shadowed_verts = 0;
    int nv = (m->w + 1) * (m->h + 1);
    for (int vi = 0; vi < nv; vi++) {
        if (m->vshadow[vi] < 0.90f) shadowed_verts++;
    }
    ASSERT_TRUE(shadowed_verts >= 500);

    // Every active building footprint (including 2x2 warehouses) must be level in height & corners
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        if (!bl->active) continue;
        uint8_t h0 = map_get_height(m, bl->tx, bl->ty);
        for (int dy = 0; dy < (int)bl->h; dy++) {
            for (int dx = 0; dx < (int)bl->w; dx++) {
                ASSERT_EQ_INT(map_get_height(m, bl->tx + dx, bl->ty + dy), h0);
                float bch[4];
                map_tile_corner_heights(m, bl->tx + dx, bl->ty + dy, bch);
                for (int k = 0; k < 4; k++) ASSERT_NEAR(bch[k], (float)h0, 1e-4);
            }
        }
    }

    // Frozen river crossing (-12C) must still allow direct A* across river banks (|dh| <= 1)
    m->temperature_c = -12.0f;
    m->freeze_level = 1.0f;
    m->generation++;
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];
    // Pick a river row away from the bridges (y = 48)
    int rx = 64;
    for (int x = 40; x < 90; x++) {
        if (map_get_terrain(m, x, 48) == TERRAIN_WATER) { rx = x; break; }
    }
    astar_result_t fr = astar_find_path_ex(astar, m, rx - 3, 48, rx + 7, 48, ASTAR_MODE_EXACT, false, false, wps, ASTAR_MAX_WAYPOINTS);
    ASSERT_EQ_INT(fr.status, ASTAR_OK);
    ASSERT_TRUE(fr.count <= 20); /* direct crossing, not detouring to a bridge */

    // 3D cursor raycast round-trip on flat & elevated tiles (h = 0, 1, 2, 3)
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 8; y <= 14; y++) {
        for (int x = 8; x <= 14; x++) map_set_height(m, x, y, 1u);
    }
    for (int y = 9; y <= 13; y++) {
        for (int x = 9; x <= 13; x++) map_set_height(m, x, y, 2u);
    }
    for (int y = 10; y <= 12; y++) {
        for (int x = 10; x <= 12; x++) map_set_height(m, x, y, 3u);
    }
    const int pts[4][3] = { { 4, 4, 0 }, { 8, 8, 1 }, { 9, 9, 2 }, { 11, 11, 3 } };
    for (int i = 0; i < 4; i++) {
        iso_vec2_t iso = iso_world_to_screen_h((float)pts[i][0] + 0.5f, (float)pts[i][1] + 0.5f, (float)pts[i][2]);
        iso_vec2_t out = { 0 };
        ASSERT_TRUE(map_screen_to_world_h(m, iso.x, iso.y, &out));
        ASSERT_EQ_INT((int)floorf(out.x), pts[i][0]);
        ASSERT_EQ_INT((int)floorf(out.y), pts[i][1]);
    }

    free(astar); free(m);
}

static void test_m3ap_high_ground_combat_and_slopes(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. High-ground range advantage: h=2 soldier shoots h=0 enemy at d=7.0 (> flat 5.5), enemy cannot return fire
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_set_height(m, 10, 10, 2u);
    map_set_height(m, 11, 10, 1u);
    int hi = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    int lo = units_spawn(w, m, UNIT_SOLDIER, 1u, 17.5f, 10.5f); /* d = 7.0 */
    ASSERT_TRUE(hi >= 0 && lo >= 0);
    w->units[hi].fire_cd = 0.0f;
    w->units[lo].fire_cd = 0.0f;
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[lo].hp < w->units[lo].hp_max);   /* high-ground soldier hit low enemy at 7.0! */
    ASSERT_TRUE(fabsf(w->units[hi].hp - w->units[hi].hp_max) < 1e-3f); /* low enemy out of range! */

    // 2. High-ground lethality: downhill hit deals strictly more dmg & suppression than uphill hit at equal d=3.0
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_set_height(m, 10, 10, 2u);
    map_set_height(m, 11, 10, 1u);
    int s_hi = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    int s_lo = units_spawn(w, m, UNIT_SOLDIER, 1u, 13.5f, 10.5f); /* d = 3.0, dh = +2 / -2 */
    ASSERT_TRUE(s_hi >= 0 && s_lo >= 0);
    w->units[s_hi].fire_cd = 0.0f;
    w->units[s_lo].fire_cd = 0.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float dmg_down = w->units[s_lo].hp_max - w->units[s_lo].hp;
    float dmg_up   = w->units[s_hi].hp_max - w->units[s_hi].hp;
    ASSERT_TRUE(dmg_down > 0.0f && dmg_up > 0.0f);
    ASSERT_TRUE(dmg_down > dmg_up * 1.4f); /* 1.30x vs 0.70x => 1.857x ratio */
    ASSERT_TRUE(w->units[s_lo].suppression > w->units[s_hi].suppression * 1.4f);

    // 3. Ridge blocks direct riflemen, while indirect UNIT_ARTILLERY fires cleanly over the h=2 ridge
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    for (int y = 4; y <= 24; y++) {
        map_set_height(m, 14, y, 1u);
        map_set_height(m, 15, y, 2u);
        map_set_height(m, 16, y, 1u);
    }
    int r0 = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 12.5f);
    int r1 = units_spawn(w, m, UNIT_SOLDIER, 1u, 17.5f, 12.5f); /* d=5.0 <= 5.5, separated by h=2 ridge */
    ASSERT_TRUE(r0 >= 0 && r1 >= 0);
    w->units[r0].fire_cd = 0.0f;
    w->units[r1].fire_cd = 0.0f;
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT((int)w->total_shots_fired, 0);

    int art = units_spawn(w, m, UNIT_ARTILLERY, 0u, 8.5f, 12.5f); /* d=9.0 over ridge */
    ASSERT_TRUE(art >= 0);
    w->units[art].fire_cd = 0.0f;
    for (int t = 0; t < 20 && w->total_shots_fired == 0u; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->total_shots_fired > 0u);

    // 4. Slope movement physics: tank climbing 0->1->2 ramp covers less distance than flat grass
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    for (int x = 10; x <= 12; x++) map_set_height(m, x, 10, 1u);
    for (int x = 13; x <= 18; x++) map_set_height(m, x, 10, 2u);
    int t_up   = units_spawn(w, m, UNIT_TANK, 0u, 8.5f, 10.5f);
    int t_flat = units_spawn(w, m, UNIT_TANK, 0u, 8.5f, 16.5f);
    ASSERT_TRUE(t_up >= 0 && t_flat >= 0);
    w->units[t_up].selected = true;
    units_order_move(w, m, astar, q, 16, 10);
    w->units[t_up].selected = false;
    w->units[t_flat].selected = true;
    units_order_move(w, m, astar, q, 16, 16);
    for (int t = 0; t < 150; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[t_flat].x > w->units[t_up].x + 0.15f);

    free(w); free(q); free(astar); free(m);
}

static void test_m3ap_fix_map_init_continuity_los_and_bldg_range(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. map_init MUST zero height[] (prevents stale heights across map reuse)
    map_init(m, 32, 32, TERRAIN_GRASS);
    map_set_height(m, 5, 5, 3u);
    ASSERT_EQ_INT(map_get_height(m, 5, 5), 3);
    map_init(m, 32, 32, TERRAIN_GRASS);
    ASSERT_EQ_INT(map_get_height(m, 5, 5), 0);

    // 2. map_get_height_at MUST be C0-continuous across |dh|==1 border (no 2.1px vertical snap)
    map_set_height(m, 10, 10, 1u);
    float hl = map_get_height_at(m, 9.999f, 10.5f);
    float hr = map_get_height_at(m, 10.001f, 10.5f);
    ASSERT_TRUE(fabsf(hl - hr) < 0.02f);

    // 3. astar_los_clear_ex MUST check 3D ridge elevation on exact diagonal corner crossings
    map_init(m, 32, 32, TERRAIN_GRASS);
    map_set_height(m, 10, 11, 2u);
    map_set_height(m, 11, 10, 2u);
    ASSERT_TRUE(!astar_los_clear_ex(m, 8.5f, 8.5f, 13.5f, 13.5f, -1, -1));

    // 4. units_order_building_interact MUST apply high-ground direct-fire range (-1.5 uphill => eff 4.0)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_set_height(m, 14, 10, 1u);
    map_set_height(m, 15, 10, 2u);
    int bnk = map_add_building(m, 15, 10, BLDG_BUNKER, 1u, 0u);
    ASSERT_TRUE(bnk >= 0);
    m->buildings[bnk].occupant_count = 1u;
    m->buildings[bnk].occupant_faction = 1u; /* enemy-occupied so friendly infantry attacks instead of entering */
    int sol = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f); /* d=5.0 <= 5.5 flat, > 4.0 uphill! */
    ASSERT_TRUE(sol >= 0);
    w->units[sol].selected = true;
    units_order_building_interact(w, m, astar, q, bnk);
    ASSERT_EQ_INT(w->units[sol].target_bldg, bnk);
    ASSERT_TRUE(w->units[sol].state == UNIT_STATE_MOVING || w->units[sol].path_pending);

    free(w); free(q); free(astar); free(m);
}

static void test_smooth_terrain_vheight_continuity_and_slopes(void) {
    map_t* m = calloc(1, sizeof(map_t));
    map_init(m, 32, 32, TERRAIN_GRASS);

    // 1. Mixed ramp+cliff corner {0, 0, 1, 2}: C0 continuity across both |dh|==1 ramp borders
    map_set_height(m, 10, 10, 0u);
    map_set_height(m, 11, 10, 0u);
    map_set_height(m, 11, 11, 1u);
    map_set_height(m, 10, 11, 2u);
    float h_left = map_get_height_at(m, 10.999f, 11.20f);
    float h_right = map_get_height_at(m, 11.001f, 11.20f);
    ASSERT_TRUE(fabsf(h_left - h_right) < 0.02f);
    float h_top = map_get_height_at(m, 11.20f, 10.999f);
    float h_bot = map_get_height_at(m, 11.20f, 11.001f);
    ASSERT_TRUE(fabsf(h_top - h_bot) < 0.02f);

    // 2. Pure cliff |dh|==2 preserves sharp step across (15,10) [h=0] vs (16,10) [h=2]
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 8; y <= 14; y++) {
        for (int x = 16; x <= 20; x++) map_set_height(m, x, y, 2u);
    }
    float c_lo = map_get_height_at(m, 15.999f, 11.5f);
    float c_hi = map_get_height_at(m, 16.001f, 11.5f);
    ASSERT_TRUE(c_hi - c_lo >= 1.5f);

    // 3. Riverbank slopes smoothly to 0.0 at water; bridge road stays flat at 1.0
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) map_set_height(m, x, y, 1u);
    }
    for (int y = 0; y < 32; y++) map_set_terrain(m, 15, y, TERRAIN_WATER);
    map_set_terrain(m, 15, 16, TERRAIN_ROAD);
    map_set_height(m, 15, 16, 1u);
    float w_ch[4], bank_ch[4], br_ch[4];
    map_tile_corner_heights(m, 15, 12, w_ch);
    map_tile_corner_heights(m, 14, 12, bank_ch);
    map_tile_corner_heights(m, 15, 16, br_ch);
    for (int k = 0; k < 4; k++) ASSERT_NEAR(w_ch[k], 0.0f, 1e-4);
    ASSERT_NEAR(bank_ch[1], 0.0f, 1e-4); /* NE corner touching water */
    ASSERT_NEAR(bank_ch[2], 0.0f, 1e-4); /* SE corner touching water */
    for (int k = 0; k < 4; k++) ASSERT_NEAR(br_ch[k], 1.0f, 1e-4);

    // 4. Flat building foundation & border vertex safety under ASan
    map_set_height(m, 6, 6, 4u);
    int bid = map_add_building(m, 6, 6, BLDG_HOUSE, 0u, 0u);
    ASSERT_TRUE(bid >= 0);
    float b_ch[4];
    map_tile_corner_heights(m, 6, 6, b_ch);
    for (int k = 0; k < 4; k++) ASSERT_NEAR(b_ch[k], 4.0f, 1e-4);
    float edge_ch[4];
    map_tile_corner_heights(m, 0, 0, edge_ch);
    map_tile_corner_heights(m, 31, 31, edge_ch);

    // 5. Smooth radial sculpting (map_sculpt_height) raises hill without lifting water/buildings
    map_init(m, 32, 32, TERRAIN_GRASS);
    map_set_terrain(m, 10, 10, TERRAIN_WATER);
    map_sculpt_height(m, 16, 16, 3.0f);
    ASSERT_TRUE(map_get_height_at(m, 16.5f, 16.5f) >= 2.0f);
    ASSERT_TRUE(map_get_height_at(m, 17.5f, 16.5f) > 0.2f);
    map_sculpt_height(m, 10, 10, 3.0f);
    ASSERT_EQ_INT(map_get_height(m, 10, 10), 0);
    map_sculpt_height(m, 0, 0, 2.0f); /* border clamp safety */

    // 6. New landscape prop cover & destruction
    map_init(m, 32, 32, TERRAIN_GRASS);
    m->prop_kind[10 * m->w + 10] = (uint8_t)PROP_STONE_WALL; m->prop_hp[10 * m->w + 10] = 65u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 10, 10, false, false), 0.55f, 0.02);
    ASSERT_TRUE(map_damage_prop(m, 10, 10, 80));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 10], PROP_RUINED_WALL);
    m->prop_kind[10 * m->w + 11] = (uint8_t)PROP_BOULDER; m->prop_hp[10 * m->w + 11] = 0u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 11, 10, false, false), 0.68f, 0.02);
    ASSERT_TRUE(!map_damage_prop(m, 11, 10, 80));
    m->prop_kind[10 * m->w + 12] = (uint8_t)PROP_HAYSTACK; m->prop_hp[10 * m->w + 12] = 30u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 12, 10, false, false), 0.60f, 0.02);
    ASSERT_TRUE(map_damage_prop(m, 12, 10, 40));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 12], PROP_NONE);

    free(m);
}

static void test_terrain_cast_shadows_and_raycast_high_peaks(void) {
    map_t* m = calloc(1, sizeof(map_t));
    map_init(m, 40, 40, TERRAIN_GRASS);

    // Tall h=7 ridge running N-S at x=16..18, y=8..32 (casts shadow along +x, -y screen-ESE)
    for (int y = 8; y <= 32; y++) {
        for (int x = 16; x <= 18; x++) map_set_height(m, x, y, 7u);
    }
    map_recompute_shadows(m);
    ASSERT_EQ_INT((int)m->light_generation, (int)m->generation);
    int stride = m->w + 1;
    float s_lee = m->vshadow[19 * stride + 22];
    float s_sun = m->vshadow[21 * stride + 12];
    ASSERT_TRUE(s_lee < 0.85f);
    ASSERT_TRUE(s_sun > 0.96f);

    // 3D raycast round-trip on tall h=8 pyramid & fractional mid-slope
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int lvl = 1; lvl <= 8; lvl++) {
        int lo = 6 + lvl, hi = 24 - lvl;
        for (int y = lo; y <= hi; y++) {
            for (int x = lo; x <= hi; x++) map_set_height(m, x, y, (uint8_t)lvl);
        }
    }
    const float qpts[4][2] = { { 4.5f, 4.5f }, { 10.3f, 15.5f }, { 13.7f, 15.5f }, { 15.5f, 15.5f } };
    for (int i = 0; i < 4; i++) {
        float eh = map_get_height_at(m, qpts[i][0], qpts[i][1]);
        iso_vec2_t iso = iso_world_to_screen_h(qpts[i][0], qpts[i][1], eh);
        iso_vec2_t out = { 0 };
        ASSERT_TRUE(map_screen_to_world_h(m, iso.x, iso.y, &out));
        ASSERT_NEAR(out.x, qpts[i][0], 0.12);
        ASSERT_NEAR(out.y, qpts[i][1], 0.12);
    }

    free(m);
}

static void test_demo_landscape_detail_props(void) {
    map_t* m = calloc(1, sizeof(map_t));
    map_generate_demo(m, 128, 128, 42u);
    int n_boulder = 0, n_log = 0, n_tall_grass = 0, n_haystack = 0, n_stone_wall = 0, n_bridge_post = 0;
    for (int i = 0; i < m->w * m->h; i++) {
        switch ((map_prop_t)m->prop_kind[i]) {
            case PROP_BOULDER:     n_boulder++; break;
            case PROP_LOG:         n_log++; break;
            case PROP_TALL_GRASS:  n_tall_grass++; break;
            case PROP_HAYSTACK:    n_haystack++; break;
            case PROP_STONE_WALL:  n_stone_wall++; break;
            case PROP_BRIDGE_POST: n_bridge_post++; break;
            default: break;
        }
    }
    ASSERT_TRUE(n_boulder >= 15);
    ASSERT_TRUE(n_log >= 12);
    ASSERT_TRUE(n_tall_grass >= 60);
    ASSERT_TRUE(n_haystack >= 4);
    ASSERT_TRUE(n_stone_wall >= 10);
    ASSERT_TRUE(n_bridge_post >= 8);
    free(m);
}

static void test_fix_sculpt_preserves_bridges_and_untouched_banks(void) {
    map_t* m = calloc(1, sizeof(map_t));

    // Fix #1: map_sculpt_height near 1-tile and 3-tile bridges must NOT sink bridge decks or untouched banks
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) map_set_height(m, x, y, 1u);
    }
    for (int y = 0; y < 32; y++) map_set_terrain(m, 15, y, TERRAIN_WATER);
    // 1-tile bridge at (15, 8) and 3-tile wide bridge at (15, 19..21)
    map_set_terrain(m, 15, 8, TERRAIN_ROAD);  map_set_height(m, 15, 8, 1u);
    for (int y = 19; y <= 21; y++) {
        map_set_terrain(m, 15, y, TERRAIN_ROAD);
        map_set_height(m, 15, y, 1u);
    }
    map_sculpt_height(m, 13, 8, +0.65f);
    map_sculpt_height(m, 13, 20, -0.65f);
    map_sculpt_height(m, 17, 20, +0.65f);
    ASSERT_EQ_INT(map_get_height(m, 15, 8), 1);
    ASSERT_EQ_INT(map_get_height(m, 15, 19), 1);
    ASSERT_EQ_INT(map_get_height(m, 15, 20), 1);
    ASSERT_EQ_INT(map_get_height(m, 15, 21), 1);
    ASSERT_EQ_INT(map_get_height(m, 14, 10), 1); /* untouched riverbank stays h=1 */

    free(m);
}

static void test_fix_non_bridge_road_diagonal_water_c0(void) {
    map_t* m = calloc(1, sizeof(map_t));

    // Fix #2: Non-bridge ROAD(1) diagonally touching WATER(0) stays C0-continuous with adjacent GRASS(1)
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) map_set_height(m, x, y, 1u);
    }
    map_set_terrain(m, 10, 10, TERRAIN_WATER);
    map_set_terrain(m, 11, 11, TERRAIN_ROAD);
    map_set_height(m, 11, 11, 1u);
    float r_ch[4], g_ch[4];
    map_tile_corner_heights(m, 11, 11, r_ch);
    map_tile_corner_heights(m, 11, 10, g_ch);
    ASSERT_NEAR(r_ch[0], g_ch[3], 1e-4); /* shared corner (11,11) matches smoothly */
    ASSERT_TRUE(fabsf(map_get_height_at(m, 11.25f, 10.999f) - map_get_height_at(m, 11.25f, 11.001f)) < 0.02f);
    ASSERT_TRUE(fabsf(map_get_height_at(m, 10.999f, 11.25f) - map_get_height_at(m, 11.001f, 11.25f)) < 0.02f);

    free(m);
}

static void test_fix_sculpt_clamps_slope_no_backfold(void) {
    map_t* m = calloc(1, sizeof(map_t));

    // Fix #3: Repeated [Y] sculpting must never create back-folded/inverted triangles (ch[2]-hc < 1.20)
    map_init(m, 32, 32, TERRAIN_GRASS);
    int bldg = map_add_building(m, 18, 16, BLDG_HOUSE, 0u, 0u);
    ASSERT_TRUE(bldg >= 0);
    for (int k = 0; k < 10; k++) {
        map_sculpt_height(m, 16, 16, +0.65f);
        for (int y = 10; y <= 22; y++) {
            for (int x = 10; x <= 22; x++) {
                float ch[4];
                map_tile_corner_heights(m, x, y, ch);
                float hc = 0.25f * (ch[0] + ch[1] + ch[2] + ch[3]);
                ASSERT_TRUE(ch[2] - hc < 1.20f);
                ASSERT_TRUE(hc - ch[0] < 1.20f);
            }
        }
    }
    float peak_h = map_get_height_at(m, 16.5f, 16.5f);
    ASSERT_TRUE(peak_h > 1.1f); /* sculpting raises slope next to locked building without back-folding */
    iso_vec2_t peak_iso = iso_world_to_screen_h(16.5f, 16.5f, peak_h);
    iso_vec2_t pick = { 0 };
    ASSERT_TRUE(map_screen_to_world_h(m, peak_iso.x, peak_iso.y, &pick));
    ASSERT_NEAR(pick.x, 16.5f, 0.15);
    ASSERT_NEAR(pick.y, 16.5f, 0.15);

    // On open terrain, 10 sculpt clicks still build a tall smooth hill (>3.5) with zero back-folding
    for (int k = 0; k < 10; k++) {
        map_sculpt_height(m, 8, 8, +0.65f);
        for (int y = 2; y <= 14; y++) {
            for (int x = 2; x <= 14; x++) {
                float ch[4];
                map_tile_corner_heights(m, x, y, ch);
                float hc = 0.25f * (ch[0] + ch[1] + ch[2] + ch[3]);
                ASSERT_TRUE(ch[2] - hc < 1.20f);
                ASSERT_TRUE(hc - ch[0] < 1.20f);
            }
        }
    }
    ASSERT_TRUE(map_get_height_at(m, 8.5f, 8.5f) > 3.5f);

    free(m);
}

static void test_fix_demo_large_seed_no_ub(void) {
    map_t* m = calloc(1, sizeof(map_t));

    // Fix #4: Large uint32_t seeds in map_generate_demo must trigger zero signed-overflow UB under UBSan
    map_generate_demo(m, 48, 48, 69273665u);
    map_generate_demo(m, 48, 48, 126322548u);
    map_generate_demo(m, 48, 48, 0xFFFFFFFFu);
    ASSERT_TRUE(m->w == 48 && m->h == 48);

    free(m);
}

static void test_m3app_new_buildings_props_and_debris_cover(void) {
    map_t* m = calloc(1, sizeof(map_t));
    map_init(m, 32, 32, TERRAIN_GRASS);

    // 1. New building archetypes: Church, 2x2 Factory, Barn, Corner Block
    map_set_height(m, 6, 6, 2u);
    int ch = map_add_building(m, 6, 6, BLDG_CHURCH, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
    int fc = map_add_building(m, 10, 6, BLDG_FACTORY, 1u, 0u);
    int bn = map_add_building(m, 14, 6, BLDG_BARN, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
    int cb = map_add_building(m, 18, 6, BLDG_CORNER_BLOCK, (uint8_t)DEPOT_FACTION_NEUTRAL, 1u);
    ASSERT_TRUE(ch >= 0 && fc >= 0 && bn >= 0 && cb >= 0);
    ASSERT_EQ_INT(m->buildings[fc].w, 2);
    ASSERT_EQ_INT(m->buildings[fc].h, 2);
    ASSERT_EQ_INT(m->buildings[ch].capacity, 6);
    ASSERT_EQ_INT(m->buildings[fc].capacity, 10);
    ASSERT_EQ_INT(m->buildings[bn].capacity, 5);
    ASSERT_EQ_INT(m->buildings[cb].capacity, 6);
    ASSERT_NEAR(building_cover_dmg(BLDG_CHURCH), 0.22f, 0.02);

    // Collapse 2x2 factory -> all 4 tiles become passable TERRAIN_RUBBLE + PROP_SCRAP with strong cover
    ASSERT_TRUE(map_damage_building(m, fc, 400.0f));
    for (int dy = 0; dy < 2; dy++) {
        for (int dx = 0; dx < 2; dx++) {
            ASSERT_TRUE(map_is_passable(m, 10 + dx, 6 + dy));
            ASSERT_EQ_INT(map_get_terrain(m, 10 + dx, 6 + dy), TERRAIN_RUBBLE);
            ASSERT_EQ_INT(m->prop_kind[(6 + dy) * m->w + (10 + dx)], PROP_SCRAP);
            ASSERT_NEAR(map_tile_cover_dmg(m, 10 + dx, 6 + dy, false, false), 0.45f, 0.03);
        }
    }

    // 2. Micro-cover props & dynamic craters
    m->prop_kind[12 * m->w + 4] = (uint8_t)PROP_SANDBAGS;
    m->prop_hp[12 * m->w + 4] = 45u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 4, 12, false, false), 0.42f, 0.02);

    m->prop_kind[12 * m->w + 6] = (uint8_t)PROP_SCRAP;
    ASSERT_NEAR(map_tile_cover_dmg(m, 6, 12, false, false), 0.52f, 0.02);

    m->prop_kind[12 * m->w + 8] = (uint8_t)PROP_RUINED_WALL;
    ASSERT_NEAR(map_tile_cover_dmg(m, 8, 12, false, false), 0.52f, 0.02);

    m->prop_kind[12 * m->w + 10] = (uint8_t)PROP_BUSH;
    m->prop_hp[12 * m->w + 10] = 20u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 10, 12, false, false), 0.72f, 0.02);
    ASSERT_TRUE(map_damage_prop(m, 10, 12, 30));
    ASSERT_EQ_INT(m->prop_kind[12 * m->w + 10], PROP_NONE);

    // Crater stamped on open grass gives 0.55x cover, never overwrites water/buildings/depots
    map_create_crater(m, 12, 12);
    ASSERT_EQ_INT(m->prop_kind[12 * m->w + 12], PROP_CRATER);
    ASSERT_NEAR(map_tile_cover_dmg(m, 12, 12, false, false), 0.55f, 0.02);

    map_set_terrain(m, 14, 12, TERRAIN_WATER);
    map_create_crater(m, 14, 12);
    ASSERT_EQ_INT(m->prop_kind[12 * m->w + 14], PROP_NONE);
    map_create_crater(m, 6, 6); /* church tile */
    ASSERT_EQ_INT(m->prop_kind[6 * m->w + 6], PROP_NONE);

    // 3. Demo map spawns varied 0..15 variants, new buildings, and micro-props (anti-copy-paste)
    map_generate_demo(m, 128, 128, 42u);
    int max_var = 0, n_church = 0, n_factory = 0, n_barn = 0, n_corner = 0;
    int n_bush = 0, n_sandbags = 0, n_reeds = 0, n_pole = 0;
    for (int i = 0; i < m->w * m->h; i++) {
        if (m->variant[i] > max_var) max_var = m->variant[i];
        if (m->prop_kind[i] == PROP_BUSH) n_bush++;
        if (m->prop_kind[i] == PROP_SANDBAGS) n_sandbags++;
        if (m->prop_kind[i] == PROP_REEDS) n_reeds++;
        if (m->prop_kind[i] == PROP_POLE) n_pole++;
    }
    for (int b = 0; b < m->building_count; b++) {
        if (!m->buildings[b].active) continue;
        if (m->buildings[b].kind == BLDG_CHURCH) n_church++;
        if (m->buildings[b].kind == BLDG_FACTORY) n_factory++;
        if (m->buildings[b].kind == BLDG_BARN) n_barn++;
        if (m->buildings[b].kind == BLDG_CORNER_BLOCK) n_corner++;
    }
    ASSERT_TRUE(max_var >= 12);
    ASSERT_TRUE(n_church >= 1 && n_factory >= 1 && n_barn >= 2 && n_corner >= 4);
    ASSERT_TRUE(n_bush >= 20 && n_sandbags >= 8 && n_reeds >= 10 && n_pole >= 10);

    free(m);
}

static void test_m3app_less_panic_prone_and_inplace_cover(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Destroyed tank drops PROP_SCRAP debris giving incoming infantry <= 0.55x cover;
    //    artillery shell on open grass stamps PROP_CRATER giving <= 0.55x cover
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int etnk = units_spawn(w, m, UNIT_TANK, 1u, 16.5f, 10.5f);
    int fatk = units_spawn(w, m, UNIT_TANK, 0u, 11.5f, 10.5f);
    ASSERT_TRUE(etnk >= 0 && fatk >= 0);
    w->units[etnk].hp = 10.0f;
    w->units[etnk].ammo = 0u;
    w->units[fatk].fire_cd = 0.0f;
    for (int t = 0; t < 20 && w->units[etnk].active; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[etnk].active);
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 16], PROP_SCRAP);
    ASSERT_TRUE(map_tile_cover_dmg(m, 16, 10, false, false) <= 0.55f);

    int arty = units_spawn(w, m, UNIT_ARTILLERY, 0u, 6.5f, 20.5f);
    int esol = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f, 20.5f);
    ASSERT_TRUE(arty >= 0 && esol >= 0);
    w->units[esol].ammo = 0u;
    w->units[arty].fire_cd = 0.0f;
    uint64_t sh0 = w->total_shots_fired;
    for (int t = 0; t < 20 && w->total_shots_fired == sh0; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(m->prop_kind[20 * m->w + 16], PROP_CRATER);
    ASSERT_TRUE(map_tile_cover_dmg(m, 16, 20, false, false) <= 0.55f);

    // 2. Less panic: soldier in trench/rubble holds line at morale=12 (PINNED, NOT ROUTED),
    //    while open-field morale=10 still routs; PINNED prone soldier takes less dmg than STEADY
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_add_depot(m, 4, 10, 0u);
    map_set_terrain(m, 12, 10, TERRAIN_TRENCH);
    int s_cov = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 10.5f);
    int s_opn = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 16.5f);
    w->units[s_cov].morale = 12.0f;
    w->units[s_cov].suppression = 55.0f;
    w->units[s_opn].morale = 10.0f;
    w->units[s_opn].suppression = 55.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[s_cov].state != UNIT_STATE_ROUTED);
    ASSERT_EQ_INT(w->units[s_cov].psych_state, PSYCH_PINNED);
    ASSERT_EQ_INT(w->units[s_opn].state, UNIT_STATE_ROUTED);

    // Prone PINNED takes strictly less direct damage than standing STEADY on open grass
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int st = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 8.5f);
    int pn = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 16.5f);
    int e1 = units_spawn(w, m, UNIT_SOLDIER, 1u, 14.5f, 8.5f);
    int e2 = units_spawn(w, m, UNIT_SOLDIER, 1u, 14.5f, 16.5f);
    w->units[st].ammo = 0u; w->units[pn].ammo = 0u;
    w->units[pn].suppression = 75.0f;
    w->units[pn].psych_state = PSYCH_PINNED;
    w->units[e1].fire_cd = 0.0f; w->units[e2].fire_cd = 0.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float d_steady = w->units[st].hp_max - w->units[st].hp;
    float d_pinned = w->units[pn].hp_max - w->units[pn].hp;
    ASSERT_TRUE(d_steady > 0.0f && d_pinned > 0.0f && d_pinned < d_steady * 0.82f);

    // 3. In-place cover seeking: IDLE exposed suppressed infantry moves into nearby crater/debris (r <= 3),
    //    while player-ordered moving infantry is NOT hijacked
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_create_crater(m, 12, 10);
    int s_idle = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    int s_mov  = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 16.5f);
    map_create_crater(m, 12, 16);
    w->units[s_idle].suppression = 45.0f;
    w->units[s_mov].suppression = 45.0f;
    w->units[s_mov].selected = true;
    units_order_move(w, m, astar, q, 24, 16);
    w->units[s_mov].selected = false;
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT((int)floorf(w->units[s_idle].x), 12);
    ASSERT_EQ_INT((int)floorf(w->units[s_idle].y), 10);
    ASSERT_EQ_INT(w->units[s_mov].goal_tx, 24); /* player order NOT hijacked */

    // 4. Enemy AI actively launches attack waves when ai_enabled == true
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->ai_enabled = true;
    w->ai_attack_timer = 0.05f;
    int blue = units_spawn(w, m, UNIT_SOLDIER, 0u, 6.5f, 16.5f);
    int red  = units_spawn(w, m, UNIT_SOLDIER, 1u, 24.5f, 16.5f);
    ASSERT_TRUE(blue >= 0 && red >= 0);
    float red_x0 = w->units[red].x;
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[red].x < red_x0 - 1.0f); /* red AI actively advanced toward blue! */

    free(w); free(q); free(astar); free(m);
}

static void test_m3app_ms_reload_frag_xp_and_collateral_shots(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Unique per-unit millisecond reload times: 16 soldiers get varied ms reload_base_ms (>= 8 distinct)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    uint16_t seen_ms[16];
    int distinct = 0;
    for (int i = 0; i < 16; i++) {
        int id = units_spawn(w, m, UNIT_SOLDIER, 0u, 4.5f + (float)(i % 4), 4.5f + (float)(i / 4));
        ASSERT_TRUE(id >= 0);
        uint16_t rms = w->units[id].reload_base_ms;
        ASSERT_TRUE(rms >= 700u && rms <= 800u);
        bool dup = false;
        for (int j = 0; j < distinct; j++) {
            if (seen_ms[j] == rms) { dup = true; break; }
        }
        if (!dup) seen_ms[distinct++] = rms;
    }
    ASSERT_TRUE(distinct >= 8);

    // 2. Each frag grants XP (+60 inf / +110 veh) and immediately increases damage, precision & reload speed
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int killer = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    int victim = units_spawn(w, m, UNIT_SOLDIER, 1u, 13.5f, 10.5f);
    ASSERT_TRUE(killer >= 0 && victim >= 0);
    w->units[victim].ammo = 0u;
    w->units[victim].hp = 5.0f;
    float pwr0 = unit_damage_mult(&w->units[killer]);
    float acc0 = unit_precision(&w->units[killer]);
    uint16_t rel0 = unit_effective_reload_ms(&w->units[killer]);
    for (int t = 0; t < 10 && w->units[victim].active; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[victim].active);
    ASSERT_EQ_INT(w->units[killer].frags, 1);
    ASSERT_TRUE(w->units[killer].xp >= 60u);
    ASSERT_TRUE(unit_damage_mult(&w->units[killer]) > pwr0 + 0.10f);
    ASSERT_TRUE(unit_precision(&w->units[killer]) > acc0 + 0.05f);
    ASSERT_TRUE(unit_effective_reload_ms(&w->units[killer]) < rel0);

    // Veteran (high XP + frags) deals strictly more direct damage per shot than 0-XP rookie
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int rookie = units_spawn(w, m, UNIT_SOLDIER, 0u, 8.5f, 8.5f);
    int vet    = units_spawn(w, m, UNIT_SOLDIER, 0u, 8.5f, 16.5f);
    int tg_r   = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f, 8.5f);
    int tg_v   = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f, 16.5f);
    ASSERT_TRUE(rookie >= 0 && vet >= 0 && tg_r >= 0 && tg_v >= 0);
    w->units[tg_r].ammo = 0u; w->units[tg_v].ammo = 0u;
    w->units[vet].xp = 400u; w->units[vet].frags = 5u; w->units[vet].rank = unit_rank_from_xp(400u);
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float d_rookie = w->units[tg_r].hp_max - w->units[tg_r].hp;
    float d_vet    = w->units[tg_v].hp_max - w->units[tg_v].hp;
    ASSERT_TRUE(d_rookie > 0.0f && d_vet > d_rookie * 1.35f);

    // 3. Collateral damage: tank HE shell splashes adjacent enemy bystander + damages neutral building + shreds props
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int nbldg = map_add_building(m, 16, 11, BLDG_HOUSE, DEPOT_FACTION_NEUTRAL, 0u);
    m->prop_kind[9 * m->w + 16] = PROP_SANDBAGS;
    m->prop_hp[9 * m->w + 16] = 25u;
    int tk = units_spawn(w, m, UNIT_TANK, 0u, 10.5f, 10.5f);
    int e_main = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f, 10.5f);
    int e_col  = units_spawn(w, m, UNIT_SOLDIER, 1u, 17.6f, 10.5f);
    ASSERT_TRUE(tk >= 0 && e_main >= 0 && e_col >= 0);
    w->units[e_main].ammo = 0u; w->units[e_col].ammo = 0u;
    float nb_hp0 = m->buildings[nbldg].hp;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[e_col].hp < w->units[e_col].hp_max);  /* collateral blast wounded bystander! */
    ASSERT_TRUE(m->buildings[nbldg].hp < nb_hp0);              /* collateral blast damaged neutral house! */
    ASSERT_EQ_INT(m->prop_kind[9 * m->w + 16], PROP_NONE);     /* collateral blast shredded sandbags! */

    // 4. Random / stray suppressive shots: suppressed MG behind wooden fence sprays wild rounds,
    //    consuming ammo, scattering tracers & shredding nearby collateral props even without direct LOS
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_set_terrain(m, 13, 10, TERRAIN_ROCK); /* blocks direct LOS */
    for (int y = 8; y <= 12; y++) {
        m->prop_kind[y * m->w + 15] = PROP_FENCE;
        m->prop_hp[y * m->w + 15] = 15u;
    }
    int mg = units_spawn(w, m, UNIT_MG, 0u, 10.5f, 10.5f);
    int e_hid = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f, 10.5f);
    w->units[e_hid].ammo = 0u;
    w->units[mg].suppression = 55.0f;
    w->units[mg].stray_shot_cd = 0.0f;
    uint16_t mg_ammo0 = w->units[mg].ammo;
    for (int t = 0; t < 180; t++) {
        w->units[mg].suppression = 55.0f;
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(w->units[mg].ammo < mg_ammo0); /* fired random suppressive shots! */
    ASSERT_TRUE(w->total_shots_fired >= 1u);

    free(w); free(q); free(astar); free(m);
}

static void test_m3app_full_fight_sonification_events(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Firing -> reload sound event (AUDIO_EVT_RELOAD), flesh hit, frag psych chime, HE blast impact, prop shatter
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    m->prop_kind[10 * m->w + 15] = PROP_FENCE;
    m->prop_hp[10 * m->w + 15] = 20u;
    int tk = units_spawn(w, m, UNIT_TANK, 0u, 10.5f, 10.5f);
    int s1 = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 10.5f);
    int e1 = units_spawn(w, m, UNIT_SOLDIER, 1u, 15.5f, 10.5f);
    ASSERT_TRUE(tk >= 0 && s1 >= 0 && e1 >= 0);
    w->units[e1].ammo = 0u;
    w->units[s1].ammo = 1u; /* will trigger empty-mag dry click on reload! */
    w->units[e1].hp = 68.0f; /* survives tk's 58 dmg so s1 gets its killing shot with last bullet */

    bool saw_fire = false, saw_reload = false, saw_reload_empty = false;
    bool saw_impact = false, saw_frag_psych = false, saw_hit = false;
    for (int t = 0; t < 160; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        for (int i = 0; i < w->audio_event_count; i++) {
            const audio_event_t* ev = &w->audio_events[i];
            if (ev->kind == AUDIO_EVT_FIRE) saw_fire = true;
            if (ev->kind == AUDIO_EVT_RELOAD) {
                saw_reload = true;
                if (ev->flag == 1u) saw_reload_empty = true;
            }
            if (ev->kind == AUDIO_EVT_IMPACT) saw_impact = true;
            if (ev->kind == AUDIO_EVT_HIT) saw_hit = true;
            if (ev->kind == AUDIO_EVT_PSYCH && ev->subtype == 2u) saw_frag_psych = true;
        }
        units_clear_audio_events(w);
    }
    ASSERT_TRUE(saw_fire);
    ASSERT_TRUE(saw_reload);
    ASSERT_TRUE(saw_reload_empty);
    ASSERT_TRUE(saw_impact);
    ASSERT_TRUE(saw_hit);
    ASSERT_TRUE(saw_frag_psych);

    // 2. Tactical action & psych events: pinned drop, cover scramble, garrison enter, medic heal, building hit
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_create_crater(m, 12, 10);
    int bldg = map_add_building(m, 20, 10, BLDG_HOUSE, 0u, 0u);
    int s_cov = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    int s_gar = units_spawn(w, m, UNIT_SOLDIER, 0u, 19.2f, 10.5f);
    int med   = units_spawn(w, m, UNIT_MEDIC,   0u,  6.5f, 16.5f);
    int wnd   = units_spawn(w, m, UNIT_SOLDIER, 0u,  7.5f, 16.5f);
    ASSERT_TRUE(bldg >= 0 && s_cov >= 0 && s_gar >= 0 && med >= 0 && wnd >= 0);
    w->units[s_cov].suppression = 55.0f;
    w->units[wnd].hp = 50.0f;
    w->units[s_gar].selected = true;
    units_order_building_interact(w, m, astar, q, bldg);
    w->units[s_gar].selected = false;

    bool saw_pinned = false, saw_cover_act = false, saw_garrison_act = false, saw_heal_act = false;
    for (int t = 0; t < 40; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        for (int i = 0; i < w->audio_event_count; i++) {
            const audio_event_t* ev = &w->audio_events[i];
            if (ev->kind == AUDIO_EVT_PSYCH && ev->subtype == 1u) saw_pinned = true;
            if (ev->kind == AUDIO_EVT_ACTION && ev->subtype == 0u) saw_garrison_act = true;
            if (ev->kind == AUDIO_EVT_ACTION && ev->subtype == 1u) saw_heal_act = true;
            if (ev->kind == AUDIO_EVT_ACTION && ev->subtype == 3u) saw_cover_act = true;
        }
        units_clear_audio_events(w);
    }
    ASSERT_TRUE(saw_pinned);
    ASSERT_TRUE(saw_cover_act);
    ASSERT_TRUE(saw_garrison_act);
    ASSERT_TRUE(saw_heal_act);

    // 3. OSC audio emitter transmits packets for RELOAD, IMPACT & ACTION events without dropping
    osc_audio_t oa;
    osc_audio_init(&oa, "127.0.0.1", 57120u, false);
    oa.enabled = true; /* dry-run packet counter without sending on real socket */
    w->audio_event_count = 0;
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 10.5f, AUDIO_EVT_RELOAD, 0u, 0u, 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 10.5f, AUDIO_EVT_IMPACT, 2u, 0u, 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 10.5f, AUDIO_EVT_ACTION, 0u, 0u, 128u };
    iso_vec2_t cam = iso_world_to_screen(10.5f, 10.5f);
    osc_audio_emit_events(&oa, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 1.0);
    ASSERT_EQ_INT((int)oa.packets_sent, 3);
    osc_audio_shutdown(&oa);

    free(w); free(q); free(astar); free(m);
}

static void test_m3app_fix_scrap_double_dip_psych_throttle_and_ai_pinned(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // Fix #1: map_add_scrap must never overwrite TERRAIN_DEPOT or PROP_RUINED_WALL;
    //         tank death on depot or standing birch must preserve depot/birch
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_add_depot(m, 16, 10, 0u);
    m->prop_kind[12 * m->w + 16] = PROP_RUINED_WALL;
    map_add_scrap(m, 16, 10, 60);
    map_add_scrap(m, 16, 12, 60);
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 16], PROP_NONE);
    ASSERT_EQ_INT(m->prop_kind[12 * m->w + 16], PROP_RUINED_WALL);

    // Tank killed while standing on a birch forest tile preserves PROP_BIRCH
    map_set_terrain(m, 18, 18, TERRAIN_FOREST);
    m->prop_kind[18 * m->w + 18] = PROP_BIRCH;
    m->prop_hp[18 * m->w + 18] = 60u;
    int etnk = units_spawn(w, m, UNIT_TANK, 1u, 18.5f, 18.5f);
    int fsn  = units_spawn(w, m, UNIT_SOLDIER, 0u, 15.5f, 18.5f);
    ASSERT_TRUE(etnk >= 0 && fsn >= 0);
    w->units[etnk].hp = 1.0f;
    w->units[etnk].ammo = 0u;
    for (int t = 0; t < 10 && w->units[etnk].active; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[etnk].active);
    ASSERT_EQ_INT(m->prop_kind[18 * m->w + 18], PROP_BIRCH);

    // Fix #2: Stray HE shell must NOT double-dip (unit hit once by HE splash, never 0.85*direct + splash)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int tk = units_spawn(w, m, UNIT_TANK, 0u, 10.5f, 10.5f);
    int e_tgt = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f, 10.5f);
    int bystanders[8];
    int bn = 0;
    for (int dy = -1; dy <= 1; dy++) {
        for (int dx = -1; dx <= 1; dx++) {
            if (dx == 0 && dy == 0) continue;
            bystanders[bn++] = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f + (float)dx * 0.65f, 10.5f + (float)dy * 0.65f);
        }
    }
    ASSERT_TRUE(tk >= 0 && e_tgt >= 0 && bn == 8);
    w->units[e_tgt].ammo = 0u;
    for (int b = 0; b < bn; b++) w->units[bystanders[b]].ammo = 0u;
    float max_single_dmg = 0.0f;
    for (int attempt = 0; attempt < 25; attempt++) {
        w->units[e_tgt].hp = 100.0f; w->units[e_tgt].active = true;
        for (int b = 0; b < bn; b++) { w->units[bystanders[b]].hp = 100.0f; w->units[bystanders[b]].active = true; }
        w->units[tk].fire_cd = 0.0f;
        w->units[tk].shots_fired = 1u;
        w->units[tk].recoil = 1.0f;
        w->units[tk].suppression = 95.0f;
        w->units[tk].psych_state = PSYCH_PINNED;
        w->units[tk].ammo = 10u;
        w->units[tk].xp = 0u;
        w->units[tk].frags = 0u;
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (w->tracer_count > 0) {
            const tracer_t* tr = &w->tracers[w->tracer_count - 1];
            if (hypotf(tr->x1 - 16.5f, tr->y1 - 10.5f) > 0.10f) {
                for (int b = 0; b < bn; b++) {
                    float d = 100.0f - w->units[bystanders[b]].hp;
                    if (d > max_single_dmg) max_single_dmg = d;
                }
                float dtgt = 100.0f - w->units[e_tgt].hp;
                if (dtgt > max_single_dmg) max_single_dmg = dtgt;
            }
        }
    }
    ASSERT_TRUE(max_single_dmg > 10.0f && max_single_dmg < 45.0f);

    // Fix #3: Dedicated psych rate-limiters so PINNED/FRAG never silence ROUTED
    osc_audio_t oa;
    osc_audio_init(&oa, "127.0.0.1", 57120u, false);
    oa.enabled = true;
    iso_vec2_t cam = iso_world_to_screen(10.5f, 10.5f);
    w->audio_event_count = 0;
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 10.5f, AUDIO_EVT_PSYCH, 1u, 0u, 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 10.5f, AUDIO_EVT_PSYCH, 2u, 0u, 128u };
    osc_audio_emit_events(&oa, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 1.00);
    w->audio_event_count = 0;
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 10.5f, AUDIO_EVT_PSYCH, 0u, 0u, 128u };
    osc_audio_emit_events(&oa, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 1.05);
    ASSERT_EQ_INT((int)oa.packets_sent, 3);
    osc_audio_shutdown(&oa);

    // Fix #5: Enemy AI wave must NOT pull PSYCH_PINNED units out of cover, while steady reserve advances
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->ai_enabled = true;
    w->ai_attack_timer = 0.02f;
    map_set_terrain(m, 20, 14, TERRAIN_TRENCH);
    int b0 = units_spawn(w, m, UNIT_SOLDIER, 0u, 6.5f, 14.5f);
    int r_pin = units_spawn(w, m, UNIT_SOLDIER, 1u, 20.5f, 14.5f);
    int r_res = units_spawn(w, m, UNIT_SOLDIER, 1u, 24.5f, 14.5f);
    ASSERT_TRUE(b0 >= 0 && r_pin >= 0 && r_res >= 0);
    w->units[r_pin].suppression = 80.0f;
    w->units[r_pin].psych_state = PSYCH_PINNED;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[r_pin].state, UNIT_STATE_IDLE);
    ASSERT_EQ_INT(w->units[r_res].state, UNIT_STATE_MOVING);

    free(w); free(q); free(astar); free(m);
}

static void test_m3b1_combined_arms_and_recon_drone(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Class metadata, armor & air classification, speed hierarchy & vision ranges
    ASSERT_TRUE(!unit_is_vehicle(UNIT_GRENADIER) && !unit_is_vehicle(UNIT_SCOUT) && !unit_is_vehicle(UNIT_AT));
    ASSERT_TRUE(unit_is_vehicle(UNIT_LIGHT_TANK) && unit_is_vehicle(UNIT_HEAVY_TANK) && unit_is_vehicle(UNIT_HEAVY_ARTY));
    ASSERT_TRUE(!unit_is_vehicle(UNIT_DRONE) && unit_is_air(UNIT_DRONE) && !unit_is_air(UNIT_SCOUT));
    ASSERT_TRUE(unit_is_armored(UNIT_LIGHT_TANK) && unit_is_armored(UNIT_TANK) && unit_is_armored(UNIT_HEAVY_TANK));
    ASSERT_TRUE(!unit_is_armored(UNIT_SOLDIER) && !unit_is_armored(UNIT_SUPPLY));
    ASSERT_TRUE(unit_base_speed(UNIT_LIGHT_TANK) > unit_base_speed(UNIT_TANK));
    ASSERT_TRUE(unit_base_speed(UNIT_TANK) > unit_base_speed(UNIT_HEAVY_TANK));
    ASSERT_TRUE(unit_vision_range(UNIT_DRONE) > unit_vision_range(UNIT_SCOUT));
    ASSERT_TRUE(unit_vision_range(UNIT_SCOUT) > unit_vision_range(UNIT_SOLDIER));
    ASSERT_NEAR(unit_attack_range(UNIT_HEAVY_ARTY), 19.0f, 1e-3);

    // 2. Grenadier flushes dug-in trench infantry (>= 0.85x cover bypass) and splashes nearby soldier
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_set_terrain(m, 14, 10, TERRAIN_TRENCH);
    int grn = units_spawn(w, m, UNIT_GRENADIER, 0u, 10.5f, 10.5f);
    int e_tr = units_spawn(w, m, UNIT_SOLDIER, 1u, 14.5f, 10.5f);
    int e_sp = units_spawn(w, m, UNIT_SOLDIER, 1u, 15.6f, 10.5f);
    ASSERT_TRUE(grn >= 0 && e_tr >= 0 && e_sp >= 0);
    w->units[e_tr].ammo = 0u; w->units[e_sp].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(100.0f - w->units[e_tr].hp >= 28.0f); /* trench flushing! */
    ASSERT_TRUE(w->units[e_sp].hp < 100.0f);          /* grenade splash! */
    ASSERT_EQ_INT(w->tracers[w->tracer_count - 1].kind, 5);

    // 3. AT (Bazooka) prioritizes Heavy Tank over closer rifleman & punches heavy armor (>= 90 dmg),
    //    while rifleman bounces off Heavy Tank (<= 3 dmg)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int at   = units_spawn(w, m, UNIT_AT, 0u, 10.5f, 10.5f);
    int e_rf = units_spawn(w, m, UNIT_SOLDIER, 1u, 13.5f, 10.5f);    /* closer: d=3.0 */
    int e_ht = units_spawn(w, m, UNIT_HEAVY_TANK, 1u, 15.5f, 10.5f); /* farther: d=5.0, armored! */
    ASSERT_TRUE(at >= 0 && e_rf >= 0 && e_ht >= 0);
    w->units[e_rf].ammo = 0u; w->units[e_ht].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[e_ht].hp_max - w->units[e_ht].hp >= 90.0f); /* bazooka prioritized & punched heavy tank! */
    ASSERT_NEAR(w->units[e_rf].hp, 100.0f, 1e-3);                    /* ignored closer rifleman */

    int rif = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 20.5f);
    int ht2 = units_spawn(w, m, UNIT_HEAVY_TANK, 1u, 13.5f, 20.5f);
    ASSERT_TRUE(rif >= 0 && ht2 >= 0);
    w->units[ht2].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[ht2].hp_max - w->units[ht2].hp <= 2.0f); /* 0.05x bounce! */

    // 4. Heavy Artillery fires indirectly at 17.5 tiles over rock wall & blasts wide r=4.2 area
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) map_set_terrain(m, 14, y, TERRAIN_ROCK);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int hart = units_spawn(w, m, UNIT_HEAVY_ARTY, 0u, 4.5f, 16.5f);
    int et1  = units_spawn(w, m, UNIT_SOLDIER, 1u, 22.0f, 16.5f); /* d=17.5 */
    int et2  = units_spawn(w, m, UNIT_SOLDIER, 1u, 25.5f, 16.5f); /* 3.5 from impact <= 4.2 blast! */
    ASSERT_TRUE(hart >= 0 && et1 >= 0 && et2 >= 0);
    w->units[et1].ammo = 0u; w->units[et2].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[et1].hp < 100.0f);
    ASSERT_TRUE(w->units[et2].hp < 100.0f);

    // 5. Flying Recon Drone crosses impassable water + h=3 cliff directly without A* blockage,
    //    and Scout/Drone spotting extends friendly Sniper range (+1.5 beyond 10.5 -> hits at 11.5!)
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) {
        map_set_terrain(m, 12, y, TERRAIN_WATER);
        map_set_height(m, 13, y, 3u);
    }
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int drn = units_spawn(w, m, UNIT_DRONE, 0u, 8.5f, 16.5f);
    ASSERT_TRUE(drn >= 0);
    w->units[drn].selected = true;
    units_order_move(w, m, astar, q, 20, 16);
    w->units[drn].selected = false;
    for (int t = 0; t < 240; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[drn].x > 18.0f); /* flew right over river & h=3 cliff! */

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int snp = units_spawn(w, m, UNIT_SNIPER, 0u, 6.5f, 16.5f);
    int e_far = units_spawn(w, m, UNIT_SOLDIER, 1u, 18.0f, 16.5f); /* d=11.5 > 10.5 base sniper range! */
    ASSERT_TRUE(snp >= 0 && e_far >= 0);
    w->units[e_far].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[e_far].hp, 100.0f, 1e-3); /* out of unspotted sniper range */
    int sct = units_spawn(w, m, UNIT_SCOUT, 0u, 14.5f, 16.5f); /* spots e_far at d=3.5 <= 8.5! */
    ASSERT_TRUE(sct >= 0);
    w->units[sct].ammo = 0u; /* only sniper fires */
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[e_far].hp < 100.0f); /* spotted sniper hit at d=11.5! */

    free(w); free(q); free(astar); free(m);
}

static void test_m3b1_fog_of_war_pov_ai_and_airstrikes(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. 3-state Fog of War (0=UNEXPLORED -> 2=VISIBLE -> 1=EXPLORED), ridge blocking vs flying drone
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 4; y <= 28; y++) map_set_height(m, 14, y, 2u);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->fog_enabled = true;
    int sol = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 16.5f);
    ASSERT_TRUE(sol >= 0);
    units_update_fog(w, m);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 10, 16), FOG_VISIBLE);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 26, 16), FOG_UNEXPLORED);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 16, 16), FOG_UNEXPLORED); /* h=2 ridge blocks ground soldier */

    // Move soldier away beyond 7.0 vision range -> previous tile transitions VISIBLE (2) -> EXPLORED (1)
    w->units[sol].x = 1.5f;
    units_update_fog(w, m);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 10, 16), FOG_EXPLORED);

    // Flying drone sees right over the h=2 ridge and unlocks indirect artillery fire under FOW!
    int art = units_spawn(w, m, UNIT_ARTILLERY, 0u, 5.5f, 16.5f);
    int esol = units_spawn(w, m, UNIT_SOLDIER, 1u, 17.5f, 16.5f);
    ASSERT_TRUE(art >= 0 && esol >= 0);
    w->units[esol].ammo = 0u;
    units_update_fog(w, m);
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[esol].hp, 100.0f, 1e-3); /* unseen behind FOW -> artillery cannot blind-fire */

    int drn = units_spawn(w, m, UNIT_DRONE, 0u, 11.5f, 16.5f);
    ASSERT_TRUE(drn >= 0);
    units_update_fog(w, m);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 17, 16), FOG_VISIBLE); /* drone sees over ridge! */
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[esol].hp < 100.0f); /* artillery fires now that drone spotted target! */

    // 2. Honest Enemy POV AI: red does NOT attack unseen blue behind FOW until red drone spots blue
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->fog_enabled = true;
    w->ai_enabled = true;
    w->ai_attack_timer = 0.02f;
    int b_hid = units_spawn(w, m, UNIT_SOLDIER, 0u, 4.5f, 16.5f);
    int r_atk = units_spawn(w, m, UNIT_SOLDIER, 1u, 26.5f, 16.5f);
    ASSERT_TRUE(b_hid >= 0 && r_atk >= 0);
    units_update_fog(w, m);
    for (int t = 0; t < 15; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[r_atk].state, UNIT_STATE_IDLE); /* unseen blue -> red AI stays honest */

    int r_drn = units_spawn(w, m, UNIT_DRONE, 1u, 12.5f, 16.5f);
    ASSERT_TRUE(r_drn >= 0);
    w->ai_attack_timer = 0.02f;
    units_update_fog(w, m);
    for (int t = 0; t < 15; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[r_atk].state, UNIT_STATE_MOVING); /* spotted by red drone -> red AI attacks! */

    // 3. Close Air Support: rejects UNEXPLORED under FOW, succeeds on explored/visible, drops 4 bombs,
    //    damages enemies & buildings, carves craters, emits AUDIO_EVT_AIR, and cleans up after flyover
    map_init(m, 40, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->fog_enabled = true;
    int b_sc = units_spawn(w, m, UNIT_DRONE, 0u, 18.5f, 16.5f);
    int e_cl = units_spawn(w, m, UNIT_SOLDIER, 1u, 20.5f, 16.5f);
    int e_bl = map_add_building(m, 22, 16, BLDG_HOUSE, 1u, 0u);
    ASSERT_TRUE(b_sc >= 0 && e_cl >= 0 && e_bl >= 0);
    w->units[e_cl].ammo = 0u;
    units_update_fog(w, m);
    ASSERT_TRUE(!units_call_airstrike(w, m, 0u, 37.5f, 3.5f)); /* UNEXPLORED rejected! */
    ASSERT_TRUE(units_call_airstrike(w, m, 0u, 20.5f, 16.5f)); /* VISIBLE accepted! */
    ASSERT_TRUE(!units_call_airstrike(w, m, 0u, 20.5f, 16.5f)); /* cooldown enforced! */
    ASSERT_TRUE(w->air_cd[0] > 20.0f);

    bool saw_air_evt = false;
    float bl_hp0 = m->buildings[e_bl].hp;
    for (int t = 0; t < 360; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        for (int i = 0; i < w->audio_event_count; i++) {
            if (w->audio_events[i].kind == AUDIO_EVT_AIR) saw_air_evt = true;
        }
        units_clear_audio_events(w);
    }
    ASSERT_TRUE(saw_air_evt);
    ASSERT_TRUE(!w->units[e_cl].active || w->units[e_cl].hp < 100.0f);
    ASSERT_TRUE(!m->buildings[e_bl].active || m->buildings[e_bl].hp < bl_hp0);
    int active_air = 0;
    for (int a = 0; a < MAX_AIRSTRIKES; a++) if (w->airstrikes[a].active) active_air++;
    ASSERT_EQ_INT(active_air, 0); /* aircraft cleanly exited map */

    // 4. Autonomous mutual aid, anti-drone targeting priority, high-ground/cover seeking & damage-altered intensity
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    // Anti-drone priority: MG prioritizes enemy scouting drone over closer enemy soldier
    int mg = units_spawn(w, m, UNIT_MG, 0u, 10.5f, 10.5f);
    int e_gr = units_spawn(w, m, UNIT_SOLDIER, 1u, 13.5f, 10.5f);
    int e_dr = units_spawn(w, m, UNIT_DRONE,   1u, 15.5f, 10.5f);
    ASSERT_TRUE(mg >= 0 && e_gr >= 0 && e_dr >= 0);
    w->units[e_gr].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[e_dr].hp < w->units[e_dr].hp_max); /* MG shot enemy scouting drone first! */

    // Auto-supply truck helps low-ammo teammate automatically
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int trk = units_spawn(w, m, UNIT_SUPPLY,  0u, 6.5f, 10.5f);
    int dry = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 10.5f);
    ASSERT_TRUE(trk >= 0 && dry >= 0);
    w->units[dry].ammo = 2u;
    for (int t = 0; t < 180; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[trk].x > 8.0f); /* supply truck moved autonomously to help dry teammate! */

    // Damage-altered audio intensity: heavy AT hit intensity strictly > rifle bounce intensity
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int rf = units_spawn(w, m, UNIT_SOLDIER, 0u, 8.5f, 8.5f);
    int h1 = units_spawn(w, m, UNIT_HEAVY_TANK, 1u, 11.5f, 8.5f);
    w->units[h1].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    uint8_t bounce_int = 0u;
    for (int i = 0; i < w->audio_event_count; i++) {
        if (w->audio_events[i].kind == AUDIO_EVT_HIT) bounce_int = w->audio_events[i].intensity;
    }
    units_init(w);
    int at2 = units_spawn(w, m, UNIT_AT, 0u, 8.5f, 8.5f);
    int h2  = units_spawn(w, m, UNIT_HEAVY_TANK, 1u, 11.5f, 8.5f);
    ASSERT_TRUE(rf >= 0 && h1 >= 0 && at2 >= 0 && h2 >= 0);
    w->units[h2].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    uint8_t pen_int = 0u;
    for (int i = 0; i < w->audio_event_count; i++) {
        if (w->audio_events[i].kind == AUDIO_EVT_HIT) pen_int = w->audio_events[i].intensity;
    }
    ASSERT_TRUE(bounce_int > 0u && pen_int > bounce_int + 80u);

    free(w); free(q); free(astar); free(m);
}

static void test_m3b1_audio_weapons_and_air(void) {
    osc_audio_t audio;
    osc_audio_init(&audio, "127.0.0.1", 57129u, false);
    audio.enabled = true; /* dry-run packet counter + last_amp_sent */

    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    ASSERT_TRUE(w != NULL);
    units_init(w);
    iso_vec2_t cam = iso_world_to_screen(32.0f, 32.0f);

    // 1. All 10 distinct weapon kinds (0..9) + CAS air flyover emit independently without throttle collision
    for (uint8_t wk = 0; wk < 10u; wk++) {
        w->audio_events[w->audio_event_count++] = (audio_event_t){
            .wx = 32.0f, .wy = 32.0f, .kind = AUDIO_EVT_FIRE, .subtype = wk, .flag = 0u, .intensity = 128u
        };
    }
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.0f, .wy = 32.0f, .kind = AUDIO_EVT_AIR, .subtype = 0u, .flag = 1u, .intensity = 255u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 10.0);
    ASSERT_EQ_INT((int)audio.packets_sent, 11);

    // 2. Damage-altered amplitude scaling: heavy penetration strictly louder than small-arms bounce
    ASSERT_NEAR(osc_audio_scale_amp(0.5f, 0u), 0.5f, 1e-4);
    ASSERT_NEAR(osc_audio_scale_amp(0.5f, 128u), 0.5f, 1e-4);
    ASSERT_TRUE(osc_audio_scale_amp(0.5f, 255u) > osc_audio_scale_amp(0.5f, 40u) * 3.5f);

    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.0f, .wy = 32.0f, .kind = AUDIO_EVT_HIT, .subtype = 1u, .flag = 2u, .intensity = 40u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 11.0);
    float amp_bounce = audio.last_amp_sent;

    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.0f, .wy = 32.0f, .kind = AUDIO_EVT_HIT, .subtype = 1u, .flag = 0u, .intensity = 255u
    };
    osc_audio_emit_events(&audio, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 12.0);
    float amp_pen = audio.last_amp_sent;
    ASSERT_TRUE(amp_bounce >= 0.06f && amp_pen > amp_bounce * 3.5f && amp_pen <= 1.45f);

    osc_audio_shutdown(&audio);
    free(w);
}

static void test_m3b1_fix_drone_fow_audio_scout_armor_autonomy(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // Fix #3: fog_best_vr lives inside unit_world_t (not 128KB on stack)
    ASSERT_EQ_INT((int)sizeof(w->fog_best_vr), 2 * MAP_MAX_CELLS);

    // Fix #1: Flying UNIT_DRONE immune to ice-crack, river thaw teleport, panic/routing, and A* queueing
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 6; y <= 24; y++) {
        for (int x = 14; x <= 18; x++) map_set_terrain(m, x, y, TERRAIN_WATER);
    }
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->weather.auto_temp = false;
    w->weather.manual_temp_step = 3u;
    m->temperature_c = -12.0f;
    m->freeze_level = 1.0f;

    int dr = units_spawn(w, m, UNIT_DRONE, 0u, 16.5f, 15.5f);
    int e_art = units_spawn(w, m, UNIT_ARTILLERY, 1u, 25.5f, 15.5f);
    int b_bait = units_spawn(w, m, UNIT_SOLDIER, 0u, 16.5f, 16.5f);
    ASSERT_TRUE(dr >= 0 && e_art >= 0 && b_bait >= 0);
    w->units[b_bait].ammo = 0u;
    w->units[e_art].fire_cd = 0.0f;
    // Artillery shell cracks frozen river right under hovering drone
    for (int t = 0; t < 15 && w->total_shots_fired == 0u; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->total_shots_fired > 0u);
    ASSERT_NEAR(w->units[dr].hp, w->units[dr].hp_max, 1e-3);
    ASSERT_NEAR(w->units[dr].x, 16.5f, 0.25f);

    // Thaw river beneath hovering drone -> drone stays in place above water & unharmed
    w->weather.manual_temp_step = 1u;
    m->temperature_c = 12.0f;
    m->freeze_level = 0.88f;
    ASSERT_TRUE(map_is_river_frozen(m));
    for (int t = 0; t < 300 && map_is_river_frozen(m); t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!map_is_river_frozen(m));
    ASSERT_NEAR(w->units[dr].x, 16.5f, 0.25f);
    ASSERT_NEAR(w->units[dr].hp, w->units[dr].hp_max, 1e-3);

    // Unmanned drone never panics / routes into ground A* even under extreme suppression
    w->units[dr].selected = true;
    units_debug_suppress_selected(w, -100.0f);
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[dr].psych_state, PSYCH_STEADY);
    ASSERT_TRUE(w->units[dr].state != UNIT_STATE_ROUTED);
    ASSERT_TRUE(!w->units[dr].path_pending);

    // Suppressed UNIT_AT must NOT blind-fire rockets at flying drone
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int at_s = units_spawn(w, m, UNIT_AT, 0u, 10.5f, 10.5f);
    int e_dr = units_spawn(w, m, UNIT_DRONE, 1u, 19.5f, 10.5f); /* beyond AT range 6.5, within +3.0 suppressive scan */
    ASSERT_TRUE(at_s >= 0 && e_dr >= 0);
    w->units[at_s].suppression = 55.0f;
    w->units[at_s].stray_shot_cd = 0.0f;
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT((int)w->total_shots_fired, 0);

    // Fix #2: FOW audio gating blocks unseen enemy events while allowing visible + friendly CAS
    map_init(m, 32, 32, TERRAIN_GRASS);
    units_init(w);
    w->fog_enabled = true;
    int f_vis = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 16.5f);
    ASSERT_TRUE(f_vis >= 0);
    units_update_fog(w, m);
    w->fog[0][16 * m->w + 20] = FOG_EXPLORED; /* explored tile for friendly CAS call */
    osc_audio_t oa;
    osc_audio_init(&oa, "127.0.0.1", 57131u, false);
    oa.enabled = true;
    iso_vec2_t cam = iso_world_to_screen(16.0f, 16.0f);
    w->audio_event_count = 0;
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 28.5f, 16.5f, AUDIO_EVT_FIRE, 0u, 0u, 128u }; /* UNEXPLORED: blocked */
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 28.5f, 16.5f, AUDIO_EVT_AIR,  1u, 0u, 200u }; /* enemy CAS in UNEXPLORED: blocked */
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 10.5f, 16.5f, AUDIO_EVT_FIRE, 1u, 0u, 128u }; /* VISIBLE: allowed */
    w->audio_events[w->audio_event_count++] = (audio_event_t){ 20.5f, 16.5f, AUDIO_EVT_AIR,  0u, 0u, 200u }; /* friendly CAS on EXPLORED: allowed */
    osc_audio_emit_events(&oa, w, cam.x, cam.y, 1.5f, 1280.0f, 720.0f, 5.0);
    ASSERT_EQ_INT((int)oa.packets_sent, 2);
    osc_audio_shutdown(&oa);

    // Fix #4: UNIT_SCOUT spots at full 13.0 vision range (e.g. d=11.0 > old 8.5) for friendly Sniper
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int snp = units_spawn(w, m, UNIT_SNIPER, 0u, 6.5f, 16.5f);
    int sct = units_spawn(w, m, UNIT_SCOUT,  0u, 7.0f, 16.5f); /* d to enemy = 11.0 (in 8.5..13.0!) */
    int e_t = units_spawn(w, m, UNIT_SOLDIER, 1u, 18.0f, 16.5f); /* d from sniper = 11.5 > 10.5 base */
    ASSERT_TRUE(snp >= 0 && sct >= 0 && e_t >= 0);
    w->units[sct].ammo = 0u;
    w->units[e_t].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[e_t].hp < 100.0f);

    // Fix #5: UNIT_HEAVY_TANK receives 0.5x death shock & gives 0.55x support reduction like UNIT_TANK
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ht = units_spawn(w, m, UNIT_HEAVY_TANK, 0u, 10.5f, 10.5f);
    int ally_w = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.0f, 10.5f);
    int victim = units_spawn(w, m, UNIT_SOLDIER, 0u, 11.5f, 11.0f);
    ASSERT_TRUE(ht >= 0 && ally_w >= 0 && victim >= 0);
    w->units[ht].morale = 80.0f;
    w->units[ally_w].morale = 80.0f;
    w->units[victim].selected = true;
    units_debug_wound_selected(w, q, 200.0f);
    ASSERT_TRUE(w->units[ht].morale >= 75.5f);    /* 0.5x shock (<= 4.0 loss), not 8.0! */
    ASSERT_TRUE(w->units[ally_w].morale >= 75.0f); /* supported by HTANK (0.55x => 4.4 loss), not 8.0! */

    // Fix #6: Unreachable auto-medic throttles A* via cooldown & selected supply truck obeys player
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) map_set_terrain(m, 14, y, TERRAIN_WATER);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int med = units_spawn(w, m, UNIT_MEDIC, 0u, 12.5f, 16.5f);
    int wnd = units_spawn(w, m, UNIT_SOLDIER, 0u, 16.5f, 16.5f); /* d=4.0 across impassable river */
    int trk = units_spawn(w, m, UNIT_SUPPLY, 0u, 6.5f, 10.5f);
    int dry = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    ASSERT_TRUE(med >= 0 && wnd >= 0 && trk >= 0 && dry >= 0);
    w->units[wnd].hp = 30.0f;
    w->units[dry].ammo = 1u;
    w->units[trk].selected = true; /* player-selected supply truck must NOT wander off autonomously */
    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->total_astar_queries <= 2u); /* cooldown prevented 60 Hz unreachable A* churn! */
    ASSERT_EQ_INT(w->units[trk].state, UNIT_STATE_IDLE);

    free(w); free(q); free(astar); free(m);
}

static void test_supply_truck_repairs_vehicles_and_buildings(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Supply truck aura (2.5 tiles) repairs friendly damaged ground vehicles (incl. other supply trucks),
    //    consumes cargo_supply (0.5/HP), emits spark + action audio; does NOT self-repair, heal infantry, or repair enemy
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int sup1 = units_spawn(w, m, UNIT_SUPPLY,    0u, 10.5f, 10.5f);
    int tk   = units_spawn(w, m, UNIT_TANK,      0u, 12.2f, 10.5f);
    int ar   = units_spawn(w, m, UNIT_ARTILLERY, 0u, 10.5f, 12.2f);
    int sup2 = units_spawn(w, m, UNIT_SUPPLY,    0u,  8.8f, 10.5f);
    int inf  = units_spawn(w, m, UNIT_SOLDIER,   0u, 10.5f,  8.8f);
    int drn  = units_spawn(w, m, UNIT_DRONE,     0u, 11.5f, 11.5f);
    ASSERT_TRUE(sup1 >= 0 && tk >= 0 && ar >= 0 && sup2 >= 0 && inf >= 0 && drn >= 0);
    w->units[sup1].hp = 70.0f;
    w->units[sup1].cargo_supply = 200.0f;
    w->units[sup2].hp = 60.0f;
    w->units[sup2].cargo_supply = 0.0f; /* empty cargo -> cannot repair sup1 */
    w->units[tk].hp = 100.0f;
    w->units[ar].hp = 60.0f;
    w->units[inf].hp = 50.0f;
    w->units[drn].hp = 20.0f;

    bool saw_repair_audio = false;
    bool saw_spark = false;
    for (int t = 0; t < 120; t++) { /* 2.0 s -> ~28 HP repaired per vehicle */
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        for (int i = 0; i < w->audio_event_count; i++) {
            if (w->audio_events[i].kind == AUDIO_EVT_ACTION &&
                w->audio_events[i].subtype == 2u && w->audio_events[i].flag == 1u) {
                saw_repair_audio = true;
            }
        }
        for (int i = 0; i < w->particle_count; i++) {
            if (w->particles[i].kind == PARTICLE_SPARK) saw_spark = true;
        }
        units_clear_audio_events(w);
    }
    ASSERT_TRUE(w->units[tk].hp > 120.0f);
    ASSERT_TRUE(w->units[ar].hp > 80.0f);
    ASSERT_TRUE(w->units[sup2].hp > 80.0f);
    ASSERT_NEAR(w->units[sup1].hp, 70.0f, 0.01);  /* no self-repair */
    ASSERT_NEAR(w->units[inf].hp,  50.0f, 0.01);  /* infantry not repaired by supply truck */
    ASSERT_NEAR(w->units[drn].hp,  20.0f, 0.01);  /* air unit not repaired by ground truck */
    ASSERT_TRUE(w->units[sup1].cargo_supply < 175.0f && w->units[sup1].cargo_supply > 140.0f);
    ASSERT_TRUE(saw_repair_audio);
    ASSERT_TRUE(saw_spark);

    // Enemy damaged tank beside friendly supply truck must NOT be repaired
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int fsup = units_spawn(w, m, UNIT_SUPPLY, 0u, 10.5f, 10.5f);
    int etk  = units_spawn(w, m, UNIT_TANK,   1u, 12.0f, 10.5f);
    ASSERT_TRUE(fsup >= 0 && etk >= 0);
    w->units[etk].hp = 100.0f;
    w->units[etk].ammo = 0u;
    for (int t = 0; t < 60; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(w->units[etk].hp, 100.0f, 0.01);

    // 2. Building repair: restores friendly & friendly-occupied buildings from SHELL -> INTACT,
    //    ignores enemy, enemy-occupied, and unoccupied neutral buildings
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int bf   = map_add_building(m, 14, 10, BLDG_HOUSE,   0u, 0u);
    int bn   = map_add_building(m, 10, 14, BLDG_COTTAGE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
    int be   = map_add_building(m, 10,  6, BLDG_HOUSE,   1u, 0u);
    int bneu = map_add_building(m,  6, 10, BLDG_HOUSE,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
    ASSERT_TRUE(bf >= 0 && bn >= 0 && be >= 0 && bneu >= 0);
    m->buildings[bf].hp = 50.0f;   /* 25% -> SHELL (stage 2) */
    m->buildings[bn].hp = 35.0f;   /* 29% -> SHELL (stage 2) */
    m->buildings[bn].occupant_faction = 0u;
    m->buildings[bn].occupant_count = 1u;
    m->buildings[be].hp = 50.0f;
    m->buildings[bneu].hp = 50.0f;
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[bf]), 2);
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[bn]), 2);

    int sb1 = units_spawn(w, m, UNIT_SUPPLY, 0u, 12.5f, 10.5f); /* beside bf */
    int sb2 = units_spawn(w, m, UNIT_SUPPLY, 0u, 10.5f, 12.5f); /* beside bn */
    int sb3 = units_spawn(w, m, UNIT_SUPPLY, 0u,  8.5f,  8.5f); /* within 2.5 of be & bneu */
    ASSERT_TRUE(sb1 >= 0 && sb2 >= 0 && sb3 >= 0);
    w->units[sb1].selected = true;
    w->units[sb2].selected = true;
    w->units[sb3].selected = true;
    float sb1_cargo0 = w->units[sb1].cargo_supply;

    for (int t = 0; t < 600; t++) { /* 10.0 s at 16 HP/s -> up to +160 HP */
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        units_clear_audio_events(w);
    }
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[bf]), 0); /* restored SHELL -> INTACT */
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[bn]), 0); /* occupied neutral restored -> INTACT */
    ASSERT_NEAR(m->buildings[be].hp,   50.0f, 0.01);            /* enemy untouched */
    ASSERT_NEAR(m->buildings[bneu].hp, 50.0f, 0.01);            /* unoccupied neutral untouched */
    ASSERT_TRUE(w->units[sb1].cargo_supply < sb1_cargo0 - 60.0f);

    // 3. Idle unselected supply truck auto-dispatches (<= 14 tiles) to damaged friendly vehicle
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int asup = units_spawn(w, m, UNIT_SUPPLY, 0u,  6.5f, 10.5f);
    int dtk  = units_spawn(w, m, UNIT_TANK,   0u, 14.5f, 10.5f);
    ASSERT_TRUE(asup >= 0 && dtk >= 0);
    w->units[dtk].hp = 100.0f; /* < 85% HP, full ammo & full supply */
    for (int t = 0; t < 360; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[dtk].hp > 115.0f);

    // 4. Idle unselected supply truck auto-dispatches (<= 14 tiles) to damaged friendly 2x2 building
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int bfac = map_add_building(m, 14, 10, BLDG_FACTORY, 0u, 0u);
    ASSERT_TRUE(bfac >= 0);
    m->buildings[bfac].hp = 120.0f; /* < 85% HP */
    int bsup = units_spawn(w, m, UNIT_SUPPLY, 0u, 6.5f, 10.5f);
    ASSERT_TRUE(bsup >= 0);
    for (int t = 0; t < 420; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(m->buildings[bfac].hp > 140.0f);

    free(w); free(q); free(astar); free(m);
}

static void test_rookie_vs_veteran_direct_hit_accuracy(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Static precision curve: rank-0 rookies have markedly lower precision than rank-2 veterans & rank-3 elites
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int r_inf = units_spawn(w, m, UNIT_SOLDIER, 0u,  6.5f,  6.5f);
    int v_inf = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f,  6.5f);
    int e_inf = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f,  6.5f);
    int r_tnk = units_spawn(w, m, UNIT_TANK,    0u,  6.5f, 10.5f);
    int v_tnk = units_spawn(w, m, UNIT_TANK,    0u,  8.5f, 10.5f);
    int r_snp = units_spawn(w, m, UNIT_SNIPER,  0u,  6.5f, 14.5f);
    int v_snp = units_spawn(w, m, UNIT_SNIPER,  0u,  8.5f, 14.5f);
    int r_mg  = units_spawn(w, m, UNIT_MG,      0u,  6.5f, 18.5f);
    int v_mg  = units_spawn(w, m, UNIT_MG,      0u,  8.5f, 18.5f);
    ASSERT_TRUE(r_inf >= 0 && v_inf >= 0 && e_inf >= 0 && r_tnk >= 0 && v_tnk >= 0 &&
                r_snp >= 0 && v_snp >= 0 && r_mg >= 0 && v_mg >= 0);

    w->units[v_inf].xp = 350u; w->units[v_inf].frags = 4u; w->units[v_inf].rank = unit_rank_from_xp(350u);
    w->units[e_inf].xp = 750u; w->units[e_inf].frags = 8u; w->units[e_inf].rank = unit_rank_from_xp(750u);
    w->units[v_tnk].xp = 350u; w->units[v_tnk].frags = 4u; w->units[v_tnk].rank = unit_rank_from_xp(350u);
    w->units[v_snp].xp = 350u; w->units[v_snp].frags = 4u; w->units[v_snp].rank = unit_rank_from_xp(350u);
    w->units[v_mg ].xp = 350u; w->units[v_mg ].frags = 4u; w->units[v_mg ].rank = unit_rank_from_xp(350u);

    ASSERT_TRUE(unit_precision(&w->units[r_inf]) <= 0.32f);
    ASSERT_TRUE(unit_precision(&w->units[v_inf]) >= 0.78f);
    ASSERT_TRUE(unit_precision(&w->units[e_inf]) >= 0.92f);
    ASSERT_TRUE(unit_precision(&w->units[r_tnk]) <= 0.42f);
    ASSERT_TRUE(unit_precision(&w->units[v_tnk]) >= 0.85f);
    ASSERT_TRUE(unit_precision(&w->units[r_snp]) <= 0.56f);
    ASSERT_TRUE(unit_precision(&w->units[v_snp]) >= 0.92f);
    ASSERT_TRUE(unit_precision(&w->units[r_mg ]) <= 0.26f);
    ASSERT_TRUE(unit_precision(&w->units[v_mg ]) >= 0.72f);

    // 2. Controlled live-fire direct-hit rate (50 follow-up shots at equal close-medium range):
    //    veteran lands > 2x + 12 as many direct hits as rookie, and rookie misses > 70% of shots
    int rookie_hits = 0, vet_hits = 0;
    const int n_shots = 50;

    // Rookie range trial (d=3.0 out of 5.5 rifle range -> ~55% range)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int r_sh = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f, 16.5f);
    int r_tg = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f, 16.5f); /* d=3.0 (~55% of rifle 5.5 range) */
    ASSERT_TRUE(r_sh >= 0 && r_tg >= 0);
    w->units[r_sh].shots_fired = 1u; /* bypass first_aimed opening shot */
    w->units[r_sh].ammo = 200u; w->units[r_sh].ammo_max = 200u;
    w->units[r_tg].ammo = 0u;
    w->units[r_tg].hp_max = 10000.0f; w->units[r_tg].hp = 10000.0f;
    for (int s = 0; s < n_shots; s++) {
        w->units[r_sh].fire_cd = 0.0f;
        w->units[r_sh].recoil = 0.15f;
        w->units[r_sh].xp = 0u; w->units[r_sh].rank = 0u; w->units[r_sh].frags = 0u;
        w->units[r_tg].morale = 100.0f; w->units[r_tg].suppression = 0.0f;
        float hp_before = w->units[r_tg].hp;
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (hp_before - w->units[r_tg].hp > 10.0f) rookie_hits++; /* direct rifle hit (14 dmg), not near-miss */
    }

    // Veteran range trial (identical distance & rng seed)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int v_sh = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f, 16.5f);
    int v_tg = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f, 16.5f);
    ASSERT_TRUE(v_sh >= 0 && v_tg >= 0);
    w->units[v_sh].shots_fired = 1u;
    w->units[v_sh].ammo = 200u; w->units[v_sh].ammo_max = 200u;
    w->units[v_sh].xp = 350u; w->units[v_sh].frags = 4u; w->units[v_sh].rank = unit_rank_from_xp(350u);
    w->units[v_tg].ammo = 0u;
    w->units[v_tg].hp_max = 10000.0f; w->units[v_tg].hp = 10000.0f;
    for (int s = 0; s < n_shots; s++) {
        w->units[v_sh].fire_cd = 0.0f;
        w->units[v_sh].recoil = 0.15f;
        w->units[v_tg].morale = 100.0f; w->units[v_tg].suppression = 0.0f;
        float hp_before = w->units[v_tg].hp;
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (hp_before - w->units[v_tg].hp > 10.0f) vet_hits++;
    }

    ASSERT_TRUE(rookie_hits <= 14); /* <= 28% direct hit rate for green conscript at 55% range */
    ASSERT_TRUE(vet_hits >= 30);    /* >= 60% direct hit rate for veteran at 55% range */
    ASSERT_TRUE(vet_hits >= rookie_hits * 2 + 12);

    free(w); free(q); free(astar); free(m);
}

static void test_veteran_survivability_and_evasion(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Static survivability & suppression resistance curves
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int r0 = units_spawn(w, m, UNIT_SOLDIER, 1u, 10.5f, 10.5f);
    int r1 = units_spawn(w, m, UNIT_SOLDIER, 1u, 12.5f, 10.5f);
    int r2 = units_spawn(w, m, UNIT_SOLDIER, 1u, 14.5f, 10.5f);
    int r3 = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f, 10.5f);
    ASSERT_TRUE(r0 >= 0 && r1 >= 0 && r2 >= 0 && r3 >= 0);
    w->units[r1].xp = 120u; w->units[r1].frags = 2u; w->units[r1].rank = unit_rank_from_xp(120u);
    w->units[r2].xp = 350u; w->units[r2].frags = 4u; w->units[r2].rank = unit_rank_from_xp(350u);
    w->units[r3].xp = 750u; w->units[r3].frags = 8u; w->units[r3].rank = unit_rank_from_xp(750u);

    ASSERT_NEAR(unit_damage_taken_mult(&w->units[r0]), 1.00f, 1e-4);
    float d1 = unit_damage_taken_mult(&w->units[r1]);
    float d2 = unit_damage_taken_mult(&w->units[r2]);
    float d3 = unit_damage_taken_mult(&w->units[r3]);
    ASSERT_TRUE(d1 >= 0.76f && d1 <= 0.84f);
    ASSERT_TRUE(d2 >= 0.58f && d2 <= 0.66f);
    ASSERT_NEAR(d3, 0.46f, 0.02);

    ASSERT_NEAR(unit_supp_taken_mult(&w->units[r0]), 1.00f, 1e-4);
    ASSERT_TRUE(unit_supp_taken_mult(&w->units[r2]) <= 0.74f);
    ASSERT_TRUE(unit_supp_taken_mult(&w->units[r3]) <= 0.60f);
    w->units[r3].xp = 1200u;
    ASSERT_NEAR(unit_supp_taken_mult(&w->units[r3]), 0.55f, 1e-4);
    w->units[r3].xp = 750u;

    // 2. Controlled opening shot: elite target takes <= 0.50x HP & <= 0.62x suppression of rookie target
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int sh_a = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f,  8.5f);
    int tg_r = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f,  8.5f);
    int sh_b = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f, 18.5f);
    int tg_e = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f, 18.5f);
    ASSERT_TRUE(sh_a >= 0 && tg_r >= 0 && sh_b >= 0 && tg_e >= 0);
    w->units[sh_a].xp = 350u; w->units[sh_a].frags = 4u; w->units[sh_a].rank = 2u;
    w->units[sh_b].xp = 350u; w->units[sh_b].frags = 4u; w->units[sh_b].rank = 2u;
    w->units[tg_r].ammo = 0u;
    w->units[tg_e].ammo = 0u;
    w->units[tg_e].xp = 750u; w->units[tg_e].frags = 8u; w->units[tg_e].rank = 3u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float hp_loss_r = w->units[tg_r].hp_max - w->units[tg_r].hp;
    float hp_loss_e = w->units[tg_e].hp_max - w->units[tg_e].hp;
    ASSERT_TRUE(hp_loss_r > 10.0f && hp_loss_e > 0.0f);
    ASSERT_TRUE(hp_loss_e <= hp_loss_r * 0.50f);
    ASSERT_TRUE(w->units[tg_e].suppression <= w->units[tg_r].suppression * 0.62f);

    // 3. Controlled 50-shot fieldcraft evasion: rank-3 elite target is hit directly fewer times than rank-0 target
    int hits_on_r0 = 0, hits_on_r3 = 0;
    for (int trial = 0; trial < 2; trial++) {
        map_init(m, 32, 32, TERRAIN_GRASS);
        astar_ctx_init(astar);
        path_queue_init(q);
        units_init(w);
        int sh = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f, 16.5f);
        int tg = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.5f, 16.5f);
        w->units[sh].xp = 200u; w->units[sh].frags = 2u; w->units[sh].rank = 1u;
        w->units[sh].shots_fired = 1u;
        w->units[sh].ammo = 200u; w->units[sh].ammo_max = 200u;
        w->units[tg].ammo = 0u;
        w->units[tg].hp_max = 10000.0f; w->units[tg].hp = 10000.0f;
        if (trial == 1) {
            w->units[tg].xp = 750u; w->units[tg].frags = 8u; w->units[tg].rank = 3u;
        }
        int hits = 0;
        for (int s = 0; s < 50; s++) {
            w->units[sh].fire_cd = 0.0f;
            w->units[sh].recoil = 0.15f;
            w->units[sh].xp = 200u; w->units[sh].rank = 1u;
            w->units[tg].morale = 100.0f; w->units[tg].suppression = 0.0f;
            float before = w->units[tg].hp;
            units_tick(w, m, astar, q, UNIT_FIXED_DT);
            if (before - w->units[tg].hp > 5.0f) hits++;
        }
        if (trial == 0) hits_on_r0 = hits;
        else            hits_on_r3 = hits;
    }
    ASSERT_TRUE(hits_on_r3 < hits_on_r0);

    // 4. Debug wound helper remains exact on elite unit (42.0f)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int dbg_e = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    w->units[dbg_e].xp = 750u; w->units[dbg_e].frags = 8u; w->units[dbg_e].rank = 3u;
    w->units[dbg_e].selected = true;
    float dbg_hp0 = w->units[dbg_e].hp;
    units_debug_wound_selected(w, q, 42.0f);
    ASSERT_NEAR(dbg_hp0 - w->units[dbg_e].hp, 42.0f, 1e-3);

    free(w); free(q); free(astar); free(m);
}

static void test_bldg_hq_placement_combat_bounty_and_atlas(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    atlas_t* a = calloc(1, sizeof(atlas_t));

    // 1. map_place_hq places 2x2 BLDG_HQ with custom HP and refuses TERRAIN_DEPOT overlap
    map_init(m, 32, 32, TERRAIN_GRASS);
    map_set_terrain(m, 10, 10, TERRAIN_ROCK);
    int ehq = map_place_hq(m, 10, 10, 1u, 650.0f);
    ASSERT_TRUE(ehq >= 0);
    ASSERT_EQ_INT(m->buildings[ehq].kind, BLDG_HQ);
    ASSERT_EQ_INT(m->buildings[ehq].w, 2);
    ASSERT_EQ_INT(m->buildings[ehq].h, 2);
    ASSERT_NEAR(m->buildings[ehq].hp, 650.0f, 1e-3);
    ASSERT_NEAR(m->buildings[ehq].hp_max, 650.0f, 1e-3);

    map_add_depot(m, 16, 16, 0u);
    ASSERT_EQ_INT(map_place_hq(m, 15, 15, 0u, 900.0f), -1);
    ASSERT_EQ_INT(map_get_terrain(m, 16, 16), TERRAIN_DEPOT);
    int fhq = map_place_hq(m, 4, 10, 0u, 900.0f);
    ASSERT_TRUE(fhq >= 0);

    // 2. RMB on empty enemy BLDG_HQ ALWAYS attacks (never garrisons), while own BLDG_HQ allows garrison
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int inf = units_spawn(w, m, UNIT_SOLDIER, 0u, 8.5f, 10.5f);
    int tnk = units_spawn(w, m, UNIT_TANK,    0u, 7.5f, 11.5f);
    ASSERT_TRUE(inf >= 0 && tnk >= 0);
    w->units[inf].selected = true;
    w->units[tnk].selected = true;
    units_order_building_interact(w, m, astar, q, ehq);
    ASSERT_EQ_INT(w->units[inf].target_bldg, ehq);
    ASSERT_EQ_INT(w->units[inf].enter_bldg, -1);
    ASSERT_EQ_INT(w->units[tnk].target_bldg, ehq);
    ASSERT_EQ_INT(w->units[tnk].enter_bldg, -1);

    w->units[tnk].selected = false;
    units_order_building_interact(w, m, astar, q, fhq);
    ASSERT_EQ_INT(w->units[inf].enter_bldg, fhq);

    // 3. Standing soldier auto-targets visible enemy BLDG_HQ; units_bldg_fog checks all 2x2 tiles
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->fog_enabled = true;
    w->fog_w = m->w; w->fog_h = m->h;
    memset(w->fog, 0, sizeof(w->fog));
    w->fog[0][11 * m->w + 11] = FOG_VISIBLE; /* ONLY SE tile of 2x2 HQ (10..11, 10..11) visible */
    ASSERT_EQ_INT(units_bldg_fog(w, 0u, &m->buildings[ehq]), FOG_VISIBLE);

    w->fog_enabled = false;
    int auto_s = units_spawn(w, m, UNIT_SOLDIER, 0u, 8.5f, 10.5f);
    ASSERT_TRUE(auto_s >= 0);
    float ehq_hp0 = m->buildings[ehq].hp;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(m->buildings[ehq].hp < ehq_hp0);

    // 4. Kill bounty + HQ collapse bounty credited to w->bounty_earned[0]
    int esol = units_spawn(w, m, UNIT_SOLDIER, 1u, 12.5f, 10.5f);
    int ftk  = units_spawn(w, m, UNIT_TANK,    0u,  7.5f, 10.5f);
    ASSERT_TRUE(esol >= 0 && ftk >= 0);
    w->units[esol].hp = 1.0f; w->units[esol].ammo = 0u;
    m->buildings[ehq].hp = 5.0f;
    w->bounty_earned[0] = 0u;
    for (int t = 0; t < 200 && (w->units[esol].active || m->buildings[ehq].active); t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(!w->units[esol].active);
    ASSERT_TRUE(!m->buildings[ehq].active);
    ASSERT_TRUE(w->bounty_earned[0] >= unit_kill_bounty(UNIT_SOLDIER) + 120u);

    // 5. Atlas integrity for SPR_BLDG_HQ_OK/DMG/SHELL (56x44 at y >= 716, non-empty, non-overlapping)
    atlas_generate(a);
    for (int st = 0; st < 3; st++) {
        const sprite_rect_t* r = &a->rects[SPR_BLDG_HQ_OK + st];
        ASSERT_EQ_INT(r->pw, 56);
        ASSERT_EQ_INT(r->ph, 44);
        ASSERT_TRUE(r->py >= 716 && r->py + r->ph <= ATLAS_H);
        int nz = 0;
        for (int y = r->py; y < r->py + r->ph; y++) {
            for (int x = r->px; x < r->px + r->pw; x++) {
                if ((a->pixels[y * ATLAS_W + x] >> 24) > 0u) nz++;
            }
        }
        ASSERT_TRUE(nz > 400);
        for (int o = 0; o < SPR_COUNT; o++) {
            if (o == SPR_BLDG_HQ_OK + st) continue;
            const sprite_rect_t* ro = &a->rects[o];
            if (ro->pw <= 0 || ro->ph <= 0) continue;
            bool overlap = !(r->px + r->pw <= ro->px || ro->px + ro->pw <= r->px ||
                             r->py + r->ph <= ro->py || ro->py + ro->ph <= r->py);
            ASSERT_TRUE(!overlap);
        }
    }

    free(a); free(w); free(q); free(astar); free(m);
}

static void test_campaign_economy_production_rally_and_scrap(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));

    // 1. Passive income: HQ (+8) + Warehouse (+3) + occupied neutral Factory (+5) + Depot (+2) = 18.0 REQ/s
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int hq  = map_place_hq(m, 6, 10, 0u, 900.0f);
    int wh  = map_add_building(m, 10, 10, BLDG_WAREHOUSE, 0u, 0u);
    int fac = map_add_building(m, 14, 10, BLDG_FACTORY, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
    map_add_depot(m, 8, 14, 0u);
    ASSERT_TRUE(hq >= 0 && wh >= 0 && fac >= 0);
    m->buildings[fac].occupant_faction = 0u;
    m->buildings[fac].occupant_count = 1u;

    c->econ[0].hq_bldg_id = (int8_t)hq;
    c->econ[0].hq_bldg_id = (int8_t)hq;
    c->econ[1].hq_bldg_id = -1;
    c->econ[0].req = 100.0f;
    c->econ[0].pop_cap = 40;
    c->econ[0].income_mult = 1.0f;
    c->econ[0].rally_tx = 18;
    c->econ[0].rally_ty = 10;

    campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(c->econ[0].req_rate, 18.0f, 0.05);

    // Collapsing warehouse drops income to 15.0 REQ/s; collapsing HQ drops passive income to 0.0
    map_damage_building(m, wh, 9999.0f);
    campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(c->econ[0].req_rate, 15.0f, 0.05);

    map_damage_building(m, hq, 9999.0f);
    campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(c->econ[0].req_rate, 0.0f, 0.01);

    // 2. Enqueue, cancel refund, build completion, rally dispatch & rank-0 recruit spawn
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    memset(c, 0, sizeof(*c));
    hq = map_place_hq(m, 6, 10, 0u, 900.0f);
    c->econ[0].hq_bldg_id = (int8_t)hq;
    c->econ[1].hq_bldg_id = -1;
    c->econ[0].req = 300.0f;
    c->econ[0].pop_cap = 40;
    c->econ[0].income_mult = 0.0f; /* isolate exact cost/refund math */
    campaign_hq_set_rally(c, m, 0u, 18, 10);

    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER));
    ASSERT_NEAR(c->econ[0].req, 260.0f, 0.01);
    ASSERT_EQ_INT(c->econ[0].queue_count, 1);
    ASSERT_TRUE(campaign_hq_cancel_last(c, 0u));
    ASSERT_NEAR(c->econ[0].req, 300.0f, 0.01);
    ASSERT_EQ_INT(c->econ[0].queue_count, 0);

    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_TANK));
    ASSERT_NEAR(c->econ[0].req, 80.0f, 0.01);
    for (int t = 0; t < 620; t++) { /* ~10.3 s > 9.5 s build time */
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_EQ_INT(c->econ[0].queue_count, 0);
    ASSERT_EQ_INT(campaign_count_faction_units(w, 0u), 1);
    int spawned_tk = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].kind == UNIT_TANK) { spawned_tk = i; break; }
    }
    ASSERT_TRUE(spawned_tk >= 0);
    ASSERT_EQ_INT(w->units[spawned_tk].rank, 0);
    ASSERT_EQ_INT(w->units[spawned_tk].goal_tx, 18);
    ASSERT_TRUE(w->units[spawned_tk].x > 9.0f); /* drove toward rally (18, 10) */

    // 3. Blocked HQ perimeter: holds unit in queue[0] without dropping or double-charging, spawns once unblocked
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    memset(c, 0, sizeof(*c));
    hq = map_place_hq(m, 10, 10, 0u, 900.0f);
    for (int y = 9; y <= 12; y++) {
        for (int x = 9; x <= 12; x++) {
            if (x >= 10 && x <= 11 && y >= 10 && y <= 11) continue;
            map_set_terrain(m, x, y, TERRAIN_ROCK);
        }
    }
    c->econ[0].hq_bldg_id = (int8_t)hq;
    c->econ[1].hq_bldg_id = -1;
    c->econ[0].req = 100.0f;
    c->econ[0].pop_cap = 20;
    c->econ[0].income_mult = 0.0f;
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER));
    for (int t = 0; t < 240; t++) campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT); /* 4.0 s > 3.0 s */
    ASSERT_EQ_INT(c->econ[0].queue_count, 1); /* still held! */
    ASSERT_EQ_INT(campaign_count_faction_units(w, 0u), 0);
    ASSERT_NEAR(c->econ[0].req, 60.0f, 0.01); /* no double charge */
    map_set_terrain(m, 12, 10, TERRAIN_GRASS); /* open 1 exit */
    for (int t = 0; t < 30; t++) campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(c->econ[0].queue_count, 0);
    ASSERT_EQ_INT(campaign_count_faction_units(w, 0u), 1);

    // 4. UNIT_SUPPLY scrap salvage (+15 REQ, clears PROP_SCRAP, 1.0 s per-truck throttle)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    memset(c, 0, sizeof(*c));
    hq = map_place_hq(m, 4, 10, 0u, 900.0f);
    c->econ[0].hq_bldg_id = (int8_t)hq;
    c->econ[1].hq_bldg_id = -1;
    c->econ[0].req = 10.0f;
    c->econ[0].pop_cap = 20;
    c->econ[0].income_mult = 0.0f;
    map_add_scrap(m, 16, 14, 60);
    map_add_scrap(m, 17, 14, 60);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 16], PROP_SCRAP);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 17], PROP_SCRAP);
    int sup = units_spawn(w, m, UNIT_SUPPLY, 0u, 16.5f, 15.2f);
    ASSERT_TRUE(sup >= 0);
    campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(c->econ[0].req, 25.0f, 0.01); /* only 1 tile salvaged immediately (+15 REQ) */
    int rem_scrap = (m->prop_kind[14 * m->w + 16] == PROP_SCRAP ? 1 : 0) +
                    (m->prop_kind[14 * m->w + 17] == PROP_SCRAP ? 1 : 0);
    ASSERT_EQ_INT(rem_scrap, 1); /* throttle prevented vacuuming both on tick 1 */
    for (int t = 0; t < 75; t++) campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT); /* > 1.0 s */
    ASSERT_NEAR(c->econ[0].req, 40.0f, 0.01); /* second tile salvaged (+15 REQ) */
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 16], PROP_NONE);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 17], PROP_NONE);

    free(c); free(w); free(q); free(astar); free(m);
}

static void test_campaign_ai_production_and_honest_fow_hq_spot(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));

    map_init(m, 48, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->ai_enabled = true;
    w->fog_enabled = true;
    int phq = map_place_hq(m,  4, 15, 0u, 900.0f);
    int ehq = map_place_hq(m, 40, 15, 1u, 900.0f);
    ASSERT_TRUE(phq >= 0 && ehq >= 0);

    c->econ[0].hq_bldg_id = (int8_t)phq;
    c->econ[0].req = 100.0f; c->econ[0].pop_cap = 30; c->econ[0].income_mult = 1.0f;
    c->econ[1].hq_bldg_id = (int8_t)ehq;
    c->econ[1].req = 400.0f; c->econ[1].pop_cap = 20; c->econ[1].income_mult = 1.0f;
    campaign_hq_set_rally(c, m, 1u, 36, 15);
    units_update_fog(w, m);

    for (int t = 0; t < 600; t++) { /* 10.0 s */
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(campaign_count_faction_units(w, 1u) >= 1); /* AI produced units */
    ASSERT_TRUE(!c->econ[1].ai_hq_spotted);                /* honest fog[1]: player HQ unseen */
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 1u) {
            ASSERT_TRUE(w->units[i].goal_tx > 12); /* NO blind rush to player HQ at x=4 */
        }
    }

    // Now spot player HQ via AI recon drone -> ai_hq_spotted becomes true & wave targets player HQ
    int drn = units_spawn(w, m, UNIT_DRONE, 1u, 8.5f, 15.5f);
    ASSERT_TRUE(drn >= 0);
    units_update_fog(w, m);
    w->ai_attack_timer = 0.05f;
    for (int t = 0; t < 90; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_TRUE(c->econ[1].ai_hq_spotted);
    bool saw_hq_assault = false;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 1u && w->units[i].kind != UNIT_DRONE &&
            w->units[i].goal_tx <= 10) {
            saw_hq_assault = true;
            break;
        }
    }
    ASSERT_TRUE(saw_hq_assault);

    free(c); free(w); free(q); free(astar); free(m);
}

static void test_campaign_5_missions_victory_defeat_and_veteran_carryover(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));

    static const int k_dims[CAMPAIGN_MISSION_COUNT][2] = {
        { 128, 128 }, { 144, 144 }, { 144, 144 }, { 160, 160 }, { 160, 160 }
    };
    static const float k_ehp[CAMPAIGN_MISSION_COUNT] = {
        1000.0f, 1250.0f, 1500.0f, 1750.0f, 2100.0f
    };
    for (int i = 0; i < CAMPAIGN_MISSION_COUNT; i++) {
        const campaign_mission_t* ms = campaign_get_mission(i);
        campaign_new(c);
        campaign_start_mission(c, i, m, w, astar, q);
        ASSERT_EQ_INT(m->w, k_dims[i][0]);
        ASSERT_EQ_INT(m->h, k_dims[i][1]);
        ASSERT_TRUE(m->building_count <= MAP_MAX_BUILDINGS);
        ASSERT_TRUE(c->econ[0].hq_bldg_id >= 0 && c->econ[1].hq_bldg_id >= 0);
        ASSERT_TRUE(c->econ[0].barracks_bldg_id >= 0 && c->econ[1].barracks_bldg_id >= 0);
        ASSERT_TRUE(c->econ[0].tank_factory_bldg_id >= 0 && c->econ[1].tank_factory_bldg_id >= 0);
        ASSERT_EQ_INT(m->buildings[c->econ[0].hq_bldg_id].kind, BLDG_HQ);
        ASSERT_EQ_INT(m->buildings[c->econ[1].hq_bldg_id].kind, BLDG_HQ);
        ASSERT_EQ_INT(m->buildings[c->econ[0].barracks_bldg_id].kind, BLDG_BARRACKS);
        ASSERT_EQ_INT(m->buildings[c->econ[1].barracks_bldg_id].kind, BLDG_BARRACKS);
        ASSERT_EQ_INT(m->buildings[c->econ[0].tank_factory_bldg_id].kind, BLDG_TANK_FACTORY);
        ASSERT_EQ_INT(m->buildings[c->econ[1].tank_factory_bldg_id].kind, BLDG_TANK_FACTORY);
        ASSERT_NEAR(m->buildings[c->econ[1].hq_bldg_id].hp_max, k_ehp[i], 0.01);
        ASSERT_EQ_INT(campaign_count_faction_units(w, 0u), ms->player_start_units);
        ASSERT_EQ_INT(campaign_count_faction_units(w, 1u), ms->enemy_start_units);

        int water_tiles = 0, mud_tiles = 0, forest_tiles = 0, urban_bldgs = 0;
        int urban_props = 0, island_bldgs = 0;
        uint8_t max_h = 0u;
        for (int k = 0; k < m->w * m->h; k++) {
            if (m->terrain[k] == TERRAIN_WATER) water_tiles++;
            if (m->terrain[k] == TERRAIN_MUD) mud_tiles++;
            if (m->terrain[k] == TERRAIN_FOREST) forest_tiles++;
            if (m->height[k] > max_h) max_h = m->height[k];
            if (m->prop_kind[k] >= PROP_STREETLAMP && m->prop_kind[k] <= PROP_FOUNTAIN) urban_props++;
        }
        for (int b = 0; b < m->building_count; b++) {
            const building_t* bl = &m->buildings[b];
            if (!bl->active) continue;
            if (bl->kind == BLDG_HOUSE || bl->kind == BLDG_CORNER_BLOCK || bl->kind == BLDG_CHURCH) urban_bldgs++;
            if (abs((int)bl->tx - m->w / 2) <= 18 && abs((int)bl->ty - m->h / 2) <= 14) island_bldgs++;
        }
        const building_t* phq = &m->buildings[c->econ[0].hq_bldg_id];
        const building_t* ehq = &m->buildings[c->econ[1].hq_bldg_id];
        if (i == 0) {
            ASSERT_TRUE(water_tiles > 200);
            ASSERT_TRUE(urban_bldgs >= 20);
        } else if (i == 1) {
            ASSERT_EQ_INT(water_tiles, 0);
            ASSERT_TRUE(mud_tiles > 300 && forest_tiles > 600);
            ASSERT_TRUE(phq->tx < m->w / 3 && phq->ty > (2 * m->h) / 3);
            ASSERT_TRUE(ehq->tx > (2 * m->w) / 3 && ehq->ty < m->h / 3);
        } else if (i == 2) {
            ASSERT_NEAR(m->freeze_level, 1.0f, 0.01);
            ASSERT_NEAR(m->temperature_c, -12.0f, 0.01);
            ASSERT_TRUE(water_tiles > 1200 && island_bldgs >= 3);
            ASSERT_TRUE(phq->ty > (2 * m->h) / 3 && ehq->ty < m->h / 3);
        } else if (i == 3) {
            ASSERT_EQ_INT(water_tiles, 0);
            ASSERT_TRUE(max_h >= 6u);
            ASSERT_TRUE(map_get_height(m, ehq->tx, ehq->ty) >= 4u);
        } else if (i == 4) {
            ASSERT_NEAR(m->freeze_level, 0.70f, 0.01);
            ASSERT_NEAR(m->temperature_c, -6.0f, 0.01);
            ASSERT_TRUE(urban_bldgs >= 28 && urban_props >= 16);
            for (int t = 0; t < 120; t++) {
                units_tick(w, m, astar, q, UNIT_FIXED_DT);
                campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
            }
        }
    }

    // Frontier victory: award 3 survivors XP/frags, damage them, collapse enemy HQ
    campaign_new(c);
    campaign_start_mission(c, 0, m, w, astar, q);
    static const uint16_t k_xp[3] = { 500u, 300u, 100u };
    static const uint16_t k_fr[3] = { 6u, 3u, 1u };
    int vids[3] = { -1, -1, -1 };
    for (int i = 0; i < MAX_UNITS && vids[2] < 0; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || u->faction != 0u) continue;
        int k = (vids[0] < 0) ? 0 : ((vids[1] < 0) ? 1 : 2);
        vids[k] = i;
        u->xp = k_xp[k];
        u->frags = k_fr[k];
        u->rank = unit_rank_from_xp(u->xp);
        u->hp = u->hp_max * 0.25f;
        u->ammo = 0u;
    }
    ASSERT_TRUE(vids[0] >= 0 && vids[1] >= 0 && vids[2] >= 0);
    map_damage_building(m, c->econ[1].hq_bldg_id, 9999.0f);
    ASSERT_EQ_INT(campaign_check_outcome(c, m), CAMP_OUTCOME_VICTORY);
    campaign_on_victory(c, w, NULL);
    ASSERT_EQ_INT(c->current_mission, 1);
    ASSERT_EQ_INT(c->unlocked_mission, 1);
    ASSERT_EQ_INT(c->missions_won, 1);
    ASSERT_TRUE(c->roster_count >= 3);
    ASSERT_TRUE(c->roster[0].xp >= c->roster[1].xp);
    ASSERT_TRUE(c->roster[1].xp >= c->roster[2].xp);

    // Next mission: veterans carry over with preserved identity and restored stats
    campaign_start_mission(c, 1, m, w, astar, q);
    int found_vets = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || u->faction != 0u || u->xp != 500u) continue;
        found_vets++;
        ASSERT_EQ_INT(u->frags, 6);
        ASSERT_EQ_INT(u->rank, unit_rank_from_xp(500u));
        ASSERT_NEAR(u->hp, u->hp_max, 0.01);
        ASSERT_EQ_INT(u->ammo, (int)u->ammo_max);
        ASSERT_NEAR(u->supply, u->supply_max, 0.01);
    }
    ASSERT_EQ_INT(found_vets, 1);

    // Defeat keeps pre-mission roster snapshot intact for RETRY
    veteran_entry_t snap[CAMPAIGN_MAX_ROSTER];
    int snap_n = c->roster_count;
    memcpy(snap, c->roster, sizeof(veteran_entry_t) * (size_t)snap_n);
    map_damage_building(m, c->econ[0].hq_bldg_id, 9999.0f);
    ASSERT_EQ_INT(campaign_check_outcome(c, m), CAMP_OUTCOME_DEFEAT);
    campaign_on_defeat(c);
    ASSERT_EQ_INT(c->roster_count, snap_n);
    ASSERT_EQ_INT(memcmp(snap, c->roster, sizeof(veteran_entry_t) * (size_t)snap_n), 0);

    free(c); free(w); free(q); free(astar); free(m);
}

static void test_campaign_save_load_reserve_and_replay_protection(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));
    campaign_t* loaded = calloc(1, sizeof(campaign_t));

    campaign_new(c);
    c->roster_count = 132;
    for (int i = 0; i < 132; i++) {
        c->roster[i].kind = (uint8_t)(i % UNIT_KIND_COUNT);
        c->roster[i].xp = (uint16_t)(100 + i * 10);
        c->roster[i].frags = (uint16_t)(i / 5);
        c->roster[i].rank = unit_rank_from_xp(c->roster[i].xp);
    }
    campaign_start_mission(c, 0, m, w, astar, q);
    ASSERT_EQ_INT(c->deployed_veterans, 112);
    ASSERT_EQ_INT(c->reserve_count, 20);
    map_damage_building(m, c->econ[1].hq_bldg_id, 9999.0f);
    campaign_on_victory(c, w, NULL);
    ASSERT_EQ_INT(c->roster_count, 132);
    ASSERT_EQ_INT(c->roster[0].xp, 1410);
    ASSERT_EQ_INT(c->roster[131].xp, 100); /* all 20 reserve veterans survived */

    // Replaying an earlier mission must not regress frontier progress or roster
    c->unlocked_mission = 3;
    c->current_mission = 3;
    c->missions_won = 3;
    veteran_entry_t snap[CAMPAIGN_MAX_ROSTER];
    memcpy(snap, c->roster, sizeof(veteran_entry_t) * (size_t)c->roster_count);
    int snap_n = c->roster_count;
    campaign_start_mission(c, 0, m, w, astar, q);
    map_damage_building(m, c->econ[1].hq_bldg_id, 9999.0f);
    campaign_on_victory(c, w, NULL);
    ASSERT_EQ_INT(c->current_mission, 3);
    ASSERT_EQ_INT(c->unlocked_mission, 3);
    ASSERT_EQ_INT(c->missions_won, 3);
    ASSERT_EQ_INT(c->roster_count, snap_n);
    ASSERT_EQ_INT(memcmp(snap, c->roster, sizeof(veteran_entry_t) * (size_t)snap_n), 0);

    // Real file round-trip (including atomic overwrite of existing save)
    char path[256];
    char bad[256];
#ifdef _WIN32
    const char* tmpdir = getenv("TEMP");
    if (!tmpdir || !*tmpdir) tmpdir = ".";
    snprintf(path, sizeof(path), "%s\\iso_sokol_test_camp.sav", tmpdir);
    snprintf(bad, sizeof(bad), "%s\\iso_sokol_test_corrupt.sav", tmpdir);
#else
    snprintf(path, sizeof(path), "/tmp/iso_sokol_test_camp.sav");
    snprintf(bad, sizeof(bad), "/tmp/iso_sokol_test_corrupt.sav");
#endif
    ASSERT_TRUE(campaign_save_to_path(c, path));
    ASSERT_TRUE(campaign_save_to_path(c, path)); /* atomic overwrite */
    ASSERT_TRUE(campaign_load_from_path(loaded, path));
    ASSERT_EQ_INT(loaded->unlocked_mission, c->unlocked_mission);
    ASSERT_EQ_INT(loaded->current_mission, c->current_mission);
    ASSERT_EQ_INT(loaded->missions_won, c->missions_won);
    ASSERT_EQ_INT(loaded->roster_count, c->roster_count);
    ASSERT_EQ_INT(memcmp(snap, loaded->roster, sizeof(veteran_entry_t) * (size_t)snap_n), 0);
    (void)remove(path);

    // Corrupt / truncated / out-of-range save falls back to clean defaults
    FILE* fp = fopen(bad, "w");
    ASSERT_TRUE(fp != NULL);
    fprintf(fp, "%s\nunlocked 99\nroster_count 9999\nu 99 500 2 9\n",
            "ISO_SOKOL_CAMPAIGN_V1");
    fclose(fp);
    ASSERT_TRUE(!campaign_load_from_path(loaded, bad));
    ASSERT_EQ_INT(loaded->unlocked_mission, 0);
    ASSERT_EQ_INT(loaded->current_mission, 0);
    ASSERT_EQ_INT(loaded->roster_count, 0);
    (void)remove(bad);

    free(loaded); free(c); free(w); free(q); free(astar); free(m);
}

static void test_ui_hit_test_bounds_and_disabled(void) {
    ui_button_t btns[3] = {
        { 10.0f, 10.0f, 100.0f, 30.0f, 7, "ENABLED", true },
        { 10.0f, 50.0f, 100.0f, 30.0f, 8, "DISABLED", false },
        { 200.0f, 10.0f, 80.0f, 24.0f, 9, "OTHER", true }
    };
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 50.0f, 20.0f), 7);
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 10.0f, 10.0f), 7);
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 110.0f, 40.0f), 7);
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 50.0f, 60.0f), -1); /* disabled */
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 5.0f, 20.0f), -1);
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 111.0f, 20.0f), -1);
    ASSERT_EQ_INT(ui_hit_test(btns, 3, 240.0f, 20.0f), 9);
    ASSERT_EQ_INT(ui_hit_test(NULL, 0, 50.0f, 20.0f), -1);
    ASSERT_TRUE(ui_point_in_any_button(btns, 3, 50.0f, 60.0f)); /* catches disabled button */
    ASSERT_TRUE(!ui_point_in_any_button(btns, 3, 5.0f, 60.0f));
    ASSERT_EQ_INT(strcmp(campaign_kind_label(UNIT_TANK), "TNK"), 0);
    ASSERT_EQ_INT(strcmp(campaign_kind_label(UNIT_ARTILLERY), "ART"), 0);
    ASSERT_EQ_INT(strcmp(campaign_kind_label(UNIT_DRONE), "DRN"), 0);
}

static void test_damage_survival_cushion_falloff_and_deprioritization(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. One-shot survival cushion on lethal direct hit (> 25% HP -> clamped 15% HP + armor smoke), second shot kills
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int at = units_spawn(w, m, UNIT_AT, 0u, 8.5f, 10.5f);
    int lt = units_spawn(w, m, UNIT_LIGHT_TANK, 1u, 11.5f, 10.5f);
    ASSERT_TRUE(at >= 0 && lt >= 0);
    w->units[at].xp = 800u; w->units[at].frags = 10u; w->units[at].rank = 3u;
    w->units[lt].ammo = 0u;
    w->units[lt].hp = 80.0f; /* 45.7% > 25% */
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[lt].active);
    ASSERT_NEAR(w->units[lt].hp, w->units[lt].hp_max * 0.15f, 0.5);
    ASSERT_TRUE(w->units[lt].survival_saved);
    int smoke_n = 0;
    for (int i = 0; i < w->particle_count; i++) {
        if (w->particles[i].kind == PARTICLE_SMOKE) smoke_n++;
    }
    ASSERT_TRUE(smoke_n >= 6);

    // Second direct shot finishes off already-saved target
    w->units[at].fire_cd = 0.0f;
    w->units[at].shots_fired = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[lt].active);

    // 2. survival_saved resets once healed >= 65% HP
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int rs = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    ASSERT_TRUE(rs >= 0);
    w->units[rs].survival_saved = true;
    w->units[rs].hp = w->units[rs].hp_max * 0.70f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[rs].survival_saved);

    // 3. Direct-fire HE splash (UNIT_HEAVY_TANK, !is_indirect) honors cushion on bystander at 40% HP
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int htk = units_spawn(w, m, UNIT_HEAVY_TANK, 0u, 8.5f, 10.5f);
    int p0  = units_spawn(w, m, UNIT_SOLDIER,    1u, 14.5f, 10.5f);
    int b0  = units_spawn(w, m, UNIT_SOLDIER,    1u, 15.2f, 10.5f);
    ASSERT_TRUE(htk >= 0 && p0 >= 0 && b0 >= 0);
    w->units[htk].xp = 800u; w->units[htk].frags = 10u; w->units[htk].rank = 3u;
    w->units[p0].ammo = 0u;
    w->units[b0].ammo = 0u;
    w->units[b0].hp = 40.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[b0].active);
    ASSERT_NEAR(w->units[b0].hp, w->units[b0].hp_max * 0.15f, 0.5);
    ASSERT_TRUE(w->units[b0].survival_saved);

    // 4. Indirect artillery (UNIT_HEAVY_ARTY) and debug wound BYPASS cushion
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int har = units_spawn(w, m, UNIT_HEAVY_ARTY, 0u,  4.5f, 10.5f);
    int as0 = units_spawn(w, m, UNIT_SOLDIER,    1u, 14.5f, 10.5f);
    ASSERT_TRUE(har >= 0 && as0 >= 0);
    w->units[har].xp = 800u; w->units[har].frags = 10u; w->units[har].rank = 3u;
    w->units[as0].ammo = 0u;
    w->units[as0].hp = 40.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[as0].active);

    int dw = units_spawn(w, m, UNIT_SOLDIER, 0u, 20.5f, 20.5f);
    ASSERT_TRUE(dw >= 0);
    w->units[dw].selected = true;
    units_debug_wound_selected(w, q, 500.0f);
    ASSERT_TRUE(!w->units[dw].active);

    // 5. Direct-fire long-range falloff (> 65% range) vs preserved short-range damage; sniper has no falloff
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int sc = units_spawn(w, m, UNIT_SOLDIER, 0u, 4.5f,  6.5f);
    int tc = units_spawn(w, m, UNIT_SOLDIER, 1u, 7.0f,  6.5f); /* d=2.5 (45% range) */
    int sf = units_spawn(w, m, UNIT_SOLDIER, 0u, 4.5f, 16.5f);
    int tf = units_spawn(w, m, UNIT_SOLDIER, 1u, 9.8f, 16.5f); /* d=5.3 (96% range) */
    int snc = units_spawn(w, m, UNIT_SNIPER, 0u, 4.5f,  2.5f);
    int tnc = units_spawn(w, m, UNIT_SOLDIER, 1u, 7.5f,  2.5f); /* d=3.0 */
    ASSERT_TRUE(sc >= 0 && tc >= 0 && sf >= 0 && tf >= 0 && snc >= 0 && tnc >= 0);
    w->units[tc].ammo = 0u; w->units[tf].ammo = 0u; w->units[tnc].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float loss_close = w->units[tc].hp_max - w->units[tc].hp;
    float loss_far   = w->units[tf].hp_max - w->units[tf].hp;
    float loss_sn_c  = w->units[tnc].hp_max - w->units[tnc].hp;
    ASSERT_NEAR(loss_close, 14.0f, 0.05);
    ASSERT_TRUE(loss_far <= loss_close * 0.85f && loss_far >= 10.5f);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int snf = units_spawn(w, m, UNIT_SNIPER,  0u,  4.5f, 16.5f);
    int tnf = units_spawn(w, m, UNIT_SOLDIER, 1u, 14.0f, 16.5f); /* d=9.5 */
    ASSERT_TRUE(snf >= 0 && tnf >= 0);
    w->units[tnf].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    float loss_sn_f = w->units[tnf].hp_max - w->units[tnf].hp;
    ASSERT_NEAR(loss_sn_f, loss_sn_c, 0.05);

    // 6. Strict two-tier target deprioritization (AT & Artillery prefer active threat over retreating unit)
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int at2 = units_spawn(w, m, UNIT_AT,      0u, 10.5f, 10.5f);
    int rtk = units_spawn(w, m, UNIT_TANK,    1u, 14.5f, 10.5f); /* d=4, retreating */
    int as1 = units_spawn(w, m, UNIT_SOLDIER, 1u, 16.5f, 10.5f); /* d=6, active */
    ASSERT_TRUE(at2 >= 0 && rtk >= 0 && as1 >= 0);
    w->units[rtk].retreating = true; w->units[rtk].ammo = 0u;
    w->units[as1].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[as1].hp < w->units[as1].hp_max);
    ASSERT_NEAR(w->units[rtk].hp, w->units[rtk].hp_max, 0.01);

    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int art = units_spawn(w, m, UNIT_ARTILLERY, 0u,  4.5f, 10.5f);
    int rsl = units_spawn(w, m, UNIT_SOLDIER,   1u, 10.5f, 10.5f); /* d=6, retreating */
    int asl = units_spawn(w, m, UNIT_SOLDIER,   1u, 17.5f, 10.5f); /* d=13, active */
    ASSERT_TRUE(art >= 0 && rsl >= 0 && asl >= 0);
    w->units[rsl].retreating = true; w->units[rsl].ammo = 0u;
    w->units[asl].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[asl].hp < w->units[asl].hp_max);
    ASSERT_NEAR(w->units[rsl].hp, w->units[rsl].hp_max, 0.01);

    // 7. Moving retreating target alone in range: engaged, takes 0.85x opening hit and fewer hits over 50 shots
    int hits_normal = 0, hits_retreat = 0;
    float open_dmg_normal = 0.0f, open_dmg_retreat = 0.0f;
    for (int trial = 0; trial < 2; trial++) {
        map_init(m, 32, 32, TERRAIN_GRASS);
        astar_ctx_init(astar);
        path_queue_init(q);
        units_init(w);
        int sh = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f, 16.5f);
        int tg = units_spawn(w, m, UNIT_SOLDIER, 1u, 11.0f, 16.5f);
        ASSERT_TRUE(sh >= 0 && tg >= 0);
        w->units[sh].ammo = 200u; w->units[sh].ammo_max = 200u;
        w->units[sh].xp = 200u; w->units[sh].frags = 2u; w->units[sh].rank = 1u;
        w->units[tg].ammo = 0u;
        w->units[tg].hp_max = 10000.0f; w->units[tg].hp = 10000.0f;
        if (trial == 1) {
            w->units[tg].retreating = true;
            w->units[tg].vx = 1.5f;
        }
        // Opening shot check
        float hp0 = w->units[tg].hp;
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (trial == 0) open_dmg_normal  = hp0 - w->units[tg].hp;
        else            open_dmg_retreat = hp0 - w->units[tg].hp;

        int hits = 0;
        for (int s = 0; s < 50; s++) {
            w->units[sh].fire_cd = 0.0f;
            w->units[sh].recoil = 0.10f;
            w->units[sh].xp = 200u; w->units[sh].rank = 1u;
            w->units[tg].x = 11.0f; w->units[tg].y = 16.5f;
            w->units[tg].morale = 100.0f; w->units[tg].suppression = 0.0f;
            if (trial == 1) { w->units[tg].retreating = true; w->units[tg].vx = 1.5f; }
            float before = w->units[tg].hp;
            units_tick(w, m, astar, q, UNIT_FIXED_DT);
            if (before - w->units[tg].hp > 5.0f) hits++;
        }
        if (trial == 0) hits_normal = hits;
        else            hits_retreat = hits;
    }
    ASSERT_TRUE(open_dmg_normal > 14.0f);
    ASSERT_NEAR(open_dmg_retreat, open_dmg_normal * 0.85f, 0.10);
    ASSERT_TRUE(hits_retreat < hits_normal);

    free(w); free(q); free(astar); free(m);
}

static void test_repair_facilities_auto_retreat_and_manual_override(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Expanded fixed repair auras: HQ (20 HP/s both), Factory (22 HP/s veh only), Canteen (14 HP/s inf only)
    map_init(m, 48, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int hq  = map_place_hq(m, 4, 4, 0u, 900.0f);
    int fac = map_add_building(m, 20, 4, BLDG_FACTORY, 0u, 0u);
    int cnt = map_add_building(m, 34, 4, BLDG_CANTEEN, 0u, 0u);
    int shq = map_place_hq(m, 4, 20, 0u, 900.0f); /* will be damaged to SHELL stage 2 */
    int ehq = map_place_hq(m, 20, 20, 1u, 900.0f); /* enemy HQ */
    ASSERT_TRUE(hq >= 0 && fac >= 0 && cnt >= 0 && shq >= 0 && ehq >= 0);
    m->buildings[shq].hp = 100.0f; /* SHELL -> must NOT repair */
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[shq]), 2);

    int hq_tk  = units_spawn(w, m, UNIT_TANK,    0u,  7.0f,  5.0f);
    int hq_inf = units_spawn(w, m, UNIT_SOLDIER, 0u,  7.0f,  6.5f);
    int fc_tk  = units_spawn(w, m, UNIT_TANK,    0u, 23.0f,  5.0f);
    int fc_inf = units_spawn(w, m, UNIT_SOLDIER, 0u, 23.0f,  6.5f);
    int cn_inf = units_spawn(w, m, UNIT_SOLDIER, 0u, 36.0f,  5.0f);
    int cn_tk  = units_spawn(w, m, UNIT_TANK,    0u, 36.0f,  6.5f);
    int sh_tk  = units_spawn(w, m, UNIT_TANK,    0u,  7.0f, 21.0f);
    int en_tk  = units_spawn(w, m, UNIT_TANK,    0u, 23.0f, 21.0f);
    ASSERT_TRUE(hq_tk >= 0 && hq_inf >= 0 && fc_tk >= 0 && fc_inf >= 0 &&
                cn_inf >= 0 && cn_tk >= 0 && sh_tk >= 0 && en_tk >= 0);
    w->units[hq_tk].hp = 120.0f;  w->units[hq_tk].ammo = 1u;  w->units[hq_tk].supply = 20.0f;
    w->units[hq_inf].hp = 40.0f;  w->units[hq_inf].ammo = 1u; w->units[hq_inf].supply = 20.0f;
    w->units[fc_tk].hp = 120.0f;  w->units[fc_inf].hp = 50.0f;
    w->units[cn_inf].hp = 40.0f;  w->units[cn_tk].hp = 120.0f;
    w->units[sh_tk].hp = 150.0f;  w->units[en_tk].hp = 150.0f;
    w->units[sh_tk].retreat_override_cd = 10.0f;
    w->units[en_tk].retreat_override_cd = 10.0f;
    w->units[en_tk].ammo = 0u; /* don't shoot enemy HQ during test */

    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 2.0 s */
    ASSERT_TRUE(w->units[hq_tk].hp >= 158.0f && w->units[hq_tk].hp <= 162.0f);   /* ~20 HP/s */
    ASSERT_TRUE(w->units[hq_tk].ammo > 5u && w->units[hq_tk].supply > 50.0f);
    ASSERT_TRUE(w->units[hq_inf].hp >= 78.0f && w->units[hq_inf].hp <= 82.0f);   /* ~20 HP/s */
    ASSERT_TRUE(w->units[fc_tk].hp >= 162.0f && w->units[fc_tk].hp <= 166.0f);   /* ~22 HP/s */
    ASSERT_NEAR(w->units[fc_inf].hp, 50.0f, 0.05);                                /* Factory: veh only */
    ASSERT_TRUE(w->units[cn_inf].hp >= 66.0f && w->units[cn_inf].hp <= 70.0f);   /* ~14 HP/s */
    ASSERT_NEAR(w->units[cn_tk].hp, 120.0f, 0.05);                                /* Canteen: inf only */
    ASSERT_NEAR(w->units[sh_tk].hp, 150.0f, 0.05);                                /* SHELL HQ: no repair */
    ASSERT_NEAR(w->units[en_tk].hp, 150.0f, 0.05);                                /* Enemy HQ: no repair */

    // Overlapping HQ + Depot uses single max fixed rate (20 HP/s), NOT stacked 35 HP/s
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ohq = map_place_hq(m, 8, 10, 0u, 900.0f);
    map_add_depot(m, 11, 10, 0u);
    ASSERT_TRUE(ohq >= 0);
    int otk = units_spawn(w, m, UNIT_TANK, 0u, 11.5f, 11.5f);
    ASSERT_TRUE(otk >= 0);
    w->units[otk].hp = 120.0f;
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 2.0 s -> +40, NOT +70 */
    ASSERT_TRUE(w->units[otk].hp >= 158.0f && w->units[otk].hp <= 164.0f);

    // 2. Auto-retreat (< 30% veh): armor smoke, emergency speed >= 0.75x, holds fire while moving, stays until >= 80%
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int rhq = map_place_hq(m, 4, 15, 0u, 900.0f);
    ASSERT_TRUE(rhq >= 0);
    int rtk = units_spawn(w, m, UNIT_TANK, 0u, 18.5f, 15.5f);
    int es  = units_spawn(w, m, UNIT_SOLDIER, 1u, 22.5f, 15.5f);
    ASSERT_TRUE(rtk >= 0 && es >= 0);
    w->units[rtk].hp = 70.0f; /* 23.3% < 30% */
    w->units[es].ammo = 0u;
    int rx = -1, ry = -1;
    ASSERT_TRUE(units_find_nearest_repair(w, m, &w->units[rtk], &rx, &ry));
    ASSERT_TRUE(rx <= 7);

    float x0 = w->units[rtk].x;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[rtk].retreating);
    uint16_t ammo_ret = w->units[rtk].ammo;
    w->units[rtk].fire_cd = 0.0f; /* ready to fire if retreat didn't suppress fire */
    ASSERT_TRUE(w->units[es].active);
    int rsmoke = 0;
    for (int i = 0; i < w->particle_count; i++) {
        if (w->particles[i].kind == PARTICLE_SMOKE) rsmoke++;
    }
    ASSERT_TRUE(rsmoke >= 6);
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 2.0 s travel */
    ASSERT_EQ_INT(w->units[rtk].ammo, ammo_ret); /* held fire while retreating */
    float moved = x0 - w->units[rtk].x;
    /* Tank base speed 3.0 * 0.80 = 2.4 tiles/s -> > 3.5 tiles in 2s (vs 0.35x = ~1.8 tiles) */
    ASSERT_TRUE(moved > 3.4f);

    bool saw_repair_hold = false;
    for (int t = 0; t < 1200; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (w->units[rtk].retreating && w->units[rtk].hp > 100.0f && w->units[rtk].hp < 235.0f) {
            saw_repair_hold = true;
        }
        if (!w->units[rtk].retreating && w->units[rtk].hp >= 240.0f) break;
    }
    ASSERT_TRUE(saw_repair_hold);
    ASSERT_TRUE(!w->units[rtk].retreating);
    ASSERT_TRUE(w->units[rtk].hp >= 240.0f);

    // 3. Wounded routed soldier rallying near depot transitions into retreating until >= 80% HP
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_add_depot(m, 8, 15, 0u);
    int rsol = units_spawn(w, m, UNIT_SOLDIER, 0u, 9.0f, 15.5f);
    ASSERT_TRUE(rsol >= 0);
    w->units[rsol].state = UNIT_STATE_ROUTED;
    w->units[rsol].psych_state = PSYCH_ROUTED;
    w->units[rsol].morale = 39.5f;
    w->units[rsol].hp = 20.0f;
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[rsol].state != UNIT_STATE_ROUTED);
    ASSERT_TRUE(w->units[rsol].retreating);
    for (int t = 0; t < 400; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[rsol].retreating);
    ASSERT_TRUE(w->units[rsol].hp >= 80.0f);

    // 4. Player RMB move overrides retreat for 8.0 s grace; manual retreat routes healthy soldier to rear HQ past medic
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int mhq = map_place_hq(m, 4, 15, 0u, 900.0f);
    ASSERT_TRUE(mhq >= 0);
    int otk2 = units_spawn(w, m, UNIT_TANK, 0u, 15.5f, 15.5f);
    ASSERT_TRUE(otk2 >= 0);
    w->units[otk2].hp = 60.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[otk2].retreating);
    w->units[otk2].selected = true;
    units_order_move(w, m, astar, q, 26, 15);
    ASSERT_TRUE(!w->units[otk2].retreating);
    ASSERT_TRUE(w->units[otk2].retreat_override_cd >= 7.9f);
    float ov_x0 = w->units[otk2].x;
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(!w->units[otk2].retreating);
    ASSERT_TRUE(w->units[otk2].x > ov_x0 + 1.0f);

    int fmed = units_spawn(w, m, UNIT_MEDIC,   0u, 22.0f, 10.5f);
    int hsol = units_spawn(w, m, UNIT_SOLDIER, 0u, 23.0f, 10.5f); /* 100% HP beside medic */
    ASSERT_TRUE(fmed >= 0 && hsol >= 0);
    w->units[otk2].selected = false;
    w->units[hsol].selected = true;
    int cnt_ord = units_order_retreat_to_repair(w, m, astar, q);
    ASSERT_EQ_INT(cnt_ord, 1);
    ASSERT_TRUE(w->units[hsol].retreating && w->units[hsol].retreat_manual);
    ASSERT_TRUE(w->units[hsol].goal_tx <= 8); /* routed to rear HQ, NOT frontline medic */
    for (int t = 0; t < 30; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[hsol].retreating);   /* did NOT exit on tick 1 at frontline medic */

    free(w); free(q); free(astar); free(m);
}

static void test_retreat_unreachable_fallback_and_frontline_safety(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Frontline mobile truck under enemy fire (<= 6.5 tiles) does NOT trap tank; tank retreats to rear HQ
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int hq  = map_place_hq(m, 4, 15, 0u, 900.0f);
    int sup = units_spawn(w, m, UNIT_SUPPLY,  0u, 18.0f, 15.5f);
    int tk  = units_spawn(w, m, UNIT_TANK,    0u, 17.0f, 15.5f);
    int en  = units_spawn(w, m, UNIT_SOLDIER, 1u, 21.0f, 15.5f); /* 3 tiles from truck <= 6.5 */
    ASSERT_TRUE(hq >= 0 && sup >= 0 && tk >= 0 && en >= 0);
    w->units[tk].hp = 70.0f;
    w->units[en].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[tk].retreating);
    ASSERT_TRUE(w->units[tk].goal_tx <= 8); /* bypassed threatened frontline truck for rear HQ */

    // 2. Stationary retreating tank inside besieged HQ repair aura returns fire in self-defense
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int bhq = map_place_hq(m, 4, 15, 0u, 900.0f);
    int btk = units_spawn(w, m, UNIT_TANK,    0u,  7.0f, 15.5f); /* inside HQ repair aura */
    int ben = units_spawn(w, m, UNIT_SOLDIER, 1u, 12.0f, 15.5f); /* d=5 in tank range */
    ASSERT_TRUE(bhq >= 0 && btk >= 0 && ben >= 0);
    w->units[btk].hp = 70.0f;
    w->units[btk].retreating = true;
    w->units[btk].state = UNIT_STATE_IDLE;
    w->units[ben].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[ben].hp < w->units[ben].hp_max); /* defended itself while repairing! */

    // 3. Unreachable mobile truck across unbridged water falls back to west-bank HQ without A* thrashing
    map_init(m, 32, 24, TERRAIN_GRASS);
    for (int y = 0; y < 24; y++) map_set_terrain(m, 16, y, TERRAIN_WATER);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int whq  = map_place_hq(m, 4, 11, 0u, 900.0f);
    int esup = units_spawn(w, m, UNIT_SUPPLY, 0u, 18.0f, 12.5f); /* east bank, closer euclidean */
    int wtk  = units_spawn(w, m, UNIT_TANK,   0u, 14.0f, 12.5f); /* west bank */
    ASSERT_TRUE(whq >= 0 && esup >= 0 && wtk >= 0);
    w->units[wtk].hp = 70.0f;
    w->units[esup].selected = true; /* keep east truck stationary */
    for (int t = 0; t < 240; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 4.0 s */
    ASSERT_TRUE(w->total_astar_queries <= 8u); /* strictly throttled, zero 60Hz thrash */
    ASSERT_TRUE(w->units[wtk].goal_tx <= 8);   /* fell back to reachable west-bank HQ */
    ASSERT_TRUE(w->units[wtk].x < 12.0f);      /* actually moving west toward HQ */

    // 4. ONLY unreachable east-bank HQ exists -> aborts retreat cleanly after 2 failed attempts
    map_init(m, 32, 24, TERRAIN_GRASS);
    for (int y = 0; y < 24; y++) map_set_terrain(m, 16, y, TERRAIN_WATER);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ehq_only = map_place_hq(m, 22, 11, 0u, 900.0f);
    int wtk2     = units_spawn(w, m, UNIT_TANK, 0u, 10.0f, 12.5f);
    ASSERT_TRUE(ehq_only >= 0 && wtk2 >= 0);
    w->units[wtk2].hp = 70.0f;
    for (int t = 0; t < 420; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 7.0 s */
    ASSERT_TRUE(!w->units[wtk2].retreating);
    ASSERT_TRUE(w->units[wtk2].retreat_override_cd > 0.0f);

    free(w); free(q); free(astar); free(m);
}

static void test_fix_retreat_review_findings(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. Critical #1: ASTAR_NO_PATH directly against water bank must NOT double-increment fail_count;
    //    must retry and fall back to reachable west-bank HQ.
    map_init(m, 32, 24, TERRAIN_GRASS);
    for (int y = 0; y < 24; y++) map_set_terrain(m, 16, y, TERRAIN_WATER);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int whq  = map_place_hq(m, 4, 11, 0u, 900.0f);
    int esup = units_spawn(w, m, UNIT_SUPPLY, 0u, 19.5f, 12.5f); /* across water, outside 2.5 aura */
    int wtk  = units_spawn(w, m, UNIT_TANK,   0u, 15.5f, 12.5f); /* directly against x=16 water wall */
    ASSERT_TRUE(whq >= 0 && esup >= 0 && wtk >= 0);
    w->units[wtk].hp = 70.0f;
    w->units[esup].selected = true;
    for (int t = 0; t < 240; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 4.0 s */
    ASSERT_TRUE(w->units[wtk].retreating);
    ASSERT_TRUE(w->units[wtk].goal_tx <= 8);
    ASSERT_TRUE(w->units[wtk].x < 12.5f);
    ASSERT_TRUE(w->total_astar_queries <= 8u);

    // 2. Important #8: unreachable 2x2 HQ across water must be skipped in full (all approach corners)
    //    so retry falls back to reachable west-bank depot.
    map_init(m, 32, 24, TERRAIN_GRASS);
    for (int y = 0; y < 24; y++) map_set_terrain(m, 16, y, TERRAIN_WATER);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_add_depot(m, 4, 12, 0u);
    int ehq2 = map_place_hq(m, 20, 11, 0u, 900.0f); /* closer across water, outside 3.5 HQ aura */
    int wtk2 = units_spawn(w, m, UNIT_TANK, 0u, 15.5f, 12.5f);
    ASSERT_TRUE(ehq2 >= 0 && wtk2 >= 0);
    w->units[wtk2].hp = 70.0f;
    for (int t = 0; t < 240; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[wtk2].retreating);
    ASSERT_TRUE(w->units[wtk2].goal_tx <= 6);
    ASSERT_TRUE(w->units[wtk2].x < 13.0f);

    // 3. Important #2: AI dispatchers (ai_attack_timer, ai_recon_timer, campaign HQ wave) never grab retreating units
    map_init(m, 48, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->ai_enabled = true;
    w->fog_enabled = false;
    int rhq = map_place_hq(m, 36, 14, 1u, 900.0f);
    int et  = units_spawn(w, m, UNIT_TANK,    1u, 34.5f, 15.5f); /* repairing at enemy HQ */
    int esc = units_spawn(w, m, UNIT_SCOUT,   1u, 34.5f, 13.5f); /* retreating scout */
    int bt  = units_spawn(w, m, UNIT_SOLDIER, 0u,  8.5f, 15.5f);
    ASSERT_TRUE(rhq >= 0 && et >= 0 && esc >= 0 && bt >= 0);
    w->units[et].hp = 100.0f; w->units[et].retreating = true; w->units[et].state = UNIT_STATE_IDLE;
    w->units[esc].hp = 20.0f; w->units[esc].retreating = true; w->units[esc].state = UNIT_STATE_IDLE;
    w->ai_attack_timer = 0.01f;
    for (int t = 0; t < 10; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[et].retreating);
    ASSERT_EQ_INT(w->units[et].state, UNIT_STATE_IDLE);
    ASSERT_EQ_INT(w->units[esc].state, UNIT_STATE_IDLE);

    // AI recon timer with FOW & no contact must also skip retreating scout
    w->fog_enabled = true;
    w->ai_has_contact = false;
    w->units[bt].active = false;
    w->ai_recon_timer = 0.01f;
    for (int t = 0; t < 10; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[esc].state, UNIT_STATE_IDLE);

    // Campaign HQ-spot assault wave must skip retreating enemy units
    campaign_t* camp = calloc(1, sizeof(campaign_t));
    campaign_init(camp);
    campaign_start_mission(camp, 0, m, w, astar, q);
    int c_et = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 1u && w->units[i].kind == UNIT_TANK) {
            c_et = i;
            break;
        }
    }
    ASSERT_TRUE(c_et >= 0);
    w->units[c_et].hp = 90.0f;
    w->units[c_et].retreating = true;
    w->units[c_et].state = UNIT_STATE_IDLE;
    w->units[c_et].goal_tx = (int16_t)floorf(w->units[c_et].x);
    w->units[c_et].goal_ty = (int16_t)floorf(w->units[c_et].y);
    int16_t orig_gx = w->units[c_et].goal_tx;
    camp->econ[1].ai_hq_spotted = true;
    camp->ai_hq_wave_sent = false;
    w->ai_attack_timer = 10.5f;
    campaign_tick(camp, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(camp->ai_hq_wave_sent);
    ASSERT_EQ_INT(w->units[c_et].goal_tx, orig_gx);
    free(camp);

    // 4. Important #3: retreating unit garrisoned inside HQ damaged to SHELL (stage >= 2) must eject & relocate
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ghq  = map_place_hq(m, 4, 15, 0u, 900.0f);
    int gcnt = map_add_building(m, 14, 15, BLDG_CANTEEN, 0u, 0u);
    int gsol = units_spawn(w, m, UNIT_SOLDIER, 0u, 5.0f, 16.0f);
    ASSERT_TRUE(ghq >= 0 && gcnt >= 0 && gsol >= 0);
    w->units[gsol].garrison_bldg = (int8_t)ghq;
    m->buildings[ghq].occupant_count = 1u;
    m->buildings[ghq].occupant_faction = 0u;
    w->units[gsol].hp = 25.0f;
    w->units[gsol].retreating = true;
    m->buildings[ghq].hp = 100.0f; /* SHELL stage 2 */
    for (int t = 0; t < 5; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[gsol].garrison_bldg, -1);
    ASSERT_EQ_INT(w->units[gsol].state, UNIT_STATE_MOVING);
    ASSERT_TRUE(w->units[gsol].goal_tx >= 11);

    // 5. Important #5: departing/threatened mobile aura & routed-handoff under threat do NOT falsely increment fail_count
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int mhq5 = map_place_hq(m, 4, 15, 0u, 900.0f);
    int msup = units_spawn(w, m, UNIT_SUPPLY, 0u, 18.0f, 15.5f);
    int mtk  = units_spawn(w, m, UNIT_TANK,   0u, 17.5f, 15.5f);
    ASSERT_TRUE(mhq5 >= 0 && msup >= 0 && mtk >= 0);
    w->units[mtk].hp = 60.0f;
    w->units[mtk].retreating = true;
    w->units[mtk].state = UNIT_STATE_IDLE;
    w->units[mtk].retreat_repath_cd = 0.0f;
    w->units[mtk].goal_tx = 5; w->units[mtk].goal_ty = 15; /* stale goal matching rear HQ! */
    /* Hold safely for 0.1 s at mobile truck, then threaten truck with enemy within 6.5 tiles */
    for (int t = 0; t < 6; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[mtk].retreat_fail_count, 0);
    int men5 = units_spawn(w, m, UNIT_SOLDIER, 1u, 21.0f, 15.5f);
    ASSERT_TRUE(men5 >= 0);
    w->units[men5].ammo = 0u;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[mtk].retreat_fail_count, 0);
    ASSERT_EQ_INT(w->units[mtk].state, UNIT_STATE_MOVING);
    ASSERT_TRUE(w->units[mtk].goal_tx <= 8);

    // Routed-handoff next to threatened mobile medic must NOT falsely increment fail_count
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int rhq5 = map_place_hq(m, 4, 15, 0u, 900.0f);
    int rmed = units_spawn(w, m, UNIT_MEDIC,   0u, 18.0f, 15.5f);
    int rsol = units_spawn(w, m, UNIT_SOLDIER, 0u, 17.5f, 15.5f);
    int ren5 = units_spawn(w, m, UNIT_SOLDIER, 1u, 21.0f, 15.5f);
    ASSERT_TRUE(rhq5 >= 0 && rmed >= 0 && rsol >= 0 && ren5 >= 0);
    w->units[ren5].ammo = 0u;
    w->units[rsol].state = UNIT_STATE_ROUTED;
    w->units[rsol].psych_state = PSYCH_ROUTED;
    w->units[rsol].morale = 42.0f;
    w->units[rsol].hp = 35.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[rsol].retreating);
    ASSERT_EQ_INT(w->units[rsol].retreat_fail_count, 0);
    ASSERT_EQ_INT(w->units[rsol].state, UNIT_STATE_MOVING);
    ASSERT_TRUE(w->units[rsol].goal_tx <= 8);

    // 6. Important #7: entering UNIT_STATE_ROUTED clears retreating & retreat_manual
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_add_depot(m, 4, 15, 0u);
    int psol = units_spawn(w, m, UNIT_SOLDIER, 0u, 15.5f, 15.5f);
    ASSERT_TRUE(psol >= 0);
    w->units[psol].retreating = true;
    w->units[psol].retreat_manual = true;
    w->units[psol].morale = 5.0f;
    w->units[psol].hp = 85.0f;
    units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(w->units[psol].state, UNIT_STATE_ROUTED);
    ASSERT_TRUE(!w->units[psol].retreating);
    ASSERT_TRUE(!w->units[psol].retreat_manual);

    // 7. Important #10: standalone TERRAIN_DEPOT sets heal_fx_timer while repairing
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_add_depot(m, 10, 10, 0u);
    int dtk = units_spawn(w, m, UNIT_TANK, 0u, 11.0f, 10.5f);
    ASSERT_TRUE(dtk >= 0);
    w->units[dtk].hp = 150.0f;
    w->units[dtk].heal_fx_timer = 0.0f;
    for (int t = 0; t < 6; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(w->units[dtk].hp > 150.5f);
    ASSERT_TRUE(w->units[dtk].heal_fx_timer > 0.0f);

    // 8. Important #6: actual missed stray direct-fire HE shot & non-splash stray hit honor cushion;
    //    building_interact & all_cross_map also set 8.0 s retreat override grace.
    bool saw_stray_he_cushion = false;
    for (int attempt = 0; attempt < 40 && !saw_stray_he_cushion; attempt++) {
        map_init(m, 32, 32, TERRAIN_GRASS);
        astar_ctx_init(astar);
        path_queue_init(q);
        units_init(w);
        w->fx_rng = 1000u + (uint32_t)attempt * 7919u;
        int sht = units_spawn(w, m, UNIT_HEAVY_TANK, 0u, 8.5f, 10.5f);
        int stg = units_spawn(w, m, UNIT_SOLDIER,    1u, 16.5f, 10.5f);
        ASSERT_TRUE(sht >= 0 && stg >= 0);
        w->units[sht].xp = 800u; w->units[sht].frags = 10u; w->units[sht].rank = 3u;
        w->units[sht].shots_fired = 1u; /* !first_aimed */
        w->units[sht].psych_state = PSYCH_PINNED;
        w->units[sht].recoil = 1.0f;
        w->units[sht].vx = 1.0f;
        w->units[stg].ammo = 0u;
        w->units[stg].hp = 40.0f;
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (w->tracer_count > 0) {
            float tx1 = w->tracers[w->tracer_count - 1].x1;
            float ty1 = w->tracers[w->tracer_count - 1].y1;
            if (hypotf(tx1 - 16.5f, ty1 - 10.5f) > 0.10f) {
                /* Confirmed missed stray HE shot (stray_shot == true) splashed stg */
                ASSERT_TRUE(w->units[stg].active);
                ASSERT_NEAR(w->units[stg].hp, w->units[stg].hp_max * 0.15f, 0.5);
                ASSERT_TRUE(w->units[stg].survival_saved);
                saw_stray_he_cushion = true;
            }
        }
    }
    ASSERT_TRUE(saw_stray_he_cushion);

    bool saw_stray_nonsplash_cushion = false;
    for (int attempt = 0; attempt < 80 && !saw_stray_nonsplash_cushion; attempt++) {
        map_init(m, 32, 32, TERRAIN_GRASS);
        astar_ctx_init(astar);
        path_queue_init(q);
        units_init(w);
        w->fx_rng = 5000u + (uint32_t)attempt * 104729u;
        int snp = units_spawn(w, m, UNIT_SNIPER,  0u,  6.5f, 10.5f);
        int pri = units_spawn(w, m, UNIT_SOLDIER, 1u, 15.5f, 10.5f);
        ASSERT_TRUE(snp >= 0 && pri >= 0);
        w->units[snp].xp = 800u; w->units[snp].frags = 10u; w->units[snp].rank = 3u;
        w->units[snp].shots_fired = 1u;
        w->units[snp].psych_state = PSYCH_PINNED;
        w->units[snp].recoil = 1.0f;
        w->units[snp].vx = 1.0f;
        w->units[pri].ammo = 0u;
        w->units[pri].hp_max = 500.0f; w->units[pri].hp = 500.0f;
        int bys[8];
        for (int k = 0; k < 8; k++) {
            float a = (float)k * (6.2831853f / 8.0f);
            bys[k] = units_spawn(w, m, UNIT_SOLDIER, 1u, 15.5f + cosf(a) * 0.65f, 10.5f + sinf(a) * 0.65f);
            ASSERT_TRUE(bys[k] >= 0);
            w->units[bys[k]].ammo = 0u;
            w->units[bys[k]].hp = 40.0f;
        }
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        if (w->tracer_count > 0 &&
            hypotf(w->tracers[w->tracer_count - 1].x1 - 15.5f,
                   w->tracers[w->tracer_count - 1].y1 - 10.5f) > 0.10f) {
            for (int k = 0; k < 8; k++) {
                if (w->units[bys[k]].hp < 39.5f || !w->units[bys[k]].active) {
                    ASSERT_TRUE(w->units[bys[k]].active);
                    ASSERT_NEAR(w->units[bys[k]].hp, w->units[bys[k]].hp_max * 0.15f, 0.5);
                    ASSERT_TRUE(w->units[bys[k]].survival_saved);
                    saw_stray_nonsplash_cushion = true;
                    break;
                }
            }
        }
    }
    ASSERT_TRUE(saw_stray_nonsplash_cushion);

    // Override grace via units_order_building_interact & units_order_all_cross_map
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ov_b = map_add_building(m, 20, 15, BLDG_COTTAGE, 0u, 0u);
    int ov_s = units_spawn(w, m, UNIT_SOLDIER, 0u, 12.5f, 15.5f);
    ASSERT_TRUE(ov_b >= 0 && ov_s >= 0);
    w->units[ov_s].selected = true;
    w->units[ov_s].retreating = true;
    w->units[ov_s].retreat_override_cd = 0.0f;
    units_order_building_interact(w, m, astar, q, ov_b);
    ASSERT_TRUE(!w->units[ov_s].retreating);
    ASSERT_TRUE(w->units[ov_s].retreat_override_cd >= 7.9f);

    w->units[ov_s].retreating = true;
    w->units[ov_s].retreat_override_cd = 0.0f;
    units_order_all_cross_map(w, m, astar, q);
    ASSERT_TRUE(!w->units[ov_s].retreating);
    ASSERT_TRUE(w->units[ov_s].retreat_override_cd >= 7.9f);

    free(w); free(q); free(astar); free(m);
}

static void test_barracks_tank_factory_buildings_props_and_repair(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));

    // 1. MAP_MAX_BUILDINGS == 120 and placing 100 buildings yields valid int8_t bldg_at indices
    ASSERT_EQ_INT(MAP_MAX_BUILDINGS, 120);
    map_init(m, 48, 48, TERRAIN_GRASS);
    int placed = 0;
    for (int gy = 2; gy < 42 && placed < 100; gy += 4) {
        for (int gx = 2; gx < 42 && placed < 100; gx += 4) {
            int bid = map_add_building(m, gx, gy, BLDG_HOUSE, 0u, (uint8_t)(placed & 3));
            ASSERT_TRUE(bid >= 0 && bid < MAP_MAX_BUILDINGS);
            ASSERT_EQ_INT((int)m->bldg_at[gy * m->w + gx], bid);
            placed++;
        }
    }
    ASSERT_EQ_INT(placed, 100);

    // 2. map_place_facility: BLDG_BARRACKS (550 HP, 2x2, cap 8) & BLDG_TANK_FACTORY (750 HP, 2x2, cap 6)
    map_init(m, 48, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    map_set_terrain(m, 2, 2, TERRAIN_WATER);
    map_add_depot(m, 40, 2, 0u);
    ASSERT_EQ_INT(map_place_facility(m, 2, 2, BLDG_BARRACKS, 0u, 0.0f), -1);
    ASSERT_EQ_INT(map_place_facility(m, 39, 2, BLDG_TANK_FACTORY, 0u, 0.0f), -1);

    int brk  = map_place_facility(m,  6,  6, BLDG_BARRACKS,     0u, 0.0f);
    int tfac = map_place_facility(m, 20,  6, BLDG_TANK_FACTORY, 0u, 0.0f);
    int hq   = map_place_hq(m,       20, 10, 0u, 900.0f); /* overlaps tfac aura to test 24 > 20 non-stacking */
    int sbrk = map_place_facility(m,  6, 20, BLDG_BARRACKS,     0u, 0.0f); /* will be SHELL */
    ASSERT_TRUE(brk >= 0 && tfac >= 0 && hq >= 0 && sbrk >= 0);
    ASSERT_EQ_INT(m->buildings[brk].w, 2);
    ASSERT_EQ_INT(m->buildings[brk].h, 2);
    ASSERT_NEAR(m->buildings[brk].hp_max, 550.0f, 0.01);
    ASSERT_EQ_INT(m->buildings[brk].capacity, 8);
    ASSERT_NEAR(m->buildings[tfac].hp_max, 750.0f, 0.01);
    ASSERT_EQ_INT(m->buildings[tfac].capacity, 6);
    m->buildings[sbrk].hp = 100.0f; /* SHELL stage 2 */
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[sbrk]), 2);

    // 3. Repair & resupply auras: Barracks 16 HP/s inf only, Tank Factory 24 HP/s veh only (non-stacking over HQ 20)
    int b_inf = units_spawn(w, m, UNIT_SOLDIER, 0u,  9.0f,  7.0f);
    int b_tk  = units_spawn(w, m, UNIT_TANK,    0u,  9.0f,  8.5f);
    int t_tk  = units_spawn(w, m, UNIT_TANK,    0u, 22.5f,  8.5f); /* inside BOTH tfac (24) & hq (20) */
    int t_inf = units_spawn(w, m, UNIT_SOLDIER, 0u, 23.0f,  6.5f); /* only inside tfac (no hq: dist to (20..22,10..12) > 3.5) */
    int s_inf = units_spawn(w, m, UNIT_SOLDIER, 0u,  9.0f, 21.0f); /* SHELL barracks */
    ASSERT_TRUE(b_inf >= 0 && b_tk >= 0 && t_tk >= 0 && t_inf >= 0 && s_inf >= 0);
    w->units[b_inf].hp = 40.0f;  w->units[b_inf].ammo = 1u;  w->units[b_inf].supply = 20.0f;
    w->units[b_tk].hp  = 150.0f; w->units[b_tk].retreat_override_cd = 10.0f;
    w->units[t_tk].hp  = 120.0f; w->units[t_tk].ammo = 1u;   w->units[t_tk].supply = 20.0f;
    w->units[t_inf].hp = 50.0f;  w->units[t_inf].retreat_override_cd = 10.0f;
    w->units[s_inf].hp = 50.0f;  w->units[s_inf].retreat_override_cd = 10.0f;
    for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT); /* 2.0 s */
    ASSERT_TRUE(w->units[b_inf].hp >= 70.0f && w->units[b_inf].hp <= 74.0f);   /* ~16 HP/s (+32) */
    ASSERT_TRUE(w->units[b_inf].ammo > 5u && w->units[b_inf].supply > 45.0f);
    ASSERT_NEAR(w->units[b_tk].hp, 150.0f, 0.05);                               /* Barracks: inf only */
    ASSERT_TRUE(w->units[t_tk].hp >= 166.0f && w->units[t_tk].hp <= 170.0f);   /* ~24 HP/s (+48, NOT 44 stacked) */
    ASSERT_TRUE(w->units[t_tk].ammo > 5u && w->units[t_tk].supply > 50.0f);
    ASSERT_NEAR(w->units[t_inf].hp, 50.0f, 0.05);                               /* Tank Factory: veh only */
    ASSERT_NEAR(w->units[s_inf].hp, 50.0f, 0.05);                               /* SHELL Barracks: disabled */

    // 4. units_find_nearest_repair routes infantry to Barracks and tanks to Tank Factory
    int rx = -1, ry = -1;
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int fbrk  = map_place_facility(m,  4, 15, BLDG_BARRACKS,     0u, 0.0f);
    int ftfac = map_place_facility(m, 24, 15, BLDG_TANK_FACTORY, 0u, 0.0f);
    int ri = units_spawn(w, m, UNIT_SOLDIER, 0u, 14.5f, 15.5f);
    int rt = units_spawn(w, m, UNIT_TANK,    0u, 14.5f, 17.5f);
    ASSERT_TRUE(fbrk >= 0 && ftfac >= 0 && ri >= 0 && rt >= 0);
    ASSERT_TRUE(units_find_nearest_repair(w, m, &w->units[ri], &rx, &ry));
    ASSERT_TRUE(rx <= 7);  /* routed to Barracks at x=4 */
    ASSERT_TRUE(units_find_nearest_repair(w, m, &w->units[rt], &rx, &ry));
    ASSERT_TRUE(rx >= 22); /* routed to Tank Factory at x=24 */

    // 5. Enemy RMB on empty enemy Barracks/Tank Factory ALWAYS attacks (never garrisons), friendly allows garrison;
    //    standing infantry auto-targets visible enemy Barracks & Tank Factory
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    int ebrk  = map_place_facility(m, 14, 10, BLDG_BARRACKS,     1u, 0.0f);
    int etfac = map_place_facility(m, 14, 20, BLDG_TANK_FACTORY, 1u, 0.0f);
    int pbrk  = map_place_facility(m,  4, 10, BLDG_BARRACKS,     0u, 0.0f);
    int s1 = units_spawn(w, m, UNIT_SOLDIER, 0u, 10.5f, 10.5f);
    ASSERT_TRUE(ebrk >= 0 && etfac >= 0 && pbrk >= 0 && s1 >= 0);
    w->units[s1].selected = true;
    units_order_building_interact(w, m, astar, q, ebrk);
    ASSERT_EQ_INT(w->units[s1].target_bldg, ebrk);
    ASSERT_EQ_INT(w->units[s1].enter_bldg, -1);
    units_order_building_interact(w, m, astar, q, etfac);
    ASSERT_EQ_INT(w->units[s1].target_bldg, etfac);
    ASSERT_EQ_INT(w->units[s1].enter_bldg, -1);
    units_order_building_interact(w, m, astar, q, pbrk);
    ASSERT_EQ_INT(w->units[s1].enter_bldg, pbrk);
    ASSERT_EQ_INT(w->units[s1].target_bldg, -1);

    // Clear explicit target_bldg -> standing soldier auto-targets visible enemy Barracks
    w->units[s1].enter_bldg = -1;
    w->units[s1].target_bldg = -1;
    w->units[s1].state = UNIT_STATE_IDLE;
    w->units[s1].wp_count = 0;
    float ebrk_hp0 = m->buildings[ebrk].hp;
    for (int t = 0; t < 20; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_TRUE(m->buildings[ebrk].hp < ebrk_hp0);

    // 6. Urban street props cover, non-terrain-mutating destruction, and armored vehicle crushing
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    for (int x = 6; x <= 20; x++) map_set_terrain(m, x, 10, TERRAIN_ROAD);
    m->prop_kind[10 * m->w + 10] = (uint8_t)PROP_BARRICADE;  m->prop_hp[10 * m->w + 10] = 65u;
    m->prop_kind[10 * m->w + 12] = (uint8_t)PROP_KIOSK;      m->prop_hp[10 * m->w + 12] = 55u;
    m->prop_kind[10 * m->w + 14] = (uint8_t)PROP_STREETLAMP; m->prop_hp[10 * m->w + 14] = 20u;
    m->prop_kind[10 * m->w + 16] = (uint8_t)PROP_FOUNTAIN;   m->prop_hp[10 * m->w + 16] = 90u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 10, 10, false, false), 0.45f, 0.01);
    ASSERT_NEAR(map_tile_cover_dmg(m, 12, 10, false, false), 0.58f, 0.01);
    ASSERT_NEAR(map_tile_cover_dmg(m, 14, 10, false, false), 0.95f, 0.01);
    ASSERT_NEAR(map_tile_cover_dmg(m, 16, 10, false, false), 0.56f, 0.01);

    ASSERT_TRUE(map_damage_prop(m, 10, 10, 999));
    ASSERT_EQ_INT(map_get_terrain(m, 10, 10), TERRAIN_ROAD); /* NEVER turns road into rubble */
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 10], PROP_SCRAP);
    ASSERT_TRUE(m->scrap[10 * m->w + 10] >= 25u);

    ASSERT_TRUE(map_damage_prop(m, 12, 10, 999));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 12], PROP_SCRAP);
    ASSERT_TRUE(m->scrap[10 * m->w + 12] >= 15u);

    ASSERT_TRUE(map_damage_prop(m, 14, 10, 999));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 14], PROP_NONE);
    ASSERT_TRUE(map_damage_prop(m, 16, 10, 999));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 16], PROP_NONE);

    // Armored tank crushes BARRICADE, STREETLAMP & KIOSK while preserving TERRAIN_ROAD; FOUNTAIN resists crushing
    for (int x = 6; x <= 20; x++) {
        map_set_terrain(m, x, 14, TERRAIN_ROAD);
        m->prop_kind[14 * m->w + x] = (uint8_t)PROP_NONE;
        m->scrap[14 * m->w + x] = 0u;
    }
    m->prop_kind[14 * m->w + 10] = (uint8_t)PROP_BARRICADE;  m->prop_hp[14 * m->w + 10] = 65u;
    m->prop_kind[14 * m->w + 12] = (uint8_t)PROP_STREETLAMP; m->prop_hp[14 * m->w + 12] = 20u;
    m->prop_kind[14 * m->w + 14] = (uint8_t)PROP_KIOSK;      m->prop_hp[14 * m->w + 14] = 55u;
    m->prop_kind[14 * m->w + 16] = (uint8_t)PROP_FOUNTAIN;   m->prop_hp[14 * m->w + 16] = 90u;
    int cr_tk = units_spawn(w, m, UNIT_TANK, 0u, 8.5f, 14.5f);
    ASSERT_TRUE(cr_tk >= 0);
    w->units[cr_tk].selected = true;
    units_order_move(w, m, astar, q, 19, 14);
    for (int t = 0; t < 360; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(map_get_terrain(m, 10, 14), TERRAIN_ROAD);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 10], PROP_SCRAP);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 12], PROP_NONE);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 14], PROP_SCRAP);
    ASSERT_EQ_INT(m->prop_kind[14 * m->w + 16], PROP_FOUNTAIN); /* stone fountain resists vehicle crush */

    free(w); free(q); free(astar); free(m);
}

static void test_barracks_tank_factory_parallel_production_and_lockout(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));

    // 1. Parallel 3-queue build (1.25x speed), distinct spawn gates & cross-queue LIFO cancel
    ASSERT_EQ_INT(HQ_QUEUE_MAX, 6);
    ASSERT_EQ_INT(CAMPAIGN_MAX_ROSTER, 256);
    ASSERT_EQ_INT(campaign_unit_branch(UNIT_SOLDIER), PROD_BRANCH_BARRACKS);
    ASSERT_EQ_INT(campaign_unit_branch(UNIT_MEDIC), PROD_BRANCH_BARRACKS);
    ASSERT_EQ_INT(campaign_unit_branch(UNIT_TANK), PROD_BRANCH_TANK_FACTORY);
    ASSERT_EQ_INT(campaign_unit_branch(UNIT_SUPPLY), PROD_BRANCH_TANK_FACTORY);
    ASSERT_EQ_INT(campaign_unit_branch(UNIT_DRONE), PROD_BRANCH_HQ);

    map_init(m, 40, 40, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    campaign_init(c);
    int hq   = map_place_hq(m, 6, 16, 0u, 900.0f);
    int brk  = map_place_facility(m, 6, 6, BLDG_BARRACKS, 0u, 550.0f);
    int tfac = map_place_facility(m, 6, 26, BLDG_TANK_FACTORY, 0u, 750.0f);
    int ehq  = map_place_hq(m, 32, 16, 1u, 900.0f);
    ASSERT_TRUE(hq >= 0 && brk >= 0 && tfac >= 0 && ehq >= 0);

    c->econ[0].hq_bldg_id = (int8_t)hq;
    c->econ[0].barracks_bldg_id = (int8_t)brk;
    c->econ[0].tank_factory_bldg_id = (int8_t)tfac;
    c->econ[0].prod_split = true;
    c->econ[0].req = 1000.0f;
    c->econ[0].pop_cap = 40;
    c->econ[0].income_mult = 0.0f;
    c->econ[1].hq_bldg_id = (int8_t)ehq;
    campaign_hq_set_rally(c, m, 0u, 22, 16);

    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER));
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_TANK));
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_DRONE));
    ASSERT_EQ_INT(campaign_total_queued(&c->econ[0]), 3);
    ASSERT_EQ_INT(c->econ[0].barracks_q.count, 1);
    ASSERT_EQ_INT(c->econ[0].tank_q.count, 1);
    ASSERT_EQ_INT(c->econ[0].queue_count, 1);

    // LIFO cancel pops MG from barracks_q without disturbing tank_q or HQ queue
    float req_before_mg = c->econ[0].req;
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_MG));
    ASSERT_EQ_INT(c->econ[0].barracks_q.count, 2);
    ASSERT_TRUE(campaign_hq_cancel_last(c, 0u));
    ASSERT_NEAR(c->econ[0].req, req_before_mg, 0.01);
    ASSERT_EQ_INT(c->econ[0].barracks_q.count, 1);
    ASSERT_EQ_INT(c->econ[0].tank_q.count, 1);
    ASSERT_EQ_INT(c->econ[0].queue_count, 1);

    // Tick 8.0 s (only tick campaign_tick without moving units so spawn coords stay near gates!)
    for (int t = 0; t < 480; t++) campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(campaign_total_queued(&c->econ[0]), 0);
    ASSERT_EQ_INT(campaign_count_faction_units(w, 0u), 3);
    int s_id = -1, t_id = -1, d_id = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active || w->units[i].faction != 0u) continue;
        if (w->units[i].kind == UNIT_SOLDIER) s_id = i;
        if (w->units[i].kind == UNIT_TANK)    t_id = i;
        if (w->units[i].kind == UNIT_DRONE)   d_id = i;
    }
    ASSERT_TRUE(s_id >= 0 && t_id >= 0 && d_id >= 0);
    ASSERT_TRUE(fabsf(w->units[s_id].y - 7.0f) <= 2.5f);  /* exited Barracks at y=6..7 */
    ASSERT_TRUE(fabsf(w->units[d_id].y - 17.0f) <= 2.5f); /* exited HQ at y=16..17 */
    ASSERT_TRUE(fabsf(w->units[t_id].y - 27.0f) <= 2.5f); /* exited Tank Factory at y=26..27 */

    // 2. Passive income: HQ (+8) + Barracks (+2) + Tank Factory (+4) = 14 REQ/s
    c->econ[0].income_mult = 1.0f;
    campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_NEAR(c->econ[0].req_rate, 14.0f, 0.05);
    c->econ[0].income_mult = 0.0f;

    // 3. SHELL stage 2 slows Barracks to 0.60x (3.0 / 0.60 = 5.0 s)
    m->buildings[brk].hp = 100.0f;
    ASSERT_EQ_INT(building_damage_stage(&m->buildings[brk]), 2);
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER));
    for (int t = 0; t < 192; t++) campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT); /* 3.2 s */
    ASSERT_EQ_INT(c->econ[0].barracks_q.count, 1); /* still building at 0.60x */
    for (int t = 0; t < 150; t++) campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT); /* +2.5 s -> 5.7 s */
    ASSERT_EQ_INT(c->econ[0].barracks_q.count, 0);

    // 4. Collapsing Barracks clears its queue, prunes cancel_history, locks infantry, leaves Tank Factory intact
    c->econ[0].req = 1000.0f;
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_TANK));    /* history: [TFAC] */
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER)); /* history: [TFAC, BRK] */
    map_damage_building(m, brk, 9999.0f);
    campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    ASSERT_EQ_INT(c->econ[0].barracks_q.count, 0);
    ASSERT_TRUE(!campaign_branch_alive(c, m, 0u, PROD_BRANCH_BARRACKS));
    ASSERT_TRUE(campaign_branch_alive(c, m, 0u, PROD_BRANCH_TANK_FACTORY));
    ASSERT_TRUE(!campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER)); /* locked! */
    ASSERT_EQ_INT(campaign_check_outcome(c, m), CAMP_OUTCOME_NONE); /* HQ still alive */
    float req_before_cancel = c->econ[0].req;
    ASSERT_TRUE(campaign_hq_cancel_last(c, 0u)); /* cancels surviving TANK cleanly, no ghost BRK refund */
    ASSERT_EQ_INT(c->econ[0].tank_q.count, 0);
    ASSERT_NEAR(c->econ[0].req, req_before_cancel + 220.0f, 0.01);
    ASSERT_TRUE(!campaign_hq_cancel_last(c, 0u)); /* nothing left */

    // 5. Legacy memset(c, 0) standalone HQ-only caller (prod_split == false) still builds all classes via HQ
    map_init(m, 32, 32, TERRAIN_GRASS);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    memset(c, 0, sizeof(*c));
    int leg_hq = map_place_hq(m, 6, 10, 0u, 900.0f);
    ASSERT_EQ_INT(leg_hq, 0); /* buildings[0] is HQ, matching zeroed barracks_bldg_id == 0 */
    c->econ[0].hq_bldg_id = 0;
    c->econ[1].hq_bldg_id = -1;
    c->econ[0].req = 500.0f;
    c->econ[0].pop_cap = 20;
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_SOLDIER));
    ASSERT_TRUE(campaign_hq_enqueue(c, m, w, 0u, UNIT_TANK));
    ASSERT_EQ_INT(c->econ[0].queue_count, 2);

    free(c); free(w); free(q); free(astar); free(m);
}

static void test_massive_mission_scenes_atlas_trees_and_urban_detail(void) {
    atlas_t* a = calloc(1, sizeof(atlas_t));
    atlas_generate(a);

    ASSERT_EQ_INT(ATLAS_W, 512);
    ASSERT_EQ_INT(ATLAS_H, 1024);
    ASSERT_EQ_INT(a->rects[SPR_TREE_BIRCH].pw, 22);
    ASSERT_EQ_INT(a->rects[SPR_TREE_BIRCH].ph, 26);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_FACTORY_OK].pw, 56);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_FACTORY_SHELL].ph, 44);

    static const sprite_id_t k_new[] = {
        SPR_BLDG_BARRACKS_OK, SPR_BLDG_BARRACKS_DMG, SPR_BLDG_BARRACKS_SHELL,
        SPR_BLDG_TANK_FACTORY_OK, SPR_BLDG_TANK_FACTORY_DMG, SPR_BLDG_TANK_FACTORY_SHELL,
        SPR_TREE_BIRCH1, SPR_TREE_BIRCH2,
        SPR_TREE_PINE1, SPR_TREE_PINE2,
        SPR_TREE_OAK1, SPR_TREE_OAK2,
        SPR_TREE_LINDEN1, SPR_TREE_LINDEN2,
        SPR_PROP_STREETLAMP, SPR_PROP_BARRICADE, SPR_PROP_KIOSK, SPR_PROP_FOUNTAIN,
        SPR_BLDG_HOUSE3_OK, SPR_BLDG_HOUSE3_DMG, SPR_BLDG_HOUSE3_SHELL
    };
    const int n_new = (int)(sizeof(k_new) / sizeof(k_new[0]));
    for (int i = 0; i < n_new; i++) {
        sprite_id_t sid = k_new[i];
        const sprite_rect_t* r = &a->rects[sid];
        ASSERT_TRUE(r->pw > 0 && r->ph > 0);
        ASSERT_TRUE(r->px >= 0 && r->px + r->pw <= ATLAS_W);
        ASSERT_TRUE(r->py >= 764 && r->py + r->ph <= ATLAS_H);

        int opaque = 0;
        for (int y = r->py; y < r->py + r->ph; y++) {
            for (int x = r->px; x < r->px + r->pw; x++) {
                if ((a->pixels[y * ATLAS_W + x] >> 24) > 0u) opaque++;
            }
        }
        ASSERT_TRUE(opaque >= 30);

        for (int o = 0; o < SPR_COUNT; o++) {
            if (o == (int)sid) continue;
            const sprite_rect_t* q = &a->rects[o];
            if (q->pw <= 0 || q->ph <= 0) continue;
            bool overlap = (r->px < q->px + q->pw && r->px + r->pw > q->px &&
                            r->py < q->py + q->ph && r->py + r->ph > q->py);
            ASSERT_TRUE(!overlap);
        }
    }

    ASSERT_EQ_INT(a->rects[SPR_BLDG_BARRACKS_OK].pw, 56);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_BARRACKS_OK].ph, 44);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_TANK_FACTORY_OK].pw, 56);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_TANK_FACTORY_OK].ph, 46);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_HOUSE3_OK].pw, 32);
    ASSERT_EQ_INT(a->rects[SPR_BLDG_HOUSE3_OK].ph, 36);
    ASSERT_EQ_INT(a->rects[SPR_TREE_PINE1].pw, 24);
    ASSERT_EQ_INT(a->rects[SPR_TREE_PINE1].ph, 28);

    // Distinct silhouette variety between tree variants & building types/stages
    int diff_pine12 = 0, diff_brk_shell = 0, diff_brk_tfac = 0;
    const sprite_rect_t* p1 = &a->rects[SPR_TREE_PINE1];
    const sprite_rect_t* p2 = &a->rects[SPR_TREE_PINE2];
    for (int y = 0; y < p1->ph; y++) {
        for (int x = 0; x < p1->pw; x++) {
            if (a->pixels[(p1->py + y) * ATLAS_W + (p1->px + x)] !=
                a->pixels[(p2->py + y) * ATLAS_W + (p2->px + x)]) diff_pine12++;
        }
    }
    const sprite_rect_t* b_ok = &a->rects[SPR_BLDG_BARRACKS_OK];
    const sprite_rect_t* b_sh = &a->rects[SPR_BLDG_BARRACKS_SHELL];
    const sprite_rect_t* t_ok = &a->rects[SPR_BLDG_TANK_FACTORY_OK];
    for (int y = 0; y < 44; y++) {
        for (int x = 0; x < 56; x++) {
            uint32_t c_ok = a->pixels[(b_ok->py + y) * ATLAS_W + (b_ok->px + x)];
            if (c_ok != a->pixels[(b_sh->py + y) * ATLAS_W + (b_sh->px + x)]) diff_brk_shell++;
            if (c_ok != a->pixels[(t_ok->py + y) * ATLAS_W + (t_ok->px + x)]) diff_brk_tfac++;
        }
    }
    ASSERT_TRUE(diff_pine12 >= 40);
    ASSERT_TRUE(diff_brk_shell >= 150);
    ASSERT_TRUE(diff_brk_tfac >= 250);

    free(a);
}

static void test_fix_massive_missions_review_findings(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));

    // 1. All 5 missions: |dh| <= 1 on all orthogonal road steps, passable inf+veh exits around all 6 base buildings,
    //    and OP.01/OP.05 include all 4 urban props + HOUSE3 (variant % 4 == 3).
    for (int mi = 0; mi < CAMPAIGN_MISSION_COUNT; mi++) {
        campaign_new(c);
        campaign_start_mission(c, mi, m, w, astar, q);

        int steep_roads = 0;
        for (int y = 0; y < m->h; y++) {
            for (int x = 0; x < m->w; x++) {
                if (m->terrain[y * m->w + x] != TERRAIN_ROAD) continue;
                int h0 = (int)map_get_height(m, x, y);
                if (x + 1 < m->w && m->terrain[y * m->w + (x + 1)] == TERRAIN_ROAD) {
                    if (abs(h0 - (int)map_get_height(m, x + 1, y)) > 1) steep_roads++;
                }
                if (y + 1 < m->h && m->terrain[(y + 1) * m->w + x] == TERRAIN_ROAD) {
                    if (abs(h0 - (int)map_get_height(m, x, y + 1)) > 1) steep_roads++;
                }
            }
        }
        ASSERT_EQ_INT(steep_roads, 0);

        int base_ids[6] = {
            c->econ[0].hq_bldg_id, c->econ[0].barracks_bldg_id, c->econ[0].tank_factory_bldg_id,
            c->econ[1].hq_bldg_id, c->econ[1].barracks_bldg_id, c->econ[1].tank_factory_bldg_id
        };
        for (int bi = 0; bi < 6; bi++) {
            ASSERT_TRUE(base_ids[bi] >= 0 && base_ids[bi] < m->building_count);
            const building_t* b = &m->buildings[base_ids[bi]];
            int inf_exits = 0, veh_exits = 0;
            for (int dy = -1; dy <= (int)b->h; dy++) {
                for (int dx = -1; dx <= (int)b->w; dx++) {
                    if (dx >= 0 && dx < (int)b->w && dy >= 0 && dy < (int)b->h) continue;
                    int nx = b->tx + dx, ny = b->ty + dy;
                    if (!map_in_bounds(m, nx, ny)) continue;
                    if (map_tile_move_cost(m, nx, ny, false) > 0u) inf_exits++;
                    if (map_tile_move_cost(m, nx, ny, true) > 0u) veh_exits++;
                }
            }
            ASSERT_TRUE(inf_exits >= 2);
            ASSERT_TRUE(veh_exits >= 2);
        }

        if (mi == 0 || mi == 4) {
            int n_lamp = 0, n_bar = 0, n_kiosk = 0, n_fnt = 0, n_h3 = 0;
            for (int k = 0; k < m->w * m->h; k++) {
                if (m->prop_kind[k] == PROP_STREETLAMP) n_lamp++;
                else if (m->prop_kind[k] == PROP_BARRICADE) n_bar++;
                else if (m->prop_kind[k] == PROP_KIOSK) n_kiosk++;
                else if (m->prop_kind[k] == PROP_FOUNTAIN) n_fnt++;
            }
            for (int b = 0; b < m->building_count; b++) {
                const building_t* bl = &m->buildings[b];
                if (bl->active && bl->kind == BLDG_HOUSE && (bl->variant % 4u) == 3u) n_h3++;
            }
            ASSERT_TRUE(n_lamp > 0 && n_bar > 0 && n_kiosk > 0 && n_fnt > 0);
            ASSERT_TRUE(n_h3 > 0);
        }

        // 2. OP.01 north & south bridgehead barricades sit near the actual river crossing
        if (mi == 0) {
            int by0 = (int)(m->h * 0.22f);
            int by2 = (int)(m->h * 0.78f);
            int sum0 = 0, cnt0 = 0, sum2 = 0, cnt2 = 0;
            for (int x = 0; x < m->w; x++) {
                if (m->terrain[(by0 - 3) * m->w + x] == TERRAIN_WATER) { sum0 += x; cnt0++; }
                if (m->terrain[(by2 + 3) * m->w + x] == TERRAIN_WATER) { sum2 += x; cnt2++; }
            }
            ASSERT_TRUE(cnt0 > 0 && cnt2 > 0);
            int rx0 = sum0 / cnt0;
            int rx2 = sum2 / cnt2;
            bool north_bar = false, south_bar = false;
            for (int dx = -6; dx <= -3; dx++) {
                if (map_in_bounds(m, rx0 + dx, by0) && m->prop_kind[by0 * m->w + (rx0 + dx)] == PROP_BARRICADE) {
                    north_bar = true;
                }
            }
            for (int dx = 3; dx <= 6; dx++) {
                if (map_in_bounds(m, rx2 + dx, by2) && m->prop_kind[by2 * m->w + (rx2 + dx)] == PROP_BARRICADE) {
                    south_bar = true;
                }
            }
            ASSERT_TRUE(north_bar);
            ASSERT_TRUE(south_bar);
        }

        // 3. OP.05: non-base buildings must not encroach on the E-W canal boulevards or N-S avenues
        if (mi == 4) {
            int canal_x = (2 * m->w) / 3;
            bool ew_road_y[MAP_MAX_H] = { false };
            for (int y = 0; y < m->h; y++) {
                if (m->terrain[y * m->w + canal_x] == TERRAIN_ROAD) ew_road_y[y] = true;
            }
            int ns_av[4] = { m->w / 3, m->w / 2, canal_x - 9, canal_x + 9 };
            int encroach = 0;
            for (int b = 0; b < m->building_count; b++) {
                const building_t* bl = &m->buildings[b];
                if (!bl->active) continue;
                if (bl->kind == BLDG_HQ || bl->kind == BLDG_BARRACKS || bl->kind == BLDG_TANK_FACTORY) continue;
                for (int dy = 0; dy < (int)bl->h; dy++) {
                    for (int dx = 0; dx < (int)bl->w; dx++) {
                        int tx = bl->tx + dx, ty = bl->ty + dy;
                        if (tx >= 22 && tx <= m->w - 22 && ew_road_y[ty]) encroach++;
                        if (ty >= 18 && ty <= m->h - 18) {
                            for (int ai = 0; ai < 4; ai++) {
                                if (abs(tx - ns_av[ai]) <= 1) encroach++;
                            }
                        }
                    }
                }
            }
            ASSERT_EQ_INT(encroach, 0);
        }
    }

    // 4. FOW honesty: enemy Barracks/Tank Factory live HP bars hidden in FOG_EXPLORED, visible only in FOG_VISIBLE
    ASSERT_TRUE(!campaign_bldg_hp_visible(BLDG_BARRACKS, 1u, FOG_UNEXPLORED));
    ASSERT_TRUE(!campaign_bldg_hp_visible(BLDG_BARRACKS, 1u, FOG_EXPLORED));
    ASSERT_TRUE(campaign_bldg_hp_visible(BLDG_BARRACKS, 1u, FOG_VISIBLE));
    ASSERT_TRUE(!campaign_bldg_hp_visible(BLDG_TANK_FACTORY, 1u, FOG_EXPLORED));
    ASSERT_TRUE(campaign_bldg_hp_visible(BLDG_TANK_FACTORY, 1u, FOG_VISIBLE));
    ASSERT_TRUE(campaign_bldg_hp_visible(BLDG_BARRACKS, 0u, FOG_EXPLORED));
    ASSERT_TRUE(campaign_bldg_hp_visible(BLDG_TANK_FACTORY, 0u, FOG_EXPLORED));
    ASSERT_TRUE(campaign_bldg_hp_visible(BLDG_HQ, 1u, FOG_EXPLORED));
    ASSERT_TRUE(!campaign_bldg_hp_visible(BLDG_HQ, 1u, FOG_UNEXPLORED));

    free(c); free(w); free(q); free(astar); free(m);
}

static void test_mp_faction_scoped_orders_and_pvp_symmetry(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));

    for (int mi = 0; mi < CAMPAIGN_MISSION_COUNT; mi++) {
        const campaign_mission_t* ms = campaign_get_mission(mi);
        campaign_new(c);
        campaign_start_pvp_mission(c, mi, 4242u + (uint32_t)mi, true, m, w, astar, q);
        ASSERT_TRUE(c->pvp_mode);
        ASSERT_TRUE(w->pvp_mode);
        ASSERT_TRUE(!w->ai_enabled);
        ASSERT_EQ_INT(campaign_count_faction_units(w, 0u), ms->player_start_units);
        ASSERT_EQ_INT(campaign_count_faction_units(w, 1u), ms->player_start_units);
        ASSERT_NEAR(c->econ[0].req, ms->start_req, 0.01);
        ASSERT_NEAR(c->econ[1].req, ms->start_req, 0.01);
        ASSERT_EQ_INT(c->econ[0].pop_cap, ms->player_pop_cap);
        ASSERT_EQ_INT(c->econ[1].pop_cap, ms->player_pop_cap);
        ASSERT_NEAR(c->econ[0].income_mult, 1.0f, 0.001);
        ASSERT_NEAR(c->econ[1].income_mult, 1.0f, 0.001);
        ASSERT_TRUE(c->econ[0].hq_bldg_id >= 0 && c->econ[1].hq_bldg_id >= 0);
        ASSERT_NEAR(m->buildings[c->econ[0].hq_bldg_id].hp_max, ms->player_hq_hp, 0.01);
        ASSERT_NEAR(m->buildings[c->econ[1].hq_bldg_id].hp_max, ms->player_hq_hp, 0.01);

        // No pre-baked midfield bunker/corner-block/factory belongs to either player
        for (int b = 0; b < m->building_count; b++) {
            const building_t* bl = &m->buildings[b];
            if (!bl->active) continue;
            if (bl->kind == BLDG_BUNKER || bl->kind == BLDG_CORNER_BLOCK || bl->kind == BLDG_FACTORY) {
                ASSERT_EQ_INT(bl->faction, DEPOT_FACTION_NEUTRAL);
            }
        }

        campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
        ASSERT_NEAR(c->econ[0].req_rate, c->econ[1].req_rate, 0.01);
    }

    // OP.01 faction-scoped orders, cross-faction forgery rejection, symmetric airstrike, and victory/defeat
    campaign_new(c);
    campaign_start_pvp_mission(c, 0, 4242u, true, m, w, astar, q);
    uint16_t s0 = 0xFFFFu, s1 = 0xFFFFu;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || u->kind != UNIT_SOLDIER) continue;
        if (u->faction == 0u && s0 == 0xFFFFu) s0 = (uint16_t)i;
        if (u->faction == 1u && s1 == 0xFFFFu) s1 = (uint16_t)i;
    }
    ASSERT_TRUE(s0 < MAX_UNITS && s1 < MAX_UNITS);

    // Cross-faction forgery: faction 1 cannot move faction 0's unit
    units_order_move_list(w, m, astar, q, 1u, &s0, 1, 60, 60, false);
    ASSERT_EQ_INT(w->units[s0].wp_count, 0);
    ASSERT_TRUE(!w->units[s0].path_pending);

    // Legitimate faction 1 move does not overwrite host's move_marker when set_marker=false
    w->move_marker_timer = 0.0f;
    units_order_move_list(w, m, astar, q, 1u, &s1, 1, 60, 60, false);
    ASSERT_TRUE(w->units[s1].path_pending || w->units[s1].wp_count > 0);
    ASSERT_NEAR(w->move_marker_timer, 0.0f, 0.001);

    // Building interact for faction 1: enter own barracks, attack enemy barracks, then eject
    int f1_brk = c->econ[1].barracks_bldg_id;
    int f0_brk = c->econ[0].barracks_bldg_id;
    units_order_building_interact_list(w, m, astar, q, 1u, &s1, 1, f1_brk, false);
    ASSERT_EQ_INT(w->units[s1].enter_bldg, f1_brk);
    ASSERT_EQ_INT(w->units[s1].target_bldg, -1);
    units_order_building_interact_list(w, m, astar, q, 1u, &s1, 1, f0_brk, false);
    ASSERT_EQ_INT(w->units[s1].target_bldg, f0_brk);
    ASSERT_EQ_INT(w->units[s1].enter_bldg, -1);

    // Manually garrison s1 inside f1_brk and eject via faction-scoped eject
    w->units[s1].garrison_bldg = (int8_t)f1_brk;
    m->buildings[f1_brk].occupant_count = 1u;
    m->buildings[f1_brk].occupant_faction = 1u;
    units_eject_garrison_list(w, m, 0u, &s1, 1); /* forged faction 0 eject must fail */
    ASSERT_EQ_INT(w->units[s1].garrison_bldg, f1_brk);
    units_eject_garrison_list(w, m, 1u, &s1, 1);
    ASSERT_EQ_INT(w->units[s1].garrison_bldg, -1);

    // Faction 1 retreat to repair
    w->units[s1].hp = w->units[s1].hp_max * 0.40f;
    w->units[s1].x = (float)m->w * 0.55f;
    w->units[s1].y = (float)m->h * 0.50f;
    int ret_n = units_order_retreat_to_repair_list(w, m, astar, q, 1u, &s1, 1);
    ASSERT_EQ_INT(ret_n, 1);
    ASSERT_TRUE(w->units[s1].retreating && w->units[s1].retreat_manual);
    ASSERT_TRUE(!w->units[s0].retreating);

    // Symmetric 25s airstrike cooldown for faction 1 in PvP (and FOW rejects unexplored target)
    ASSERT_TRUE(!units_call_airstrike(w, m, 1u, 16.0f, 64.0f));
    ASSERT_TRUE(units_call_airstrike(w, m, 1u, (float)m->buildings[c->econ[1].hq_bldg_id].tx,
                                     (float)m->buildings[c->econ[1].hq_bldg_id].ty));
    ASSERT_NEAR(w->air_cd[1], 25.0f, 0.01);

    // No AI auto-production in PvP
    for (int t = 0; t < 60; t++) {
        units_tick(w, m, astar, q, UNIT_FIXED_DT);
        campaign_tick(c, m, w, astar, q, UNIT_FIXED_DT);
    }
    ASSERT_EQ_INT(campaign_total_queued(&c->econ[1]), 0);

    // Victory/Defeat from both POVs
    ASSERT_EQ_INT(campaign_check_outcome_for(c, m, 0u), CAMP_OUTCOME_NONE);
    ASSERT_EQ_INT(campaign_check_outcome_for(c, m, 1u), CAMP_OUTCOME_NONE);
    (void)map_damage_building(m, c->econ[0].hq_bldg_id, 99999.0f);
    ASSERT_EQ_INT(campaign_check_outcome_for(c, m, 0u), CAMP_OUTCOME_DEFEAT);
    ASSERT_EQ_INT(campaign_check_outcome_for(c, m, 1u), CAMP_OUTCOME_VICTORY);

    free(c); free(w); free(q); free(astar); free(m);
}

static void test_sleep_ms(int ms) {
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (long)(ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static void test_mp_framing_and_map_rle_roundtrip(void) {
    net_session_t* host = calloc(1, sizeof(net_session_t));
    net_session_t* cli  = calloc(1, sizeof(net_session_t));
    net_init(host);
    net_init(cli);

    // 1. Localhost TCP handshake (ephemeral port 0) -> HELLO / HELLO_ACK / LOBBY_STATE
    ASSERT_TRUE(net_host_start(host, 0u, "HOST_T520", 2, true));
    ASSERT_TRUE(host->listen_port > 0u);
    ASSERT_TRUE(net_client_connect(cli, "127.0.0.1", host->listen_port, "CLI_WIN"));

    for (int step = 0; step < 80; step++) {
        net_lobby_poll(host, 0.01f);
        net_lobby_poll(cli, 0.01f);
        if (host->lobby.client_connected && cli->state == NET_STATE_LOBBY &&
            cli->lobby.mission_idx == 2) break;
        test_sleep_ms(5);
    }
    ASSERT_TRUE(host->lobby.client_connected);
    ASSERT_EQ_INT(cli->state, NET_STATE_LOBBY);
    ASSERT_EQ_INT(cli->lobby.mission_idx, 2);
    ASSERT_TRUE(strcmp(host->lobby.client_name, "CLI_WIN") == 0);
    ASSERT_TRUE(strcmp(cli->lobby.host_name, "HOST_T520") == 0);

    // 2. Coalesced multi-frame delivery (3 frames sent back-to-back)
    const uint8_t f0[4] = { 0x11, 0x22, 0x33, 0x44 };
    const uint8_t f1[6] = { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF };
    const uint8_t f2[2] = { 0x5A, 0xA5 };
    ASSERT_TRUE(net_send_frame(host, 200u, f0, 4u));
    ASSERT_TRUE(net_send_frame(host, 201u, f1, 6u));
    ASSERT_TRUE(net_send_frame(host, 202u, f2, 2u));

    uint8_t rtype[3] = { 0 };
    uint32_t rlen[3] = { 0 };
    uint8_t rbuf[3][16];
    memset(rbuf, 0, sizeof(rbuf));
    int got = 0;
    for (int step = 0; step < 80 && got < 3; step++) {
        net_flush(host);
        int rc = net_recv_frame(cli, &rtype[got], rbuf[got], sizeof(rbuf[got]), &rlen[got]);
        if (rc > 0) {
            if (rtype[got] >= 200u) got++;
        } else {
            test_sleep_ms(5);
        }
    }
    ASSERT_EQ_INT(got, 3);
    ASSERT_EQ_INT(rtype[0], 200); ASSERT_EQ_INT(rlen[0], 4); ASSERT_TRUE(memcmp(rbuf[0], f0, 4) == 0);
    ASSERT_EQ_INT(rtype[1], 201); ASSERT_EQ_INT(rlen[1], 6); ASSERT_TRUE(memcmp(rbuf[1], f1, 6) == 0);
    ASSERT_EQ_INT(rtype[2], 202); ASSERT_EQ_INT(rlen[2], 2); ASSERT_TRUE(memcmp(rbuf[2], f2, 2) == 0);

    // 3. Oversized frame header (> NET_MAX_FRAME_BYTES) cleanly disconnects receiver without overflow
    uint8_t bad_hdr[5] = { 0x01, 0x00, 0x04, 0x00, 0x01 }; /* LE u32 = 262145 > 262144 */
    ASSERT_TRUE(net_send_raw_for_test(host, bad_hdr, 5u));
    for (int step = 0; step < 60 && cli->state != NET_STATE_DISCONNECTED; step++) {
        net_flush(host);
        net_lobby_poll(cli, 0.01f);
        test_sleep_ms(5);
    }
    ASSERT_EQ_INT(cli->state, NET_STATE_DISCONNECTED);

    net_shutdown(cli);
    net_shutdown(host);

    // 4. Protocol version mismatch rejects cleanly with "VERSION MISMATCH"
    net_init(host);
    net_init(cli);
    ASSERT_TRUE(net_host_start(host, 0u, "HOST_V1", 0, true));
    cli->proto_ver_override = 99u;
    ASSERT_TRUE(net_client_connect(cli, "127.0.0.1", host->listen_port, "OLD_CLI"));
    for (int step = 0; step < 80 && cli->state != NET_STATE_DISCONNECTED; step++) {
        net_lobby_poll(host, 0.01f);
        net_lobby_poll(cli, 0.01f);
        test_sleep_ms(5);
    }
    ASSERT_EQ_INT(cli->state, NET_STATE_DISCONNECTED);
    ASSERT_TRUE(strstr(cli->status_msg, "VERSION MISMATCH") != NULL);
    ASSERT_TRUE(!host->lobby.client_connected);
    net_shutdown(cli);
    net_shutdown(host);

    // 5. 160x160 OP.05 NET_MSG_MAP_INIT RLE round-trip + wire-level FOW economy hygiene
    map_t* m = calloc(1, sizeof(map_t));
    map_t* m2 = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    unit_world_t* w2 = calloc(1, sizeof(unit_world_t));
    campaign_t* c = calloc(1, sizeof(campaign_t));
    campaign_t* c2 = calloc(1, sizeof(campaign_t));
    uint8_t* enc = calloc(1, NET_MAX_FRAME_BYTES);

    campaign_new(c);
    campaign_start_pvp_mission(c, 4, 7777u, true, m, w, astar, q);
    c->econ[0].req = 999.0f;
    c->econ[0].rally_tx = 37;
    c->econ[0].rally_ty = 41;
    uint32_t elen = net_encode_map_init(m, c, w, 1u, enc, NET_MAX_FRAME_BYTES);
    ASSERT_TRUE(elen > 64u && elen < NET_MAX_FRAME_BYTES);

    uint8_t cf = 255u;
    ASSERT_TRUE(net_decode_map_init(enc, elen, m2, c2, w2, &cf));
    ASSERT_EQ_INT(cf, 1);
    ASSERT_EQ_INT(m2->w, 160);
    ASSERT_EQ_INT(m2->h, 160);
    int ncells = m->w * m->h;
    ASSERT_TRUE(memcmp(m->terrain, m2->terrain, (size_t)ncells) == 0);
    ASSERT_TRUE(memcmp(m->height, m2->height, (size_t)ncells) == 0);
    ASSERT_TRUE(memcmp(m->variant, m2->variant, (size_t)ncells) == 0);
    ASSERT_TRUE(memcmp(m->prop_kind, m2->prop_kind, (size_t)ncells) == 0);
    ASSERT_TRUE(memcmp(m->prop_hp, m2->prop_hp, (size_t)ncells) == 0);
    ASSERT_EQ_INT(m2->depot_count, m->depot_count);
    ASSERT_EQ_INT(m2->building_count, m->building_count);
    for (int b = 0; b < m->building_count; b++) {
        ASSERT_EQ_INT(m2->buildings[b].tx, m->buildings[b].tx);
        ASSERT_EQ_INT(m2->buildings[b].ty, m->buildings[b].ty);
        ASSERT_EQ_INT(m2->buildings[b].kind, m->buildings[b].kind);
        ASSERT_EQ_INT(m2->buildings[b].faction, m->buildings[b].faction);
    }
    int nverts = (m->w + 1) * (m->h + 1);
    for (int v = 0; v < nverts; v++) {
        ASSERT_NEAR(m2->vheight[v], m->vheight[v], 0.006);
    }
    // Wire FOW hygiene: host's econ[0] req & rally must NOT be leaked to client (faction 1)
    ASSERT_NEAR(c2->econ[0].req, 0.0f, 0.001);
    ASSERT_EQ_INT(c2->econ[0].rally_tx, 0);
    ASSERT_EQ_INT(c2->econ[0].rally_ty, 0);
    ASSERT_EQ_INT(c2->econ[1].hq_bldg_id, c->econ[1].hq_bldg_id);
    ASSERT_EQ_INT(c2->econ[1].barracks_bldg_id, c->econ[1].barracks_bldg_id);
    ASSERT_EQ_INT(c2->econ[1].tank_factory_bldg_id, c->econ[1].tank_factory_bldg_id);
    ASSERT_NEAR(c2->econ[1].req, c->econ[1].req, 0.01);
    ASSERT_EQ_INT(c2->econ[1].pop_cap, c->econ[1].pop_cap);

    free(enc); free(c2); free(c); free(w2); free(w); free(q); free(astar); free(m2); free(m);
    free(cli); free(host);
}

static void mp_pump_pair(
    net_session_t* nh, map_t* mh, unit_world_t* wh, campaign_t* ch, astar_ctx_t* ah, path_queue_t* qh,
    net_session_t* nc, map_t* mc, unit_world_t* wc, campaign_t* cc,
    uint32_t* tick, int rounds)
{
    for (int r = 0; r < rounds; r++) {
        if (nh->state == NET_STATE_IN_MATCH) {
            units_tick(wh, mh, ah, qh, UNIT_FIXED_DT);
            campaign_tick(ch, mh, wh, ah, qh, UNIT_FIXED_DT);
            (*tick)++;
            net_host_step(nh, mh, wh, ch, ah, qh, 0.05f, *tick);
        } else {
            net_lobby_poll(nh, 0.02f);
        }
        net_client_step(nc, mc, wc, cc, 0.05f);
        if (nc->state == NET_STATE_IN_MATCH) {
            net_client_tick_visuals(nc, mc, wc, 0.016f);
        }
        test_sleep_ms(3);
    }
}

static void test_mp_loopback_lobby_snapshots_and_fow_honesty(void) {
    map_t* mh = calloc(1, sizeof(map_t));
    map_t* mc = calloc(1, sizeof(map_t));
    astar_ctx_t* ah = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* qh = calloc(1, sizeof(path_queue_t));
    unit_world_t* wh = calloc(1, sizeof(unit_world_t));
    unit_world_t* wc = calloc(1, sizeof(unit_world_t));
    campaign_t* ch = calloc(1, sizeof(campaign_t));
    campaign_t* cc = calloc(1, sizeof(campaign_t));
    net_session_t* nh = calloc(1, sizeof(net_session_t));
    net_session_t* nc = calloc(1, sizeof(net_session_t));
    uint32_t tick = 0u;

    net_init(nh);
    net_init(nc);
    ASSERT_TRUE(net_host_start(nh, 0u, "WEST_HOST", 0, true));
    ASSERT_TRUE(net_client_connect(nc, "127.0.0.1", nh->listen_port, "EAST_CLI"));

    for (int i = 0; i < 60 && !(nh->lobby.client_connected && nc->state == NET_STATE_LOBBY); i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(nh->lobby.client_connected);
    ASSERT_EQ_INT(nc->state, NET_STATE_LOBBY);

    // Lobby chat bidirectional test + ASCII sanitization
    ASSERT_TRUE(net_send_chat(nc, 1u, "gl hf\x07\x01!"));
    ASSERT_TRUE(net_send_chat(nh, 0u, "ready?"));
    for (int i = 0; i < 30 && (nh->chat_count < 2 || nc->chat_count < 2); i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(nh->chat_count >= 2 && nc->chat_count >= 2);
    bool saw_glhf = false, saw_ready = false;
    for (int i = 0; i < nh->chat_count; i++) {
        if (strcmp(nh->chat_log[i].text, "gl hf!") == 0) saw_glhf = true;
    }
    for (int i = 0; i < nc->chat_count; i++) {
        if (strcmp(nc->chat_log[i].text, "ready?") == 0) saw_ready = true;
    }
    ASSERT_TRUE(saw_glhf);
    ASSERT_TRUE(saw_ready);

    // Ready + start OP.01 PvP match
    ASSERT_TRUE(net_client_set_ready(nc, true));
    for (int i = 0; i < 30 && !nh->lobby.client_ready; i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(nh->lobby.client_ready);

    campaign_new(ch);
    campaign_start_pvp_mission(ch, 0, 5150u, true, mh, wh, ah, qh);
    ASSERT_TRUE(net_host_start_match(nh, mh, ch, wh));
    net_reset_match_baselines(nh, mh, wh);

    for (int i = 0; i < 80 && nc->state != NET_STATE_IN_MATCH; i++) {
        net_host_step(nh, mh, wh, ch, ah, qh, 0.05f, tick);
        net_client_step(nc, mc, wc, cc, 0.05f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(nh->state, NET_STATE_IN_MATCH);
    ASSERT_EQ_INT(nc->state, NET_STATE_IN_MATCH);
    ASSERT_EQ_INT(nc->local_faction, 1);

    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 6);

    // Wire-level FOW honesty: Client sees all its own faction 1 units, ZERO hidden faction 0 units, enemy HQ unknown
    const campaign_mission_t* ms0 = campaign_get_mission(0);
    ASSERT_EQ_INT(campaign_count_faction_units(wc, 1u), ms0->player_start_units);
    ASSERT_EQ_INT(campaign_count_faction_units(wc, 0u), 0);
    ASSERT_TRUE(!nc->enemy_hq_known);
    ASSERT_NEAR(nc->enemy_hq_hp, 0.0f, 0.01);

    // Find one host soldier (f0) and one client soldier (f1)
    uint16_t h_sol = 0xFFFFu, c_sol = 0xFFFFu;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (wh->units[i].active && wh->units[i].kind == UNIT_SOLDIER) {
            if (wh->units[i].faction == 0u && h_sol == 0xFFFFu) h_sol = (uint16_t)i;
            if (wh->units[i].faction == 1u && c_sol == 0xFFFFu) c_sol = (uint16_t)i;
        }
    }
    ASSERT_TRUE(h_sol < MAX_UNITS && c_sol < MAX_UNITS);

    // Forged client MOVE referencing host unit + legitimate client MOVE + PRODUCE + RALLY
    net_cmd_t forged = { .kind = NET_CMD_MOVE, .faction = 1u, .arg0 = 64, .arg1 = 64, .unit_count = 1u };
    forged.unit_ids[0] = h_sol;
    ASSERT_TRUE(net_send_command(nc, &forged));

    net_cmd_t mv = { .kind = NET_CMD_MOVE, .faction = 1u, .arg0 = 90, .arg1 = 64, .unit_count = 1u };
    mv.unit_ids[0] = c_sol;
    ASSERT_TRUE(net_send_command(nc, &mv));

    net_cmd_t prod = { .kind = NET_CMD_PRODUCE, .faction = 1u, .arg0 = (int16_t)UNIT_SOLDIER };
    ASSERT_TRUE(net_send_command(nc, &prod));

    net_cmd_t rally = { .kind = NET_CMD_RALLY, .faction = 1u, .arg0 = 96, .arg1 = 64 };
    ASSERT_TRUE(net_send_command(nc, &rally));

    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 12);

    ASSERT_EQ_INT(wh->units[h_sol].wp_count, 0);
    ASSERT_TRUE(!wh->units[h_sol].path_pending);
    ASSERT_TRUE(wh->units[c_sol].state == UNIT_STATE_MOVING);
    ASSERT_TRUE(wc->units[c_sol].wp_count > 0); /* NET_MSG_UNIT_PATHS streamed to client */
    ASSERT_EQ_INT(ch->econ[1].rally_tx, 96);
    ASSERT_EQ_INT(cc->econ[1].rally_tx, 96);
    ASSERT_TRUE(campaign_total_queued(&ch->econ[1]) >= 1 ||
                campaign_count_faction_units(wh, 1u) > ms0->player_start_units);

    // Enemy unit enters East FOG_VISIBLE -> appears on client; retreats to fog -> removed on client!
    float old_hx = wh->units[h_sol].x, old_hy = wh->units[h_sol].y;
    wh->units[h_sol].hp = wh->units[h_sol].hp_max = 5000.0f;
    wh->units[c_sol].hp = wh->units[c_sol].hp_max = 5000.0f;
    wh->units[h_sol].x = wh->units[c_sol].x - 3.0f;
    wh->units[h_sol].y = wh->units[c_sol].y;
    units_update_fog(wh, mh);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 4);
    ASSERT_TRUE(wh->units[h_sol].active);
    ASSERT_TRUE(wc->units[h_sol].active);

    wh->units[h_sol].x = old_hx;
    wh->units[h_sol].y = old_hy;
    wh->units[h_sol].wp_count = 0;
    wh->units[h_sol].state = UNIT_STATE_IDLE;
    units_update_fog(wh, mh);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 4);
    ASSERT_TRUE(!wc->units[h_sol].active);

    // Enemy E-BRK HP honesty in FOG_EXPLORED vs FOG_VISIBLE
    int h_brk = ch->econ[0].barracks_bldg_id;
    ASSERT_TRUE(h_brk >= 0);
    float brk_hp_init = mh->buildings[h_brk].hp;
    float old_cx = wh->units[c_sol].x, old_cy = wh->units[c_sol].y;
    /* Reveal host barracks briefly */
    wh->units[c_sol].x = (float)mh->buildings[h_brk].tx + 3.0f;
    wh->units[c_sol].y = (float)mh->buildings[h_brk].ty + 1.0f;
    wh->units[c_sol].state = UNIT_STATE_IDLE;
    wh->units[c_sol].wp_count = 0;
    units_update_fog(wh, mh);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    /* Pull c_sol away so h_brk is FOG_EXPLORED (not FOG_VISIBLE) */
    wh->units[c_sol].x = old_cx;
    wh->units[c_sol].y = old_cy;
    units_update_fog(wh, mh);
    ASSERT_EQ_INT(units_bldg_fog(wh, 1u, &mh->buildings[h_brk]), FOG_EXPLORED);
    (void)map_damage_building(mh, h_brk, 200.0f);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 4);
    /* Client must NOT see live 200 HP drop while h_brk is only FOG_EXPLORED */
    ASSERT_NEAR(mc->buildings[h_brk].hp, brk_hp_init, 1.5);
    /* Re-spot h_brk -> client immediately learns real damaged HP */
    wh->units[c_sol].x = (float)mh->buildings[h_brk].tx + 3.0f;
    wh->units[c_sol].y = (float)mh->buildings[h_brk].ty + 1.0f;
    units_update_fog(wh, mh);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 4);
    ASSERT_NEAR(mc->buildings[h_brk].hp, mh->buildings[h_brk].hp, 1.5);

    // Collapse Host HQ -> Host sends MATCH_END -> Client transitions to RESULT with winner == 1
    (void)map_damage_building(mh, ch->econ[0].hq_bldg_id, 99999.0f);
    ASSERT_EQ_INT(campaign_check_outcome_for(ch, mh, 0u), CAMP_OUTCOME_DEFEAT);
    ASSERT_TRUE(net_host_send_match_end(nh, 1u, NET_END_HQ_DESTROYED, ch));
    for (int i = 0; i < 40 && nc->state != NET_STATE_RESULT; i++) {
        net_flush(nh);
        net_client_step(nc, mc, wc, cc, 0.05f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(nc->state, NET_STATE_RESULT);
    ASSERT_EQ_INT(nc->winner_faction, 1);
    ASSERT_EQ_INT(nc->end_reason, NET_END_HQ_DESTROYED);

    // Rematch over SAME TCP socket: RETURN_LOBBY -> OP.02 (144x144) with zero ghosts
    ASSERT_TRUE(net_host_return_to_lobby(nh));
    for (int i = 0; i < 40 && nc->state != NET_STATE_LOBBY; i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(nh->state, NET_STATE_LOBBY);
    ASSERT_EQ_INT(nc->state, NET_STATE_LOBBY);
    ASSERT_TRUE(!nc->lobby.client_ready);

    nh->lobby.mission_idx = 1;
    campaign_new(ch);
    campaign_start_pvp_mission(ch, 1, 6161u, true, mh, wh, ah, qh);
    ASSERT_TRUE(net_host_start_match(nh, mh, ch, wh));
    net_reset_match_baselines(nh, mh, wh);
    for (int i = 0; i < 80 && nc->state != NET_STATE_IN_MATCH; i++) {
        net_host_step(nh, mh, wh, ch, ah, qh, 0.05f, tick);
        net_client_step(nc, mc, wc, cc, 0.05f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(mc->w, 144);
    ASSERT_EQ_INT(mc->h, 144);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 5);
    ASSERT_EQ_INT(campaign_count_faction_units(wc, 1u), campaign_get_mission(1)->player_start_units);
    ASSERT_EQ_INT(campaign_count_faction_units(wc, 0u), 0);

    // Clean disconnect via BYE
    net_disconnect(nc, "CLIENT LEFT");
    for (int i = 0; i < 30 && nh->lobby.client_connected; i++) {
        net_host_step(nh, mh, wh, ch, ah, qh, 0.05f, tick);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(!nh->lobby.client_connected);
    ASSERT_EQ_INT(nh->state, NET_STATE_RESULT);

    net_shutdown(nc);
    net_shutdown(nh);
    free(nc); free(nh); free(cc); free(ch); free(wc); free(wh); free(qh); free(ah); free(mc); free(mh);
}

static void test_fix_mp_review_findings(void) {
    /* 1. Critical #1: NaN / Inf airstrike rejection (direct API + loopback wire command) */
    map_t* mh = calloc(1, sizeof(map_t));
    map_t* mc = calloc(1, sizeof(map_t));
    astar_ctx_t* ah = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* qh = calloc(1, sizeof(path_queue_t));
    unit_world_t* wh = calloc(1, sizeof(unit_world_t));
    unit_world_t* wc = calloc(1, sizeof(unit_world_t));
    campaign_t* ch = calloc(1, sizeof(campaign_t));
    campaign_t* cc = calloc(1, sizeof(campaign_t));
    net_session_t* nh = calloc(1, sizeof(net_session_t));
    net_session_t* nc = calloc(1, sizeof(net_session_t));
    net_session_t* rogue = calloc(1, sizeof(net_session_t));

    map_init(mh, 48, 48, TERRAIN_GRASS);
    astar_ctx_init(ah);
    path_queue_init(qh);
    units_init(wh);
    wh->fog_enabled = false;
    ASSERT_TRUE(!units_call_airstrike(wh, mh, 0u, (float)NAN, 10.0f));
    ASSERT_TRUE(!units_call_airstrike(wh, mh, 0u, 10.0f, (float)INFINITY));
    ASSERT_TRUE(!units_call_airstrike(wh, mh, 0u, (float)-INFINITY, (float)NAN));
    for (int i = 0; i < MAX_AIRSTRIKES; i++) {
        ASSERT_TRUE(!wh->airstrikes[i].active);
    }

    /* 2. Important #1: osc_audio_emit_events_for East POV FOW filtering */
    map_init(mh, 48, 48, TERRAIN_GRASS);
    units_init(wh);
    wh->fog_enabled = true;
    int w_sol_a = units_spawn(wh, mh, UNIT_SOLDIER, 0u,  5.5f, 20.5f);
    int e_sol_a = units_spawn(wh, mh, UNIT_SOLDIER, 1u, 40.5f, 20.5f);
    ASSERT_TRUE(w_sol_a >= 0 && e_sol_a >= 0);
    units_update_fog(wh, mh);
    osc_audio_t au;
    osc_audio_init(&au, "127.0.0.1", 57121u, false);
    au.enabled = true; /* dry-run packet counter without opening a UDP socket */
    wh->audio_event_count = 0;
    wh->audio_events[wh->audio_event_count++] = (audio_event_t){
        .wx = 40.5f, .wy = 20.5f, .kind = AUDIO_EVT_FIRE, .subtype = 0u, .flag = 0u, .intensity = 200u
    };
    iso_vec2_t ecam = iso_world_to_screen(40.5f, 20.5f);
    osc_audio_emit_events_for(&au, wh, ecam.x, ecam.y, 1.5f, 1280.0f, 720.0f, 10.0, 1u);
    ASSERT_EQ_INT((int)au.packets_sent, 1);

    /* Hidden West fire must NOT emit audio for East POV */
    wh->audio_event_count = 0;
    wh->audio_events[wh->audio_event_count++] = (audio_event_t){
        .wx = 5.5f, .wy = 20.5f, .kind = AUDIO_EVT_FIRE, .subtype = 0u, .flag = 0u, .intensity = 200u
    };
    iso_vec2_t wcam = iso_world_to_screen(5.5f, 20.5f);
    osc_audio_emit_events_for(&au, wh, wcam.x, wcam.y, 1.5f, 1280.0f, 720.0f, 12.0, 1u);
    ASSERT_EQ_INT((int)au.packets_sent, 1);

    /* Friendly East airstrike (subtype == 1u) emits even over unexplored tiles for East POV */
    wh->audio_event_count = 0;
    wh->audio_events[wh->audio_event_count++] = (audio_event_t){
        .wx = 5.5f, .wy = 20.5f, .kind = AUDIO_EVT_AIR, .subtype = 1u, .flag = 0u, .intensity = 240u
    };
    osc_audio_emit_events_for(&au, wh, wcam.x, wcam.y, 1.5f, 1280.0f, 720.0f, 14.0, 1u);
    ASSERT_EQ_INT((int)au.packets_sent, 2);
    osc_audio_shutdown(&au);

    /* 3. Important #4: pvp_mode supply truck & medic autonomy ignores u->selected */
    map_init(mh, 48, 32, TERRAIN_GRASS);
    astar_ctx_init(ah);
    path_queue_init(qh);
    units_init(wh);
    wh->pvp_mode = true;
    wh->ai_enabled = false;
    int sup = units_spawn(wh, mh, UNIT_SUPPLY,  0u, 10.5f, 10.5f);
    int tk  = units_spawn(wh, mh, UNIT_TANK,    0u, 17.5f, 10.5f);
    int med = units_spawn(wh, mh, UNIT_MEDIC,   0u, 10.5f, 20.5f);
    int wnd = units_spawn(wh, mh, UNIT_SOLDIER, 0u, 16.5f, 20.5f);
    ASSERT_TRUE(sup >= 0 && tk >= 0 && med >= 0 && wnd >= 0);
    wh->units[sup].selected = true;
    wh->units[med].selected = true;
    wh->units[tk].ammo = 0u;
    wh->units[wnd].hp = 30.0f;
    wh->units[wnd].retreat_override_cd = 10.0f;
    for (int t = 0; t < 10; t++) units_tick(wh, mh, ah, qh, UNIT_FIXED_DT);
    ASSERT_TRUE(wh->units[sup].state == UNIT_STATE_MOVING || wh->units[sup].path_pending);
    ASSERT_TRUE(wh->units[med].state == UNIT_STATE_MOVING || wh->units[med].path_pending);

    /* 4. Live loopback match for Critical #1 wire NaN, Important #2/#3/#5/#6/#7/#8 */
    net_init(nh);
    net_init(nc);
    net_init(rogue);
    uint16_t port = 27585u;
    bool bound = false;
    for (int tries = 0; tries < 8 && !bound; tries++) {
        bound = net_host_start(nh, (uint16_t)(port + tries), "HOST_REV", 0, true);
        if (bound) port = (uint16_t)(port + tries);
    }
    ASSERT_TRUE(bound);
    nh->send_beacons = false;
    ASSERT_TRUE(net_client_connect(nc, "127.0.0.1", port, "CLI_REV"));
    for (int i = 0; i < 60 && (nh->state != NET_STATE_LOBBY || nc->state != NET_STATE_LOBBY || !nh->lobby.client_connected); i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(nh->lobby.client_connected && nc->state == NET_STATE_LOBBY);

    /* Byte-by-byte partial TCP frame delivery */
    uint8_t chat_raw[5 + 2 + 4] = { 6u, 0u, 0u, 0u, (uint8_t)NET_MSG_CHAT, 1u, 4u, 'P', 'I', 'N', 'G' };
    for (size_t b = 0; b < sizeof(chat_raw); b++) {
        ASSERT_TRUE(net_send_raw_for_test(nc, &chat_raw[b], 1u));
        net_lobby_poll(nh, 0.01f);
        test_sleep_ms(2);
    }
    for (int i = 0; i < 20 && nh->chat_count == 0; i++) {
        net_lobby_poll(nh, 0.01f);
        test_sleep_ms(2);
    }
    ASSERT_EQ_INT(nh->chat_count, 1);
    ASSERT_EQ_INT(strcmp(nh->chat_log[0].text, "PING"), 0);

    campaign_new(ch);
    campaign_start_pvp_mission(ch, 0, 7777u, true, mh, wh, ah, qh);
    ASSERT_TRUE(net_host_start_match(nh, mh, ch, wh));
    net_reset_match_baselines(nh, mh, wh);
    uint32_t tick = 0u;
    for (int i = 0; i < 80 && nc->state != NET_STATE_IN_MATCH; i++) {
        net_host_step(nh, mh, wh, ch, ah, qh, 0.05f, tick);
        net_client_step(nc, mc, wc, cc, 0.05f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(nc->state, NET_STATE_IN_MATCH);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);

    /* Wire NaN airstrike + malformed NET_MSG_CMD payloads */
    float req_before = ch->econ[1].req;
    net_cmd_t bad_air;
    memset(&bad_air, 0, sizeof(bad_air));
    bad_air.kind = NET_CMD_AIRSTRIKE;
    bad_air.faction = 1u;
    bad_air.fx = (float)NAN;
    bad_air.fy = 20.0f;
    ASSERT_TRUE(net_send_command(nc, &bad_air));

    /* Raw malformed CMD with unit_count = 300 (> NET_MAX_CMD_UNITS) */
    uint8_t bad_cmd_payload[16];
    memset(bad_cmd_payload, 0, sizeof(bad_cmd_payload));
    bad_cmd_payload[0] = (uint8_t)NET_CMD_MOVE;
    bad_cmd_payload[1] = 1u;
    bad_cmd_payload[14] = 0x2Cu; bad_cmd_payload[15] = 0x01u; /* 300 */
    ASSERT_TRUE(net_send_frame(nc, NET_MSG_CMD, bad_cmd_payload, 16u));

    /* Out-of-range unit ID and invalid bldg/kind */
    net_cmd_t bad_ids;
    memset(&bad_ids, 0, sizeof(bad_ids));
    bad_ids.kind = NET_CMD_BLDG_INTERACT;
    bad_ids.faction = 1u;
    bad_ids.arg0 = 999;
    bad_ids.unit_count = 1u;
    bad_ids.unit_ids[0] = MAX_UNITS + 50;
    ASSERT_TRUE(net_send_command(nc, &bad_ids));

    net_cmd_t bad_prod;
    memset(&bad_prod, 0, sizeof(bad_prod));
    bad_prod.kind = NET_CMD_PRODUCE;
    bad_prod.faction = 1u;
    bad_prod.arg0 = 99;
    ASSERT_TRUE(net_send_command(nc, &bad_prod));

    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    ASSERT_NEAR(ch->econ[1].req, req_before, 5.0);
    ASSERT_NEAR(wh->air_cd[1], 0.0f, 0.01);
    for (int i = 0; i < MAX_AIRSTRIKES; i++) ASSERT_TRUE(!wh->airstrikes[i].active);

    /* Important #5: Remote NET_CMD_BLDG_INTERACT must NOT overwrite Host move marker */
    int c_sol = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (wh->units[i].active && wh->units[i].faction == 1u && wh->units[i].kind == UNIT_SOLDIER) {
            c_sol = i;
            break;
        }
    }
    ASSERT_TRUE(c_sol >= 0);
    wh->move_marker_timer = 0.0f;
    net_cmd_t bcmd;
    memset(&bcmd, 0, sizeof(bcmd));
    bcmd.kind = NET_CMD_BLDG_INTERACT;
    bcmd.faction = 1u;
    bcmd.arg0 = ch->econ[1].barracks_bldg_id;
    bcmd.unit_count = 1u;
    bcmd.unit_ids[0] = (uint16_t)c_sol;
    ASSERT_TRUE(net_send_command(nc, &bcmd));
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    ASSERT_NEAR(wh->move_marker_timer, 0.0f, 0.001);

    /* Important #6: Visible crater + unexplored crater & scrap sync via visual_gen */
    int vtx = (int)floorf(wh->units[c_sol].x);
    int vty = (int)floorf(wh->units[c_sol].y);
    /* Find an open grass/road tile visible to client */
    int cr_x = -1, cr_y = -1;
    for (int dy = -3; dy <= 3 && cr_x < 0; dy++) {
        for (int dx = -3; dx <= 3 && cr_x < 0; dx++) {
            int tx = vtx + dx, ty = vty + dy;
            if (!map_in_bounds(mh, tx, ty)) continue;
            int idx = ty * mh->w + tx;
            if (mh->bldg_at[idx] < 0 && mh->prop_kind[idx] == PROP_NONE &&
                (mh->terrain[idx] == TERRAIN_GRASS || mh->terrain[idx] == TERRAIN_ROAD) &&
                units_tile_fog(wh, 1u, tx, ty) == FOG_VISIBLE) {
                cr_x = tx; cr_y = ty;
            }
        }
    }
    ASSERT_TRUE(cr_x >= 0);
    map_create_crater(mh, cr_x, cr_y);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    ASSERT_EQ_INT(mc->prop_kind[cr_y * mc->w + cr_x], PROP_CRATER);

    /* Unexplored crater + scrap stays hidden until explored, then syncs cleanly */
    int ux = -1, uy = -1;
    for (int ty = 10; ty < mh->h - 10 && ux < 0; ty++) {
        for (int tx = 10; tx < mh->w / 2 && ux < 0; tx++) {
            int idx = ty * mh->w + tx;
            if (mh->bldg_at[idx] < 0 && mh->prop_kind[idx] == PROP_NONE &&
                mh->terrain[idx] == TERRAIN_GRASS &&
                units_tile_fog(wh, 1u, tx, ty) == FOG_UNEXPLORED &&
                units_tile_fog(wh, 1u, tx + 1, ty) == FOG_UNEXPLORED &&
                mh->bldg_at[idx + 1] < 0 && mh->prop_kind[idx + 1] == PROP_NONE &&
                mh->terrain[idx + 1] == TERRAIN_GRASS) {
                ux = tx; uy = ty;
            }
        }
    }
    ASSERT_TRUE(ux >= 0);
    map_create_crater(mh, ux, uy);
    map_add_scrap(mh, ux + 1, uy, 40);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    ASSERT_TRUE(mc->prop_kind[uy * mc->w + ux] != PROP_CRATER);
    ASSERT_EQ_INT(mc->scrap[uy * mc->w + (ux + 1)], 0);

    /* Move scout to explore (ux, uy) -> client immediately learns crater & scrap */
    wh->units[c_sol].hp = wh->units[c_sol].hp_max = 5000.0f;
    wh->units[c_sol].x = (float)ux + 0.5f;
    wh->units[c_sol].y = (float)uy + 0.5f;
    units_update_fog(wh, mh);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    ASSERT_EQ_INT(mc->prop_kind[uy * mc->w + ux], PROP_CRATER);
    ASSERT_EQ_INT(mc->scrap[uy * mc->w + (ux + 1)], 40);

    /* Important #8: E-TFAC frozen HP & zero occ_count outside FOG_VISIBLE */
    int h_tfac = ch->econ[0].tank_factory_bldg_id;
    ASSERT_TRUE(h_tfac >= 0);
    wh->units[c_sol].x = (float)mh->buildings[h_tfac].tx + 3.0f;
    wh->units[c_sol].y = (float)mh->buildings[h_tfac].ty + 1.0f;
    units_update_fog(wh, mh);
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    float tfac_hp_seen = mc->buildings[h_tfac].hp;
    ASSERT_NEAR(tfac_hp_seen, mh->buildings[h_tfac].hp, 1.5);

    /* Retreat scout so E-TFAC drops to FOG_EXPLORED, damage E-TFAC & fake garrison */
    wh->units[c_sol].x = (float)mh->buildings[ch->econ[1].hq_bldg_id].tx;
    wh->units[c_sol].y = (float)mh->buildings[ch->econ[1].hq_bldg_id].ty;
    units_update_fog(wh, mh);
    ASSERT_EQ_INT(units_bldg_fog(wh, 1u, &mh->buildings[h_tfac]), FOG_EXPLORED);
    (void)map_damage_building(mh, h_tfac, 180.0f);
    mh->buildings[h_tfac].occupant_count = 2u;
    mh->buildings[h_tfac].occupant_faction = 0u;
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 3);
    ASSERT_NEAR(mc->buildings[h_tfac].hp, tfac_hp_seen, 1.5);
    ASSERT_EQ_INT(mc->buildings[h_tfac].occupant_count, 0);

    /* Important #7: >128 unit path previews all transmit across frames + backpressure gate */
    int extra_ids[140];
    int extra_n = 0;
    for (int i = 0; i < MAX_UNITS && extra_n < 140; i++) {
        if (wh->units[i].active && wh->units[i].faction == 1u) {
            extra_ids[extra_n++] = i;
        }
    }
    while (extra_n < 140) {
        int id = units_spawn(wh, mh, UNIT_SOLDIER, 1u,
                             (float)mh->buildings[ch->econ[1].hq_bldg_id].tx - 2.0f,
                             (float)mh->buildings[ch->econ[1].hq_bldg_id].ty + (float)(extra_n % 8));
        ASSERT_TRUE(id >= 0);
        extra_ids[extra_n++] = id;
    }
    for (int k = 0; k < 140; k++) {
        unit_t* u = &wh->units[extra_ids[k]];
        u->state = UNIT_STATE_MOVING;
        u->goal_tx = 50; u->goal_ty = 50;
        u->wp_count = 2u; u->wp_idx = 0u;
        u->wps[0] = (astar_wp_t){ u->x, u->y };
        u->wps[1] = (astar_wp_t){ 50.5f, 50.5f };
    }
    /* First pump sends batch 1 (<=128); second pump MUST send remaining >=12 paths */
    mp_pump_pair(nh, mh, wh, ch, ah, qh, nc, mc, wc, cc, &tick, 4);
    int paths_on_client = 0;
    for (int k = 0; k < 140; k++) {
        if (wc->units[extra_ids[k]].wp_count > 0u) paths_on_client++;
    }
    ASSERT_EQ_INT(paths_on_client, 140);

    /* Backpressure check: fill real OS TCP buffer with valid no-op PONG frames until send_len > NET_BACKPRESSURE_LIMIT */
    uint8_t pad_pong[16384];
    memset(pad_pong, 0, sizeof(pad_pong));
    for (int f = 0; f < 64 && nh->send_len <= NET_BACKPRESSURE_LIMIT; f++) {
        (void)net_send_frame(nh, NET_MSG_PONG, pad_pong, (uint32_t)sizeof(pad_pong));
    }
    if (nh->send_len > NET_BACKPRESSURE_LIMIT) {
        uint32_t slen_bp = nh->send_len;
        wh->units[extra_ids[0]].goal_tx = 52;
        nh->snap_accum = 0.05f;
        net_host_step(nh, mh, wh, ch, ah, qh, 0.05f, ++tick);
        /* Neither unit paths nor snapshots may grow send_buf while backpressured */
        ASSERT_TRUE(nh->send_len <= slen_bp);
    }
    /* Drain buffered PONG frames cleanly on client */
    for (int i = 0; i < 120 && (nh->send_len > 0u || nc->recv_len > 0u); i++) {
        net_flush(nh);
        net_client_step(nc, mc, wc, cc, 0.005f);
        test_sleep_ms(1);
    }
    ASSERT_EQ_INT((int)nh->send_len, 0);

    /* Important #2: Host sends MATCH_END(winner=1) then disconnects (BYE + EOF) -> Client preserves WIN! */
    ASSERT_TRUE(net_host_send_match_end(nh, 1u, NET_END_HQ_DESTROYED, ch));
    for (int i = 0; i < 40 && nc->state != NET_STATE_RESULT; i++) {
        net_flush(nh);
        net_client_step(nc, mc, wc, cc, 0.05f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(nc->state, NET_STATE_RESULT);
    ASSERT_EQ_INT(nc->winner_faction, 1);

    /* Important #3: While Host is in RESULT, Client leaves -> Host STAYS in RESULT & rejects rogue joiner */
    net_disconnect(nc, "CLIENT LEFT RESULT");
    for (int i = 0; i < 30 && nh->lobby.client_connected; i++) {
        net_lobby_poll(nh, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(!nh->lobby.client_connected);
    ASSERT_EQ_INT(nh->state, NET_STATE_RESULT);
    ASSERT_TRUE(net_client_connect(rogue, "127.0.0.1", port, "ROGUE"));
    for (int i = 0; i < 40 && rogue->state != NET_STATE_DISCONNECTED; i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(rogue, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(rogue->state, NET_STATE_DISCONNECTED);
    ASSERT_EQ_INT(nh->state, NET_STATE_RESULT);
    ASSERT_TRUE(!nh->lobby.client_connected);

    /* Important #2b: Host sends MATCH_END(winner=1) + BYE -> Client stays RESULT with winner==1 */
    ASSERT_TRUE(net_host_return_to_lobby(nh));
    ASSERT_TRUE(net_client_connect(nc, "127.0.0.1", port, "CLI_REV2"));
    for (int i = 0; i < 60 && (nc->state != NET_STATE_LOBBY || !nh->lobby.client_connected); i++) {
        net_lobby_poll(nh, 0.02f);
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_TRUE(nh->lobby.client_connected);
    ASSERT_TRUE(net_host_send_match_end(nh, 1u, NET_END_HOST_QUIT, ch));
    net_disconnect(nh, "HOST LEFT");
    for (int i = 0; i < 40 && nc->peer_sock >= 0; i++) {
        net_client_step(nc, mc, wc, cc, 0.02f);
        test_sleep_ms(4);
    }
    ASSERT_EQ_INT(nc->state, NET_STATE_RESULT);
    ASSERT_EQ_INT(nc->winner_faction, 1);
    ASSERT_EQ_INT(nc->end_reason, NET_END_HOST_QUIT);

    net_shutdown(rogue);
    net_shutdown(nc);
    net_shutdown(nh);
    free(rogue); free(nc); free(nh); free(cc); free(ch); free(wc); free(wh); free(qh); free(ah); free(mc); free(mh);
}
#endif

#ifdef BENCH_MODE
static double now_us(void) {
#ifdef _WIN32
    static LARGE_INTEGER freq = { 0 };
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    return (freq.QuadPart > 0) ? ((double)now.QuadPart * 1e6 / (double)freq.QuadPart) : 0.0;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
#endif
}

static int cmp_double(const void* a, const void* b) {
    double da = *(const double*)a, db = *(const double*)b;
    return (da > db) - (da < db);
}

static void run_benchmarks(void) {
    map_t* m = calloc(1, sizeof(map_t));
    astar_ctx_t* astar = calloc(1, sizeof(astar_ctx_t));
    path_queue_t* q = calloc(1, sizeof(path_queue_t));
    unit_world_t* w = calloc(1, sizeof(unit_world_t));
    astar_wp_t wps[ASTAR_MAX_WAYPOINTS];

    const int sizes[2] = { 128, 256 };
    for (int si = 0; si < 2; si++) {
        int sz = sizes[si];
        map_generate_demo(m, sz, sz, 42u);
        astar_ctx_init(astar);
        double times[200];
        uint32_t rng = 99991u;
        uint64_t total_exp = 0;
        for (int i = 0; i < 200; i++) {
            rng = rng * 1664525u + 1013904223u; int sx = (int)(rng % (uint32_t)sz);
            rng = rng * 1664525u + 1013904223u; int sy = (int)(rng % (uint32_t)sz);
            rng = rng * 1664525u + 1013904223u; int gx = (int)(rng % (uint32_t)sz);
            rng = rng * 1664525u + 1013904223u; int gy = (int)(rng % (uint32_t)sz);
            double t0 = now_us();
            astar_result_t r = astar_find_path(astar, m, sx, sy, gx, gy, ASTAR_MODE_PARTIAL, true, wps, ASTAR_MAX_WAYPOINTS);
            times[i] = now_us() - t0;
            total_exp += r.expansions;
        }
        qsort(times, 200, sizeof(double), cmp_double);
        double sum = 0.0;
        for (int i = 0; i < 200; i++) sum += times[i];
        printf("BENCH A* %dx%d (200 queries): avg=%.1f us, p50=%.1f us, p99=%.1f us, avg_exp=%.0f\n",
               sz, sz, sum / 200.0, times[100], times[198], (double)total_exp / 200.0);
    }

    map_generate_demo(m, 128, 128, 42u);
    const int counts[2] = { 500, 1000 };
    for (int ci = 0; ci < 2; ci++) {
        astar_ctx_init(astar);
        path_queue_init(q);
        units_init(w);
        units_spawn_demo_army(w, m, counts[ci], 777u);
        units_order_all_cross_map(w, m, astar, q);
        double t0 = now_us();
        for (int t = 0; t < 120; t++) units_tick(w, m, astar, q, UNIT_FIXED_DT);
        double elapsed_ms = (now_us() - t0) * 1e-3;
        printf("BENCH SIM %d units (120 ticks incl. budgeted A*): avg=%.3f ms/tick\n",
               counts[ci], elapsed_ms / 120.0);
    }

    free(w); free(q); free(astar); free(m);
}
#endif

static void test_synth_ring_weather_reverb_and_rates(void) {
    synth_audio_t* s = (synth_audio_t*)calloc(1, sizeof(*s));
    ASSERT_TRUE(s != NULL);
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);

    /* 1. SPSC ring overflow & wrap-around across 4 full 256-slot cycles */
    synth_cmd_t wcmd = { .kind = SYNTH_CMD_WEATHER, .a = 0, .b = 0, .pan = 0.0f, .amp = 0.18f };
    int ok_count = 0, fail_count = 0;
    for (int i = 0; i < 1000; i++) {
        if (synth_audio_push(s, &wcmd)) ok_count++;
        else fail_count++;
    }
    ASSERT_EQ_INT(ok_count, 256);
    ASSERT_EQ_INT(fail_count, 744);
    ASSERT_EQ_INT(synth_audio_dropped_cmds(s), 744u);

    float buf[1024 * 4];
    synth_audio_render(s, buf, 64, 2);
    for (int cyc = 0; cyc < 4; cyc++) {
        for (int i = 0; i < 200; i++) {
            ASSERT_TRUE(synth_audio_push(s, &wcmd));
        }
        synth_audio_render(s, buf, 64, 2);
    }
    ASSERT_EQ_INT(synth_audio_dropped_cmds(s), 744u);

    /* 2. Weather bed clear vs storm RMS progression */
    synth_cmd_t w_clear = { .kind = SYNTH_CMD_WEATHER, .a = WEATHER_CLEAR, .b = 0, .pan = 0.0f, .amp = 0.18f };
    ASSERT_TRUE(synth_audio_push(s, &w_clear));
    double clear_sq = 0.0;
    int clear_n = 0;
    float clear_peak = 0.0f;
    for (int blk = 0; blk < 94; blk++) {
        synth_audio_render(s, buf, 1024, 2);
        for (int i = 0; i < 1024 * 2; i++) {
            ASSERT_TRUE(isfinite(buf[i]));
            float a = fabsf(buf[i]);
            if (a > clear_peak) clear_peak = a;
            if (blk >= 82) {
                clear_sq += (double)buf[i] * (double)buf[i];
                clear_n++;
            }
        }
    }
    double rms_clear = sqrt(clear_sq / (double)clear_n);
    ASSERT_TRUE(rms_clear > 0.002);
    ASSERT_TRUE(clear_peak <= 0.95f);

    synth_cmd_t w_storm = { .kind = SYNTH_CMD_WEATHER, .a = WEATHER_STORM, .b = 0, .pan = 0.0f, .amp = 1.0f };
    ASSERT_TRUE(synth_audio_push(s, &w_storm));
    double storm_sq = 0.0;
    int storm_n = 0;
    float storm_peak = 0.0f;
    for (int blk = 0; blk < 94; blk++) {
        synth_audio_render(s, buf, 1024, 2);
        for (int i = 0; i < 1024 * 2; i++) {
            ASSERT_TRUE(isfinite(buf[i]));
            float a = fabsf(buf[i]);
            if (a > storm_peak) storm_peak = a;
            if (blk >= 82) {
                storm_sq += (double)buf[i] * (double)buf[i];
                storm_n++;
            }
        }
    }
    double rms_storm = sqrt(storm_sq / (double)storm_n);
    ASSERT_TRUE(rms_storm > rms_clear * 2.5);
    ASSERT_TRUE(storm_peak <= 0.95f);

    /* 3. Smooth mute ramp -> exact 0.0f silence within 100ms, no click jump */
    float prev_l = buf[1024 * 2 - 2];
    float prev_r = buf[1024 * 2 - 1];
    synth_audio_set_enabled(s, false);
    float max_jump = 0.0f;
    float mute_buf[4800 * 2];
    synth_audio_render(s, mute_buf, 4800, 2);
    for (int f = 0; f < 4800; f++) {
        float l = mute_buf[f * 2 + 0];
        float r = mute_buf[f * 2 + 1];
        ASSERT_TRUE(isfinite(l) && isfinite(r));
        float jl = fabsf(l - prev_l);
        float jr = fabsf(r - prev_r);
        if (jl > max_jump) max_jump = jl;
        if (jr > max_jump) max_jump = jr;
        prev_l = l;
        prev_r = r;
    }
    ASSERT_TRUE(max_jump < 0.35f);
    for (int i = (4800 - 1024) * 2; i < 4800 * 2; i++) {
        ASSERT_TRUE(mute_buf[i] == 0.0f);
    }

    /* 4. Review Focus #1: NaN/Inf/OOB command sanitization */
    synth_audio_set_enabled(s, true);
    synth_cmd_t bad_cmds[7] = {
        { .kind = SYNTH_CMD_WEATHER, .a = -99, .b = -50, .pan = (float)NAN, .amp = (float)INFINITY },
        { .kind = SYNTH_CMD_WEATHER, .a = 127, .b = 0,   .pan = -(float)INFINITY, .amp = -5.0f },
        { .kind = SYNTH_CMD_FIRE,    .a = 127, .b = -1,  .pan = (float)NAN, .amp = (float)NAN },
        { .kind = SYNTH_CMD_STEP,    .a = -50, .b = 100, .pan = 999.0f,     .amp = 999.0f },
        { .kind = SYNTH_CMD_HIT,     .a = -1,  .b = 99,  .pan = -999.0f,    .amp = (float)INFINITY },
        { .kind = SYNTH_CMD_RELOAD,  .a = 99,  .b = -5,  .pan = 0.0f,       .amp = 1.0f },
        { .kind = 250u,              .a = 0,   .b = 0,   .pan = 0.0f,       .amp = 1.0f }
    };
    for (int i = 0; i < 7; i++) ASSERT_TRUE(synth_audio_push(s, &bad_cmds[i]));
    float check_buf[2048 * 2];
    synth_audio_render(s, check_buf, 2048, 2);
    for (int i = 0; i < 2048 * 2; i++) {
        ASSERT_TRUE(isfinite(check_buf[i]) && fabsf(check_buf[i]) <= 0.95f);
    }

    /* 5. Review Focus #2: odd frame counts, channels 1/2/4, sample rates 44100/48000/96000 */
    synth_audio_render(s, buf, 0, 2);
    ASSERT_TRUE(synth_audio_push(s, &w_storm));
    static const int k_odd_frames[4] = { 1, 7, 137, 1024 };
    static const int k_chans[3] = { 1, 2, 4 };
    for (int ci = 0; ci < 3; ci++) {
        int ch = k_chans[ci];
        for (int fi = 0; fi < 4; fi++) {
            int nf = k_odd_frames[fi];
            memset(buf, 0x5A, sizeof(buf));
            synth_audio_render(s, buf, nf, ch);
            for (int f = 0; f < nf; f++) {
                for (int c = 0; c < ch; c++) {
                    float v = buf[f * ch + c];
                    ASSERT_TRUE(isfinite(v) && fabsf(v) <= 0.95f);
                    if (c >= 2) ASSERT_TRUE(v == 0.0f);
                }
            }
        }
    }
    static const int k_rates[3] = { 44100, 96000, 48000 };
    for (int ri = 0; ri < 3; ri++) {
        synth_audio_set_sample_rate(s, k_rates[ri]);
        synth_audio_render(s, check_buf, 2048, 2);
        for (int i = 0; i < 2048 * 2; i++) {
            ASSERT_TRUE(isfinite(check_buf[i]) && fabsf(check_buf[i]) <= 0.95f);
        }
    }

    free(s);
}

static void synth_verify_single_sound(synth_audio_t* s, const synth_cmd_t* cmd, int max_blocks) {
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    synth_cmd_t quiet_w = { .kind = SYNTH_CMD_WEATHER, .a = 0, .b = 0, .pan = 0.0f, .amp = 0.0f };
    ASSERT_TRUE(synth_audio_push(s, &quiet_w));
    float buf[1024 * 2];
    /* Warm up 10ms master enable ramp with silent weather bed */
    synth_audio_render(s, buf, 1024, 2);

    ASSERT_TRUE(synth_audio_push(s, cmd));
    float peak = 0.0f;
    bool saw_active = false;
    int blk = 0;
    for (; blk < max_blocks; blk++) {
        synth_audio_render(s, buf, 1024, 2);
        for (int i = 0; i < 1024 * 2; i++) {
            ASSERT_TRUE(isfinite(buf[i]));
            float a = fabsf(buf[i]);
            if (a > peak) peak = a;
        }
        int av = synth_audio_active_voices(s);
        if (av > 0) saw_active = true;
        if (blk >= 1 && av == 0) break;
    }
    ASSERT_TRUE(saw_active || peak > 0.005f);
    ASSERT_TRUE(peak >= 0.005f);
    ASSERT_TRUE(peak <= 0.95f);
    ASSERT_EQ_INT(synth_audio_active_voices(s), 0);
}

static void test_synth_all_voices_panning_doppler_and_stealing(void) {
    static synth_audio_t s_inst;
    synth_audio_t* s = &s_inst;

    /* 1. All 10 event classes / 24+ distinct sounds render finite non-silent audio & auto-release */
    for (int t = 0; t <= 9; t++) {
        synth_cmd_t c = { .kind = SYNTH_CMD_STEP, .a = (int8_t)t, .b = 0, .pan = 0.0f, .amp = 0.8f };
        synth_verify_single_sound(s, &c, 20);
    }
    {
        synth_cmd_t c = { .kind = SYNTH_CMD_STEP, .a = 2, .b = 1, .pan = 0.0f, .amp = 0.8f };
        synth_verify_single_sound(s, &c, 20);
    }
    for (int wk = 0; wk <= 9; wk++) {
        synth_cmd_t c = { .kind = SYNTH_CMD_FIRE, .a = (int8_t)wk, .b = 0, .pan = 0.0f, .amp = 0.85f };
        synth_verify_single_sound(s, &c, 70);
    }
    {
        static const int8_t hits[6][2] = { {0,0}, {0,1}, {1,0}, {1,1}, {1,2}, {2,0} };
        for (int i = 0; i < 6; i++) {
            synth_cmd_t c = { .kind = SYNTH_CMD_HIT, .a = hits[i][0], .b = hits[i][1], .pan = 0.0f, .amp = 0.85f };
            synth_verify_single_sound(s, &c, 60);
        }
    }
    {
        static const int8_t psychs[4][2] = { {0,0}, {1,0}, {2,0}, {2,1} };
        for (int i = 0; i < 4; i++) {
            synth_cmd_t c = { .kind = SYNTH_CMD_PSYCH, .a = psychs[i][0], .b = psychs[i][1], .pan = 0.0f, .amp = 0.85f };
            synth_verify_single_sound(s, &c, 35);
        }
    }
    {
        synth_cmd_t c = { .kind = SYNTH_CMD_COLLAPSE, .a = 0, .b = 0, .pan = 0.0f, .amp = 0.85f };
        synth_verify_single_sound(s, &c, 85);
    }
    {
        /* Thunder via WEATHER b=1 with amp=0.0f bed */
        synth_cmd_t c = { .kind = SYNTH_CMD_WEATHER, .a = 3, .b = 1, .pan = 0.0f, .amp = 0.0f };
        synth_verify_single_sound(s, &c, 165);
    }
    for (int wk = 0; wk <= 9; wk++) {
        synth_cmd_t c = { .kind = SYNTH_CMD_RELOAD, .a = (int8_t)wk, .b = 0, .pan = 0.0f, .amp = 0.85f };
        synth_verify_single_sound(s, &c, 35);
    }
    {
        synth_cmd_t c = { .kind = SYNTH_CMD_RELOAD, .a = 0, .b = 1, .pan = 0.0f, .amp = 0.85f };
        synth_verify_single_sound(s, &c, 25);
    }
    {
        static const int8_t imps[4][2] = { {0,0}, {1,0}, {2,0}, {2,1} };
        for (int i = 0; i < 4; i++) {
            synth_cmd_t c = { .kind = SYNTH_CMD_IMPACT, .a = imps[i][0], .b = imps[i][1], .pan = 0.0f, .amp = 0.85f };
            synth_verify_single_sound(s, &c, 55);
        }
    }
    for (int ak = 0; ak <= 3; ak++) {
        synth_cmd_t c = { .kind = SYNTH_CMD_ACTION, .a = (int8_t)ak, .b = 0, .pan = 0.0f, .amp = 0.85f };
        synth_verify_single_sound(s, &c, 25);
    }
    {
        static const int8_t airs[3][2] = { {0,0}, {0,1}, {1,1} };
        for (int i = 0; i < 3; i++) {
            synth_cmd_t c = { .kind = SYNTH_CMD_AIR, .a = airs[i][0], .b = airs[i][1], .pan = 0.0f, .amp = 0.85f };
            synth_verify_single_sound(s, &c, 160);
        }
    }

    /* 2. Equal-power stereo panning (pan=-1 -> L>>R, pan=+1 -> R>>L) */
    float buf[1024 * 2];
    for (int side = 0; side < 2; side++) {
        synth_audio_init(s, 48000);
        synth_audio_set_enabled(s, true);
        synth_cmd_t qw = { .kind = SYNTH_CMD_WEATHER, .a = 0, .b = 0, .amp = 0.0f };
        ASSERT_TRUE(synth_audio_push(s, &qw));
        synth_audio_render(s, buf, 1024, 2);

        synth_cmd_t fire = { .kind = SYNTH_CMD_FIRE, .a = 0, .b = 0, .pan = side ? 1.0f : -1.0f, .amp = 0.85f };
        ASSERT_TRUE(synth_audio_push(s, &fire));
        double sq_l = 0.0, sq_r = 0.0;
        for (int blk = 0; blk < 10; blk++) {
            synth_audio_render(s, buf, 1024, 2);
            for (int f = 0; f < 1024; f++) {
                sq_l += (double)buf[f * 2 + 0] * (double)buf[f * 2 + 0];
                sq_r += (double)buf[f * 2 + 1] * (double)buf[f * 2 + 1];
            }
        }
        double rms_l = sqrt(sq_l / (10.0 * 1024.0));
        double rms_r = sqrt(sq_r / (10.0 * 1024.0));
        if (side == 0) {
            ASSERT_TRUE(rms_l > rms_r * 2.0);
        } else {
            ASSERT_TRUE(rms_r > rms_l * 2.0);
        }
    }

    /* 3. Doppler jet flyover stereo sweep: faction=0 L->R, faction=1 R->L */
    for (int fac = 0; fac < 2; fac++) {
        synth_audio_init(s, 48000);
        synth_audio_set_enabled(s, true);
        synth_cmd_t qw = { .kind = SYNTH_CMD_WEATHER, .a = 0, .b = 0, .amp = 0.0f };
        ASSERT_TRUE(synth_audio_push(s, &qw));
        synth_audio_render(s, buf, 1024, 2);

        synth_cmd_t jet = { .kind = SYNTH_CMD_AIR, .a = (int8_t)fac, .b = 1, .pan = 0.0f, .amp = 0.85f };
        ASSERT_TRUE(synth_audio_push(s, &jet));
        double early_l = 0.0, early_r = 0.0, late_l = 0.0, late_r = 0.0;
        int total_frames = 0;
        for (int blk = 0; blk < 115; blk++) {
            synth_audio_render(s, buf, 1024, 2);
            for (int f = 0; f < 1024; f++) {
                float l = buf[f * 2 + 0], r = buf[f * 2 + 1];
                ASSERT_TRUE(isfinite(l) && isfinite(r));
                int idx = total_frames + f;
                if (idx >= 4800 && idx < 28800) { /* 0.10s..0.60s */
                    early_l += (double)l * l;
                    early_r += (double)r * r;
                } else if (idx >= 84000 && idx < 108000) { /* 1.75s..2.25s */
                    late_l += (double)l * l;
                    late_r += (double)r * r;
                }
            }
            total_frames += 1024;
        }
        if (fac == 0) {
            ASSERT_TRUE(early_l > early_r * 1.4);
            ASSERT_TRUE(late_r > late_l * 1.4);
        } else {
            ASSERT_TRUE(early_r > early_l * 1.4);
            ASSERT_TRUE(late_l > late_r * 1.4);
        }
    }

    /* 4. 48-voice saturation & priority stealing */
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    synth_cmd_t qw = { .kind = SYNTH_CMD_WEATHER, .a = 0, .b = 0, .amp = 0.0f };
    ASSERT_TRUE(synth_audio_push(s, &qw));
    synth_audio_render(s, buf, 1024, 2);

    synth_cmd_t step_cmd = { .kind = SYNTH_CMD_STEP, .a = 2, .b = 0, .pan = 0.0f, .amp = 0.5f };
    for (int i = 0; i < 64; i++) ASSERT_TRUE(synth_audio_push(s, &step_cmd));
    synth_cmd_t hcan = { .kind = SYNTH_CMD_FIRE, .a = 8, .b = 0, .pan = 0.0f, .amp = 0.9f };
    ASSERT_TRUE(synth_audio_push(s, &hcan));
    synth_audio_render(s, buf, 64, 2);
    ASSERT_EQ_INT(synth_audio_active_voices(s), SYNTH_MAX_VOICES);
    /* After 0.25s all 0.055s footsteps have released, heavy cannon (0.72s) must still be active */
    for (int blk = 0; blk < 12; blk++) synth_audio_render(s, buf, 1024, 2);
    ASSERT_TRUE(synth_audio_active_voices(s) >= 1);

    /* Fill 48 Hero COLLAPSE voices, push 10 Foley STEPs -> none of the 48 collapses are stolen */
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    ASSERT_TRUE(synth_audio_push(s, &qw));
    synth_audio_render(s, buf, 1024, 2);
    synth_cmd_t col_cmd = { .kind = SYNTH_CMD_COLLAPSE, .a = 0, .b = 0, .pan = 0.0f, .amp = 0.5f };
    for (int i = 0; i < SYNTH_MAX_VOICES; i++) ASSERT_TRUE(synth_audio_push(s, &col_cmd));
    for (int i = 0; i < 10; i++) ASSERT_TRUE(synth_audio_push(s, &step_cmd));
    for (int blk = 0; blk < 14; blk++) synth_audio_render(s, buf, 1024, 2); /* ~0.30s > max step dur */
    ASSERT_EQ_INT(synth_audio_active_voices(s), SYNTH_MAX_VOICES);

    /* 5. Review Focus #3: sustained battlefield burst stress (200 heavy sounds + full storm) */
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    synth_cmd_t storm = { .kind = SYNTH_CMD_WEATHER, .a = WEATHER_STORM, .b = 1, .pan = 0.0f, .amp = 1.0f };
    ASSERT_TRUE(synth_audio_push(s, &storm));
    float max_peak = 0.0f;
    for (int wave = 0; wave < 20; wave++) {
        for (int k = 0; k < 10; k++) {
            synth_cmd_t c = { 0 };
            c.pan = -1.0f + 0.2f * (float)k;
            c.amp = 1.2f;
            if (k < 4) { c.kind = SYNTH_CMD_FIRE; c.a = (int8_t)(k == 0 ? 1 : (k == 1 ? 4 : (k == 2 ? 8 : 9))); }
            else if (k < 6) { c.kind = SYNTH_CMD_COLLAPSE; }
            else if (k < 8) { c.kind = SYNTH_CMD_IMPACT; c.a = 2; c.b = (int8_t)(k & 1); }
            else if (k == 8) { c.kind = SYNTH_CMD_HIT; c.a = 1; c.b = 1; }
            else { c.kind = SYNTH_CMD_WEATHER; c.a = WEATHER_STORM; c.b = 1; c.amp = 1.0f; }
            (void)synth_audio_push(s, &c);
        }
        for (int blk = 0; blk < 4; blk++) {
            synth_audio_render(s, buf, 1024, 2);
            for (int i = 0; i < 1024 * 2; i++) {
                ASSERT_TRUE(isfinite(buf[i]));
                float a = fabsf(buf[i]);
                if (a > max_peak) max_peak = a;
            }
        }
    }
    ASSERT_TRUE(max_peak > 0.20f);
    ASSERT_TRUE(max_peak <= 0.95f);
}

static void test_osc_audio_builtin_dispatch_and_modes(void) {
    /* 1. Review Focus #4: AUDIO_MODE_BUILTIN with synth == NULL falls back safely to MUTE */
    osc_audio_t a;
    osc_audio_init(&a, "127.0.0.1", 57120, false);
    ASSERT_EQ_INT(osc_audio_set_mode(&a, AUDIO_MODE_BUILTIN), AUDIO_MODE_MUTE);
    ASSERT_TRUE(!a.enabled);
    ASSERT_EQ_INT(a.mode, AUDIO_MODE_MUTE);

    /* 2. Attach synth and verify BUILTIN dispatch honors FOW, spatialization, rate limits */
    static synth_audio_t s_inst;
    synth_audio_t* s = &s_inst;
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    osc_audio_attach_synth(&a, s);
    ASSERT_EQ_INT(osc_audio_set_mode(&a, AUDIO_MODE_BUILTIN), AUDIO_MODE_BUILTIN);
    ASSERT_TRUE(a.enabled);
    ASSERT_EQ_INT(a.mode, AUDIO_MODE_BUILTIN);
    ASSERT_EQ_INT(a.sock_fd, -1);

    /* Must NEVER spawn sclang while in BUILTIN mode */
    ASSERT_TRUE(!osc_audio_launch_sc(&a, "audio/iso_sokol_audio.scd"));

    map_t* m = (map_t*)calloc(1, sizeof(*m));
    unit_world_t* w = (unit_world_t*)calloc(1, sizeof(*w));
    ASSERT_TRUE(m != NULL && w != NULL);
    map_init(m, 64, 64, TERRAIN_GRASS);
    units_init(w);
    w->fog_enabled = true;
    int uid = units_spawn(w, m, UNIT_SOLDIER, 0u, 32.5f, 32.5f);
    ASSERT_TRUE(uid >= 0);
    units_update_fog(w, m);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 32, 32), FOG_VISIBLE);
    ASSERT_EQ_INT(units_tile_fog(w, 0u, 18, 32), FOG_UNEXPLORED);

    iso_vec2_t cam = iso_world_to_screen(32.5f, 32.5f);
    w->audio_event_count = 0;
    /* Visible fire (passes) */
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_FIRE, .subtype = 0u, .flag = 0u, .intensity = 128u
    };
    /* Duplicate rifle fire at same timestamp (throttled) */
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_FIRE, .subtype = 0u, .flag = 0u, .intensity = 128u
    };
    /* Unexplored tile cannon inside viewport (filtered by FOW) */
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 18.5f, .wy = 32.5f, .kind = AUDIO_EVT_FIRE, .subtype = 1u, .flag = 0u, .intensity = 128u
    };
    /* Far offscreen tile (culled by spatialize) */
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 62.5f, .wy = 62.5f, .kind = AUDIO_EVT_STEP, .subtype = TERRAIN_GRASS, .flag = 0u, .intensity = 128u
    };
    /* Weather + thunder (global, passes) */
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_WEATHER, .subtype = WEATHER_STORM, .flag = 1u, .intensity = 128u
    };

    osc_audio_emit_events_for(&a, w, cam.x, cam.y, 1.0f, 1280.0f, 720.0f, 5.0, 0u);
    ASSERT_EQ_INT(a.packets_sent, 0);
    ASSERT_EQ_INT(a.synth_events_sent, 2);
    ASSERT_EQ_INT(a.last_weather_sent_kind, WEATHER_STORM);
    ASSERT_EQ_INT(w->audio_event_count, 0);

    float pcm[2048 * 2];
    synth_audio_render(s, pcm, 2048, 2);
    float peak = 0.0f;
    for (int i = 0; i < 2048 * 2; i++) {
        ASSERT_TRUE(isfinite(pcm[i]));
        float v = fabsf(pcm[i]);
        if (v > peak) peak = v;
    }
    ASSERT_TRUE(peak > 0.01f);
    ASSERT_TRUE(peak <= 0.95f);

    /* Emit remaining event classes in BUILTIN mode */
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_STEP,     .subtype = 2u, .flag = 1u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_HIT,      .subtype = 1u, .flag = 2u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_PSYCH,    .subtype = 2u, .flag = 1u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_COLLAPSE, .subtype = 0u, .flag = 0u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_RELOAD,   .subtype = 1u, .flag = 0u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_IMPACT,   .subtype = 2u, .flag = 1u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_ACTION,   .subtype = 1u, .flag = 0u, .intensity = 128u };
    w->audio_events[w->audio_event_count++] = (audio_event_t){ .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_AIR,      .subtype = 0u, .flag = 1u, .intensity = 128u };
    osc_audio_emit_events_for(&a, w, cam.x, cam.y, 1.0f, 1280.0f, 720.0f, 6.0, 0u);
    ASSERT_EQ_INT(a.synth_events_sent, 10);
    ASSERT_EQ_INT(a.packets_sent, 0);

    /* 3. Switch to MUTE -> clears events without dispatching; launch_sc remains false */
    ASSERT_EQ_INT(osc_audio_set_mode(&a, AUDIO_MODE_MUTE), AUDIO_MODE_MUTE);
    ASSERT_TRUE(!a.enabled);
    ASSERT_TRUE(!osc_audio_launch_sc(&a, "audio/iso_sokol_audio.scd"));
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_FIRE, .subtype = 0u, .flag = 0u, .intensity = 128u
    };
    osc_audio_emit_events_for(&a, w, cam.x, cam.y, 1.0f, 1280.0f, 720.0f, 7.0, 0u);
    ASSERT_EQ_INT(a.synth_events_sent, 10);
    ASSERT_EQ_INT(w->audio_event_count, 0);

    /* Re-enable BUILTIN resets last_weather_sent_kind so weather resync triggers immediately */
    ASSERT_EQ_INT(osc_audio_set_mode(&a, AUDIO_MODE_BUILTIN), AUDIO_MODE_BUILTIN);
    ASSERT_EQ_INT(a.last_weather_sent_kind, -1);

    /* 4. Legacy dry-run OSC compatibility (a.enabled = true with mode == AUDIO_MODE_MUTE & sock_fd == -1) */
    osc_audio_t leg;
    osc_audio_init(&leg, "127.0.0.1", 57120, false);
    leg.enabled = true;
    w->audio_events[w->audio_event_count++] = (audio_event_t){
        .wx = 32.5f, .wy = 32.5f, .kind = AUDIO_EVT_FIRE, .subtype = 0u, .flag = 0u, .intensity = 128u
    };
    osc_audio_emit_events_for(&leg, w, cam.x, cam.y, 1.0f, 1280.0f, 720.0f, 8.0, 0u);
    osc_audio_send_weather(&leg, WEATHER_RAIN, 0.65f, 0);
    ASSERT_EQ_INT(leg.packets_sent, 2);
    ASSERT_EQ_INT(leg.synth_events_sent, 0);
    ASSERT_EQ_INT(leg.last_weather_sent_kind, WEATHER_RAIN);

    /* 5. Mode cycling helper */
    ASSERT_EQ_INT(osc_audio_cycle_mode(AUDIO_MODE_BUILTIN), AUDIO_MODE_OSC);
    ASSERT_EQ_INT(osc_audio_cycle_mode(AUDIO_MODE_OSC), AUDIO_MODE_MUTE);
    ASSERT_EQ_INT(osc_audio_cycle_mode(AUDIO_MODE_MUTE), AUDIO_MODE_BUILTIN);

    osc_audio_shutdown(&a);
    osc_audio_shutdown(&leg);
    free(w);
    free(m);
}

static void test_audio_mode_cycle_and_fallback(void) {
    /* Startup (from_user_toggle = false) */
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, false, true,  true),  AUDIO_MODE_BUILTIN);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, false, false, true),  AUDIO_MODE_MUTE);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_OSC,     false, true,  true),  AUDIO_MODE_OSC);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_OSC,     false, true,  false), AUDIO_MODE_MUTE);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_MUTE,    false, true,  true),  AUDIO_MODE_MUTE);

    /* Manual [U] toggle (from_user_toggle = true): anti-deadlock skip to OSC if BUILTIN fails */
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, true,  true,  true),  AUDIO_MODE_BUILTIN);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, true,  false, true),  AUDIO_MODE_OSC);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, true,  false, false), AUDIO_MODE_MUTE);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_OSC,     true,  true,  true),  AUDIO_MODE_OSC);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_OSC,     true,  true,  false), AUDIO_MODE_MUTE);
    ASSERT_EQ_INT(osc_audio_resolve_transition(AUDIO_MODE_MUTE,    true,  true,  true),  AUDIO_MODE_MUTE);
}

static void test_fix_audio_review_findings(void) {
    static synth_audio_t s_inst;
    synth_audio_t* s = &s_inst;
    float buf[1024 * 2];

    /* Important #1: Stale one-shot/thunder commands drained while muted must NOT play on unmute,
       while weather bed target parameters DO still update for when unmuted. */
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    synth_cmd_t qw = { .kind = SYNTH_CMD_WEATHER, .a = WEATHER_CLEAR, .b = 0, .amp = 0.0f };
    ASSERT_TRUE(synth_audio_push(s, &qw));
    synth_audio_render(s, buf, 1024, 2);

    synth_audio_set_enabled(s, false);
    for (int i = 0; i < 6; i++) synth_audio_render(s, buf, 1024, 2); /* fully silenced */

    synth_cmd_t stale_cannon = { .kind = SYNTH_CMD_FIRE, .a = 8, .b = 0, .pan = 0.0f, .amp = 1.0f };
    synth_cmd_t stale_thunder = { .kind = SYNTH_CMD_WEATHER, .a = WEATHER_CLEAR, .b = 1, .pan = 0.0f, .amp = 0.0f };
    ASSERT_TRUE(synth_audio_push(s, &stale_cannon));
    ASSERT_TRUE(synth_audio_push(s, &stale_thunder));
    synth_audio_render(s, buf, 1024, 2); /* drained while muted */

    synth_audio_set_enabled(s, true);
    float peak_after_unmute = 0.0f;
    for (int blk = 0; blk < 4; blk++) {
        synth_audio_render(s, buf, 1024, 2);
        for (int i = 0; i < 1024 * 2; i++) {
            float v = fabsf(buf[i]);
            if (v > peak_after_unmute) peak_after_unmute = v;
        }
    }
    ASSERT_EQ_INT(synth_audio_active_voices(s), 0);
    ASSERT_TRUE(peak_after_unmute == 0.0f);

    /* Weather bed target updated while muted takes effect cleanly once unmuted */
    synth_audio_set_enabled(s, false);
    for (int i = 0; i < 6; i++) synth_audio_render(s, buf, 1024, 2);
    synth_cmd_t storm_bed = { .kind = SYNTH_CMD_WEATHER, .a = WEATHER_STORM, .b = 0, .amp = 1.0f };
    ASSERT_TRUE(synth_audio_push(s, &storm_bed));
    synth_audio_render(s, buf, 1024, 2);
    synth_audio_set_enabled(s, true);
    double sq = 0.0;
    for (int blk = 0; blk < 80; blk++) {
        synth_audio_render(s, buf, 1024, 2);
        if (blk >= 70) {
            for (int i = 0; i < 1024 * 2; i++) sq += (double)buf[i] * (double)buf[i];
        }
    }
    ASSERT_TRUE(sqrt(sq / (10.0 * 1024.0 * 2.0)) > 0.01);

    /* Important #2: Voice stealing must NOT steal freshly triggered or attacking hero voices (e.g. AIR flyover) */
    synth_audio_init(s, 48000);
    synth_audio_set_enabled(s, true);
    ASSERT_TRUE(synth_audio_push(s, &qw));
    synth_audio_render(s, buf, 1024, 2);

    synth_cmd_t can = { .kind = SYNTH_CMD_FIRE, .a = 1, .b = 0, .pan = 0.0f, .amp = 0.85f };
    for (int i = 0; i < 47; i++) ASSERT_TRUE(synth_audio_push(s, &can));
    /* Advance ~0.25s so the 47 cannons decay well below initial amplitude */
    for (int blk = 0; blk < 12; blk++) synth_audio_render(s, buf, 1024, 2);

    /* Trigger 2.35s Doppler jet flyover (0.45s attack, priority 3) + 4 more 0.52s cannons in same batch & mid-attack */
    synth_cmd_t jet = { .kind = SYNTH_CMD_AIR, .a = 0, .b = 1, .pan = 0.0f, .amp = 0.90f };
    ASSERT_TRUE(synth_audio_push(s, &jet));
    ASSERT_TRUE(synth_audio_push(s, &can));
    ASSERT_TRUE(synth_audio_push(s, &can));
    synth_audio_render(s, buf, 1024, 2); /* jet is now ~21ms into its 450ms attack */
    ASSERT_TRUE(synth_audio_push(s, &can));
    ASSERT_TRUE(synth_audio_push(s, &can));

    /* Advance 0.75s: every 0.52s cannon has ended; ONLY the 2.35s jet flyover can remain active */
    for (int blk = 0; blk < 36; blk++) synth_audio_render(s, buf, 1024, 2);
    ASSERT_EQ_INT(synth_audio_active_voices(s), 1);
}

int main(void) {
#ifdef BENCH_MODE
    run_benchmarks();
    return 0;
#else
    RUN_TEST(test_iso_roundtrip_and_bounds);
    RUN_TEST(test_map_terrain_and_depots);
    RUN_TEST(test_astar_optimality_and_weights);
    RUN_TEST(test_astar_no_corner_cutting);
    RUN_TEST(test_astar_unreachable_and_impassable_target);
    RUN_TEST(test_astar_gen_reset_and_wrap);
    RUN_TEST(test_astar_los_smoothing_preserves_cost_and_safety);
    RUN_TEST(test_astar_long_path_truncation);
    RUN_TEST(test_bfs_mixed_slots);
    RUN_TEST(test_path_queue_dedup_and_priority);
    RUN_TEST(test_tactical_attributes_and_speed);
    RUN_TEST(test_faction_depot_and_supply_isolation);
    RUN_TEST(test_unit_downed_cleanup);
    RUN_TEST(test_unit_truncated_path_continuation);
    RUN_TEST(test_live_obstacle_repath_and_pushout);
    RUN_TEST(test_500_unit_simulation_stability);
    RUN_TEST(test_atlas_integrity);
    RUN_TEST(test_fix_requeue_while_pending_not_dropped);
    RUN_TEST(test_fix_routed_no_depot_and_destroyed_depot);
    RUN_TEST(test_fix_supply_truck_full_2_5_radius);
    RUN_TEST(test_fix_diagonal_road_admissible_and_smoothed);
    RUN_TEST(test_fix_segment_repath_rock_corner_clip);
    RUN_TEST(test_los_shoots_over_water_blocked_by_rock);
    RUN_TEST(test_enemy_line_formation_and_return);
    RUN_TEST(test_combat_ranges_ammo_morale_xp_and_casualties);
    RUN_TEST(test_psychology_pinning_death_shock_and_aura);
    RUN_TEST(test_tracks_and_animated_gore_pools);
    RUN_TEST(test_motion_line_fadeout);
    RUN_TEST(test_osc_packet_encoding_and_throttle);
    RUN_TEST(test_fix_audio_event_priority_over_steps);
    RUN_TEST(test_fix_psychology_aura_isolation_and_pinned_cadence);
    RUN_TEST(test_fix_track_orientation_water_and_fx_rings);
    RUN_TEST(test_m3a_terrain_class_astar_and_cover);
    RUN_TEST(test_m3a_forest_props_destruction_and_los);
    RUN_TEST(test_m3a_buildings_stages_collapse_and_passability);
    RUN_TEST(test_m3a_temperature_freeze_mud_and_river);
    RUN_TEST(test_m3a_new_unit_classes_and_ballistics);
    RUN_TEST(test_m3a_garrison_capture_collapse_and_mixed_rmb);
    RUN_TEST(test_m3a_weather_cold_thaw_and_prop_crush);
    RUN_TEST(test_m3a_osc_new_events_and_no_test_spawn);
    RUN_TEST(test_m3a_fix_bldg_friendly_fire_and_capture);
    RUN_TEST(test_m3a_fix_arty_ice_crack_min_range_and_splash);
    RUN_TEST(test_m3a_fix_target_bldg_cancels_pending_path);
    RUN_TEST(test_m3a_fix_osc_shutdown_process_group);
    RUN_TEST(test_m3ap_elevation_astar_cliffs_and_los);
    RUN_TEST(test_m3ap_demo_height_invariants_and_raycast);
    RUN_TEST(test_m3ap_high_ground_combat_and_slopes);
    RUN_TEST(test_m3ap_fix_map_init_continuity_los_and_bldg_range);
    RUN_TEST(test_smooth_terrain_vheight_continuity_and_slopes);
    RUN_TEST(test_terrain_cast_shadows_and_raycast_high_peaks);
    RUN_TEST(test_demo_landscape_detail_props);
    RUN_TEST(test_fix_sculpt_preserves_bridges_and_untouched_banks);
    RUN_TEST(test_fix_non_bridge_road_diagonal_water_c0);
    RUN_TEST(test_fix_sculpt_clamps_slope_no_backfold);
    RUN_TEST(test_fix_demo_large_seed_no_ub);
    RUN_TEST(test_m3app_new_buildings_props_and_debris_cover);
    RUN_TEST(test_m3app_less_panic_prone_and_inplace_cover);
    RUN_TEST(test_m3app_ms_reload_frag_xp_and_collateral_shots);
    RUN_TEST(test_m3app_full_fight_sonification_events);
    RUN_TEST(test_m3app_fix_scrap_double_dip_psych_throttle_and_ai_pinned);
    RUN_TEST(test_m3b1_combined_arms_and_recon_drone);
    RUN_TEST(test_m3b1_fog_of_war_pov_ai_and_airstrikes);
    RUN_TEST(test_m3b1_audio_weapons_and_air);
    RUN_TEST(test_m3b1_fix_drone_fow_audio_scout_armor_autonomy);
    RUN_TEST(test_supply_truck_repairs_vehicles_and_buildings);
    RUN_TEST(test_rookie_vs_veteran_direct_hit_accuracy);
    RUN_TEST(test_veteran_survivability_and_evasion);
    RUN_TEST(test_bldg_hq_placement_combat_bounty_and_atlas);
    RUN_TEST(test_campaign_economy_production_rally_and_scrap);
    RUN_TEST(test_campaign_ai_production_and_honest_fow_hq_spot);
    RUN_TEST(test_campaign_5_missions_victory_defeat_and_veteran_carryover);
    RUN_TEST(test_campaign_save_load_reserve_and_replay_protection);
    RUN_TEST(test_ui_hit_test_bounds_and_disabled);
    RUN_TEST(test_damage_survival_cushion_falloff_and_deprioritization);
    RUN_TEST(test_repair_facilities_auto_retreat_and_manual_override);
    RUN_TEST(test_retreat_unreachable_fallback_and_frontline_safety);
    RUN_TEST(test_fix_retreat_review_findings);
    RUN_TEST(test_barracks_tank_factory_buildings_props_and_repair);
    RUN_TEST(test_barracks_tank_factory_parallel_production_and_lockout);
    RUN_TEST(test_massive_mission_scenes_atlas_trees_and_urban_detail);
    RUN_TEST(test_fix_massive_missions_review_findings);
    RUN_TEST(test_mp_faction_scoped_orders_and_pvp_symmetry);
    RUN_TEST(test_mp_framing_and_map_rle_roundtrip);
    RUN_TEST(test_mp_loopback_lobby_snapshots_and_fow_honesty);
    RUN_TEST(test_fix_mp_review_findings);
    RUN_TEST(test_synth_ring_weather_reverb_and_rates);
    RUN_TEST(test_synth_all_voices_panning_doppler_and_stealing);
    RUN_TEST(test_osc_audio_builtin_dispatch_and_modes);
    RUN_TEST(test_audio_mode_cycle_and_fallback);
    RUN_TEST(test_fix_audio_review_findings);
    printf("Summary: %d run, %d failed\n", g_tests_run, g_tests_failed);
    return g_tests_failed ? 1 : 0;
#endif
}
