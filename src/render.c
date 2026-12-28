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

#define PI_F 3.14159265358979323846f
#define TWO_PI_F 6.28318530717958647692f

static inline uint32_t abgr(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static inline uint32_t apply_elev_shade(uint32_t col, uint8_t h) {
    static const float k_mult[4] = { 0.93f, 1.00f, 1.08f, 1.16f };
    float mult = k_mult[(h <= MAP_MAX_HEIGHT) ? h : MAP_MAX_HEIGHT];
    if (fabsf(mult - 1.0f) < 1e-3f) return col;
    int r = (int)((float)(col & 0xFFu) * mult);
    int g = (int)((float)((col >> 8) & 0xFFu) * mult);
    int b = (int)((float)((col >> 16) & 0xFFu) * mult);
    uint8_t a = (uint8_t)((col >> 24) & 0xFFu);
    if (r > 255) r = 255;
    if (g > 255) g = 255;
    if (b > 255) b = 255;
    return abgr((uint8_t)r, (uint8_t)g, (uint8_t)b, a);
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

static inline uint8_t building_max_fog(const unit_world_t* w, const building_t* bl) {
    uint8_t mf = FOG_UNEXPLORED;
    for (int dy = 0; dy < (int)bl->h; dy++) {
        for (int dx = 0; dx < (int)bl->w; dx++) {
            uint8_t f = units_tile_fog(w, 0u, bl->tx + dx, bl->ty + dy);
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

static sprite_id_t flat_tile_sprite(const map_t* m, int tx, int ty, uint32_t* out_tint) {
    uint32_t tint = abgr(236, 238, 242, 255); /* subtle cool somber wash */
    int idx = ty * m->w + tx;
    terrain_t t = (terrain_t)m->terrain[idx];
    uint8_t var = m->variant[idx];
    sprite_id_t sid = SPR_TILE_GRASS0;

    switch (t) {
        case TERRAIN_ROAD: {
            static const sprite_id_t k_road[4] = { SPR_TILE_ROAD0, SPR_TILE_ROAD1, SPR_TILE_ROAD2, SPR_TILE_ROAD3 };
            sid = k_road[var & 3u];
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
            sid = SPR_TILE_DEPOT;
            break;
        case TERRAIN_GRASS:
        case TERRAIN_ROCK: {
            static const sprite_id_t k_grass[4] = { SPR_TILE_GRASS0, SPR_TILE_GRASS1, SPR_TILE_GRASS2, SPR_TILE_GRASS3 };
            sid = k_grass[var & 3u];
            break;
        }
        case TERRAIN_SAND: {
            static const sprite_id_t k_sand[3] = { SPR_TILE_SAND, SPR_TILE_SAND1, SPR_TILE_SAND2 };
            sid = k_sand[var % 3u];
            break;
        }
        case TERRAIN_MUD: {
            static const sprite_id_t k_mud[3] = { SPR_TILE_MUD, SPR_TILE_MUD1, SPR_TILE_MUD2 };
            sid = k_mud[var % 3u];
            break;
        }
        case TERRAIN_WATER:
            if (map_is_river_frozen(m) && m->ice_broken[idx] == 0u) {
                sid = (var & 1u) ? SPR_TILE_ICE1 : SPR_TILE_ICE;
                *out_tint = abgr(240, 246, 255, 255);
                return sid;
            }
            sid = (var & 1u) ? SPR_TILE_WATER1 : SPR_TILE_WATER;
            *out_tint = abgr(225, 232, 240, 255);
            return sid;
        case TERRAIN_FOREST: {
            static const sprite_id_t k_ff[3] = { SPR_TILE_FOREST_FLOOR, SPR_TILE_FOREST_FLOOR1, SPR_TILE_FOREST_FLOOR2 };
            sid = k_ff[var % 3u];
            break;
        }
        case TERRAIN_RUBBLE: {
            static const sprite_id_t k_rub[3] = { SPR_TILE_RUBBLE, SPR_TILE_RUBBLE1, SPR_TILE_RUBBLE2 };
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
            if (ns && ew) sid = SPR_TILE_TRENCH_HUB;
            else if (ns)  sid = SPR_TILE_TRENCH_NS;
            else if (ew)  sid = SPR_TILE_TRENCH_EW;
            else          sid = SPR_TILE_TRENCH;
            break;
        }
        default:
            sid = SPR_TILE_GRASS0;
            break;
    }

    *out_tint = apply_frost_tint(apply_elev_shade(tint, m->height[idx]), m->freeze_level);
    return sid;
}

static sprite_id_t building_sprite_id(const building_t* b) {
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

static sprite_id_t prop_sprite_id(uint8_t prop, uint8_t var) {
    switch ((map_prop_t)prop) {
        case PROP_BIRCH:
        case PROP_ALLEY_BIRCH:  return SPR_TREE_BIRCH;
        case PROP_PINE:         return SPR_TREE_PINE;
        case PROP_OAK:          return SPR_TREE_OAK;
        case PROP_ALLEY_LINDEN: return SPR_TREE_LINDEN;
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
    const map_t* m, const unit_world_t* w, const render_view_t* view,
    iso_tile_bounds_t bounds, float vp_w, float vp_h)
{
    sgl_defaults();
    sgl_load_pipeline(overlay_pip);
    sgl_matrix_mode_projection();
    sgl_ortho(0.0f, vp_w, vp_h, 0.0f, -1.0f, 1.0f);
    sgl_matrix_mode_modelview();
    sgl_load_identity();

    // 1. Optional isometric elevated tile grid [G]
    if (view->show_grid) {
        sgl_begin_lines();
        sgl_c4b(255, 255, 255, 28);
        for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
            for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
                float eh = (float)map_get_height(m, tx, ty);
                iso_vec2_t p0 = world_to_vp_tile((float)tx, (float)ty, eh, view, vp_w, vp_h);
                iso_vec2_t p1 = world_to_vp_tile((float)(tx + 1), (float)ty, eh, view, vp_w, vp_h);
                iso_vec2_t p2 = world_to_vp_tile((float)tx, (float)(ty + 1), eh, view, vp_w, vp_h);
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
        if (!bl->active || bl->kind != BLDG_CANTEEN || bl->faction != 0u) continue;
        if (building_damage_stage(bl) >= 2) continue;
        emit_iso_circle_lines(m, (float)bl->tx + 0.5f, (float)bl->ty + 0.5f, 5.5f, 32, view, vp_w, vp_h, 244, 186, 86, 56);
    }

    // Enemy line firing envelope [E] (strictly FOW-culled to FOG_VISIBLE!)
    if (view->show_enemy_ranges) {
        int enemy_drawn = 0;
        for (int pass = 0; pass < 3 && enemy_drawn < 512; pass++) {
            for (int i = 0; i < MAX_UNITS && enemy_drawn < 512; i++) {
                const unit_t* u = &w->units[i];
                if (!u->active || u->faction != 1u) continue;
                if (u->state == UNIT_STATE_ROUTED || u->ammo == 0u) continue;
                if (units_tile_fog(w, 0u, (int)floorf(u->x), (int)floorf(u->y)) != FOG_VISIBLE) continue;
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
                if (!u->selected && u->faction != 0u) continue;
                if (u->path_fade <= 0.01f) continue;
                fade = u->path_fade * u->path_fade;
            }

            uint8_t alpha = (uint8_t)(210.0f * fade);
            if (alpha < 4u) continue;
            if (u->state == UNIT_STATE_ROUTED) sgl_c4b(255, 160, 50, alpha);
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
                       : ((u->selected || u->faction == 0u) ? (u->path_fade * u->path_fade) : 0.0f);
            uint8_t alpha = (uint8_t)(215.0f * fade);
            if (alpha < 5u) continue;
            sgl_c4b(230, 255, 150, alpha);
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

    // 4. Live weapon tracers, parabolic artillery/grenade arcs, bazooka rockets & impact blasts (FOW-culled!)
    if (w->tracer_count > 0) {
        sgl_begin_lines();
        for (int i = 0; i < w->tracer_count; i++) {
            const tracer_t* tr = &w->tracers[i];
            bool hide_origin = false;
            if (w->fog_enabled && tr->faction != 0u) {
                bool vis0 = (units_tile_fog(w, 0u, (int)floorf(tr->x0), (int)floorf(tr->y0)) == FOG_VISIBLE);
                bool vis1 = (units_tile_fog(w, 0u, (int)floorf(tr->x1), (int)floorf(tr->y1)) == FOG_VISIBLE);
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

static void emit_hud_batch(
    render_state_t* r,
    const map_t* m, const unit_world_t* w, const path_queue_t* q,
    const atlas_t* atlas, const render_view_t* view, float vp_w, float vp_h)
{
    static const char* k_brush[7] = { "SELECT", "ROCK", "ROAD", "MUD", "FOREST", "TRENCH", "ELEV" };
    static const char* k_pmode[3] = { "FADE", "ALWAYS", "OFF" };
    int bm = (view->brush_mode >= 0 && view->brush_mode < 7) ? view->brush_mode : 0;
    int pm = (view->path_mode >= 0 && view->path_mode < 3) ? view->path_mode : 0;

    int sel_count = 0, first_sel = -1;
    int sel_by_kind[UNIT_KIND_COUNT] = { 0 };
    int sel_pinned = 0, sel_routed = 0, sel_wounded = 0, sel_garrison = 0;
    float sum_hp_pct = 0.0f, sum_sup = 0.0f, sum_mor = 0.0f, sum_supp = 0.0f;
    uint32_t sum_ammo = 0u, sum_ammo_max = 0u;

    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || !u->selected) continue;
        if (first_sel < 0) first_sel = i;
        sel_count++;
        if (u->kind < UNIT_KIND_COUNT) sel_by_kind[u->kind]++;
        if (u->psych_state == PSYCH_PINNED) sel_pinned++;
        if (u->psych_state == PSYCH_ROUTED) sel_routed++;
        if (unit_injury_level(u) != INJURY_NONE) sel_wounded++;
        if (u->garrison_bldg >= 0) sel_garrison++;
        sum_hp_pct += (u->hp_max > 0.0f) ? (u->hp / u->hp_max) * 100.0f : 0.0f;
        sum_sup += u->supply;
        sum_mor += u->morale;
        sum_supp += u->suppression;
        sum_ammo += u->ammo;
        sum_ammo_max += u->ammo_max;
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
        "A* Q:%u AVG:%.0fus  DECALS:%d  FX:%d  FOW:%s  AIR:%s  BRUSH:%s  PATHS:%s  ERANGE:%s  OSC:%s",
        q->count, w->avg_astar_us,
        w->decal_count, w->particle_count,
        w->fog_enabled ? "ON" : "OFF",
        air_buf,
        k_brush[bm], k_pmode[pm],
        view->show_enemy_ranges ? "ON" : "OFF",
        view->audio_enabled ? "ON" : "MUTE");
    push_semplice_text(r, atlas, 8.0f, 17.0f, buf, abgr(168, 204, 188, 255));

    if (view->show_hud) {
        push_semplice_text(r, atlas, 8.0f, 28.0f,
            "CAM:WASD/MMB/Wheel  SEL:LMB/Drag/DblClick/Bldg  RMB:Move/Garrison/Attack  K:Eject  I:FOW  J:AirStrike  1-4:Army  T:Assault",
            abgr(164, 182, 178, 255));
        push_semplice_text(r, atlas, 8.0f, 39.0f,
            "ENV: O:Weather Z:Temp  BRUSH: B:Rock R:Road M:Mud L:Forest N:Trench Y:Elev  E:Rng P:Path G:Grid U:OSC [ ]/0:Spd SPC/Q",
            abgr(150, 168, 166, 255));
    }

    // Bottom-left tactical & psychology inspector
    if (sel_count > 0) {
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

            snprintf(buf, sizeof(buf),
                "[%s #%d]  RANK:%s (XP:%u)  STATE:%s  PSYCH:%s (SUPP:%.0f%%)  RNG:%.1f  VIS:%.1f  H:%u%s",
                unit_kind_name((unit_kind_t)u->kind), first_sel,
                unit_rank_name(u->rank), (unsigned)u->xp,
                k_st[u->state < 3 ? u->state : 0],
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
                    "CARGO: SUPPLY %.0f/%.0f   AMMO %u/%u   AURA: 2.5 TILES (AUTO-DISPATCHES TO NEEDY UNITS)",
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
                if (sel_by_kind[k] > 0) {
                    pos += snprintf(buf + pos, sizeof(buf) - (size_t)pos, " %s:%d", k_abbr[k], sel_by_kind[k]);
                }
            }
            snprintf(buf + pos, sizeof(buf) - (size_t)pos, "  GAR:%d WND:%d PIN:%d RT:%d",
                     sel_garrison, sel_wounded, sel_pinned, sel_routed);
            push_semplice_text(r, atlas, 8.0f, by + 6.0f, buf, abgr(248, 232, 164, 255));

            snprintf(buf, sizeof(buf),
                "AVG HP:%3.0f%%   AMMO:%u/%u   AVG SUPPLY:%3.0f   AVG MORALE:%3.0f   AVG SUPP:%3.0f%%",
                sum_hp_pct / (float)sel_count,
                (unsigned)sum_ammo, (unsigned)sum_ammo_max,
                sum_sup / (float)sel_count,
                sum_mor / (float)sel_count,
                sum_supp / (float)sel_count);
            push_semplice_text(r, atlas, 8.0f, by + 18.0f, buf, abgr(214, 230, 220, 255));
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
    r->inst_limit = RENDER_MAX_INSTANCES - RENDER_HUD_RESERVE;

    // 1. Layer 0: Frustum-culled elevated terrain & shaded cliff/embankment walls (strict back-to-front)
    // Drawn strictly underneath all decals & movable sprites so ground tiles NEVER clip unit treads/feet!
    iso_tile_bounds_t bounds = iso_visible_tile_bounds(
        view->cam_x, view->cam_y, view->zoom, vp_w, vp_h, m->w, m->h, 6);

    int sort_count = 0;
    int vis_tiles = 0;
    for (int ty = bounds.min_ty; ty <= bounds.max_ty; ty++) {
        for (int tx = bounds.min_tx; tx <= bounds.max_tx; tx++) {
            int idx = ty * m->w + tx;
            uint8_t h = m->height[idx];
            uint8_t tfog = units_tile_fog(w, 0u, tx, ty);
            terrain_t t = (terrain_t)m->terrain[idx];

            if (h > 0u) {
                uint8_t h_sw = map_in_bounds(m, tx, ty + 1) ? m->height[(ty + 1) * m->w + tx] : 0u;
                uint8_t h_se = map_in_bounds(m, tx + 1, ty) ? m->height[ty * m->w + (tx + 1)] : 0u;
                uint32_t wall_tint = apply_fow_shade(
                    apply_frost_tint(abgr(240, 242, 246, 255), m->freeze_level * 0.72f), tfog);

                if (h_sw < h) {
                    terrain_t nb_t = map_in_bounds(m, tx, ty + 1) ? (terrain_t)m->terrain[(ty + 1) * m->w + tx] : TERRAIN_GRASS;
                    bool stone = (t == TERRAIN_ROAD || t == TERRAIN_DEPOT || t == TERRAIN_RUBBLE || t == TERRAIN_ROCK ||
                                  nb_t == TERRAIN_WATER || (int)h - (int)h_sw >= 2);
                    sprite_id_t wsid = stone ? SPR_CLIFF_STONE_L : SPR_CLIFF_EARTH_L;
                    for (int lvl = (int)h_sw + 1; lvl <= (int)h; lvl++) {
                        iso_vec2_t wp = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)lvl);
                        push_sprite(r, atlas, wsid, wp.x, wp.y, wall_tint);
                    }
                }
                if (h_se < h) {
                    terrain_t nb_t = map_in_bounds(m, tx + 1, ty) ? (terrain_t)m->terrain[ty * m->w + (tx + 1)] : TERRAIN_GRASS;
                    bool stone = (t == TERRAIN_ROAD || t == TERRAIN_DEPOT || t == TERRAIN_RUBBLE || t == TERRAIN_ROCK ||
                                  nb_t == TERRAIN_WATER || (int)h - (int)h_se >= 2);
                    sprite_id_t wsid = stone ? SPR_CLIFF_STONE_R : SPR_CLIFF_EARTH_R;
                    for (int lvl = (int)h_se + 1; lvl <= (int)h; lvl++) {
                        iso_vec2_t wp = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)lvl);
                        push_sprite(r, atlas, wsid, wp.x, wp.y, wall_tint);
                    }
                }
            }

            uint32_t tint = 0;
            sprite_id_t sid = flat_tile_sprite(m, tx, ty, &tint);
            tint = apply_fow_shade(tint, tfog);
            iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)h);
            push_sprite(r, atlas, sid, p.x, p.y, tint);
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
            uint8_t tfog = units_tile_fog(w, 0u, tx, ty);
            if (tfog == FOG_UNEXPLORED) continue;
            if (m->bldg_at[idx] < 0 && m->prop_kind[idx] == PROP_CRATER) {
                iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)m->height[idx]);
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
            uint8_t dfog = units_tile_fog(w, 0u, tx, ty);
            if (dfog == FOG_UNEXPLORED) continue;
            if (d->kind == DECAL_TRACK && d->faction != 0u && dfog != FOG_VISIBLE) continue;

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
            uint8_t tfog = units_tile_fog(w, 0u, tx, ty);
            if (tfog == FOG_UNEXPLORED || m->bldg_at[idx] >= 0) continue;
            uint8_t pk = m->prop_kind[idx];
            if (pk == PROP_STUMP || pk == PROP_RUINED_WALL || pk == PROP_SCRAP) {
                iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)m->height[idx]);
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
        if (building_max_fog(w, bl) == FOG_UNEXPLORED) continue;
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
        if (u->faction != 0u && units_tile_fog(w, 0u, tx, ty) != FOG_VISIBLE) continue;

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
        if (units_tile_fog(w, 0u, tx, ty) != FOG_VISIBLE) continue;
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
            uint8_t rfog = units_tile_fog(w, 0u, tx, ty);
            iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)m->height[it->idx]);
            sprite_id_t rsid = k_rock[m->variant[it->idx] & 3u];
            push_sprite(r, atlas, rsid, p.x, p.y,
                        apply_fow_shade(apply_frost_tint(abgr(236, 238, 242, 255), m->freeze_level), rfog));
            continue;
        }
        if (it->kind == 4u) {
            int tx = it->idx % m->w;
            int ty = it->idx / m->w;
            uint8_t pfog = units_tile_fog(w, 0u, tx, ty);
            iso_vec2_t p = iso_world_to_screen_h((float)tx + 0.5f, (float)ty + 0.5f, (float)m->height[it->idx]);
            sprite_id_t psid = prop_sprite_id(m->prop_kind[it->idx], m->variant[it->idx]);
            push_sprite(r, atlas, psid, p.x, p.y,
                        apply_fow_shade(apply_frost_tint(abgr(240, 242, 245, 255), m->freeze_level), pfog));
            continue;
        }
        if (it->kind == 3u) {
            const building_t* bl = &m->buildings[it->idx];
            uint8_t bfog = building_max_fog(w, bl);
            float bh = (float)map_get_height(m, bl->tx, bl->ty);
            iso_vec2_t p = iso_world_to_screen_h((float)bl->tx + (float)bl->w * 0.5f, (float)bl->ty + (float)bl->h * 0.5f, bh);
            sprite_id_t bsid = building_sprite_id(bl);
            uint32_t btint = apply_fow_shade(apply_frost_tint(abgr(244, 244, 246, 255), m->freeze_level * 0.65f), bfog);
            push_sprite(r, atlas, bsid, p.x, p.y, btint);

            // Micro HP bar & garrison badge ONLY when visible (or friendly-occupied)
            const sprite_rect_t* sr = &atlas->rects[bsid];
            float top_y = p.y - sr->pivot_y - 3.0f;
            if (bfog == FOG_VISIBLE && bl->hp < bl->hp_max && bl->hp_max > 0.0f) {
                float bw = (bl->w > 1u) ? 26.0f : 16.0f;
                float frac = bl->hp / bl->hp_max;
                uint32_t hc = (frac > 0.55f) ? abgr(236, 198, 72, 235) : abgr(236, 84, 58, 240);
                push_rect_px(r, atlas, p.x - bw * 0.5f, top_y, bw, 2.0f, abgr(18, 18, 20, 210));
                push_rect_px(r, atlas, p.x - bw * 0.5f, top_y, bw * frac, 2.0f, hc);
                top_y -= 4.0f;
            }
            if (bl->occupant_count > 0u && (bfog == FOG_VISIBLE || bl->occupant_faction == 0u)) {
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
        if (u->faction != 0u && units_tile_fog(w, 0u, tx, ty) != FOG_VISIBLE) continue;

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
            if (as->faction == 0u ||
                units_tile_fog(w, 0u, (int)floorf(as->target_x), (int)floorf(as->target_y)) == FOG_VISIBLE) {
                iso_vec2_t tp = iso_world_to_screen_h(
                    as->target_x, as->target_y, map_get_height_at(m, as->target_x, as->target_y));
                uint8_t pulse = (uint8_t)(185.0f + 65.0f * sinf(view->anim_time * 14.0f));
                push_sprite(r, atlas, SPR_AIR_MARKER, tp.x, tp.y, abgr(255, 255, 255, pulse));
            }
        }
        if (as->warning_timer <= 0.0f) {
            if (as->faction != 0u && w->fog_enabled &&
                units_tile_fog(w, 0u, (int)floorf(as->x), (int)floorf(as->y)) != FOG_VISIBLE) {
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
