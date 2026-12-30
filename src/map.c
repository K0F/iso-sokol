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
        return true;
    }
    m->prop_hp[idx] = (uint8_t)((int)m->prop_hp[idx] - dmg);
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
    for (int dy = 0; dy < bh; dy++) {
        for (int dx = 0; dx < bw; dx++) {
            int idx = (ty + dy) * m->w + (tx + dx);
            m->terrain[idx] = (uint8_t)TERRAIN_ROAD;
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

        // Re-ensure all building vertex rings stay perfectly level and rural tracks step cleanly (|dh| <= 1)
        int vstride = m->w + 1;
        for (int b = 0; b < m->building_count; b++) {
            const building_t* bl = &m->buildings[b];
            if (!bl->active) continue;
            float bh = (float)map_get_height(m, bl->tx, bl->ty);
            for (int vy = bl->ty; vy <= bl->ty + (int)bl->h; vy++) {
                for (int vx = bl->tx; vx <= bl->tx + (int)bl->w; vx++) {
                    if (vx >= 0 && vx <= m->w && vy >= 0 && vy <= m->h) {
                        m->vheight[vy * vstride + vx] = bh;
                    }
                }
            }
        }
        for (int pass = 0; pass < 4; pass++) {
            for (int y = 1; y < h - 1; y++) {
                for (int x = 1; x < w - 1; x++) {
                    int idx = y * m->w + x;
                    terrain_t t = (terrain_t)m->terrain[idx];
                    if (t != TERRAIN_ROAD && t != TERRAIN_DEPOT) continue;
                    uint8_t min_nb = m->height[idx];
                    const int nbs[4] = { idx - 1, idx + 1, idx - m->w, idx + m->w };
                    for (int k = 0; k < 4; k++) {
                        terrain_t nt = (terrain_t)m->terrain[nbs[k]];
                        if ((nt == TERRAIN_ROAD || nt == TERRAIN_DEPOT) && m->height[nbs[k]] < min_nb) {
                            min_nb = m->height[nbs[k]];
                        }
                    }
                    if (m->height[idx] > (uint8_t)(min_nb + 1u)) {
                        m->height[idx] = (uint8_t)(min_nb + 1u);
                        map_sync_vertices_around_tile(m, x, y);
                    }
                }
            }
        }
    }

    m->generation = 1u;
    map_recompute_shadows(m);
}
