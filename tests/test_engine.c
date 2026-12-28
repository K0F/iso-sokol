#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iso.h"
#include "map.h"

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

int main(void) {
    RUN_TEST(test_iso_roundtrip_and_bounds);
    RUN_TEST(test_map_terrain_and_depots);
    printf("Summary: %d run, %d failed\n", g_tests_run, g_tests_failed);
    return g_tests_failed ? 1 : 0;
}
