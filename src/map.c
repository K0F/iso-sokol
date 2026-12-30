#include "map.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

static const uint32_t k_move_cost_inf[TERRAIN_COUNT] = {
    75u,  /* TERRAIN_ROAD */
    75u,  /* TERRAIN_DEPOT */
    100u, /* TERRAIN_GRASS */
    115u, /* TERRAIN_SAND */
    180u, /* TERRAIN_MUD */
    0u,   /* TERRAIN_WATER (liquid) */
    0u,   /* TERRAIN_ROCK */
    145u, /* TERRAIN_FOREST */
    165u, /* TERRAIN_RUBBLE */
    120u  /* TERRAIN_TRENCH */
};

static const uint32_t k_move_cost_veh[TERRAIN_COUNT] = {
    75u,  /* TERRAIN_ROAD */
    75u,  /* TERRAIN_DEPOT */
    100u, /* TERRAIN_GRASS */
    125u, /* TERRAIN_SAND */
    260u, /* TERRAIN_MUD */
    0u,   /* TERRAIN_WATER */
    0u,   /* TERRAIN_ROCK */
    340u, /* TERRAIN_FOREST */
    300u, /* TERRAIN_RUBBLE */
    380u  /* TERRAIN_TRENCH */
};

static const float k_speed_mult_inf[TERRAIN_COUNT] = {
    1.33f, /* TERRAIN_ROAD */
    1.15f, /* TERRAIN_DEPOT */
    1.00f, /* TERRAIN_GRASS */
    0.87f, /* TERRAIN_SAND */
    0.55f, /* TERRAIN_MUD */
    0.00f, /* TERRAIN_WATER */
    0.00f, /* TERRAIN_ROCK */
    0.65f, /* TERRAIN_FOREST */
    0.55f, /* TERRAIN_RUBBLE */
    0.78f  /* TERRAIN_TRENCH */
};

static const float k_speed_mult_veh[TERRAIN_COUNT] = {
    1.33f, /* TERRAIN_ROAD */
    1.15f, /* TERRAIN_DEPOT */
    1.00f, /* TERRAIN_GRASS */
    0.82f, /* TERRAIN_SAND */
    0.38f, /* TERRAIN_MUD */
    0.00f, /* TERRAIN_WATER */
    0.00f, /* TERRAIN_ROCK */
    0.28f, /* TERRAIN_FOREST */
    0.32f, /* TERRAIN_RUBBLE */
    0.25f  /* TERRAIN_TRENCH */
};

static const float k_supply_mult_inf[TERRAIN_COUNT] = {
    0.75f, /* TERRAIN_ROAD */
    0.00f, /* TERRAIN_DEPOT */
    1.00f, /* TERRAIN_GRASS */
    1.25f, /* TERRAIN_SAND */
    1.70f, /* TERRAIN_MUD */
    0.00f, /* TERRAIN_WATER */
    0.00f, /* TERRAIN_ROCK */
    1.25f, /* TERRAIN_FOREST */
    1.35f, /* TERRAIN_RUBBLE */
    1.05f  /* TERRAIN_TRENCH */
};

static const float k_supply_mult_veh[TERRAIN_COUNT] = {
    0.75f, /* TERRAIN_ROAD */
    0.00f, /* TERRAIN_DEPOT */
    1.00f, /* TERRAIN_GRASS */
    1.35f, /* TERRAIN_SAND */
    2.20f, /* TERRAIN_MUD */
    0.00f, /* TERRAIN_WATER */
    0.00f, /* TERRAIN_ROCK */
    2.30f, /* TERRAIN_FOREST */
    2.20f, /* TERRAIN_RUBBLE */
    2.50f  /* TERRAIN_TRENCH */
};

uint32_t terrain_move_cost(terrain_t t) {
    if ((unsigned)t >= TERRAIN_COUNT) return 0u;
    return k_move_cost_inf[t];
}

float terrain_speed_mult(terrain_t t) {
    if ((unsigned)t >= TERRAIN_COUNT) return 0.0f;
    return k_speed_mult_inf[t];
}

float terrain_supply_mult(terrain_t t) {
    if ((unsigned)t >= TERRAIN_COUNT) return 0.0f;
    return k_supply_mult_inf[t];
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

static uint32_t coord_hash_u32(uint32_t tx, uint32_t ty) {
    uint32_t h = tx * 374761393u + ty * 668265263u + 1442695041u;
    h ^= h >> 13;
    h *= 1274126177u;
    return h ^ (h >> 16);
}

static uint32_t coord_hash(int tx, int ty) {
    return coord_hash_u32((uint32_t)tx, (uint32_t)ty);
}

static void populate_forest_prop(map_t* m, int tx, int ty) {
    int idx = ty * m->w + tx;
    uint32_t r = coord_hash(tx, ty) % 100u;
    if (r < 42u) {
        m->prop_kind[idx] = (uint8_t)PROP_BIRCH;
        m->prop_hp[idx] = 45u;
    } else if (r < 76u) {
        m->prop_kind[idx] = (uint8_t)PROP_PINE;
        m->prop_hp[idx] = 55u;
    } else {
        m->prop_kind[idx] = (uint8_t)PROP_OAK;
        m->prop_hp[idx] = 60u;
    }
}

bool map_in_bounds(const map_t* m, int tx, int ty) {
    return tx >= 0 && ty >= 0 && tx < m->w && ty < m->h;
}

terrain_t map_get_terrain(const map_t* m, int tx, int ty) {
    if (!map_in_bounds(m, tx, ty)) return TERRAIN_ROCK;
    return (terrain_t)m->terrain[ty * m->w + tx];
}

bool map_is_mud_frozen(const map_t* m) {
    return m && m->freeze_level >= 0.35f;
}

bool map_is_river_frozen(const map_t* m) {
    return m && m->freeze_level >= 0.70f;
}

bool map_is_passable(const map_t* m, int tx, int ty) {
    if (!map_in_bounds(m, tx, ty)) return false;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0) return false;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t == TERRAIN_WATER) {
        return map_is_river_frozen(m) && (m->ice_broken[idx] == 0u);
    }
    return terrain_is_passable(t);
}

bool map_tile_has_standing_tree(const map_t* m, int tx, int ty) {
    if (!map_in_bounds(m, tx, ty)) return false;
    uint8_t p = m->prop_kind[ty * m->w + tx];
    return p >= PROP_BIRCH && p <= PROP_ALLEY_LINDEN;
}

bool map_damage_prop(map_t* m, int tx, int ty, int dmg) {
    if (!map_in_bounds(m, tx, ty) || dmg <= 0) return false;
    int idx = ty * m->w + tx;
    uint8_t p = m->prop_kind[idx];
    bool destructible = (p >= PROP_BIRCH && p <= PROP_WALL) ||
                        p == PROP_BUSH || p == PROP_SANDBAGS || p == PROP_POLE || p == PROP_REEDS ||
                        p == PROP_LOG || p == PROP_TALL_GRASS || p == PROP_HAYSTACK ||
                        p == PROP_STONE_WALL || p == PROP_BRIDGE_POST ||
                        p == PROP_STREETLAMP || p == PROP_BARRICADE || p == PROP_KIOSK || p == PROP_FOUNTAIN;
    if (!destructible) return false;
    if (dmg >= (int)m->prop_hp[idx]) {
        m->prop_hp[idx] = 0u;
        if (p >= PROP_BIRCH && p <= PROP_ALLEY_LINDEN) {
            m->prop_kind[idx] = (uint8_t)PROP_STUMP;
        } else if (p == PROP_FENCE || p == PROP_WALL || p == PROP_STONE_WALL) {
            m->prop_kind[idx] = (uint8_t)PROP_RUINED_WALL;
        } else if (p == PROP_BARRICADE || p == PROP_KIOSK) {
            m->prop_kind[idx] = (uint8_t)PROP_NONE;
            map_add_scrap(m, tx, ty, (p == PROP_BARRICADE) ? 25 : 15);
        } else {
            m->prop_kind[idx] = (uint8_t)PROP_NONE;
        }
        m->visual_gen++;
        return true;
    }
    m->prop_hp[idx] = (uint8_t)((int)m->prop_hp[idx] - dmg);
    m->visual_gen++;
    return false;
}

void map_add_scrap(map_t* m, int tx, int ty, int amount) {
    if (!map_in_bounds(m, tx, ty) || amount <= 0) return;
    int idx = ty * m->w + tx;
    int v = (int)m->scrap[idx] + amount;
    if (v > 255) v = 255;
    m->scrap[idx] = (uint8_t)v;
    if (m->bldg_at[idx] < 0 && m->terrain[idx] != TERRAIN_WATER &&
        m->terrain[idx] != TERRAIN_ROCK && m->terrain[idx] != TERRAIN_DEPOT) {
        uint8_t pk = m->prop_kind[idx];
        if (pk == PROP_NONE || pk == PROP_STUMP ||
            pk == PROP_CRATER || pk == PROP_BUSH || pk == PROP_REEDS || pk == PROP_TALL_GRASS) {
            m->prop_kind[idx] = (uint8_t)PROP_SCRAP;
            m->prop_hp[idx] = 0u;
        }
    }
    m->visual_gen++;
}

void map_create_crater(map_t* m, int tx, int ty) {
    if (!m || !map_in_bounds(m, tx, ty)) return;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0) return;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t != TERRAIN_GRASS && t != TERRAIN_SAND && t != TERRAIN_MUD && t != TERRAIN_ROAD) return;
    if (m->prop_kind[idx] != PROP_NONE && m->prop_kind[idx] != PROP_BUSH &&
        m->prop_kind[idx] != PROP_REEDS && m->prop_kind[idx] != PROP_TALL_GRASS) return;
    m->prop_kind[idx] = (uint8_t)PROP_CRATER;
    m->prop_hp[idx] = 0u;
    m->visual_gen++;
}

bool map_update_temperature(map_t* m, float target_temp_c, float dt) {
    if (!m || dt <= 0.0f) return false;
    if (target_temp_c < -20.0f) target_temp_c = -20.0f;
    if (target_temp_c >  25.0f) target_temp_c =  25.0f;

    float tstep = 4.0f * dt;
    float tdiff = target_temp_c - m->temperature_c;
    if (fabsf(tdiff) <= tstep) m->temperature_c = target_temp_c;
    else m->temperature_c += (tdiff > 0.0f ? tstep : -tstep);

    float target_freeze = 0.0f;
    if (m->temperature_c < 0.0f) {
        if (m->temperature_c > -6.0f) {
            target_freeze = 0.18f + (-m->temperature_c) * 0.08f;
            if (target_freeze > 0.62f) target_freeze = 0.62f;
        } else {
            target_freeze = 0.70f + (-m->temperature_c - 6.0f) * 0.05f;
            if (target_freeze > 1.0f) target_freeze = 1.0f;
        }
    }

    bool was_river_frozen = map_is_river_frozen(m);
    float fstep = (target_freeze > m->freeze_level ? 0.14f : 0.09f) * dt;
    float fdiff = target_freeze - m->freeze_level;
    if (fabsf(fdiff) <= fstep) m->freeze_level = target_freeze;
    else m->freeze_level += (fdiff > 0.0f ? fstep : -fstep);
    if (m->freeze_level < 0.0f) m->freeze_level = 0.0f;
    if (m->freeze_level > 1.0f) m->freeze_level = 1.0f;

    bool now_river_frozen = map_is_river_frozen(m);
    bool flipped = (was_river_frozen != now_river_frozen);
    if (flipped) {
        m->generation++;
        if (!now_river_frozen) {
            memset(m->ice_broken, 0, (size_t)(m->w * m->h));
            memset(m->ice_refreeze, 0, (size_t)(m->w * m->h) * sizeof(float));
        }
    }

    // Slowly refreeze broken ice holes under deep freeze (<= -6 C)
    if (now_river_frozen && m->temperature_c <= -6.0f) {
        int n = m->w * m->h;
        bool any_refroze = false;
        for (int i = 0; i < n; i++) {
            if (m->ice_broken[i]) {
                m->ice_refreeze[i] -= dt;
                if (m->ice_refreeze[i] <= 0.0f) {
                    m->ice_broken[i] = 0u;
                    m->ice_refreeze[i] = 0.0f;
                    any_refroze = true;
                }
            }
        }
        if (any_refroze) m->generation++;
    }

    return flipped;
}

void map_break_ice(map_t* m, int tx, int ty, float radius) {
    if (!m) return;
    int r = (int)ceilf(radius);
    if (r < 0) r = 0;
    float r2 = radius * radius;
    bool broke = false;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if ((float)(dx * dx + dy * dy) > r2 + 0.01f) continue;
            int nx = tx + dx;
            int ny = ty + dy;
            if (!map_in_bounds(m, nx, ny)) continue;
            int idx = ny * m->w + nx;
            if (m->terrain[idx] == TERRAIN_WATER && m->ice_broken[idx] == 0u) {
                m->ice_broken[idx] = 1u;
                m->ice_refreeze[idx] = 25.0f;
                broke = true;
            }
        }
    }
    if (broke) m->generation++;
}

int building_damage_stage(const building_t* b) {
    if (!b || !b->active || b->hp <= 0.0f) return 3;
    float r = b->hp / (b->hp_max > 0.0f ? b->hp_max : 1.0f);
    if (r > 0.70f) return 0; /* INTACT */
    if (r > 0.35f) return 1; /* DAMAGED */
    return 2;                /* SHELL (Stalingrad skeletal ruin) */
}

float building_cover_dmg(building_kind_t kind) {
    switch (kind) {
        case BLDG_HOUSE:        return 0.26f;
        case BLDG_BUNKER:       return 0.18f;
        case BLDG_WAREHOUSE:    return 0.30f;
        case BLDG_CANTEEN:      return 0.35f;
        case BLDG_COTTAGE:      return 0.34f;
        case BLDG_CHURCH:       return 0.22f;
        case BLDG_FACTORY:      return 0.26f;
        case BLDG_BARN:         return 0.34f;
        case BLDG_CORNER_BLOCK: return 0.25f;
        case BLDG_HQ:           return 0.20f;
        case BLDG_BARRACKS:     return 0.24f;
        case BLDG_TANK_FACTORY: return 0.22f;
    }
    return 0.30f;
}

float building_cover_supp(building_kind_t kind) {
    switch (kind) {
        case BLDG_HOUSE:        return 0.32f;
        case BLDG_BUNKER:       return 0.25f;
        case BLDG_WAREHOUSE:    return 0.35f;
        case BLDG_CANTEEN:      return 0.40f;
        case BLDG_COTTAGE:      return 0.40f;
        case BLDG_CHURCH:       return 0.26f;
        case BLDG_FACTORY:      return 0.30f;
        case BLDG_BARN:         return 0.38f;
        case BLDG_CORNER_BLOCK: return 0.30f;
        case BLDG_HQ:           return 0.25f;
        case BLDG_BARRACKS:     return 0.28f;
        case BLDG_TANK_FACTORY: return 0.26f;
    }
    return 0.35f;
}

int map_add_building(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, uint8_t variant) {
    if (!m || m->building_count >= MAP_MAX_BUILDINGS) return -1;
    uint8_t bw = (kind == BLDG_WAREHOUSE || kind == BLDG_FACTORY || kind == BLDG_HQ ||
                  kind == BLDG_BARRACKS || kind == BLDG_TANK_FACTORY) ? 2u : 1u;
    uint8_t bh = bw;

    for (int dy = 0; dy < (int)bh; dy++) {
        for (int dx = 0; dx < (int)bw; dx++) {
            int nx = tx + dx, ny = ty + dy;
            if (!map_in_bounds(m, nx, ny)) return -1;
            int idx = ny * m->w + nx;
            if (m->bldg_at[idx] >= 0) return -1;
            terrain_t t = (terrain_t)m->terrain[idx];
            if (t == TERRAIN_WATER || t == TERRAIN_ROCK || t == TERRAIN_DEPOT) return -1;
        }
    }

    float hp = 200.0f;
    uint8_t cap = 4u;
    switch (kind) {
        case BLDG_HOUSE:        hp = 200.0f; cap = 5u; break;
        case BLDG_BUNKER:       hp = 360.0f; cap = 4u; break;
        case BLDG_WAREHOUSE:    hp = 260.0f; cap = 8u; break;
        case BLDG_CANTEEN:      hp = 180.0f; cap = 2u; break;
        case BLDG_COTTAGE:      hp = 120.0f; cap = 3u; break;
        case BLDG_CHURCH:       hp = 320.0f; cap = 6u; break;
        case BLDG_FACTORY:      hp = 340.0f; cap = 10u; break;
        case BLDG_BARN:         hp = 160.0f; cap = 5u; break;
        case BLDG_CORNER_BLOCK: hp = 240.0f; cap = 6u; break;
        case BLDG_HQ:           hp = 900.0f; cap = 6u; break;
        case BLDG_BARRACKS:     hp = 550.0f; cap = 8u; break;
        case BLDG_TANK_FACTORY: hp = 750.0f; cap = 6u; break;
    }

    int id = m->building_count++;
    m->buildings[id] = (building_t){
        .tx = (int16_t)tx,
        .ty = (int16_t)ty,
        .w = bw,
        .h = bh,
        .kind = (uint8_t)kind,
        .variant = variant,
        .faction = faction,
        .occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL,
        .occupant_count = 0u,
        .capacity = cap,
        .hp = hp,
        .hp_max = hp,
        .smoke_timer = 0.0f,
        .active = true
    };

    uint8_t base_h = map_get_height(m, tx, ty);
    for (int dy = 0; dy < (int)bh; dy++) {
        for (int dx = 0; dx < (int)bw; dx++) {
            int idx = (ty + dy) * m->w + (tx + dx);
            m->bldg_at[idx] = (int8_t)id;
            m->height[idx] = base_h;
            m->prop_kind[idx] = (uint8_t)PROP_NONE;
            m->prop_hp[idx] = 0u;
        }
    }
    int vstride = m->w + 1;
    for (int vy = ty; vy <= ty + (int)bh; vy++) {
        for (int vx = tx; vx <= tx + (int)bw; vx++) {
            if (vx >= 0 && vx <= m->w && vy >= 0 && vy <= m->h) {
                m->vheight[vy * vstride + vx] = (float)base_h;
            }
        }
    }
    m->generation++;
    return id;
}

int map_place_facility(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, float hp) {
    if (!m || m->building_count >= MAP_MAX_BUILDINGS) return -1;
    int bw = (kind == BLDG_WAREHOUSE || kind == BLDG_FACTORY || kind == BLDG_HQ ||
              kind == BLDG_BARRACKS || kind == BLDG_TANK_FACTORY) ? 2 : 1;
    int bh = bw;
    for (int dy = 0; dy < bh; dy++) {
        for (int dx = 0; dx < bw; dx++) {
            int nx = tx + dx, ny = ty + dy;
            if (!map_in_bounds(m, nx, ny)) return -1;
            int idx = ny * m->w + nx;
            if (m->bldg_at[idx] >= 0) return -1;
            terrain_t t = (terrain_t)m->terrain[idx];
            if (t == TERRAIN_WATER || t == TERRAIN_DEPOT) return -1;
        }
    }
    uint8_t pad_h = map_get_height(m, tx, ty);
    bool has_adj_road = false;
    uint8_t min_rh = MAP_MAX_HEIGHT, max_rh = 0u;
    for (int dy = 0; dy < bh; dy++) {
        for (int dx = 0; dx < bw; dx++) {
            static const int ox[4] = { -1, 1, 0, 0 };
            static const int oy[4] = { 0, 0, -1, 1 };
            for (int k = 0; k < 4; k++) {
                int nx = tx + dx + ox[k], ny = ty + dy + oy[k];
                if (nx >= tx && nx < tx + bw && ny >= ty && ny < ty + bh) continue;
                if (!map_in_bounds(m, nx, ny)) continue;
                terrain_t nt = (terrain_t)m->terrain[ny * m->w + nx];
                if (nt == TERRAIN_ROAD || nt == TERRAIN_DEPOT) {
                    uint8_t nh = map_get_height(m, nx, ny);
                    if (nh < min_rh) min_rh = nh;
                    if (nh > max_rh) max_rh = nh;
                    has_adj_road = true;
                }
            }
        }
    }
    if (has_adj_road) {
        if (pad_h > (uint8_t)(min_rh + 1u)) pad_h = (uint8_t)(min_rh + 1u);
        else if (max_rh > 1u && pad_h < (uint8_t)(max_rh - 1u)) pad_h = (uint8_t)(max_rh - 1u);
    }
    for (int dy = 0; dy < bh; dy++) {
        for (int dx = 0; dx < bw; dx++) {
            int idx = (ty + dy) * m->w + (tx + dx);
            m->terrain[idx] = (uint8_t)TERRAIN_ROAD;
            m->height[idx] = pad_h;
            m->prop_kind[idx] = (uint8_t)PROP_NONE;
            m->prop_hp[idx] = 0u;
        }
    }
    int bid = map_add_building(m, tx, ty, kind, faction, 0u);
    if (bid >= 0 && hp > 0.0f) {
        m->buildings[bid].hp = hp;
        m->buildings[bid].hp_max = hp;
    }
    return bid;
}

int map_place_hq(map_t* m, int tx, int ty, uint8_t faction, float hp) {
    return map_place_facility(m, tx, ty, BLDG_HQ, faction, hp);
}

bool map_damage_building(map_t* m, int bldg_id, float dmg) {
    if (!m || bldg_id < 0 || bldg_id >= m->building_count || dmg <= 0.0f) return false;
    building_t* b = &m->buildings[bldg_id];
    if (!b->active) return false;

    b->hp -= dmg;
    if (b->hp <= 0.0f) {
        b->hp = 0.0f;
        b->active = false;
        b->occupant_count = 0u;
        b->occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
        int scrap_amt = (b->kind == BLDG_TANK_FACTORY) ? 75 :
                        ((b->kind == BLDG_HQ) ? 70 :
                        ((b->kind == BLDG_BARRACKS) ? 60 :
                        ((b->kind == BLDG_WAREHOUSE || b->kind == BLDG_BUNKER ||
                          b->kind == BLDG_FACTORY || b->kind == BLDG_CHURCH) ? 55 : 35)));
        for (int dy = 0; dy < (int)b->h; dy++) {
            for (int dx = 0; dx < (int)b->w; dx++) {
                int nx = b->tx + dx;
                int ny = b->ty + dy;
                if (!map_in_bounds(m, nx, ny)) continue;
                int idx = ny * m->w + nx;
                m->bldg_at[idx] = -1;
                m->terrain[idx] = (uint8_t)TERRAIN_RUBBLE;
                m->prop_kind[idx] = (uint8_t)PROP_SCRAP;
                m->prop_hp[idx] = 0u;
                map_add_scrap(m, nx, ny, scrap_amt);
            }
        }
        m->generation++;
        return true;
    }
    return false;
}

uint32_t map_tile_move_cost(const map_t* m, int tx, int ty, bool is_vehicle) {
    if (!map_in_bounds(m, tx, ty)) return 0u;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0) return 0u;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t == TERRAIN_WATER) {
        if (map_is_river_frozen(m) && m->ice_broken[idx] == 0u) {
            return is_vehicle ? 185u : 130u;
        }
        return 0u;
    }
    if (t == TERRAIN_MUD && map_is_mud_frozen(m)) {
        return 105u;
    }
    if (t == TERRAIN_FOREST && !map_tile_has_standing_tree(m, tx, ty)) {
        return is_vehicle ? 190u : 115u; /* cleared stumps easier to cross */
    }
    return is_vehicle ? k_move_cost_veh[t] : k_move_cost_inf[t];
}

float map_tile_speed_mult(const map_t* m, int tx, int ty, bool is_vehicle) {
    if (!map_in_bounds(m, tx, ty)) return 0.0f;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0) return 0.0f;
    terrain_t t = (terrain_t)m->terrain[idx];
    float sp = 0.0f;
    if (t == TERRAIN_WATER) {
        if (map_is_river_frozen(m) && m->ice_broken[idx] == 0u) {
            sp = is_vehicle ? 0.56f : 0.76f;
        } else {
            return 0.0f;
        }
    } else if (t == TERRAIN_MUD && map_is_mud_frozen(m)) {
        sp = is_vehicle ? 0.92f : 0.95f;
    } else if (t == TERRAIN_FOREST && !map_tile_has_standing_tree(m, tx, ty)) {
        sp = is_vehicle ? 0.52f : 0.85f;
    } else {
        sp = is_vehicle ? k_speed_mult_veh[t] : k_speed_mult_inf[t];
    }
    if (is_vehicle && m->prop_kind[idx] == PROP_SCRAP && m->scrap[idx] >= 30u) {
        sp *= 0.84f;
    }
    return sp;
}

float map_tile_supply_mult(const map_t* m, int tx, int ty, bool is_vehicle) {
    if (!map_in_bounds(m, tx, ty)) return 0.0f;
    int idx = ty * m->w + tx;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t == TERRAIN_WATER && map_is_river_frozen(m) && m->ice_broken[idx] == 0u) {
        return is_vehicle ? 1.60f : 1.30f;
    }
    if (t == TERRAIN_MUD && map_is_mud_frozen(m)) {
        return is_vehicle ? 1.10f : 1.05f;
    }
    return is_vehicle ? k_supply_mult_veh[t] : k_supply_mult_inf[t];
}

float map_tile_cover_dmg(const map_t* m, int tx, int ty, bool is_vehicle, bool is_indirect) {
    if (!map_in_bounds(m, tx, ty)) return 1.0f;
    int idx = ty * m->w + tx;
    terrain_t t = (terrain_t)m->terrain[idx];
    uint8_t p = m->prop_kind[idx];

    if (is_vehicle) {
        switch (t) {
            case TERRAIN_ROAD:   return 1.05f;
            case TERRAIN_WATER:  return 1.10f;
            case TERRAIN_FOREST: return map_tile_has_standing_tree(m, tx, ty) ? 0.85f : 0.96f;
            case TERRAIN_RUBBLE: return 0.80f;
            case TERRAIN_TRENCH: return 0.90f;
            default:             return 1.00f;
        }
    }

    float c = 1.0f;
    switch (t) {
        case TERRAIN_ROAD:   c = 1.20f; break;
        case TERRAIN_DEPOT:  c = 1.00f; break;
        case TERRAIN_GRASS:  c = 1.00f; break;
        case TERRAIN_SAND:   c = 1.05f; break;
        case TERRAIN_MUD:    c = map_is_mud_frozen(m) ? 0.95f : 0.75f; break;
        case TERRAIN_WATER:  c = 1.25f; break;
        case TERRAIN_FOREST: c = map_tile_has_standing_tree(m, tx, ty) ? 0.48f : 0.82f; break;
        case TERRAIN_RUBBLE: c = 0.45f; break;
        case TERRAIN_TRENCH: c = is_indirect ? 0.75f : 0.28f; break;
        default:             c = 1.00f; break;
    }

    // Dynamic battle debris, wrecks, craters, sandbags, ruined walls & foliage provide real local cover
    float pc = 9.0f;
    switch ((map_prop_t)p) {
        case PROP_SANDBAGS:    pc = is_indirect ? 0.80f : 0.42f; break;
        case PROP_BARRICADE:   pc = is_indirect ? 0.82f : 0.45f; break;
        case PROP_SCRAP:       pc = 0.52f; break;
        case PROP_RUINED_WALL: pc = 0.52f; break;
        case PROP_CRATER:      pc = is_indirect ? 0.72f : 0.55f; break;
        case PROP_STONE_WALL:  pc = 0.55f; break;
        case PROP_FOUNTAIN:    pc = 0.56f; break;
        case PROP_WALL:        pc = 0.58f; break;
        case PROP_KIOSK:       pc = 0.58f; break;
        case PROP_HAYSTACK:    pc = 0.60f; break;
        case PROP_LOG:         pc = 0.65f; break;
        case PROP_BOULDER:     pc = 0.68f; break;
        case PROP_BUSH:        pc = 0.72f; break;
        case PROP_ALLEY_BIRCH:
        case PROP_ALLEY_LINDEN:
        case PROP_FENCE:       pc = 0.75f; break;
        case PROP_TALL_GRASS:  pc = 0.85f; break;
        case PROP_STREETLAMP:  pc = 0.95f; break;
        default: break;
    }
    if (pc < c) c = pc;
    return c;
}

float map_tile_cover_supp(const map_t* m, int tx, int ty, bool is_vehicle) {
    if (!map_in_bounds(m, tx, ty)) return 1.0f;
    int idx = ty * m->w + tx;
    terrain_t t = (terrain_t)m->terrain[idx];
    uint8_t p = m->prop_kind[idx];

    if (is_vehicle) {
        switch (t) {
            case TERRAIN_ROAD:   return 1.10f;
            case TERRAIN_WATER:  return 1.05f;
            case TERRAIN_FOREST: return map_tile_has_standing_tree(m, tx, ty) ? 0.85f : 0.96f;
            case TERRAIN_RUBBLE: return 0.80f;
            case TERRAIN_TRENCH: return 0.90f;
            default:             return 1.00f;
        }
    }

    float c = 1.0f;
    switch (t) {
        case TERRAIN_ROAD:   c = 1.30f; break;
        case TERRAIN_DEPOT:  c = 0.90f; break;
        case TERRAIN_GRASS:  c = 1.00f; break;
        case TERRAIN_SAND:   c = 1.10f; break;
        case TERRAIN_MUD:    c = map_is_mud_frozen(m) ? 0.95f : 0.80f; break;
        case TERRAIN_WATER:  c = 1.25f; break;
        case TERRAIN_FOREST: c = map_tile_has_standing_tree(m, tx, ty) ? 0.50f : 0.85f; break;
        case TERRAIN_RUBBLE: c = 0.50f; break;
        case TERRAIN_TRENCH: c = 0.30f; break;
        default:             c = 1.00f; break;
    }
    float pc = 9.0f;
    switch ((map_prop_t)p) {
        case PROP_SANDBAGS:    pc = 0.48f; break;
        case PROP_BARRICADE:   pc = 0.48f; break;
        case PROP_SCRAP:       pc = 0.55f; break;
        case PROP_RUINED_WALL: pc = 0.55f; break;
        case PROP_CRATER:      pc = 0.55f; break;
        case PROP_STONE_WALL:  pc = 0.58f; break;
        case PROP_FOUNTAIN:    pc = 0.58f; break;
        case PROP_KIOSK:       pc = 0.60f; break;
        case PROP_WALL:        pc = 0.62f; break;
        case PROP_HAYSTACK:    pc = 0.62f; break;
        case PROP_LOG:         pc = 0.68f; break;
        case PROP_BOULDER:     pc = 0.70f; break;
        case PROP_BUSH:        pc = 0.75f; break;
        case PROP_ALLEY_BIRCH:
        case PROP_ALLEY_LINDEN:
        case PROP_FENCE:       pc = 0.78f; break;
        case PROP_TALL_GRASS:  pc = 0.85f; break;
        case PROP_STREETLAMP:  pc = 0.95f; break;
        default: break;
    }
    if (pc < c) c = pc;
    return c;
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
    m->building_count = 0;
    m->temperature_c = 10.0f;
    m->freeze_level = 0.0f;
    int n = w * h;
    int nv = (w + 1) * (h + 1);
    memset(m->terrain, (uint8_t)fill, (size_t)n);
    memset(m->height, 0, (size_t)n);
    memset(m->vheight, 0, (size_t)nv * sizeof(float));
    for (int i = 0; i < nv; i++) m->vshadow[i] = 1.0f;
    m->light_generation = m->generation;
    memset(m->prop_kind, 0, (size_t)n);
    memset(m->prop_hp, 0, (size_t)n);
    memset(m->scrap, 0, (size_t)n);
    memset(m->ice_broken, 0, (size_t)n);
    memset(m->ice_refreeze, 0, (size_t)n * sizeof(float));
    memset(m->bldg_at, 0xFF, (size_t)n); /* -1 */
    uint32_t rng = 0x12345678u;
    for (int i = 0; i < n; i++) {
        m->variant[i] = (uint8_t)(xorshift32(&rng) & 15u);
    }
    if (fill == TERRAIN_FOREST) {
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                populate_forest_prop(m, x, y);
            }
        }
    }
}

static bool tile_is_bridge_deck(const map_t* m, int tx, int ty) {
    if (!map_in_bounds(m, tx, ty)) return false;
    terrain_t t = (terrain_t)m->terrain[ty * m->w + tx];
    if (t != TERRAIN_ROAD && t != TERRAIN_DEPOT) return false;
    static const int dx[4] = { 1, -1, 0, 0 };
    static const int dy[4] = { 0, 0, 1, -1 };
    for (int k = 0; k < 4; k++) {
        int nx = tx + dx[k], ny = ty + dy[k];
        if (map_in_bounds(m, nx, ny) && m->terrain[ny * m->w + nx] == TERRAIN_WATER) {
            return true;
        }
    }
    return false;
}

static bool tiles_corner_linked(const map_t* m, int ax, int ay, int bx, int by) {
    if (!map_in_bounds(m, ax, ay) || !map_in_bounds(m, bx, by)) return false;
    int ia = ay * m->w + ax;
    int ib = by * m->w + bx;
    terrain_t ta = (terrain_t)m->terrain[ia];
    terrain_t tb = (terrain_t)m->terrain[ib];
    if (((ta == TERRAIN_ROAD || ta == TERRAIN_DEPOT) && tb == TERRAIN_WATER) ||
        ((tb == TERRAIN_ROAD || tb == TERRAIN_DEPOT) && ta == TERRAIN_WATER)) {
        return false;
    }
    if ((tile_is_bridge_deck(m, ax, ay) && tb == TERRAIN_WATER) ||
        (tile_is_bridge_deck(m, bx, by) && ta == TERRAIN_WATER)) {
        return false;
    }
    return abs((int)m->height[ia] - (int)m->height[ib]) <= 1;
}

static void map_sync_vertex(map_t* m, int vx, int vy) {
    if (!m || vx < 0 || vy < 0 || vx > m->w || vy > m->h) return;
    int vstride = m->w + 1;
    int tx_arr[4] = { vx - 1, vx, vx, vx - 1 };
    int ty_arr[4] = { vy - 1, vy - 1, vy, vy };
    bool touches_water = false;
    bool touches_bldg = false;
    float bldg_sum = 0.0f;
    int bldg_cnt = 0;
    float sum = 0.0f;
    int cnt = 0;
    for (int k = 0; k < 4; k++) {
        int tx = tx_arr[k], ty = ty_arr[k];
        if (!map_in_bounds(m, tx, ty)) continue;
        int idx = ty * m->w + tx;
        if (m->terrain[idx] == TERRAIN_WATER) touches_water = true;
        if (m->bldg_at[idx] >= 0) {
            touches_bldg = true;
            bldg_sum += (float)m->height[idx];
            bldg_cnt++;
        }
        sum += (float)m->height[idx];
        cnt++;
    }
    if (touches_water) {
        m->vheight[vy * vstride + vx] = 0.0f;
    } else if (touches_bldg && bldg_cnt > 0) {
        m->vheight[vy * vstride + vx] = bldg_sum / (float)bldg_cnt;
    } else if (cnt > 0) {
        m->vheight[vy * vstride + vx] = sum / (float)cnt;
    } else {
        m->vheight[vy * vstride + vx] = 0.0f;
    }
}

static void map_sync_vertices_around_tile(map_t* m, int tx, int ty) {
    map_sync_vertex(m, tx, ty);
    map_sync_vertex(m, tx + 1, ty);
    map_sync_vertex(m, tx + 1, ty + 1);
    map_sync_vertex(m, tx, ty + 1);
}

void map_set_terrain(map_t* m, int tx, int ty, terrain_t t) {
    if (!map_in_bounds(m, tx, ty) || (unsigned)t >= TERRAIN_COUNT) return;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0) return; /* cannot overwrite occupied building footprint directly */
    terrain_t prev = (terrain_t)m->terrain[idx];
    if (prev == t && (t != TERRAIN_FOREST || map_tile_has_standing_tree(m, tx, ty))) return;
    m->terrain[idx] = (uint8_t)t;
    m->ice_broken[idx] = 0u;
    m->ice_refreeze[idx] = 0.0f;
    if (t == TERRAIN_WATER) {
        m->height[idx] = 0u;
    }
    if (t == TERRAIN_FOREST) {
        populate_forest_prop(m, tx, ty);
    } else {
        m->prop_kind[idx] = (uint8_t)PROP_NONE;
        m->prop_hp[idx] = 0u;
    }
    if (prev == TERRAIN_DEPOT) {
        depot_remove_at(m, tx, ty);
    }
    if (t == TERRAIN_DEPOT) {
        depot_upsert(m, tx, ty, (uint8_t)DEPOT_FACTION_NEUTRAL);
    }
    if (t == TERRAIN_WATER || prev == TERRAIN_WATER) {
        map_sync_vertices_around_tile(m, tx, ty);
    }
    m->generation++;
}

uint8_t map_get_height(const map_t* m, int tx, int ty) {
    if (!m || !map_in_bounds(m, tx, ty)) return 0u;
    return m->height[ty * m->w + tx];
}

void map_set_height(map_t* m, int tx, int ty, uint8_t h) {
    if (!m || !map_in_bounds(m, tx, ty)) return;
    if (h > MAP_MAX_HEIGHT) h = MAP_MAX_HEIGHT;
    int idx = ty * m->w + tx;
    if (m->terrain[idx] == TERRAIN_WATER) h = 0u;
    int bid = m->bldg_at[idx];
    if (bid >= 0 && bid < m->building_count && m->buildings[bid].active) {
        const building_t* b = &m->buildings[bid];
        bool changed = false;
        for (int dy = 0; dy < (int)b->h; dy++) {
            for (int dx = 0; dx < (int)b->w; dx++) {
                int bx = b->tx + dx, by = b->ty + dy;
                if (!map_in_bounds(m, bx, by)) continue;
                int bidx = by * m->w + bx;
                if (m->height[bidx] != h) {
                    m->height[bidx] = h;
                    changed = true;
                }
            }
        }
        int vstride = m->w + 1;
        for (int vy = b->ty; vy <= b->ty + (int)b->h; vy++) {
            for (int vx = b->tx; vx <= b->tx + (int)b->w; vx++) {
                if (vx >= 0 && vx <= m->w && vy >= 0 && vy <= m->h) {
                    m->vheight[vy * vstride + vx] = (float)h;
                }
            }
        }
        if (changed) m->generation++;
        return;
    }
    if (m->height[idx] != h) {
        m->height[idx] = h;
        map_sync_vertices_around_tile(m, tx, ty);
        m->generation++;
    }
}

void map_tile_corner_heights(const map_t* m, int tx, int ty, float out_h[4]) {
    if (!out_h) return;
    if (!m || !map_in_bounds(m, tx, ty)) {
        out_h[0] = out_h[1] = out_h[2] = out_h[3] = 0.0f;
        return;
    }
    int idx = ty * m->w + tx;
    terrain_t self_t = (terrain_t)m->terrain[idx];
    if (self_t == TERRAIN_WATER) {
        out_h[0] = out_h[1] = out_h[2] = out_h[3] = 0.0f;
        return;
    }
    if (m->bldg_at[idx] >= 0 || tile_is_bridge_deck(m, tx, ty)) {
        float fh = (float)m->height[idx];
        out_h[0] = out_h[1] = out_h[2] = out_h[3] = fh;
        return;
    }

    static const int k_cdx[4] = { 0, 1, 1, 0 };
    static const int k_cdy[4] = { 0, 0, 1, 1 };
    bool self_is_road = (self_t == TERRAIN_ROAD || self_t == TERRAIN_DEPOT);
    int vstride = m->w + 1;

    for (int c = 0; c < 4; c++) {
        int vx = tx + k_cdx[c];
        int vy = ty + k_cdy[c];
        /* Cyclic 2x2 tiles sharing corner (vx, vy): 0=NW, 1=NE, 2=SE, 3=SW */
        int cx[4] = { vx - 1, vx, vx, vx - 1 };
        int cy[4] = { vy - 1, vy - 1, vy, vy };
        bool valid[4];
        int in_bounds_cnt = 0;
        for (int k = 0; k < 4; k++) {
            valid[k] = map_in_bounds(m, cx[k], cy[k]);
            if (valid[k]) in_bounds_cnt++;
        }

        int self_k = (c + 2) & 3;
        bool in_comp[4] = { false, false, false, false };
        in_comp[self_k] = true;
        for (int pass = 0; pass < 3; pass++) {
            for (int k = 0; k < 4; k++) {
                int kn = (k + 1) & 3;
                if (!valid[k] || !valid[kn]) continue;
                if (in_comp[k] == in_comp[kn]) continue;
                if (tiles_corner_linked(m, cx[k], cy[k], cx[kn], cy[kn])) {
                    in_comp[k] = true;
                    in_comp[kn] = true;
                }
            }
        }

        bool has_water = false;
        bool has_bldg = false;
        float bldg_sum = 0.0f;
        int bldg_cnt = 0;
        bool has_bridge = false;
        float bridge_sum = 0.0f;
        int bridge_cnt = 0;
        float comp_sum = 0.0f;
        int comp_cnt = 0;

        for (int k = 0; k < 4; k++) {
            if (!in_comp[k] || !valid[k]) continue;
            int nidx = cy[k] * m->w + cx[k];
            comp_cnt++;
            comp_sum += (float)m->height[nidx];
            if (m->terrain[nidx] == TERRAIN_WATER) has_water = true;
            if (m->bldg_at[nidx] >= 0) {
                has_bldg = true;
                bldg_sum += (float)m->height[nidx];
                bldg_cnt++;
            }
            if (tile_is_bridge_deck(m, cx[k], cy[k])) {
                has_bridge = true;
                bridge_sum += (float)m->height[nidx];
                bridge_cnt++;
            }
        }

        if (self_is_road && has_bridge && bridge_cnt > 0) {
            out_h[c] = bridge_sum / (float)bridge_cnt;
        } else if (has_water) {
            out_h[c] = 0.0f;
        } else if (has_bldg && bldg_cnt > 0) {
            out_h[c] = bldg_sum / (float)bldg_cnt;
        } else if (comp_cnt == in_bounds_cnt && !has_water) {
            out_h[c] = m->vheight[vy * vstride + vx];
        } else if (comp_cnt > 0) {
            out_h[c] = comp_sum / (float)comp_cnt;
        } else {
            out_h[c] = (float)m->height[idx];
        }

        if (out_h[c] < 0.0f) out_h[c] = 0.0f;
        if (out_h[c] > (float)MAP_MAX_HEIGHT) out_h[c] = (float)MAP_MAX_HEIGHT;
    }
}

float map_get_height_at(const map_t* m, float wx, float wy) {
    if (!m) return 0.0f;
    int tx = (int)floorf(wx);
    int ty = (int)floorf(wy);
    if (!map_in_bounds(m, tx, ty)) return 0.0f;

    float ch[4];
    map_tile_corner_heights(m, tx, ty, ch);
    float hc = 0.25f * (ch[0] + ch[1] + ch[2] + ch[3]);
    float fx = wx - (float)tx;
    float fy = wy - (float)ty;
    if (fx < 0.0f) fx = 0.0f;
    if (fx > 1.0f) fx = 1.0f;
    if (fy < 0.0f) fy = 0.0f;
    if (fy > 1.0f) fy = 1.0f;

    float out;
    if (fy <= fx && fx + fy <= 1.0f) {
        /* North triangle (NW, NE, C) */
        out = (1.0f - fx - fy) * ch[0] + (fx - fy) * ch[1] + (2.0f * fy) * hc;
    } else if (fx > fy && fx + fy > 1.0f) {
        /* East triangle (NE, SE, C) */
        out = (fx - fy) * ch[1] + (fx + fy - 1.0f) * ch[2] + (2.0f * (1.0f - fx)) * hc;
    } else if (fy >= fx && fx + fy >= 1.0f) {
        /* South triangle (SE, SW, C) */
        out = (fx + fy - 1.0f) * ch[2] + (fy - fx) * ch[3] + (2.0f * (1.0f - fy)) * hc;
    } else {
        /* West triangle (SW, NW, C) */
        out = (fy - fx) * ch[3] + (1.0f - fx - fy) * ch[0] + (2.0f * fx) * hc;
    }
    if (out < 0.0f) out = 0.0f;
    if (out > (float)MAP_MAX_HEIGHT) out = (float)MAP_MAX_HEIGHT;
    return out;
}

static bool vertex_touches_water(const map_t* m, int vx, int vy) {
    int cx[4] = { vx - 1, vx, vx, vx - 1 };
    int cy[4] = { vy - 1, vy - 1, vy, vy };
    for (int k = 0; k < 4; k++) {
        if (!map_in_bounds(m, cx[k], cy[k])) continue;
        if (m->terrain[cy[k] * m->w + cx[k]] == TERRAIN_WATER) return true;
    }
    return false;
}

static bool vertex_locked_for_sculpt(const map_t* m, int vx, int vy) {
    int cx[4] = { vx - 1, vx, vx, vx - 1 };
    int cy[4] = { vy - 1, vy - 1, vy, vy };
    for (int k = 0; k < 4; k++) {
        if (!map_in_bounds(m, cx[k], cy[k])) continue;
        int idx = cy[k] * m->w + cx[k];
        if (m->terrain[idx] == TERRAIN_WATER ||
            m->bldg_at[idx] >= 0 ||
            tile_is_bridge_deck(m, cx[k], cy[k])) {
            return true;
        }
    }
    return false;
}

void map_recompute_shadows(map_t* m) {
    if (!m || m->w < 1 || m->h < 1) return;
    static float tmp_sh[MAP_MAX_VERTS];
    int vw = m->w + 1;
    int vh = m->h + 1;
    const float sun_dx = -0.94f;
    const float sun_dy =  0.34f;
    const float tan_sun = 0.22f;

    for (int vy = 0; vy < vh; vy++) {
        for (int vx = 0; vx < vw; vx++) {
            float h0 = m->vheight[vy * vw + vx];
            float max_occl = 0.0f;
            for (int s = 1; s <= 18; s++) {
                float sx = (float)vx + sun_dx * (float)s;
                float sy = (float)vy + sun_dy * (float)s;
                if (sx < 0.0f || sy < 0.0f || sx > (float)m->w || sy > (float)m->h) break;
                int ix = (int)floorf(sx);
                int iy = (int)floorf(sy);
                if (ix >= m->w) ix = m->w - 1;
                if (iy >= m->h) iy = m->h - 1;
                float fx = sx - (float)ix;
                float fy = sy - (float)iy;
                float h00 = m->vheight[iy * vw + ix];
                float h10 = m->vheight[iy * vw + (ix + 1)];
                float h01 = m->vheight[(iy + 1) * vw + ix];
                float h11 = m->vheight[(iy + 1) * vw + (ix + 1)];
                float hs = (h00 * (1.0f - fx) + h10 * fx) * (1.0f - fy) +
                           (h01 * (1.0f - fx) + h11 * fx) * fy;
                float occl = hs - (h0 + (float)s * tan_sun);
                if (occl > max_occl) max_occl = occl;
            }
            float shade = max_occl * 0.48f;
            if (shade > 0.44f) shade = 0.44f;
            tmp_sh[vy * vw + vx] = 1.0f - shade;
        }
    }

    // 1-pass 3x3 smoothing for soft overcast penumbra
    for (int vy = 0; vy < vh; vy++) {
        for (int vx = 0; vx < vw; vx++) {
            float sum = 0.0f;
            int cnt = 0;
            for (int dy = -1; dy <= 1; dy++) {
                int ny = vy + dy;
                if (ny < 0 || ny >= vh) continue;
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = vx + dx;
                    if (nx < 0 || nx >= vw) continue;
                    sum += tmp_sh[ny * vw + nx];
                    cnt++;
                }
            }
            m->vshadow[vy * vw + vx] = (cnt > 0) ? (sum / (float)cnt) : 1.0f;
        }
    }
    m->light_generation = m->generation;
}

static void sculpt_spread_edge(map_t* m, int vw, int x0, int y0, int pw,
                               const uint8_t* locked, uint8_t* active,
                               int ax, int ay, int bx, int by,
                               float max_step, bool raising, bool* io_moved) {
    int la = (ay - y0) * pw + (ax - x0);
    int lb = (by - y0) * pw + (bx - x0);
    if (!active[la] && !active[lb]) return;
    int ga = ay * vw + ax;
    int gb = by * vw + bx;
    float va = m->vheight[ga];
    float vb = m->vheight[gb];
    if (raising) {
        if (!locked[lb] && va > vb + max_step + 1e-5f) {
            float nv = va - max_step;
            if (nv > (float)MAP_MAX_HEIGHT) nv = (float)MAP_MAX_HEIGHT;
            m->vheight[gb] = nv;
            active[lb] = 1u;
            *io_moved = true;
        } else if (!locked[la] && vb > va + max_step + 1e-5f) {
            float nv = vb - max_step;
            if (nv > (float)MAP_MAX_HEIGHT) nv = (float)MAP_MAX_HEIGHT;
            m->vheight[ga] = nv;
            active[la] = 1u;
            *io_moved = true;
        }
    } else {
        if (!locked[lb] && vb > va + max_step + 1e-5f) {
            float nv = va + max_step;
            if (nv < 0.0f) nv = 0.0f;
            m->vheight[gb] = nv;
            active[lb] = 1u;
            *io_moved = true;
        } else if (!locked[la] && va > vb + max_step + 1e-5f) {
            float nv = vb + max_step;
            if (nv < 0.0f) nv = 0.0f;
            m->vheight[ga] = nv;
            active[la] = 1u;
            *io_moved = true;
        }
    }
}

static void sculpt_clamp_edge(map_t* m, int vw, int x0, int y0, int pw,
                              const float* orig, const uint8_t* locked, const uint8_t* active,
                              int ax, int ay, int bx, int by,
                              float max_step, bool raising, bool* io_moved) {
    int la = (ay - y0) * pw + (ax - x0);
    int lb = (by - y0) * pw + (bx - x0);
    if (!active[la] && !active[lb]) return;
    int ga = ay * vw + ax;
    int gb = by * vw + bx;
    float va = m->vheight[ga];
    float vb = m->vheight[gb];
    if (raising) {
        if (!locked[la] && va > vb + max_step + 1e-5f) {
            float nv = vb + max_step;
            if (nv < orig[la]) nv = orig[la];
            if (nv < va - 1e-5f) {
                m->vheight[ga] = nv;
                *io_moved = true;
            }
        }
        if (!locked[lb] && vb > va + max_step + 1e-5f) {
            float nv = va + max_step;
            if (nv < orig[lb]) nv = orig[lb];
            if (nv < vb - 1e-5f) {
                m->vheight[gb] = nv;
                *io_moved = true;
            }
        }
    } else {
        if (!locked[la] && va < vb - max_step - 1e-5f) {
            float nv = vb - max_step;
            if (nv > orig[la]) nv = orig[la];
            if (nv > va + 1e-5f) {
                m->vheight[ga] = nv;
                *io_moved = true;
            }
        }
        if (!locked[lb] && vb < va - max_step - 1e-5f) {
            float nv = va - max_step;
            if (nv > orig[lb]) nv = orig[lb];
            if (nv > vb + 1e-5f) {
                m->vheight[gb] = nv;
                *io_moved = true;
            }
        }
    }
}

void map_sculpt_height(map_t* m, int tx, int ty, float delta) {
    if (!m || !map_in_bounds(m, tx, ty) || fabsf(delta) < 1e-5f) return;
    int vw = m->w + 1;
    int vh = m->h + 1;
    float cx = (float)tx + 0.5f;
    float cy = (float)ty + 0.5f;
    const float rad = 2.2f;
    const int pad = 11; /* covers full 0..8 angle-of-repose propagation (max 24x24 patch) */
    bool raising = (delta > 0.0f);

    int x0 = tx - pad;     if (x0 < 0) x0 = 0;
    int x1 = tx + 1 + pad; if (x1 >= vw) x1 = vw - 1;
    int y0 = ty - pad;     if (y0 < 0) y0 = 0;
    int y1 = ty + 1 + pad; if (y1 >= vh) y1 = vh - 1;
    int pw = x1 - x0 + 1;

    float orig[24 * 24];
    uint8_t locked[24 * 24];
    uint8_t active[24 * 24];
    for (int vy = y0; vy <= y1; vy++) {
        for (int vx = x0; vx <= x1; vx++) {
            int li = (vy - y0) * pw + (vx - x0);
            orig[li] = m->vheight[vy * vw + vx];
            bool border_lock = (vx == x0 && x0 > 0) || (vx == x1 && x1 < vw - 1) ||
                               (vy == y0 && y0 > 0) || (vy == y1 && y1 < vh - 1);
            locked[li] = (border_lock || vertex_locked_for_sculpt(m, vx, vy)) ? 1u : 0u;
            active[li] = 0u;
        }
    }

    int min_vx = tx - 2; if (min_vx < x0) min_vx = x0;
    int max_vx = tx + 3; if (max_vx > x1) max_vx = x1;
    int min_vy = ty - 2; if (min_vy < y0) min_vy = y0;
    int max_vy = ty + 3; if (max_vy > y1) max_vy = y1;

    bool changed = false;
    for (int vy = min_vy; vy <= max_vy; vy++) {
        for (int vx = min_vx; vx <= max_vx; vx++) {
            int li = (vy - y0) * pw + (vx - x0);
            if (locked[li]) continue;
            float d = hypotf((float)vx - cx, (float)vy - cy);
            if (d > rad) continue;
            float t = 1.0f - (d / rad);
            float w = t * t * (3.0f - 2.0f * t);
            float cur = m->vheight[vy * vw + vx];
            float nxt = cur + delta * w;
            if (nxt < 0.0f) nxt = 0.0f;
            if (nxt > (float)MAP_MAX_HEIGHT) nxt = (float)MAP_MAX_HEIGHT;
            if (fabsf(nxt - cur) > 1e-5f) {
                m->vheight[vy * vw + vx] = nxt;
                active[li] = 1u;
                changed = true;
            }
        }
    }

    if (!changed) return;

    // Phase 1: monotone angle-of-repose cone/basin spread across unlocked vertices (<= 0.90/edge)
    // Phase 2: monotone clamp against locked water/building/bridge/border constraints
    const float max_step = 0.90f;
    for (int pass = 0; pass < 24; pass++) {
        bool moved = false;
        if ((pass & 1) == 0) {
            for (int vy = y0; vy <= y1; vy++) {
                for (int vx = x0; vx < x1; vx++) {
                    sculpt_spread_edge(m, vw, x0, y0, pw, locked, active, vx, vy, vx + 1, vy, max_step, raising, &moved);
                }
            }
            for (int vy = y0; vy < y1; vy++) {
                for (int vx = x0; vx <= x1; vx++) {
                    sculpt_spread_edge(m, vw, x0, y0, pw, locked, active, vx, vy, vx, vy + 1, max_step, raising, &moved);
                }
            }
        } else {
            for (int vy = y1; vy >= y0; vy--) {
                for (int vx = x1 - 1; vx >= x0; vx--) {
                    sculpt_spread_edge(m, vw, x0, y0, pw, locked, active, vx, vy, vx + 1, vy, max_step, raising, &moved);
                }
            }
            for (int vy = y1 - 1; vy >= y0; vy--) {
                for (int vx = x1; vx >= x0; vx--) {
                    sculpt_spread_edge(m, vw, x0, y0, pw, locked, active, vx, vy, vx, vy + 1, max_step, raising, &moved);
                }
            }
        }
        if (!moved) break;
    }
    for (int pass = 0; pass < 24; pass++) {
        bool moved = false;
        if ((pass & 1) == 0) {
            for (int vy = y0; vy <= y1; vy++) {
                for (int vx = x0; vx < x1; vx++) {
                    sculpt_clamp_edge(m, vw, x0, y0, pw, orig, locked, active, vx, vy, vx + 1, vy, max_step, raising, &moved);
                }
            }
            for (int vy = y0; vy < y1; vy++) {
                for (int vx = x0; vx <= x1; vx++) {
                    sculpt_clamp_edge(m, vw, x0, y0, pw, orig, locked, active, vx, vy, vx, vy + 1, max_step, raising, &moved);
                }
            }
        } else {
            for (int vy = y1; vy >= y0; vy--) {
                for (int vx = x1 - 1; vx >= x0; vx--) {
                    sculpt_clamp_edge(m, vw, x0, y0, pw, orig, locked, active, vx, vy, vx + 1, vy, max_step, raising, &moved);
                }
            }
            for (int vy = y1 - 1; vy >= y0; vy--) {
                for (int vx = x1; vx >= x0; vx--) {
                    sculpt_clamp_edge(m, vw, x0, y0, pw, orig, locked, active, vx, vy, vx, vy + 1, max_step, raising, &moved);
                }
            }
        }
        if (!moved) break;
    }

    bool any_vchanged = false;
    uint8_t vchanged[24 * 24];
    for (int vy = y0; vy <= y1; vy++) {
        for (int vx = x0; vx <= x1; vx++) {
            int li = (vy - y0) * pw + (vx - x0);
            bool vc = fabsf(m->vheight[vy * vw + vx] - orig[li]) > 1e-5f;
            vchanged[li] = vc ? 1u : 0u;
            if (vc) any_vchanged = true;
        }
    }
    if (!any_vchanged) return;

    int min_tx = x0 - 1; if (min_tx < 0) min_tx = 0;
    int max_tx = x1;     if (max_tx >= m->w) max_tx = m->w - 1;
    int min_ty = y0 - 1; if (min_ty < 0) min_ty = 0;
    int max_ty = y1;     if (max_ty >= m->h) max_ty = m->h - 1;

    for (int y = min_ty; y <= max_ty; y++) {
        for (int x = min_tx; x <= max_tx; x++) {
            int idx = y * m->w + x;
            if (m->terrain[idx] == TERRAIN_WATER ||
                m->bldg_at[idx] >= 0 ||
                tile_is_bridge_deck(m, x, y)) {
                continue;
            }
            int cvx[4] = { x, x + 1, x + 1, x };
            int cvy[4] = { y, y, y + 1, y + 1 };
            bool tile_touched = false;
            float dry_sum = 0.0f;
            int dry_cnt = 0;
            float all_sum = 0.0f;
            for (int c = 0; c < 4; c++) {
                int vx = cvx[c], vy = cvy[c];
                float hval = m->vheight[vy * vw + vx];
                all_sum += hval;
                if (!vertex_touches_water(m, vx, vy)) {
                    dry_sum += hval;
                    dry_cnt++;
                }
                if (vx >= x0 && vx <= x1 && vy >= y0 && vy <= y1) {
                    if (vchanged[(vy - y0) * pw + (vx - x0)]) tile_touched = true;
                }
            }
            if (!tile_touched) continue;
            float avg = (dry_cnt > 0) ? (dry_sum / (float)dry_cnt) : (0.25f * all_sum);
            int qi = (int)lroundf(avg);
            if (qi < 0) qi = 0;
            if (qi > (int)MAP_MAX_HEIGHT) qi = (int)MAP_MAX_HEIGHT;
            m->height[idx] = (uint8_t)qi;
        }
    }
    m->generation++;
    map_recompute_shadows(m);
}

bool map_step_traversable(const map_t* m, int sx, int sy, int nx, int ny) {
    if (!m || !map_in_bounds(m, sx, sy) || !map_in_bounds(m, nx, ny)) return false;
    int hs = (int)m->height[sy * m->w + sx];
    int hn = (int)m->height[ny * m->w + nx];
    if (abs(hn - hs) > 1) return false;
    if (sx != nx && sy != ny) {
        int h1 = (int)m->height[sy * m->w + nx];
        int h2 = (int)m->height[ny * m->w + sx];
        if (abs(h1 - hs) > 1 || abs(h2 - hs) > 1 ||
            abs(h1 - hn) > 1 || abs(h2 - hn) > 1) {
            return false;
        }
    }
    return true;
}

bool map_screen_to_world_h(const map_t* m, float ix, float iy, iso_vec2_t* out_world) {
    if (!m || !out_world) return false;
    const float dh_step = 0.20f;
    const int n_steps = (int)MAP_MAX_HEIGHT * 5;
    for (int step = n_steps; step >= 0; step--) {
        float fh = (float)step * dh_step;
        iso_vec2_t wp = iso_screen_to_world(ix, iy + fh * ISO_ELEV_STEP);
        int tx = (int)floorf(wp.x);
        int ty = (int)floorf(wp.y);
        if (map_in_bounds(m, tx, ty)) {
            float sh = map_get_height_at(m, wp.x, wp.y);
            if (sh >= fh - 0.01f) {
                float lo = fh;
                float hi = fh + dh_step;
                if (hi > (float)MAP_MAX_HEIGHT) hi = (float)MAP_MAX_HEIGHT;
                iso_vec2_t best = wp;
                for (int it = 0; it < 4; it++) {
                    float mid = 0.5f * (lo + hi);
                    iso_vec2_t mp = iso_screen_to_world(ix, iy + mid * ISO_ELEV_STEP);
                    int mtx = (int)floorf(mp.x);
                    int mty = (int)floorf(mp.y);
                    if (map_in_bounds(m, mtx, mty) && map_get_height_at(m, mp.x, mp.y) >= mid) {
                        lo = mid;
                        best = mp;
                    } else {
                        hi = mid;
                    }
                }
                *out_world = best;
                return true;
            }
        }
    }
    *out_world = iso_screen_to_world(ix, iy);
    return false;
}

void map_add_depot(map_t* m, int tx, int ty, uint8_t faction) {
    if (!map_in_bounds(m, tx, ty)) return;
    int idx = ty * m->w + tx;
    m->terrain[idx] = (uint8_t)TERRAIN_DEPOT;
    m->prop_kind[idx] = (uint8_t)PROP_NONE;
    m->prop_hp[idx] = 0u;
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
                int idx = y * m->w + x;
                m->terrain[idx] = (uint8_t)t;
                if (t == TERRAIN_FOREST) populate_forest_prop(m, x, y);
                else { m->prop_kind[idx] = (uint8_t)PROP_NONE; m->prop_hp[idx] = 0u; }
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
                        m->prop_kind[idx] = (uint8_t)PROP_NONE;
                        m->prop_hp[idx] = 0u;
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

static int river_center_x(int w, int h, int y) {
    float phase = (float)y * (6.2831853f / (float)(h > 16 ? h : 16));
    return w / 2 + (int)lroundf(sinf(phase * 1.5f) * (float)(w / 14));
}

static float smooth_noise2d(float x, float y, uint32_t seed) {
    int ix = (int)floorf(x);
    int iy = (int)floorf(y);
    float fx = x - (float)ix;
    float fy = y - (float)iy;
    float ux = fx * fx * (3.0f - 2.0f * fx);
    float uy = fy * fy * (3.0f - 2.0f * fy);
    uint32_t ux0 = (uint32_t)ix + seed * 17u;
    uint32_t ux1 = ux0 + 1u;
    uint32_t uy0 = (uint32_t)iy + seed * 31u;
    uint32_t uy1 = uy0 + 1u;
    float v00 = (float)(coord_hash_u32(ux0, uy0) & 0xFFFFu) / 65535.0f;
    float v10 = (float)(coord_hash_u32(ux1, uy0) & 0xFFFFu) / 65535.0f;
    float v01 = (float)(coord_hash_u32(ux0, uy1) & 0xFFFFu) / 65535.0f;
    float v11 = (float)(coord_hash_u32(ux1, uy1) & 0xFFFFu) / 65535.0f;
    float a = v00 + (v10 - v00) * ux;
    float b = v01 + (v11 - v01) * ux;
    return a + (b - a) * uy;
}

static void try_place_trench(map_t* m, int tx, int ty) {
    if (!map_in_bounds(m, tx, ty)) return;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0) return;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t == TERRAIN_GRASS || t == TERRAIN_SAND || t == TERRAIN_MUD || t == TERRAIN_FOREST) {
        m->terrain[idx] = (uint8_t)TERRAIN_TRENCH;
        m->prop_kind[idx] = (uint8_t)PROP_NONE;
        m->prop_hp[idx] = 0u;
    }
}

static void try_place_prop(map_t* m, int tx, int ty, map_prop_t p, uint8_t hp) {
    if (!map_in_bounds(m, tx, ty)) return;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0 || m->prop_kind[idx] != PROP_NONE) return;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t == TERRAIN_GRASS || t == TERRAIN_MUD || t == TERRAIN_SAND || t == TERRAIN_RUBBLE) {
        m->prop_kind[idx] = (uint8_t)p;
        m->prop_hp[idx] = hp;
    }
}

static void try_place_urban_prop(map_t* m, int tx, int ty, map_prop_t p, uint8_t hp) {
    if (!map_in_bounds(m, tx, ty)) return;
    int idx = ty * m->w + tx;
    if (m->bldg_at[idx] >= 0 || m->prop_kind[idx] != PROP_NONE) return;
    terrain_t t = (terrain_t)m->terrain[idx];
    if (t == TERRAIN_GRASS || t == TERRAIN_MUD || t == TERRAIN_SAND || t == TERRAIN_RUBBLE || t == TERRAIN_ROAD) {
        m->prop_kind[idx] = (uint8_t)p;
        m->prop_hp[idx] = hp;
    }
}

static void finalize_map_heights_and_lighting(map_t* m) {
    int w = m->w, h = m->h;
    int vstride = w + 1;
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        if (!bl->active) continue;
        float bh = (float)map_get_height(m, bl->tx, bl->ty);
        for (int vy = bl->ty; vy <= bl->ty + (int)bl->h; vy++) {
            for (int vx = bl->tx; vx <= bl->tx + (int)bl->w; vx++) {
                if (vx >= 0 && vx <= w && vy >= 0 && vy <= h) {
                    m->vheight[vy * vstride + vx] = bh;
                }
            }
        }
    }
    for (int pass = 0; pass < 64; pass++) {
        bool changed = false;
        for (int y = 1; y < h - 1; y++) {
            for (int x = 1; x < w - 1; x++) {
                int idx = y * w + x;
                terrain_t t = (terrain_t)m->terrain[idx];
                if (t != TERRAIN_ROAD && t != TERRAIN_DEPOT) continue;
                uint8_t min_nb = m->height[idx];
                const int nbs[4] = { idx - 1, idx + 1, idx - w, idx + w };
                for (int k = 0; k < 4; k++) {
                    terrain_t nt = (terrain_t)m->terrain[nbs[k]];
                    if ((nt == TERRAIN_ROAD || nt == TERRAIN_DEPOT) && m->height[nbs[k]] < min_nb) {
                        min_nb = m->height[nbs[k]];
                    }
                }
                if (m->height[idx] > (uint8_t)(min_nb + 1u)) {
                    m->height[idx] = (uint8_t)(min_nb + 1u);
                    map_sync_vertices_around_tile(m, x, y);
                    changed = true;
                }
            }
        }
        if (!changed) break;
    }
    m->generation = 1u;
    map_recompute_shadows(m);
}

void map_generate_demo(map_t* m, int w, int h, uint32_t seed) {
    map_init(m, w, h, TERRAIN_GRASS);
    uint32_t rng = seed ? seed : 42u;

    for (int i = 0; i < m->w * m->h; i++) {
        m->variant[i] = (uint8_t)(xorshift32(&rng) & 15u);
    }

    // 1. Sand plains, muddy suburban village outskirts & mixed birch/pine/oak forests
    int n_sand = (w * h) / 750;
    if (n_sand < 6) n_sand = 6;
    for (int i = 0; i < n_sand; i++) {
        int cx = (int)(xorshift32(&rng) % (uint32_t)w);
        int cy = (int)(xorshift32(&rng) % (uint32_t)h);
        paint_blob(m, cx, cy, 4 + (int)(xorshift32(&rng) % 5u), 4 + (int)(xorshift32(&rng) % 5u), TERRAIN_SAND, &rng);
    }

    int n_mud = (w * h) / 620;
    if (n_mud < 8) n_mud = 8;
    for (int i = 0; i < n_mud; i++) {
        int cx = (int)(xorshift32(&rng) % (uint32_t)w);
        int cy = (int)(xorshift32(&rng) % (uint32_t)h);
        paint_blob(m, cx, cy, 4 + (int)(xorshift32(&rng) % 6u), 3 + (int)(xorshift32(&rng) % 5u), TERRAIN_MUD, &rng);
    }

    int n_forest = (w * h) / 1100;
    if (n_forest < 10) n_forest = 10;
    if (n_forest > 18) n_forest = 18;
    for (int i = 0; i < n_forest; i++) {
        int cx = 6 + (int)(xorshift32(&rng) % (uint32_t)(w > 12 ? w - 12 : 1));
        int cy = 6 + (int)(xorshift32(&rng) % (uint32_t)(h > 12 ? h - 12 : 1));
        paint_blob(m, cx, cy, 3 + (int)(xorshift32(&rng) % 5u), 3 + (int)(xorshift32(&rng) % 5u), TERRAIN_FOREST, &rng);
    }

    // 2. Sinusoidal north-south cold river near center
    for (int y = 0; y < h; y++) {
        int rx = river_center_x(w, h, y);
        int half_river = 2;
        for (int x = rx - half_river; x <= rx + half_river; x++) {
            if (map_in_bounds(m, x, y)) {
                int idx = y * m->w + x;
                m->terrain[idx] = (uint8_t)TERRAIN_WATER;
                m->prop_kind[idx] = (uint8_t)PROP_NONE;
                m->prop_hp[idx] = 0u;
            }
        }
        // Muddy / sandy bleak riverbanks
        if (map_in_bounds(m, rx - half_river - 1, y)) {
            int idx = y * m->w + (rx - half_river - 1);
            m->terrain[idx] = (uint8_t)((y & 1) ? TERRAIN_MUD : TERRAIN_SAND);
            m->prop_kind[idx] = (uint8_t)PROP_NONE;
        }
        if (map_in_bounds(m, rx + half_river + 1, y)) {
            int idx = y * m->w + (rx + half_river + 1);
            m->terrain[idx] = (uint8_t)((y & 1) ? TERRAIN_SAND : TERRAIN_MUD);
            m->prop_kind[idx] = (uint8_t)PROP_NONE;
        }
    }

    // 3. Organic small rocky boulder outcrops (replaces large copy-paste rock grids)
    int n_rocks = (w * h) / 600;
    if (n_rocks < 8) n_rocks = 8;
    for (int i = 0; i < n_rocks; i++) {
        int cx = 8 + (int)(xorshift32(&rng) % (uint32_t)(w > 16 ? w - 16 : 1));
        int cy = 8 + (int)(xorshift32(&rng) % (uint32_t)(h > 16 ? h - 16 : 1));
        int rw = 1 + (int)(xorshift32(&rng) % 2u);
        int rh = 1 + (int)(xorshift32(&rng) % 2u);
        for (int dy = -rh; dy <= rh; dy++) {
            for (int dx = -rw; dx <= rw; dx++) {
                int rx = cx + dx, ry = cy + dy;
                if (!map_in_bounds(m, rx, ry)) continue;
                int idx = ry * m->w + rx;
                if (m->terrain[idx] == TERRAIN_WATER) continue;
                uint32_t rv = xorshift32(&rng);
                if (dx * dx + dy * dy <= rw * rh && (rv % 3u) != 0u) {
                    m->terrain[idx] = (uint8_t)TERRAIN_ROCK;
                    m->prop_kind[idx] = (uint8_t)PROP_NONE;
                    m->prop_hp[idx] = 0u;
                } else if (m->prop_kind[idx] == PROP_NONE && (rv & 3u) == 0u) {
                    m->prop_kind[idx] = (uint8_t)PROP_BUSH;
                    m->prop_hp[idx] = 20u;
                }
            }
        }
    }

    // 4. West & East depots + road network + 3 bridges over the river
    int west_dx = (w >= 32) ? 16 : w / 4;
    int east_dx = (w >= 32) ? (w - 17) : (3 * w) / 4;
    int mid_y = h / 2;
    int bridges[3] = { (int)(h * 0.22f), mid_y, (int)(h * 0.78f) };

    for (int b = 0; b < 3; b++) {
        int by = bridges[b];
        int w_hub_x = w / 4;
        int e_hub_x = (3 * w) / 4;
        paint_road_line(m, west_dx, mid_y, w_hub_x, by, 1);
        paint_road_line(m, w_hub_x, by, e_hub_x, by, 1);
        paint_road_line(m, e_hub_x, by, east_dx, mid_y, 1);
    }
    paint_road_line(m, w / 4, bridges[0], w / 4, bridges[2], 0);
    paint_road_line(m, (3 * w) / 4, bridges[0], (3 * w) / 4, bridges[2], 0);

    // Clear 5x5 staging pads around both depots
    for (int dy = -2; dy <= 2; dy++) {
        for (int dx = -2; dx <= 2; dx++) {
            if (map_in_bounds(m, west_dx + dx, mid_y + dy)) {
                int idx = (mid_y + dy) * m->w + (west_dx + dx);
                m->terrain[idx] = (uint8_t)TERRAIN_ROAD;
                m->prop_kind[idx] = (uint8_t)PROP_NONE;
            }
            if (map_in_bounds(m, east_dx + dx, mid_y + dy)) {
                int idx = (mid_y + dy) * m->w + (east_dx + dx);
                m->terrain[idx] = (uint8_t)TERRAIN_ROAD;
                m->prop_kind[idx] = (uint8_t)PROP_NONE;
            }
        }
    }

    map_add_depot(m, west_dx, mid_y, 0u);
    map_add_depot(m, east_dx, mid_y, 1u);

    // 4b. Sculpt smooth multi-octave 0..8 rolling elevation on continuous vertex grid vheight
    //     (h=0 river channel, h=1 banks/bridges/depots, h=2..3 Vinohrady urban hills,
    //      h=4..5 rolling countryside hills & saddles, h=6..8 commanding flank ridges)
    if (w >= 32 && h >= 32) {
        static float tmp_vh[MAP_MAX_VERTS];
        int vw = w + 1;
        int vh = h + 1;
        uint32_t nseed = seed ? seed : 42u;

        for (int vy = 0; vy < vh; vy++) {
            int cy_clamped = (vy < h) ? vy : (h - 1);
            int rx = river_center_x(w, h, cy_clamped);
            for (int vx = 0; vx < vw; vx++) {
                // Check if vertex touches water
                bool touches_water = false;
                int cx4[4] = { vx - 1, vx, vx, vx - 1 };
                int cy4[4] = { vy - 1, vy - 1, vy, vy };
                for (int k = 0; k < 4; k++) {
                    if (map_in_bounds(m, cx4[k], cy4[k]) &&
                        m->terrain[cy4[k] * m->w + cx4[k]] == TERRAIN_WATER) {
                        touches_water = true;
                        break;
                    }
                }
                if (touches_water) {
                    m->vheight[vy * vw + vx] = 0.0f;
                    continue;
                }

                float dist_r = fabsf((float)vx - (float)rx);
                float fbm = 0.52f * smooth_noise2d((float)vx / 15.0f, (float)vy / 15.0f, nseed + 1u)
                          + 0.32f * smooth_noise2d((float)vx / 8.0f,  (float)vy / 8.0f,  nseed + 7u)
                          + 0.16f * smooth_noise2d((float)vx / 4.2f,  (float)vy / 4.2f,  nseed + 19u);
                float rn = smooth_noise2d((float)vx / 18.0f, (float)vy / 18.0f, nseed + 37u);
                float ridge = 1.0f - fabsf(2.0f * rn - 1.0f);

                float span = (float)w * 0.42f;
                if (span < 12.0f) span = 12.0f;
                float t_flank = (dist_r - 4.5f) / span;
                if (t_flank < 0.0f) t_flank = 0.0f;
                if (t_flank > 1.0f) t_flank = 1.0f;

                float elev;
                if (dist_r <= 5.5f) {
                    float bt = (dist_r - 2.5f) / 3.0f;
                    if (bt < 0.0f) bt = 0.0f;
                    if (bt > 1.0f) bt = 1.0f;
                    elev = 0.72f + 0.45f * bt;
                } else {
                    float base = 1.10f + 5.30f * powf(t_flank, 1.10f);
                    float undul = (fbm - 0.45f) * (3.20f + 3.00f * t_flank);
                    float crest = 1.75f * ridge * t_flank * t_flank;
                    elev = base + undul + crest;
                }

                // Sculptural Vinohrady hillside terrace rising naturally above central river valley
                float dy_mid = fabsf((float)vy - (float)mid_y);
                if (dist_r >= 6.0f && dist_r <= 20.0f && dy_mid <= 12.0f) {
                    float ur = 1.0f - (dy_mid / 12.0f);
                    float target_u = 2.1f + 1.8f * ((dist_r - 6.0f) / 14.0f);
                    elev = elev * (1.0f - 0.40f * ur) + target_u * (0.40f * ur);
                }

                // Smooth amphitheater bowls around both depot staging pads (level at 1.0)
                float dw = hypotf((float)vx - ((float)west_dx + 0.5f), (float)vy - ((float)mid_y + 0.5f));
                float de = hypotf((float)vx - ((float)east_dx + 0.5f), (float)vy - ((float)mid_y + 0.5f));
                float d_dep = (dw < de) ? dw : de;
                if (d_dep <= 4.0f) {
                    elev = 1.0f;
                } else if (d_dep < 12.0f) {
                    float dt = (d_dep - 4.0f) / 8.0f;
                    float sm = dt * dt * (3.0f - 2.0f * dt);
                    elev = 1.0f + (elev - 1.0f) * sm;
                }

                // Keep bridge approaches gently leveled at 1.0 near riverbanks
                if (dist_r <= 5.5f) {
                    for (int b = 0; b < 3; b++) {
                        if (fabsf((float)vy - ((float)bridges[b] + 0.5f)) <= 2.5f) {
                            elev = 1.0f;
                            break;
                        }
                    }
                }

                if (elev < 0.35f) elev = 0.35f;
                if (elev > (float)MAP_MAX_HEIGHT) elev = (float)MAP_MAX_HEIGHT;
                m->vheight[vy * vw + vx] = elev;
            }
        }

        // 4 weighted Laplacian smoothing passes for natural rolling contours
        for (int pass = 0; pass < 4; pass++) {
            for (int vy = 0; vy < vh; vy++) {
                for (int vx = 0; vx < vw; vx++) {
                    int vidx = vy * vw + vx;
                    bool pinned = false;
                    int cx4[4] = { vx - 1, vx, vx, vx - 1 };
                    int cy4[4] = { vy - 1, vy - 1, vy, vy };
                    for (int k = 0; k < 4; k++) {
                        if (!map_in_bounds(m, cx4[k], cy4[k])) continue;
                        int tidx = cy4[k] * m->w + cx4[k];
                        if (m->terrain[tidx] == TERRAIN_WATER || tile_is_bridge_deck(m, cx4[k], cy4[k])) {
                            pinned = true;
                            break;
                        }
                    }
                    if (!pinned &&
                        ((abs(vx - west_dx) <= 3 && abs(vy - mid_y) <= 3) ||
                         (abs(vx - east_dx) <= 3 && abs(vy - mid_y) <= 3))) {
                        pinned = true;
                    }
                    if (pinned) {
                        tmp_vh[vidx] = m->vheight[vidx];
                        continue;
                    }
                    float sum = m->vheight[vidx] * 2.0f;
                    float wsum = 2.0f;
                    if (vx > 0)      { sum += m->vheight[vidx - 1];  wsum += 1.0f; }
                    if (vx + 1 < vw) { sum += m->vheight[vidx + 1];  wsum += 1.0f; }
                    if (vy > 0)      { sum += m->vheight[vidx - vw]; wsum += 1.0f; }
                    if (vy + 1 < vh) { sum += m->vheight[vidx + vw]; wsum += 1.0f; }
                    tmp_vh[vidx] = sum / wsum;
                }
            }
            memcpy(m->vheight, tmp_vh, (size_t)(vw * vh) * sizeof(float));
        }

        // Quantize discrete tile height[] from smooth vertex corners
        for (int y = 0; y < h; y++) {
            int rx = river_center_x(w, h, y);
            for (int x = 0; x < w; x++) {
                int idx = y * m->w + x;
                terrain_t t = (terrain_t)m->terrain[idx];
                if (t == TERRAIN_WATER) {
                    m->height[idx] = 0u;
                    continue;
                }
                if (tile_is_bridge_deck(m, x, y) ||
                    (abs(x - west_dx) <= 3 && abs(y - mid_y) <= 3) ||
                    (abs(x - east_dx) <= 3 && abs(y - mid_y) <= 3)) {
                    m->height[idx] = 1u;
                    continue;
                }
                float avg = 0.25f * (
                    m->vheight[y * vw + x] + m->vheight[y * vw + (x + 1)] +
                    m->vheight[(y + 1) * vw + (x + 1)] + m->vheight[(y + 1) * vw + x]
                );
                int qi = (int)lroundf(avg);
                if (qi < 1) qi = 1;
                if (qi > (int)MAP_MAX_HEIGHT) qi = (int)MAP_MAX_HEIGHT;
                if (abs(x - rx) <= 4) qi = 1; /* keep riverbanks at h=1 for frozen-river crossings */
                m->height[idx] = (uint8_t)qi;
            }
        }

        // Enforce |dh| <= 1 along all roads, bridges, and riverbanks (symmetric ramp clamping)
        for (int pass = 0; pass < 10; pass++) {
            for (int y = 1; y < h - 1; y++) {
                for (int x = 1; x < w - 1; x++) {
                    int idx = y * m->w + x;
                    terrain_t t = (terrain_t)m->terrain[idx];
                    if (t == TERRAIN_WATER) {
                        m->height[idx] = 0u;
                        continue;
                    }
                    bool important = (t == TERRAIN_ROAD || t == TERRAIN_DEPOT);
                    if (!important) {
                        if (m->terrain[idx - 1] == TERRAIN_ROAD || m->terrain[idx + 1] == TERRAIN_ROAD ||
                            m->terrain[idx - m->w] == TERRAIN_ROAD || m->terrain[idx + m->w] == TERRAIN_ROAD ||
                            m->terrain[idx - 1] == TERRAIN_WATER || m->terrain[idx + 1] == TERRAIN_WATER ||
                            m->terrain[idx - m->w] == TERRAIN_WATER || m->terrain[idx + m->w] == TERRAIN_WATER) {
                            important = true;
                        }
                    }
                    if (!important) continue;

                    uint8_t min_nb = m->height[idx];
                    const int nbs[4] = { idx - 1, idx + 1, idx - m->w, idx + m->w };
                    for (int k = 0; k < 4; k++) {
                        if (m->height[nbs[k]] < min_nb) min_nb = m->height[nbs[k]];
                    }
                    if (m->height[idx] > (uint8_t)(min_nb + 1u)) {
                        m->height[idx] = (uint8_t)(min_nb + 1u);
                        map_sync_vertices_around_tile(m, x, y);
                    }
                }
            }
        }
    }

    // 5. Vinohrady apartment blocks, Stalingrad scarred riverfront, muddy suburban cottages,
    //    bunkers, canteens, warehouses, zigzag trenches & birch/linden roadside alleys (maps >= 48x48)
    if (w >= 48 && h >= 48) {
        int mid_rx = river_center_x(w, h, mid_y);

        // Muddy suburban belt around northern and southern bridges
        for (int b = 0; b < 3; b += 2) {
            int brx = river_center_x(w, h, bridges[b]);
            paint_blob(m, brx - 10, bridges[b] - 6, 5, 4, TERRAIN_MUD, &rng);
            paint_blob(m, brx + 10, bridges[b] + 6, 5, 4, TERRAIN_MUD, &rng);
        }
        // Re-ensure central bridge road stays clean after suburban mud blobs
        paint_road_line(m, w / 4, mid_y, (3 * w) / 4, mid_y, 1);

        // Central Vinohrady urban perimeter blocks (mix of townhouses, corner blocks & church landmark)
        static const int k_vino_offsets[14][4] = {
            /* dx from mid_rx, dy from mid_y, building_kind, variant */
            { -11, -4, BLDG_CORNER_BLOCK, 0 }, { -9, -4, BLDG_HOUSE, 1 },        { -7, -4, BLDG_HOUSE, 2 },
            { -11,  4, BLDG_HOUSE, 2 },        { -9,  4, BLDG_CORNER_BLOCK, 1 }, { -7,  4, BLDG_HOUSE, 1 },
            {   7, -4, BLDG_HOUSE, 1 },        {  9, -4, BLDG_CORNER_BLOCK, 0 }, { 11, -4, BLDG_HOUSE, 0 },
            {   7,  4, BLDG_CORNER_BLOCK, 1 }, {  9,  4, BLDG_HOUSE, 1 },        { 11,  4, BLDG_HOUSE, 2 },
            {  -9, -7, BLDG_CHURCH, 0 },       {  9,  7, BLDG_CHURCH, 0 }
        };
        for (int i = 0; i < 14; i++) {
            int bx = mid_rx + k_vino_offsets[i][0];
            int by = mid_y + k_vino_offsets[i][1];
            if (map_in_bounds(m, bx, by) && m->terrain[by * m->w + bx] == TERRAIN_ROCK) {
                m->terrain[by * m->w + bx] = (uint8_t)TERRAIN_GRASS;
            }
            int bid = map_add_building(m, bx, by, (building_kind_t)k_vino_offsets[i][2],
                                       (uint8_t)DEPOT_FACTION_NEUTRAL, (uint8_t)k_vino_offsets[i][3]);
            // Pre-scar two riverfront Vinohrady buildings into Stalingrad skeletal shells!
            if (bid >= 0 && (i == 2 || i == 6)) {
                m->buildings[bid].hp = m->buildings[bid].hp_max * 0.28f; /* Stage 2 SHELL */
            }
            // Add low courtyard stone wall / garden fence / sandbags beside urban houses
            try_place_prop(m, bx, by + (k_vino_offsets[i][1] < 0 ? -1 : 1),
                           (i % 3 == 0) ? PROP_SANDBAGS : ((i & 1) ? PROP_WALL : PROP_FENCE),
                           (i % 3 == 0) ? 45u : ((i & 1) ? 75u : 40u));
        }

        // 2 Industrial 2x2 Brick Factories (Stalingrad riverfront/industrial anchors)
        static const int k_fac_pts[2][3] = {
            { -15,  7, 0 },
            {  13, -8, 1 }
        };
        for (int f = 0; f < 2; f++) {
            int fx = mid_rx + k_fac_pts[f][0];
            int fy = mid_y + k_fac_pts[f][1];
            for (int dy = 0; dy < 2; dy++) {
                for (int dx = 0; dx < 2; dx++) {
                    if (map_in_bounds(m, fx + dx, fy + dy) && m->terrain[(fy + dy) * m->w + (fx + dx)] == TERRAIN_ROCK) {
                        m->terrain[(fy + dy) * m->w + (fx + dx)] = (uint8_t)TERRAIN_RUBBLE;
                    }
                }
            }
            (void)map_add_building(m, fx, fy, BLDG_FACTORY, (uint8_t)k_fac_pts[f][2], 0u);
        }

        // Pre-battle Stalingrad scrap metal, craters & rubble pockets near central bridgehead
        static const int k_scar_pts[6][2] = {
            { -6, -3 }, { -6, 3 }, { 6, -3 }, { 6, 3 }, { 8, -2 }, { -8, 2 }
        };
        for (int i = 0; i < 6; i++) {
            int sx = mid_rx + k_scar_pts[i][0];
            int sy = mid_y + k_scar_pts[i][1];
            if (map_in_bounds(m, sx, sy) && m->bldg_at[sy * m->w + sx] < 0 && m->terrain[sy * m->w + sx] != TERRAIN_WATER) {
                m->terrain[sy * m->w + sx] = (uint8_t)TERRAIN_RUBBLE;
                map_add_scrap(m, sx, sy, 45);
            }
        }
        map_create_crater(m, mid_rx - 5, mid_y - 2);
        map_create_crater(m, mid_rx + 5, mid_y + 2);

        // 6 East concrete bunkers anchoring all 3 bridgeheads + sandbag firing revetments!
        for (int b = 0; b < 3; b++) {
            int by = bridges[b];
            int brx = river_center_x(w, h, by);
            int b_ys[2] = { by - 3, by + 3 };
            for (int k = 0; k < 2; k++) {
                int bx = brx + 5;
                int yy = b_ys[k];
                if (map_in_bounds(m, bx, yy) && m->terrain[yy * m->w + bx] == TERRAIN_ROCK) {
                    m->terrain[yy * m->w + bx] = (uint8_t)TERRAIN_MUD;
                }
                (void)map_add_building(m, bx, yy, BLDG_BUNKER, 1u, 0u);
                try_place_prop(m, bx - 1, yy, PROP_SANDBAGS, 50u);
                try_place_prop(m, brx - 5, yy, PROP_SANDBAGS, 50u);
            }
        }

        // Muddy suburban rural cottages & barns around north & south bridges
        for (int b = 0; b < 3; b += 2) {
            int by = bridges[b];
            int brx = river_center_x(w, h, by);
            static const int k_cot[4][3] = {
                { -9, -4, BLDG_COTTAGE }, { -8, 5, BLDG_BARN },
                {  9, -5, BLDG_BARN },    { 10, 4, BLDG_COTTAGE }
            };
            for (int k = 0; k < 4; k++) {
                int cx = brx + k_cot[k][0];
                int cy = by + k_cot[k][1];
                if (map_in_bounds(m, cx, cy) && m->terrain[cy * m->w + cx] == TERRAIN_ROCK) {
                    m->terrain[cy * m->w + cx] = (uint8_t)TERRAIN_MUD;
                }
                (void)map_add_building(m, cx, cy, (building_kind_t)k_cot[k][2], (uint8_t)DEPOT_FACTION_NEUTRAL, (uint8_t)(k & 1));
                try_place_prop(m, cx + 1, cy, PROP_FENCE, 35u);
                try_place_prop(m, cx - 1, cy + 1, PROP_BUSH, 20u);
                try_place_prop(m, cx + ((k & 1) ? 2 : -2), cy, PROP_HAYSTACK, 30u);
                try_place_prop(m, cx, cy + ((k_cot[k][1] < 0) ? -2 : 2), PROP_HAYSTACK, 30u);
            }
            // Rural dirt tracks connecting northern & southern cottages/barns back to main bridge roads
            paint_road_line(m, brx - 9, by - 3, brx - 9, by, 0);
            paint_road_line(m, brx + 9, by + 3, brx + 9, by, 0);
        }

        // 2 Field Canteens (west faction 0 behind town, east faction 1 behind defense line)
        (void)map_add_building(m, mid_rx - 16, mid_y - 3, BLDG_CANTEEN, 0u, 0u);
        (void)map_add_building(m, mid_rx + 16, mid_y + 3, BLDG_CANTEEN, 1u, 0u);

        // 4 Rear 2x2 Warehouses (2 west faction 0, 2 east faction 1, outside depot staging pads)
        (void)map_add_building(m, west_dx + 5, mid_y - 6, BLDG_WAREHOUSE, 0u, 0u);
        (void)map_add_building(m, west_dx + 5, mid_y + 5, BLDG_WAREHOUSE, 0u, 0u);
        (void)map_add_building(m, east_dx - 7, mid_y - 6, BLDG_WAREHOUSE, 1u, 0u);
        (void)map_add_building(m, east_dx - 7, mid_y + 5, BLDG_WAREHOUSE, 1u, 0u);

        // Connected zigzag trench networks (continuous orthogonal/traverse segments!)
        for (int y = 10; y < h - 10; y++) {
            int rx = river_center_x(w, h, y);
            int zig = ((y / 4) & 1) ? 1 : 0;
            int prev_zig = (((y - 1) / 4) & 1) ? 1 : 0;
            try_place_trench(m, rx + 5 + zig, y);
            if (zig != prev_zig) {
                // Connect zigzag corner orthogonally so trench line stays unbroken!
                try_place_trench(m, rx + 5 + prev_zig, y);
            }
            if ((y % 6) == 0) try_place_trench(m, rx + 6 + zig, y);
            if (y > mid_y - 20 && y < mid_y + 20) {
                try_place_trench(m, rx - 6 - zig, y);
                if (zig != prev_zig) try_place_trench(m, rx - 6 - prev_zig, y);
            }
        }

        // Roadside birch & linden alleys + telegraph poles flanking main horizontal bridge avenues
        for (int b = 0; b < 3; b++) {
            int by = bridges[b];
            int step_i = 0;
            for (int x = w / 4 + 2; x <= (3 * w) / 4 - 2; x += 3, step_i++) {
                int rx = river_center_x(w, h, by);
                if (abs(x - rx) <= 4) continue;
                map_prop_t alley = (b == 1) ? PROP_ALLEY_LINDEN : PROP_ALLEY_BIRCH;
                if ((step_i % 3) == 0) {
                    try_place_prop(m, x, by - 2, PROP_POLE, 25u);
                    try_place_prop(m, x, by + 2, alley, 40u);
                } else {
                    try_place_prop(m, x, by - 2, alley, 40u);
                    try_place_prop(m, x, by + 2, ((step_i % 4) == 2) ? PROP_POLE : alley, 40u);
                }
            }
        }

        // Riverbank reeds & scattered wild bushes across meadows/hills for organic detail & light cover
        for (int y = 4; y < h - 4; y += 2) {
            int rx = river_center_x(w, h, y);
            if ((xorshift32(&rng) % 3u) != 0u) try_place_prop(m, rx - 3, y, PROP_REEDS, 12u);
            if ((xorshift32(&rng) % 3u) != 0u) try_place_prop(m, rx + 3, y, PROP_REEDS, 12u);
        }
        int n_bushes = (w * h) / 140;
        for (int i = 0; i < n_bushes; i++) {
            int bx = 4 + (int)(xorshift32(&rng) % (uint32_t)(w - 8));
            int by = 4 + (int)(xorshift32(&rng) % (uint32_t)(h - 8));
            try_place_prop(m, bx, by, PROP_BUSH, 20u);
        }

        // Bridge entrance bollards flanking all 3 river crossings
        for (int b = 0; b < 3; b++) {
            int by = bridges[b];
            int brx = river_center_x(w, h, by);
            static const int k_bp[4][2] = { { -3, -2 }, { -3, 2 }, { 3, -2 }, { 3, 2 } };
            for (int k = 0; k < 4; k++) {
                int px = brx + k_bp[k][0], py = by + k_bp[k][1];
                if (map_in_bounds(m, px, py)) {
                    int pidx = py * m->w + px;
                    if (m->bldg_at[pidx] < 0 && m->terrain[pidx] != TERRAIN_WATER) {
                        m->prop_kind[pidx] = (uint8_t)PROP_BRIDGE_POST;
                        m->prop_hp[pidx] = 25u;
                    }
                }
            }
        }

        // Low fieldstone terrace walls along Vinohrady hills & mid-elevation rural contours
        for (int y = 6; y < h - 6; y += 2) {
            for (int x = 6; x < w - 6; x += 3) {
                int idx = y * m->w + x;
                if (m->bldg_at[idx] >= 0 || m->prop_kind[idx] != PROP_NONE) continue;
                terrain_t t = (terrain_t)m->terrain[idx];
                if (t != TERRAIN_GRASS && t != TERRAIN_SAND) continue;
                uint8_t eh = m->height[idx];
                if (eh >= 2u && eh <= 4u && (xorshift32(&rng) % 7u) == 0u) {
                    bool slope_edge = (m->height[idx - 1] != eh || m->height[idx + 1] != eh ||
                                       m->height[idx - m->w] != eh || m->height[idx + m->w] != eh);
                    if (slope_edge) {
                        try_place_prop(m, x, y, PROP_STONE_WALL, 65u);
                    }
                }
            }
        }

        // Fallen logs near forest margins, mossy hillside boulders & lush tall meadow grass/heather
        for (int y = 4; y < h - 4; y++) {
            for (int x = 4; x < w - 4; x++) {
                int idx = y * m->w + x;
                if (m->bldg_at[idx] >= 0 || m->prop_kind[idx] != PROP_NONE) continue;
                terrain_t t = (terrain_t)m->terrain[idx];
                if (t != TERRAIN_GRASS && t != TERRAIN_SAND && t != TERRAIN_MUD) continue;
                uint32_t rv = xorshift32(&rng);
                bool near_forest = (m->terrain[idx - 1] == TERRAIN_FOREST || m->terrain[idx + 1] == TERRAIN_FOREST ||
                                    m->terrain[idx - m->w] == TERRAIN_FOREST || m->terrain[idx + m->w] == TERRAIN_FOREST);
                bool near_rock   = (m->terrain[idx - 1] == TERRAIN_ROCK || m->terrain[idx + 1] == TERRAIN_ROCK ||
                                    m->terrain[idx - m->w] == TERRAIN_ROCK || m->terrain[idx + m->w] == TERRAIN_ROCK);
                if (near_forest && (rv % 19u) == 0u) {
                    try_place_prop(m, x, y, PROP_LOG, 35u);
                } else if ((near_rock || m->height[idx] >= 4u) && (rv % 37u) == 0u) {
                    try_place_prop(m, x, y, PROP_BOULDER, 0u);
                } else if (t == TERRAIN_GRASS && (rv % 29u) == 0u) {
                    try_place_prop(m, x, y, PROP_TALL_GRASS, 10u);
                }
            }
        }

        // Expanded multi-block Vinohrady city quarters, plazas & street furniture on maps >= 96x96
        if (w >= 96 && h >= 96) {
            static const int k_vino_ext[14][4] = {
                { -13, -7, BLDG_CORNER_BLOCK, 1 }, { -11, -7, BLDG_HOUSE, 3 }, { -7, -7, BLDG_HOUSE, 0 },
                { -13,  7, BLDG_HOUSE, 3 },        { -11,  7, BLDG_HOUSE, 1 }, { -7,  7, BLDG_CORNER_BLOCK, 0 },
                {   7, -7, BLDG_CORNER_BLOCK, 0 }, {  11, -7, BLDG_HOUSE, 3 }, { 13, -7, BLDG_HOUSE, 2 },
                {   7,  7, BLDG_HOUSE, 3 },        {  11,  7, BLDG_HOUSE, 0 }, { 13,  7, BLDG_CORNER_BLOCK, 1 },
                { -13, -4, BLDG_HOUSE, 3 },        {  13,  4, BLDG_HOUSE, 3 }
            };
            for (int i = 0; i < 14; i++) {
                int bx = mid_rx + k_vino_ext[i][0];
                int by = mid_y + k_vino_ext[i][1];
                if (!map_in_bounds(m, bx, by)) continue;
                int bidx = by * m->w + bx;
                if (m->terrain[bidx] == TERRAIN_ROCK || m->terrain[bidx] == TERRAIN_FOREST) {
                    m->terrain[bidx] = (uint8_t)TERRAIN_GRASS;
                    m->prop_kind[bidx] = (uint8_t)PROP_NONE;
                }
                int bid = map_add_building(m, bx, by, (building_kind_t)k_vino_ext[i][2],
                                           (uint8_t)DEPOT_FACTION_NEUTRAL, (uint8_t)k_vino_ext[i][3]);
                if (bid >= 0 && (i == 2 || i == 6)) {
                    m->buildings[bid].hp = m->buildings[bid].hp_max * 0.28f; /* riverfront Stalingrad shell */
                }
            }
            // Cobble urban side-streets & plazas with fountains, kiosks, streetlamps & barricades
            paint_road_line(m, mid_rx - 14, mid_y - 5, mid_rx - 6, mid_y - 5, 0);
            paint_road_line(m, mid_rx - 14, mid_y + 5, mid_rx - 6, mid_y + 5, 0);
            paint_road_line(m, mid_rx + 6,  mid_y - 5, mid_rx + 14, mid_y - 5, 0);
            paint_road_line(m, mid_rx + 6,  mid_y + 5, mid_rx + 14, mid_y + 5, 0);
            try_place_urban_prop(m, mid_rx - 10, mid_y - 6, PROP_FOUNTAIN, 90u);
            try_place_urban_prop(m, mid_rx + 10, mid_y + 6, PROP_FOUNTAIN, 90u);
            try_place_urban_prop(m, mid_rx - 12, mid_y - 5, PROP_KIOSK, 55u);
            try_place_urban_prop(m, mid_rx + 12, mid_y + 5, PROP_KIOSK, 55u);
            try_place_urban_prop(m, mid_rx - 5,  mid_y - 1, PROP_BARRICADE, 65u);
            try_place_urban_prop(m, mid_rx + 5,  mid_y + 1, PROP_BARRICADE, 65u);
            try_place_urban_prop(m, river_center_x(w, h, bridges[0]) - 5, bridges[0], PROP_BARRICADE, 65u);
            try_place_urban_prop(m, river_center_x(w, h, bridges[2]) + 5, bridges[2], PROP_BARRICADE, 65u);
            for (int sx = mid_rx - 14; sx <= mid_rx + 14; sx += 4) {
                if (abs(sx - mid_rx) <= 4) continue;
                try_place_urban_prop(m, sx, mid_y - 2, PROP_STREETLAMP, 20u);
                try_place_urban_prop(m, sx, mid_y + 2, PROP_STREETLAMP, 20u);
            }
        }

        // Re-ensure all building vertex rings stay perfectly level and rural tracks step cleanly (|dh| <= 1)
        finalize_map_heights_and_lighting(m);
        return;
    }

    m->generation = 1u;
    map_recompute_shadows(m);
}

static void scatter_organic_landscape_props(map_t* m, uint32_t* rng) {
    int w = m->w, h = m->h;
    int n_bushes = (w * h) / 150;
    for (int i = 0; i < n_bushes; i++) {
        int bx = 4 + (int)(xorshift32(rng) % (uint32_t)(w - 8));
        int by = 4 + (int)(xorshift32(rng) % (uint32_t)(h - 8));
        try_place_prop(m, bx, by, PROP_BUSH, 20u);
    }
    for (int y = 4; y < h - 4; y++) {
        for (int x = 4; x < w - 4; x++) {
            int idx = y * w + x;
            if (m->bldg_at[idx] >= 0 || m->prop_kind[idx] != PROP_NONE) continue;
            terrain_t t = (terrain_t)m->terrain[idx];
            if (t != TERRAIN_GRASS && t != TERRAIN_SAND && t != TERRAIN_MUD) continue;
            uint32_t rv = xorshift32(rng);
            bool near_forest = (m->terrain[idx - 1] == TERRAIN_FOREST || m->terrain[idx + 1] == TERRAIN_FOREST ||
                                m->terrain[idx - w] == TERRAIN_FOREST || m->terrain[idx + w] == TERRAIN_FOREST);
            bool near_rock   = (m->terrain[idx - 1] == TERRAIN_ROCK || m->terrain[idx + 1] == TERRAIN_ROCK ||
                                m->terrain[idx - w] == TERRAIN_ROCK || m->terrain[idx + w] == TERRAIN_ROCK);
            if (near_forest && (rv % 19u) == 0u) {
                try_place_prop(m, x, y, PROP_LOG, 35u);
            } else if ((near_rock || m->height[idx] >= 4u) && (rv % 35u) == 0u) {
                try_place_prop(m, x, y, PROP_BOULDER, 0u);
            } else if (t == TERRAIN_GRASS && (rv % 29u) == 0u) {
                try_place_prop(m, x, y, PROP_TALL_GRASS, 10u);
            }
        }
    }
}

static void clear_staging_pad(map_t* m, int cx, int cy, int rad) {
    for (int dy = -rad; dy <= rad; dy++) {
        for (int dx = -rad; dx <= rad; dx++) {
            int nx = cx + dx, ny = cy + dy;
            if (!map_in_bounds(m, nx, ny)) continue;
            int idx = ny * m->w + nx;
            if (m->bldg_at[idx] >= 0) continue;
            if (m->terrain[idx] != TERRAIN_DEPOT) {
                m->terrain[idx] = (uint8_t)TERRAIN_ROAD;
                m->prop_kind[idx] = (uint8_t)PROP_NONE;
                m->prop_hp[idx] = 0u;
            }
        }
    }
}

static void smooth_and_quantize_vheight(map_t* m, int passes, const int pins[][3], int pin_cnt) {
    static float tmp_vh[MAP_MAX_VERTS];
    int w = m->w, h = m->h;
    int vw = w + 1, vh = h + 1;
    for (int pass = 0; pass < passes; pass++) {
        for (int vy = 0; vy < vh; vy++) {
            for (int vx = 0; vx < vw; vx++) {
                int vidx = vy * vw + vx;
                bool pinned = false;
                int cx4[4] = { vx - 1, vx, vx, vx - 1 };
                int cy4[4] = { vy - 1, vy - 1, vy, vy };
                for (int k = 0; k < 4; k++) {
                    if (!map_in_bounds(m, cx4[k], cy4[k])) continue;
                    int tidx = cy4[k] * w + cx4[k];
                    if (m->terrain[tidx] == TERRAIN_WATER || tile_is_bridge_deck(m, cx4[k], cy4[k])) {
                        pinned = true;
                        break;
                    }
                }
                for (int p = 0; p < pin_cnt && !pinned; p++) {
                    if (abs(vx - pins[p][0]) <= pins[p][2] && abs(vy - pins[p][1]) <= pins[p][2]) {
                        pinned = true;
                    }
                }
                if (pinned) {
                    tmp_vh[vidx] = m->vheight[vidx];
                    continue;
                }
                float sum = m->vheight[vidx] * 2.0f;
                float wsum = 2.0f;
                if (vx > 0)      { sum += m->vheight[vidx - 1];  wsum += 1.0f; }
                if (vx + 1 < vw) { sum += m->vheight[vidx + 1];  wsum += 1.0f; }
                if (vy > 0)      { sum += m->vheight[vidx - vw]; wsum += 1.0f; }
                if (vy + 1 < vh) { sum += m->vheight[vidx + vw]; wsum += 1.0f; }
                tmp_vh[vidx] = sum / wsum;
            }
        }
        memcpy(m->vheight, tmp_vh, (size_t)(vw * vh) * sizeof(float));
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int idx = y * w + x;
            if (m->terrain[idx] == TERRAIN_WATER) {
                m->height[idx] = 0u;
                continue;
            }
            float avg = 0.25f * (
                m->vheight[y * vw + x] + m->vheight[y * vw + (x + 1)] +
                m->vheight[(y + 1) * vw + (x + 1)] + m->vheight[(y + 1) * vw + x]
            );
            int qi = (int)lroundf(avg);
            if (qi < 1) qi = 1;
            if (qi > (int)MAP_MAX_HEIGHT) qi = (int)MAP_MAX_HEIGHT;
            m->height[idx] = (uint8_t)qi;
        }
    }
}

void map_generate_campaign(map_t* m, int mission_idx, int w, int h, uint32_t seed, campaign_map_layout_t* out_layout) {
    campaign_map_layout_t lay;
    memset(&lay, 0, sizeof(lay));

    if (mission_idx <= 0) {
        // OP.01 BRIDGEHEAD (W -> E): enriched Vinohrady urban river crossing
        map_generate_demo(m, w, h, seed);
        int west_dx = (w >= 32) ? 16 : w / 4;
        int east_dx = (w >= 32) ? (w - 17) : (3 * w) / 4;
        int mid_y = h / 2;
        lay.hq_tx[0] = (int16_t)(west_dx - 3);   lay.hq_ty[0] = (int16_t)(mid_y - 1);
        lay.brk_tx[0] = (int16_t)(west_dx - 3);  lay.brk_ty[0] = (int16_t)(mid_y - 8);
        lay.tfac_tx[0] = (int16_t)(west_dx - 3); lay.tfac_ty[0] = (int16_t)(mid_y + 6);
        lay.rally_tx[0] = (int16_t)(w / 2 - 14); lay.rally_ty[0] = (int16_t)mid_y;

        lay.hq_tx[1] = (int16_t)(east_dx + 2);   lay.hq_ty[1] = (int16_t)(mid_y - 1);
        lay.brk_tx[1] = (int16_t)(east_dx + 2);  lay.brk_ty[1] = (int16_t)(mid_y - 8);
        lay.tfac_tx[1] = (int16_t)(east_dx + 2); lay.tfac_ty[1] = (int16_t)(mid_y + 6);
        lay.rally_tx[1] = (int16_t)(w / 2 + 14); lay.rally_ty[1] = (int16_t)mid_y;

        lay.forward_tx = (int16_t)(w / 2 + 8);   lay.forward_ty = (int16_t)mid_y;
        lay.forward_enemy_units = 14;
        lay.extra_enemy_bunkers = 3;
        if (out_layout) *out_layout = lay;
        return;
    }

    map_init(m, w, h, TERRAIN_GRASS);
    uint32_t rng = seed ? seed : (uint32_t)(100u + mission_idx * 97u);
    for (int i = 0; i < w * h; i++) m->variant[i] = (uint8_t)(xorshift32(&rng) & 15u);
    int vw = w + 1, vh = h + 1;
    int mid_x = w / 2, mid_y = h / 2;

    if (mission_idx == 1) {
        // OP.02 FOREST SALIENT (SW -> NE, NO river): deep woodland & central mud marsh + twin flank highways
        for (int i = 0; i < 24; i++) {
            int cx = 10 + (int)(xorshift32(&rng) % (uint32_t)(w - 20));
            int cy = 10 + (int)(xorshift32(&rng) % (uint32_t)(h - 20));
            paint_blob(m, cx, cy, 5 + (int)(xorshift32(&rng) % 6u), 5 + (int)(xorshift32(&rng) % 6u), TERRAIN_FOREST, &rng);
        }
        // Heavy central woodland & boggy mud salient
        for (int k = -2; k <= 2; k++) {
            paint_blob(m, mid_x + k * 9, mid_y - k * 8, 9, 8, TERRAIN_MUD, &rng);
            paint_blob(m, mid_x + k * 10 + 4, mid_y + k * 7, 8, 7, TERRAIN_FOREST, &rng);
        }
        for (int i = 0; i < 10; i++) {
            int cx = 12 + (int)(xorshift32(&rng) % (uint32_t)(w - 24));
            int cy = 12 + (int)(xorshift32(&rng) % (uint32_t)(h - 24));
            paint_blob(m, cx, cy, 4, 4, TERRAIN_SAND, &rng);
        }

        int sw_x = 20, sw_y = h - 22;
        int ne_x = w - 22, ne_y = 20;
        int nw_x = w / 4 + 4, nw_y = h / 4 + 4;
        int se_x = (3 * w) / 4 - 4, se_y = (3 * h) / 4 - 4;

        // Twin paved flank highways (SW->NW->NE and SW->SE->NE) + center logging track
        paint_road_line(m, sw_x, sw_y, nw_x, nw_y, 1);
        paint_road_line(m, nw_x, nw_y, ne_x, ne_y, 1);
        paint_road_line(m, sw_x, sw_y, se_x, se_y, 1);
        paint_road_line(m, se_x, se_y, ne_x, ne_y, 1);
        paint_road_line(m, nw_x, nw_y, mid_x, mid_y, 0);
        paint_road_line(m, mid_x, mid_y, se_x, se_y, 0);
        paint_road_line(m, sw_x + 12, sw_y - 12, mid_x, mid_y, 0);
        paint_road_line(m, mid_x, mid_y, ne_x - 12, ne_y + 12, 0);

        clear_staging_pad(m, sw_x, sw_y, 4);
        clear_staging_pad(m, ne_x, ne_y, 4);
        clear_staging_pad(m, mid_x, mid_y, 3);
        map_add_depot(m, sw_x + 5, sw_y - 4, 0u);
        map_add_depot(m, ne_x - 5, ne_y + 4, 1u);
        map_add_depot(m, mid_x, mid_y, (uint8_t)DEPOT_FACTION_NEUTRAL);

        // Rolling forested valley elevation (flank ridges h=4..6, central bog h=1..2)
        for (int vy = 0; vy < vh; vy++) {
            for (int vx = 0; vx < vw; vx++) {
                float fbm = 0.55f * smooth_noise2d((float)vx / 18.0f, (float)vy / 18.0f, rng + 11u)
                          + 0.45f * smooth_noise2d((float)vx / 9.0f,  (float)vy / 9.0f,  rng + 29u);
                float d_diag = fabsf((float)(vx + vy) - (float)(w + h) * 0.5f) / (float)w;
                float elev = 1.2f + d_diag * 4.2f + (fbm - 0.45f) * 2.6f;
                if (hypotf((float)(vx - sw_x), (float)(vy - sw_y)) < 14.0f ||
                    hypotf((float)(vx - ne_x), (float)(vy - ne_y)) < 14.0f ||
                    hypotf((float)(vx - mid_x), (float)(vy - mid_y)) < 10.0f) {
                    elev = 1.5f;
                }
                if (elev < 1.0f) elev = 1.0f;
                if (elev > 6.0f) elev = 6.0f;
                m->vheight[vy * vw + vx] = elev;
            }
        }
        const int pins[3][3] = { { sw_x, sw_y, 8 }, { ne_x, ne_y, 8 }, { mid_x, mid_y, 6 } };
        smooth_and_quantize_vheight(m, 4, pins, 3);

        // Central stone logging village + trenches + bunkers (salient)
        static const int k_cen[10][3] = {
            { -5, -4, BLDG_HOUSE }, { -2, -5, BLDG_CHURCH }, { 4, -4, BLDG_COTTAGE },
            { -5,  4, BLDG_BARN },  {  4,  4, BLDG_HOUSE },  { 6,  0, BLDG_COTTAGE },
            { -6,  0, BLDG_BUNKER },{  0, -6, BLDG_BUNKER }, { 6,  5, BLDG_BUNKER },
            {  0,  6, BLDG_BUNKER }
        };
        for (int i = 0; i < 10; i++) {
            uint8_t fac = (k_cen[i][2] == BLDG_BUNKER) ? 1u : (uint8_t)DEPOT_FACTION_NEUTRAL;
            (void)map_add_building(m, mid_x + k_cen[i][0], mid_y + k_cen[i][1],
                                   (building_kind_t)k_cen[i][2], fac, (uint8_t)(i & 3));
        }
        for (int d = -10; d <= 10; d++) {
            try_place_trench(m, mid_x + d, mid_y + 9 - (abs(d) / 3));
            try_place_trench(m, mid_x - 9 + (abs(d) / 3), mid_y + d);
        }
        try_place_urban_prop(m, mid_x - 3, mid_y + 3, PROP_BARRICADE, 65u);
        try_place_urban_prop(m, mid_x + 3, mid_y - 3, PROP_BARRICADE, 65u);
        try_place_urban_prop(m, mid_x + 2, mid_y + 2, PROP_KIOSK, 55u);
        try_place_urban_prop(m, mid_x - 2, mid_y - 2, PROP_STREETLAMP, 20u);

        // NW & SE flank hamlets (cottages, barns, factories, neutral warehouses)
        int hams[2][2] = { { nw_x, nw_y }, { se_x, se_y } };
        for (int hi = 0; hi < 2; hi++) {
            int hx = hams[hi][0], hy = hams[hi][1];
            (void)map_add_building(m, hx - 5, hy - 4, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
            (void)map_add_building(m, hx + 4, hy + 3, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
            (void)map_add_building(m, hx - 4, hy + 4, BLDG_COTTAGE,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
            (void)map_add_building(m, hx + 4, hy - 4, BLDG_BARN,      (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
            (void)map_add_building(m, hx - 7, hy + 1, BLDG_HOUSE,     (uint8_t)DEPOT_FACTION_NEUTRAL, (uint8_t)(hi * 2));
            (void)map_add_building(m, hx + 7, hy - 1, BLDG_HOUSE,     (uint8_t)DEPOT_FACTION_NEUTRAL, (uint8_t)(hi * 2 + 1));
            try_place_urban_prop(m, hx, hy + 2, PROP_BARRICADE, 65u);
            try_place_urban_prop(m, hx - 2, hy - 2, PROP_STREETLAMP, 20u);
            try_place_prop(m, hx + 6, hy - 3, PROP_HAYSTACK, 30u);
            try_place_prop(m, hx - 6, hy + 4, PROP_FENCE, 35u);
        }
        (void)map_add_building(m, sw_x + 12, sw_y - 2, BLDG_CANTEEN, 0u, 0u);
        (void)map_add_building(m, ne_x - 12, ne_y + 2, BLDG_CANTEEN, 1u, 0u);
        (void)map_add_building(m, sw_x + 9,  sw_y - 10, BLDG_WAREHOUSE, 0u, 0u);
        (void)map_add_building(m, ne_x - 11, ne_y + 9,  BLDG_WAREHOUSE, 1u, 0u);

        scatter_organic_landscape_props(m, &rng);
        finalize_map_heights_and_lighting(m);

        lay.hq_tx[0] = (int16_t)(sw_x - 2);   lay.hq_ty[0] = (int16_t)(sw_y - 1);
        lay.brk_tx[0] = (int16_t)(sw_x - 8);  lay.brk_ty[0] = (int16_t)(sw_y - 7);
        lay.tfac_tx[0] = (int16_t)(sw_x + 5); lay.tfac_ty[0] = (int16_t)(sw_y + 4);
        lay.rally_tx[0] = (int16_t)(w / 3);   lay.rally_ty[0] = (int16_t)((2 * h) / 3);

        lay.hq_tx[1] = (int16_t)(ne_x);       lay.hq_ty[1] = (int16_t)(ne_y - 1);
        lay.brk_tx[1] = (int16_t)(ne_x - 7);  lay.brk_ty[1] = (int16_t)(ne_y - 6);
        lay.tfac_tx[1] = (int16_t)(ne_x + 5); lay.tfac_ty[1] = (int16_t)(ne_y + 6);
        lay.rally_tx[1] = (int16_t)((2 * w) / 3); lay.rally_ty[1] = (int16_t)(h / 3);

        lay.forward_tx = (int16_t)mid_x;      lay.forward_ty = (int16_t)mid_y;
        lay.forward_enemy_units = 24;
        lay.extra_enemy_bunkers = 4;
    } else if (mission_idx == 2) {
        // OP.03 IRON FROST (S -> N): wide frozen central lake + fortified central industrial island
        for (int i = 0; i < 16; i++) {
            int cx = 10 + (int)(xorshift32(&rng) % (uint32_t)(w - 20));
            int cy = 10 + (int)(xorshift32(&rng) % (uint32_t)(h - 20));
            paint_blob(m, cx, cy, 5, 4, TERRAIN_FOREST, &rng);
        }
        // Carve broad E-W frozen lake (~28 tiles N-S)
        for (int x = 0; x < w; x++) {
            float wave = sinf((float)x * 0.08f) * 3.5f;
            int y0 = mid_y - 15 + (int)lroundf(wave);
            int y1 = mid_y + 15 + (int)lroundf(wave * 0.7f);
            for (int y = y0; y <= y1; y++) {
                if (!map_in_bounds(m, x, y)) continue;
                int idx = y * w + x;
                m->terrain[idx] = (uint8_t)TERRAIN_WATER;
                m->prop_kind[idx] = (uint8_t)PROP_NONE;
                m->prop_hp[idx] = 0u;
            }
            if (map_in_bounds(m, x, y0 - 1)) m->terrain[(y0 - 1) * w + x] = (uint8_t)TERRAIN_SAND;
            if (map_in_bounds(m, x, y1 + 1)) m->terrain[(y1 + 1) * w + x] = (uint8_t)TERRAIN_SAND;
        }
        // Raise central fortified industrial island (26x18 oval)
        for (int y = mid_y - 9; y <= mid_y + 9; y++) {
            for (int x = mid_x - 13; x <= mid_x + 13; x++) {
                float nx = (float)(x - mid_x) / 13.0f;
                float ny = (float)(y - mid_y) / 9.0f;
                if (nx * nx + ny * ny <= 1.0f && map_in_bounds(m, x, y)) {
                    int idx = y * w + x;
                    m->terrain[idx] = (nx * nx + ny * ny > 0.75f) ? (uint8_t)TERRAIN_SAND : (uint8_t)TERRAIN_GRASS;
                    m->prop_kind[idx] = (uint8_t)PROP_NONE;
                }
            }
        }

        int s_y = h - 18, n_y = 18;
        // Twin narrow causeway bridges connecting South -> Island -> North + bank highways
        paint_road_line(m, mid_x - 6, s_y, mid_x - 6, n_y, 1);
        paint_road_line(m, mid_x + 6, s_y, mid_x + 6, n_y, 1);
        paint_road_line(m, mid_x - 10, mid_y, mid_x + 10, mid_y, 1);
        paint_road_line(m, 16, s_y - 12, w - 16, s_y - 12, 1);
        paint_road_line(m, 16, n_y + 12, w - 16, n_y + 12, 1);
        clear_staging_pad(m, mid_x, s_y, 4);
        clear_staging_pad(m, mid_x, n_y, 4);
        map_add_depot(m, mid_x, s_y - 5, 0u);
        map_add_depot(m, mid_x, n_y + 5, 1u);
        map_add_depot(m, mid_x, mid_y, (uint8_t)DEPOT_FACTION_NEUTRAL);

        // Elevation: water=0, banks/island=1..2, outer N/S flanks h=3..5
        for (int vy = 0; vy < vh; vy++) {
            for (int vx = 0; vx < vw; vx++) {
                bool water = false;
                int cx4[4] = { vx - 1, vx, vx, vx - 1 };
                int cy4[4] = { vy - 1, vy - 1, vy, vy };
                for (int k = 0; k < 4; k++) {
                    if (map_in_bounds(m, cx4[k], cy4[k]) && m->terrain[cy4[k] * w + cx4[k]] == TERRAIN_WATER) {
                        water = true;
                        break;
                    }
                }
                if (water) { m->vheight[vy * vw + vx] = 0.0f; continue; }
                float dist_c = fabsf((float)vy - (float)mid_y);
                float fbm = smooth_noise2d((float)vx / 14.0f, (float)vy / 14.0f, rng + 43u);
                float elev = (dist_c < 20.0f) ? 1.15f : (1.2f + ((dist_c - 20.0f) / 38.0f) * 3.0f + (fbm - 0.5f) * 1.6f);
                if (hypotf((float)(vx - mid_x), (float)(vy - s_y)) < 14.0f ||
                    hypotf((float)(vx - mid_x), (float)(vy - n_y)) < 14.0f) elev = 1.0f;
                if (elev < 0.9f) elev = 0.9f;
                if (elev > 5.0f) elev = 5.0f;
                m->vheight[vy * vw + vx] = elev;
            }
        }
        const int pins[2][3] = { { mid_x, s_y, 8 }, { mid_x, n_y, 8 } };
        smooth_and_quantize_vheight(m, 3, pins, 2);

        // Fortified central island complex
        (void)map_add_building(m, mid_x - 4, mid_y - 5, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x + 2, mid_y + 3, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x + 2, mid_y - 5, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x - 4, mid_y + 3, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x - 9, mid_y - 2, BLDG_CORNER_BLOCK, 1u, 0u);
        (void)map_add_building(m, mid_x + 9, mid_y + 1, BLDG_CORNER_BLOCK, 1u, 1u);
        (void)map_add_building(m, mid_x - 8, mid_y + 4, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, mid_x + 8, mid_y + 4, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, mid_x - 8, mid_y - 4, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, mid_x + 8, mid_y - 4, BLDG_BUNKER, 1u, 0u);
        for (int dx = -10; dx <= 10; dx++) {
            try_place_trench(m, mid_x + dx, mid_y + 7);
            try_place_trench(m, mid_x + dx, mid_y - 7);
        }
        try_place_urban_prop(m, mid_x - 6, mid_y + 6, PROP_BARRICADE, 65u);
        try_place_urban_prop(m, mid_x + 6, mid_y + 6, PROP_BARRICADE, 65u);
        try_place_urban_prop(m, mid_x - 2, mid_y,     PROP_STREETLAMP, 20u);
        try_place_urban_prop(m, mid_x + 2, mid_y,     PROP_STREETLAMP, 20u);

        // Coastal villages & rear logistics on South & North banks
        int banks[2] = { s_y - 16, n_y + 16 };
        for (int bi = 0; bi < 2; bi++) {
            int by = banks[bi];
            uint8_t fac = (bi == 0) ? 0u : 1u;
            (void)map_add_building(m, mid_x - 16, by, BLDG_HOUSE, fac, 0u);
            (void)map_add_building(m, mid_x - 14, by, BLDG_HOUSE, fac, 3u);
            (void)map_add_building(m, mid_x + 14, by, BLDG_HOUSE, fac, 1u);
            (void)map_add_building(m, mid_x + 16, by, BLDG_COTTAGE, fac, 0u);
            (void)map_add_building(m, mid_x - 24, by, BLDG_WAREHOUSE, fac, 0u);
            (void)map_add_building(m, mid_x + 22, by, BLDG_CANTEEN, fac, 0u);
            try_place_urban_prop(m, mid_x - 15, by + (bi == 0 ? -2 : 2), PROP_STREETLAMP, 20u);
            try_place_urban_prop(m, mid_x + 15, by + (bi == 0 ? -2 : 2), PROP_STREETLAMP, 20u);
        }

        scatter_organic_landscape_props(m, &rng);
        finalize_map_heights_and_lighting(m);

        lay.hq_tx[0] = (int16_t)(mid_x - 1);   lay.hq_ty[0] = (int16_t)(s_y - 1);
        lay.brk_tx[0] = (int16_t)(mid_x - 10); lay.brk_ty[0] = (int16_t)(s_y - 1);
        lay.tfac_tx[0] = (int16_t)(mid_x + 8); lay.tfac_ty[0] = (int16_t)(s_y - 1);
        lay.rally_tx[0] = (int16_t)mid_x;      lay.rally_ty[0] = (int16_t)(mid_y + 20);

        lay.hq_tx[1] = (int16_t)(mid_x - 1);   lay.hq_ty[1] = (int16_t)(n_y - 1);
        lay.brk_tx[1] = (int16_t)(mid_x - 10); lay.brk_ty[1] = (int16_t)(n_y - 1);
        lay.tfac_tx[1] = (int16_t)(mid_x + 8); lay.tfac_ty[1] = (int16_t)(n_y - 1);
        lay.rally_tx[1] = (int16_t)mid_x;      lay.rally_ty[1] = (int16_t)(mid_y - 20);

        lay.forward_tx = (int16_t)mid_x;       lay.forward_ty = (int16_t)mid_y;
        lay.forward_enemy_units = 32;
        lay.extra_enemy_bunkers = 5;
    } else if (mission_idx == 3) {
        // OP.04 RED CITADEL (W -> E uphill, NO river): central rock escarpment (h=6..8) + 3 passes + highland Citadel (h=5)
        for (int i = 0; i < 18; i++) {
            int cx = 8 + (int)(xorshift32(&rng) % (uint32_t)(w - 16));
            int cy = 8 + (int)(xorshift32(&rng) % (uint32_t)(h - 16));
            paint_blob(m, cx, cy, 5, 4, TERRAIN_FOREST, &rng);
        }
        int passes[3] = { h / 5, mid_y, (4 * h) / 5 };
        // Sculpt dramatic West lowland (1.2) -> Central Escarpment (6..8) -> East Highland Plateau (5.0)
        for (int vy = 0; vy < vh; vy++) {
            for (int vx = 0; vx < vw; vx++) {
                float fbm = smooth_noise2d((float)vx / 14.0f, (float)vy / 14.0f, rng + 71u);
                int pass_dist = 999;
                for (int p = 0; p < 3; p++) {
                    int dy = abs(vy - passes[p]);
                    if (dy < pass_dist) pass_dist = dy;
                }
                float elev;
                if (vx < mid_x - 18) {
                    elev = 1.1f + fbm * 0.9f;
                } else if (vx <= mid_x + 14) {
                    float t = (float)(vx - (mid_x - 18)) / 32.0f; /* 0..1 across escarpment */
                    float ramp = 1.2f + t * 3.8f;                 /* smooth 1.2 -> 5.0 pass floor */
                    float ridge_bump = sinf(t * 3.14159265f) * 3.4f;
                    float pass_cut = (pass_dist <= 4) ? 0.0f : ((pass_dist >= 9) ? 1.0f : ((float)(pass_dist - 4) / 5.0f));
                    elev = ramp + ridge_bump * pass_cut + (fbm - 0.5f) * 0.8f;
                } else {
                    elev = 5.0f + (fbm - 0.45f) * 1.4f;
                }
                if (hypotf((float)(vx - 18), (float)(vy - mid_y)) < 14.0f) elev = 1.0f;
                if (hypotf((float)(vx - (w - 20)), (float)(vy - mid_y)) < 16.0f) elev = 5.0f;
                if (elev < 1.0f) elev = 1.0f;
                if (elev > 8.0f) elev = 8.0f;
                m->vheight[vy * vw + vx] = elev;
            }
        }
        const int pins[2][3] = { { 18, mid_y, 10 }, { w - 20, mid_y, 10 } };
        smooth_and_quantize_vheight(m, 3, pins, 2);

        // Paint rocky escarpment cliffs between passes (impassable rock crests where h >= 7)
        for (int y = 4; y < h - 4; y++) {
            int pass_dist = 999;
            for (int p = 0; p < 3; p++) {
                int dy = abs(y - passes[p]);
                if (dy < pass_dist) pass_dist = dy;
            }
            if (pass_dist <= 5) continue;
            for (int x = mid_x - 8; x <= mid_x + 6; x++) {
                int idx = y * w + x;
                if (m->height[idx] >= 7u) {
                    m->terrain[idx] = (uint8_t)TERRAIN_ROCK;
                    m->prop_kind[idx] = (uint8_t)PROP_NONE;
                }
            }
        }

        // Graded paved pass highways linking West valley -> 3 passes -> East highland plateau
        for (int p = 0; p < 3; p++) {
            paint_road_line(m, 22, mid_y, mid_x - 22, passes[p], 1);
            paint_road_line(m, mid_x - 22, passes[p], mid_x + 18, passes[p], 1);
            paint_road_line(m, mid_x + 18, passes[p], w - 24, mid_y, 1);
        }
        paint_road_line(m, mid_x - 22, passes[0], mid_x - 22, passes[2], 0);
        paint_road_line(m, mid_x + 18, passes[0], mid_x + 18, passes[2], 0);
        clear_staging_pad(m, 20, mid_y, 4);
        clear_staging_pad(m, w - 22, mid_y, 4);
        map_add_depot(m, 24, mid_y, 0u);
        map_add_depot(m, w - 26, mid_y, 1u);

        // Central pass ruined hillside town + church; South quarry industrial pass; North pass bunkers
        static const int k_hilltown[9][4] = {
            { -6, -4, BLDG_HOUSE, 0 }, { -3, -4, BLDG_CORNER_BLOCK, 0 }, { 1, -4, BLDG_CHURCH, 0 },
            {  5, -4, BLDG_HOUSE, 3 }, { -6,  4, BLDG_HOUSE, 2 },        { -2,  4, BLDG_HOUSE, 1 },
            {  2,  4, BLDG_CORNER_BLOCK, 1 }, { 6, 4, BLDG_HOUSE, 3 },   { 10, -4, BLDG_BUNKER, 0 }
        };
        for (int i = 0; i < 9; i++) {
            uint8_t fac = (k_hilltown[i][2] == BLDG_BUNKER) ? 1u : (uint8_t)DEPOT_FACTION_NEUTRAL;
            int bid = map_add_building(m, mid_x + k_hilltown[i][0], mid_y + k_hilltown[i][1],
                                       (building_kind_t)k_hilltown[i][2], fac, (uint8_t)k_hilltown[i][3]);
            if (bid >= 0 && (i == 0 || i == 4)) m->buildings[bid].hp = m->buildings[bid].hp_max * 0.28f;
        }
        try_place_urban_prop(m, mid_x - 1, mid_y - 2, PROP_STREETLAMP, 20u);
        try_place_urban_prop(m, mid_x + 4, mid_y + 2, PROP_STREETLAMP, 20u);
        try_place_urban_prop(m, mid_x + 8, mid_y,     PROP_BARRICADE, 65u);
        try_place_urban_prop(m, mid_x - 4, mid_y + 2, PROP_KIOSK, 55u);

        // South quarry factories & warehouses + North canyon bunkers
        (void)map_add_building(m, mid_x - 4, passes[2] - 5, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x + 4, passes[2] + 3, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x - 8, passes[2] + 3, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x - 4, passes[0] - 5, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, mid_x + 8, passes[0] - 3, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, mid_x + 8, passes[0] + 3, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, mid_x + 8, passes[2] - 3, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, mid_x + 8, passes[2] + 3, BLDG_BUNKER, 1u, 0u);
        (void)map_add_building(m, 34, mid_y - 6, BLDG_CANTEEN, 0u, 0u);
        (void)map_add_building(m, w - 36, mid_y + 6, BLDG_CANTEEN, 1u, 0u);
        (void)map_add_building(m, 34, mid_y + 6, BLDG_WAREHOUSE, 0u, 0u);
        (void)map_add_building(m, w - 36, mid_y - 6, BLDG_WAREHOUSE, 1u, 0u);

        for (int y = 14; y < h - 14; y++) {
            try_place_trench(m, mid_x + 14 + ((y / 4) & 1), y);
        }

        scatter_organic_landscape_props(m, &rng);
        finalize_map_heights_and_lighting(m);

        lay.hq_tx[0] = 16;                     lay.hq_ty[0] = (int16_t)(mid_y - 1);
        lay.brk_tx[0] = 16;                    lay.brk_ty[0] = (int16_t)(mid_y - 9);
        lay.tfac_tx[0] = 16;                   lay.tfac_ty[0] = (int16_t)(mid_y + 7);
        lay.rally_tx[0] = (int16_t)(mid_x - 24); lay.rally_ty[0] = (int16_t)mid_y;

        lay.hq_tx[1] = (int16_t)(w - 20);      lay.hq_ty[1] = (int16_t)(mid_y - 1);
        lay.brk_tx[1] = (int16_t)(w - 20);     lay.brk_ty[1] = (int16_t)(mid_y - 9);
        lay.tfac_tx[1] = (int16_t)(w - 20);    lay.tfac_ty[1] = (int16_t)(mid_y + 7);
        lay.rally_tx[1] = (int16_t)(mid_x + 22); lay.rally_ty[1] = (int16_t)mid_y;

        lay.forward_tx = (int16_t)(mid_x + 10); lay.forward_ty = (int16_t)mid_y;
        lay.forward_enemy_units = 36;
        lay.extra_enemy_bunkers = 6;
    } else {
        // OP.05 FINAL BASTION (W -> E): Stalingrad Grand Metropolis Siege + Eastern Canal Moat
        for (int i = 0; i < 12; i++) {
            int cx = 8 + (int)(xorshift32(&rng) % (uint32_t)(w - 16));
            int cy = 8 + (int)(xorshift32(&rng) % (uint32_t)(h - 16));
            paint_blob(m, cx, cy, 4, 4, (i & 1) ? TERRAIN_RUBBLE : TERRAIN_MUD, &rng);
        }
        // Suburban woods on far north & south flanks
        for (int x = 18; x < w - 18; x += 18) {
            paint_blob(m, x, 12, 6, 4, TERRAIN_FOREST, &rng);
            paint_blob(m, x, h - 12, 6, 4, TERRAIN_FOREST, &rng);
        }

        // Narrow frozen Eastern Canal Moat at x = (2*w)/3 (width 5)
        int canal_x = (2 * w) / 3;
        for (int y = 0; y < h; y++) {
            for (int x = canal_x - 2; x <= canal_x + 2; x++) {
                if (map_in_bounds(m, x, y)) {
                    m->terrain[y * w + x] = (uint8_t)TERRAIN_WATER;
                    m->prop_kind[y * w + x] = (uint8_t)PROP_NONE;
                }
            }
        }

        // Grand E-W boulevard + 3 parallel boulevards + 4 canal bridges + N-S city grid avenues
        int cbridges[4] = { (int)(h * 0.22f), (int)(h * 0.37f), (int)(h * 0.63f), (int)(h * 0.78f) };
        paint_road_line(m, 16, mid_y, w - 16, mid_y, 2); /* 5-tile grand boulevard */
        for (int b = 0; b < 4; b++) {
            paint_road_line(m, 22, cbridges[b], w - 22, cbridges[b], 1);
        }
        paint_road_line(m, w / 3, 18, w / 3, h - 18, 1);
        paint_road_line(m, mid_x, 18, mid_x, h - 18, 1);
        paint_road_line(m, canal_x - 9, 18, canal_x - 9, h - 18, 1);
        paint_road_line(m, canal_x + 9, 18, canal_x + 9, h - 18, 1);

        clear_staging_pad(m, 20, mid_y, 4);
        clear_staging_pad(m, w - 20, mid_y, 4);
        map_add_depot(m, 25, mid_y, 0u);
        map_add_depot(m, w - 25, mid_y, 1u);

        // Gentle urban basin elevation (canal=0, city center=1..2, outer ridges=2..3)
        for (int vy = 0; vy < vh; vy++) {
            for (int vx = 0; vx < vw; vx++) {
                bool water = false;
                int cx4[4] = { vx - 1, vx, vx, vx - 1 };
                int cy4[4] = { vy - 1, vy - 1, vy, vy };
                for (int k = 0; k < 4; k++) {
                    if (map_in_bounds(m, cx4[k], cy4[k]) && m->terrain[cy4[k] * w + cx4[k]] == TERRAIN_WATER) {
                        water = true;
                        break;
                    }
                }
                if (water) { m->vheight[vy * vw + vx] = 0.0f; continue; }
                float dy = fabsf((float)vy - (float)mid_y) / (float)(h / 2);
                float elev = 1.1f + dy * 1.8f;
                if (abs(vx - canal_x) <= 5 || abs(vx - 20) <= 12 || abs(vx - (w - 20)) <= 12) elev = 1.0f;
                m->vheight[vy * vw + vx] = elev;
            }
        }
        const int pins[2][3] = { { 20, mid_y, 10 }, { w - 20, mid_y, 10 } };
        smooth_and_quantize_vheight(m, 3, pins, 2);

        // Dense Central Cathedral Square & Vinohrady Metropolis Grid (32 urban buildings!)
        static const int k_city[32][4] = {
            /* North-West quarter */
            { -18, -14, BLDG_CORNER_BLOCK, 0 }, { -15, -14, BLDG_HOUSE, 0 }, { -12, -14, BLDG_HOUSE, 3 }, { -9, -14, BLDG_CORNER_BLOCK, 1 },
            { -18,  -8, BLDG_HOUSE, 1 },        { -15,  -8, BLDG_HOUSE, 2 }, { -12,  -8, BLDG_HOUSE, 3 }, { -9,  -8, BLDG_HOUSE, 0 },
            /* South-West quarter */
            { -18,   8, BLDG_HOUSE, 2 },        { -15,   8, BLDG_HOUSE, 3 }, { -12,   8, BLDG_HOUSE, 1 }, { -9,   8, BLDG_CORNER_BLOCK, 0 },
            { -18,  14, BLDG_CORNER_BLOCK, 1 }, { -15,  14, BLDG_HOUSE, 0 }, { -12,  14, BLDG_HOUSE, 3 }, { -9,  14, BLDG_HOUSE, 2 },
            /* North-East quarter & Cathedral Square */
            {   6, -14, BLDG_CORNER_BLOCK, 0 }, {   9, -14, BLDG_HOUSE, 3 }, {  12, -14, BLDG_HOUSE, 1 }, { 15, -14, BLDG_CORNER_BLOCK, 1 },
            {   6,  -8, BLDG_CHURCH, 0 },       {   9,  -8, BLDG_HOUSE, 2 }, {  12,  -8, BLDG_HOUSE, 0 }, { 15,  -8, BLDG_HOUSE, 3 },
            /* South-East quarter & Cathedral Square */
            {   6,   8, BLDG_CHURCH, 0 },       {   9,   8, BLDG_HOUSE, 3 }, {  12,   8, BLDG_HOUSE, 1 }, { 15,   8, BLDG_HOUSE, 2 },
            {   6,  14, BLDG_HOUSE, 0 },        {   9,  14, BLDG_CORNER_BLOCK, 1 }, { 12, 14, BLDG_HOUSE, 3 }, { 15, 14, BLDG_HOUSE, 1 }
        };
        for (int i = 0; i < 32; i++) {
            int bx = mid_x + k_city[i][0];
            int by = mid_y + k_city[i][1];
            int bid = map_add_building(m, bx, by, (building_kind_t)k_city[i][2],
                                       (uint8_t)DEPOT_FACTION_NEUTRAL, (uint8_t)k_city[i][3]);
            if (bid >= 0 && (i == 3 || i == 7 || i == 11 || i == 16 || i == 23 || i == 27)) {
                m->buildings[bid].hp = m->buildings[bid].hp_max * 0.28f; /* Stalingrad pre-scarred shells */
            }
            if ((i & 1) == 0) {
                try_place_prop(m, bx, by + (k_city[i][1] < 0 ? -2 : 2), (i % 4 == 0) ? PROP_WALL : PROP_SANDBAGS, 55u);
            }
        }

        // West Factory Quarter + Neutral Industrial Hubs
        (void)map_add_building(m, w / 3 - 7, mid_y - 12, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, w / 3 - 7, mid_y + 10, BLDG_FACTORY,   (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, w / 3 + 4, mid_y - 26, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, w / 3 + 4, mid_y + 24, BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0u);
        (void)map_add_building(m, canal_x - 14, mid_y - 26, BLDG_FACTORY, 1u, 0u);
        (void)map_add_building(m, canal_x - 14, mid_y + 24, BLDG_FACTORY, 1u, 0u);
        (void)map_add_building(m, 34, mid_y - 8, BLDG_CANTEEN, 0u, 0u);
        (void)map_add_building(m, w - 36, mid_y + 8, BLDG_CANTEEN, 1u, 0u);
        (void)map_add_building(m, 34, mid_y + 8, BLDG_WAREHOUSE, 0u, 0u);
        (void)map_add_building(m, w - 36, mid_y - 8, BLDG_WAREHOUSE, 1u, 0u);

        // Canal defense bunkers & trenches
        for (int b = 0; b < 4; b++) {
            (void)map_add_building(m, canal_x + 5, cbridges[b] - 3, BLDG_BUNKER, 1u, 0u);
            try_place_urban_prop(m, canal_x - 4, cbridges[b], PROP_BARRICADE, 65u);
            try_place_urban_prop(m, canal_x + 4, cbridges[b], PROP_BARRICADE, 65u);
        }
        for (int y = 16; y < h - 16; y++) {
            try_place_trench(m, canal_x + 6 + ((y / 4) & 1), y);
        }

        // Cathedral Square fountains, kiosks, grand boulevard streetlamps & street barricades
        try_place_urban_prop(m, mid_x - 4, mid_y - 5, PROP_FOUNTAIN, 90u);
        try_place_urban_prop(m, mid_x + 4, mid_y + 5, PROP_FOUNTAIN, 90u);
        try_place_urban_prop(m, mid_x - 5, mid_y + 5, PROP_KIOSK, 55u);
        try_place_urban_prop(m, mid_x + 5, mid_y - 5, PROP_KIOSK, 55u);
        try_place_urban_prop(m, mid_x - 16, mid_y - 4, PROP_KIOSK, 55u);
        try_place_urban_prop(m, mid_x + 14, mid_y + 4, PROP_KIOSK, 55u);
        for (int sx = w / 3 - 4; sx <= canal_x - 6; sx += 5) {
            try_place_urban_prop(m, sx, mid_y - 3, PROP_STREETLAMP, 20u);
            try_place_urban_prop(m, sx, mid_y + 3, PROP_STREETLAMP, 20u);
        }
        for (int sy = mid_y - 16; sy <= mid_y + 16; sy += 8) {
            if (abs(sy - mid_y) <= 2) continue;
            try_place_urban_prop(m, mid_x - 2, sy, PROP_BARRICADE, 65u);
            try_place_urban_prop(m, mid_x + 2, sy, PROP_BARRICADE, 65u);
            map_create_crater(m, mid_x - 7, sy + 2);
            map_create_crater(m, mid_x + 8, sy - 2);
        }

        scatter_organic_landscape_props(m, &rng);
        finalize_map_heights_and_lighting(m);

        lay.hq_tx[0] = 16;                     lay.hq_ty[0] = (int16_t)(mid_y - 1);
        lay.brk_tx[0] = 16;                    lay.brk_ty[0] = (int16_t)(mid_y - 9);
        lay.tfac_tx[0] = 16;                   lay.tfac_ty[0] = (int16_t)(mid_y + 7);
        lay.rally_tx[0] = (int16_t)(w / 3 + 8); lay.rally_ty[0] = (int16_t)mid_y;

        lay.hq_tx[1] = (int16_t)(w - 20);      lay.hq_ty[1] = (int16_t)(mid_y - 1);
        lay.brk_tx[1] = (int16_t)(w - 20);     lay.brk_ty[1] = (int16_t)(mid_y - 9);
        lay.tfac_tx[1] = (int16_t)(w - 20);    lay.tfac_ty[1] = (int16_t)(mid_y + 7);
        lay.rally_tx[1] = (int16_t)(canal_x + 8); lay.rally_ty[1] = (int16_t)mid_y;

        lay.forward_tx = (int16_t)(mid_x + 2); lay.forward_ty = (int16_t)mid_y;
        lay.forward_enemy_units = 44;
        lay.extra_enemy_bunkers = 8;
    }

    if (out_layout) *out_layout = lay;
}
