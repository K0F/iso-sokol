#include "campaign.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <direct.h>
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "iso.h"

#define CAMP_PI_F 3.14159265358979323846f
#define CAMP_TWO_PI_F 6.28318530717958647692f

#define CAMPAIGN_SAVE_MAGIC "ISO_SOKOL_CAMPAIGN_V1"

typedef struct {
    unit_kind_t kind;
    const char* label;
    uint32_t cost;
    float build_time;
} produce_entry_t;

static const produce_entry_t k_produce[CAMP_PRODUCE_COUNT] = {
    { UNIT_SOLDIER,     "INF",  40u,  3.0f },
    { UNIT_GRENADIER,   "GRN",  55u,  3.8f },
    { UNIT_MG,          "MG",   65u,  4.5f },
    { UNIT_SNIPER,      "SNP",  90u,  5.5f },
    { UNIT_AT,          "AT",   85u,  5.0f },
    { UNIT_MEDIC,       "MED",  60u,  4.5f },
    { UNIT_SUPPLY,      "SUP",  80u,  5.5f },
    { UNIT_LIGHT_TANK,  "LTK", 140u,  7.5f },
    { UNIT_TANK,        "TNK", 220u,  9.5f },
    { UNIT_HEAVY_TANK,  "HTK", 320u, 12.0f },
    { UNIT_ARTILLERY,   "ART", 240u, 10.5f },
    { UNIT_DRONE,       "DRN", 110u,  6.0f }
};

static const campaign_mission_t k_missions[CAMPAIGN_MISSION_COUNT] = {
    { "OP.01 BRIDGEHEAD",
      "CROSS CENTRAL BRIDGES, SECURE FORWARD WAREHOUSES, DESTROY EAST HQ.",
      96, 96, 101u, WEATHER_CLEAR, 12.0f, 220.0f, 28, 48, 900.0f, 650.0f, 26, 40, 0.70f },
    { "OP.02 MUDDY FLANKS",
      "AUTUMN RAIN SLOWS ARMOR; USE INFANTRY, ARTILLERY & SUPPLY TRUCKS.",
      112, 112, 207u, WEATHER_RAIN, 7.0f, 260.0f, 34, 60, 950.0f, 850.0f, 38, 55, 0.85f },
    { "OP.03 IRON FROST",
      "FROZEN RIVER ENABLES FLANKING ACROSS ICE AGAINST HEAVY ARMOR.",
      112, 112, 313u, WEATHER_STORM, -12.0f, 300.0f, 40, 72, 1000.0f, 1000.0f, 48, 68, 1.00f },
    { "OP.04 RED CITADEL",
      "LOW VISIBILITY; DEPLOY RECON DRONES TO SPOT FORTIFIED EAST RIDGES.",
      128, 128, 419u, WEATHER_FOG, 4.0f, 340.0f, 46, 84, 1050.0f, 1150.0f, 58, 80, 1.12f },
    { "OP.05 FINAL BASTION",
      "FULL COMBINED-ARMS SIEGE AGAINST THE EASTERN COMMAND BASTION.",
      128, 128, 523u, WEATHER_STORM, -6.0f, 400.0f, 52, 96, 1100.0f, 1350.0f, 72, 96, 1.25f }
};

int ui_hit_test(const ui_button_t* btns, int count, float sx, float sy) {
    if (!btns) return -1;
    for (int i = 0; i < count; i++) {
        const ui_button_t* b = &btns[i];
        if (!b->enabled) continue;
        if (sx >= b->x && sx <= b->x + b->w && sy >= b->y && sy <= b->y + b->h) {
            return b->action;
        }
    }
    return -1;
}

bool ui_point_in_any_button(const ui_button_t* btns, int count, float sx, float sy) {
    if (!btns) return false;
    for (int i = 0; i < count; i++) {
        const ui_button_t* b = &btns[i];
        if (sx >= b->x && sx <= b->x + b->w && sy >= b->y && sy <= b->y + b->h) {
            return true;
        }
    }
    return false;
}

uint32_t campaign_unit_cost(unit_kind_t k) {
    for (int i = 0; i < CAMP_PRODUCE_COUNT; i++) {
        if (k_produce[i].kind == k) return k_produce[i].cost;
    }
    return 0u;
}

float campaign_unit_build_time(unit_kind_t k) {
    for (int i = 0; i < CAMP_PRODUCE_COUNT; i++) {
        if (k_produce[i].kind == k) return k_produce[i].build_time;
    }
    return 0.0f;
}

unit_kind_t campaign_produce_kind(int slot) {
    if (slot < 0 || slot >= CAMP_PRODUCE_COUNT) return UNIT_SOLDIER;
    return k_produce[slot].kind;
}

const char* campaign_produce_label(int slot) {
    if (slot < 0 || slot >= CAMP_PRODUCE_COUNT) return "---";
    return k_produce[slot].label;
}

const char* campaign_kind_label(unit_kind_t k) {
    for (int i = 0; i < CAMP_PRODUCE_COUNT; i++) {
        if (k_produce[i].kind == k) return k_produce[i].label;
    }
    if (k == UNIT_SCOUT) return "SCT";
    if (k == UNIT_HEAVY_ARTY) return "HAR";
    return "---";
}

static bool hq_alive(const faction_econ_t* e, const map_t* m) {
    int id = e->hq_bldg_id;
    return id >= 0 && id < m->building_count &&
           m->buildings[id].active && m->buildings[id].hp > 0.0f &&
           m->buildings[id].kind == BLDG_HQ;
}

static const building_t* hq_building(const faction_econ_t* e, const map_t* m) {
    if (!hq_alive(e, m)) return NULL;
    return &m->buildings[e->hq_bldg_id];
}

int campaign_count_faction_units(const unit_world_t* w, uint8_t faction) {
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == faction) n++;
    }
    return n;
}

void campaign_hq_set_rally(campaign_t* c, const map_t* m, uint8_t faction, int tx, int ty) {
    if (!c || !m || faction >= CAMPAIGN_MAX_FACTIONS) return;
    if (tx < 0) tx = 0;
    if (ty < 0) ty = 0;
    if (tx >= m->w) tx = m->w - 1;
    if (ty >= m->h) ty = m->h - 1;
    c->econ[faction].rally_tx = (int16_t)tx;
    c->econ[faction].rally_ty = (int16_t)ty;
}

static void shift_queue(faction_econ_t* e) {
    for (int i = 1; i < e->queue_count; i++) e->queue[i - 1] = e->queue[i];
    e->queue_count--;
    for (int i = e->queue_count; i < HQ_QUEUE_MAX; i++) e->queue[i] = 0u;
    if (e->queue_count > 0) {
        float t = campaign_unit_build_time((unit_kind_t)e->queue[0]);
        e->build_timer = t;
        e->build_total = t;
    } else {
        e->build_timer = 0.0f;
        e->build_total = 0.0f;
    }
}

bool campaign_hq_enqueue(campaign_t* c, const map_t* m, const unit_world_t* w, uint8_t faction, unit_kind_t kind) {
    if (!c || !m || !w || faction >= CAMPAIGN_MAX_FACTIONS) return false;
    faction_econ_t* e = &c->econ[faction];
    if (!hq_alive(e, m)) return false;
    if (e->queue_count >= HQ_QUEUE_MAX) return false;
    uint32_t cost = campaign_unit_cost(kind);
    if (cost == 0u || e->req < (float)cost) return false;
    if (campaign_count_faction_units(w, faction) + e->queue_count >= e->pop_cap) return false;
    if (campaign_count_faction_units(w, faction) + e->queue_count >= MAX_UNITS) return false;

    e->req -= (float)cost;
    e->queue[e->queue_count++] = (uint8_t)kind;
    if (e->queue_count == 1) {
        float t = campaign_unit_build_time(kind);
        e->build_timer = t;
        e->build_total = t;
    }
    return true;
}

bool campaign_hq_cancel_last(campaign_t* c, uint8_t faction) {
    if (!c || faction >= CAMPAIGN_MAX_FACTIONS) return false;
    faction_econ_t* e = &c->econ[faction];
    if (e->queue_count <= 0) return false;
    int last = e->queue_count - 1;
    e->req += (float)campaign_unit_cost((unit_kind_t)e->queue[last]);
    e->queue[last] = 0u;
    e->queue_count--;
    if (e->queue_count == 0) {
        e->build_timer = 0.0f;
        e->build_total = 0.0f;
    } else if (last == 0) {
        float t = campaign_unit_build_time((unit_kind_t)e->queue[0]);
        e->build_timer = t;
        e->build_total = t;
    }
    return true;
}

// Pick a passable perimeter tile around the 2x2 HQ, nearest to the rally point.
static bool find_hq_spawn_tile(const map_t* m, const building_t* hq,
                               int rally_tx, int rally_ty, bool is_vehicle,
                               int* out_tx, int* out_ty)
{
    bool found = false;
    float best_d2 = 1e18f;
    int best_tx = 0, best_ty = 0;
    int x0 = (int)hq->tx - 1, x1 = (int)hq->tx + (int)hq->w;
    int y0 = (int)hq->ty - 1, y1 = (int)hq->ty + (int)hq->h;

    for (int ty = y0; ty <= y1; ty++) {
        for (int tx = x0; tx <= x1; tx++) {
            if (tx >= (int)hq->tx && tx < (int)hq->tx + (int)hq->w &&
                ty >= (int)hq->ty && ty < (int)hq->ty + (int)hq->h) continue;
            if (!map_in_bounds(m, tx, ty)) continue;
            int idx = ty * m->w + tx;
            if (m->bldg_at[idx] >= 0) continue;
            if (is_vehicle && map_tile_move_cost(m, tx, ty, true) == 0u) continue;
            if (!is_vehicle && !map_is_passable(m, tx, ty)) continue;
            float dx = (float)tx - (float)rally_tx;
            float dy = (float)ty - (float)rally_ty;
            float d2 = dx * dx + dy * dy;
            if (!found || d2 < best_d2) {
                found = true;
                best_d2 = d2;
                best_tx = tx;
                best_ty = ty;
            }
        }
    }
    if (found) {
        *out_tx = best_tx;
        *out_ty = best_ty;
    }
    return found;
}

static uint8_t camp_angle_to_facing(float theta, int num_dirs) {
    float a = fmodf(theta, CAMP_TWO_PI_F);
    if (a < 0.0f) a += CAMP_TWO_PI_F;
    int idx = (int)floorf((a / CAMP_TWO_PI_F) * (float)num_dirs + 0.5f);
    idx %= num_dirs;
    if (idx < 0) idx += num_dirs;
    return (uint8_t)idx;
}

static void order_spawned_to_rally(const map_t* m, unit_world_t* w, path_queue_t* q, int slot,
                                   int rally_tx, int rally_ty)
{
    unit_t* u = &w->units[slot];
    u->goal_tx = (int16_t)rally_tx;
    u->goal_ty = (int16_t)rally_ty;
    u->goal_ox = 0.5f;
    u->goal_oy = 0.5f;

    if (unit_is_air((unit_kind_t)u->kind)) {
        float ax = (float)rally_tx + 0.5f;
        float ay = (float)rally_ty + 0.5f;
        if (ax < 0.5f) ax = 0.5f;
        if (ay < 0.5f) ay = 0.5f;
        if (ax > (float)m->w - 0.5f) ax = (float)m->w - 0.5f;
        if (ay > (float)m->h - 0.5f) ay = (float)m->h - 0.5f;
        u->state = UNIT_STATE_MOVING;
        u->wp_count = 1;
        u->wp_idx = 0;
        u->wps[0].x = ax;
        u->wps[0].y = ay;
        u->path_pending = false;
        u->path_fade = 1.0f;
        return;
    }

    u->state = UNIT_STATE_MOVING;
    u->wp_count = 0;
    u->wp_idx = 0;
    u->path_pending = true;
    u->path_truncated = false;
    u->path_fade = 1.0f;
    u->stuck_timer = 0.0f;
    path_queue_enqueue_ex(q, (uint16_t)slot, (int16_t)rally_tx, (int16_t)rally_ty,
                          0.5f, 0.5f, false, unit_is_vehicle((unit_kind_t)u->kind));
}

static void emit_salvage_fx(unit_world_t* w, float x, float y) {
    if (w->audio_event_count < UNIT_MAX_AUDIO_EVENTS) {
        w->audio_events[w->audio_event_count++] = (audio_event_t){
            .wx = x, .wy = y,
            .kind = (uint8_t)AUDIO_EVT_ACTION,
            .subtype = 0u, .flag = 0u, .intensity = 128u
        };
    }
    for (int k = 0; k < 4; k++) {
        particle_t p = {
            .x = x, .y = y, .z = 0.15f,
            .vx = ((k & 1u) ? 0.9f : -0.9f),
            .vy = ((k & 2u) ? 0.7f : -0.7f),
            .vz = 1.2f + (float)k * 0.25f,
            .life = 0.42f, .max_life = 0.42f,
            .kind = (uint8_t)PARTICLE_SPARK,
            .color = 0xFF46BEFFu /* amber ABGR */
        };
        if (w->particle_count < UNIT_MAX_PARTICLES) {
            w->particles[w->particle_count++] = p;
        } else {
            w->particles[w->particle_head] = p;
            w->particle_head = (w->particle_head + 1) % UNIT_MAX_PARTICLES;
        }
    }
}

static void tick_scrap_salvage(campaign_t* c, map_t* m, unit_world_t* w, float dt) {
    for (int i = 0; i < MAX_UNITS; i++) {
        if (c->salvage_cd[i] > 0.0f) {
            c->salvage_cd[i] -= dt;
            if (c->salvage_cd[i] < 0.0f) c->salvage_cd[i] = 0.0f;
        }
    }
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || u->kind != UNIT_SUPPLY || u->faction >= 2u ||
            u->state == UNIT_STATE_ROUTED || u->garrison_bldg >= 0) continue;
        if (c->salvage_cd[i] > 0.0f) continue;

        int tx0 = (int)floorf(u->x - 2.5f);
        int tx1 = (int)floorf(u->x + 2.5f);
        int ty0 = (int)floorf(u->y - 2.5f);
        int ty1 = (int)floorf(u->y + 2.5f);
        for (int ty = ty0; ty <= ty1; ty++) {
            for (int tx = tx0; tx <= tx1; tx++) {
                if (!map_in_bounds(m, tx, ty)) continue;
                float dx = (float)tx + 0.5f - u->x;
                float dy = (float)ty + 0.5f - u->y;
                if (dx * dx + dy * dy > 2.5f * 2.5f) continue;
                int idx = ty * m->w + tx;
                if (m->prop_kind[idx] != PROP_SCRAP || m->scrap[idx] == 0u) continue;
                m->prop_kind[idx] = (uint8_t)PROP_NONE;
                m->scrap[idx] = 0u;
                c->econ[u->faction].req += 15.0f;
                c->salvage_cd[i] = 1.0f;
                emit_salvage_fx(w, (float)tx + 0.5f, (float)ty + 0.5f);
                tx = tx1 + 1;
                break;
            }
        }
    }
}

static void tick_income(campaign_t* c, map_t* m, unit_world_t* w, float dt) {
    for (int f = 0; f < 2; f++) {
        faction_econ_t* e = &c->econ[f];
        e->req += (float)w->bounty_earned[f];
        w->bounty_earned[f] = 0u;

        const building_t* hq = hq_building(e, m);
        if (!hq) {
            e->hq_bldg_id = -1;
            e->req_rate = 0.0f;
            continue;
        }

        float rate = 8.0f; /* HQ base income */
        for (int b = 0; b < m->building_count; b++) {
            const building_t* bl = &m->buildings[b];
            if (!bl->active || bl->kind == BLDG_HQ || building_damage_stage(bl) >= 2) continue;
            float bonus = 0.0f;
            if (bl->kind == BLDG_FACTORY) bonus = 5.0f;
            else if (bl->kind == BLDG_WAREHOUSE) bonus = 3.0f;
            else if (bl->kind == BLDG_CANTEEN) bonus = 2.0f;
            if (bonus <= 0.0f) continue;
            if (bl->faction == (uint8_t)f &&
                (bl->occupant_count == 0u || bl->occupant_faction == (uint8_t)f)) {
                rate += bonus;
            } else if (bl->faction == DEPOT_FACTION_NEUTRAL &&
                       bl->occupant_faction == (uint8_t)f && bl->occupant_count > 0u) {
                rate += bonus;
            }
        }
        for (int d = 0; d < m->depot_count; d++) {
            if (m->depots[d].faction == (uint8_t)f) rate += 2.0f;
        }
        e->req_rate = rate * e->income_mult;
        e->req += e->req_rate * dt;
        if (e->req > 9999.0f) e->req = 9999.0f;
    }
}

static void tick_production(campaign_t* c, map_t* m, unit_world_t* w, path_queue_t* q, float dt) {
    for (int f = 0; f < 2; f++) {
        faction_econ_t* e = &c->econ[f];
        const building_t* hq = hq_building(e, m);
        if (!hq || e->queue_count <= 0) continue;
        if (campaign_count_faction_units(w, (uint8_t)f) >= e->pop_cap) continue;

        e->build_timer -= dt;
        if (e->build_timer > 0.0f) continue;

        unit_kind_t kind = (unit_kind_t)e->queue[0];
        bool is_veh = unit_is_vehicle(kind);
        int sx = 0, sy = 0;
        if (!find_hq_spawn_tile(m, hq, e->rally_tx, e->rally_ty, is_veh, &sx, &sy)) {
            e->build_timer = 0.25f;
            continue;
        }
        int slot = units_spawn(w, m, kind, (uint8_t)f, (float)sx + 0.5f, (float)sy + 0.5f);
        if (slot < 0) {
            e->build_timer = 0.25f;
            continue;
        }
        unit_t* u = &w->units[slot];
        float dx = (float)e->rally_tx - u->x;
        float dy = (float)e->rally_ty - u->y;
        if (dx * dx + dy * dy > 0.01f) {
            u->theta = atan2f(dy, dx);
            u->facing = camp_angle_to_facing(u->theta, is_veh ? 16 : 8);
        }
        order_spawned_to_rally(m, w, q, slot, e->rally_tx, e->rally_ty);
        shift_queue(e);
    }
}

static uint32_t camp_xorshift(uint32_t* s) {
    uint32_t x = *s;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x ? x : 2463534242u;
    return *s;
}

static void tick_ai_production(campaign_t* c, map_t* m, unit_world_t* w, float dt) {
    faction_econ_t* e = &c->econ[1];
    if (!hq_alive(e, m)) return;
    e->ai_buy_timer -= dt;
    if (e->ai_buy_timer > 0.0f) return;
    e->ai_buy_timer = 3.5f + (float)(camp_xorshift(&c->rng) % 2501u) / 1000.0f; /* 3.5..6.0 s */
    if (campaign_count_faction_units(w, 1u) + e->queue_count >= e->pop_cap) return;

    static const unit_kind_t k_ai_mix[CAMPAIGN_MISSION_COUNT][8] = {
        { UNIT_SOLDIER, UNIT_MG, UNIT_GRENADIER, UNIT_AT, UNIT_SUPPLY, UNIT_LIGHT_TANK, UNIT_SOLDIER, UNIT_ARTILLERY },
        { UNIT_SOLDIER, UNIT_MG, UNIT_AT, UNIT_SUPPLY, UNIT_LIGHT_TANK, UNIT_ARTILLERY, UNIT_GRENADIER, UNIT_TANK },
        { UNIT_SOLDIER, UNIT_AT, UNIT_TANK, UNIT_LIGHT_TANK, UNIT_ARTILLERY, UNIT_SUPPLY, UNIT_MG, UNIT_HEAVY_TANK },
        { UNIT_SOLDIER, UNIT_SNIPER, UNIT_DRONE, UNIT_AT, UNIT_TANK, UNIT_ARTILLERY, UNIT_MEDIC, UNIT_HEAVY_TANK },
        { UNIT_SOLDIER, UNIT_MG, UNIT_AT, UNIT_TANK, UNIT_HEAVY_TANK, UNIT_ARTILLERY, UNIT_SUPPLY, UNIT_DRONE }
    };
    int tier = (c->active_mission >= 0 && c->active_mission < CAMPAIGN_MISSION_COUNT) ? c->active_mission : 0;
    uint32_t pick = camp_xorshift(&c->rng) % 8u;
    for (int k = 0; k < 8; k++) {
        unit_kind_t kind = k_ai_mix[tier][(pick + (uint32_t)k) % 8u];
        if (campaign_unit_cost(kind) <= (uint32_t)e->req) {
            (void)campaign_hq_enqueue(c, m, w, 1u, kind);
            return;
        }
    }
    (void)campaign_hq_enqueue(c, m, w, 1u, UNIT_SOLDIER);
}

static void tick_ai_hq_spot_and_wave(campaign_t* c, map_t* m, unit_world_t* w, path_queue_t* q) {
    if (w->ai_attack_timer < 9.5f) c->ai_hq_wave_sent = false;

    const building_t* phq = hq_building(&c->econ[0], m);
    const building_t* ehq = hq_building(&c->econ[1], m);
    if (!phq || !ehq) return;

    if (!c->econ[1].ai_hq_spotted) {
        for (int dy = 0; dy < (int)phq->h && !c->econ[1].ai_hq_spotted; dy++) {
            for (int dx = 0; dx < (int)phq->w; dx++) {
                if (units_tile_fog(w, 1u, (int)phq->tx + dx, (int)phq->ty + dy) == FOG_VISIBLE) {
                    c->econ[1].ai_hq_spotted = true;
                    break;
                }
            }
        }
    }
    if (!c->econ[1].ai_hq_spotted || c->ai_hq_wave_sent || w->ai_attack_timer < 9.5f) return;
    c->ai_hq_wave_sent = true;

    int gx = (int)phq->tx, gy = (int)phq->ty;
    int ordered = 0;
    for (int i = 0; i < MAX_UNITS && ordered < 12; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || u->faction != 1u || u->garrison_bldg >= 0) continue;
        if (u->state == UNIT_STATE_ROUTED || u->psych_state == PSYCH_PINNED || u->retreating) continue;
        if (u->kind == UNIT_DRONE || u->kind == UNIT_SUPPLY || u->kind == UNIT_MEDIC) continue;
        u->goal_tx = (int16_t)gx;
        u->goal_ty = (int16_t)gy;
        u->goal_ox = 0.5f;
        u->goal_oy = 0.5f;
        u->state = UNIT_STATE_MOVING;
        u->wp_count = 0;
        u->wp_idx = 0;
        u->path_pending = true;
        u->path_truncated = false;
        u->path_fade = 1.0f;
        u->stuck_timer = 0.0f;
        path_queue_enqueue_ex(q, (uint16_t)i, (int16_t)gx, (int16_t)gy,
                              0.5f, 0.5f, false, unit_is_vehicle((unit_kind_t)u->kind));
        ordered++;
    }
}

void campaign_tick(campaign_t* c, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q, float dt) {
    (void)astar;
    if (!c || !m || !w) return;
    c->mission_time += dt;
    c->player_kia = w->kia_by_faction[0];
    c->enemy_kia = w->kia_by_faction[1];
    c->promotions_count = (int)w->promotions_by_faction[0];
    c->survivors_count = campaign_count_faction_units(w, 0u);
    tick_income(c, m, w, dt);
    tick_scrap_salvage(c, m, w, dt);
    tick_production(c, m, w, q, dt);
    tick_ai_production(c, m, w, dt);
    tick_ai_hq_spot_and_wave(c, m, w, q);
}

const campaign_mission_t* campaign_get_mission(int idx) {
    if (idx < 0 || idx >= CAMPAIGN_MISSION_COUNT) return NULL;
    return &k_missions[idx];
}

void campaign_init(campaign_t* c) {
    if (!c) return;
    memset(c, 0, sizeof(*c));
    for (int f = 0; f < CAMPAIGN_MAX_FACTIONS; f++) {
        c->econ[f].hq_bldg_id = -1;
        c->econ[f].income_mult = 1.0f;
    }
    c->rng = 0x5A17C0DEu;
}

void campaign_new(campaign_t* c) {
    campaign_init(c);
}

static int place_hq_near(map_t* m, int cx, int cy, uint8_t faction, float hp) {
    for (int r = 0; r <= 14; r++) {
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                if (abs(dx) != r && abs(dy) != r) continue;
                int tx = cx + dx, ty = cy + dy;
                if (tx < 2 || ty < 2 || tx + 1 >= m->w - 2 || ty + 1 >= m->h - 2) continue;
                int id = map_place_hq(m, tx, ty, faction, hp);
                if (id >= 0) return id;
            }
        }
    }
    return -1;
}

static int place_near(map_t* m, int cx, int cy, building_kind_t kind, uint8_t faction, float hp) {
    for (int r = 0; r <= 14; r++) {
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                if (abs(dx) != r && abs(dy) != r) continue;
                int tx = cx + dx, ty = cy + dy;
                if (tx < 2 || ty < 2 || tx + 1 >= m->w - 2 || ty + 1 >= m->h - 2) continue;
                int idx = ty * m->w + tx;
                terrain_t t = (terrain_t)m->terrain[idx];
                if (t == TERRAIN_WATER || t == TERRAIN_DEPOT || t == TERRAIN_ROCK) continue;
                if (m->bldg_at[idx] >= 0) continue;
                int id = map_add_building(m, tx, ty, kind, faction, 0u);
                if (id >= 0) {
                    if (hp > 0.0f) {
                        m->buildings[id].hp = hp;
                        m->buildings[id].hp_max = hp;
                    }
                    return id;
                }
            }
        }
    }
    return -1;
}

static bool spawn_starter(unit_world_t* w, const map_t* m, unit_kind_t kind,
                          uint8_t faction, float cx, float cy, int idx, int* out_slot)
{
    for (int r = 0; r <= 10; r++) {
        for (int k = 0; k < 16; k++) {
            int ang = (k * 360) / 16;
            float rad = (float)r * 1.4f;
            float wx = cx + cosf((float)ang * (CAMP_PI_F / 180.0f)) * rad;
            float wy = cy + sinf((float)ang * (CAMP_PI_F / 180.0f)) * rad;
            int tx = (int)floorf(wx), ty = (int)floorf(wy);
            if (!map_in_bounds(m, tx, ty)) continue;
            if (!map_is_passable(m, tx, ty)) continue;
            if (m->bldg_at[ty * m->w + tx] >= 0) continue;
            int slot = units_spawn(w, m, kind, faction, (float)tx + 0.5f, (float)ty + 0.5f);
            if (slot >= 0) {
                if (out_slot) *out_slot = slot;
                return true;
            }
        }
    }
    (void)idx;
    return false;
}

static void sort_veterans(veteran_entry_t* arr, int n) {
    for (int i = 1; i < n; i++) {
        veteran_entry_t key = arr[i];
        int j = i - 1;
        while (j >= 0 && (arr[j].xp < key.xp ||
               (arr[j].xp == key.xp && arr[j].frags < key.frags))) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
    }
}

void campaign_start_mission(campaign_t* c, int mission_idx, map_t* m,
                            unit_world_t* w, astar_ctx_t* astar, path_queue_t* q)
{
    if (!c || !m || !w || !astar || !q) return;
    const campaign_mission_t* ms = campaign_get_mission(mission_idx);
    if (!ms) return;

    map_generate_demo(m, ms->map_w, ms->map_h, ms->seed);
    astar_ctx_init(astar);
    path_queue_init(q);
    units_init(w);
    w->ai_enabled = true;
    w->fog_enabled = true;
    w->ai_attack_timer = 4.5f;
    w->weather.auto_weather = false;
    w->weather.auto_temp = false;
    w->weather.kind = ms->weather;
    m->temperature_c = ms->temp_c;
    m->freeze_level = (ms->temp_c <= -8.0f) ? 1.0f : ((ms->temp_c <= -4.0f) ? 0.70f : 0.0f);
    m->generation++;

    int west_dx = (ms->map_w >= 32) ? 16 : ms->map_w / 4;
    int east_dx = (ms->map_w >= 32) ? (ms->map_w - 17) : (3 * ms->map_w) / 4;
    int mid_y = ms->map_h / 2;

    int phq = place_hq_near(m, west_dx - 3, mid_y - 1, 0u, ms->player_hq_hp);
    int ehq = place_hq_near(m, east_dx + 2, mid_y - 1, 1u, ms->enemy_hq_hp);

    for (int f = 0; f < CAMPAIGN_MAX_FACTIONS; f++) {
        faction_econ_t* e = &c->econ[f];
        memset(e, 0, sizeof(*e));
        e->hq_bldg_id = -1;
        e->income_mult = 1.0f;
    }

    c->econ[0].hq_bldg_id = (int8_t)phq;
    c->econ[0].req = ms->start_req;
    c->econ[0].pop_cap = ms->player_pop_cap;
    c->econ[0].income_mult = 1.0f;
    campaign_hq_set_rally(c, m, 0u, ms->map_w / 2 - 8, mid_y);

    c->econ[1].hq_bldg_id = (int8_t)ehq;
    c->econ[1].req = 120.0f;
    c->econ[1].pop_cap = ms->ai_pop_cap;
    c->econ[1].income_mult = ms->ai_income_mult;
    c->econ[1].ai_buy_timer = 3.5f;
    campaign_hq_set_rally(c, m, 1u, ms->map_w / 2 + 8, mid_y);

    // Two contested neutral warehouses near the north/south bridge approaches
    (void)place_near(m, ms->map_w / 2 - 3, (int)(ms->map_h * 0.22f) + 4,
                     BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0.0f);
    (void)place_near(m, ms->map_w / 2 + 1, (int)(ms->map_h * 0.78f) - 4,
                     BLDG_WAREHOUSE, (uint8_t)DEPOT_FACTION_NEUTRAL, 0.0f);

    // Mission-scaled defensive bunkers around the enemy HQ (never on its immediate perimeter)
    int bunkers = 1 + mission_idx * 2;
    for (int b = 0; b < bunkers; b++) {
        int ang = (b * 360) / (bunkers > 0 ? bunkers : 1) + 20;
        float rad = 5.0f + (float)(b % 2) * 1.5f;
        int bx = east_dx + 1 + (int)lroundf(cosf((float)ang * (CAMP_PI_F / 180.0f)) * rad);
        int by = mid_y + (int)lroundf(sinf((float)ang * (CAMP_PI_F / 180.0f)) * rad);
        (void)place_near(m, bx, by, BLDG_BUNKER, 1u, 0.0f);
    }

    // Deploy up to pop_cap - 8 top veterans; stash overflow intact in reserve
    c->reserve_count = 0;
    c->deployed_veterans = 0;
    int max_deploy = c->econ[0].pop_cap - 8;
    if (max_deploy < 0) max_deploy = 0;
    veteran_entry_t* sorted = (veteran_entry_t*)malloc(sizeof(veteran_entry_t) * (size_t)(c->roster_count > 0 ? c->roster_count : 1));
    if (sorted && c->roster_count > 0) {
        memcpy(sorted, c->roster, sizeof(veteran_entry_t) * (size_t)c->roster_count);
        sort_veterans(sorted, c->roster_count);
    }
    int deploy_n = (c->roster_count < max_deploy) ? c->roster_count : max_deploy;
    for (int i = 0; i < c->roster_count; i++) {
        if (i < deploy_n) {
            const veteran_entry_t* v = &sorted[i];
            float cx = (float)(west_dx - 6 - (i % 3));
            float cy = (float)(mid_y - 10 + ((i / 3) % 20));
            int slot = -1;
            if (spawn_starter(w, m, (unit_kind_t)v->kind, 0u, cx, cy, i, &slot)) {
                unit_t* su = &w->units[slot];
                su->xp = v->xp;
                su->frags = v->frags;
                su->rank = v->rank;
                c->deployed_veterans++;
            }
        } else {
            c->reserve[c->reserve_count++] = sorted[i];
        }
    }
    free(sorted);

    static const unit_kind_t k_recruit_mix[12] = {
        UNIT_SOLDIER, UNIT_TANK, UNIT_MG, UNIT_SOLDIER, UNIT_AT, UNIT_SUPPLY,
        UNIT_GRENADIER, UNIT_LIGHT_TANK, UNIT_ARTILLERY, UNIT_SNIPER, UNIT_MEDIC, UNIT_SCOUT
    };
    int want_blue = ms->player_start_units - c->deployed_veterans;
    for (int i = 0; i < want_blue; i++) {
        float cx = (float)(west_dx - 5 - (i % 4));
        float cy = (float)(mid_y - 10 + ((i / 4) % 20));
        (void)spawn_starter(w, m, k_recruit_mix[i % 12], 0u, cx, cy, i, NULL);
    }

    static const unit_kind_t k_red_mix[10] = {
        UNIT_SOLDIER, UNIT_MG, UNIT_TANK, UNIT_SOLDIER, UNIT_AT,
        UNIT_GRENADIER, UNIT_LIGHT_TANK, UNIT_ARTILLERY, UNIT_SUPPLY, UNIT_SNIPER
    };
    for (int i = 0; i < ms->enemy_start_units; i++) {
        float cx = (float)(east_dx + 1 + (i % 4));
        float cy = (float)(mid_y - 10 + ((i / 4) % 20));
        (void)spawn_starter(w, m, k_red_mix[i % 10], 1u, cx, cy, i, NULL);
    }

    c->active_mission = mission_idx;
    c->replay_mode = (mission_idx < c->current_mission);
    c->ai_hq_wave_sent = false;
    c->mission_time = 0.0f;
    c->enemy_kia = 0u;
    c->player_kia = 0u;
    c->survivors_count = 0;
    c->promotions_count = 0;
    memset(c->salvage_cd, 0, sizeof(c->salvage_cd));
    units_update_fog(w, m);
}

campaign_outcome_t campaign_check_outcome(const campaign_t* c, const map_t* m) {
    if (!c || !m) return CAMP_OUTCOME_NONE;
    if (!hq_alive(&c->econ[1], m)) return CAMP_OUTCOME_VICTORY;
    if (!hq_alive(&c->econ[0], m)) return CAMP_OUTCOME_DEFEAT;
    return CAMP_OUTCOME_NONE;
}

void campaign_on_victory(campaign_t* c, const unit_world_t* w, const char* save_path_or_null) {
    if (!c) return;
    if (w) {
        c->player_kia = w->kia_by_faction[0];
        c->enemy_kia = w->kia_by_faction[1];
        c->promotions_count = (int)w->promotions_by_faction[0];
    }
    if (c->replay_mode || c->active_mission < c->current_mission) {
        if (w) c->survivors_count = campaign_count_faction_units(w, 0u);
        return;
    }

    veteran_entry_t merged[CAMPAIGN_MAX_ROSTER * 2];
    memset(merged, 0, sizeof(merged));
    int n = 0;
    int extra_promo = 0;
    if (w) {
        for (int i = 0; i < MAX_UNITS && n < (int)(sizeof(merged) / sizeof(merged[0])); i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || u->faction != 0u) continue;
            uint8_t rk = unit_rank_from_xp(u->xp);
            if (rk > u->rank) extra_promo++;
            merged[n].kind = u->kind;
            merged[n].xp = u->xp;
            merged[n].frags = u->frags;
            merged[n].rank = rk;
            n++;
        }
    }
    for (int i = 0; i < c->reserve_count && n < (int)(sizeof(merged) / sizeof(merged[0])); i++) {
        merged[n].kind = c->reserve[i].kind;
        merged[n].xp = c->reserve[i].xp;
        merged[n].frags = c->reserve[i].frags;
        merged[n].rank = c->reserve[i].rank;
        n++;
    }
    sort_veterans(merged, n);
    int keep = (n > CAMPAIGN_MAX_ROSTER) ? CAMPAIGN_MAX_ROSTER : n;
    memcpy(c->roster, merged, sizeof(veteran_entry_t) * (size_t)keep);
    c->roster_count = keep;
    c->survivors_count = keep;
    c->promotions_count += extra_promo;

    int next = c->active_mission + 1;
    if (next > CAMPAIGN_MISSION_COUNT - 1) next = CAMPAIGN_MISSION_COUNT - 1;
    c->current_mission = next;
    c->missions_won++;
    if (c->unlocked_mission < next) c->unlocked_mission = next;
    if (c->active_mission >= CAMPAIGN_MISSION_COUNT - 1) c->campaign_completed = true;

    if (save_path_or_null) {
        (void)campaign_save_to_path(c, save_path_or_null);
    }
}

void campaign_on_defeat(campaign_t* c) {
    if (!c) return;
    c->reserve_count = 0;
}

bool campaign_default_save_path(char* out_buf, size_t cap) {
    if (!out_buf || cap < 16) return false;
#ifdef _WIN32
    const char* base = getenv("LOCALAPPDATA");
    if (!base || !*base) base = getenv("APPDATA");
    if (!base || !*base) base = getenv("USERPROFILE");
    if (!base || !*base) base = getenv("HOME");
    if (!base || !*base) return false;
    int n = snprintf(out_buf, cap, "%s\\iso-sokol\\campaign.sav", base);
    return n > 0 && (size_t)n < cap;
#else
    const char* home = getenv("HOME");
    if (!home || !*home) return false;
    int n = snprintf(out_buf, cap, "%s/.local/share/iso-sokol/campaign.sav", home);
    return n > 0 && (size_t)n < cap;
#endif
}

static bool make_parent_dirs(const char* path) {
    char tmp[1024];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return false;
    memcpy(tmp, path, len + 1u);
    char* start = tmp + 1;
#ifdef _WIN32
    if (len >= 3 && tmp[1] == ':' && (tmp[2] == '\\' || tmp[2] == '/')) {
        start = tmp + 3;
    } else if (len >= 2 && tmp[0] == '\\' && tmp[1] == '\\') {
        char* p = tmp + 2;
        while (*p && *p != '\\' && *p != '/') p++;
        if (*p) p++;
        while (*p && *p != '\\' && *p != '/') p++;
        start = (*p) ? p + 1 : p;
    }
#endif
    for (char* p = start; *p; p++) {
        if (*p == '/' || *p == '\\') {
            char saved = *p;
            *p = '\0';
#ifdef _WIN32
            if (_mkdir(tmp) != 0 && errno != EEXIST) return false;
#else
            if (mkdir(tmp, 0755) != 0 && errno != EEXIST) return false;
#endif
            *p = saved;
        }
    }
    return true;
}

bool campaign_save_to_path(const campaign_t* c, const char* path) {
    if (!c || !path || !*path) return false;
    if (!make_parent_dirs(path)) return false;
    char tmp_path[1024];
    if (snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) >= (int)sizeof(tmp_path)) return false;
    FILE* fp = fopen(tmp_path, "w");
    if (!fp) return false;
    fprintf(fp, "%s\n", CAMPAIGN_SAVE_MAGIC);
    fprintf(fp, "unlocked %d\n", c->unlocked_mission);
    fprintf(fp, "current_mission %d\n", c->current_mission);
    fprintf(fp, "missions_won %d\n", c->missions_won);
    fprintf(fp, "campaign_completed %d\n", c->campaign_completed ? 1 : 0);
    fprintf(fp, "roster_count %d\n", c->roster_count);
    for (int i = 0; i < c->roster_count; i++) {
        const veteran_entry_t* v = &c->roster[i];
        fprintf(fp, "u %u %u %u %u\n",
                (unsigned)v->kind, (unsigned)v->xp, (unsigned)v->frags, (unsigned)v->rank);
    }
    if (fclose(fp) != 0) {
        (void)remove(tmp_path);
        return false;
    }
#ifdef _WIN32
    if (!MoveFileExA(tmp_path, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        (void)remove(tmp_path);
        return false;
    }
#else
    if (rename(tmp_path, path) != 0) {
        (void)remove(tmp_path);
        return false;
    }
#endif
    return true;
}

bool campaign_load_from_path(campaign_t* c, const char* path) {
    if (!c || !path || !*path) return false;
    campaign_init(c);
    FILE* fp = fopen(path, "r");
    if (!fp) return false;

    char line[256];
    bool ok = false;
    bool magic_ok = false;
    int expected_roster = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (!magic_ok) {
            char magic[64] = { 0 };
            if (sscanf(line, "%63s", magic) != 1 || strcmp(magic, CAMPAIGN_SAVE_MAGIC) != 0) break;
            magic_ok = true;
            ok = true;
            continue;
        }
        int a = 0, b = 0, d = 0, e = 0;
        char key[32] = { 0 };
        if (strncmp(line, "unlocked ", 9) == 0) {
            if (sscanf(line, "%31s %d", key, &a) != 2 || a < 0 || a >= CAMPAIGN_MISSION_COUNT) { ok = false; break; }
            c->unlocked_mission = a;
        } else if (strncmp(line, "current_mission ", 16) == 0) {
            if (sscanf(line, "%31s %d", key, &a) != 2 || a < 0 || a >= CAMPAIGN_MISSION_COUNT) { ok = false; break; }
            c->current_mission = a;
        } else if (strncmp(line, "missions_won ", 13) == 0) {
            if (sscanf(line, "%31s %d", key, &a) != 2 || a < 0 || a > 10000) { ok = false; break; }
            c->missions_won = a;
        } else if (strncmp(line, "campaign_completed ", 19) == 0) {
            if (sscanf(line, "%31s %d", key, &a) != 2 || (a != 0 && a != 1)) { ok = false; break; }
            c->campaign_completed = (a == 1);
        } else if (strncmp(line, "roster_count ", 13) == 0) {
            if (sscanf(line, "%31s %d", key, &a) != 2 || a < 0 || a > CAMPAIGN_MAX_ROSTER) { ok = false; break; }
            expected_roster = a;
        } else if (strncmp(line, "u ", 2) == 0) {
            if (sscanf(line, "%31s %d %d %d %d", key, &a, &b, &d, &e) != 5 ||
                a < 0 || a >= UNIT_KIND_COUNT || b < 0 || b > 65535 ||
                d < 0 || d > 65535 || e < 0 || e > 3 ||
                c->roster_count >= CAMPAIGN_MAX_ROSTER) { ok = false; break; }
            veteran_entry_t* v = &c->roster[c->roster_count++];
            v->kind = (uint8_t)a;
            v->xp = (uint16_t)b;
            v->frags = (uint16_t)d;
            v->rank = (uint8_t)e;
        }
    }
    fclose(fp);
    if (!ok || c->roster_count != expected_roster || c->current_mission > c->unlocked_mission) {
        campaign_init(c);
        return false;
    }
    return true;
}
