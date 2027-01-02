#ifndef ISO_RENDER_H
#define ISO_RENDER_H

#include <stdbool.h>
#include <stdint.h>

#include "sokol_gfx.h"
#include "util/sokol_gl.h"

#include "atlas.h"
#include "astar.h"
#include "campaign.h"
#include "map.h"
#include "net.h"
#include "units.h"

#define RENDER_MAX_INSTANCES 65536
#define RENDER_HUD_RESERVE 4096
#define RENDER_MAX_SORT 65536
#define RENDER_MAX_TERRAIN_VERTS 196608
#define RENDER_MAX_TERRAIN_INDICES 393216

typedef struct {
    float x, y;
    float u, v;
    uint32_t color;
} terrain_vtx_t;

typedef struct {
    float x, y, w, h;
    float u0, v0, u1, v1;
    uint32_t color;
} sprite_instance_t;

typedef struct {
    float depth;
    uint16_t idx;
    uint8_t kind; /* 0=unit, 1=rock, 2=particle, 3=building, 4=prop, 5=tile, 6=decal */
} render_sort_item_t;

typedef struct {
    float cam_x, cam_y, zoom;
    int path_mode;         /* 0=FADE, 1=ALWAYS, 2=OFF */
    bool show_enemy_ranges;
    bool show_grid;
    bool show_hud;
    bool paused;
    bool audio_enabled;
    int audio_mode;        /* 0=MUTE, 1=BUILTIN(INT), 2=OSC */
    int brush_mode;        /* 0=select, 1=rock, 2=road, 3=mud, 4=forest, 5=trench, 6=elev */
    bool drag_active;
    float drag_x0, drag_y0, drag_x1, drag_y1;
    float anim_time;
    float sim_speed;
    float fps;
    float frame_ms;
    int visible_tiles;
    int visible_units;

    int screen;                 /* app_screen_t */
    int game_mode;              /* game_mode_t */
    int pending_mission;
    bool hq_selected;
    int menu_cursor;
    float mouse_x, mouse_y;
    const campaign_t* campaign;
    const net_session_t* net;
    uint8_t local_faction;
    bool mp_enemy_hq_known;
    int mp_rtt_ms;
    bool mp_is_host;
    int mp_input_focus;         /* 0=none, 1=callsign, 2=join_addr */
    const char* mp_callsign;
    const char* mp_join_addr;
    const char* mp_status;
    bool mp_chat_open;
    const char* mp_chat_draft;
    ui_button_t ui_buttons[32];
    int ui_button_count;
} render_view_t;

typedef struct render_state {
    sg_pipeline pip;
    sg_pipeline terrain_pip;
    sg_buffer quad_vb;
    sg_buffer quad_ib;
    sg_buffer inst_vb;
    sg_buffer terrain_vb;
    sg_buffer terrain_ib;
    sg_image atlas_img;
    sg_view atlas_view;
    sg_sampler atlas_smp;
    sg_pass_action pass_action;
    sgl_pipeline overlay_pip;
    terrain_vtx_t terrain_verts[RENDER_MAX_TERRAIN_VERTS];
    uint32_t terrain_indices[RENDER_MAX_TERRAIN_INDICES];
    int terrain_vert_count;
    int terrain_idx_count;
    sprite_instance_t instances[RENDER_MAX_INSTANCES];
    render_sort_item_t sort_items[RENDER_MAX_SORT];
    int inst_count;
    int inst_limit;
} render_state_t;

void render_build_ui(
    render_view_t* view, const map_t* m, const unit_world_t* w, float vp_w, float vp_h);
void render_init(render_state_t* r, const atlas_t* atlas);
void render_shutdown(render_state_t* r);
void render_frame(
    render_state_t* r,
    const map_t* m,
    const unit_world_t* w,
    const path_queue_t* q,
    const atlas_t* atlas,
    render_view_t* view);

#endif
