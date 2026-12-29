#ifndef ISO_H
#define ISO_H

#include <math.h>

#define ISO_TILE_W 32.0f
#define ISO_TILE_H 16.0f
#define ISO_HALF_W 16.0f
#define ISO_HALF_H 8.0f
/* 6.5px per elevation tier keeps 2*ISO_HALF_H - 2*ISO_ELEV_STEP = 3.0px > 0 (no back-slope inversion) */
#define ISO_ELEV_STEP 6.5f

typedef struct {
    float x;
    float y;
} iso_vec2_t;

typedef struct {
    int min_tx;
    int max_tx;
    int min_ty;
    int max_ty;
} iso_tile_bounds_t;

static inline iso_vec2_t iso_world_to_screen(float wx, float wy) {
    iso_vec2_t out;
    out.x = (wx - wy) * ISO_HALF_W;
    out.y = (wx + wy) * ISO_HALF_H;
    return out;
}

static inline iso_vec2_t iso_world_to_screen_h(float wx, float wy, float h) {
    iso_vec2_t out;
    out.x = (wx - wy) * ISO_HALF_W;
    out.y = (wx + wy) * ISO_HALF_H - h * ISO_ELEV_STEP;
    return out;
}

static inline iso_vec2_t iso_screen_to_world(float ix, float iy) {
    iso_vec2_t out;
    float a = ix / ISO_HALF_W;
    float b = iy / ISO_HALF_H;
    out.x = 0.5f * (a + b);
    out.y = 0.5f * (b - a);
    return out;
}

static inline float iso_depth_key(float wx, float wy) {
    return wx + wy;
}

static inline iso_tile_bounds_t iso_visible_tile_bounds(
    float cam_x, float cam_y, float zoom,
    float vp_w, float vp_h, int map_w, int map_h, int pad)
{
    if (zoom < 0.01f) zoom = 0.01f;
    float hw = (vp_w * 0.5f) / zoom;
    float hh = (vp_h * 0.5f) / zoom;

    iso_vec2_t c0 = iso_screen_to_world(cam_x - hw, cam_y - hh);
    iso_vec2_t c1 = iso_screen_to_world(cam_x + hw, cam_y - hh);
    iso_vec2_t c2 = iso_screen_to_world(cam_x - hw, cam_y + hh);
    iso_vec2_t c3 = iso_screen_to_world(cam_x + hw, cam_y + hh);

    float min_wx = c0.x, max_wx = c0.x;
    float min_wy = c0.y, max_wy = c0.y;
    iso_vec2_t cs[3] = { c1, c2, c3 };
    for (int i = 0; i < 3; i++) {
        if (cs[i].x < min_wx) min_wx = cs[i].x;
        if (cs[i].x > max_wx) max_wx = cs[i].x;
        if (cs[i].y < min_wy) min_wy = cs[i].y;
        if (cs[i].y > max_wy) max_wy = cs[i].y;
    }

    iso_tile_bounds_t b;
    b.min_tx = (int)floorf(min_wx) - pad;
    b.max_tx = (int)floorf(max_wx) + pad;
    b.min_ty = (int)floorf(min_wy) - pad;
    b.max_ty = (int)floorf(max_wy) + pad;

    if (b.min_tx < 0) b.min_tx = 0;
    if (b.min_ty < 0) b.min_ty = 0;
    if (b.max_tx >= map_w) b.max_tx = map_w - 1;
    if (b.max_ty >= map_h) b.max_ty = map_h - 1;
    return b;
}

#endif
