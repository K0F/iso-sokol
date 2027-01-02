#include "render.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sokol_app.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include "iso.h"
#include "sprite.glsl.h"
#include "terrain.glsl.h"

#define PI_F 3.14159265358979323846f
#define TWO_PI_F 6.28318530717958647692f

static inline uint32_t abgr(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static inline uint8_t clamp_u8_f(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return (uint8_t)(v + 0.5f);
}

static inline uint32_t apply_frost_tint(uint32_t col, float freeze) {
    if (freeze <= 0.05f) return col;
    float f = freeze * 0.36f;
    uint8_t r = (uint8_t)(col & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t a = (uint8_t)((col >> 24) & 0xFFu);
    int rr = (int)((float)r * (1.0f - f) + 216.0f * f);
    int gg = (int)((float)g * (1.0f - f) + 228.0f * f);
    int bb = (int)((float)b * (1.0f - f) + 244.0f * f);
    if (rr > 255) rr = 255;
    if (gg > 255) gg = 255;
    if (bb > 255) bb = 255;
    return abgr((uint8_t)rr, (uint8_t)gg, (uint8_t)bb, a);
}

static inline uint32_t apply_fow_shade(uint32_t col, uint8_t fog) {
    if (fog == FOG_VISIBLE) return col;
    uint8_t r = (uint8_t)(col & 0xFFu);
    uint8_t g = (uint8_t)((col >> 8) & 0xFFu);
    uint8_t b = (uint8_t)((col >> 16) & 0xFFu);
    uint8_t a = (uint8_t)((col >> 24) & 0xFFu);
    if (fog == FOG_EXPLORED) {
        return abgr((uint8_t)((r * 112) >> 8), (uint8_t)((g * 118) >> 8), (uint8_t)((b * 134) >> 8), a);
    }
    return abgr((uint8_t)((r * 34) >> 8), (uint8_t)((g * 38) >> 8), (uint8_t)((b * 48) >> 8), a);
}

static inline uint8_t building_max_fog(const unit_world_t* w, uint8_t faction, const building_t* bl) {
    uint8_t mf = FOG_UNEXPLORED;
    for (int dy = 0; dy < (int)bl->h; dy++) {
        for (int dx = 0; dx < (int)bl->w; dx++) {
            uint8_t f = units_tile_fog(w, faction, bl->tx + dx, bl->ty + dy);
            if (f > mf) mf = f;
        }
    }
    return mf;
}

static inline void push_sprite(
    render_state_t* r, const atlas_t* atlas, sprite_id_t id,
    float iso_x, float iso_y, uint32_t color)
{
    if (r->inst_count >= r->inst_limit) return;
    const sprite_rect_t* sr = &atlas->rects[id];
    r->instances[r->inst_count++] = (sprite_instance_t){
        .x = iso_x - sr->pivot_x,
        .y = iso_y - sr->pivot_y,
        .w = sr->w,
        .h = sr->h,
        .u0 = sr->u0,
        .v0 = sr->v0,
        .u1 = sr->u1,
        .v1 = sr->v1,
        .color = color
    };
}

static inline void push_rect_px(
    render_state_t* r, const atlas_t* atlas,
    float x, float y, float w, float h, uint32_t color)
{
    if (r->inst_count >= r->inst_limit) return;
    const sprite_rect_t* sr = &atlas->rects[SPR_WHITE_PX];
    r->instances[r->inst_count++] = (sprite_instance_t){
        .x = x,
        .y = y,
        .w = w,
        .h = h,
        .u0 = sr->u0,
        .v0 = sr->v0,
        .u1 = sr->u1,
        .v1 = sr->v1,
        .color = color
    };
}

// Native 1:1 pixel-exact Semplice Regular 8px text renderer using the instanced atlas pipeline
static void push_semplice_text(
    render_state_t* r, const atlas_t* atlas,
    float x, float y, const char* text, uint32_t color)
{
    float cx = floorf(x);
    float cy = floorf(y);
    for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
        unsigned char ch = *p;
        if (ch == '\n') {
            cx = floorf(x);
            cy += (float)ATLAS_FONT_LINE_H;
            continue;
        }
        if (ch < ATLAS_FONT_FIRST || ch >= ATLAS_FONT_FIRST + ATLAS_FONT_COUNT) {
            cx += 4.0f;
            continue;
        }
        int gi = (int)ch - ATLAS_FONT_FIRST;
        if (gi > 0 && r->inst_count < r->inst_limit) {
            const sprite_rect_t* sr = &atlas->rects[SPR_FONT_BASE + gi];
            r->instances[r->inst_count++] = (sprite_instance_t){
                .x = cx + (float)atlas->font_xoff[gi],
                .y = cy + (float)atlas->font_yoff[gi],
                .w = sr->w,
                .h = sr->h,
                .u0 = sr->u0,
                .v0 = sr->v0,
                .u1 = sr->u1,
                .v1 = sr->v1,
                .color = color
            };
        }
        cx += (float)atlas->font_adv[gi];
    }
}

// Integer-scaled Semplice Regular 8px text for crisp retro menu/HUD typography
static void push_semplice_text_scaled(
    render_state_t* r, const atlas_t* atlas,
    float x, float y, const char* text, uint32_t color, int scale)
{
    if (scale < 1) scale = 1;
    if (scale > 3) scale = 3;
    float cx = floorf(x);
    float cy = floorf(y);
    float sc = (float)scale;
    for (const unsigned char* p = (const unsigned char*)text; *p; p++) {
        unsigned char ch = *p;
        if (ch == '\n') {
            cx = floorf(x);
            cy += (float)ATLAS_FONT_LINE_H * sc;
            continue;
        }
        if (ch < ATLAS_FONT_FIRST || ch >= ATLAS_FONT_FIRST + ATLAS_FONT_COUNT) {
            cx += 4.0f * sc;
            continue;
        }
        int gi = (int)ch - ATLAS_FONT_FIRST;
        if (gi > 0 && r->inst_count < r->inst_limit) {
            const sprite_rect_t* sr = &atlas->rects[SPR_FONT_BASE + gi];
            r->instances[r->inst_count++] = (sprite_instance_t){
                .x = cx + (float)atlas->font_xoff[gi] * sc,
                .y = cy + (float)atlas->font_yoff[gi] * sc,
                .w = sr->w * sc,
                .h = sr->h * sc,
                .u0 = sr->u0,
                .v0 = sr->v0,
                .u1 = sr->u1,
                .v1 = sr->v1,
                .color = color
            };
        }
        cx += (float)atlas->font_adv[gi] * sc;
    }
}

static char s_ui_labels[32][96];

static void ui_btn_push(
    render_view_t* view, float x, float y, float w, float h,
    ui_action_t action, const char* label, bool enabled)
{
    int i = view->ui_button_count;
    if (i >= (int)(sizeof(view->ui_buttons) / sizeof(view->ui_buttons[0]))) return;
    view->ui_buttons[i] = (ui_button_t){
        .x = x, .y = y, .w = w, .h = h,
        .action = (int)action, .label = label, .enabled = enabled
    };
    view->ui_button_count = i + 1;
}

// Shared button layout used by both render.c drawing and main.c hit-testing (zero click drift)
void render_build_ui(
    render_view_t* view, const map_t* m, const unit_world_t* w, float vp_w, float vp_h)
{
    if (!view) return;
    view->ui_button_count = 0;
    const campaign_t* c = view->campaign;
    const net_session_t* net = view->net;
    app_screen_t scr = (app_screen_t)view->screen;
    const uint8_t lf = view->local_faction & 1u;
    bool is_tactical_mode = (view->game_mode == GAME_MODE_CAMPAIGN ||
                             view->game_mode == GAME_MODE_MULTIPLAYER);

    if (scr == SCREEN_PLAYING && !is_tactical_mode) return;

    if (scr == SCREEN_PLAYING && c) {
        const faction_econ_t* e = &c->econ[lf];
        bool hq_alive = (e->hq_bldg_id >= 0 && m && e->hq_bldg_id < m->building_count &&
                         m->buildings[e->hq_bldg_id].active && m->buildings[e->hq_bldg_id].hp > 0.0f);
        int pop = 0;
        if (w) {
            for (int i = 0; i < MAX_UNITS; i++) {
                if (w->units[i].active && w->units[i].faction == lf) pop++;
            }
        }
        ui_btn_push(view, vp_w - 74.0f, 6.0f, 66.0f, 18.0f,
                    UI_ACT_HQ_SELECT, "[HQ] TAB", hq_alive);

        int sel_count = 0;
        if (w) {
            for (int i = 0; i < MAX_UNITS; i++) {
                if (w->units[i].active && w->units[i].selected) sel_count++;
            }
        }
        if (!view->hq_selected && sel_count > 0) return;

        float gap = 4.0f;
        float card_w = (vp_w - 16.0f - gap * 11.0f) / 12.0f;
        if (card_w < 42.0f) card_w = 42.0f;
        float card_y = vp_h - 34.0f;
        int total_q = campaign_total_queued(e);
        for (int i = 0; i < CAMP_PRODUCE_COUNT; i++) {
            unit_kind_t kind = campaign_produce_kind(i);
            uint32_t cost = campaign_unit_cost(kind);
            int br = campaign_unit_branch(kind);
            int br_q_count = e->queue_count;
            if (e->prod_split) {
                if (br == PROD_BRANCH_BARRACKS) br_q_count = e->barracks_q.count;
                else if (br == PROD_BRANCH_TANK_FACTORY) br_q_count = e->tank_q.count;
            }
            bool br_ok = campaign_branch_alive(c, m, lf, br);
            bool can = hq_alive && br_ok && br_q_count < HQ_QUEUE_MAX &&
                       e->req >= (float)cost && pop + total_q < e->pop_cap;
            int idx = view->ui_button_count;
            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]), "F%d %s %u",
                     i + 1, campaign_produce_label(i), (unsigned)cost);
            ui_btn_push(view, 8.0f + (float)i * (card_w + gap), card_y, card_w, 30.0f,
                        (ui_action_t)(UI_ACT_PRODUCE_0 + i), s_ui_labels[idx], can);
        }
        ui_btn_push(view, vp_w - 132.0f, vp_h - 56.0f, 124.0f, 18.0f,
                    UI_ACT_CANCEL_QUEUE, "BSP: CANCEL Q", total_q > 0);
        return;
    }

    float pw = (vp_w - 48.0f < 760.0f) ? (vp_w - 48.0f) : 760.0f;
    if (pw < 260.0f) pw = 260.0f;
    float bx = (vp_w - pw) * 0.5f;
    float bw = pw - 80.0f;
    float mx = (vp_w - bw) * 0.5f;
    float bh = 38.0f;
    float gap = 10.0f;
    int idx = 0;

    switch (scr) {
        case SCREEN_MAIN_MENU: {
            float m_bh = 36.0f;
            float m_gap = 8.0f;
            float by = vp_h * 0.27f;
            int cont_m = 1;
            if (c) {
                cont_m = c->current_mission + 1;
                if (cont_m < 1) cont_m = 1;
                if (cont_m > CAMPAIGN_MISSION_COUNT) cont_m = CAMPAIGN_MISSION_COUNT;
            }
            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                     "CONTINUE CAMPAIGN  OP.%02d (%d VET)", cont_m, c ? c->roster_count : 0);
            bool has_save = c && (c->unlocked_mission > 0 || c->missions_won > 0 || c->roster_count > 0);
            ui_btn_push(view, mx, by, bw, m_bh, UI_ACT_CONTINUE, s_ui_labels[idx], has_save);
            idx++;
            ui_btn_push(view, mx, by + (float)idx++ * (m_bh + m_gap), bw, m_bh,
                        UI_ACT_NEW_CAMPAIGN, "NEW CAMPAIGN", true);
            ui_btn_push(view, mx, by + (float)idx++ * (m_bh + m_gap), bw, m_bh,
                        UI_ACT_MISSION_SELECT, "MISSION SELECT", true);
            ui_btn_push(view, mx, by + (float)idx++ * (m_bh + m_gap), bw, m_bh,
                        UI_ACT_MULTIPLAYER, "MULTIPLAYER  (LAN / IP)", true);
            ui_btn_push(view, mx, by + (float)idx++ * (m_bh + m_gap), bw, m_bh,
                        UI_ACT_SANDBOX, "SANDBOX BATTLE", true);
            ui_btn_push(view, mx, by + (float)idx++ * (m_bh + m_gap), bw, m_bh,
                        UI_ACT_QUIT, "QUIT", true);
            break;
        }
        case SCREEN_MISSION_SELECT: {
            float by = vp_h * 0.20f;
            static const char* k_wnames[4] = { "CLEAR", "RAIN", "FOG", "STORM" };
            for (int i = 0; i < CAMPAIGN_MISSION_COUNT; i++) {
                const campaign_mission_t* ms = campaign_get_mission(i);
                int wni = (ms->weather < 4u) ? (int)ms->weather : 0;
                const char* badge = (c && c->missions_won > i) ? "DONE" :
                                    ((c && i <= c->unlocked_mission) ? "OPEN" : "LOCK");
                snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                         "OP.%02d %-17s %dx%d %s %+3.0fC EHQ:%4.0f [%s]",
                         i + 1, ms->title + 6, ms->map_w, ms->map_h,
                         k_wnames[wni], ms->temp_c, ms->enemy_hq_hp, badge);
                bool unlocked = c && (i <= c->unlocked_mission);
                ui_btn_push(view, bx + 20.0f, by + (float)i * (bh + 8.0f), pw - 40.0f, bh,
                            (ui_action_t)(UI_ACT_MISSION_0 + i), s_ui_labels[idx], unlocked);
                idx++;
            }
            float back_y = by + (float)CAMPAIGN_MISSION_COUNT * (bh + 8.0f) + 12.0f;
            ui_btn_push(view, mx, back_y, bw, bh, UI_ACT_BACK, "BACK", true);
            break;
        }
        case SCREEN_BRIEFING: {
            float by = vp_h * 0.66f;
            ui_btn_push(view, mx, by, bw, bh, UI_ACT_DEPLOY, "DEPLOY  [ENTER]", true);
            ui_btn_push(view, mx, by + bh + gap, bw, bh, UI_ACT_BACK, "BACK  [ESC]", true);
            break;
        }
        case SCREEN_PAUSED: {
            float by = vp_h * 0.42f;
            ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                        UI_ACT_RESUME, "RESUME  [ESC]", true);
            if (view->game_mode == GAME_MODE_MULTIPLAYER) {
                ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                            UI_ACT_MP_LEAVE, "LEAVE MATCH", true);
                ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                            UI_ACT_QUIT, "QUIT", true);
            } else {
                if (view->game_mode == GAME_MODE_CAMPAIGN) {
                    ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                                UI_ACT_RESTART, "RESTART MISSION", true);
                }
                ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                            UI_ACT_MAIN_MENU, "MAIN MENU", true);
                ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                            UI_ACT_QUIT, "QUIT", true);
            }
            break;
        }
        case SCREEN_VICTORY: {
            float by = vp_h * 0.57f;
            bool done = c && c->campaign_completed;
            ui_btn_push(view, mx, by, bw, bh,
                        done ? UI_ACT_MAIN_MENU : UI_ACT_NEXT_MISSION,
                        done ? "CAMPAIGN COMPLETE - MAIN MENU" : "NEXT MISSION  [ENTER]", true);
            ui_btn_push(view, mx, by + bh + gap, bw, bh, UI_ACT_RETRY, "REPLAY MISSION", true);
            ui_btn_push(view, mx, by + (float)2 * (bh + gap), bw, bh,
                        UI_ACT_MAIN_MENU, "MAIN MENU", true);
            break;
        }
        case SCREEN_DEFEAT: {
            float by = vp_h * 0.57f;
            ui_btn_push(view, mx, by, bw, bh, UI_ACT_RETRY, "RETRY MISSION  [ENTER]", true);
            ui_btn_push(view, mx, by + bh + gap, bw, bh, UI_ACT_MAIN_MENU, "MAIN MENU", true);
            break;
        }
        case SCREEN_MP_MENU: {
            float py = 32.0f;
            float row_w = pw - 64.0f;
            float rx = bx + 32.0f;
            float y = py + 92.0f;
            const char* cname = (view->mp_callsign && view->mp_callsign[0]) ? view->mp_callsign : "CMDR";
            const char* jaddr = (view->mp_join_addr) ? view->mp_join_addr : "127.0.0.1:27450";

            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                     "CALLSIGN: %s%s", cname, (view->mp_input_focus == 1) ? "_" : "");
            ui_btn_push(view, rx, y, row_w, 30.0f, UI_ACT_MP_FIELD_NAME, s_ui_labels[idx], true);
            idx++;
            y += 38.0f;

            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                     "JOIN IP:PORT: %s%s", jaddr, (view->mp_input_focus == 2) ? "_" : "");
            ui_btn_push(view, rx, y, row_w, 30.0f, UI_ACT_MP_FIELD_ADDR, s_ui_labels[idx], true);
            idx++;
            y += 40.0f;

            float half_w = (row_w - 10.0f) * 0.5f;
            ui_btn_push(view, rx, y, half_w, 34.0f,
                        UI_ACT_MP_HOST, "HOST MATCH  (TCP 27450)", true);
            ui_btn_push(view, rx + half_w + 10.0f, y, half_w, 34.0f,
                        UI_ACT_MP_JOIN, "JOIN DIRECT", true);
            y += 58.0f;

            for (int i = 0; i < NET_MAX_LAN_HOSTS; i++) {
                const net_lan_host_t* h = (net && i < NET_MAX_LAN_HOSTS) ? &net->lan_hosts[i] : NULL;
                if (h && h->active) {
                    const campaign_mission_t* ms = campaign_get_mission((int)h->mission_idx);
                    snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                             "LAN: %-14s  %s:%u  %s  FOW:%s  [%u/%u]",
                             h->name, h->ip, (unsigned)h->port,
                             ms ? ms->title : "OP.01",
                             h->fow_enabled ? "ON" : "OFF",
                             (unsigned)h->players_cur, (unsigned)h->players_max);
                    ui_btn_push(view, rx, y + (float)i * 34.0f, row_w, 28.0f,
                                (ui_action_t)(UI_ACT_MP_LAN_0 + i), s_ui_labels[idx], true);
                } else {
                    snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                             "%s", (i == 0) ? "--- LISTENING FOR LAN HOSTS (UDP 27451) ---" : "--- EMPTY SLOT ---");
                    ui_btn_push(view, rx, y + (float)i * 34.0f, row_w, 28.0f,
                                (ui_action_t)(UI_ACT_MP_LAN_0 + i), s_ui_labels[idx], false);
                }
                idx++;
            }
            y += (float)NET_MAX_LAN_HOSTS * 34.0f + 16.0f;
            ui_btn_push(view, rx, y, row_w, 34.0f, UI_ACT_BACK, "BACK  [ESC]", true);
            break;
        }
        case SCREEN_MP_LOBBY: {
            float py = 32.0f;
            float row_w = pw - 64.0f;
            float rx = bx + 32.0f;
            bool is_host = (net && net->role == NET_ROLE_HOST) || view->mp_is_host;
            int midx = net ? net->lobby.mission_idx : 0;
            const campaign_mission_t* ms = campaign_get_mission(midx);
            uint8_t hf = net ? net->lobby.host_faction : 0u;
            bool fow = net ? net->lobby.fow_enabled : true;

            float y = py + 150.0f;
            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                     "MAP: %s (%dx%d)%s",
                     ms ? ms->title : "OP.01",
                     ms ? ms->map_w : 128, ms ? ms->map_h : 128,
                     is_host ? "  [CLICK TO CYCLE]" : "");
            ui_btn_push(view, rx, y, row_w, 30.0f, UI_ACT_MP_MAP_CYCLE, s_ui_labels[idx], is_host);
            idx++;
            y += 36.0f;

            float half_w = (row_w - 10.0f) * 0.5f;
            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                     "HOST SIDE: %s%s", (hf == 0u) ? "WEST (OLIVE)" : "EAST (CRIMSON)",
                     is_host ? "  [SWAP]" : "");
            ui_btn_push(view, rx, y, half_w, 30.0f, UI_ACT_MP_SWAP_SIDES, s_ui_labels[idx], is_host);
            idx++;

            snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                     "FOG OF WAR: %s%s", fow ? "ON" : "OFF", is_host ? "  [TOGGLE]" : "");
            ui_btn_push(view, rx + half_w + 10.0f, y, half_w, 30.0f, UI_ACT_MP_TOGGLE_FOW, s_ui_labels[idx], is_host);
            idx++;
            y += 40.0f;

            if (is_host) {
                bool can_start = net && net->lobby.client_connected && net->lobby.client_ready;
                ui_btn_push(view, rx, y, half_w, 34.0f, UI_ACT_MP_START,
                            can_start ? "START MATCH" : "WAITING FOR OPPONENT READY", can_start);
            } else {
                bool ready = net && net->lobby.client_ready;
                bool in_lob = net && net->state == NET_STATE_LOBBY;
                snprintf(s_ui_labels[idx], sizeof(s_ui_labels[idx]),
                         "%s", ready ? "READY: YES  [CLICK TO UNREADY]" : "READY: NO   [CLICK WHEN READY]");
                ui_btn_push(view, rx, y, half_w, 34.0f, UI_ACT_MP_READY, s_ui_labels[idx], in_lob);
                idx++;
            }
            ui_btn_push(view, rx + half_w + 10.0f, y, half_w, 34.0f,
                        UI_ACT_MP_LEAVE, "LEAVE LOBBY", true);
            break;
        }
        case SCREEN_MP_RESULT: {
            float by = vp_h * 0.54f;
            bool is_host = (net && net->role == NET_ROLE_HOST) || view->mp_is_host;
            bool can_rematch = is_host && net &&
                               net->end_reason == NET_END_HQ_DESTROYED &&
                               net->state == NET_STATE_RESULT &&
                               net->lobby.client_connected && net->peer_sock >= 0;
            if (can_rematch) {
                ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                            UI_ACT_MP_RETURN_LOBBY, "RETURN TO LOBBY  (REMATCH)", true);
            }
            ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                        UI_ACT_MP_LEAVE, "MULTIPLAYER MENU", true);
            ui_btn_push(view, mx, by + (float)(idx++) * (bh + gap), bw, bh,
                        UI_ACT_MAIN_MENU, "MAIN MENU", true);
            break;
        }
        default: break;
    }
}

static void shell_sort_items(render_sort_item_t* arr, int n) {
    for (int gap = n >> 1; gap > 0; gap >>= 1) {
        for (int i = gap; i < n; i++) {
            render_sort_item_t key = arr[i];
            int j = i;
            while (j >= gap && arr[j - gap].depth > key.depth) {
                arr[j] = arr[j - gap];
                j -= gap;
            }
            arr[j] = key;
        }
    }
}

void render_init(render_state_t* r, const atlas_t* atlas) {
    memset(r, 0, sizeof(*r));

    const float quad_verts[8] = {
        0.0f, 0.0f,
        1.0f, 0.0f,
        1.0f, 1.0f,
        0.0f, 1.0f
    };
    const uint16_t quad_indices[6] = { 0, 1, 2, 0, 2, 3 };

    r->quad_vb = sg_make_buffer(&(sg_buffer_desc){
        .usage.vertex_buffer = true,
        .data = SG_RANGE(quad_verts),
        .label = "sprite-quad-vb"
    });
    r->quad_ib = sg_make_buffer(&(sg_buffer_desc){
        .usage.index_buffer = true,
        .data = SG_RANGE(quad_indices),
        .label = "sprite-quad-ib"
    });
    r->inst_vb = sg_make_buffer(&(sg_buffer_desc){
        .size = RENDER_MAX_INSTANCES * sizeof(sprite_instance_t),
        .usage = {
            .vertex_buffer = true,
            .write_transient = true
        },
        .label = "sprite-inst-vb"
    });
    r->terrain_vb = sg_make_buffer(&(sg_buffer_desc){
        .size = RENDER_MAX_TERRAIN_VERTS * sizeof(terrain_vtx_t),
        .usage = {
            .vertex_buffer = true,
            .write_transient = true
        },
        .label = "terrain-mesh-vb"
    });
    r->terrain_ib = sg_make_buffer(&(sg_buffer_desc){
        .size = RENDER_MAX_TERRAIN_INDICES * sizeof(uint32_t),
        .usage = {
            .index_buffer = true,
            .write_transient = true
        },
        .label = "terrain-mesh-ib"
    });

    r->atlas_img = sg_make_image(&(sg_image_desc){
        .width = ATLAS_W,
        .height = ATLAS_H,
        .pixel_format = SG_PIXELFORMAT_RGBA8,
        .data = {
            .ptr = atlas->pixels,
            .size = sizeof(atlas->pixels)
        },
        .label = "sprite-atlas-img"
    });
    r->atlas_view = sg_make_view(&(sg_view_desc){
        .texture.image = r->atlas_img,
        .label = "sprite-atlas-view"
    });
    r->atlas_smp = sg_make_sampler(&(sg_sampler_desc){
        .min_filter = SG_FILTER_NEAREST,
        .mag_filter = SG_FILTER_NEAREST,
        .wrap_u = SG_WRAP_CLAMP_TO_EDGE,
        .wrap_v = SG_WRAP_CLAMP_TO_EDGE,
        .label = "sprite-atlas-smp"
    });

    sg_shader shd = sg_make_shader(sprite_sprite_shader_desc(sg_query_backend()));

    r->pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = shd,
        .index_type = SG_INDEXTYPE_UINT16,
        .layout = {
            .buffers = {
                [0] = { .stride = 2 * (int)sizeof(float) },
                [1] = {
                    .stride = (int)sizeof(sprite_instance_t),
                    .step_func = SG_VERTEXSTEP_PER_INSTANCE
                }
            },
            .attrs = {
                [ATTR_sprite_sprite_quad_pos] = {
                    .buffer_index = 0,
                    .offset = 0,
                    .format = SG_VERTEXFORMAT_FLOAT2
                },
                [ATTR_sprite_sprite_inst_pos_size] = {
                    .buffer_index = 1,
                    .offset = (int)offsetof(sprite_instance_t, x),
                    .format = SG_VERTEXFORMAT_FLOAT4
                },
                [ATTR_sprite_sprite_inst_uv] = {
                    .buffer_index = 1,
                    .offset = (int)offsetof(sprite_instance_t, u0),
                    .format = SG_VERTEXFORMAT_FLOAT4
                },
                [ATTR_sprite_sprite_inst_color] = {
                    .buffer_index = 1,
                    .offset = (int)offsetof(sprite_instance_t, color),
                    .format = SG_VERTEXFORMAT_UBYTE4N
                }
            }
        },
        .colors[0] = {
            .blend = {
                .enabled = true,
                .src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA,
                .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA,
                .src_factor_alpha = SG_BLENDFACTOR_ONE,
                .dst_factor_alpha = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA
            }
        },
        .label = "sprite-instanced-pip"
    });

    sg_shader tshd = sg_make_shader(terrain_terrain_shader_desc(sg_query_backend()));
    r->terrain_pip = sg_make_pipeline(&(sg_pipeline_desc){
        .shader = tshd,
        .index_type = SG_INDEXTYPE_UINT32,
        .layout = {
            .buffers = {
                [0] = { .stride = (int)sizeof(terrain_vtx_t) }
            },
            .attrs = {
                [ATTR_terrain_terrain_pos] = {
                    .buffer_index = 0,
                    .offset = (int)offsetof(terrain_vtx_t, x),
                    .format = SG_VERTEXFORMAT_FLOAT2
                },
                [ATTR_terrain_terrain_uv] = {
                    .buffer_index = 0,
                    .offset = (int)offsetof(terrain_vtx_t, u),
                    .format = SG_VERTEXFORMAT_FLOAT2
                },
                [ATTR_terrain_terrain_color] = {
                    .buffer_index = 0,
                    .offset = (int)offsetof(terrain_vtx_t, color),
                    .format = SG_VERTEXFORMAT_UBYTE4N
                }
            }
        },
        .label = "terrain-mesh-pip"
    });

    // Somber overcast slate background (#16191d)
    r->pass_action = (sg_pass_action){
        .colors[0] = {
            .load_action = SG_LOADACTION_CLEAR,
            .clear_value = { 0.086f, 0.098f, 0.114f, 1.0f }
        }
    };

    sgl_setup(&(sgl_desc_t){
        .max_vertices = 262144,
        .max_commands = 8192,
        .logger.func = slog_func
    });

    r->overlay_pip = sgl_make_pipeline(&(sg_pipeline_desc){
        .colors[0].blend = {
            .enabled = true,
            .src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA,
            .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA
        }
    });
}

void render_shutdown(render_state_t* r) {
    sgl_shutdown();
    sg_destroy_pipeline(r->terrain_pip);
    sg_destroy_pipeline(r->pip);
    sg_destroy_sampler(r->atlas_smp);
    sg_destroy_view(r->atlas_view);
    sg_destroy_image(r->atlas_img);
    sg_destroy_buffer(r->terrain_ib);
    sg_destroy_buffer(r->terrain_vb);
    sg_destroy_buffer(r->inst_vb);
    sg_destroy_buffer(r->quad_ib);
    sg_destroy_buffer(r->quad_vb);
}

static uint32_t faction_rgb_tint(uint8_t faction, bool low_supply, uint8_t alpha) {
    uint8_t r, g, b;
    if (faction == 0u) {
        r = 178; g = 198; b = 128; /* muted military olive */
    } else {
        r = 214; g = 122; b = 114; /* muted crimson-rust */
    }
    if (low_supply) {
        r = (uint8_t)((r * 3) / 4);
        g = (uint8_t)((g * 3) / 4);
        b = (uint8_t)((b * 3) / 4);
    }
    return abgr(r, g, b, alpha);
}

static uint32_t track_terrain_tint(uint8_t terrain, uint8_t is_supply_truck) {
    uint8_t a = is_supply_truck ? 115u : 185u;
    switch ((terrain_t)terrain) {
        case TERRAIN_MUD:    return abgr(34, 24, 16, (uint8_t)(a + 45u > 235u ? 235u : a + 45u));
        case TERRAIN_SAND:   return abgr(96, 82, 58, a);
        case TERRAIN_GRASS:
        case TERRAIN_FOREST: return abgr(42, 52, 32, a);
        case TERRAIN_RUBBLE: return abgr(48, 44, 42, a);
        case TERRAIN_ROAD:
        case TERRAIN_DEPOT:  return abgr(38, 38, 40, (uint8_t)(a / 2u));
        default:             return abgr(44, 48, 40, a);
    }
}

static bool render_tile_touches_water_orth(const map_t* m, int tx, int ty) {
    static const int dx[4] = { 1, -1, 0, 0 };
    static const int dy[4] = { 0, 0, 1, -1 };
    for (int k = 0; k < 4; k++) {
        int nx = tx + dx[k], ny = ty + dy[k];
        if (map_in_bounds(m, nx, ny) && m->terrain[ny * m->w + nx] == TERRAIN_WATER) return true;
    }
    return false;
}

static sprite_id_t mesh_tile_sprite(const map_t* m, int tx, int ty, const float ch[4], uint32_t* out_tint) {
    uint32_t tint = abgr(236, 238, 242, 255); /* subtle cool somber wash */
    int idx = ty * m->w + tx;
    terrain_t t = (terrain_t)m->terrain[idx];
    uint8_t var = m->variant[idx];
    sprite_id_t sid = SPR_MESH_GRASS0;

    float min_c = ch[0], max_c = ch[0];
    for (int k = 1; k < 4; k++) {
        if (ch[k] < min_c) min_c = ch[k];
        if (ch[k] > max_c) max_c = ch[k];
    }
    float span_c = max_c - min_c;
    bool steep_natural = (span_c > 1.15f) && (t == TERRAIN_GRASS || t == TERRAIN_SAND || t == TERRAIN_MUD);

    if (steep_natural) {
        sid = (max_c >= 4.2f || (var & 3u) == 0u) ? SPR_MESH_SLOPE_ROCK : SPR_MESH_SLOPE_EARTH;
        *out_tint = tint;
        return sid;
    }

    switch (t) {
        case TERRAIN_ROAD: {
            if (render_tile_touches_water_orth(m, tx, ty)) {
                sid = SPR_MESH_ROAD3;
            } else {
                int rnb = 0;
                if (map_in_bounds(m, tx - 1, ty) && m->terrain[ty * m->w + (tx - 1)] == TERRAIN_ROAD) rnb++;
                if (map_in_bounds(m, tx + 1, ty) && m->terrain[ty * m->w + (tx + 1)] == TERRAIN_ROAD) rnb++;
                if (map_in_bounds(m, tx, ty - 1) && m->terrain[(ty - 1) * m->w + tx] == TERRAIN_ROAD) rnb++;
                if (map_in_bounds(m, tx, ty + 1) && m->terrain[(ty + 1) * m->w + tx] == TERRAIN_ROAD) rnb++;
                if (rnb <= 2) sid = SPR_MESH_ROAD2; /* narrow rural dirt/gravel track */
                else sid = (var & 1u) ? SPR_MESH_ROAD1 : SPR_MESH_ROAD0; /* paved avenue/cobbles */
            }
            break;
        }
        case TERRAIN_DEPOT:
            for (int d = 0; d < m->depot_count; d++) {
                if (m->depots[d].tx == tx && m->depots[d].ty == ty) {
                    if (m->depots[d].faction == 0u) tint = abgr(206, 228, 198, 255);
                    else if (m->depots[d].faction == 1u) tint = abgr(236, 196, 192, 255);
                    break;
                }
            }
            sid = SPR_MESH_DEPOT;
            break;
        case TERRAIN_GRASS:
        case TERRAIN_ROCK: {
            static const sprite_id_t k_grass[4] = { SPR_MESH_GRASS0, SPR_MESH_GRASS1, SPR_MESH_GRASS2, SPR_MESH_GRASS3 };
            sid = (t == TERRAIN_ROCK) ? SPR_MESH_SLOPE_ROCK : k_grass[var & 3u];
            break;
        }
        case TERRAIN_SAND: {
            static const sprite_id_t k_sand[3] = { SPR_MESH_SAND0, SPR_MESH_SAND1, SPR_MESH_SAND2 };
            sid = k_sand[var % 3u];
            break;
        }
        case TERRAIN_MUD: {
            static const sprite_id_t k_mud[3] = { SPR_MESH_MUD0, SPR_MESH_MUD1, SPR_MESH_MUD2 };
            sid = k_mud[var % 3u];
            break;
        }
        case TERRAIN_WATER:
            if (map_is_river_frozen(m) && m->ice_broken[idx] == 0u) {
                sid = (var & 1u) ? SPR_MESH_ICE1 : SPR_MESH_ICE0;
                *out_tint = abgr(240, 246, 255, 255);
                return sid;
            }
            sid = (var & 1u) ? SPR_MESH_WATER1 : SPR_MESH_WATER0;
            *out_tint = abgr(225, 232, 240, 255);
            return sid;
        case TERRAIN_FOREST: {
            static const sprite_id_t k_ff[3] = { SPR_MESH_FOREST0, SPR_MESH_FOREST1, SPR_MESH_FOREST2 };
            sid = k_ff[var % 3u];
            break;
        }
        case TERRAIN_RUBBLE: {
            static const sprite_id_t k_rub[3] = { SPR_MESH_RUBBLE0, SPR_MESH_RUBBLE1, SPR_MESH_RUBBLE2 };
            sid = k_rub[var % 3u];
            break;
        }
        case TERRAIN_TRENCH: {
            bool nb_n = map_in_bounds(m, tx, ty - 1) && m->terrain[(ty - 1) * m->w + tx] == TERRAIN_TRENCH;
            bool nb_s = map_in_bounds(m, tx, ty + 1) && m->terrain[(ty + 1) * m->w + tx] == TERRAIN_TRENCH;
            bool nb_w = map_in_bounds(m, tx - 1, ty) && m->terrain[ty * m->w + (tx - 1)] == TERRAIN_TRENCH;
            bool nb_e = map_in_bounds(m, tx + 1, ty) && m->terrain[ty * m->w + (tx + 1)] == TERRAIN_TRENCH;
            bool ns = nb_n || nb_s;
            bool ew = nb_w || nb_e;
            if (ns && ew) sid = SPR_MESH_TRENCH_HUB;
            else if (ns)  sid = SPR_MESH_TRENCH_NS;
            else if (ew)  sid = SPR_MESH_TRENCH_EW;
            else          sid = SPR_MESH_TRENCH_PIT;
            break;
        }
        default:
            sid = SPR_MESH_GRASS0;
            break;
    }

    *out_tint = tint;
    return sid;
}

static void terrain_biome_tint(terrain_t t, float* r, float* g, float* b) {
    switch (t) {
        case TERRAIN_GRASS:  *r = 0.96f; *g = 1.02f; *b = 0.92f; break;
        case TERRAIN_SAND:   *r = 1.08f; *g = 1.03f; *b = 0.92f; break;
        case TERRAIN_MUD:    *r = 0.90f; *g = 0.85f; *b = 0.80f; break;
        case TERRAIN_FOREST: *r = 0.84f; *g = 0.90f; *b = 0.82f; break;
        default:             *r = 1.00f; *g = 1.00f; *b = 1.00f; break;
    }
}

static uint32_t compute_vertex_lit_color(
    const map_t* m, const unit_world_t* w,
    int vx, int vy, float vh_here, terrain_t tile_t, uint32_t base_tint,
    uint8_t tile_fog, float anim_time, uint8_t local_faction, bool is_liquid_water)
{
    int vw = m->w + 1;
    int vxm = (vx > 0) ? vx - 1 : vx;
    int vxp = (vx < m->w) ? vx + 1 : vx;
    int vym = (vy > 0) ? vy - 1 : vy;
    int vyp = (vy < m->h) ? vy + 1 : vy;

    float base_r = (float)(base_tint & 0xFFu);
    float base_g = (float)((base_tint >> 8) & 0xFFu);
    float base_b = (float)((base_tint >> 16) & 0xFFu);

    // 1. Directional 3D hillshading from true screen-WNW sun L = normalize(-0.74, +0.28, 0.61)
    float lr = 1.0f, lg = 1.0f, lb = 1.0f;
    if (!is_liquid_water) {
        float dx_span = (float)((vxp > vxm) ? (vxp - vxm) : 1);
        float dy_span = (float)((vyp > vym) ? (vyp - vym) : 1);
        float dhdx = (m->vheight[vy * vw + vxp] - m->vheight[vy * vw + vxm]) / dx_span;
        float dhdy = (m->vheight[vyp * vw + vx] - m->vheight[vym * vw + vx]) / dy_span;
        float nx = -dhdx * 1.28f;
        float ny = -dhdy * 1.28f;
        float nz = 1.0f;
        float inv_n = 1.0f / sqrtf(nx * nx + ny * ny + nz * nz);
        nx *= inv_n; ny *= inv_n; nz *= inv_n;

        const float lx = -0.7410f, ly = 0.2804f, lz = 0.6108f;
        float ndotl = nx * lx + ny * ly + nz * lz;
        float sdiff = ndotl - lz;
        lr = 1.0f + sdiff * 0.92f;
        lg = 1.0f + sdiff * 0.80f;
        lb = 1.0f + sdiff * 0.56f;

        // Concavity valley ambient occlusion + atmospheric elevation lift
        float nb_avg = 0.25f * (
            m->vheight[vy * vw + vxm] + m->vheight[vy * vw + vxp] +
            m->vheight[vym * vw + vx] + m->vheight[vyp * vw + vx]
        );
        float conc = vh_here - nb_avg;
        float ao = 1.0f + ((conc < -0.7f) ? -0.14f : ((conc > 0.6f) ? 0.10f : conc * 0.18f));
        float elev_l = 0.88f + (vh_here / (float)MAP_MAX_HEIGHT) * 0.24f;
        lr *= ao * elev_l;
        lg *= ao * elev_l;
        lb *= ao * elev_l;
    }

    // 2. Precomputed raymarched cast hill shadow (cool overcast slate shadow)
    float vsh = m->vshadow[vy * vw + vx];
    lr *= vsh;
    lg *= (0.98f * vsh + 0.02f);
    lb *= (0.90f * vsh + 0.10f);

    // 3. Soft building/tree ground contact shadows + natural biome edge blend + shoreline depth
    int cx[4] = { vx - 1, vx, vx, vx - 1 };
    int cy[4] = { vy - 1, vy - 1, vy, vy };
    float contact = 1.0f;
    float br_sum = 0.0f, bg_sum = 0.0f, bb_sum = 0.0f;
    int bio_cnt = 0;
    bool water_near_land = false;
    uint8_t vfog = tile_fog;

    for (int k = 0; k < 4; k++) {
        if (!map_in_bounds(m, cx[k], cy[k])) continue;
        int nidx = cy[k] * m->w + cx[k];
        terrain_t nt = (terrain_t)m->terrain[nidx];
        if (is_liquid_water && nt != TERRAIN_WATER) water_near_land = true;

        // Building/tree shadow strongest when caster sits world-west (cx==vx-1, cy==vy => screen-WNW)
        bool sunward = (k == 3);
        if (m->bldg_at[nidx] >= 0) {
            contact -= sunward ? 0.16f : 0.07f;
        } else if (map_tile_has_standing_tree(m, cx[k], cy[k])) {
            contact -= sunward ? 0.10f : 0.04f;
        }

        if (!is_liquid_water && (tile_t == TERRAIN_GRASS || tile_t == TERRAIN_SAND ||
                                 tile_t == TERRAIN_MUD || tile_t == TERRAIN_FOREST)) {
            if (nt == TERRAIN_GRASS || nt == TERRAIN_SAND || nt == TERRAIN_MUD || nt == TERRAIN_FOREST) {
                float tr, tg, tb;
                terrain_biome_tint(nt, &tr, &tg, &tb);
                br_sum += tr; bg_sum += tg; bb_sum += tb;
                bio_cnt++;
            }
        }

        // Smooth FOW transition ONLY between EXPLORED and VISIBLE (never reveal UNEXPLORED!)
        if (tile_fog != FOG_UNEXPLORED) {
            uint8_t nf = units_tile_fog(w, local_faction, cx[k], cy[k]);
            if (nf > vfog) vfog = nf;
        }
    }
    if (contact < 0.78f) contact = 0.78f;
    lr *= contact; lg *= contact; lb *= contact;

    if (bio_cnt > 0) {
        float sr, sg, sb;
        terrain_biome_tint(tile_t, &sr, &sg, &sb);
        float avg_r = br_sum / (float)bio_cnt;
        float avg_g = bg_sum / (float)bio_cnt;
        float avg_b = bb_sum / (float)bio_cnt;
        lr *= (1.0f + (avg_r - sr) * 0.45f);
        lg *= (1.0f + (avg_g - sg) * 0.45f);
        lb *= (1.0f + (avg_b - sb) * 0.45f);
    }

    if (is_liquid_water) {
        float shim = sinf(anim_time * 2.2f + (float)vx * 0.9f - (float)vy * 0.7f) * 0.045f;
        float shore = water_near_land ? 1.12f : 0.92f;
        lr *= shore + shim;
        lg *= shore + shim * 1.1f;
        lb *= (water_near_land ? 1.08f : 0.96f) + shim * 1.2f;
    }

    if (lr < 0.36f) lr = 0.36f;
    if (lr > 1.38f) lr = 1.38f;
    if (lg < 0.36f) lg = 0.36f;
    if (lg > 1.34f) lg = 1.34f;
    if (lb < 0.40f) lb = 0.40f;
    if (lb > 1.28f) lb = 1.28f;

    uint32_t col = abgr(clamp_u8_f(base_r * lr), clamp_u8_f(base_g * lg), clamp_u8_f(base_b * lb), 255u);
    if (!is_liquid_water) {
        col = apply_frost_tint(col, m->freeze_level);
    }
    return apply_fow_shade(col, vfog);
}

static uint32_t blend_four_colors(uint32_t c0, uint32_t c1, uint32_t c2, uint32_t c3) {
    uint32_t r = ((c0 & 0xFFu) + (c1 & 0xFFu) + (c2 & 0xFFu) + (c3 & 0xFFu)) >> 2;
    uint32_t g = (((c0 >> 8) & 0xFFu) + ((c1 >> 8) & 0xFFu) + ((c2 >> 8) & 0xFFu) + ((c3 >> 8) & 0xFFu)) >> 2;
    uint32_t b = (((c0 >> 16) & 0xFFu) + ((c1 >> 16) & 0xFFu) + ((c2 >> 16) & 0xFFu) + ((c3 >> 16) & 0xFFu)) >> 2;
    return abgr((uint8_t)r, (uint8_t)g, (uint8_t)b, 255u);
}

static void push_cliff_quad(
    render_state_t* r, const atlas_t* atlas, sprite_id_t sid,
    iso_vec2_t top0, iso_vec2_t top1, iso_vec2_t bot1, iso_vec2_t bot0,
    uint32_t c_top0, uint32_t c_top1, uint32_t c_bot1, uint32_t c_bot0)
{
    if (r->terrain_vert_count + 4 > RENDER_MAX_TERRAIN_VERTS ||
        r->terrain_idx_count + 6 > RENDER_MAX_TERRAIN_INDICES) return;
    const sprite_rect_t* sr = &atlas->rects[sid];
    const float hu = 0.5f / (float)ATLAS_W;
    const float hv = 0.5f / (float)ATLAS_H;
    float u0 = sr->u0 + hu, u1 = sr->u1 - hu;
    float v0 = sr->v0 + hv, v1 = sr->v1 - hv;

    uint32_t base = (uint32_t)r->terrain_vert_count;
    r->terrain_verts[base + 0] = (terrain_vtx_t){ top0.x, top0.y, u0, v0, c_top0 };
    r->terrain_verts[base + 1] = (terrain_vtx_t){ top1.x, top1.y, u1, v0, c_top1 };
    r->terrain_verts[base + 2] = (terrain_vtx_t){ bot1.x, bot1.y, u1, v1, c_bot1 };
    r->terrain_verts[base + 3] = (terrain_vtx_t){ bot0.x, bot0.y, u0, v1, c_bot0 };
    r->terrain_vert_count += 4;

    uint32_t* idx = &r->terrain_indices[r->terrain_idx_count];
    idx[0] = base + 0; idx[1] = base + 1; idx[2] = base + 2;
    idx[3] = base + 0; idx[4] = base + 2; idx[5] = base + 3;
    r->terrain_idx_count += 6;
}

static uint32_t scale_rgb_tint(uint32_t col, float mr, float mg, float mb) {
    float r = (float)(col & 0xFFu) * mr;
    float g = (float)((col >> 8) & 0xFFu) * mg;
    float b = (float)((col >> 16) & 0xFFu) * mb;
    uint8_t a = (uint8_t)((col >> 24) & 0xFFu);
    return abgr(clamp_u8_f(r), clamp_u8_f(g), clamp_u8_f(b), a);
}

static sprite_id_t building_sprite_id(const building_t* b) {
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

static sprite_id_t prop_sprite_id(uint8_t prop, uint8_t var) {
    switch ((map_prop_t)prop) {
        case PROP_BIRCH:
        case PROP_ALLEY_BIRCH: {
            uint8_t tv = var % 3u;
            return (tv == 0u) ? SPR_TREE_BIRCH : ((tv == 1u) ? SPR_TREE_BIRCH1 : SPR_TREE_BIRCH2);
        }
        case PROP_PINE: {
            uint8_t tv = var % 3u;
            return (tv == 0u) ? SPR_TREE_PINE : ((tv == 1u) ? SPR_TREE_PINE1 : SPR_TREE_PINE2);
        }
        case PROP_OAK: {
            uint8_t tv = var % 3u;
            return (tv == 0u) ? SPR_TREE_OAK : ((tv == 1u) ? SPR_TREE_OAK1 : SPR_TREE_OAK2);
        }
        case PROP_ALLEY_LINDEN: {
            uint8_t tv = var % 3u;
            return (tv == 0u) ? SPR_TREE_LINDEN : ((tv == 1u) ? SPR_TREE_LINDEN1 : SPR_TREE_LINDEN2);
        }
        case PROP_STUMP:        return SPR_TREE_STUMP;
        case PROP_FENCE:        return SPR_PROP_FENCE;
        case PROP_WALL:         return SPR_PROP_WALL;
        case PROP_RUINED_WALL:  return SPR_PROP_WALL_RUINED;
        case PROP_SCRAP:        return (var & 1u) ? SPR_PROP_SCRAP1 : SPR_PROP_SCRAP0;
        case PROP_BUSH:         return (var & 1u) ? SPR_PROP_BUSH1 : SPR_PROP_BUSH0;
        case PROP_SANDBAGS:     return SPR_PROP_SANDBAGS;
        case PROP_CRATER:       return (var & 1u) ? SPR_PROP_CRATER1 : SPR_PROP_CRATER0;
        case PROP_REEDS:        return SPR_PROP_REEDS;
        case PROP_POLE:         return SPR_PROP_POLE;
        case PROP_BOULDER:      return (var & 1u) ? SPR_PROP_BOULDER1 : SPR_PROP_BOULDER0;
        case PROP_LOG:          return (var & 1u) ? SPR_PROP_LOG1 : SPR_PROP_LOG0;
        case PROP_TALL_GRASS:   return (var & 1u) ? SPR_PROP_TALL_GRASS1 : SPR_PROP_TALL_GRASS0;
        case PROP_HAYSTACK:     return SPR_PROP_HAYSTACK;
        case PROP_STONE_WALL:   return SPR_PROP_STONE_WALL;
        case PROP_BRIDGE_POST:  return SPR_PROP_BRIDGE_POST;
        case PROP_STREETLAMP:   return SPR_PROP_STREETLAMP;
        case PROP_BARRICADE:    return SPR_PROP_BARRICADE;
        case PROP_KIOSK:        return SPR_PROP_KIOSK;
        case PROP_FOUNTAIN:     return SPR_PROP_FOUNTAIN;
        default:                return SPR_WHITE_PX;
    }
}

static inline iso_vec2_t world_to_vp_h(const map_t* m, float wx, float wy, const render_view_t* v, float vp_w, float vp_h) {
    float eh = map_get_height_at(m, wx, wy);
    iso_vec2_t iso = iso_world_to_screen_h(wx, wy, eh);
    return (iso_vec2_t){
        .x = (iso.x - v->cam_x) * v->zoom + vp_w * 0.5f,
        .y = (iso.y - v->cam_y) * v->zoom + vp_h * 0.5f
    };
}

static inline iso_vec2_t world_to_vp_tile(float wx, float wy, float eh, const render_view_t* v, float vp_w, float vp_h) {
    iso_vec2_t iso = iso_world_to_screen_h(wx, wy, eh);
    return (iso_vec2_t){
        .x = (iso.x - v->cam_x) * v->zoom + vp_w * 0.5f,
        .y = (iso.y - v->cam_y) * v->zoom + vp_h * 0.5f
    };
}

static void emit_iso_circle_lines(
    const map_t* m,
    float wx, float wy, float radius, int segs,
    const render_view_t* view, float vp_w, float vp_h,
    uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    sgl_c4b(r, g, b, a);
    float step = TWO_PI_F / (float)segs;
    iso_vec2_t prev = world_to_vp_h(m, wx + radius, wy, view, vp_w, vp_h);
    for (int s = 1; s <= segs; s++) {
        float ang = (float)s * step;
        iso_vec2_t cur = world_to_vp_h(m, wx + cosf(ang) * radius, wy + sinf(ang) * radius, view, vp_w, vp_h);
        sgl_v2f(prev.x, prev.y);
        sgl_v2f(cur.x, cur.y);
        prev = cur;
    }
}

static void draw_overlays(
    sgl_pipeline overlay_pip,
    const map_t* m, const unit_world_t* w, const campaign_t* camp,
    const render_view_t* view, iso_tile_bounds_t bounds, float vp_w, float vp_h)
{
    const uint8_t lf = view->local_faction & 1u;
    const uint8_t ef = lf ^ 1u;
    sgl_defaults();
    sgl_load_pipeline(overlay_pip);
    sgl_matrix_mode_projection();
    sgl_ortho(0.0f, vp_w, vp_h, 0.0f, -1.0f, 1.0f);
    sgl_matrix_mode_modelview();
    sgl_load_identity();

    // 1. Optional isometric smooth-terrain-conforming tile grid [G]
    if (view->show_grid) {
        sgl_begin_lines();
        sgl_c4b(255, 255, 255, 28);
        for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
            for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
                float ch[4];
                map_tile_corner_heights(m, tx, ty, ch);
                iso_vec2_t p0 = world_to_vp_tile((float)tx, (float)ty, ch[0], view, vp_w, vp_h);
                iso_vec2_t p1 = world_to_vp_tile((float)(tx + 1), (float)ty, ch[1], view, vp_w, vp_h);
                iso_vec2_t p2 = world_to_vp_tile((float)tx, (float)(ty + 1), ch[3], view, vp_w, vp_h);
                sgl_v2f(p0.x, p0.y); sgl_v2f(p1.x, p1.y);
                sgl_v2f(p0.x, p0.y); sgl_v2f(p2.x, p2.y);
            }
        }
        sgl_end();
    }

    // 2. Dimetric 2:1 shooting, supply, heal & canteen morale auras
    int sel_count = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].selected) sel_count++;
    }
    uint8_t sel_alpha = 140u;
    if (sel_count > 1) {
        float scaled = 165.0f / sqrtf((float)sel_count);
        if (scaled < 34.0f) scaled = 34.0f;
        if (scaled > 140.0f) scaled = 140.0f;
        sel_alpha = (uint8_t)scaled;
    }

    sgl_begin_lines();
    // Subtle warm amber 5.5-tile sanctuary ring around intact/damaged friendly Field Canteens
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        if (!bl->active || bl->kind != BLDG_CANTEEN || bl->faction != lf) continue;
        if (building_damage_stage(bl) >= 2) continue;
        emit_iso_circle_lines(m, (float)bl->tx + 0.5f, (float)bl->ty + 0.5f, 5.5f, 32, view, vp_w, vp_h, 244, 186, 86, 56);
    }

    // Enemy line firing envelope [E] (strictly FOW-culled to FOG_VISIBLE!)
    if (view->show_enemy_ranges) {
        int enemy_drawn = 0;
        for (int pass = 0; pass < 3 && enemy_drawn < 512; pass++) {
            for (int i = 0; i < MAX_UNITS && enemy_drawn < 512; i++) {
                const unit_t* u = &w->units[i];
                if (!u->active || u->faction != ef) continue;
                if (u->state == UNIT_STATE_ROUTED || u->ammo == 0u) continue;
                if (units_tile_fog(w, lf, (int)floorf(u->x), (int)floorf(u->y)) != FOG_VISIBLE) continue;
                bool is_arty = (u->kind == UNIT_ARTILLERY || u->kind == UNIT_HEAVY_ARTY);
                bool is_arm  = unit_is_armored((unit_kind_t)u->kind);
                bool match = (pass == 0 && is_arty) ||
                             (pass == 1 && is_arm) ||
                             (pass == 2 && !is_arm && !is_arty);
                if (!match) continue;
                float range = unit_attack_range((unit_kind_t)u->kind);
                if (range <= 0.0f) continue;

                if (u->x < (float)(bounds.min_tx - 19) || u->x > (float)(bounds.max_tx + 19) ||
                    u->y < (float)(bounds.min_ty - 19) || u->y > (float)(bounds.max_ty + 19)) continue;

                uint8_t ea = is_arty ? 54u : (is_arm ? 44u : 26u);
                uint8_t cr = 235, cg = is_arty ? 112 : 68, cb = 60;
                emit_iso_circle_lines(m, u->x, u->y, range, 28, view, vp_w, vp_h, cr, cg, cb, ea);
                enemy_drawn++;
            }
        }
    }

    // Selected friendly units' shooting / vision / supply / heal rings
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        unit_kind_t uk = (unit_kind_t)u->kind;
        float ar = unit_attack_range(uk);
        if (ar > 0.0f) {
            bool is_ind = (uk == UNIT_ARTILLERY || uk == UNIT_HEAVY_ARTY);
            if (u->garrison_bldg >= 0 && !is_ind) ar += 1.5f;
            if (is_ind) {
                emit_iso_circle_lines(m, u->x, u->y, ar, 44, view, vp_w, vp_h,
                                      255, (uk == UNIT_HEAVY_ARTY) ? 104 : 148, 62, sel_alpha);
                emit_iso_circle_lines(m, u->x, u->y, unit_min_attack_range(uk), 24, view, vp_w, vp_h,
                                      240, 88, 68, (uint8_t)(sel_alpha / 2));
            } else if (unit_is_armored(uk)) {
                emit_iso_circle_lines(m, u->x, u->y, ar, 36, view, vp_w, vp_h,
                                      248, (uk == UNIT_HEAVY_TANK) ? 182 : 212, 88, sel_alpha);
            } else if (uk == UNIT_SNIPER) {
                emit_iso_circle_lines(m, u->x, u->y, ar, 36, view, vp_w, vp_h, 158, 236, 250, sel_alpha);
            } else if (uk == UNIT_AT) {
                emit_iso_circle_lines(m, u->x, u->y, ar, 32, view, vp_w, vp_h, 252, 142, 92, sel_alpha);
            } else if (uk == UNIT_GRENADIER) {
                emit_iso_circle_lines(m, u->x, u->y, ar, 28, view, vp_w, vp_h, 212, 232, 86, sel_alpha);
            } else if (uk == UNIT_MG) {
                emit_iso_circle_lines(m, u->x, u->y, ar, 32, view, vp_w, vp_h, 212, 236, 96, sel_alpha);
            } else {
                emit_iso_circle_lines(m, u->x, u->y, ar, 32, view, vp_w, vp_h, 130, 242, 132, sel_alpha);
            }
            if (uk == UNIT_SCOUT) {
                emit_iso_circle_lines(m, u->x, u->y, unit_vision_range(uk), 36, view, vp_w, vp_h,
                                      102, 218, 248, (uint8_t)(sel_alpha / 2));
            }
        } else if (uk == UNIT_DRONE) {
            emit_iso_circle_lines(m, u->x, u->y, unit_vision_range(uk), 40, view, vp_w, vp_h,
                                  98, 226, 255, (uint8_t)(sel_alpha > 110u ? 110u : sel_alpha));
        } else if (uk == UNIT_SUPPLY) {
            emit_iso_circle_lines(m, u->x, u->y, unit_supply_aura_range(uk), 28, view, vp_w, vp_h, 96, 224, 246, (uint8_t)(sel_alpha + 25u > 210u ? 210u : sel_alpha + 25u));
        } else if (uk == UNIT_MEDIC) {
            emit_iso_circle_lines(m, u->x, u->y, unit_heal_aura_range(uk), 28, view, vp_w, vp_h, 118, 250, 162, (uint8_t)(sel_alpha + 25u > 210u ? 210u : sel_alpha + 25u));
        }
    }
    sgl_end();

    // 3. Fading / Persistent A* motion lines (path_mode: 0=FADE, 1=ALWAYS, 2=OFF)
    if (view->path_mode != 2) {
        sgl_begin_lines();
        for (int i = 0; i < MAX_UNITS; i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || u->garrison_bldg >= 0 || u->state == UNIT_STATE_IDLE || u->wp_idx >= u->wp_count) continue;

            float fade = 0.0f;
            if (view->path_mode == 1) {
                if (!u->selected) continue;
                fade = 1.0f;
            } else {
                if (!u->selected && u->faction != lf) continue;
                if (u->path_fade <= 0.01f) continue;
                fade = u->path_fade * u->path_fade;
            }

            uint8_t alpha = (uint8_t)(210.0f * fade);
            if (alpha < 4u) continue;
            if (u->state == UNIT_STATE_ROUTED) sgl_c4b(255, 160, 50, alpha);
            else if (u->retreating) sgl_c4b(95, 215, 255, alpha);
            else sgl_c4b(115, 255, 145, alpha);

            iso_vec2_t prev = world_to_vp_h(m, u->x, u->y, view, vp_w, vp_h);
            for (uint16_t k = u->wp_idx; k < u->wp_count; k++) {
                iso_vec2_t cur = world_to_vp_h(m, u->wps[k].x, u->wps[k].y, view, vp_w, vp_h);
                sgl_v2f(prev.x, prev.y);
                sgl_v2f(cur.x, cur.y);
                prev = cur;
            }
        }
        sgl_end();

        sgl_begin_quads();
        for (int i = 0; i < MAX_UNITS; i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || u->garrison_bldg >= 0 || u->state == UNIT_STATE_IDLE || u->wp_idx >= u->wp_count) continue;
            float fade = (view->path_mode == 1) ? (u->selected ? 1.0f : 0.0f)
                       : ((u->selected || u->faction == lf) ? (u->path_fade * u->path_fade) : 0.0f);
            uint8_t alpha = (uint8_t)(215.0f * fade);
            if (alpha < 5u) continue;
            if (u->retreating && u->state != UNIT_STATE_ROUTED) sgl_c4b(120, 230, 255, alpha);
            else sgl_c4b(230, 255, 150, alpha);
            for (uint16_t k = u->wp_idx; k < u->wp_count; k++) {
                iso_vec2_t p = world_to_vp_h(m, u->wps[k].x, u->wps[k].y, view, vp_w, vp_h);
                sgl_v2f(p.x - 1.5f, p.y - 1.5f);
                sgl_v2f(p.x + 1.5f, p.y - 1.5f);
                sgl_v2f(p.x + 1.5f, p.y + 1.5f);
                sgl_v2f(p.x - 1.5f, p.y + 1.5f);
            }
        }
        sgl_end();
    }

    // 3b. Campaign/MP HQ rally line + flag marker (dashed green line from player HQ to rally tile)
    if (camp && (view->game_mode == GAME_MODE_CAMPAIGN || view->game_mode == GAME_MODE_MULTIPLAYER) &&
        view->hq_selected && view->show_hud) {
        const faction_econ_t* e = &camp->econ[lf];
        if (e->hq_bldg_id >= 0 && e->hq_bldg_id < m->building_count &&
            m->buildings[e->hq_bldg_id].active && m->buildings[e->hq_bldg_id].hp > 0.0f) {
            const building_t* hq = &m->buildings[e->hq_bldg_id];
            iso_vec2_t p0 = world_to_vp_h(m, (float)hq->tx + (float)hq->w * 0.5f,
                                          (float)hq->ty + (float)hq->h * 0.5f, view, vp_w, vp_h);
            iso_vec2_t p1 = world_to_vp_h(m, (float)e->rally_tx + 0.5f,
                                          (float)e->rally_ty + 0.5f, view, vp_w, vp_h);
            sgl_begin_lines();
            sgl_c4b(120, 248, 132, 195);
            float dx = p1.x - p0.x, dy = p1.y - p0.y;
            float len = sqrtf(dx * dx + dy * dy);
            int dashes = (int)(len / 14.0f);
            if (dashes > 64) dashes = 64;
            for (int d = 0; d < dashes; d++) {
                if ((d & 1) != 0) continue;
                float t0 = (float)d / (float)(dashes > 0 ? dashes : 1);
                float t1 = (float)(d + 1) / (float)(dashes > 0 ? dashes : 1);
                sgl_v2f(p0.x + dx * t0, p0.y + dy * t0);
                sgl_v2f(p0.x + dx * t1, p0.y + dy * t1);
            }
            // Rally cross & small pennant pole
            sgl_c4b(160, 255, 165, 230);
            sgl_v2f(p1.x - 6.0f, p1.y); sgl_v2f(p1.x + 6.0f, p1.y);
            sgl_v2f(p1.x, p1.y - 6.0f); sgl_v2f(p1.x, p1.y + 6.0f);
            sgl_v2f(p1.x, p1.y); sgl_v2f(p1.x, p1.y - 18.0f);
            sgl_v2f(p1.x, p1.y - 18.0f); sgl_v2f(p1.x + 9.0f, p1.y - 15.0f);
            sgl_v2f(p1.x + 9.0f, p1.y - 15.0f); sgl_v2f(p1.x, p1.y - 12.0f);
            sgl_end();
        }
    }

    // 4. Live weapon tracers, parabolic artillery/grenade arcs, bazooka rockets & impact blasts (FOW-culled!)
    if (w->tracer_count > 0) {
        sgl_begin_lines();
        for (int i = 0; i < w->tracer_count; i++) {
            const tracer_t* tr = &w->tracers[i];
            bool hide_origin = false;
            if (w->fog_enabled && tr->faction != lf) {
                bool vis0 = (units_tile_fog(w, lf, (int)floorf(tr->x0), (int)floorf(tr->y0)) == FOG_VISIBLE);
                bool vis1 = (units_tile_fog(w, lf, (int)floorf(tr->x1), (int)floorf(tr->y1)) == FOG_VISIBLE);
                if (!vis0 && !vis1) continue;
                if (!vis0) hide_origin = true;
            }
            float prog = 1.0f - (tr->life / (tr->max_life > 1e-4f ? tr->max_life : 0.1f));
            if (prog < 0.0f) prog = 0.0f;
            if (prog > 1.0f) prog = 1.0f;
            if (hide_origin && prog < 0.65f) continue;

            iso_vec2_t p0 = world_to_vp_h(m, tr->x0, tr->y0, view, vp_w, vp_h);
            iso_vec2_t p1 = world_to_vp_h(m, tr->x1, tr->y1, view, vp_w, vp_h);
            p0.y -= 3.5f * view->zoom;
            p1.y -= 3.0f * view->zoom;

            if (tr->kind == 4u || tr->kind == 9u || tr->kind == 5u) {
                // Parabolic arcs: 4=Arty, 9=Heavy Arty / CAS bomb, 5=Grenade
                bool is_gren = (tr->kind == 5u);
                bool is_heavy = (tr->kind == 9u);
                float d_w = hypotf(tr->x1 - tr->x0, tr->y1 - tr->y0);
                float arc_h = is_gren ? ((10.0f + d_w * 2.2f) * view->zoom)
                            : ((is_heavy ? 38.0f : 28.0f) + d_w * (is_heavy ? 3.8f : 3.2f)) * view->zoom;
                float t0 = prog - (is_gren ? 0.42f : 0.35f);
                if (t0 < 0.0f) t0 = 0.0f;
                if (hide_origin && t0 < 0.65f) t0 = 0.65f;
                float t1 = prog;
                const int segs = is_gren ? 6 : 8;
                uint8_t a = (uint8_t)(240.0f * (1.0f - prog * 0.4f));
                if (is_gren) sgl_c4b(198, 224, 112, a);
                else if (is_heavy) sgl_c4b(255, 118, 52, a);
                else sgl_c4b(255, 168, 72, a);
                for (int s = 0; s < segs; s++) {
                    float f0 = t0 + (t1 - t0) * ((float)s / (float)segs);
                    float f1 = t0 + (t1 - t0) * ((float)(s + 1) / (float)segs);
                    float x0 = p0.x + (p1.x - p0.x) * f0;
                    float y0 = p0.y + (p1.y - p0.y) * f0 - sinf(f0 * PI_F) * arc_h;
                    float x1 = p0.x + (p1.x - p0.x) * f1;
                    float y1 = p0.y + (p1.y - p0.y) * f1 - sinf(f1 * PI_F) * arc_h;
                    sgl_v2f(x0, y0); sgl_v2f(x1, y1);
                }
                if (prog > 0.72f) {
                    float bscale = is_gren ? 14.0f : (is_heavy ? 36.0f : 26.0f);
                    float rad = (4.0f + (prog - 0.72f) * bscale) * view->zoom * 0.6f;
                    uint8_t ia = (uint8_t)(245.0f * (1.0f - (prog - 0.72f) / 0.28f));
                    sgl_c4b(255, is_heavy ? 98 : 132, 44, ia);
                    sgl_v2f(p1.x - rad, p1.y); sgl_v2f(p1.x + rad, p1.y);
                    sgl_v2f(p1.x, p1.y - rad * 0.6f); sgl_v2f(p1.x, p1.y + rad * 0.6f);
                    sgl_v2f(p1.x - rad * 0.7f, p1.y - rad * 0.4f); sgl_v2f(p1.x + rad * 0.7f, p1.y + rad * 0.4f);
                }
                continue;
            }

            float tail_t = prog - ((tr->kind == 1u || tr->kind == 6u || tr->kind == 8u) ? 0.58f : 0.45f);
            if (tail_t < 0.0f) tail_t = 0.0f;
            if (hide_origin && tail_t < 0.65f) tail_t = 0.65f;
            float head_t = prog + 0.25f;
            if (head_t > 1.0f) head_t = 1.0f;

            float ax = p0.x + (p1.x - p0.x) * tail_t;
            float ay = p0.y + (p1.y - p0.y) * tail_t;
            float bx = p0.x + (p1.x - p0.x) * head_t;
            float by = p0.y + (p1.y - p0.y) * head_t;

            uint8_t a = (uint8_t)(245.0f * (1.0f - prog * 0.65f));
            if (tr->kind == 6u) {
                // Bazooka AT rocket: white smoke trail (clipped if fired from fog) + hot orange warhead flame
                if (!hide_origin) {
                    sgl_c4b(215, 218, 222, (uint8_t)(a * 3 / 4));
                    sgl_v2f(p0.x, p0.y); sgl_v2f(ax, ay);
                }
                sgl_c4b(255, 146, 56, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
                sgl_v2f(ax, ay + 1.0f); sgl_v2f(bx, by + 1.0f);
                if (prog > 0.50f) {
                    float rad = (3.5f + (prog - 0.50f) * 12.0f) * view->zoom * 0.55f;
                    uint8_t ia = (uint8_t)(240.0f * (1.0f - prog));
                    sgl_c4b(255, 168, 62, ia);
                    sgl_v2f(p1.x - rad, p1.y); sgl_v2f(p1.x + rad, p1.y);
                    sgl_v2f(p1.x, p1.y - rad * 0.6f); sgl_v2f(p1.x, p1.y + rad * 0.6f);
                }
            } else if (tr->kind == 1u || tr->kind == 8u || tr->kind == 7u) {
                bool heavy_c = (tr->kind == 8u);
                sgl_c4b(255, heavy_c ? 162 : 196, heavy_c ? 64 : 86, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
                if (tr->kind != 7u) { sgl_v2f(ax, ay + 1.0f); sgl_v2f(bx, by + 1.0f); }
                if (heavy_c) { sgl_v2f(ax, ay - 1.0f); sgl_v2f(bx, by - 1.0f); }
                if (prog > 0.45f) {
                    float rad = ((heavy_c ? 4.5f : 3.0f) + (prog - 0.45f) * (heavy_c ? 14.0f : 10.0f)) * view->zoom * 0.55f;
                    uint8_t ia = (uint8_t)(235.0f * (1.0f - prog));
                    sgl_c4b(255, heavy_c ? 110 : 140, 48, ia);
                    sgl_v2f(p1.x - rad, p1.y); sgl_v2f(p1.x + rad, p1.y);
                    sgl_v2f(p1.x, p1.y - rad * 0.6f); sgl_v2f(p1.x, p1.y + rad * 0.6f);
                }
            } else if (tr->kind == 3u) {
                // Sniper: sharp pale cyan-white supersonic streak
                sgl_c4b(226, 248, 255, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
            } else if (tr->kind == 2u) {
                // Heavy MG: bright warm amber burst
                sgl_c4b(255, 214, 118, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
            } else {
                sgl_c4b(255, 245, 175, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
            }
        }
        sgl_end();
    }

    // 5. Somber overcast atmosphere, rain/snow/blizzard streaks, fog veil & storm lightning
    {
        bool snow = (m->temperature_c <= 0.0f);
        weather_kind_t wk = (weather_kind_t)w->weather.kind;

        // Subtle somber overcast screen wash & vignette edges
        sgl_begin_quads();
        if (wk == WEATHER_FOG) {
            sgl_c4b(150, 162, 172, 54);
            sgl_v2f(0.0f, 0.0f); sgl_v2f(vp_w, 0.0f); sgl_v2f(vp_w, vp_h); sgl_v2f(0.0f, vp_h);
        } else if (wk == WEATHER_STORM) {
            sgl_c4b(16, 22, 30, 58);
            sgl_v2f(0.0f, 0.0f); sgl_v2f(vp_w, 0.0f); sgl_v2f(vp_w, vp_h); sgl_v2f(0.0f, vp_h);
        } else if (wk == WEATHER_RAIN) {
            sgl_c4b(22, 28, 36, snow ? 16 : 28);
            sgl_v2f(0.0f, 0.0f); sgl_v2f(vp_w, 0.0f); sgl_v2f(vp_w, vp_h); sgl_v2f(0.0f, vp_h);
        }
        // Lightning flash
        if (w->weather.lightning_flash > 0.0f) {
            uint8_t la = (uint8_t)(165.0f * (w->weather.lightning_flash / 0.28f));
            sgl_c4b(232, 240, 255, la);
            sgl_v2f(0.0f, 0.0f); sgl_v2f(vp_w, 0.0f); sgl_v2f(vp_w, vp_h); sgl_v2f(0.0f, vp_h);
        }
        sgl_end();

        if (wk == WEATHER_RAIN || wk == WEATHER_STORM) {
            int drops = (wk == WEATHER_STORM) ? 280 : 140;
            float t = view->anim_time;
            if (snow) {
                sgl_begin_quads();
                sgl_c4b(228, 236, 246, (wk == WEATHER_STORM) ? 185 : 145);
                float wind = (wk == WEATHER_STORM) ? 185.0f : 55.0f;
                float fall = (wk == WEATHER_STORM) ? 210.0f : 95.0f;
                for (int i = 0; i < drops; i++) {
                    uint32_t h = (uint32_t)i * 2654435761u;
                    float x0 = (float)(h & 4095u) * (vp_w / 4096.0f);
                    float y0 = (float)((h >> 12) & 4095u) * (vp_h / 4096.0f);
                    float sp = 0.75f + (float)((h >> 24) & 63u) / 128.0f;
                    float sx = fmodf(x0 + t * wind * sp + sinf(t * 2.0f + (float)i) * 8.0f, vp_w);
                    float sy = fmodf(y0 + t * fall * sp, vp_h);
                    if (sx < 0.0f) sx += vp_w;
                    float sz = ((h & 3u) == 0u) ? 2.5f : 1.5f;
                    sgl_v2f(sx, sy); sgl_v2f(sx + sz, sy); sgl_v2f(sx + sz, sy + sz); sgl_v2f(sx, sy + sz);
                }
                sgl_end();
            } else {
                sgl_begin_lines();
                sgl_c4b(168, 186, 206, (wk == WEATHER_STORM) ? 135 : 95);
                float wind = (wk == WEATHER_STORM) ? 210.0f : 95.0f;
                float fall = (wk == WEATHER_STORM) ? 540.0f : 380.0f;
                float dx_len = (wk == WEATHER_STORM) ? 7.0f : 3.5f;
                float dy_len = (wk == WEATHER_STORM) ? 16.0f : 11.0f;
                for (int i = 0; i < drops; i++) {
                    uint32_t h = (uint32_t)i * 2654435761u;
                    float x0 = (float)(h & 4095u) * (vp_w / 4096.0f);
                    float y0 = (float)((h >> 12) & 4095u) * (vp_h / 4096.0f);
                    float sp = 0.8f + (float)((h >> 24) & 63u) / 160.0f;
                    float sx = fmodf(x0 + t * wind * sp, vp_w);
                    float sy = fmodf(y0 + t * fall * sp, vp_h);
                    sgl_v2f(sx, sy);
                    sgl_v2f(sx + dx_len, sy + dy_len);
                }
                sgl_end();
            }
        }
    }

    // 6. LMB selection drag marquee box
    if (view->drag_active) {
        float x0 = (view->drag_x0 < view->drag_x1) ? view->drag_x0 : view->drag_x1;
        float x1 = (view->drag_x0 > view->drag_x1) ? view->drag_x0 : view->drag_x1;
        float y0 = (view->drag_y0 < view->drag_y1) ? view->drag_y0 : view->drag_y1;
        float y1 = (view->drag_y0 > view->drag_y1) ? view->drag_y0 : view->drag_y1;

        sgl_begin_quads();
        sgl_c4b(90, 230, 110, 40);
        sgl_v2f(x0, y0); sgl_v2f(x1, y0); sgl_v2f(x1, y1); sgl_v2f(x0, y1);
        sgl_end();

        sgl_begin_lines();
        sgl_c4b(130, 255, 130, 235);
        sgl_v2f(x0, y0); sgl_v2f(x1, y0);
        sgl_v2f(x1, y0); sgl_v2f(x1, y1);
        sgl_v2f(x1, y1); sgl_v2f(x0, y1);
        sgl_v2f(x0, y1); sgl_v2f(x0, y0);
        sgl_end();
    }
}

typedef struct {
    int sel_count, first_sel;
    int sel_by_kind[UNIT_KIND_COUNT];
    int sel_pinned, sel_routed, sel_wounded, sel_garrison, sel_retreating;
    float sum_hp_pct, sum_sup, sum_mor, sum_supp;
    uint32_t sum_ammo, sum_ammo_max;
} hud_sel_t;

static hud_sel_t hud_sel_collect(const unit_world_t* w) {
    hud_sel_t s;
    memset(&s, 0, sizeof(s));
    s.first_sel = -1;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        if (s.first_sel < 0) s.first_sel = i;
        s.sel_count++;
        if (u->kind < UNIT_KIND_COUNT) s.sel_by_kind[u->kind]++;
        if (u->psych_state == PSYCH_PINNED) s.sel_pinned++;
        if (u->psych_state == PSYCH_ROUTED) s.sel_routed++;
        if (unit_injury_level(u) != INJURY_NONE) s.sel_wounded++;
        if (u->garrison_bldg >= 0) s.sel_garrison++;
        if (u->retreating && u->state != UNIT_STATE_ROUTED) s.sel_retreating++;
        s.sum_hp_pct += (u->hp_max > 0.0f) ? (u->hp / u->hp_max) * 100.0f : 0.0f;
        s.sum_sup += u->supply;
        s.sum_mor += u->morale;
        s.sum_supp += u->suppression;
        s.sum_ammo += u->ammo;
        s.sum_ammo_max += u->ammo_max;
    }
    return s;
}

static void draw_ui_buttons(
    render_state_t* r, const atlas_t* atlas, const render_view_t* view, int text_scale)
{
    float line_h = (float)ATLAS_FONT_LINE_H * (float)text_scale;
    for (int i = 0; i < view->ui_button_count; i++) {
        const ui_button_t* b = &view->ui_buttons[i];
        bool focused_field = (b->action == (int)UI_ACT_MP_FIELD_NAME && view->mp_input_focus == 1) ||
                             (b->action == (int)UI_ACT_MP_FIELD_ADDR && view->mp_input_focus == 2);
        bool hover = b->enabled && view->mouse_x >= b->x && view->mouse_x <= b->x + b->w &&
                     view->mouse_y >= b->y && view->mouse_y <= b->y + b->h;
        bool cursor = (i == view->menu_cursor && view->screen != SCREEN_PLAYING);
        uint32_t bg = !b->enabled ? abgr(22, 26, 28, 190)
                    : focused_field ? abgr(38, 66, 76, 245)
                    : (hover || cursor) ? abgr(48, 74, 62, 238) : abgr(20, 30, 32, 224);
        uint32_t bd = !b->enabled ? abgr(48, 56, 58, 180)
                    : focused_field ? abgr(132, 236, 255, 255)
                    : (hover || cursor) ? abgr(150, 240, 150, 250) : abgr(72, 104, 92, 220);
        push_rect_px(r, atlas, b->x, b->y, b->w, b->h, bg);
        push_rect_px(r, atlas, b->x, b->y, b->w, 1.0f, bd);
        push_rect_px(r, atlas, b->x, b->y + b->h - 1.0f, b->w, 1.0f, bd);
        push_rect_px(r, atlas, b->x, b->y, 1.0f, b->h, bd);
        push_rect_px(r, atlas, b->x + b->w - 1.0f, b->y, 1.0f, b->h, bd);
        uint32_t tc = !b->enabled ? abgr(100, 112, 110, 220)
                    : focused_field ? abgr(240, 252, 255, 255)
                    : (hover || cursor) ? abgr(236, 255, 218, 255) : abgr(206, 228, 210, 255);
        float tw = (float)strlen(b->label) * 4.8f * (float)text_scale;
        float tx = b->x + 8.0f;
        if (text_scale > 1 && !focused_field && tw + 20.0f < b->w) tx = b->x + (b->w - tw) * 0.5f;
        push_semplice_text_scaled(r, atlas, tx,
                                  b->y + (b->h - line_h) * 0.5f, b->label, tc, text_scale);
    }
}

static void draw_mp_chat_box(
    render_state_t* r, const atlas_t* atlas, const render_view_t* view,
    float x, float y, float w, float h, bool always_show_panel)
{
    const net_session_t* net = view->net;
    int vis_indices[NET_CHAT_LOG_MAX];
    int vis_cnt = 0;
    if (net) {
        int start = (net->chat_count > NET_CHAT_LOG_MAX) ? (net->chat_count - NET_CHAT_LOG_MAX) : 0;
        for (int i = start; i < net->chat_count && i < NET_CHAT_LOG_MAX; i++) {
            const net_chat_entry_t* ce = &net->chat_log[i];
            if (!ce->active) continue;
            if (always_show_panel || view->mp_chat_open || ce->age_sec < 12.0f) {
                vis_indices[vis_cnt++] = i;
            }
        }
    }
    if (!always_show_panel && !view->mp_chat_open && vis_cnt == 0) return;

    float row_h = 12.0f;
    float box_h = h;
    float box_y = y;
    if (!always_show_panel) {
        float need_h = (float)vis_cnt * row_h + (view->mp_chat_open ? 26.0f : 10.0f);
        if (need_h < 24.0f) need_h = 24.0f;
        box_y = y + h - need_h;
        box_h = need_h;
    }

    push_rect_px(r, atlas, x, box_y, w, box_h, abgr(10, 16, 18, always_show_panel ? 220 : 196));
    uint32_t bd = view->mp_chat_open ? abgr(130, 238, 255, 240) : abgr(66, 94, 86, 195);
    push_rect_px(r, atlas, x, box_y, w, 1.0f, bd);
    push_rect_px(r, atlas, x, box_y + box_h - 1.0f, w, 1.0f, bd);
    push_rect_px(r, atlas, x, box_y, 1.0f, box_h, bd);
    push_rect_px(r, atlas, x + w - 1.0f, box_y, 1.0f, box_h, bd);

    float cy = box_y + 5.0f;
    if (always_show_panel) {
        push_semplice_text(r, atlas, x + 8.0f, cy, "OPPONENT CHAT  [ENTER: OPEN / SEND, ESC: CANCEL]",
                           abgr(140, 178, 168, 255));
        cy += 14.0f;
    }
    char line[128];
    for (int k = 0; k < vis_cnt; k++) {
        const net_chat_entry_t* ce = &net->chat_log[vis_indices[k]];
        uint8_t a = 255u;
        if (!always_show_panel && !view->mp_chat_open && ce->age_sec > 9.0f) {
            float f = 1.0f - (ce->age_sec - 9.0f) / 3.0f;
            if (f < 0.0f) f = 0.0f;
            a = (uint8_t)(255.0f * f);
        }
        uint32_t col = (ce->faction == 0u) ? abgr(168, 238, 146, a) : abgr(244, 144, 134, a);
        snprintf(line, sizeof(line), "[%s] %s: %s",
                 (ce->faction == 0u) ? "WEST" : "EAST", ce->sender, ce->text);
        push_semplice_text(r, atlas, x + 8.0f, cy, line, col);
        cy += row_h;
    }

    float input_y = box_y + box_h - 18.0f;
    if (view->mp_chat_open) {
        push_rect_px(r, atlas, x + 4.0f, input_y - 2.0f, w - 8.0f, 16.0f, abgr(22, 42, 48, 240));
        snprintf(line, sizeof(line), "CHAT: %s_", view->mp_chat_draft ? view->mp_chat_draft : "");
        push_semplice_text(r, atlas, x + 8.0f, input_y + 1.0f, line, abgr(236, 255, 224, 255));
    } else if (always_show_panel) {
        push_semplice_text(r, atlas, x + 8.0f, input_y + 1.0f,
                           "PRESS [ENTER] TO MESSAGE OPPONENT...", abgr(126, 152, 148, 220));
    }
}

static void draw_branch_queue_widget(
    render_state_t* r, const atlas_t* atlas,
    float x, float by, float w, const char* tag, bool alive,
    const uint8_t* items, int count, float timer, float total, uint32_t bar_col)
{
    char seg[64];
    if (!alive) {
        snprintf(seg, sizeof(seg), "%s:LOST", tag);
        push_semplice_text(r, atlas, x, by + 3.0f, seg, abgr(248, 92, 78, 255));
        push_rect_px(r, atlas, x, by + 15.0f, w, 3.0f, abgr(96, 30, 26, 235));
        return;
    }
    if (count > 0 && total > 0.0f) {
        float frac = 1.0f - timer / total;
        if (frac < 0.0f) frac = 0.0f;
        if (frac > 1.0f) frac = 1.0f;
        snprintf(seg, sizeof(seg), "%s:%s %.0f%% Q%d/%d",
                 tag, campaign_kind_label((unit_kind_t)items[0]),
                 frac * 100.0f, count, HQ_QUEUE_MAX);
        push_semplice_text(r, atlas, x, by + 3.0f, seg, abgr(228, 240, 212, 255));
        push_rect_px(r, atlas, x, by + 15.0f, w, 3.0f, abgr(32, 42, 40, 235));
        push_rect_px(r, atlas, x, by + 15.0f, w * frac, 3.0f, bar_col);
    } else {
        snprintf(seg, sizeof(seg), "%s:RDY Q0/%d", tag, HQ_QUEUE_MAX);
        push_semplice_text(r, atlas, x, by + 3.0f, seg, abgr(180, 208, 188, 255));
        push_rect_px(r, atlas, x, by + 15.0f, w, 3.0f, abgr(28, 36, 36, 210));
    }
}

static const char* hud_audio_label(const render_view_t* view) {
    if (!view) return "MUTE";
    if (view->audio_mode == 1) return "INT";
    if (view->audio_mode == 2) return "OSC";
    return view->audio_enabled ? "OSC" : "MUTE";
}

static void draw_campaign_hud(
    render_state_t* r, const map_t* m, const unit_world_t* w, const path_queue_t* q,
    const atlas_t* atlas, const render_view_t* view,
    float vp_w, float vp_h, const hud_sel_t* sel)
{
    const campaign_t* c = view->campaign;
    if (!c) return;
    const uint8_t lf = view->local_faction & 1u;
    const uint8_t ef = lf ^ 1u;
    const bool is_mp = (view->game_mode == GAME_MODE_MULTIPLAYER);
    const faction_econ_t* e = &c->econ[lf];
    const faction_econ_t* ai = &c->econ[ef];
    float ph = 0.0f, pm = 0.0f, eh = 0.0f, em = 0.0f;
    if (e->hq_bldg_id >= 0 && e->hq_bldg_id < m->building_count) {
        ph = m->buildings[e->hq_bldg_id].hp;
        pm = m->buildings[e->hq_bldg_id].hp_max;
    }
    if (is_mp && view->net && view->net->role == NET_ROLE_CLIENT) {
        eh = view->net->enemy_hq_hp;
        em = view->net->enemy_hq_hp_max;
    } else if (ai->hq_bldg_id >= 0 && ai->hq_bldg_id < m->building_count) {
        eh = m->buildings[ai->hq_bldg_id].hp;
        em = m->buildings[ai->hq_bldg_id].hp_max;
    }
    bool hq_ok   = campaign_branch_alive(c, m, lf, PROD_BRANCH_HQ);
    bool brk_ok  = campaign_branch_alive(c, m, lf, PROD_BRANCH_BARRACKS);
    bool tfac_ok = campaign_branch_alive(c, m, lf, PROD_BRANCH_TANK_FACTORY);

    int pop = campaign_count_faction_units(w, lf);
    const campaign_mission_t* ms = campaign_get_mission(c->active_mission);
    char air_buf[16];
    if (w->air_cd[lf] <= 0.05f) snprintf(air_buf, sizeof(air_buf), "RDY");
    else snprintf(air_buf, sizeof(air_buf), "%.0fs", ceilf(w->air_cd[lf]));

    char ehq_buf[24];
    if (is_mp && w->fog_enabled && !view->mp_enemy_hq_known) {
        snprintf(ehq_buf, sizeof(ehq_buf), "????");
    } else {
        snprintf(ehq_buf, sizeof(ehq_buf), "%4.0f/%4.0f", eh, em);
    }

    float top_h = 62.0f;
    push_rect_px(r, atlas, 0.0f, 0.0f, vp_w, top_h, abgr(10, 14, 16, 212));
    push_rect_px(r, atlas, 0.0f, top_h, vp_w, 1.0f, abgr(64, 78, 72, 185));

    char buf[256];
    snprintf(buf, sizeof(buf),
        "%s  REQ:%4.0f (+%.0f/s)  POP:%d/%d  OUR HQ:%4.0f/%4.0f  BRK:%s  TFAC:%s  ENEMY HQ:%s  AIR:%s  FPS:%.0f",
        ms ? ms->title : (is_mp ? "PVP" : "CAMPAIGN"), e->req, e->req_rate, pop, e->pop_cap,
        ph, pm, brk_ok ? "OK" : "LOST", tfac_ok ? "OK" : "LOST",
        ehq_buf, air_buf, view->fps);
    push_semplice_text(r, atlas, 8.0f, 6.0f, buf, abgr(232, 240, 210, 255));

    if (is_mp) {
        uint32_t our_kia = w->kia_by_faction[lf];
        uint32_t en_kia  = w->kia_by_faction[ef];
        snprintf(buf, sizeof(buf),
            "TIME:%3.0fs  MP:%s  SIDE:%s  PING:%dms  ENEMY KIA:%u  OUR KIA:%u  WTH:%s %+.0fC  ICE:%.2f  AUD:%s",
            c->mission_time, view->mp_is_host ? "HOST" : "CLIENT",
            (lf == 0u) ? "WEST" : "EAST", view->mp_rtt_ms,
            (unsigned)en_kia, (unsigned)our_kia,
            units_weather_name(w, m), m->temperature_c, m->freeze_level,
            hud_audio_label(view));
        push_semplice_text(r, atlas, 8.0f, 18.0f, buf, abgr(166, 204, 188, 255));

        push_semplice_text(r, atlas, 8.0f, 31.0f,
            "TAB/[HQ]:BASE  R:RETREAT  K:EJECT  RMB:RALLY  F1-F12:PRODUCE  BSP:CANCEL  J:AIR(120REQ)  ENTER:CHAT  ESC:MENU",
            abgr(164, 182, 178, 255));
        push_semplice_text(r, atlas, 8.0f, 44.0f,
            "CAM:WASD/MMB/Wheel  SEL:LMB/Drag  RMB:Move/Attack/Garrison  E:Rng P:Path G:Grid U:Aud",
            abgr(148, 168, 164, 255));
    } else {
        snprintf(buf, sizeof(buf),
            "TIME:%3.0fs  ENEMY KIA:%u  OUR KIA:%u  VETS:%d  PROMO:%d  WTH:%s %+.0fC  ICE:%.2f  A*Q:%u  AUD:%s",
            c->mission_time, (unsigned)c->enemy_kia, (unsigned)c->player_kia,
            c->survivors_count, c->promotions_count,
            units_weather_name(w, m), m->temperature_c, m->freeze_level,
            (unsigned)(q ? q->count : 0u),
            hud_audio_label(view));
        push_semplice_text(r, atlas, 8.0f, 18.0f, buf, abgr(166, 204, 188, 255));

        push_semplice_text(r, atlas, 8.0f, 31.0f,
            "TAB/[HQ]:BASE  R:RETREAT  K:EJECT  RMB:RALLY  F1-F12:PRODUCE  BSP:CANCEL  J:AIR(120REQ)  ESC:PAUSE",
            abgr(164, 182, 178, 255));
        push_semplice_text(r, atlas, 8.0f, 44.0f,
            "CAM:WASD/MMB/Wheel  SEL:LMB/Drag  RMB:Move/Attack/Garrison  E:Rng P:Path G:Grid U:Aud SPC",
            abgr(148, 168, 164, 255));
    }

    bool show_prod = (view->hq_selected || sel->sel_count == 0);
    if (show_prod) {
        float by = vp_h - 56.0f;
        push_rect_px(r, atlas, 0.0f, by - 1.0f, vp_w, 1.0f, abgr(64, 78, 72, 185));
        push_rect_px(r, atlas, 0.0f, by, vp_w, 56.0f, abgr(10, 14, 16, 218));

        if (e->prod_split) {
            draw_branch_queue_widget(r, atlas, 8.0f, by, 124.0f, "BRK", brk_ok,
                e->barracks_q.items, e->barracks_q.count, e->barracks_q.timer, e->barracks_q.total,
                abgr(136, 240, 120, 240));
            draw_branch_queue_widget(r, atlas, 142.0f, by, 132.0f, "TFAC", tfac_ok,
                e->tank_q.items, e->tank_q.count, e->tank_q.timer, e->tank_q.total,
                abgr(244, 198, 86, 240));
            draw_branch_queue_widget(r, atlas, 284.0f, by, 118.0f, "HQ", hq_ok,
                e->queue, e->queue_count, e->build_timer, e->build_total,
                abgr(122, 222, 244, 240));
            snprintf(buf, sizeof(buf),
                "RALLY:(%d,%d)  RMB:SET RALLY  POP:%d/%d",
                (int)e->rally_tx, (int)e->rally_ty, pop, e->pop_cap);
            push_semplice_text(r, atlas, 414.0f, by + 6.0f, buf, abgr(206, 226, 198, 255));
        } else if (e->queue_count > 0 && e->build_total > 0.0f) {
            float frac = 1.0f - e->build_timer / e->build_total;
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            snprintf(buf, sizeof(buf),
                "HQ BUILD: %s %.0f%%  Q:%d/%d  RALLY:(%d,%d)  RMB:SET RALLY  BSP:CANCEL",
                campaign_kind_label((unit_kind_t)e->queue[0]), frac * 100.0f,
                e->queue_count, HQ_QUEUE_MAX, (int)e->rally_tx, (int)e->rally_ty);
            push_rect_px(r, atlas, 8.0f, by + 14.0f, 110.0f, 3.0f, abgr(32, 42, 40, 235));
            push_rect_px(r, atlas, 8.0f, by + 14.0f, 110.0f * frac, 3.0f, abgr(136, 240, 120, 240));
            push_semplice_text(r, atlas, 126.0f, by + 7.0f, buf, abgr(222, 236, 206, 255));
        } else {
            snprintf(buf, sizeof(buf),
                "HQ READY  Q:0/%d  RALLY:(%d,%d)  RMB:SET RALLY  F1-F12 OR CLICK:PRODUCE  POP:%d/%d",
                HQ_QUEUE_MAX, (int)e->rally_tx, (int)e->rally_ty, pop, e->pop_cap);
            push_semplice_text(r, atlas, 8.0f, by + 7.0f, buf, abgr(206, 226, 198, 255));
        }
    }
    if (is_mp) {
        float chat_w = (vp_w - 16.0f < 540.0f) ? (vp_w - 16.0f) : 540.0f;
        draw_mp_chat_box(r, atlas, view, 8.0f, vp_h - 170.0f, chat_w, 106.0f, false);
    }
    draw_ui_buttons(r, atlas, view, 1);
}

static void draw_menu_screen(
    render_state_t* r, const atlas_t* atlas, const render_view_t* view,
    float vp_w, float vp_h)
{
    const campaign_t* c = view->campaign;
    app_screen_t scr = (app_screen_t)view->screen;
    push_rect_px(r, atlas, 0.0f, 0.0f, vp_w, vp_h, abgr(6, 10, 14, 178));

    float pw = (vp_w - 40.0f < 780.0f) ? (vp_w - 40.0f) : 780.0f;
    if (pw < 260.0f) pw = 260.0f;
    float px = (vp_w - pw) * 0.5f;
    float py = 32.0f;
    float ph = vp_h - 64.0f;
    push_rect_px(r, atlas, px, py, pw, ph, abgr(12, 18, 20, 232));
    push_rect_px(r, atlas, px, py, pw, 2.0f, abgr(118, 196, 128, 230));
    push_rect_px(r, atlas, px, py + ph - 2.0f, pw, 2.0f, abgr(84, 130, 110, 220));
    push_rect_px(r, atlas, px, py, 2.0f, ph, abgr(84, 130, 110, 220));
    push_rect_px(r, atlas, px + pw - 2.0f, py, 2.0f, ph, abgr(84, 130, 110, 220));

    char buf[256];
    int rank_cnt[4] = { 0, 0, 0, 0 };
    if (c) {
        for (int i = 0; i < c->roster_count; i++) {
            int rk = c->roster[i].rank;
            if (rk < 0) rk = 0;
            if (rk > 3) rk = 3;
            rank_cnt[rk]++;
        }
    }

    switch (scr) {
        case SCREEN_MAIN_MENU:
            push_semplice_text_scaled(r, atlas, px + 36.0f, py + 26.0f,
                                      "ISO-SOKOL", abgr(168, 244, 148, 255), 3);
            push_semplice_text(r, atlas, px + pw - 96.0f, py + 30.0f,
                               ISO_SOKOL_VERSION, abgr(146, 182, 166, 255));
            push_semplice_text(r, atlas, px + 36.0f, py + 64.0f,
                               "TINY TACTICAL CAMPAIGN  //  5 OPERATIONS  //  DESTROY THE ENEMY HQ",
                               abgr(176, 208, 190, 255));
            snprintf(buf, sizeof(buf),
                "SAVE: UNLOCKED OP.%02d  MISSIONS WON:%d  VETERANS:%d (ELITE:%d VET:%d REG:%d)",
                c ? (c->unlocked_mission + 1) : 1, c ? c->missions_won : 0,
                c ? c->roster_count : 0, rank_cnt[3], rank_cnt[2], rank_cnt[1]);
            push_semplice_text(r, atlas, px + 36.0f, py + 78.0f, buf, abgr(146, 182, 166, 255));
            break;
        case SCREEN_MISSION_SELECT:
            push_semplice_text_scaled(r, atlas, px + 32.0f, py + 20.0f,
                                      "MISSION SELECT", abgr(168, 244, 148, 255), 2);
            push_semplice_text(r, atlas, px + 32.0f, py + 48.0f,
                               "OBJECTIVE: DESTROY EASTERN ENEMY HQ WHILE DEFENDING YOUR HOME HQ",
                               abgr(176, 208, 190, 255));
            push_semplice_text(r, atlas, px + 32.0f, py + 60.0f,
                               "UP/DOWN: MOVE   ENTER: SELECT   ESC: BACK",
                               abgr(140, 174, 160, 255));
            break;
        case SCREEN_BRIEFING: {
            int midx = view->pending_mission;
            if (midx < 0) midx = 0;
            if (midx >= CAMPAIGN_MISSION_COUNT) midx = CAMPAIGN_MISSION_COUNT - 1;
            const campaign_mission_t* ms = campaign_get_mission(midx);
            static const char* k_wnames[4] = { "CLEAR", "RAIN", "FOG", "STORM" };
            int wni = (ms && ms->weather < 4u) ? (int)ms->weather : 0;
            push_semplice_text_scaled(r, atlas, px + 36.0f, py + 26.0f,
                                      ms ? ms->title : "OPERATION BRIEFING",
                                      abgr(168, 244, 148, 255), 2);
            push_semplice_text(r, atlas, px + 36.0f, py + 62.0f,
                               ms ? ms->brief : "DESTROY ENEMY HQ.", abgr(214, 228, 206, 255));
            if (ms) {
                snprintf(buf, sizeof(buf),
                    "MAP: %dx%d  CLIMATE: %s %+.0fC  START REQ: %.0f  FORCE: %d  POP CAP: %d",
                    ms->map_w, ms->map_h, k_wnames[wni], ms->temp_c,
                    ms->start_req, ms->player_start_units, ms->player_pop_cap);
                push_semplice_text(r, atlas, px + 36.0f, py + 80.0f, buf, abgr(176, 208, 190, 255));
                snprintf(buf, sizeof(buf),
                    "OUR HQ: %.0f HP  ENEMY HQ: %.0f HP  ENEMY FORCE: %d  AI INCOME: %.2fx",
                    ms->player_hq_hp, ms->enemy_hq_hp,
                    ms->enemy_start_units, ms->ai_income_mult);
                push_semplice_text(r, atlas, px + 36.0f, py + 94.0f, buf, abgr(176, 208, 190, 255));
            }
            snprintf(buf, sizeof(buf),
                "CARRIED VETERANS: %d  [ELITE:%d  VETERAN:%d  REGULAR:%d  ROOKIE:%d]",
                c ? c->roster_count : 0, rank_cnt[3], rank_cnt[2], rank_cnt[1], rank_cnt[0]);
            push_semplice_text(r, atlas, px + 36.0f, py + 112.0f, buf, abgr(248, 232, 164, 255));
            push_semplice_text(r, atlas, px + 36.0f, py + 132.0f,
                               "PARALLEL PRODUCTION (HQ+BRK+TFAC): F1-F12/CLICK  RMB:RALLY  K:EJECT  J:AIR(120REQ)",
                               abgr(140, 174, 160, 255));
            break;
        }
        case SCREEN_PAUSED:
            push_semplice_text_scaled(r, atlas, px + 36.0f, py + 26.0f,
                                      view->game_mode == GAME_MODE_MULTIPLAYER ? "MATCH MENU" : "PAUSED",
                                      abgr(168, 244, 148, 255), 3);
            push_semplice_text(r, atlas, px + 36.0f, py + 70.0f,
                               view->game_mode == GAME_MODE_MULTIPLAYER
                                   ? "LIVE MULTIPLAYER MATCH CONTINUES IN BACKGROUND"
                                   : (view->game_mode == GAME_MODE_CAMPAIGN
                                       ? "OBJECTIVE: DESTROY ENEMY COMMAND HQ / PROTECT YOUR HQ"
                                       : "SANDBOX BATTLE  //  ALL EDITOR & DEBUG TOOLS ACTIVE"),
                               abgr(182, 212, 194, 255));
            break;
        case SCREEN_VICTORY:
            push_semplice_text_scaled(r, atlas, px + 36.0f, py + 26.0f,
                                      "MISSION VICTORY", abgr(168, 244, 148, 255), 3);
            snprintf(buf, sizeof(buf),
                "ENEMY COMMAND HQ DESTROYED   TIME:%.0fs   ENEMY KIA:%u   OUR KIA:%u",
                c ? c->mission_time : 0.0f,
                c ? (unsigned)c->enemy_kia : 0u, c ? (unsigned)c->player_kia : 0u);
            push_semplice_text(r, atlas, px + 36.0f, py + 72.0f, buf, abgr(214, 228, 206, 255));
            snprintf(buf, sizeof(buf),
                "SURVIVING VETERANS:%d   PROMOTIONS:%d   ROSTER:%d   WINS:%d",
                c ? c->survivors_count : 0, c ? c->promotions_count : 0,
                c ? c->roster_count : 0, c ? c->missions_won : 0);
            push_semplice_text(r, atlas, px + 36.0f, py + 88.0f, buf, abgr(248, 232, 164, 255));
            if (c && c->campaign_completed) {
                push_semplice_text(r, atlas, px + 36.0f, py + 110.0f,
                                   "ALL 5 OPERATIONS COMPLETE - CAMPAIGN FINISHED",
                                   abgr(150, 240, 170, 255));
            }
            break;
        case SCREEN_DEFEAT:
            push_semplice_text_scaled(r, atlas, px + 36.0f, py + 26.0f,
                                      "HEADQUARTERS LOST", abgr(248, 112, 92, 255), 3);
            snprintf(buf, sizeof(buf),
                "OUR COMMAND HQ COLLAPSED   TIME:%.0fs   ENEMY KIA:%u   OUR KIA:%u",
                c ? c->mission_time : 0.0f,
                c ? (unsigned)c->enemy_kia : 0u, c ? (unsigned)c->player_kia : 0u);
            push_semplice_text(r, atlas, px + 36.0f, py + 72.0f, buf, abgr(214, 228, 206, 255));
            push_semplice_text(r, atlas, px + 36.0f, py + 92.0f,
                               "PRE-MISSION VETERAN ROSTER PRESERVED - RETRY WITH THE SAME FORCE",
                               abgr(248, 232, 164, 255));
            break;
        case SCREEN_MP_MENU: {
            push_semplice_text_scaled(r, atlas, px + 32.0f, py + 20.0f,
                                      "MULTIPLAYER  (LAN / IP)", abgr(168, 244, 148, 255), 2);
            push_semplice_text(r, atlas, px + 32.0f, py + 50.0f,
                               "2-PLAYER 1V1 PVP  //  HOST-AUTHORITATIVE 60 HZ  //  TCP 27450 + LAN UDP 27451",
                               abgr(176, 208, 190, 255));
            push_semplice_text(r, atlas, px + 32.0f, py + 66.0f,
                               "CLICK CALLSIGN OR JOIN IP:PORT TO EDIT  //  ENTER TO JOIN  //  ESC: BACK",
                               abgr(140, 174, 160, 255));
            push_semplice_text(r, atlas, px + 32.0f, py + 214.0f,
                               "DISCOVERED LAN GAMES:", abgr(248, 232, 164, 255));
            if (view->mp_status && view->mp_status[0]) {
                snprintf(buf, sizeof(buf), "STATUS: %s", view->mp_status);
                push_semplice_text(r, atlas, px + 32.0f, py + ph - 26.0f, buf, abgr(132, 232, 250, 255));
            }
            break;
        }
        case SCREEN_MP_LOBBY: {
            const net_session_t* net = view->net;
            bool is_host = (net && net->role == NET_ROLE_HOST) || view->mp_is_host;
            uint8_t hf = net ? net->lobby.host_faction : 0u;
            uint8_t lf = view->local_faction & 1u;
            push_semplice_text_scaled(r, atlas, px + 32.0f, py + 20.0f,
                                      "MULTIPLAYER LOBBY", abgr(168, 244, 148, 255), 2);
            snprintf(buf, sizeof(buf), "ROLE:%s  PORT:%u  PING:%dms",
                     is_host ? "HOST" : "CLIENT",
                     net ? (unsigned)net->listen_port : (unsigned)NET_DEFAULT_PORT,
                     view->mp_rtt_ms);
            push_semplice_text(r, atlas, px + pw - 220.0f, py + 26.0f, buf, abgr(166, 208, 198, 255));

            /* West & East slot strips */
            for (int side = 0; side < 2; side++) {
                float sy = py + 56.0f + (float)side * 36.0f;
                float sw = pw - 64.0f;
                bool host_here = (hf == (uint8_t)side);
                bool occ = host_here || (net && net->lobby.client_connected);
                const char* pname = host_here
                    ? (net ? net->lobby.host_name : "HOST")
                    : ((net && net->lobby.client_connected) ? net->lobby.client_name : "WAITING FOR OPPONENT...");
                const char* badge = host_here
                    ? "[HOST / READY]"
                    : ((net && net->lobby.client_connected)
                        ? (net->lobby.client_ready ? "[CLIENT / READY]" : "[CLIENT / NOT READY]")
                        : "[OPEN]");
                bool is_you = (lf == (uint8_t)side) && occ;
                uint32_t sbg = (side == 0) ? abgr(24, 38, 28, 224) : abgr(42, 24, 24, 224);
                uint32_t sbd = (side == 0) ? abgr(138, 214, 128, 235) : abgr(228, 118, 108, 235);
                push_rect_px(r, atlas, px + 32.0f, sy, sw, 28.0f, sbg);
                push_rect_px(r, atlas, px + 32.0f, sy, sw, 1.0f, sbd);
                push_rect_px(r, atlas, px + 32.0f, sy + 27.0f, sw, 1.0f, sbd);
                snprintf(buf, sizeof(buf), "%s  %-16s %s  %s",
                         (side == 0) ? "WEST (OLIVE)  " : "EAST (CRIMSON)",
                         pname, is_you ? "(YOU)" : "     ", badge);
                push_semplice_text(r, atlas, px + 42.0f, sy + 9.0f, buf,
                                   occ ? abgr(234, 244, 224, 255) : abgr(156, 168, 164, 215));
            }

            if (view->mp_status && view->mp_status[0]) {
                snprintf(buf, sizeof(buf), "STATUS: %s", view->mp_status);
                push_semplice_text(r, atlas, px + 32.0f, py + 132.0f, buf, abgr(132, 232, 250, 255));
            }

            float chat_y = py + 272.0f;
            float chat_h = ph - 288.0f;
            if (chat_h < 96.0f) chat_h = 96.0f;
            draw_mp_chat_box(r, atlas, view, px + 32.0f, chat_y, pw - 64.0f, chat_h, true);
            break;
        }
        case SCREEN_MP_RESULT: {
            const net_session_t* net = view->net;
            uint8_t lf = view->local_faction & 1u;
            uint8_t reason = net ? net->end_reason : (uint8_t)NET_END_TIMEOUT;
            bool disc = (!net || net->state == NET_STATE_DISCONNECTED ||
                         reason == NET_END_TIMEOUT || net->winner_faction >= 2u);
            bool won = (!disc && net->winner_faction == lf);
            const char* title = disc
                ? ((reason == NET_END_HOST_QUIT) ? "HOST LEFT MATCH" : "CONNECTION LOST")
                : (won ? "MULTIPLAYER VICTORY" : "MULTIPLAYER DEFEAT");
            uint32_t tcol = disc ? abgr(244, 198, 86, 255)
                          : (won ? abgr(168, 244, 148, 255) : abgr(248, 112, 92, 255));
            push_semplice_text_scaled(r, atlas, px + 36.0f, py + 26.0f, title, tcol, 3);

            const char* detail = "MATCH COMPLETE";
            if (reason == NET_END_HQ_DESTROYED) {
                detail = won ? "ENEMY COMMAND HQ DESTROYED" : "YOUR COMMAND HQ WAS DESTROYED";
            } else if (reason == NET_END_HOST_QUIT) {
                detail = "HOST LEFT THE MATCH";
            } else if (reason == NET_END_CLIENT_QUIT) {
                detail = "OPPONENT LEFT THE MATCH";
            } else if (disc) {
                detail = (view->mp_status && view->mp_status[0]) ? view->mp_status : "PEER DISCONNECTED / TIMED OUT";
            }
            push_semplice_text(r, atlas, px + 36.0f, py + 74.0f, detail, abgr(214, 228, 206, 255));

            float mt = net ? net->end_mission_time : (c ? c->mission_time : 0.0f);
            unsigned wkia = net ? (unsigned)net->end_kia[0] : (c ? (unsigned)c->player_kia : 0u);
            unsigned ekia = net ? (unsigned)net->end_kia[1] : (c ? (unsigned)c->enemy_kia : 0u);
            snprintf(buf, sizeof(buf),
                "TIME: %.0fs   WEST KIA: %u   EAST KIA: %u   YOUR SIDE: %s",
                mt, wkia, ekia, (lf == 0u) ? "WEST" : "EAST");
            push_semplice_text(r, atlas, px + 36.0f, py + 94.0f, buf, abgr(248, 232, 164, 255));
            if (net && net->role == NET_ROLE_CLIENT && !disc && reason == NET_END_HQ_DESTROYED && net->peer_sock >= 0) {
                push_semplice_text(r, atlas, px + 36.0f, py + 114.0f,
                                   "WAITING FOR HOST TO RETURN TO LOBBY FOR REMATCH...",
                                   abgr(132, 232, 250, 255));
            } else if (net && net->peer_sock < 0 && view->mp_status && view->mp_status[0]) {
                snprintf(buf, sizeof(buf), "STATUS: %s", view->mp_status);
                push_semplice_text(r, atlas, px + 36.0f, py + 114.0f, buf, abgr(244, 198, 86, 255));
            }
            break;
        }
        default: break;
    }
    int btn_scale = (scr == SCREEN_MP_MENU || scr == SCREEN_MP_LOBBY) ? 1 : 2;
    draw_ui_buttons(r, atlas, view, btn_scale);
}

static void emit_unit_inspector(
    render_state_t* r, const map_t* m, const unit_world_t* w,
    const atlas_t* atlas, float vp_w, float vp_h, const hud_sel_t* s)
{
    int sel_count = s->sel_count;
    int first_sel = s->first_sel;
    if (sel_count <= 0) return;
    char buf[256];
    bool has_extra = (sel_count == 1 && first_sel >= 0 &&
                      (w->units[first_sel].kind == UNIT_SUPPLY || w->units[first_sel].kind == UNIT_MEDIC ||
                       w->units[first_sel].kind == UNIT_DRONE || w->units[first_sel].kind == UNIT_SCOUT));
    float bot_h = has_extra ? 42.0f : 32.0f;
    float by = vp_h - bot_h;
    push_rect_px(r, atlas, 0.0f, by - 1.0f, vp_w, 1.0f, abgr(64, 78, 72, 185));
    push_rect_px(r, atlas, 0.0f, by, vp_w, bot_h, abgr(10, 14, 16, 205));

    if (sel_count == 1 && first_sel >= 0) {
        const unit_t* u = &w->units[first_sel];
        static const char* k_inj[3] = { "OK", "LIGHT", "HEAVY" };
        static const char* k_st[3]  = { "IDLE", "MOVING", "ROUTED" };
        injury_level_t inj = unit_injury_level(u);
        float rng = unit_attack_range((unit_kind_t)u->kind);
        if (u->kind == UNIT_SUPPLY) rng = unit_supply_aura_range(UNIT_SUPPLY);
        else if (u->kind == UNIT_MEDIC) rng = unit_heal_aura_range(UNIT_MEDIC);
        else if (u->kind == UNIT_DRONE) rng = unit_vision_range(UNIT_DRONE);
        else if (u->garrison_bldg >= 0 && u->kind != UNIT_ARTILLERY && u->kind != UNIT_HEAVY_ARTY) rng += 1.5f;

        char gbuf[32] = "";
        if (u->garrison_bldg >= 0) snprintf(gbuf, sizeof(gbuf), "  [GARRISON #%d]", (int)u->garrison_bldg);

        const char* st_str = (u->retreating && u->state != UNIT_STATE_ROUTED)
                           ? "RETREAT" : k_st[u->state < 3 ? u->state : 0];
        snprintf(buf, sizeof(buf),
            "[%s #%d]  RANK:%s (XP:%u)  STATE:%s  PSYCH:%s (SUPP:%.0f%%)  RNG:%.1f  VIS:%.1f  H:%u%s",
            unit_kind_name((unit_kind_t)u->kind), first_sel,
            unit_rank_name(u->rank), (unsigned)u->xp,
            st_str,
            unit_psych_name(u->psych_state), u->suppression, rng,
            unit_vision_range((unit_kind_t)u->kind),
            (unsigned)map_get_height(m, (int)floorf(u->x), (int)floorf(u->y)), gbuf);
        push_semplice_text(r, atlas, 8.0f, by + 6.0f, buf, abgr(248, 232, 164, 255));

        snprintf(buf, sizeof(buf),
            "HP:%3.0f/%3.0f (%s)  AMMO:%u/%u  SUP:%3.0f  MOR:%3.0f  FRAGS:%u  REL:%ums  ACC:%.0f%%  PWR:%.2fx",
            u->hp, u->hp_max, k_inj[inj],
            (unsigned)u->ammo, (unsigned)u->ammo_max,
            u->supply, u->morale, (unsigned)u->frags,
            (unsigned)unit_effective_reload_ms(u),
            unit_precision(u) * 100.0f,
            unit_damage_mult(u));
        push_semplice_text(r, atlas, 8.0f, by + 18.0f, buf, abgr(214, 230, 220, 255));

        if (u->kind == UNIT_SUPPLY) {
            snprintf(buf, sizeof(buf),
                "CARGO: SUP %.0f/%.0f  AMMO %u/%u  AURA 2.5: RESUPPLY + REPAIR VEH/BLDG (+14/+16 HP/s)",
                u->cargo_supply, u->cargo_supply_max,
                (unsigned)u->cargo_ammo, (unsigned)u->cargo_ammo_max);
            push_semplice_text(r, atlas, 8.0f, by + 29.0f, buf, abgr(130, 232, 248, 255));
        } else if (u->kind == UNIT_MEDIC) {
            snprintf(buf, sizeof(buf),
                "MEDKIT: %.0f/%.0f   HEAL AURA: 2.5 TILES (+14 HP/s, -12 SUPP/s, AUTO-RUSHES WOUNDED)",
                u->cargo_supply, u->cargo_supply_max);
            push_semplice_text(r, atlas, 8.0f, by + 29.0f, buf, abgr(126, 248, 164, 255));
        } else if (u->kind == UNIT_DRONE || u->kind == UNIT_SCOUT) {
            snprintf(buf, sizeof(buf),
                "RECON SPOTTER: VIS %.0f TILES%s  (+1.5 RNG & +12%% ACC FOR FRIENDLY SNIPERS & ARTILLERY)",
                unit_vision_range((unit_kind_t)u->kind),
                (u->kind == UNIT_DRONE) ? " (UNOBSTRUCTED AIR FLIGHT)" : " (FOREST STEALTH)");
            push_semplice_text(r, atlas, 8.0f, by + 29.0f, buf, abgr(120, 224, 255, 255));
        }
    } else {
        static const char* k_abbr[UNIT_KIND_COUNT] = {
            "INF", "TNK", "SUP", "MG", "SNP", "ART", "MED",
            "GRN", "SCT", "AT", "LTK", "HTK", "HAR", "DRN"
        };
        int pos = snprintf(buf, sizeof(buf), "[GRP:%d]", sel_count);
        for (int k = 0; k < UNIT_KIND_COUNT && pos < (int)sizeof(buf) - 36; k++) {
            if (s->sel_by_kind[k] > 0) {
                pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " %s:%d", k_abbr[k], s->sel_by_kind[k]);
            }
        }
        snprintf(buf + pos, sizeof(buf) - (size_t)pos, "  GAR:%d WND:%d PIN:%d RT:%d RET:%d",
                 s->sel_garrison, s->sel_wounded, s->sel_pinned, s->sel_routed, s->sel_retreating);
        push_semplice_text(r, atlas, 8.0f, by + 6.0f, buf, abgr(248, 232, 164, 255));

        snprintf(buf, sizeof(buf),
            "AVG HP:%3.0f%%   AMMO:%u/%u   AVG SUPPLY:%3.0f   AVG MORALE:%3.0f   AVG SUPP:%3.0f%%",
            s->sum_hp_pct / (float)sel_count,
            (unsigned)s->sum_ammo, (unsigned)s->sum_ammo_max,
            s->sum_sup / (float)sel_count,
            s->sum_mor / (float)sel_count,
            s->sum_supp / (float)sel_count);
        push_semplice_text(r, atlas, 8.0f, by + 18.0f, buf, abgr(214, 230, 220, 255));
    }
}

static void emit_hud_batch(
    render_state_t* r,
    const map_t* m, const unit_world_t* w, const path_queue_t* q,
    const atlas_t* atlas, render_view_t* view, float vp_w, float vp_h)
{
    static const char* k_brush[7] = { "SELECT", "ROCK", "ROAD", "MUD", "FOREST", "TRENCH", "ELEV" };
    static const char* k_pmode[3] = { "FADE", "ALWAYS", "OFF" };
    int bm = (view->brush_mode >= 0 && view->brush_mode < 7) ? view->brush_mode : 0;
    int pm = (view->path_mode >= 0 && view->path_mode < 3) ? view->path_mode : 0;

    render_build_ui(view, m, w, vp_w, vp_h);
    hud_sel_t sel = hud_sel_collect(w);
    int sel_count = sel.sel_count;

    if ((app_screen_t)view->screen != SCREEN_PLAYING) {
        draw_menu_screen(r, atlas, view, vp_w, vp_h);
        return;
    }
    if (view->game_mode == GAME_MODE_CAMPAIGN || view->game_mode == GAME_MODE_MULTIPLAYER) {
        draw_campaign_hud(r, m, w, q, atlas, view, vp_w, vp_h, &sel);
        if (!view->hq_selected && sel_count > 0) {
            emit_unit_inspector(r, m, w, atlas, vp_w, vp_h, &sel);
        }
        return;
    }

    const char* ice_tag = map_is_river_frozen(m) ? " [ICE]" : (map_is_mud_frozen(m) ? " [FMUD]" : "");

    // Top dark backdrop strip
    float top_h = view->show_hud ? 50.0f : 28.0f;
    push_rect_px(r, atlas, 0.0f, 0.0f, vp_w, top_h, abgr(10, 14, 16, 200));
    push_rect_px(r, atlas, 0.0f, top_h, vp_w, 1.0f, abgr(64, 78, 72, 185));

    char buf[256];
    snprintf(buf, sizeof(buf),
        "ISO-SOKOL  %dx%d  FPS:%4.0f (%.1fms)  Z:%.1fx  SPD:%d%%  UNITS:%d  SEL:%d  SHOTS:%llu  KIA:%llu  WTH:%s  TMP:%+.0fC%s%s",
        m->w, m->h, view->fps, view->frame_ms, view->zoom,
        (int)lroundf((view->sim_speed > 0.0f ? view->sim_speed : 1.0f) * 100.0f),
        w->active_count, sel_count,
        (unsigned long long)w->total_shots_fired,
        (unsigned long long)w->total_casualties,
        units_weather_name(w, m), m->temperature_c, ice_tag,
        view->paused ? " [PAUSED]" : "");
    push_semplice_text(r, atlas, 8.0f, 6.0f, buf, abgr(220, 236, 208, 255));

    char air_buf[16];
    if (w->air_cd[0] <= 0.05f) snprintf(air_buf, sizeof(air_buf), "RDY");
    else snprintf(air_buf, sizeof(air_buf), "%.0fs", ceilf(w->air_cd[0]));

    snprintf(buf, sizeof(buf),
        "A* Q:%u AVG:%.0fus  DECALS:%d  FX:%d  FOW:%s  AIR:%s  BRUSH:%s  PATHS:%s  ERANGE:%s  AUD:%s",
        q->count, w->avg_astar_us,
        w->decal_count, w->particle_count,
        w->fog_enabled ? "ON" : "OFF",
        air_buf,
        k_brush[bm], k_pmode[pm],
        view->show_enemy_ranges ? "ON" : "OFF",
        hud_audio_label(view));
    push_semplice_text(r, atlas, 8.0f, 17.0f, buf, abgr(168, 204, 188, 255));

    if (view->show_hud) {
        push_semplice_text(r, atlas, 8.0f, 28.0f,
            "CAM:WASD/MMB/Wheel  SEL:LMB/Drag/DblClick/Bldg  RMB:Move/Garrison/Attack  K:Eject  I:FOW  J:AirStrike  1-4:Army  T:Assault",
            abgr(164, 182, 178, 255));
        push_semplice_text(r, atlas, 8.0f, 39.0f,
            "ENV: O:Weather Z:Temp  BRUSH: B:Rock R:Road M:Mud L:Forest N:Trench Y:Elev  E:Rng P:Path G:Grid U:Aud [ ]/0:Spd SPC/Q",
            abgr(150, 168, 166, 255));
    }

    // Bottom-left tactical & psychology inspector
    emit_unit_inspector(r, m, w, atlas, vp_w, vp_h, &sel);
}

void render_frame(
    render_state_t* r,
    const map_t* m,
    const unit_world_t* w,
    const path_queue_t* q,
    const atlas_t* atlas,
    render_view_t* view)
{
    const float vp_w = (float)sapp_width();
    const float vp_h = (float)sapp_height();
    if (vp_w < 1.0f || vp_h < 1.0f) return;
    const uint8_t lf = view->local_faction & 1u;
    const uint8_t ef = lf ^ 1u;
    const bool is_tactical_mode = (view->game_mode == GAME_MODE_CAMPAIGN ||
                                   view->game_mode == GAME_MODE_MULTIPLAYER);

    r->inst_count = 0;
    r->inst_limit = RENDER_MAX_INSTANCES - RENDER_HUD_RESERVE;
    r->terrain_vert_count = 0;
    r->terrain_idx_count = 0;

    // 1. Layer 0: Smooth 3D sloped terrain mesh (4-triangle center-fan per tile + shaded cliff/abutment skirts)
    // Drawn strictly underneath all decals & movable sprites so ground tiles NEVER clip unit treads/feet!
    iso_tile_bounds_t bounds = iso_visible_tile_bounds(
        view->cam_x, view->cam_y, view->zoom, vp_w, vp_h, m->w, m->h, 10);

    const float hu = 0.5f / (float)ATLAS_W;
    const float hv = 0.5f / (float)ATLAS_H;
    int sort_count = 0;
    int vis_tiles = 0;
    for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
        for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
            int idx = ty * m->w + tx;
            uint8_t tfog = units_tile_fog(w, lf, tx, ty);
            terrain_t t = (terrain_t)m->terrain[idx];
            bool is_liquid = (t == TERRAIN_WATER && !(map_is_river_frozen(m) && m->ice_broken[idx] == 0u));

            float ch[4];
            map_tile_corner_heights(m, tx, ty, ch);
            float hc = 0.25f * (ch[0] + ch[1] + ch[2] + ch[3]);

            uint32_t base_tint = 0;
            sprite_id_t sid = mesh_tile_sprite(m, tx, ty, ch, &base_tint);

            uint32_t c_nw = compute_vertex_lit_color(m, w, tx,     ty,     ch[0], t, base_tint, tfog, view->anim_time, lf, is_liquid);
            uint32_t c_ne = compute_vertex_lit_color(m, w, tx + 1, ty,     ch[1], t, base_tint, tfog, view->anim_time, lf, is_liquid);
            uint32_t c_se = compute_vertex_lit_color(m, w, tx + 1, ty + 1, ch[2], t, base_tint, tfog, view->anim_time, lf, is_liquid);
            uint32_t c_sw = compute_vertex_lit_color(m, w, tx,     ty + 1, ch[3], t, base_tint, tfog, view->anim_time, lf, is_liquid);
            uint32_t c_mid = blend_four_colors(c_nw, c_ne, c_se, c_sw);

            iso_vec2_t p_nw = iso_world_to_screen_h((float)tx,       (float)ty,       ch[0]);
            iso_vec2_t p_ne = iso_world_to_screen_h((float)(tx + 1), (float)ty,       ch[1]);
            iso_vec2_t p_se = iso_world_to_screen_h((float)(tx + 1), (float)(ty + 1), ch[2]);
            iso_vec2_t p_sw = iso_world_to_screen_h((float)tx,       (float)(ty + 1), ch[3]);
            iso_vec2_t p_c  = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, hc);

            // Emit vertex-matched shaded cliff / bridge-abutment skirts on SW (ty+1) and SE (tx+1) drops
            terrain_t sw_t = map_in_bounds(m, tx, ty + 1) ? (terrain_t)m->terrain[(ty + 1) * m->w + tx] : TERRAIN_WATER;
            bool may_have_sw_drop = (ch[3] > 0.01f || ch[2] > 0.01f) &&
                (!map_in_bounds(m, tx, ty + 1) ||
                 sw_t == TERRAIN_WATER || sw_t == TERRAIN_ROAD || sw_t == TERRAIN_DEPOT ||
                 t == TERRAIN_ROAD || t == TERRAIN_DEPOT ||
                 m->bldg_at[idx] >= 0 || m->bldg_at[(ty + 1) * m->w + tx] >= 0 ||
                 abs((int)m->height[idx] - (int)m->height[(ty + 1) * m->w + tx]) >= 2);
            if (may_have_sw_drop) {
                float nb_ch[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                terrain_t nb_t = TERRAIN_GRASS;
                if (map_in_bounds(m, tx, ty + 1)) {
                    map_tile_corner_heights(m, tx, ty + 1, nb_ch);
                    nb_t = sw_t;
                }
                if (ch[3] > nb_ch[0] + 0.08f || ch[2] > nb_ch[1] + 0.08f) {
                    float b0 = (ch[3] < nb_ch[0]) ? ch[3] : nb_ch[0];
                    float b1 = (ch[2] < nb_ch[1]) ? ch[2] : nb_ch[1];
                    float drop = ((ch[3] - b0) > (ch[2] - b1)) ? (ch[3] - b0) : (ch[2] - b1);
                    bool stone = (t == TERRAIN_ROAD || t == TERRAIN_DEPOT || t == TERRAIN_RUBBLE || t == TERRAIN_ROCK ||
                                  nb_t == TERRAIN_WATER || drop >= 2.2f);
                    sprite_id_t wsid = stone ? SPR_MESH_CLIFF_STONE : SPR_MESH_CLIFF_EARTH;
                    iso_vec2_t pb0 = iso_world_to_screen_h((float)tx,       (float)(ty + 1), b0);
                    iso_vec2_t pb1 = iso_world_to_screen_h((float)(tx + 1), (float)(ty + 1), b1);
                    uint32_t wl_base = apply_fow_shade(apply_frost_tint(abgr(240, 240, 242, 255), m->freeze_level * 0.65f), tfog);
                    float sh0 = m->vshadow[(ty + 1) * (m->w + 1) + tx];
                    float sh1 = m->vshadow[(ty + 1) * (m->w + 1) + (tx + 1)];
                    /* SW cliff wall faces screen-left -> warmly lit by WNW sun */
                    uint32_t ct0 = scale_rgb_tint(wl_base, 1.07f * sh0, 1.04f * sh0, 0.99f * sh0);
                    uint32_t ct1 = scale_rgb_tint(wl_base, 1.07f * sh1, 1.04f * sh1, 0.99f * sh1);
                    uint32_t cb0 = scale_rgb_tint(ct0, 0.84f, 0.84f, 0.86f);
                    uint32_t cb1 = scale_rgb_tint(ct1, 0.84f, 0.84f, 0.86f);
                    push_cliff_quad(r, atlas, wsid, p_sw, p_se, pb1, pb0, ct0, ct1, cb1, cb0);
                }
            }
            terrain_t se_t = map_in_bounds(m, tx + 1, ty) ? (terrain_t)m->terrain[ty * m->w + (tx + 1)] : TERRAIN_WATER;
            bool may_have_se_drop = (ch[1] > 0.01f || ch[2] > 0.01f) &&
                (!map_in_bounds(m, tx + 1, ty) ||
                 se_t == TERRAIN_WATER || se_t == TERRAIN_ROAD || se_t == TERRAIN_DEPOT ||
                 t == TERRAIN_ROAD || t == TERRAIN_DEPOT ||
                 m->bldg_at[idx] >= 0 || m->bldg_at[ty * m->w + (tx + 1)] >= 0 ||
                 abs((int)m->height[idx] - (int)m->height[ty * m->w + (tx + 1)]) >= 2);
            if (may_have_se_drop) {
                float nb_ch[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
                terrain_t nb_t = TERRAIN_GRASS;
                if (map_in_bounds(m, tx + 1, ty)) {
                    map_tile_corner_heights(m, tx + 1, ty, nb_ch);
                    nb_t = (terrain_t)m->terrain[ty * m->w + (tx + 1)];
                }
                if (ch[1] > nb_ch[0] + 0.08f || ch[2] > nb_ch[3] + 0.08f) {
                    float b0 = (ch[1] < nb_ch[0]) ? ch[1] : nb_ch[0];
                    float b1 = (ch[2] < nb_ch[3]) ? ch[2] : nb_ch[3];
                    float drop = ((ch[1] - b0) > (ch[2] - b1)) ? (ch[1] - b0) : (ch[2] - b1);
                    bool stone = (t == TERRAIN_ROAD || t == TERRAIN_DEPOT || t == TERRAIN_RUBBLE || t == TERRAIN_ROCK ||
                                  nb_t == TERRAIN_WATER || drop >= 2.2f);
                    sprite_id_t wsid = stone ? SPR_MESH_CLIFF_STONE : SPR_MESH_CLIFF_EARTH;
                    iso_vec2_t pb0 = iso_world_to_screen_h((float)(tx + 1), (float)ty,       b0);
                    iso_vec2_t pb1 = iso_world_to_screen_h((float)(tx + 1), (float)(ty + 1), b1);
                    uint32_t wl_base = apply_fow_shade(apply_frost_tint(abgr(240, 240, 242, 255), m->freeze_level * 0.65f), tfog);
                    float sh0 = m->vshadow[ty * (m->w + 1) + (tx + 1)];
                    float sh1 = m->vshadow[(ty + 1) * (m->w + 1) + (tx + 1)];
                    /* SE cliff wall faces screen-right -> deeply shaded away from WNW sun */
                    uint32_t ct0 = scale_rgb_tint(wl_base, 0.66f * sh0, 0.68f * sh0, 0.74f * sh0);
                    uint32_t ct1 = scale_rgb_tint(wl_base, 0.66f * sh1, 0.68f * sh1, 0.74f * sh1);
                    uint32_t cb0 = scale_rgb_tint(ct0, 0.80f, 0.82f, 0.86f);
                    uint32_t cb1 = scale_rgb_tint(ct1, 0.80f, 0.82f, 0.86f);
                    push_cliff_quad(r, atlas, wsid, p_ne, p_se, pb1, pb0, ct0, ct1, cb1, cb0);
                }
            }

            // Emit smooth 4-triangle center-fan tile (5 vertices, 12 indices, 100% opaque 24x24 patch)
            if (r->terrain_vert_count + 5 <= RENDER_MAX_TERRAIN_VERTS &&
                r->terrain_idx_count + 12 <= RENDER_MAX_TERRAIN_INDICES) {
                const sprite_rect_t* sr = &atlas->rects[sid];
                float u0 = sr->u0 + hu, u1 = sr->u1 - hu;
                float v0 = sr->v0 + hv, v1 = sr->v1 - hv;
                float um = 0.5f * (u0 + u1), vm = 0.5f * (v0 + v1);

                uint32_t base = (uint32_t)r->terrain_vert_count;
                r->terrain_verts[base + 0] = (terrain_vtx_t){ p_nw.x, p_nw.y, u0, v0, c_nw };
                r->terrain_verts[base + 1] = (terrain_vtx_t){ p_ne.x, p_ne.y, u1, v0, c_ne };
                r->terrain_verts[base + 2] = (terrain_vtx_t){ p_se.x, p_se.y, u1, v1, c_se };
                r->terrain_verts[base + 3] = (terrain_vtx_t){ p_sw.x, p_sw.y, u0, v1, c_sw };
                r->terrain_verts[base + 4] = (terrain_vtx_t){ p_c.x,  p_c.y,  um, vm, c_mid };
                r->terrain_vert_count += 5;

                uint32_t* tidx = &r->terrain_indices[r->terrain_idx_count];
                tidx[0]  = base + 0; tidx[1]  = base + 1; tidx[2]  = base + 4;
                tidx[3]  = base + 1; tidx[4]  = base + 2; tidx[5]  = base + 4;
                tidx[6]  = base + 2; tidx[7]  = base + 3; tidx[8]  = base + 4;
                tidx[9]  = base + 3; tidx[10] = base + 0; tidx[11] = base + 4;
                r->terrain_idx_count += 12;
            }
            vis_tiles++;

            if (tfog == FOG_UNEXPLORED) continue;

            if (t == TERRAIN_ROCK && sort_count < RENDER_MAX_SORT) {
                r->sort_items[sort_count++] = (render_sort_item_t){
                    .depth = iso_depth_key((float)tx + 0.5f, (float)ty + 0.5f),
                    .idx = (uint16_t)idx,
                    .kind = 1u
                };
            } else if (m->prop_kind[idx] != PROP_NONE && m->bldg_at[idx] < 0) {
                uint8_t pk = m->prop_kind[idx];
                bool flat_prop = (pk == PROP_STUMP || pk == PROP_RUINED_WALL || pk == PROP_SCRAP || pk == PROP_CRATER);
                if (!flat_prop && sort_count < RENDER_MAX_SORT) {
                    r->sort_items[sort_count++] = (render_sort_item_t){
                        .depth = iso_depth_key((float)tx + 0.5f, (float)ty + 0.5f) + 0.02f,
                        .idx = (uint16_t)idx,
                        .kind = 4u
                    };
                }
            }
        }
    }
    view->visible_tiles = vis_tiles;

    // 2. Layer 1: Ground craters -> deterministic decals (tracks -> blood -> corpses -> wrecks) -> flat stump/ruined-wall/scrap props
    for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
        for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
            int idx = ty * m->w + tx;
            uint8_t tfog = units_tile_fog(w, lf, tx, ty);
            if (tfog == FOG_UNEXPLORED) continue;
            if (m->bldg_at[idx] < 0 && m->prop_kind[idx] == PROP_CRATER) {
                float eh = map_get_height_at(m, (float)tx + 0.5f, (float)ty + 0.5f);
                iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, eh);
                sprite_id_t psid = prop_sprite_id(PROP_CRATER, m->variant[idx]);
                push_sprite(r, atlas, psid, p.x, p.y,
                            apply_fow_shade(apply_frost_tint(abgr(240, 242, 245, 255), m->freeze_level), tfog));
            }
        }
    }
    int start_idx = (w->decal_count == UNIT_MAX_DECALS) ? w->decal_head : 0;
    for (uint8_t pass_kind = 0; pass_kind <= 3u; pass_kind++) {
        for (int k = 0; k < w->decal_count; k++) {
            int di = (start_idx + k) % UNIT_MAX_DECALS;
            const decal_t* d = &w->decals[di];
            if (d->kind != pass_kind) continue;
            int tx = (int)floorf(d->x);
            int ty = (int)floorf(d->y);
            if (tx < bounds.min_tx || tx > bounds.max_tx || ty < bounds.min_ty || ty > bounds.max_ty) continue;
            uint8_t dfog = units_tile_fog(w, lf, tx, ty);
            if (dfog == FOG_UNEXPLORED) continue;
            if (d->kind == DECAL_TRACK && d->faction != lf && dfog != FOG_VISIBLE) continue;

            iso_vec2_t p = iso_world_to_screen_h(d->x, d->y, map_get_height_at(m, d->x, d->y));
            if (d->kind == DECAL_TRACK) {
                sprite_id_t sid = (sprite_id_t)(SPR_TRACK_BASE + (d->dir & 7u));
                push_sprite(r, atlas, sid, p.x, p.y, apply_fow_shade(track_terrain_tint(d->terrain, d->subtype), dfog));
            } else if (d->kind == DECAL_BLOOD_POOL) {
                sprite_id_t sid = SPR_BLOOD_POOL0;
                if (d->subtype == 0u) {
                    if (d->age >= 0.95f) sid = SPR_BLOOD_POOL2;
                    else if (d->age >= 0.42f) sid = SPR_BLOOD_POOL1;
                }
                push_sprite(r, atlas, sid, p.x, p.y + 1.0f, apply_fow_shade(abgr(255, 255, 255, 235), dfog));
            } else if (d->kind == DECAL_CORPSE) {
                int frame = 3;
                if (d->age < 0.11f) frame = 0;
                else if (d->age < 0.22f) frame = 1;
                else if (d->age < 0.34f) frame = 2;
                sprite_id_t sid = (sprite_id_t)(SPR_CORPSE_ANIM0 + frame);
                push_sprite(r, atlas, sid, p.x, p.y, apply_fow_shade(faction_rgb_tint(d->faction, true, 255), dfog));
            } else if (d->kind == DECAL_WRECK) {
                sprite_id_t sid = SPR_WRECK_SUPPLY;
                if (d->subtype == 0u) sid = SPR_WRECK_TANK;
                else if (d->subtype == 2u) sid = SPR_WRECK_ARTY;
                else if (d->subtype == 3u) sid = SPR_WRECK_LTANK;
                else if (d->subtype == 4u) sid = SPR_WRECK_HTANK;
                else if (d->subtype == 5u) sid = SPR_WRECK_HARTY;
                else if (d->subtype == 6u) sid = SPR_WRECK_DRONE;
                push_sprite(r, atlas, sid, p.x, p.y, apply_fow_shade(abgr(255, 255, 255, 255), dfog));
            }
        }
    }
    for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
        for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
            int idx = ty * m->w + tx;
            uint8_t tfog = units_tile_fog(w, lf, tx, ty);
            if (tfog == FOG_UNEXPLORED || m->bldg_at[idx] >= 0) continue;
            uint8_t pk = m->prop_kind[idx];
            if (pk == PROP_STUMP || pk == PROP_RUINED_WALL || pk == PROP_SCRAP) {
                float eh = map_get_height_at(m, (float)tx + 0.5f, (float)ty + 0.5f);
                iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, eh);
                sprite_id_t psid = prop_sprite_id(pk, m->variant[idx]);
                push_sprite(r, atlas, psid, p.x, p.y,
                            apply_fow_shade(apply_frost_tint(abgr(240, 242, 245, 255), m->freeze_level), tfog));
            }
        }
    }

    // 3. Layer 2: Collect buildings, ground units & visible particles for entity-only depth sort (never clipped by land!)
    for (int b = 0; b < m->building_count && sort_count < RENDER_MAX_SORT; b++) {
        const building_t* bl = &m->buildings[b];
        if (!bl->active) continue;
        if (bl->tx + bl->w < bounds.min_tx || bl->tx > bounds.max_tx ||
            bl->ty + bl->h < bounds.min_ty || bl->ty > bounds.max_ty) continue;
        if (building_max_fog(w, lf, bl) == FOG_UNEXPLORED) continue;
        r->sort_items[sort_count++] = (render_sort_item_t){
            .depth = iso_depth_key((float)bl->tx + (float)bl->w * 0.5f, (float)bl->ty + (float)bl->h * 0.5f) + 0.04f,
            .idx = (uint16_t)b,
            .kind = 3u
        };
    }

    int vis_units = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || u->garrison_bldg >= 0 || unit_is_air((unit_kind_t)u->kind)) continue;
        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        if (tx < bounds.min_tx || tx > bounds.max_tx || ty < bounds.min_ty || ty > bounds.max_ty) continue;
        if (u->faction != lf && units_tile_fog(w, lf, tx, ty) != FOG_VISIBLE) continue;

        vis_units++;
        if (sort_count < RENDER_MAX_SORT) {
            r->sort_items[sort_count++] = (render_sort_item_t){
                .depth = iso_depth_key(u->x, u->y),
                .idx = (uint16_t)i,
                .kind = 0u
            };
        }
    }

    for (int i = 0; i < w->particle_count && sort_count < RENDER_MAX_SORT; i++) {
        const particle_t* pt = &w->particles[i];
        int tx = (int)floorf(pt->x);
        int ty = (int)floorf(pt->y);
        if (tx < bounds.min_tx || tx > bounds.max_tx || ty < bounds.min_ty || ty > bounds.max_ty) continue;
        if (units_tile_fog(w, lf, tx, ty) != FOG_VISIBLE) continue;
        r->sort_items[sort_count++] = (render_sort_item_t){
            .depth = iso_depth_key(pt->x, pt->y) + 0.08f,
            .idx = (uint16_t)i,
            .kind = 2u
        };
    }

    // 4. Depth-sorted standing entities (rocks, trees/walls, buildings, living ground units + shadows, particles)
    shell_sort_items(r->sort_items, sort_count);

    for (int si = 0; si < sort_count; si++) {
        const render_sort_item_t* it = &r->sort_items[si];
        if (it->kind == 1u) {
            static const sprite_id_t k_rock[4] = { SPR_TILE_ROCK, SPR_TILE_ROCK1, SPR_TILE_ROCK2, SPR_TILE_ROCK3 };
            int tx = it->idx % m->w;
            int ty = it->idx / m->w;
            uint8_t rfog = units_tile_fog(w, lf, tx, ty);
            float eh = map_get_height_at(m, (float)tx + 0.5f, (float)ty + 0.5f);
            iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, eh);
            sprite_id_t rsid = k_rock[m->variant[it->idx] & 3u];
            push_sprite(r, atlas, rsid, p.x, p.y,
                        apply_fow_shade(apply_frost_tint(abgr(236, 238, 242, 255), m->freeze_level), rfog));
            continue;
        }
        if (it->kind == 4u) {
            int tx = it->idx % m->w;
            int ty = it->idx / m->w;
            uint8_t pfog = units_tile_fog(w, lf, tx, ty);
            float eh = map_get_height_at(m, (float)tx + 0.5f, (float)ty + 0.5f);
            iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, eh);
            sprite_id_t psid = prop_sprite_id(m->prop_kind[it->idx], m->variant[it->idx]);
            push_sprite(r, atlas, psid, p.x, p.y,
                        apply_fow_shade(apply_frost_tint(abgr(240, 242, 245, 255), m->freeze_level), pfog));
            continue;
        }
        if (it->kind == 3u) {
            const building_t* bl = &m->buildings[it->idx];
            uint8_t bfog = building_max_fog(w, lf, bl);
            float bh = (float)map_get_height(m, bl->tx, bl->ty);
            iso_vec2_t p = iso_world_to_screen_h((float)bl->tx + (float)bl->w * 0.5f, (float)bl->ty + (float)bl->h * 0.5f, bh);
            sprite_id_t bsid = building_sprite_id(bl);
            bool is_base_bldg = (bl->kind == BLDG_HQ || bl->kind == BLDG_BARRACKS || bl->kind == BLDG_TANK_FACTORY);
            uint32_t btint = apply_fow_shade(apply_frost_tint(abgr(244, 244, 246, 255), m->freeze_level * 0.65f), bfog);
            if (is_base_bldg && bl->faction < 2u) {
                btint = scale_rgb_tint(btint,
                    (bl->faction == 0u) ? 0.90f : 1.14f,
                    (bl->faction == 0u) ? 0.98f : 0.90f,
                    (bl->faction == 0u) ? 1.12f : 0.88f);
            }
            push_sprite(r, atlas, bsid, p.x, p.y, btint);

            const sprite_rect_t* sr = &atlas->rects[bsid];
            float top_y = p.y - sr->pivot_y - 3.0f;

            // Campaign/MP Base Complex (HQ / Barracks / Tank Factory) HP bar + overhead tag + selection brackets
            if (is_base_bldg && is_tactical_mode &&
                bfog != FOG_UNEXPLORED && bl->hp_max > 0.0f) {
                bool is_enemy = (bl->faction == ef);
                bool show_hp = campaign_bldg_hp_visible_for(bl->kind, bl->faction, lf, bfog);
                if (show_hp) {
                    float frac = bl->hp / bl->hp_max;
                    if (frac < 0.0f) frac = 0.0f;
                    if (frac > 1.0f) frac = 1.0f;
                    float bw = (bl->kind == BLDG_HQ) ? 34.0f : 28.0f;
                    uint32_t hc = (frac > 0.55f) ? abgr(112, 236, 108, 240)
                                : ((frac > 0.25f) ? abgr(236, 198, 72, 240) : abgr(240, 76, 58, 245));
                    push_rect_px(r, atlas, p.x - bw * 0.5f, top_y, bw, 3.0f, abgr(14, 16, 18, 225));
                    push_rect_px(r, atlas, p.x - bw * 0.5f, top_y, bw * frac, 3.0f, hc);
                }
                const char* tag = "HQ";
                float tx_off = 6.0f;
                uint32_t tag_col = abgr(140, 250, 150, 255);
                if (bl->kind == BLDG_HQ) {
                    if (is_enemy) {
                        uint8_t pulse = (uint8_t)(195.0f + 60.0f * sinf(view->anim_time * 6.0f));
                        tag = "TARGET HQ";
                        tx_off = 22.0f;
                        tag_col = abgr(255, pulse, 110, 255);
                    }
                } else if (bl->kind == BLDG_BARRACKS) {
                    tag = is_enemy ? "E-BRK" : "BRK";
                    tx_off = is_enemy ? 13.0f : 8.0f;
                    tag_col = is_enemy
                        ? (show_hp ? abgr(248, 138, 118, 255) : abgr(182, 116, 108, 210))
                        : abgr(158, 238, 160, 255);
                } else {
                    tag = is_enemy ? "E-TFAC" : "TFAC";
                    tx_off = is_enemy ? 16.0f : 11.0f;
                    tag_col = is_enemy
                        ? (show_hp ? abgr(248, 138, 118, 255) : abgr(182, 116, 108, 210))
                        : abgr(244, 212, 128, 255);
                }
                push_semplice_text(r, atlas, p.x - tx_off, top_y - (show_hp ? 11.0f : 8.0f), tag, tag_col);
                top_y -= (show_hp ? 14.0f : 11.0f);
                if (view->hq_selected && bl->faction == lf) {
                    float x0 = p.x - sr->pivot_x - 2.0f;
                    float y0 = p.y - sr->pivot_y - 2.0f;
                    float x1 = x0 + sr->w + 4.0f;
                    float y1 = y0 + sr->h + 4.0f;
                    uint32_t sc = abgr(130, 255, 145, 235);
                    float cl = 8.0f;
                    push_rect_px(r, atlas, x0, y0, cl, 1.0f, sc);
                    push_rect_px(r, atlas, x0, y0, 1.0f, cl, sc);
                    push_rect_px(r, atlas, x1 - cl, y0, cl, 1.0f, sc);
                    push_rect_px(r, atlas, x1 - 1.0f, y0, 1.0f, cl, sc);
                    push_rect_px(r, atlas, x0, y1 - 1.0f, cl, 1.0f, sc);
                    push_rect_px(r, atlas, x0, y1 - cl, 1.0f, cl, sc);
                    push_rect_px(r, atlas, x1 - cl, y1 - 1.0f, cl, 1.0f, sc);
                    push_rect_px(r, atlas, x1 - 1.0f, y1 - cl, 1.0f, cl, sc);
                }
            }

            // Micro HP bar & garrison badge ONLY when visible (or friendly-occupied)
            if (!(is_base_bldg && is_tactical_mode) &&
                bfog == FOG_VISIBLE && bl->hp < bl->hp_max && bl->hp_max > 0.0f) {
                float bw = (bl->w > 1u) ? 26.0f : 16.0f;
                float frac = bl->hp / bl->hp_max;
                uint32_t hc = (frac > 0.55f) ? abgr(236, 198, 72, 235) : abgr(236, 84, 58, 240);
                push_rect_px(r, atlas, p.x - bw * 0.5f, top_y, bw, 2.0f, abgr(18, 18, 20, 210));
                push_rect_px(r, atlas, p.x - bw * 0.5f, top_y, bw * frac, 2.0f, hc);
                top_y -= 4.0f;
            }
            if (bl->occupant_count > 0u && (bfog == FOG_VISIBLE || bl->occupant_faction == lf)) {
                uint32_t ft = (bl->occupant_faction == 0u) ? abgr(140, 236, 120, 255) : abgr(242, 102, 92, 255);
                push_sprite(r, atlas, SPR_ICON_GARRISON, p.x - 5.0f, top_y - 1.0f, ft);
                for (int oc = 0; oc < (int)bl->occupant_count && oc < 8; oc++) {
                    push_rect_px(r, atlas, p.x - 1.0f + (float)oc * 2.0f, top_y - 2.0f, 1.5f, 2.0f, ft);
                }
            }
            continue;
        }
        if (it->kind == 2u) {
            const particle_t* pt = &w->particles[it->idx];
            iso_vec2_t p = iso_world_to_screen_h(pt->x, pt->y, map_get_height_at(m, pt->x, pt->y));
            float life_frac = pt->life / (pt->max_life > 1e-4f ? pt->max_life : 0.5f);
            if (life_frac < 0.0f) life_frac = 0.0f;
            if (life_frac > 1.0f) life_frac = 1.0f;
            float sz = (pt->kind == PARTICLE_SMOKE) ? (2.2f + (1.0f - life_frac) * 3.0f)
                     : ((pt->kind == PARTICLE_DEBRIS) ? 2.0f : 1.5f);
            uint32_t col = pt->color;
            uint8_t a = (uint8_t)(((col >> 24) & 0xFFu) * life_frac);
            col = (col & 0x00FFFFFFu) | ((uint32_t)a << 24);
            push_rect_px(r, atlas, p.x - sz * 0.5f, p.y - pt->z * 6.0f - sz * 0.5f, sz, sz, col);
            continue;
        }

        const unit_t* u = &w->units[it->idx];
        iso_vec2_t p = iso_world_to_screen_h(u->x, u->y, map_get_height_at(m, u->x, u->y));
        injury_level_t inj = unit_injury_level(u);
        uint32_t tint = faction_rgb_tint(u->faction, u->supply <= 0.0f, 255);
        bool is_veh = unit_is_vehicle((unit_kind_t)u->kind);

        // Emit unit ground shadow & selection bracket immediately underneath unit at its exact elevation
        push_sprite(r, atlas, is_veh ? SPR_SHADOW_LARGE : SPR_SHADOW_SMALL, p.x, p.y + 1.0f, abgr(255, 255, 255, 255));
        if (u->selected) {
            push_sprite(r, atlas, is_veh ? SPR_SELECT_LARGE : SPR_SELECT_SMALL, p.x, p.y, abgr(255, 255, 255, 255));
        }

        sprite_id_t sid;
        float top_y;
        if (!is_veh) {
            int dir = u->facing & 7;
            int step = ((int)floorf(u->anim_phase)) & 1;
            bool prone = (inj == INJURY_HEAVY || u->psych_state == PSYCH_PINNED);
            if (u->kind == UNIT_MG) {
                sid = (sprite_id_t)((prone ? SPR_MG_CRAWL_BASE : (step ? SPR_MG_WALK1_BASE : SPR_MG_WALK0_BASE)) + dir);
            } else if (u->kind == UNIT_SNIPER) {
                sid = (sprite_id_t)((prone ? SPR_SNIPER_CRAWL_BASE : (step ? SPR_SNIPER_WALK1_BASE : SPR_SNIPER_WALK0_BASE)) + dir);
            } else if (u->kind == UNIT_MEDIC) {
                sid = (sprite_id_t)((prone ? SPR_MEDIC_CRAWL_BASE : (step ? SPR_MEDIC_WALK1_BASE : SPR_MEDIC_WALK0_BASE)) + dir);
            } else if (u->kind == UNIT_GRENADIER) {
                sid = (sprite_id_t)((prone ? SPR_GREN_CRAWL_BASE : (step ? SPR_GREN_WALK1_BASE : SPR_GREN_WALK0_BASE)) + dir);
            } else if (u->kind == UNIT_SCOUT) {
                sid = (sprite_id_t)((prone ? SPR_SCOUT_CRAWL_BASE : (step ? SPR_SCOUT_WALK1_BASE : SPR_SCOUT_WALK0_BASE)) + dir);
            } else if (u->kind == UNIT_AT) {
                sid = (sprite_id_t)((prone ? SPR_AT_CRAWL_BASE : (step ? SPR_AT_WALK1_BASE : SPR_AT_WALK0_BASE)) + dir);
            } else {
                sid = (sprite_id_t)((prone ? SPR_SOLDIER_CRAWL_BASE : (step ? SPR_SOLDIER_WALK1_BASE : SPR_SOLDIER_WALK0_BASE)) + dir);
            }
            top_y = p.y - 9.0f;
        } else if (u->kind == UNIT_LIGHT_TANK) {
            sid = (sprite_id_t)(SPR_LTANK_BASE + (u->facing & 15));
            top_y = p.y - 11.0f;
        } else if (u->kind == UNIT_TANK) {
            sid = (sprite_id_t)(SPR_TANK_BASE + (u->facing & 15));
            top_y = p.y - 12.0f;
        } else if (u->kind == UNIT_HEAVY_TANK) {
            sid = (sprite_id_t)(SPR_HTANK_BASE + (u->facing & 15));
            top_y = p.y - 15.0f;
        } else if (u->kind == UNIT_ARTILLERY) {
            sid = (sprite_id_t)(SPR_ARTY_BASE + (u->facing & 15));
            top_y = p.y - 12.0f;
        } else if (u->kind == UNIT_HEAVY_ARTY) {
            sid = (sprite_id_t)(SPR_HARTY_BASE + (u->facing & 15));
            top_y = p.y - 15.0f;
        } else {
            sid = (sprite_id_t)(SPR_SUPPLY_BASE + (u->facing & 15));
            top_y = p.y - 11.0f;
        }

        push_sprite(r, atlas, sid, p.x, p.y, tint);

        // Micro 3x3 tactical/psychology/heal/cold status indicator
        if (u->psych_state == PSYCH_ROUTED) {
            push_sprite(r, atlas, SPR_ICON_ROUTED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (u->retreating) {
            push_sprite(r, atlas, (u->heal_fx_timer > 0.0f) ? SPR_ICON_HEAL : SPR_ICON_INJURED,
                        p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (inj == INJURY_HEAVY) {
            push_sprite(r, atlas, SPR_ICON_INJURED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (u->heal_fx_timer > 0.0f) {
            push_sprite(r, atlas, SPR_ICON_HEAL, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (u->psych_state == PSYCH_PINNED) {
            push_sprite(r, atlas, SPR_ICON_PINNED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (u->supply <= 0.0f || (u->ammo_max > 0u && u->ammo == 0u)) {
            push_sprite(r, atlas, SPR_ICON_LOW_SUPPLY, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (!is_veh && m->temperature_c <= -8.0f && u->selected) {
            push_sprite(r, atlas, SPR_ICON_COLD, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        }

        // Micro 1px HP bar ONLY for selected units
        if (u->selected && u->hp_max > 0.0f) {
            float bar_w = (!is_veh) ? 6.0f : ((u->kind == UNIT_HEAVY_TANK) ? 18.0f : 14.0f);
            float frac = u->hp / u->hp_max;
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            float bx = p.x - bar_w * 0.5f;
            float by = top_y;
            uint32_t hp_col = (inj == INJURY_NONE) ? abgr(90, 240, 90, 235)
                            : ((inj == INJURY_LIGHT) ? abgr(245, 200, 60, 235) : abgr(240, 65, 65, 235));
            push_rect_px(r, atlas, bx, by, bar_w, 1.0f, abgr(20, 20, 20, 200));
            if (frac > 0.0f) {
                push_rect_px(r, atlas, bx, by, bar_w * frac, 1.0f, hp_col);
            }
        }
    }

    // 4b. Layer 3: High-altitude air layer (flying Recon Drones + Close Air Support fighter-bombers)
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !unit_is_air((unit_kind_t)u->kind)) continue;
        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        if (tx < bounds.min_tx - 2 || tx > bounds.max_tx + 2 || ty < bounds.min_ty - 2 || ty > bounds.max_ty + 2) continue;
        if (u->faction != lf && units_tile_fog(w, lf, tx, ty) != FOG_VISIBLE) continue;

        vis_units++;
        iso_vec2_t p = iso_world_to_screen_h(u->x, u->y, map_get_height_at(m, u->x, u->y));
        float hover_px = 18.0f + sinf(view->anim_time * 5.0f + (float)i) * 1.4f;
        uint32_t tint = faction_rgb_tint(u->faction, false, 255);
        push_sprite(r, atlas, SPR_SHADOW_SMALL, p.x + 6.0f, p.y + 4.0f, abgr(255, 255, 255, 130));
        if (u->selected) {
            push_sprite(r, atlas, SPR_SELECT_SMALL, p.x, p.y, abgr(160, 255, 255, 160));
            push_sprite(r, atlas, SPR_SELECT_SMALL, p.x, p.y - hover_px, abgr(140, 245, 255, 245));
        }
        sprite_id_t dsid = (((int)floorf(u->anim_phase)) & 1) ? SPR_DRONE1 : SPR_DRONE0;
        push_sprite(r, atlas, dsid, p.x, p.y - hover_px, tint);
        if (u->selected && u->hp_max > 0.0f) {
            float frac = u->hp / u->hp_max;
            if (frac < 0.0f) frac = 0.0f;
            if (frac > 1.0f) frac = 1.0f;
            float bx = p.x - 5.0f;
            float by = p.y - hover_px - 8.0f;
            push_rect_px(r, atlas, bx, by, 10.0f, 1.0f, abgr(20, 20, 20, 210));
            push_rect_px(r, atlas, bx, by, 10.0f * frac, 1.0f, abgr(108, 232, 255, 245));
        }
    }
    view->visible_units = vis_units;

    for (int a = 0; a < MAX_AIRSTRIKES; a++) {
        const airstrike_t* as = &w->airstrikes[a];
        if (!as->active) continue;
        if (as->warning_timer > 0.0f || as->bombs_left > 0u) {
            if (as->faction == lf ||
                units_tile_fog(w, lf, (int)floorf(as->target_x), (int)floorf(as->target_y)) == FOG_VISIBLE) {
                iso_vec2_t tp = iso_world_to_screen_h(
                    as->target_x, as->target_y, map_get_height_at(m, as->target_x, as->target_y));
                uint8_t pulse = (uint8_t)(185.0f + 65.0f * sinf(view->anim_time * 14.0f));
                push_sprite(r, atlas, SPR_AIR_MARKER, tp.x, tp.y, abgr(255, 255, 255, pulse));
            }
        }
        if (as->warning_timer <= 0.0f) {
            if (as->faction != lf && w->fog_enabled &&
                units_tile_fog(w, lf, (int)floorf(as->x), (int)floorf(as->y)) != FOG_VISIBLE) {
                continue;
            }
            float gx = (as->x < 0.0f) ? 0.0f : ((as->x >= (float)m->w) ? (float)m->w - 0.1f : as->x);
            float gy = (as->y < 0.0f) ? 0.0f : ((as->y >= (float)m->h) ? (float)m->h - 0.1f : as->y);
            float gh = map_get_height_at(m, gx, gy);
            iso_vec2_t ap = iso_world_to_screen_h(as->x, as->y, gh);
            push_sprite(r, atlas, SPR_SHADOW_AIRCRAFT, ap.x + 22.0f, ap.y + 14.0f, abgr(255, 255, 255, 220));
            sprite_id_t psid = (as->faction == 0u) ? SPR_AIRCRAFT_E : SPR_AIRCRAFT_W;
            push_sprite(r, atlas, psid, ap.x, ap.y - 46.0f, abgr(255, 255, 255, 255));
        }
    }

    if (w->move_marker_timer > 0.0f) {
        iso_vec2_t mp = iso_world_to_screen_h(w->move_marker_x, w->move_marker_y,
                                              map_get_height_at(m, w->move_marker_x, w->move_marker_y));
        uint8_t alpha = (uint8_t)(255.0f * (w->move_marker_timer / 0.85f));
        push_sprite(r, atlas, SPR_MOVE_MARKER, mp.x, mp.y, abgr(255, 255, 255, alpha));
    }
    const int world_end = r->inst_count;

    // 5. Screen-space HUD batch (uses reserved HUD instance headroom so dense terrain never drops HUD)
    r->inst_limit = RENDER_MAX_INSTANCES;
    emit_hud_batch(r, m, w, q, atlas, view, vp_w, vp_h);
    const int total_end = r->inst_count;

    if (r->terrain_vert_count > 0 && r->terrain_idx_count > 0) {
        sg_write_buffer_transient(&(sg_write_buffer_desc){
            .src.data = {
                .ptr = r->terrain_verts,
                .size = (size_t)r->terrain_vert_count * sizeof(terrain_vtx_t)
            },
            .dst = {
                .buffer = r->terrain_vb,
                .offset = 0
            }
        });
        sg_write_buffer_transient(&(sg_write_buffer_desc){
            .src.data = {
                .ptr = r->terrain_indices,
                .size = (size_t)r->terrain_idx_count * sizeof(uint32_t)
            },
            .dst = {
                .buffer = r->terrain_ib,
                .offset = 0
            }
        });
    }

    if (total_end > 0) {
        sg_write_buffer_transient(&(sg_write_buffer_desc){
            .src.data = {
                .ptr = r->instances,
                .size = (size_t)total_end * sizeof(sprite_instance_t)
            },
            .dst = {
                .buffer = r->inst_vb,
                .offset = 0
            }
        });
    }

    draw_overlays(r->overlay_pip, m, w, view->campaign, view, bounds, vp_w, vp_h);

    sg_begin_pass(&(sg_pass){
        .action = r->pass_action,
        .swapchain = sglue_swapchain()
    });

    if (r->terrain_idx_count > 0) {
        sg_apply_pipeline(r->terrain_pip);
        terrain_vs_params_t terrain_vs = {
            .viewport = { vp_w, vp_h },
            .cam_pos = { view->cam_x, view->cam_y },
            .cam_zoom = view->zoom
        };
        sg_apply_uniforms(UB_terrain_vs_params, &SG_RANGE(terrain_vs));
        sg_bindings tbind = {
            .vertex_buffers = { [0] = r->terrain_vb },
            .index_buffer = r->terrain_ib,
            .views = { [VIEW_terrain_tex] = r->atlas_view },
            .samplers = { [SMP_terrain_smp] = r->atlas_smp }
        };
        sg_apply_bindings(&tbind);
        sg_draw(0, r->terrain_idx_count, 1);
    }

    sg_bindings bind = {
        .vertex_buffers = { [0] = r->quad_vb, [1] = r->inst_vb },
        .index_buffer = r->quad_ib,
        .views = { [VIEW_sprite_tex] = r->atlas_view },
        .samplers = { [SMP_sprite_smp] = r->atlas_smp }
    };

    if (world_end > 0) {
        sg_apply_pipeline(r->pip);
        sprite_vs_params_t world_vs = {
            .viewport = { vp_w, vp_h },
            .cam_pos = { view->cam_x, view->cam_y },
            .cam_zoom = view->zoom
        };
        sg_apply_uniforms(UB_sprite_vs_params, &SG_RANGE(world_vs));
        bind.vertex_buffer_offsets[1] = 0;
        sg_apply_bindings(&bind);
        sg_draw(0, 6, world_end);
    }

    // Draw vector overlays (ranges, fading paths, parabolic artillery, rain/snow/fog/lightning)
    sgl_draw();

    // Draw 1:1 screen-space Semplice Regular 8px HUD on top
    int hud_count = total_end - world_end;
    if (hud_count > 0) {
        sg_apply_pipeline(r->pip);
        sprite_vs_params_t hud_vs = {
            .viewport = { vp_w, vp_h },
            .cam_pos = { vp_w * 0.5f, vp_h * 0.5f },
            .cam_zoom = 1.0f
        };
        sg_apply_uniforms(UB_sprite_vs_params, &SG_RANGE(hud_vs));
        bind.vertex_buffer_offsets[1] = world_end * (int)sizeof(sprite_instance_t);
        sg_apply_bindings(&bind);
        sg_draw(0, 6, hud_count);
    }

    sg_end_pass();
    sg_commit();
}
