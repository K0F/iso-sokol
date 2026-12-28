#include "render.h"

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "sokol_app.h"
#include "sokol_glue.h"
#include "sokol_log.h"

#include "iso.h"
#include "sprite.glsl.h"

#define TWO_PI_F 6.28318530717958647692f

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
    float x, float y, float w, float h, uint32_t color)
{
    if (r->inst_count >= RENDER_MAX_INSTANCES) return;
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
        if (gi > 0 && r->inst_count < RENDER_MAX_INSTANCES) {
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
    sg_destroy_pipeline(r->pip);
    sg_destroy_sampler(r->atlas_smp);
    sg_destroy_view(r->atlas_view);
    sg_destroy_image(r->atlas_img);
    sg_destroy_buffer(r->inst_vb);
    sg_destroy_buffer(r->quad_ib);
    sg_destroy_buffer(r->quad_vb);
}

static uint32_t faction_rgb_tint(uint8_t faction, bool low_supply, uint8_t alpha) {
    uint8_t r, g, b;
    if (faction == 0u) {
        r = 188; g = 214; b = 130;
    } else {
        r = 224; g = 132; b = 124;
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
        case TERRAIN_MUD:   return abgr(34, 24, 16, (uint8_t)(a + 45u > 235u ? 235u : a + 45u));
        case TERRAIN_SAND:  return abgr(112, 92, 58, a);
        case TERRAIN_GRASS: return abgr(48, 62, 34, a);
        case TERRAIN_ROAD:
        case TERRAIN_DEPOT: return abgr(42, 42, 44, (uint8_t)(a / 2u));
        default:            return abgr(48, 52, 40, a);
    }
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
        case TERRAIN_ROCK:  return (var & 1u) ? SPR_TILE_GRASS1 : SPR_TILE_GRASS0;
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

static void emit_iso_circle_lines(
    float wx, float wy, float radius, int segs,
    const render_view_t* view, float vp_w, float vp_h,
    uint8_t r, uint8_t g, uint8_t b, uint8_t a)
{
    sgl_c4b(r, g, b, a);
    float step = TWO_PI_F / (float)segs;
    iso_vec2_t prev = world_to_vp(wx + radius, wy, view, vp_w, vp_h);
    for (int s = 1; s <= segs; s++) {
        float ang = (float)s * step;
        iso_vec2_t cur = world_to_vp(wx + cosf(ang) * radius, wy + sinf(ang) * radius, view, vp_w, vp_h);
        sgl_v2f(prev.x, prev.y);
        sgl_v2f(cur.x, cur.y);
        prev = cur;
    }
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

    // 1. Optional isometric tile grid [G]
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

    // 2. Dimetric 2:1 shooting & supply range ellipses (selected friendly + [E] enemy fire zone)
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
    // Enemy line firing envelope [E]: draw heavy tank zones first so large armies never clip tank ranges
    if (view->show_enemy_ranges) {
        int enemy_drawn = 0;
        for (int pass = 0; pass < 2 && enemy_drawn < 512; pass++) {
            uint8_t want_kind = (pass == 0) ? (uint8_t)UNIT_TANK : (uint8_t)UNIT_SOLDIER;
            for (int i = 0; i < MAX_UNITS && enemy_drawn < 512; i++) {
                const unit_t* u = &w->units[i];
                if (!u->active || u->faction != 1u || u->kind != want_kind) continue;
                if (u->state == UNIT_STATE_ROUTED || u->ammo == 0u) continue;
                float range = unit_attack_range((unit_kind_t)u->kind);
                if (range <= 0.0f) continue;

                // Generous margin so off-edge enemy fire zones still project onto screen
                if (u->x < (float)(bounds.min_tx - 10) || u->x > (float)(bounds.max_tx + 10) ||
                    u->y < (float)(bounds.min_ty - 10) || u->y > (float)(bounds.max_ty + 10)) continue;

                uint8_t ea = (u->kind == UNIT_TANK) ? 48u : 28u;
                emit_iso_circle_lines(u->x, u->y, range, 28, view, vp_w, vp_h, 240, 72, 64, ea);
                enemy_drawn++;
            }
        }
    }

    // Selected friendly units' shooting / supply aura rings
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        float ar = unit_attack_range((unit_kind_t)u->kind);
        if (ar > 0.0f) {
            if (u->kind == UNIT_TANK) {
                emit_iso_circle_lines(u->x, u->y, ar, 36, view, vp_w, vp_h, 248, 206, 92, sel_alpha);
            } else {
                emit_iso_circle_lines(u->x, u->y, ar, 32, view, vp_w, vp_h, 130, 242, 132, sel_alpha);
            }
        } else {
            float sr = unit_supply_aura_range((unit_kind_t)u->kind);
            if (sr > 0.0f) {
                emit_iso_circle_lines(u->x, u->y, sr, 28, view, vp_w, vp_h, 96, 224, 246, (uint8_t)(sel_alpha + 25u > 210u ? 210u : sel_alpha + 25u));
            }
        }
    }
    sgl_end();

    // 3. Fading / Persistent A* motion lines (path_mode: 0=FADE, 1=ALWAYS, 2=OFF)
    if (view->path_mode != 2) {
        sgl_begin_lines();
        for (int i = 0; i < MAX_UNITS; i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || u->state == UNIT_STATE_IDLE || u->wp_idx >= u->wp_count) continue;

            float fade = 0.0f;
            if (view->path_mode == 1) {
                if (!u->selected) continue;
                fade = 1.0f;
            } else {
                // FADE mode: show selected or recently ordered Faction-0 units fading smoothly over 2.5s
                if (!u->selected && u->faction != 0u) continue;
                if (u->path_fade <= 0.01f) continue;
                fade = u->path_fade * u->path_fade;
            }

            uint8_t alpha = (uint8_t)(210.0f * fade);
            if (alpha < 4u) continue;
            if (u->state == UNIT_STATE_ROUTED) sgl_c4b(255, 160, 50, alpha);
            else sgl_c4b(115, 255, 145, alpha);

            iso_vec2_t prev = world_to_vp(u->x, u->y, view, vp_w, vp_h);
            for (uint16_t k = u->wp_idx; k < u->wp_count; k++) {
                iso_vec2_t cur = world_to_vp(u->wps[k].x, u->wps[k].y, view, vp_w, vp_h);
                sgl_v2f(prev.x, prev.y);
                sgl_v2f(cur.x, cur.y);
                prev = cur;
            }
        }
        sgl_end();

        // Fading waypoint pips
        sgl_begin_quads();
        for (int i = 0; i < MAX_UNITS; i++) {
            const unit_t* u = &w->units[i];
            if (!u->active || u->state == UNIT_STATE_IDLE || u->wp_idx >= u->wp_count) continue;
            float fade = (view->path_mode == 1) ? (u->selected ? 1.0f : 0.0f)
                       : ((u->selected || u->faction == 0u) ? (u->path_fade * u->path_fade) : 0.0f);
            uint8_t alpha = (uint8_t)(215.0f * fade);
            if (alpha < 5u) continue;
            sgl_c4b(230, 255, 150, alpha);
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

    // 4. Live weapon tracers, muzzle glints & cannon impact bursts
    if (w->tracer_count > 0) {
        sgl_begin_lines();
        for (int i = 0; i < w->tracer_count; i++) {
            const tracer_t* tr = &w->tracers[i];
            float prog = 1.0f - (tr->life / (tr->max_life > 1e-4f ? tr->max_life : 0.1f));
            if (prog < 0.0f) prog = 0.0f;
            if (prog > 1.0f) prog = 1.0f;
            float tail_t = prog - ((tr->kind == 1u) ? 0.55f : 0.45f);
            if (tail_t < 0.0f) tail_t = 0.0f;
            float head_t = prog + 0.25f;
            if (head_t > 1.0f) head_t = 1.0f;

            iso_vec2_t p0 = world_to_vp(tr->x0, tr->y0, view, vp_w, vp_h);
            iso_vec2_t p1 = world_to_vp(tr->x1, tr->y1, view, vp_w, vp_h);
            // Lift muzzle/target slightly above ground
            p0.y -= 3.5f * view->zoom;
            p1.y -= 3.0f * view->zoom;

            float ax = p0.x + (p1.x - p0.x) * tail_t;
            float ay = p0.y + (p1.y - p0.y) * tail_t;
            float bx = p0.x + (p1.x - p0.x) * head_t;
            float by = p0.y + (p1.y - p0.y) * head_t;

            uint8_t a = (uint8_t)(245.0f * (1.0f - prog * 0.65f));
            if (tr->kind == 1u) {
                // Tank shell: thick double orange-white tracer + impact flash star
                sgl_c4b(255, 196, 86, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
                sgl_v2f(ax, ay + 1.0f); sgl_v2f(bx, by + 1.0f);
                if (prog > 0.45f) {
                    float rad = (3.0f + (prog - 0.45f) * 10.0f) * view->zoom * 0.55f;
                    uint8_t ia = (uint8_t)(235.0f * (1.0f - prog));
                    sgl_c4b(255, 140, 48, ia);
                    sgl_v2f(p1.x - rad, p1.y); sgl_v2f(p1.x + rad, p1.y);
                    sgl_v2f(p1.x, p1.y - rad * 0.6f); sgl_v2f(p1.x, p1.y + rad * 0.6f);
                }
            } else {
                // Rifle bullet streak
                sgl_c4b(255, 245, 175, a);
                sgl_v2f(ax, ay); sgl_v2f(bx, by);
            }
        }
        sgl_end();
    }

    // 5. LMB selection drag marquee box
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
    (void)m;
}

static void emit_hud_batch(
    render_state_t* r,
    const map_t* m, const unit_world_t* w, const path_queue_t* q,
    const atlas_t* atlas, const render_view_t* view, float vp_w, float vp_h)
{
    static const char* k_brush[4] = { "SELECT", "BRUSH:ROCK", "BRUSH:ROAD", "BRUSH:MUD" };
    static const char* k_pmode[3] = { "FADE", "ALWAYS", "OFF" };
    int bm = (view->brush_mode >= 0 && view->brush_mode < 4) ? view->brush_mode : 0;
    int pm = (view->path_mode >= 0 && view->path_mode < 3) ? view->path_mode : 0;

    int sel_count = 0, first_sel = -1;
    int sel_soldiers = 0, sel_tanks = 0, sel_supply = 0;
    int sel_pinned = 0, sel_routed = 0, sel_wounded = 0;
    float sum_hp_pct = 0.0f, sum_sup = 0.0f, sum_mor = 0.0f, sum_supp = 0.0f;
    uint32_t sum_ammo = 0u, sum_ammo_max = 0u;

    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        if (first_sel < 0) first_sel = i;
        sel_count++;
        if (u->kind == UNIT_SOLDIER) sel_soldiers++;
        else if (u->kind == UNIT_TANK) sel_tanks++;
        else sel_supply++;
        if (u->psych_state == PSYCH_PINNED) sel_pinned++;
        if (u->psych_state == PSYCH_ROUTED) sel_routed++;
        if (unit_injury_level(u) != INJURY_NONE) sel_wounded++;
        sum_hp_pct += (u->hp_max > 0.0f) ? (u->hp / u->hp_max) * 100.0f : 0.0f;
        sum_sup += u->supply;
        sum_mor += u->morale;
        sum_supp += u->suppression;
        sum_ammo += u->ammo;
        sum_ammo_max += u->ammo_max;
    }

    // Top dark backdrop strip
    float top_h = view->show_hud ? 50.0f : 28.0f;
    push_rect_px(r, atlas, 0.0f, 0.0f, vp_w, top_h, abgr(10, 14, 16, 195));
    push_rect_px(r, atlas, 0.0f, top_h, vp_w, 1.0f, abgr(64, 84, 72, 180));

    char buf[256];
    snprintf(buf, sizeof(buf),
        "ISO-SOKOL  %dx%d  FPS:%4.0f (%.1fms)  ZOOM:%.1fx  TILES:%d  UNITS:%d  SEL:%d  SHOTS:%llu  KIA:%llu%s",
        m->w, m->h, view->fps, view->frame_ms, view->zoom,
        view->visible_tiles, w->active_count, sel_count,
        (unsigned long long)w->total_shots_fired,
        (unsigned long long)w->total_casualties,
        view->paused ? "  [PAUSED]" : "");
    push_semplice_text(r, atlas, 8.0f, 6.0f, buf, abgr(226, 246, 206, 255));

    snprintf(buf, sizeof(buf),
        "A* Q:%u  AVG:%.0fus  LAST:%.0fus  DECALS:%d  FX:%d  MODE:%s  PATHS:%s  ERANGE:%s  OSC:%s",
        q->count, w->avg_astar_us, w->last_astar_us,
        w->decal_count, w->particle_count,
        k_brush[bm], k_pmode[pm],
        view->show_enemy_ranges ? "ON" : "OFF",
        view->audio_enabled ? "ON" : "MUTE");
    push_semplice_text(r, atlas, 8.0f, 17.0f, buf, abgr(174, 214, 192, 255));

    if (view->show_hud) {
        push_semplice_text(r, atlas, 8.0f, 28.0f,
            "CAM:WASD/MMB/Wheel   SEL:LMB/Drag/DblClick(SameType)/+Shift/Ctrl+A   MOVE:RMB   ARMY:1-4   ASSAULT:T",
            abgr(168, 188, 180, 255));
        push_semplice_text(r, atlas, 8.0f, 39.0f,
            "TEST(sel): F:Fire+XP  X:Wound  C:Suppress/Rout  V:DrainSupply   TERRAIN:B/R/M   E:EnemyRanges  P:PathFade  G:Grid  U:OSC  H:HUD  SPC/Q",
            abgr(156, 176, 170, 255));
    }

    // Bottom-left tactical & psychology inspector
    if (sel_count > 0) {
        float bot_h = (sel_count == 1 && first_sel >= 0 && w->units[first_sel].kind == UNIT_SUPPLY) ? 42.0f : 32.0f;
        float by = vp_h - bot_h;
        push_rect_px(r, atlas, 0.0f, by - 1.0f, vp_w, 1.0f, abgr(64, 84, 72, 180));
        push_rect_px(r, atlas, 0.0f, by, vp_w, bot_h, abgr(10, 14, 16, 200));

        if (sel_count == 1 && first_sel >= 0) {
            const unit_t* u = &w->units[first_sel];
            static const char* k_inj[3] = { "OK", "LIGHT", "HEAVY" };
            static const char* k_st[3]  = { "IDLE", "MOVING", "ROUTED" };
            injury_level_t inj = unit_injury_level(u);

            snprintf(buf, sizeof(buf),
                "[%s #%d]  RANK:%s (XP:%u)  STATE:%s  PSYCH:%s (SUPP:%.0f%%)  RANGE:%.1f",
                unit_kind_name((unit_kind_t)u->kind), first_sel,
                unit_rank_name(u->rank), (unsigned)u->xp,
                k_st[u->state < 3 ? u->state : 0],
                unit_psych_name(u->psych_state), u->suppression,
                (u->kind == UNIT_SUPPLY) ? unit_supply_aura_range(UNIT_SUPPLY) : unit_attack_range((unit_kind_t)u->kind));
            push_semplice_text(r, atlas, 8.0f, by + 6.0f, buf, abgr(255, 240, 170, 255));

            snprintf(buf, sizeof(buf),
                "HP:%3.0f/%3.0f (%s)   AMMO:%u/%u   SUPPLY:%3.0f/%3.0f   MORALE:%3.0f/100",
                u->hp, u->hp_max, k_inj[inj],
                (unsigned)u->ammo, (unsigned)u->ammo_max,
                u->supply, u->supply_max, u->morale);
            push_semplice_text(r, atlas, 8.0f, by + 18.0f, buf, abgr(218, 234, 224, 255));

            if (u->kind == UNIT_SUPPLY) {
                snprintf(buf, sizeof(buf),
                    "CARGO: SUPPLY %.0f/%.0f   AMMO %u/%u   AURA: 2.5 TILES",
                    u->cargo_supply, u->cargo_supply_max,
                    (unsigned)u->cargo_ammo, (unsigned)u->cargo_ammo_max);
                push_semplice_text(r, atlas, 8.0f, by + 29.0f, buf, abgr(130, 232, 248, 255));
            }
        } else {
            snprintf(buf, sizeof(buf),
                "[GROUP: %d]  SOLDIERS:%d  TANKS:%d  SUPPLY:%d   WOUNDED:%d  PINNED:%d  ROUTED:%d",
                sel_count, sel_soldiers, sel_tanks, sel_supply, sel_wounded, sel_pinned, sel_routed);
            push_semplice_text(r, atlas, 8.0f, by + 6.0f, buf, abgr(255, 240, 170, 255));

            snprintf(buf, sizeof(buf),
                "AVG HP:%3.0f%%   AMMO:%u/%u   AVG SUPPLY:%3.0f   AVG MORALE:%3.0f   AVG SUPP:%3.0f%%",
                sum_hp_pct / (float)sel_count,
                (unsigned)sum_ammo, (unsigned)sum_ammo_max,
                sum_sup / (float)sel_count,
                sum_mor / (float)sel_count,
                sum_supp / (float)sel_count);
            push_semplice_text(r, atlas, 8.0f, by + 18.0f, buf, abgr(218, 234, 224, 255));
        }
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

    // 1. Frustum-culled flat terrain batch + collect elevated rock props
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
                    .kind = 1u
                };
            }
        }
    }
    const int terrain_end = r->inst_count;
    view->visible_tiles = vis_tiles;

    // 2. Ground decals batch (tracks, expanding blood pools, 4-frame collapsing/fallen corpses, charred wrecks)
    // Drawn strictly UNDER shadows and living units in ring order (oldest -> newest)
    int start_idx = (w->decal_count == UNIT_MAX_DECALS) ? w->decal_head : 0;
    for (int k = 0; k < w->decal_count; k++) {
        int di = (start_idx + k) % UNIT_MAX_DECALS;
        const decal_t* d = &w->decals[di];
        int tx = (int)floorf(d->x);
        int ty = (int)floorf(d->y);
        if (tx < bounds.min_tx || tx > bounds.max_tx || ty < bounds.min_ty || ty > bounds.max_ty) continue;

        iso_vec2_t p = iso_world_to_screen(d->x, d->y);
        if (d->kind == DECAL_TRACK) {
            sprite_id_t sid = (sprite_id_t)(SPR_TRACK_BASE + (d->dir & 7u));
            push_sprite(r, atlas, sid, p.x, p.y, track_terrain_tint(d->terrain, d->subtype));
        } else if (d->kind == DECAL_BLOOD_POOL) {
            sprite_id_t sid = SPR_BLOOD_POOL0;
            if (d->subtype == 0u) {
                if (d->age >= 0.95f) sid = SPR_BLOOD_POOL2;
                else if (d->age >= 0.42f) sid = SPR_BLOOD_POOL1;
            }
            push_sprite(r, atlas, sid, p.x, p.y + 1.0f, abgr(255, 255, 255, 235));
        } else if (d->kind == DECAL_CORPSE) {
            int frame = 3;
            if (d->age < 0.11f) frame = 0;
            else if (d->age < 0.22f) frame = 1;
            else if (d->age < 0.34f) frame = 2;
            sprite_id_t sid = (sprite_id_t)(SPR_CORPSE_ANIM0 + frame);
            push_sprite(r, atlas, sid, p.x, p.y, faction_rgb_tint(d->faction, true, 255));
        } else if (d->kind == DECAL_WRECK) {
            sprite_id_t sid = (d->subtype == 0u) ? SPR_WRECK_TANK : SPR_WRECK_SUPPLY;
            push_sprite(r, atlas, sid, p.x, p.y, abgr(255, 255, 255, 255));
        }
    }
    const int decal_end = r->inst_count;

    // 3. Shadows, selection rings, and active move marker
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
                .kind = 0u
            };
        }
    }
    // Collect visible airborne particles (blood droplets, sparks, smoke) into depth sort
    for (int i = 0; i < w->particle_count && sort_count < RENDER_MAX_SORT; i++) {
        const particle_t* pt = &w->particles[i];
        int tx = (int)floorf(pt->x);
        int ty = (int)floorf(pt->y);
        if (tx < bounds.min_tx || tx > bounds.max_tx || ty < bounds.min_ty || ty > bounds.max_ty) continue;
        r->sort_items[sort_count++] = (render_sort_item_t){
            .depth = iso_depth_key(pt->x, pt->y) + 0.05f,
            .idx = (uint16_t)i,
            .kind = 2u
        };
    }
    if (w->move_marker_timer > 0.0f) {
        iso_vec2_t mp = iso_world_to_screen(w->move_marker_x, w->move_marker_y);
        uint8_t alpha = (uint8_t)(255.0f * (w->move_marker_timer / 0.85f));
        push_sprite(r, atlas, SPR_MOVE_MARKER, mp.x, mp.y, abgr(255, 255, 255, alpha));
    }
    const int shadow_end = r->inst_count;
    view->visible_units = vis_units;

    // 4. Depth-sorted entities (living units + elevated rocks + airborne gore/spark/smoke + micro indicators)
    shell_sort_items(r->sort_items, sort_count);

    for (int si = 0; si < sort_count; si++) {
        const render_sort_item_t* it = &r->sort_items[si];
        if (it->kind == 1u) {
            int tx = it->idx % m->w;
            int ty = it->idx / m->w;
            iso_vec2_t p = iso_world_to_screen((float)tx + 0.5f, (float)ty + 0.5f);
            push_sprite(r, atlas, SPR_TILE_ROCK, p.x, p.y, abgr(255, 255, 255, 255));
            continue;
        }
        if (it->kind == 2u) {
            const particle_t* pt = &w->particles[it->idx];
            iso_vec2_t p = iso_world_to_screen(pt->x, pt->y);
            float life_frac = pt->life / (pt->max_life > 1e-4f ? pt->max_life : 0.5f);
            if (life_frac < 0.0f) life_frac = 0.0f;
            if (life_frac > 1.0f) life_frac = 1.0f;
            float sz = (pt->kind == PARTICLE_SMOKE) ? (2.2f + (1.0f - life_frac) * 3.0f) : 1.5f;
            uint32_t col = pt->color;
            uint8_t a = (uint8_t)(((col >> 24) & 0xFFu) * life_frac);
            col = (col & 0x00FFFFFFu) | ((uint32_t)a << 24);
            push_rect_px(r, atlas, p.x - sz * 0.5f, p.y - pt->z * 6.0f - sz * 0.5f, sz, sz, col);
            continue;
        }

        const unit_t* u = &w->units[it->idx];
        iso_vec2_t p = iso_world_to_screen(u->x, u->y);
        injury_level_t inj = unit_injury_level(u);
        uint32_t tint = faction_rgb_tint(u->faction, u->supply <= 0.0f, 255);

        sprite_id_t sid;
        float top_y;
        if (u->kind == UNIT_SOLDIER) {
            int dir = u->facing & 7;
            if (inj == INJURY_HEAVY || u->psych_state == PSYCH_PINNED) {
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

        // Micro 3x3 tactical/psychology status indicator
        if (u->psych_state == PSYCH_ROUTED) {
            push_sprite(r, atlas, SPR_ICON_ROUTED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (inj == INJURY_HEAVY) {
            push_sprite(r, atlas, SPR_ICON_INJURED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
        } else if (u->psych_state == PSYCH_PINNED) {
            push_sprite(r, atlas, SPR_ICON_PINNED, p.x, top_y - 2.0f, abgr(255, 255, 255, 255));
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
    const int world_end = r->inst_count;

    // 5. Screen-space HUD batch (native 1:1 Semplice Regular 8px + dark translucent strips)
    emit_hud_batch(r, m, w, q, atlas, view, vp_w, vp_h);
    const int total_end = r->inst_count;

    // Single transient GPU upload per frame BEFORE pass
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

    draw_overlays(r->overlay_pip, m, w, view, bounds, vp_w, vp_h);

    sg_begin_pass(&(sg_pass){
        .action = r->pass_action,
        .swapchain = sglue_swapchain()
    });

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

        const int ranges[4][2] = {
            { 0, terrain_end },
            { terrain_end, decal_end - terrain_end },
            { decal_end, shadow_end - decal_end },
            { shadow_end, world_end - shadow_end }
        };
        for (int b = 0; b < 4; b++) {
            int offset_elems = ranges[b][0];
            int count = ranges[b][1];
            if (count <= 0) continue;
            bind.vertex_buffer_offsets[1] = offset_elems * (int)sizeof(sprite_instance_t);
            sg_apply_bindings(&bind);
            sg_draw(0, 6, count);
        }
    }

    // Draw vector overlays (ranges, fading paths, tracers, selection box) on top of world
    sgl_draw();

    // Draw 1:1 screen-space Semplice Regular 8px HUD on top of everything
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
