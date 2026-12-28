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

void units_init(unit_world_t* w) {
    memset(w, 0, sizeof(*w));
    memset(w->cell_head, 0xFF, sizeof(w->cell_head));
    for (int i = 0; i < MAX_UNITS; i++) w->unit_next[i] = -1;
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

void units_spawn_demo_army(unit_world_t* w, const map_t* m, int count, uint32_t seed) {
    units_init(w);
    if (count > MAX_UNITS) count = MAX_UNITS;
    if (count < 1) return;

    uint32_t rng = seed ? seed : 1337u;
    int west_cx = (m->w >= 32) ? 20 : m->w / 4;
    int east_cx = (m->w >= 32) ? (m->w - 21) : (3 * m->w) / 4;
    int mid_y = m->h / 2;

    for (int i = 0; i < count; i++) {
        uint8_t faction = (uint8_t)(i & 1);
        int r100 = i % 100;
        unit_kind_t kind = UNIT_SOLDIER;
        if (r100 >= 80 && r100 < 92) kind = UNIT_TANK;
        else if (r100 >= 92) kind = UNIT_SUPPLY;

        int base_x = (faction == 0u) ? west_cx : east_cx;
        float sx = (float)base_x + 0.5f;
        float sy = (float)mid_y + 0.5f;
        int spread_x = (m->w / 5 > 6) ? (m->w / 5) : 6;
        int spread_y = (m->h / 3 > 6) ? (m->h / 3) : 6;

        for (int tries = 0; tries < 64; tries++) {
            int ox = (int)(lcg_next(&rng) % (uint32_t)(spread_x * 2 + 1)) - spread_x;
            int oy = (int)(lcg_next(&rng) % (uint32_t)(spread_y * 2 + 1)) - spread_y;
            int tx = base_x + ox;
            int ty = mid_y + oy;
            if (tx < 2) tx = 2;
            if (ty < 2) ty = 2;
            if (tx >= m->w - 2) tx = m->w - 3;
            if (ty >= m->h - 2) ty = m->h - 3;
            if (map_is_passable(m, tx, ty)) {
                float fx = 0.25f + ((float)(lcg_next(&rng) & 255u) / 255.0f) * 0.5f;
                float fy = 0.25f + ((float)(lcg_next(&rng) & 255u) / 255.0f) * 0.5f;
                sx = (float)tx + fx;
                sy = (float)ty + fy;
                break;
            }
        }
        int id = units_spawn(w, m, kind, faction, sx, sy);
        if (id >= 0) {
            // Give a few starting veterans so ranks are immediately inspectable
            uint32_t rv = lcg_next(&rng) % 100u;
            if (rv < 12u) w->units[id].xp = 150u;
            else if (rv < 16u) w->units[id].xp = 360u;
            else if (rv < 18u) w->units[id].xp = 750u;
            w->units[id].rank = unit_rank_from_xp(w->units[id].xp);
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
    uint16_t west_ids[MAX_UNITS], east_ids[MAX_UNITS];
    int wn = 0, en = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active || w->units[i].state == UNIT_STATE_ROUTED) continue;
        if (w->units[i].x < (float)m->w * 0.5f) west_ids[wn++] = (uint16_t)i;
        else east_ids[en++] = (uint16_t)i;
    }
    int east_goal_x = (m->w >= 32) ? (m->w - 22) : (3 * m->w) / 4;
    int west_goal_x = (m->w >= 32) ? 22 : m->w / 4;
    order_group_to_tile(w, m, astar, q, west_ids, wn, east_goal_x, m->h / 2, false);
    order_group_to_tile(w, m, astar, q, east_ids, en, west_goal_x, m->h / 2, false);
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
    // Keep strictly inside map borders
    if (u->x < r) u->x = r;
    if (u->y < r) u->y = r;
    if (u->x > (float)m->w - r) u->x = (float)m->w - r;
    if (u->y > (float)m->h - r) u->y = (float)m->h - r;

    int tx = (int)floorf(u->x);
    int ty = (int)floorf(u->y);

    // If center itself landed inside an impassable tile (e.g. rock painted directly onto unit),
    // immediately relocate toward nearest passable tile boundary
    if (!map_is_passable(m, tx, ty)) {
        int px = tx, py = ty;
        if (astar_find_nearest_passable(m, tx, ty, 12, &px, &py)) {
            float cx = (float)px + 0.5f;
            float cy = (float)py + 0.5f;
            float dx = cx - u->x;
            float dy = cy - u->y;
            float len = sqrtf(dx * dx + dy * dy);
            if (len > 1e-4f) {
                u->x = cx;
                u->y = cy;
            } else {
                u->x = cx;
                u->y = cy;
            }
            u->vx = 0.0f;
            u->vy = 0.0f;
            tx = px;
            ty = py;
        }
    }

    // Circle vs impassable tile AABB push-out in 3x3 neighborhood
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
                    // Fallback push toward current passable tile center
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

    // Final safety clamp inside map bounds
    if (u->x < r) u->x = r;
    if (u->y < r) u->y = r;
    if (u->x > (float)m->w - r) u->x = (float)m->w - r;
    if (u->y > (float)m->h - r) u->y = (float)m->h - r;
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

        // Apply sub-tile formation offset to final waypoint when path reached the goal (not truncated)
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
        // Skip redundant start-tile center if unit is already in/near that tile
        if (u->wp_count >= 2) {
            float dx = u->wps[0].x - u->x;
            float dy = u->wps[0].y - u->y;
            if (dx * dx + dy * dy < 0.45f * 0.45f) {
                u->wp_idx = 1;
            }
        }
    }
}

void units_tick(unit_world_t* w, const map_t* m, astar_ctx_t* astar, path_queue_t* q, float dt) {
    if (dt <= 0.0f) return;
    if (w->move_marker_timer > 0.0f) {
        w->move_marker_timer -= dt;
        if (w->move_marker_timer < 0.0f) w->move_marker_timer = 0.0f;
    }

    // 1. Detect map edits along active paths & continue truncated long paths
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || u->state == UNIT_STATE_IDLE) continue;

        if (!u->path_pending && u->map_gen_seen != m->generation) {
            u->map_gen_seen = m->generation;
            bool need_repath = unit_remaining_path_blocked(m, u);
            if (u->state == UNIT_STATE_ROUTED) {
                // Verify target is still a friendly/neutral depot; otherwise retarget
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

    // 3. Rebuild zero-allocation uniform spatial hash (1 cell per tile) + active supply truck list
    int n_cells = m->w * m->h;
    memset(w->cell_head, 0xFF, (size_t)n_cells * sizeof(int32_t));
    uint16_t supply_trucks[MAX_UNITS];
    int supply_truck_count = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        w->unit_next[i] = -1;
        unit_t* u = &w->units[i];
        if (!u->active) continue;
        if (u->kind == UNIT_SUPPLY) {
            supply_trucks[supply_truck_count++] = (uint16_t)i;
        }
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

    // 4. Logistics, morale, steering, separation, obstacle resolution
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active) continue;

        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        terrain_t cur_t = map_get_terrain(m, tx, ty);
        float t_speed = terrain_speed_mult(cur_t);
        if (t_speed < 0.25f) t_speed = 0.25f; // fallback while pushing out of freshly painted obstacle

        // Check friendly / neutral depot proximity (radius 3.0)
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

        // Depot resupply & field treatment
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

        // Exact-radius (2.5 tiles) friendly mobile supply truck resupply across all cell boundaries
        if (u->kind != UNIT_SUPPLY && (u->supply < u->supply_max || u->ammo < u->ammo_max)) {
            for (int ti = 0; ti < supply_truck_count; ti++) {
                unit_t* o = &w->units[supply_trucks[ti]];
                if (o->faction != u->faction) continue;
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

        // Scan +/-2 spatial neighborhood for morale aura (radius 2.0) and pairwise separation
        float sep_x = 0.0f, sep_y = 0.0f;
        int nearby_healthy_allies = 0;
        int nearby_settled_blockers = 0;
        float ri = unit_radius((unit_kind_t)u->kind);
        float mi = unit_mass((unit_kind_t)u->kind);

        int min_cx = (tx - 2 < 0) ? 0 : tx - 2;
        int max_cx = (tx + 2 >= m->w) ? m->w - 1 : tx + 2;
        int min_cy = (ty - 2 < 0) ? 0 : ty - 2;
        int max_cy = (ty + 2 >= m->h) ? m->h - 1 : ty + 2;

        for (int cy = min_cy; cy <= max_cy; cy++) {
            for (int cx = min_cx; cx <= max_cx; cx++) {
                for (int j = w->cell_head[cy * m->w + cx]; j >= 0; j = w->unit_next[j]) {
                    if (j == i) continue;
                    unit_t* o = &w->units[j];
                    if (!o->active) continue;

                    float dx = u->x - o->x;
                    float dy = u->y - o->y;
                    float d2 = dx * dx + dy * dy;

                    // Friendly ally morale aura (radius 2.0)
                    if (o->faction == u->faction && d2 <= 4.0f) {
                        if (o->state != UNIT_STATE_ROUTED && unit_injury_level(o) != INJURY_HEAVY) {
                            nearby_healthy_allies++;
                        }
                    }

                    // Pairwise soft separation
                    float rj = unit_radius((unit_kind_t)o->kind);
                    float min_sep = (ri + rj) * 1.12f;
                    if (d2 < min_sep * min_sep) {
                        float d = sqrtf(d2);
                        float nx, ny;
                        if (d > 1e-4f) {
                            nx = dx / d;
                            ny = dy / d;
                        } else {
                            // Deterministic tie-breaker when exactly overlapping
                            float ang = (float)((i * 73 + j * 31) & 255) * (TWO_PI_F / 256.0f);
                            nx = cosf(ang);
                            ny = sinf(ang);
                            d = 0.01f;
                        }
                        float overlap = (min_sep - d) / min_sep;
                        float mj = unit_mass((unit_kind_t)o->kind);
                        float weight = mj / (mi + mj); // light soldier yields more to heavy tank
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

        // Morale dynamics & panic routing
        injury_level_t inj = unit_injury_level(u);
        float ally_bonus = (float)nearby_healthy_allies * 0.5f;
        if (ally_bonus > 3.0f) ally_bonus = 3.0f;
        float morale_rate = 1.2f + ally_bonus + 0.4f * (float)u->rank;
        if (near_friendly_depot) morale_rate += 6.0f;
        if (u->supply <= 0.0f) morale_rate -= 2.0f;
        if (inj == INJURY_HEAVY) morale_rate -= 2.5f;

        // Higher rank reduces morale drop rate
        if (morale_rate < 0.0f) {
            morale_rate *= (1.0f - 0.12f * (float)u->rank);
        }
        u->morale += morale_rate * dt;
        if (u->morale < 0.0f) u->morale = 0.0f;
        if (u->morale > 100.0f) u->morale = 100.0f;

        if (u->morale < 20.0f && u->state != UNIT_STATE_ROUTED) {
            u->state = UNIT_STATE_ROUTED;
            u->wp_count = 0;
            u->wp_idx = 0;
            u->path_pending = false;
            u->path_truncated = false;
            path_queue_cancel_unit(q, (uint16_t)i);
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
            u->wp_count = 0;
            u->wp_idx = 0;
            u->path_pending = false;
            u->path_truncated = false;
            path_queue_cancel_unit(q, (uint16_t)i);
        }

        // Effective movement speed
        float inj_mult = (inj == INJURY_NONE) ? 1.0f : ((inj == INJURY_LIGHT) ? 0.70f : 0.35f);
        float sup_mult = (u->supply > 0.0f) ? 1.0f : 0.55f;
        float mor_mult = (u->state == UNIT_STATE_ROUTED) ? 1.15f : ((u->morale < 35.0f) ? 0.78f : 1.0f);
        float rank_mult = 1.0f + 0.04f * (float)u->rank;
        float eff_speed = unit_base_speed((unit_kind_t)u->kind) * t_speed * inj_mult * sup_mult * mor_mult * rank_mult;

        // Desired velocity from waypoint following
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

                // Prevent endless jittering against settled allies near final destination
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

        // Blend steering + separation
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

        u->x += u->vx * dt;
        u->y += u->vy * dt;
        resolve_obstacles(m, u, ri);

        // Supply consumption proportional to movement and terrain
        if (speed > 0.1f && !near_friendly_depot) {
            float drain = 0.45f * terrain_supply_mult(cur_t) * dt;
            u->supply -= drain;
            if (u->supply < 0.0f) u->supply = 0.0f;
        }

        // Update screen-projected facing angle & walk animation phase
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
        }
    }
}

void units_debug_fire_selected(unit_world_t* w) {
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        if (u->ammo > 0u) {
            u->ammo--;
            if (u->xp < 60000u) u->xp = (uint16_t)(u->xp + 15u);
            u->rank = unit_rank_from_xp(u->xp);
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
        if (u->morale < 0.0f) u->morale = 0.0f;
        if (u->hp <= 0.0f) {
            u->hp = 0.0f;
            u->active = false;
            u->selected = false;
            u->path_pending = false;
            if (w->active_count > 0) w->active_count--;
            if (q) path_queue_cancel_unit(q, (uint16_t)i);
        }
    }
}

void units_debug_suppress_selected(unit_world_t* w, float morale_delta) {
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        u->morale += morale_delta;
        if (u->morale < 0.0f) u->morale = 0.0f;
        if (u->morale > 100.0f) u->morale = 100.0f;
    }
}

void units_debug_drain_supply_selected(unit_world_t* w) {
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        u->supply = 0.0f;
    }
}
