#ifndef MAP_H
#define MAP_H

#include <stdbool.h>
#include <stdint.h>

#include "iso.h"

#define MAP_MAX_W 256
#define MAP_MAX_H 256
#define MAP_MAX_CELLS (MAP_MAX_W * MAP_MAX_H)
#define MAP_MAX_DEPOTS 16
#define MAP_MAX_BUILDINGS 120
#define MAP_MAX_HEIGHT 8u
#define MAP_MAX_VERTS ((MAP_MAX_W + 1) * (MAP_MAX_H + 1))
#define DEPOT_FACTION_NEUTRAL 255u

typedef enum {
    TERRAIN_ROAD = 0,
    TERRAIN_DEPOT = 1,
    TERRAIN_GRASS = 2,
    TERRAIN_SAND = 3,
    TERRAIN_MUD = 4,
    TERRAIN_WATER = 5,
    TERRAIN_ROCK = 6,
    TERRAIN_FOREST = 7,
    TERRAIN_RUBBLE = 8,
    TERRAIN_TRENCH = 9,
    TERRAIN_COUNT = 10
} terrain_t;

typedef enum {
    PROP_NONE = 0,
    PROP_BIRCH = 1,
    PROP_PINE = 2,
    PROP_OAK = 3,
    PROP_ALLEY_BIRCH = 4,
    PROP_ALLEY_LINDEN = 5,
    PROP_FENCE = 6,
    PROP_WALL = 7,
    PROP_STUMP = 8,
    PROP_RUINED_WALL = 9,
    PROP_SCRAP = 10,
    PROP_BUSH = 11,
    PROP_SANDBAGS = 12,
    PROP_CRATER = 13,
    PROP_REEDS = 14,
    PROP_POLE = 15,
    PROP_BOULDER = 16,
    PROP_LOG = 17,
    PROP_TALL_GRASS = 18,
    PROP_HAYSTACK = 19,
    PROP_STONE_WALL = 20,
    PROP_BRIDGE_POST = 21,
    PROP_STREETLAMP = 22,
    PROP_BARRICADE = 23,
    PROP_KIOSK = 24,
    PROP_FOUNTAIN = 25
} map_prop_t;

typedef enum {
    BLDG_HOUSE = 0,
    BLDG_BUNKER = 1,
    BLDG_WAREHOUSE = 2,
    BLDG_CANTEEN = 3,
    BLDG_COTTAGE = 4,
    BLDG_CHURCH = 5,
    BLDG_FACTORY = 6,
    BLDG_BARN = 7,
    BLDG_CORNER_BLOCK = 8,
    BLDG_HQ = 9,
    BLDG_BARRACKS = 10,
    BLDG_TANK_FACTORY = 11
} building_kind_t;

typedef struct {
    int16_t tx;
    int16_t ty;
    uint8_t faction;
} map_depot_t;

typedef struct {
    int16_t tx;
    int16_t ty;
    uint8_t w;
    uint8_t h;
    uint8_t kind;
    uint8_t variant;
    uint8_t faction;
    uint8_t occupant_faction;
    uint8_t occupant_count;
    uint8_t capacity;
    float hp;
    float hp_max;
    float smoke_timer;
    bool active;
} building_t;

typedef struct {
    int w;
    int h;
    uint32_t generation;
    uint32_t visual_gen;
    uint8_t terrain[MAP_MAX_CELLS];
    uint8_t variant[MAP_MAX_CELLS];
    uint8_t height[MAP_MAX_CELLS];
    float vheight[MAP_MAX_VERTS];
    float vshadow[MAP_MAX_VERTS];
    uint32_t light_generation;
    uint8_t prop_kind[MAP_MAX_CELLS];
    uint8_t prop_hp[MAP_MAX_CELLS];
    uint8_t scrap[MAP_MAX_CELLS];
    uint8_t ice_broken[MAP_MAX_CELLS];
    float ice_refreeze[MAP_MAX_CELLS];
    int8_t bldg_at[MAP_MAX_CELLS];
    map_depot_t depots[MAP_MAX_DEPOTS];
    int depot_count;
    building_t buildings[MAP_MAX_BUILDINGS];
    int building_count;
    float temperature_c;
    float freeze_level;
} map_t;

uint32_t terrain_move_cost(terrain_t t);
float terrain_speed_mult(terrain_t t);
float terrain_supply_mult(terrain_t t);
bool terrain_is_passable(terrain_t t);

bool map_is_mud_frozen(const map_t* m);
bool map_is_river_frozen(const map_t* m);
bool map_update_temperature(map_t* m, float target_temp_c, float dt);
void map_break_ice(map_t* m, int tx, int ty, float radius);

bool map_tile_has_standing_tree(const map_t* m, int tx, int ty);
bool map_damage_prop(map_t* m, int tx, int ty, int dmg);
void map_add_scrap(map_t* m, int tx, int ty, int amount);
void map_create_crater(map_t* m, int tx, int ty);

int map_add_building(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, uint8_t variant);
int map_place_facility(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, float hp);
int map_place_hq(map_t* m, int tx, int ty, uint8_t faction, float hp);
int building_damage_stage(const building_t* b);
float building_cover_dmg(building_kind_t kind);
float building_cover_supp(building_kind_t kind);
bool map_damage_building(map_t* m, int bldg_id, float dmg);

uint32_t map_tile_move_cost(const map_t* m, int tx, int ty, bool is_vehicle);
float map_tile_speed_mult(const map_t* m, int tx, int ty, bool is_vehicle);
float map_tile_supply_mult(const map_t* m, int tx, int ty, bool is_vehicle);
float map_tile_cover_dmg(const map_t* m, int tx, int ty, bool is_vehicle, bool is_indirect);
float map_tile_cover_supp(const map_t* m, int tx, int ty, bool is_vehicle);

typedef struct {
    int16_t hq_tx[2], hq_ty[2];
    int16_t brk_tx[2], brk_ty[2];
    int16_t tfac_tx[2], tfac_ty[2];
    int16_t rally_tx[2], rally_ty[2];
    int16_t forward_tx, forward_ty;
    int     forward_enemy_units;
    int     extra_enemy_bunkers;
} campaign_map_layout_t;

void map_init(map_t* m, int w, int h, terrain_t fill);
void map_generate_demo(map_t* m, int w, int h, uint32_t seed);
void map_generate_campaign(map_t* m, int mission_idx, int w, int h, uint32_t seed, campaign_map_layout_t* out_layout);

bool map_in_bounds(const map_t* m, int tx, int ty);
terrain_t map_get_terrain(const map_t* m, int tx, int ty);
bool map_is_passable(const map_t* m, int tx, int ty);

uint8_t map_get_height(const map_t* m, int tx, int ty);
void map_set_height(map_t* m, int tx, int ty, uint8_t h);
void map_tile_corner_heights(const map_t* m, int tx, int ty, float out_h[4]);
float map_get_height_at(const map_t* m, float wx, float wy);
void map_sculpt_height(map_t* m, int tx, int ty, float delta);
void map_recompute_shadows(map_t* m);
bool map_step_traversable(const map_t* m, int sx, int sy, int nx, int ny);
bool map_screen_to_world_h(const map_t* m, float ix, float iy, iso_vec2_t* out_world);

void map_set_terrain(map_t* m, int tx, int ty, terrain_t t);
void map_add_depot(map_t* m, int tx, int ty, uint8_t faction);
bool map_find_nearest_depot(const map_t* m, float wx, float wy, uint8_t faction, int* out_tx, int* out_ty);

#endif
