# Iso-Sokol — 2-Player Multiplayer & LAN/IP Lobby Design Spec

**Date:** 2026-12-30
**Project:** `iso-sokol` (Project 2, following `feat/massive-missions-production-detail` merged at `1fbe3b4`)
**Target Platforms:** Linux (`gles3` + `glcore`) and Windows x86_64 (`d3d11` + `glcore` via MinGW-w64), with full cross-play Linux ↔ Windows.

---

## 1. Intent & Why

Bring real-time 2-player head-to-head tactical battles (`West` vs `East`) to `iso-sokol` with an in-game Lobby supporting automatic LAN discovery and direct `IP:port` connections, built strictly in pure C11 (`POSIX` + `Winsock2`) with zero external dependencies.

Players should be able to launch two instances on the local network (Linux ↔ Linux, Windows ↔ Windows, or Linux ↔ Windows) or over VPN/Tailscale/port-forward, pick any of the 5 distinct Campaign maps (`OP.01–OP.05`), ready up in the Lobby, and fight a full combined-arms 1v1 match (`HQ + Barracks + Tank Factory` parallel production, honest per-faction Fog of War, repair/retreat, airstrikes, dynamic weather, destroy-enemy-HQ victory) with zero desyncs.

This spec covers **Phase A (LAN discovery + direct `IP:port`)** while isolating transport framing so **Phase B (public internet lobby/relay server)** can plug beneath the same framed connection layer in a follow-up project without rewriting game networking.

---

## 2. Goals, Non-Goals & Anti-Goals

### Goals
1. **In-Game Multiplayer Menu & Lobby (`SCREEN_MP_MENU`, `SCREEN_MP_LOBBY`, `SCREEN_MP_RESULT`):**
   - `HOST MATCH` (listens on TCP port, default `27450`, and broadcasts UDP LAN discovery beacons every `1.0 s` on UDP port `27451`).
   - Live LAN server browser (up to 4 discovered hosts with callsign, map title, `IP:port`, and age) + direct `IP:port` and `CALLSIGN` text fields (printable ASCII via `SAPP_EVENTTYPE_CHAR`).
   - 2-slot Lobby showing both players, sides (`WEST / FACTION 0` vs `EAST / FACTION 1`), RTT ping (`ms`), and `READY` status.
   - Host lobby settings: map selector (`OP.01..OP.05`), `SWAP SIDES`, `FOW: ON/OFF`, and `START MATCH` (enabled once client is connected and Ready).
2. **Symmetric 1v1 PvP Gameplay on `OP.01–OP.05`:**
   - Both players receive identical starting requisition (`start_req`), identical population cap (`player_pop_cap`), identical income multiplier (`1.0x`), identical HQ HP (`player_hq_hp`), identical airstrike cooldown (`25.0 s`), and symmetric starting divisional forces (no AI takeover of faction 1, no Campaign save-file or veteran-roster mutation).
   - Full `local_faction` parameterization (`0` or `1`) across simulation commands, Fog of War, HUD, base selection, unit selection, camera framing, and OSC spatialized audio.
   - Victory when enemy `HQ` collapses; Defeat when own `HQ` collapses; clean disconnect screen if peer drops mid-match.
3. **Zero-Desync Cross-Platform Networking (Host-Authoritative + Compact Delta Snapshots):**
   - Host runs the single authoritative `60 Hz` simulation (`units_tick` + `campaign_tick`) for both factions.
   - Client sends tiny discrete command messages (`MOVE`, `BLDG_INTERACT`, `RETREAT`, `EJECT`, `PRODUCE`, `CANCEL`, `RALLY`, `AIRSTRIKE`).
   - Host sends `MSG_MAP_INIT` (RLE-compressed authoritative map + buildings once at match start, eliminating initial `libm` mapgen divergence across Linux/Windows) and streams `20 Hz` compact FOW-filtered delta snapshots + terrain/building/FX/path events.
   - Client interpolates unit positions smoothly at `60 FPS` and computes `fog[local_faction]` locally from its own friendly units (0 wire bytes for FOW grid, true wire-level FOW security for enemy units/tracers/audio/building HP).
4. **CLI Flags & Automated Verification:**
   - CLI automation flags (`--mp-host[=PORT]`, `--mp-join=IP:PORT`, `--mp-map=0..4`, `--smoke-frames=N`) plus deterministic in-process loopback TCP unit tests in `tests/test_engine.c` (passing under Linux ASan+UBSan and Wine Win64).

### Non-Goals (Deferred to Later Projects)
- **Public internet lobby/matchmaking server and NAT relay (Phase B):** explicitly deferred to follow-up project; Phase A preserves a clean framed connection interface (`net_conn_t`) for future relay plug-in.
- **3–4 player FFA / 2v2 / 2-player Co-op vs AI:** out of scope for this first multiplayer milestone (starts strictly at 2 players 1v1 PvP).
- **Mid-match hot-reconnect / spectator slots / replay recording:** out of scope; disconnect terminates the match cleanly to `SCREEN_MP_RESULT`.
- **External networking libraries (ENet, SDL_net, libuv, OpenSSL):** forbidden; pure C11 POSIX sockets + Windows Winsock2 (`-lws2_32`, already linked).

### Anti-Goals (Failure Conditions Even If It Compiles)
- **Any Linux ↔ Windows desync** (e.g., from client independently simulating `sinf`/`atan2f`/`hypotf` or generating divergent `vheight` terrain).
- **Wire-level Fog of War leaks** (sending hidden enemy unit coordinates, hidden enemy tracers, hidden enemy audio, or hidden enemy `E-BRK`/`E-TFAC` live HP to the client when `fow_enabled` is ON).
- **Blocking network I/O stalling the 60 FPS Sokol render loop** (every socket MUST be non-blocking; partial TCP reads/writes buffered cleanly).
- **Regressing single-player Sandbox or 5-mission Campaign** (all 81 existing unit tests and single-player UX must remain 100% intact).

---

## 3. Approaches Considered

| Approach | Summary | Tradeoffs | Decision |
|---|---|---|---|
| **1. Host-Authoritative + Compact Delta Snapshots (`TCP_NODELAY` + UDP LAN broadcast)** | Host runs authoritative 60 Hz sim for both players; Client sends discrete commands; Host streams initial RLE map + 20 Hz FOW-filtered delta snapshots & FX events over non-blocking TCP; Client interpolates at 60 FPS. | **Pros:** Zero desyncs across Linux glibc / Windows MinGW / ARM64 (ignores 190+ `libm` float calls), genuine wire-level FOW security, no custom UDP fragmentation/reliability bugs above 1400 B MTU, direct plug-in for Phase B TCP relay. **Cons:** ~40–150 KB/s peak bandwidth in 480-unit OP.05 (trivial on LAN/VPN), 1-RTT input latency for client, requires snapshot codec + client interpolation. | **Selected (User Pick #1)** |
| **2. Deterministic Lockstep (Commands + CRC)** | Both peers run full 60 Hz sim, exchanging only input commands per lockstep turn + periodic state checksum. | **Pros:** ~1–2 KB/s bandwidth, native local FX/paths. **Cons:** High cross-platform desync risk across 190+ `libm` transcendentals (`sinf`/`cosf`/`atan2f`/`hypotf`/`powf`) between glibc and MinGW; no wire-level FOW security; unrecoverable desyncs. | Rejected |
| **3. Hybrid Lockstep + Full-State Resync** | Lockstep with periodic full-state dump fallback. | Pays cost of both lockstep determinism and multi-megabyte full-state resync stalls (`map_t` 1.32 MB + `unit_world_t` 2.97 MB). | Rejected |

---

## 4. Technical Design

### 4.1. New Module: `src/net.h` & `src/net.c` (Pure C11 POSIX / Winsock2)

#### Sockets & Portability
- Non-blocking sockets on both Linux (`fcntl(fd, F_SETFL, O_NONBLOCK)`, `MSG_NOSIGNAL` / ignore `SIGPIPE`) and Windows (`ioctlsocket(FIONBIO)`, shared `WSAStartup(2, 2)` helper).
- TCP stream sockets set `TCP_NODELAY = 1` and `SO_REUSEADDR = 1` (listener).
- UDP LAN discovery socket (`default port 27451`):
  - Host broadcasts a fixed 48-byte `net_beacon_t` packet to `255.255.255.255:27451` every `1.0 s` while in `SCREEN_MP_LOBBY` with open client slot (`magic "ISMP"`, `proto_ver`, `tcp_port`, `mission_idx`, `fow_enabled`, `players_cur`, `players_max = 2`, `host_name[16]`).
  - Client in `SCREEN_MP_MENU` binds UDP `27451` (`SO_REUSEADDR`, non-blocking; graceful degradation if port already bound locally on same machine — manual `IP:port` still works!) and maintains up to `NET_MAX_LAN_HOSTS = 4` entries (auto-expiring after `4.0 s` without beacon; source IP taken from `recvfrom`).

#### Wire Framing (Relay-Ready Transport Abstraction)
Every TCP message uses a little-endian framed header (explicit manual LE encode/decode helpers — zero struct packing UB):
```
[uint32_t payload_len] [uint8_t msg_type] [uint8_t payload[payload_len]]
```
- Maximum single frame size: `NET_MAX_FRAME_BYTES = 262144` (256 KB — easily fits RLE `MSG_MAP_INIT` even for `160×160`; oversized/malformed frames trigger immediate clean disconnect).
- Fixed-size ring/linear send (`512 KB`) and receive (`512 KB`) byte buffers inside heap-allocated `net_session_t` (zero heap allocations per frame).
- **Backpressure rule for snapshots:** If the host's TCP send buffer already holds `> 64 KB` of unsent bytes, the host skips generating the next `MSG_SNAPSHOT` (still sending critical `MSG_MATCH_END`/`MSG_PING` and retaining dirty state in `prev_*` baseline so nothing is ever lost when the buffer drains).
- **Protocol version:** `NET_PROTO_VERSION = 1u`, checked in `MSG_HELLO` / `MSG_HELLO_ACK`; version mismatch disconnects cleanly with `"VERSION MISMATCH"`.

#### Message Types (`net_msg_type_t`)
| Type | Direction | Purpose |
|---|---|---|
| `NET_MSG_HELLO` (1) | C → H | `proto_ver`, `callsign[16]` |
| `NET_MSG_HELLO_ACK` (2) | H → C | `accepted (u8)`, `reason (u8)`, `client_slot (u8)`, `host_name[16]` |
| `NET_MSG_LOBBY_STATE` (3) | H → C | `mission_idx`, `host_faction (0 or 1)`, `fow_enabled`, `host_ready`, `client_ready`, `client_connected`, `host_name[16]`, `client_name[16]`, `rtt_ms` |
| `NET_MSG_LOBBY_READY` (4) | C → H | `ready (u8)` |
| `NET_MSG_MAP_INIT` (5) | H → C | Authoritative initial map after `campaign_start_pvp_mission`: `w, h`, `mission_idx`, `weather_kind`, `temp_c`, `freeze_level`, `fow_enabled`, `client_faction`, RLE-encoded tile arrays (`terrain`, `height`, `variant`, `prop_kind`, `prop_hp`), RLE-encoded quantized `vheight` (`uint16_t` = `round(vh * 256)`), `depot_count + depots[]`, `building_count + buildings[]` (with `occupant_count = 0` for non-local buildings), and **client-only** initial `econ[client_faction]` (`hq/brk/tfac` IDs, `req`, `pop_cap`, `rally` — never sending enemy `req` or enemy `rally`). |
| `NET_MSG_MATCH_START` (6) | H → C | `start_tick (u32)`, `client_faction (u8)` — transitions both peers into `SCREEN_PLAYING` (`GAME_MODE_MULTIPLAYER`) and frames camera on `local_faction`'s HQ. |
| `NET_MSG_CMD` (7) | C → H | Player command (`net_cmd_t`): `cmd_kind`, `arg0`, `arg1`, `fx`, `fy`, `unit_count (<= 256)`, `uint16_t unit_ids[unit_count]`. |
| `NET_MSG_SNAPSHOT` (8) | H → C | Authoritative `20 Hz` delta state (see §4.2). |
| `NET_MSG_UNIT_PATHS` (9) | H → C | Compact A* preview waypoints for client's own newly pathed units (`unit_id`, `wp_count <= 16` decimated `(x_q, y_q)` pairs) so client sees green A* motion lines. |
| `NET_MSG_PING` / `NET_MSG_PONG` (10/11) | H ↔ C | `uint32_t seq`, `uint32_t sent_ms` — sent every `1.0 s` for live RTT measurement (`rtt_ms`) and `10.0 s` timeout watchdog. |
| `NET_MSG_MATCH_END` (12) | H → C | `winner_faction (u8)`, `reason (0=HQ_DESTROYED, 1=HOST_QUIT, 2=CLIENT_QUIT)`, `mission_time`, `kia[2]`. |
| `NET_MSG_RETURN_LOBBY` (13) | H → C | After `HQ_DESTROYED`, Host returns both peers to `SCREEN_MP_LOBBY` over the existing TCP connection (resets `ready`, `prev_*` snapshot baselines, and `last_sent_map_gen` for instant rematch / map change / `SWAP SIDES`). |
| `NET_MSG_BYE` (14) | H ↔ C | Clean graceful leave/shutdown notice (closes TCP connection). |
| `NET_MSG_CHAT` (15) | H ↔ C | `[uint8_t sender_faction][uint8_t text_len][char text[<=79]]` — printable ASCII (`32..126`) chat message between Host and Client in both `SCREEN_MP_LOBBY` and live `SCREEN_PLAYING`. |

### 4.2. Snapshot Encoding, Wire-Level FOW Filtering & Client Interpolation

#### What `MSG_SNAPSHOT` Carries (Wall-Clock 20 Hz = every `50 ms`)
1. **Header (`28 B`):** `sim_tick (u32)`, `mission_time (f32)`, `weather_kind (u8)`, `temp_c_q (i16, 0.1C)`, `freeze_q (u8, 0..255)`, `lightning_q (u8, 0..255)`, `air_cd_local (u16, 0.01s)`, `kia[0] (u32)`, `kia[1] (u32)`.
2. **Local Economy & Enemy HQ Summary (~110 B):**
   - Full `econ[client_faction]` (`req`, `req_rate`, `pop_cap`, `rally_tx/ty`, `hq/brk/tfac_bldg_id`, 3 `prod_queue_t` queues + timers/totals).
   - **Strict FOW for Enemy HQ (Architect call):** When `fow_enabled && units_bldg_fog(w, client_faction, enemy_hq) == FOG_UNEXPLORED`, host sends `ehq_hp = 0, ehq_hp_max = 0` and HUD displays `ENEMY HQ: ????`; once `enemy_hq` is explored (`FOG_EXPLORED` or `FOG_VISIBLE`, or `fow_enabled == false`), host populates live `ehq_hp` / `ehq_hp_max` (consistent with `campaign_bldg_hp_visible`).
3. **Unit Removals (`u16 count`, `u16 ids[]`):**
   - Any unit `id` that was previously sent to the client (`prev_unit_sent[id] == true`) and is now either `!active` OR hidden from `client_faction` (`fow_enabled && u->faction != client_faction && units_tile_fog(w, client_faction, tx, ty) != FOG_VISIBLE`).
   - On client: marks `client_world.units[id].active = false` and clears `selected` if hidden/dead.
4. **Unit Updates (`u16 count`, `net_unit_snap_t[]`, 28 bytes each):**
   - Only units visible to client (all active `client_faction` units, plus active enemy units where `!fow_enabled || units_tile_fog(w, client_faction, tx, ty) == FOG_VISIBLE`) whose quantized fields differ from `prev_units[id]` (or were not yet sent):
     - `uint16_t id`
     - `int16_t x_q, y_q` (`x * 64.0f`, range `0..511.98`)
     - `int16_t vx_q, vy_q` (`vx * 64.0f`)
     - `uint16_t hp, hp_max, ammo, ammo_max, xp`
     - `uint8_t kind, faction, facing, state_psych_rank` (packed: state 2b | psych 2b | rank 2b | retreating 1b | garrison_flag 1b)
     - `int8_t garrison_bldg`
     - `uint8_t supply_pct, morale_pct, supp_pct, anim_q, heal_fx_flag`
   - Note: `prev_unit_sent[id]` tracks last quantized snapshot sent; idle unchanged units cost **0 bytes**.
5. **Building Deltas (`u16 count`, `net_bldg_snap_t[]`, 12 bytes each):**
   - Only buildings whose client-visible fields changed since `prev_bldgs[b]`:
     - `uint8_t id, active, occ_count, occ_faction`
     - `uint16_t hp_q, hp_max_q`
   - **Wire-level FOW honesty:** If `fow_enabled && bl->faction != client_faction`:
     - While `units_bldg_fog(w, client_faction, bl) == FOG_UNEXPLORED`: do not send live updates.
     - While `FOG_EXPLORED` and `bl->kind != BLDG_HQ`: freeze `hp_q` at last `FOG_VISIBLE` value (and send `occ_count = 0`) so client never learns live hidden artillery damage or hidden enemy garrison counts!
     - Only when `bl->active` transitions to `false` (collapsed) while explored/visible, or when `FOG_VISIBLE`, send current `hp/active/occupants`.
6. **Tile Deltas (`u16 count`, `net_tile_delta_t[]`, 8 bytes each):**
   - Host checks `m->generation != last_sent_map_gen`; when changed, diffs `terrain`, `prop_kind`, `prop_hp`, `ice_broken`, `scrap` against `prev_*` (respecting `FOG_UNEXPLORED` if `fow_enabled`: unexplored tiles defer until explored/visible, or only sync explored/visible tiles on fog transition? **Cleaner & simpler:** tile terrain/prop/ice/scrap mutations are rare events — emit changed tiles only for cells where `!fow_enabled || fog[client_faction][idx] != FOG_UNEXPLORED`, and keep a `uint8_t prev_tile_fog_seen[MAP_MAX_CELLS]` bit so when a tile becomes explored for the first time after a mutation, its current terrain/prop/ice/scrap is synced in that snapshot! Zero FOW leak AND zero stale visuals!).
   - Client increments `client_map.generation++` when any tile delta arrives so shadows/render stay fresh.
7. **Transient Event Deltas (FOW-filtered for `client_faction`):**
   - New **tracers** (only if friendly OR origin/dest tile is `FOG_VISIBLE` to `client_faction`; if origin hidden, clip origin on host or preserve `render.c`'s existing `hide_origin` check).
   - New **decals** (tracks only if friendly or `FOG_VISIBLE`; blood/corpses/wrecks if `FOG_VISIBLE` or `FOG_EXPLORED`).
   - New **particles** (capped at 64/snapshot, `FOG_VISIBLE` only).
   - New **audio events** (capped at 32/snapshot, friendly or `FOG_VISIBLE` only — client feeds them into `osc_audio_emit_events` using client's own camera!).
   - Active **airstrikes** (`MAX_AIRSTRIKES = 8`, filtered by `as->faction == client_faction || FOG_VISIBLE`).

#### Client Smooth 60 FPS Rendering, Timing & Interpolation (Architect call)
- **Simulation speed & pause in MP (Architect call):** `sim_speed` is locked to `0.66f` in `GAME_MODE_MULTIPLAYER` (matching Campaign tactical pacing; `[`/`]`/`0` speed keys and `SPACE` pause are disabled during live MP matches so neither peer can freeze or desync timing). `ESC` opens a non-blocking local menu overlay (`RESUME`, `LEAVE MATCH`, `QUIT` — no `RESTART` button) while the live match continues running in the background; `LEAVE MATCH` sends `NET_MSG_BYE` and returns to `SCREEN_MP_MENU`.
- **Wall-clock 20 Hz snapshot cadence:** Host emits `MSG_SNAPSHOT` on a wall-clock `50 ms` accumulator (`snap_accum += frame_sec`) rather than a fixed tick count, because at `sim_speed = 0.66f` 3 sim ticks take ~75.8 ms.
- Client does NOT run `units_tick` or `campaign_tick`.
- Instead, client runs a lightweight `net_client_tick_visuals(net, &client_world, &client_map, dt)` every frame:
  - Interpolates each active unit's `(x, y)` smoothly from `interp_prev` to `interp_curr` over measured `interp_dt` (`clamp(time_since_last_snap, 0.03f, 0.12f)`, default `0.05f`), snapping immediately if distance `> 3.0` tiles (teleport/garrison eject) or newly spawned.
  - Advances client-side visual timers (`tracer.life`, `particle.life/pos`, `decal.age`, `move_marker_timer`, `weather.lightning_flash`, `unit.path_fade`) so tracers, explosions, blood pools, rain/snow, and A* motion lines animate at full silky 60 FPS!
  - Calls `units_update_fog(&client_world, &client_map)` locally whenever a snapshot arrives (with `fog_enabled` synced from host) so `client_world.fog[client_faction]` is always exact at 0 wire bytes!
  - Client preserves local UI `u->selected` bits across snapshots for its own `local_faction` units (automatically clearing `selected` only if a unit dies or is removed).

### 4.3. Core Engine Parameterization (Faction-Agnostic Commands & PvP Setup)

1. **Faction-Scoped Command API in `src/units.h` / `src/units.c`:**
   - Add:
     - `void units_order_move_list(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, uint8_t faction, const uint16_t* ids, int count, int gx, int gy);`
     - `void units_order_building_interact_list(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, uint8_t faction, const uint16_t* ids, int count, int bldg_id);`
     - `void units_eject_garrison_list(unit_world_t* w, map_t* m, uint8_t faction, const uint16_t* ids, int count);`
     - `int units_order_retreat_to_repair_list(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, uint8_t faction, const uint16_t* ids, int count);`
   - Validation inside every `*_list` function: ignore any `id >= MAX_UNITS`, `!u->active`, or `u->faction != faction` (so a buggy or malicious client can NEVER command host's units!).
   - Existing `units_order_move`, `units_order_building_interact`, `units_eject_garrison_selected`, and `units_order_retreat_to_repair` collect selected `faction == 0u` unit IDs and call the corresponding `*_list` function (100% backward compatible).
   - Fix `units_call_airstrike` cooldown: when `!w->ai_enabled` (PvP), BOTH factions get symmetric `25.0f` s cooldown (preserve `45.0f` for AI faction 1 when `w->ai_enabled == true`).
   - Fix `units_tick` micro-autonomy (`units.c:4156`): ensure `u->selected` never creates faction 0 vs 1 asymmetry when `!w->ai_enabled` (add `bool pvp_mode` to `unit_world_t` — when `pvp_mode == true`, ignore `u->selected` inside `units_tick` completely!).
   - Also keep `move_marker_x/y/timer` local to the issuing player's UI (never overwrite host's move marker when executing a remote client's `MOVE` command).

2. **Symmetric PvP Match Setup in `src/campaign.h` / `src/campaign.c`:**
   - Add `bool pvp_mode` to `campaign_t`.
   - Add `void campaign_start_pvp_mission(campaign_t* c, int mission_idx, uint32_t seed, bool fog_enabled, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q);`
     - Uses `map_generate_campaign(m, mission_idx, ms->map_w, ms->map_h, seed, &lay)`.
     - **PvP Map Symmetry Post-Pass (Architect call):** Converts all pre-baked non-base midfield `BLDG_BUNKER`, `BLDG_CORNER_BLOCK`, and `BLDG_FACTORY` buildings on the map to `DEPOT_FACTION_NEUTRAL` while keeping each side's symmetric rear `DEPOT`, `CANTEEN`, and `WAREHOUSE` ownership intact. This guarantees exact mathematical `req_rate` parity on frame 0 across all 5 maps (`OP.01–OP.05`, eliminating OP.05's `+10 req/s` faction-1 factory advantage) and makes every midfield bunker and industrial plant a contested capturable objective.
     - Places symmetric `HQ` (`hp = ms->player_hq_hp`), `BARRACKS` (`550`), and `TANK_FACTORY` (`750`) + graded road spurs for BOTH factions `0` and `1` (NO extra enemy bunkers or asymmetric forward garrison waves!).
     - Sets BOTH `econ[0]` and `econ[1]` to identical `req = ms->start_req`, `pop_cap = ms->player_pop_cap`, `income_mult = 1.0f`, `prod_split = true`.
     - Spawns identical divisional starting armies (`ms->player_start_units` each, same class ratios, mirrored around each side's `HQ`/`BRK`/`TFAC`).
     - Sets `w->ai_enabled = false`, `w->pvp_mode = true`, `w->fog_enabled = fog_enabled`, `c->pvp_mode = true`, and updates `units_update_fog(w, m)` for both factions.
   - In `campaign_tick`: when `c->pvp_mode == true`, skip `tick_ai_production` and `tick_ai_hq_spot_and_wave`, and allow BOTH factions' `econ[0]` and `econ[1]` to earn passive income, salvage scrap, and run 3-branch production identically (verify `tick_income` & `tick_scrap_salvage` & `tick_production` already loop `f = 0..1` — yes, and `campaign_on_victory`/`save` is never called in PvP!).
   - Add `campaign_check_outcome_for(const campaign_t* c, const map_t* m, uint8_t local_faction)` (returns `CAMP_OUTCOME_VICTORY` if enemy HQ dead, `CAMP_OUTCOME_DEFEAT` if own HQ dead).

3. **Full `local_faction` Parameterization in `src/render.h`, `src/render.c`, `src/main.c`:**
   - Extend `game_mode_t` with `GAME_MODE_MULTIPLAYER`.
   - Extend `app_screen_t` with `SCREEN_MP_MENU`, `SCREEN_MP_LOBBY`, `SCREEN_MP_RESULT`.
   - Add `uint8_t local_faction`, `int mp_rtt_ms`, `bool mp_is_host`, and `const net_lobby_view_t* mp_lobby` to `render_view_t`.
   - Parameterize EVERY hardcoded `0u` / `1u` POV check in `src/render.c` (terrain FOW, decals, buildings, units, air layer, enemy range overlays, canteen aura, HQ rally line, `render_build_ui`, `draw_campaign_hud`, building overhead tags `HQ`/`BRK`/`TFAC` vs `TARGET HQ`/`E-BRK`/`E-TFAC`, selection brackets) using `uint8_t lf = view->local_faction; uint8_t ef = (lf == 0u) ? 1u : 0u;`.
   - Parameterize `src/main.c` (`pick_friendly_unit`, `select_same_visible_kind`, `select_box`, `Ctrl+A`, `handle_lmb_click`, camera framing on `econ[lf].hq_bldg_id`, production/cancel/rally/airstrike/retreat/eject/move dispatch):
     - In `GAME_MODE_MULTIPLAYER`, every player command constructs a `net_cmd_t` (`faction = local_faction`).
     - If Host: executes immediately via shared `mp_apply_command(app, &cmd)` (same exact function Host uses when receiving `NET_MSG_CMD` from Client!).
     - If Client: sends `NET_MSG_CMD` over TCP to Host (and sets local `move_marker` for immediate visual click feedback).
   - In `GAME_MODE_MULTIPLAYER` top HUD: replace `VETS/PROMO` with `MP HOST/CLIENT  SIDE:WEST/EAST  PING:XXms` so network status is always visible.

### 4.4. Lobby Screens & Input UX (Text Sketch)

```
+--------------------------------------------------------------+
| MULTIPLAYER  (LAN + DIRECT IP)                         v0.6  |
| CALLSIGN: [KOF_T520_______]     JOIN IP: [192.168.1.104:27450|
|                                                              |
|   [ HOST MATCH (PORT 27450) ]     [ JOIN DIRECT ]            |
|                                                              |
| LAN GAMES DISCOVERED (UDP 27451):                            |
|   > KOF_BAZINA   OP.01 BRIDGEHEAD   192.168.1.104:27450  1s  |
|   (or: SCANNING LAN... START HOST OR ENTER IP:PORT ABOVE)    |
|                                                              |
|   [ BACK  (ESC) ]                                            |
+--------------------------------------------------------------+

+--------------------------------------------------------------+
| MULTIPLAYER LOBBY   [HOSTING :27450]       PING: 2ms         |
|                                                              |
|   WEST (OLIVE) : KOF_T520     [READY]                        |
|   EAST (RED)   : KOF_BAZINA   [READY]                        |
|                                                              |
|   [ MAP: OP.01 BRIDGEHEAD (128x128) ]   (Host only)          |
|   [ SWAP SIDES ]   [ FOW: ON ]          (Host only)          |
|   [ READY / NOT READY ]                 (Client / Host)      |
|   [ START MATCH ]                       (Host, both Ready)   |
|   [ LEAVE LOBBY (ESC) ]                                      |
+--------------------------------------------------------------+
```
- Clicking `CALLSIGN` or `JOIN IP` focuses that field (indicated by bright green border + `_` cursor); `SAPP_EVENTTYPE_CHAR` appends printable ASCII (`32..126`), `BACKSPACE` deletes, `TAB` toggles field focus, `ENTER` triggers `JOIN DIRECT` when IP field is focused.
- **Opponent Chat (`ENTER` to open, `ENTER` to send, `ESC` to cancel — User Amendment):**
  - Works in both `SCREEN_MP_LOBBY` and live `SCREEN_PLAYING` (`GAME_MODE_MULTIPLAYER`).
  - Pressing `ENTER` opens the chat input bar (`CHAT: <text>_`) and suppresses gameplay hotkeys while typing (`SAPP_EVENTTYPE_CHAR` appends ASCII `32..126`, max 79 chars; `BACKSPACE` deletes).
  - Pressing `ENTER` again sends `NET_MSG_CHAT` (if non-empty), appends to the 6-line chat log (`[CALLSIGN]: msg`, auto-fading after `12 s` in live match, always visible while chat is open or in lobby), and closes the input bar. Pressing `ESC` cancels and closes chat without triggering pause/leave.
- Status banner line displays exact connection state (`CONNECTING...`, `WAITING FOR OPPONENT...`, `CONNECTION REFUSED`, `VERSION MISMATCH`, `OPPONENT DISCONNECTED`).
- **Post-Match Rematch Flow on `SCREEN_MP_RESULT` (Architect call):**
  - After normal `HQ_DESTROYED` victory/defeat, the TCP connection stays open: Host gets `[RETURN TO LOBBY]` (sends `NET_MSG_RETURN_LOBBY`, resets `ready` and snapshot baselines for instant rematch / map change / `SWAP SIDES`) and `[MAIN MENU]` (`NET_MSG_BYE` + disconnect); Client shows `WAITING FOR HOST TO RETURN TO LOBBY...` + `[LEAVE TO MENU]` (`NET_MSG_BYE`).
  - After `HOST_QUIT` / `CLIENT_QUIT` / disconnect timeout, connection closes cleanly and `SCREEN_MP_RESULT` offers `[BACK TO MP MENU]` and `[MAIN MENU]`.

### 4.5. What Is Left to the Builder
- Exact bit-packing layout of `net_unit_snap_t` and RLE byte coding inside `src/net.c` (as long as little-endian manual encode/decode is used with bounds checking on every read/write and unit-tested round-trip).
- Exact button coordinates and `ui_action_t` enum additions within `ui_buttons[24]` (increase `ui_buttons` array to `32` if needed for MP Menu + LAN rows).
- Exact placement of `mp_apply_command` helper (either in `src/net.c` or `src/main.c`; placing it in `src/net.c` lets `tests/test_engine.c` test full Host↔Client loopback command execution without linking Sokol!).

---

## 5. Verification Strategy

1. **Automated Unit Tests (`tests/test_engine.c`, compiled on Linux ASan+UBSan and Wine Win64):**
   - `test_mp_framing_and_map_rle_roundtrip`: framing partial reads/writes, malformed frame rejection, `MSG_MAP_INIT` RLE round-trip bit-exact equality on `160×160` OP.05.
   - `test_mp_faction_scoped_orders_and_pvp_symmetry`: verify faction 1 commands (`MOVE`, `BLDG_INTERACT`, `RETREAT`, `EJECT`, `PRODUCE`, `CANCEL`, `RALLY`, `AIRSTRIKE`) work symmetrically, cannot control faction 0 units, `air_cd[1] == 25.0f`, `w->ai_enabled == false`, and `campaign_check_outcome_for` detects Victory/Defeat for both sides.
   - `test_mp_loopback_lobby_snapshots_and_fow_honesty`: spin up real non-blocking localhost (`127.0.0.1`) Host + Client `net_session_t` in-process, complete `HELLO` → `LOBBY_READY` → `MAP_INIT` → `MATCH_START`, send Client commands (`MOVE`, `PRODUCE`, `RALLY`), tick Host sim + stream `MSG_SNAPSHOT` + `MSG_UNIT_PATHS`, verify:
     - Client receives its own units moving and new produced units spawning,
     - Hidden enemy units outside `fog[client_faction]` are NOT present in `client_world`,
     - Enemy units entering `FOG_VISIBLE` appear on Client and vanish again when retreating into fog,
     - Enemy `E-BRK` HP damage in `FOG_EXPLORED` is NOT leaked over the wire to Client,
     - Destroying enemy HQ delivers `MSG_MATCH_END` with exact winner to Client,
     - Clean disconnect triggers disconnect state without crash or leak under ASan/UBSan.
2. **Cross-Platform Builds & Live Smoke Tests:**
   - Linux `make test` (`84/84` expected, 0 warnings, 0 ASan/UBSan errors), `BACKEND=glcore`, `BACKEND=gles3`.
   - Win64 `make -B win64`, `win64-gl`, `win64-dist`, `test_engine.exe` (0 warnings), Wine `test_engine.exe` (`84/84`).
   - Live 2-process loopback GUI smoke test: Host (`--mp-host=27499 --mp-map=0 --smoke-frames=45 --no-audio`) + Client (`--mp-join=127.0.0.1:27499 --smoke-frames=45 --no-audio`) both connect, auto-ready/start in smoke mode, render 45 frames, and exit `SMOKE OK ... slog_errors=0`!
   - Wine D3D11 smoke test (`--smoke-frames=30 --smoke-campaign --no-audio`).
