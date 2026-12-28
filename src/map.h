#ifndef MAP_H
#define MAP_H

#include <stdbool.h>
#include <stdint.h>

#define MAP_MAX_W 256
#define MAP_MAX_H 256
#define MAP_MAX_CELLS (MAP_MAX_W * MAP_MAX_H)
#define MAP_MAX_DEPOTS 16
#define DEPOT_FACTION_NEUTRAL 255u

typedef enum {
    TERRAIN_ROAD = 0,
    TERRAIN_DEPOT = 1,
    TERRAIN_GRASS = 2,
    TERRAIN_SAND = 3,
    TERRAIN_MUD = 4,
    TERRAIN_WATER = 5,
    TERRAIN_ROCK = 6,
    TERRAIN_COUNT = 7
} terrain_t;

typedef struct {
    int16_t tx;
    int16_t ty;
    uint8_t faction;
} map_depot_t;

typedef struct {
    int w;
    int h;
    uint32_t generation;
    uint8_t terrain[MAP_MAX_CELLS];
    uint8_t variant[MAP_MAX_CELLS];
    map_depot_t depots[MAP_MAX_DEPOTS];
    int depot_count;
} map_t;

uint32_t terrain_move_cost(terrain_t t);
float terrain_speed_mult(terrain_t t);
float terrain_supply_mult(terrain_t t);
bool terrain_is_passable(terrain_t t);

void map_init(map_t* m, int w, int h, terrain_t fill);
void map_generate_demo(map_t* m, int w, int h, uint32_t seed);

bool map_in_bounds(const map_t* m, int tx, int ty);
terrain_t map_get_terrain(const map_t* m, int tx, int ty);
bool map_is_passable(const map_t* m, int tx, int ty);

void map_set_terrain(map_t* m, int tx, int ty, terrain_t t);
void map_add_depot(map_t* m, int tx, int ty, uint8_t faction);
bool map_find_nearest_depot(const map_t* m, float wx, float wy, uint8_t faction, int* out_tx, int* out_ty);

#endif
