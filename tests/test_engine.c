#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iso.h"
#include "map.h"
#include "astar.h"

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

int main(void) {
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
    printf("Summary: %d run, %d failed\n", g_tests_run, g_tests_failed);
    return g_tests_failed ? 1 : 0;
}
