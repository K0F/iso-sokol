#include "map.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t k_move_cost[TERRAIN_COUNT] = {
    75u,  /* TERRAIN_ROAD */
    75u,  /* TERRAIN_DEPOT */
    100u, /* TERRAIN_GRASS */
    115u, /* TERRAIN_SAND */
    180u, /* TERRAIN_MUD */
    0u,   /* TERRAIN_WATER */
    0u    /* TERRAIN_ROCK */
};

static const float k_speed_mult[TERRAIN_COUNT] = {
    1.33f, /* TERRAIN_ROAD */
    1.15f, /* TERRAIN_DEPOT */
    1.00f, /* TERRAIN_GRASS */
    0.87f, /* TERRAIN_SAND */
    0.55f, /* TERRAIN_MUD */
    0.00f, /* TERRAIN_WATER */
    0.00f  /* TERRAIN_ROCK */
};

static const float k_supply_mult[TERRAIN_COUNT] = {
    0.75f, /* TERRAIN_ROAD */
    0.00f, /* TERRAIN_DEPOT */
    1.00f, /* TERRAIN_GRASS */
    1.25f, /* TERRAIN_SAND */
    1.70f, /* TERRAIN_MUD */
    0.00f, /* TERRAIN_WATER */
    0.00f  /* TERRAIN_ROCK */
};

uint32_t terrain_move_cost(terrain_t t) {
    if ((unsigned)t >= TERRAIN_COUNT) return 0u;
    return k_move_cost[t];
}

float terrain_speed_mult(terrain_t t) {
    if ((unsigned)t >= TERRAIN_COUNT) return 0.0f;
    return k_speed_mult[t];
}

float terrain_supply_mult(terrain_t t) {
    if ((unsigned)t >= TERRAIN_COUNT) return 0.0f;
    return k_supply_mult[t];
}

bool terrain_is_passable(terrain_t t) {
    return terrain_move_cost(t) > 0u;
}

static uint32_t xorshift32(uint32_t* state) {
    uint32_t x = *state;
    if (x == 0u) x = 2463534242u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

bool map_in_bounds(const map_t* m, int tx, int ty) {
    return tx >= 0 && ty >= 0 && tx < m->w && ty < m->h;
}

terrain_t map_get_terrain(const map_t* m, int tx, int ty) {
    if (!map_in_bounds(m, tx, ty)) return TERRAIN_ROCK;
    return (terrain_t)m->terrain[ty * m->w + tx];
}

bool map_is_passable(const map_t* m, int tx, int ty) {
    return terrain_is_passable(map_get_terrain(m, tx, ty));
}

static void depot_remove_at(map_t* m, int tx, int ty) {
    for (int i = 0; i < m->depot_count; i++) {
        if (m->depots[i].tx == tx && m->depots[i].ty == ty) {
            m->depots[i] = m->depots[m->depot_count - 1];
            m->depot_count--;
            return;
        }
    }
}

static void depot_upsert(map_t* m, int tx, int ty, uint8_t faction) {
    for (int i = 0; i < m->depot_count; i++) {
        if (m->depots[i].tx == tx && m->depots[i].ty == ty) {
            m->depots[i].faction = faction;
            return;
        }
    }
    if (m->depot_count < MAP_MAX_DEPOTS) {
        m->depots[m->depot_count].tx = (int16_t)tx;
        m->depots[m->depot_count].ty = (int16_t)ty;
        m->depots[m->depot_count].faction = faction;
        m->depot_count++;
    }
}

void map_init(map_t* m, int w, int h, terrain_t fill) {
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    if (w > MAP_MAX_W) w = MAP_MAX_W;
    if (h > MAP_MAX_H) h = MAP_MAX_H;
    m->w = w;
    m->h = h;
    m->generation = 1u;
    m->depot_count = 0;
    int n = w * h;
    memset(m->terrain, (uint8_t)fill, (size_t)n);
    uint32_t rng = 0x12345678u;
    for (int i = 0; i < n; i++) {
        m->variant[i] = (uint8_t)(xorshift32(&rng) & 3u);
    }
}

void map_set_terrain(map_t* m, int tx, int ty, terrain_t t) {
    if (!map_in_bounds(m, tx, ty) || (unsigned)t >= TERRAIN_COUNT) return;
    int idx = ty * m->w + tx;
    terrain_t prev = (terrain_t)m->terrain[idx];
    if (prev == t) return;
    m->terrain[idx] = (uint8_t)t;
    if (prev == TERRAIN_DEPOT) {
        depot_remove_at(m, tx, ty);
    }
    if (t == TERRAIN_DEPOT) {
        depot_upsert(m, tx, ty, (uint8_t)DEPOT_FACTION_NEUTRAL);
    }
    m->generation++;
}

void map_add_depot(map_t* m, int tx, int ty, uint8_t faction) {
    if (!map_in_bounds(m, tx, ty)) return;
    int idx = ty * m->w + tx;
    m->terrain[idx] = (uint8_t)TERRAIN_DEPOT;
    depot_upsert(m, tx, ty, faction);
    m->generation++;
}

bool map_find_nearest_depot(const map_t* m, float wx, float wy, uint8_t faction, int* out_tx, int* out_ty) {
    float best_d2 = 1e30f;
    int best_idx = -1;
    for (int i = 0; i < m->depot_count; i++) {
        uint8_t df = m->depots[i].faction;
        if (df != faction && df != (uint8_t)DEPOT_FACTION_NEUTRAL) continue;
        float dx = ((float)m->depots[i].tx + 0.5f) - wx;
        float dy = ((float)m->depots[i].ty + 0.5f) - wy;
        float d2 = dx * dx + dy * dy;
        if (d2 < best_d2) {
            best_d2 = d2;
            best_idx = i;
        }
    }
    if (best_idx < 0) return false;
    if (out_tx) *out_tx = m->depots[best_idx].tx;
    if (out_ty) *out_ty = m->depots[best_idx].ty;
    return true;
}

static void paint_blob(map_t* m, int cx, int cy, int rx, int ry, terrain_t t, uint32_t* rng) {
    for (int y = cy - ry; y <= cy + ry; y++) {
        for (int x = cx - rx; x <= cx + rx; x++) {
            if (!map_in_bounds(m, x, y)) continue;
            float nx = (rx > 0) ? (float)(x - cx) / (float)rx : 0.0f;
            float ny = (ry > 0) ? (float)(y - cy) / (float)ry : 0.0f;
            float jitter = ((float)(xorshift32(rng) & 255u) / 255.0f) * 0.35f;
            if (nx * nx + ny * ny + jitter <= 1.05f) {
                m->terrain[y * m->w + x] = (uint8_t)t;
            }
        }
    }
}

static void paint_road_line(map_t* m, int x0, int y0, int x1, int y1, int half_w) {
    int dx = abs(x1 - x0);
    int dy = abs(y1 - y0);
    int sx = (x0 < x1) ? 1 : -1;
    int sy = (y0 < y1) ? 1 : -1;
    int err = dx - dy;
    int x = x0, y = y0;
    for (;;) {
        for (int oy = -half_w; oy <= half_w; oy++) {
            for (int ox = -half_w; ox <= half_w; ox++) {
                if (map_in_bounds(m, x + ox, y + oy)) {
                    int idx = (y + oy) * m->w + (x + ox);
                    if (m->terrain[idx] != TERRAIN_DEPOT) {
                        m->terrain[idx] = (uint8_t)TERRAIN_ROAD;
                    }
                }
            }
        }
        if (x == x1 && y == y1) break;
        int e2 = 2 * err;
        if (e2 > -dy) { err -= dy; x += sx; }
        if (e2 < dx)  { err += dx; y += sy; }
    }
}

void map_generate_demo(map_t* m, int w, int h, uint32_t seed) {
    map_init(m, w, h, TERRAIN_GRASS);
    uint32_t rng = seed ? seed : 42u;

    for (int i = 0; i < m->w * m->h; i++) {
        m->variant[i] = (uint8_t)(xorshift32(&rng) & 3u);
    }

    // 1. Sand plains & mud basins
    int n_sand = (w * h) / 700;
    if (n_sand < 6) n_sand = 6;
    for (int i = 0; i < n_sand; i++) {
        int cx = (int)(xorshift32(&rng) % (uint32_t)w);
        int cy = (int)(xorshift32(&rng) % (uint32_t)h);
        paint_blob(m, cx, cy, 4 + (int)(xorshift32(&rng) % 6u), 4 + (int)(xorshift32(&rng) % 6u), TERRAIN_SAND, &rng);
    }

    int n_mud = (w * h) / 900;
    if (n_mud < 5) n_mud = 5;
    for (int i = 0; i < n_mud; i++) {
        int cx = (int)(xorshift32(&rng) % (uint32_t)w);
        int cy = (int)(xorshift32(&rng) % (uint32_t)h);
        paint_blob(m, cx, cy, 3 + (int)(xorshift32(&rng) % 5u), 3 + (int)(xorshift32(&rng) % 5u), TERRAIN_MUD, &rng);
    }

    // 2. Sinusoidal north-south river near center
    for (int y = 0; y < h; y++) {
        float phase = (float)y * (6.2831853f / (float)(h > 16 ? h : 16));
        int rx = w / 2 + (int)lroundf(sinf(phase * 1.5f) * (float)(w / 14));
        int half_river = 2;
        for (int x = rx - half_river; x <= rx + half_river; x++) {
            if (map_in_bounds(m, x, y)) {
                m->terrain[y * m->w + x] = (uint8_t)TERRAIN_WATER;
            }
        }
        // Muddy riverbanks
        if (map_in_bounds(m, rx - half_river - 1, y)) m->terrain[y * m->w + (rx - half_river - 1)] = (uint8_t)TERRAIN_SAND;
        if (map_in_bounds(m, rx + half_river + 1, y)) m->terrain[y * m->w + (rx + half_river + 1)] = (uint8_t)TERRAIN_SAND;
    }

    // 3. Rocky cliff clusters (placed before roads so roads/bridges carve cleanly through)
    int n_rocks = (w * h) / 650;
    if (n_rocks < 8) n_rocks = 8;
    for (int i = 0; i < n_rocks; i++) {
        int cx = 8 + (int)(xorshift32(&rng) % (uint32_t)(w > 16 ? w - 16 : 1));
        int cy = 8 + (int)(xorshift32(&rng) % (uint32_t)(h > 16 ? h - 16 : 1));
        int rw = 2 + (int)(xorshift32(&rng) % 4u);
        int rh = 2 + (int)(xorshift32(&rng) % 4u);
        paint_blob(m, cx, cy, rw, rh, TERRAIN_ROCK, &rng);
    }

    // 4. West & East depots + road network + 3 bridges over the river
    int west_dx = (w >= 32) ? 16 : w / 4;
    int east_dx = (w >= 32) ? (w - 17) : (3 * w) / 4;
    int mid_y = h / 2;
    int bridges[3] = { (int)(h * 0.22f), mid_y, (int)(h * 0.78f) };

    // Ring road connecting west/east approaches to the 3 bridges
    for (int b = 0; b < 3; b++) {
        int by = bridges[b];
        int w_hub_x = w / 4;
        int e_hub_x = (3 * w) / 4;
        paint_road_line(m, west_dx, mid_y, w_hub_x, by, 1);
        paint_road_line(m, w_hub_x, by, e_hub_x, by, 1);
        paint_road_line(m, e_hub_x, by, east_dx, mid_y, 1);
    }
    // North-south feeder roads on both banks
    paint_road_line(m, w / 4, bridges[0], w / 4, bridges[2], 0);
    paint_road_line(m, (3 * w) / 4, bridges[0], (3 * w) / 4, bridges[2], 0);

    // Clear 5x5 staging pads around both depots
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            if (map_in_bounds(m, west_dx + dx, mid_y + dy))
                m->terrain[(mid_y + dy) * m->w + (west_dx + dx)] = (uint8_t)TERRAIN_ROAD;
            if (map_in_bounds(m, east_dx + dx, mid_y + dy))
                m->terrain[(mid_y + dy) * m->w + (east_dx + dx)] = (uint8_t)TERRAIN_ROAD;
        }
    }

    map_add_depot(m, west_dx, mid_y, 0u);
    map_add_depot(m, east_dx, mid_y, 1u);
    m->generation = 1u;
}
