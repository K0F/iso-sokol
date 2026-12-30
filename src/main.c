#ifndef _WIN32
#ifndef _GNU_SOURCE
#define _GNU_SOURCE 1
#endif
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
#include "campaign.h"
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
    campaign_t campaign;
    char save_path[512];

    app_screen_t screen;
    game_mode_t game_mode;
    int pending_mission;
    iso_vec2_t menu_cam_base;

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
    bool cli_smoke_campaign;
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
static bool g_cli_smoke_campaign = false;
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

static void set_screen(app_screen_t scr) {
    g_app->screen = scr;
    g_app->view.screen = (int)scr;
    g_app->view.game_mode = (int)g_app->game_mode;
    g_app->view.pending_mission = g_app->pending_mission;
    g_app->view.campaign = &g_app->campaign;
    g_app->view.menu_cursor = 0;
    g_app->view.drag_active = false;
    g_app->view.paused = (scr == SCREEN_PAUSED);
    g_app->lmb_down = false;
    g_app->rmb_down = false;
}

static void clear_selection(void);

static void set_hq_selected(bool on) {
    g_app->view.hq_selected = on;
    if (on) clear_selection();
}

static int ui_first_enabled(void) {
    for (int i = 0; i < g_app->view.ui_button_count; i++) {
        if (g_app->view.ui_buttons[i].enabled) return i;
    }
    return -1;
}

static int ui_active_cursor_index(void) {
    int cur = g_app->view.menu_cursor;
    if (cur >= 0 && cur < g_app->view.ui_button_count && g_app->view.ui_buttons[cur].enabled) {
        return cur;
    }
    return ui_first_enabled();
}

static int ui_move_cursor(int dir) {
    int n = g_app->view.ui_button_count;
    if (n <= 0) return -1;
    int cur = g_app->view.menu_cursor;
    if (cur < 0 || cur >= n || !g_app->view.ui_buttons[cur].enabled) {
        return ui_first_enabled();
    }
    for (int step = 1; step <= n; step++) {
        int idx = cur + dir * step;
        while (idx < 0) idx += n;
        while (idx >= n) idx -= n;
        if (g_app->view.ui_buttons[idx].enabled) return idx;
    }
    return cur;
}

static void setup_scenic_world(void) {
    map_generate_demo(&g_app->map, 128, 128, 42u);
    astar_ctx_init(&g_app->astar);
    reset_army(300);
    iso_vec2_t focus = iso_world_to_screen_h(64.0f, 64.0f,
                                              map_get_height_at(&g_app->map, 64.0f, 64.0f));
    g_app->view.cam_x = focus.x;
    g_app->view.cam_y = focus.y;
    g_app->view.zoom = 1.55f;
    g_app->view.campaign = &g_app->campaign;
    g_app->view.hq_selected = false;
    g_app->view.brush_mode = 0;
    g_app->game_mode = GAME_MODE_SANDBOX;
    g_app->menu_cam_base = focus;
    g_app->sim_accum = 0.0;
}

static void start_sandbox(void) {
    setup_scenic_world();
    iso_vec2_t focus = iso_world_to_screen_h(58.0f, 64.0f,
                                              map_get_height_at(&g_app->map, 58.0f, 64.0f));
    g_app->view.cam_x = focus.x;
    g_app->view.cam_y = focus.y;
    g_app->view.zoom = 1.85f;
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
    set_screen(SCREEN_PLAYING);
}

static void launch_campaign_mission(int idx) {
    if (idx < 0) idx = 0;
    if (idx >= CAMPAIGN_MISSION_COUNT) idx = CAMPAIGN_MISSION_COUNT - 1;
    campaign_start_mission(&g_app->campaign, idx, &g_app->map, &g_app->world,
                           &g_app->astar, &g_app->queue);
    float fx = (float)g_app->map.w * 0.5f;
    float fy = (float)g_app->map.h * 0.5f;
    const faction_econ_t* pe = &g_app->campaign.econ[0];
    if (pe->hq_bldg_id >= 0 && pe->hq_bldg_id < g_app->map.building_count &&
        g_app->map.buildings[pe->hq_bldg_id].active) {
        const building_t* hq = &g_app->map.buildings[pe->hq_bldg_id];
        fx = (float)hq->tx + (float)hq->w * 0.5f;
        fy = (float)hq->ty + (float)hq->h * 0.5f;
        float rx = (float)pe->rally_tx + 0.5f - fx;
        float ry = (float)pe->rally_ty + 0.5f - fy;
        float rlen = hypotf(rx, ry);
        if (rlen > 0.5f) {
            float nudge = (rlen < 8.0f) ? rlen : 8.0f;
            fx += (rx / rlen) * nudge;
            fy += (ry / rlen) * nudge;
        }
        if (fx < 2.0f) fx = 2.0f;
        if (fy < 2.0f) fy = 2.0f;
        if (fx > (float)g_app->map.w - 2.0f) fx = (float)g_app->map.w - 2.0f;
        if (fy > (float)g_app->map.h - 2.0f) fy = (float)g_app->map.h - 2.0f;
    }
    iso_vec2_t focus = iso_world_to_screen_h(fx, fy, map_get_height_at(&g_app->map, fx, fy));
    g_app->view.cam_x = focus.x;
    g_app->view.cam_y = focus.y;
    g_app->view.zoom = 1.65f;
    g_app->view.campaign = &g_app->campaign;
    g_app->view.hq_selected = false;
    g_app->view.brush_mode = 0;
    g_app->game_mode = GAME_MODE_CAMPAIGN;
    g_app->sim_accum = 0.0;
    g_app->last_click_unit_id = -1;
    g_app->last_click_tick = 0u;
    if (g_app->smoke_nofow) {
        g_app->world.fog_enabled = false;
        units_update_fog(&g_app->world, &g_app->map);
    }
    set_screen(SCREEN_PLAYING);
}

static void handle_ui_action(int action) {
    campaign_t* c = &g_app->campaign;
    switch ((ui_action_t)action) {
        case UI_ACT_CONTINUE: {
            int m = c->current_mission;
            if (m < 0) m = 0;
            if (m >= CAMPAIGN_MISSION_COUNT) m = CAMPAIGN_MISSION_COUNT - 1;
            g_app->pending_mission = m;
            set_screen(SCREEN_BRIEFING);
            break;
        }
        case UI_ACT_NEW_CAMPAIGN:
            campaign_new(c);
            if (g_app->save_path[0]) (void)campaign_save_to_path(c, g_app->save_path);
            g_app->pending_mission = 0;
            set_screen(SCREEN_BRIEFING);
            break;
        case UI_ACT_MISSION_SELECT:
            set_screen(SCREEN_MISSION_SELECT);
            break;
        case UI_ACT_SANDBOX:
            start_sandbox();
            break;
        case UI_ACT_QUIT:
            sapp_request_quit();
            break;
        case UI_ACT_BACK:
            set_screen(SCREEN_MAIN_MENU);
            break;
        case UI_ACT_DEPLOY:
            launch_campaign_mission(g_app->pending_mission);
            break;
        case UI_ACT_MISSION_0:
        case UI_ACT_MISSION_1:
        case UI_ACT_MISSION_2:
        case UI_ACT_MISSION_3:
        case UI_ACT_MISSION_4: {
            int m = action - (int)UI_ACT_MISSION_0;
            if (m >= 0 && m < CAMPAIGN_MISSION_COUNT && m <= c->unlocked_mission) {
                g_app->pending_mission = m;
                set_screen(SCREEN_BRIEFING);
            }
            break;
        }
        case UI_ACT_RESUME:
            set_screen(SCREEN_PLAYING);
            break;
        case UI_ACT_RESTART:
            launch_campaign_mission(c->active_mission);
            break;
        case UI_ACT_MAIN_MENU:
            setup_scenic_world();
            set_screen(SCREEN_MAIN_MENU);
            break;
        case UI_ACT_NEXT_MISSION: {
            int next = c->active_mission + 1;
            if (next >= CAMPAIGN_MISSION_COUNT || c->campaign_completed) {
                setup_scenic_world();
                set_screen(SCREEN_MAIN_MENU);
            } else {
                g_app->pending_mission = next;
                set_screen(SCREEN_BRIEFING);
            }
            break;
        }
        case UI_ACT_RETRY:
            launch_campaign_mission(c->active_mission);
            break;
        case UI_ACT_HQ_SELECT:
            set_hq_selected(true);
            break;
        case UI_ACT_CANCEL_QUEUE:
            (void)campaign_hq_cancel_last(c, 0u);
            break;
        default:
            if (action >= (int)UI_ACT_PRODUCE_0 && action <= (int)UI_ACT_PRODUCE_11) {
                unit_kind_t kind = campaign_produce_kind(action - (int)UI_ACT_PRODUCE_0);
                (void)campaign_hq_enqueue(c, &g_app->map, &g_app->world, 0u, kind);
            }
            break;
    }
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
        case BLDG_HOUSE: {
            int hv = (int)(b->variant % 4u);
            if (hv == 3) return (sprite_id_t)(SPR_BLDG_HOUSE3_OK + st);
            return (sprite_id_t)(SPR_BLDG_HOUSE0_OK + hv * 3 + st);
        }
        case BLDG_COTTAGE:      return (sprite_id_t)(SPR_BLDG_COTTAGE_OK + st);
        case BLDG_BUNKER:       return (sprite_id_t)(SPR_BLDG_BUNKER_OK + st);
        case BLDG_CANTEEN:      return (sprite_id_t)(SPR_BLDG_CANTEEN_OK + st);
        case BLDG_WAREHOUSE:    return (sprite_id_t)(SPR_BLDG_WAREHOUSE_OK + st);
        case BLDG_CHURCH:       return (sprite_id_t)(SPR_BLDG_CHURCH_OK + st);
        case BLDG_FACTORY:      return (sprite_id_t)(SPR_BLDG_FACTORY_OK + st);
        case BLDG_BARN:         return (sprite_id_t)(SPR_BLDG_BARN_OK + st);
        case BLDG_CORNER_BLOCK: return (sprite_id_t)(((b->variant & 1u) ? SPR_BLDG_CORNER1_OK : SPR_BLDG_CORNER0_OK) + st);
        case BLDG_HQ:           return (sprite_id_t)(SPR_BLDG_HQ_OK + st);
        case BLDG_BARRACKS:     return (sprite_id_t)(SPR_BLDG_BARRACKS_OK + st);
        case BLDG_TANK_FACTORY: return (sprite_id_t)(SPR_BLDG_TANK_FACTORY_OK + st);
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
            units_bldg_fog(&g_app->world, 0u, bl) == FOG_UNEXPLORED) continue;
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
            (!g_app->world.fog_enabled ||
             units_bldg_fog(&g_app->world, 0u, &g_app->map.buildings[bid]) != FOG_UNEXPLORED)) {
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
            const faction_econ_t* pe = &g_app->campaign.econ[0];
            bool is_player_base = (g_app->game_mode == GAME_MODE_CAMPAIGN && b->active &&
                (bid == pe->hq_bldg_id || bid == pe->barracks_bldg_id ||
                 bid == pe->tank_factory_bldg_id));
            bool can_select_garrison = (b->active && b->occupant_count > 0u && b->occupant_faction == 0u);
            if (is_player_base && !(can_select_garrison && (g_app->view.hq_selected || additive))) {
                set_hq_selected(true);
                g_app->last_click_unit_id = -1;
                g_app->last_click_tick = 0u;
                return;
            }
            if (can_select_garrison) {
                if (!additive) clear_selection();
                g_app->view.hq_selected = false;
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
            g_app->view.hq_selected = false;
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
            g_app->view.hq_selected = false;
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
    map_sculpt_height(&g_app->map, tx, ty, (delta > 0) ? 0.65f : -0.65f);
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
    g_app->cli_smoke_campaign = g_cli_smoke_campaign;
    g_app->cli_no_audio = g_cli_no_audio;
    g_app->last_click_unit_id = -1;
    campaign_init(&g_app->campaign);
    if (campaign_default_save_path(g_app->save_path, sizeof(g_app->save_path))) {
        (void)campaign_load_from_path(&g_app->campaign, g_app->save_path);
    }
    g_app->last_weather_sync_sec = -10.0;
    g_app->last_elev_tx = -1;
    g_app->last_elev_ty = -1;

    if (!g_atexit_registered) {
        atexit(atexit_audio_cleanup);
#ifdef _WIN32
        signal(SIGINT, handle_term_signal);
        signal(SIGTERM, handle_term_signal);
#else
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = handle_term_signal;
        sigaction(SIGINT, &sa, NULL);
        sigaction(SIGTERM, &sa, NULL);
#endif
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

    atlas_generate(&g_app->atlas);
    render_init(&g_app->render, &g_app->atlas);

    g_app->view = (render_view_t){
        .path_mode = 0,          /* FADE default */
        .show_enemy_ranges = true,
        .show_grid = false,
        .show_hud = true,
        .paused = false,
        .audio_enabled = (g_app->audio.enabled && g_app->audio.sock_fd >= 0),
        .brush_mode = 0,
        .sim_speed = 0.66f
    };

    if (g_app->smoke_frames > 0 && g_app->cli_smoke_campaign) {
        launch_campaign_mission(0);
    } else if (g_app->smoke_frames > 0) {
        start_sandbox();
    } else {
        setup_scenic_world();
        set_screen(SCREEN_MAIN_MENU);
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

    // Drain & spatialize SuperCollider OSC audio events once per frame
    double now_sec = stm_sec(stm_since(g_app->start_tick));
    float pan_speed = (420.0f / g_app->view.zoom) * (float)frame_sec;

    if (g_app->screen == SCREEN_PLAYING) {
        if (g_app->keys[SAPP_KEYCODE_W] || g_app->keys[SAPP_KEYCODE_UP])    g_app->view.cam_y -= pan_speed;
        if (g_app->keys[SAPP_KEYCODE_S] || g_app->keys[SAPP_KEYCODE_DOWN])  g_app->view.cam_y += pan_speed;
        if (g_app->keys[SAPP_KEYCODE_A] || g_app->keys[SAPP_KEYCODE_LEFT])  g_app->view.cam_x -= pan_speed;
        if (g_app->keys[SAPP_KEYCODE_D] || g_app->keys[SAPP_KEYCODE_RIGHT]) g_app->view.cam_x += pan_speed;
    } else if (g_app->screen == SCREEN_MAIN_MENU) {
        g_app->view.cam_x = g_app->menu_cam_base.x + sinf((float)now_sec * 0.11f) * 90.0f;
        g_app->view.cam_y = g_app->menu_cam_base.y + cosf((float)now_sec * 0.09f) * 60.0f;
        g_app->view.anim_time += (float)frame_sec;
    }

    if (g_app->screen == SCREEN_PLAYING && !g_app->view.paused) {
        double scaled_dt = frame_sec * (double)g_app->view.sim_speed;
        g_app->sim_accum += scaled_dt;
        if (g_app->sim_accum > 0.1) g_app->sim_accum = 0.1;
        int substeps = 0;
        while (g_app->sim_accum >= (double)UNIT_FIXED_DT && substeps < 4) {
            units_tick(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue, UNIT_FIXED_DT);
            if (g_app->game_mode == GAME_MODE_CAMPAIGN) {
                campaign_tick(&g_app->campaign, &g_app->map, &g_app->world,
                              &g_app->astar, &g_app->queue, UNIT_FIXED_DT);
            }
            g_app->sim_accum -= (double)UNIT_FIXED_DT;
            substeps++;
        }
        g_app->view.anim_time += (float)scaled_dt;
        if (g_app->game_mode == GAME_MODE_CAMPAIGN) {
            campaign_outcome_t outcome = campaign_check_outcome(&g_app->campaign, &g_app->map);
            if (outcome == CAMP_OUTCOME_VICTORY) {
                campaign_on_victory(&g_app->campaign, &g_app->world,
                                    g_app->save_path[0] ? g_app->save_path : NULL);
                set_screen(SCREEN_VICTORY);
            } else if (outcome == CAMP_OUTCOME_DEFEAT) {
                campaign_on_defeat(&g_app->campaign);
                set_screen(SCREEN_DEFEAT);
            }
        }
    }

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

    if (g_app->map.light_generation != g_app->map.generation) {
        map_recompute_shadows(&g_app->map);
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
            if (g_app->ctrl_down && ev->key_code == SAPP_KEYCODE_A &&
                g_app->screen == SCREEN_PLAYING) {
                for (int i = 0; i < MAX_UNITS; i++) {
                    unit_t* u = &g_app->world.units[i];
                    if (u->active && u->faction == 0u) {
                        g_app->view.hq_selected = false;
                        u->selected = true;
                        pulse_selected_path_fade(u);
                    }
                }
                break;
            }

            int kc = (int)ev->key_code;
            if (kc >= 0 && kc < 512) g_app->keys[kc] = true;
            if (ev->key_repeat) break;

            if (g_app->screen != SCREEN_PLAYING) {
                switch (ev->key_code) {
                    case SAPP_KEYCODE_UP:
                    case SAPP_KEYCODE_W:
                        g_app->view.menu_cursor = ui_move_cursor(-1);
                        break;
                    case SAPP_KEYCODE_DOWN:
                    case SAPP_KEYCODE_S:
                        g_app->view.menu_cursor = ui_move_cursor(+1);
                        break;
                    case SAPP_KEYCODE_ENTER:
                    case SAPP_KEYCODE_SPACE: {
                        int idx = ui_active_cursor_index();
                        if (idx >= 0) handle_ui_action(g_app->view.ui_buttons[idx].action);
                        break;
                    }
                    case SAPP_KEYCODE_ESCAPE:
                        if (g_app->screen == SCREEN_MISSION_SELECT || g_app->screen == SCREEN_BRIEFING) {
                            handle_ui_action(UI_ACT_BACK);
                        } else if (g_app->screen == SCREEN_PAUSED) {
                            handle_ui_action(UI_ACT_RESUME);
                        } else if (g_app->screen == SCREEN_VICTORY || g_app->screen == SCREEN_DEFEAT) {
                            handle_ui_action(UI_ACT_MAIN_MENU);
                        }
                        break;
                    default: break;
                }
                break;
            }

            // Shared camera/HUD/audio keys (legal in both Sandbox and Campaign)
            if (g_app->shift_down && ev->key_code == SAPP_KEYCODE_R) {
                (void)units_order_retreat_to_repair(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);
                break;
            }
            switch (ev->key_code) {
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
                case SAPP_KEYCODE_K:
                    units_eject_garrison_selected(&g_app->world, &g_app->map);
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
                case SAPP_KEYCODE_ESCAPE:
                    if (g_app->view.brush_mode != 0) g_app->view.brush_mode = 0;
                    else set_screen(SCREEN_PAUSED);
                    break;
                default: break;
            }

            if (g_app->game_mode == GAME_MODE_CAMPAIGN) {
                switch (ev->key_code) {
                    case SAPP_KEYCODE_TAB:
                        set_hq_selected(true);
                        break;
                    case SAPP_KEYCODE_R:
                        (void)units_order_retreat_to_repair(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);
                        break;
                    case SAPP_KEYCODE_BACKSPACE:
                        (void)campaign_hq_cancel_last(&g_app->campaign, 0u);
                        break;
                    case SAPP_KEYCODE_J: {
                        if (g_app->campaign.econ[0].req >= 120.0f &&
                            g_app->world.air_cd[0] <= 0.0f) {
                            iso_vec2_t iso = screen_to_iso(g_app->mouse_x, g_app->mouse_y);
                            iso_vec2_t wp = { 0 };
                            if (map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp)) {
                                if (units_call_airstrike(&g_app->world, &g_app->map, 0u, wp.x, wp.y)) {
                                    g_app->campaign.econ[0].req -= 120.0f;
                                }
                            }
                        }
                        break;
                    }
                    case SAPP_KEYCODE_SPACE:
                        g_app->view.paused = !g_app->view.paused;
                        break;
                    default:
                        if (kc >= (int)SAPP_KEYCODE_F1 && kc <= (int)SAPP_KEYCODE_F12) {
                            int slot = kc - (int)SAPP_KEYCODE_F1;
                            (void)campaign_hq_enqueue(&g_app->campaign, &g_app->map,
                                                      &g_app->world, 0u, campaign_produce_kind(slot));
                        }
                        break;
                }
                break;
            }

            // Sandbox-only debug, editor, climate & free-airstrike tools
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
                case SAPP_KEYCODE_SPACE:
                    g_app->view.paused = !g_app->view.paused;
                    break;
                case SAPP_KEYCODE_Q:
                    sapp_request_quit();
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
            g_app->view.mouse_x = ev->mouse_x;
            g_app->view.mouse_y = ev->mouse_y;
            bool in_campaign_ui = (g_app->screen == SCREEN_PLAYING &&
                                   g_app->game_mode == GAME_MODE_CAMPAIGN);
            if (g_app->screen != SCREEN_PLAYING || in_campaign_ui) {
                int act = ui_hit_test(g_app->view.ui_buttons, g_app->view.ui_button_count,
                                      ev->mouse_x, ev->mouse_y);
                if (act >= 0) {
                    for (int i = 0; i < g_app->view.ui_button_count; i++) {
                        if (g_app->view.ui_buttons[i].action == act) {
                            g_app->view.menu_cursor = i;
                            break;
                        }
                    }
                    g_app->lmb_down = false;
                    g_app->rmb_down = false;
                    g_app->view.drag_active = false;
                    if (ev->mouse_button == SAPP_MOUSEBUTTON_LEFT ||
                        (ev->mouse_button == SAPP_MOUSEBUTTON_RIGHT && act == (int)UI_ACT_CANCEL_QUEUE)) {
                        handle_ui_action(act);
                    }
                    break;
                }
                if (in_campaign_ui &&
                    (ui_point_in_any_button(g_app->view.ui_buttons, g_app->view.ui_button_count,
                                            ev->mouse_x, ev->mouse_y) ||
                     ev->mouse_y <= 62.0f ||
                     (g_app->view.ui_button_count > 1 && ev->mouse_y >= (float)sapp_height() - 56.0f))) {
                    g_app->lmb_down = false;
                    g_app->rmb_down = false;
                    g_app->view.drag_active = false;
                    break;
                }
            }
            if (g_app->screen != SCREEN_PLAYING) break;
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
                } else if (g_app->game_mode == GAME_MODE_CAMPAIGN && g_app->view.hq_selected) {
                    iso_vec2_t iso = screen_to_iso(ev->mouse_x, ev->mouse_y);
                    iso_vec2_t wp = { 0 };
                    if (map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp)) {
                        int tx = (int)floorf(wp.x);
                        int ty = (int)floorf(wp.y);
                        if (tx < 0) tx = 0;
                        if (ty < 0) ty = 0;
                        if (tx >= g_app->map.w) tx = g_app->map.w - 1;
                        if (ty >= g_app->map.h) ty = g_app->map.h - 1;
                        campaign_hq_set_rally(&g_app->campaign, &g_app->map, 0u, tx, ty);
                    }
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
            g_app->view.mouse_x = ev->mouse_x;
            g_app->view.mouse_y = ev->mouse_y;
            if (g_app->screen != SCREEN_PLAYING) break;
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
            g_app->view.mouse_x = ev->mouse_x;
            g_app->view.mouse_y = ev->mouse_y;
            if (g_app->screen != SCREEN_PLAYING) break;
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
            if (g_app->screen != SCREEN_PLAYING) break;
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
        } else if (strcmp(argv[i], "--smoke-campaign") == 0) {
            g_cli_smoke_campaign = true;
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
        .window_title = "iso-sokol " ISO_SOKOL_VERSION " — C&C Tiny Tactical Engine",
        .icon.sokol_default = true,
        .logger.func = app_log_func
    };
#ifdef SOKOL_GLES3
    desc.gl.major_version = 3;
    desc.gl.minor_version = 0;
#endif
    return desc;
}
