# Iso-Sokol — 2-Player Multiplayer & LAN/IP Lobby Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add real-time 2-player PvP multiplayer (`West` vs `East`) over LAN auto-discovery and direct `IP:port` with an in-game Lobby, host-authoritative `60 Hz` simulation, `20 Hz` wire-level FOW-filtered compact delta snapshots, smooth `60 FPS` client interpolation, and instant rematch support across Linux and Windows.

**Architecture:** Parameterize faction-scoped commands and symmetric 1v1 PvP map/economy setup in `src/units.h/.c` and `src/campaign.h/.c`; implement pure-C11 POSIX/Winsock2 framed TCP (`TCP_NODELAY`) + UDP LAN discovery, RLE `NET_MSG_MAP_INIT`, authoritative `net_apply_command`, wall-clock `20 Hz` FOW-filtered delta snapshots, and client visual interpolation in new `src/net.h/.c`; parameterize `local_faction` throughout `src/render.h/.c` and `src/main.c` and wire `SCREEN_MP_MENU`, `SCREEN_MP_LOBBY`, `SCREEN_MP_RESULT`, non-blocking MP `ESC` menu, and `--mp-host`/`--mp-join` CLI flags.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), POSIX sockets (Linux) + Winsock2 `-lws2_32` (Win64 MinGW-w64), Sokol (`sokol_app`, `sokol_gfx`, `sokol_gl`), ASan+UBSan and Wine test suites (`tests/test_engine.c`).

**Spec:** `docs/superpowers/specs/2026-12-30-multiplayer-2p-lobby-design.md`

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), zero external networking libraries, zero compiler warnings on Linux (`gles3`, `glcore`, `test_engine`) and Windows (`win64`, `win64-gl`, `test_engine.exe`).
- Every network socket MUST be non-blocking; zero blocking I/O on the 60 FPS Sokol frame loop and zero heap allocations per frame inside `units_tick`, `net_poll`, or `render_frame`.
- Manual little-endian wire encoding/decoding with explicit bounds checking on every byte read/write (no raw struct casting over sockets, `NET_MAX_FRAME_BYTES = 262144`, `NET_PROTO_VERSION = 1u`).
- ASCII-only (`32..126`) strings in all `Semplice 8px` HUD/Lobby UI labels and callsigns.
- Lock MP `sim_speed = 0.66f`; disable `[`/`]`/`0` speed keys and `SPACE` pause in live MP; `ESC` opens a non-blocking overlay without pausing the match.
- Preserve all 81 existing single-player Sandbox and 5-mission Campaign tests and UX untouched.

## Review Focus

1. **Cross-faction command forgery and malformed `NET_MSG_CMD` payloads** (client referencing Host unit IDs, out-of-range IDs `>= MAX_UNITS`, `unit_count > 256`, or invalid building/tile coords) must be strictly ignored/rejected without mutating Host units or causing OOB — pinned in Tasks 1 & 3.
2. **Partial TCP reads/writes, coalesced multi-frame TCP reads, and oversized frames (`payload_len > 262144`)** must never lose data, stall the loop, or overflow fixed `512 KB` send/recv buffers — pinned in Task 2.
3. **Wire-level Fog of War honesty in `NET_MSG_MAP_INIT` and `NET_MSG_SNAPSHOT`** (no enemy `req`/`rally` in `MAP_INIT`, hidden enemy units absent on client and removed when retreating into fog, enemy `E-BRK`/`E-TFAC` HP frozen & `occ_count == 0` outside `FOG_VISIBLE`, enemy `HQ` HP `0/0` while `FOG_UNEXPLORED`, mutated unexplored tiles syncing cleanly when later explored) — pinned in Tasks 2 & 3.
4. **Rematch via `NET_MSG_RETURN_LOBBY` after `HQ_DESTROYED` and mid-match peer disconnect** must cleanly reset all snapshot baselines (`prev_unit_sent`, `prev_bldgs`, `last_sent_map_gen`, `prev_tile_fog_seen`, `ready`) so match #2 has zero ghost units/buildings, and unexpected peer drop transitions cleanly without crashes or ASan leaks — pinned in Task 3.
5. **Symmetric PvP map parity across all 5 maps (`OP.01–OP.05`) and East POV (`local_faction == 1`)** must guarantee equal frame-0 `req_rate` (midfield bunkers/corner-blocks/factories neutralized), equal starting forces, symmetric `25.0f` airstrike cooldown, and accurate HUD/FOW/selection/camera framing when playing as East (`faction 1`) — pinned in Tasks 1 & 4.

---

### Task 1: Faction-Scoped Command API & Symmetric 1v1 PvP Match Setup

**Files:**
- Modify: `src/units.h`
- Modify: `src/units.c`
- Modify: `src/campaign.h`
- Modify: `src/campaign.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: existing `unit_world_t`, `map_t`, `campaign_t`, `map_generate_campaign`, `map_place_facility`, `units_order_*`, `units_call_airstrike`, `campaign_tick`.
- Produces:
  - `src/units.h`: `bool pvp_mode;` on `unit_world_t`;
    - `void units_order_move_list(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, uint8_t faction, const uint16_t* ids, int count, int gx, int gy, bool set_marker);`
    - `void units_order_building_interact_list(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, uint8_t faction, const uint16_t* ids, int count, int bldg_id);`
    - `void units_eject_garrison_list(unit_world_t* w, map_t* m, uint8_t faction, const uint16_t* ids, int count);`
    - `int units_order_retreat_to_repair_list(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, uint8_t faction, const uint16_t* ids, int count);`
  - `src/campaign.h`: `bool pvp_mode;` on `campaign_t`;
    - `void campaign_start_pvp_mission(campaign_t* c, int mission_idx, uint32_t seed, bool fog_enabled, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q);`
    - `campaign_outcome_t campaign_check_outcome_for(const campaign_t* c, const map_t* m, uint8_t local_faction);`

- [ ] **Step 1: Write the failing test**

Add `test_mp_faction_scoped_orders_and_pvp_symmetry` to `tests/test_engine.c` and register in `main()`:
- For all 5 missions `mi = 0..4`:
  - Call `campaign_start_pvp_mission(c, mi, 4242u + (uint32_t)mi, true, m, w, astar, q)`.
  - Assert `c->pvp_mode == true && w->pvp_mode == true && w->ai_enabled == false`.
  - Assert identical starting unit counts (`campaign_count_faction_units(w, 0u) == campaign_count_faction_units(w, 1u) == ms->player_start_units`), identical `econ[0].req == econ[1].req`, identical `econ[0].pop_cap == econ[1].pop_cap`, identical `econ[0].income_mult == 1.0f && econ[1].income_mult == 1.0f`, and identical HQ HP (`hp_max == ms->player_hq_hp`) on both sides.
  - Tick `campaign_tick` once (`UNIT_FIXED_DT`) and assert exact frame-0 economic parity: `fabsf(c->econ[0].req_rate - c->econ[1].req_rate) < 0.01f` on ALL 5 maps (including `OP.05`).
  - Assert no midfield `BLDG_BUNKER`, `BLDG_CORNER_BLOCK`, or `BLDG_FACTORY` belongs to faction `0` or `1` (all neutralized to `DEPOT_FACTION_NEUTRAL`).
- On `OP.01` PvP:
  - Collect one `faction 0` soldier `s0` and one `faction 1` soldier `s1`.
  - Issue `units_order_move_list(..., 1u, &s0, 1, 60, 60, false)` (cross-faction forgery attempt) -> assert `s0` remains idle (`wp_count == 0`, `!path_pending`).
  - Issue `units_order_move_list(..., 1u, &s1, 1, 60, 60, false)` -> assert `s1` receives path/goal toward `(60, 60)` AND `w->move_marker_timer == 0.0f` (did not overwrite host marker).
  - Verify `units_order_building_interact_list` for faction 1 enters friendly `econ[1].barracks_bldg_id` (`enter_bldg`), attacks enemy `econ[0].barracks_bldg_id` (`target_bldg`), and `units_eject_garrison_list` ejects garrisoned faction-1 unit.
  - Verify `units_order_retreat_to_repair_list` orders wounded faction-1 unit to retreat toward faction-1 repair facility without touching faction-0 units.
  - Verify `units_call_airstrike(w, m, 1u, 40.0f, 64.0f)` sets symmetric `w->air_cd[1] == 25.0f` (not `45.0f`).
  - Tick `60` ticks and verify AI did NOT enqueue unsolicited production in `econ[1]` (`campaign_total_queued(&c->econ[1]) == 0`).
  - Collapse `econ[0].hq_bldg_id` -> assert `campaign_check_outcome_for(c, m, 0u) == CAMP_OUTCOME_DEFEAT` and `campaign_check_outcome_for(c, m, 1u) == CAMP_OUTCOME_VICTORY`.

- [ ] **Step 2: Run test to verify RED**

Run: `make test`
Expected: FAIL to compile (`units_order_move_list`, `campaign_start_pvp_mission`, `campaign_check_outcome_for` undeclared).

- [ ] **Step 3: Implement Task 1 in `src/units.h`, `src/units.c`, `src/campaign.h`, `src/campaign.c`**

- In `src/units.h` / `src/units.c`:
  - Add `bool pvp_mode;` to `unit_world_t` (cleared in `units_init`).
  - Refactor `units_order_move`, `units_order_building_interact`, `units_eject_garrison_selected`, and `units_order_retreat_to_repair` to delegate to the new `*_list` functions parameterized by `uint8_t faction` (checking `id < MAX_UNITS`, `u->active`, `u->faction == faction`, replacing hardcoded `0u` checks with `faction`, and only touching `move_marker_*` when `set_marker == true`).
  - In `units_call_airstrike`: set `w->air_cd[faction] = (!w->ai_enabled || faction == 0u) ? 25.0f : 45.0f;`.
  - In `units_tick`: when `w->pvp_mode == true`, ignore `u->selected` in micro-autonomy checks (`src/units.c:4156`) so host UI selection never causes faction 0 vs 1 asymmetry.
- In `src/campaign.h` / `src/campaign.c`:
  - Add `bool pvp_mode;` to `campaign_t`.
  - Implement `campaign_start_pvp_mission`: call `map_generate_campaign`, neutralize all pre-baked `BLDG_BUNKER`, `BLDG_CORNER_BLOCK`, and `BLDG_FACTORY` to `DEPOT_FACTION_NEUTRAL`, place symmetric `HQ`/`BARRACKS`/`TANK_FACTORY` + graded road spurs for factions 0 and 1, initialize identical `econ[0]` and `econ[1]` (`req = ms->start_req`, `pop_cap = ms->player_pop_cap`, `income_mult = 1.0f`, `prod_split = true`), spawn symmetric `ms->player_start_units` armies for both factions (skipping veteran roster & save files), set `w->ai_enabled = false`, `w->pvp_mode = true`, `w->fog_enabled = fog_enabled`, `c->pvp_mode = true`, recompute shadows and fog.
  - In `campaign_tick`: skip `tick_ai_production` and `tick_ai_hq_spot_and_wave` when `c->pvp_mode == true`.
  - Implement `campaign_check_outcome_for(c, m, local_faction)` (keep `campaign_check_outcome(c, m)` delegating with `local_faction = 0u`).

- [ ] **Step 4: Run test to verify GREEN**

Run: `make test`
Expected: `Summary: 82 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.

- [ ] **Step 5: Commit Task 1**

```bash
git add src/units.h src/units.c src/campaign.h src/campaign.c tests/test_engine.c
git commit -m "feat: add faction-scoped unit orders and symmetric 1v1 PvP match setup"
```

---

### Task 2: Cross-Platform Transport, Framing, LAN Discovery & Authoritative RLE Map Sync (`src/net.h/.c`)

**Files:**
- Create: `src/net.h`
- Create: `src/net.c`
- Modify: `Makefile`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: `map_t`, `campaign_t`, `unit_world_t`, `campaign_start_pvp_mission`, POSIX sockets / Winsock2 (`-lws2_32`).
- Produces:
  - `src/net.h`: constants (`NET_DEFAULT_PORT 27450`, `NET_DISCOVERY_PORT 27451`, `NET_PROTO_VERSION 1u`, `NET_MAX_FRAME_BYTES 262144`, `NET_MAX_LAN_HOSTS 4`, `NET_CALLSIGN_MAX 16`, `NET_MAX_CMD_UNITS 256`), enums (`net_role_t`, `net_state_t`, `net_msg_type_t`, `net_cmd_kind_t`), structs (`net_lan_host_t`, `net_lobby_state_t`, `net_cmd_t`, `net_session_t`), and functions:
    - `void net_init(net_session_t* n);`
    - `void net_shutdown(net_session_t* n);`
    - `bool net_host_start(net_session_t* n, uint16_t port, const char* callsign, int mission_idx, bool fow_enabled);`
    - `bool net_client_connect(net_session_t* n, const char* ip, uint16_t port, const char* callsign);`
    - `bool net_discovery_start(net_session_t* n);`
    - `void net_discovery_stop(net_session_t* n);`
    - `void net_discovery_poll(net_session_t* n, float dt);`
    - `bool net_send_frame(net_session_t* n, uint8_t type, const uint8_t* payload, uint32_t len);`
    - `int net_recv_frame(net_session_t* n, uint8_t* out_type, uint8_t* out_payload, uint32_t max_len, uint32_t* out_len);`
    - `uint32_t net_encode_map_init(const map_t* m, const campaign_t* c, const unit_world_t* w, uint8_t client_faction, uint8_t* out_buf, uint32_t cap);`
    - `bool net_decode_map_init(const uint8_t* buf, uint32_t len, map_t* m, campaign_t* c, unit_world_t* w, uint8_t* out_client_faction);`
    - `void net_lobby_poll(net_session_t* n, float dt);`
    - `bool net_client_set_ready(net_session_t* n, bool ready);`
    - `bool net_host_send_lobby_state(net_session_t* n);`
    - `bool net_host_start_match(net_session_t* n, const map_t* m, const campaign_t* c, const unit_world_t* w);`
    - `void net_disconnect(net_session_t* n, const char* status_msg);`
  - `Makefile`: append `src/net.c` to `CORE_SRCS`.

- [ ] **Step 1: Write the failing test**

Add `test_mp_framing_and_map_rle_roundtrip` to `tests/test_engine.c` and register in `main()`:
- Test manual LE framing over a real non-blocking localhost TCP pair (`net_host_start(host, 0, ...)` — port `0` binds ephemeral OS port stored in `host->listen_port`! — + `net_client_connect(cli, "127.0.0.1", host->listen_port, "CLI")`):
  - Verify `HELLO` / `HELLO_ACK` / `LOBBY_STATE` handshake succeeds and sets `host->lobby.client_connected == true`, `cli->state == NET_STATE_LOBBY`, callsigns match.
  - Verify coalesced multi-frame delivery (send 3 frames back-to-back, receive all 3 intact in order) and oversized frame rejection (`payload_len = NET_MAX_FRAME_BYTES + 1` triggers clean disconnect without crash/overflow).
  - Verify protocol version mismatch (`proto_ver = 99u` in `HELLO`) returns rejected `HELLO_ACK` and closes cleanly with `"VERSION MISMATCH"`.
- Generate `OP.05` (`160×160`) via `campaign_start_pvp_mission`:
  - Encode with `net_encode_map_init(m, c, w, 1u, buf, sizeof(buf))`; assert `encoded_len > 0 && encoded_len < NET_MAX_FRAME_BYTES`.
  - Decode into fresh `m2`, `c2`, `w2` via `net_decode_map_init`; assert bit-exact equality of `w`, `h`, all `terrain[]`, `height[]`, `variant[]`, `prop_kind[]`, `prop_hp[]`, `depot_count`/`depots[]`, `building_count`/building footprints & kinds, `vheight[]` within `<= 0.005f`, AND verify wire FOW hygiene: `c2->econ[0].req == 0.0f` and `c2->econ[0].rally_tx == 0` (host's economy not leaked to client!), while `c2->econ[1]` matches `c->econ[1]` (`hq/brk/tfac` IDs, `req`, `pop_cap`, `rally`).
  - Cleanly `net_shutdown` both peers (verified 0 ASan leaks).

- [ ] **Step 2: Run test to verify RED**

Run: `make test`
Expected: FAIL to compile (`net.h: No such file or directory`).

- [ ] **Step 3: Implement `src/net.h`, `src/net.c`, and add `src/net.c` to `Makefile`**

- Create `src/net.h` with all constants, message types (`NET_MSG_HELLO` through `NET_MSG_BYE`, including `NET_MSG_RETURN_LOBBY`), `net_cmd_t`, `net_lobby_state_t`, `net_lan_host_t`, `net_session_t` (using fixed `512 KB` send/recv buffers and snapshot baseline arrays so `net_session_t` is heap-allocated once with zero per-frame allocations).
- Create `src/net.c`:
  - Cross-platform socket wrapper (`#ifdef _WIN32` Winsock2 + `WSAStartup(2, 2)`, POSIX `fcntl`/`O_NONBLOCK`/`MSG_NOSIGNAL` + `SIGPIPE` ignore, `TCP_NODELAY`, `SO_REUSEADDR`, ephemeral port read via `getsockname` when `port == 0` for collision-free unit tests!).
  - Strict manual little-endian byte reader/writer (`wr_u8/u16/u32/i16/f32`, `rd_u8/u16/u32/i16/f32`) with cursor bounds checks.
  - RLE encoder/decoder for `uint8_t` tile arrays and quantized `uint16_t` `vheight` (`roundf(vh * 256.0f)`), followed by `map_recompute_shadows(m)` on client decode.
  - UDP LAN beacon broadcast (48-byte `ISMP` packet every `1.0 s`) and non-blocking UDP listener (`SO_REUSEADDR`, graceful no-op if bind fails locally).
  - Non-blocking Lobby state machine (`HELLO`/`HELLO_ACK`, `LOBBY_STATE`, `LOBBY_READY`, `PING`/`PONG` every `1.0 s` + `10.0 s` timeout watchdog, `MAP_INIT` + `MATCH_START`).
- Add `src/net.c` to `CORE_SRCS` in `Makefile`.

- [ ] **Step 4: Run test to verify GREEN**

Run: `make test`
Expected: `Summary: 83 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.

- [ ] **Step 5: Commit Task 2**

```bash
git add src/net.h src/net.c Makefile tests/test_engine.c
git commit -m "feat: add non-blocking POSIX/Winsock2 TCP framing, LAN discovery, lobby handshake, and RLE map sync"
```

---

### Task 3: Authoritative Command Execution, FOW-Filtered 20 Hz Delta Snapshots, Path/FX Streaming, Interpolation & Rematch

**Files:**
- Modify: `src/net.h`
- Modify: `src/net.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`units_order_*_list`, `campaign_start_pvp_mission`, `campaign_check_outcome_for`, `campaign_bldg_hp_visible`), Task 2 (`net_session_t`, `net_send_frame`, `net_recv_frame`, `net_encode_map_init`, `net_decode_map_init`).
- Produces:
  - `src/net.h`:
    - `bool net_apply_command(const net_cmd_t* cmd, map_t* m, unit_world_t* w, campaign_t* c, astar_ctx_t* astar, path_queue_t* q, bool is_local_ui);`
    - `bool net_send_command(net_session_t* n, const net_cmd_t* cmd);`
    - `void net_reset_match_baselines(net_session_t* n, const map_t* m, const unit_world_t* w);`
    - `void net_host_step(net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c, astar_ctx_t* astar, path_queue_t* q, float real_dt, uint32_t sim_tick);`
    - `void net_client_step(net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c, float real_dt);`
    - `void net_client_tick_visuals(net_session_t* n, map_t* m, unit_world_t* w, float real_dt);`
    - `bool net_host_send_match_end(net_session_t* n, uint8_t winner_faction, uint8_t reason, const campaign_t* c);`
    - `bool net_host_return_to_lobby(net_session_t* n);`
    - `bool net_send_chat(net_session_t* n, uint8_t sender_faction, const char* text);`

- [ ] **Step 1: Write the failing test**

Add `test_mp_loopback_lobby_snapshots_and_fow_honesty` to `tests/test_engine.c` and register in `main()`:
- Allocate Host (`m_h, w_h, c_h, astar_h, q_h, net_h`) and Client (`m_c, w_c, c_c, net_c`) in-process on localhost ephemeral port.
- Complete full Lobby flow: `net_host_start` → `net_client_connect` → poll until `NET_STATE_LOBBY` → `net_client_set_ready(net_c, true)` → `campaign_start_pvp_mission` (`OP.01`, `fow_enabled = true`) → `net_host_start_match` → poll until both peers reach `NET_STATE_IN_MATCH`.
- Tick Host sim + `net_host_step` (`real_dt = 0.05f`) and Client `net_client_step` + `net_client_tick_visuals` across several snapshot intervals:
  - Assert Client has all its own `faction == 1` units active (`== player_start_units`) and ZERO enemy `faction == 0` units (since West army is outside East FOW at match start — **proves wire-level FOW honesty!**).
  - Assert Client sees `c_c->econ[0]` enemy HQ HP as `0/0` while unexplored (`net_c->enemy_hq_known == false`).
  - Send Client `NET_CMD_MOVE` for a subset of `faction 1` units + `NET_CMD_PRODUCE` (`UNIT_SOLDIER`) + `NET_CMD_RALLY` + forged `NET_CMD_MOVE` referencing a `faction 0` unit ID:
    - Assert Host moves Client's units (and sends `NET_MSG_UNIT_PATHS` so `w_c` displays their waypoints!), ignores forged `faction 0` unit ID, enqueues and spawns the new soldier in `c_h->econ[1]` and streams it to Client!
  - Move one Host unit directly into East's `FOG_VISIBLE` range -> tick snapshot -> assert that exact Host unit appears in `w_c`; then teleport that Host unit back to West outside `FOG_VISIBLE` -> tick snapshot -> assert `w_c` removes it (`!w_c->units[id].active`)!
  - Explore Host's `BLDG_BARRACKS` briefly with a Client unit, pull the Client unit away so `BLDG_BARRACKS` becomes `FOG_EXPLORED` (not `FOG_VISIBLE`), damage Host's `BLDG_BARRACKS` by `200 HP` on Host, tick snapshot -> assert Client's `m_c->buildings[h_brk].hp` stays frozen at pre-fog value (zero live HP leak in `FOG_EXPLORED`!), then bring Client unit back to `FOG_VISIBLE` -> assert Client's `m_c->buildings[h_brk].hp` updates immediately!
  - Collapse Host's `HQ` -> assert Host sends `NET_MSG_MATCH_END` (`winner = 1`, `reason = HQ_DESTROYED`) and Client transitions to `NET_STATE_RESULT` with `winner == 1`.
  - Test rematch: call `net_host_return_to_lobby(net_h)` → poll both peers → assert both return to `NET_STATE_LOBBY` over the SAME TCP socket with `ready == false` and clean baselines; start match #2 on `OP.02` (`144×144`), verify Client receives clean `144×144` map & fresh units with zero ghosts from `OP.01`.
  - Send `net_disconnect` (`NET_MSG_BYE`) -> poll -> assert clean disconnect state and 0 ASan/UBSan leaks on `net_shutdown`.
  - Also test bidirectional `NET_MSG_CHAT` (`net_send_chat` Client → Host and Host → Client, sanitizing non-ASCII control chars, verifying chat log delivery on both sides in lobby and in-match).

- [ ] **Step 2: Run test to verify RED**

Run: `make test`
Expected: FAIL to compile (`net_apply_command`, `net_host_step`, `net_client_step`, `net_host_return_to_lobby` undeclared).

- [ ] **Step 3: Implement Task 3 in `src/net.h` and `src/net.c`**

- Implement `net_apply_command`: validates `cmd->faction < 2u` and `cmd->unit_count <= NET_MAX_CMD_UNITS`, routes `NET_CMD_MOVE` (`units_order_move_list`), `NET_CMD_BLDG_INTERACT` (`units_order_building_interact_list`), `NET_CMD_RETREAT` (`units_order_retreat_to_repair_list`), `NET_CMD_EJECT` (`units_eject_garrison_list`), `NET_CMD_PRODUCE` (`campaign_hq_enqueue`), `NET_CMD_CANCEL` (`campaign_hq_cancel_last`), `NET_CMD_RALLY` (`campaign_hq_set_rally`), `NET_CMD_AIRSTRIKE` (checks `econ[f].req >= 120.0f && w->air_cd[f] <= 0.0f`, deducts `120.0f` on success).
- Implement `net_reset_match_baselines` & `net_host_step`:
  - Drains incoming `NET_MSG_CMD`, executes `net_apply_command(..., false)`, sends compact `NET_MSG_UNIT_PATHS` (up to 16 decimated waypoints per newly pathed client unit).
  - Accumulates `snap_accum += real_dt`; every `0.05f` (skipping if TCP send buffer `> 65536` bytes for backpressure), encodes `NET_MSG_SNAPSHOT`:
    - Header + `econ[client_faction]` + `ehq_hp`/`ehq_hp_max` (0/0 if `fow_enabled && ehq_fog == FOG_UNEXPLORED`),
    - Unit removals & `28 B` quantized delta updates (FOW-culled for `client_faction`),
    - Building deltas (skipping `FOG_UNEXPLORED`, freezing `hp_q` and zeroing `occ_count` for enemy non-HQ buildings in `FOG_EXPLORED`),
    - Dirty tile deltas (`terrain`, `prop_kind`, `prop_hp`, `ice_broken`, `scrap`) tracked with `prev_tile_fog_seen[]` so mutated tiles revealed later sync cleanly,
    - FOW-filtered new tracers, decals, particles (cap 64), audio events (cap 32), and active airstrikes.
  - Handles `PING`/`PONG` (`1.0 s` cadence, `10.0 s` timeout watchdog) and `NET_MSG_BYE`.
- Implement `net_client_step` & `net_client_tick_visuals`:
  - Decodes `NET_MSG_MAP_INIT`, `NET_MSG_MATCH_START`, `NET_MSG_SNAPSHOT`, `NET_MSG_UNIT_PATHS`, `NET_MSG_MATCH_END`, `NET_MSG_RETURN_LOBBY`, `NET_MSG_BYE`.
  - Records `interp_prev` → `interp_curr` per unit, updates adaptive `interp_dt = clamp(elapsed, 0.03f, 0.12f)`, calls `units_update_fog(w, m)` on snapshot arrival, preserves local `u->selected` bits for active local-faction units, and advances client visual timers (`tracers`, `particles`, `decals`, `path_fade`, `move_marker_timer`, `lightning_flash`) every frame at 60 FPS.

- [ ] **Step 4: Run test to verify GREEN**

Run: `make test`
Expected: `Summary: 84 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.

- [ ] **Step 5: Commit Task 3**

```bash
git add src/net.h src/net.c tests/test_engine.c
git commit -m "feat: add host command handler, 20Hz FOW-filtered delta snapshots, client interpolation, and rematch flow"
```

---

### Task 4: Full `local_faction` Renderer Parameterization, Lobby UI, Main Loop, CLI Smoke & Cross-Platform Verification

**Files:**
- Modify: `src/campaign.h`
- Modify: `src/render.h`
- Modify: `src/render.c`
- Modify: `src/main.c`
- Modify: `README.md`

**Interfaces:**
- Consumes: Task 1 (`units_order_*_list`, `campaign_start_pvp_mission`, `campaign_check_outcome_for`), Tasks 2–3 (`net_session_t`, `net_host_start`, `net_client_connect`, `net_discovery_*`, `net_lobby_poll`, `net_host_start_match`, `net_apply_command`, `net_send_command`, `net_host_step`, `net_client_step`, `net_client_tick_visuals`, `net_host_send_match_end`, `net_host_return_to_lobby`).
- Produces: complete interactive 2-player LAN/IP Lobby + 1v1 PvP gameplay for both West (`faction 0`) and East (`faction 1`), CLI automation flags (`--mp-host[=PORT]`, `--mp-join=IP:PORT`, `--mp-map=0..4`), and verified Linux + Win64/Wine builds & loopback smoke.

- [ ] **Step 1: Update `src/campaign.h`, `src/render.h`, and `src/render.c`**

- In `src/campaign.h`:
  - Add `SCREEN_MP_MENU`, `SCREEN_MP_LOBBY`, `SCREEN_MP_RESULT` to `app_screen_t`.
  - Add `GAME_MODE_MULTIPLAYER` to `game_mode_t`.
  - Add MP UI actions (`UI_ACT_MULTIPLAYER`, `UI_ACT_MP_HOST`, `UI_ACT_MP_JOIN`, `UI_ACT_MP_LAN_0..3`, `UI_ACT_MP_FIELD_NAME`, `UI_ACT_MP_FIELD_ADDR`, `UI_ACT_MP_MAP_CYCLE`, `UI_ACT_MP_SWAP_SIDES`, `UI_ACT_MP_TOGGLE_FOW`, `UI_ACT_MP_READY`, `UI_ACT_MP_START`, `UI_ACT_MP_LEAVE`, `UI_ACT_MP_RETURN_LOBBY`) to `ui_action_t`.
  - Generalize `campaign_bldg_hp_visible(uint8_t bldg_kind, uint8_t bldg_faction, uint8_t local_faction, uint8_t fog)` (or keep the 3-arg version as inline wrapper for `local_faction == 0u` so existing tests stay untouched and add `campaign_bldg_hp_visible_for(kind, bldg_faction, local_faction, fog)`!).
- In `src/render.h`:
  - Raise `ui_buttons[32]` (and `s_ui_labels[32][96]` in `src/render.c`).
  - Add `uint8_t local_faction`, `bool mp_enemy_hq_known`, `int mp_rtt_ms`, `bool mp_is_host`, `int mp_input_focus` (`0=none, 1=callsign, 2=addr`), `const char* mp_callsign`, `const char* mp_join_addr`, `const char* mp_status`, `const net_session_t* net` to `render_view_t`.
- In `src/render.c`:
  - Parameterize ALL hardcoded `0u`/`1u` POV checks (`units_tile_fog`, `building_max_fog`, `draw_overlays`, enemy firing ranges, canteen aura, HQ rally line, decals, standing units, air layer, airstrikes, `render_build_ui`, `draw_campaign_hud`, building overhead tags `HQ`/`BRK`/`TFAC` vs `TARGET HQ`/`E-BRK`/`E-TFAC`, selection brackets) using `uint8_t lf = view->local_faction; uint8_t ef = (lf == 0u) ? 1u : 0u;`.
  - In `SCREEN_MAIN_MENU`: add `MULTIPLAYER  (LAN / IP)` button between `MISSION SELECT` and `SANDBOX BATTLE`.
  - In `SCREEN_PLAYING` when `game_mode == GAME_MODE_MULTIPLAYER`:
    - Top row 1 shows `ENEMY HQ: ????` when `!view->mp_enemy_hq_known && w->fog_enabled`; row 2 shows `MP HOST/CLIENT  SIDE:WEST/EAST  PING:XXms` instead of `VETS/PROMO`.
  - In `SCREEN_PAUSED` when `game_mode == GAME_MODE_MULTIPLAYER`: show `RESUME [ESC]`, `LEAVE MATCH`, `QUIT` (no `RESTART`, note `"MATCH CONTINUES LIVE IN BACKGROUND"`).
  - Draw `SCREEN_MP_MENU` (editable `CALLSIGN` + `JOIN IP:PORT` boxes with focus border & `_` cursor, `HOST MATCH`, `JOIN DIRECT`, live `LAN GAMES` rows `0..3`, status line, `BACK`), `SCREEN_MP_LOBBY` (WEST/EAST slots with callsigns & `[READY]`, Host controls `MAP`, `SWAP SIDES`, `FOW`, `START MATCH`, Client `READY`, `LEAVE LOBBY`, live `PING`), and `SCREEN_MP_RESULT` (`VICTORY` / `DEFEAT` / `DISCONNECTED`, match stats, Host `[RETURN TO LOBBY]` on `HQ_DESTROYED`, `[MAIN MENU]` / `[BACK TO MP MENU]`).

- [ ] **Step 2: Update `src/main.c` and `README.md`**

- Allocate `net_session_t* net` cleanly in `init()` and free/shutdown in `cleanup()`.
- Parameterize `local_faction` everywhere in `src/main.c` (`pick_friendly_unit`, `select_same_visible_kind`, `select_box`, `Ctrl+A`, `handle_lmb_click`, camera framing on `econ[lf].hq_bldg_id`, production/cancel/rally/airstrike/retreat/eject/move dispatch).
- Add `SAPP_EVENTTYPE_CHAR` handling for `SCREEN_MP_MENU` focused text fields (`CALLSIGN` max 15 chars, `JOIN IP:PORT` max 47 chars, printable ASCII `32..126`, plus `BACKSPACE`, `TAB`, `ENTER`) AND for opponent chat (`ENTER` opens chat bar in `SCREEN_MP_LOBBY` & live `GAME_MODE_MULTIPLAYER`, suppresses gameplay hotkeys while typing, `ENTER` sends `NET_MSG_CHAT` and closes, `ESC` cancels without pausing/leaving).
- In `frame()`:
  - In `SCREEN_MP_MENU`: `net_discovery_poll`.
  - In `SCREEN_MP_LOBBY`: Host calls `net_lobby_poll`; Client calls `net_client_step(net, &map, &world, &campaign, frame_sec)` (which handles both lobby updates and `NET_MSG_MAP_INIT` + `NET_MSG_MATCH_START` decoding directly into `map`/`world`/`campaign`); when `net->state == NET_STATE_IN_MATCH`, transition to `SCREEN_PLAYING` (`GAME_MODE_MULTIPLAYER`) framed on `local_faction`'s HQ.
  - In `GAME_MODE_MULTIPLAYER` (`SCREEN_PLAYING` or non-blocking `SCREEN_PAUSED`):
    - Lock `sim_speed = 0.66f` (never pause sim on `SCREEN_PAUSED`!).
    - Host runs fixed `units_tick` + `campaign_tick` + `net_host_step`; checks `campaign_check_outcome_for` -> calls `net_host_send_match_end` -> transitions to `SCREEN_MP_RESULT`.
    - Client runs `net_client_step` + `net_client_tick_visuals` + `osc_audio_emit_events`; transitions to `SCREEN_MP_RESULT` on `NET_MSG_MATCH_END` or disconnect, and back to `SCREEN_MP_LOBBY` on `NET_MSG_RETURN_LOBBY`.
- Add CLI flags: `--mp-host` / `--mp-host=PORT`, `--mp-join=IP:PORT`, `--mp-map=0..4` (in `--smoke-frames=N` mode, auto-ready and auto-start as soon as client joins so 2-process headless/GUI smoke runs autonomously!).
- Update `README.md` with Multiplayer LAN/IP usage and CLI flags.

- [ ] **Step 3: Run full Linux + 2-Process Loopback Smoke + Win64/Wine Verification Matrix**

Run:
```bash
make test
make -B BACKEND=glcore iso-sokol
make -B BACKEND=gles3 iso-sokol
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --no-audio
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --smoke-campaign --no-audio
DISPLAY=:0 timeout 35 ./iso-sokol --mp-host=27499 --mp-map=0 --smoke-frames=45 --no-audio > /tmp/mp_host.log 2>&1 &
HPID=$!
sleep 0.6
DISPLAY=:0 timeout 35 ./iso-sokol --mp-join=127.0.0.1:27499 --smoke-frames=45 --no-audio > /tmp/mp_cli.log 2>&1
wait $HPID
cat /tmp/mp_host.log /tmp/mp_cli.log
make -B win64 && make -B win64-gl && make win64-dist && make -B test_engine.exe
WINEDEBUG=-all wine ./test_engine.exe
DISPLAY=:0 LIBGL_ALWAYS_SOFTWARE=1 WINEDEBUG=-all timeout 45 wine ./iso-sokol.exe --smoke-frames=30 --smoke-campaign --no-audio | cat
```
Expected:
- Linux `make test`: `Summary: 84 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.
- Wine `test_engine.exe`: `Summary: 84 run, 0 failed`, 0 warnings.
- Live 2-process Linux loopback smoke: BOTH Host and Client print `SMOKE OK frames=45 ... slog_errors=0` and exit 0.
- All Linux (`gles3`, `glcore`) and Win64 (`d3d11`, `glcore`) builds exit 0 with 0 warnings; Wine D3D11 smoke prints `SMOKE OK ... slog_errors=0`.

- [ ] **Step 4: Commit Task 4**

```bash
git add src/campaign.h src/render.h src/render.c src/main.c README.md
git commit -m "feat: wire 2-player LAN/IP lobby UI, local_faction rendering, and multiplayer main loop"
```
