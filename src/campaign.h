#ifndef CAMPAIGN_H
#define CAMPAIGN_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "astar.h"
#include "map.h"
#include "units.h"

#define ISO_SOKOL_VERSION "v0.6.0"

#define CAMPAIGN_MAX_FACTIONS 4
#define HQ_QUEUE_MAX 6
#define CAMPAIGN_MISSION_COUNT 5
#define CAMPAIGN_MAX_ROSTER 256
#define CAMP_PRODUCE_COUNT 12

enum {
    PROD_BRANCH_HQ = 0,
    PROD_BRANCH_BARRACKS = 1,
    PROD_BRANCH_TANK_FACTORY = 2
};

typedef struct {
    uint8_t items[HQ_QUEUE_MAX];
    int count;
    float timer;
    float total;
} prod_queue_t;

typedef enum {
    SCREEN_MAIN_MENU = 0,
    SCREEN_MISSION_SELECT,
    SCREEN_BRIEFING,
    SCREEN_PLAYING,
    SCREEN_PAUSED,
    SCREEN_VICTORY,
    SCREEN_DEFEAT,
    SCREEN_MP_MENU,
    SCREEN_MP_LOBBY,
    SCREEN_MP_RESULT
} app_screen_t;

typedef enum {
    GAME_MODE_SANDBOX = 0,
    GAME_MODE_CAMPAIGN,
    GAME_MODE_MULTIPLAYER
} game_mode_t;

typedef enum {
    CAMP_OUTCOME_NONE = 0,
    CAMP_OUTCOME_VICTORY,
    CAMP_OUTCOME_DEFEAT
} campaign_outcome_t;

typedef enum {
    UI_ACT_NONE = 0,
    UI_ACT_CONTINUE,
    UI_ACT_NEW_CAMPAIGN,
    UI_ACT_MISSION_SELECT,
    UI_ACT_SANDBOX,
    UI_ACT_QUIT,
    UI_ACT_BACK,
    UI_ACT_DEPLOY,
    UI_ACT_MISSION_0,
    UI_ACT_MISSION_1,
    UI_ACT_MISSION_2,
    UI_ACT_MISSION_3,
    UI_ACT_MISSION_4,
    UI_ACT_RESUME,
    UI_ACT_RESTART,
    UI_ACT_MAIN_MENU,
    UI_ACT_NEXT_MISSION,
    UI_ACT_RETRY,
    UI_ACT_HQ_SELECT,
    UI_ACT_PRODUCE_0,
    UI_ACT_PRODUCE_11 = UI_ACT_PRODUCE_0 + CAMP_PRODUCE_COUNT - 1,
    UI_ACT_CANCEL_QUEUE,
    UI_ACT_MULTIPLAYER,
    UI_ACT_MP_HOST,
    UI_ACT_MP_JOIN,
    UI_ACT_MP_LAN_0,
    UI_ACT_MP_LAN_1,
    UI_ACT_MP_LAN_2,
    UI_ACT_MP_LAN_3,
    UI_ACT_MP_FIELD_NAME,
    UI_ACT_MP_FIELD_ADDR,
    UI_ACT_MP_MAP_CYCLE,
    UI_ACT_MP_SWAP_SIDES,
    UI_ACT_MP_TOGGLE_FOW,
    UI_ACT_MP_READY,
    UI_ACT_MP_START,
    UI_ACT_MP_LEAVE,
    UI_ACT_MP_RETURN_LOBBY,
    UI_ACT_COUNT
} ui_action_t;

typedef struct {
    float x, y, w, h;
    int action;
    const char* label;
    bool enabled;
} ui_button_t;

typedef struct {
    float req;
    float req_rate;
    int8_t hq_bldg_id;
    int8_t barracks_bldg_id;
    int8_t tank_factory_bldg_id;
    bool prod_split;
    int16_t rally_tx, rally_ty;
    uint8_t queue[HQ_QUEUE_MAX];
    int queue_count;
    float build_timer;
    float build_total;
    prod_queue_t barracks_q;
    prod_queue_t tank_q;
    uint8_t cancel_history[HQ_QUEUE_MAX * 3];
    int cancel_history_count;
    int pop_cap;
    float income_mult;
    float ai_buy_timer;
    bool ai_hq_spotted;
} faction_econ_t;

typedef struct {
    uint8_t kind;
    uint16_t xp;
    uint16_t frags;
    uint8_t rank;
} veteran_entry_t;

typedef struct {
    const char* title;
    const char* brief;
    int map_w, map_h;
    uint32_t seed;
    uint8_t weather;
    float temp_c;
    float start_req;
    int player_start_units;
    int player_pop_cap;
    float player_hq_hp;
    float enemy_hq_hp;
    int enemy_start_units;
    int ai_pop_cap;
    float ai_income_mult;
} campaign_mission_t;

typedef struct {
    faction_econ_t econ[CAMPAIGN_MAX_FACTIONS];
    veteran_entry_t roster[CAMPAIGN_MAX_ROSTER];
    int roster_count;
    veteran_entry_t reserve[CAMPAIGN_MAX_ROSTER];
    int reserve_count;

    int active_mission;
    int current_mission;
    int unlocked_mission;
    int missions_won;
    bool campaign_completed;
    bool replay_mode;
    bool pvp_mode;
    bool ai_hq_wave_sent;

    float salvage_cd[MAX_UNITS];
    uint32_t rng;
    float mission_time;
    uint32_t enemy_kia;
    uint32_t player_kia;
    int deployed_veterans;
    int survivors_count;
    int promotions_count;
} campaign_t;

int ui_hit_test(const ui_button_t* btns, int count, float sx, float sy);
bool ui_point_in_any_button(const ui_button_t* btns, int count, float sx, float sy);

uint32_t campaign_unit_cost(unit_kind_t k);
float campaign_unit_build_time(unit_kind_t k);
unit_kind_t campaign_produce_kind(int slot);
const char* campaign_produce_label(int slot);
const char* campaign_kind_label(unit_kind_t k);

int campaign_unit_branch(unit_kind_t k);
int campaign_total_queued(const faction_econ_t* e);
bool campaign_branch_alive(const campaign_t* c, const map_t* m, uint8_t faction, int branch);

static inline bool campaign_bldg_hp_visible_for(
    uint8_t bldg_kind, uint8_t bldg_faction, uint8_t local_faction, uint8_t fog)
{
    if (fog == FOG_UNEXPLORED) return false;
    if (bldg_faction == local_faction || bldg_kind == BLDG_HQ) return true;
    return fog == FOG_VISIBLE;
}

static inline bool campaign_bldg_hp_visible(uint8_t bldg_kind, uint8_t bldg_faction, uint8_t fog) {
    return campaign_bldg_hp_visible_for(bldg_kind, bldg_faction, 0u, fog);
}
bool campaign_hq_enqueue(campaign_t* c, const map_t* m, const unit_world_t* w, uint8_t faction, unit_kind_t kind);
bool campaign_hq_cancel_last(campaign_t* c, uint8_t faction);
void campaign_hq_set_rally(campaign_t* c, const map_t* m, uint8_t faction, int tx, int ty);
int campaign_count_faction_units(const unit_world_t* w, uint8_t faction);
void campaign_tick(campaign_t* c, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q, float dt);

const campaign_mission_t* campaign_get_mission(int idx);
void campaign_init(campaign_t* c);
void campaign_new(campaign_t* c);
void campaign_start_mission(campaign_t* c, int mission_idx, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q);
void campaign_start_pvp_mission(
    campaign_t* c, int mission_idx, uint32_t seed, bool fog_enabled,
    map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q);
campaign_outcome_t campaign_check_outcome(const campaign_t* c, const map_t* m);
campaign_outcome_t campaign_check_outcome_for(const campaign_t* c, const map_t* m, uint8_t local_faction);
void campaign_on_victory(campaign_t* c, const unit_world_t* w, const char* save_path_or_null);
void campaign_on_defeat(campaign_t* c);
bool campaign_default_save_path(char* out_buf, size_t cap);
bool campaign_save_to_path(const campaign_t* c, const char* path);
bool campaign_load_from_path(campaign_t* c, const char* path);

#endif
