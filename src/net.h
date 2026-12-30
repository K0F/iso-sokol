#ifndef ISO_NET_H
#define ISO_NET_H

#include <stdbool.h>
#include <stdint.h>

#include "astar.h"
#include "campaign.h"
#include "map.h"
#include "units.h"

#define NET_DEFAULT_PORT 27450u
#define NET_DISCOVERY_PORT 27451u
#define NET_PROTO_VERSION 1u
#define NET_MAX_FRAME_BYTES 262144u
#define NET_BUF_CAP 524288u
#define NET_BACKPRESSURE_LIMIT 65536u
#define NET_MAX_LAN_HOSTS 4
#define NET_CALLSIGN_MAX 16
#define NET_MAX_CMD_UNITS 256
#define NET_CHAT_MAX_LEN 80
#define NET_CHAT_LOG_MAX 6

typedef enum {
    NET_ROLE_NONE = 0,
    NET_ROLE_HOST = 1,
    NET_ROLE_CLIENT = 2
} net_role_t;

typedef enum {
    NET_STATE_IDLE = 0,
    NET_STATE_CONNECTING = 1,
    NET_STATE_LOBBY = 2,
    NET_STATE_IN_MATCH = 3,
    NET_STATE_RESULT = 4,
    NET_STATE_DISCONNECTED = 5
} net_state_t;

typedef enum {
    NET_MSG_HELLO = 1,
    NET_MSG_HELLO_ACK = 2,
    NET_MSG_LOBBY_STATE = 3,
    NET_MSG_LOBBY_READY = 4,
    NET_MSG_MAP_INIT = 5,
    NET_MSG_MATCH_START = 6,
    NET_MSG_CMD = 7,
    NET_MSG_SNAPSHOT = 8,
    NET_MSG_UNIT_PATHS = 9,
    NET_MSG_PING = 10,
    NET_MSG_PONG = 11,
    NET_MSG_MATCH_END = 12,
    NET_MSG_RETURN_LOBBY = 13,
    NET_MSG_BYE = 14,
    NET_MSG_CHAT = 15
} net_msg_type_t;

typedef enum {
    NET_CMD_MOVE = 1,
    NET_CMD_BLDG_INTERACT = 2,
    NET_CMD_RETREAT = 3,
    NET_CMD_EJECT = 4,
    NET_CMD_PRODUCE = 5,
    NET_CMD_CANCEL = 6,
    NET_CMD_RALLY = 7,
    NET_CMD_AIRSTRIKE = 8
} net_cmd_kind_t;

typedef enum {
    NET_END_HQ_DESTROYED = 0,
    NET_END_HOST_QUIT = 1,
    NET_END_CLIENT_QUIT = 2,
    NET_END_TIMEOUT = 3
} net_match_end_reason_t;

typedef struct {
    char name[NET_CALLSIGN_MAX];
    char ip[48];
    uint16_t port;
    uint8_t mission_idx;
    bool fow_enabled;
    uint8_t players_cur;
    uint8_t players_max;
    float age_sec;
    bool active;
} net_lan_host_t;

typedef struct {
    int mission_idx;
    uint8_t host_faction;
    bool fow_enabled;
    bool host_ready;
    bool client_ready;
    bool client_connected;
    char host_name[NET_CALLSIGN_MAX];
    char client_name[NET_CALLSIGN_MAX];
    int rtt_ms;
} net_lobby_state_t;

typedef struct {
    char sender[NET_CALLSIGN_MAX];
    char text[NET_CHAT_MAX_LEN];
    uint8_t faction;
    float age_sec;
    bool active;
} net_chat_entry_t;

typedef struct {
    uint8_t kind;
    uint8_t faction;
    int16_t arg0;
    int16_t arg1;
    float fx;
    float fy;
    uint16_t unit_count;
    uint16_t unit_ids[NET_MAX_CMD_UNITS];
} net_cmd_t;

typedef struct {
    uint16_t id;
    int16_t x_q;
    int16_t y_q;
    int16_t vx_q;
    int16_t vy_q;
    uint16_t hp;
    uint16_t hp_max;
    uint16_t ammo;
    uint16_t ammo_max;
    uint16_t xp;
    uint8_t kind;
    uint8_t faction;
    uint8_t facing;
    uint8_t packed_flags;
    int8_t garrison_bldg;
    uint8_t supply_pct;
    uint8_t morale_pct;
    uint8_t supp_pct;
    uint8_t anim_q;
    uint8_t heal_flag;
} net_unit_snap_t;

typedef struct {
    uint8_t id;
    uint8_t active;
    uint8_t occ_count;
    uint8_t occ_faction;
    uint16_t hp_q;
    uint16_t hp_max_q;
} net_bldg_snap_t;

typedef struct {
    float prev_x, prev_y;
    float curr_x, curr_y;
    bool valid;
} net_unit_interp_t;

typedef struct {
    net_role_t role;
    net_state_t state;
    intptr_t listen_sock;
    intptr_t peer_sock;
    intptr_t disc_sock;
    uint16_t listen_port;
    uint8_t local_faction;
    uint8_t proto_ver_override;
    bool send_beacons;
    bool peer_eof;

    net_lobby_state_t lobby;
    net_lan_host_t lan_hosts[NET_MAX_LAN_HOSTS];
    int lan_host_count;
    char status_msg[64];

    uint8_t send_buf[NET_BUF_CAP];
    uint32_t send_len;
    uint8_t recv_buf[NET_BUF_CAP];
    uint32_t recv_len;
    uint8_t scratch_frame[NET_MAX_FRAME_BYTES];

    float beacon_timer;
    float ping_timer;
    float since_rx_sec;
    float connect_timer;
    float clock_sec;
    float last_ping_sent_sec;
    uint32_t ping_seq;
    float snap_accum;

    uint8_t winner_faction;
    uint8_t end_reason;
    float end_mission_time;
    uint32_t end_kia[2];
    bool enemy_hq_known;
    float enemy_hq_hp;
    float enemy_hq_hp_max;
    bool map_init_received;
    uint32_t start_tick;

    net_chat_entry_t chat_log[NET_CHAT_LOG_MAX];
    int chat_count;

    /* Host snapshot diff baselines */
    net_unit_snap_t prev_units[MAX_UNITS];
    bool prev_unit_sent[MAX_UNITS];
    net_bldg_snap_t prev_bldgs[MAP_MAX_BUILDINGS];
    bool prev_bldg_sent[MAP_MAX_BUILDINGS];
    uint16_t bldg_vis_hp[MAP_MAX_BUILDINGS];
    uint8_t prev_terrain[MAP_MAX_CELLS];
    uint8_t prev_prop_kind[MAP_MAX_CELLS];
    uint8_t prev_prop_hp[MAP_MAX_CELLS];
    uint8_t prev_ice[MAP_MAX_CELLS];
    uint8_t prev_scrap[MAP_MAX_CELLS];
    uint8_t prev_tile_fog_seen[MAP_MAX_CELLS];
    uint16_t prev_wp_sig[MAX_UNITS];
    bool tiles_dirty;
    uint32_t last_sent_map_gen;
    uint32_t last_sent_visual_gen;
    int last_tracer_head;
    int last_tracer_count;
    int last_decal_head;
    int last_decal_count;
    int last_particle_head;
    int last_particle_count;
    audio_event_t pending_audio[32];
    int pending_audio_count;

    /* Client visual interpolation */
    net_unit_interp_t interp[MAX_UNITS];
    float interp_elapsed;
    float interp_dt;
} net_session_t;

void net_init(net_session_t* n);
void net_shutdown(net_session_t* n);
bool net_host_start(net_session_t* n, uint16_t port, const char* callsign, int mission_idx, bool fow_enabled);
bool net_client_connect(net_session_t* n, const char* ip, uint16_t port, const char* callsign);
bool net_discovery_start(net_session_t* n);
void net_discovery_stop(net_session_t* n);
void net_discovery_poll(net_session_t* n, float dt);

bool net_flush(net_session_t* n);
bool net_send_frame(net_session_t* n, uint8_t type, const uint8_t* payload, uint32_t len);
bool net_send_raw_for_test(net_session_t* n, const uint8_t* raw, uint32_t len);
int net_recv_frame(net_session_t* n, uint8_t* out_type, uint8_t* out_payload, uint32_t max_len, uint32_t* out_len);

uint32_t net_encode_map_init(
    const map_t* m, const campaign_t* c, const unit_world_t* w,
    uint8_t client_faction, uint8_t* out_buf, uint32_t cap);
bool net_decode_map_init(
    const uint8_t* buf, uint32_t len,
    map_t* m, campaign_t* c, unit_world_t* w, uint8_t* out_client_faction);

void net_lobby_poll(net_session_t* n, float dt);
bool net_client_set_ready(net_session_t* n, bool ready);
bool net_host_send_lobby_state(net_session_t* n);
bool net_host_start_match(net_session_t* n, const map_t* m, const campaign_t* c, const unit_world_t* w);
void net_disconnect(net_session_t* n, const char* status_msg);

bool net_apply_command(
    const net_cmd_t* cmd, map_t* m, unit_world_t* w, campaign_t* c,
    astar_ctx_t* astar, path_queue_t* q, bool is_local_ui);
bool net_send_command(net_session_t* n, const net_cmd_t* cmd);
void net_reset_match_baselines(net_session_t* n, const map_t* m, const unit_world_t* w);
void net_host_step(
    net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c,
    astar_ctx_t* astar, path_queue_t* q, float real_dt, uint32_t sim_tick);
void net_client_step(net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c, float real_dt);
void net_client_tick_visuals(net_session_t* n, map_t* m, unit_world_t* w, float real_dt);
bool net_host_send_match_end(net_session_t* n, uint8_t winner_faction, uint8_t reason, const campaign_t* c);
bool net_host_return_to_lobby(net_session_t* n);
bool net_send_chat(net_session_t* n, uint8_t sender_faction, const char* text);

#endif
