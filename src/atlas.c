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

static void draw_m3a_flat_tile(atlas_t* a, sprite_id_t id, int ox, int oy, int mode, uint32_t salt) {
    register_rect(a, id, ox, oy, 32, 16, 16.0f, 8.0f);
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 32; x++) {
            if (!in_diamond_32x16(x, y)) continue;
            uint32_t h = hash2d(x, y, salt);
            int d = ((int)(h % 13u)) - 6;
            if (mode == 0) {
                // Dark mossy mixed-forest floor with fallen russet leaves
                if ((h & 15u) == 0u) put_px(a, ox, oy, x, y, 32, 16, shade_rgb(96, 78, 52, d));
                else put_px(a, ox, oy, x, y, 32, 16, shade_rgb(52, 62, 44, d + (on_diamond_edge(x, y) ? -5 : 0)));
            } else if (mode == 1) {
                // Brick-strewn urban rubble & charred crater dust
                if ((h % 9u) == 0u) put_px(a, ox, oy, x, y, 32, 16, shade_rgb(118, 66, 52, d));
                else if ((h % 7u) == 0u) put_px(a, ox, oy, x, y, 32, 16, shade_rgb(44, 42, 40, d));
                else put_px(a, ox, oy, x, y, 32, 16, shade_rgb(80, 76, 72, d));
            } else if (mode == 2) {
                // Sunken dark timber-lined trench with mud parapet
                int dist = abs(x - 16) / 2 + abs(y - 8);
                if (dist <= 3) {
                    put_px(a, ox, oy, x, y, 32, 16, shade_rgb(38, 34, 28, d / 2)); /* dark trench floor */
                } else if (dist == 4) {
                    put_px(a, ox, oy, x, y, 32, 16, shade_rgb(104, 86, 62, d)); /* timber revetment planks */
                } else {
                    put_px(a, ox, oy, x, y, 32, 16, shade_rgb(72, 62, 48, d)); /* churned parapet */
                }
            } else {
                // Cracked cold steel-blue frozen river ice
                int crack = (((x * 3 + y * 5) & 15) == 0 && (h & 1u)) ? 26 : 0;
                int drift = ((x - y) & 7) == 0 ? 10 : 0;
                put_px(a, ox, oy, x, y, 32, 16, shade_rgb(154, 174, 190, d / 2 + crack + drift));
            }
        }
    }
}

static void draw_tree_lobe(
    atlas_t* a, int ox, int oy, int sw, int sh,
    float lcx, float lcy, float rx, float ry,
    uint8_t br, uint8_t bg, uint8_t bb,
    uint8_t alt_r, uint8_t alt_g, uint8_t alt_b,
    int alt_mod, bool airy, uint32_t seed)
{
    int x0 = (int)floorf(lcx - rx - 1.0f);
    int x1 = (int)ceilf(lcx + rx + 1.0f);
    int y0 = (int)floorf(lcy - ry - 1.0f);
    int y1 = (int)ceilf(lcy + ry + 1.0f);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= sw) x1 = sw - 1;
    if (y1 >= sh) y1 = sh - 1;

    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float dx = ((float)x - lcx) / (rx > 0.5f ? rx : 1.0f);
            float dy = ((float)y - lcy) / (ry > 0.5f ? ry : 1.0f);
            float d2 = dx * dx + dy * dy;
            uint32_t h = hash2d(x + (int)(seed & 31u), y + (int)((seed >> 5) & 31u), seed);
            float edge = 0.88f + ((float)(h & 7u) * 0.035f);
            if (d2 > edge) continue;
            if (airy && d2 > 0.50f && (h % 3u) == 0u) continue;
            // Directional WNW sun highlight on top-left of each lobe, deep undercanopy shadow on SE bottom-right
            float lit = (-dx * 0.65f - dy * 0.75f);
            int shade = (int)lroundf(lit * 22.0f) + ((int)(h % 11u) - 5);
            if (dy > 0.45f) shade -= 12; /* undercanopy occlusion */
            bool use_alt = (alt_mod > 0) && ((h % (uint32_t)alt_mod) == 0u);
            uint32_t col = use_alt ? shade_rgb(alt_r, alt_g, alt_b, shade)
                                   : shade_rgb(br, bg, bb, shade);
            put_px(a, ox, oy, x, y, sw, sh, col);
        }
    }
}

static void draw_tree_detailed(
    atlas_t* a, sprite_id_t id, int ox, int oy, int sw, int sh,
    int kind, int variant)
{
    int cx = sw / 2;
    int base_y = sh - 3;
    register_rect(a, id, ox, oy, sw, sh, (float)cx, (float)base_y);

    // 1. Subtle ground-contact root shadow / leaf litter ellipse at base
    for (int dy = -1; dy <= 2; dy++) {
        for (int dx = -5; dx <= 5; dx++) {
            float nx = (float)dx / 5.2f;
            float ny = (float)(dy - 0.5f) / 1.9f;
            if (nx * nx + ny * ny <= 1.0f) {
                put_px(a, ox, oy, cx + dx, base_y + dy, sw, sh, rgba(22, 26, 22, 118));
            }
        }
    }

    int lean = (variant == 2) ? ((kind & 1) ? 1 : -1) : 0;
    uint32_t sd = (uint32_t)(401u + kind * 53u + variant * 131u);

    if (kind == 0) {
        // BIRCH (Briza): silvery-white bark with black lenticels, twin-fork twigs, airy olive-gold clusters
        int trunk_top = (variant == 1) ? 8 : 10;
        for (int y = trunk_top; y <= base_y; y++) {
            int tx = cx - 1 + ((base_y - y > 6) ? lean : 0);
            uint32_t colL = ((y % 3) == 0) ? rgba(38, 40, 42, 255) : rgba(222, 222, 214, 255);
            uint32_t colR = ((y % 4) == 1) ? rgba(48, 50, 50, 255) : rgba(182, 184, 176, 255);
            put_px(a, ox, oy, tx,     y, sw, sh, colL);
            put_px(a, ox, oy, tx + 1, y, sw, sh, colR);
            if (variant == 2 && y <= base_y - 3 && y >= trunk_top + 2) {
                // Twin-stem birch second slender trunk
                int bx = cx + 2 - ((y - trunk_top) / 4);
                put_px(a, ox, oy, bx, y, sw, sh, ((y % 3) == 1) ? rgba(44, 46, 46, 255) : rgba(206, 206, 198, 255));
            }
        }
        // Root flare
        put_px(a, ox, oy, cx - 2, base_y, sw, sh, rgba(84, 80, 72, 255));
        put_px(a, ox, oy, cx + 1, base_y, sw, sh, rgba(64, 62, 56, 255));

        float sc = (variant == 0) ? 1.0f : 1.12f;
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx - 3.2f * sc + lean, (float)base_y - 12.5f * sc, 4.4f * sc, 4.0f * sc, 82, 98, 58, 134, 126, 72, 4, true, sd + 1u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + 3.0f * sc + lean, (float)base_y - 11.5f * sc, 4.2f * sc, 4.2f * sc, 72, 88, 52, 122, 114, 64, 4, true, sd + 7u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + lean * 0.5f,      (float)base_y - 16.0f * sc, 4.8f * sc, 4.5f * sc, 94, 110, 64, 148, 138, 80, 3, true, sd + 13u);
        if (variant == 2) {
            draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + 4.5f, (float)base_y - 15.0f, 3.8f, 4.0f, 86, 102, 60, 142, 132, 76, 4, true, sd + 19u);
        }
        // White bark & slender branches peeking through airy lower crown
        put_px(a, ox, oy, cx - 1 + lean, base_y - 11, sw, sh, rgba(218, 218, 210, 255));
        put_px(a, ox, oy, cx - 1 + lean, base_y - 13, sw, sh, rgba(42, 44, 44, 255));
        put_px(a, ox, oy, cx - 3 + lean, base_y - 12, sw, sh, rgba(196, 196, 188, 255));
        put_px(a, ox, oy, cx + 2 + lean, base_y - 12, sw, sh, rgba(180, 182, 174, 255));
    } else if (kind == 1) {
        // PINE / SPRUCE (Smrk): reddish-brown trunk + 5 jagged swept coniferous bough tiers + sunlit tips
        int trunk_h = (variant == 2) ? 7 : 5;
        for (int y = base_y - trunk_h; y <= base_y; y++) {
            put_px(a, ox, oy, cx - 1, y, sw, sh, rgba(84, 58, 42, 255));
            put_px(a, ox, oy, cx,     y, sw, sh, rgba(64, 44, 32, 255));
            put_px(a, ox, oy, cx + 1, y, sw, sh, rgba(42, 30, 22, 255));
        }
        put_px(a, ox, oy, cx - 2, base_y, sw, sh, rgba(62, 44, 32, 255));
        int top_y = (variant == 0) ? 1 : ((variant == 1) ? 0 : 2);
        int bot_canopy = base_y - (variant == 2 ? 6 : 4);
        int span_h = bot_canopy - top_y;
        int max_w = (sw / 2) - 1;
        for (int y = top_y; y <= bot_canopy; y++) {
            int rel = y - top_y;
            int tier = rel / 4;
            int in_tier = rel % 4;
            int tier_w = (rel * max_w) / (span_h > 0 ? span_h : 1) + ((in_tier == 3) ? 2 : (in_tier == 2 ? 1 : 0));
            if (variant == 2 && tier >= 2) tier_w += 1;
            if (tier_w > max_w) tier_w = max_w;
            int x_shift = (variant == 2 && rel < span_h / 2) ? lean : 0;
            for (int dx = -tier_w; dx <= tier_w; dx++) {
                int px = cx + dx + x_shift;
                uint32_t h = hash2d(px, y, sd + 23u);
                if (abs(dx) == tier_w && (h & 1u) && in_tier < 2) continue;
                int shade = (dx < 0 ? 12 : -14) + ((in_tier == 0) ? -10 : (in_tier == 2 ? 8 : 0)) + ((int)(h % 9u) - 4);
                // Sunlit sage-spruce needles on upper-left outer bough tips, deep blue-green interior shadows
                uint32_t col = (dx < -tier_w / 2 && in_tier >= 1 && (h % 3u) == 0u)
                             ? shade_rgb(66, 90, 68, shade)
                             : shade_rgb(38, 58, 46, shade);
                put_px(a, ox, oy, px, y, sw, sh, col);
            }
        }
        // Dark brown branch underside hints between lower tiers
        if (variant == 2) {
            put_px(a, ox, oy, cx - 2, bot_canopy + 1, sw, sh, rgba(64, 46, 34, 255));
            put_px(a, ox, oy, cx + 2, bot_canopy + 1, sw, sh, rgba(46, 34, 26, 255));
        }
    } else if (kind == 2) {
        // OAK (Dub): thick gnarled buttressed trunk + spreading crooked limbs + 5-6 irregular russet-olive crown lobes
        for (int y = base_y - 10; y <= base_y; y++) {
            int tx = cx - 1 + ((y < base_y - 5) ? lean : 0);
            put_px(a, ox, oy, tx - 1, y, sw, sh, rgba(72, 58, 46, 255));
            put_px(a, ox, oy, tx,     y, sw, sh, rgba(90, 72, 56, 255));
            put_px(a, ox, oy, tx + 1, y, sw, sh, rgba(56, 44, 34, 255));
        }
        // Buttressed gnarled roots
        put_px(a, ox, oy, cx - 3, base_y, sw, sh, rgba(62, 50, 40, 255));
        put_px(a, ox, oy, cx + 2, base_y, sw, sh, rgba(44, 36, 28, 255));
        // Forking dark limbs under canopy
        put_px(a, ox, oy, cx - 3, base_y - 9, sw, sh, rgba(68, 54, 42, 255));
        put_px(a, ox, oy, cx - 4, base_y - 10, sw, sh, rgba(58, 46, 36, 255));
        put_px(a, ox, oy, cx + 2, base_y - 9, sw, sh, rgba(52, 42, 32, 255));
        put_px(a, ox, oy, cx + 3, base_y - 10, sw, sh, rgba(44, 34, 26, 255));

        float sc = (variant == 0) ? 1.0f : 1.12f;
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx - 4.4f * sc, (float)base_y - 12.0f * sc, 4.8f * sc, 3.8f * sc, 62, 76, 46, 102, 78, 48, 3, false, sd + 3u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + 4.4f * sc, (float)base_y - 11.5f * sc, 4.8f * sc, 3.8f * sc, 52, 66, 42, 88, 68, 42, 3, false, sd + 9u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + lean,      (float)base_y - 14.5f * sc, 5.4f * sc, 4.2f * sc, 68, 84, 50, 114, 88, 52, 4, false, sd + 17u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx - 2.2f * sc + lean, (float)base_y - 16.5f * sc, 4.2f * sc, 3.4f * sc, 78, 94, 56, 126, 98, 58, 4, false, sd + 29u);
        if (variant >= 1) {
            draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + 2.8f + lean, (float)base_y - 16.8f, 3.8f, 3.2f, 64, 80, 48, 106, 82, 48, 4, false, sd + 37u);
        }
        // Dark interior branch shadow peeking under main fork
        put_px(a, ox, oy, cx - 1, base_y - 10, sw, sh, rgba(64, 50, 38, 255));
        put_px(a, ox, oy, cx,     base_y - 10, sw, sh, rgba(46, 36, 28, 255));
    } else {
        // LINDEN (Lipa — urban avenue & park tree): iron base grate + neat straight dark trunk + layered sage-emerald dome
        for (int dx = -2; dx <= 2; dx++) {
            put_px(a, ox, oy, cx + dx, base_y + 1, sw, sh, rgba(58, 62, 66, 255)); /* wrought-iron tree grate */
        }
        for (int y = base_y - 11; y <= base_y; y++) {
            put_px(a, ox, oy, cx - 1, y, sw, sh, rgba(84, 74, 62, 255));
            put_px(a, ox, oy, cx,     y, sw, sh, rgba(62, 54, 46, 255));
            put_px(a, ox, oy, cx + 1, y, sw, sh, rgba(46, 40, 34, 255));
        }
        float sc = (variant == 0) ? 1.0f : 1.12f;
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx - 3.2f * sc, (float)base_y - 13.0f * sc, 4.4f * sc, 4.2f * sc, 66, 88, 60, 86, 108, 72, 4, false, sd + 5u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + 3.2f * sc, (float)base_y - 12.6f * sc, 4.2f * sc, 4.0f * sc, 56, 76, 52, 74, 94, 64, 4, false, sd + 11u);
        draw_tree_lobe(a, ox, oy, sw, sh, (float)cx + lean * 0.5f, (float)base_y - 16.2f * sc, 4.8f * sc, 4.4f * sc, 74, 98, 66, 98, 120, 78, 3, false, sd + 21u);
        if (variant == 1) {
            draw_tree_lobe(a, ox, oy, sw, sh, (float)cx, (float)base_y - 19.5f, 3.6f, 3.2f, 84, 108, 72, 110, 130, 84, 3, false, sd + 31u);
        }
    }
}

static void draw_tree_sprite(atlas_t* a, sprite_id_t id, int ox, int oy, int kind) {
    // Preserve exact 22x26 rects at y=178 while applying detailed multi-lobe tree overhaul
    draw_tree_detailed(a, id, ox, oy, 22, 26, kind, 0);
}

static void draw_stump_and_props(atlas_t* a, int ox_stump, int oy) {
    // 1. Splintered tree stump + fallen log (18x12)
    register_rect(a, SPR_TREE_STUMP, ox_stump, oy, 18, 12, 9.0f, 9.0f);
    for (int y = 4; y <= 9; y++) {
        put_px(a, ox_stump, oy, 7, y, 18, 12, rgba(74, 60, 46, 255));
        put_px(a, ox_stump, oy, 8, y, 18, 12, rgba(96, 78, 58, 255));
        put_px(a, ox_stump, oy, 9, y, 18, 12, rgba(58, 46, 36, 255));
    }
    put_px(a, ox_stump, oy, 7, 3, 18, 12, rgba(168, 146, 114, 255)); /* splintered pale core */
    put_px(a, ox_stump, oy, 8, 4, 18, 12, rgba(154, 132, 102, 255));
    for (int x = 10; x <= 15; x++) {
        put_px(a, ox_stump, oy, x, 8 + (x - 10) / 3, 18, 12, rgba(64, 52, 40, 255));
        put_px(a, ox_stump, oy, x, 9 + (x - 10) / 3, 18, 12, rgba(44, 36, 28, 255));
    }

    // 2. Wooden suburban fence (24x14)
    int ox = ox_stump + 20;
    register_rect(a, SPR_PROP_FENCE, ox, oy, 24, 14, 12.0f, 10.0f);
    for (int i = 0; i < 4; i++) {
        int px = 4 + i * 5;
        int py = 4 + i;
        for (int k = 0; k < 6; k++) put_px(a, ox, oy, px, py + k, 24, 14, rgba(94, 78, 58, 255));
    }
    for (int x = 4; x <= 19; x++) {
        int y = 5 + (x - 4) / 5;
        put_px(a, ox, oy, x, y, 24, 14, rgba(112, 94, 70, 255));
        put_px(a, ox, oy, x, y + 3, 24, 14, rgba(84, 70, 52, 255));
    }

    // 3. Weathered brick/plaster stone garden wall (24x14)
    ox += 26;
    register_rect(a, SPR_PROP_WALL, ox, oy, 24, 14, 12.0f, 10.0f);
    for (int x = 3; x <= 20; x++) {
        int y0 = 3 + (x - 3) / 4;
        put_px(a, ox, oy, x, y0, 24, 14, rgba(132, 126, 118, 255));
        for (int k = 1; k <= 5; k++) {
            uint32_t h = hash2d(x, y0 + k, 501u);
            put_px(a, ox, oy, x, y0 + k, 24, 14, ((h & 3u) == 0u) ? rgba(116, 76, 62, 255) : rgba(98, 92, 86, 255));
        }
    }

    // 4. Ruined breached wall (24x14)
    ox += 26;
    register_rect(a, SPR_PROP_WALL_RUINED, ox, oy, 24, 14, 12.0f, 10.0f);
    for (int x = 3; x <= 20; x++) {
        if (x >= 9 && x <= 14) {
            if ((x & 1) == 0) put_px(a, ox, oy, x, 9, 24, 14, rgba(112, 72, 58, 255));
            continue;
        }
        int y0 = 5 + (x - 3) / 4;
        for (int k = 0; k <= 3; k++) put_px(a, ox, oy, x, y0 + k, 24, 14, rgba(84, 78, 74, 255));
    }

    // 5. Twisted Stalingrad scrap metal heaps (24x14 x 2)
    for (int v = 0; v < 2; v++) {
        ox += 26;
        sprite_id_t sid = (v == 0) ? SPR_PROP_SCRAP0 : SPR_PROP_SCRAP1;
        register_rect(a, sid, ox, oy, 24, 14, 12.0f, 10.0f);
        // Dark blackened armor plates & twisted steel I-beam girders
        for (int k = 0; k < 10; k++) {
            int gx = 5 + k + v * 2;
            int gy = 9 - (k / 2);
            put_px(a, ox, oy, gx, gy, 24, 14, rgba(92, 98, 104, 255));
            put_px(a, ox, oy, gx, gy + 1, 24, 14, rgba(46, 48, 52, 255));
        }
        for (int k = 0; k < 8; k++) {
            int bx = 6 + k * 2 - v;
            int by = 6 + (k % 3);
            uint32_t c = (k & 1) ? rgba(112, 68, 48, 255) : rgba(68, 72, 78, 255); /* rusted iron + steel */
            put_px(a, ox, oy, bx, by, 24, 14, c);
            put_px(a, ox, oy, bx + 1, by, 24, 14, rgba(40, 42, 44, 255));
        }
        put_px(a, ox, oy, 11 + v, 5, 24, 14, rgba(164, 170, 176, 255)); /* metallic glint */
    }
}

static void draw_m3a_icons(atlas_t* a, int ox, int oy) {
    // SPR_ICON_HEAL (3x3 bright green cross)
    register_rect(a, SPR_ICON_HEAL, ox, oy, 3, 3, 1.5f, 1.5f);
    uint32_t g = rgba(108, 244, 142, 255);
    put_px(a, ox, oy, 1, 0, 3, 3, g);
    put_px(a, ox, oy, 0, 1, 3, 3, g);
    put_px(a, ox, oy, 1, 1, 3, 3, rgba(235, 255, 238, 255));
    put_px(a, ox, oy, 2, 1, 3, 3, g);
    put_px(a, ox, oy, 1, 2, 3, 3, g);

    // SPR_ICON_GARRISON (5x5 tiny shield/house badge)
    int gx = ox + 6;
    register_rect(a, SPR_ICON_GARRISON, gx, oy, 5, 5, 2.5f, 2.5f);
    uint32_t w = rgba(236, 238, 240, 255);
    uint32_t d = rgba(36, 40, 44, 255);
    for (int y = 0; y < 5; y++) for (int x = 0; x < 5; x++) put_px(a, gx, oy, x, y, 5, 5, d);
    put_px(a, gx, oy, 2, 1, 5, 5, w);
    put_px(a, gx, oy, 1, 2, 5, 5, w); put_px(a, gx, oy, 2, 2, 5, 5, w); put_px(a, gx, oy, 3, 2, 5, 5, w);
    put_px(a, gx, oy, 1, 3, 5, 5, w); put_px(a, gx, oy, 3, 3, 5, 5, w);

    // SPR_ICON_COLD (3x3 pale cyan frost snowflake pip)
    int cx = ox + 14;
    register_rect(a, SPR_ICON_COLD, cx, oy, 3, 3, 1.5f, 1.5f);
    uint32_t ic = rgba(145, 218, 248, 255);
    put_px(a, cx, oy, 1, 0, 3, 3, ic);
    put_px(a, cx, oy, 0, 1, 3, 3, ic);
    put_px(a, cx, oy, 1, 1, 3, 3, rgba(236, 248, 255, 255));
    put_px(a, cx, oy, 2, 1, 3, 3, ic);
    put_px(a, cx, oy, 1, 2, 3, 3, ic);
}

static void draw_specialist_infantry(atlas_t* a, sprite_id_t id, int ox, int oy, int dir, int pose, int role) {
    // role: 0=MG (7x8), 1=SNIPER (6x8), 2=MEDIC (6x8)
    int sw = (role == 0) ? 7 : 6;
    int sh = 8;
    register_rect(a, id, ox, oy, sw, sh, (float)sw * 0.5f, 7.0f);

    static const int8_t k_dx[8] = {  1,  1,  0, -1, -1, -1,  0,  1 };
    static const int8_t k_dy[8] = {  0,  1,  1,  1,  0, -1, -1, -1 };
    int dx = k_dx[dir & 7];
    int dy = k_dy[dir & 7];

    uint32_t helmet = (role == 2) ? rgba(242, 244, 244, 255)
                    : ((role == 1) ? rgba(114, 126, 98, 255) : rgba(176, 178, 172, 255));
    uint32_t helmet_d = (role == 2) ? rgba(206, 48, 48, 255) /* red cross pip on white helmet! */
                      : rgba(96, 104, 92, 255);
    uint32_t face = rgba(224, 188, 152, 255);
    uint32_t torso_lit = (role == 1) ? rgba(196, 206, 184, 255) : rgba(236, 236, 236, 255);
    uint32_t torso_shd = (role == 1) ? rgba(142, 152, 134, 255) : rgba(176, 176, 176, 255);
    uint32_t legs = rgba(78, 80, 76, 255);
    uint32_t boot = rgba(38, 36, 34, 255);
    uint32_t gun = (role == 0) ? rgba(28, 32, 36, 255) : rgba(42, 46, 48, 255);
    uint32_t ammo_col = (role == 2) ? rgba(240, 244, 244, 255) : rgba(146, 124, 62, 255);

    if (pose == 2) {
        int hx = (dx < 0) ? 1 : ((dx > 0) ? 4 : 2);
        put_px(a, ox, oy, hx, 4, sw, sh, helmet);
        put_px(a, ox, oy, hx, 5, sw, sh, (role == 2) ? helmet_d : ((dy >= 0) ? face : helmet_d));
        put_px(a, ox, oy, 2, 5, sw, sh, torso_lit);
        put_px(a, ox, oy, 3, 5, sw, sh, torso_shd);
        put_px(a, ox, oy, (dx < 0) ? 4 : 1, 6, sw, sh, legs);
        put_px(a, ox, oy, (dx < 0) ? 5 : 0, 6, sw, sh, boot);
        if (role != 2) {
            put_px(a, ox, oy, hx + dx, 5, sw, sh, gun);
            put_px(a, ox, oy, hx + dx * 2, 5, sw, sh, gun);
        }
        return;
    }

    int cx = (role == 0) ? 3 : 2;
    put_px(a, ox, oy, cx, 0, sw, sh, helmet);
    put_px(a, ox, oy, cx + 1, 0, sw, sh, helmet_d);
    put_px(a, ox, oy, cx, 1, sw, sh, (dy >= 0) ? face : helmet);
    put_px(a, ox, oy, cx + 1, 1, sw, sh, (dy >= 0) ? face : helmet_d);

    put_px(a, ox, oy, cx, 2, sw, sh, torso_lit);
    put_px(a, ox, oy, cx + 1, 2, sw, sh, torso_shd);
    put_px(a, ox, oy, cx, 3, sw, sh, (role == 2) ? ammo_col : torso_lit);
    put_px(a, ox, oy, cx + 1, 3, sw, sh, torso_shd);
    put_px(a, ox, oy, cx, 4, sw, sh, torso_shd);
    put_px(a, ox, oy, cx + 1, 4, sw, sh, torso_shd);

    int l_off = (pose == 0) ? 0 : 1;
    int r_off = (pose == 0) ? 1 : 0;
    put_px(a, ox, oy, cx - l_off, 5, sw, sh, legs);
    put_px(a, ox, oy, cx - l_off, 6, sw, sh, boot);
    put_px(a, ox, oy, cx + 1 + r_off, 5, sw, sh, legs);
    put_px(a, ox, oy, cx + 1 + r_off, 6, sw, sh, boot);

    if (role == 0) {
        // Heavy MG: thick 2px barrel + tripod leg + brass ammo belt box
        put_px(a, ox, oy, cx - 1, 3, sw, sh, ammo_col);
        int gx = cx + (dx >= 0 ? 1 : -1);
        put_px(a, ox, oy, gx, 3, sw, sh, gun);
        put_px(a, ox, oy, gx + dx, 3 + dy, sw, sh, gun);
        put_px(a, ox, oy, gx + dx * 2, 3 + dy, sw, sh, gun);
        put_px(a, ox, oy, gx + dx, 4 + dy, sw, sh, gun);
    } else if (role == 1) {
        // Sniper: camo cape back + extra-long scoped barrel
        put_px(a, ox, oy, cx - dx, 2, sw, sh, rgba(114, 126, 98, 255));
        int gx = cx + (dx >= 0 ? 1 : 0);
        put_px(a, ox, oy, gx, 3, sw, sh, gun);
        put_px(a, ox, oy, gx + dx, 3 + dy, sw, sh, gun);
        put_px(a, ox, oy, gx + dx * 2, 3 + dy, sw, sh, gun);
        put_px(a, ox, oy, gx + dx * 3, 3 + dy, sw, sh, gun);
    } else {
        // Medic: white medpack satchel with red cross pixel
        put_px(a, ox, oy, cx - 1, 3, sw, sh, ammo_col);
        put_px(a, ox, oy, cx - 1, 4, sw, sh, rgba(212, 46, 46, 255));
    }
}

static void draw_arty_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    float angle = ((float)dir / 16.0f) * TWO_PI_F;
    const vox_box_t boxes[5] = {
        /* tracks */
        { -5.2f, 5.2f, -3.8f, -2.2f, 0.0f, 1.8f, rgba(66, 68, 66, 255), rgba(50, 52, 50, 255), rgba(34, 36, 36, 255) },
        { -5.2f, 5.2f,  2.2f,  3.8f, 0.0f, 1.8f, rgba(66, 68, 66, 255), rgba(50, 52, 50, 255), rgba(34, 36, 36, 255) },
        /* lower armored chassis */
        { -5.0f, 4.8f, -2.5f,  2.5f, 0.6f, 2.6f, rgba(206, 206, 202, 255), rgba(164, 164, 160, 255), rgba(118, 120, 118, 255) },
        /* rear open-top howitzer gun shield / breech casemate */
        { -4.6f, 0.4f, -2.2f,  2.2f, 2.5f, 4.4f, rgba(226, 226, 222, 255), rgba(182, 182, 178, 255), rgba(132, 134, 132, 255) },
        /* long elevated artillery barrel */
        {  0.2f, 8.8f, -0.55f, 0.55f, 4.0f, 5.4f, rgba(96, 98, 96, 255), rgba(74, 76, 76, 255), rgba(50, 52, 54, 255) },
    };
    render_vehicle_voxel(a, id, ox, oy, 20, 16, angle, boxes, 5);
}

// Detailed dimetric isometric building renderer with 3 progressive Stalingrad damage stages (0=OK, 1=DMG, 2=SHELL)
static void draw_iso_building(
    atlas_t* a, sprite_id_t id, int ox, int oy, int sw, int sh,
    int bkind, int variant, int stage)
{
    // Pivot aligns bottom isometric footprint corner/center cleanly to tile center
    int cx = sw / 2;
    int base_y = sh - 4;
    int half_w = (bkind == 4) ? 24 : ((bkind == 1) ? 11 : 13); /* half isometric horizontal span */
    int half_h = half_w / 2;
    int wall_h = 16;
    if (bkind == 0) wall_h = 18;      /* tall 3-story Vinohrady apartment block */
    else if (bkind == 1) wall_h = 8;  /* rural cottage */
    else if (bkind == 2) wall_h = 7;  /* low concrete pillbox bunker */
    else if (bkind == 3) wall_h = 11; /* field canteen */
    else if (bkind == 4) wall_h = 15; /* 2x2 warehouse */

    register_rect(a, id, ox, oy, sw, sh, (float)cx, (float)(base_y - half_h));

    // Somber Central-European facade & roof palettes
    uint8_t wr = 148, wg = 132, wb = 104; /* Vinohrady weathered ochre */
    uint8_t rr = 64, rg = 66, rb = 72;    /* dark slate mansard roof */
    if (bkind == 0) {
        if (variant == 1) { wr = 138; wg = 98; wb = 86; rr = 58; rg = 70; rb = 68; }      /* dusty terracotta + oxidized roof */
        else if (variant == 2) { wr = 132; wg = 136; wb = 132; rr = 54; rg = 56; rb = 60; } /* cold Prague stone-grey */
        else if (variant == 3) { wr = 146; wg = 152; wb = 134; rr = 58; rg = 82; rb = 76; } /* Art Nouveau sage-cream + verdigris */
    } else if (bkind == 1) {
        wr = 134; wg = 128; wb = 114; rr = 96; rg = 66; rb = 54; /* weathered suburban cottage */
    } else if (bkind == 2) {
        wr = 108; wg = 112; wb = 108; rr = 86; rg = 90; rb = 88; /* reinforced damp concrete bunker */
    } else if (bkind == 3) {
        wr = 126; wg = 110; wb = 88; rr = 78; rg = 58; rb = 48;  /* warm timber/plaster field canteen */
    } else {
        wr = 102; wg = 104; wb = 106; rr = 74; rg = 78; rb = 82; /* industrial corrugated warehouse */
    }

    // 1. Draw left (lit) and right (shaded) isometric walls
    for (int dx = -half_w; dx <= half_w; dx++) {
        int px = cx + dx;
        int adx = abs(dx);
        int bot_y = base_y - (adx / 2);
        int local_h = wall_h;

        if (stage == 2) {
            // Stage 2 SHELL (Stalingrad jagged gutted brick walls — roof gone!)
            uint32_t jh = hash2d(dx + 31, variant * 17 + bkind, 701u);
            int drop = 3 + (int)(jh % (uint32_t)(wall_h / 2 + 2));
            if (adx < half_w / 2) drop += 2;
            local_h = wall_h - drop;
            if (local_h < 3) local_h = 3;
        }

        int top_y = bot_y - local_h;
        bool is_left = (dx <= 0);
        int shade_base = is_left ? 0 : -28;
        if (stage == 2) shade_base -= 16; /* fire-blackened soot on shell */

        for (int py = top_y; py <= bot_y; py++) {
            uint32_t h = hash2d(px, py, (uint32_t)(bkind * 97 + variant * 13 + stage * 7));
            int n = ((int)(h % 9u)) - 4;
            uint32_t col = shade_rgb(wr, wg, wb, shade_base + n);

            // Exposed jagged red brick along broken SHELL upper edges & DMG cracks
            if (stage == 2 && py <= top_y + 2) {
                col = shade_rgb(122, 66, 52, n + shade_base / 2);
            } else if (stage >= 1 && ((px + py * 2) % 11 == 0) && (h & 3u) == 0u) {
                col = rgba(36, 34, 34, 255); /* blast crack */
            }

            // Stone horizontal stringcourse cornices, rusticated plinth & rainwater downspout
            int h_from_bot = bot_y - py;
            if (bkind == 0) {
                if (h_from_bot <= 4) {
                    /* Rusticated stone ground floor plinth with horizontal ashlar grooves */
                    col = shade_rgb(wr, wg, wb, shade_base - 14 + ((h_from_bot & 1) ? 6 : -6) + n);
                }
                if (h_from_bot == 5 || h_from_bot == 11 || h_from_bot == wall_h - 1) {
                    col = shade_rgb(wr, wg, wb, shade_base + 20);
                } else if (h_from_bot == wall_h - 2) {
                    col = shade_rgb(wr, wg, wb, shade_base - 16); /* under-eave shadow */
                }
                if (adx == half_w - 1) {
                    col = shade_rgb(76, 80, 84, shade_base / 2); /* vertical metal downspout */
                }
            }

            // Windows, stone sills/lintels, shopfront awnings, wrought-iron balconies & battle soot
            if (bkind == 0) {
                bool win_col = (adx >= 2 && adx <= half_w - 2) && (((adx - 2) % 4) < 2);
                bool win_row = (h_from_bot == 2 || h_from_bot == 3 ||
                                h_from_bot == 7 || h_from_bot == 8 ||
                                h_from_bot == 13 || h_from_bot == 14);
                bool sill_row = (h_from_bot == 6 || h_from_bot == 12);
                bool lintel_row = (h_from_bot == 9 || h_from_bot == 15);
                // Ground-floor arched entry / striped shopfront awning on left-front facade
                if (is_left && adx >= 5 && adx <= 9 && h_from_bot <= 4 && py > top_y + 1) {
                    if (h_from_bot == 4) {
                        /* Striped shopfront awning (crimson/cream or olive/cream) */
                        bool stripe = ((adx & 1) == 0);
                        col = (variant == 1 || variant == 3)
                            ? (stripe ? rgba(132, 62, 56, 255) : rgba(204, 194, 174, 255))
                            : (stripe ? rgba(62, 88, 72, 255) : rgba(196, 190, 172, 255));
                    } else if (adx == 7 && h_from_bot <= 3) {
                        col = rgba(30, 28, 26, 255); /* arched doorway recess */
                    } else {
                        col = (stage >= 1) ? rgba(24, 24, 26, 255) : rgba(54, 62, 68, 255);
                    }
                } else if (win_row && win_col && py > top_y + 1) {
                    if (stage == 2 && h_from_bot <= 3 && (h & 3u) == 0u) {
                        col = rgba(224, 102, 34, 255); /* Stalingrad glowing embers */
                    } else if (stage >= 1) {
                        col = rgba(22, 22, 24, 255); /* blown-out black window cavity */
                    } else if (h_from_bot == 7 && ((adx - 2) % 4) == 0 && (variant == 0 || variant == 3) && is_left) {
                        col = rgba(206, 166, 94, 255); /* occasional dim warm curtained window */
                    } else {
                        bool pane_hi = (((adx - 2) % 4) == 0 && (h_from_bot == 3 || h_from_bot == 8 || h_from_bot == 14));
                        col = is_left ? (pane_hi ? rgba(64, 76, 86, 255) : rgba(40, 48, 56, 255))
                                      : rgba(28, 34, 40, 255);
                    }
                } else if (sill_row && win_col && py > top_y + 1) {
                    col = shade_rgb(wr, wg, wb, shade_base + 24); /* pale stone windowsill */
                } else if (lintel_row && win_col && py > top_y + 1) {
                    col = (stage >= 1) ? rgba(32, 30, 30, 255) : shade_rgb(wr, wg, wb, shade_base - 18); /* lintel / soot plume */
                } else if (stage == 0 && h_from_bot == 6 && adx >= 4 && adx <= 8 && (variant == 2 || variant == 3)) {
                    col = rgba(40, 44, 48, 255); /* wrought-iron 2nd floor balcony rail */
                }
            } else if (bkind == 2) {
                // Concrete bunker horizontal dark firing embrasure + sandbag apron at base
                if (h_from_bot == 4 && adx >= 2 && adx <= half_w - 3) {
                    col = rgba(20, 22, 24, 255);
                } else if (h_from_bot <= 1) {
                    col = shade_rgb(114, 102, 78, shade_base / 2 + n); /* sandbags */
                }
            } else if (bkind == 3) {
                // Field Canteen: warm glowing amber windows in OK/DMG, dead charcoal in SHELL!
                bool win = (h_from_bot >= 3 && h_from_bot <= 6) && (adx >= 3 && adx <= half_w - 3) && (((adx - 3) % 4) < 2);
                if (win && py > top_y + 1) {
                    col = (stage < 2) ? rgba(244, 186, 86, 255) : rgba(24, 22, 22, 255);
                }
            } else {
                // Cottage / Warehouse windows
                bool win = (h_from_bot >= 3 && h_from_bot <= 5) && (adx >= 3 && adx <= half_w - 3) && (((adx - 3) % 5) < 2);
                if (win && py > top_y + 1) {
                    col = (stage == 2 && (h & 7u) == 0u) ? rgba(214, 92, 32, 255) : rgba(32, 36, 40, 255);
                }
            }

            put_px(a, ox, oy, px, py, sw, sh, col);
        }
    }

    // 2. Roof (for Stage 0 OK and Stage 1 DMG) OR hollow blackened interior (Stage 2 SHELL)
    int roof_base = base_y - wall_h;
    if (stage < 2) {
        int roof_peak = (bkind == 2) ? 2 : ((bkind == 0) ? 7 : ((bkind == 4) ? 7 : 5));
        for (int dy = -half_h; dy <= half_h; dy++) {
            int max_x = half_w - abs(dy) * 2;
            for (int dx = -max_x; dx <= max_x; dx++) {
                int px = cx + dx;
                int dist_edge = max_x - abs(dx);
                int lift = (bkind == 2) ? 1 : ((dist_edge * roof_peak) / (half_w > 0 ? half_w : 1));
                if (bkind == 0 && lift > roof_peak - 2) lift = roof_peak - 2; /* flat-topped Vinohrady mansard! */
                int py = roof_base - half_h + dy - lift;

                uint32_t h = hash2d(px, py, (uint32_t)(bkind * 53 + variant * 19));
                int n = ((int)(h % 9u)) - 4;
                // Stage 1 DMG: jagged shell hole in roof showing dark rafters
                if (stage == 1 && dx >= -3 && dx <= 4 && dy >= -2 && dy <= 2 && (h % 3u) != 0u) {
                    put_px(a, ox, oy, px, py, sw, sh, ((dx + dy) & 1) ? rgba(28, 24, 22, 255) : rgba(72, 54, 40, 255));
                    continue;
                }
                int rsh = (dx < 0 ? 8 : -10) + n;
                // Tile-course / slate ribbing on roofs + corrugated warehouse seams
                if (bkind == 0 && ((dy & 1) == 0)) rsh -= 6;
                if (bkind == 4 && ((dx + dy) & 3) == 0) rsh -= 12;
                put_px(a, ox, oy, px, py, sw, sh, shade_rgb(rr, rg, rb, rsh));
            }
        }
        // Mansard roof dormer windows on Vinohrady townhouses
        if (bkind == 0 && stage == 0) {
            int dy_d = roof_base - half_h - 1;
            for (int side = -1; side <= 1; side += 2) {
                int dx_d = cx + side * 5;
                put_px(a, ox, oy, dx_d,     dy_d - 1, sw, sh, shade_rgb(wr, wg, wb, side < 0 ? 10 : -14));
                put_px(a, ox, oy, dx_d + 1, dy_d - 1, sw, sh, shade_rgb(wr, wg, wb, side < 0 ? 6 : -18));
                put_px(a, ox, oy, dx_d,     dy_d,     sw, sh, rgba(38, 46, 54, 255));
                put_px(a, ox, oy, dx_d + 1, dy_d,     sw, sh, rgba(28, 34, 42, 255));
            }
        }
        // Brick chimney + terracotta chimney pot on Vinohrady house & Canteen
        if (bkind == 0 || bkind == 3) {
            int chx = cx + (variant == 1 ? -4 : 3);
            int chy = roof_base - half_h - 6;
            for (int y = chy; y <= chy + 4; y++) {
                put_px(a, ox, oy, chx, y, sw, sh, rgba(112, 68, 56, 255));
                put_px(a, ox, oy, chx + 1, y, sw, sh, rgba(84, 52, 44, 255));
            }
            put_px(a, ox, oy, chx, chy - 1, sw, sh, rgba(148, 92, 72, 255)); /* terracotta pot */
        }
    } else {
        // Stage 2 SHELL: dark burnt interior floor + glowing ember pit visible inside jagged walls!
        for (int dy = -half_h + 1; dy <= half_h - 1; dy++) {
            int max_x = half_w - 2 - abs(dy) * 2;
            for (int dx = -max_x; dx <= max_x; dx++) {
                int px = cx + dx;
                int py = base_y - half_h + dy - 3;
                uint32_t h = hash2d(px, py, 787u);
                uint32_t c = ((h % 13u) == 0u) ? rgba(218, 92, 28, 255) : rgba(34, 30, 28, 255);
                put_px(a, ox, oy, px, py, sw, sh, c);
            }
        }
    }

    // 3. Crisp 1px dark silhouette edge around building
    for (int y = 1; y < sh - 1; y++) {
        for (int x = 1; x < sw - 1; x++) {
            if ((get_px(a, ox, oy, x, y, sw, sh) >> 24) == 0u) continue;
            bool edge = (get_px(a, ox, oy, x - 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x + 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x, y - 1, sw, sh) >> 24) == 0u;
            if (edge) put_px(a, ox, oy, x, y, sw, sh, rgba(28, 28, 30, 255));
        }
    }
}

// Milestone 3A+: shaded 16x14 left (SW) / right (SE) cliff & riverbank embankment wall sprites
static void draw_cliff_wall(atlas_t* a, sprite_id_t id, int ox, int oy, bool is_right, bool is_stone) {
    const int sw = 16, sh = 14;
    register_rect(a, id, ox, oy, sw, sh, is_right ? 0.0f : 16.0f, 0.0f);
    int side_shade = is_right ? -34 : 8;

    for (int x = 0; x < sw; x++) {
        int top_y = is_right ? (7 - (x >> 1)) : (x >> 1);
        for (int dy = 0; dy <= 6; dy++) {
            int y = top_y + dy;
            if (y < 0 || y >= sh) continue;
            uint32_t h = hash2d(x + (is_right ? 31 : 7), dy + (is_stone ? 53 : 11), 919u);
            int n = ((int)(h % 9u)) - 4;
            uint32_t col;
            if (is_stone) {
                if (dy == 0) {
                    // Coping stone lip along river embankment / cliff edge
                    col = shade_rgb(138, 142, 146, side_shade / 2 + n);
                } else {
                    int mortar = (dy == 3 || ((x + (dy > 3 ? 3 : 0)) % 6 == 0)) ? -26 : 0;
                    int bot = (dy == 6) ? -22 : 0;
                    col = shade_rgb(104, 108, 114, side_shade + mortar + bot + n);
                }
            } else {
                if (dy == 0) {
                    // Overhanging mossy turf lip
                    col = shade_rgb(76, 92, 58, side_shade / 2 + n);
                } else if (dy == 1) {
                    // Sub-turf dark loam
                    col = shade_rgb(82, 68, 52, side_shade + n);
                } else {
                    // Stratified clay / hillside earth with darkened base shadow
                    int strata = (dy == 4) ? -12 : 0;
                    int bot = (dy == 6) ? -24 : 0;
                    col = shade_rgb(104, 88, 68, side_shade + strata + bot + n);
                }
            }
            put_px(a, ox, oy, x, y, sw, sh, col);
        }
    }
}

// Milestone 3A++: anti-copy-paste terrain tile variants, rock outcrops, connected trenches, props & 4 new 3-stage buildings
static void draw_m3app_flat_variant(atlas_t* a, sprite_id_t id, int ox, int oy, int mode, uint32_t salt) {
    register_rect(a, id, ox, oy, 32, 16, 16.0f, 8.0f);
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 32; x++) {
            if (!in_diamond_32x16(x, y)) continue;
            uint32_t h = hash2d(x, y, salt);
            int d = ((int)(h % 13u)) - 6;
            bool edge = on_diamond_edge(x, y);
            uint32_t col = shade_rgb(74, 88, 58, d);

            switch (mode) {
                case 0: // GRASS2: muted meadow with dry ochre grass tufts & wild moss
                    if ((h % 11u) == 0u) col = shade_rgb(104, 100, 62, d);
                    else if ((h % 17u) == 0u) col = shade_rgb(58, 74, 48, d);
                    else col = shade_rgb(72, 86, 56, d + (edge ? -5 : 0));
                    break;
                case 1: // GRASS3: trodden autumn pasture with pale loam specks
                    if ((h % 13u) == 0u) col = shade_rgb(92, 82, 62, d);
                    else if ((h % 9u) == 0u) col = shade_rgb(84, 96, 62, d);
                    else col = shade_rgb(68, 82, 54, d + (edge ? -6 : 0));
                    break;
                case 2: { // MUD1: dark waterlogged puddle-strewn rutted mud
                    int dx = x - 15, dy = (y - 8) * 2;
                    if (dx * dx + dy * dy <= 28) {
                        col = shade_rgb(54, 62, 66, d / 2 + (((x + y) & 3) == 0 ? 10 : 0)); /* murky rain puddle */
                    } else {
                        col = shade_rgb(62, 50, 38, d + (edge ? -5 : 0));
                    }
                    break;
                }
                case 3: // MUD2: wheel-rutted ochre clay with pebbles
                    if (((x - 2 * y) & 7) == 0 || ((x - 2 * y) & 7) == 1) {
                        col = shade_rgb(50, 40, 30, d); /* dark wagon rut */
                    } else if ((h % 15u) == 0u) {
                        col = shade_rgb(96, 92, 86, d); /* muddy cobble */
                    } else {
                        col = shade_rgb(72, 58, 44, d + (edge ? -5 : 0));
                    }
                    break;
                case 4: // SAND1: wet pebbled river gravel bank
                    if ((h % 7u) == 0u) col = shade_rgb(96, 94, 88, d);
                    else if ((h % 9u) == 0u) col = shade_rgb(138, 128, 104, d);
                    else col = shade_rgb(116, 108, 88, d + (edge ? -6 : 0));
                    break;
                case 5: { // SAND2: pale drifted silt with subtle diagonal ripples
                    int rip = ((x + 2 * y) & 3) == 0 ? 8 : -4;
                    col = shade_rgb(132, 122, 98, d / 2 + rip + (edge ? -6 : 0));
                    break;
                }
                case 6: { // ROAD2: classic Central-European Prague granite cobblestone setts!
                    int sx = (x + y * 2) & 3;
                    int sy = (x - y * 2) & 3;
                    bool seam = (sx == 0 || sy == 0);
                    col = seam ? shade_rgb(54, 56, 60, d / 2) : shade_rgb(92, 94, 98, d + (edge ? -8 : 0));
                    break;
                }
                case 7: // ROAD3: worn tarmac with dark frost cracks & muddy shoulder verge
                    if (edge) col = shade_rgb(68, 60, 48, d);
                    else if (((x * 3 - y * 2) & 15) == 0 && (h & 1u)) col = rgba(46, 48, 50, 255);
                    else col = shade_rgb(80, 82, 84, d);
                    break;
                case 8: // FOREST_FLOOR1: dark spruce needle carpet & deep moss
                    if ((h % 7u) == 0u) col = shade_rgb(66, 54, 38, d);
                    else if ((h % 11u) == 0u) col = shade_rgb(44, 62, 42, d);
                    else col = shade_rgb(48, 56, 40, d + (edge ? -5 : 0));
                    break;
                case 9: // FOREST_FLOOR2: scattered yellow-gold birch leaves & twigs
                    if ((h % 8u) == 0u) col = shade_rgb(118, 102, 54, d);
                    else if ((h % 13u) == 0u) col = shade_rgb(104, 72, 46, d);
                    else col = shade_rgb(56, 64, 46, d + (edge ? -5 : 0));
                    break;
                case 10: // RUBBLE1: shattered grey concrete chunks & dust
                    if ((h % 6u) == 0u) col = shade_rgb(110, 108, 104, d);
                    else if ((h % 9u) == 0u) col = shade_rgb(48, 46, 44, d);
                    else col = shade_rgb(76, 74, 72, d + (edge ? -5 : 0));
                    break;
                case 11: // RUBBLE2: collapsed red Vinohrady brick & slate tiles
                    if ((h % 5u) == 0u) col = shade_rgb(126, 68, 54, d);
                    else if ((h % 8u) == 0u) col = shade_rgb(54, 58, 64, d);
                    else col = shade_rgb(82, 74, 68, d + (edge ? -5 : 0));
                    break;
                case 12: { // WATER1: deeper swirling river current
                    int wave = ((x - 2 * y) & 7) == 0 ? 12 : (((x + y) & 7) == 0 ? -8 : 0);
                    col = shade_rgb(38, 58, 80, d / 2 + wave);
                    break;
                }
                default: { // ICE1: snow-drifted ridged river ice
                    int snow = ((h % 5u) == 0u) ? 24 : 0;
                    int seam = (((x - 3 * y) & 15) == 0) ? -18 : 0;
                    col = shade_rgb(164, 182, 198, d / 2 + snow + seam);
                    break;
                }
            }
            put_px(a, ox, oy, x, y, 32, 16, col);
        }
    }
}

static void draw_rock_variant(atlas_t* a, sprite_id_t id, int ox, int oy, int variant) {
    // 32x24 varied organic rocky outcrops (pivot 16, 16 matching SPR_TILE_ROCK)
    register_rect(a, id, ox, oy, 32, 24, 16.0f, 16.0f);
    for (int y = 0; y < 24; y++) {
        for (int x = 0; x < 32; x++) {
            uint32_t h = hash2d(x, y, (uint32_t)(937u + variant * 41u));
            float jag = ((float)(h & 15u) / 15.0f) * 0.14f;
            bool solid = false;
            bool top_lit = false;
            bool left_lit = false;
            bool mossy = false;

            if (variant == 1) {
                // Variant 1: wide stepped mossy limestone outcrop (lower, broader silhouette)
                float d1 = fabsf((float)x - 14.5f) / 13.0f + fabsf((float)y - 15.5f) / 6.8f;
                float d2 = fabsf((float)x - 18.0f) / 9.0f + fabsf((float)y - 11.5f) / 5.2f;
                solid = (y >= 7) && (d1 + jag <= 1.02f || d2 + jag <= 0.96f);
                top_lit = (y <= 11);
                left_lit = (x < 17);
                mossy = (y >= 8 && y <= 12 && (h % 5u) == 0u);
            } else if (variant == 2) {
                // Variant 2: twin split granite boulders with dark shadow cleft between them
                float b1 = ((float)x - 10.5f) * ((float)x - 10.5f) / 64.0f + ((float)y - 13.5f) * ((float)y - 13.5f) / 42.0f;
                float b2 = ((float)x - 21.0f) * ((float)x - 21.0f) / 52.0f + ((float)y - 14.5f) * ((float)y - 14.5f) / 36.0f;
                solid = (y >= 6) && (b1 + jag <= 0.95f || b2 + jag <= 0.95f);
                top_lit = (y <= 10);
                left_lit = (x < 11) || (x >= 16 && x < 21);
                mossy = (y >= 15 && (h % 7u) == 0u);
            } else {
                // Variant 3: flat weathered slate slab + scree talus stones
                float slab = fabsf((float)x - 16.0f) / 12.5f + fabsf((float)y - 14.0f) / 5.8f;
                float cap  = fabsf((float)x - 14.0f) / 8.5f + fabsf((float)y - 11.5f) / 3.8f;
                solid = (y >= 9 && y <= 21) && (slab + jag <= 1.00f || cap + jag <= 0.94f);
                top_lit = (y <= 12);
                left_lit = (x < 16);
                mossy = (y == 10 && (h % 4u) == 0u);
            }

            if (!solid) continue;
            int delta = ((int)(h % 13u)) - 6;
            uint8_t cr = 108, cg = 106, cb = 102;
            if (mossy) {
                cr = 78; cg = 92; cb = 62;
            } else if (top_lit) {
                cr = 146; cg = 144; cb = 136;
            } else if (left_lit) {
                cr = 118; cg = 115; cb = 108;
            } else {
                cr = 78; cg = 78; cb = 78;
            }
            put_px(a, ox, oy, x, y, 32, 24, shade_rgb(cr, cg, cb, delta));
        }
    }
    // 1px dark crag rim
    for (int y = 1; y < 23; y++) {
        for (int x = 1; x < 31; x++) {
            if ((get_px(a, ox, oy, x, y, 32, 24) >> 24) == 0u) continue;
            bool border = (get_px(a, ox, oy, x - 1, y, 32, 24) >> 24) == 0u ||
                          (get_px(a, ox, oy, x + 1, y, 32, 24) >> 24) == 0u ||
                          (get_px(a, ox, oy, x, y - 1, 32, 24) >> 24) == 0u ||
                          (get_px(a, ox, oy, x, y + 1, 32, 24) >> 24) == 0u;
            if (border) put_px(a, ox, oy, x, y, 32, 24, rgba(40, 40, 42, 255));
        }
    }
}

static void draw_trench_connected(atlas_t* a, sprite_id_t id, int ox, int oy, int orient) {
    // orient: 0 = NS (connects NE<->SW edges along dx + 2*dy == 0),
    //         1 = EW (connects NW<->SE edges along dx - 2*dy == 0),
    //         2 = HUB (4-way / corner junction opening both axes)
    register_rect(a, id, ox, oy, 32, 16, 16.0f, 8.0f);
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 32; x++) {
            if (!in_diamond_32x16(x, y)) continue;
            uint32_t h = hash2d(x, y, (uint32_t)(1201u + orient * 37u));
            int d = ((int)(h % 11u)) - 5;
            int dx = x - 16;
            int dy = y - 8;
            int dist_ns = abs(dx + 2 * dy);
            int dist_ew = abs(dx - 2 * dy);

            int ch = 99;
            if (orient == 0) ch = dist_ns;
            else if (orient == 1) ch = dist_ew;
            else ch = (dist_ns < dist_ew) ? dist_ns : dist_ew;

            uint32_t col;
            if (ch <= 4) {
                // Dark sunken trench floor + wooden duckboard slats every 3px
                bool duckboard = (orient == 0) ? (((dx - 2 * dy) & 3) == 0)
                               : ((orient == 1) ? (((dx + 2 * dy) & 3) == 0) : (((x + y) & 3) == 0));
                col = duckboard ? shade_rgb(76, 62, 44, d / 2) : shade_rgb(36, 32, 26, d / 2);
            } else if (ch <= 6) {
                // Timber revetment lip / sandbag edge
                col = ((x + y) & 2) ? shade_rgb(112, 94, 68, d) : shade_rgb(92, 76, 56, d);
            } else {
                // Churned muddy earth parapet outside trench
                col = shade_rgb(72, 62, 48, d + (on_diamond_edge(x, y) ? -5 : 0));
            }
            put_px(a, ox, oy, x, y, 32, 16, col);
        }
    }
}

static void draw_m3app_props(atlas_t* a, int ox0, int oy) {
    // 1. PROP_BUSH0 (18x14, ox=206) & PROP_BUSH1 (18x14, ox=228)
    for (int v = 0; v < 2; v++) {
        int ox = ox0 + v * 22;
        register_rect(a, (v == 0) ? SPR_PROP_BUSH0 : SPR_PROP_BUSH1, ox, oy, 18, 14, 9.0f, 11.0f);
        for (int y = 2; y <= 12; y++) {
            for (int x = 2; x <= 15; x++) {
                float dx = ((float)x - 8.5f) / 6.4f;
                float dy = ((float)y - 7.8f) / 4.8f;
                uint32_t h = hash2d(x, y, (uint32_t)(1301u + v * 29u));
                if (dx * dx + dy * dy > 0.92f + ((float)(h & 7u) * 0.04f)) continue;
                int sh = (y < 7 ? 10 : -10) + (x < 9 ? 6 : -6) + ((int)(h % 11u) - 5);
                uint32_t col = (v == 0) ? shade_rgb(56, 72, 46, sh)
                                        : (((h % 3u) == 0u) ? shade_rgb(104, 78, 46, sh) : shade_rgb(68, 74, 48, sh));
                put_px(a, ox, oy, x, y, 18, 14, col);
            }
        }
    }

    // 2. PROP_SANDBAGS (22x14, ox=250): curved stacked burlap sandbag emplacement
    int ox = ox0 + 44;
    register_rect(a, SPR_PROP_SANDBAGS, ox, oy, 22, 14, 11.0f, 10.0f);
    for (int row = 0; row < 2; row++) {
        for (int bag = 0; bag < 4; bag++) {
            int bx = 3 + bag * 4 + (row ? 1 : 0);
            int by = 8 - row * 3 + ((bag == 0 || bag == 3) ? 1 : 0);
            for (int dy = 0; dy < 3; dy++) {
                for (int dx = 0; dx < 4; dx++) {
                    bool rim = (dy == 2 || dx == 3);
                    uint32_t c = rim ? rgba(78, 68, 50, 255)
                                     : ((dy == 0) ? rgba(154, 138, 106, 255) : rgba(126, 112, 84, 255));
                    put_px(a, ox, oy, bx + dx, by + dy, 22, 14, c);
                }
            }
        }
    }

    // 3. PROP_CRATER0 (24x14, ox=276) & PROP_CRATER1 (24x14, ox=304)
    for (int v = 0; v < 2; v++) {
        int cox = ox0 + 70 + v * 28;
        register_rect(a, (v == 0) ? SPR_PROP_CRATER0 : SPR_PROP_CRATER1, cox, oy, 24, 14, 12.0f, 7.0f);
        for (int y = 1; y <= 12; y++) {
            for (int x = 1; x <= 22; x++) {
                float nx = ((float)x - 11.5f) / 9.5f;
                float ny = ((float)y - 6.5f) / 5.0f;
                uint32_t h = hash2d(x, y, (uint32_t)(1409u + v * 53u));
                float r2 = nx * nx + ny * ny + ((float)(h & 7u) * 0.03f);
                if (r2 > 1.05f) continue;
                int d = ((int)(h % 9u)) - 4;
                uint32_t col;
                if (r2 < 0.30f) {
                    col = (v == 1) ? shade_rgb(46, 56, 62, d) : shade_rgb(28, 24, 22, d); /* deep pit / puddle */
                } else if (r2 < 0.65f) {
                    col = shade_rgb(42, 36, 30, d); /* scorched funnel wall */
                } else {
                    int rim_l = (y < 7) ? -10 : 12;
                    col = shade_rgb(82, 70, 54, d + rim_l); /* raised dirt blast rim */
                }
                put_px(a, cox, oy, x, y, 24, 14, col);
            }
        }
    }

    // 4. PROP_REEDS (18x18, ox=332): riverbank marsh sedge & dark cattails
    int rox = ox0 + 126;
    register_rect(a, SPR_PROP_REEDS, rox, oy, 18, 18, 9.0f, 15.0f);
    static const int8_t rx_pos[7] = { 3, 5, 7, 9, 11, 13, 14 };
    static const int8_t rh_top[7] = { 6, 3, 5, 2, 4, 6, 8 };
    for (int k = 0; k < 7; k++) {
        int sx = rx_pos[k];
        int top = rh_top[k];
        for (int y = top; y <= 15; y++) {
            int sway = (y < 8 && (k & 1)) ? 1 : 0;
            uint32_t c = (y < 10) ? rgba(112, 118, 72, 255) : rgba(74, 84, 52, 255);
            put_px(a, rox, oy, sx + sway, y, 18, 18, c);
        }
        if ((k & 1) == 1) {
            // Brown cattail seed head
            put_px(a, rox, oy, sx + 1, top + 1, 18, 18, rgba(84, 54, 36, 255));
            put_px(a, rox, oy, sx + 1, top + 2, 18, 18, rgba(72, 44, 30, 255));
        }
    }

    // 5. PROP_POLE (10x26, ox=354): roadside timber telegraph pole with crossarm & white insulators
    int pox = ox0 + 148;
    register_rect(a, SPR_PROP_POLE, pox, oy, 10, 26, 5.0f, 23.0f);
    for (int y = 2; y <= 23; y++) {
        put_px(a, pox, oy, 4, y, 10, 26, rgba(84, 68, 52, 255));
        put_px(a, pox, oy, 5, y, 10, 26, rgba(58, 46, 36, 255));
    }
    for (int x = 1; x <= 8; x++) {
        put_px(a, pox, oy, x, 5, 10, 26, rgba(76, 62, 48, 255));
        put_px(a, pox, oy, x, 8, 10, 26, rgba(68, 54, 42, 255));
    }
    put_px(a, pox, oy, 2, 4, 10, 26, rgba(206, 212, 214, 255)); /* ceramic insulators */
    put_px(a, pox, oy, 7, 4, 10, 26, rgba(206, 212, 214, 255));
    put_px(a, pox, oy, 2, 7, 10, 26, rgba(206, 212, 214, 255));
    put_px(a, pox, oy, 7, 7, 10, 26, rgba(206, 212, 214, 255));
}

// Milestone 3A++: 4 new distinct 3-stage building archetypes (btype: 0=CHURCH, 1=BARN, 2=CORNER_BLOCK, 3=FACTORY 2x2)
static void draw_m3app_building(
    atlas_t* a, sprite_id_t id, int ox, int oy, int sw, int sh,
    int btype, int variant, int stage)
{
    int cx = sw / 2;
    int base_y = sh - 4;
    int half_w = (btype == 3) ? 24 : 13;
    int half_h = half_w / 2;
    int wall_h = (btype == 0) ? 14 : ((btype == 1) ? 11 : ((btype == 2) ? 21 : 16));

    register_rect(a, id, ox, oy, sw, sh, (float)cx, (float)(base_y - half_h));

    uint8_t wr = 152, wg = 144, wb = 128; /* church weathered limestone */
    uint8_t rr = 66, rg = 76, rb = 72;    /* oxidized slate/copper */
    if (btype == 1) {
        wr = 112; wg = 82; wb = 58; rr = 82; rg = 58; rb = 46; /* timber village barn */
    } else if (btype == 2) {
        if (variant == 0) { wr = 158; wg = 144; wb = 112; rr = 64; rg = 92; rb = 82; } /* ochre-cream + verdigris cupola */
        else              { wr = 146; wg = 104; wb = 96;  rr = 58; rg = 62; rb = 68; } /* rose-terracotta + dark slate */
    } else if (btype == 3) {
        wr = 124; wg = 74; wb = 58; rr = 62; rg = 66; rb = 72; /* red-brick industrial factory */
    }

    // 1. Isometric main walls
    for (int dx = -half_w; dx <= half_w; dx++) {
        int px = cx + dx;
        int adx = abs(dx);
        int bot_y = base_y - (adx / 2);
        int local_h = wall_h;
        if (stage == 2) {
            uint32_t jh = hash2d(dx + 43, variant * 19 + btype * 7, 1511u);
            int drop = 4 + (int)(jh % (uint32_t)(wall_h / 2 + 2));
            if (adx < half_w / 2) drop += 2;
            local_h = wall_h - drop;
            if (local_h < 3) local_h = 3;
        }
        int top_y = bot_y - local_h;
        bool is_left = (dx <= 0);
        int shade_base = is_left ? 0 : -28;
        if (stage == 2) shade_base -= 14;

        for (int py = top_y; py <= bot_y; py++) {
            uint32_t h = hash2d(px, py, (uint32_t)(btype * 101 + variant * 23 + stage * 11));
            int n = ((int)(h % 9u)) - 4;
            uint32_t col = shade_rgb(wr, wg, wb, shade_base + n);
            int h_from_bot = bot_y - py;

            if (stage == 2 && py <= top_y + 2) {
                col = shade_rgb(120, 64, 50, n + shade_base / 2);
            } else if (stage >= 1 && ((px + py * 2) % 11 == 0) && (h & 3u) == 0u) {
                col = rgba(34, 32, 32, 255);
            } else if (btype == 0) {
                // Church tall gothic arched windows + buttress ribs
                if (adx == 4 || adx == 9) col = shade_rgb(wr, wg, wb, shade_base + 14);
                bool arch = (adx >= 5 && adx <= 8) && (h_from_bot >= 3 && h_from_bot <= 9);
                if (arch && py > top_y + 1) {
                    col = (stage >= 1) ? rgba(22, 22, 24, 255) : rgba(48, 58, 72, 255);
                }
            } else if (btype == 1) {
                // Barn: stone base plinth + vertical dark plank seams + wide double barn door
                if (h_from_bot <= 2) col = shade_rgb(98, 96, 92, shade_base + n);
                else if ((dx & 1) == 0) col = shade_rgb(wr, wg, wb, shade_base - 10);
                if (is_left && adx >= 3 && adx <= 8 && h_from_bot <= 6 && py > top_y + 1) {
                    col = (adx == 5 || h_from_bot == 6) ? rgba(42, 32, 24, 255) : rgba(64, 48, 34, 255);
                }
            } else if (btype == 2) {
                // 4-story ornate Vinohrady corner block: rusticated shopfront plinth, corner bay turret, cornices, sills, balconies & 4 window rows
                if (h_from_bot <= 4) col = shade_rgb(wr, wg, wb, shade_base - 14 + ((h_from_bot & 1) ? 5 : -5) + n);
                if (adx <= 2) col = shade_rgb(wr, wg, wb, shade_base + 14); /* central corner bay turret */
                if (h_from_bot == 5 || h_from_bot == 10 || h_from_bot == 15 || h_from_bot == wall_h - 1) {
                    col = shade_rgb(wr, wg, wb, shade_base + 20);
                }
                bool win_row = (h_from_bot == 2 || h_from_bot == 3 || h_from_bot == 7 || h_from_bot == 8 ||
                                h_from_bot == 12 || h_from_bot == 13 || h_from_bot == 17 || h_from_bot == 18);
                bool win_col = (adx >= 3 && adx <= half_w - 2) && (((adx - 3) % 4) < 2);
                bool sill_row = (h_from_bot == 6 || h_from_bot == 11 || h_from_bot == 16);
                bool lintel_row = (h_from_bot == 9 || h_from_bot == 14 || h_from_bot == 19);
                if (is_left && adx >= 4 && adx <= 8 && h_from_bot == 4 && py > top_y + 1) {
                    col = ((adx & 1) == 0) ? rgba(132, 62, 54, 255) : rgba(206, 198, 178, 255); /* shopfront awning */
                } else if (win_row && win_col && py > top_y + 1) {
                    if (stage == 2 && h_from_bot <= 3 && (h & 3u) == 0u) col = rgba(224, 102, 34, 255);
                    else if (stage >= 1) col = rgba(22, 22, 24, 255);
                    else if (h_from_bot == 12 && ((adx - 3) % 4) == 0 && is_left && variant == 0) col = rgba(212, 172, 98, 255);
                    else col = is_left ? rgba(48, 58, 66, 255) : rgba(28, 34, 40, 255);
                } else if (sill_row && win_col && py > top_y + 1) {
                    col = shade_rgb(wr, wg, wb, shade_base + 24);
                } else if (lintel_row && win_col && py > top_y + 1) {
                    col = (stage >= 1) ? rgba(30, 28, 28, 255) : shade_rgb(wr, wg, wb, shade_base - 18);
                } else if (stage == 0 && (h_from_bot == 11 || h_from_bot == 16) && adx <= 3) {
                    col = rgba(38, 42, 46, 255); /* corner wrought-iron balcony */
                }
            } else {
                // 2x2 Brick Factory: tall multi-pane industrial factory windows & brick pilasters
                if ((adx % 6) == 0) col = shade_rgb(wr, wg, wb, shade_base + 12);
                bool fwin = (h_from_bot >= 4 && h_from_bot <= 11) && ((adx % 6) >= 2 && (adx % 6) <= 4);
                if (fwin && py > top_y + 1) {
                    if (stage == 2 && h_from_bot <= 6 && (h & 3u) == 0u) col = rgba(228, 98, 30, 255);
                    else if (stage >= 1) col = rgba(24, 22, 22, 255);
                    else col = ((h_from_bot == 7) ? rgba(62, 66, 70, 255) : rgba(42, 50, 56, 255));
                }
            }
            put_px(a, ox, oy, px, py, sw, sh, col);
        }
    }

    // 2. Roof + distinctive landmark silhouettes (Church steeple, Corner cupola, Factory sawtooth + smokestack)
    int roof_base = base_y - wall_h;
    if (stage < 2) {
        int roof_peak = (btype == 1) ? 7 : ((btype == 2) ? 6 : 7);
        for (int dy = -half_h; dy <= half_h; dy++) {
            int max_x = half_w - abs(dy) * 2;
            for (int dx = -max_x; dx <= max_x; dx++) {
                int px = cx + dx;
                int dist_edge = max_x - abs(dx);
                int lift = (dist_edge * roof_peak) / (half_w > 0 ? half_w : 1);
                if (btype == 2 && lift > roof_peak - 2) lift = roof_peak - 2;
                if (btype == 3) {
                    // Sawtooth industrial roof ridges!
                    int tooth = ((dx + 24) % 8);
                    lift = (tooth < 5) ? tooth : (8 - tooth);
                }
                int py = roof_base - half_h + dy - lift;
                uint32_t h = hash2d(px, py, (uint32_t)(btype * 67 + variant * 17));
                int n = ((int)(h % 9u)) - 4;
                if (stage == 1 && dx >= -4 && dx <= 4 && dy >= -2 && dy <= 2 && (h % 3u) != 0u) {
                    put_px(a, ox, oy, px, py, sw, sh, ((dx + dy) & 1) ? rgba(28, 24, 22, 255) : rgba(72, 54, 40, 255));
                    continue;
                }
                int rsh = (dx < 0 ? 8 : -10) + n;
                if (btype == 3 && ((dx + 24) % 8) == 4) {
                    // Pale glass north-light skylight strip on factory sawtooth
                    put_px(a, ox, oy, px, py, sw, sh, rgba(114, 128, 138, 255));
                    continue;
                }
                put_px(a, ox, oy, px, py, sw, sh, shade_rgb(rr, rg, rb, rsh));
            }
        }

        if (btype == 0) {
            // Church bell tower + pointed verdigris copper spire + cross!
            int tw_top = (stage == 0) ? 10 : 14;
            for (int y = tw_top; y <= roof_base - 4; y++) {
                for (int dx = -3; dx <= 3; dx++) {
                    uint32_t c = (dx <= 0) ? rgba(154, 146, 130, 255) : rgba(118, 112, 100, 255);
                    if (y >= tw_top + 2 && y <= tw_top + 4 && abs(dx) <= 1) c = rgba(28, 30, 32, 255); /* belfry louver */
                    put_px(a, ox, oy, cx + dx, y, sw, sh, c);
                }
            }
            if (stage == 0) {
                for (int y = 3; y < tw_top; y++) {
                    int w_sp = ((y - 2) * 3) / (tw_top - 2);
                    for (int dx = -w_sp; dx <= w_sp; dx++) {
                        put_px(a, ox, oy, cx + dx, y, sw, sh, (dx <= 0) ? rgba(74, 112, 98, 255) : rgba(52, 82, 72, 255));
                    }
                }
                // Tiny wrought-iron cross atop spire
                put_px(a, ox, oy, cx, 1, sw, sh, rgba(212, 196, 134, 255));
                put_px(a, ox, oy, cx, 2, sw, sh, rgba(212, 196, 134, 255));
                put_px(a, ox, oy, cx - 1, 2, sw, sh, rgba(212, 196, 134, 255));
                put_px(a, ox, oy, cx + 1, 2, sw, sh, rgba(212, 196, 134, 255));
            }
        } else if (btype == 2) {
            // Ornate Vinohrady corner dome cupola above central bay!
            int d_bot = roof_base - half_h + 2;
            int d_h = (stage == 0) ? 7 : 4;
            for (int dy = 0; dy < d_h; dy++) {
                int w_d = (dy < 2) ? 3 : ((dy < 5) ? 2 : 1);
                for (int dx = -w_d; dx <= w_d; dx++) {
                    uint32_t c = (variant == 0)
                        ? ((dx <= 0) ? rgba(78, 118, 102, 255) : rgba(54, 86, 74, 255))
                        : ((dx <= 0) ? rgba(82, 86, 94, 255) : rgba(56, 60, 66, 255));
                    put_px(a, ox, oy, cx + dx, d_bot - dy, sw, sh, c);
                }
            }
            if (stage == 0) put_px(a, ox, oy, cx, d_bot - d_h, sw, sh, rgba(202, 186, 128, 255));
        } else if (btype == 3) {
            // Tall red-brick factory smokestack rising from rear-left corner
            int stx = cx - 11;
            int st_top = (stage == 0) ? 2 : 8;
            for (int y = st_top; y <= roof_base - 4; y++) {
                int hw = (y < st_top + 6) ? 1 : 2;
                for (int dx = -hw; dx <= hw; dx++) {
                    uint32_t c = (y <= st_top + 1) ? rgba(48, 46, 46, 255)
                               : ((dx <= 0) ? rgba(132, 74, 58, 255) : rgba(92, 52, 42, 255));
                    put_px(a, ox, oy, stx + dx, y, sw, sh, c);
                }
            }
        }
    } else {
        // Stage 2 SHELL: blackened interior + glowing embers; broken church tower / smokestack stub
        for (int dy = -half_h + 1; dy <= half_h - 1; dy++) {
            int max_x = half_w - 2 - abs(dy) * 2;
            for (int dx = -max_x; dx <= max_x; dx++) {
                int px = cx + dx;
                int py = base_y - half_h + dy - 3;
                uint32_t h = hash2d(px, py, 1583u);
                uint32_t c = ((h % 13u) == 0u) ? rgba(218, 92, 28, 255) : rgba(34, 30, 28, 255);
                put_px(a, ox, oy, px, py, sw, sh, c);
            }
        }
        if (btype == 0) {
            for (int y = 18; y <= base_y - 10; y++) {
                for (int dx = -3; dx <= 2; dx++) {
                    if (y == 18 && (dx & 1)) continue;
                    put_px(a, ox, oy, cx + dx, y, sw, sh, (dx <= 0) ? rgba(112, 106, 98, 255) : rgba(76, 72, 68, 255));
                }
            }
        } else if (btype == 3) {
            int stx = cx - 11;
            for (int y = 14; y <= base_y - 12; y++) {
                for (int dx = -2; dx <= 2; dx++) {
                    if (y == 14 && dx > 0) continue;
                    put_px(a, ox, oy, stx + dx, y, sw, sh, (dx <= 0) ? rgba(102, 58, 48, 255) : rgba(66, 40, 34, 255));
                }
            }
        }
    }

    // 3. Crisp 1px dark silhouette edge
    for (int y = 1; y < sh - 1; y++) {
        for (int x = 1; x < sw - 1; x++) {
            if ((get_px(a, ox, oy, x, y, sw, sh) >> 24) == 0u) continue;
            bool edge = (get_px(a, ox, oy, x - 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x + 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x, y - 1, sw, sh) >> 24) == 0u;
            if (edge) put_px(a, ox, oy, x, y, sw, sh, rgba(28, 28, 30, 255));
        }
    }
}

// Milestone 3B-1: Grenadier (role=0, 6x8), Scout (role=1, 6x8), Bazooka AT (role=2, 7x8)
static void draw_m3b1_infantry(atlas_t* a, sprite_id_t id, int ox, int oy, int dir, int pose, int role) {
    int sw = (role == 2) ? 7 : 6;
    int sh = 8;
    register_rect(a, id, ox, oy, sw, sh, (float)sw * 0.5f, 7.0f);

    static const int8_t k_dx[8] = {  1,  1,  0, -1, -1, -1,  0,  1 };
    static const int8_t k_dy[8] = {  0,  1,  1,  1,  0, -1, -1, -1 };
    int dx = k_dx[dir & 7];
    int dy = k_dy[dir & 7];

    uint32_t helmet = (role == 1) ? rgba(92, 108, 82, 255)
                    : ((role == 0) ? rgba(154, 168, 134, 255) : rgba(168, 164, 148, 255));
    uint32_t helmet_d = (role == 1) ? rgba(64, 76, 58, 255) : rgba(102, 106, 94, 255);
    uint32_t face = rgba(226, 190, 152, 255);
    uint32_t torso_lit = (role == 1) ? rgba(188, 200, 174, 255) : rgba(234, 234, 232, 255);
    uint32_t torso_shd = (role == 1) ? rgba(132, 144, 122, 255) : rgba(174, 174, 172, 255);
    uint32_t legs = rgba(74, 76, 72, 255);
    uint32_t boot = rgba(36, 34, 32, 255);
    uint32_t pack = (role == 0) ? rgba(124, 132, 76, 255) : rgba(112, 92, 64, 255);
    uint32_t tube = rgba(76, 84, 62, 255);
    uint32_t warhead = rgba(224, 162, 54, 255);

    if (pose == 2) {
        int hx = (dx < 0) ? 1 : ((dx > 0) ? (sw - 2) : 2);
        put_px(a, ox, oy, hx, 4, sw, sh, helmet);
        put_px(a, ox, oy, hx, 5, sw, sh, (dy >= 0) ? face : helmet_d);
        put_px(a, ox, oy, 2, 5, sw, sh, torso_lit);
        put_px(a, ox, oy, 3, 5, sw, sh, torso_shd);
        put_px(a, ox, oy, (dx < 0) ? 4 : 1, 6, sw, sh, legs);
        put_px(a, ox, oy, (dx < 0) ? 5 : 0, 6, sw, sh, boot);
        if (role == 2) {
            put_px(a, ox, oy, hx - dx, 4, sw, sh, tube);
            put_px(a, ox, oy, hx + dx, 4, sw, sh, tube);
            put_px(a, ox, oy, hx + dx * 2, 4, sw, sh, warhead);
        } else {
            put_px(a, ox, oy, hx + dx, 5, sw, sh, (role == 0) ? pack : rgba(44, 48, 50, 255));
        }
        return;
    }

    int cx = (role == 2) ? 3 : 2;
    put_px(a, ox, oy, cx, 0, sw, sh, helmet);
    put_px(a, ox, oy, cx + 1, 0, sw, sh, helmet_d);
    put_px(a, ox, oy, cx, 1, sw, sh, (dy >= 0) ? face : helmet);
    put_px(a, ox, oy, cx + 1, 1, sw, sh, (dy >= 0) ? face : helmet_d);

    put_px(a, ox, oy, cx, 2, sw, sh, torso_lit);
    put_px(a, ox, oy, cx + 1, 2, sw, sh, torso_shd);
    put_px(a, ox, oy, cx, 3, sw, sh, torso_lit);
    put_px(a, ox, oy, cx + 1, 3, sw, sh, torso_shd);
    put_px(a, ox, oy, cx, 4, sw, sh, torso_shd);
    put_px(a, ox, oy, cx + 1, 4, sw, sh, torso_shd);

    int l_off = (pose == 0) ? 0 : 1;
    int r_off = (pose == 0) ? 1 : 0;
    put_px(a, ox, oy, cx - l_off, 5, sw, sh, legs);
    put_px(a, ox, oy, cx - l_off, 6, sw, sh, boot);
    put_px(a, ox, oy, cx + 1 + r_off, 5, sw, sh, legs);
    put_px(a, ox, oy, cx + 1 + r_off, 6, sw, sh, boot);

    if (role == 0) {
        // Grenadier: grenade bandolier satchel + short stubby launcher/grenade arc
        put_px(a, ox, oy, cx - 1, 2, sw, sh, pack);
        put_px(a, ox, oy, cx - 1, 3, sw, sh, rgba(84, 96, 56, 255));
        int gx = cx + (dx >= 0 ? 1 : 0);
        put_px(a, ox, oy, gx + dx, 2, sw, sh, rgba(64, 72, 54, 255));
        put_px(a, ox, oy, gx + dx, 3, sw, sh, rgba(44, 48, 44, 255));
    } else if (role == 1) {
        // Scout: light recon scarf/hood + compact carbine + bright binocular glint
        put_px(a, ox, oy, cx, 2, sw, sh, rgba(168, 178, 148, 255));
        int gx = cx + (dx >= 0 ? 1 : 0);
        put_px(a, ox, oy, gx + dx, 2, sw, sh, rgba(112, 198, 224, 255)); /* optics glint */
        put_px(a, ox, oy, gx + dx, 3, sw, sh, rgba(42, 46, 48, 255));
    } else {
        // Bazooka AT: prominent shoulder-mounted anti-tank launcher tube + amber rocket tip
        int sd = (dx >= 0) ? 1 : -1;
        put_px(a, ox, oy, cx - sd * 2, 2, sw, sh, rgba(42, 44, 42, 255)); /* rear exhaust bell */
        put_px(a, ox, oy, cx - sd,     2, sw, sh, tube);
        put_px(a, ox, oy, cx,          2, sw, sh, tube);
        put_px(a, ox, oy, cx + sd,     2, sw, sh, tube);
        put_px(a, ox, oy, cx + sd * 2, 2, sw, sh, warhead);
    }
}

static void draw_drone_sprites(atlas_t* a, int ox0, int oy) {
    // 12x10 tactical quad-rotor scouting drone (2 rotor frames + crashed wreck)
    for (int f = 0; f < 2; f++) {
        int ox = ox0 + f * 16;
        register_rect(a, (f == 0) ? SPR_DRONE0 : SPR_DRONE1, ox, oy, 12, 10, 6.0f, 5.0f);
        uint32_t arm  = rgba(78, 84, 90, 255);
        uint32_t body = rgba(226, 232, 238, 255);
        uint32_t dark = rgba(38, 42, 48, 255);
        uint32_t lens = rgba(102, 224, 252, 255);
        uint32_t rot  = (f == 0) ? rgba(196, 210, 220, 210) : rgba(140, 158, 170, 175);

        // X-frame arms
        for (int i = 0; i < 4; i++) {
            put_px(a, ox, oy, 2 + i, 2 + i, 12, 10, arm);
            put_px(a, ox, oy, 9 - i, 2 + i, 12, 10, arm);
            put_px(a, ox, oy, 2 + i, 7 - i, 12, 10, arm);
            put_px(a, ox, oy, 9 - i, 7 - i, 12, 10, arm);
        }
        // Central avionics pod + optics dome
        for (int y = 3; y <= 6; y++) {
            for (int x = 4; x <= 7; x++) {
                put_px(a, ox, oy, x, y, 12, 10, (y == 3 || x == 4) ? body : rgba(164, 172, 180, 255));
            }
        }
        put_px(a, ox, oy, 5, 5, 12, 10, lens);
        put_px(a, ox, oy, 6, 5, 12, 10, lens);
        put_px(a, ox, oy, 4, 3, 12, 10, dark);
        put_px(a, ox, oy, 7, 6, 12, 10, dark);

        // 4 spinning rotor blurs alternating orientation per frame
        static const int rx[4] = { 2, 9, 2, 9 };
        static const int ry[4] = { 2, 2, 7, 7 };
        for (int r = 0; r < 4; r++) {
            put_px(a, ox, oy, rx[r], ry[r], 12, 10, dark);
            if (f == 0) {
                put_px(a, ox, oy, rx[r] - 1, ry[r], 12, 10, rot);
                put_px(a, ox, oy, rx[r] + 1, ry[r], 12, 10, rot);
            } else {
                put_px(a, ox, oy, rx[r], ry[r] - 1, 12, 10, rot);
                put_px(a, ox, oy, rx[r], ry[r] + 1, 12, 10, rot);
            }
        }
    }

    // SPR_WRECK_DRONE (12x10 charred bent quadcopter wreckage)
    int wox = ox0 + 32;
    register_rect(a, SPR_WRECK_DRONE, wox, oy, 12, 10, 6.0f, 5.0f);
    for (int y = 3; y <= 7; y++) {
        for (int x = 3; x <= 8; x++) {
            uint32_t h = hash2d(x, y, 2111u);
            if ((h & 3u) == 0u) continue;
            uint32_t c = ((h % 7u) == 0u) ? rgba(214, 96, 36, 255) : rgba(54, 52, 50, 255);
            put_px(a, wox, oy, x, y, 12, 10, c);
        }
    }
    put_px(a, wox, oy, 2, 3, 12, 10, rgba(72, 70, 68, 255));
    put_px(a, wox, oy, 9, 6, 12, 10, rgba(72, 70, 68, 255));
}

static void draw_ltank_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    float ang = (float)dir * (TWO_PI_F / 16.0f);
    const vox_box_t boxes[5] = {
        { -4.2f, 4.2f, -3.4f, -2.0f, 0.0f, 1.6f, rgba(84, 86, 82, 255), rgba(62, 64, 62, 255), rgba(42, 44, 42, 255) },
        { -4.2f, 4.2f,  2.0f,  3.4f, 0.0f, 1.6f, rgba(84, 86, 82, 255), rgba(62, 64, 62, 255), rgba(42, 44, 42, 255) },
        { -4.0f, 4.2f, -2.2f,  2.2f, 0.7f, 2.6f, rgba(232, 234, 228, 255), rgba(186, 188, 184, 255), rgba(136, 138, 136, 255) },
        { -1.8f, 1.8f, -1.6f,  1.6f, 2.6f, 4.3f, rgba(248, 248, 244, 255), rgba(202, 204, 200, 255), rgba(148, 150, 148, 255) },
        {  1.4f, 7.0f, -0.45f, 0.45f, 3.4f, 4.2f, rgba(168, 174, 180, 255), rgba(112, 118, 124, 255), rgba(68, 72, 76, 255) },
    };
    render_vehicle_voxel(a, id, ox, oy, 18, 14, ang, boxes, 5);
}

static void draw_htank_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    float ang = (float)dir * (TWO_PI_F / 16.0f);
    const vox_box_t boxes[6] = {
        /* wide heavy armored tracks */
        { -6.5f, 6.5f, -5.2f, -3.2f, 0.0f, 2.4f, rgba(78, 80, 76, 255), rgba(56, 58, 56, 255), rgba(38, 40, 38, 255) },
        { -6.5f, 6.5f,  3.2f,  5.2f, 0.0f, 2.4f, rgba(78, 80, 76, 255), rgba(56, 58, 56, 255), rgba(38, 40, 38, 255) },
        /* massive boxy heavy hull */
        { -6.2f, 6.2f, -3.6f,  3.6f, 0.8f, 3.8f, rgba(214, 216, 212, 255), rgba(168, 170, 168, 255), rgba(118, 120, 122, 255) },
        /* oversized heavy turret + cupola */
        { -3.2f, 2.8f, -2.8f,  2.8f, 3.8f, 6.3f, rgba(242, 242, 238, 255), rgba(192, 194, 192, 255), rgba(138, 140, 142, 255) },
        /* long high-velocity 88/122mm barrel */
        {  2.4f, 10.4f, -0.70f, 0.70f, 4.9f, 6.0f, rgba(160, 164, 170, 255), rgba(102, 106, 112, 255), rgba(58, 62, 66, 255) },
        /* distinctive muzzle brake */
        {  9.6f, 10.9f, -1.05f, 1.05f, 4.6f, 6.2f, rgba(124, 128, 134, 255), rgba(84, 88, 92, 255), rgba(48, 50, 54, 255) },
    };
    render_vehicle_voxel(a, id, ox, oy, 24, 18, ang, boxes, 6);
}

static void draw_harty_dir(atlas_t* a, sprite_id_t id, int ox, int oy, int dir) {
    float ang = (float)dir * (TWO_PI_F / 16.0f);
    const vox_box_t boxes[6] = {
        /* long heavy siege crawler tracks */
        { -6.0f, 6.0f, -4.4f, -2.6f, 0.0f, 2.0f, rgba(68, 70, 68, 255), rgba(50, 52, 50, 255), rgba(34, 36, 36, 255) },
        { -6.0f, 6.0f,  2.6f,  4.4f, 0.0f, 2.0f, rgba(68, 70, 68, 255), rgba(50, 52, 50, 255), rgba(34, 36, 36, 255) },
        /* armored lower hull + recoil spade */
        { -6.4f, 5.4f, -2.9f,  2.9f, 0.7f, 2.9f, rgba(202, 202, 198, 255), rgba(158, 158, 154, 255), rgba(112, 114, 114, 255) },
        /* tall heavy siege casemate shield */
        { -5.2f, 0.8f, -2.6f,  2.6f, 2.8f, 5.2f, rgba(226, 224, 220, 255), rgba(178, 178, 174, 255), rgba(128, 130, 130, 255) },
        /* massive elevated 155mm siege howitzer barrel */
        {  0.2f, 9.8f, -0.85f, 0.85f, 4.4f, 6.2f, rgba(116, 118, 118, 255), rgba(82, 84, 86, 255), rgba(52, 54, 56, 255) },
        /* breech recoil cradle */
        { -2.4f, 1.4f, -1.4f,  1.4f, 4.2f, 5.8f, rgba(146, 148, 144, 255), rgba(108, 110, 108, 255), rgba(74, 76, 76, 255) },
    };
    render_vehicle_voxel(a, id, ox, oy, 22, 18, ang, boxes, 6);
}

static void draw_aircraft_sprites(atlas_t* a, int ox0, int oy) {
    // 1. SPR_AIRCRAFT_E & SPR_AIRCRAFT_W (32x26 swept-wing fighter-bomber flying East-SE or West-NW)
    for (int dir = 0; dir < 2; dir++) {
        int ox = ox0 + dir * 36;
        sprite_id_t sid = (dir == 0) ? SPR_AIRCRAFT_E : SPR_AIRCRAFT_W;
        register_rect(a, sid, ox, oy, 32, 26, 16.0f, 13.0f);
        float sgn = (dir == 0) ? 1.0f : -1.0f;
        /* In dimetric iso, world (+0.97, +0.24) projects along screen (+0.73*16, +1.21*8) -> (+0.76, +0.65) */
        float fx = sgn * 0.78f, fy = sgn * 0.62f;
        float rx = -fy, ry = fx; /* right-wing perpendicular */

        for (int y = 1; y < 25; y++) {
            for (int x = 1; x < 31; x++) {
                float dx = (float)x - 15.5f;
                float dy = (float)y - 12.5f;
                float u = dx * fx + dy * fy;  /* nose (+13) to tail (-12) */
                float v = dx * rx + dy * ry;  /* left/right wingspan (-13..+13) */
                float av = fabsf(v);

                bool fuselage = (u >= -11.5f && u <= 13.0f && av <= (2.3f - fabsf(u - 1.0f) * 0.13f));
                float w_front = 4.5f - av * 0.55f;
                float w_back  = -2.5f - av * 0.35f;
                bool main_wing = (av <= 13.2f && u <= w_front && u >= w_back);
                bool tail_plane = (av <= 5.4f && u <= (-7.0f - av * 0.35f) && u >= (-10.8f - av * 0.25f));

                if (!fuselage && !main_wing && !tail_plane) continue;

                uint32_t col;
                if (fuselage && u >= 4.0f && u <= 8.5f && av <= 1.25f) {
                    col = rgba(86, 174, 212, 255); /* glass canopy cockpit */
                } else if (main_wing && av >= 4.0f && av <= 6.2f && u <= 1.0f && u >= -1.5f) {
                    col = (dir == 0) ? rgba(132, 186, 98, 255) : rgba(214, 96, 86, 255); /* faction wing roundel */
                } else if (fuselage && u <= -9.5f) {
                    col = rgba(242, 146, 54, 255); /* jet exhaust glow */
                } else {
                    int lit = (v < 0.0f ? 16 : -14) + ((u > 2.0f) ? 8 : -6);
                    col = shade_rgb(176, 184, 192, lit);
                }
                put_px(a, ox, oy, x, y, 32, 26, col);
            }
        }
        // Crisp 1px dark airframe outline
        uint32_t copy[32 * 26];
        for (int y = 0; y < 26; y++)
            for (int x = 0; x < 32; x++)
                copy[y * 32 + x] = get_px(a, ox, oy, x, y, 32, 26);
        for (int y = 1; y < 25; y++) {
            for (int x = 1; x < 31; x++) {
                if ((copy[y * 32 + x] >> 24) > 0u) continue;
                bool adj = (copy[y * 32 + x - 1] >> 24) > 0u || (copy[y * 32 + x + 1] >> 24) > 0u ||
                           (copy[(y - 1) * 32 + x] >> 24) > 0u || (copy[(y + 1) * 32 + x] >> 24) > 0u;
                if (adj) put_px(a, ox, oy, x, y, 32, 26, rgba(24, 28, 32, 240));
            }
        }
    }

    // 2. SPR_SHADOW_AIRCRAFT (32x20 soft translucent swept-wing shadow)
    int sox = ox0 + 72;
    register_rect(a, SPR_SHADOW_AIRCRAFT, sox, oy, 32, 20, 16.0f, 10.0f);
    for (int y = 1; y < 19; y++) {
        for (int x = 1; x < 31; x++) {
            float dx = (float)x - 15.5f;
            float dy = ((float)y - 9.5f) * 1.35f;
            float u = dx * 0.78f + dy * 0.62f;
            float v = -dx * 0.62f + dy * 0.78f;
            float av = fabsf(v);
            bool body = (u >= -10.5f && u <= 11.5f && av <= 2.4f);
            bool wing = (av <= 12.5f && u <= (4.0f - av * 0.55f) && u >= (-2.5f - av * 0.35f));
            bool tail = (av <= 4.8f && u <= -6.8f && u >= -10.2f);
            if (body || wing || tail) {
                put_px(a, sox, oy, x, y, 32, 20, rgba(10, 12, 16, 105));
            }
        }
    }

    // 3. SPR_AIR_MARKER (16x10 bright orange-amber target reticle for incoming airstrike)
    int mox = ox0 + 108;
    register_rect(a, SPR_AIR_MARKER, mox, oy, 16, 10, 8.0f, 5.0f);
    uint32_t orn = rgba(255, 136, 36, 245);
    uint32_t yel = rgba(255, 224, 112, 255);
    for (int y = 0; y < 10; y++) {
        for (int x = 0; x < 16; x++) {
            float nx = ((float)x - 7.5f) / 6.8f;
            float ny = ((float)y - 4.5f) / 3.8f;
            float r2 = nx * nx + ny * ny;
            if (r2 >= 0.68f && r2 <= 1.08f) {
                put_px(a, mox, oy, x, y, 16, 10, orn);
            }
        }
    }
    for (int x = 2; x <= 13; x++) if (abs(x - 8) >= 2) put_px(a, mox, oy, x, 4, 16, 10, yel);
    for (int y = 1; y <= 8; y++) if (abs(y - 5) >= 2) put_px(a, mox, oy, 7, y, 16, 10, yel);
    put_px(a, mox, oy, 7, 4, 16, 10, yel);
    put_px(a, mox, oy, 8, 5, 16, 10, yel);
}

// Smooth 3D Terrain Mesh: 33 rich 100%-opaque 24x24 square terrain textures aligned to tile (u,v) axes
static void draw_mesh_terrain_tile(atlas_t* a, sprite_id_t id, int ox, int oy, int kind, uint32_t salt) {
    const int sz = 24;
    register_rect(a, id, ox, oy, sz, sz, 12.0f, 12.0f);
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            uint32_t h = hash2d(x, y, salt);
            int d = ((int)(h % 13u)) - 6;
            uint32_t col = shade_rgb(76, 90, 58, d);

            switch (kind) {
                case 0: // GRASS0: muted Central-European meadow with micro blade texture
                    if ((h % 9u) == 0u) col = shade_rgb(88, 104, 66, d);
                    else if ((h % 13u) == 0u) col = shade_rgb(60, 74, 48, d);
                    else col = shade_rgb(74, 88, 58, d);
                    break;
                case 1: // GRASS1: clover pasture with sparse pale chamomile/ochre wildflowers
                    if ((h % 37u) == 0u) col = shade_rgb(186, 182, 146, d / 2);
                    else if ((h % 41u) == 0u) col = shade_rgb(156, 138, 76, d / 2);
                    else if ((h % 11u) == 0u) col = shade_rgb(62, 82, 50, d);
                    else col = shade_rgb(78, 94, 60, d);
                    break;
                case 2: // GRASS2: dry highland autumn pasture with ochre tufts & moss
                    if ((h % 8u) == 0u) col = shade_rgb(108, 98, 62, d);
                    else if ((h % 17u) == 0u) col = shade_rgb(88, 76, 56, d);
                    else if ((h % 15u) == 0u) col = shade_rgb(56, 72, 46, d);
                    else col = shade_rgb(72, 84, 54, d);
                    break;
                case 3: // GRASS3: soft mossy meadow with warm autumn earth specks & dry clover
                    if ((h % 11u) == 0u) col = shade_rgb(92, 86, 58, d);
                    else if ((h % 13u) == 0u) col = shade_rgb(62, 78, 50, d);
                    else if ((h % 19u) == 0u) col = shade_rgb(104, 96, 66, d);
                    else col = shade_rgb(72, 86, 56, d);
                    break;
                case 4: // MUD0: churned wet dark autumn loam
                    if ((h % 7u) == 0u) col = shade_rgb(52, 42, 32, d);
                    else if ((h % 13u) == 0u) col = shade_rgb(82, 68, 52, d);
                    else col = shade_rgb(66, 54, 42, d);
                    break;
                case 5: { // MUD1: waterlogged mud with dark slate rain puddle
                    int dx = x - 12, dy = y - 12;
                    if (dx * dx + dy * dy <= 34 + (int)(h & 7u)) {
                        int gl = (((x + y) & 3) == 0) ? 12 : 0;
                        col = shade_rgb(52, 62, 68, d / 2 + gl);
                    } else {
                        col = shade_rgb(62, 50, 38, d);
                    }
                    break;
                }
                case 6: // MUD2: churned ochre-clay mud with damp ruts & scattered muddy pebbles
                    if ((h % 11u) == 0u) col = shade_rgb(96, 90, 82, d);
                    else if ((h % 7u) == 0u) col = shade_rgb(52, 42, 32, d);
                    else if (((x + y * 2) % 9) == 0 && (h & 3u) == 0u) col = shade_rgb(58, 46, 36, d);
                    else col = shade_rgb(74, 60, 44, d);
                    break;
                case 7: // SAND0: fine warm river sand
                    col = shade_rgb(126, 116, 92, d);
                    if ((h % 11u) == 0u) col = shade_rgb(142, 132, 106, d / 2);
                    break;
                case 8: // SAND1: pebbled river gravel shoal
                    if ((h % 6u) == 0u) col = shade_rgb(94, 92, 88, d);
                    else if ((h % 9u) == 0u) col = shade_rgb(138, 130, 108, d);
                    else col = shade_rgb(112, 104, 86, d);
                    break;
                case 9: { // SAND2: pale drifted silt ripples
                    int rip = ((x + y * 2) & 3) == 0 ? 8 : -4;
                    col = shade_rgb(130, 120, 96, d / 2 + rip);
                    break;
                }
                case 10: // ROAD0: weathered dark tarmac with fine gravel grain & hairline cracks
                    if (((x * 3 - y * 2) & 15) == 0 && (h & 1u)) col = shade_rgb(54, 56, 60, d / 2);
                    else if ((h % 11u) == 0u) col = shade_rgb(96, 98, 100, d / 2);
                    else col = shade_rgb(82, 84, 88, d / 2);
                    break;
                case 11: { // ROAD1: Prague granite cobblestone setts
                    int bx = (x + ((y / 4) & 1) * 2) % 4;
                    int by = y % 4;
                    bool seam = (bx == 0 || by == 0);
                    col = seam ? shade_rgb(60, 62, 66, d / 2) : shade_rgb(94, 96, 100, d);
                    break;
                }
                case 12: // ROAD2: worn country gravel / packed dirt track with scattered pebbles
                    if ((h % 7u) == 0u) col = shade_rgb(76, 68, 56, d);
                    else if ((h % 11u) == 0u) col = shade_rgb(112, 104, 88, d);
                    else col = shade_rgb(92, 84, 68, d);
                    break;
                case 13: { // ROAD3: granite bridge deck paving with pale stone curbs
                    if (y <= 2 || y >= 21) {
                        int jt = (x % 6 == 0) ? -18 : 0;
                        col = shade_rgb(134, 136, 140, d / 2 + jt);
                    } else {
                        int seam = ((x % 6 == 0) || (y % 4 == 0)) ? -16 : 0;
                        col = shade_rgb(98, 100, 104, d / 2 + seam);
                    }
                    break;
                }
                case 14: { // DEPOT: concrete supply pad with hazard rim & cross
                    int dx = abs(x - 12), dy = abs(y - 12);
                    if (x == 0 || x == 23 || y == 0 || y == 23) col = shade_rgb(60, 64, 68, d / 2);
                    else if ((x <= 2 || x >= 21 || y <= 2 || y >= 21) && (((x + y) & 4) != 0)) col = shade_rgb(206, 166, 54, d / 2);
                    else if ((dx <= 1 && dy <= 5) || (dy <= 1 && dx <= 5)) col = shade_rgb(224, 184, 62, d / 2);
                    else col = shade_rgb(108, 112, 116, d / 2);
                    break;
                }
                case 15: // FOREST0: dark pine needle humus
                    if ((h % 7u) == 0u) col = shade_rgb(68, 56, 40, d);
                    else if ((h % 11u) == 0u) col = shade_rgb(44, 62, 42, d);
                    else col = shade_rgb(50, 58, 42, d);
                    break;
                case 16: // FOREST1: mossy spruce floor with root streaks
                    if (((x + y) % 9 == 0) && (h & 1u)) col = shade_rgb(70, 56, 40, d);
                    else if ((h % 6u) == 0u) col = shade_rgb(52, 74, 46, d);
                    else col = shade_rgb(46, 58, 40, d);
                    break;
                case 17: // FOREST2: autumn birch leaf litter & twigs
                    if ((h % 7u) == 0u) col = shade_rgb(124, 104, 54, d);
                    else if ((h % 11u) == 0u) col = shade_rgb(108, 74, 46, d);
                    else col = shade_rgb(58, 66, 46, d);
                    break;
                case 18: // RUBBLE0: broken plaster, ash & dark slate
                    if ((h % 6u) == 0u) col = shade_rgb(108, 104, 98, d);
                    else if ((h % 9u) == 0u) col = shade_rgb(46, 44, 42, d);
                    else col = shade_rgb(76, 72, 68, d);
                    break;
                case 19: // RUBBLE1: shattered grey concrete chunks
                    if ((h % 5u) == 0u) col = shade_rgb(118, 116, 112, d);
                    else if ((h % 10u) == 0u) col = shade_rgb(48, 48, 48, d);
                    else col = shade_rgb(80, 78, 76, d);
                    break;
                case 20: // RUBBLE2: collapsed red Vinohrady brick & mortar
                    if ((h % 5u) == 0u) col = shade_rgb(132, 70, 56, d);
                    else if ((h % 9u) == 0u) col = shade_rgb(56, 60, 66, d);
                    else col = shade_rgb(84, 76, 70, d);
                    break;
                case 21: { // WATER0: cold rippled river shallows
                    int wave = (((x * 2 + y) & 7) == 0) ? 14 : 0;
                    col = shade_rgb(48, 70, 92, d / 2 + wave);
                    break;
                }
                case 22: { // WATER1: deeper swirling river current
                    int wave = (((x - y * 2) & 7) == 0) ? 12 : ((((x + y) & 7) == 0) ? -8 : 0);
                    col = shade_rgb(38, 58, 80, d / 2 + wave);
                    break;
                }
                case 23: { // ICE0: blue-white fractured winter river ice
                    int crack = (((x * 2 - y * 3) & 15) == 0) ? -22 : 0;
                    col = shade_rgb(156, 176, 194, d / 2 + crack);
                    break;
                }
                case 24: { // ICE1: snow-drifted ridged winter ice
                    int snow = ((h % 5u) == 0u) ? 22 : 0;
                    int seam = (((x - y * 3) & 15) == 0) ? -18 : 0;
                    col = shade_rgb(166, 184, 200, d / 2 + snow + seam);
                    break;
                }
                case 25: // TRENCH_PIT
                case 26: // TRENCH_NS (channel along v: x=7..16)
                case 27: // TRENCH_EW (channel along u: y=7..16)
                case 28: { // TRENCH_HUB
                    bool in_ch = false, in_lip = false;
                    bool ns = (kind == 26 || kind == 28);
                    bool ew = (kind == 27 || kind == 28);
                    if (kind == 25) {
                        in_ch = (x >= 6 && x <= 17 && y >= 6 && y <= 17);
                        in_lip = !in_ch && (x >= 4 && x <= 19 && y >= 4 && y <= 19);
                    } else {
                        if (ns && x >= 7 && x <= 16) in_ch = true;
                        if (ew && y >= 7 && y <= 16) in_ch = true;
                        if (!in_ch) {
                            if (ns && x >= 5 && x <= 18) in_lip = true;
                            if (ew && y >= 5 && y <= 18) in_lip = true;
                        }
                    }
                    if (in_ch) {
                        bool duck = (kind == 26) ? ((y % 3) == 0) : ((kind == 27) ? ((x % 3) == 0) : (((x + y) % 3) == 0));
                        col = duck ? shade_rgb(78, 64, 46, d / 2) : shade_rgb(36, 32, 26, d / 2);
                    } else if (in_lip) {
                        col = (((x + y) & 2) != 0) ? shade_rgb(114, 96, 70, d) : shade_rgb(92, 76, 56, d);
                    } else {
                        col = shade_rgb(70, 62, 48, d);
                    }
                    break;
                }
                case 29: // SLOPE_EARTH: steep hillside exposed clay, roots & dry grass streaks
                    if ((y % 5 == 0) && (h & 1u)) col = shade_rgb(84, 72, 54, d);
                    else if ((h % 7u) == 0u) col = shade_rgb(78, 86, 56, d);
                    else if ((h % 11u) == 0u) col = shade_rgb(108, 96, 74, d);
                    else col = shade_rgb(96, 82, 62, d);
                    break;
                case 30: // SLOPE_ROCK: steep highland limestone scree, strata & moss
                    if ((y % 6 == 0) || ((x + y * 2) % 13 == 0)) col = shade_rgb(66, 66, 64, d);
                    else if ((h % 8u) == 0u) col = shade_rgb(74, 86, 58, d);
                    else if ((h % 6u) == 0u) col = shade_rgb(124, 122, 116, d);
                    else col = shade_rgb(98, 96, 92, d);
                    break;
                case 31: { // CLIFF_EARTH: vertical stratified hillside earth & overhanging turf
                    if (y <= 2) col = shade_rgb(72, 88, 54, d);
                    else if (y <= 4) col = shade_rgb(76, 62, 46, d);
                    else {
                        int st = ((y % 5) == 0) ? -14 : 0;
                        int bot = (y >= 21) ? -22 : 0;
                        col = shade_rgb(100, 84, 64, d + st + bot);
                    }
                    break;
                }
                default: { // CLIFF_STONE: vertical ashlar masonry / limestone cliff face
                    if (y <= 2) {
                        col = shade_rgb(138, 140, 144, d / 2);
                    } else {
                        int row = y / 5;
                        bool mort = ((y % 5) == 0) || (((x + (row & 1) * 4) % 8) == 0);
                        int bot = (y >= 21) ? -20 : 0;
                        col = mort ? shade_rgb(64, 66, 70, d / 2 + bot) : shade_rgb(108, 112, 116, d + bot);
                    }
                    break;
                }
            }
            put_px(a, ox, oy, x, y, sz, sz, col);
        }
    }
}

static void draw_landscape_detail_props(atlas_t* a, int ox0, int oy) {
    // 1. PROP_BOULDER0/1 (16x12): mossy granite fieldstones & split scree
    for (int v = 0; v < 2; v++) {
        int ox = ox0 + v * 20;
        register_rect(a, (v == 0) ? SPR_PROP_BOULDER0 : SPR_PROP_BOULDER1, ox, oy, 16, 12, 8.0f, 10.0f);
        for (int y = 2; y <= 10; y++) {
            for (int x = 1; x <= 14; x++) {
                uint32_t h = hash2d(x, y, (uint32_t)(1901u + v * 37u));
                float d1 = ((float)x - 6.5f) * ((float)x - 6.5f) / 24.0f + ((float)y - 6.8f) * ((float)y - 6.8f) / 14.0f;
                float d2 = ((float)x - 11.0f) * ((float)x - 11.0f) / 14.0f + ((float)y - 7.5f) * ((float)y - 7.5f) / 10.0f;
                bool solid = (v == 0) ? (d1 <= 0.95f || d2 <= 0.85f) : (d1 <= 0.78f || d2 <= 0.95f);
                if (!solid) continue;
                int n = ((int)(h % 9u)) - 4;
                uint32_t col;
                if (y <= 4 && (h % 4u) == 0u) col = shade_rgb(76, 94, 58, n); /* moss cap */
                else if (y <= 5) col = shade_rgb(138, 136, 130, n);
                else if (x < 8) col = shade_rgb(112, 110, 106, n);
                else col = shade_rgb(76, 76, 78, n);
                put_px(a, ox, oy, x, y, 16, 12, col);
            }
        }
        for (int y = 1; y < 11; y++) {
            for (int x = 1; x < 15; x++) {
                if ((get_px(a, ox, oy, x, y, 16, 12) >> 24) == 0u) continue;
                if ((get_px(a, ox, oy, x, y + 1, 16, 12) >> 24) == 0u) {
                    put_px(a, ox, oy, x, y, 16, 12, rgba(38, 40, 42, 255));
                }
            }
        }
    }

    // 2. PROP_LOG0/1 (18x10): fallen silver birch trunk & mossy pine log
    for (int v = 0; v < 2; v++) {
        int ox = ox0 + 40 + v * 22;
        register_rect(a, (v == 0) ? SPR_PROP_LOG0 : SPR_PROP_LOG1, ox, oy, 18, 10, 9.0f, 7.0f);
        for (int i = 0; i < 13; i++) {
            int lx = 2 + i;
            int ly = 4 + ((v == 0) ? (i / 4) : (2 - i / 4));
            for (int dy = -1; dy <= 1; dy++) {
                uint32_t h = hash2d(lx, ly + dy, (uint32_t)(1951u + v * 23u));
                int n = ((int)(h % 9u)) - 4;
                uint32_t col;
                if (v == 0) {
                    bool lent = (dy == 0 && (i % 3 == 1));
                    col = lent ? rgba(48, 46, 44, 255)
                               : ((dy < 0) ? shade_rgb(186, 184, 174, n)
                                           : ((dy == 0) ? shade_rgb(154, 150, 140, n) : shade_rgb(92, 88, 80, n)));
                } else {
                    bool moss = (dy < 0 && (i % 3 == 0));
                    col = moss ? shade_rgb(72, 92, 54, n)
                               : ((dy < 0) ? shade_rgb(106, 84, 62, n)
                                           : ((dy == 0) ? shade_rgb(84, 64, 46, n) : shade_rgb(52, 40, 30, n)));
                }
                put_px(a, ox, oy, lx, ly + dy, 18, 10, col);
            }
        }
        // Cut end heartwood circle
        int ex = 15, ey = (v == 0) ? 7 : 3;
        put_px(a, ox, oy, ex, ey, 18, 10, rgba(164, 134, 94, 255));
        put_px(a, ox, oy, ex, ey - 1, 18, 10, rgba(120, 94, 64, 255));
    }

    // 3. PROP_TALL_GRASS0/1 (16x10): wild meadow sedge/flowers & dry highland heather
    for (int v = 0; v < 2; v++) {
        int ox = ox0 + 84 + v * 20;
        register_rect(a, (v == 0) ? SPR_PROP_TALL_GRASS0 : SPR_PROP_TALL_GRASS1, ox, oy, 16, 10, 8.0f, 8.0f);
        static const int8_t gx[7] = { 2, 4, 6, 8, 10, 12, 13 };
        static const int8_t gt[7] = { 4, 2, 3, 1, 3, 2, 5 };
        for (int k = 0; k < 7; k++) {
            int x = gx[k], top = gt[k];
            for (int y = top; y <= 8; y++) {
                int bend = (y <= top + 1) ? ((k & 1) ? 1 : -1) : 0;
                uint32_t col;
                if (v == 0) {
                    col = (y <= top + 1) ? rgba(112, 126, 74, 255) : rgba(72, 88, 52, 255);
                } else {
                    col = (y <= top + 1) ? rgba(142, 124, 72, 255) : rgba(92, 84, 54, 255);
                }
                put_px(a, ox, oy, x + bend, y, 16, 10, col);
            }
            if (v == 0 && (k == 1 || k == 5)) {
                put_px(a, ox, oy, x, top, 16, 10, rgba(206, 200, 152, 255)); /* tiny wildflower */
            } else if (v == 1 && (k == 2 || k == 4)) {
                put_px(a, ox, oy, x, top, 16, 10, rgba(138, 104, 118, 255)); /* muted heather bloom */
            }
        }
    }

    // 4. PROP_HAYSTACK (18x14, ox=ox0+124): domed rural straw haystack with center pole
    {
        int ox = ox0 + 124;
        register_rect(a, SPR_PROP_HAYSTACK, ox, oy, 18, 14, 9.0f, 12.0f);
        put_px(a, ox, oy, 8, 1, 18, 14, rgba(84, 68, 48, 255));
        put_px(a, ox, oy, 8, 2, 18, 14, rgba(84, 68, 48, 255));
        for (int y = 3; y <= 12; y++) {
            float t = (float)(y - 3) / 9.0f;
            float hw = 2.0f + 5.6f * sqrtf(t);
            for (int x = 1; x <= 16; x++) {
                if (fabsf((float)x - 8.5f) > hw) continue;
                uint32_t h = hash2d(x, y, 1993u);
                int n = ((int)(h % 13u)) - 6;
                int side = (x < 9) ? 14 : -18;
                int top_l = (y < 7) ? 10 : -8;
                uint32_t col = shade_rgb(154, 134, 78, side + top_l + n);
                if (y == 12) col = shade_rgb(88, 76, 46, n);
                put_px(a, ox, oy, x, y, 18, 14, col);
            }
        }
    }

    // 5. PROP_STONE_WALL (22x12, ox=ox0+146): low mossy dry-stacked fieldstone terrace wall
    {
        int ox = ox0 + 146;
        register_rect(a, SPR_PROP_STONE_WALL, ox, oy, 22, 12, 11.0f, 9.0f);
        for (int i = 0; i < 16; i++) {
            int wx = 3 + i;
            int wy = 4 + (i / 4);
            for (int dy = 0; dy < 5; dy++) {
                uint32_t h = hash2d(wx, wy + dy, 2011u);
                int n = ((int)(h % 11u)) - 5;
                bool seam = (dy == 2 && (i % 4 == 0)) || ((i % 4 == 3) && dy > 0);
                uint32_t col;
                if (dy == 0) col = ((h % 3u) == 0u) ? shade_rgb(76, 94, 58, n) : shade_rgb(142, 140, 134, n);
                else if (seam) col = rgba(52, 54, 56, 255);
                else if (dy == 4) col = shade_rgb(64, 66, 68, n);
                else col = shade_rgb(108, 110, 112, n);
                put_px(a, ox, oy, wx, wy + dy, 22, 12, col);
            }
        }
    }

    // 6. PROP_BRIDGE_POST (8x12, ox=ox0+172): stone/timber bridge side bollard
    {
        int ox = ox0 + 172;
        register_rect(a, SPR_PROP_BRIDGE_POST, ox, oy, 8, 12, 4.0f, 10.0f);
        for (int y = 2; y <= 10; y++) {
            put_px(a, ox, oy, 2, y, 8, 12, (y == 2) ? rgba(164, 166, 168, 255) : rgba(124, 120, 112, 255));
            put_px(a, ox, oy, 3, y, 8, 12, (y == 2) ? rgba(154, 156, 158, 255) : rgba(108, 104, 96, 255));
            put_px(a, ox, oy, 4, y, 8, 12, (y == 2) ? rgba(124, 126, 128, 255) : rgba(78, 76, 72, 255));
            put_px(a, ox, oy, 5, y, 8, 12, rgba(46, 46, 48, 255));
        }
        put_px(a, ox, oy, 2, 5, 8, 12, rgba(56, 58, 62, 255)); /* iron band */
        put_px(a, ox, oy, 3, 5, 8, 12, rgba(56, 58, 62, 255));
        put_px(a, ox, oy, 4, 5, 8, 12, rgba(42, 44, 48, 255));
    }
}

static inline uint8_t hq_clamp_u8(int v) {
    if (v < 0) return 0u;
    if (v > 255) return 255u;
    return (uint8_t)v;
}

static void draw_hq_building(atlas_t* a, sprite_id_t id, int ox, int oy, int stage) {
    const int sw = 56;
    const int sh = 44;
    const int cx = sw / 2;       /* 28 */
    const int base_y = sh - 4;   /* 40 */
    const int half_w = 24;
    const int half_h = 12;
    const int wall_h = 15;

    register_rect(a, id, ox, oy, sw, sh, (float)cx, (float)(base_y - half_h));

    // 1. Heavy reinforced concrete walls (bright-neutral slate so faction tint reads vividly)
    for (int dx = -half_w; dx <= half_w; dx++) {
        int px = cx + dx;
        int adx = abs(dx);
        int bot_y = base_y - (adx / 2);
        int lh = wall_h;
        if (stage == 2) {
            uint32_t jh = hash2d(dx + 71, 19, 3137u);
            int drop = 5 + (int)(jh % 8u);
            lh = wall_h - drop;
            if (lh < 4) lh = 4;
        }
        bool right_face = (dx > 0);
        for (int dy = 0; dy < lh; dy++) {
            int py = bot_y - dy;
            if (py < 2 || py >= sh) continue;
            uint32_t nh = hash2d(px, py, 2903u);
            int shade = right_face ? -26 : 12;
            if ((nh % 11u) == 0u) shade -= 8;
            if (dy <= 2) shade -= 14; /* heavy plinth */
            if (dy == lh - 1) shade += 16; /* armored cornice */
            if (stage >= 1 && (hash2d(px / 2, py / 2, 4111u) % 7u) == 0u) shade -= 30; /* blast scorch */

            uint8_t cr = hq_clamp_u8(152 + shade);
            uint8_t cg = hq_clamp_u8(156 + shade);
            uint8_t cb = hq_clamp_u8(150 + shade);
            // Sandbagged bastion collar at lower wall
            if (dy >= 1 && dy <= 4 && adx < half_w - 2) {
                int sbs = right_face ? -18 : 10;
                if (((px + dy * 2) % 4) == 0) sbs -= 12;
                cr = hq_clamp_u8(146 + sbs);
                cg = hq_clamp_u8(134 + sbs);
                cb = hq_clamp_u8(104 + sbs);
            }
            // Armored observation slit embrasures
            if (dy >= 8 && dy <= 10 && adx >= 4 && adx <= 18 && ((adx % 6) >= 1 && (adx % 6) <= 3)) {
                cr = 26; cg = 30; cb = 34;
            }
            // Central steel command gate on left-front face
            if (dx >= -14 && dx <= -8 && dy >= 2 && dy <= 9) {
                cr = 46; cg = 50; cb = 54;
                if (dx == -11) { cr = 28; cg = 30; cb = 34; }
            }
            put_px(a, ox, oy, px, py, sw, sh, rgba(cr, cg, cb, 255));
        }
    }

    // 2. Reinforced flat bunker roof deck + tactical chevron emblem
    if (stage < 2) {
        int roof_cy = base_y - wall_h - half_h;
        for (int dy = -half_h; dy <= half_h; dy++) {
            int span = half_w - abs(dy) * 2;
            for (int dx = -span; dx <= span; dx++) {
                int px = cx + dx;
                int py = roof_cy + dy + half_h;
                if (px < 1 || px >= sw - 1 || py < 1 || py >= sh - 1) continue;
                bool rim = (abs(dx) >= span - 2 || abs(dy) >= half_h - 1);
                bool damaged_hole = (stage == 1 && (dx * dx + dy * dy * 4) < 36 && ((dx + dy) & 1) == 0);
                if (damaged_hole) {
                    put_px(a, ox, oy, px, py, sw, sh, rgba(38, 36, 34, 255));
                } else if (rim) {
                    put_px(a, ox, oy, px, py, sw, sh, rgba(176, 180, 174, 255));
                } else {
                    int n = (int)(hash2d(px, py, 3307u) % 9u) - 4;
                    put_px(a, ox, oy, px, py, sw, sh, rgba(hq_clamp_u8(116 + n), hq_clamp_u8(120 + n), hq_clamp_u8(118 + n), 255));
                }
            }
        }
        // Raised command cupola / communications penthouse
        for (int dy = -4; dy <= 3; dy++) {
            for (int dx = -8; dx <= 8; dx++) {
                if (abs(dx) + abs(dy) * 2 > 10) continue;
                int px = cx + dx, py = roof_cy + half_h - 3 + dy;
                if (px < 1 || px >= sw - 1 || py < 1 || py >= sh - 1) continue;
                uint8_t v = (dy < 0) ? 186u : ((dx > 0) ? 118u : 154u);
                put_px(a, ox, oy, px, py, sw, sh, rgba(v, v, hq_clamp_u8((int)v - 4), 255));
            }
        }
        // Bright tactical star/cross roof beacon (high contrast)
        for (int k = -3; k <= 3; k++) {
            put_px(a, ox, oy, cx + k, roof_cy + half_h - 3, sw, sh, rgba(242, 240, 224, 255));
            put_px(a, ox, oy, cx,     roof_cy + half_h - 3 + k / 2, sw, sh, rgba(242, 240, 224, 255));
        }
        // Twin radio mast & fluttering command flag pennant
        int mast_x = cx - 4;
        int mast_bot = roof_cy + half_h - 4;
        int mast_top = (stage == 0) ? 2 : 6;
        for (int py = mast_top; py <= mast_bot; py++) {
            put_px(a, ox, oy, mast_x, py, sw, sh, rgba(210, 214, 218, 255));
        }
        // Antenna crossbars
        if (stage == 0) {
            for (int dx = -3; dx <= 3; dx++) {
                put_px(a, ox, oy, mast_x + dx, mast_top + 2, sw, sh, rgba(226, 230, 234, 255));
            }
        }
        // Command pennant flag
        for (int fy = 0; fy < 4; fy++) {
            int flen = 8 - fy;
            for (int fx = 1; fx <= flen; fx++) {
                uint8_t br = (fx < 3) ? 248u : 228u;
                put_px(a, ox, oy, mast_x + fx, mast_top + fy, sw, sh, rgba(br, br, br, 255));
            }
        }
        // Secondary dish/mast on east roof corner
        int m2x = cx + 9;
        for (int py = mast_top + 4; py <= mast_bot + 2; py++) {
            put_px(a, ox, oy, m2x, py, sw, sh, rgba(180, 186, 190, 255));
        }
        put_px(a, ox, oy, m2x - 1, mast_top + 4, sw, sh, rgba(220, 224, 228, 255));
        put_px(a, ox, oy, m2x + 1, mast_top + 4, sw, sh, rgba(220, 224, 228, 255));
    } else {
        // Stage 2 SHELL: blasted interior rubble & snapped radio mast
        int floor_y = base_y - half_h + 2;
        for (int dy = -6; dy <= 6; dy++) {
            for (int dx = -14; dx <= 14; dx++) {
                if (abs(dx) + abs(dy) * 2 > 16) continue;
                uint32_t h = hash2d(cx + dx, floor_y + dy, 4909u);
                uint8_t v = ((h & 3u) == 0u) ? 74u : 46u;
                put_px(a, ox, oy, cx + dx, floor_y + dy, sw, sh, rgba(v, v, v, 255));
            }
        }
        for (int k = 0; k < 8; k++) {
            put_px(a, ox, oy, cx - 4 + k / 2, floor_y - 2 - k, sw, sh, rgba(160, 162, 166, 255));
        }
    }
}

// 2x2 Military Barracks (56x44 x 3 stages): drill-hall, arched portico, sandbag guardhouse, pitched slate roof & flag mast
static void draw_barracks_building(atlas_t* a, sprite_id_t id, int ox, int oy, int stage) {
    const int sw = 56, sh = 44;
    const int cx = 28;
    const int base_y = 40;
    const int half_w = 24;
    const int half_h = 12;
    const int wall_h = 14;
    register_rect(a, id, ox, oy, sw, sh, (float)cx, (float)(base_y - half_h));

    // 1. Stone/khaki military barracks walls with two rows of tall regimental windows & arched portico
    for (int dx = -half_w; dx <= half_w; dx++) {
        int px = cx + dx;
        int adx = abs(dx);
        int bot_y = base_y - (adx / 2);
        int lh = wall_h;
        if (stage == 2) {
            uint32_t jh = hash2d(dx + 53, 31, 5107u);
            lh = wall_h - (4 + (int)(jh % 7u));
            if (lh < 4) lh = 4;
        }
        bool right_face = (dx > 0);
        for (int dy = 0; dy < lh; dy++) {
            int py = bot_y - dy;
            if (py < 2 || py >= sh) continue;
            uint32_t nh = hash2d(px, py, 5171u);
            int shade = (right_face ? -26 : 10) + ((int)(nh % 7u) - 3);
            if (dy <= 2) shade -= 12; /* heavy stone foundation */
            if (dy == 6 || dy == lh - 1) shade += 16; /* floor belt & cornice */
            if (stage >= 1 && (hash2d(px / 2, py / 2, 5233u) % 7u) == 0u) shade -= 28;

            uint8_t cr = hq_clamp_u8(146 + shade);
            uint8_t cg = hq_clamp_u8(140 + shade);
            uint8_t cb = hq_clamp_u8(116 + shade);

            // Sandbagged guard post at front corner (|dx| <= 4, dy <= 4)
            if (adx <= 4 && dy >= 1 && dy <= 4) {
                int sbs = (right_face ? -16 : 8) + (((px + dy * 2) % 3 == 0) ? -10 : 0);
                cr = hq_clamp_u8(142 + sbs);
                cg = hq_clamp_u8(128 + sbs);
                cb = hq_clamp_u8(98 + sbs);
            }
            // Arched regimental main doorway portico on left-front wall (dx in -15..-10)
            if (dx >= -15 && dx <= -10 && dy >= 1 && dy <= 8) {
                if (dx == -15 || dx == -10 || dy == 8) {
                    cr = 176; cg = 170; cb = 152; /* stone arch surround */
                } else {
                    cr = 32; cg = 34; cb = 36;    /* shadowed drill-hall entry */
                }
            } else if ((dy == 3 || dy == 4 || dy == 9 || dy == 10) && adx >= 5 && adx <= 21 && ((adx % 4) < 2)) {
                if (stage == 2 && dy <= 4 && (nh & 3u) == 0u) { cr = 222; cg = 98; cb = 32; }
                else if (stage >= 1) { cr = 24; cg = 24; cb = 26; }
                else { cr = right_face ? 30 : 46; cg = right_face ? 38 : 56; cb = right_face ? 44 : 64; }
            }
            put_px(a, ox, oy, px, py, sw, sh, rgba(cr, cg, cb, 255));
        }
    }

    // 2. Pitched olive-slate military roof with ridge cupola vent & regimental flag mast
    if (stage < 2) {
        int roof_base = base_y - wall_h;
        for (int dy = -half_h; dy <= half_h; dy++) {
            int max_x = half_w - abs(dy) * 2;
            for (int dx = -max_x; dx <= max_x; dx++) {
                int px = cx + dx;
                int dist_edge = max_x - abs(dx);
                int lift = (dist_edge * 7) / half_w;
                if (lift > 5) lift = 5;
                int py = roof_base - half_h + dy - lift;
                if (py < 2 || py >= sh - 1) continue;
                uint32_t h = hash2d(px, py, 5309u);
                if (stage == 1 && dx >= -6 && dx <= 4 && dy >= -2 && dy <= 2 && (h % 3u) != 0u) {
                    put_px(a, ox, oy, px, py, sw, sh, ((dx + dy) & 1) ? rgba(28, 24, 22, 255) : rgba(78, 56, 38, 255));
                    continue;
                }
                int rsh = (dx < 0 ? 10 : -12) + ((dy & 1) ? -5 : 4) + ((int)(h % 7u) - 3);
                put_px(a, ox, oy, px, py, sw, sh, shade_rgb(76, 84, 72, rsh));
            }
        }
        // Central roof chevron emblem & ventilation ridge
        int rcy = roof_base - half_h - 4;
        for (int dx = -5; dx <= 5; dx++) {
            put_px(a, ox, oy, cx + dx, rcy,     sw, sh, rgba(164, 168, 158, 255));
            put_px(a, ox, oy, cx + dx, rcy + 1, sw, sh, rgba(108, 114, 106, 255));
        }
        // White infantry chevron stripe on roof
        for (int k = 0; k <= 3; k++) {
            put_px(a, ox, oy, cx - k, rcy + 2 + k / 2, sw, sh, rgba(238, 236, 218, 255));
            put_px(a, ox, oy, cx + k, rcy + 2 + k / 2, sw, sh, rgba(238, 236, 218, 255));
        }
        // Regimental flag mast on front-right roof corner
        int mx = cx + 8;
        int m_top = (stage == 0) ? 3 : 8;
        for (int y = m_top; y <= rcy + 4; y++) put_px(a, ox, oy, mx, y, sw, sh, rgba(202, 206, 208, 255));
        for (int fy = 0; fy < 3; fy++) {
            for (int fx = 1; fx <= 7 - fy; fx++) {
                put_px(a, ox, oy, mx + fx, m_top + fy, sw, sh, rgba(234, 232, 216, 255));
            }
        }
    } else {
        int floor_y = base_y - half_h + 1;
        for (int dy = -6; dy <= 6; dy++) {
            for (int dx = -15; dx <= 15; dx++) {
                if (abs(dx) + abs(dy) * 2 > 17) continue;
                uint32_t h = hash2d(cx + dx, floor_y + dy, 5413u);
                uint32_t c = ((h % 11u) == 0u) ? rgba(216, 94, 30, 255) : rgba(38, 34, 32, 255);
                put_px(a, ox, oy, cx + dx, floor_y + dy, sw, sh, c);
            }
        }
    }
    for (int y = 1; y < sh - 1; y++) {
        for (int x = 1; x < sw - 1; x++) {
            if ((get_px(a, ox, oy, x, y, sw, sh) >> 24) == 0u) continue;
            bool edge = (get_px(a, ox, oy, x - 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x + 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x, y - 1, sw, sh) >> 24) == 0u;
            if (edge) put_px(a, ox, oy, x, y, sw, sh, rgba(26, 28, 30, 255));
        }
    }
}

// 2x2 Heavy Tank Factory (56x46 x 3 stages): armored concrete/brick hall, twin vehicle bay doors, gantry crane, sawtooth roof & twin stacks
static void draw_tank_factory_building(atlas_t* a, sprite_id_t id, int ox, int oy, int stage) {
    const int sw = 56, sh = 46;
    const int cx = 28;
    const int base_y = 42;
    const int half_w = 24;
    const int half_h = 12;
    const int wall_h = 17;
    register_rect(a, id, ox, oy, sw, sh, (float)cx, (float)(base_y - half_h));

    // 1. Heavy steel-ribbed concrete & brick assembly walls + twin wide armored tank bay doors
    for (int dx = -half_w; dx <= half_w; dx++) {
        int px = cx + dx;
        int adx = abs(dx);
        int bot_y = base_y - (adx / 2);
        int lh = wall_h;
        if (stage == 2) {
            uint32_t jh = hash2d(dx + 83, 47, 6101u);
            lh = wall_h - (5 + (int)(jh % 8u));
            if (lh < 5) lh = 5;
        }
        bool right_face = (dx > 0);
        for (int dy = 0; dy < lh; dy++) {
            int py = bot_y - dy;
            if (py < 2 || py >= sh) continue;
            uint32_t nh = hash2d(px, py, 6197u);
            int shade = (right_face ? -28 : 10) + ((int)(nh % 9u) - 4);
            if (dy <= 3) shade -= 14;
            if (dy == lh - 1) shade += 14;
            if ((adx % 8) == 0) shade += 12; /* reinforced concrete structural buttress */
            if (stage >= 1 && (hash2d(px / 2, py / 2, 6229u) % 7u) == 0u) shade -= 30;

            uint8_t cr = hq_clamp_u8(126 + shade);
            uint8_t cg = hq_clamp_u8(124 + shade);
            uint8_t cb = hq_clamp_u8(118 + shade);
            // Red-brick industrial upper wall course
            if (dy >= 9 && dy <= 14) {
                cr = hq_clamp_u8(128 + shade);
                cg = hq_clamp_u8(84 + shade);
                cb = hq_clamp_u8(68 + shade);
            }

            // Twin tall heavy armored tank bay doors on left-front wall (-20..-13 and -10..-3)
            bool bay1 = (dx >= -20 && dx <= -13 && dy >= 1 && dy <= 10);
            bool bay2 = (dx >= -10 && dx <= -3  && dy >= 1 && dy <= 10);
            if (bay1 || bay2) {
                if (dy == 10) {
                    /* Yellow/black industrial caution lintel stripe! */
                    bool yel = ((px & 1) == 0);
                    cr = yel ? 216 : 36; cg = yel ? 172 : 36; cb = yel ? 54 : 38;
                } else if (dy == 9) {
                    cr = 62; cg = 66; cb = 72; /* steel roller shutter lip */
                } else {
                    /* Deep shadowed tank assembly bay interior with armored silhouette glint */
                    bool glint = (dy >= 3 && dy <= 5 && ((dx == -17 || dx == -16 || dx == -7 || dx == -6)));
                    cr = glint ? 74 : 24; cg = glint ? 78 : 26; cb = glint ? 74 : 30;
                }
            } else if (right_face && dy >= 5 && dy <= 12 && (adx % 6) >= 2 && (adx % 6) <= 4) {
                // Tall industrial factory windows on right wall
                if (stage == 2 && dy <= 7 && (nh & 3u) == 0u) { cr = 228; cg = 100; cb = 32; }
                else if (stage >= 1) { cr = 22; cg = 22; cb = 24; }
                else { cr = 40; cg = 50; cb = 58; }
            }
            put_px(a, ox, oy, px, py, sw, sh, rgba(cr, cg, cb, 255));
        }
    }

    // 2. Sawtooth industrial skylight roof + overhead yellow-steel gantry crane beam + twin heavy smokestacks
    if (stage < 2) {
        int roof_base = base_y - wall_h;
        for (int dy = -half_h; dy <= half_h; dy++) {
            int max_x = half_w - abs(dy) * 2;
            for (int dx = -max_x; dx <= max_x; dx++) {
                int px = cx + dx;
                int tooth = ((dx + 24) % 8);
                int lift = (tooth < 5) ? tooth : (8 - tooth);
                int py = roof_base - half_h + dy - lift;
                if (py < 2 || py >= sh - 1) continue;
                uint32_t h = hash2d(px, py, 6311u);
                if (stage == 1 && dx >= -5 && dx <= 5 && dy >= -2 && dy <= 2 && (h % 3u) != 0u) {
                    put_px(a, ox, oy, px, py, sw, sh, ((dx + dy) & 1) ? rgba(28, 24, 22, 255) : rgba(74, 56, 42, 255));
                    continue;
                }
                if (tooth == 4) {
                    put_px(a, ox, oy, px, py, sw, sh, rgba(124, 144, 158, 255)); /* bright skylight glass */
                    continue;
                }
                int rsh = (dx < 0 ? 8 : -12) + ((int)(h % 9u) - 4);
                put_px(a, ox, oy, px, py, sw, sh, shade_rgb(70, 74, 80, rsh));
            }
        }
        // Overhead yellow-ochre steel gantry crane beam projecting over front bay apron
        int gy = roof_base - 1;
        for (int gx = cx - 21; gx <= cx - 2; gx++) {
            put_px(a, ox, oy, gx, gy,     sw, sh, rgba(206, 164, 62, 255));
            put_px(a, ox, oy, gx, gy + 1, sw, sh, rgba(128, 100, 38, 255));
        }
        // Twin industrial smokestacks on rear-right & rear-left corners
        int stacks[2] = { cx - 10, cx + 10 };
        for (int si = 0; si < 2; si++) {
            int stx = stacks[si];
            int st_top = (stage == 0) ? (si == 0 ? 1 : 3) : 9;
            for (int y = st_top; y <= roof_base - 4; y++) {
                int hw = (y < st_top + 6) ? 1 : 2;
                for (int dx = -hw; dx <= hw; dx++) {
                    uint32_t c = (y <= st_top + 1) ? rgba(44, 44, 46, 255)
                               : ((dx <= 0) ? rgba(124, 72, 58, 255) : rgba(84, 48, 40, 255));
                    put_px(a, ox, oy, stx + dx, y, sw, sh, c);
                }
            }
        }
    } else {
        int floor_y = base_y - half_h + 1;
        for (int dy = -6; dy <= 6; dy++) {
            for (int dx = -16; dx <= 16; dx++) {
                if (abs(dx) + abs(dy) * 2 > 18) continue;
                uint32_t h = hash2d(cx + dx, floor_y + dy, 6421u);
                uint32_t c = ((h % 10u) == 0u) ? rgba(226, 98, 30, 255) : rgba(36, 32, 32, 255);
                put_px(a, ox, oy, cx + dx, floor_y + dy, sw, sh, c);
            }
        }
        // Snapped twin smokestack stubs
        for (int y = 16; y <= base_y - 14; y++) {
            for (int dx = -2; dx <= 1; dx++) {
                put_px(a, ox, oy, cx - 10 + dx, y, sw, sh, (dx <= 0) ? rgba(96, 56, 46, 255) : rgba(62, 38, 32, 255));
            }
        }
    }
    for (int y = 1; y < sh - 1; y++) {
        for (int x = 1; x < sw - 1; x++) {
            if ((get_px(a, ox, oy, x, y, sw, sh) >> 24) == 0u) continue;
            bool edge = (get_px(a, ox, oy, x - 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x + 1, y, sw, sh) >> 24) == 0u ||
                        (get_px(a, ox, oy, x, y - 1, sw, sh) >> 24) == 0u;
            if (edge) put_px(a, ox, oy, x, y, sw, sh, rgba(24, 26, 28, 255));
        }
    }
}

// 4 new urban street detail props (y=816): Streetlamp, Barricade, Kiosk, Town-Square Fountain
static void draw_urban_detail_props(atlas_t* a, int ox0, int oy) {
    // 1. SPR_PROP_STREETLAMP (12x22 at ox0, pivot (6, 20)): cast-iron Prague lamp post + warm lantern
    int ox = ox0;
    register_rect(a, SPR_PROP_STREETLAMP, ox, oy, 12, 22, 6.0f, 20.0f);
    for (int dx = -2; dx <= 2; dx++) put_px(a, ox, oy, 6 + dx, 20, 12, 22, rgba(28, 30, 32, 160));
    for (int y = 16; y <= 19; y++) {
        put_px(a, ox, oy, 5, y, 12, 22, rgba(64, 68, 72, 255));
        put_px(a, ox, oy, 6, y, 12, 22, rgba(44, 48, 52, 255));
    }
    for (int y = 5; y <= 15; y++) {
        put_px(a, ox, oy, 5, y, 12, 22, rgba(56, 62, 66, 255));
        put_px(a, ox, oy, 6, y, 12, 22, rgba(36, 40, 44, 255));
    }
    // Ornate curved bracket + lantern cap & glowing amber glass
    put_px(a, ox, oy, 4, 4, 12, 22, rgba(50, 56, 60, 255));
    put_px(a, ox, oy, 5, 3, 12, 22, rgba(50, 56, 60, 255));
    put_px(a, ox, oy, 6, 3, 12, 22, rgba(72, 78, 82, 255));
    put_px(a, ox, oy, 7, 4, 12, 22, rgba(50, 56, 60, 255));
    put_px(a, ox, oy, 4, 5, 12, 22, rgba(236, 194, 96, 255));
    put_px(a, ox, oy, 5, 5, 12, 22, rgba(252, 228, 146, 255));
    put_px(a, ox, oy, 6, 5, 12, 22, rgba(252, 228, 146, 255));
    put_px(a, ox, oy, 7, 5, 12, 22, rgba(220, 174, 82, 255));
    put_px(a, ox, oy, 5, 6, 12, 22, rgba(236, 194, 96, 255));
    put_px(a, ox, oy, 6, 6, 12, 22, rgba(212, 166, 76, 255));
    put_px(a, ox, oy, 5, 2, 12, 22, rgba(44, 48, 52, 255));

    // 2. SPR_PROP_BARRICADE (26x16 at ox0+16, pivot (13, 12)): urban sandbags + timber beams + steel spikes
    ox = ox0 + 16;
    register_rect(a, SPR_PROP_BARRICADE, ox, oy, 26, 16, 13.0f, 12.0f);
    for (int x = 3; x <= 22; x++) {
        int y0 = 11 - (abs(x - 13) / 4);
        put_px(a, ox, oy, x, y0 + 2, 26, 16, rgba(28, 28, 30, 150));
        // Lower cobble & sandbag rampart
        for (int dy = 0; dy <= 3; dy++) {
            uint32_t h = hash2d(x, y0 - dy, 7103u);
            uint32_t c = ((x + dy * 2) % 4 == 0) ? rgba(92, 84, 68, 255)
                       : ((h & 1u) ? rgba(138, 124, 96, 255) : rgba(114, 102, 78, 255));
            put_px(a, ox, oy, x, y0 - dy, 26, 16, c);
        }
    }
    // Overturned heavy timber planks & dark steel cheval-de-frise spikes
    for (int x = 5; x <= 20; x++) {
        int y = 6 + (x - 5) / 5;
        put_px(a, ox, oy, x, y,     26, 16, rgba(112, 84, 54, 255));
        put_px(a, ox, oy, x, y + 1, 26, 16, rgba(72, 52, 34, 255));
    }
    for (int k = 0; k < 4; k++) {
        int sx = 6 + k * 4;
        for (int d = 0; d < 4; d++) {
            put_px(a, ox, oy, sx + d, 3 + d, 26, 16, rgba(84, 90, 96, 255));
            put_px(a, ox, oy, sx + 3 - d, 3 + d, 26, 16, rgba(52, 56, 62, 255));
        }
    }

    // 3. SPR_PROP_KIOSK (22x22 at ox0+46, pivot (11, 18)): Prague octagonal newsstand with awning & verdigris cupola
    ox = ox0 + 46;
    register_rect(a, SPR_PROP_KIOSK, ox, oy, 22, 22, 11.0f, 18.0f);
    for (int dx = -6; dx <= 6; dx++) {
        int bot_y = 18 - abs(dx) / 3;
        bool left = (dx <= 0);
        for (int dy = 0; dy <= 9; dy++) {
            int py = bot_y - dy;
            uint32_t c;
            if (dy <= 3) {
                c = left ? rgba(88, 66, 48, 255) : rgba(62, 46, 34, 255); /* dark timber paneling */
            } else if (dy <= 7 && abs(dx) <= 4) {
                c = left ? rgba(214, 186, 124, 255) : rgba(142, 124, 92, 255); /* warm display window */
            } else if (dy == 8) {
                c = ((dx & 1) == 0) ? rgba(154, 58, 52, 255) : rgba(220, 212, 192, 255); /* striped awning */
            } else {
                c = left ? rgba(112, 86, 62, 255) : rgba(76, 58, 42, 255);
            }
            put_px(a, ox, oy, 11 + dx, py, 22, 22, c);
        }
    }
    // Verdigris copper dome cap + spire finial
    for (int dy = 0; dy <= 5; dy++) {
        int hw = 6 - dy;
        for (int dx = -hw; dx <= hw; dx++) {
            uint32_t c = (dx <= 0) ? rgba(78, 124, 108, 255) : rgba(52, 88, 76, 255);
            put_px(a, ox, oy, 11 + dx, 8 - dy, 22, 22, c);
        }
    }
    put_px(a, ox, oy, 11, 2, 22, 22, rgba(212, 196, 134, 255));

    // 4. SPR_PROP_FOUNTAIN (26x18 at ox0+72, pivot (13, 14)): stone plaza fountain basin with water & pedestal spray
    ox = ox0 + 72;
    register_rect(a, SPR_PROP_FOUNTAIN, ox, oy, 26, 18, 13.0f, 14.0f);
    for (int dy = -5; dy <= 5; dy++) {
        for (int dx = -10; dx <= 10; dx++) {
            float nx = (float)dx / 10.0f;
            float ny = (float)dy / 5.0f;
            float d2 = nx * nx + ny * ny;
            if (d2 > 1.0f) continue;
            int px = 13 + dx, py = 12 + dy;
            if (d2 > 0.68f) {
                /* Carved stone basin rim + lower wall */
                int shd = (dy < 0 ? 14 : -14) + (dx < 0 ? 10 : -10);
                put_px(a, ox, oy, px, py, 26, 18, shade_rgb(154, 152, 144, shd));
                if (dy > 1) put_px(a, ox, oy, px, py + 1, 26, 18, shade_rgb(112, 110, 104, shd));
            } else {
                /* Shimmering cool fountain water */
                uint32_t h = hash2d(px, py, 7309u);
                uint32_t c = ((h % 5u) == 0u) ? rgba(164, 212, 232, 255) : rgba(72, 126, 156, 255);
                put_px(a, ox, oy, px, py, 26, 18, c);
            }
        }
    }
    // Central carved stone pedestal + foaming white water spray
    for (int y = 5; y <= 11; y++) {
        put_px(a, ox, oy, 12, y, 26, 18, rgba(168, 166, 158, 255));
        put_px(a, ox, oy, 13, y, 26, 18, rgba(128, 126, 120, 255));
    }
    put_px(a, ox, oy, 11, 7, 26, 18, rgba(154, 152, 144, 255));
    put_px(a, ox, oy, 14, 7, 26, 18, rgba(118, 116, 110, 255));
    put_px(a, ox, oy, 12, 3, 26, 18, rgba(226, 244, 252, 255));
    put_px(a, ox, oy, 13, 3, 26, 18, rgba(206, 234, 248, 255));
    put_px(a, ox, oy, 11, 4, 26, 18, rgba(196, 228, 244, 235));
    put_px(a, ox, oy, 14, 4, 26, 18, rgba(182, 218, 238, 235));
    put_px(a, ox, oy, 12, 4, 26, 18, rgba(240, 250, 255, 255));
    put_px(a, ox, oy, 13, 4, 26, 18, rgba(226, 244, 252, 255));
}

void atlas_generate(atlas_t* a) {
    memset(a, 0, sizeof(*a));

    // Row 0 (y=2): Flat 32x16 terrain tiles — Somber Central-European overcast palette
    draw_flat_tile(a, SPR_TILE_GRASS0,  2 + 0 * 34, 2,  76,  92,  62, 0, 11u);
    draw_flat_tile(a, SPR_TILE_GRASS1,  2 + 1 * 34, 2,  70,  86,  58, 0, 23u);
    draw_flat_tile(a, SPR_TILE_ROAD0,   2 + 2 * 34, 2,  84,  86,  88, 1, 37u);
    draw_flat_tile(a, SPR_TILE_ROAD1,   2 + 3 * 34, 2,  78,  80,  82, 1, 41u);
    draw_flat_tile(a, SPR_TILE_SAND,    2 + 4 * 34, 2, 126, 118,  94, 0, 53u);
    draw_flat_tile(a, SPR_TILE_MUD,     2 + 5 * 34, 2,  66,  54,  42, 3, 67u);
    draw_flat_tile(a, SPR_TILE_WATER,   2 + 6 * 34, 2,  42,  62,  84, 2, 79u);
    draw_flat_tile(a, SPR_TILE_DEPOT,   2 + 7 * 34, 2,  98, 102, 100, 4, 89u);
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

    // Row 6 (y=132..174): Baked Semplice Regular 8px 1-bit pixel font (95 ASCII glyphs)
    blit_semplice8_font(a, 2, 132);

    // Row 7 (y=178..204): M3A Terrains, Birches/Pines/Oaks/Lindens, Stumps, Walls, Scrap & Icons
    draw_m3a_flat_tile(a, SPR_TILE_FOREST_FLOOR,   2, 178, 0, 601u);
    draw_m3a_flat_tile(a, SPR_TILE_RUBBLE,        36, 178, 1, 613u);
    draw_m3a_flat_tile(a, SPR_TILE_TRENCH,        70, 178, 2, 631u);
    draw_m3a_flat_tile(a, SPR_TILE_ICE,          104, 178, 3, 647u);
    draw_tree_sprite(a, SPR_TREE_BIRCH,          138, 178, 0);
    draw_tree_sprite(a, SPR_TREE_PINE,           162, 178, 1);
    draw_tree_sprite(a, SPR_TREE_OAK,            186, 178, 2);
    draw_tree_sprite(a, SPR_TREE_LINDEN,         210, 178, 3);
    draw_stump_and_props(a,                      234, 178);
    draw_m3a_icons(a,                            386, 178);

    // Row 8 (y=208..216): MG (7x8 x 24, step 9) & Sniper (6x8 x 24, step 8)
    for (int d = 0; d < 8; d++) {
        draw_specialist_infantry(a, (sprite_id_t)(SPR_MG_WALK0_BASE + d),       2 + d * 9,        208, d, 0, 0);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_MG_WALK1_BASE + d),       2 + (d + 8) * 9,  208, d, 1, 0);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_MG_CRAWL_BASE + d),       2 + (d + 16) * 9, 208, d, 2, 0);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_SNIPER_WALK0_BASE + d), 224 + d * 8,        208, d, 0, 1);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_SNIPER_WALK1_BASE + d), 224 + (d + 8) * 8,  208, d, 1, 1);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_SNIPER_CRAWL_BASE + d), 224 + (d + 16) * 8, 208, d, 2, 1);
    }

    // Row 9 (y=220..228): Medic (6x8 x 24, step 8)
    for (int d = 0; d < 8; d++) {
        draw_specialist_infantry(a, (sprite_id_t)(SPR_MEDIC_WALK0_BASE + d), 2 + d * 8,        220, d, 0, 2);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_MEDIC_WALK1_BASE + d), 2 + (d + 8) * 8,  220, d, 1, 2);
        draw_specialist_infantry(a, (sprite_id_t)(SPR_MEDIC_CRAWL_BASE + d), 2 + (d + 16) * 8, 220, d, 2, 2);
    }

    // Row 10 (y=232..248): 16-facing Self-Propelled Artillery (20x16) + Artillery Wreck
    for (int d = 0; d < 16; d++) {
        draw_arty_dir(a, (sprite_id_t)(SPR_ARTY_BASE + d), 2 + d * 22, 232, d);
    }
    draw_wreck(a, SPR_WRECK_ARTY, 358, 232, 20, 16, true);

    // Row 11 (y=252..286): 3 Vinohrady Apartment Variants x 3 stages (32x34), Cottages (28x22), Bunkers (32x22)
    for (int v = 0; v < 3; v++) {
        for (int st = 0; st < 3; st++) {
            sprite_id_t sid = (sprite_id_t)(SPR_BLDG_HOUSE0_OK + v * 3 + st);
            draw_iso_building(a, sid, 2 + (v * 3 + st) * 34, 252, 32, 34, 0, v, st);
        }
    }
    for (int st = 0; st < 3; st++) {
        draw_iso_building(a, (sprite_id_t)(SPR_BLDG_COTTAGE_OK + st), 314 + st * 30, 252, 28, 22, 1, 0, st);
        draw_iso_building(a, (sprite_id_t)(SPR_BLDG_BUNKER_OK  + st), 408 + st * 34, 252, 32, 22, 2, 0, st);
    }

    // Row 12 (y=290..328): Field Canteen (32x28) & 2x2 Warehouse (56x38) x 3 stages
    for (int st = 0; st < 3; st++) {
        draw_iso_building(a, (sprite_id_t)(SPR_BLDG_CANTEEN_OK   + st),   2 + st * 34, 290, 32, 28, 3, 0, st);
        draw_iso_building(a, (sprite_id_t)(SPR_BLDG_WAREHOUSE_OK + st), 110 + st * 58, 290, 56, 38, 4, 0, st);
    }

    // Row 13 (y=332..346): M3A+ Shaded Cliff & River Embankment Walls (16x14 each)
    draw_cliff_wall(a, SPR_CLIFF_EARTH_L,  2, 332, false, false);
    draw_cliff_wall(a, SPR_CLIFF_EARTH_R, 22, 332, true,  false);
    draw_cliff_wall(a, SPR_CLIFF_STONE_L, 42, 332, false, true);
    draw_cliff_wall(a, SPR_CLIFF_STONE_R, 62, 332, true,  true);

    // Row 14 (y=350..366): M3A++ Anti-Copy-Paste Terrain Variants (14 x 32x16, step 34)
    draw_m3app_flat_variant(a, SPR_TILE_GRASS2,        2 +  0 * 34, 350,  0, 1011u);
    draw_m3app_flat_variant(a, SPR_TILE_GRASS3,        2 +  1 * 34, 350,  1, 1021u);
    draw_m3app_flat_variant(a, SPR_TILE_MUD1,          2 +  2 * 34, 350,  2, 1031u);
    draw_m3app_flat_variant(a, SPR_TILE_MUD2,          2 +  3 * 34, 350,  3, 1039u);
    draw_m3app_flat_variant(a, SPR_TILE_SAND1,         2 +  4 * 34, 350,  4, 1049u);
    draw_m3app_flat_variant(a, SPR_TILE_SAND2,         2 +  5 * 34, 350,  5, 1061u);
    draw_m3app_flat_variant(a, SPR_TILE_ROAD2,         2 +  6 * 34, 350,  6, 1069u);
    draw_m3app_flat_variant(a, SPR_TILE_ROAD3,         2 +  7 * 34, 350,  7, 1087u);
    draw_m3app_flat_variant(a, SPR_TILE_FOREST_FLOOR1, 2 +  8 * 34, 350,  8, 1091u);
    draw_m3app_flat_variant(a, SPR_TILE_FOREST_FLOOR2, 2 +  9 * 34, 350,  9, 1097u);
    draw_m3app_flat_variant(a, SPR_TILE_RUBBLE1,       2 + 10 * 34, 350, 10, 1103u);
    draw_m3app_flat_variant(a, SPR_TILE_RUBBLE2,       2 + 11 * 34, 350, 11, 1109u);
    draw_m3app_flat_variant(a, SPR_TILE_WATER1,        2 + 12 * 34, 350, 12, 1117u);
    draw_m3app_flat_variant(a, SPR_TILE_ICE1,          2 + 13 * 34, 350, 13, 1123u);

    // Row 15 (y=370..396): 3 Rock Variants (32x24), 3 Connected Trenches (32x16), 7 Micro-Cover Props
    draw_rock_variant(a, SPR_TILE_ROCK1,      2, 370, 1);
    draw_rock_variant(a, SPR_TILE_ROCK2,     36, 370, 2);
    draw_rock_variant(a, SPR_TILE_ROCK3,     70, 370, 3);
    draw_trench_connected(a, SPR_TILE_TRENCH_NS,  104, 370, 0);
    draw_trench_connected(a, SPR_TILE_TRENCH_EW,  138, 370, 1);
    draw_trench_connected(a, SPR_TILE_TRENCH_HUB, 172, 370, 2);
    draw_m3app_props(a, 206, 370);

    // Row 16 (y=400..444): Church (32x44), Barn (32x28), Corner Vinohrady 0 & 1 (32x38) x 3 stages
    for (int st = 0; st < 3; st++) {
        draw_m3app_building(a, (sprite_id_t)(SPR_BLDG_CHURCH_OK  + st),   2 + st * 34, 400, 32, 44, 0, 0, st);
        draw_m3app_building(a, (sprite_id_t)(SPR_BLDG_BARN_OK    + st), 104 + st * 34, 400, 32, 28, 1, 0, st);
        draw_m3app_building(a, (sprite_id_t)(SPR_BLDG_CORNER0_OK + st), 206 + st * 34, 400, 32, 38, 2, 0, st);
        draw_m3app_building(a, (sprite_id_t)(SPR_BLDG_CORNER1_OK + st), 308 + st * 34, 400, 32, 38, 2, 1, st);
    }

    // Row 17 (y=452..496): 2x2 Industrial Brick Factory with Smokestack & Sawtooth Roof (56x44 x 3 stages)
    for (int st = 0; st < 3; st++) {
        draw_m3app_building(a, (sprite_id_t)(SPR_BLDG_FACTORY_OK + st), 2 + st * 60, 452, 56, 44, 3, 0, st);
    }

    // Row 18 (y=500..508): M3B-1 Grenadier (6x8 x 24, step 8) & Scout (6x8 x 24, step 8)
    for (int d = 0; d < 8; d++) {
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_GREN_WALK0_BASE + d),        2 + d * 8,        500, d, 0, 0);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_GREN_WALK1_BASE + d),        2 + (d + 8) * 8,  500, d, 1, 0);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_GREN_CRAWL_BASE + d),        2 + (d + 16) * 8, 500, d, 2, 0);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_SCOUT_WALK0_BASE + d),     200 + d * 8,        500, d, 0, 1);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_SCOUT_WALK1_BASE + d),     200 + (d + 8) * 8,  500, d, 1, 1);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_SCOUT_CRAWL_BASE + d),     200 + (d + 16) * 8, 500, d, 2, 1);
    }

    // Row 19 (y=512..522): Bazooka AT (7x8 x 24, step 9) & Recon Drone (12x10 x 3)
    for (int d = 0; d < 8; d++) {
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_AT_WALK0_BASE + d),          2 + d * 9,        512, d, 0, 2);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_AT_WALK1_BASE + d),          2 + (d + 8) * 9,  512, d, 1, 2);
        draw_m3b1_infantry(a, (sprite_id_t)(SPR_AT_CRAWL_BASE + d),          2 + (d + 16) * 9, 512, d, 2, 2);
    }
    draw_drone_sprites(a, 226, 512);

    // Row 20 (y=526..540): 16-facing Light Tank (18x14, step 20) + Wreck
    for (int d = 0; d < 16; d++) {
        draw_ltank_dir(a, (sprite_id_t)(SPR_LTANK_BASE + d), 2 + d * 20, 526, d);
    }
    draw_wreck(a, SPR_WRECK_LTANK, 326, 526, 18, 14, true);

    // Row 21 (y=544..562): 16-facing Heavy Tank (24x18, step 26) + Wreck
    for (int d = 0; d < 16; d++) {
        draw_htank_dir(a, (sprite_id_t)(SPR_HTANK_BASE + d), 2 + d * 26, 544, d);
    }
    draw_wreck(a, SPR_WRECK_HTANK, 422, 544, 24, 18, true);

    // Row 22 (y=566..584): 16-facing Heavy Artillery (22x18, step 24) + Wreck
    for (int d = 0; d < 16; d++) {
        draw_harty_dir(a, (sprite_id_t)(SPR_HARTY_BASE + d), 2 + d * 24, 566, d);
    }
    draw_wreck(a, SPR_WRECK_HARTY, 390, 566, 22, 18, true);

    // Row 23 (y=590..616): CAS Fighter-Bomber E/W (32x26), Aircraft Shadow (32x20) & Target Flare Marker (16x10)
    draw_aircraft_sprites(a, 2, 590);

    // Rows 24-25 (y=622..672): 33 opaque 24x24 smooth 3D terrain mesh textures (stride 26, 19 per row)
    for (int k = 0; k < 19; k++) {
        draw_mesh_terrain_tile(a, (sprite_id_t)(SPR_MESH_GRASS0 + k), 2 + k * 26, 622, k, (uint32_t)(2101u + k * 19u));
    }
    for (int k = 0; k < 14; k++) {
        draw_mesh_terrain_tile(a, (sprite_id_t)(SPR_MESH_RUBBLE1 + k), 2 + k * 26, 648, 19 + k, (uint32_t)(2473u + k * 23u));
    }

    // Row 26 (y=682..696): 9 landscape micro-detail prop sprites
    draw_landscape_detail_props(a, 2, 682);

    // Row 27 (y=716..760): Campaign 2x2 Command Headquarters (56x44 x 3 damage stages)
    for (int st = 0; st < 3; st++) {
        draw_hq_building(a, (sprite_id_t)(SPR_BLDG_HQ_OK + st), 2 + st * 60, 716, st);
    }

    // Row 28 (y=764..810): 2x2 Barracks (56x44 x 3) & 2x2 Heavy Tank Factory (56x46 x 3)
    for (int st = 0; st < 3; st++) {
        draw_barracks_building(a, (sprite_id_t)(SPR_BLDG_BARRACKS_OK + st), 2 + st * 60, 764, st);
        draw_tank_factory_building(a, (sprite_id_t)(SPR_BLDG_TANK_FACTORY_OK + st), 190 + st * 60, 764, st);
    }

    // Row 29 (y=816..844): 8 detailed tree silhouette variants (24x28, step 26) + 4 urban street detail props
    draw_tree_detailed(a, SPR_TREE_BIRCH1,    2, 816, 24, 28, 0, 1);
    draw_tree_detailed(a, SPR_TREE_BIRCH2,   28, 816, 24, 28, 0, 2);
    draw_tree_detailed(a, SPR_TREE_PINE1,    54, 816, 24, 28, 1, 1);
    draw_tree_detailed(a, SPR_TREE_PINE2,    80, 816, 24, 28, 1, 2);
    draw_tree_detailed(a, SPR_TREE_OAK1,    106, 816, 24, 28, 2, 1);
    draw_tree_detailed(a, SPR_TREE_OAK2,    132, 816, 24, 28, 2, 2);
    draw_tree_detailed(a, SPR_TREE_LINDEN1, 158, 816, 24, 28, 3, 1);
    draw_tree_detailed(a, SPR_TREE_LINDEN2, 184, 816, 24, 28, 3, 2);
    draw_urban_detail_props(a,              220, 816);

    // Row 30 (y=854..890): 4th Vinohrady Art Nouveau Townhouse variant (32x36 x 3 damage stages)
    for (int st = 0; st < 3; st++) {
        draw_iso_building(a, (sprite_id_t)(SPR_BLDG_HOUSE3_OK + st), 2 + st * 34, 854, 32, 36, 0, 3, st);
    }
}
