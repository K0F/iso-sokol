#include "render.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sokol_app.h"
#include "sokol_glue.h"
#include "sokol_log.h"
#include "util/sokol_debugtext.h"

#include "iso.h"
#include "sprite.glsl.h"

static inline uint32_t abgr(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static inline void push_sprite(
    render_state_t* r, const atlas_t* atlas, sprite_id_t id,
    float iso_x, float iso_y, uint32_t color)
{
    if (r->inst_count >= RENDER_MAX_INSTANCES) return;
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
    float iso_x, float iso_y, float w, float h, uint32_t color)
{
    if (r->inst_count >= RENDER_MAX_INSTANCES) return;
    const sprite_rect_t* sr = &atlas->rects[SPR_WHITE_PX];
    r->instances[r->inst_count++] = (sprite_instance_t){
        .x = iso_x,
        .y = iso_y,
        .w = w,
        .h = h,
        .u0 = sr->u0,
        .v0 = sr->v0,
        .u1 = sr->u1,
        .v1 = sr->v1,
        .color = color
    };
}

static void insertion_sort_items(render_sort_item_t* arr, int n) {
    for (int i = 1; i < n; i++) {
        render_sort_item_t key = arr[i];
        int j = i - 1;
        while (j >= 0 && arr[j].depth > key.depth) {
            arr[j + 1] = arr[j];
            j--;
        }
        arr[j + 1] = key;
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

    r->pass_action = (sg_pass_action){
        .colors[0] = {
            .load_action = SG_LOADACTION_CLEAR,
            .clear_value = { 0.08f, 0.10f, 0.11f, 1.0f }
        }
    };

    sgl_setup(&(sgl_desc_t){
        .max_vertices = 65536,
        .max_commands = 4096,
        .logger.func = slog_func
    });

    r->overlay_pip = sgl_make_pipeline(&(sg_pipeline_desc){
        .colors[0].blend = {
            .enabled = true,
            .src_factor_rgb = SG_BLENDFACTOR_SRC_ALPHA,
            .dst_factor_rgb = SG_BLENDFACTOR_ONE_MINUS_SRC_ALPHA
        }
    });

    sdtx_setup(&(sdtx_desc_t){
        .fonts[0] = sdtx_font_cpc(),
        .logger.func = slog_func
    });
}

void render_shutdown(render_state_t* r) {
    sdtx_shutdown();
    sgl_shutdown();
    sg_destroy_pipeline(r->pip);
    sg_destroy_sampler(r->atlas_smp);
    sg_destroy_view(r->atlas_view);
    sg_destroy_image(r->atlas_img);
    sg_destroy_buffer(r->inst_vb);
    sg_destroy_buffer(r->quad_ib);
    sg_destroy_buffer(r->quad_vb);
}

static uint32_t unit_faction_tint(const unit_t* u) {
    uint8_t r, g, b;
    if (u->faction == 0u) {
        r = 188; g = 214; b = 130; // West olive-khaki
    } else {
        r = 224; g = 132; b = 124; // East crimson-steel
    }
    if (u->supply <= 0.0f) {
        r = (uint8_t)((r * 3) / 4);
        g = (uint8_t)((g * 3) / 4);
        b = (uint8_t)((b * 3) / 4);
    }
    return abgr(r, g, b, 255);
}

static sprite_id_t flat_tile_sprite(const map_t* m, int tx, int ty, uint32_t* out_tint) {
    *out_tint = abgr(255, 255, 255, 255);
    int idx = ty * m->w + tx;
    terrain_t t = (terrain_t)m->terrain[idx];
    uint8_t var = m->variant[idx];
    switch (t) {
        case TERRAIN_ROAD:  return (var & 1u) ? SPR_TILE_ROAD1 : SPR_TILE_ROAD0;
        case TERRAIN_DEPOT: {
            for (int d = 0; d < m->depot_count; d++) {
                if (m->depots[d].tx == tx && m->depots[d].ty == ty) {
                    if (m->depots[d].faction == 0u) *out_tint = abgr(220, 245, 210, 255);
                    else if (m->depots[d].faction == 1u) *out_tint = abgr(250, 210, 206, 255);
                    break;
                }
            }
            return SPR_TILE_DEPOT;
        }
        case TERRAIN_GRASS: return (var & 1u) ? SPR_TILE_GRASS1 : SPR_TILE_GRASS0;
        case TERRAIN_SAND:  return SPR_TILE_SAND;
        case TERRAIN_MUD:   return SPR_TILE_MUD;
        case TERRAIN_WATER: return SPR_TILE_WATER;
        case TERRAIN_ROCK:  return (var & 1u) ? SPR_TILE_GRASS1 : SPR_TILE_GRASS0; // rock crag drawn in sorted entity pass
        default:            return SPR_TILE_GRASS0;
    }
}

static inline iso_vec2_t world_to_vp(float wx, float wy, const render_view_t* v, float vp_w, float vp_h) {
    iso_vec2_t iso = iso_world_to_screen(wx, wy);
    return (iso_vec2_t){
        .x = (iso.x - v->cam_x) * v->zoom + vp_w * 0.5f,
        .y = (iso.y - v->cam_y) * v->zoom + vp_h * 0.5f
    };
}

static void draw_overlays(
    sgl_pipeline overlay_pip,
    const map_t* m, const unit_world_t* w, const render_view_t* view,
    iso_tile_bounds_t bounds, float vp_w, float vp_h)
{
    sgl_defaults();
    sgl_load_pipeline(overlay_pip);
    sgl_matrix_mode_projection();
    sgl_ortho(0.0f, vp_w, vp_h, 0.0f, -1.0f, 1.0f);
    sgl_matrix_mode_modelview();
    sgl_load_identity();

    // Optional isometric tile grid [G]
    if (view->show_grid) {
        sgl_begin_lines();
        sgl_c4b(255, 255, 255, 34);
        for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
            for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
                iso_vec2_t p0 = world_to_vp((float)tx, (float)ty, view, vp_w, vp_h);
                iso_vec2_t p1 = world_to_vp((float)(tx + 1), (float)ty, view, vp_w, vp_h);
                iso_vec2_t p2 = world_to_vp((float)tx, (float)(ty + 1), view, vp_w, vp_h);
                sgl_v2f(p0.x, p0.y); sgl_v2f(p1.x, p1.y);
                sgl_v2f(p0.x, p0.y); sgl_v2f(p2.x, p2.y);
            }
        }
        sgl_end();
    }

    // Optional A* planned paths for selected units [P]
    if (view->show_paths) {
        sgl_begin_lines();
        for (int i = 0; i < MAX_UNITS; i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || !u->selected || u->state == UNIT_STATE_IDLE) continue;
            if (u->wp_idx >= u->wp_count) continue;

            if (u->state == UNIT_STATE_ROUTED) sgl_c4b(255, 160, 50, 210);
            else sgl_c4b(110, 255, 140, 190);

            iso_vec2_t prev = world_to_vp(u->x, u->y, view, vp_w, vp_h);
            for (uint16_t k = u->wp_idx; k < u->wp_count; k++) {
                iso_vec2_t cur = world_to_vp(u->wps[k].x, u->wps[k].y, view, vp_w, vp_h);
                sgl_v2f(prev.x, prev.y);
                sgl_v2f(cur.x, cur.y);
                prev = cur;
            }
        }
        sgl_end();

        // Waypoint markers (small 3px squares)
        sgl_begin_quads();
        sgl_c4b(230, 255, 150, 220);
        for (int i = 0; i < MAX_UNITS; i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || !u->selected || u->state == UNIT_STATE_IDLE) continue;
            for (uint16_t k = u->wp_idx; k < u->wp_count; k++) {
                iso_vec2_t p = world_to_vp(u->wps[k].x, u->wps[k].y, view, vp_w, vp_h);
                sgl_v2f(p.x - 1.5f, p.y - 1.5f);
                sgl_v2f(p.x + 1.5f, p.y - 1.5f);
                sgl_v2f(p.x + 1.5f, p.y + 1.5f);
                sgl_v2f(p.x - 1.5f, p.y + 1.5f);
            }
        }
        sgl_end();
    }

    // LMB selection drag marquee box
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
    // Semi-transparent dark backdrop strips behind HUD & tactical inspector for razor-sharp readability
    if (view->show_hud) {
        sgl_begin_quads();
        sgl_c4b(10, 14, 16, 175);
        sgl_v2f(0.0f, 0.0f); sgl_v2f(vp_w, 0.0f); sgl_v2f(vp_w, 64.0f); sgl_v2f(0.0f, 64.0f);
        sgl_end();
    } else {
        sgl_begin_quads();
        sgl_c4b(10, 14, 16, 155);
        sgl_v2f(0.0f, 0.0f); sgl_v2f(vp_w, 0.0f); sgl_v2f(vp_w, 36.0f); sgl_v2f(0.0f, 36.0f);
        sgl_end();
    }

    int any_sel = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active && w->units[i].selected) { any_sel = 1; break; }
    }
    if (any_sel) {
        sgl_begin_quads();
        sgl_c4b(10, 14, 16, 185);
        float bh = 58.0f;
        sgl_v2f(0.0f, vp_h - bh); sgl_v2f(vp_w, vp_h - bh); sgl_v2f(vp_w, vp_h); sgl_v2f(0.0f, vp_h);
        sgl_end();
    }
    (void)m;
}

static void draw_hud(
    const map_t* m, const unit_world_t* w, const path_queue_t* q,
    const render_view_t* view, float vp_w, float vp_h)
{
    const float hud_scale = 0.65f;
    sdtx_canvas(vp_w * hud_scale, vp_h * hud_scale);
    sdtx_font(0);

    static const char* k_brush[4] = { "SELECT", "BRUSH:ROCK", "BRUSH:ROAD", "BRUSH:MUD" };
    int bm = (view->brush_mode >= 0 && view->brush_mode < 4) ? view->brush_mode : 0;

    int sel_count = 0;
    int first_sel = -1;
    int sel_soldiers = 0, sel_tanks = 0, sel_supply = 0, sel_routed = 0, sel_wounded = 0;
    float sum_hp_pct = 0.0f, sum_sup = 0.0f, sum_mor = 0.0f;
    uint32_t sum_ammo = 0u, sum_ammo_max = 0u;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        if (first_sel < 0) first_sel = i;
        sel_count++;
        if (u->kind == UNIT_SOLDIER) sel_soldiers++;
        else if (u->kind == UNIT_TANK) sel_tanks++;
        else sel_supply++;
        if (u->state == UNIT_STATE_ROUTED) sel_routed++;
        if (unit_injury_level(u) != INJURY_NONE) sel_wounded++;
        sum_hp_pct += (u->hp_max > 0.0f) ? (u->hp / u->hp_max) * 100.0f : 0.0f;
        sum_sup += u->supply;
        sum_mor += u->morale;
        sum_ammo += u->ammo;
        sum_ammo_max += u->ammo_max;
    }

    // Top-left telemetry bar
    sdtx_origin(1.0f, 0.7f);
    sdtx_home();
    sdtx_color3b(225, 245, 205);
    sdtx_printf("ISO-SOKOL  %dx%d  FPS:%4.0f (%.1fms)  ZOOM:%.1fx  TILES:%d  UNITS:%d  SEL:%d%s\n",
        m->w, m->h, view->fps, view->frame_ms, view->zoom,
        view->visible_tiles, w->active_count, sel_count,
        view->paused ? "  [PAUSED]" : "");
    sdtx_color3b(175, 215, 195);
    sdtx_printf("A* Q:%u  AVG:%.0fus  LAST:%.0fus  TOTAL:%llu  MODE:%s  PATHS:%s  GRID:%s\n",
        q->count, w->avg_astar_us, w->last_astar_us,
        (unsigned long long)w->total_astar_queries,
        k_brush[bm], view->show_paths ? "ON" : "OFF", view->show_grid ? "ON" : "OFF");

    if (view->show_hud) {
        sdtx_color3b(165, 185, 180);
        sdtx_puts("CAM:WASD/MMB/Wheel  SEL:LMB/Drag/+Shift/Ctrl+A  MOVE:RMB  ARMY:1-4  MARCH:T\n");
        sdtx_puts("TACTICAL(sel): F:Fire+XP  X:Wound  C:Suppress/Rout  V:DrainSupply  TERRAIN:B/R/M  P/G/H/SPC/Q\n");
    }

    // Bottom-left tactical inspector for selected unit or group
    float rows = (vp_h * hud_scale) / 8.0f;
    float base_row = (rows > 5.0f) ? (rows - 4.0f) : 6.0f;
    sdtx_origin(1.0f, base_row);
    sdtx_home();

    if (sel_count == 1 && first_sel >= 0) {
        const unit_t* u = &w->units[first_sel];
        static const char* k_inj[3] = { "OK", "LIGHT", "HEAVY" };
        static const char* k_st[3]  = { "IDLE", "MOVING", "ROUTED" };
        injury_level_t inj = unit_injury_level(u);

        sdtx_color3b(255, 240, 170);
        sdtx_printf("[%s #%d]  FACTION:%u  RANK:%s (XP:%u)  STATE:%s\n",
            unit_kind_name((unit_kind_t)u->kind), first_sel, (unsigned)u->faction,
            unit_rank_name(u->rank), (unsigned)u->xp, k_st[u->state < 3 ? u->state : 0]);
        sdtx_color3b(215, 230, 220);
        sdtx_printf("HP:%3.0f/%3.0f (%s)   AMMO:%u/%u   SUPPLY:%3.0f/%3.0f   MORALE:%3.0f/100\n",
            u->hp, u->hp_max, k_inj[inj],
            (unsigned)u->ammo, (unsigned)u->ammo_max,
            u->supply, u->supply_max, u->morale);
        if (u->kind == UNIT_SUPPLY) {
            sdtx_color3b(245, 210, 120);
            sdtx_printf("CARGO: SUPPLY %.0f/%.0f   AMMO %u/%u\n",
                u->cargo_supply, u->cargo_supply_max,
                (unsigned)u->cargo_ammo, (unsigned)u->cargo_ammo_max);
        }
    } else if (sel_count > 1) {
        sdtx_color3b(255, 240, 170);
        sdtx_printf("[GROUP: %d UNITS]  SOLDIERS:%d  TANKS:%d  SUPPLY:%d  WOUNDED:%d  ROUTED:%d\n",
            sel_count, sel_soldiers, sel_tanks, sel_supply, sel_wounded, sel_routed);
        sdtx_color3b(215, 230, 220);
        sdtx_printf("AVG HP:%3.0f%%   AMMO:%u/%u   AVG SUPPLY:%3.0f   AVG MORALE:%3.0f\n",
            sum_hp_pct / (float)sel_count,
            (unsigned)sum_ammo, (unsigned)sum_ammo_max,
            sum_sup / (float)sel_count,
            sum_mor / (float)sel_count);
    }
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

    r->inst_count = 0;

    // 1. Frustum-culled terrain batch + collect elevated rock props
    iso_tile_bounds_t bounds = iso_visible_tile_bounds(
        view->cam_x, view->cam_y, view->zoom, vp_w, vp_h, m->w, m->h, 2);

    int sort_count = 0;
    int vis_tiles = 0;
    for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
        for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
            uint32_t tint = 0;
            sprite_id_t sid = flat_tile_sprite(m, tx, ty, &tint);
            iso_vec2_t p = iso_world_to_screen((float)tx + 0.5f, (float)ty + 0.5f);
            push_sprite(r, atlas, sid, p.x, p.y, tint);
            vis_tiles++;

            if ((terrain_t)m->terrain[ty * m->w + tx] == TERRAIN_ROCK && sort_count < RENDER_MAX_SORT) {
                r->sort_items[sort_count++] = (render_sort_item_t){
                    .depth = iso_depth_key((float)tx + 0.5f, (float)ty + 0.5f),
                    .idx = (uint16_t)(ty * m->w + tx),
                    .is_rock = 1u
                };
            }
        }
    }
    const int terrain_end = r->inst_count;
    view->visible_tiles = vis_tiles;

    // 2. Shadows, selection rings, and active move marker
    int vis_units = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active) continue;
        int tx = (int)floorf(u->x);
        int ty = (int)floorf(u->y);
        if (tx < bounds.min_tx || tx > bounds.max_tx || ty < bounds.min_ty || ty > bounds.max_ty) continue;

        vis_units++;
        iso_vec2_t p = iso_world_to_screen(u->x, u->y);
        bool small = (u->kind == UNIT_SOLDIER);
        push_sprite(r, atlas, small ? SPR_SHADOW_SMALL : SPR_SHADOW_LARGE, p.x, p.y + 1.0f, abgr(255, 255, 255, 255));
        if (u->selected) {
            push_sprite(r, atlas, small ? SPR_SELECT_SMALL : SPR_SELECT_LARGE, p.x, p.y, abgr(255, 255, 255, 255));
        }

        if (sort_count < RENDER_MAX_SORT) {
            r->sort_items[sort_count++] = (render_sort_item_t){
                .depth = iso_depth_key(u->x, u->y),
                .idx = (uint16_t)i,
                .is_rock = 0u
            };
        }
    }
    if (w->move_marker_timer > 0.0f) {
        iso_vec2_t mp = iso_world_to_screen(w->move_marker_x, w->move_marker_y);
        uint8_t alpha = (uint8_t)(255.0f * (w->move_marker_timer / 0.85f));
        push_sprite(r, atlas, SPR_MOVE_MARKER, mp.x, mp.y, abgr(255, 255, 255, alpha));
    }
    const int shadow_end = r->inst_count;
    view->visible_units = vis_units;

    // 3. Depth-sorted entities (units + elevated rocks + micro indicators)
    insertion_sort_items(r->sort_items, sort_count);

    for (int si = 0; si < sort_count; si++) {
        const render_sort_item_t* it = &r->sort_items[si];
        if (it->is_rock) {
            int tx = it->idx % m->w;
            int ty = it->idx / m->w;
            iso_vec2_t p = iso_world_to_screen((float)tx + 0.5f, (float)ty + 0.5f);
            push_sprite(r, atlas, SPR_TILE_ROCK, p.x, p.y, abgr(255, 255, 255, 255));
            continue;
        }

        const unit_t* u = &w->units[it->idx];
        iso_vec2_t p = iso_world_to_screen(u->x, u->y);
        injury_level_t inj = unit_injury_level(u);
        uint32_t tint = unit_faction_tint(u);

        sprite_id_t sid;
        float top_y;
        if (u->kind == UNIT_SOLDIER) {
            int dir = u->facing & 7;
            if (inj == INJURY_HEAVY) {
                sid = (sprite_id_t)(SPR_SOLDIER_CRAWL_BASE + dir);
            } else {
                int step = ((int)floorf(u->anim_phase)) & 1;
                sid = (sprite_id_t)((step ? SPR_SOLDIER_WALK1_BASE : SPR_SOLDIER_WALK0_BASE) + dir);
            }
            top_y = p.y - 9.0f;
        } else if (u->kind == UNIT_TANK) {
            sid = (sprite_id_t)(SPR_TANK_BASE + (u->facing & 15));
            top_y = p.y - 12.0f;
        } else {
            sid = (sprite_id_t)(SPR_SUPPLY_BASE + (u->facing & 15));
            top_y = p.y - 11.0f;
        }

        push_sprite(r, atlas, sid, p.x, p.y, tint);

        // Non-invasive 3x3 micro status pip only on critical states
        if (u->state == UNIT_STATE_ROUTED) {
            push_sprite(r, atlas, SPR_ICON_ROUTED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (inj == INJURY_HEAVY) {
            push_sprite(r, atlas, SPR_ICON_INJURED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (u->supply <= 0.0f || (u->ammo_max > 0u && u->ammo == 0u)) {
            push_sprite(r, atlas, SPR_ICON_LOW_SUPPLY, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        }

        // Micro 1px HP bar ONLY for selected units
        if (u->selected && u->hp_max > 0.0f) {
            float bar_w = (u->kind == UNIT_SOLDIER) ? 6.0f : 14.0f;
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
    const int total_end = r->inst_count;

    // Single transient upload per frame BEFORE pass/bindings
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

    // Prepare sokol_gl overlay + debugtext HUD
    draw_overlays(r->overlay_pip, m, w, view, bounds, vp_w, vp_h);
    draw_hud(m, w, q, view, vp_w, vp_h);

    // Execute GPU render pass (3 batched instanced draw calls via vertex_buffer_offsets[1])
    sg_begin_pass(&(sg_pass){
        .action = r->pass_action,
        .swapchain = sglue_swapchain()
    });

    if (total_end > 0) {
        sg_apply_pipeline(r->pip);
        sprite_vs_params_t vs_params = {
            .viewport = { vp_w, vp_h },
            .cam_pos = { view->cam_x, view->cam_y },
            .cam_zoom = view->zoom
        };
        sg_apply_uniforms(UB_sprite_vs_params, &SG_RANGE(vs_params));

        sg_bindings bind = {
            .vertex_buffers = { [0] = r->quad_vb, [1] = r->inst_vb },
            .index_buffer = r->quad_ib,
            .views = { [VIEW_sprite_tex] = r->atlas_view },
            .samplers = { [SMP_sprite_smp] = r->atlas_smp }
        };

        const int ranges[3][2] = {
            { 0, terrain_end },
            { terrain_end, shadow_end - terrain_end },
            { shadow_end, total_end - shadow_end }
        };
        for (int b = 0; b < 3; b++) {
            int offset_elems = ranges[b][0];
            int count = ranges[b][1];
            if (count <= 0) continue;
            bind.vertex_buffer_offsets[1] = offset_elems * (int)sizeof(sprite_instance_t);
            sg_apply_bindings(&bind);
            sg_draw(0, 6, count);
        }
    }

    sgl_draw();
    sdtx_draw();
    sg_end_pass();
    sg_commit();
}
