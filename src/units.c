#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "units.h"
#include "iso.h"

#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

#define PI_F 3.14159265358979323846f
#define TWO_PI_F 6.28318530717958647692f

#define TICK_ASTAR_EXPANSION_BUDGET 12000u
#define TICK_ASTAR_PATH_BUDGET 64

static double monotonic_us(void) {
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

bool unit_is_vehicle(unit_kind_t k) {
    return k == UNIT_TANK || k == UNIT_SUPPLY || k == UNIT_ARTILLERY ||
           k == UNIT_LIGHT_TANK || k == UNIT_HEAVY_TANK || k == UNIT_HEAVY_ARTY;
}

bool unit_is_air(unit_kind_t k) {
    return k == UNIT_DRONE;
}

bool unit_is_armored(unit_kind_t k) {
    return k == UNIT_LIGHT_TANK || k == UNIT_TANK || k == UNIT_HEAVY_TANK;
}

float unit_vision_range(unit_kind_t k) {
    switch (k) {
        case UNIT_DRONE:      return 15.0f;
        case UNIT_SCOUT:      return 13.0f;
        case UNIT_SNIPER:     return 11.5f;
        case UNIT_LIGHT_TANK: return 9.5f;
        case UNIT_TANK:
        case UNIT_HEAVY_TANK: return 8.5f;
        case UNIT_ARTILLERY:
        case UNIT_HEAVY_ARTY:
        case UNIT_SUPPLY:     return 7.5f;
        default:              return 7.0f;
    }
}

static float armor_dmg_mult(unit_kind_t tgt_kind, unit_kind_t atk_kind) {
    if (tgt_kind == UNIT_HEAVY_TANK) {
        if (!unit_is_vehicle(atk_kind) && atk_kind != UNIT_AT && atk_kind != UNIT_GRENADIER) return 0.05f;
        if (atk_kind == UNIT_LIGHT_TANK) return 0.45f;
        if (atk_kind == UNIT_GRENADIER) return 0.35f;
        return 1.0f;
    }
    if (tgt_kind == UNIT_TANK) {
        if (!unit_is_vehicle(atk_kind) && atk_kind != UNIT_AT && atk_kind != UNIT_GRENADIER) return 0.15f;
        if (atk_kind == UNIT_GRENADIER) return 0.60f;
        return 1.0f;
    }
    if (tgt_kind == UNIT_LIGHT_TANK) {
        if (!unit_is_vehicle(atk_kind) && atk_kind != UNIT_AT && atk_kind != UNIT_GRENADIER) return 0.40f;
        return 1.0f;
    }
    return 1.0f;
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
        case UNIT_SOLDIER:    return 0.18f;
        case UNIT_MG:         return 0.20f;
        case UNIT_SNIPER:     return 0.18f;
        case UNIT_MEDIC:      return 0.18f;
        case UNIT_GRENADIER:  return 0.18f;
        case UNIT_SCOUT:      return 0.18f;
        case UNIT_AT:         return 0.20f;
        case UNIT_DRONE:      return 0.22f;
        case UNIT_SUPPLY:     return 0.32f;
        case UNIT_LIGHT_TANK: return 0.30f;
        case UNIT_TANK:       return 0.36f;
        case UNIT_HEAVY_TANK: return 0.42f;
        case UNIT_ARTILLERY:  return 0.36f;
        case UNIT_HEAVY_ARTY: return 0.40f;
        default:              return 0.25f;
    }
}

float unit_base_speed(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 2.10f;
        case UNIT_TANK:       return 2.80f;
        case UNIT_SUPPLY:     return 2.50f;
        case UNIT_MG:         return 1.45f;
        case UNIT_SNIPER:     return 2.25f;
        case UNIT_ARTILLERY:  return 2.00f;
        case UNIT_MEDIC:      return 2.15f;
        case UNIT_GRENADIER:  return 2.00f;
        case UNIT_SCOUT:      return 2.85f;
        case UNIT_AT:         return 1.75f;
        case UNIT_LIGHT_TANK: return 3.65f;
        case UNIT_HEAVY_TANK: return 1.85f;
        case UNIT_HEAVY_ARTY: return 1.45f;
        case UNIT_DRONE:      return 4.40f;
        default:              return 2.00f;
    }
}

float unit_attack_range(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 5.5f;
        case UNIT_TANK:       return 9.0f;
        case UNIT_MG:         return 7.5f;
        case UNIT_SNIPER:     return 10.5f;
        case UNIT_ARTILLERY:  return 14.5f;
        case UNIT_GRENADIER:  return 4.8f;
        case UNIT_SCOUT:      return 5.0f;
        case UNIT_AT:         return 6.5f;
        case UNIT_LIGHT_TANK: return 7.5f;
        case UNIT_HEAVY_TANK: return 10.5f;
        case UNIT_HEAVY_ARTY: return 19.0f;
        default:              return 0.0f;
    }
}

float unit_min_attack_range(unit_kind_t k) {
    if (k == UNIT_ARTILLERY) return 4.0f;
    if (k == UNIT_HEAVY_ARTY) return 5.5f;
    return 0.0f;
}

float unit_supply_aura_range(unit_kind_t k) {
    return (k == UNIT_SUPPLY) ? 2.5f : 0.0f;
}

float unit_heal_aura_range(unit_kind_t k) {
    return (k == UNIT_MEDIC) ? 2.5f : 0.0f;
}

float unit_fire_cooldown(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 0.75f;
        case UNIT_TANK:       return 2.10f;
        case UNIT_MG:         return 0.34f;
        case UNIT_SNIPER:     return 2.40f;
        case UNIT_ARTILLERY:  return 4.20f;
        case UNIT_GRENADIER:  return 2.60f;
        case UNIT_SCOUT:      return 0.62f;
        case UNIT_AT:         return 3.30f;
        case UNIT_LIGHT_TANK: return 1.15f;
        case UNIT_HEAVY_TANK: return 3.25f;
        case UNIT_HEAVY_ARTY: return 6.20f;
        default:              return 0.0f;
    }
}

uint16_t unit_effective_reload_ms(const unit_t* u) {
    if (!u) return 0u;
    uint16_t base = u->reload_base_ms;
    if (base == 0u) base = (uint16_t)lroundf(unit_fire_cooldown((unit_kind_t)u->kind) * 1000.0f);
    if (base == 0u) return 0u;
    uint16_t fc = (u->frags > 12u) ? 12u : u->frags;
    float mult = 1.0f - 0.0085f * sqrtf((float)u->xp) - 0.015f * (float)fc;
    if (mult < 0.58f) mult = 0.58f;
    int ms = (int)lroundf((float)base * mult);
    if (ms < 120) ms = 120;
    return (uint16_t)ms;
}

float unit_damage_mult(const unit_t* u) {
    if (!u) return 1.0f;
    uint16_t fc = (u->frags > 12u) ? 12u : u->frags;
    float m = 1.0f + 0.014f * sqrtf((float)u->xp) + 0.045f * (float)fc;
    return (m > 2.05f) ? 2.05f : m;
}

float unit_damage_taken_mult(const unit_t* u) {
    if (!u) return 1.0f;
    uint8_t rk = unit_rank_from_xp(u->xp);
    if (u->rank > rk) rk = u->rank;
    if (rk > 3u) rk = 3u;
    uint16_t fc = (u->frags > 10u) ? 10u : u->frags;
    float m = 1.0f - 0.11f * (float)rk - 0.0065f * sqrtf((float)u->xp) - 0.010f * (float)fc;
    if (m < 0.46f) m = 0.46f;
    if (m > 1.00f) m = 1.00f;
    return m;
}

float unit_supp_taken_mult(const unit_t* u) {
    if (!u) return 1.0f;
    uint8_t rk = unit_rank_from_xp(u->xp);
    if (u->rank > rk) rk = u->rank;
    if (rk > 3u) rk = 3u;
    float m = 1.0f - 0.10f * (float)rk - 0.0045f * sqrtf((float)u->xp);
    if (m < 0.55f) m = 0.55f;
    if (m > 1.00f) m = 1.00f;
    return m;
}

uint32_t unit_kill_bounty(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 15u;
        case UNIT_GRENADIER:  return 20u;
        case UNIT_MG:         return 24u;
        case UNIT_SNIPER:     return 32u;
        case UNIT_AT:         return 30u;
        case UNIT_SCOUT:      return 20u;
        case UNIT_MEDIC:      return 22u;
        case UNIT_SUPPLY:     return 28u;
        case UNIT_LIGHT_TANK: return 50u;
        case UNIT_TANK:       return 80u;
        case UNIT_HEAVY_TANK: return 115u;
        case UNIT_ARTILLERY:  return 85u;
        case UNIT_HEAVY_ARTY: return 110u;
        case UNIT_DRONE:      return 38u;
        default:              return 15u;
    }
}

float unit_precision(const unit_t* u) {
    if (!u) return 0.28f;
    float base = 0.28f;
    switch ((unit_kind_t)u->kind) {
        case UNIT_SNIPER:     base = 0.52f; break;
        case UNIT_HEAVY_TANK: base = 0.40f; break;
        case UNIT_TANK:       base = 0.38f; break;
        case UNIT_LIGHT_TANK: base = 0.34f; break;
        case UNIT_SCOUT:      base = 0.34f; break;
        case UNIT_AT:         base = 0.32f; break;
        case UNIT_SOLDIER:    base = 0.28f; break;
        case UNIT_GRENADIER:  base = 0.26f; break;
        case UNIT_MG:         base = 0.22f; break;
        case UNIT_ARTILLERY:  base = 0.20f; break;
        case UNIT_HEAVY_ARTY: base = 0.18f; break;
        default:              base = 0.28f; break;
    }
    uint8_t rk = unit_rank_from_xp(u->xp);
    if (u->rank > rk) rk = u->rank;
    if (rk > 3u) rk = 3u;
    uint16_t fc = (u->frags > 10u) ? 10u : u->frags;
    float p = base + 0.014f * sqrtf((float)u->xp) + 0.095f * (float)rk + 0.025f * (float)fc;
    if (p < 0.15f) p = 0.15f;
    if (p > 0.98f) p = 0.98f;
    return p;
}

static float unit_dmg_inf(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 14.0f;
        case UNIT_TANK:       return 58.0f;
        case UNIT_MG:         return 8.0f;
        case UNIT_SNIPER:     return 44.0f;
        case UNIT_ARTILLERY:  return 65.0f;
        case UNIT_GRENADIER:  return 38.0f;
        case UNIT_SCOUT:      return 10.0f;
        case UNIT_AT:         return 26.0f;
        case UNIT_LIGHT_TANK: return 28.0f;
        case UNIT_HEAVY_TANK: return 75.0f;
        case UNIT_HEAVY_ARTY: return 95.0f;
        default:              return 0.0f;
    }
}

static float unit_dmg_veh(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 8.0f;
        case UNIT_TANK:       return 58.0f;
        case UNIT_MG:         return 3.0f;
        case UNIT_SNIPER:     return 6.0f;
        case UNIT_ARTILLERY:  return 55.0f;
        case UNIT_GRENADIER:  return 18.0f;
        case UNIT_SCOUT:      return 4.0f;
        case UNIT_AT:         return 115.0f;
        case UNIT_LIGHT_TANK: return 28.0f;
        case UNIT_HEAVY_TANK: return 95.0f;
        case UNIT_HEAVY_ARTY: return 85.0f;
        default:              return 0.0f;
    }
}

static float unit_supp_hit(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 22.0f;
        case UNIT_TANK:       return 55.0f;
        case UNIT_MG:         return 26.0f;
        case UNIT_SNIPER:     return 32.0f;
        case UNIT_ARTILLERY:  return 75.0f;
        case UNIT_GRENADIER:  return 48.0f;
        case UNIT_SCOUT:      return 16.0f;
        case UNIT_AT:         return 42.0f;
        case UNIT_LIGHT_TANK: return 35.0f;
        case UNIT_HEAVY_TANK: return 68.0f;
        case UNIT_HEAVY_ARTY: return 95.0f;
        default:              return 0.0f;
    }
}

static float unit_morale_hit(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 4.8f;
        case UNIT_TANK:       return 16.0f;
        case UNIT_MG:         return 4.2f;
        case UNIT_SNIPER:     return 15.0f;
        case UNIT_ARTILLERY:  return 22.0f;
        case UNIT_GRENADIER:  return 14.0f;
        case UNIT_SCOUT:      return 3.8f;
        case UNIT_AT:         return 16.0f;
        case UNIT_LIGHT_TANK: return 11.0f;
        case UNIT_HEAVY_TANK: return 24.0f;
        case UNIT_HEAVY_ARTY: return 32.0f;
        default:              return 0.0f;
    }
}

static uint8_t unit_weapon_kind(unit_kind_t k) {
    switch (k) {
        case UNIT_TANK:       return 1u;
        case UNIT_MG:         return 2u;
        case UNIT_SNIPER:     return 3u;
        case UNIT_ARTILLERY:  return 4u;
        case UNIT_GRENADIER:  return 5u;
        case UNIT_AT:         return 6u;
        case UNIT_LIGHT_TANK: return 7u;
        case UNIT_HEAVY_TANK: return 8u;
        case UNIT_HEAVY_ARTY: return 9u;
        default:              return 0u;
    }
}

static float unit_mass(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return 1.0f;
        case UNIT_SNIPER:     return 0.9f;
        case UNIT_SCOUT:      return 0.85f;
        case UNIT_MEDIC:      return 0.95f;
        case UNIT_GRENADIER:  return 1.0f;
        case UNIT_AT:         return 1.2f;
        case UNIT_MG:         return 1.3f;
        case UNIT_DRONE:      return 0.3f;
        case UNIT_SUPPLY:     return 4.0f;
        case UNIT_LIGHT_TANK: return 4.5f;
        case UNIT_ARTILLERY:  return 5.5f;
        case UNIT_TANK:       return 6.0f;
        case UNIT_HEAVY_ARTY: return 6.5f;
        case UNIT_HEAVY_TANK: return 9.0f;
        default:              return 1.0f;
    }
}

static float unit_turn_rate(unit_kind_t k) {
    if (unit_is_air(k)) return 16.0f;
    if (!unit_is_vehicle(k)) return 14.0f;
    if (k == UNIT_LIGHT_TANK) return 6.2f;
    if (k == UNIT_HEAVY_TANK || k == UNIT_HEAVY_ARTY) return 3.0f;
    return (k == UNIT_SUPPLY) ? 5.5f : 4.2f;
}

const char* unit_kind_name(unit_kind_t k) {
    switch (k) {
        case UNIT_SOLDIER:    return "SOLDIER";
        case UNIT_TANK:       return "TANK";
        case UNIT_SUPPLY:     return "SUPPLY";
        case UNIT_MG:         return "MG";
        case UNIT_SNIPER:     return "SNIPER";
        case UNIT_ARTILLERY:  return "ARTY";
        case UNIT_MEDIC:      return "MEDIC";
        case UNIT_GRENADIER:  return "GREN";
        case UNIT_SCOUT:      return "SCOUT";
        case UNIT_AT:         return "AT";
        case UNIT_LIGHT_TANK: return "LTANK";
        case UNIT_HEAVY_TANK: return "HTANK";
        case UNIT_HEAVY_ARTY: return "HARTY";
        case UNIT_DRONE:      return "DRONE";
        default:              return "UNIT";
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

const char* units_weather_name(const unit_world_t* w, const map_t* m) {
    if (!w) return "CLR";
    bool cold = (m && m->temperature_c <= 0.0f);
    switch ((weather_kind_t)w->weather.kind) {
        case WEATHER_CLEAR: return "CLR";
        case WEATHER_RAIN:  return cold ? "SNOW" : "RAIN";
        case WEATHER_FOG:   return "FOG";
        case WEATHER_STORM: return cold ? "BLIZ" : "STRM";
        default:            return "CLR";
    }
}

static float weather_direct_range_mult(const unit_world_t* w, const map_t* m) {
    bool cold = (m && m->temperature_c <= 0.0f);
    switch ((weather_kind_t)w->weather.kind) {
        case WEATHER_CLEAR: return 1.00f;
        case WEATHER_RAIN:  return cold ? 0.82f : 0.90f;
        case WEATHER_FOG:   return 0.65f;
        case WEATHER_STORM: return cold ? 0.68f : 0.78f;
        default:            return 1.00f;
    }
}

static float weather_wet_speed_mult(const unit_world_t* w, const map_t* m, terrain_t cur_t, bool is_veh) {
    if (cur_t == TERRAIN_ROAD || cur_t == TERRAIN_DEPOT) return 1.00f;
    if (m && m->temperature_c <= 0.0f) return 1.00f; /* frozen ground doesn't turn wet/muddy */
    switch ((weather_kind_t)w->weather.kind) {
        case WEATHER_RAIN:  return is_veh ? 0.80f : 0.90f;
        case WEATHER_FOG:   return is_veh ? 0.94f : 0.96f;
        case WEATHER_STORM: return is_veh ? 0.68f : 0.82f;
        default:            return 1.00f;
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

static uint8_t dmg_to_intensity(float dmg) {
    if (dmg <= 0.0f) return 38u;
    int v = (int)lroundf(38.0f + dmg * 2.15f);
    if (v < 36) v = 36;
    if (v > 255) v = 255;
    return (uint8_t)v;
}

static int audio_event_priority(audio_evt_kind_t kind, uint8_t subtype, uint8_t flag) {
    switch (kind) {
        case AUDIO_EVT_STEP:     return flag ? 1 : 0;
        case AUDIO_EVT_RELOAD:   return 2;
        case AUDIO_EVT_ACTION:   return 2;
        case AUDIO_EVT_IMPACT:   return (subtype == 2u) ? 3 : 2;
        case AUDIO_EVT_FIRE:     return (subtype == 1u || subtype == 4u || subtype == 6u || subtype == 8u || subtype == 9u) ? 3 : 2;
        case AUDIO_EVT_HIT:      return (flag == 1u || subtype == 1u) ? 3 : 2;
        case AUDIO_EVT_PSYCH:    return 3;
        case AUDIO_EVT_COLLAPSE: return 4;
        case AUDIO_EVT_WEATHER:  return 4;
        case AUDIO_EVT_AIR:      return 4;
    }
    return 0;
}

static void push_audio_event_ex(
    unit_world_t* w, float wx, float wy,
    audio_evt_kind_t kind, uint8_t subtype, uint8_t flag, uint8_t intensity)
{
    audio_event_t ev = (audio_event_t){
        .wx = wx,
        .wy = wy,
        .kind = (uint8_t)kind,
        .subtype = subtype,
        .flag = flag,
        .intensity = intensity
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

static void push_audio_event(unit_world_t* w, float wx, float wy, audio_evt_kind_t kind, uint8_t subtype, uint8_t flag) {
    push_audio_event_ex(w, wx, wy, kind, subtype, flag, 128u);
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

static void spawn_debris_burst(unit_world_t* w, float x, float y, int count, bool is_wood) {
    for (int k = 0; k < count; k++) {
        float ang = rng_float(&w->fx_rng) * TWO_PI_F;
        float sp = 0.8f + rng_float(&w->fx_rng) * 2.4f;
        uint32_t col;
        if (is_wood) {
            uint8_t r = (uint8_t)(108 + (lcg_next(&w->fx_rng) % 48u));
            col = abgr_u(r, (uint8_t)(r - 22), (uint8_t)(r - 48), 245);
        } else {
            uint8_t v = (uint8_t)(95 + (lcg_next(&w->fx_rng) % 55u));
            col = (k & 1) ? abgr_u(v, (uint8_t)(v - 18), (uint8_t)(v - 24), 245) : abgr_u(v, v, v, 240);
        }
        push_particle(w, (particle_t){
            .x = x + (rng_float(&w->fx_rng) - 0.5f) * 0.35f,
            .y = y + (rng_float(&w->fx_rng) - 0.5f) * 0.35f,
            .z = 0.40f + rng_float(&w->fx_rng) * 0.45f,
            .vx = cosf(ang) * sp,
            .vy = sinf(ang) * sp,
            .vz = 2.0f + rng_float(&w->fx_rng) * 3.2f,
            .life = 0.45f + rng_float(&w->fx_rng) * 0.55f,
            .max_life = 1.0f,
            .kind = PARTICLE_DEBRIS,
            .color = col
        });
    }
}

void units_init(unit_world_t* w) {
    memset(w, 0, sizeof(*w));
    memset(w->cell_head, 0xFF, sizeof(w->cell_head));
    for (int i = 0; i < MAX_UNITS; i++) {
        w->unit_next[i] = -1;
        w->units[i].target_id = -1;
        w->units[i].garrison_bldg = -1;
        w->units[i].enter_bldg = -1;
        w->units[i].target_bldg = -1;
    }
    w->weather.kind = (uint8_t)WEATHER_CLEAR;
    w->weather.auto_weather = true;
    w->weather.auto_temp = true;
    w->weather.manual_temp_step = 0u;
    w->weather.weather_timer = 55.0f;
    w->weather.temp_timer = 0.0f;
    w->weather.lightning_cd = 11.0f;
    w->fx_rng = 0x517cc1b7u;
    w->ai_enabled = false;
    w->ai_attack_timer = 4.5f;
    w->ai_recon_timer = 12.0f;
    w->fog_enabled = false;
    w->fog_timer = 0.0f;
    w->air_cd[0] = 0.0f;
    w->air_cd[1] = 20.0f;
}

uint8_t units_tile_fog(const unit_world_t* w, uint8_t faction, int tx, int ty) {
    if (!w || !w->fog_enabled) return FOG_VISIBLE;
    if (faction >= 2u || tx < 0 || ty < 0 || tx >= w->fog_w || ty >= w->fog_h) return FOG_UNEXPLORED;
    return w->fog[faction][ty * w->fog_w + tx];
}

uint8_t units_bldg_fog(const unit_world_t* w, uint8_t faction, const building_t* b) {
    if (!w || !b) return FOG_UNEXPLORED;
    if (!w->fog_enabled) return FOG_VISIBLE;
    uint8_t best = FOG_UNEXPLORED;
    for (int dy = 0; dy < (int)b->h; dy++) {
        for (int dx = 0; dx < (int)b->w; dx++) {
            uint8_t f = units_tile_fog(w, faction, (int)b->tx + dx, (int)b->ty + dy);
            if (f > best) best = f;
        }
    }
    return best;
}

static bool fog_ground_los_clear(
    const map_t* m, int sx, int sy, int sh,
    int tx, int ty, int th, int ignore_bldg)
{
    int dx = tx - sx;
    int dy = ty - sy;
    int adx = (dx < 0) ? -dx : dx;
    int ady = (dy < 0) ? -dy : dy;
    int steps = (adx > ady) ? adx : ady;
    if (steps <= 1) return true;
    int half = steps / 2;
    int sh4 = sh * 4 + 1;
    int th4 = th * 4 + 1;
    for (int k = 1; k < steps; k++) {
        int numx = dx * k;
        int numy = dy * k;
        int ix = sx + ((numx >= 0) ? ((numx + half) / steps) : ((numx - half) / steps));
        int iy = sy + ((numy >= 0) ? ((numy + half) / steps) : ((numy - half) / steps));
        if (ix < 0 || iy < 0 || ix >= m->w || iy >= m->h) return false;
        int idx = iy * m->w + ix;
        if (m->terrain[idx] == TERRAIN_ROCK) return false;
        int b = m->bldg_at[idx];
        if (b >= 0 && b != ignore_bldg) return false;
        int ray_q4 = (sh4 * (steps - k) + th4 * k) / steps;
        if ((int)m->height[idx] * 4 > ray_q4) return false;
    }
    return true;
}

static void fog_stamp_disk(unit_world_t* w, const map_t* m, uint8_t f, int cx, int cy, float radius) {
    int r = (int)ceilf(radius);
    float r2 = radius * radius;
    int minx = (cx - r < 0) ? 0 : cx - r;
    int maxx = (cx + r >= m->w) ? m->w - 1 : cx + r;
    int miny = (cy - r < 0) ? 0 : cy - r;
    int maxy = (cy + r >= m->h) ? m->h - 1 : cy + r;
    for (int ty = miny; ty <= maxy; ty++) {
        int dy = ty - cy;
        int row = ty * m->w;
        for (int tx = minx; tx <= maxx; tx++) {
            int dx = tx - cx;
            if ((float)(dx * dx + dy * dy) <= r2) {
                w->fog[f][row + tx] = FOG_VISIBLE;
            }
        }
    }
}

void units_update_fog(unit_world_t* w, const map_t* m) {
    if (!w || !m || m->w <= 0 || m->h <= 0) return;
    int n_cells = m->w * m->h;
    if (n_cells > MAP_MAX_CELLS) n_cells = MAP_MAX_CELLS;
    if (w->fog_w != m->w || w->fog_h != m->h) {
        memset(w->fog, 0, sizeof(w->fog));
        w->fog_w = m->w;
        w->fog_h = m->h;
    }
    for (int f = 0; f < 2; f++) {
        for (int i = 0; i < n_cells; i++) {
            if (w->fog[f][i] == FOG_VISIBLE) w->fog[f][i] = FOG_EXPLORED;
        }
    }

    // Friendly depots and owned buildings provide local 3-tile perimeter vision
    for (int d = 0; d < m->depot_count; d++) {
        uint8_t df = m->depots[d].faction;
        if (df < 2u) fog_stamp_disk(w, m, df, m->depots[d].tx, m->depots[d].ty, 3.5f);
    }
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        if (!bl->active) continue;
        uint8_t bf = (bl->occupant_count > 0u) ? bl->occupant_faction : bl->faction;
        if (bf < 2u) fog_stamp_disk(w, m, bf, bl->tx + (int)bl->w / 2, bl->ty + (int)bl->h / 2, 3.2f);
    }

    // Active CAS aircraft reveal tiles beneath their flight path
    for (int a = 0; a < MAX_AIRSTRIKES; a++) {
        const airstrike_t* as = &w->airstrikes[a];
        if (!as->active || as->warning_timer > 0.0f || as->faction >= 2u) continue;
        fog_stamp_disk(w, m, as->faction, (int)floorf(as->x), (int)floorf(as->y), 5.5f);
    }

    float w_vis_mult = 1.0f;
    if (w->weather.kind == WEATHER_FOG) w_vis_mult = 0.72f;
    else if (w->weather.kind == WEATHER_STORM) w_vis_mult = 0.84f;

    // Pass 1: flying drones stamp unobstructed vision disks first (eliminates redundant ground LOS checks)
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !unit_is_air((unit_kind_t)u->kind)) continue;
        uint8_t f = (u->faction < 2u) ? u->faction : 0u;
        int ux = (int)floorf(u->x);
        int uy = (int)floorf(u->y);
        if (ux < 0) ux = 0;
        if (uy < 0) uy = 0;
        if (ux >= m->w) ux = m->w - 1;
        if (uy >= m->h) uy = m->h - 1;
        fog_stamp_disk(w, m, f, ux, uy, unit_vision_range((unit_kind_t)u->kind));
    }

    // Pass 2: ground units with per-tile dedup using world scratch buffer (zero stack pressure)
    memset(w->fog_best_vr[0], 0, (size_t)n_cells);
    memset(w->fog_best_vr[1], 0, (size_t)n_cells);

    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || unit_is_air((unit_kind_t)u->kind)) continue;
        uint8_t f = (u->faction < 2u) ? u->faction : 0u;
        unit_kind_t uk = (unit_kind_t)u->kind;
        int ux = (int)floorf(u->x);
        int uy = (int)floorf(u->y);
        if (ux < 0) ux = 0;
        if (uy < 0) uy = 0;
        if (ux >= m->w) ux = m->w - 1;
        if (uy >= m->h) uy = m->h - 1;
        int sh = (int)map_get_height(m, ux, uy);

        float h_vis = (float)sh * 0.50f;
        if (h_vis > 3.5f) h_vis = 3.5f;
        float vr = unit_vision_range(uk) * w_vis_mult + h_vis;
        if (u->garrison_bldg >= 0) vr += 2.0f;
        uint8_t vr_q = (uint8_t)((vr > 30.0f) ? 60 : (int)ceilf(vr * 2.0f));
        int u_idx = uy * m->w + ux;
        if (u->garrison_bldg < 0 && w->fog_best_vr[f][u_idx] >= vr_q) continue;
        if (u->garrison_bldg < 0) w->fog_best_vr[f][u_idx] = vr_q;

        int r = (int)ceilf(vr);
        float vr2 = vr * vr;
        int minx = (ux - r < 0) ? 0 : ux - r;
        int maxx = (ux + r >= m->w) ? m->w - 1 : ux + r;
        int miny = (uy - r < 0) ? 0 : uy - r;
        int maxy = (uy + r >= m->h) ? m->h - 1 : uy + r;

        for (int ty = miny; ty <= maxy; ty++) {
            int dy = ty - uy;
            int row = ty * m->w;
            for (int tx = minx; tx <= maxx; tx++) {
                int idx = row + tx;
                if (w->fog[f][idx] == FOG_VISIBLE) continue; /* already visible: skip redundant LOS */
                int dx = tx - ux;
                float d2 = (float)(dx * dx + dy * dy);
                if (d2 > vr2) continue;
                if (d2 <= 4.0f || fog_ground_los_clear(m, ux, uy, sh, tx, ty, (int)m->height[idx], u->garrison_bldg)) {
                    w->fog[f][idx] = FOG_VISIBLE;
                }
            }
        }
    }
}

bool units_call_airstrike(unit_world_t* w, const map_t* m, uint8_t faction, float tx, float ty) {
    if (!w || !m || faction >= 2u) return false;
    if (!isfinite(tx) || !isfinite(ty)) return false;
    if (w->air_cd[faction] > 0.0f) return false;
    if (tx < 0.0f || ty < 0.0f || tx >= (float)m->w || ty >= (float)m->h) return false;
    if (w->fog_enabled && units_tile_fog(w, faction, (int)floorf(tx), (int)floorf(ty)) == FOG_UNEXPLORED) {
        return false;
    }

    int slot = -1;
    for (int i = 0; i < MAX_AIRSTRIKES; i++) {
        if (!w->airstrikes[i].active) { slot = i; break; }
    }
    if (slot < 0) return false;

    float dir_x = (faction == 0u) ? 0.97014f : -0.97014f;
    float dir_y = (faction == 0u) ? 0.24254f : -0.24254f;
    float speed = 18.0f;

    airstrike_t* as = &w->airstrikes[slot];
    memset(as, 0, sizeof(*as));
    as->active = true;
    as->faction = faction;
    as->target_x = tx;
    as->target_y = ty;
    as->x = tx - dir_x * 22.0f;
    as->y = ty - dir_y * 22.0f;
    as->vx = dir_x * speed;
    as->vy = dir_y * speed;
    as->warning_timer = 0.85f;
    as->bombs_left = 4u;
    as->bomb_cd = 0.0f;
    as->flyover_sound_sent = false;
    static const float k_offsets[4] = { -2.4f, -0.8f, 0.8f, 2.4f };
    for (int k = 0; k < 4; k++) {
        float bx = tx + dir_x * k_offsets[k];
        float by = ty + dir_y * k_offsets[k];
        if (bx < 0.5f) bx = 0.5f;
        if (by < 0.5f) by = 0.5f;
        if (bx > (float)m->w - 0.5f) bx = (float)m->w - 0.5f;
        if (by > (float)m->h - 0.5f) by = (float)m->h - 0.5f;
        as->drop_x[k] = bx;
        as->drop_y[k] = by;
    }

    w->air_cd[faction] = (!w->ai_enabled || faction == 0u) ? 25.0f : 45.0f;
    push_audio_event_ex(w, tx, ty, AUDIO_EVT_AIR, faction, 0u, 200u);
    return true;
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
    if (unit_is_air(kind)) {
        if (wx < 0.5f) wx = 0.5f;
        if (wy < 0.5f) wy = 0.5f;
        if (wx > (float)m->w - 0.5f) wx = (float)m->w - 0.5f;
        if (wy > (float)m->h - 0.5f) wy = (float)m->h - 0.5f;
    } else if (!map_is_passable(m, tx, ty)) {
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
    u->facing = angle_to_facing(u->theta, unit_is_vehicle(kind) ? 16 : 8);
    u->state = UNIT_STATE_IDLE;
    u->psych_state = PSYCH_STEADY;
    u->target_id = -1;
    u->garrison_bldg = -1;
    u->enter_bldg = -1;
    u->target_bldg = -1;
    u->active = true;
    u->morale = 85.0f;
    u->map_gen_seen = m->generation;
    u->goal_tx = (int16_t)floorf(wx);
    u->goal_ty = (int16_t)floorf(wy);
    u->goal_ox = 0.5f;
    u->goal_oy = 0.5f;

    int base_ms = (int)lroundf(unit_fire_cooldown(kind) * 1000.0f);
    if (base_ms > 0) {
        int span = (int)lroundf((float)base_ms * 0.04f);
        if (span < 8) span = 8;
        int off = (int)(lcg_next(&w->fx_rng) % (uint32_t)(2 * span + 1)) - span;
        u->reload_base_ms = (uint16_t)(base_ms + off);
    }
    u->stray_shot_cd = 0.6f + rng_float(&w->fx_rng) * 1.4f;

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
        case UNIT_MG:
            u->hp = u->hp_max = 95.0f;
            u->ammo = u->ammo_max = 48u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_SNIPER:
            u->hp = u->hp_max = 80.0f;
            u->ammo = u->ammo_max = 14u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_ARTILLERY:
            u->hp = u->hp_max = 190.0f;
            u->ammo = u->ammo_max = 8u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_MEDIC:
            u->hp = u->hp_max = 85.0f;
            u->ammo = u->ammo_max = 0u;
            u->supply = u->supply_max = 100.0f;
            u->cargo_supply = u->cargo_supply_max = 240.0f;
            break;
        case UNIT_GRENADIER:
            u->hp = u->hp_max = 105.0f;
            u->ammo = u->ammo_max = 10u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_SCOUT:
            u->hp = u->hp_max = 75.0f;
            u->ammo = u->ammo_max = 24u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_AT:
            u->hp = u->hp_max = 90.0f;
            u->ammo = u->ammo_max = 6u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_LIGHT_TANK:
            u->hp = u->hp_max = 175.0f;
            u->ammo = u->ammo_max = 32u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_HEAVY_TANK:
            u->hp = u->hp_max = 520.0f;
            u->ammo = u->ammo_max = 18u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_HEAVY_ARTY:
            u->hp = u->hp_max = 210.0f;
            u->ammo = u->ammo_max = 6u;
            u->supply = u->supply_max = 100.0f;
            break;
        case UNIT_DRONE:
            u->hp = u->hp_max = 45.0f;
            u->ammo = u->ammo_max = 0u;
            u->supply = u->supply_max = 100.0f;
            break;
        default:
            u->hp = u->hp_max = 100.0f;
            u->supply = u->supply_max = 100.0f;
            break;
    }

    w->active_count++;
    return slot;
}

static bool try_enter_garrison(unit_world_t* w, map_t* m, path_queue_t* q, int uid, int bid) {
    if (!m || uid < 0 || uid >= MAX_UNITS || bid < 0 || bid >= m->building_count) return false;
    unit_t* u = &w->units[uid];
    building_t* b = &m->buildings[bid];
    if (!u->active || unit_is_vehicle((unit_kind_t)u->kind) || unit_is_air((unit_kind_t)u->kind) || !b->active) return false;
    if (u->garrison_bldg == bid) return true;
    if (b->occupant_count >= b->capacity) return false;
    if (b->occupant_count > 0u && b->occupant_faction != u->faction) return false;

    if (u->garrison_bldg >= 0 && u->garrison_bldg < m->building_count) {
        building_t* prev = &m->buildings[u->garrison_bldg];
        if (prev->occupant_count > 0u) prev->occupant_count--;
        if (prev->occupant_count == 0u) prev->occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
    }

    u->garrison_bldg = (int8_t)bid;
    u->enter_bldg = -1;
    u->target_bldg = -1;
    u->x = (float)b->tx + (float)b->w * 0.5f;
    u->y = (float)b->ty + (float)b->h * 0.5f;
    u->vx = 0.0f;
    u->vy = 0.0f;
    u->state = UNIT_STATE_IDLE;
    u->wp_count = 0;
    u->wp_idx = 0;
    u->path_pending = false;
    u->path_truncated = false;
    if (q) path_queue_cancel_unit(q, (uint16_t)uid);

    b->occupant_faction = u->faction;
    b->faction = u->faction; /* captures empty enemy/neutral building */
    b->occupant_count++;
    push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 0u, 0u);
    for (int k = 0; k < MAX_UNITS; k++) {
        if (w->units[k].active && w->units[k].faction == u->faction &&
            w->units[k].target_bldg == (int8_t)bid) {
            w->units[k].target_bldg = -1;
        }
    }
    return true;
}

static void eject_unit_from_garrison(unit_world_t* w, map_t* m, int uid) {
    if (!m || uid < 0 || uid >= MAX_UNITS) return;
    unit_t* u = &w->units[uid];
    if (!u->active || u->garrison_bldg < 0) return;
    int bid = u->garrison_bldg;
    u->garrison_bldg = -1;
    if (bid < m->building_count) {
        building_t* b = &m->buildings[bid];
        if (b->occupant_count > 0u) b->occupant_count--;
        if (b->occupant_count == 0u) b->occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
        int px = b->tx, py = b->ty;
        if (astar_find_nearest_passable(m, b->tx, b->ty, 8, &px, &py)) {
            u->x = (float)px + 0.3f + rng_float(&w->fx_rng) * 0.4f;
            u->y = (float)py + 0.3f + rng_float(&w->fx_rng) * 0.4f;
        }
    }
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
        float phase = (float)ty * (6.2831853f / (float)(m->h > 16 ? m->h : 16));
        int rx = cx + (int)lroundf(sinf(phase * 1.5f) * (float)(m->w / 14));
        first_w = rx - 2;
        last_w = rx + 2;
    }
    *out_west = first_w;
    *out_east = last_w;
}

static unit_kind_t pick_army_kind(int r100) {
    if (r100 < 28) return UNIT_SOLDIER;
    if (r100 < 36) return UNIT_GRENADIER;
    if (r100 < 44) return UNIT_MG;
    if (r100 < 52) return UNIT_SNIPER;
    if (r100 < 59) return UNIT_SCOUT;
    if (r100 < 66) return UNIT_AT;
    if (r100 < 72) return UNIT_MEDIC;
    if (r100 < 79) return UNIT_LIGHT_TANK;
    if (r100 < 85) return UNIT_TANK;
    if (r100 < 89) return UNIT_HEAVY_TANK;
    if (r100 < 93) return UNIT_ARTILLERY;
    if (r100 < 95) return UNIT_HEAVY_ARTY;
    if (r100 < 98) return UNIT_SUPPLY;
    return UNIT_DRONE;
}

void units_spawn_demo_army(unit_world_t* w, map_t* m, int count, uint32_t seed) {
    units_init(w);
    w->ai_enabled = true;
    w->ai_attack_timer = 4.0f;
    w->fog_enabled = true;
    w->air_cd[0] = 0.0f;
    w->air_cd[1] = 28.0f;
    if (count > MAX_UNITS) count = MAX_UNITS;
    if (count < 1) return;

    // Reset building garrisons cleanly on army reset
    for (int b = 0; b < m->building_count; b++) {
        m->buildings[b].occupant_count = 0u;
        m->buildings[b].occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
    }

    uint32_t rng = seed ? seed : 1337u;
    int bridges[3] = { (int)(m->h * 0.22f), m->h / 2, (int)(m->h * 0.78f) };

    int f0_total = (count + 1) / 2;
    int f1_total = count - f0_total;

    // Faction 0 (West, player-controlled combined arms)
    for (int i = 0; i < f0_total; i++) {
        int r100 = (i * 100) / (f0_total > 0 ? f0_total : 1);
        unit_kind_t kind = pick_army_kind(r100);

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

        int depth_min = 5, depth_span = 10;
        if (unit_is_armored(kind)) { depth_min = 9; depth_span = 8; }
        else if (kind == UNIT_ARTILLERY || kind == UNIT_HEAVY_ARTY || kind == UNIT_SUPPLY) { depth_min = 13; depth_span = 8; }
        else if (kind == UNIT_MEDIC || kind == UNIT_DRONE) { depth_min = 7; depth_span = 8; }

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
            w->units[id].facing = angle_to_facing(0.46f, unit_is_vehicle(kind) ? 16 : 8);
            if (unit_fire_cooldown(kind) > 0.0f) {
                w->units[id].fire_cd = (float)(lcg_next(&rng) % 240u) * 0.001f;
            }
        }
    }

    // Faction 1 (East, fortified urban/trench defense line & bunker garrisons)
    int bunker_slots = 0;
    for (int i = 0; i < f1_total; i++) {
        int r100 = (i * 100) / (f1_total > 0 ? f1_total : 1);
        unit_kind_t kind = pick_army_kind(r100);

        int ty;
        if (i % 3 != 0) {
            int b = bridges[i % 3];
            ty = b + (int)(lcg_next(&rng) % 17u) - 8;
        } else {
            int span = (m->h > 20) ? (m->h - 20) : 1;
            ty = 10 + (int)((i * span) / (f1_total > 0 ? f1_total : 1));
        }
        if (ty < 6) ty = 6;
        if (ty >= m->h - 6) ty = m->h - 7;

        int west_b = 0, east_b = 0;
        find_river_banks(m, ty, &west_b, &east_b);

        int dmin = 2, dspan = 4;
        if (unit_is_armored(kind)) { dmin = 6; dspan = 5; }
        else if (kind == UNIT_ARTILLERY || kind == UNIT_HEAVY_ARTY || kind == UNIT_SUPPLY) { dmin = 11; dspan = 6; }
        else if (kind == UNIT_MEDIC || kind == UNIT_DRONE) { dmin = 5; dspan = 5; }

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
            u->facing = angle_to_facing(u->theta, unit_is_vehicle(kind) ? 16 : 8);
            uint32_t rv = lcg_next(&rng) % 100u;
            if (rv < 12u) u->xp = 150u;
            else if (rv < 16u) u->xp = 360u;
            u->rank = unit_rank_from_xp(u->xp);
            if (unit_fire_cooldown(kind) > 0.0f) {
                u->fire_cd = (float)(lcg_next(&rng) % 240u) * 0.001f;
            }

            // Garrison 1-2 defenders into each eastern concrete bunker!
            if ((kind == UNIT_MG || kind == UNIT_SOLDIER) && bunker_slots < 12) {
                for (int b = 0; b < m->building_count; b++) {
                    building_t* bl = &m->buildings[b];
                    if (!bl->active || bl->kind != BLDG_BUNKER || bl->faction != 1u) continue;
                    if (bl->occupant_count < 2u) {
                        int px = bl->tx, py = bl->ty;
                        if (astar_find_nearest_passable(m, bl->tx, bl->ty, 6, &px, &py)) {
                            u->post_x = (float)px + 0.5f;
                            u->post_y = (float)py + 0.5f;
                        }
                        if (try_enter_garrison(w, m, NULL, id, b)) {
                            bunker_slots++;
                        }
                        break;
                    }
                }
            }
        }
    }
    units_update_fog(w, m);
}

static void order_group_to_tile(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    const uint16_t* ids, int n, int gx, int gy, bool set_marker, bool clear_bldg_orders)
{
    if (n <= 0) return;
    uint16_t ground_ids[MAX_UNITS];
    int ground_n = 0;
    uint16_t air_ids[MAX_UNITS];
    int air_n = 0;
    bool is_inf[MAX_UNITS];
    goal_slot_t slots[MAX_UNITS];
    for (int i = 0; i < n; i++) {
        unit_t* u = &w->units[ids[i]];
        if (unit_is_air((unit_kind_t)u->kind)) {
            air_ids[air_n++] = ids[i];
            continue;
        }
        if (u->garrison_bldg >= 0) {
            eject_unit_from_garrison(w, m, ids[i]);
        }
        is_inf[ground_n] = !unit_is_vehicle((unit_kind_t)u->kind);
        ground_ids[ground_n++] = ids[i];
    }

    // Flying units (UNIT_DRONE) fly directly over water, cliffs, walls & buildings with zero A* queueing
    for (int i = 0; i < air_n; i++) {
        unit_t* u = &w->units[air_ids[i]];
        if (clear_bldg_orders) {
            u->enter_bldg = -1;
            u->target_bldg = -1;
        }
        float ax = (float)gx + 0.5f + ((float)((i % 3) - 1) * 0.45f);
        float ay = (float)gy + 0.5f + ((float)(((i / 3) % 3) - 1) * 0.45f);
        if (ax < 0.5f) ax = 0.5f;
        if (ay < 0.5f) ay = 0.5f;
        if (ax > (float)m->w - 0.5f) ax = (float)m->w - 0.5f;
        if (ay > (float)m->h - 0.5f) ay = (float)m->h - 0.5f;
        u->goal_tx = (int16_t)floorf(ax);
        u->goal_ty = (int16_t)floorf(ay);
        u->goal_ox = ax - (float)u->goal_tx;
        u->goal_oy = ay - (float)u->goal_ty;
        u->state = UNIT_STATE_MOVING;
        u->wp_count = 1;
        u->wp_idx = 0;
        u->wps[0].x = ax;
        u->wps[0].y = ay;
        u->path_pending = false;
        u->path_truncated = false;
        u->path_fade = 1.0f;
        u->stuck_timer = 0.0f;
        path_queue_cancel_unit(q, air_ids[i]);
    }

    int assigned = 0;
    if (ground_n > 0) {
        assigned = astar_assign_goal_slots(astar, m, gx, gy, is_inf, ground_n, slots);
        for (int i = 0; i < assigned; i++) {
            unit_t* u = &w->units[ground_ids[i]];
            if (clear_bldg_orders) {
                u->enter_bldg = -1;
                u->target_bldg = -1;
            }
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
            path_queue_enqueue_ex(q, ground_ids[i], slots[i].tx, slots[i].ty,
                                  slots[i].sub_ox, slots[i].sub_oy, false,
                                  unit_is_vehicle((unit_kind_t)u->kind));
        }
    }

    if (set_marker && (assigned > 0 || air_n > 0)) {
        w->move_marker_x = (assigned > 0) ? ((float)slots[0].tx + 0.5f) : ((float)gx + 0.5f);
        w->move_marker_y = (assigned > 0) ? ((float)slots[0].ty + 0.5f) : ((float)gy + 0.5f);
        w->move_marker_timer = 0.85f;
    }
}

static void clear_unit_retreat_override(unit_t* u) {
    u->retreating = false;
    u->retreat_manual = false;
    u->retreat_fail_count = 0u;
    u->retreat_leg_state = 0u;
    u->retreat_override_cd = 8.0f;
}

static void unit_begin_retreat_path(
    unit_t* u, path_queue_t* q, int u_idx, int rtx, int rty, bool is_veh)
{
    u->enter_bldg = -1;
    u->target_bldg = -1;
    u->target_id = -1;
    u->goal_tx = (int16_t)rtx;
    u->goal_ty = (int16_t)rty;
    u->goal_ox = 0.5f;
    u->goal_oy = 0.5f;
    u->wp_count = 0;
    u->wp_idx = 0;
    u->path_truncated = false;
    u->stuck_timer = 0.0f;
    u->state = UNIT_STATE_MOVING;
    u->path_pending = true;
    u->path_fade = 1.0f;
    u->retreat_leg_state = 1u;
    u->retreat_repath_cd = 2.0f;
    path_queue_enqueue_ex(q, (uint16_t)u_idx, u->goal_tx, u->goal_ty, 0.5f, 0.5f, true, is_veh);
}

void units_order_move_list(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    uint8_t faction, const uint16_t* ids, int count, int gx, int gy, bool set_marker)
{
    if (!w || !m || !astar || !q || !ids || count <= 0) return;
    uint16_t valid[MAX_UNITS];
    bool seen[MAX_UNITS];
    memset(seen, 0, sizeof(seen));
    int n = 0;
    for (int i = 0; i < count; i++) {
        uint16_t id = ids[i];
        if (id >= MAX_UNITS || seen[id]) continue;
        seen[id] = true;
        unit_t* u = &w->units[id];
        if (!u->active || u->faction != faction || u->state == UNIT_STATE_ROUTED) continue;
        clear_unit_retreat_override(u);
        valid[n++] = id;
    }
    if (n > 0) {
        order_group_to_tile(w, m, astar, q, valid, n, gx, gy, set_marker, true);
    }
}

void units_order_move(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, int gx, int gy) {
    uint16_t ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 0u &&
            w->units[i].selected && w->units[i].state != UNIT_STATE_ROUTED) {
            ids[n++] = (uint16_t)i;
        }
    }
    units_order_move_list(w, m, astar, q, 0u, ids, n, gx, gy, true);
}

static inline float elev_direct_range(float base_eff_range, int shooter_h, int target_h) {
    float bonus = (float)(shooter_h - target_h);
    if (bonus < -1.5f) bonus = -1.5f;
    if (bonus >  2.5f) bonus =  2.5f;
    float r = base_eff_range + bonus;
    return (r < 1.5f) ? 1.5f : r;
}

static inline bool building_is_military_base(uint8_t kind) {
    return kind == BLDG_HQ || kind == BLDG_BARRACKS || kind == BLDG_TANK_FACTORY;
}

void units_order_building_interact_list(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    uint8_t faction, const uint16_t* ids, int count, int bldg_id, bool set_marker)
{
    if (!w || !m || !astar || !q || !ids || count <= 0) return;
    if (bldg_id < 0 || bldg_id >= m->building_count) return;
    building_t* b = &m->buildings[bldg_id];
    if (!b->active) return;

    uint16_t valid[MAX_UNITS];
    bool seen[MAX_UNITS];
    memset(seen, 0, sizeof(seen));
    int vn = 0;
    bool has_inf = false;
    for (int k = 0; k < count; k++) {
        uint16_t id = ids[k];
        if (id >= MAX_UNITS || seen[id]) continue;
        seen[id] = true;
        const unit_t* u = &w->units[id];
        if (!u->active || u->faction != faction || u->state == UNIT_STATE_ROUTED) continue;
        valid[vn++] = id;
        if (!unit_is_vehicle((unit_kind_t)u->kind) && !unit_is_air((unit_kind_t)u->kind)) has_inf = true;
    }
    if (vn <= 0) return;

    uint8_t enemy_f = (faction == 0u) ? 1u : 0u;
    bool can_inf_enter = (!building_is_military_base(b->kind) || b->faction == faction) &&
                         ((b->occupant_count == 0u) || (b->occupant_faction == faction && b->occupant_count < b->capacity));
    bool hostile_bldg = (b->occupant_count > 0u && b->occupant_faction != faction) ||
                        (b->occupant_count == 0u && b->faction == enemy_f);

    float bcx = (float)b->tx + (float)b->w * 0.5f;
    float bcy = (float)b->ty + (float)b->h * 0.5f;

    uint16_t move_ids[MAX_UNITS];
    int move_n = 0;
    for (int k = 0; k < vn; k++) {
        uint16_t id = valid[k];
        unit_t* u = &w->units[id];
        clear_unit_retreat_override(u);
        bool is_veh = unit_is_vehicle((unit_kind_t)u->kind);
        bool is_air = unit_is_air((unit_kind_t)u->kind);

        if (!is_veh && !is_air && can_inf_enter) {
            if (u->garrison_bldg == bldg_id) continue;
            u->enter_bldg = (int8_t)bldg_id;
            u->target_bldg = -1;
            move_ids[move_n++] = id;
        } else if (is_veh && has_inf && can_inf_enter &&
                   (b->occupant_count == 0u || b->occupant_faction == faction)) {
            // Mixed infantry+vehicle safety: accompanying tanks move beside enterable building without blowing it up!
            u->enter_bldg = -1;
            u->target_bldg = -1;
            move_ids[move_n++] = id;
        } else if (unit_attack_range((unit_kind_t)u->kind) > 0.0f &&
                   (hostile_bldg || (is_veh && !has_inf && b->faction != faction))) {
            u->target_bldg = (int8_t)bldg_id;
            u->enter_bldg = -1;
            float r = unit_attack_range((unit_kind_t)u->kind);
            bool is_ind = (u->kind == UNIT_ARTILLERY || u->kind == UNIT_HEAVY_ARTY);
            if (!is_ind) {
                if (u->garrison_bldg >= 0) r += 1.5f;
                int sh = (int)map_get_height(m, (int)floorf(u->x), (int)floorf(u->y));
                int bh = (int)map_get_height(m, b->tx, b->ty);
                r = elev_direct_range(r, sh, bh);
            }
            float min_r = unit_min_attack_range((unit_kind_t)u->kind);
            float dx = bcx - u->x, dy = bcy - u->y;
            float d = sqrtf(dx * dx + dy * dy);
            if (min_r > 0.0f && d < min_r) {
                float inv = (d > 1e-3f) ? (1.0f / d) : 1.0f;
                float rdx = (d > 1e-3f) ? (-dx * inv) : -1.0f;
                float rdy = (d > 1e-3f) ? (-dy * inv) : 0.0f;
                float want = min_r + 1.5f;
                int rx = (int)floorf(bcx + rdx * want);
                int ry = (int)floorf(bcy + rdy * want);
                if (rx < 1) rx = 1;
                if (rx >= m->w - 1) rx = m->w - 2;
                if (ry < 1) ry = 1;
                if (ry >= m->h - 1) ry = m->h - 2;
                order_group_to_tile(w, m, astar, q, &id, 1, rx, ry, set_marker, false);
                u->target_bldg = (int8_t)bldg_id;
            } else {
                bool need_approach = (d > r) || (!is_ind && !astar_los_clear_ex(m, u->x, u->y, bcx, bcy, u->garrison_bldg, bldg_id));
                if (need_approach) {
                    move_ids[move_n++] = id;
                }
            }
        } else {
            u->enter_bldg = -1;
            u->target_bldg = -1;
            move_ids[move_n++] = id;
        }
    }

    if (move_n > 0) {
        order_group_to_tile(w, m, astar, q, move_ids, move_n, b->tx, b->ty, set_marker, false);
    }
}

void units_order_building_interact(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, int bldg_id) {
    uint16_t ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 0u &&
            w->units[i].selected && w->units[i].state != UNIT_STATE_ROUTED) {
            ids[n++] = (uint16_t)i;
        }
    }
    units_order_building_interact_list(w, m, astar, q, 0u, ids, n, bldg_id, true);
}

void units_eject_garrison_list(unit_world_t* w, map_t* m, uint8_t faction, const uint16_t* ids, int count) {
    if (!w || !m || !ids || count <= 0) return;
    bool seen[MAX_UNITS];
    memset(seen, 0, sizeof(seen));
    for (int k = 0; k < count; k++) {
        uint16_t id = ids[k];
        if (id >= MAX_UNITS || seen[id]) continue;
        seen[id] = true;
        unit_t* u = &w->units[id];
        if (!u->active || u->faction != faction) continue;
        if (u->garrison_bldg >= 0) {
            eject_unit_from_garrison(w, m, (int)id);
        }
    }
}

void units_eject_garrison_selected(unit_world_t* w, map_t* m) {
    if (!w || !m) return;
    uint16_t ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 0u && w->units[i].selected) {
            ids[n++] = (uint16_t)i;
        }
    }
    units_eject_garrison_list(w, m, 0u, ids, n);
}

void units_order_all_cross_map(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q) {
    uint16_t assault_ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (!w->units[i].active || w->units[i].state == UNIT_STATE_ROUTED) continue;
        if (w->units[i].faction == 0u) {
            clear_unit_retreat_override(&w->units[i]);
            assault_ids[n++] = (uint16_t)i;
        }
    }
    int east_target_x = (m->w >= 32) ? (m->w / 2 + 10) : (3 * m->w) / 4;
    order_group_to_tile(w, m, astar, q, assault_ids, n, east_target_x, m->h / 2, false, true);
}

void units_cycle_weather(unit_world_t* w) {
    if (!w) return;
    w->weather.kind = (uint8_t)((w->weather.kind + 1u) % WEATHER_COUNT);
    w->weather.auto_weather = false;
    w->weather.weather_timer = 60.0f;
}

void units_cycle_temperature(unit_world_t* w, map_t* m) {
    if (!w) return;
    // Cycle: 0(AUTO) -> 2(-3C frost/mud) -> 3(-12C deep freeze/river) -> 1(+12C warm) -> 0(AUTO)
    static const uint8_t k_next[4] = { 2u, 0u, 3u, 1u };
    uint8_t cur = (w->weather.manual_temp_step < 4u) ? w->weather.manual_temp_step : 0u;
    uint8_t nxt = k_next[cur];
    w->weather.manual_temp_step = nxt;
    w->weather.auto_temp = (nxt == 0u);
    if (m && nxt != 0u) {
        float target = (nxt == 1u) ? 12.0f : ((nxt == 2u) ? -3.0f : -12.0f);
        m->temperature_c = target;
    }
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
    if (u->garrison_bldg >= 0) return;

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
            if (map_is_passable(m, ntx, nty) && map_step_traversable(m, tx, ty, ntx, nty)) continue;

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
    unit_world_t* w, map_t* m, path_queue_t* q, int victim_id,
    int killer_id, float hit_dx, float hit_dy)
{
    unit_t* v = &w->units[victim_id];
    if (!v->active) return;

    if (v->garrison_bldg >= 0 && m && v->garrison_bldg < m->building_count) {
        building_t* b = &m->buildings[v->garrison_bldg];
        if (b->occupant_count > 0u) b->occupant_count--;
        if (b->occupant_count == 0u) b->occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
    }

    float vx = v->x;
    float vy = v->y;
    uint8_t vf = v->faction;
    unit_kind_t vk = (unit_kind_t)v->kind;
    bool v_veh = unit_is_vehicle(vk);
    uint8_t vdir = v_veh ? ((v->facing >> 1) & 7u) : (v->facing & 7u);

    v->hp = 0.0f;
    v->active = false;
    v->selected = false;
    v->path_pending = false;
    v->target_id = -1;
    v->garrison_bldg = -1;
    v->enter_bldg = -1;
    v->target_bldg = -1;
    if (w->active_count > 0) w->active_count--;
    w->total_casualties++;
    if (q) path_queue_cancel_unit(q, (uint16_t)victim_id);

    // Animated gore / wreck + scrap metal spawn
    if (unit_is_air(vk)) {
        spawn_armor_burst(w, vx, vy, 8, 5);
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 2.5f,
            .kind = DECAL_WRECK, .dir = vdir, .faction = vf, .terrain = 0u,
            .subtype = 6u
        });
        push_audio_event_ex(w, vx, vy, AUDIO_EVT_HIT, 1u, 1u, 220u);
    } else if (!v_veh) {
        spawn_blood_burst(w, vx, vy, hit_dx, hit_dy, 12, 1.35f);
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 0.0f,
            .kind = DECAL_BLOOD_POOL, .dir = 0u, .faction = vf, .terrain = 0u, .subtype = 0u
        });
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 0.0f,
            .kind = DECAL_CORPSE, .dir = vdir, .faction = vf, .terrain = 0u, .subtype = 0u
        });
        push_audio_event_ex(w, vx, vy, AUDIO_EVT_HIT, 0u, 1u, 215u);
    } else {
        uint8_t wsub = 1u;
        if (vk == UNIT_TANK) wsub = 0u;
        else if (vk == UNIT_ARTILLERY) wsub = 2u;
        else if (vk == UNIT_LIGHT_TANK) wsub = 3u;
        else if (vk == UNIT_HEAVY_TANK) wsub = 4u;
        else if (vk == UNIT_HEAVY_ARTY) wsub = 5u;
        spawn_armor_burst(w, vx, vy, 16, 10);
        push_decal(w, (decal_t){
            .x = vx, .y = vy, .age = 0.0f, .smoke_timer = 6.0f,
            .kind = DECAL_WRECK, .dir = vdir, .faction = vf, .terrain = 0u,
            .subtype = wsub
        });
        if (m) {
            int vtx = (int)floorf(vx);
            int vty = (int)floorf(vy);
            int sc = (vk == UNIT_HEAVY_TANK) ? 110 : ((vk == UNIT_TANK) ? 70 : 50);
            map_add_scrap(m, vtx, vty, sc);
            if (map_in_bounds(m, vtx, vty) && map_is_passable(m, vtx, vty)) {
                int vidx = vty * m->w + vtx;
                terrain_t vt = (terrain_t)m->terrain[vidx];
                uint8_t cur_p = m->prop_kind[vidx];
                if (vt != TERRAIN_WATER && vt != TERRAIN_DEPOT &&
                    (cur_p == PROP_NONE || cur_p == PROP_STUMP || cur_p == PROP_CRATER ||
                     cur_p == PROP_BUSH || cur_p == PROP_REEDS)) {
                    m->prop_kind[vidx] = PROP_SCRAP;
                    m->prop_hp[vidx] = 0u;
                    m->visual_gen++;
                }
            }
        }
        push_audio_event_ex(w, vx, vy, AUDIO_EVT_HIT, 1u, 1u, 250u);
    }

    // Psychological fallout: witnessing ally death drops nearby friendly morale (halved in cover/armor; air drones unaffected)
    for (int j = 0; j < MAX_UNITS; j++) {
        unit_t* o = &w->units[j];
        if (!o->active || unit_is_air((unit_kind_t)o->kind)) continue;
        float dx = o->x - vx;
        float dy = o->y - vy;
        float d2 = dx * dx + dy * dy;
        if (o->faction == vf && d2 <= 4.5f * 4.5f) {
            float shock = 8.0f * (1.0f - 0.15f * (float)o->rank);
            if (unit_is_armored((unit_kind_t)o->kind)) shock *= 0.5f;
            bool o_in_cov = (o->garrison_bldg >= 0) ||
                (m && map_tile_cover_supp(m, (int)floorf(o->x), (int)floorf(o->y), unit_is_vehicle((unit_kind_t)o->kind)) <= 0.65f);
            if (o_in_cov) shock *= 0.5f;
            bool supported = false;
            for (int k = 0; k < MAX_UNITS; k++) {
                if (k == j) continue;
                const unit_t* s = &w->units[k];
                if (!s->active || s->faction != vf || s->state == UNIT_STATE_ROUTED) continue;
                if (!unit_is_armored((unit_kind_t)s->kind) && s->rank < 2u) continue;
                float sdx = s->x - o->x;
                float sdy = s->y - o->y;
                if (sdx * sdx + sdy * sdy <= 4.5f * 4.5f) {
                    supported = true;
                    break;
                }
            }
            if (supported) shock *= 0.55f;
            o->morale -= shock;
            o->suppression += (supported ? 7.0f : 11.0f) * (o_in_cov ? 0.6f : 1.0f);
            if (o->morale < 0.0f) o->morale = 0.0f;
            if (o->suppression > 100.0f) o->suppression = 100.0f;
        } else if (o->faction != vf && d2 <= 3.5f * 3.5f) {
            o->morale += 4.0f;
            if (o->morale > 100.0f) o->morale = 100.0f;
        }
    }

    if (vf < 2u) {
        w->kia_by_faction[vf]++;
        if (m) {
            uint8_t opp_f = (vf == 0u) ? 1u : 0u;
            w->bounty_earned[opp_f] += unit_kill_bounty(vk);
        }
    }

    if (killer_id >= 0 && killer_id < MAX_UNITS && w->units[killer_id].active) {
        unit_t* k = &w->units[killer_id];
        uint8_t prev_rank = k->rank;
        if (k->frags < 60000u) k->frags++;
        uint16_t xp_gain = v_veh ? 110u : 60u;
        if (k->xp < (uint16_t)(60000u - xp_gain)) k->xp = (uint16_t)(k->xp + xp_gain);
        k->rank = unit_rank_from_xp(k->xp);
        if (k->rank > prev_rank && k->faction < 2u) {
            w->promotions_by_faction[k->faction]++;
        }
        k->morale += 8.0f;
        if (k->morale > 100.0f) k->morale = 100.0f;
        push_audio_event(w, k->x, k->y, AUDIO_EVT_PSYCH, 2u, (k->rank > prev_rank) ? 1u : 0u);
    }
}

static void spawn_defensive_smoke(unit_world_t* w, float x, float y) {
    for (int k = 0; k < 8; k++) {
        float ang = ((float)k / 8.0f) * TWO_PI_F + rng_float(&w->fx_rng) * 0.45f;
        float spd = 0.35f + rng_float(&w->fx_rng) * 0.55f;
        uint8_t g = (uint8_t)(128 + (k & 3) * 14);
        push_particle(w, (particle_t){
            .x = x + cosf(ang) * 0.15f,
            .y = y + sinf(ang) * 0.15f,
            .z = 0.32f,
            .vx = cosf(ang) * spd,
            .vy = sinf(ang) * spd,
            .vz = 0.45f + rng_float(&w->fx_rng) * 0.35f,
            .life = 1.25f,
            .max_life = 1.25f,
            .kind = PARTICLE_SMOKE,
            .color = abgr_u(g, g, g, 190u)
        });
    }
}

static void apply_direct_unit_damage(
    unit_world_t* w, map_t* m, path_queue_t* q,
    int tgt_id, int atk_id, float eff_dmg, float hit_dx, float hit_dy,
    bool allow_cushion, bool armor_bounce, bool emit_fx)
{
    unit_t* tgt = &w->units[tgt_id];
    if (!tgt->active || eff_dmg <= 0.0f) return;
    bool tgt_veh = unit_is_vehicle((unit_kind_t)tgt->kind);
    bool tgt_air = unit_is_air((unit_kind_t)tgt->kind);
    float prev_hp = tgt->hp;
    tgt->hp -= eff_dmg;

    if (allow_cushion && tgt->hp <= 0.0f &&
        prev_hp > tgt->hp_max * 0.25f && !tgt->survival_saved && !tgt_air) {
        tgt->hp = tgt->hp_max * 0.15f;
        tgt->survival_saved = true;
        tgt->suppression += 22.0f;
        if (tgt->suppression > 100.0f) tgt->suppression = 100.0f;
        tgt->morale -= 15.0f;
        if (tgt->morale < 0.0f) tgt->morale = 0.0f;
        if (unit_is_armored((unit_kind_t)tgt->kind)) {
            spawn_defensive_smoke(w, tgt->x, tgt->y);
            spawn_armor_burst(w, tgt->x, tgt->y, 5, 2);
            push_audio_event_ex(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 1u, armor_bounce ? 2u : 0u, dmg_to_intensity(eff_dmg));
        } else if (!tgt_veh) {
            spawn_blood_burst(w, tgt->x, tgt->y, hit_dx, hit_dy, 5, 0.9f);
            push_audio_event_ex(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 0u, 0u, dmg_to_intensity(eff_dmg));
        } else {
            spawn_armor_burst(w, tgt->x, tgt->y, 4, 1);
            push_audio_event_ex(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 1u, armor_bounce ? 2u : 0u, dmg_to_intensity(eff_dmg));
        }
        return;
    }

    if (tgt->hp <= 0.0f) {
        kill_unit(w, m, q, tgt_id, atk_id, hit_dx, hit_dy);
    } else if (emit_fx) {
        if (!tgt_veh && !tgt_air) {
            spawn_blood_burst(w, tgt->x, tgt->y, hit_dx, hit_dy, 5, 0.9f);
            push_audio_event_ex(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 0u, 0u, dmg_to_intensity(eff_dmg));
        } else {
            spawn_armor_burst(w, tgt->x, tgt->y, 5, 2);
            push_audio_event_ex(w, tgt->x, tgt->y, AUDIO_EVT_HIT, 1u, armor_bounce ? 2u : 0u, dmg_to_intensity(eff_dmg));
        }
    }
}

// Unified structural + garrisoned-occupant damage handler (direct unit hit, direct target_bldg, or splash)
static void apply_building_hit(
    unit_world_t* w, map_t* m, path_queue_t* q,
    int bid, int attacker_id, unit_kind_t atk_kind,
    float dmg_inf, float dmg_veh, float supp_hit, float mor_hit,
    float scale, int primary_uid, float hit_dx, float hit_dy)
{
    if (!m || bid < 0 || bid >= m->building_count) return;
    building_t* b = &m->buildings[bid];
    if (!b->active) return;

    float bcx = (float)b->tx + (float)b->w * 0.5f;
    float bcy = (float)b->ty + (float)b->h * 0.5f;

    // Structural damage uses dmg_veh * weapon multiplier
    float struct_mult = (b->kind == BLDG_BUNKER) ? 0.10f : (building_is_military_base(b->kind) ? 0.14f : 0.20f);
    if (atk_kind == UNIT_LIGHT_TANK) struct_mult = 0.85f;
    else if (atk_kind == UNIT_TANK) struct_mult = 1.25f;
    else if (atk_kind == UNIT_HEAVY_TANK) struct_mult = 1.85f;
    else if (atk_kind == UNIT_GRENADIER) struct_mult = 1.15f;
    else if (atk_kind == UNIT_AT) struct_mult = 2.10f;
    else if (atk_kind == UNIT_ARTILLERY) struct_mult = 2.60f;
    else if (atk_kind == UNIT_HEAVY_ARTY) struct_mult = 3.40f;
    float struct_dmg = dmg_veh * struct_mult * scale;

    bool is_heavy = (unit_is_armored(atk_kind) || atk_kind == UNIT_ARTILLERY ||
                     atk_kind == UNIT_HEAVY_ARTY || atk_kind == UNIT_AT || atk_kind == UNIT_GRENADIER);
    float cov_dmg = building_cover_dmg((building_kind_t)b->kind);
    float cov_supp = building_cover_supp((building_kind_t)b->kind);

    // Collect current garrison occupants before potential collapse
    int occ_ids[16];
    int occ_n = 0;
    for (int j = 0; j < MAX_UNITS && occ_n < 16; j++) {
        if (w->units[j].active && w->units[j].garrison_bldg == bid) {
            occ_ids[occ_n++] = j;
        }
    }

    bool collapsed = map_damage_building(m, bid, struct_dmg);
    spawn_debris_burst(w, bcx, bcy, collapsed ? 22 : (is_heavy ? 8 : 3), b->kind == BLDG_COTTAGE);
    if (is_heavy || collapsed) {
        spawn_armor_burst(w, bcx, bcy, collapsed ? 10 : 4, collapsed ? 10 : 3);
    }

    if (collapsed) {
        push_audio_event_ex(w, bcx, bcy, AUDIO_EVT_COLLAPSE, b->kind, 1u, 255u);
        if (b->faction < 2u) {
            uint8_t opp_f = (b->faction == 0u) ? 1u : 0u;
            uint32_t bb = (b->kind == BLDG_HQ) ? 120u :
                          ((b->kind == BLDG_TANK_FACTORY) ? 95u :
                          ((b->kind == BLDG_BARRACKS) ? 80u :
                          ((b->kind == BLDG_FACTORY || b->kind == BLDG_WAREHOUSE || b->kind == BLDG_BUNKER) ? 60u : 40u)));
            w->bounty_earned[opp_f] += bb;
        }
        for (int oi = 0; oi < occ_n; oi++) {
            int uid = occ_ids[oi];
            unit_t* o = &w->units[uid];
            if (!o->active) continue;
            o->garrison_bldg = -1;
            o->x = (float)b->tx + 0.25f + rng_float(&w->fx_rng) * ((float)b->w - 0.5f);
            o->y = (float)b->ty + 0.25f + rng_float(&w->fx_rng) * ((float)b->h - 0.5f);
            o->hp -= o->hp_max * 0.70f;
            o->suppression += 65.0f;
            o->morale -= 30.0f;
            if (o->suppression > 100.0f) o->suppression = 100.0f;
            if (o->morale < 0.0f) o->morale = 0.0f;
            if (o->hp <= 0.0f) {
                kill_unit(w, m, q, uid, attacker_id, hit_dx, hit_dy);
            }
        }
        // Collapse blast shock to nearby units within 3.0 tiles
        for (int j = 0; j < MAX_UNITS; j++) {
            unit_t* o = &w->units[j];
            if (!o->active) continue;
            if (o->target_bldg == bid) o->target_bldg = -1;
            if (o->enter_bldg == bid) o->enter_bldg = -1;
            float sdx = o->x - bcx, sdy = o->y - bcy;
            if (sdx * sdx + sdy * sdy <= 9.0f) {
                o->suppression += 35.0f;
                if (o->suppression > 100.0f) o->suppression = 100.0f;
            }
        }
    } else if (occ_n > 0) {
        if (!is_heavy) {
            int target_uid = (primary_uid >= 0 && w->units[primary_uid].active && w->units[primary_uid].garrison_bldg == bid)
                             ? primary_uid : occ_ids[0];
            unit_t* o = &w->units[target_uid];
            o->hp -= dmg_inf * cov_dmg * scale * unit_damage_taken_mult(o);
            o->suppression += supp_hit * cov_supp * scale * unit_supp_taken_mult(o);
            o->morale -= mor_hit * cov_supp * scale;
            if (o->suppression > 100.0f) o->suppression = 100.0f;
            if (o->morale < 0.0f) o->morale = 0.0f;
            if (o->hp <= 0.0f) {
                kill_unit(w, m, q, target_uid, attacker_id, hit_dx, hit_dy);
            }
        } else {
            int prim = (primary_uid >= 0 && w->units[primary_uid].active && w->units[primary_uid].garrison_bldg == bid)
                       ? primary_uid : occ_ids[0];
            for (int oi = 0; oi < occ_n; oi++) {
                int uid = occ_ids[oi];
                unit_t* o = &w->units[uid];
                if (!o->active) continue;
                float mult = (uid == prim) ? 1.0f : 0.50f;
                o->hp -= dmg_inf * cov_dmg * mult * scale * unit_damage_taken_mult(o);
                o->suppression += supp_hit * cov_supp * scale * unit_supp_taken_mult(o);
                o->morale -= mor_hit * cov_supp * mult * scale;
                if (o->suppression > 100.0f) o->suppression = 100.0f;
                if (o->morale < 0.0f) o->morale = 0.0f;
                if (o->hp <= 0.0f) {
                    kill_unit(w, m, q, uid, attacker_id, hit_dx, hit_dy);
                }
            }
        }
        push_audio_event_ex(w, bcx, bcy, AUDIO_EVT_HIT, 2u, 0u, dmg_to_intensity(struct_dmg));
    } else {
        push_audio_event_ex(w, bcx, bcy, AUDIO_EVT_HIT, 2u, 0u, dmg_to_intensity(struct_dmg));
    }
}

static void blast_props_and_ice(unit_world_t* w, map_t* m, path_queue_t* q, float ix, float iy, float radius, int prop_dmg, int attacker_id) {
    int cx = (int)floorf(ix);
    int cy = (int)floorf(iy);
    int r = (int)ceilf(radius);
    float r2 = radius * radius;
    bool hit_prop = false;

    // 1. Blast destructible trees/alleys/walls within radius
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if ((float)(dx * dx + dy * dy) > r2 + 0.05f) continue;
            int tx = cx + dx, ty = cy + dy;
            if (!map_in_bounds(m, tx, ty)) continue;
            uint8_t prev_p = m->prop_kind[ty * m->w + tx];
            if (map_damage_prop(m, tx, ty, prop_dmg)) {
                hit_prop = true;
                spawn_debris_burst(w, (float)tx + 0.5f, (float)ty + 0.5f, 6,
                                   prev_p <= PROP_FENCE || prev_p == PROP_BUSH || prev_p == PROP_REEDS ||
                                   prev_p == PROP_POLE || prev_p == PROP_LOG || prev_p == PROP_TALL_GRASS ||
                                   prev_p == PROP_HAYSTACK || prev_p == PROP_BRIDGE_POST);
            }
        }
    }

    // 1b. Heavy shell impacts carve shell craters on open passable ground (preserving existing tank wreck scrap)
    if (radius >= 1.2f && map_in_bounds(m, cx, cy) && m->prop_kind[cy * m->w + cx] != PROP_SCRAP) {
        map_create_crater(m, cx, cy);
    }

    // 2. Crack frozen river ice under heavy shells and push/injure units on cracked tiles
    bool cracked_ice = false;
    if (map_is_river_frozen(m)) {
        uint32_t g0 = m->generation;
        map_break_ice(m, cx, cy, (radius >= 2.0f) ? 1.25f : 0.55f);
        cracked_ice = (m->generation != g0);
        for (int j = 0; j < MAX_UNITS; j++) {
            unit_t* u = &w->units[j];
            if (!u->active || u->garrison_bldg >= 0 || unit_is_air((unit_kind_t)u->kind)) continue;
            int utx = (int)floorf(u->x), uty = (int)floorf(u->y);
            if (!map_in_bounds(m, utx, uty)) continue;
            int idx = uty * m->w + utx;
            if (m->terrain[idx] == TERRAIN_WATER && m->ice_broken[idx]) {
                u->hp -= 35.0f;
                u->suppression += 40.0f;
                if (u->suppression > 100.0f) u->suppression = 100.0f;
                int px = utx, py = uty;
                if (astar_find_nearest_passable(m, utx, uty, 8, &px, &py)) {
                    u->x = (float)px + 0.5f;
                    u->y = (float)py + 0.5f;
                }
                if (u->hp <= 0.0f) {
                    kill_unit(w, m, q, j, attacker_id, 0.0f, 1.0f);
                }
            }
        }
    }
    if (hit_prop) {
        push_audio_event_ex(w, ix, iy, AUDIO_EVT_IMPACT, 1u, 0u, dmg_to_intensity((float)prop_dmg));
    }
    push_audio_event_ex(w, ix, iy, AUDIO_EVT_IMPACT, 2u, cracked_ice ? 1u : 0u, dmg_to_intensity((float)prop_dmg * 1.4f));
}

static void update_airstrikes(unit_world_t* w, map_t* m, path_queue_t* q, float dt) {
    for (int f = 0; f < 2; f++) {
        if (w->air_cd[f] > 0.0f) {
            w->air_cd[f] -= dt;
            if (w->air_cd[f] < 0.0f) w->air_cd[f] = 0.0f;
        }
    }
    for (int a = 0; a < MAX_AIRSTRIKES; a++) {
        airstrike_t* as = &w->airstrikes[a];
        if (!as->active) continue;

        if (as->warning_timer > 0.0f) {
            float prev = as->warning_timer;
            as->warning_timer -= dt;
            if ((int)(prev * 8.0f) != (int)(as->warning_timer * 8.0f)) {
                push_particle(w, (particle_t){
                    .x = as->target_x + (rng_float(&w->fx_rng) - 0.5f) * 0.35f,
                    .y = as->target_y + (rng_float(&w->fx_rng) - 0.5f) * 0.35f,
                    .z = 0.2f,
                    .vx = (rng_float(&w->fx_rng) - 0.5f) * 0.2f,
                    .vy = (rng_float(&w->fx_rng) - 0.5f) * 0.2f,
                    .vz = 1.15f + rng_float(&w->fx_rng) * 0.45f,
                    .life = 0.9f, .max_life = 0.9f,
                    .kind = PARTICLE_SMOKE,
                    .color = abgr_u(245, 128, 36, 220)
                });
            }
            if (as->warning_timer <= 0.0f && !as->flyover_sound_sent) {
                as->flyover_sound_sent = true;
                push_audio_event_ex(w, as->target_x, as->target_y, AUDIO_EVT_AIR, as->faction, 1u, 255u);
            }
            continue;
        }

        as->x += as->vx * dt;
        as->y += as->vy * dt;

        while (as->bombs_left > 0u) {
            int bi = 4 - (int)as->bombs_left;
            float bx = as->drop_x[bi];
            float by = as->drop_y[bi];
            float dot = (as->x - bx) * as->vx + (as->y - by) * as->vy;
            if (dot < 0.0f) break;

            as->bombs_left--;
            spawn_armor_burst(w, bx, by, 16, 12);
            spawn_debris_burst(w, bx, by, 14, false);
            push_tracer(w, (tracer_t){
                .x0 = bx - as->vx * 0.06f, .y0 = by - as->vy * 0.06f,
                .x1 = bx, .y1 = by,
                .life = 0.35f, .max_life = 0.35f,
                .kind = 9u, .faction = as->faction
            });

            const float br = 3.4f;
            const float br2 = br * br;
            uint8_t enemy_f = (as->faction == 0u) ? 1u : 0u;
            for (int j = 0; j < MAX_UNITS; j++) {
                unit_t* u = &w->units[j];
                if (!u->active || u->garrison_bldg >= 0 || unit_is_air((unit_kind_t)u->kind)) continue;
                if (u->faction != enemy_f) continue;
                float dx = u->x - bx, dy = u->y - by;
                float d2 = dx * dx + dy * dy;
                if (d2 > br2) continue;
                bool uv = unit_is_vehicle((unit_kind_t)u->kind);
                int utx = (int)floorf(u->x), uty = (int)floorf(u->y);
                float cdmg = map_tile_cover_dmg(m, utx, uty, uv, true);
                float csupp = map_tile_cover_supp(m, utx, uty, uv);
                float fall = 1.0f - 0.55f * (sqrtf(d2) / br);
                if (fall < 0.35f) fall = 0.35f;
                float dmg = (uv ? 110.0f : 90.0f) * cdmg * fall * unit_damage_taken_mult(u);
                u->hp -= dmg;
                u->suppression += 85.0f * csupp * fall * unit_supp_taken_mult(u);
                u->morale -= 30.0f * csupp * fall;
                if (u->suppression > 100.0f) u->suppression = 100.0f;
                if (u->morale < 0.0f) u->morale = 0.0f;
                if (u->hp <= 0.0f) {
                    kill_unit(w, m, q, j, -1, dx, dy);
                } else {
                    push_audio_event_ex(w, u->x, u->y, AUDIO_EVT_HIT, uv ? 1u : 0u, 0u, dmg_to_intensity(dmg));
                }
            }

            for (int b = 0; b < m->building_count; b++) {
                const building_t* sb = &m->buildings[b];
                if (!sb->active) continue;
                if (sb->faction == as->faction || (sb->occupant_count > 0u && sb->occupant_faction == as->faction)) continue;
                float bcx = (float)sb->tx + (float)sb->w * 0.5f;
                float bcy = (float)sb->ty + (float)sb->h * 0.5f;
                float bdx = bcx - bx, bdy = bcy - by;
                if (bdx * bdx + bdy * bdy <= br2) {
                    apply_building_hit(w, m, q, b, -1, UNIT_HEAVY_ARTY, 90.0f, 110.0f, 85.0f, 30.0f, 1.0f, -1, bdx, bdy);
                }
            }

            blast_props_and_ice(w, m, q, bx, by, 2.8f, 95, -1);
        }

        if (as->bombs_left == 0u &&
            (as->x < -12.0f || as->x > (float)m->w + 12.0f ||
             as->y < -12.0f || as->y > (float)m->h + 12.0f)) {
            as->active = false;
        }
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
        if (!u->active || u->garrison_bldg >= 0 || unit_is_air((unit_kind_t)u->kind)) continue;
        u->path_pending = false;

        int sx = (int)floorf(u->x);
        int sy = (int)floorf(u->y);
        double t0 = monotonic_us();
        astar_result_t r = astar_find_path_ex(
            astar, m, sx, sy, req.gx, req.gy,
            ASTAR_MODE_PARTIAL, true, req.is_vehicle, u->wps, ASTAR_MAX_WAYPOINTS);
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
            if (u->retreating) {
                if (u->retreat_fail_count < 255u) u->retreat_fail_count++;
                u->retreat_leg_state = 2u;
            }
            if (u->state != UNIT_STATE_ROUTED) u->state = UNIT_STATE_IDLE;
            continue;
        }
        if (u->retreating && r.status == ASTAR_PARTIAL &&
            r.resolved_gx == sx && r.resolved_gy == sy &&
            (abs(req.gx - sx) + abs(req.gy - sy) > 2)) {
            u->wp_count = 0;
            u->wp_idx = 0;
            if (u->retreat_fail_count < 255u) u->retreat_fail_count++;
            u->retreat_leg_state = 2u;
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

static void update_fx(unit_world_t* w, map_t* m, float dt) {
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

    // 3. Building smoke plumes for DAMAGED & SHELL buildings + cozy chimney smoke on INTACT CANTEEN
    if (m) {
        for (int b = 0; b < m->building_count; b++) {
            building_t* bl = &m->buildings[b];
            if (!bl->active) continue;
            int stage = building_damage_stage(bl);
            bool emit_smoke = (stage >= 1) || (bl->kind == BLDG_CANTEEN && stage == 0);
            if (!emit_smoke) continue;
            bl->smoke_timer += dt;
            float interval = (stage == 2) ? 0.32f : ((stage == 1) ? 0.75f : 1.15f);
            if (bl->smoke_timer >= interval) {
                bl->smoke_timer -= interval;
                float cx = (float)bl->tx + (float)bl->w * 0.5f + (rng_float(&w->fx_rng) - 0.5f) * 0.35f;
                float cy = (float)bl->ty + (float)bl->h * 0.5f + (rng_float(&w->fx_rng) - 0.5f) * 0.35f;
                uint8_t g = (stage == 2) ? 44u : ((stage == 1) ? 74u : 145u);
                push_particle(w, (particle_t){
                    .x = cx, .y = cy, .z = 0.85f,
                    .vx = 0.12f + (rng_float(&w->fx_rng) - 0.5f) * 0.15f,
                    .vy = (rng_float(&w->fx_rng) - 0.5f) * 0.15f,
                    .vz = 0.65f + rng_float(&w->fx_rng) * 0.35f,
                    .life = 1.1f, .max_life = 1.1f,
                    .kind = PARTICLE_SMOKE,
                    .color = abgr_u(g, g, g, (stage == 2) ? 185u : 130u)
                });
            }
        }
    }

    // 4. Integrate ballistic particles
    int pw = 0;
    for (int i = 0; i < w->particle_count; i++) {
        particle_t p = w->particles[i];
        p.life -= dt;
        if (p.life <= 0.0f) continue;

        p.x += p.vx * dt;
        p.y += p.vy * dt;
        p.z += p.vz * dt;

        if (p.kind == PARTICLE_SMOKE || p.kind == PARTICLE_HEAL) {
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

static void update_weather_and_temp(unit_world_t* w, map_t* m, float dt) {
    if (w->weather.lightning_flash > 0.0f) {
        w->weather.lightning_flash -= dt;
        if (w->weather.lightning_flash < 0.0f) w->weather.lightning_flash = 0.0f;
    }

    if (w->weather.auto_weather) {
        w->weather.weather_timer -= dt;
        if (w->weather.weather_timer <= 0.0f) {
            w->weather.weather_timer = 48.0f + rng_float(&w->fx_rng) * 24.0f;
            w->weather.kind = (uint8_t)((w->weather.kind + 1u + (lcg_next(&w->fx_rng) % 2u)) % WEATHER_COUNT);
            push_audio_event(w, (float)m->w * 0.5f, (float)m->h * 0.5f, AUDIO_EVT_WEATHER, w->weather.kind, 0u);
        }
    }

    if (w->weather.kind == WEATHER_STORM) {
        w->weather.lightning_cd -= dt;
        if (w->weather.lightning_cd <= 0.0f) {
            w->weather.lightning_cd = 9.0f + rng_float(&w->fx_rng) * 9.0f;
            w->weather.lightning_flash = 0.28f;
            push_audio_event(w, (float)m->w * 0.5f, (float)m->h * 0.5f, AUDIO_EVT_WEATHER, w->weather.kind, 1u);
        }
    }

    float target_temp = m->temperature_c;
    if (w->weather.auto_temp) {
        w->weather.temp_timer += dt;
        // Gentle 180s seasonal thermal wave (+12 C down to -10 C and back)
        float wave = cosf(w->weather.temp_timer * (TWO_PI_F / 180.0f));
        target_temp = 1.0f + wave * 11.0f;
    } else if (w->weather.manual_temp_step == 1u) {
        target_temp = 12.0f;
    } else if (w->weather.manual_temp_step == 2u) {
        target_temp = -3.0f;
    } else if (w->weather.manual_temp_step == 3u) {
        target_temp = -12.0f;
    }

    bool river_flipped = map_update_temperature(m, target_temp, dt);
    if (river_flipped && !map_is_river_frozen(m)) {
        // Thaw safety: push any ground unit standing on liquid river safely onto nearest passable shore!
        for (int i = 0; i < MAX_UNITS; i++) {
            unit_t* u = &w->units[i];
            if (!u->active || u->garrison_bldg >= 0 || unit_is_air((unit_kind_t)u->kind)) continue;
            int tx = (int)floorf(u->x), ty = (int)floorf(u->y);
            if (map_get_terrain(m, tx, ty) == TERRAIN_WATER) {
                int px = tx, py = ty;
                if (astar_find_nearest_passable(m, tx, ty, 12, &px, &py)) {
                    u->x = (float)px + 0.5f;
                    u->y = (float)py + 0.5f;
                    u->vx = 0.0f;
                    u->vy = 0.0f;
                }
                u->morale -= 15.0f;
                u->suppression += 25.0f;
                if (u->morale < 0.0f) u->morale = 0.0f;
                if (u->suppression > 100.0f) u->suppression = 100.0f;
            }
        }
    }
}

static bool building_repairable_by_faction(const building_t* b, uint8_t faction) {
    if (!b || !b->active || b->hp <= 0.0f || b->hp >= b->hp_max) return false;
    if (b->occupant_count > 0u && b->occupant_faction != faction) return false;
    return (b->faction == faction) || (b->occupant_count > 0u && b->occupant_faction == faction);
}

static float dist2_point_to_bldg(float px, float py, const building_t* b) {
    float x0 = (float)b->tx;
    float y0 = (float)b->ty;
    float x1 = x0 + (float)b->w;
    float y1 = y0 + (float)b->h;
    float cx = (px < x0) ? x0 : ((px > x1) ? x1 : px);
    float cy = (py < y0) ? y0 : ((py > y1) ? y1 : py);
    float dx = px - cx;
    float dy = py - cy;
    return dx * dx + dy * dy;
}

static bool find_bldg_approach_for_unit(
    const map_t* m, const building_t* b, float ux, float uy, bool is_veh, int* out_tx, int* out_ty)
{
    int best_x = -1, best_y = -1;
    float best_d2 = 1e30f;
    for (int ay = (int)b->ty - 1; ay <= (int)b->ty + (int)b->h; ay++) {
        for (int ax = (int)b->tx - 1; ax <= (int)b->tx + (int)b->w; ax++) {
            if (ax >= (int)b->tx && ax < (int)b->tx + (int)b->w &&
                ay >= (int)b->ty && ay < (int)b->ty + (int)b->h) continue;
            if (!map_in_bounds(m, ax, ay)) continue;
            if (m->bldg_at[ay * m->w + ax] >= 0) continue;
            if (is_veh ? (map_tile_move_cost(m, ax, ay, true) == 0u) : !map_is_passable(m, ax, ay)) continue;
            float dx = ((float)ax + 0.5f) - ux;
            float dy = ((float)ay + 0.5f) - uy;
            float d2 = dx * dx + dy * dy;
            if (d2 < best_d2) {
                best_d2 = d2;
                best_x = ax;
                best_y = ay;
            }
        }
    }
    if (best_x < 0) return false;
    *out_tx = best_x;
    *out_ty = best_y;
    return true;
}

static bool find_bldg_repair_approach(const map_t* m, const building_t* b, float ux, float uy, int* out_tx, int* out_ty) {
    return find_bldg_approach_for_unit(m, b, ux, uy, true, out_tx, out_ty);
}

static bool is_friendly_facility_active(const building_t* bl, uint8_t uf) {
    if (!bl || !bl->active || bl->hp <= 0.0f || building_damage_stage(bl) >= 2) return false;
    if (bl->faction == uf && (bl->occupant_count == 0u || bl->occupant_faction == uf)) return true;
    if (bl->faction == (uint8_t)DEPOT_FACTION_NEUTRAL &&
        bl->occupant_count > 0u && bl->occupant_faction == uf) return true;
    return false;
}

static bool point_under_enemy_threat(
    const unit_world_t* w, uint8_t uf, float x, float y, float radius)
{
    if (!w) return false;
    float r2 = radius * radius;
    for (int j = 0; j < MAX_UNITS; j++) {
        const unit_t* e = &w->units[j];
        if (!e->active || e->faction == uf) continue;
        if (e->state == UNIT_STATE_ROUTED || e->retreating) continue;
        unit_kind_t ek = (unit_kind_t)e->kind;
        if (unit_attack_range(ek) <= 0.0f) continue;
        if (w->fog_enabled && units_tile_fog(w, uf, (int)floorf(e->x), (int)floorf(e->y)) != FOG_VISIBLE) {
            continue;
        }
        float dx = e->x - x, dy = e->y - y;
        if (dx * dx + dy * dy <= r2) return true;
    }
    return false;
}

static void unit_repair_aura_state(
    const unit_world_t* w, const map_t* m, const unit_t* u, int u_idx,
    const uint16_t* mobile_ids, int mobile_cnt,
    float* out_fixed_rate, bool* out_at_fixed, bool* out_at_hq, bool* out_at_barracks,
    bool* out_at_mobile, bool* out_near_depot, bool* out_near_canteen)
{
    float rate = 0.0f;
    bool at_fixed = false;
    bool at_hq = false;
    bool at_barracks = false;
    bool at_mobile = false;
    bool near_depot = false;
    bool near_canteen = false;

    unit_kind_t uk = (unit_kind_t)u->kind;
    bool is_veh = unit_is_vehicle(uk);
    bool is_air = unit_is_air(uk);
    uint8_t uf = (u->faction < 2u) ? u->faction : 0u;

    if (!is_air && m) {
        for (int d = 0; d < m->depot_count; d++) {
            uint8_t df = m->depots[d].faction;
            if (df != u->faction && df != (uint8_t)DEPOT_FACTION_NEUTRAL) continue;
            float ddx = ((float)m->depots[d].tx + 0.5f) - u->x;
            float ddy = ((float)m->depots[d].ty + 0.5f) - u->y;
            if (ddx * ddx + ddy * ddy <= 9.0f) {
                near_depot = true;
                at_fixed = true;
                if (15.0f > rate) rate = 15.0f;
                break;
            }
        }
        for (int b = 0; b < m->building_count; b++) {
            const building_t* bl = &m->buildings[b];
            if (!is_friendly_facility_active(bl, uf)) continue;
            if (bl->kind == BLDG_HQ) {
                if (dist2_point_to_bldg(u->x, u->y, bl) <= 3.5f * 3.5f) {
                    at_fixed = true;
                    at_hq = true;
                    if (20.0f > rate) rate = 20.0f;
                }
            } else if (bl->kind == BLDG_TANK_FACTORY && is_veh) {
                if (dist2_point_to_bldg(u->x, u->y, bl) <= 3.5f * 3.5f) {
                    at_fixed = true;
                    at_hq = true;
                    if (24.0f > rate) rate = 24.0f;
                }
            } else if (bl->kind == BLDG_BARRACKS && !is_veh) {
                if (dist2_point_to_bldg(u->x, u->y, bl) <= 3.5f * 3.5f) {
                    at_fixed = true;
                    at_barracks = true;
                    if (16.0f > rate) rate = 16.0f;
                }
            } else if (bl->kind == BLDG_FACTORY && is_veh) {
                if (dist2_point_to_bldg(u->x, u->y, bl) <= 3.5f * 3.5f) {
                    at_fixed = true;
                    if (22.0f > rate) rate = 22.0f;
                }
            } else if (bl->kind == BLDG_CANTEEN) {
                float cx = (float)bl->tx + (float)bl->w * 0.5f;
                float cy = (float)bl->ty + (float)bl->h * 0.5f;
                float cdx = cx - u->x, cdy = cy - u->y;
                if (cdx * cdx + cdy * cdy <= 5.5f * 5.5f) {
                    near_canteen = true;
                    if (!is_veh) {
                        at_fixed = true;
                        if (14.0f > rate) rate = 14.0f;
                    }
                }
            }
        }
        if (w) {
            int n_scan = (mobile_ids && mobile_cnt >= 0) ? mobile_cnt : MAX_UNITS;
            for (int k = 0; k < n_scan; k++) {
                int j = (mobile_ids && mobile_cnt >= 0) ? (int)mobile_ids[k] : k;
                if (j == u_idx) continue;
                const unit_t* o = &w->units[j];
                if (!o->active || o->faction != u->faction || o->garrison_bldg >= 0 ||
                    o->state == UNIT_STATE_ROUTED || o->retreating || o->cargo_supply <= 0.0f) continue;
                if (is_veh ? (o->kind != UNIT_SUPPLY) : (o->kind != UNIT_MEDIC)) continue;
                float dx = u->x - o->x, dy = u->y - o->y;
                if (dx * dx + dy * dy <= 6.25f) {
                    at_mobile = true;
                    break;
                }
            }
        }
    }

    if (out_fixed_rate)   *out_fixed_rate = rate;
    if (out_at_fixed)     *out_at_fixed = at_fixed;
    if (out_at_hq)        *out_at_hq = at_hq;
    if (out_at_barracks)  *out_at_barracks = at_barracks;
    if (out_at_mobile)    *out_at_mobile = at_mobile;
    if (out_near_depot)   *out_near_depot = near_depot;
    if (out_near_canteen) *out_near_canteen = near_canteen;
}

static bool find_nearest_repair_ex(
    const unit_world_t* w, const map_t* m, const unit_t* u, int u_idx,
    bool fixed_only, int skip_tx, int skip_ty, int* out_tx, int* out_ty)
{
    if (!w || !m || !u) return false;
    unit_kind_t uk = (unit_kind_t)u->kind;
    if (unit_is_air(uk)) return false;
    bool is_veh = unit_is_vehicle(uk);
    uint8_t uf = (u->faction < 2u) ? u->faction : 0u;

    bool found = false;
    float best_score = 1e30f;
    int best_tx = -1, best_ty = -1;

    // 1. Fixed rear depots
    for (int d = 0; d < m->depot_count; d++) {
        uint8_t df = m->depots[d].faction;
        if (df != u->faction && df != (uint8_t)DEPOT_FACTION_NEUTRAL) continue;
        int tx = (int)m->depots[d].tx, ty = (int)m->depots[d].ty;
        if (skip_tx >= 0 && abs(tx - skip_tx) <= 1 && abs(ty - skip_ty) <= 1) continue;
        float fx = (float)tx + 0.5f, fy = (float)ty + 0.5f;
        float dist = hypotf(fx - u->x, fy - u->y);
        float score = dist + (point_under_enemy_threat(w, uf, fx, fy, 6.5f) ? 24.0f : 0.0f);
        if (score < best_score) {
            best_score = score;
            best_tx = tx;
            best_ty = ty;
            found = true;
        }
    }

    // 2. Fixed rear buildings: HQ (both), Tank Factory / Factory (vehicles), Barracks / Canteen (infantry)
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        if (!is_friendly_facility_active(bl, uf)) continue;
        bool ok = (bl->kind == BLDG_HQ) ||
                  ((bl->kind == BLDG_FACTORY || bl->kind == BLDG_TANK_FACTORY) && is_veh) ||
                  ((bl->kind == BLDG_CANTEEN || bl->kind == BLDG_BARRACKS) && !is_veh);
        if (!ok) continue;
        if (skip_tx >= 0 &&
            skip_tx >= (int)bl->tx - 1 && skip_tx <= (int)bl->tx + (int)bl->w &&
            skip_ty >= (int)bl->ty - 1 && skip_ty <= (int)bl->ty + (int)bl->h) {
            continue;
        }
        int ax = -1, ay = -1;
        if (!find_bldg_approach_for_unit(m, bl, u->x, u->y, is_veh, &ax, &ay)) continue;
        if (skip_tx >= 0 && abs(ax - skip_tx) <= 1 && abs(ay - skip_ty) <= 1) continue;
        float fx = (float)ax + 0.5f, fy = (float)ay + 0.5f;
        float dist = hypotf(fx - u->x, fy - u->y);
        float score = dist + (point_under_enemy_threat(w, uf, fx, fy, 6.5f) ? 24.0f : 0.0f);
        if (score < best_score) {
            best_score = score;
            best_tx = ax;
            best_ty = ay;
            found = true;
        }
    }

    // 3. Mobile field support (supply trucks for vehicles, medics for infantry)
    if (!fixed_only) {
        float max_rad = is_veh ? 18.0f : 16.0f;
        float min_cargo = is_veh ? 15.0f : 10.0f;
        for (int j = 0; j < MAX_UNITS; j++) {
            if (j == u_idx) continue;
            const unit_t* o = &w->units[j];
            if (!o->active || o->faction != u->faction || o->garrison_bldg >= 0 ||
                o->state == UNIT_STATE_ROUTED || o->retreating) continue;
            if (is_veh ? (o->kind != UNIT_SUPPLY) : (o->kind != UNIT_MEDIC)) continue;
            if (o->cargo_supply <= min_cargo) continue;
            float dist = hypotf(o->x - u->x, o->y - u->y);
            if (dist > max_rad) continue;
            int tx = (int)floorf(o->x), ty = (int)floorf(o->y);
            if (!map_in_bounds(m, tx, ty)) continue;
            if (skip_tx >= 0 && abs(tx - skip_tx) <= 1 && abs(ty - skip_ty) <= 1) continue;
            float score = dist - 3.0f + (point_under_enemy_threat(w, uf, o->x, o->y, 6.5f) ? 24.0f : 0.0f);
            if (score < best_score) {
                best_score = score;
                best_tx = tx;
                best_ty = ty;
                found = true;
            }
        }
    }

    if (found) {
        if (out_tx) *out_tx = best_tx;
        if (out_ty) *out_ty = best_ty;
    }
    return found;
}

bool units_find_nearest_repair(const unit_world_t* w, const map_t* m, const unit_t* u, int* out_tx, int* out_ty) {
    int u_idx = -1;
    if (w && u && u >= &w->units[0] && u < &w->units[MAX_UNITS]) {
        u_idx = (int)(u - &w->units[0]);
    }
    return find_nearest_repair_ex(w, m, u, u_idx, false, -1, -1, out_tx, out_ty);
}

int units_order_retreat_to_repair_list(
    unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q,
    uint8_t faction, const uint16_t* ids, int count)
{
    (void)astar;
    if (!w || !m || !q || !ids || count <= 0) return 0;
    bool seen[MAX_UNITS];
    memset(seen, 0, sizeof(seen));
    int ordered = 0;
    for (int k = 0; k < count; k++) {
        uint16_t id = ids[k];
        if (id >= MAX_UNITS || seen[id]) continue;
        seen[id] = true;
        int i = (int)id;
        unit_t* u = &w->units[i];
        if (!u->active || u->faction != faction) continue;
        if (u->state == UNIT_STATE_ROUTED || unit_is_air((unit_kind_t)u->kind)) continue;

        int rtx = -1, rty = -1;
        bool has_fixed = find_nearest_repair_ex(w, m, u, i, true, -1, -1, &rtx, &rty);
        bool found = has_fixed || find_nearest_repair_ex(w, m, u, i, false, -1, -1, &rtx, &rty);
        if (!found) continue;

        if (u->garrison_bldg >= 0) {
            const building_t* gb = (u->garrison_bldg < m->building_count) ? &m->buildings[u->garrison_bldg] : NULL;
            if (!gb || (gb->kind != BLDG_HQ && gb->kind != BLDG_BARRACKS) || !is_friendly_facility_active(gb, faction)) {
                eject_unit_from_garrison(w, m, i);
            }
        }
        u->retreat_override_cd = 0.0f;
        u->retreating = true;
        u->retreat_manual = true;
        u->retreat_fail_count = 0u;
        u->retreat_leg_state = 0u;
        u->enter_bldg = -1;
        u->target_bldg = -1;
        u->target_id = -1;

        bool at_fixed = false, at_hq = false, at_mobile = false;
        unit_repair_aura_state(w, m, u, i, NULL, -1, NULL, &at_fixed, &at_hq, NULL, &at_mobile, NULL, NULL);
        bool already_there = has_fixed ? at_fixed : (at_fixed || at_mobile);
        if (!already_there) {
            unit_begin_retreat_path(u, q, i, rtx, rty, unit_is_vehicle((unit_kind_t)u->kind));
        }
        ordered++;
    }
    return ordered;
}

int units_order_retreat_to_repair(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q) {
    if (!w || !m || !q) return 0;
    uint16_t ids[MAX_UNITS];
    int n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].faction == 0u && w->units[i].selected) {
            ids[n++] = (uint16_t)i;
        }
    }
    return units_order_retreat_to_repair_list(w, m, astar, q, 0u, ids, n);
}

void units_tick(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, float dt) {
    if (dt <= 0.0f) return;
    if (w->move_marker_timer > 0.0f) {
        w->move_marker_timer -= dt;
        if (w->move_marker_timer < 0.0f) w->move_marker_timer = 0.0f;
    }

    update_weather_and_temp(w, m, dt);
    update_fx(w, m, dt);
    update_airstrikes(w, m, q, dt);
    if (w->fog_enabled) {
        w->fog_timer -= dt;
        if (w->fog_timer <= 0.0f || w->fog_w != m->w || w->fog_h != m->h) {
            w->fog_timer = 0.15f;
            units_update_fog(w, m);
        }
    }

    // 1. Timers, garrison entry arrival, map-edit repathing & truncated path continuation
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active) continue;

        if (u->fire_cd > 0.0f) {
            u->fire_cd -= dt;
            if (u->fire_cd < 0.0f) u->fire_cd = 0.0f;
            if (u->reload_sound_armed && u->fire_cd <= 0.16f) {
                u->reload_sound_armed = false;
                push_audio_event(w, u->x, u->y, AUDIO_EVT_RELOAD,
                                 unit_weapon_kind((unit_kind_t)u->kind), (u->ammo == 0u) ? 1u : 0u);
            }
        }
        if (u->path_fade > 0.0f) {
            u->path_fade -= dt / UNIT_PATH_FADE_SEC;
            if (u->path_fade < 0.0f) u->path_fade = 0.0f;
        }
        if (u->heal_fx_timer > 0.0f) {
            u->heal_fx_timer -= dt;
            if (u->heal_fx_timer < 0.0f) u->heal_fx_timer = 0.0f;
        }

        // Validate target_bldg / enter_bldg
        if (u->recoil > 0.0f) {
            u->recoil -= 0.35f * dt;
            if (u->recoil < 0.0f) u->recoil = 0.0f;
        }
        if (u->stray_shot_cd > 0.0f) {
            u->stray_shot_cd -= dt;
            if (u->stray_shot_cd < 0.0f) u->stray_shot_cd = 0.0f;
        }
        if (u->target_bldg >= 0 && (u->target_bldg >= m->building_count || !m->buildings[u->target_bldg].active)) {
            u->target_bldg = -1;
        }
        if (u->enter_bldg >= 0) {
            int eb = u->enter_bldg;
            if (eb >= m->building_count || !m->buildings[eb].active) {
                u->enter_bldg = -1;
            } else {
                building_t* b = &m->buildings[eb];
                if (b->occupant_count >= b->capacity || (b->occupant_count > 0u && b->occupant_faction != u->faction)) {
                    u->enter_bldg = -1;
                } else {
                    float bcx = (float)b->tx + (float)b->w * 0.5f;
                    float bcy = (float)b->ty + (float)b->h * 0.5f;
                    float dx = u->x - bcx, dy = u->y - bcy;
                    float enter_r = 1.65f + (float)(b->w > 1 ? 0.5f : 0.0f);
                    if (dx * dx + dy * dy <= enter_r * enter_r) {
                        (void)try_enter_garrison(w, m, q, i, eb);
                        continue;
                    }
                }
            }
        }

        if (u->garrison_bldg >= 0 || u->state == UNIT_STATE_IDLE || unit_is_air((unit_kind_t)u->kind)) continue;

        bool is_veh = unit_is_vehicle((unit_kind_t)u->kind);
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
                        path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, true, is_veh);
                    } else {
                        u->wp_count = 0;
                        u->wp_idx = 0;
                    }
                }
            } else if (need_repath) {
                u->path_pending = true;
                path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy, false, is_veh);
            }
        }
        if (u->path_truncated && !u->path_pending && u->wp_count > 0 && (u->wp_count - u->wp_idx) <= 4) {
            u->path_pending = true;
            path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy,
                                  u->state == UNIT_STATE_ROUTED, is_veh);
        }
    }

    // 2. Process budgeted class-aware A* requests
    process_path_queue(w, m, astar, q);

    // 3. Rebuild zero-allocation spatial hash + per-role lists
    int n_cells = m->w * m->h;
    memset(w->cell_head, 0xFF, (size_t)n_cells * sizeof(int32_t));
    uint16_t supply_trucks[MAX_UNITS];
    int supply_truck_count = 0;
    uint16_t medics[2][MAX_UNITS];
    int medic_cnt[2] = { 0, 0 };
    uint16_t fac_ids[2][MAX_UNITS];
    int fac_cnt[2] = { 0, 0 };
    uint16_t tank_ids[2][MAX_UNITS];
    int tank_cnt[2] = { 0, 0 };
    uint16_t vet_ids[2][MAX_UNITS];
    int vet_cnt[2] = { 0, 0 };
    uint16_t spotter_ids[2][MAX_UNITS];
    int spotter_cnt[2] = { 0, 0 };

    for (int i = 0; i < MAX_UNITS; i++) {
        w->unit_next[i] = -1;
        unit_t* u = &w->units[i];
        if (!u->active) continue;
        uint8_t f = (u->faction < 2u) ? u->faction : 0u;
        fac_ids[f][fac_cnt[f]++] = (uint16_t)i;
        if (u->kind == UNIT_SUPPLY) supply_trucks[supply_truck_count++] = (uint16_t)i;
        if (u->kind == UNIT_MEDIC && u->state != UNIT_STATE_ROUTED) medics[f][medic_cnt[f]++] = (uint16_t)i;
        if (unit_is_armored((unit_kind_t)u->kind)) tank_ids[f][tank_cnt[f]++] = (uint16_t)i;
        if (u->rank >= 2u && u->state != UNIT_STATE_ROUTED) vet_ids[f][vet_cnt[f]++] = (uint16_t)i;
        if ((u->kind == UNIT_SCOUT || u->kind == UNIT_DRONE) && u->state != UNIT_STATE_ROUTED) {
            spotter_ids[f][spotter_cnt[f]++] = (uint16_t)i;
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

    // Precompute O(1) per-faction fixed repair base availability once per tick
    bool has_fixed_veh[2] = { false, false };
    bool has_fixed_inf[2] = { false, false };
    for (int d = 0; d < m->depot_count; d++) {
        uint8_t df = m->depots[d].faction;
        if (df == 0u || df == (uint8_t)DEPOT_FACTION_NEUTRAL) { has_fixed_veh[0] = true; has_fixed_inf[0] = true; }
        if (df == 1u || df == (uint8_t)DEPOT_FACTION_NEUTRAL) { has_fixed_veh[1] = true; has_fixed_inf[1] = true; }
    }
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        if (!bl->active || bl->hp <= 0.0f || building_damage_stage(bl) >= 2) continue;
        for (uint8_t f = 0u; f < 2u; f++) {
            if (!is_friendly_facility_active(bl, f)) continue;
            int ax_d = 0, ay_d = 0;
            if (bl->kind == BLDG_HQ) {
                if (!has_fixed_veh[f] && find_bldg_approach_for_unit(m, bl, (float)bl->tx, (float)bl->ty, true, &ax_d, &ay_d)) has_fixed_veh[f] = true;
                if (!has_fixed_inf[f] && find_bldg_approach_for_unit(m, bl, (float)bl->tx, (float)bl->ty, false, &ax_d, &ay_d)) has_fixed_inf[f] = true;
            } else if (bl->kind == BLDG_FACTORY || bl->kind == BLDG_TANK_FACTORY) {
                if (!has_fixed_veh[f] && find_bldg_approach_for_unit(m, bl, (float)bl->tx, (float)bl->ty, true, &ax_d, &ay_d)) has_fixed_veh[f] = true;
            } else if (bl->kind == BLDG_CANTEEN || bl->kind == BLDG_BARRACKS) {
                if (!has_fixed_inf[f] && find_bldg_approach_for_unit(m, bl, (float)bl->tx, (float)bl->ty, false, &ax_d, &ay_d)) has_fixed_inf[f] = true;
            }
        }
    }

    // 4. Auto-combat & building-demolition firing pass
    float w_range_mult = weather_direct_range_mult(w, m);
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active || u->state == UNIT_STATE_ROUTED) continue;
        if (u->retreating) {
            bool is_v4 = unit_is_vehicle((unit_kind_t)u->kind);
            uint8_t uf4 = (u->faction < 2u) ? u->faction : 0u;
            bool at_fix = false, at_hq = false, at_mob = false;
            unit_repair_aura_state(w, m, u, i,
                                   is_v4 ? supply_trucks : medics[uf4],
                                   is_v4 ? supply_truck_count : medic_cnt[uf4],
                                   NULL, &at_fix, &at_hq, NULL, &at_mob, NULL, NULL);
            if (!(u->state == UNIT_STATE_IDLE && (at_fix || at_mob))) continue;
        }
        if (u->ammo == 0u || u->fire_cd > 0.0f) continue;

        unit_kind_t uk = (unit_kind_t)u->kind;
        float base_range = unit_attack_range(uk);
        if (base_range <= 0.0f) continue;

        bool is_indirect = (uk == UNIT_ARTILLERY || uk == UNIT_HEAVY_ARTY);
        bool uses_spotter = (uk == UNIT_SNIPER || is_indirect);
        float min_range = unit_min_attack_range(uk);
        float eff_range = is_indirect ? base_range : (base_range * w_range_mult);
        if (u->garrison_bldg >= 0 && !is_indirect) eff_range += 1.5f;

        int shooter_h = (int)map_get_height(m, (int)floorf(u->x), (int)floorf(u->y));
        float max_scan_range = (is_indirect ? eff_range : (eff_range + 2.5f)) + (uses_spotter ? 1.5f : 0.0f);
        float min_r2 = min_range * min_range;
        uint8_t uf_c = (u->faction < 2u) ? u->faction : 0u;
        uint8_t enemy_f = (u->faction == 0u) ? 1u : 0u;

        int best_e = -1;
        int fire_bldg = -1;
        bool target_spotted = false;
        float best_score = 1e18f;

        // 4a. Explicit target_bldg priority when in range & LOS (never fire on friendly-owned/occupied building)
        if (u->target_bldg >= 0 && u->target_bldg < m->building_count && m->buildings[u->target_bldg].active) {
            const building_t* tb = &m->buildings[u->target_bldg];
            if (tb->faction == u->faction || (tb->occupant_count > 0u && tb->occupant_faction == u->faction)) {
                u->target_bldg = -1;
            } else {
                float bcx = (float)tb->tx + (float)tb->w * 0.5f;
                float bcy = (float)tb->ty + (float)tb->h * 0.5f;
                float dx = bcx - u->x, dy = bcy - u->y;
                float d2 = dx * dx + dy * dy;
                float b_rng = is_indirect ? eff_range : elev_direct_range(eff_range, shooter_h, (int)map_get_height(m, tb->tx, tb->ty));
                if (d2 >= min_r2 && d2 <= b_rng * b_rng) {
                    if (is_indirect || astar_los_clear_ex(m, u->x, u->y, bcx, bcy, u->garrison_bldg, u->target_bldg)) {
                        fire_bldg = u->target_bldg;
                        // Stop approaching once in firing range of explicit building target & cancel queued path
                        if (u->state == UNIT_STATE_MOVING || u->path_pending) {
                            u->state = UNIT_STATE_IDLE;
                            u->wp_count = 0;
                            u->wp_idx = 0;
                            u->path_pending = false;
                            path_queue_cancel_unit(q, (uint16_t)i);
                        }
                    }
                }
            }
        }

        // 4b. Auto-acquire best visible enemy unit (FOW-gated, anti-drone priority, AT armor priority, mutual-aid covering fire)
        if (fire_bldg < 0) {
            float max_r2 = max_scan_range * max_scan_range + 1.0f;
            for (int ei = 0; ei < fac_cnt[enemy_f]; ei++) {
                int j = fac_ids[enemy_f][ei];
                const unit_t* e = &w->units[j];
                if (!e->active) continue;
                /* Artillery, grenades & bazookas don't target high-flying drones */
                if (unit_is_air((unit_kind_t)e->kind) && (is_indirect || uk == UNIT_GRENADIER || uk == UNIT_AT)) continue;
                if (w->fog_enabled && units_tile_fog(w, uf_c, (int)floorf(e->x), (int)floorf(e->y)) != FOG_VISIBLE) {
                    continue;
                }
                float dx = e->x - u->x;
                float dy = e->y - u->y;
                float d2 = dx * dx + dy * dy;
                if (d2 < min_r2 || d2 > max_r2) continue;

                float score = d2;
                bool e_fleeing = (e->retreating || e->state == UNIT_STATE_ROUTED);
                if (e_fleeing) {
                    score += 1000.0f;
                } else {
                    if (uk == UNIT_AT) {
                        if (unit_is_armored((unit_kind_t)e->kind)) score -= 220.0f;
                        else if (unit_is_vehicle((unit_kind_t)e->kind)) score -= 110.0f;
                    }
                    if (e->target_id >= 0 && e->target_id < MAX_UNITS) {
                        const unit_t* ally = &w->units[e->target_id];
                        if (ally->active && ally->faction == u->faction &&
                            (ally->suppression >= 25.0f || ally->hp < ally->hp_max * 0.65f)) {
                            score -= 45.0f; /* autonomous mutual-aid covering fire */
                        }
                    }
                }
                if (unit_is_air((unit_kind_t)e->kind)) {
                    if (uk == UNIT_MG || uk == UNIT_SNIPER) score -= 120.0f;
                    else if (uk == UNIT_SOLDIER || uk == UNIT_SCOUT || uk == UNIT_LIGHT_TANK) score -= 55.0f;
                }
                if (score >= best_score) continue;

                bool sp_hit = false;
                if (uses_spotter && spotter_cnt[uf_c] > 0) {
                    for (int si = 0; si < spotter_cnt[uf_c]; si++) {
                        const unit_t* spu = &w->units[spotter_ids[uf_c][si]];
                        float sdx = e->x - spu->x, sdy = e->y - spu->y;
                        float sd2 = sdx * sdx + sdy * sdy;
                        if (spu->kind == UNIT_DRONE && sd2 <= 225.0f) { sp_hit = true; break; }
                        if (spu->kind == UNIT_SCOUT && sd2 <= 169.0f &&
                            astar_los_clear_ex(m, spu->x, spu->y, e->x, e->y, spu->garrison_bldg, e->garrison_bldg)) {
                            sp_hit = true;
                            break;
                        }
                    }
                }

                float e_rng = is_indirect ? eff_range : elev_direct_range(eff_range, shooter_h, (int)map_get_height(m, (int)floorf(e->x), (int)floorf(e->y)));
                if (sp_hit) e_rng += 1.5f;
                if (d2 <= e_rng * e_rng) {
                    if (is_indirect || unit_is_air((unit_kind_t)e->kind) ||
                        astar_los_clear_ex(m, u->x, u->y, e->x, e->y, u->garrison_bldg, e->garrison_bldg)) {
                        best_score = score;
                        best_e = j;
                        target_spotted = sp_hit;
                    }
                }
            }
        }

        // 4c. Auto-target hostile buildings when no enemy unit in range (all armed units auto-target BLDG_HQ;
        //     armor, AT, grenadiers & artillery also auto-target other hostile faction buildings)
        if (fire_bldg < 0 && best_e < 0) {
            bool can_demolish_any = (unit_is_armored(uk) || is_indirect || uk == UNIT_AT || uk == UNIT_GRENADIER);
            float bd2_best = max_scan_range * max_scan_range + 1.0f;
            for (int b = 0; b < m->building_count; b++) {
                const building_t* bl = &m->buildings[b];
                if (!bl->active) continue;
                if (bl->faction == u->faction || bl->faction == (uint8_t)DEPOT_FACTION_NEUTRAL) continue;
                if (!can_demolish_any && !building_is_military_base(bl->kind)) continue;
                if (w->fog_enabled && units_bldg_fog(w, uf_c, bl) != FOG_VISIBLE) continue;
                float bcx = (float)bl->tx + (float)bl->w * 0.5f;
                float bcy = (float)bl->ty + (float)bl->h * 0.5f;
                float dx = bcx - u->x, dy = bcy - u->y;
                float d2 = dx * dx + dy * dy;
                if (d2 < min_r2 || d2 >= bd2_best) continue;
                float b_rng = is_indirect ? eff_range : elev_direct_range(eff_range, shooter_h, (int)map_get_height(m, bl->tx, bl->ty));
                if (d2 <= b_rng * b_rng) {
                    if (is_indirect || astar_los_clear_ex(m, u->x, u->y, bcx, bcy, u->garrison_bldg, b)) {
                        bd2_best = d2;
                        fire_bldg = b;
                    }
                }
            }
        }

        u->target_id = (int16_t)best_e;
        bool random_suppressive = false;
        float tx_pos = 0.0f, ty_pos = 0.0f;
        if (best_e < 0 && fire_bldg < 0) {
            // Random suppressive blind-fire when pinned/suppressed in an active firefight
            if (!is_indirect && uk != UNIT_SNIPER && u->suppression >= 20.0f &&
                u->ammo > 1u && u->stray_shot_cd <= 0.0f && fac_cnt[enemy_f] > 0) {
                int near_e = -1;
                float nd2_best = (eff_range + 3.0f) * (eff_range + 3.0f);
                for (int ei = 0; ei < fac_cnt[enemy_f]; ei++) {
                    int j = fac_ids[enemy_f][ei];
                    const unit_t* e = &w->units[j];
                    if (!e->active) continue;
                    if (unit_is_air((unit_kind_t)e->kind) && (uk == UNIT_GRENADIER || uk == UNIT_AT)) continue;
                    if (w->fog_enabled && units_tile_fog(w, uf_c, (int)floorf(e->x), (int)floorf(e->y)) != FOG_VISIBLE) continue;
                    float ex = e->x - u->x, ey = e->y - u->y;
                    float d2 = ex * ex + ey * ey;
                    if (d2 >= min_r2 && d2 < nd2_best) {
                        nd2_best = d2;
                        near_e = j;
                    }
                }
                if (near_e >= 0) {
                    random_suppressive = true;
                    u->stray_shot_cd = 0.85f + rng_float(&w->fx_rng) * 1.45f;
                    float ex = w->units[near_e].x, ey = w->units[near_e].y;
                    float frac = 0.55f + rng_float(&w->fx_rng) * 0.50f;
                    tx_pos = u->x + (ex - u->x) * frac + (rng_float(&w->fx_rng) - 0.5f) * 3.6f;
                    ty_pos = u->y + (ey - u->y) * frac + (rng_float(&w->fx_rng) - 0.5f) * 3.6f;
                    if (tx_pos < 0.25f) tx_pos = 0.25f;
                    if (ty_pos < 0.25f) ty_pos = 0.25f;
                    if (tx_pos > (float)m->w - 0.25f) tx_pos = (float)m->w - 0.25f;
                    if (ty_pos > (float)m->h - 0.25f) ty_pos = (float)m->h - 0.25f;
                }
            }
            if (!random_suppressive) continue;
        } else if (fire_bldg >= 0) {
            const building_t* bl = &m->buildings[fire_bldg];
            tx_pos = (float)bl->tx + (float)bl->w * 0.5f;
            ty_pos = (float)bl->ty + (float)bl->h * 0.5f;
        } else {
            tx_pos = w->units[best_e].x;
            ty_pos = w->units[best_e].y;
        }

        float dx = tx_pos - u->x;
        float dy = ty_pos - u->y;
        float dist = sqrtf(dx * dx + dy * dy);
        float iso_dx = (dx - dy) * ISO_HALF_W;
        float iso_dy = (dx + dy) * ISO_HALF_H;
        u->theta = atan2f(iso_dy, iso_dx);
        u->facing = angle_to_facing(u->theta, unit_is_vehicle(uk) ? 16 : 8);

        // Consume ammo & compute unique millisecond reload time + recoil
        u->ammo--;
        w->total_shots_fired++;
        float sp = sqrtf(u->vx * u->vx + u->vy * u->vy);
        int utx = (int)floorf(u->x), uty = (int)floorf(u->y);
        terrain_t shooter_t = map_get_terrain(m, utx, uty);

        float cd = (float)unit_effective_reload_ms(u) * 0.001f;
        if (u->shots_fired > 0u) {
            int jit_ms = (int)(lcg_next(&w->fx_rng) % 91u) - 45;
            cd += (float)jit_ms * 0.001f;
            if (cd < 0.12f) cd = 0.12f;
        }
        if (!unit_is_vehicle(uk)) {
            if (u->psych_state == PSYCH_PINNED) cd *= 1.7f;
            else if (uk == UNIT_MG && sp >= 0.35f) cd *= 2.0f;
            else if (sp >= 0.6f) cd *= 1.4f;
            if (shooter_t == TERRAIN_TRENCH && u->garrison_bldg < 0) cd *= 0.88f; /* stable parapet */
        } else if (unit_is_armored(uk) && shooter_t == TERRAIN_FOREST && map_tile_has_standing_tree(m, utx, uty)) {
            cd *= 1.35f; /* restricted turret swing in dense standing woods */
        }
        u->fire_cd = cd;
        u->reload_sound_armed = true;

        bool first_aimed = (!random_suppressive && u->shots_fired == 0u &&
                            u->psych_state == PSYCH_STEADY && u->suppression < 35.0f && sp < 0.35f);
        u->shots_fired++;

        uint8_t wkind = unit_weapon_kind(uk);
        bool has_splash = (wkind == 1u || wkind == 4u || wkind == 5u || wkind == 6u ||
                           wkind == 7u || wkind == 8u || wkind == 9u);
        uint8_t rk_fire = unit_rank_from_xp(u->xp);
        if (u->rank > rk_fire) rk_fire = u->rank;
        if (rk_fire > 3u) rk_fire = 3u;
        float rookie_instab = (rk_fire == 0u) ? 1.0f : ((rk_fire == 1u) ? 0.55f : ((rk_fire == 2u) ? 0.25f : 0.10f));
        float prec = unit_precision(u) + (target_spotted ? 0.12f : 0.0f);
        if (prec > 0.98f) prec = 0.98f;
        float range_pen = (0.14f + 0.18f * rookie_instab) * (dist / (eff_range > 0.1f ? eff_range : 1.0f));
        float recoil_pen = u->recoil * (0.14f + 0.16f * rookie_instab);
        float stance_pen = (u->psych_state == PSYCH_PINNED ? 0.20f : 0.0f) +
                           (sp >= 0.45f ? 0.16f : 0.0f) + recoil_pen;
        float cov_aim = (u->garrison_bldg >= 0 ? 0.08f : 0.0f) + (shooter_t == TERRAIN_TRENCH ? 0.07f : 0.0f);
        float anti_air_bonus = (best_e >= 0 && unit_is_air((unit_kind_t)w->units[best_e].kind) &&
                                (uk == UNIT_MG || uk == UNIT_SNIPER)) ? 0.16f : 0.0f;
        float tgt_evasion = 0.0f;
        if (best_e >= 0 && !is_indirect) {
            const unit_t* etgt = &w->units[best_e];
            uint8_t trk = unit_rank_from_xp(etgt->xp);
            if (etgt->rank > trk) trk = etgt->rank;
            if (trk > 3u) trk = 3u;
            tgt_evasion = 0.04f * (float)trk;
            if ((etgt->retreating || etgt->state == UNIT_STATE_ROUTED) &&
                hypotf(etgt->vx, etgt->vy) > 0.35f) {
                tgt_evasion += 0.10f;
            }
        }
        float hit_prob = prec - range_pen - stance_pen - tgt_evasion + cov_aim + anti_air_bonus;
        if (hit_prob < 0.06f) hit_prob = 0.06f;
        if (hit_prob > 0.98f) hit_prob = 0.98f;

        float rec_inc = (uk == UNIT_MG) ? 0.45f : ((uk == UNIT_SNIPER) ? 0.22f : 0.32f);
        u->recoil += rec_inc;
        if (u->recoil > 1.0f) u->recoil = 1.0f;

        bool stray_shot = random_suppressive || (!first_aimed && rng_float(&w->fx_rng) > hit_prob);
        float imp_x = tx_pos, imp_y = ty_pos;
        if (stray_shot && !random_suppressive) {
            float spread = (1.18f - prec + 0.25f * rookie_instab) * (is_indirect ? 3.2f : ((uk == UNIT_MG) ? 2.6f : 2.1f));
            if (spread < 0.35f) spread = 0.35f;
            float ang = rng_float(&w->fx_rng) * TWO_PI_F;
            float rad = (0.35f + rng_float(&w->fx_rng) * 0.65f) * spread;
            imp_x = tx_pos + cosf(ang) * rad;
            imp_y = ty_pos + sinf(ang) * rad;
            if (imp_x < 0.25f) imp_x = 0.25f;
            if (imp_y < 0.25f) imp_y = 0.25f;
            if (imp_x > (float)m->w - 0.25f) imp_x = (float)m->w - 0.25f;
            if (imp_y > (float)m->h - 0.25f) imp_y = (float)m->h - 0.25f;
        }

        float tlife = (wkind == 9u) ? 0.72f : ((wkind == 4u) ? 0.58f : ((wkind == 5u) ? 0.42f
                    : ((wkind == 6u) ? 0.34f : ((wkind == 1u || wkind == 8u) ? 0.26f
                    : ((wkind == 3u || wkind == 7u) ? 0.20f : 0.14f)))));
        push_tracer(w, (tracer_t){
            .x0 = u->x, .y0 = u->y,
            .x1 = imp_x, .y1 = imp_y,
            .life = tlife, .max_life = tlife,
            .kind = wkind, .faction = u->faction
        });
        // Bazooka rocket backblast puff behind shooter
        if (wkind == 6u && dist > 1e-3f) {
            float bx = u->x - (dx / dist) * 0.35f;
            float by = u->y - (dy / dist) * 0.35f;
            spawn_armor_burst(w, bx, by, 4, 4);
        }
        push_audio_event(w, u->x, u->y, AUDIO_EVT_FIRE, wkind, 0u);

        float r_bonus = unit_damage_mult(u);
        float elev_mult = 1.0f;
        float dist_mult = 1.0f;
        if (!is_indirect) {
            int target_h = (int)map_get_height(m, (int)floorf(imp_x), (int)floorf(imp_y));
            int dh_fire = shooter_h - target_h;
            if (dh_fire < -2) dh_fire = -2;
            if (dh_fire >  2) dh_fire =  2;
            elev_mult = 1.0f + 0.15f * (float)dh_fire;
            if (uk != UNIT_SNIPER) {
                float d_frac = dist / (eff_range > 0.1f ? eff_range : 1.0f);
                if (d_frac > 0.65f) {
                    float ft = (d_frac - 0.65f) / 0.35f;
                    if (ft > 1.0f) ft = 1.0f;
                    dist_mult = 1.0f - 0.20f * ft;
                }
            }
        }
        float dmg_inf = unit_dmg_inf(uk) * r_bonus * elev_mult * dist_mult;
        float dmg_veh = unit_dmg_veh(uk) * r_bonus * elev_mult * dist_mult;
        float supp_hit = unit_supp_hit(uk) * elev_mult;
        float mor_hit = unit_morale_hit(uk);

        int direct_hit_bldg = -1;
        if (stray_shot) {
            // Stray / random shot collateral impact: bystanders, nearby buildings, props, dirt/sparks & near-miss suppression
            int itx = (int)floorf(imp_x), ity = (int)floorf(imp_y);
            if (map_in_bounds(m, itx, ity)) {
                int iidx = ity * m->w + itx;
                int bid = m->bldg_at[iidx];
                if (bid >= 0 && bid < m->building_count && m->buildings[bid].active) {
                    const building_t* sb = &m->buildings[bid];
                    if (sb->faction != u->faction && !(sb->occupant_count > 0u && sb->occupant_faction == u->faction)) {
                        direct_hit_bldg = bid;
                        apply_building_hit(w, m, q, bid, i, uk, dmg_inf, dmg_veh, supp_hit, mor_hit, 0.65f, -1, dx, dy);
                    }
                } else {
                    uint8_t pk = m->prop_kind[iidx];
                    bool stray_heavy = (wkind == 1u || wkind == 4u || wkind == 6u || wkind == 8u || wkind == 9u);
                    if ((pk >= PROP_BIRCH && pk <= PROP_WALL) ||
                        pk == PROP_BUSH || pk == PROP_SANDBAGS || pk == PROP_REEDS || pk == PROP_POLE ||
                        pk == PROP_LOG || pk == PROP_TALL_GRASS || pk == PROP_HAYSTACK ||
                        pk == PROP_STONE_WALL || pk == PROP_BRIDGE_POST ||
                        pk == PROP_STREETLAMP || pk == PROP_BARRICADE || pk == PROP_KIOSK || pk == PROP_FOUNTAIN) {
                        if (map_damage_prop(m, itx, ity, stray_heavy ? 50 : 20)) {
                            spawn_debris_burst(w, imp_x, imp_y, 5,
                                               pk <= PROP_FENCE || pk == PROP_BUSH || pk == PROP_REEDS ||
                                               pk == PROP_POLE || pk == PROP_LOG || pk == PROP_TALL_GRASS ||
                                               pk == PROP_HAYSTACK || pk == PROP_BRIDGE_POST ||
                                               pk == PROP_BARRICADE || pk == PROP_KIOSK);
                            push_audio_event(w, imp_x, imp_y, AUDIO_EVT_IMPACT, 1u, 0u);
                        }
                    } else {
                        spawn_debris_burst(w, imp_x, imp_y, stray_heavy ? 5 : 2, false);
                        push_audio_event(w, imp_x, imp_y, AUDIO_EVT_IMPACT, 0u, 0u);
                    }
                }
            }
            if (!has_splash) {
                for (int ei = 0; ei < fac_cnt[enemy_f]; ei++) {
                    int k = fac_ids[enemy_f][ei];
                    unit_t* near_e = &w->units[k];
                    if (!near_e->active || near_e->garrison_bldg >= 0) continue;
                    float sdx = near_e->x - imp_x, sdy = near_e->y - imp_y;
                    float sd2 = sdx * sdx + sdy * sdy;
                    if (sd2 <= 0.70f * 0.70f) {
                        bool nv = unit_is_vehicle((unit_kind_t)near_e->kind);
                        int ntx = (int)floorf(near_e->x), nty = (int)floorf(near_e->y);
                        float cdmg = map_tile_cover_dmg(m, ntx, nty, nv, is_indirect);
                        float cs = map_tile_cover_supp(m, ntx, nty, nv);
                        if (near_e->kind == UNIT_SCOUT && cdmg <= 0.75f) cdmg *= 0.80f;
                        float amult = armor_dmg_mult((unit_kind_t)near_e->kind, uk);
                        float sd = (nv ? dmg_veh : dmg_inf) * 0.85f * cdmg * amult * unit_damage_taken_mult(near_e);
                        bool bounce = (amult < 0.5f);
                        if (!nv && !unit_is_air((unit_kind_t)near_e->kind) && near_e->psych_state == PSYCH_PINNED) {
                            sd *= (cdmg > 0.65f) ? 0.72f : 0.88f;
                        }
                        near_e->suppression += supp_hit * 0.75f * cs * unit_supp_taken_mult(near_e);
                        near_e->morale -= mor_hit * 0.75f * cs;
                        if (near_e->suppression > 100.0f) near_e->suppression = 100.0f;
                        if (near_e->morale < 0.0f) near_e->morale = 0.0f;
                        apply_direct_unit_damage(w, m, q, k, i, sd, dx, dy, !is_indirect, bounce, true);
                    } else if (sd2 <= 1.65f * 1.65f) {
                        bool nv = unit_is_vehicle((unit_kind_t)near_e->kind);
                        int ntx = (int)floorf(near_e->x), nty = (int)floorf(near_e->y);
                        float cs = map_tile_cover_supp(m, ntx, nty, nv);
                        near_e->suppression += supp_hit * 0.40f * cs * unit_supp_taken_mult(near_e);
                        if (near_e->suppression > 100.0f) near_e->suppression = 100.0f;
                    }
                }
            }
        } else if (fire_bldg >= 0) {
            direct_hit_bldg = fire_bldg;
            apply_building_hit(w, m, q, fire_bldg, i, uk, dmg_inf, dmg_veh, supp_hit, mor_hit, 1.0f, -1, dx, dy);
        } else {
            unit_t* tgt = &w->units[best_e];
            if (tgt->garrison_bldg >= 0) {
                direct_hit_bldg = tgt->garrison_bldg;
                apply_building_hit(w, m, q, tgt->garrison_bldg, i, uk, dmg_inf, dmg_veh, supp_hit, mor_hit, 1.0f, best_e, dx, dy);
            } else {
                bool tgt_veh = unit_is_vehicle((unit_kind_t)tgt->kind);
                bool tgt_air = unit_is_air((unit_kind_t)tgt->kind);
                int ttx = (int)floorf(tgt->x), tty = (int)floorf(tgt->y);
                float cov_d = tgt_air ? 1.0f : map_tile_cover_dmg(m, ttx, tty, tgt_veh, is_indirect);
                float cov_s = tgt_air ? 1.0f : map_tile_cover_supp(m, ttx, tty, tgt_veh);
                /* Grenadier parabolic grenades flush trenches/sandbags/rubble (>= 0.85x) */
                if (uk == UNIT_GRENADIER && !tgt_veh && cov_d < 0.85f) cov_d = 0.85f;
                /* Scout stealth concealment in forest/cover */
                if (tgt->kind == UNIT_SCOUT && cov_d <= 0.75f) cov_d *= 0.80f;

                float amult = armor_dmg_mult((unit_kind_t)tgt->kind, uk);
                float eff_dmg = (tgt_veh ? dmg_veh : dmg_inf) * cov_d * amult * unit_damage_taken_mult(tgt);
                if (!tgt_veh && !tgt_air && tgt->psych_state == PSYCH_PINNED) {
                    eff_dmg *= (cov_d > 0.65f) ? 0.72f : 0.88f; /* hitting the dirt / prone cover */
                }
                if (!is_indirect && (tgt->retreating || tgt->state == UNIT_STATE_ROUTED) &&
                    hypotf(tgt->vx, tgt->vy) > 0.35f) {
                    eff_dmg *= 0.85f;
                }
                bool armor_bounce = (amult < 0.5f);
                float eff_mor = mor_hit * (1.0f - 0.12f * (float)tgt->rank) * cov_s;
                float eff_supp = supp_hit * cov_s * unit_supp_taken_mult(tgt);

                tgt->morale -= eff_mor;
                tgt->suppression += eff_supp;
                if (tgt->morale < 0.0f) tgt->morale = 0.0f;
                if (tgt->suppression > 100.0f) tgt->suppression = 100.0f;

                apply_direct_unit_damage(w, m, q, best_e, i, eff_dmg, dx, dy, !is_indirect, armor_bounce, true);
            }
        }

        if (!random_suppressive && u->xp < 60000u) u->xp = (uint16_t)(u->xp + (stray_shot ? 4u : 12u));
        u->rank = unit_rank_from_xp(u->xp);

        // Explosive/HE splash for tanks, artillery, grenades & bazooka rockets
        if (has_splash) {
            float sr = 2.5f, sp_supp = 25.0f, sp_dmg = 24.0f, sp_mor = 5.0f, blast_r = 1.2f;
            int prop_d = 35;
            if (wkind == 9u) { sr = 4.2f; sp_supp = 55.0f; sp_dmg = 58.0f; sp_mor = 15.0f; blast_r = 3.2f; prop_d = 95; }
            else if (wkind == 4u) { sr = 3.2f; sp_supp = 40.0f; sp_dmg = 42.0f; sp_mor = 10.0f; blast_r = 2.4f; prop_d = 65; }
            else if (wkind == 8u) { sr = 2.8f; sp_supp = 36.0f; sp_dmg = stray_shot ? 46.0f : 34.0f; sp_mor = 9.0f; blast_r = 1.5f; prop_d = 50; }
            else if (wkind == 1u) { sr = 2.5f; sp_supp = 25.0f; sp_dmg = stray_shot ? 38.0f : 24.0f; sp_mor = 5.0f; blast_r = 1.2f; prop_d = 35; }
            else if (wkind == 5u) { sr = 1.9f; sp_supp = 32.0f; sp_dmg = 24.0f; sp_mor = 8.0f; blast_r = 1.0f; prop_d = 30; }
            else if (wkind == 7u) { sr = 1.6f; sp_supp = 18.0f; sp_dmg = stray_shot ? 20.0f : 14.0f; sp_mor = 4.0f; blast_r = 0.8f; prop_d = 22; }
            else if (wkind == 6u) { sr = 1.4f; sp_supp = 24.0f; sp_dmg = 16.0f; sp_mor = 6.0f; blast_r = 0.9f; prop_d = 30; }
            float sr2 = sr * sr;

            for (int ei = 0; ei < fac_cnt[enemy_f]; ei++) {
                int k = fac_ids[enemy_f][ei];
                if (!stray_shot && k == best_e) continue;
                unit_t* near_e = &w->units[k];
                if (!near_e->active || near_e->garrison_bldg >= 0 || unit_is_air((unit_kind_t)near_e->kind)) continue;
                float sdx = near_e->x - imp_x;
                float sdy = near_e->y - imp_y;
                float sd2 = sdx * sdx + sdy * sdy;
                if (sd2 <= sr2) {
                    bool nv = unit_is_vehicle((unit_kind_t)near_e->kind);
                    int ntx = (int)floorf(near_e->x), nty = (int)floorf(near_e->y);
                    float cs = map_tile_cover_supp(m, ntx, nty, nv);
                    float cdmg = map_tile_cover_dmg(m, ntx, nty, nv, is_indirect);
                    if (wkind == 5u && !nv && cdmg < 0.85f) cdmg = 0.85f;
                    float fall = 1.0f - 0.55f * (sqrtf(sd2) / sr);
                    if (fall < 0.35f) fall = 0.35f;
                    near_e->suppression += sp_supp * cs * fall * unit_supp_taken_mult(near_e);
                    near_e->morale -= sp_mor * cs * fall;
                    if (near_e->suppression > 100.0f) near_e->suppression = 100.0f;
                    if (near_e->morale < 0.0f) near_e->morale = 0.0f;
                    if (sp_dmg > 0.0f) {
                        float sd = sp_dmg * r_bonus * cdmg * fall * armor_dmg_mult((unit_kind_t)near_e->kind, uk) * unit_damage_taken_mult(near_e);
                        if (!nv && near_e->psych_state == PSYCH_PINNED) sd *= (cdmg > 0.65f) ? 0.72f : 0.88f;
                        apply_direct_unit_damage(w, m, q, k, i, sd, sdx, sdy, !is_indirect, false, false);
                    }
                }
            }

            // Collateral splash to nearby non-friendly buildings (0.55x, consistent with outdoor no-friendly-fire splash)
            for (int b = 0; b < m->building_count; b++) {
                if (b == direct_hit_bldg || !m->buildings[b].active) continue;
                const building_t* sb = &m->buildings[b];
                if (sb->faction == u->faction || (sb->occupant_count > 0u && sb->occupant_faction == u->faction)) continue;
                float bcx = (float)sb->tx + (float)sb->w * 0.5f;
                float bcy = (float)sb->ty + (float)sb->h * 0.5f;
                float bdx = bcx - imp_x, bdy = bcy - imp_y;
                if (bdx * bdx + bdy * bdy <= sr2) {
                    apply_building_hit(w, m, q, b, i, uk, dmg_inf, dmg_veh, supp_hit, mor_hit, 0.55f, -1, bdx, bdy);
                }
            }

            blast_props_and_ice(w, m, q, imp_x, imp_y, blast_r, prop_d, i);
        }
    }

    // 5. Logistics, canteen/medic auras, repair auras, psychology, steering, tracks, prop crushing, obstacle resolution
    // 5a. Friendly mobile supply truck building repair pass (radius 2.5 tiles from footprint, 16 HP/s, 0.5 cargo/HP)
    if (supply_truck_count > 0 && m->building_count > 0) {
        for (int b = 0; b < m->building_count; b++) {
            building_t* bl = &m->buildings[b];
            if (!bl->active || bl->hp <= 0.0f || bl->hp >= bl->hp_max) continue;
            for (int ti = 0; ti < supply_truck_count; ti++) {
                unit_t* o = &w->units[supply_trucks[ti]];
                if (!o->active || o->state == UNIT_STATE_ROUTED || o->cargo_supply <= 0.0f) continue;
                if (!building_repairable_by_faction(bl, o->faction)) continue;
                if (dist2_point_to_bldg(o->x, o->y, bl) > 6.25f) continue;
                float rep = 16.0f * dt;
                float need = bl->hp_max - bl->hp;
                if (rep > need) rep = need;
                float max_from_cargo = o->cargo_supply * 2.0f;
                if (rep > max_from_cargo) rep = max_from_cargo;
                if (rep > 0.0f) {
                    bl->hp += rep;
                    if (bl->hp > bl->hp_max) bl->hp = bl->hp_max;
                    o->cargo_supply -= rep * 0.5f;
                    if (o->cargo_supply < 0.0f) o->cargo_supply = 0.0f;
                    if (o->heal_fx_timer <= 0.0f) {
                        o->heal_fx_timer = 0.45f;
                        float bx = (float)bl->tx + (float)bl->w * 0.5f;
                        float by = (float)bl->ty + (float)bl->h * 0.5f;
                        push_audio_event(w, bx, by, AUDIO_EVT_ACTION, 2u, 1u);
                        for (int s = 0; s < 2; s++) {
                            float ang = rng_float(&w->fx_rng) * TWO_PI_F;
                            float spd = 0.6f + rng_float(&w->fx_rng) * 0.9f;
                            push_particle(w, (particle_t){
                                .x = bx, .y = by, .z = 0.65f,
                                .vx = cosf(ang) * spd, .vy = sinf(ang) * spd,
                                .vz = 1.5f + rng_float(&w->fx_rng) * 0.8f,
                                .life = 0.35f, .max_life = 0.35f,
                                .kind = PARTICLE_SPARK,
                                .color = abgr_u(255, 205, 82, 255)
                            });
                        }
                    }
                }
                break;
            }
        }
    }

    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active) continue;

        unit_kind_t uk = (unit_kind_t)u->kind;
        bool is_veh = unit_is_vehicle(uk);
        bool is_air = unit_is_air(uk);
        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        terrain_t cur_t = map_get_terrain(m, tx, ty);

        if (u->retreat_override_cd > 0.0f) {
            u->retreat_override_cd -= dt;
            if (u->retreat_override_cd < 0.0f) u->retreat_override_cd = 0.0f;
        }
        if (u->retreat_repath_cd > 0.0f) {
            u->retreat_repath_cd -= dt;
            if (u->retreat_repath_cd < 0.0f) u->retreat_repath_cd = 0.0f;
        }

        // Friendly / neutral depot proximity (radius 3.0) + unified rear repair facilities (HQ/Tank Factory/Factory/Barracks/Canteen)
        uint8_t uf5 = (u->faction < 2u) ? u->faction : 0u;
        float fixed_repair_rate = 0.0f;
        bool at_fixed_repair = false;
        bool near_friendly_hq = false;
        bool near_barracks = false;
        bool at_mobile_repair = false;
        bool near_friendly_depot = false;
        bool near_canteen = false;
        unit_repair_aura_state(w, m, u, i,
                               is_veh ? supply_trucks : medics[uf5],
                               is_veh ? supply_truck_count : medic_cnt[uf5],
                               &fixed_repair_rate, &at_fixed_repair, &near_friendly_hq, &near_barracks,
                               &at_mobile_repair, &near_friendly_depot, &near_canteen);

        if (near_friendly_depot || near_friendly_hq) {
            u->supply += 25.0f * dt;
            if (u->supply > u->supply_max) u->supply = u->supply_max;
            if (u->ammo < u->ammo_max) {
                u->ammo_accum += 12.0f * dt;
                if (u->ammo_accum >= 1.0f) {
                    uint16_t add = (uint16_t)u->ammo_accum;
                    u->ammo_accum -= (float)add;
                    u->ammo = (u->ammo + add > u->ammo_max) ? u->ammo_max : (uint16_t)(u->ammo + add);
                }
            }
            if (uk == UNIT_SUPPLY || uk == UNIT_MEDIC) {
                u->cargo_supply += 60.0f * dt;
                if (u->cargo_supply > u->cargo_supply_max) u->cargo_supply = u->cargo_supply_max;
                if (uk == UNIT_SUPPLY && u->cargo_ammo < u->cargo_ammo_max) {
                    u->cargo_ammo_accum += 40.0f * dt;
                    if (u->cargo_ammo_accum >= 1.0f) {
                        uint16_t add = (uint16_t)u->cargo_ammo_accum;
                        u->cargo_ammo_accum -= (float)add;
                        u->cargo_ammo = (u->cargo_ammo + add > u->cargo_ammo_max)
                            ? u->cargo_ammo_max : (uint16_t)(u->cargo_ammo + add);
                    }
                }
            }
        } else if (near_barracks) {
            u->supply += 18.0f * dt;
            if (u->supply > u->supply_max) u->supply = u->supply_max;
            if (u->ammo < u->ammo_max) {
                u->ammo_accum += 10.0f * dt;
                if (u->ammo_accum >= 1.0f) {
                    uint16_t add = (uint16_t)u->ammo_accum;
                    u->ammo_accum -= (float)add;
                    u->ammo = (u->ammo + add > u->ammo_max) ? u->ammo_max : (uint16_t)(u->ammo + add);
                }
            }
            if (uk == UNIT_MEDIC) {
                u->cargo_supply += 35.0f * dt;
                if (u->cargo_supply > u->cargo_supply_max) u->cargo_supply = u->cargo_supply_max;
            }
        }

        // Non-stacking highest fixed-facility repair/heal rate (Depot 15, HQ 20, Factory 22 veh, Canteen 14 inf)
        if (fixed_repair_rate > 0.0f && u->hp < u->hp_max) {
            u->hp += fixed_repair_rate * dt;
            if (u->hp > u->hp_max) u->hp = u->hp_max;
            if (u->heal_fx_timer <= 0.0f) {
                u->heal_fx_timer = 0.45f;
                if (is_veh) {
                    push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 2u, 1u);
                    for (int s = 0; s < 2; s++) {
                        float ang = rng_float(&w->fx_rng) * TWO_PI_F;
                        float spd = 0.6f + rng_float(&w->fx_rng) * 0.9f;
                        push_particle(w, (particle_t){
                            .x = u->x, .y = u->y, .z = 0.42f,
                            .vx = cosf(ang) * spd, .vy = sinf(ang) * spd,
                            .vz = 1.4f + rng_float(&w->fx_rng) * 0.8f,
                            .life = 0.35f, .max_life = 0.35f,
                            .kind = PARTICLE_SPARK,
                            .color = abgr_u(255, 205, 82, 255)
                        });
                    }
                } else {
                    push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 1u, 0u);
                    push_particle(w, (particle_t){
                        .x = u->x, .y = u->y, .z = 0.35f,
                        .vx = 0.0f, .vy = 0.0f, .vz = 0.7f,
                        .life = 0.55f, .max_life = 0.55f,
                        .kind = PARTICLE_HEAL,
                        .color = abgr_u(110, 245, 145, 240)
                    });
                }
            }
        }

        if (near_canteen) {
            u->supply += 12.0f * dt;
            if (u->supply > u->supply_max) u->supply = u->supply_max;
            if (uk == UNIT_MEDIC) {
                u->cargo_supply += 25.0f * dt;
                if (u->cargo_supply > u->cargo_supply_max) u->cargo_supply = u->cargo_supply_max;
            }
        }

        // Exact-radius (2.5 tiles) friendly mobile supply truck resupply
        if (uk != UNIT_SUPPLY && (u->supply < u->supply_max || u->ammo < u->ammo_max || (uk == UNIT_MEDIC && u->cargo_supply < u->cargo_supply_max))) {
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
                if (uk == UNIT_MEDIC && u->cargo_supply < u->cargo_supply_max && o->cargo_supply > 0.0f) {
                    float need = u->cargo_supply_max - u->cargo_supply;
                    float xfer = 25.0f * dt;
                    if (xfer > need) xfer = need;
                    if (xfer > o->cargo_supply) xfer = o->cargo_supply;
                    u->cargo_supply += xfer;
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
                        if (want > 0u) push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 2u, 0u);
                    }
                }
            }
        }

        // Friendly mobile supply truck vehicle repair aura (radius 2.5 tiles, ground vehicles excluding self)
        if (is_veh && !is_air && u->hp < u->hp_max) {
            for (int ti = 0; ti < supply_truck_count; ti++) {
                int tid = supply_trucks[ti];
                if (tid == i) continue; /* no self-repair */
                unit_t* o = &w->units[tid];
                if (!o->active || o->faction != u->faction || o->state == UNIT_STATE_ROUTED ||
                    o->cargo_supply <= 0.0f) continue;
                float dx = u->x - o->x, dy = u->y - o->y;
                if (dx * dx + dy * dy > 6.25f) continue;
                float rep = 14.0f * dt;
                float need = u->hp_max - u->hp;
                if (rep > need) rep = need;
                float max_from_cargo = o->cargo_supply * 2.0f; /* 0.5 cargo_supply per 1 HP */
                if (rep > max_from_cargo) rep = max_from_cargo;
                if (rep > 0.0f) {
                    u->hp += rep;
                    if (u->hp > u->hp_max) u->hp = u->hp_max;
                    o->cargo_supply -= rep * 0.5f;
                    if (o->cargo_supply < 0.0f) o->cargo_supply = 0.0f;
                    if (u->heal_fx_timer <= 0.0f) {
                        u->heal_fx_timer = 0.45f;
                        push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 2u, 1u);
                        for (int s = 0; s < 2; s++) {
                            float ang = rng_float(&w->fx_rng) * TWO_PI_F;
                            float spd = 0.6f + rng_float(&w->fx_rng) * 0.9f;
                            push_particle(w, (particle_t){
                                .x = u->x, .y = u->y, .z = 0.42f,
                                .vx = cosf(ang) * spd, .vy = sinf(ang) * spd,
                                .vz = 1.4f + rng_float(&w->fx_rng) * 0.8f,
                                .life = 0.35f, .max_life = 0.35f,
                                .kind = PARTICLE_SPARK,
                                .color = abgr_u(255, 205, 82, 255)
                            });
                        }
                    }
                }
                break;
            }
        }

        // Friendly medic active healing aura (radius 2.5 tiles, infantry only)
        bool being_healed = false;
        uint8_t uf = (u->faction < 2u) ? u->faction : 0u;
        if (!is_veh && !is_air && (u->hp < u->hp_max || u->suppression > 5.0f)) {
            for (int mi = 0; mi < medic_cnt[uf]; mi++) {
                int mid = medics[uf][mi];
                if (mid == i) continue;
                unit_t* med = &w->units[mid];
                if (!med->active || med->cargo_supply <= 0.0f) continue;
                float dx = u->x - med->x, dy = u->y - med->y;
                if (dx * dx + dy * dy > 6.25f) continue;
                being_healed = true;
                if (u->hp < u->hp_max) {
                    float heal = 14.0f * dt;
                    float need = u->hp_max - u->hp;
                    if (heal > need) heal = need;
                    if (heal > med->cargo_supply) heal = med->cargo_supply;
                    u->hp += heal;
                    med->cargo_supply -= heal;
                    if (u->heal_fx_timer <= 0.0f) {
                        u->heal_fx_timer = 0.45f;
                        push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 1u, 0u);
                        push_particle(w, (particle_t){
                            .x = u->x, .y = u->y, .z = 0.35f,
                            .vx = 0.0f, .vy = 0.0f, .vz = 0.7f,
                            .life = 0.55f, .max_life = 0.55f,
                            .kind = PARTICLE_HEAL,
                            .color = abgr_u(110, 245, 145, 240)
                        });
                    }
                }
                break;
            }
        }

        // Idle unselected supply truck auto-dispatches to low-ammo / low-supply / damaged vehicles & buildings (<= 14 tiles)
        if (uk == UNIT_SUPPLY && (w->pvp_mode || !u->selected) && u->state == UNIT_STATE_IDLE && u->garrison_bldg < 0 &&
            (u->cargo_ammo > 10u || u->cargo_supply > 15.0f) && !u->path_pending && u->cover_seek_cd <= 0.0f) {
            bool already_servicing = false;
            int best_gx = -1, best_gy = -1;
            float best_score_s = 1e9f;
            for (int fi = 0; fi < fac_cnt[uf]; fi++) {
                int j = fac_ids[uf][fi];
                if (j == i) continue;
                const unit_t* ally = &w->units[j];
                if (!ally->active || unit_is_air((unit_kind_t)ally->kind) ||
                    ally->state == UNIT_STATE_ROUTED) continue;
                bool low_ammo = (ally->kind != UNIT_SUPPLY && ally->ammo_max > 0u &&
                                 ally->ammo * 5u <= ally->ammo_max * 2u && u->cargo_ammo > 0u);
                bool low_sup  = (ally->kind != UNIT_SUPPLY && ally->supply < 45.0f && u->cargo_supply > 10.0f);
                bool low_med  = (ally->kind == UNIT_MEDIC && ally->cargo_supply < 60.0f && u->cargo_supply > 20.0f);
                bool dmg_veh  = (unit_is_vehicle((unit_kind_t)ally->kind) &&
                                 ally->hp < ally->hp_max * 0.85f && u->cargo_supply > 15.0f);
                if (!low_ammo && !low_sup && !low_med && !dmg_veh) continue;
                float dx = ally->x - u->x, dy = ally->y - u->y;
                float d2 = dx * dx + dy * dy;
                if (d2 <= 5.76f) {
                    already_servicing = true;
                    break;
                }
                if (d2 <= 196.0f) {
                    float sc = d2 - (low_ammo ? 25.0f : (dmg_veh ? 20.0f : 0.0f));
                    if (sc < best_score_s) {
                        best_score_s = sc;
                        best_gx = (int)floorf(ally->x);
                        best_gy = (int)floorf(ally->y);
                    }
                }
            }
            if (!already_servicing && u->cargo_supply > 15.0f) {
                for (int b = 0; b < m->building_count; b++) {
                    const building_t* bl = &m->buildings[b];
                    if (!building_repairable_by_faction(bl, uf)) continue;
                    if (bl->hp >= bl->hp_max * 0.85f) continue;
                    float bd2 = dist2_point_to_bldg(u->x, u->y, bl);
                    if (bd2 <= 5.76f) {
                        already_servicing = true;
                        break;
                    }
                    if (bd2 > 196.0f) continue;
                    int ax = -1, ay = -1;
                    if (!find_bldg_repair_approach(m, bl, u->x, u->y, &ax, &ay)) continue;
                    float sc = bd2 - 10.0f;
                    if (sc < best_score_s) {
                        best_score_s = sc;
                        best_gx = ax;
                        best_gy = ay;
                    }
                }
            }
            if (!already_servicing && best_gx >= 0) {
                u->cover_seek_cd = 2.5f;
                u->goal_tx = (int16_t)best_gx;
                u->goal_ty = (int16_t)best_gy;
                u->goal_ox = 0.5f;
                u->goal_oy = 0.5f;
                u->wp_count = 0;
                u->wp_idx = 0;
                u->path_truncated = false;
                u->stuck_timer = 0.0f;
                u->state = UNIT_STATE_MOVING;
                u->path_pending = true;
                path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, false, true);
            }
        }

        // Idle unselected medic auto-rush to nearby wounded friendly infantry (<= 10.0 tiles, throttled via cover_seek_cd)
        if (uk == UNIT_MEDIC && (w->pvp_mode || !u->selected) && u->state == UNIT_STATE_IDLE && u->garrison_bldg < 0 &&
            u->cargo_supply > 5.0f && !u->path_pending && u->cover_seek_cd <= 0.0f) {
            int best_w = -1;
            float best_ws = 1e9f;
            for (int fi = 0; fi < fac_cnt[uf]; fi++) {
                int j = fac_ids[uf][fi];
                if (j == i) continue;
                const unit_t* ally = &w->units[j];
                if (!ally->active || unit_is_vehicle((unit_kind_t)ally->kind) || unit_is_air((unit_kind_t)ally->kind) || ally->garrison_bldg >= 0) continue;
                if (ally->hp >= ally->hp_max * 0.85f) continue;
                float dx = ally->x - u->x, dy = ally->y - u->y;
                float d2 = dx * dx + dy * dy;
                if (d2 > 4.0f && d2 <= 100.0f) {
                    float hp_pct = (ally->hp_max > 0.0f) ? (ally->hp / ally->hp_max) : 1.0f;
                    float ws = d2 + hp_pct * 30.0f;
                    if (ws < best_ws) {
                        best_ws = ws;
                        best_w = j;
                    }
                }
            }
            if (best_w >= 0) {
                u->cover_seek_cd = 2.0f;
                int gx = (int)floorf(w->units[best_w].x);
                int gy = (int)floorf(w->units[best_w].y);
                u->goal_tx = (int16_t)gx;
                u->goal_ty = (int16_t)gy;
                u->goal_ox = 0.5f;
                u->goal_oy = 0.5f;
                u->wp_count = 0;
                u->wp_idx = 0;
                u->path_truncated = false;
                u->stuck_timer = 0.0f;
                u->state = UNIT_STATE_MOVING;
                u->path_pending = true;
                path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, false, false);
            }
        }

        // Friendly tank & veteran (rank >= 2) courage aura (exact radius 4.5 tiles)
        bool near_friendly_tank = false;
        bool near_veteran = false;
        for (int ti = 0; ti < tank_cnt[uf]; ti++) {
            int tid = tank_ids[uf][ti];
            if (tid == i) continue;
            const unit_t* tk = &w->units[tid];
            if (!tk->active || tk->state == UNIT_STATE_ROUTED) continue;
            float dx = u->x - tk->x;
            float dy = u->y - tk->y;
            float rad2 = (tk->kind == UNIT_HEAVY_TANK) ? 30.25f : 20.25f;
            if (dx * dx + dy * dy <= rad2) {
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
            if (dx * dx + dy * dy <= 20.25f) {
                near_veteran = true;
                break;
            }
        }

        // Scan +/-4 spatial neighborhood for 3.5-tile ally aura/isolation & close-range separation
        float sep_x = 0.0f, sep_y = 0.0f;
        int nearby_healthy_allies = 0;
        int nearby_settled_blockers = 0;
        float ri = unit_radius(uk);
        float mi = unit_mass(uk);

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

                    if (o->faction == u->faction && d2 <= 12.25f) {
                        if (o->state != UNIT_STATE_ROUTED && unit_injury_level(o) != INJURY_HEAVY) {
                            nearby_healthy_allies++;
                        }
                    }

                    if (u->garrison_bldg >= 0 || o->garrison_bldg >= 0 || d2 >= 2.25f) continue;
                    if (is_air != unit_is_air((unit_kind_t)o->kind)) continue; /* air units never collide with ground units */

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

        if (u->cover_seek_cd > 0.0f) {
            u->cover_seek_cd -= dt;
            if (u->cover_seek_cd < 0.0f) u->cover_seek_cd = 0.0f;
        }
        float tile_cov_d = map_tile_cover_dmg(m, tx, ty, is_veh, false);
        float tile_cov_s = map_tile_cover_supp(m, tx, ty, is_veh);
        bool in_cover = (u->garrison_bldg >= 0) || (!is_veh && tile_cov_s <= 0.65f);

        // Shelter check for weather/cold protection
        bool warm_building = false;
        bool half_warm = false;
        if (u->garrison_bldg >= 0 && u->garrison_bldg < m->building_count) {
            int st = building_damage_stage(&m->buildings[u->garrison_bldg]);
            if (st == 0) warm_building = true;
            else if (st == 1) half_warm = true;
        }
        bool sheltered = warm_building || near_canteen || near_friendly_depot ||
                         cur_t == TERRAIN_FOREST || cur_t == TERRAIN_RUBBLE || cur_t == TERRAIN_TRENCH ||
                         tile_cov_s <= 0.60f;

        // Psychology: unmanned air drones stay permanently STEADY and never route into ground A*
        if (u->survival_saved && u->hp >= u->hp_max * 0.65f) {
            u->survival_saved = false;
        }
        injury_level_t inj = unit_injury_level(u);
        if (is_air) {
            u->morale = 100.0f;
            u->suppression = 0.0f;
            u->psych_state = PSYCH_STEADY;
            if (u->state == UNIT_STATE_ROUTED) u->state = UNIT_STATE_IDLE;
        } else {
            float buddy_calm = (float)nearby_healthy_allies * 1.5f;
            if (buddy_calm > 6.0f) buddy_calm = 6.0f;
            float supp_decay = 8.0f + 1.5f * (float)u->rank + buddy_calm + ((near_friendly_tank || near_veteran) ? 3.0f : 0.0f);
            if (in_cover) supp_decay += 6.0f;
            if (near_canteen) supp_decay += 10.0f;
            if (being_healed) supp_decay += 12.0f;
            u->suppression -= supp_decay * dt;
            if (u->suppression < 0.0f) u->suppression = 0.0f;

            float ally_bonus = (float)nearby_healthy_allies * 0.5f;
            if (ally_bonus > 3.0f) ally_bonus = 3.0f;
            float morale_rate = 1.2f + 0.4f * (float)u->rank;
            if (in_cover) morale_rate += 0.9f;
            if (near_friendly_depot || near_friendly_hq || near_barracks) morale_rate += 6.0f;
            if (near_canteen) morale_rate += 8.0f;
            if (being_healed) morale_rate += 1.5f;
            if (u->supply > 0.0f) {
                morale_rate += ally_bonus;
                if (near_friendly_tank || near_veteran) morale_rate += 1.8f;
            } else {
                morale_rate -= 2.0f;
            }
            if (inj == INJURY_HEAVY) morale_rate -= 2.5f;
            if (u->suppression >= 40.0f) morale_rate -= in_cover ? 0.5f : 1.5f;

            // Storm & sub-zero freezing exposure morale drain
            if (w->weather.kind == WEATHER_STORM && !sheltered) {
                morale_rate -= 0.8f;
            }
            if (m->temperature_c < 0.0f && !sheltered) {
                float cold_drag = (m->temperature_c <= -10.0f) ? 1.2f : 0.5f;
                if (half_warm) cold_drag *= 0.5f;
                morale_rate -= cold_drag;
            }

            bool isolated_under_fire = (u->suppression > 15.0f && !in_cover && nearby_healthy_allies == 0 && !near_friendly_tank && !near_veteran);
            if (isolated_under_fire) {
                if (morale_rate < 0.0f) morale_rate *= 1.5f;
                else morale_rate -= 1.5f;
            } else if (morale_rate < 0.0f && (near_friendly_tank || near_veteran) && u->suppression > 0.0f) {
                morale_rate *= 0.75f;
            }

            if (morale_rate < 0.0f) {
                morale_rate *= (1.0f - 0.12f * (float)u->rank);
            }
            u->morale += morale_rate * dt;
            if (u->morale < 0.0f) u->morale = 0.0f;
            if (u->morale > 100.0f) u->morale = 100.0f;

            float rout_thresh = in_cover ? 10.5f : 15.0f;
            if (u->morale < rout_thresh && u->state != UNIT_STATE_ROUTED) {
                if (u->garrison_bldg >= 0) eject_unit_from_garrison(w, m, i);
                u->retreating = false;
                u->retreat_manual = false;
                u->retreat_fail_count = 0u;
                u->retreat_leg_state = 0u;
                u->enter_bldg = -1;
                u->target_bldg = -1;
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
                    path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, true, is_veh);
                }
            } else if (u->state == UNIT_STATE_ROUTED && u->morale >= 40.0f) {
                u->state = UNIT_STATE_IDLE;
                u->psych_state = PSYCH_STEADY;
                u->wp_count = 0;
                u->wp_idx = 0;
                u->path_pending = false;
                u->path_truncated = false;
                path_queue_cancel_unit(q, (uint16_t)i);

                int rtx_r = -1, rty_r = -1;
                if (u->hp < u->hp_max * 0.65f &&
                    find_nearest_repair_ex(w, m, u, i, false, -1, -1, &rtx_r, &rty_r)) {
                    bool has_fb_r = is_veh ? has_fixed_veh[uf] : has_fixed_inf[uf];
                    bool mob_th_r = at_mobile_repair && !at_fixed_repair && has_fb_r &&
                                    point_under_enemy_threat(w, uf, u->x, u->y, 6.5f);
                    bool at_safe_r = (at_fixed_repair || at_mobile_repair) && !mob_th_r;
                    u->retreating = true;
                    u->retreat_manual = false;
                    u->retreat_fail_count = 0u;
                    u->retreat_leg_state = 0u;
                    u->enter_bldg = -1;
                    u->target_bldg = -1;
                    u->target_id = -1;
                    if (!at_safe_r) {
                        unit_begin_retreat_path(u, q, i, rtx_r, rty_r, is_veh);
                    }
                } else if (u->has_post && u->faction == 1u) {
                    int ptx = (int)floorf(u->post_x);
                    int pty = (int)floorf(u->post_y);
                    u->goal_tx = (int16_t)ptx;
                    u->goal_ty = (int16_t)pty;
                    u->goal_ox = u->post_x - (float)ptx;
                    u->goal_oy = u->post_y - (float)pty;
                    u->state = UNIT_STATE_MOVING;
                    u->path_pending = true;
                    path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy, false, is_veh);
                }
            }

            uint8_t prev_psych = u->psych_state;
            if (u->state == UNIT_STATE_ROUTED) {
                u->psych_state = PSYCH_ROUTED;
            } else if (!is_veh && (u->suppression >= 40.0f || u->morale < 42.0f)) {
                u->psych_state = PSYCH_PINNED;
            } else if (is_veh && u->suppression >= 75.0f) {
                u->psych_state = PSYCH_PINNED;
            } else {
                u->psych_state = PSYCH_STEADY;
            }
            if (prev_psych != PSYCH_PINNED && u->psych_state == PSYCH_PINNED) {
                push_audio_event(w, u->x, u->y, AUDIO_EVT_PSYCH, 1u, 0u);
            }
        }

        // Autonomous retreat-to-repair trigger & state machine (ground units only)
        if (!is_air && u->state != UNIT_STATE_ROUTED) {
            bool has_fixed_base = is_veh ? has_fixed_veh[uf] : has_fixed_inf[uf];
            float auto_thresh = is_veh ? 0.30f : 0.28f;
            bool need_auto_retreat = !u->retreating && u->retreat_override_cd <= 0.0f &&
                                     (u->hp < u->hp_max * auto_thresh ||
                                      (u->survival_saved && u->hp < u->hp_max * 0.35f));
            if (need_auto_retreat) {
                int rtx = -1, rty = -1;
                if (find_nearest_repair_ex(w, m, u, i, false, -1, -1, &rtx, &rty)) {
                    if (u->garrison_bldg >= 0) {
                        const building_t* gb = (u->garrison_bldg < m->building_count) ? &m->buildings[u->garrison_bldg] : NULL;
                        if (!gb || (gb->kind != BLDG_HQ && gb->kind != BLDG_BARRACKS) || !is_friendly_facility_active(gb, uf)) {
                            eject_unit_from_garrison(w, m, i);
                        }
                    }
                    u->retreating = true;
                    u->retreat_manual = false;
                    u->retreat_fail_count = 0u;
                    u->retreat_leg_state = 0u;
                    u->enter_bldg = -1;
                    u->target_bldg = -1;
                    u->target_id = -1;
                    if (unit_is_armored(uk)) {
                        spawn_defensive_smoke(w, u->x, u->y);
                    }
                    bool mobile_only_threatened = at_mobile_repair && !at_fixed_repair && has_fixed_base &&
                                                  point_under_enemy_threat(w, uf, u->x, u->y, 6.5f);
                    bool at_safe = (at_fixed_repair || at_mobile_repair) && !mobile_only_threatened;
                    if (!at_safe && u->garrison_bldg < 0) {
                        unit_begin_retreat_path(u, q, i, rtx, rty, is_veh);
                    }
                }
            } else if (u->retreating) {
                bool mobile_only_threatened = at_mobile_repair && !at_fixed_repair && has_fixed_base &&
                                              point_under_enemy_threat(w, uf, u->x, u->y, 6.5f);
                bool at_safe = u->retreat_manual
                             ? (has_fixed_base ? at_fixed_repair : (at_fixed_repair || at_mobile_repair))
                             : ((at_fixed_repair || at_mobile_repair) && !mobile_only_threatened);

                bool done = u->retreat_manual
                          ? (at_safe && u->hp >= u->hp_max * 0.90f)
                          : (u->hp >= u->hp_max * 0.80f);
                if (done) {
                    u->retreating = false;
                    u->retreat_manual = false;
                    u->retreat_fail_count = 0u;
                    u->retreat_leg_state = 0u;
                    u->survival_saved = false;
                    if (u->has_post && u->faction == 1u) {
                        int ptx = (int)floorf(u->post_x);
                        int pty = (int)floorf(u->post_y);
                        u->goal_tx = (int16_t)ptx;
                        u->goal_ty = (int16_t)pty;
                        u->goal_ox = u->post_x - (float)ptx;
                        u->goal_oy = u->post_y - (float)pty;
                        u->state = UNIT_STATE_MOVING;
                        u->path_pending = true;
                        path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, u->goal_ox, u->goal_oy, false, is_veh);
                    }
                } else if (at_safe) {
                    u->retreat_fail_count = 0u;
                    u->retreat_leg_state = 0u;
                    if (u->state == UNIT_STATE_MOVING || u->path_pending) {
                        u->state = UNIT_STATE_IDLE;
                        u->wp_count = 0;
                        u->wp_idx = 0;
                        u->path_pending = false;
                        path_queue_cancel_unit(q, (uint16_t)i);
                    }
                } else {
                    if (u->garrison_bldg >= 0) {
                        const building_t* gb = (u->garrison_bldg < m->building_count) ? &m->buildings[u->garrison_bldg] : NULL;
                        if (!gb || (gb->kind != BLDG_HQ && gb->kind != BLDG_BARRACKS) || !is_friendly_facility_active(gb, uf)) {
                            eject_unit_from_garrison(w, m, i);
                        }
                    }
                    if (u->retreat_repath_cd <= 0.0f && u->garrison_bldg < 0) {
                        if (u->state == UNIT_STATE_IDLE && !u->path_pending && u->retreat_leg_state == 1u) {
                            if (u->retreat_fail_count < 255u) u->retreat_fail_count++;
                            u->retreat_leg_state = 2u;
                        }
                        if (u->retreat_fail_count >= 2u) {
                            u->retreating = false;
                            u->retreat_manual = false;
                            u->retreat_fail_count = 0u;
                            u->retreat_leg_state = 0u;
                            u->retreat_override_cd = 6.0f;
                        } else {
                            bool want_fixed = u->retreat_manual || (u->retreat_fail_count >= 1u);
                            int skip_x = (u->retreat_fail_count >= 1u) ? (int)u->goal_tx : -1;
                            int skip_y = (u->retreat_fail_count >= 1u) ? (int)u->goal_ty : -1;
                            int rtx = -1, rty = -1;
                            bool found = find_nearest_repair_ex(w, m, u, i, want_fixed, skip_x, skip_y, &rtx, &rty);
                            if (!found && u->retreat_manual && u->retreat_fail_count == 0u) {
                                found = find_nearest_repair_ex(w, m, u, i, false, -1, -1, &rtx, &rty);
                            }
                            if (!found) {
                                u->retreating = false;
                                u->retreat_manual = false;
                                u->retreat_fail_count = 0u;
                                u->retreat_leg_state = 0u;
                                u->retreat_override_cd = 6.0f;
                            } else if ((u->state == UNIT_STATE_IDLE && !u->path_pending) ||
                                       abs(rtx - (int)u->goal_tx) + abs(rty - (int)u->goal_ty) > 2) {
                                unit_begin_retreat_path(u, q, i, rtx, rty, is_veh);
                            } else {
                                u->retreat_repath_cd = 2.0f;
                            }
                        }
                    }
                }
            }
        }

        // Garrisoned units stay stationed inside their building
        if (u->garrison_bldg >= 0) {
            u->vx = 0.0f;
            u->vy = 0.0f;
            continue;
        }

        // Autonomous self-preservation: wounded infantry fall back to nearby medic, exposed infantry seek cover & high ground
        if (!is_veh && !is_air && !u->retreating && u->state == UNIT_STATE_IDLE && !u->path_pending &&
            u->enter_bldg < 0 && u->target_bldg < 0 && u->cover_seek_cd <= 0.0f) {
            bool did_auto = false;
            if ((w->pvp_mode || !u->selected) && u->hp < u->hp_max * 0.35f && (u->suppression >= 10.0f || w->ai_enabled) && medic_cnt[uf] > 0) {
                int best_m = -1;
                float best_md2 = 100.0f;
                for (int mi = 0; mi < medic_cnt[uf]; mi++) {
                    int mid = medics[uf][mi];
                    if (mid == i) continue;
                    const unit_t* med = &w->units[mid];
                    if (!med->active || med->garrison_bldg >= 0 || med->cargo_supply < 10.0f) continue;
                    float dx = med->x - u->x, dy = med->y - u->y;
                    float d2 = dx * dx + dy * dy;
                    if (d2 > 5.3f && d2 < best_md2) {
                        best_md2 = d2;
                        best_m = mid;
                    }
                }
                if (best_m >= 0) {
                    u->cover_seek_cd = 2.0f;
                    u->goal_tx = (int16_t)floorf(w->units[best_m].x);
                    u->goal_ty = (int16_t)floorf(w->units[best_m].y);
                    u->goal_ox = 0.5f;
                    u->goal_oy = 0.5f;
                    u->wp_count = 0;
                    u->wp_idx = 0;
                    u->path_truncated = false;
                    u->stuck_timer = 0.0f;
                    u->state = UNIT_STATE_MOVING;
                    u->path_pending = true;
                    path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, false, false);
                    did_auto = true;
                }
            }

            bool want_pos = (u->suppression >= 16.0f && tile_cov_d > 0.78f) ||
                            (w->ai_enabled && !u->selected && u->target_id >= 0 && tile_cov_d > 0.85f);
            if (!did_auto && want_pos) {
                u->cover_seek_cd = 1.5f;
                int cur_h = (int)map_get_height(m, tx, ty);
                float best_score = 1e9f;
                int best_tx = -1, best_ty = -1;
                int best_bid = -1;

                // Check nearby friendly or neutral enterable buildings (r <= 2.5 tiles; never auto-capture enemy buildings)
                for (int b = 0; b < m->building_count; b++) {
                    const building_t* bl = &m->buildings[b];
                    if (!bl->active) continue;
                    if (bl->faction != u->faction && bl->faction != (uint8_t)DEPOT_FACTION_NEUTRAL) continue;
                    if (bl->occupant_count >= bl->capacity) continue;
                    if (bl->occupant_count > 0u && bl->occupant_faction != u->faction) continue;
                    float bcx = (float)bl->tx + (float)bl->w * 0.5f;
                    float bcy = (float)bl->ty + (float)bl->h * 0.5f;
                    float bdx = bcx - u->x, bdy = bcy - u->y;
                    float bd2 = bdx * bdx + bdy * bdy;
                    if (bd2 > 6.25f) continue;
                    int px = bl->tx, py = bl->ty;
                    if (!astar_find_nearest_passable(m, bl->tx, bl->ty, 3, &px, &py)) continue;
                    if (!astar_segment_clear(m, u->x, u->y, (float)px + 0.5f, (float)py + 0.5f)) continue;
                    int bh = (int)map_get_height(m, bl->tx, bl->ty);
                    float score = building_cover_dmg((building_kind_t)bl->kind) - 0.10f * (float)(bh - cur_h) + 0.04f * sqrtf(bd2);
                    if (score < best_score) {
                        best_score = score;
                        best_bid = b;
                        best_tx = px;
                        best_ty = py;
                    }
                }

                // Scan local r <= 3 passable, cliff-free tiles for cover AND high-ground tactical advantage
                for (int ody = -3; ody <= 3; ody++) {
                    for (int odx = -3; odx <= 3; odx++) {
                        if (odx == 0 && ody == 0) continue;
                        int d2i = odx * odx + ody * ody;
                        if (d2i > 9) continue;
                        int ntx = tx + odx, nty = ty + ody;
                        if (!map_in_bounds(m, ntx, nty) || !map_is_passable(m, ntx, nty)) continue;
                        float ncov = map_tile_cover_dmg(m, ntx, nty, false, false);
                        int nh = (int)map_get_height(m, ntx, nty);
                        if (ncov > 0.65f && !(nh > cur_h && ncov <= tile_cov_d)) continue;
                        if (!astar_segment_clear(m, u->x, u->y, (float)ntx + 0.5f, (float)nty + 0.5f)) continue;
                        float score = ncov - 0.14f * (float)(nh - cur_h) + 0.04f * sqrtf((float)d2i);
                        if (score < best_score) {
                            best_score = score;
                            best_bid = -1;
                            best_tx = ntx;
                            best_ty = nty;
                        }
                    }
                }

                if (best_bid >= 0) {
                    u->enter_bldg = (int8_t)best_bid;
                    u->goal_tx = (int16_t)best_tx;
                    u->goal_ty = (int16_t)best_ty;
                    u->goal_ox = 0.5f;
                    u->goal_oy = 0.5f;
                    u->state = UNIT_STATE_MOVING;
                    u->wp_count = 1;
                    u->wp_idx = 0;
                    u->wps[0].x = (float)best_tx + 0.5f;
                    u->wps[0].y = (float)best_ty + 0.5f;
                    u->path_pending = false;
                    u->path_truncated = false;
                    u->path_fade = 0.6f;
                    push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 3u, 0u);
                } else if (best_tx >= 0) {
                    u->goal_tx = (int16_t)best_tx;
                    u->goal_ty = (int16_t)best_ty;
                    u->goal_ox = 0.5f;
                    u->goal_oy = 0.5f;
                    u->state = UNIT_STATE_MOVING;
                    u->wp_count = 1;
                    u->wp_idx = 0;
                    u->wps[0].x = (float)best_tx + 0.5f;
                    u->wps[0].y = (float)best_ty + 0.5f;
                    u->path_pending = false;
                    u->path_truncated = false;
                    u->path_fade = 0.6f;
                    push_audio_event(w, u->x, u->y, AUDIO_EVT_ACTION, 3u, 0u);
                }
            }
        }

        // Autonomous damaged armor pullback & drone evasive jink (respects player selection & direct air flight)
        if (w->ai_enabled && !u->selected && !u->retreating && unit_is_armored(uk) && u->state == UNIT_STATE_IDLE &&
            !u->path_pending && u->target_bldg < 0 && u->hp < u->hp_max * 0.35f &&
            u->target_id >= 0 && u->target_id < MAX_UNITS && u->cover_seek_cd <= 0.0f) {
            const unit_t* th = &w->units[u->target_id];
            if (th->active) {
                float dx = u->x - th->x, dy = u->y - th->y;
                float d = sqrtf(dx * dx + dy * dy);
                if (d > 0.2f && d < 8.5f) {
                    u->cover_seek_cd = 3.5f;
                    int rx = (int)floorf(u->x + (dx / d) * 3.5f);
                    int ry = (int)floorf(u->y + (dy / d) * 3.5f);
                    int px = rx, py = ry;
                    if (astar_find_nearest_passable(m, rx, ry, 4, &px, &py)) {
                        u->goal_tx = (int16_t)px;
                        u->goal_ty = (int16_t)py;
                        u->goal_ox = 0.5f;
                        u->goal_oy = 0.5f;
                        u->wp_count = 0;
                        u->wp_idx = 0;
                        u->path_truncated = false;
                        u->stuck_timer = 0.0f;
                        u->state = UNIT_STATE_MOVING;
                        u->path_pending = true;
                        path_queue_enqueue_ex(q, (uint16_t)i, u->goal_tx, u->goal_ty, 0.5f, 0.5f, false, true);
                    }
                }
            }
        }
        if (w->ai_enabled && is_air && !u->selected && u->state == UNIT_STATE_IDLE &&
            u->hp < u->hp_max * 0.85f && u->cover_seek_cd <= 0.0f) {
            u->cover_seek_cd = 2.5f;
            float jx = u->x + ((u->faction == 0u) ? -3.0f : 3.0f);
            float jy = u->y + ((rng_float(&w->fx_rng) < 0.5f) ? -3.5f : 3.5f);
            if (jx < 0.5f) jx = 0.5f;
            if (jy < 0.5f) jy = 0.5f;
            if (jx > (float)m->w - 0.5f) jx = (float)m->w - 0.5f;
            if (jy > (float)m->h - 0.5f) jy = (float)m->h - 0.5f;
            int px = (int)floorf(jx), py = (int)floorf(jy);
            if (!map_is_passable(m, px, py)) {
                (void)astar_find_nearest_passable(m, px, py, 6, &px, &py);
            }
            u->goal_tx = (int16_t)px;
            u->goal_ty = (int16_t)py;
            u->goal_ox = 0.5f;
            u->goal_oy = 0.5f;
            u->state = UNIT_STATE_MOVING;
            u->wp_count = 1;
            u->wp_idx = 0;
            u->wps[0].x = (float)px + 0.5f;
            u->wps[0].y = (float)py + 0.5f;
        }

        // Effective movement speed (flying drones bypass terrain/slope/wet ground; scouts & snipers excel in woods/mud)
        float t_speed = is_air ? 1.0f : map_tile_speed_mult(m, tx, ty, is_veh);
        if (uk == UNIT_SNIPER && cur_t == TERRAIN_FOREST && t_speed < 0.90f) t_speed = 0.90f;
        if (uk == UNIT_SCOUT && (cur_t == TERRAIN_FOREST || cur_t == TERRAIN_MUD) && t_speed < 0.85f) t_speed = 0.85f;
        if (uk == UNIT_LIGHT_TANK && cur_t == TERRAIN_MUD && t_speed < 0.65f) t_speed = 0.65f;
        if (t_speed < 0.22f) t_speed = 0.22f;
        float wet_mult = is_air ? 1.0f : weather_wet_speed_mult(w, m, cur_t, is_veh);
        float cold_speed = 1.0f;
        if (!is_veh && !is_air && m->temperature_c <= -5.0f && !sheltered) {
            cold_speed = (m->temperature_c <= -10.0f) ? 0.82f : 0.88f;
        }

        float inj_mult = (inj == INJURY_NONE) ? 1.0f : ((inj == INJURY_LIGHT) ? 0.70f : 0.35f);
        if ((u->retreating || u->state == UNIT_STATE_ROUTED) && inj_mult < 0.80f) {
            inj_mult = 0.80f;
        }
        float sup_mult = (u->supply > 0.0f) ? 1.0f : 0.55f;
        float psych_mult = 1.0f;
        if (is_air) psych_mult = 1.0f;
        else if (u->psych_state == PSYCH_ROUTED) psych_mult = 1.15f;
        else if (u->psych_state == PSYCH_PINNED) {
            if (u->retreating) psych_mult = (!is_veh) ? 0.65f : 0.85f;
            else psych_mult = (!is_veh) ? 0.32f : 0.65f;
        }
        float slope_mult = 1.0f;
        if (!is_air && u->state != UNIT_STATE_IDLE && u->wp_idx < u->wp_count) {
            float sdx = u->wps[u->wp_idx].x - u->x;
            float sdy = u->wps[u->wp_idx].y - u->y;
            float sdist = sqrtf(sdx * sdx + sdy * sdy);
            if (sdist > 1e-3f) {
                float probe = (sdist < 0.75f) ? sdist : 0.75f;
                int atx = (int)floorf(u->x + (sdx / sdist) * probe);
                int aty = (int)floorf(u->y + (sdy / sdist) * probe);
                int cur_h = (int)map_get_height(m, tx, ty);
                int ahead_h = (int)map_get_height(m, atx, aty);
                int dh_move = ahead_h - cur_h;
                if (dh_move > 0) slope_mult = is_veh ? 0.68f : 0.80f;
                else if (dh_move < 0) slope_mult = 1.08f;
            }
        }
        float rank_mult = 1.0f + 0.04f * (float)u->rank;
        float eff_speed = unit_base_speed(uk) * t_speed * wet_mult * cold_speed * slope_mult * inj_mult * sup_mult * psych_mult * rank_mult;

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
        if (is_air) {
            if (u->x < 0.5f) u->x = 0.5f;
            if (u->y < 0.5f) u->y = 0.5f;
            if (u->x > (float)m->w - 0.5f) u->x = (float)m->w - 0.5f;
            if (u->y > (float)m->h - 0.5f) u->y = (float)m->h - 0.5f;
            u->anim_phase += dt * 18.0f; /* spinning drone rotors even while hovering */
        } else {
            int ntx = (int)floorf(u->x);
            int nty = (int)floorf(u->y);
            if ((ntx != tx || nty != ty) && !map_step_traversable(m, tx, ty, ntx, nty)) {
                u->x = prev_x;
                u->y = prev_y;
            }
            resolve_obstacles(m, u, ri);
        }

        float moved = sqrtf((u->x - prev_x) * (u->x - prev_x) + (u->y - prev_y) * (u->y - prev_y));

        // Heavy armored vehicles crush standing trees/fences/walls/bushes/sandbags/reeds/poles under their treads!
        if ((unit_is_armored(uk) || uk == UNIT_ARTILLERY || uk == UNIT_HEAVY_ARTY) && moved > 1e-4f) {
            int ntx = (int)floorf(u->x), nty = (int)floorf(u->y);
            if (map_in_bounds(m, ntx, nty)) {
                uint8_t pk = m->prop_kind[nty * m->w + ntx];
                if ((pk >= PROP_BIRCH && pk <= PROP_WALL) ||
                    pk == PROP_BUSH || pk == PROP_SANDBAGS || pk == PROP_REEDS || pk == PROP_POLE ||
                    pk == PROP_LOG || pk == PROP_TALL_GRASS || pk == PROP_HAYSTACK ||
                    pk == PROP_STONE_WALL || pk == PROP_BRIDGE_POST ||
                    pk == PROP_STREETLAMP || pk == PROP_BARRICADE || pk == PROP_KIOSK) {
                    int crush = (int)ceilf(moved * 180.0f);
                    if (crush < 4) crush = 4;
                    if (map_damage_prop(m, ntx, nty, crush)) {
                        spawn_debris_burst(w, (float)ntx + 0.5f, (float)nty + 0.5f, 7,
                                           pk <= PROP_FENCE || pk == PROP_BUSH || pk == PROP_REEDS ||
                                           pk == PROP_POLE || pk == PROP_LOG || pk == PROP_TALL_GRASS ||
                                           pk == PROP_HAYSTACK || pk == PROP_BRIDGE_POST ||
                                           pk == PROP_BARRICADE || pk == PROP_KIOSK);
                    }
                }
            }
        }

        // Vehicle persistent tread tracks (oriented strictly along movement vector)
        if (is_veh && moved > 1e-4f && cur_t != TERRAIN_WATER && cur_t != TERRAIN_ROCK) {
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
                    .terrain = (uint8_t)cur_t, .subtype = (uk == UNIT_SUPPLY) ? 1u : 0u
                });
                push_audio_event(w, u->x, u->y, AUDIO_EVT_STEP, (uint8_t)cur_t, 1u);
            }
        }

        // Heavily wounded crawling infantry leave tiny blood drops
        if (!is_veh && !is_air && inj == INJURY_HEAVY && moved > 1e-4f) {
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

        // Supply consumption proportional to movement, terrain & cold
        if (speed > 0.1f && !near_friendly_depot && !near_canteen) {
            float cold_sup = (m->temperature_c < 0.0f && !sheltered) ? 1.35f : 1.0f;
            float drain = 0.45f * map_tile_supply_mult(m, tx, ty, is_veh) * cold_sup * dt;
            u->supply -= drain;
            if (u->supply < 0.0f) u->supply = 0.0f;
        }

        // Update screen-projected facing angle, walk animation & footstep audio triggers
        if (speed > 0.08f) {
            float iso_vx = (u->vx - u->vy) * ISO_HALF_W;
            float iso_vy = (u->vx + u->vy) * ISO_HALF_H;
            float desired_theta = atan2f(iso_vy, iso_vx);
            float diff = wrap_angle(desired_theta - u->theta);
            float max_turn = unit_turn_rate(uk) * dt;
            if (diff > max_turn) diff = max_turn;
            if (diff < -max_turn) diff = -max_turn;
            u->theta = wrap_angle(u->theta + diff);
            u->facing = angle_to_facing(u->theta, is_veh ? 16 : 8);
            u->anim_phase += speed * dt * 4.5f;

            if (!is_veh && !is_air) {
                int sh = (int)floorf(u->anim_phase);
                if (sh != u->last_step_half) {
                    u->last_step_half = sh;
                    push_audio_event(w, u->x, u->y, AUDIO_EVT_STEP, (uint8_t)cur_t, 0u);
                }
            }
        }
    }

    // 6. Honest Enemy POV AI (reads only fog[1] contacts, runs recon probes & CAS on spotted clusters)
    if (w->ai_enabled) {
        // Track spotted player units & call enemy CAS on visible clusters >= 3
        int visible_blue_ids[MAX_UNITS];
        int visible_blue_n = 0;
        int best_vis_blue = -1;
        float best_vis_bx = -1e9f;
        for (int fi = 0; fi < fac_cnt[0]; fi++) {
            int bid = fac_ids[0][fi];
            const unit_t* bu = &w->units[bid];
            if (!bu->active) continue;
            if (w->fog_enabled && units_tile_fog(w, 1u, (int)floorf(bu->x), (int)floorf(bu->y)) != FOG_VISIBLE) {
                continue;
            }
            visible_blue_ids[visible_blue_n++] = bid;
            if (bu->x > best_vis_bx) {
                best_vis_bx = bu->x;
                best_vis_blue = bid;
            }
        }
        if (best_vis_blue >= 0) {
            w->ai_has_contact = true;
            w->ai_contact_x = w->units[best_vis_blue].x;
            w->ai_contact_y = w->units[best_vis_blue].y;
            if (w->air_cd[1] <= 0.0f && visible_blue_n >= 3) {
                for (int vi = 0; vi < visible_blue_n; vi++) {
                    const unit_t* c = &w->units[visible_blue_ids[vi]];
                    int cl = 0;
                    for (int vj = 0; vj < visible_blue_n; vj++) {
                        const unit_t* o = &w->units[visible_blue_ids[vj]];
                        float dx = o->x - c->x, dy = o->y - c->y;
                        if (dx * dx + dy * dy <= 25.0f) cl++;
                    }
                    if (cl >= 3) {
                        (void)units_call_airstrike(w, m, 1u, c->x, c->y);
                        break;
                    }
                }
            }
        }

        // Recon probe cadence when enemy has no contact under FOW
        if (w->fog_enabled && visible_blue_n == 0 && !w->ai_has_contact) {
            w->ai_recon_timer -= dt;
            if (w->ai_recon_timer <= 0.0f) {
                w->ai_recon_timer = 14.0f;
                int sent = 0;
                for (int fi = 0; fi < fac_cnt[1] && sent < 2; fi++) {
                    int id = fac_ids[1][fi];
                    const unit_t* ru = &w->units[id];
                    if (!ru->active || ru->state != UNIT_STATE_IDLE || ru->path_pending || ru->retreating) continue;
                    if (ru->kind != UNIT_DRONE && ru->kind != UNIT_SCOUT) continue;
                    int qx = m->w / 4, qy = m->h / 4;
                    int sx_span = (m->w > 2 * qx) ? (m->w - 2 * qx) : 1;
                    int sy_span = (m->h > 2 * qy) ? (m->h - 2 * qy) : 1;
                    int gx = qx + (int)(lcg_next(&w->fx_rng) % (uint32_t)sx_span);
                    int gy = qy + (int)(lcg_next(&w->fx_rng) % (uint32_t)sy_span);
                    int px = gx, py = gy;
                    if (astar_find_nearest_passable(m, gx, gy, 10, &px, &py)) {
                        uint16_t sid = (uint16_t)id;
                        order_group_to_tile(w, m, astar, q, &sid, 1, px, py, false, true);
                        sent++;
                    }
                }
            }
        }

        w->ai_attack_timer -= dt;
        if (w->ai_attack_timer <= 0.0f) {
            w->ai_attack_timer = 11.0f;
            if (fac_cnt[1] > 0 && (best_vis_blue >= 0 || w->ai_has_contact)) {
                uint16_t idle_red[MAX_UNITS];
                int idle_n = 0;
                for (int fi = 0; fi < fac_cnt[1]; fi++) {
                    int id = fac_ids[1][fi];
                    const unit_t* ru = &w->units[id];
                    if (!ru->active || ru->state != UNIT_STATE_IDLE || ru->garrison_bldg >= 0 || ru->retreating) continue;
                    if (ru->psych_state == PSYCH_PINNED || ru->target_id >= 0) continue;
                    if (ru->path_pending || ru->ammo == 0u) continue;
                    if (ru->kind == UNIT_SUPPLY || ru->kind == UNIT_MEDIC ||
                        ru->kind == UNIT_ARTILLERY || ru->kind == UNIT_HEAVY_ARTY || ru->kind == UNIT_DRONE) continue;
                    if (!unit_is_vehicle((unit_kind_t)ru->kind)) {
                        int rtx = (int)floorf(ru->x), rty = (int)floorf(ru->y);
                        if (map_get_terrain(m, rtx, rty) == TERRAIN_TRENCH) continue;
                    }
                    idle_red[idle_n++] = (uint16_t)id;
                }
                if (idle_n > 0) {
                    float tx_f = (best_vis_blue >= 0) ? w->units[best_vis_blue].x : w->ai_contact_x;
                    float ty_f = (best_vis_blue >= 0) ? w->units[best_vis_blue].y : w->ai_contact_y;
                    int want = (idle_n <= 2) ? idle_n : (idle_n * 65) / 100;
                    int wave_cap = (idle_n > 24) ? 28 : 16;
                    if (want > wave_cap) want = wave_cap;
                    uint16_t wave_ids[28];
                    int wave_n = 0;
                    bool used[MAX_UNITS];
                    memset(used, 0, sizeof(used));
                    for (int k = 0; k < want; k++) {
                        int best_idx = -1;
                        float best_d2 = 1e18f;
                        for (int j = 0; j < idle_n; j++) {
                            if (used[j]) continue;
                            const unit_t* ru = &w->units[idle_red[j]];
                            float dx = ru->x - tx_f;
                            float dy = ru->y - ty_f;
                            float d2 = dx * dx + dy * dy;
                            if (d2 < best_d2) {
                                best_d2 = d2;
                                best_idx = j;
                            }
                        }
                        if (best_idx < 0) break;
                        used[best_idx] = true;
                        wave_ids[wave_n++] = idle_red[best_idx];
                    }
                    if (wave_n > 0) {
                        order_group_to_tile(w, m, astar, q, wave_ids, wave_n,
                                            (int)floorf(tx_f), (int)floorf(ty_f), false, true);
                    }
                    if (best_vis_blue < 0) {
                        w->ai_has_contact = false; /* clear stale last-known position once probe sent */
                    }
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
            push_audio_event(w, u->x, u->y, AUDIO_EVT_FIRE, unit_weapon_kind((unit_kind_t)u->kind), 0u);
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
            kill_unit(w, NULL, q, i, -1, 1.0f, 0.2f);
        } else if (!unit_is_vehicle((unit_kind_t)u->kind)) {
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
