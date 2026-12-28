#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif

#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "atlas.h"
#include "astar.h"
#include "iso.h"
#include "map.h"
#include "osc_audio.h"
#include "render.h"
#include "units.h"

#define SOKOL_IMPL
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"
#include "sokol_time.h"

#define SOKOL_GL_IMPL
#include "util/sokol_gl.h"

typedef struct {
    map_t map;
    astar_ctx_t astar;
    path_queue_t queue;
    unit_world_t world;
    atlas_t atlas;
    render_state_t render;
    render_view_t view;
    osc_audio_t audio;

    uint64_t start_tick;
    uint64_t last_tick;
    double sim_accum;
    double fps_accum;
    int fps_frames;

    bool keys[512];
    bool shift_down;
    bool ctrl_down;
    bool mmb_down;
    bool lmb_down;
    bool rmb_down;
    float mouse_x, mouse_y;
    float mmb_last_x, mmb_last_y;
    terrain_t active_paint_terrain;
    int last_elev_tx, last_elev_ty;

    uint64_t last_click_tick;
    float last_click_x, last_click_y;
    int last_click_unit_id;

    int smoke_frames;
    int rendered_frames;
    bool smoke_march;
    bool smoke_freeze;
    bool smoke_nofow;
    bool smoke_airstrike;
    bool cli_no_audio;
    int slog_errors;
    double last_weather_sync_sec;
} app_state_t;

static app_state_t* g_app = NULL;
static int g_cli_smoke_frames = 0;
static bool g_cli_smoke_march = false;
static bool g_cli_smoke_freeze = false;
static bool g_cli_smoke_nofow = false;
static bool g_cli_smoke_airstrike = false;
static bool g_cli_no_audio = false;
static bool g_atexit_registered = false;
static volatile sig_atomic_t g_sig_quit = 0;

static void handle_term_signal(int sig) {
    (void)sig;
    g_sig_quit = 1;
}

static void atexit_audio_cleanup(void) {
    if (g_app) {
        osc_audio_shutdown(&g_app->audio);
    }
}

static void app_log_func(
    const char* tag, uint32_t log_level, uint32_t log_item_id,
    const char* message_or_null, uint32_t line_nr, const char* filename_or_null, void* user_data)
{
    if (log_level <= 1u && g_app) {
        g_app->slog_errors++;
    }
    slog_func(tag, log_level, log_item_id, message_or_null, line_nr, filename_or_null, user_data);
}

static iso_vec2_t screen_to_iso(float sx, float sy) {
    float vp_w = (float)sapp_width();
    float vp_h = (float)sapp_height();
    return (iso_vec2_t){
        .x = (sx - vp_w * 0.5f) / g_app->view.zoom + g_app->view.cam_x,
        .y = (sy - vp_h * 0.5f) / g_app->view.zoom + g_app->view.cam_y
    };
}

static iso_vec2_t world_to_screen_px(float wx, float wy) {
    float vp_w = (float)sapp_width();
    float vp_h = (float)sapp_height();
    iso_vec2_t iso = iso_world_to_screen_h(wx, wy, map_get_height_at(&g_app->map, wx, wy));
    return (iso_vec2_t){
        .x = (iso.x - g_app->view.cam_x) * g_app->view.zoom + vp_w * 0.5f,
        .y = (iso.y - g_app->view.cam_y) * g_app->view.zoom + vp_h * 0.5f
    };
}

static void reset_army(int count) {
    path_queue_init(&g_app->queue);
    units_spawn_demo_army(&g_app->world, &g_app->map, count, 1337u + (uint32_t)count);
    g_app->last_click_unit_id = -1;
    g_app->last_click_tick = 0u;
}

static void clear_selection(void) {
    for (int i = 0; i < MAX_UNITS; i++) {
        g_app->world.units[i].selected = false;
    }
}

static void pulse_selected_path_fade(unit_t* u) {
    if (u->state != UNIT_STATE_IDLE && u->path_fade < 0.85f) {
        u->path_fade = 0.85f;
    }
}

static sprite_id_t main_building_sprite_id(const building_t* b) {
    int st = building_damage_stage(b);
    if (st < 0) st = 0;
    if (st > 2) st = 2;
    switch ((building_kind_t)b->kind) {
        case BLDG_HOUSE:        return (sprite_id_t)(SPR_BLDG_HOUSE0_OK + ((int)(b->variant % 3u)) * 3 + st);
        case BLDG_COTTAGE:      return (sprite_id_t)(SPR_BLDG_COTTAGE_OK + st);
        case BLDG_BUNKER:       return (sprite_id_t)(SPR_BLDG_BUNKER_OK + st);
        case BLDG_CANTEEN:      return (sprite_id_t)(SPR_BLDG_CANTEEN_OK + st);
        case BLDG_WAREHOUSE:    return (sprite_id_t)(SPR_BLDG_WAREHOUSE_OK + st);
        case BLDG_CHURCH:       return (sprite_id_t)(SPR_BLDG_CHURCH_OK + st);
        case BLDG_FACTORY:      return (sprite_id_t)(SPR_BLDG_FACTORY_OK + st);
        case BLDG_BARN:         return (sprite_id_t)(SPR_BLDG_BARN_OK + st);
        case BLDG_CORNER_BLOCK: return (sprite_id_t)(((b->variant & 1u) ? SPR_BLDG_CORNER1_OK : SPR_BLDG_CORNER0_OK) + st);
    }
    return SPR_BLDG_HOUSE0_OK;
}

static int pick_building_at_screen(float sx, float sy) {
    iso_vec2_t iso = screen_to_iso(sx, sy);

    // 1. Exact sprite bounding-box hit test (front-most depth wins; respects actual bunker vs house height!)
    int best_bid = -1;
    float best_depth = -1e30f;
    for (int b = 0; b < g_app->map.building_count; b++) {
        const building_t* bl = &g_app->map.buildings[b];
        if (!bl->active) continue;
        if (g_app->world.fog_enabled &&
            units_tile_fog(&g_app->world, 0u, bl->tx, bl->ty) == FOG_UNEXPLORED) continue;
        float cx = (float)bl->tx + (float)bl->w * 0.5f;
        float cy = (float)bl->ty + (float)bl->h * 0.5f;
        iso_vec2_t p = iso_world_to_screen_h(cx, cy, (float)map_get_height(&g_app->map, bl->tx, bl->ty));
        const sprite_rect_t* sr = &g_app->atlas.rects[main_building_sprite_id(bl)];
        float x0 = p.x - sr->pivot_x;
        float y0 = p.y - sr->pivot_y;
        float x1 = x0 + sr->w;
        float y1 = y0 + sr->h;
        if (iso.x >= x0 && iso.x <= x1 && iso.y >= y0 && iso.y <= y1) {
            float d = iso_depth_key(cx, cy);
            if (d > best_depth) {
                best_depth = d;
                best_bid = b;
            }
        }
    }
    if (best_bid >= 0) return best_bid;

    // 2. Fallback: elevated ground footprint tile check
    iso_vec2_t wp = { 0 };
    (void)map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp);
    int tx = (int)floorf(wp.x);
    int ty = (int)floorf(wp.y);
    if (map_in_bounds(&g_app->map, tx, ty)) {
        int bid = (int)g_app->map.bldg_at[ty * g_app->map.w + tx];
        if (bid >= 0 && bid < g_app->map.building_count && g_app->map.buildings[bid].active &&
            (!g_app->world.fog_enabled || units_tile_fog(&g_app->world, 0u, tx, ty) != FOG_UNEXPLORED)) {
            return bid;
        }
    }
    return -1;
}

static int pick_friendly_unit(float sx, float sy) {
    int best_id = -1;
    float best_depth = -1e30f;

    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &g_app->world.units[i];
        if (!u->active || u->faction != 0u || u->garrison_bldg >= 0) continue;
        iso_vec2_t sp = world_to_screen_px(u->x, u->y);
        bool is_air = unit_is_air((unit_kind_t)u->kind);
        float base_r = (u->kind == UNIT_HEAVY_TANK || u->kind == UNIT_HEAVY_ARTY) ? 18.0f
                     : (unit_is_vehicle((unit_kind_t)u->kind) ? 14.0f : (is_air ? 10.0f : 6.0f));
        float hit_r = base_r * g_app->view.zoom * 0.7f;
        if (hit_r < 12.0f) hit_r = 12.0f;
        float y_off = is_air ? 18.0f : 3.0f;
        float dx = sx - sp.x;
        float dy = sy - (sp.y - y_off * g_app->view.zoom);
        if (dx * dx + dy * dy <= hit_r * hit_r) {
            float d = iso_depth_key(u->x, u->y) + (is_air ? 5000.0f : 0.0f);
            if (d > best_depth) {
                best_depth = d;
                best_id = i;
            }
        }
    }
    return best_id;
}

static void select_same_visible_kind(uint8_t kind, bool additive) {
    if (!additive) clear_selection();
    float vp_w = (float)sapp_width();
    float vp_h = (float)sapp_height();
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &g_app->world.units[i];
        if (!u->active || u->faction != 0u || u->garrison_bldg >= 0 || u->kind != kind) continue;
        iso_vec2_t sp = world_to_screen_px(u->x, u->y);
        if (sp.x >= 0.0f && sp.x <= vp_w && sp.y >= 0.0f && sp.y <= vp_h) {
            u->selected = true;
            pulse_selected_path_fade(u);
        }
    }
}

static void handle_lmb_click(float sx, float sy, bool additive) {
    uint64_t now = stm_now();
    int hit_id = pick_friendly_unit(sx, sy);

    if (hit_id < 0) {
        int bid = pick_building_at_screen(sx, sy);
        if (bid >= 0) {
            const building_t* b = &g_app->map.buildings[bid];
            if (b->active && b->occupant_count > 0u && b->occupant_faction == 0u) {
                if (!additive) clear_selection();
                for (int i = 0; i < MAX_UNITS; i++) {
                    unit_t* u = &g_app->world.units[i];
                    if (u->active && u->faction == 0u && u->garrison_bldg == (int8_t)bid) {
                        u->selected = true;
                    }
                }
                g_app->last_click_unit_id = -1;
                g_app->last_click_tick = 0u;
                return;
            }
        }
    }

    double dt_click = (g_app->last_click_tick != 0u) ? stm_sec(stm_diff(now, g_app->last_click_tick)) : 99.0;
    float cdx = sx - g_app->last_click_x;
    float cdy = sy - g_app->last_click_y;
    bool is_dbl = (hit_id >= 0 && g_app->last_click_unit_id >= 0 &&
                   g_app->world.units[g_app->last_click_unit_id].active &&
                   dt_click <= 0.35 && (cdx * cdx + cdy * cdy) <= 100.0f &&
                   g_app->world.units[hit_id].kind == g_app->world.units[g_app->last_click_unit_id].kind);

    if (is_dbl) {
        select_same_visible_kind(g_app->world.units[hit_id].kind, additive);
        g_app->last_click_unit_id = -1;
        g_app->last_click_tick = 0u;
    } else {
        if (!additive) clear_selection();
        if (hit_id >= 0) {
            g_app->world.units[hit_id].selected = true;
            pulse_selected_path_fade(&g_app->world.units[hit_id]);
        }
        g_app->last_click_unit_id = hit_id;
        g_app->last_click_tick = now;
        g_app->last_click_x = sx;
        g_app->last_click_y = sy;
    }
}

static void select_box(float x0, float y0, float x1, float y1, bool additive) {
    if (!additive) clear_selection();
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }

    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &g_app->world.units[i];
        if (!u->active || u->faction != 0u || u->garrison_bldg >= 0) continue;
        iso_vec2_t sp = world_to_screen_px(u->x, u->y);
        bool hit = (sp.x >= x0 && sp.x <= x1 && sp.y >= y0 && sp.y <= y1);
        if (!hit && unit_is_air((unit_kind_t)u->kind)) {
            float ay = sp.y - 18.0f * g_app->view.zoom;
            hit = (sp.x >= x0 && sp.x <= x1 && ay >= y0 && ay <= y1);
        }
        if (hit) {
            u->selected = true;
            pulse_selected_path_fade(u);
        }
    }
    g_app->last_click_unit_id = -1;
}

static void paint_at_screen(float sx, float sy, terrain_t t) {
    iso_vec2_t iso = screen_to_iso(sx, sy);
    iso_vec2_t wpos = { 0 };
    if (!map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wpos)) return;
    int tx = (int)floorf(wpos.x);
    int ty = (int)floorf(wpos.y);
    if (map_in_bounds(&g_app->map, tx, ty)) {
        map_set_terrain(&g_app->map, tx, ty, t);
    }
}

static void paint_elev_at_screen(float sx, float sy, int delta) {
    iso_vec2_t iso = screen_to_iso(sx, sy);
    iso_vec2_t wpos = { 0 };
    if (!map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wpos)) return;
    int tx = (int)floorf(wpos.x);
    int ty = (int)floorf(wpos.y);
    if (!map_in_bounds(&g_app->map, tx, ty)) return;
    if (tx == g_app->last_elev_tx && ty == g_app->last_elev_ty) return;
    g_app->last_elev_tx = tx;
    g_app->last_elev_ty = ty;
    int cur = (int)map_get_height(&g_app->map, tx, ty);
    int nxt = cur + delta;
    if (nxt < 0) nxt = 0;
    if (nxt > (int)MAP_MAX_HEIGHT) nxt = (int)MAP_MAX_HEIGHT;
    map_set_height(&g_app->map, tx, ty, (uint8_t)nxt);
}

static void init(void) {
    g_app = (app_state_t*)calloc(1, sizeof(app_state_t));
    if (!g_app) {
        fprintf(stderr, "iso-sokol: out of memory allocating app_state_t\n");
        sapp_request_quit();
        return;
    }
    g_app->smoke_frames = g_cli_smoke_frames;
    g_app->smoke_march = g_cli_smoke_march;
    g_app->smoke_freeze = g_cli_smoke_freeze;
    g_app->smoke_nofow = g_cli_smoke_nofow;
    g_app->smoke_airstrike = g_cli_smoke_airstrike;
    g_app->cli_no_audio = g_cli_no_audio;
    g_app->last_click_unit_id = -1;
    g_app->last_weather_sync_sec = -10.0;
    g_app->last_elev_tx = -1;
    g_app->last_elev_ty = -1;

    if (!g_atexit_registered) {
        atexit(atexit_audio_cleanup);
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = handle_term_signal;
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
        g_atexit_registered = true;
    }

    stm_setup();
    g_app->start_tick = stm_now();
    sg_setup(&(sg_desc){
        .environment = sglue_environment(),
        .logger.func = app_log_func
    });

    uint16_t osc_port = (uint16_t)ISO_OSC_DEFAULT_PORT;
    const char* env_port = getenv("ISO_SOKOL_OSC_PORT");
    if (env_port && atoi(env_port) > 0 && atoi(env_port) <= 65535) {
        osc_port = (uint16_t)atoi(env_port);
    }
    bool audio_on = !g_app->cli_no_audio && (g_app->smoke_frames <= 0);
    osc_audio_init(&g_app->audio, "127.0.0.1", osc_port, audio_on);
    if (audio_on) {
        (void)osc_audio_launch_sc(&g_app->audio, "audio/iso_sokol_audio.scd");
    }

    map_generate_demo(&g_app->map, 128, 128, 42u);
    astar_ctx_init(&g_app->astar);
    path_queue_init(&g_app->queue);
    units_spawn_demo_army(&g_app->world, &g_app->map, 300, 1337u);
    if (g_app->smoke_freeze) {
        g_app->world.weather.auto_weather = false;
        g_app->world.weather.auto_temp = false;
        g_app->world.weather.manual_temp_step = 3u;
        g_app->world.weather.kind = (uint8_t)WEATHER_STORM;
        g_app->map.temperature_c = -12.0f;
        g_app->map.freeze_level = 1.0f;
        g_app->map.generation++;
    }
    if (g_app->smoke_nofow) {
        g_app->world.fog_enabled = false;
    }
    if (g_app->smoke_airstrike) {
        g_app->world.fog_enabled = false;
        (void)units_call_airstrike(&g_app->world, &g_app->map, 0u, 62.5f, 64.5f);
    }
    atlas_generate(&g_app->atlas);
    render_init(&g_app->render, &g_app->atlas);

    // Frame central bridge, west vanguard, and red east defensive line with shooting ranges
    iso_vec2_t focus = iso_world_to_screen_h(58.0f, 64.0f, map_get_height_at(&g_app->map, 58.0f, 64.0f));
    g_app->view = (render_view_t){
        .cam_x = focus.x,
        .cam_y = focus.y,
        .zoom = 1.85f,
        .path_mode = 0,          /* FADE default */
        .show_enemy_ranges = true,
        .show_grid = false,
        .show_hud = true,
        .paused = false,
        .audio_enabled = (g_app->audio.enabled && g_app->audio.sock_fd >= 0),
        .brush_mode = 0,
        .sim_speed = 0.66f
    };

    // Select a mixed starter vanguard near the central bridge
    int pre_sel = 0;
    for (int i = 0; i < MAX_UNITS && pre_sel < 10; i++) {
        unit_t* u = &g_app->world.units[i];
        if (u->active && u->faction == 0u && fabsf(u->y - 64.0f) < 12.0f) {
            u->selected = true;
            pre_sel++;
        }
    }

    if (g_app->smoke_march) {
        units_order_all_cross_map(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);
    }

    g_app->last_tick = stm_now();
}

static void frame(void) {
    if (!g_app) return;
    if (g_sig_quit) {
        sapp_request_quit();
        return;
    }

    double frame_sec = stm_sec(stm_laptime(&g_app->last_tick));
    if (frame_sec > 0.1) frame_sec = 0.1;
    if (frame_sec < 0.0) frame_sec = 0.0;

    g_app->fps_accum += frame_sec;
    g_app->fps_frames++;
    if (g_app->fps_accum >= 0.25) {
        g_app->view.fps = (float)((double)g_app->fps_frames / g_app->fps_accum);
        g_app->view.frame_ms = (float)((g_app->fps_accum / (double)g_app->fps_frames) * 1000.0);
        g_app->fps_accum = 0.0;
        g_app->fps_frames = 0;
    }

    float pan_speed = (420.0f / g_app->view.zoom) * (float)frame_sec;
    if (g_app->keys[SAPP_KEYCODE_W] || g_app->keys[SAPP_KEYCODE_UP])    g_app->view.cam_y -= pan_speed;
    if (g_app->keys[SAPP_KEYCODE_S] || g_app->keys[SAPP_KEYCODE_DOWN])  g_app->view.cam_y += pan_speed;
    if (g_app->keys[SAPP_KEYCODE_A] || g_app->keys[SAPP_KEYCODE_LEFT])  g_app->view.cam_x -= pan_speed;
    if (g_app->keys[SAPP_KEYCODE_D] || g_app->keys[SAPP_KEYCODE_RIGHT]) g_app->view.cam_x += pan_speed;

    if (!g_app->view.paused) {
        double scaled_dt = frame_sec * (double)g_app->view.sim_speed;
        g_app->sim_accum += scaled_dt;
        if (g_app->sim_accum > 0.1) g_app->sim_accum = 0.1;
        int substeps = 0;
        while (g_app->sim_accum >= (double)UNIT_FIXED_DT && substeps < 4) {
            units_tick(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue, UNIT_FIXED_DT);
            g_app->sim_accum -= (double)UNIT_FIXED_DT;
            substeps++;
        }
        g_app->view.anim_time += (float)scaled_dt;
    }

    // Drain & spatialize SuperCollider OSC audio events once per frame
    double now_sec = stm_sec(stm_since(g_app->start_tick));
    osc_audio_emit_events(
        &g_app->audio, &g_app->world,
        g_app->view.cam_x, g_app->view.cam_y, g_app->view.zoom,
        (float)sapp_width(), (float)sapp_height(), now_sec);

    if (g_app->audio.enabled) {
        int wk = (int)g_app->world.weather.kind;
        if (wk != g_app->audio.last_weather_sent_kind ||
            (now_sec - g_app->last_weather_sync_sec) >= 2.0) {
            float inten = (wk == WEATHER_CLEAR) ? 0.18f
                        : ((wk == WEATHER_FOG) ? 0.35f
                        : ((wk == WEATHER_RAIN) ? 0.65f : 1.0f));
            osc_audio_send_weather(&g_app->audio, wk, inten, 0);
            g_app->last_weather_sync_sec = now_sec;
        }
    }

    render_frame(&g_app->render, &g_app->map, &g_app->world, &g_app->queue, &g_app->atlas, &g_app->view);

    g_app->rendered_frames++;
    if (g_app->smoke_frames > 0 && g_app->rendered_frames >= g_app->smoke_frames) {
        printf("SMOKE OK frames=%d units=%d shots=%llu kia=%llu decals=%d fx=%d vis_tiles=%d avg_astar_us=%.1f wth=%s temp=%.0fC freeze=%.2f slog_errors=%d\n",
            g_app->rendered_frames, g_app->world.active_count,
            (unsigned long long)g_app->world.total_shots_fired,
            (unsigned long long)g_app->world.total_casualties,
            g_app->world.decal_count, g_app->world.particle_count,
            g_app->view.visible_tiles, g_app->world.avg_astar_us,
            units_weather_name(&g_app->world, &g_app->map),
            g_app->map.temperature_c, g_app->map.freeze_level, g_app->slog_errors);
        fflush(stdout);
        sapp_request_quit();
    }
}

static void event(const sapp_event* ev) {
    if (!g_app) return;

    g_app->shift_down = (ev->modifiers & SAPP_MODIFIER_SHIFT) != 0u;
    g_app->ctrl_down  = (ev->modifiers & SAPP_MODIFIER_CTRL) != 0u;

    switch (ev->type) {
        case SAPP_EVENTTYPE_UNFOCUSED:
            memset(g_app->keys, 0, sizeof(g_app->keys));
            g_app->mmb_down = false;
            g_app->lmb_down = false;
            g_app->rmb_down = false;
            g_app->view.drag_active = false;
            break;

        case SAPP_EVENTTYPE_KEY_DOWN: {
            if (g_app->ctrl_down && ev->key_code == SAPP_KEYCODE_A) {
                for (int i = 0; i < MAX_UNITS; i++) {
                    unit_t* u = &g_app->world.units[i];
                    if (u->active && u->faction == 0u) {
                        u->selected = true;
                        pulse_selected_path_fade(u);
                    }
                }
                break;
            }

            int kc = (int)ev->key_code;
            if (kc >= 0 && kc < 512) g_app->keys[kc] = true;
            if (ev->key_repeat) break;

            switch (ev->key_code) {
                case SAPP_KEYCODE_1: reset_army(100); break;
                case SAPP_KEYCODE_2: reset_army(300); break;
                case SAPP_KEYCODE_3: reset_army(600); break;
                case SAPP_KEYCODE_4: reset_army(1000); break;
                case SAPP_KEYCODE_T:
                    units_order_all_cross_map(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);
                    break;
                case SAPP_KEYCODE_F:
                    units_debug_fire_selected(&g_app->world);
                    break;
                case SAPP_KEYCODE_X:
                    units_debug_wound_selected(&g_app->world, &g_app->queue, 42.0f);
                    break;
                case SAPP_KEYCODE_C:
                    units_debug_suppress_selected(&g_app->world, -35.0f);
                    break;
                case SAPP_KEYCODE_V:
                    units_debug_drain_supply_selected(&g_app->world);
                    break;
                case SAPP_KEYCODE_B:
                    g_app->view.brush_mode = (g_app->view.brush_mode == 1) ? 0 : 1;
                    break;
                case SAPP_KEYCODE_R:
                    g_app->view.brush_mode = (g_app->view.brush_mode == 2) ? 0 : 2;
                    break;
                case SAPP_KEYCODE_M:
                    g_app->view.brush_mode = (g_app->view.brush_mode == 3) ? 0 : 3;
                    break;
                case SAPP_KEYCODE_L:
                    g_app->view.brush_mode = (g_app->view.brush_mode == 4) ? 0 : 4;
                    break;
                case SAPP_KEYCODE_N:
                    g_app->view.brush_mode = (g_app->view.brush_mode == 5) ? 0 : 5;
                    break;
                case SAPP_KEYCODE_Y:
                    g_app->view.brush_mode = (g_app->view.brush_mode == 6) ? 0 : 6;
                    break;
                case SAPP_KEYCODE_O:
                    units_cycle_weather(&g_app->world);
                    break;
                case SAPP_KEYCODE_Z:
                    units_cycle_temperature(&g_app->world, &g_app->map);
                    break;
                case SAPP_KEYCODE_K:
                    units_eject_garrison_selected(&g_app->world, &g_app->map);
                    break;
                case SAPP_KEYCODE_I:
                    g_app->world.fog_enabled = !g_app->world.fog_enabled;
                    if (g_app->world.fog_enabled) {
                        units_update_fog(&g_app->world, &g_app->map);
                    }
                    break;
                case SAPP_KEYCODE_J: {
                    iso_vec2_t iso = screen_to_iso(g_app->mouse_x, g_app->mouse_y);
                    iso_vec2_t wp = { 0 };
                    if (map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp)) {
                        (void)units_call_airstrike(&g_app->world, &g_app->map, 0u, wp.x, wp.y);
                    }
                    break;
                }
                case SAPP_KEYCODE_E:
                    g_app->view.show_enemy_ranges = !g_app->view.show_enemy_ranges;
                    break;
                case SAPP_KEYCODE_P:
                    g_app->view.path_mode = (g_app->view.path_mode + 1) % 3;
                    break;
                case SAPP_KEYCODE_U: {
                    bool want = !g_app->audio.enabled;
                    osc_audio_set_enabled(&g_app->audio, want);
                    if (g_app->audio.enabled && !g_app->cli_no_audio && g_app->smoke_frames <= 0) {
                        (void)osc_audio_launch_sc(&g_app->audio, "audio/iso_sokol_audio.scd");
                    }
                    g_app->last_weather_sync_sec = -10.0;
                    g_app->view.audio_enabled = (g_app->audio.enabled && g_app->audio.sock_fd >= 0);
                    break;
                }
                case SAPP_KEYCODE_G:
                    g_app->view.show_grid = !g_app->view.show_grid;
                    break;
                case SAPP_KEYCODE_H:
                    g_app->view.show_hud = !g_app->view.show_hud;
                    break;
                case SAPP_KEYCODE_SPACE:
                    g_app->view.paused = !g_app->view.paused;
                    break;
                case SAPP_KEYCODE_LEFT_BRACKET:
                    g_app->view.sim_speed -= 0.10f;
                    if (g_app->view.sim_speed < 0.25f) g_app->view.sim_speed = 0.25f;
                    break;
                case SAPP_KEYCODE_RIGHT_BRACKET:
                    g_app->view.sim_speed += 0.10f;
                    if (g_app->view.sim_speed > 2.00f) g_app->view.sim_speed = 2.00f;
                    break;
                case SAPP_KEYCODE_0:
                    g_app->view.sim_speed = 0.66f;
                    break;
                case SAPP_KEYCODE_Q:
                    sapp_request_quit();
                    break;
                case SAPP_KEYCODE_ESCAPE:
                    if (g_app->view.brush_mode != 0) g_app->view.brush_mode = 0;
                    else sapp_request_quit();
                    break;
                default: break;
            }
            break;
        }
        case SAPP_EVENTTYPE_KEY_UP: {
            int kc = (int)ev->key_code;
            if (kc >= 0 && kc < 512) g_app->keys[kc] = false;
            break;
        }
        case SAPP_EVENTTYPE_MOUSE_DOWN: {
            g_app->mouse_x = ev->mouse_x;
            g_app->mouse_y = ev->mouse_y;
            if (ev->mouse_button == SAPP_MOUSEBUTTON_MIDDLE) {
                g_app->mmb_down = true;
                g_app->mmb_last_x = ev->mouse_x;
                g_app->mmb_last_y = ev->mouse_y;
            } else if (ev->mouse_button == SAPP_MOUSEBUTTON_LEFT) {
                g_app->lmb_down = true;
                g_app->last_elev_tx = -1;
                g_app->last_elev_ty = -1;
                if (g_app->view.brush_mode == 6) {
                    paint_elev_at_screen(ev->mouse_x, ev->mouse_y, +1);
                } else if (g_app->view.brush_mode != 0) {
                    iso_vec2_t iso = screen_to_iso(ev->mouse_x, ev->mouse_y);
                    iso_vec2_t wp = { 0 };
                    (void)map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp);
                    int tx = (int)floorf(wp.x), ty = (int)floorf(wp.y);
                    if (g_app->view.brush_mode == 1) {
                        g_app->active_paint_terrain = (map_get_terrain(&g_app->map, tx, ty) == TERRAIN_ROCK)
                            ? TERRAIN_GRASS : TERRAIN_ROCK;
                    } else if (g_app->view.brush_mode == 2) {
                        g_app->active_paint_terrain = TERRAIN_ROAD;
                    } else if (g_app->view.brush_mode == 3) {
                        g_app->active_paint_terrain = TERRAIN_MUD;
                    } else if (g_app->view.brush_mode == 4) {
                        g_app->active_paint_terrain = TERRAIN_FOREST;
                    } else {
                        g_app->active_paint_terrain = TERRAIN_TRENCH;
                    }
                    paint_at_screen(ev->mouse_x, ev->mouse_y, g_app->active_paint_terrain);
                } else {
                    g_app->view.drag_active = true;
                    g_app->view.drag_x0 = ev->mouse_x;
                    g_app->view.drag_y0 = ev->mouse_y;
                    g_app->view.drag_x1 = ev->mouse_x;
                    g_app->view.drag_y1 = ev->mouse_y;
                }
            } else if (ev->mouse_button == SAPP_MOUSEBUTTON_RIGHT) {
                g_app->rmb_down = true;
                g_app->last_elev_tx = -1;
                g_app->last_elev_ty = -1;
                if (g_app->view.brush_mode == 6) {
                    paint_elev_at_screen(ev->mouse_x, ev->mouse_y, -1);
                } else if (g_app->view.brush_mode != 0) {
                    paint_at_screen(ev->mouse_x, ev->mouse_y, TERRAIN_GRASS);
                } else {
                    int bid = pick_building_at_screen(ev->mouse_x, ev->mouse_y);
                    if (bid >= 0) {
                        units_order_building_interact(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue, bid);
                    } else {
                        iso_vec2_t iso = screen_to_iso(ev->mouse_x, ev->mouse_y);
                        iso_vec2_t wp = { 0 };
                        (void)map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp);
                        int tx = (int)floorf(wp.x);
                        int ty = (int)floorf(wp.y);
                        units_order_move(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue, tx, ty);
                    }
                }
            }
            break;
        }
        case SAPP_EVENTTYPE_MOUSE_UP: {
            g_app->mouse_x = ev->mouse_x;
            g_app->mouse_y = ev->mouse_y;
            if (ev->mouse_button == SAPP_MOUSEBUTTON_MIDDLE) {
                g_app->mmb_down = false;
            } else if (ev->mouse_button == SAPP_MOUSEBUTTON_LEFT) {
                g_app->lmb_down = false;
                if (g_app->view.drag_active) {
                    g_app->view.drag_active = false;
                    float dx = fabsf(ev->mouse_x - g_app->view.drag_x0);
                    float dy = fabsf(ev->mouse_y - g_app->view.drag_y0);
                    if (dx < 6.0f && dy < 6.0f) {
                        handle_lmb_click(ev->mouse_x, ev->mouse_y, g_app->shift_down);
                    } else {
                        select_box(g_app->view.drag_x0, g_app->view.drag_y0, ev->mouse_x, ev->mouse_y, g_app->shift_down);
                    }
                }
            } else if (ev->mouse_button == SAPP_MOUSEBUTTON_RIGHT) {
                g_app->rmb_down = false;
            }
            break;
        }
        case SAPP_EVENTTYPE_MOUSE_MOVE: {
            g_app->mouse_x = ev->mouse_x;
            g_app->mouse_y = ev->mouse_y;
            if (g_app->mmb_down) {
                float dx = ev->mouse_x - g_app->mmb_last_x;
                float dy = ev->mouse_y - g_app->mmb_last_y;
                g_app->view.cam_x -= dx / g_app->view.zoom;
                g_app->view.cam_y -= dy / g_app->view.zoom;
                g_app->mmb_last_x = ev->mouse_x;
                g_app->mmb_last_y = ev->mouse_y;
            }
            if (g_app->lmb_down) {
                if (g_app->view.brush_mode == 6) {
                    paint_elev_at_screen(ev->mouse_x, ev->mouse_y, +1);
                } else if (g_app->view.brush_mode != 0) {
                    paint_at_screen(ev->mouse_x, ev->mouse_y, g_app->active_paint_terrain);
                } else if (g_app->view.drag_active) {
                    g_app->view.drag_x1 = ev->mouse_x;
                    g_app->view.drag_y1 = ev->mouse_y;
                }
            }
            if (g_app->rmb_down && g_app->view.brush_mode != 0) {
                if (g_app->view.brush_mode == 6) {
                    paint_elev_at_screen(ev->mouse_x, ev->mouse_y, -1);
                } else {
                    paint_at_screen(ev->mouse_x, ev->mouse_y, TERRAIN_GRASS);
                }
            }
            break;
        }
        case SAPP_EVENTTYPE_MOUSE_SCROLL: {
            iso_vec2_t before = screen_to_iso(ev->mouse_x, ev->mouse_y);
            float factor = (ev->scroll_y > 0.0f) ? 1.15f : (1.0f / 1.15f);
            float nz = g_app->view.zoom * factor;
            if (nz < 1.0f) nz = 1.0f;
            if (nz > 4.0f) nz = 4.0f;
            g_app->view.zoom = nz;
            iso_vec2_t after = screen_to_iso(ev->mouse_x, ev->mouse_y);
            g_app->view.cam_x += (before.x - after.x);
            g_app->view.cam_y += (before.y - after.y);
            break;
        }
        default: break;
    }
}

static void cleanup(void) {
    int err_exit = 0;
    if (g_app) {
        err_exit = g_app->slog_errors;
        osc_audio_shutdown(&g_app->audio);
        render_shutdown(&g_app->render);
        free(g_app);
        g_app = NULL;
    }
    sg_shutdown();
    if (g_cli_smoke_frames > 0 && err_exit > 0) {
        exit(1);
    }
}

sapp_desc sokol_main(int argc, char* argv[]) {
    for (int i = 1; i < argc; i++) {
        if (strncmp(argv[i], "--smoke-frames=", 15) == 0) {
            g_cli_smoke_frames = atoi(argv[i] + 15);
        } else if (strcmp(argv[i], "--smoke-march") == 0) {
            g_cli_smoke_march = true;
        } else if (strcmp(argv[i], "--smoke-freeze") == 0) {
            g_cli_smoke_freeze = true;
        } else if (strcmp(argv[i], "--smoke-nofow") == 0) {
            g_cli_smoke_nofow = true;
        } else if (strcmp(argv[i], "--smoke-airstrike") == 0) {
            g_cli_smoke_airstrike = true;
        } else if (strcmp(argv[i], "--no-audio") == 0) {
            g_cli_no_audio = true;
        }
    }

    sapp_desc desc = {
        .init_cb = init,
        .frame_cb = frame,
        .cleanup_cb = cleanup,
        .event_cb = event,
        .width = 1280,
        .height = 720,
        .window_title = "iso-sokol — C&C Tiny Tactical Engine",
        .icon.sokol_default = true,
        .logger.func = app_log_func
    };
#ifdef SOKOL_GLES3
    desc.gl.major_version = 3;
    desc.gl.minor_version = 0;
#endif
    return desc;
}
