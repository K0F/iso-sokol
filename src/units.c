#define _POSIX_C_SOURCE 200809L
#include "units.h"
#include "iso.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define PI_F 3.14159265358979323846f
#define TWO_PI_F 6.28318530717958647692f

#define TICK_ASTAR_EXPANSION_BUDGET 12000u
#define TICK_ASTAR_PATH_BUDGET 64

static double monotonic_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1e6 + (double)ts.tv_nsec * 1e-3;
}

static uint32_t lcg_next(uint32_t* s) {
    *s = (*s) * 1664525u + 1013904223u;
    return *s;
}

static float rng_float(uint32_t* s) {
    return (float)(lcg_next(s) >> 8) * (1.0f / 16777216.0f);
}

static inline uint32_t abgr_u(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

injury_level_t unit_injury_level(const unit_t* u) {
    if (!u || u->hp_max <= 0.0f) return INJURY_NONE;
    float pct = (u->hp / u->hp_max) * 100.0f;
    if (pct > 65.0f) return INJURY_NONE;
    if (pct >= 30.0f) return INJURY_LIGHT;
    return INJURY_HEAVY;
}

uint8_t unit_rank_from_xp(uint16_t xp) {
    if (xp >= 700u) return 3u;
    if (xp >= 300u) return 2u;
    if (xp >= 100u) return 1u;
    return 0u;
}

float unit_radius(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return 0.18f;
        case UNIT_TANK:    return 0.36f;
        case UNIT_SUPPLY:  return 0.32f;
        default:           return 0.25f;
    }
}

float unit_base_speed(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return 2.1f;
        case UNIT_TANK:    return 2.8f;
        case UNIT_SUPPLY:  return 2.5f;
        default:           return 2.0f;
    }
}

float unit_attack_range(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return 5.5f;
        case UNIT_TANK:    return 9.0f;
        case UNIT_SUPPLY:  return 0.0f;
        default:           return 0.0f;
    }
}

float unit_supply_aura_range(unit_kind_t k) {
    return (k == UNIT_SUPPLY) ? 2.5f : 0.0f;
}

float unit_fire_cooldown(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return 0.75f;
        case UNIT_TANK:    return 2.10f;
        default:           return 0.0f;
    }
}

static float unit_mass(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return 1.0f;
        case UNIT_SUPPLY:  return 4.0f;
        case UNIT_TANK:    return 6.0f;
        default:           return 1.0f;
    }
}

static float unit_turn_rate(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return 14.0f;
        case UNIT_SUPPLY:  return 5.5f;
        case UNIT_TANK:    return 4.2f;
        default:           return 6.0f;
    }
}

const char* unit_kind_name(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER: return "SOLDIER";
        case UNIT_TANK:    return "TANK";
        case UNIT_SUPPLY:  return "SUPPLY";
        default:           return "UNIT";
    }
}

const char* unit_rank_name(uint8_t rank) {
    switch (rank) {
        case 0: return "RECRUIT";
        case 1: return "TRAINED";
        case 2: return "VETERAN";
        default: return "ELITE";
    }
}

const char* unit_psych_name(uint8_t psych) {
    switch (psych) {
        case PSYCH_STEADY: return "STEADY";
        case PSYCH_PINNED: return "PINNED";
        case PSYCH_ROUTED: return "ROUTED";
        default:           return "STEADY";
    }
}

static uint8_t angle_to_facing(float theta, int num_dirs) {
    float a = fmodf(theta, TWO_PI_F);
    if (a < 0.0f) a += TWO_PI_F;
    int idx = (int)floorf((a / TWO_PI_F) * (float)num_dirs + 0.5f);
    idx %= num_dirs;
    if (idx < 0) idx += num_dirs;
    return (uint8_t)idx;
}

static float wrap_angle(float a) {
    while (a > PI_F) a -= TWO_PI_F;
    while (a < -PI_F) a += TWO_PI_F;
    return a;
}

static int audio_event_priority(audio_evt_kind_t kind, uint8_t subtype, uint8_t flag) {
    switch (kind) {
        case AUDIO_EVT_STEP:  return flag ? 1 : 0; /* tank tread > infantry step */
        case AUDIO_EVT_FIRE:  return (subtype == 1u) ? 3 : 2; /* cannon > rifle */
        case AUDIO_EVT_HIT:   return (flag || subtype == 1u) ? 3 : 2; /* kill/wreck > flesh hit */
        case AUDIO_EVT_PSYCH: return 3;
    }
    return 0;
}

static void push_audio_event(unit_world_t* w, float wx, float wy, audio_evt_kind_t kind, uint8_t subtype, uint8_t flag) {
    audio_event_t ev = (audio_event_t){
        .wx = wx,
        .wy = wy,
        .kind = (uint8_t)kind,
        .subtype = subtype,
        .flag = flag
    };
    if (w->audio_event_count < UNIT_MAX_AUDIO_EVENTS) {
        w->audio_events[w->audio_event_count++] = ev;
        return;
    }
    int prio = audio_event_priority(kind, subtype, flag);
    if (prio <= 0) return;
    int victim_idx = -1;
    int victim_prio = prio;
    for (int i = 0; i < UNIT_MAX_AUDIO_EVENTS; i++) {
        int p = audio_event_priority((audio_evt_kind_t)w->audio_events[i].kind,
                                     w->audio_events[i].subtype,
                                     w->audio_events[i].flag);
        if (p < victim_prio) {
            victim_prio = p;
            victim_idx = i;
            if (p == 0) break;
        }
    }
    if (victim_idx >= 0) {
        w->audio_events[victim_idx] = ev;
    }
}

void units_clear_audio_events(unit_world_t* w) {
    w->audio_event_count = 0;
}

static void push_decal(unit_world_t* w, decal_t d) {
    w->decals[w->decal_head] = d;
    w->decal_head = (w->decal_head + 1) % UNIT_MAX_DECALS;
    if (w->decal_count < UNIT_MAX_DECALS) w->decal_count++;
}

static void push_particle(unit_world_t* w, particle_t p) {
    if (w->particle_count < UNIT_MAX_PARTICLES) {
        w->particles[w->particle_count++] = p;
        return;
    }
    w->particles[w->particle_head] = p;
    w->particle_head = (w->particle_head + 1) % UNIT_MAX_PARTICLES;
}

static void push_tracer(unit_world_t* w, tracer_t tr) {
    if (w->tracer_count < UNIT_MAX_TRACERS) {
        w->tracers[w->tracer_count++] = tr;
        return;
    }
    w->tracers[w->tracer_head] = tr;
    w->tracer_head = (w->tracer_head + 1) % UNIT_MAX_TRACERS;
}

static void spawn_blood_burst(unit_world_t* w, float x, float y, float dir_x, float dir_y, int count, float power) {
    for (int k = 0; k < count; k++) {
        float ang = atan2f(dir_y, dir_x) + (rng_float(&w->fx_rng) - 0.5f) * 2.2f;
        float sp = (0.4f + rng_float(&w->fx_rng) * 1.4f) * power;
        uint8_t shade = (uint8_t)(135 + (lcg_next(&w->fx_rng) % 90u));
        push_particle(w, (particle_t){
            .x = x, .y = y, .z = 0.22f + rng_float(&w->fx_rng) * 0.15f,
            .vx = cosf(ang) * sp,
            .vy = sinf(ang) * sp,
            .vz = 1.6f + rng_float(&w->fx_rng) * 2.4f,
            .life = 0.35f + rng_float(&w->fx_rng) * 0.35f,
            .max_life = 0.70f,
            .kind = PARTICLE_BLOOD,
            .color = abgr_u(shade, 16, 18, 245)
        });
    }
}

static void spawn_armor_burst(unit_world_t* w, float x, float y, int sparks, int smokes) {
    for (int k = 0; k < sparks; k++) {
        float ang = rng_float(&w->fx_rng) * TWO_PI_F;
        float sp = 1.2f + rng_float(&w->fx_rng) * 2.6f;
        push_particle(w, (particle_t){
            .x = x, .y = y, .z = 0.30f,
            .vx = cosf(ang) * sp,
            .vy = sinf(ang) * sp,
            .vz = 2.2f + rng_float(&w->fx_rng) * 2.8f,
            .life = 0.22f + rng_float(&w->fx_rng) * 0.24f,
            .max_life = 0.46f,
            .kind = PARTICLE_SPARK,
            .color = abgr_u(255, (uint8_t)(180 + (lcg_next(&w->fx_rng) % 70u)), 65, 255)
        });
    }
    for (int k = 0; k < smokes; k++) {
        float ang = rng_float(&w->fx_rng) * TWO_PI_F;
        float sp = 0.15f + rng_float(&w->fx_rng) * 0.45f;
        uint8_t g = (uint8_t)(52 + (lcg_next(&w->fx_rng) % 44u));
        push_particle(w, (particle_t){
            .x = x + (rng_float(&w->fx_rng) - 0.5f) * 0.3f,
            .y = y + (rng_float(&w->fx_rng) - 0.5f) * 0.3f,
            .z = 0.35f,
            .vx = cosf(ang) * sp,
            .vy = sinf(ang) * sp,
            .vz = 0.85f + rng_float(&w->fx_rng) * 0.6f,
            .life = 0.8f + rng_float(&w->fx_rng) * 0.9f,
            .max_life = 1.7f,
            .kind = PARTICLE_SMOKE,
            .color = abgr_u(g, g, g, 195)
        });
    }
}

void units_init(unit_world_t* w) {
    memset(w, 0, sizeof(*w));
    memset(w->cell_head, 0xFF, sizeof(w->cell_head));
    for (int i = 0; i < MAX_UNITS; i++) {
        w->unit_next[i] = -1;
        w->units[i].target_id = -1;
    }
    w->fx_rng = 0x517cc1b7u;
}

int units_spawn(unit_world_t* w, const map_t* m, unit_kind_t kind, uint8_t faction, float wx, float wy) {
    int slot = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return -1;

    int tx = (int)floorf(wx);
    int ty = (int)floorf(wy);
    if (!map_is_passable(m, tx, ty)) {
        int px = tx, py = ty;
        if (!astar_find_nearest_passable(m, tx, ty, 16, &px, &py)) return -1;
        wx = (float)px + 0.5f;
        wy = (float)py + 0.5f;
    }

    unit_t* u = &w->units[slot];
    memset(u, 0, sizeof(*u));
    u->x = wx;
    u->y = wy;
    u->theta = (faction == 0u) ? 0.46f : (PI_F + 0.46f);
    u->kind = (uint8_t)kind;
    u->faction = faction;
    u->facing = angle_to_facing(u->theta, (kind == UNIT_SOLDIER) ? 8 : 16);
    u->state = UNIT_STATE_IDLE;
    u->psych_state = PSYCH_STEADY;
    u->target_id = -1;
    u->active = true;
    u->morale = 85.0f;
    u->map_gen_seen = m->generation;
    u->goal_tx = (int16_t)floorf(wx);
    u->goal_ty = (int16_t)floorf(wy);
    u->goal_ox = 0.5f;
    u->goal_oy = 0.5f;

    switch (kind) {
        case UNIT_SOLDIER:
            u->hp = u->hp_max = 100.0f;
            u->ammo = u->ammo_max = 30u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_TANK:
            u->hp = u->hp_max = 300.0f;
            u->ammo = u->ammo_max = 24u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_SUPPLY:
            u->hp = u->hp_max = 150.0f;
            u->ammo = u->ammo_max = 0u;
            u->supply = u->supply_max = 100.0f;
            u->cargo_ammo = u->cargo_ammo_max = 400u;
            u->cargo_supply = u->cargo_supply_max = 600.0f;
            break;
        default:
            u->hp = u->hp_max = 100.0f;
            u->supply = u->supply_max = 100.0f;
            break;
    }

    w->active_count++;
    return slot;
}

static void find_river_banks(const map_t* m, int ty, int* out_west, int* out_east) {
    int cx = m->w / 2;
    int first_w = -1, last_w = -1;
    int scan_min = (cx - 18 < 1) ? 1 : cx - 18;
    int scan_max = (cx + 18 >= m->w - 1) ? m->w - 2 : cx + 18;
    for (int x = scan_min; x <= scan_max; x++) {
        if (map_get_terrain(m, x, ty) == TERRAIN_WATER) {
            if (first_w < 0) first_w = x;
            last_w = x;
        }
    }
    if (first_w < 0) {
        // Bridge row: match demo sinusoidal river formula
        float phase = (float)ty * (6.2831853f / (float)(m->h > 16 ? m->h : 16));
        int rx = cx + (int)lroundf(sinf(phase * 1.5f) * (float)(m->w / 14));
        first_w = rx - 2;
        last_w = rx + 2;
    }
    *out_west = first_w;
    *out_east = last_w;
}

void units_spawn_demo_army(unit_world_t* w, const map_t* m, int count, uint32_t seed) {
    units_init(w);
    if (count > MAX_UNITS) count = MAX_UNITS;
    if (count < 1) return;

    uint32_t rng = seed ? seed : 1337u;
    int bridges[3] = { (int)(m->h * 0.22f), m->h / 2, (int)(m->h * 0.78f) };

    int f0_total = (count + 1) / 2;
    int f1_total = count - f0_total;

    // Faction 0 (West, player-controlled): staged on west bank facing east
    for (int i = 0; i < f0_total; i++) {
        int r100 = (i * 100) / (f0_total > 0 ? f0_total : 1);
        unit_kind_t kind = UNIT_SOLDIER;
        if (r100 >= 80 && r100 < 92) kind = UNIT_TANK;
        else if (r100 >= 92) kind = UNIT_SUPPLY;

        // Concentrate near the 3 bridge approaches with broad flank coverage
        int ty;
        if (i % 4 != 0) {
            int b = bridges[i % 3];
            ty = b + (int)(lcg_next(&rng) % 21u) - 10;
        } else {
            ty = 10 + (int)(lcg_next(&rng) % (uint32_t)(m->h > 20 ? m->h - 20 : 1));
        }
        if (ty < 4) ty = 4;
        if (ty >= m->h - 4) ty = m->h - 5;

        int west_b = 0, east_b = 0;
        find_river_banks(m, ty, &west_b, &east_b);

        int depth_min = (kind == UNIT_SOLDIER) ? 5 : ((kind == UNIT_TANK) ? 9 : 14);
        int depth_span = (kind == UNIT_SOLDIER) ? 10 : ((kind == UNIT_TANK) ? 9 : 8);
        float sx = (float)(west_b - depth_min) + 0.5f;
        float sy = (float)ty + 0.5f;

        for (int tries = 0; tries < 48; tries++) {
            int tx = west_b - depth_min - (int)(lcg_next(&rng) % (uint32_t)depth_span);
            int try_y = ty + (int)(lcg_next(&rng) % 5u) - 2;
            if (tx < 4) tx = 4;
            if (try_y < 4) try_y = 4;
            if (try_y >= m->h - 4) try_y = m->h - 5;
            if (map_is_passable(m, tx, try_y)) {
                sx = (float)tx + 0.25f + rng_float(&rng) * 0.5f;
                sy = (float)try_y + 0.25f + rng_float(&rng) * 0.5f;
                break;
            }
        }
        int id = units_spawn(w, m, kind, 0u, sx, sy);
        if (id >= 0) {
            uint32_t rv = lcg_next(&rng) % 100u;
            if (rv < 12u) w->units[id].xp = 150u;
            else if (rv < 16u) w->units[id].xp = 360u;
            else if (rv < 18u) w->units[id].xp = 750u;
            w->units[id].rank = unit_rank_from_xp(w->units[id].xp);
            w->units[id].theta = 0.46f;
            w->units[id].facing = angle_to_facing(0.46f, (kind == UNIT_SOLDIER) ? 8 : 16);
        }
    }

    // Faction 1 (East, defensive enemy line along east riverbank & 3 bridgeheads)
    for (int i = 0; i < f1_total; i++) {
        int r100 = (i * 100) / (f1_total > 0 ? f1_total : 1);
        unit_kind_t kind = UNIT_SOLDIER;
        if (r100 >= 80 && r100 < 92) kind = UNIT_TANK;
        else if (r100 >= 92) kind = UNIT_SUPPLY;

        int ty;
        if (i % 3 != 0) {
            // Reinforced bridgehead sectors
            int b = bridges[i % 3];
            ty = b + (int)(lcg_next(&rng) % 17u) - 8;
        } else {
            // Continuous line covering the whole eastern riverbank
            int span = (m->h > 20) ? (m->h - 20) : 1;
            ty = 10 + (int)((i * span) / (f1_total > 0 ? f1_total : 1));
        }
        if (ty < 6) ty = 6;
        if (ty >= m->h - 6) ty = m->h - 7;

        int west_b = 0, east_b = 0;
        find_river_banks(m, ty, &west_b, &east_b);

        // Tiered defensive line: soldiers 2..5 east, tanks 6..10 east, supply trucks 11..15 east
        int dmin = (kind == UNIT_SOLDIER) ? 2 : ((kind == UNIT_TANK) ? 6 : 11);
        int dspan = (kind == UNIT_SOLDIER) ? 4 : ((kind == UNIT_TANK) ? 5 : 5);
        float sx = (float)(east_b + dmin) + 0.5f;
        float sy = (float)ty + 0.5f;

        for (int tries = 0; tries < 48; tries++) {
            int tx = east_b + dmin + (int)(lcg_next(&rng) % (uint32_t)dspan);
            int try_y = ty + (int)(lcg_next(&rng) % 3u) - 1;
            if (tx >= m->w - 4) tx = m->w - 5;
            if (try_y < 4) try_y = 4;
            if (try_y >= m->h - 4) try_y = m->h - 5;
            if (map_is_passable(m, tx, try_y)) {
                sx = (float)tx + 0.25f + rng_float(&rng) * 0.5f;
                sy = (float)try_y + 0.25f + rng_float(&rng) * 0.5f;
                break;
            }
        }
        int id = units_spawn(w, m, kind, 1u, sx, sy);
        if (id >= 0) {
            unit_t* u = &w->units[id];
            u->has_post = true;
            u->post_x = u->x;
            u->post_y = u->y;
            u->theta = PI_F + 0.46f;
            u->facing = angle_to_facing(u->theta, (kind == UNIT_SOLDIER) ? 8 : 16);
            uint32_t rv = lcg_next(&rng) % 100u;
            if (rv < 12u) u->xp = 150u;
            else if (rv < 16u) u->xp = 360u;
            u->rank = unit_rank_from_xp(u->xp);
        }
    }
}

static void order_group_to_tile(
    unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q,
    const uint16_t* ids, int n, int gx, int gy, bool set_marker)
{
    if (n <= 0) return;
    bool is_inf[MAX_UNITS];
    goal_slot_t slots[MAX_UNITS];
    for (int i = 0; i < n; i++) {
        is_inf[i] = (w->units[ids[i]].kind == UNIT_SOLDIER);
    }
    int assigned = astar_assign_goal_slots(astar, m, gx, gy, is_inf, n, slots);
    if (assigned <= 0) return;

    for (int i = 0; i < assigned; i++) {
        unit_t* u = &w->units[ids[i]];
        u->goal_tx = slots[i].tx;
        u->goal_ty = slots[i].ty;
        u->goal_ox = slots[i].sub_ox;
        u->goal_oy = slots[i].sub_oy;
        u->state = UNIT_STATE_MOVING;
        u->wp_count = 0;
        u->wp_idx = 0;
        u->path_pending = true;
        u->path_truncated = false;
        u->path_fade = 1.0f;
        u->stuck_timer = 0.0f;
        path_queue_enqueue(q, ids[i], slots[i].tx, slots[i].ty, slots[i].sub_ox, slots[i].sub_oy, false);
    }

    if (set_marker) {
        w->move_marker_x = (float)slots[0].tx + 0.5f;
        w->move_marker_y = (float)slots[0].ty + 0.5f;
        w->move_marker_timer = 0.85f;
    }
}

void units_order_move(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q, int gx, int gy) {
    uint16_t ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].selected && w->units[i].state != UNIT_STATE_ROUTED) {
            ids[n++] = (uint16_t)i;
        }
    }
    order_group_to_tile(w, m, astar, q, ids, n, gx, gy, true);
}

void units_order_all_cross_map(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q) {
    // Player West army (Faction 0) assaults across the river into the East enemy line
    uint16_t assault_ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active || w->units[i].state == UNIT_STATE_ROUTED) continue;
        if (w->units[i].faction == 0u) {
            assault_ids[n++] = (uint16_t)i;
        }
    }
    int east_target_x = (m->w >= 32) ? (m->w / 2 + 10) : (3 * m->w) / 4;
    order_group_to_tile(w, m, astar, q, assault_ids, n, east_target_x, m->h / 2, false);
}

static bool segment_passable(const map_t* m, float x0, float y0, float x1, float y1) {
    return astar_segment_clear(m, x0, y0, x1, y1);
}

static bool unit_remaining_path_blocked(const map_t* m, const unit_t* u) {
    if (u->wp_count == 0 || u->wp_idx >= u->wp_count) return false;
    if (!segment_passable(m, u->x, u->y, u->wps[u->wp_idx].x, u->wps[u->wp_idx].y)) return true;
    for (uint16_t k = u->wp_idx; k + 1 < u->wp_count; k++) {
        if (!segment_passable(m, u->wps[k].x, u->wps[k].y, u->wps[k + 1].x, u->wps[k + 1].y)) {
            return true;
        }
    }
    return false;
}

static void resolve_obstacles(const map_t* m, unit_t* u, float r) {
    if (u->x < r) u->x = r;
    if (u->y < r) u->y = r;
    if (u->x > (float)m->w - r) u->x = (float)m->w - r;
    if (u->y > (float)m->h - r) u->y = (float)m->h - r;

    int tx = (int)floorf(u->x);
    int ty = (int)floorf(u->y);

    if (!map_is_passable(m, tx, ty)) {
        int px = tx, py = ty;
        if (astar_find_nearest_passable(m, tx, ty, 12, &px, &py)) {
            u->x = (float)px + 0.5f;
            u->y = (float)py + 0.5f;
            u->vx = 0.0f;
            u->vy = 0.0f;
            tx = px;
            ty = py;
        }
    }

    for (int oy = -1; oy <= 1; oy++) {
        for (int ox = -1; ox <= 1; ox++) {
            int ntx = tx + ox;
            int nty = ty + oy;
            if (map_is_passable(m, ntx, nty)) continue;

            float min_x = (float)ntx;
            float max_x = (float)(ntx + 1);
            float min_y = (float)nty;
            float max_y = (float)(nty + 1);

            float closest_x = (u->x < min_x) ? min_x : ((u->x > max_x) ? max_x : u->x);
            float closest_y = (u->y < min_y) ? min_y : ((u->y > max_y) ? max_y : u->y);
            float dx = u->x - closest_x;
            float dy = u->y - closest_y;
            float d2 = dx * dx + dy * dy;

            if (d2 < r * r) {
                float d = sqrtf(d2);
                if (d > 1e-5f) {
                    float push = r - d;
                    u->x += (dx / d) * push;
                    u->y += (dy / d) * push;
                } else {
                    float cx = (float)tx + 0.5f;
                    float cy = (float)ty + 0.5f;
                    float pdx = cx - u->x;
                    float pdy = cy - u->y;
                    float plen = sqrtf(pdx * pdx + pdy * pdy);
                    if (plen > 1e-5f) {
                        u->x += (pdx / plen) * r;
                        u->y += (pdy / plen) * r;
                    }
                }
            }
        }
    }

    if (u->x < r) u->x = r;
    if (u->y < r) u->y = r;
    if (u->x > (float)m->w - r) u->x = (float)m->w - r;
    if (u->y > (float)m->h - r) u->y = (float)m->h - r;
}

static void kill_unit(
    unit_world_t* w, path_queue_t* q, int victim_id,
    int killer_id, float hit_dx, float hit_dy)
{
    unit_t* v = &w->units[victim_id];
    if (!v->active) return;

    float vx = v->x;
    float vy = v->y;
    uint8_t vf = v->faction;
    uint8_t vk = v->kind;
    uint8_t vdir = (vk == UNIT_SOLDIER) ? (v->facing & 7u) : ((v->facing >> 1) & 7u);

    v->hp = 0.0f;
    v->active = false;
    v->selected = false;
    v->path_pending = false;
    v->target_id = -1;
    if (w->active_count > 0) w->active_count--;
    w->total_casualties++;
    if (q) path_queue_cancel_unit(q, (uint16_t)victim_id);

    // Animated gore / wreck spawns
    if (vk == UNIT_SOLDIER) {
        spawn_blood_burst(w, vx, vy, hit_dx, hit_dy, 12, 1.35f);
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 0.0f,
            .kind = DECAL_BLOOD_POOL, .dir = 0u, .faction = vf, .terrain = 0u, .subtype = 0u
        });
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 0.0f,
            .kind = DECAL_CORPSE, .dir = vdir, .faction = vf, .terrain = 0u, .subtype = 0u
        });
        push_audio_event(w, vx, vy, AUDIO_EVT_HIT, 0u, 1u);
    } else {
        spawn_armor_burst(w, vx, vy, 16, 10);
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 6.0f,
            .kind = DECAL_WRECK, .dir = vdir, .faction = vf, .terrain = 0u,
            .subtype = (vk == UNIT_TANK) ? 0u : 1u
        });
        push_audio_event(w, vx, vy, AUDIO_EVT_HIT, 1u, 1u);
    }

    // Psychological fallout: witnessing ally death drops nearby friendly morale (mitigated by rank, tank & veteran aura)
    for (int j = 0; j < MAX_UNITS; j++) {
        unit_t* o = &w->units[j];
        if (!o->active) continue;
        float dx = o->x - vx;
        float dy = o->y - vy;
        float d2 = dx * dx + dy * dy;
        if (o->faction == vf && d2 <= 4.5f * 4.5f) {
            float shock = 11.0f * (1.0f - 0.15f * (float)o->rank);
            if (o->kind == UNIT_TANK) shock *= 0.5f;
            bool supported = false;
            for (int k = 0; k < MAX_UNITS; k++) {
                if (k == j) continue;
                const unit_t* s = &w->units[k];
                if (!s->active || s->faction != vf || s->state == UNIT_STATE_ROUTED) continue;
                if (s->kind != UNIT_TANK && s->rank < 2u) continue;
                float sdx = s->x - o->x;
                float sdy = s->y - o->y;
                if (sdx * sdx + sdy * sdy <= 4.5f * 4.5f) {
                    supported = true;
                    break;
                }
            }
            if (supported) shock *= 0.55f;
            o->morale -= shock;
            o->suppression += supported ? 9.0f : 14.0f;
            if (o->morale < 0.0f) o->morale = 0.0f;
            if (o->suppression > 100.0f) o->suppression = 100.0f;
        } else if (o->faction != vf && d2 <= 3.5f * 3.5f) {
            // Triumph morale boost to nearby attackers
            o->morale += 4.0f;
            if (o->morale > 100.0f) o->morale = 100.0f;
        }
    }

    if (killer_id >= 0 && killer_id < MAX_UNITS && w->units[killer_id].active) {
        unit_t* k = &w->units[killer_id];
        if (k->xp < 60000u) k->xp = (uint16_t)(k->xp + 40u);
        k->rank = unit_rank_from_xp(k->xp);
        k->morale += 8.0f;
        if (k->morale > 100.0f) k->morale = 100.0f;
    }
}

static void process_path_queue(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q) {
    uint32_t exp_used = 0u;
    int paths_done = 0;

    while (paths_done < TICK_ASTAR_PATH_BUDGET && (paths_done == 0 || exp_used < TICK_ASTAR_EXPANSION_BUDGET)) {
        path_req_t req;
        if (!path_queue_pop(q, &req)) break;
        if (req.unit_id >= MAX_UNITS) continue;

        unit_t* u = &w->units[req.unit_id];
        if (!u->active) continue;
        u->path_pending = false;

        int sx = (int)floorf(u->x);
        int sy = (int)floorf(u->y);
        double t0 = monotonic_us();
        astar_result_t r = astar_find_path(
            astar, m, sx, sy, req.gx, req.gy,
            ASTAR_MODE_PARTIAL, true, u->wps, ASTAR_MAX_WAYPOINTS);
        double dt_us = monotonic_us() - t0;

        exp_used += r.expansions;
        paths_done++;
        w->total_astar_queries++;
        w->total_astar_expansions += r.expansions;
        w->last_astar_us = dt_us;
        if (w->total_astar_queries == 1u) w->avg_astar_us = dt_us;
        else w->avg_astar_us = w->avg_astar_us * 0.92 + dt_us * 0.08;

        u->map_gen_seen = m->generation;
        u->path_truncated = r.truncated;

        if (r.status == ASTAR_NO_PATH || r.count == 0) {
            u->wp_count = 0;
            u->wp_idx = 0;
            if (u->state != UNIT_STATE_ROUTED) u->state = UNIT_STATE_IDLE;
            continue;
        }

        if (!r.truncated) {
            float rad = unit_radius((unit_kind_t)u->kind);
            float ox = req.sub_ox;
            float oy = req.sub_oy;
            if (ox < rad) ox = rad;
            if (ox > 1.0f - rad) ox = 1.0f - rad;
            if (oy < rad) oy = rad;
            if (oy > 1.0f - rad) oy = 1.0f - rad;
            u->wps[r.count - 1].x = (float)r.resolved_gx + ox;
            u->wps[r.count - 1].y = (float)r.resolved_gy + oy;
        }

        u->wp_count = r.count;
        u->wp_idx = 0;
        if (u->state == UNIT_STATE_IDLE) {
            u->state = UNIT_STATE_MOVING;
        }
        if (u->wp_count >= 2) {
            float dx = u->wps[0].x - u->x;
            float dy = u->wps[0].y - u->y;
            if (dx * dx + dy * dy < 0.45f * 0.45f) {
                u->wp_idx = 1;
            }
        }
    }
}

static void update_fx(unit_world_t* w, float dt) {
    // 1. Decay & compact tracers
    int tw = 0;
    for (int i = 0; i < w->tracer_count; i++) {
        w->tracers[i].life -= dt;
        if (w->tracers[i].life > 0.0f) {
            w->tracers[tw++] = w->tracers[i];
        }
    }
    w->tracer_count = tw;
    if (tw < UNIT_MAX_TRACERS) w->tracer_head = 0;

    // 2. Age decals (expanding blood pools, 4-frame falling corpses, smoldering wrecks)
    for (int i = 0; i < w->decal_count; i++) {
        decal_t* d = &w->decals[i];
        if (d->age < 10.0f) d->age += dt;
        if (d->kind == DECAL_WRECK && d->smoke_timer > 0.0f) {
            float prev = d->smoke_timer;
            d->smoke_timer -= dt;
            if ((int)(prev * 4.0f) != (int)(d->smoke_timer * 4.0f)) {
                uint8_t g = (uint8_t)(48 + (lcg_next(&w->fx_rng) % 36u));
                push_particle(w, (particle_t){
                    .x = d->x + (rng_float(&w->fx_rng) - 0.5f) * 0.25f,
                    .y = d->y + (rng_float(&w->fx_rng) - 0.5f) * 0.25f,
                    .z = 0.3f,
                    .vx = (rng_float(&w->fx_rng) - 0.5f) * 0.25f,
                    .vy = (rng_float(&w->fx_rng) - 0.5f) * 0.25f,
                    .vz = 0.75f + rng_float(&w->fx_rng) * 0.4f,
                    .life = 0.9f, .max_life = 0.9f,
                    .kind = PARTICLE_SMOKE,
                    .color = abgr_u(g, g, g, 175)
                });
            }
        }
    }

    // 3. Integrate ballistic particles (blood droplets with gravity, sparks, rising smoke)
    int pw = 0;
    for (int i = 0; i < w->particle_count; i++) {
        particle_t p = w->particles[i];
        p.life -= dt;
        if (p.life <= 0.0f) continue;

        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.z += p.vz * dt;

        if (p.kind == PARTICLE_SMOKE) {
            p.vx *= (1.0f - 1.5f * dt);
            p.vy *= (1.0f - 1.5f * dt);
        } else {
            p.vz -= 14.0f * dt;
            if (p.z <= 0.0f) {
                p.z = 0.0f;
                p.vz = -p.vz * 0.25f;
                p.vx *= 0.45f;
                p.vy *= 0.45f;
            }
        }
        w->particles[pw++] = p;
    }
    w->particle_count = pw;
    if (pw < UNIT_MAX_PARTICLES) w->particle_head = 0;
}

void units_tick(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q, float dt) {
    if (dt <= 0.0f) return;
    if (w->move_marker_timer > 0.0f) {
        w->move_marker_timer -= dt;
        if (w->move_marker_timer < 0.0f) w->move_marker_timer = 0.0f;
    }

    update_fx(w, dt);

    // 1. Detect map edits along active paths & continue truncated long paths
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active) continue;

        if (u->fire_cd > 0.0f) {
            u->fire_cd -= dt;
            if (u->fire_cd < 0.0f) u->fire_cd = 0.0f;
        }
        if (u->path_fade > 0.0f) {
            u->path_fade -= dt / UNIT_PATH_FADE_SEC;
            if (u->path_fade < 0.0f) u->path_fade = 0.0f;
        }

        if (u->state == UNIT_STATE_IDLE) continue;

        if (!u->path_pending && u->map_gen_seen != m->generation) {
            u->map_gen_seen = m->generation;
            bool need_repath = unit_remaining_path_blocked(m, u);
            if (u->state == UNIT_STATE_ROUTED) {
                bool depot_still_valid = false;
                for (int d = 0; d < m->depot_count; d++) {
                    uint8_t df = m->depots[d].faction;
                    if (m->depots[d].tx == u->goal_tx && m->depots[d].ty == u->goal_ty &&
                        (df == u->faction || df == (uint8_t)DEPOT_FACTION_NEUTRAL)) {
                        depot_still_valid = true;
                        break;
                    }
                }
                if (!depot_still_valid || need_repath) {
                    int dtx = u->goal_tx, dty = u->goal_ty;
                    if (map_find_nearest_depot(m, u->x, u->y, u->faction, &dtx, &dty)) {
                        u->goal_tx = (int16_t)dtx;
                        u->goal_ty = (int16_t)dty;
                        u->goal_ox = 0.5f;
                        u->goal_oy = 0.5f;
                        u->path_pending = true;
                        path_queue_enqueue(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, true);
                    } else {
                        u->wp_count = 0;
                        u->wp_idx = 0;
                    }
                }
            } else if (need_repath) {
                u->path_pending = true;
                path_queue_enqueue(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy, false);
            }
        }
        if (u->path_truncated && !u->path_pending && u->wp_count > 0 && (u->wp_count - u->wp_idx) <= 4) {
            u->path_pending = true;
            path_queue_enqueue(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy, u->state == UNIT_STATE_ROUTED);
        }
    }

    // 2. Process budgeted A* requests
    process_path_queue(w, m, astar, q);

    // 3. Rebuild zero-allocation spatial hash + supply truck & per-faction active lists
    int n_cells = m->w * m->h;
    memset(w->cell_head, 0xFF, (size_t)n_cells * sizeof(int32_t));
    uint16_t supply_trucks[MAX_UNITS];
    int supply_truck_count = 0;
    uint16_t fac_ids[2][MAX_UNITS];
    int fac_cnt[2] = { 0, 0 };
    uint16_t tank_ids[2][MAX_UNITS];
    int tank_cnt[2] = { 0, 0 };
    uint16_t vet_ids[2][MAX_UNITS];
    int vet_cnt[2] = { 0, 0 };

    for (int i = 0; i < MAX_UNITS; i++) {
        w->unit_next[i] = -1;
        unit_t* u = &w->units[i];
        if (!u->active) continue;
        uint8_t f = (u->faction < 2u) ? u->faction : 0u;
        fac_ids[f][fac_cnt[f]++] = (uint16_t)i;
        if (u->kind == UNIT_SUPPLY) supply_trucks[supply_truck_count++] = (uint16_t)i;
        if (u->kind == UNIT_TANK) tank_ids[f][tank_cnt[f]++] = (uint16_t)i;
        if (u->rank >= 2u && u->state != UNIT_STATE_ROUTED) vet_ids[f][vet_cnt[f]++] = (uint16_t)i;

        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        if (tx < 0) tx = 0;
        if (ty < 0) ty = 0;
        if (tx >= m->w) tx = m->w - 1;
        if (ty >= m->h) ty = m->h - 1;
        int c = ty * m->w + tx;
        w->unit_next[i] = w->cell_head[c];
        w->cell_head[c] = i;
    }

    // 4. Auto-combat firing pass (uses rock-only LOS across water!)
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || u->state == UNIT_STATE_ROUTED) continue;
        if (u->ammo == 0u || u->fire_cd > 0.0f) continue;

        float range = unit_attack_range((unit_kind_t)u->kind);
        if (range <= 0.0f) continue;

        uint8_t enemy_f = (u->faction == 0u) ? 1u : 0u;
        float range2 = range * range;
        int best_e = -1;
        float best_d2 = range2 + 1.0f;

        for (int ei = 0; ei < fac_cnt[enemy_f]; ei++) {
            int j = fac_ids[enemy_f][ei];
            const unit_t* e = &w->units[j];
            if (!e->active) continue;
            float dx = e->x - u->x;
            float dy = e->y - u->y;
            float d2 = dx * dx + dy * dy;
            if (d2 <= range2 && d2 < best_d2) {
                if (astar_los_clear(m, u->x, u->y, e->x, e->y)) {
                    best_d2 = d2;
                    best_e = j;
                }
            }
        }

        u->target_id = (int16_t)best_e;
        if (best_e < 0) continue;

        unit_t* tgt = &w->units[best_e];
        float dx = tgt->x - u->x;
        float dy = tgt->y - u->y;
        float iso_dx = (dx - dy) * ISO_HALF_W;
        float iso_dy = (dx + dy) * ISO_HALF_H;
        u->theta = atan2f(iso_dy, iso_dx);
        u->facing = angle_to_facing(u->theta, (u->kind == UNIT_SOLDIER) ? 8 : 16);

        // Consume ammo & set weapon cooldown
        u->ammo--;
        w->total_shots_fired++;
        float cd = unit_fire_cooldown((unit_kind_t)u->kind) * (1.0f - 0.06f * (float)u->rank);
        float sp = sqrtf(u->vx * u->vx + u->vy * u->vy);
        if (u->kind == UNIT_SOLDIER) {
            if (u->psych_state == PSYCH_PINNED) cd *= 1.7f;
            else if (sp >= 0.6f) cd *= 1.4f;
        }
        u->fire_cd = cd;

        uint8_t wkind = (u->kind == UNIT_TANK) ? 1u : 0u;
        float tlife = (wkind == 1u) ? 0.26f : 0.14f;
        push_tracer(w, (tracer_t){
            .x0 = u->x, .y0 = u->y,
            .x1 = tgt->x, .y1 = tgt->y,
            .life = tlife, .max_life = tlife,
            .kind = wkind, .faction = u->faction
        });
        push_audio_event(w, u->x, u->y, AUDIO_EVT_FIRE, wkind, 0u);

        // Damage, suppression, morale & XP
        float dmg = ((wkind == 1u) ? 58.0f : 14.0f) * (1.0f + 0.08f * (float)u->rank);
        float mor_hit = ((wkind == 1u) ? 24.0f : 7.0f) * (1.0f - 0.12f * (float)tgt->rank);
        float supp_hit = (wkind == 1u) ? 55.0f : 22.0f;

        tgt->hp -= dmg;
        tgt->morale -= mor_hit;
        tgt->suppression += supp_hit;
        if (tgt->morale < 0.0f) tgt->morale = 0.0f;
        if (tgt->suppression > 100.0f) tgt->suppression = 100.0f;

        if (u->xp < 60000u) u->xp = (uint16_t)(u->xp + 12u);
        u->rank = unit_rank_from_xp(u->xp);

        // Tank cannon splash suppression (radius 2.5 tiles around impact)
        if (wkind == 1u) {
            for (int ei = 0; ei < fac_cnt[enemy_f]; ei++) {
                int k = fac_ids[enemy_f][ei];
                if (k == best_e) continue;
                unit_t* near_e = &w->units[k];
                if (!near_e->active) continue;
                float sdx = near_e->x - tgt->x;
                float sdy = near_e->y - tgt->y;
                if (sdx * sdx + sdy * sdy <= 2.5f * 2.5f) {
                    near_e->suppression += 25.0f;
                    near_e->morale -= 5.0f;
                    if (near_e->suppression > 100.0f) near_e->suppression = 100.0f;
                    if (near_e->morale < 0.0f) near_e->morale = 0.0f;
                }
            }
        }

        if (tgt->hp <= 0.0f) {
            kill_unit(w, q, best_e, i, dx, dy);
        } else {
            if (tgt->kind == UNIT_SOLDIER) {
                spawn_blood_burst(w, tgt->x, tgt->y, dx, dy, 5, 0.9f);
                push_audio_event(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 0u, 0u);
            } else {
                spawn_armor_burst(w, tgt->x, tgt->y, 5, 2);
                push_audio_event(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 1u, 0u);
            }
        }
    }

    // 5. Logistics, psychology, steering, separation, tracks, footsteps, obstacle resolution
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active) continue;

        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        terrain_t cur_t = map_get_terrain(m, tx, ty);
        float t_speed = terrain_speed_mult(cur_t);
        if (t_speed < 0.25f) t_speed = 0.25f;

        // Friendly / neutral depot proximity (radius 3.0)
        bool near_friendly_depot = false;
        for (int d = 0; d < m->depot_count; d++) {
            uint8_t df = m->depots[d].faction;
            if (df != u->faction && df != (uint8_t)DEPOT_FACTION_NEUTRAL) continue;
            float ddx = ((float)m->depots[d].tx + 0.5f) - u->x;
            float ddy = ((float)m->depots[d].ty + 0.5f) - u->y;
            if (ddx * ddx + ddy * ddy <= 3.0f * 3.0f) {
                near_friendly_depot = true;
                break;
            }
        }

        if (near_friendly_depot) {
            u->supply += 25.0f * dt;
            if (u->supply > u->supply_max) u->supply = u->supply_max;
            if (u->hp < u->hp_max) {
                u->hp += 12.0f * dt;
                if (u->hp > u->hp_max) u->hp = u->hp_max;
            }
            if (u->ammo < u->ammo_max) {
                u->ammo_accum += 12.0f * dt;
                if (u->ammo_accum >= 1.0f) {
                    uint16_t add = (uint16_t)u->ammo_accum;
                    u->ammo_accum -= (float)add;
                    u->ammo = (u->ammo + add > u->ammo_max) ? u->ammo_max : (uint16_t)(u->ammo + add);
                }
            }
            if (u->kind == UNIT_SUPPLY) {
                u->cargo_supply += 60.0f * dt;
                if (u->cargo_supply > u->cargo_supply_max) u->cargo_supply = u->cargo_supply_max;
                if (u->cargo_ammo < u->cargo_ammo_max) {
                    u->cargo_ammo_accum += 40.0f * dt;
                    if (u->cargo_ammo_accum >= 1.0f) {
                        uint16_t add = (uint16_t)u->cargo_ammo_accum;
                        u->cargo_ammo_accum -= (float)add;
                        u->cargo_ammo = (u->cargo_ammo + add > u->cargo_ammo_max)
                            ? u->cargo_ammo_max : (uint16_t)(u->cargo_ammo + add);
                    }
                }
            }
        }

        // Exact-radius (2.5 tiles) friendly mobile supply truck resupply
        if (u->kind != UNIT_SUPPLY && (u->supply < u->supply_max || u->ammo < u->ammo_max)) {
            for (int ti = 0; ti < supply_truck_count; ti++) {
                unit_t* o = &w->units[supply_trucks[ti]];
                if (!o->active || o->faction != u->faction) continue;
                float dx = u->x - o->x;
                float dy = u->y - o->y;
                if (dx * dx + dy * dy > 6.25f) continue;
                if (u->supply < u->supply_max && o->cargo_supply > 0.0f) {
                    float need = u->supply_max - u->supply;
                    float xfer = 15.0f * dt;
                    if (xfer > need) xfer = need;
                    if (xfer > o->cargo_supply) xfer = o->cargo_supply;
                    u->supply += xfer;
                    o->cargo_supply -= xfer;
                }
                if (u->ammo < u->ammo_max && o->cargo_ammo > 0u) {
                    u->ammo_accum += 8.0f * dt;
                    if (u->ammo_accum >= 1.0f) {
                        uint16_t want = (uint16_t)u->ammo_accum;
                        uint16_t room = (uint16_t)(u->ammo_max - u->ammo);
                        if (want > room) want = room;
                        if (want > o->cargo_ammo) want = o->cargo_ammo;
                        u->ammo_accum -= (float)want;
                        u->ammo = (uint16_t)(u->ammo + want);
                        o->cargo_ammo = (uint16_t)(o->cargo_ammo - want);
                    }
                }
            }
        }

        // Friendly tank & veteran (rank >= 2) courage aura (exact radius 4.5 tiles)
        bool near_friendly_tank = false;
        bool near_veteran = false;
        uint8_t uf = (u->faction < 2u) ? u->faction : 0u;
        for (int ti = 0; ti < tank_cnt[uf]; ti++) {
            int tid = tank_ids[uf][ti];
            if (tid == i) continue;
            const unit_t* tk = &w->units[tid];
            if (!tk->active || tk->state == UNIT_STATE_ROUTED) continue;
            float dx = u->x - tk->x;
            float dy = u->y - tk->y;
            if (dx * dx + dy * dy <= 4.5f * 4.5f) {
                near_friendly_tank = true;
                break;
            }
        }
        for (int vi = 0; vi < vet_cnt[uf]; vi++) {
            int vid = vet_ids[uf][vi];
            if (vid == i) continue;
            const unit_t* vt = &w->units[vid];
            if (!vt->active || vt->state == UNIT_STATE_ROUTED) continue;
            float dx = u->x - vt->x;
            float dy = u->y - vt->y;
            if (dx * dx + dy * dy <= 4.5f * 4.5f) {
                near_veteran = true;
                break;
            }
        }

        // Scan +/-4 spatial neighborhood for 3.5-tile ally aura/isolation & close-range separation
        float sep_x = 0.0f, sep_y = 0.0f;
        int nearby_healthy_allies = 0;
        int nearby_settled_blockers = 0;
        float ri = unit_radius((unit_kind_t)u->kind);
        float mi = unit_mass((unit_kind_t)u->kind);

        int min_cx = (tx - 4 < 0) ? 0 : tx - 4;
        int max_cx = (tx + 4 >= m->w) ? m->w - 1 : tx + 4;
        int min_cy = (ty - 4 < 0) ? 0 : ty - 4;
        int max_cy = (ty + 4 >= m->h) ? m->h - 1 : ty + 4;

        for (int cy = min_cy; cy <= max_cy; cy++) {
            for (int cx = min_cx; cx <= max_cx; cx++) {
                for (int j = w->cell_head[cy * m->w + cx]; j >= 0; j = w->unit_next[j]) {
                    if (j == i) continue;
                    unit_t* o = &w->units[j];
                    if (!o->active) continue;

                    float dx = u->x - o->x;
                    float dy = u->y - o->y;
                    float d2 = dx * dx + dy * dy;

                    if (o->faction == u->faction && d2 <= 3.5f * 3.5f) {
                        if (o->state != UNIT_STATE_ROUTED && unit_injury_level(o) != INJURY_HEAVY) {
                            nearby_healthy_allies++;
                        }
                    }

                    if (d2 >= 2.25f) continue; /* fast skip separation beyond max (ri+rj)*1.12 */

                    float rj = unit_radius((unit_kind_t)o->kind);
                    float min_sep = (ri + rj) * 1.12f;
                    if (d2 < min_sep * min_sep) {
                        float d = sqrtf(d2);
                        float nx, ny;
                        if (d > 1e-4f) {
                            nx = dx / d;
                            ny = dy / d;
                        } else {
                            float ang = (float)((i * 73 + j * 31) & 255) * (TWO_PI_F / 256.0f);
                            nx = cosf(ang);
                            ny = sinf(ang);
                            d = 0.01f;
                        }
                        float overlap = (min_sep - d) / min_sep;
                        float mj = unit_mass((unit_kind_t)o->kind);
                        float weight = mj / (mi + mj);
                        float strength = (u->state == UNIT_STATE_IDLE) ? 2.2f : 4.2f;
                        sep_x += nx * overlap * weight * strength;
                        sep_y += ny * overlap * weight * strength;

                        if (o->state == UNIT_STATE_IDLE && o->faction == u->faction) {
                            nearby_settled_blockers++;
                        }
                    }
                }
            }
        }

        // Psychology: suppression decay, morale & STEADY/PINNED/ROUTED transitions
        float supp_decay = 8.0f + 1.5f * (float)u->rank + ((near_friendly_tank || near_veteran) ? 3.0f : 0.0f);
        u->suppression -= supp_decay * dt;
        if (u->suppression < 0.0f) u->suppression = 0.0f;

        injury_level_t inj = unit_injury_level(u);
        float ally_bonus = (float)nearby_healthy_allies * 0.5f;
        if (ally_bonus > 3.0f) ally_bonus = 3.0f;
        float morale_rate = 1.2f + 0.4f * (float)u->rank;
        if (near_friendly_depot) morale_rate += 6.0f;
        if (u->supply > 0.0f) {
            morale_rate += ally_bonus;
            if (near_friendly_tank || near_veteran) morale_rate += 1.8f;
        } else {
            morale_rate -= 2.0f;
        }
        if (inj == INJURY_HEAVY) morale_rate -= 2.5f;
        if (u->suppression >= 40.0f) morale_rate -= 3.5f;

        bool isolated_under_fire = (u->suppression > 15.0f && nearby_healthy_allies == 0 && !near_friendly_tank && !near_veteran);
        if (isolated_under_fire) {
            if (morale_rate < 0.0f) morale_rate *= 1.5f;
            else morale_rate -= 1.5f;
        } else if (morale_rate < 0.0f && (near_friendly_tank || near_veteran) && u->suppression > 0.0f) {
            morale_rate *= 0.75f; // courage aura steadies morale loss under fire
        }

        if (morale_rate < 0.0f) {
            morale_rate *= (1.0f - 0.12f * (float)u->rank);
        }
        u->morale += morale_rate * dt;
        if (u->morale < 0.0f) u->morale = 0.0f;
        if (u->morale > 100.0f) u->morale = 100.0f;

        if (u->morale < 20.0f && u->state != UNIT_STATE_ROUTED) {
            u->state = UNIT_STATE_ROUTED;
            u->psych_state = PSYCH_ROUTED;
            u->wp_count = 0;
            u->wp_idx = 0;
            u->path_pending = false;
            u->path_truncated = false;
            path_queue_cancel_unit(q, (uint16_t)i);
            push_audio_event(w, u->x, u->y, AUDIO_EVT_PSYCH, 0u, 0u);
            int dtx = tx, dty = ty;
            if (map_find_nearest_depot(m, u->x, u->y, u->faction, &dtx, &dty)) {
                u->goal_tx = (int16_t)dtx;
                u->goal_ty = (int16_t)dty;
                u->goal_ox = 0.5f;
                u->goal_oy = 0.5f;
                u->path_pending = true;
                path_queue_enqueue(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, true);
            }
        } else if (u->state == UNIT_STATE_ROUTED && u->morale >= 45.0f) {
            u->state = UNIT_STATE_IDLE;
            u->psych_state = PSYCH_STEADY;
            u->wp_count = 0;
            u->wp_idx = 0;
            u->path_pending = false;
            u->path_truncated = false;
            path_queue_cancel_unit(q, (uint16_t)i);

            // Rallied Faction-1 defender returns via A* to its defensive line post
            if (u->has_post && u->faction == 1u) {
                int ptx = (int)floorf(u->post_x);
                int pty = (int)floorf(u->post_y);
                u->goal_tx = (int16_t)ptx;
                u->goal_ty = (int16_t)pty;
                u->goal_ox = u->post_x - (float)ptx;
                u->goal_oy = u->post_y - (float)pty;
                u->state = UNIT_STATE_MOVING;
                u->path_pending = true;
                path_queue_enqueue(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy, false);
            }
        }

        if (u->state == UNIT_STATE_ROUTED) {
            u->psych_state = PSYCH_ROUTED;
        } else if (u->kind == UNIT_SOLDIER && (u->suppression >= 40.0f || u->morale < 42.0f)) {
            u->psych_state = PSYCH_PINNED;
        } else if (u->kind != UNIT_SOLDIER && u->suppression >= 75.0f) {
            u->psych_state = PSYCH_PINNED;
        } else {
            u->psych_state = PSYCH_STEADY;
        }

        // Effective movement speed
        float inj_mult = (inj == INJURY_NONE) ? 1.0f : ((inj == INJURY_LIGHT) ? 0.70f : 0.35f);
        float sup_mult = (u->supply > 0.0f) ? 1.0f : 0.55f;
        float psych_mult = 1.0f;
        if (u->psych_state == PSYCH_ROUTED) psych_mult = 1.15f;
        else if (u->psych_state == PSYCH_PINNED) psych_mult = (u->kind == UNIT_SOLDIER) ? 0.32f : 0.65f;
        float rank_mult = 1.0f + 0.04f * (float)u->rank;
        float eff_speed = unit_base_speed((unit_kind_t)u->kind) * t_speed * inj_mult * sup_mult * psych_mult * rank_mult;

        // Waypoint steering
        float des_vx = 0.0f, des_vy = 0.0f;
        if (u->state != UNIT_STATE_IDLE && u->wp_idx < u->wp_count) {
            astar_wp_t target = u->wps[u->wp_idx];
            float dx = target.x - u->x;
            float dy = target.y - u->y;
            float dist = sqrtf(dx * dx + dy * dy);
            bool is_final = (u->wp_idx + 1 >= u->wp_count) && !u->path_truncated;

            if (!is_final && dist < 0.35f) {
                u->wp_idx++;
                if (u->wp_idx < u->wp_count) {
                    target = u->wps[u->wp_idx];
                    dx = target.x - u->x;
                    dy = target.y - u->y;
                    dist = sqrtf(dx * dx + dy * dy);
                    is_final = (u->wp_idx + 1 >= u->wp_count) && !u->path_truncated;
                }
            }

            if (is_final && dist < 0.14f && !u->path_pending) {
                if (u->state == UNIT_STATE_MOVING) {
                    u->state = UNIT_STATE_IDLE;
                }
                u->wp_idx = u->wp_count;
                u->stuck_timer = 0.0f;
            } else if (dist > 1e-4f) {
                float sp = eff_speed;
                if (is_final && dist < 0.6f) {
                    float factor = dist / 0.6f;
                    if (factor < 0.25f) factor = 0.25f;
                    sp *= factor;
                }
                des_vx = (dx / dist) * sp;
                des_vy = (dy / dist) * sp;

                if (is_final && dist < 1.5f && nearby_settled_blockers > 0 && !u->path_pending) {
                    float cur_sp = sqrtf(u->vx * u->vx + u->vy * u->vy);
                    if (cur_sp < eff_speed * 0.25f) {
                        u->stuck_timer += dt;
                        if (u->stuck_timer > 0.6f && u->state == UNIT_STATE_MOVING) {
                            u->state = UNIT_STATE_IDLE;
                            u->wp_idx = u->wp_count;
                            des_vx = 0.0f;
                            des_vy = 0.0f;
                        }
                    } else {
                        u->stuck_timer = 0.0f;
                    }
                } else {
                    u->stuck_timer = 0.0f;
                }
            }
        }

        float target_vx = des_vx + sep_x;
        float target_vy = des_vy + sep_y;
        float tv_len = sqrtf(target_vx * target_vx + target_vy * target_vy);
        float max_v = eff_speed * 1.25f;
        if (tv_len > max_v && tv_len > 1e-4f) {
            target_vx = (target_vx / tv_len) * max_v;
            target_vy = (target_vy / tv_len) * max_v;
        }

        float accel = (u->state == UNIT_STATE_IDLE) ? 10.0f : 8.5f;
        float blend = accel * dt;
        if (blend > 1.0f) blend = 1.0f;
        u->vx += (target_vx - u->vx) * blend;
        u->vy += (target_vy - u->vy) * blend;

        float speed = sqrtf(u->vx * u->vx + u->vy * u->vy);
        if (u->state == UNIT_STATE_IDLE && speed < 0.03f && (sep_x * sep_x + sep_y * sep_y) < 0.01f) {
            u->vx = 0.0f;
            u->vy = 0.0f;
            speed = 0.0f;
        }

        float prev_x = u->x, prev_y = u->y;
        u->x += u->vx * dt;
        u->y += u->vy * dt;
        resolve_obstacles(m, u, ri);

        float moved = sqrtf((u->x - prev_x) * (u->x - prev_x) + (u->y - prev_y) * (u->y - prev_y));

        // Tank & supply truck persistent tread tracks (oriented strictly along movement vector)
        if (u->kind != UNIT_SOLDIER && moved > 1e-4f && cur_t != TERRAIN_WATER && cur_t != TERRAIN_ROCK) {
            u->track_accum += moved;
            if (u->track_accum >= 0.22f) {
                u->track_accum -= 0.22f;
                float mdx = u->x - prev_x;
                float mdy = u->y - prev_y;
                float miso_x = (mdx - mdy) * ISO_HALF_W;
                float miso_y = (mdx + mdy) * ISO_HALF_H;
                uint8_t tdir = angle_to_facing(atan2f(miso_y, miso_x), 8);
                push_decal(w, (decal_t){
                    .x = u->x, .y = u->y, .age = 0.0f, .smoke_timer = 0.0f,
                    .kind = DECAL_TRACK, .dir = tdir, .faction = u->faction,
                    .terrain = (uint8_t)cur_t, .subtype = (u->kind == UNIT_TANK) ? 0u : 1u
                });
                push_audio_event(w, u->x, u->y, AUDIO_EVT_STEP, (uint8_t)cur_t, 1u);
            }
        }

        // Heavily wounded crawling soldiers leave tiny blood drops
        if (u->kind == UNIT_SOLDIER && inj == INJURY_HEAVY && moved > 1e-4f) {
            u->blood_drip_accum += moved;
            if (u->blood_drip_accum >= 0.85f) {
                u->blood_drip_accum -= 0.85f;
                push_decal(w, (decal_t){
                    .x = u->x, .y = u->y, .age = 0.0f, .smoke_timer = 0.0f,
                    .kind = DECAL_BLOOD_POOL, .dir = 0u, .faction = u->faction,
                    .terrain = (uint8_t)cur_t, .subtype = 1u
                });
            }
        }

        // Supply consumption proportional to movement and terrain
        if (speed > 0.1f && !near_friendly_depot) {
            float drain = 0.45f * terrain_supply_mult(cur_t) * dt;
            u->supply -= drain;
            if (u->supply < 0.0f) u->supply = 0.0f;
        }

        // Update screen-projected facing angle, walk animation & footstep audio triggers
        if (speed > 0.08f) {
            float iso_vx = (u->vx - u->vy) * ISO_HALF_W;
            float iso_vy = (u->vx + u->vy) * ISO_HALF_H;
            float desired_theta = atan2f(iso_vy, iso_vx);
            float diff = wrap_angle(desired_theta - u->theta);
            float max_turn = unit_turn_rate((unit_kind_t)u->kind) * dt;
            if (diff > max_turn) diff = max_turn;
            if (diff < -max_turn) diff = -max_turn;
            u->theta = wrap_angle(u->theta + diff);
            u->facing = angle_to_facing(u->theta, (u->kind == UNIT_SOLDIER) ? 8 : 16);
            u->anim_phase += speed * dt * 4.5f;

            if (u->kind == UNIT_SOLDIER) {
                int sh = (int)floorf(u->anim_phase);
                if (sh != u->last_step_half) {
                    u->last_step_half = sh;
                    push_audio_event(w, u->x, u->y, AUDIO_EVT_STEP, (uint8_t)cur_t, 0u);
                }
            }
        }
    }
}

void units_debug_fire_selected(unit_world_t* w) {
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        if (u->ammo > 0u) {
            u->ammo--;
            w->total_shots_fired++;
            if (u->xp < 60000u) u->xp = (uint16_t)(u->xp + 15u);
            u->rank = unit_rank_from_xp(u->xp);
            push_audio_event(w, u->x, u->y, AUDIO_EVT_FIRE, (u->kind == UNIT_TANK) ? 1u : 0u, 0u);
        }
    }
}

void units_debug_wound_selected(unit_world_t* w, path_queue_t* q, float damage) {
    if (damage <= 0.0f) return;
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        u->hp -= damage;
        u->morale -= 10.0f;
        u->suppression += 25.0f;
        if (u->morale < 0.0f) u->morale = 0.0f;
        if (u->suppression > 100.0f) u->suppression = 100.0f;
        if (u->hp <= 0.0f) {
            kill_unit(w, q, i, -1, 1.0f, 0.2f);
        } else if (u->kind == UNIT_SOLDIER) {
            spawn_blood_burst(w, u->x, u->y, 1.0f, 0.2f, 6, 0.9f);
            push_audio_event(w, u->x, u->y, AUDIO_EVT_HIT, 0u, 0u);
        } else {
            spawn_armor_burst(w, u->x, u->y, 6, 2);
            push_audio_event(w, u->x, u->y, AUDIO_EVT_HIT, 1u, 0u);
        }
    }
}

void units_debug_suppress_selected(unit_world_t* w, float morale_delta) {
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        u->morale += morale_delta;
        if (morale_delta < 0.0f) u->suppression += -morale_delta * 1.4f;
        if (u->morale < 0.0f) u->morale = 0.0f;
        if (u->morale > 100.0f) u->morale = 100.0f;
        if (u->suppression > 100.0f) u->suppression = 100.0f;
    }
}

void units_debug_drain_supply_selected(unit_world_t* w) {
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        u->supply = 0.0f;
    }
}
