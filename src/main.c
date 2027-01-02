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
#include "net.h"
#include "osc_audio.h"
#include "render.h"
#include "synth_audio.h"
#include "units.h"

#define SOKOL_IMPL
#include "sokol_app.h"
#include "sokol_gfx.h"
#include "sokol_glue.h"
#include "sokol_log.h"
#include "sokol_time.h"
#include "sokol_audio.h"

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
    synth_audio_t synth;
    bool saudio_started;
    campaign_t campaign;
    net_session_t* net;
    char save_path[512];

    app_screen_t screen;
    game_mode_t game_mode;
    int pending_mission;
    iso_vec2_t menu_cam_base;

    uint8_t local_faction;
    uint32_t mp_sim_tick;
    int mp_input_focus; /* 0=none, 1=callsign, 2=join_addr */
    char mp_callsign[NET_CALLSIGN_MAX];
    char mp_join_addr[48];
    bool mp_chat_open;
    char mp_chat_draft[NET_CHAT_MAX_LEN];
    bool mp_smoke_active;
    bool mp_smoke_ready_sent;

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
    bool cli_sc_audio;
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
static bool g_cli_sc_audio = false;
static bool g_cli_mp_host = false;
static uint16_t g_cli_mp_port = NET_DEFAULT_PORT;
static char g_cli_mp_join_ip[48] = "";
static uint16_t g_cli_mp_join_port = NET_DEFAULT_PORT;
static int g_cli_mp_map = 0;
static bool g_atexit_registered = false;
static volatile sig_atomic_t g_sig_quit = 0;

static void handle_term_signal(int sig) {
    (void)sig;
    g_sig_quit = 1;
}

static void audio_stream_cb(float* buffer, int num_frames, int num_channels, void* user_data) {
    synth_audio_render((synth_audio_t*)user_data, buffer, num_frames, num_channels);
}

static bool app_ensure_saudio_started(void) {
    if (!g_app) return false;
    if (g_app->saudio_started) return true;
    synth_audio_init(&g_app->synth, 48000);
    saudio_setup(&(saudio_desc){
        .sample_rate = 48000,
        .num_channels = 2,
        .buffer_frames = 1024,
        .stream_userdata_cb = audio_stream_cb,
        .user_data = &g_app->synth,
        .logger.func = slog_func
    });
    if (!saudio_isvalid()) {
        saudio_shutdown();
        return false;
    }
    g_app->saudio_started = true;
    int sr = saudio_sample_rate();
    if (sr > 0) {
        synth_audio_set_sample_rate(&g_app->synth, sr);
    }
    return true;
}

static void app_stop_saudio(void) {
    if (g_app && g_app->saudio_started) {
        g_app->saudio_started = false;
        saudio_shutdown();
    }
}

static void app_apply_audio_mode(audio_mode_t target, bool from_user_toggle) {
    if (!g_app) return;

    audio_mode_t final_mode = AUDIO_MODE_MUTE;
    if (target == AUDIO_MODE_BUILTIN) {
        bool builtin_ok = app_ensure_saudio_started();
        bool osc_ok = false;
        if (!builtin_ok && from_user_toggle) {
            osc_ok = (osc_audio_set_mode(&g_app->audio, AUDIO_MODE_OSC) == AUDIO_MODE_OSC);
        }
        final_mode = osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, from_user_toggle, builtin_ok, osc_ok);
    } else if (target == AUDIO_MODE_OSC) {
        if (g_app->saudio_started) synth_audio_set_enabled(&g_app->synth, false);
        bool osc_ok = (osc_audio_set_mode(&g_app->audio, AUDIO_MODE_OSC) == AUDIO_MODE_OSC);
        final_mode = osc_audio_resolve_transition(AUDIO_MODE_OSC, from_user_toggle, false, osc_ok);
    } else {
        final_mode = AUDIO_MODE_MUTE;
    }

    if (final_mode == AUDIO_MODE_BUILTIN) {
        audio_mode_t actual = osc_audio_set_mode(&g_app->audio, AUDIO_MODE_BUILTIN);
        synth_audio_set_enabled(&g_app->synth, actual == AUDIO_MODE_BUILTIN);
        final_mode = actual;
    } else if (final_mode == AUDIO_MODE_OSC) {
        if (g_app->saudio_started) synth_audio_set_enabled(&g_app->synth, false);
        audio_mode_t actual = osc_audio_set_mode(&g_app->audio, AUDIO_MODE_OSC);
        if (actual == AUDIO_MODE_OSC && !g_app->cli_no_audio && g_app->smoke_frames <= 0) {
            (void)osc_audio_launch_sc(&g_app->audio, "audio/iso_sokol_audio.scd");
        }
        final_mode = actual;
    } else {
        if (g_app->saudio_started) synth_audio_set_enabled(&g_app->synth, false);
        (void)osc_audio_set_mode(&g_app->audio, AUDIO_MODE_MUTE);
    }

    g_app->last_weather_sync_sec = -10.0;
    g_app->view.audio_mode = (int)final_mode;
    g_app->view.audio_enabled = (final_mode != AUDIO_MODE_MUTE);
}

static void atexit_audio_cleanup(void) {
    if (g_app) {
        app_stop_saudio();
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

static void mp_sanitize_callsign(char* dst, size_t cap, const char* src) {
    if (!dst || cap == 0) return;
    size_t n = 0;
    if (src) {
        for (size_t i = 0; src[i] && n + 1 < cap; i++) {
            unsigned char ch = (unsigned char)src[i];
            if (ch >= 33u && ch <= 126u) dst[n++] = (char)ch;
        }
    }
    if (n == 0) {
        snprintf(dst, cap, "CMDR");
    } else {
        dst[n] = '\0';
    }
}

static bool mp_parse_ip_port(const char* s, char* out_ip, size_t cap, uint16_t* out_port) {
    if (!s || !out_ip || cap == 0 || !out_port) return false;
    while (*s == ' ') s++;
    if (!*s) return false;
    const char* colon = strchr(s, ':');
    uint16_t port = NET_DEFAULT_PORT;
    size_t ip_len = colon ? (size_t)(colon - s) : strlen(s);
    while (ip_len > 0 && s[ip_len - 1] == ' ') ip_len--;
    if (ip_len == 0 || ip_len >= cap) return false;
    memcpy(out_ip, s, ip_len);
    out_ip[ip_len] = '\0';
    if (colon) {
        int p = atoi(colon + 1);
        if (p > 0 && p <= 65535) port = (uint16_t)p;
    }
    *out_port = port;
    return true;
}

static void mp_sync_view(void) {
    if (!g_app) return;
    g_app->view.net = g_app->net;
    g_app->view.local_faction = g_app->local_faction & 1u;
    g_app->view.mp_is_host = (g_app->net && g_app->net->role == NET_ROLE_HOST);
    g_app->view.mp_rtt_ms = g_app->net ? g_app->net->lobby.rtt_ms : 0;
    g_app->view.mp_enemy_hq_known = g_app->net ? g_app->net->enemy_hq_known : true;
    g_app->view.mp_input_focus = g_app->mp_input_focus;
    g_app->view.mp_callsign = g_app->mp_callsign;
    g_app->view.mp_join_addr = g_app->mp_join_addr;
    g_app->view.mp_status = g_app->net ? g_app->net->status_msg : "";
    g_app->view.mp_chat_open = g_app->mp_chat_open;
    g_app->view.mp_chat_draft = g_app->mp_chat_draft;
}

static int mp_collect_selected_ids(uint16_t* out_ids, int max_n) {
    uint8_t lf = g_app->local_faction & 1u;
    int n = 0;
    for (int i = 0; i < MAX_UNITS && n < max_n; i++) {
        const unit_t* u = &g_app->world.units[i];
        if (u->active && u->faction == lf && u->selected) {
            out_ids[n++] = (uint16_t)i;
        }
    }
    return n;
}

static void mp_dispatch_cmd(const net_cmd_t* cmd) {
    if (!g_app || !g_app->net || !cmd) return;
    if (g_app->net->role == NET_ROLE_HOST) {
        (void)net_apply_command(cmd, &g_app->map, &g_app->world, &g_app->campaign,
                                &g_app->astar, &g_app->queue, true);
    } else if (g_app->net->role == NET_ROLE_CLIENT) {
        (void)net_send_command(g_app->net, cmd);
        if (cmd->kind == (uint8_t)NET_CMD_MOVE && cmd->unit_count > 0u) {
            g_app->world.move_marker_x = (float)cmd->arg0 + 0.5f;
            g_app->world.move_marker_y = (float)cmd->arg1 + 0.5f;
            g_app->world.move_marker_timer = 0.85f;
        }
    }
}

static void set_screen(app_screen_t scr) {
    g_app->screen = scr;
    g_app->view.screen = (int)scr;
    g_app->view.game_mode = (int)g_app->game_mode;
    g_app->view.pending_mission = g_app->pending_mission;
    g_app->view.campaign = &g_app->campaign;
    g_app->view.menu_cursor = 0;
    g_app->view.drag_active = false;
    g_app->view.paused = (scr == SCREEN_PAUSED && g_app->game_mode != GAME_MODE_MULTIPLAYER);
    g_app->lmb_down = false;
    g_app->rmb_down = false;
    if (scr != SCREEN_MP_MENU) g_app->mp_input_focus = 0;
    if (scr != SCREEN_MP_LOBBY && scr != SCREEN_PLAYING) {
        g_app->mp_chat_open = false;
        g_app->mp_chat_draft[0] = '\0';
    }
    mp_sync_view();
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
    g_app->local_faction = 0u;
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

static void frame_camera_on_faction_base(uint8_t lf) {
    lf &= 1u;
    float fx = (float)g_app->map.w * 0.5f;
    float fy = (float)g_app->map.h * 0.5f;
    const faction_econ_t* pe = &g_app->campaign.econ[lf];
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
}

static void launch_campaign_mission(int idx) {
    if (idx < 0) idx = 0;
    if (idx >= CAMPAIGN_MISSION_COUNT) idx = CAMPAIGN_MISSION_COUNT - 1;
    campaign_start_mission(&g_app->campaign, idx, &g_app->map, &g_app->world,
                           &g_app->astar, &g_app->queue);
    g_app->local_faction = 0u;
    frame_camera_on_faction_base(0u);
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

static void mp_start_host_match(void) {
    if (!g_app || !g_app->net || g_app->net->role != NET_ROLE_HOST) return;
    int midx = g_app->net->lobby.mission_idx;
    if (midx < 0 || midx >= CAMPAIGN_MISSION_COUNT) midx = 0;
    const campaign_mission_t* ms = campaign_get_mission(midx);
    uint32_t seed = ms ? ms->seed : 1337u;
    campaign_start_pvp_mission(&g_app->campaign, midx, seed, g_app->net->lobby.fow_enabled,
                               &g_app->map, &g_app->world, &g_app->astar, &g_app->queue);
    if (!net_host_start_match(g_app->net, &g_app->map, &g_app->campaign, &g_app->world)) return;
    g_app->local_faction = g_app->net->local_faction & 1u;
    g_app->game_mode = GAME_MODE_MULTIPLAYER;
    g_app->mp_sim_tick = 0u;
    g_app->sim_accum = 0.0;
    g_app->view.sim_speed = 0.66f;
    g_app->view.hq_selected = false;
    g_app->view.brush_mode = 0;
    g_app->mp_chat_open = false;
    g_app->mp_chat_draft[0] = '\0';
    g_app->last_click_unit_id = -1;
    g_app->last_click_tick = 0u;
    frame_camera_on_faction_base(g_app->local_faction);
    set_screen(SCREEN_PLAYING);
}

static void mp_enter_client_match(void) {
    if (!g_app || !g_app->net) return;
    g_app->local_faction = g_app->net->local_faction & 1u;
    g_app->game_mode = GAME_MODE_MULTIPLAYER;
    g_app->mp_sim_tick = 0u;
    g_app->sim_accum = 0.0;
    g_app->view.sim_speed = 0.66f;
    g_app->view.hq_selected = false;
    g_app->view.brush_mode = 0;
    g_app->mp_chat_open = false;
    g_app->mp_chat_draft[0] = '\0';
    g_app->last_click_unit_id = -1;
    g_app->last_click_tick = 0u;
    frame_camera_on_faction_base(g_app->local_faction);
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
            if (g_app->screen == SCREEN_MP_MENU && g_app->net) {
                net_discovery_stop(g_app->net);
            }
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
            if (g_app->net) {
                net_disconnect(g_app->net, "");
                net_discovery_stop(g_app->net);
            }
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
            if (g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                net_cmd_t cmd;
                memset(&cmd, 0, sizeof(cmd));
                cmd.kind = (uint8_t)NET_CMD_CANCEL;
                cmd.faction = g_app->local_faction & 1u;
                mp_dispatch_cmd(&cmd);
            } else {
                (void)campaign_hq_cancel_last(c, 0u);
            }
            break;
        case UI_ACT_MULTIPLAYER:
            if (g_app->net) {
                net_disconnect(g_app->net, "SELECT HOST OR JOIN");
                (void)net_discovery_start(g_app->net);
            }
            g_app->mp_input_focus = 0;
            set_screen(SCREEN_MP_MENU);
            break;
        case UI_ACT_MP_FIELD_NAME:
            g_app->mp_input_focus = 1;
            mp_sync_view();
            break;
        case UI_ACT_MP_FIELD_ADDR:
            g_app->mp_input_focus = 2;
            mp_sync_view();
            break;
        case UI_ACT_MP_HOST:
            if (g_app->net) {
                net_discovery_stop(g_app->net);
                if (net_host_start(g_app->net, NET_DEFAULT_PORT, g_app->mp_callsign, 0, true)) {
                    g_app->local_faction = g_app->net->local_faction & 1u;
                    g_app->game_mode = GAME_MODE_MULTIPLAYER;
                    set_screen(SCREEN_MP_LOBBY);
                } else {
                    (void)net_discovery_start(g_app->net);
                    mp_sync_view();
                }
            }
            break;
        case UI_ACT_MP_JOIN:
            if (g_app->net) {
                char ip[48];
                uint16_t port = NET_DEFAULT_PORT;
                if (mp_parse_ip_port(g_app->mp_join_addr, ip, sizeof(ip), &port)) {
                    net_discovery_stop(g_app->net);
                    if (net_client_connect(g_app->net, ip, port, g_app->mp_callsign)) {
                        g_app->game_mode = GAME_MODE_MULTIPLAYER;
                        set_screen(SCREEN_MP_LOBBY);
                    } else {
                        (void)net_discovery_start(g_app->net);
                        mp_sync_view();
                    }
                } else {
                    snprintf(g_app->net->status_msg, sizeof(g_app->net->status_msg),
                             "INVALID ADDRESS (USE IP:PORT)");
                    mp_sync_view();
                }
            }
            break;
        case UI_ACT_MP_LAN_0:
        case UI_ACT_MP_LAN_1:
        case UI_ACT_MP_LAN_2:
        case UI_ACT_MP_LAN_3: {
            int li = action - (int)UI_ACT_MP_LAN_0;
            if (g_app->net && li >= 0 && li < NET_MAX_LAN_HOSTS && g_app->net->lan_hosts[li].active) {
                const net_lan_host_t* h = &g_app->net->lan_hosts[li];
                char ip_copy[48];
                uint16_t port_copy = h->port;
                snprintf(ip_copy, sizeof(ip_copy), "%s", h->ip);
                snprintf(g_app->mp_join_addr, sizeof(g_app->mp_join_addr), "%.40s:%u", ip_copy, (unsigned)port_copy);
                net_discovery_stop(g_app->net);
                if (net_client_connect(g_app->net, ip_copy, port_copy, g_app->mp_callsign)) {
                    g_app->game_mode = GAME_MODE_MULTIPLAYER;
                    set_screen(SCREEN_MP_LOBBY);
                } else {
                    (void)net_discovery_start(g_app->net);
                    mp_sync_view();
                }
            }
            break;
        }
        case UI_ACT_MP_MAP_CYCLE:
            if (g_app->net && g_app->net->role == NET_ROLE_HOST) {
                g_app->net->lobby.mission_idx = (g_app->net->lobby.mission_idx + 1) % CAMPAIGN_MISSION_COUNT;
                g_app->net->lobby.client_ready = false;
                (void)net_host_send_lobby_state(g_app->net);
                mp_sync_view();
            }
            break;
        case UI_ACT_MP_SWAP_SIDES:
            if (g_app->net && g_app->net->role == NET_ROLE_HOST) {
                g_app->net->lobby.host_faction ^= 1u;
                g_app->net->local_faction = g_app->net->lobby.host_faction;
                g_app->local_faction = g_app->net->local_faction & 1u;
                g_app->net->lobby.client_ready = false;
                (void)net_host_send_lobby_state(g_app->net);
                mp_sync_view();
            }
            break;
        case UI_ACT_MP_TOGGLE_FOW:
            if (g_app->net && g_app->net->role == NET_ROLE_HOST) {
                g_app->net->lobby.fow_enabled = !g_app->net->lobby.fow_enabled;
                g_app->net->lobby.client_ready = false;
                (void)net_host_send_lobby_state(g_app->net);
                mp_sync_view();
            }
            break;
        case UI_ACT_MP_READY:
            if (g_app->net && g_app->net->role == NET_ROLE_CLIENT && g_app->net->state == NET_STATE_LOBBY) {
                (void)net_client_set_ready(g_app->net, !g_app->net->lobby.client_ready);
                mp_sync_view();
            }
            break;
        case UI_ACT_MP_START:
            if (g_app->net && g_app->net->role == NET_ROLE_HOST &&
                g_app->net->lobby.client_connected && g_app->net->lobby.client_ready) {
                mp_start_host_match();
            }
            break;
        case UI_ACT_MP_RETURN_LOBBY:
            if (g_app->net && g_app->net->role == NET_ROLE_HOST &&
                net_host_return_to_lobby(g_app->net)) {
                g_app->local_faction = g_app->net->local_faction & 1u;
                set_screen(SCREEN_MP_LOBBY);
            }
            break;
        case UI_ACT_MP_LEAVE:
            if (g_app->net) {
                if (g_app->game_mode == GAME_MODE_MULTIPLAYER &&
                    (g_app->screen == SCREEN_PLAYING || g_app->screen == SCREEN_PAUSED) &&
                    g_app->net->role == NET_ROLE_HOST && g_app->net->peer_sock >= 0) {
                    (void)net_host_send_match_end(g_app->net, g_app->local_faction ^ 1u,
                                                  NET_END_HOST_QUIT, &g_app->campaign);
                }
                net_disconnect(g_app->net, "LEFT SESSION");
                (void)net_discovery_start(g_app->net);
            }
            g_app->local_faction = 0u;
            g_app->game_mode = GAME_MODE_SANDBOX;
            set_screen(SCREEN_MP_MENU);
            break;
        default:
            if (action >= (int)UI_ACT_PRODUCE_0 && action <= (int)UI_ACT_PRODUCE_11) {
                unit_kind_t kind = campaign_produce_kind(action - (int)UI_ACT_PRODUCE_0);
                if (g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                    net_cmd_t cmd;
                    memset(&cmd, 0, sizeof(cmd));
                    cmd.kind = (uint8_t)NET_CMD_PRODUCE;
                    cmd.faction = g_app->local_faction & 1u;
                    cmd.arg0 = (int16_t)kind;
                    mp_dispatch_cmd(&cmd);
                } else {
                    (void)campaign_hq_enqueue(c, &g_app->map, &g_app->world, 0u, kind);
                }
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
    const uint8_t lf = g_app->local_faction & 1u;

    // 1. Exact sprite bounding-box hit test (front-most depth wins; respects actual bunker vs house height!)
    int best_bid = -1;
    float best_depth = -1e30f;
    for (int b = 0; b < g_app->map.building_count; b++) {
        const building_t* bl = &g_app->map.buildings[b];
        if (!bl->active) continue;
        if (g_app->world.fog_enabled &&
            units_bldg_fog(&g_app->world, lf, bl) == FOG_UNEXPLORED) continue;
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
             units_bldg_fog(&g_app->world, lf, &g_app->map.buildings[bid]) != FOG_UNEXPLORED)) {
            return bid;
        }
    }
    return -1;
}

static int pick_friendly_unit(float sx, float sy) {
    const uint8_t lf = g_app->local_faction & 1u;
    int best_id = -1;
    float best_depth = -1e30f;

    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &g_app->world.units[i];
        if (!u->active || u->faction != lf || u->garrison_bldg >= 0) continue;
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
    const uint8_t lf = g_app->local_faction & 1u;
    if (!additive) clear_selection();
    float vp_w = (float)sapp_width();
    float vp_h = (float)sapp_height();
    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &g_app->world.units[i];
        if (!u->active || u->faction != lf || u->garrison_bldg >= 0 || u->kind != kind) continue;
        iso_vec2_t sp = world_to_screen_px(u->x, u->y);
        if (sp.x >= 0.0f && sp.x <= vp_w && sp.y >= 0.0f && sp.y <= vp_h) {
            u->selected = true;
            pulse_selected_path_fade(u);
        }
    }
}

static void handle_lmb_click(float sx, float sy, bool additive) {
    const uint8_t lf = g_app->local_faction & 1u;
    uint64_t now = stm_now();
    int hit_id = pick_friendly_unit(sx, sy);

    if (hit_id < 0) {
        int bid = pick_building_at_screen(sx, sy);
        if (bid >= 0) {
            const building_t* b = &g_app->map.buildings[bid];
            const faction_econ_t* pe = &g_app->campaign.econ[lf];
            bool is_tactical = (g_app->game_mode == GAME_MODE_CAMPAIGN ||
                                g_app->game_mode == GAME_MODE_MULTIPLAYER);
            bool is_player_base = (is_tactical && b->active &&
                (bid == pe->hq_bldg_id || bid == pe->barracks_bldg_id ||
                 bid == pe->tank_factory_bldg_id));
            bool can_select_garrison = (b->active && b->occupant_count > 0u && b->occupant_faction == lf);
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
                    if (u->active && u->faction == lf && u->garrison_bldg == (int8_t)bid) {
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
    const uint8_t lf = g_app->local_faction & 1u;
    if (!additive) clear_selection();
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { float t = y0; y0 = y1; y1 = t; }

    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &g_app->world.units[i];
        if (!u->active || u->faction != lf || u->garrison_bldg >= 0) continue;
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
    g_app->cli_sc_audio = g_cli_sc_audio;
    g_app->last_click_unit_id = -1;
    g_app->net = (net_session_t*)calloc(1, sizeof(net_session_t));
    if (!g_app->net) {
        fprintf(stderr, "iso-sokol: out of memory allocating net_session_t\n");
        sapp_request_quit();
        return;
    }
    net_init(g_app->net);
    const char* env_user = getenv("USER");
    if (!env_user || !env_user[0]) env_user = getenv("USERNAME");
    mp_sanitize_callsign(g_app->mp_callsign, sizeof(g_app->mp_callsign), env_user ? env_user : "CMDR");
    snprintf(g_app->mp_join_addr, sizeof(g_app->mp_join_addr), "127.0.0.1:%u", (unsigned)NET_DEFAULT_PORT);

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
    osc_audio_init(&g_app->audio, "127.0.0.1", osc_port, false);
    osc_audio_attach_synth(&g_app->audio, &g_app->synth);

    atlas_generate(&g_app->atlas);
    render_init(&g_app->render, &g_app->atlas);

    g_app->view = (render_view_t){
        .path_mode = 0,          /* FADE default */
        .show_enemy_ranges = true,
        .show_grid = false,
        .show_hud = true,
        .paused = false,
        .audio_enabled = false,
        .audio_mode = (int)AUDIO_MODE_MUTE,
        .brush_mode = 0,
        .sim_speed = 0.66f
    };

    audio_mode_t start_audio = AUDIO_MODE_BUILTIN;
    if (g_app->cli_no_audio || g_app->smoke_frames > 0) {
        start_audio = AUDIO_MODE_MUTE;
    } else if (g_app->cli_sc_audio) {
        start_audio = AUDIO_MODE_OSC;
    }
    app_apply_audio_mode(start_audio, false);

    if (g_cli_mp_host) {
        setup_scenic_world();
        g_app->mp_smoke_active = true;
        if (net_host_start(g_app->net, g_cli_mp_port, g_app->mp_callsign, g_cli_mp_map, !g_app->smoke_nofow)) {
            g_app->local_faction = g_app->net->local_faction & 1u;
            g_app->game_mode = GAME_MODE_MULTIPLAYER;
            set_screen(SCREEN_MP_LOBBY);
        } else {
            g_app->slog_errors++;
            set_screen(SCREEN_MP_MENU);
        }
    } else if (g_cli_mp_join_ip[0]) {
        setup_scenic_world();
        g_app->mp_smoke_active = true;
        snprintf(g_app->mp_join_addr, sizeof(g_app->mp_join_addr), "%.40s:%u",
                 g_cli_mp_join_ip, (unsigned)g_cli_mp_join_port);
        if (net_client_connect(g_app->net, g_cli_mp_join_ip, g_cli_mp_join_port, g_app->mp_callsign)) {
            g_app->game_mode = GAME_MODE_MULTIPLAYER;
            set_screen(SCREEN_MP_LOBBY);
        } else {
            g_app->slog_errors++;
            set_screen(SCREEN_MP_MENU);
        }
    } else if (g_app->smoke_frames > 0 && g_app->cli_smoke_campaign) {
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

    if (g_app->screen == SCREEN_PLAYING && !g_app->mp_chat_open) {
        if (g_app->keys[SAPP_KEYCODE_W] || g_app->keys[SAPP_KEYCODE_UP])    g_app->view.cam_y -= pan_speed;
        if (g_app->keys[SAPP_KEYCODE_S] || g_app->keys[SAPP_KEYCODE_DOWN])  g_app->view.cam_y += pan_speed;
        if (g_app->keys[SAPP_KEYCODE_A] || g_app->keys[SAPP_KEYCODE_LEFT])  g_app->view.cam_x -= pan_speed;
        if (g_app->keys[SAPP_KEYCODE_D] || g_app->keys[SAPP_KEYCODE_RIGHT]) g_app->view.cam_x += pan_speed;
    } else if (g_app->screen == SCREEN_MAIN_MENU || g_app->screen == SCREEN_MP_MENU ||
               g_app->screen == SCREEN_MP_LOBBY) {
        g_app->view.cam_x = g_app->menu_cam_base.x + sinf((float)now_sec * 0.11f) * 90.0f;
        g_app->view.cam_y = g_app->menu_cam_base.y + cosf((float)now_sec * 0.09f) * 60.0f;
        g_app->view.anim_time += (float)frame_sec;
    }

    if (g_app->net) {
        if (g_app->screen == SCREEN_MP_MENU) {
            net_discovery_poll(g_app->net, (float)frame_sec);
        } else if (g_app->screen == SCREEN_MP_LOBBY) {
            if (g_app->net->role == NET_ROLE_HOST) {
                net_lobby_poll(g_app->net, (float)frame_sec);
                g_app->local_faction = g_app->net->local_faction & 1u;
                if (g_app->mp_smoke_active && g_app->smoke_frames > 0 &&
                    g_app->net->lobby.client_connected && g_app->net->lobby.client_ready) {
                    mp_start_host_match();
                }
            } else if (g_app->net->role == NET_ROLE_CLIENT) {
                net_client_step(g_app->net, &g_app->map, &g_app->world, &g_app->campaign, (float)frame_sec);
                g_app->local_faction = g_app->net->local_faction & 1u;
                if (g_app->net->state == NET_STATE_LOBBY && g_app->mp_smoke_active &&
                    g_app->smoke_frames > 0 && !g_app->mp_smoke_ready_sent) {
                    if (net_client_set_ready(g_app->net, true)) {
                        g_app->mp_smoke_ready_sent = true;
                    }
                }
                if (g_app->net->state == NET_STATE_IN_MATCH) {
                    mp_enter_client_match();
                } else if (g_app->net->state == NET_STATE_DISCONNECTED) {
                    if (g_app->mp_smoke_active && g_app->smoke_frames > 0) {
                        fprintf(stderr, "MP SMOKE FAIL: client disconnected (%s)\n", g_app->net->status_msg);
                        g_app->slog_errors++;
                        sapp_request_quit();
                        return;
                    }
                    (void)net_discovery_start(g_app->net);
                    set_screen(SCREEN_MP_MENU);
                }
            }
        } else if (g_app->screen == SCREEN_MP_RESULT) {
            if (g_app->net->role == NET_ROLE_HOST) {
                net_lobby_poll(g_app->net, (float)frame_sec);
            } else if (g_app->net->role == NET_ROLE_CLIENT) {
                net_client_step(g_app->net, &g_app->map, &g_app->world, &g_app->campaign, (float)frame_sec);
                if (g_app->net->state == NET_STATE_LOBBY) {
                    g_app->local_faction = g_app->net->local_faction & 1u;
                    set_screen(SCREEN_MP_LOBBY);
                }
            }
        }
    }

    if (g_app->game_mode == GAME_MODE_MULTIPLAYER &&
        (g_app->screen == SCREEN_PLAYING || g_app->screen == SCREEN_PAUSED) &&
        g_app->net) {
        g_app->view.sim_speed = 0.66f;
        g_app->view.paused = false;
        if (g_app->net->role == NET_ROLE_HOST) {
            double scaled_dt = frame_sec * 0.66;
            g_app->sim_accum += scaled_dt;
            if (g_app->sim_accum > 0.1) g_app->sim_accum = 0.1;
            int substeps = 0;
            while (g_app->sim_accum >= (double)UNIT_FIXED_DT && substeps < 4) {
                units_tick(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue, UNIT_FIXED_DT);
                campaign_tick(&g_app->campaign, &g_app->map, &g_app->world,
                              &g_app->astar, &g_app->queue, UNIT_FIXED_DT);
                g_app->mp_sim_tick++;
                g_app->sim_accum -= (double)UNIT_FIXED_DT;
                substeps++;
            }
            g_app->view.anim_time += (float)scaled_dt;
            net_host_step(g_app->net, &g_app->map, &g_app->world, &g_app->campaign,
                          &g_app->astar, &g_app->queue, (float)frame_sec, g_app->mp_sim_tick);
            if (g_app->net->state == NET_STATE_IN_MATCH) {
                campaign_outcome_t outcome = campaign_check_outcome_for(
                    &g_app->campaign, &g_app->map, g_app->local_faction);
                if (outcome != CAMP_OUTCOME_NONE) {
                    uint8_t winner = (outcome == CAMP_OUTCOME_VICTORY)
                                   ? (g_app->local_faction & 1u)
                                   : ((g_app->local_faction ^ 1u) & 1u);
                    (void)net_host_send_match_end(g_app->net, winner, NET_END_HQ_DESTROYED, &g_app->campaign);
                    set_screen(SCREEN_MP_RESULT);
                }
            } else if (g_app->net->state == NET_STATE_DISCONNECTED) {
                set_screen(SCREEN_MP_RESULT);
            }
        } else if (g_app->net->role == NET_ROLE_CLIENT) {
            net_client_step(g_app->net, &g_app->map, &g_app->world, &g_app->campaign, (float)frame_sec);
            net_client_tick_visuals(g_app->net, &g_app->map, &g_app->world, (float)frame_sec);
            g_app->view.anim_time += (float)(frame_sec * 0.66);
            if (g_app->net->state == NET_STATE_RESULT || g_app->net->state == NET_STATE_DISCONNECTED) {
                set_screen(SCREEN_MP_RESULT);
            } else if (g_app->net->state == NET_STATE_LOBBY) {
                set_screen(SCREEN_MP_LOBBY);
            }
        }
    } else if (g_app->screen == SCREEN_PLAYING && !g_app->view.paused) {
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

    osc_audio_emit_events_for(
        &g_app->audio, &g_app->world,
        g_app->view.cam_x, g_app->view.cam_y, g_app->view.zoom,
        (float)sapp_width(), (float)sapp_height(), now_sec, g_app->local_faction);

    if (g_app->audio.mode != AUDIO_MODE_MUTE) {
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
    mp_sync_view();
    render_frame(&g_app->render, &g_app->map, &g_app->world, &g_app->queue, &g_app->atlas, &g_app->view);

    if (!g_app->mp_smoke_active || g_app->screen == SCREEN_PLAYING) {
        g_app->rendered_frames++;
    } else if (g_app->smoke_frames > 0 && now_sec >= 25.0) {
        fprintf(stderr, "MP SMOKE TIMEOUT waiting in screen=%d status=%s\n",
                (int)g_app->screen, g_app->net ? g_app->net->status_msg : "");
        g_app->slog_errors++;
        sapp_request_quit();
        return;
    }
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

        case SAPP_EVENTTYPE_CHAR: {
            uint32_t ch = ev->char_code;
            if (ch < 32u || ch > 126u) break;
            if (g_app->mp_chat_open &&
                (g_app->screen == SCREEN_MP_LOBBY ||
                 (g_app->screen == SCREEN_PLAYING && g_app->game_mode == GAME_MODE_MULTIPLAYER))) {
                size_t len = strlen(g_app->mp_chat_draft);
                if (len + 1 < sizeof(g_app->mp_chat_draft)) {
                    g_app->mp_chat_draft[len] = (char)ch;
                    g_app->mp_chat_draft[len + 1] = '\0';
                    mp_sync_view();
                }
                break;
            }
            if (g_app->screen == SCREEN_MP_MENU && g_app->mp_input_focus == 1) {
                if (ch == 32u) break;
                size_t len = strlen(g_app->mp_callsign);
                if (len + 1 < sizeof(g_app->mp_callsign)) {
                    g_app->mp_callsign[len] = (char)ch;
                    g_app->mp_callsign[len + 1] = '\0';
                    mp_sync_view();
                }
            } else if (g_app->screen == SCREEN_MP_MENU && g_app->mp_input_focus == 2) {
                if (ch == 32u) break;
                size_t len = strlen(g_app->mp_join_addr);
                if (len + 1 < sizeof(g_app->mp_join_addr)) {
                    g_app->mp_join_addr[len] = (char)ch;
                    g_app->mp_join_addr[len + 1] = '\0';
                    mp_sync_view();
                }
            }
            break;
        }

        case SAPP_EVENTTYPE_KEY_DOWN: {
            /* Active opponent chat typing intercepts ALL keys (Enter sends, Esc cancels, Backspace deletes) */
            if (g_app->mp_chat_open &&
                (g_app->screen == SCREEN_MP_LOBBY ||
                 (g_app->screen == SCREEN_PLAYING && g_app->game_mode == GAME_MODE_MULTIPLAYER))) {
                if (ev->key_code == SAPP_KEYCODE_BACKSPACE) {
                    size_t len = strlen(g_app->mp_chat_draft);
                    if (len > 0) g_app->mp_chat_draft[len - 1] = '\0';
                    mp_sync_view();
                } else if (!ev->key_repeat &&
                           (ev->key_code == SAPP_KEYCODE_ENTER || ev->key_code == SAPP_KEYCODE_KP_ENTER)) {
                    if (g_app->mp_chat_draft[0] != '\0' && g_app->net) {
                        (void)net_send_chat(g_app->net, g_app->local_faction & 1u, g_app->mp_chat_draft);
                    }
                    g_app->mp_chat_draft[0] = '\0';
                    g_app->mp_chat_open = false;
                    mp_sync_view();
                } else if (!ev->key_repeat && ev->key_code == SAPP_KEYCODE_ESCAPE) {
                    g_app->mp_chat_draft[0] = '\0';
                    g_app->mp_chat_open = false;
                    mp_sync_view();
                }
                break;
            }

            /* Active text field editing on SCREEN_MP_MENU intercepts keys */
            if (g_app->screen == SCREEN_MP_MENU && g_app->mp_input_focus != 0) {
                char* field = (g_app->mp_input_focus == 1) ? g_app->mp_callsign : g_app->mp_join_addr;
                if (ev->key_code == SAPP_KEYCODE_BACKSPACE) {
                    size_t len = strlen(field);
                    if (len > 0) field[len - 1] = '\0';
                    mp_sync_view();
                } else if (!ev->key_repeat && ev->key_code == SAPP_KEYCODE_TAB) {
                    g_app->mp_input_focus = (g_app->mp_input_focus == 1) ? 2 : 1;
                    mp_sync_view();
                } else if (!ev->key_repeat &&
                           (ev->key_code == SAPP_KEYCODE_ENTER || ev->key_code == SAPP_KEYCODE_KP_ENTER)) {
                    int prev = g_app->mp_input_focus;
                    g_app->mp_input_focus = 0;
                    if (!g_app->mp_callsign[0]) snprintf(g_app->mp_callsign, sizeof(g_app->mp_callsign), "CMDR");
                    mp_sync_view();
                    if (prev == 2) handle_ui_action(UI_ACT_MP_JOIN);
                } else if (!ev->key_repeat && ev->key_code == SAPP_KEYCODE_ESCAPE) {
                    g_app->mp_input_focus = 0;
                    if (!g_app->mp_callsign[0]) snprintf(g_app->mp_callsign, sizeof(g_app->mp_callsign), "CMDR");
                    mp_sync_view();
                }
                break;
            }

            if (g_app->ctrl_down && ev->key_code == SAPP_KEYCODE_A &&
                g_app->screen == SCREEN_PLAYING) {
                const uint8_t lf = g_app->local_faction & 1u;
                for (int i = 0; i < MAX_UNITS; i++) {
                    unit_t* u = &g_app->world.units[i];
                    if (u->active && u->faction == lf) {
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
                if (g_app->screen == SCREEN_MP_LOBBY &&
                    (ev->key_code == SAPP_KEYCODE_ENTER || ev->key_code == SAPP_KEYCODE_KP_ENTER)) {
                    g_app->mp_chat_open = true;
                    g_app->mp_chat_draft[0] = '\0';
                    memset(g_app->keys, 0, sizeof(g_app->keys));
                    mp_sync_view();
                    break;
                }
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
                    case SAPP_KEYCODE_KP_ENTER:
                    case SAPP_KEYCODE_SPACE: {
                        int idx = ui_active_cursor_index();
                        if (idx >= 0) handle_ui_action(g_app->view.ui_buttons[idx].action);
                        break;
                    }
                    case SAPP_KEYCODE_ESCAPE:
                        if (g_app->screen == SCREEN_MISSION_SELECT || g_app->screen == SCREEN_BRIEFING ||
                            g_app->screen == SCREEN_MP_MENU) {
                            handle_ui_action(UI_ACT_BACK);
                        } else if (g_app->screen == SCREEN_MP_LOBBY) {
                            handle_ui_action(UI_ACT_MP_LEAVE);
                        } else if (g_app->screen == SCREEN_MP_RESULT) {
                            handle_ui_action(UI_ACT_MP_LEAVE);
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

            /* Enter opens opponent chat during live Multiplayer match */
            if (g_app->game_mode == GAME_MODE_MULTIPLAYER &&
                (ev->key_code == SAPP_KEYCODE_ENTER || ev->key_code == SAPP_KEYCODE_KP_ENTER)) {
                g_app->mp_chat_open = true;
                g_app->mp_chat_draft[0] = '\0';
                memset(g_app->keys, 0, sizeof(g_app->keys));
                mp_sync_view();
                break;
            }

            // Shared camera/HUD/audio keys (legal in Sandbox, Campaign, and Multiplayer)
            if (g_app->shift_down && ev->key_code == SAPP_KEYCODE_R) {
                if (g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                    net_cmd_t cmd;
                    memset(&cmd, 0, sizeof(cmd));
                    cmd.kind = (uint8_t)NET_CMD_RETREAT;
                    cmd.faction = g_app->local_faction & 1u;
                    cmd.unit_count = (uint16_t)mp_collect_selected_ids(cmd.unit_ids, NET_MAX_CMD_UNITS);
                    if (cmd.unit_count > 0u) mp_dispatch_cmd(&cmd);
                } else {
                    (void)units_order_retreat_to_repair(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);
                }
                break;
            }
            switch (ev->key_code) {
                case SAPP_KEYCODE_E:
                    g_app->view.show_enemy_ranges = !g_app->view.show_enemy_ranges;
                    break;
                case SAPP_KEYCODE_P:
                    g_app->view.path_mode = (g_app->view.path_mode + 1) % 3;
                    break;
                case SAPP_KEYCODE_U:
                    app_apply_audio_mode(osc_audio_cycle_mode(g_app->audio.mode), true);
                    break;
                case SAPP_KEYCODE_G:
                    g_app->view.show_grid = !g_app->view.show_grid;
                    break;
                case SAPP_KEYCODE_H:
                    g_app->view.show_hud = !g_app->view.show_hud;
                    break;
                case SAPP_KEYCODE_K:
                    if (g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                        net_cmd_t cmd;
                        memset(&cmd, 0, sizeof(cmd));
                        cmd.kind = (uint8_t)NET_CMD_EJECT;
                        cmd.faction = g_app->local_faction & 1u;
                        cmd.unit_count = (uint16_t)mp_collect_selected_ids(cmd.unit_ids, NET_MAX_CMD_UNITS);
                        if (cmd.unit_count > 0u) mp_dispatch_cmd(&cmd);
                    } else {
                        units_eject_garrison_selected(&g_app->world, &g_app->map);
                    }
                    break;
                case SAPP_KEYCODE_LEFT_BRACKET:
                    if (g_app->game_mode != GAME_MODE_MULTIPLAYER) {
                        g_app->view.sim_speed -= 0.10f;
                        if (g_app->view.sim_speed < 0.25f) g_app->view.sim_speed = 0.25f;
                    }
                    break;
                case SAPP_KEYCODE_RIGHT_BRACKET:
                    if (g_app->game_mode != GAME_MODE_MULTIPLAYER) {
                        g_app->view.sim_speed += 0.10f;
                        if (g_app->view.sim_speed > 2.00f) g_app->view.sim_speed = 2.00f;
                    }
                    break;
                case SAPP_KEYCODE_0:
                    if (g_app->game_mode != GAME_MODE_MULTIPLAYER) {
                        g_app->view.sim_speed = 0.66f;
                    }
                    break;
                case SAPP_KEYCODE_ESCAPE:
                    if (g_app->view.brush_mode != 0) g_app->view.brush_mode = 0;
                    else set_screen(SCREEN_PAUSED);
                    break;
                default: break;
            }

            if (g_app->game_mode == GAME_MODE_CAMPAIGN || g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                const uint8_t lf = g_app->local_faction & 1u;
                const bool is_mp = (g_app->game_mode == GAME_MODE_MULTIPLAYER);
                switch (ev->key_code) {
                    case SAPP_KEYCODE_TAB:
                        set_hq_selected(true);
                        break;
                    case SAPP_KEYCODE_R:
                        if (is_mp) {
                            net_cmd_t cmd;
                            memset(&cmd, 0, sizeof(cmd));
                            cmd.kind = (uint8_t)NET_CMD_RETREAT;
                            cmd.faction = lf;
                            cmd.unit_count = (uint16_t)mp_collect_selected_ids(cmd.unit_ids, NET_MAX_CMD_UNITS);
                            if (cmd.unit_count > 0u) mp_dispatch_cmd(&cmd);
                        } else {
                            (void)units_order_retreat_to_repair(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);
                        }
                        break;
                    case SAPP_KEYCODE_BACKSPACE:
                        if (is_mp) {
                            net_cmd_t cmd;
                            memset(&cmd, 0, sizeof(cmd));
                            cmd.kind = (uint8_t)NET_CMD_CANCEL;
                            cmd.faction = lf;
                            mp_dispatch_cmd(&cmd);
                        } else {
                            (void)campaign_hq_cancel_last(&g_app->campaign, 0u);
                        }
                        break;
                    case SAPP_KEYCODE_J: {
                        if (g_app->campaign.econ[lf].req >= 120.0f &&
                            g_app->world.air_cd[lf] <= 0.0f) {
                            iso_vec2_t iso = screen_to_iso(g_app->mouse_x, g_app->mouse_y);
                            iso_vec2_t wp = { 0 };
                            if (map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp)) {
                                if (is_mp) {
                                    net_cmd_t cmd;
                                    memset(&cmd, 0, sizeof(cmd));
                                    cmd.kind = (uint8_t)NET_CMD_AIRSTRIKE;
                                    cmd.faction = lf;
                                    cmd.fx = wp.x;
                                    cmd.fy = wp.y;
                                    mp_dispatch_cmd(&cmd);
                                } else if (units_call_airstrike(&g_app->world, &g_app->map, 0u, wp.x, wp.y)) {
                                    g_app->campaign.econ[0].req -= 120.0f;
                                }
                            }
                        }
                        break;
                    }
                    case SAPP_KEYCODE_SPACE:
                        if (!is_mp) {
                            g_app->view.paused = !g_app->view.paused;
                        }
                        break;
                    default:
                        if (kc >= (int)SAPP_KEYCODE_F1 && kc <= (int)SAPP_KEYCODE_F12) {
                            int slot = kc - (int)SAPP_KEYCODE_F1;
                            unit_kind_t kind = campaign_produce_kind(slot);
                            if (is_mp) {
                                net_cmd_t cmd;
                                memset(&cmd, 0, sizeof(cmd));
                                cmd.kind = (uint8_t)NET_CMD_PRODUCE;
                                cmd.faction = lf;
                                cmd.arg0 = (int16_t)kind;
                                mp_dispatch_cmd(&cmd);
                            } else {
                                (void)campaign_hq_enqueue(&g_app->campaign, &g_app->map,
                                                          &g_app->world, 0u, kind);
                            }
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
                                   (g_app->game_mode == GAME_MODE_CAMPAIGN ||
                                    g_app->game_mode == GAME_MODE_MULTIPLAYER));
            if (g_app->screen != SCREEN_PLAYING || in_campaign_ui) {
                int act = ui_hit_test(g_app->view.ui_buttons, g_app->view.ui_button_count,
                                      ev->mouse_x, ev->mouse_y);
                if (act >= 0) {
                    if (g_app->screen == SCREEN_MP_MENU &&
                        act != (int)UI_ACT_MP_FIELD_NAME && act != (int)UI_ACT_MP_FIELD_ADDR) {
                        g_app->mp_input_focus = 0;
                    }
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
                if (g_app->screen == SCREEN_MP_MENU) {
                    g_app->mp_input_focus = 0;
                    mp_sync_view();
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
                } else if ((g_app->game_mode == GAME_MODE_CAMPAIGN ||
                            g_app->game_mode == GAME_MODE_MULTIPLAYER) && g_app->view.hq_selected) {
                    iso_vec2_t iso = screen_to_iso(ev->mouse_x, ev->mouse_y);
                    iso_vec2_t wp = { 0 };
                    if (map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp)) {
                        int tx = (int)floorf(wp.x);
                        int ty = (int)floorf(wp.y);
                        if (tx < 0) tx = 0;
                        if (ty < 0) ty = 0;
                        if (tx >= g_app->map.w) tx = g_app->map.w - 1;
                        if (ty >= g_app->map.h) ty = g_app->map.h - 1;
                        if (g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                            net_cmd_t cmd;
                            memset(&cmd, 0, sizeof(cmd));
                            cmd.kind = (uint8_t)NET_CMD_RALLY;
                            cmd.faction = g_app->local_faction & 1u;
                            cmd.arg0 = (int16_t)tx;
                            cmd.arg1 = (int16_t)ty;
                            mp_dispatch_cmd(&cmd);
                        } else {
                            campaign_hq_set_rally(&g_app->campaign, &g_app->map, 0u, tx, ty);
                        }
                    }
                } else {
                    int bid = pick_building_at_screen(ev->mouse_x, ev->mouse_y);
                    if (g_app->game_mode == GAME_MODE_MULTIPLAYER) {
                        net_cmd_t cmd;
                        memset(&cmd, 0, sizeof(cmd));
                        cmd.faction = g_app->local_faction & 1u;
                        cmd.unit_count = (uint16_t)mp_collect_selected_ids(cmd.unit_ids, NET_MAX_CMD_UNITS);
                        if (cmd.unit_count > 0u) {
                            if (bid >= 0) {
                                cmd.kind = (uint8_t)NET_CMD_BLDG_INTERACT;
                                cmd.arg0 = (int16_t)bid;
                            } else {
                                iso_vec2_t iso = screen_to_iso(ev->mouse_x, ev->mouse_y);
                                iso_vec2_t wp = { 0 };
                                (void)map_screen_to_world_h(&g_app->map, iso.x, iso.y, &wp);
                                cmd.kind = (uint8_t)NET_CMD_MOVE;
                                cmd.arg0 = (int16_t)floorf(wp.x);
                                cmd.arg1 = (int16_t)floorf(wp.y);
                            }
                            mp_dispatch_cmd(&cmd);
                        }
                    } else if (bid >= 0) {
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
        /* Stop sokol_audio streaming thread BEFORE freeing g_app->synth */
        app_stop_saudio();
        if (g_app->net) {
            net_shutdown(g_app->net);
            free(g_app->net);
            g_app->net = NULL;
        }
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
        } else if (strcmp(argv[i], "--sc-audio") == 0) {
            g_cli_sc_audio = true;
        } else if (strcmp(argv[i], "--mp-host") == 0) {
            g_cli_mp_host = true;
            g_cli_mp_port = NET_DEFAULT_PORT;
        } else if (strncmp(argv[i], "--mp-host=", 10) == 0) {
            g_cli_mp_host = true;
            int p = atoi(argv[i] + 10);
            if (p > 0 && p <= 65535) g_cli_mp_port = (uint16_t)p;
        } else if (strncmp(argv[i], "--mp-join=", 10) == 0) {
            (void)mp_parse_ip_port(argv[i] + 10, g_cli_mp_join_ip, sizeof(g_cli_mp_join_ip), &g_cli_mp_join_port);
        } else if (strncmp(argv[i], "--mp-map=", 9) == 0) {
            int mm = atoi(argv[i] + 9);
            if (mm >= 0 && mm < CAMPAIGN_MISSION_COUNT) g_cli_mp_map = mm;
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
