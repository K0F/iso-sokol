#ifndef ISO_ATLAS_H
#define ISO_ATLAS_H

#include <stdint.h>

#define ATLAS_W 512
#define ATLAS_H 512

typedef enum {
    SPR_TILE_GRASS0 = 0,
    SPR_TILE_GRASS1,
    SPR_TILE_ROAD0,
    SPR_TILE_ROAD1,
    SPR_TILE_SAND,
    SPR_TILE_MUD,
    SPR_TILE_WATER,
    SPR_TILE_DEPOT,
    SPR_TILE_ROCK,

    SPR_SOLDIER_WALK0_BASE,
    SPR_SOLDIER_WALK1_BASE = SPR_SOLDIER_WALK0_BASE + 8,
    SPR_SOLDIER_CRAWL_BASE = SPR_SOLDIER_WALK1_BASE + 8,

    SPR_TANK_BASE = SPR_SOLDIER_CRAWL_BASE + 8,
    SPR_SUPPLY_BASE = SPR_TANK_BASE + 16,

    SPR_SHADOW_SMALL = SPR_SUPPLY_BASE + 16,
    SPR_SHADOW_LARGE,
    SPR_SELECT_SMALL,
    SPR_SELECT_LARGE,
    SPR_MOVE_MARKER,
    SPR_ICON_LOW_SUPPLY,
    SPR_ICON_ROUTED,
    SPR_ICON_INJURED,
    SPR_WHITE_PX,
    SPR_COUNT
} sprite_id_t;

typedef struct {
    float u0, v0, u1, v1;
    float w, h;
    float pivot_x, pivot_y;
    int px, py, pw, ph;
} sprite_rect_t;

typedef struct {
    uint32_t pixels[ATLAS_W * ATLAS_H];
    sprite_rect_t rects[SPR_COUNT];
} atlas_t;

void atlas_generate(atlas_t* a);

#endif
