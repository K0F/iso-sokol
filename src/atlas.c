#include "atlas.h"
#include "font_semplice8.h"

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265358979323846f
#define TWO_PI_F 6.28318530717958647692f

static inline uint32_t rgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    return ((uint32_t)a << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r;
}

static inline uint32_t hash2d(int x, int y, uint32_t salt) {
    uint32_t h = ((uint32_t)x * 374761393u) ^ ((uint32_t)y * 668265263u) ^ (salt * 2246822519u);
    h = (h ^ (h >> 13)) * 1274126177u;
    return h ^ (h >> 16);
}

static void register_rect(atlas_t* a, sprite_id_t id, int px, int py, int pw, int ph, float piv_x, float piv_y) {
    sprite_rect_t* r = &a->rects[id];
    r->px = px;
    r->py = py;
    r->pw = pw;
    r->ph = ph;
    r->w = (float)pw;
    r->h = (float)ph;
    r->pivot_x = piv_x;
    r->pivot_y = piv_y;
    r->u0 = (float)px / (float)ATLAS_W;
    r->v0 = (float)py / (float)ATLAS_H;
    r->u1 = (float)(px + pw) / (float)ATLAS_W;
    r->v1 = (float)(py + ph) / (float)ATLAS_H;
}

static inline void put_px(atlas_t* a, int ox, int oy, int x, int y, int w, int h, uint32_t col) {
    if (x < 0 || y < 0 || x >= w || y >= h) return;
    a->pixels[(oy + y) * ATLAS_W + (ox + x)] = col;
}

static inline uint32_t get_px(const atlas_t* a, int ox, int oy, int x, int y, int w, int h) {
    if (x < 0 || y < 0 || x >= w || y >= h) return 0u;
    return a->pixels[(oy + y) * ATLAS_W + (ox + x)];
}

static bool in_diamond_32x16(int x, int y) {
    if (y < 0 || y >= 16 || x < 0 || x >= 32) return false;
    int xmin, xmax;
    if (y < 8) {
        xmin = 14 - 2 * y;
        xmax = 17 + 2 * y;
    } else {
        int k = y - 8;
        xmin = 2 * k;
        xmax = 31 - 2 * k;
    }
    return x >= xmin && x <= xmax;
}

static bool on_diamond_edge(int x, int y) {
    if (!in_diamond_32x16(x, y)) return false;
    return !in_diamond_32x16(x - 1, y) || !in_diamond_32x16(x + 1, y) ||
           !in_diamond_32x16(x, y - 1) || !in_diamond_32x16(x, y + 1);
}

static uint32_t shade_rgb(uint8_t r, uint8_t g, uint8_t b, int delta) {
    int rr = (int)r + delta;
    int gg = (int)g + delta;
    int bb = (int)b + delta;
    if (rr < 0) rr = 0; else if (rr > 255) rr = 255;
    if (gg < 0) gg = 0; else if (gg > 255) gg = 255;
    if (bb < 0) bb = 0; else if (bb > 255) bb = 255;
    return rgba((uint8_t)rr, (uint8_t)gg, (uint8_t)bb, 255);
}

static void draw_flat_tile(atlas_t* a, sprite_id_t id, int ox, int oy, uint8_t br, uint8_t bg, uint8_t bb, int style, uint32_t salt) {
    register_rect(a, id, ox, oy, 32, 16, 16.0f, 8.0f);
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 32; x++) {
            if (!in_diamond_32x16(x, y)) continue;
            uint32_t h = hash2d(x, y, salt);
            int d = ((int)(h % 15u)) - 7;

            if (style == 1) {
                // Road asphalt + subtle gravel
                d = ((int)(h % 11u)) - 5;
                if (((x + y) & 7) == 0 && (h & 3u) == 0u) d += 10;
            } else if (style == 2) {
                // Water subtle diagonal ripples
                int wave = ((x + 2 * y) & 7) == 0 ? 14 : 0;
                d = ((int)(h % 9u)) - 4 + wave;
            } else if (style == 3) {
                // Mud dark puddles
                if ((h & 7u) == 0u) d -= 14;
            } else if (style == 4) {
                // Walkable concrete Supply Depot pad with painted markings
                d = ((int)(h % 7u)) - 3;
                if (on_diamond_edge(x, y)) {
                    put_px(a, ox, oy, x, y, 32, 16, rgba(58, 62, 66, 255));
                    continue;
                }
                // Yellow hazard corner bars & central cross emblem
                int dx = abs(x - 16);
                int dy = abs(y - 8);
                if ((dx <= 1 && dy <= 3) || (dy <= 1 && dx <= 5)) {
                    put_px(a, ox, oy, x, y, 32, 16, rgba(226, 184, 58, 255));
                    continue;
                }
                if ((dx + 2 * dy) == 12 && ((x + y) & 2)) {
                    put_px(a, ox, oy, x, y, 32, 16, rgba(196, 154, 48, 255));
                    continue;
                }
            } else {
                // Grass/sand subtle tufts
                if ((h & 15u) == 0u) d += 12;
                else if ((h & 15u) == 1u) d -= 10;
            }

            if (on_diamond_edge(x, y) && style != 2) {
                d -= 6;
            }
            put_px(a, ox, oy, x, y, 32, 16, shade_rgb(br, bg, bb, d));
        }
    }
}

static void draw_rock_tile(atlas_t* a, sprite_id_t id, int ox, int oy) {
    // 32x24 elevated crag, pivot at bottom diamond center (16, 16) so bottom 32x16 aligns with tile
    register_rect(a, id, ox, oy, 32, 24, 16.0f, 16.0f);
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 32; x++) {
            float fx = ((float)x - 15.5f) / 13.5f;
            float fy = ((float)y - 14.5f) / 8.0f;
            float base_d = fabsf(fx) + fabsf(fy);
            uint32_t h = hash2d(x, y, 901u);
            float jag = ((float)(h & 15u) / 15.0f) * 0.14f;

            // Raised faceted ridge centered near y=8..18
            float top_dx = ((float)x - 15.5f) / 10.5f;
            float top_dy = ((float)y - 9.0f) / 6.5f;
            float top_d = fabsf(top_dx) + fabsf(top_dy);

            bool in_base = (y >= 8) && (base_d + jag <= 1.02f);
            bool in_peak = (y >= 2 && y <= 17) && (top_d + jag <= 0.98f);
            if (!in_base && !in_peak) continue;

            int delta = ((int)(h % 13u)) - 6;
            uint8_t cr = 112, cg = 108, cb = 102;
            if (y < 9) {
                // Sunlit top plateau
                cr = 152; cg = 148; cb = 138;
            } else if (x < 16) {
                // Lit west cliff face
                cr = 122; cg = 118; cb = 110;
            } else {
                // Shaded east cliff face
                cr = 82; cg = 80; cb = 78;
            }
            put_px(a, ox, oy, x, y, 32, 24, shade_rgb(cr, cg, cb, delta));
        }
    }
    // 1px dark crag rim around opaque edges
    for (int y = 1; y < 23; y++) {
        for (int x = 1; x < 31; x++) {
            if ((get_px(a, ox, oy, x, y, 32, 24) >> 24) == 0u) continue;
            bool border = (get_px(a, ox, oy, x - 1, y, 32, 24) >> 24) == 0u ||
                          (get_px(a, ox, oy, x + 1, y, 32, 24) >> 24) == 0u ||
                          (get_px(a, ox, oy, x, y - 1, 32, 24) >> 24) == 0u ||
                          (get_px(a, ox, oy, x, y + 1, 32, 24) >> 24) == 0u;
            if (border) {
                put_px(a, ox, oy, x, y, 32, 24, rgba(44, 42, 42, 255));
            }
        }
    }
}

static void draw_tiny_soldier(atlas_t* a, sprite_id_t id, int ox, int oy, int dir, int pose) {
    // 6x8 tiny pixel soldier; pivot at feet center (3.0, 7.0)
    register_rect(a, id, ox, oy, 6, 8, 3.0f, 7.0f);

    static const int8_t k_dx[8] = {  1,  1,  0, -1, -1, -1,  0,  1 };
    static const int8_t k_dy[8] = {  0,  1,  1,  1,  0, -1, -1, -1 };
    int dx = k_dx[dir & 7];
    int dy = k_dy[dir & 7];

    uint32_t helmet = rgba(196, 198, 192, 255);
    uint32_t helmet_dark = rgba(128, 132, 126, 255);
    uint32_t face = rgba(232, 196, 158, 255);
    uint32_t torso_lit = rgba(235, 235, 235, 255);   // tinted by faction color
    uint32_t torso_shd = rgba(176, 176, 176, 255);
    uint32_t legs = rgba(86, 88, 84, 255);
    uint32_t boot = rgba(42, 40, 38, 255);
    uint32_t gun = rgba(36, 40, 44, 255);

    if (pose == 2) {
        // Heavily wounded / crawling prone silhouette (low y=4..7)
        int hx = (dx < 0) ? 1 : ((dx > 0) ? 4 : 2);
        int tx = (dx < 0) ? 2 : ((dx > 0) ? 2 : 2);
        put_px(a, ox, oy, hx, 4, 6, 8, helmet);
        put_px(a, ox, oy, hx, 5, 6, 8, (dy >= 0) ? face : helmet_dark);
        put_px(a, ox, oy, tx, 5, 6, 8, torso_lit);
        put_px(a, ox, oy, tx + 1, 5, 6, 8, torso_shd);
        put_px(a, ox, oy, (dx < 0) ? 4 : 1, 6, 6, 8, legs);
        put_px(a, ox, oy, (dx < 0) ? 5 : 0, 6, 6, 8, boot);
        put_px(a, ox, oy, hx + dx, 5 + (dy > 0 ? 1 : 0), 6, 8, gun);
        return;
    }

    // Standing / walking 6x8 tiny rifleman
    // Helmet (2x2 at top)
    put_px(a, ox, oy, 2, 0, 6, 8, helmet);
    put_px(a, ox, oy, 3, 0, 6, 8, helmet_dark);
    put_px(a, ox, oy, 2, 1, 6, 8, (dy >= 0) ? face : helmet);
    put_px(a, ox, oy, 3, 1, 6, 8, (dy >= 0) ? face : helmet_dark);

    // Torso (2x3)
    put_px(a, ox, oy, 2, 2, 6, 8, torso_lit);
    put_px(a, ox, oy, 3, 2, 6, 8, torso_shd);
    put_px(a, ox, oy, 2, 3, 6, 8, torso_lit);
    put_px(a, ox, oy, 3, 3, 6, 8, torso_shd);
    put_px(a, ox, oy, 2, 4, 6, 8, torso_shd);
    put_px(a, ox, oy, 3, 4, 6, 8, torso_shd);

    // Alternating stride legs (walk0 vs walk1)
    int l_off = (pose == 0) ? 0 : 1;
    int r_off = (pose == 0) ? 1 : 0;
    put_px(a, ox, oy, 2 - l_off, 5, 6, 8, legs);
    put_px(a, ox, oy, 2 - l_off, 6, 6, 8, boot);
    put_px(a, ox, oy, 3 + r_off, 5, 6, 8, legs);
    put_px(a, ox, oy, 3 + r_off, 6, 6, 8, boot);

    // Directional rifle barrel (2-3 px)
    int gx0 = 2 + (dx >= 0 ? 1 : 0);
    int gy0 = 3;
    put_px(a, ox, oy, gx0, gy0, 6, 8, gun);
    put_px(a, ox, oy, gx0 + dx, gy0 + dy, 6, 8, gun);
    if (dx != 0 || dy != 0) {
        put_px(a, ox, oy, gx0 + dx * 2, gy0 + dy, 6, 8, gun);
    }
}

// Tiny 2.5D voxel box rasterizer for crisp 16-facing vehicles
typedef struct {
    float x0, x1, y0, y1, z0, z1;
    uint32_t col_top;
    uint32_t col_side_lit;
    uint32_t col_side_dark;
} vox_box_t;

static void render_vehicle_voxel(
    atlas_t* a, sprite_id_t id, int ox, int oy, int sw, int sh,
    float angle, const vox_box_t* boxes, int box_count)
{
    register_rect(a, id, ox, oy, sw, sh, (float)sw * 0.5f, (float)sh * 0.62f);

    float zbuf[24 * 24];
    for (int i = 0; i < sw * sh; i++) zbuf[i] = -1e9f;

    float ca = cosf(angle);
    float sa = sinf(angle);
    float cx = (float)sw * 0.5f;
    float cy = (float)sh * 0.60f;
    const float step = 0.35f;

    for (int bi = 0; bi < box_count; bi++) {
        const vox_box_t* b = &boxes[bi];
        for (float lz = b->z0; lz <= b->z1 + 0.01f; lz += step) {
            bool is_top = (lz >= b->z1 - step * 0.9f);
            for (float ly = b->y0; ly <= b->y1 + 0.01f; ly += step) {
                for (float lx = b->x0; lx <= b->x1 + 0.01f; lx += step) {
                    float rx = lx * ca - ly * sa;
                    float ry = lx * sa + ly * ca;

                    // 2:1 dimetric screen projection (Z rises upward in -Y)
                    int px = (int)floorf(cx + rx + 0.5f);
                    int py = (int)floorf(cy + ry * 0.52f - lz * 0.85f + 0.5f);
                    if (px < 1 || py < 1 || px >= sw - 1 || py >= sh - 1) continue;

                    float depth = ry * 1.0f + lz * 2.2f;
                    int idx = py * sw + px;
                    if (depth > zbuf[idx]) {
                        zbuf[idx] = depth;
                        uint32_t c = is_top ? b->col_top : ((rx < 0.0f || ry < 0.0f) ? b->col_side_lit : b->col_side_dark);
                        put_px(a, ox, oy, px, py, sw, sh, c);
                    }
                }
            }
        }
    }

    // 1px dark silhouette outline around vehicle pixels
    uint32_t copy[24 * 24];
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            copy[y * sw + x] = get_px(a, ox, oy, x, y, sw, sh);
        }
    }
    for (int y = 0; y < sh; y++) {
        for (int x = 0; x < sw; x++) {
            if ((copy[y * sw + x] >> 24) > 0u) continue;
            bool adj = (x > 0 && (copy[y * sw + (x - 1)] >> 24) > 0u) ||
                       (x + 1 < sw && (copy[y * sw + (x + 1)] >> 24) > 0u) ||
                       (y > 0 && (copy[(y - 1) * sw + x] >> 24) > 0u) ||
                       (y + 1 < sh && (copy[(y + 1) * sw + x] >> 24) > 0u);
            if (adj) {
                put_px(a, ox, oy, x, y, sw, sh, rgba(28, 30, 32, 235));
            }
        }
    }
}

static void draw_tank_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    float ang = (float)dir * (TWO_PI_F / 16.0f);
    // Neutral bright grayscale hull/turret so faction color tint gives rich olive/crimson tanks
    const vox_box_t boxes[5] = {
        // Left & right armored treads
        { -5.2f, 5.2f, -4.2f, -2.5f, 0.0f, 2.0f, rgba(84, 86, 82, 255), rgba(64, 66, 62, 255), rgba(44, 46, 44, 255) },
        { -5.2f, 5.2f,  2.5f,  4.2f, 0.0f, 2.0f, rgba(84, 86, 82, 255), rgba(64, 66, 62, 255), rgba(44, 46, 44, 255) },
        // Main hull
        { -5.0f, 5.0f, -2.8f,  2.8f, 0.8f, 3.2f, rgba(226, 226, 224, 255), rgba(182, 182, 180, 255), rgba(132, 132, 134, 255) },
        // Turret
        { -2.4f, 2.2f, -2.2f,  2.2f, 3.2f, 5.3f, rgba(246, 246, 244, 255), rgba(200, 200, 198, 255), rgba(146, 146, 148, 255) },
        // Gun barrel pointing along +X (crisp longer steel barrel with lit upper edge)
        {  1.8f, 8.6f, -0.65f, 0.65f, 4.3f, 5.4f, rgba(164, 168, 174, 255), rgba(108, 112, 118, 255), rgba(62, 66, 70, 255) },
    };
    render_vehicle_voxel(a, id, ox, oy, 20, 16, ang, boxes, 5);
}

static void draw_supply_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    float ang = (float)dir * (TWO_PI_F / 16.0f);
    const vox_box_t boxes[4] = {
        // Chassis & tires
        { -4.8f, 4.8f, -2.9f, 2.9f, 0.0f, 1.4f, rgba(72, 74, 72, 255), rgba(54, 56, 54, 255), rgba(38, 40, 40, 255) },
        // Front cab (tintable faction color)
        {  1.8f, 5.2f, -2.5f, 2.5f, 1.2f, 4.0f, rgba(224, 224, 220, 255), rgba(178, 178, 174, 255), rgba(128, 128, 126, 255) },
        // Canvas cargo bed (distinct warm off-white/khaki canopy)
        { -5.2f, 1.6f, -2.8f, 2.8f, 1.2f, 4.8f, rgba(246, 236, 206, 255), rgba(210, 198, 166, 255), rgba(164, 152, 126, 255) },
        // Supply stripe on roof
        { -2.4f, -0.8f, -2.0f, 2.0f, 4.8f, 5.2f, rgba(228, 174, 52, 255), rgba(196, 144, 42, 255), rgba(164, 120, 36, 255) },
    };
    render_vehicle_voxel(a, id, ox, oy, 18, 14, ang, boxes, 4);
}

static void draw_ellipse_shadow(atlas_t* a, sprite_id_t id, int ox, int oy, int w, int h) {
    register_rect(a, id, ox, oy, w, h, (float)w * 0.5f, (float)h * 0.5f);
    float rx = (float)w * 0.48f;
    float ry = (float)h * 0.48f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float nx = ((float)x + 0.5f - (float)w * 0.5f) / rx;
            float ny = ((float)y + 0.5f - (float)h * 0.5f) / ry;
            float d2 = nx * nx + ny * ny;
            if (d2 <= 1.0f) {
                uint8_t alpha = (d2 < 0.55f) ? 120u : 72u;
                put_px(a, ox, oy, x, y, w, h, rgba(12, 14, 16, alpha));
            }
        }
    }
}

static void draw_select_ring(atlas_t* a, sprite_id_t id, int ox, int oy, int w, int h) {
    register_rect(a, id, ox, oy, w, h, (float)w * 0.5f, (float)h * 0.5f);
    uint32_t col = rgba(120, 255, 110, 235);
    float rx = (float)w * 0.46f;
    float ry = (float)h * 0.46f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float nx = fabsf((float)x + 0.5f - (float)w * 0.5f) / rx;
            float ny = fabsf((float)y + 0.5f - (float)h * 0.5f) / ry;
            float d = nx + ny;
            if (d >= 0.78f && d <= 1.08f) {
                put_px(a, ox, oy, x, y, w, h, col);
            }
        }
    }
}

static void draw_move_marker(atlas_t* a, sprite_id_t id, int ox, int oy) {
    register_rect(a, id, ox, oy, 12, 8, 6.0f, 4.0f);
    uint32_t c = rgba(140, 255, 120, 240);
    for (int i = 0; i < 4; i++) {
        put_px(a, ox, oy, 2 + i, 3 - i / 2, 12, 8, c);
        put_px(a, ox, oy, 9 - i, 3 - i / 2, 12, 8, c);
        put_px(a, ox, oy, 2 + i, 4 + i / 2, 12, 8, c);
        put_px(a, ox, oy, 9 - i, 4 + i / 2, 12, 8, c);
    }
    put_px(a, ox, oy, 5, 3, 12, 8, rgba(255, 255, 180, 255));
    put_px(a, ox, oy, 6, 4, 12, 8, rgba(255, 255, 180, 255));
}

static void draw_micro_icons(atlas_t* a, int ox, int oy) {
    // Low supply/ammo (3x3 amber box)
    register_rect(a, SPR_ICON_LOW_SUPPLY, ox, oy, 3, 3, 1.5f, 1.5f);
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 3; x++) {
            uint32_t col = (x == 1 && y == 1) ? rgba(48, 32, 10, 255) : rgba(255, 200, 48, 255);
            put_px(a, ox, oy, x, y, 3, 3, col);
        }
    }

    // Routed panic (3x3 white/orange '!')
    int ox2 = ox + 5;
    register_rect(a, SPR_ICON_ROUTED, ox2, oy, 3, 3, 1.5f, 1.5f);
    put_px(a, ox2, oy, 1, 0, 3, 3, rgba(255, 255, 255, 255));
    put_px(a, ox2, oy, 1, 1, 3, 3, rgba(255, 150, 40, 255));
    put_px(a, ox2, oy, 1, 2, 3, 3, rgba(255, 255, 255, 255));
    put_px(a, ox2, oy, 0, 0, 3, 3, rgba(40, 20, 10, 220));
    put_px(a, ox2, oy, 2, 0, 3, 3, rgba(40, 20, 10, 220));

    // Heavy injury (3x3 red cross '+')
    int ox3 = ox + 10;
    register_rect(a, SPR_ICON_INJURED, ox3, oy, 3, 3, 1.5f, 1.5f);
    uint32_t red = rgba(240, 56, 56, 255);
    put_px(a, ox3, oy, 1, 0, 3, 3, red);
    put_px(a, ox3, oy, 0, 1, 3, 3, red);
    put_px(a, ox3, oy, 1, 1, 3, 3, rgba(255, 220, 220, 255));
    put_px(a, ox3, oy, 2, 1, 3, 3, red);
    put_px(a, ox3, oy, 1, 2, 3, 3, red);

    // Pinned psychology micro icon (3x3 yellow downward chevron)
    int ox4 = ox + 15;
    register_rect(a, SPR_ICON_PINNED, ox4, oy, 3, 3, 1.5f, 1.5f);
    uint32_t yel = rgba(255, 224, 64, 255);
    put_px(a, ox4, oy, 0, 0, 3, 3, yel);
    put_px(a, ox4, oy, 2, 0, 3, 3, yel);
    put_px(a, ox4, oy, 0, 1, 3, 3, yel);
    put_px(a, ox4, oy, 1, 1, 3, 3, rgba(40, 30, 10, 230));
    put_px(a, ox4, oy, 2, 1, 3, 3, yel);
    put_px(a, ox4, oy, 1, 2, 3, 3, yel);

    // 2x2 solid white pixel for micro 1px selected HP bars & particles & HUD rects
    int ox5 = ox + 20;
    register_rect(a, SPR_WHITE_PX, ox5, oy, 2, 2, 0.0f, 0.0f);
    for (int y = 0; y < 2; y++) {
        for (int x = 0; x < 2; x++) {
            put_px(a, ox5, oy, x, y, 2, 2, rgba(255, 255, 255, 255));
        }
    }
}

static void draw_track_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    // 10x6 twin parallel tread marks oriented at screen angle dir * 2*PI/8
    register_rect(a, id, ox, oy, 10, 6, 5.0f, 3.0f);
    float ang = (float)dir * (TWO_PI_F / 8.0f);
    float ca = cosf(ang);
    float sa = sinf(ang);
    float px_perp = -sa;
    float py_perp = ca;

    for (int side = -1; side <= 1; side += 2) {
        float off = (float)side * 2.1f;
        for (float t = -2.8f; t <= 2.8f; t += 0.55f) {
            float sx = 5.0f + ca * t + px_perp * off;
            float sy = 3.0f + (sa * t + py_perp * off) * 0.55f;
            int ix = (int)floorf(sx);
            int iy = (int)floorf(sy);
            uint8_t alpha = (((int)floorf(t * 2.0f) & 1) == 0) ? 195u : 135u;
            put_px(a, ox, oy, ix, iy, 10, 6, rgba(255, 255, 255, alpha));
        }
    }
}

static void draw_blood_pool(atlas_t* a, sprite_id_t id, int ox, int oy, int w, int h, uint32_t salt) {
    register_rect(a, id, ox, oy, w, h, (float)w * 0.5f, (float)h * 0.5f);
    float rx = (float)w * 0.45f;
    float ry = (float)h * 0.45f;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float nx = ((float)x + 0.5f - (float)w * 0.5f) / rx;
            float ny = ((float)y + 0.5f - (float)h * 0.5f) / ry;
            uint32_t hv = hash2d(x, y, salt);
            float jag = ((float)(hv & 15u) / 15.0f) * 0.30f;
            float d2 = nx * nx + ny * ny + jag;
            if (d2 <= 1.05f) {
                uint32_t col;
                if (d2 < 0.45f) col = rgba(128, 16, 20, 235);
                else if (d2 < 0.80f) col = rgba(96, 12, 16, 220);
                else col = rgba(68, 10, 14, 185);
                put_px(a, ox, oy, x, y, w, h, col);
            }
        }
    }
}

static void draw_corpse_frame(atlas_t* a, sprite_id_t id, int ox, int oy, int frame) {
    // 8x8 animated tiny soldier death collapse (0=stagger, 1=kneel, 2=falling, 3=fallen prone)
    register_rect(a, id, ox, oy, 8, 8, 4.0f, 6.5f);
    uint32_t helmet = rgba(180, 182, 176, 255);
    uint32_t face = rgba(224, 186, 150, 255);
    uint32_t torso = rgba(220, 220, 220, 255); // faction tinted
    uint32_t torso_d = rgba(154, 154, 154, 255);
    uint32_t legs = rgba(76, 78, 74, 255);
    uint32_t boot = rgba(38, 36, 36, 255);
    uint32_t gun = rgba(36, 40, 44, 255);
    uint32_t blood = rgba(145, 18, 22, 240);

    if (frame == 0) {
        // Staggering back
        put_px(a, ox, oy, 2, 1, 8, 8, helmet);
        put_px(a, ox, oy, 3, 1, 8, 8, face);
        put_px(a, ox, oy, 3, 2, 8, 8, torso);
        put_px(a, ox, oy, 4, 2, 8, 8, blood);
        put_px(a, ox, oy, 3, 3, 8, 8, torso_d);
        put_px(a, ox, oy, 4, 3, 8, 8, torso_d);
        put_px(a, ox, oy, 3, 4, 8, 8, legs);
        put_px(a, ox, oy, 4, 5, 8, 8, legs);
        put_px(a, ox, oy, 2, 5, 8, 8, boot);
        put_px(a, ox, oy, 5, 6, 8, 8, boot);
        put_px(a, ox, oy, 5, 2, 8, 8, gun);
    } else if (frame == 1) {
        // Dropping to knees
        put_px(a, ox, oy, 2, 2, 8, 8, helmet);
        put_px(a, ox, oy, 3, 3, 8, 8, torso);
        put_px(a, ox, oy, 4, 3, 8, 8, blood);
        put_px(a, ox, oy, 3, 4, 8, 8, torso_d);
        put_px(a, ox, oy, 4, 4, 8, 8, torso_d);
        put_px(a, ox, oy, 3, 5, 8, 8, legs);
        put_px(a, ox, oy, 4, 5, 8, 8, legs);
        put_px(a, ox, oy, 2, 6, 8, 8, boot);
        put_px(a, ox, oy, 5, 6, 8, 8, boot);
        put_px(a, ox, oy, 5, 4, 8, 8, gun);
        put_px(a, ox, oy, 6, 5, 8, 8, gun);
    } else if (frame == 2) {
        // Collapsing sideways
        put_px(a, ox, oy, 1, 4, 8, 8, helmet);
        put_px(a, ox, oy, 2, 4, 8, 8, face);
        put_px(a, ox, oy, 3, 4, 8, 8, torso);
        put_px(a, ox, oy, 4, 4, 8, 8, blood);
        put_px(a, ox, oy, 3, 5, 8, 8, torso_d);
        put_px(a, ox, oy, 4, 5, 8, 8, legs);
        put_px(a, ox, oy, 5, 5, 8, 8, legs);
        put_px(a, ox, oy, 6, 6, 8, 8, boot);
        put_px(a, ox, oy, 2, 6, 8, 8, gun);
        put_px(a, ox, oy, 3, 6, 8, 8, gun);
    } else {
        // Fallen prone body + dropped rifle
        put_px(a, ox, oy, 1, 5, 8, 8, helmet);
        put_px(a, ox, oy, 2, 5, 8, 8, torso);
        put_px(a, ox, oy, 3, 5, 8, 8, blood);
        put_px(a, ox, oy, 4, 5, 8, 8, torso_d);
        put_px(a, ox, oy, 5, 5, 8, 8, legs);
        put_px(a, ox, oy, 6, 5, 8, 8, boot);
        put_px(a, ox, oy, 2, 6, 8, 8, torso_d);
        put_px(a, ox, oy, 3, 6, 8, 8, legs);
        put_px(a, ox, oy, 5, 6, 8, 8, boot);
        put_px(a, ox, oy, 1, 7, 8, 8, gun);
        put_px(a, ox, oy, 2, 7, 8, 8, gun);
        put_px(a, ox, oy, 3, 7, 8, 8, gun);
    }
}

static void draw_wreck(atlas_t* a, sprite_id_t id, int ox, int oy, int sw, int sh, bool is_tank) {
    register_rect(a, id, ox, oy, sw, sh, (float)sw * 0.5f, (float)sh * 0.62f);
    const vox_box_t tank_boxes[4] = {
        { -5.4f, 5.2f, -4.0f, -2.2f, 0.0f, 1.7f, rgba(50, 48, 46, 255), rgba(38, 36, 36, 255), rgba(26, 26, 26, 255) },
        { -5.0f, 5.4f,  2.2f,  4.0f, 0.0f, 1.7f, rgba(50, 48, 46, 255), rgba(38, 36, 36, 255), rgba(26, 26, 26, 255) },
        { -5.0f, 4.8f, -2.8f,  2.8f, 0.6f, 2.8f, rgba(66, 62, 58, 255), rgba(48, 44, 42, 255), rgba(32, 30, 30, 255) },
        // Glowing ember crater where turret blew out
        { -2.0f, 1.8f, -1.6f,  1.6f, 2.6f, 3.4f, rgba(210, 88, 24, 255), rgba(140, 48, 16, 255), rgba(50, 24, 14, 255) },
    };
    const vox_box_t truck_boxes[3] = {
        { -4.8f, 4.8f, -2.8f, 2.8f, 0.0f, 1.4f, rgba(44, 42, 40, 255), rgba(32, 30, 30, 255), rgba(22, 22, 22, 255) },
        {  1.2f, 4.8f, -2.4f, 2.4f, 1.0f, 3.2f, rgba(64, 58, 54, 255), rgba(46, 42, 40, 255), rgba(32, 28, 28, 255) },
        { -4.2f, 0.8f, -2.2f, 2.2f, 1.2f, 2.4f, rgba(185, 76, 24, 255), rgba(110, 42, 16, 255), rgba(44, 24, 16, 255) },
    };
    if (is_tank) {
        render_vehicle_voxel(a, id, ox, oy, sw, sh, 0.35f, tank_boxes, 4);
    } else {
        render_vehicle_voxel(a, id, ox, oy, sw, sh, 0.55f, truck_boxes, 3);
    }
}

static void blit_semplice8_font(atlas_t* a, int start_x, int start_y) {
    int cx = start_x;
    int cy = start_y;
    const int cell_w = 12;
    const int cell_h = 14;
    for (int g = 0; g < FONT_SEMPLICE8_COUNT; g++) {
        const semplice_glyph_t* gl = &k_semplice8_glyphs[g];
        if (cx + cell_w > ATLAS_W - 2) {
            cx = start_x;
            cy += cell_h;
        }
        sprite_id_t id = (sprite_id_t)(SPR_FONT_BASE + g);
        int gw = (gl->w > 0) ? gl->w : 1;
        int gh = (gl->h > 0) ? gl->h : 1;
        register_rect(a, id, cx, cy, gw, gh, 0.0f, 0.0f);
        a->font_adv[g] = gl->adv;
        a->font_xoff[g] = gl->xoff;
        a->font_yoff[g] = gl->yoff;

        for (int y = 0; y < gh && y < 12; y++) {
            uint16_t bits = gl->rows[y];
            for (int x = 0; x < gw; x++) {
                if (bits & (1u << x)) {
                    put_px(a, cx, cy, x, y, gw, gh, rgba(255, 255, 255, 255));
                }
            }
        }
        cx += cell_w;
    }
}

void atlas_generate(atlas_t* a) {
    memset(a, 0, sizeof(*a));

    // Row 0 (y=2): Flat 32x16 terrain tiles (step 34px for 2px gutter)
    draw_flat_tile(a, SPR_TILE_GRASS0,  2 + 0 * 34, 2,  92, 118,  68, 0, 11u);
    draw_flat_tile(a, SPR_TILE_GRASS1,  2 + 1 * 34, 2,  86, 112,  64, 0, 23u);
    draw_flat_tile(a, SPR_TILE_ROAD0,   2 + 2 * 34, 2, 108, 106, 102, 1, 37u);
    draw_flat_tile(a, SPR_TILE_ROAD1,   2 + 3 * 34, 2, 102, 100,  96, 1, 41u);
    draw_flat_tile(a, SPR_TILE_SAND,    2 + 4 * 34, 2, 166, 148, 104, 0, 53u);
    draw_flat_tile(a, SPR_TILE_MUD,     2 + 5 * 34, 2,  84,  68,  52, 3, 67u);
    draw_flat_tile(a, SPR_TILE_WATER,   2 + 6 * 34, 2,  46,  86, 128, 2, 79u);
    draw_flat_tile(a, SPR_TILE_DEPOT,   2 + 7 * 34, 2, 124, 126, 122, 4, 89u);
    draw_rock_tile(a, SPR_TILE_ROCK,    2 + 8 * 34, 2);

    // Row 1 (y=32): Tiny soldiers 6x8 (8 walk0 + 8 walk1 + 8 crawl, step 8px)
    for (int d = 0; d < 8; d++) {
        draw_tiny_soldier(a, (sprite_id_t)(SPR_SOLDIER_WALK0_BASE + d), 2 + d * 8,       32, d, 0);
        draw_tiny_soldier(a, (sprite_id_t)(SPR_SOLDIER_WALK1_BASE + d), 2 + (d + 8) * 8, 32, d, 1);
        draw_tiny_soldier(a, (sprite_id_t)(SPR_SOLDIER_CRAWL_BASE + d), 2 + (d + 16) * 8, 32, d, 2);
    }

    // Row 2 (y=46): 16-facing Tanks 20x16 (step 22px -> 352px total)
    for (int d = 0; d < 16; d++) {
        draw_tank_dir(a, (sprite_id_t)(SPR_TANK_BASE + d), 2 + d * 22, 46, d);
    }

    // Row 3 (y=66): 16-facing Supply Trucks 18x14 (step 20px -> 320px total)
    for (int d = 0; d < 16; d++) {
        draw_supply_dir(a, (sprite_id_t)(SPR_SUPPLY_BASE + d), 2 + d * 20, 66, d);
    }

    // Row 4 (y=86): Shadows, selection brackets, move chevron, micro status icons
    draw_ellipse_shadow(a, SPR_SHADOW_SMALL,  2,  86,  8,  4);
    draw_ellipse_shadow(a, SPR_SHADOW_LARGE, 14,  86, 20, 10);
    draw_select_ring(a,    SPR_SELECT_SMALL, 38,  86, 10,  6);
    draw_select_ring(a,    SPR_SELECT_LARGE, 52,  86, 24, 12);
    draw_move_marker(a,    SPR_MOVE_MARKER,  80,  86);
    draw_micro_icons(a,                      96,  86);

    // Row 5 (y=106): 8-dir tank tracks, 3-stage blood pools, 4-frame corpse collapse, wrecks
    for (int d = 0; d < 8; d++) {
        draw_track_dir(a, (sprite_id_t)(SPR_TRACK_BASE + d), 2 + d * 12, 106, d);
    }
    draw_blood_pool(a, SPR_BLOOD_POOL0, 104, 106,  6,  4, 301u);
    draw_blood_pool(a, SPR_BLOOD_POOL1, 114, 106, 10,  6, 307u);
    draw_blood_pool(a, SPR_BLOOD_POOL2, 128, 106, 14,  8, 313u);
    for (int f = 0; f < 4; f++) {
        draw_corpse_frame(a, (sprite_id_t)(SPR_CORPSE_ANIM0 + f), 148 + f * 10, 106, f);
    }
    draw_wreck(a, SPR_WRECK_TANK,   194, 106, 20, 16, true);
    draw_wreck(a, SPR_WRECK_SUPPLY, 218, 106, 18, 14, false);

    // Row 6+ (y=132): Baked Semplice Regular 8px 1-bit pixel font (95 ASCII glyphs)
    blit_semplice8_font(a, 2, 132);
}
