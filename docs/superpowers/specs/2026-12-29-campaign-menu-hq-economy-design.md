# Campaign, Menu, Home/Enemy HQ, Economy & Veteran Carryover Design

**Date:** 2026-12-29  
**Project:** `iso-sokol` (C11 / Sokol isometric tactical RTS engine)  
**Status:** Ready for user approval (Builder Check resolved)

## 1. Intent & Why

Today `iso-sokol` launches straight into a single 128×128 sandbox battle with fixed initial armies, indestructible `TERRAIN_DEPOT` tiles, no menu, and no victory/defeat loop. Following the smooth 3D terrain mesh, supply-truck repair mechanics, and steep rookie-vs-veteran direct-hit accuracy curve, the user wants a complete tactical RTS campaign loop:

1. **Menu & 5-mission escalating campaign** where the mission objective is to **destroy the enemy base (`BLDG_HQ`)** while protecting your own **home base (`BLDG_HQ`)**.
2. **Requisition economy & live unit spawning** from both home and enemy HQs so map control (factories, warehouses, depots, battlefield scrap) and logistics raids matter tactically.
3. **Persistent veteran carryover** across missions and **experience-scaled survivability** so keeping veteran squads/tanks alive (healing, repairing, extracting from bad fights) becomes the strategic backbone of the campaign.

## 2. Goals, Non-Goals & Anti-Goals

### Goals
- **Main Menu & Flow:** `MAIN_MENU` (Continue, New Campaign, Mission Select, Sandbox Battle, Quit), `BRIEFING`, `PLAYING`, `PAUSED` (`ESC`), `VICTORY`, `DEFEAT`.
- **Destructible Bases (`BLDG_HQ`):** Distinct `2×2` command headquarters building for both factions (`faction 0` player west, `faction 1` enemy east) with 3 visual damage stages (`INTACT`, `DAMAGED`, `SHELL`), collapse into ruins, world HP bar + objective marker, and repairability by `UNIT_SUPPLY`.
- **Requisition Economy & HQ Production:** Approach A — base income from `BLDG_HQ`, territorial bonuses from owned/occupied factories, warehouses, canteens, and depots, kill bounties for destroyed enemy units/buildings, and battlefield `PROP_SCRAP` salvage by `UNIT_SUPPLY`. Both player and AI produce units from their `BLDG_HQ` (up to population cap) with build queues and rally points.
- **Veteran Carryover & Persistence:** Surviving player units (`kind, xp, frags, rank`) carry over between campaign missions with restored HP/ammo/supply and save atomically to disk (`~/.local/share/iso-sokol/campaign.sav`, path injectable for tests).
- **Experience-Scaled Survivability:** Veterans and elites are markedly harder to kill than rank-0 rookies via reduced incoming damage, reduced incoming suppression, and target fieldcraft evasion against enemy fire.
- **100% Backwards Compatibility:** Sandbox mode remains accessible from the menu; all `--smoke-frames=*` CLI flags bypass the menu straight into `SCREEN_PLAYING` (`GAME_MODE_SANDBOX`); all 66 existing unit tests remain green.

### Non-Goals
- Worker/harvester unit micromanagement or building placement/construction UI.
- External GUI toolkits (Dear ImGui, Nuklear, etc.) or third-party serialization libraries.
- Multiplayer networking or non-ASCII / TTF font loading (UI renders exclusively via the built-in ASCII `32..126` `Semplice 8px` atlas font).
- Separate hand-authored terrain map file formats per mission (missions parametrize the existing procedural smooth-terrain generator).

### Anti-Goals
- **Deadlock defeat/victory:** Mission must never hang unwinnable when player loses all units and lacks funds, nor allow infantry to "capture/garrison" an empty enemy HQ instead of destroying it.
- **Atlas corruption or frame drops:** Preserving `y <= 710` atlas layout, zero per-frame/per-tick heap allocations, zero compiler warnings (`-std=c11 -Wall -Wextra`) under both `BACKEND=gles3` and `BACKEND=glcore`.
- **Breaking deterministic combat tests:** Veteran survivability must keep rank-0 base damage (`1.00×`) untouched so existing single-shot rookie tests stay exact.

## 3. Approaches Considered

| Approach | Summary | Trade-offs | Decision |
|---|---|---|---|
| **A (Selected)** | Dedicated `src/campaign.h/.c` module + destructible `2×2` `BLDG_HQ` + Requisition economy (HQ base + building/depot income + kill bounties + supply scrap salvage) + symmetric AI HQ production + veteran roster saved to `campaign.sav` + native scaled-Semplice pixel menus in `src/render.c`. | Zero external deps, zero worker micromanagement, ties directly into existing factories/warehouses/scrap/supply trucks/veterans; all 5 missions share river-valley procedural topography (differing in size, seed, weather/freeze, enemy HQ HP, fortifications, and AI tempo). | **Chosen by user** |
| **B** | Physical logistics economy where `UNIT_SUPPLY` must haul crates from warehouses/scrap back to HQ + multi-object bases (HQ + radar + ammo dump) + 5 hand-crafted terrain layouts. | High logistics realism and distinct map topologies, but ~2.5× code volume, fragile if trucks stall/die, and higher regression risk on terrain/A* invariants. | Rejected |
| **C** | Pure passive HQ income + in-memory-only campaign without disk save or map-control economy bonuses. | Slightly less code, but removes strategic incentive to contest factories/warehouses and loses veteran roster on exit. | Rejected |

## 4. Architecture & Detailed Contracts

### 4.1 Veteran Survivability (`src/units.h`, `src/units.c`)

Add two public pure query helpers (alongside `unit_damage_mult` and `unit_precision`):

1. **`float unit_damage_taken_mult(const unit_t* u)`**
   - Effective rank `rk = max(u->rank, unit_rank_from_xp(u->xp))` (clamped `0..3`), `fc = min(u->frags, 10u)`.
   - Formula: `float m = 1.0f - 0.11f * (float)rk - 0.0065f * sqrtf((float)u->xp) - 0.010f * (float)fc;`
   - Clamp `[0.46f, 1.00f]`.
   - Concrete values:
     - Rank 0 rookie (`xp=0, frags=0`): **`1.00×`** (preserves all existing rookie damage tests bit-for-bit!)
     - Rank 1 regular (`xp=120, frags=2`): `1.00 - 0.11 - 0.071 - 0.02 = 0.80×`
     - Rank 2 veteran (`xp=350, frags=4`): `1.00 - 0.22 - 0.122 - 0.04 = 0.62×`
     - Rank 3 elite (`xp=750, frags=8`): `1.00 - 0.33 - 0.178 - 0.08 -> 0.46×` (more than **2× effective survivability**!)
   - Applied at every **combat** damage site in `src/units.c`:
     - Direct hit (`tgt->hp -= eff_dmg * unit_damage_taken_mult(tgt)`)
     - HE splash / stray-shot near-hit (`sd *= unit_damage_taken_mult(near_e)`)
     - Garrisoned occupant damage (`apply_building_hit` occupant splash)
     - Airstrike bomb blast (`units_tick` airstrike detonation)
     - NOT applied to `units_debug_wound_selected` or building collapse crush (`0.70 * hp_max`) so debug tools and collapse tests remain exact.
2. **`float unit_supp_taken_mult(const unit_t* u)`**
   - Formula: `float m = 1.0f - 0.10f * (float)rk - 0.0045f * sqrtf((float)u->xp);` clamped `[0.55f, 1.00f]`.
   - Applied to incoming combat suppression (direct hit, HE splash, near-miss suppression) so veterans hold formation under fire while rookies pin rapidly.
3. **Target fieldcraft evasion in `hit_prob` (`src/units.c`):**
   - When shooting at a live target unit `best_e >= 0` (direct fire, `!is_indirect`), subtract `0.04f * (float)target_rk` from attacker's `hit_prob` (after `prec`, before `[0.06f, 0.98f]` clamp): rank-0 target `-0%`, rank-2 veteran `-8%`, rank-3 elite `-12%`.

### 4.2 Destructible Command Headquarters (`BLDG_HQ`)

- **`src/map.h` / `src/map.c`:**
  - Add `BLDG_HQ = 9` to `building_kind_t`.
  - Footprint: `2×2` tiles (`bw = 2, bh = 2`).
  - Default `hp = 900.0f` (mission loader may override `hp = hp_max = mission->enemy_hq_hp` for enemy HQ and `mission->player_hq_hp` for player HQ), `capacity = 6u`, `building_cover_dmg = 0.20f`, `building_cover_supp = 0.25f`.
  - Placement helper `int map_place_hq(map_t* m, int tx, int ty, uint8_t faction, float hp)`: clears any rocks/props on the `2×2` footprint to `TERRAIN_ROAD`, avoids `TERRAIN_DEPOT` tiles (so depots remain intact beside the HQ!), calls `map_add_building(..., BLDG_HQ, faction, 0u)`, sets `hp = hp_max = hp`, and flattens its vertex foundation.
  - Note: `map_generate_demo` itself does **NOT** place `BLDG_HQ` (preserving existing 66 tests and sandbox map byte-for-byte unless campaign/sandbox-HQ explicitly calls `map_place_hq`!). In `campaign_start_mission`, the player HQ is placed just behind the west depot (`west_dx - 3, mid_y - 1`, clamped in-bounds `>= 3`) and the enemy HQ just behind the east depot (`east_dx + 2, mid_y - 1`, clamped `<= m->w - 4`), with fallback ring search if blocked.
- **`src/atlas.h` / `src/atlas.c`:**
  - Add `SPR_BLDG_HQ_OK`, `SPR_BLDG_HQ_DMG`, `SPR_BLDG_HQ_SHELL` in free atlas space `y = 716..762` (`56×44` each, x = `2, 62, 122`, matching `BLDG_FACTORY` footprint & pivot).
  - Visual silhouette: heavy reinforced concrete command bastion, angled sandbag parapet, twin communications radio mast + tactical command antenna, and high-visibility faction pennant (tinted by faction in `render.c`).
- **`src/units.c` HQ combat & interaction rules:**
  - **Enemy HQ is never garrisonable by player:** in `units_order_building_interact`, set `bool can_inf_enter = (b->kind != BLDG_HQ || b->faction == 0u) && ((b->occupant_count == 0u) || (b->occupant_faction == 0u && b->occupant_count < b->capacity));`. RMB-clicking the enemy `BLDG_HQ` with infantry, tanks, or mixed groups ALWAYS issues a demolition/attack order (`target_bldg = bldg_id`) and approaches into weapon range.
  - **Auto-targeting enemy `BLDG_HQ`:** in `units_tick` section 4c, allow **all** armed units (including `UNIT_SOLDIER`, `UNIT_MG`, `UNIT_SNIPER`, `UNIT_SCOUT`) to auto-target a visible hostile `BLDG_HQ` when no enemy unit is in range (while keeping non-HQ buildings restricted to armor/AT/grenadiers/artillery).
  - **`2×2` FOW visibility helper:** check all tiles `(bl->tx + dx, bl->ty + dy)` for `FOG_VISIBLE` (and `FOG_EXPLORED` in `pick_building_at_screen` / `render.c`) so approaching a `2×2` HQ from east/south never fails visibility on its NW corner tile.
  - **Enemy `BLDG_HQ` starts revealed on tactical HUD / minimap marker (fogged terrain until scouted, but objective directional indicator & HP status visible in HUD)**; once any tile of enemy HQ is `FOG_EXPLORED` or `FOG_VISIBLE`, its sprite renders with an overhead red objective marker & HP bar.
  - **Event hooks for economy:** add lightweight per-tick counters on `unit_world_t` (cleared/consumed by `campaign_tick` each tick, zero callbacks/allocations):
    - `uint32_t bounty_earned[2]` — credited inside `units_tick` whenever faction `f` destroys an enemy unit (scaled by unit cost, ~`35%` of recruit cost) or collapses an enemy building (`+40..+120 REQ`).
  - **Scrap salvage (`PROP_SCRAP`, `[Architect call]`):** executed inside `campaign_tick` (Campaign mode only, leaving Sandbox cover/wreck tests untouched) symmetrically for both factions — when an active non-routed `UNIT_SUPPLY` passes within `2.5` tiles of a `PROP_SCRAP` tile (throttled to at most 1 tile salvaged per truck per `1.0 s`), it clears `PROP_SCRAP` (`m->scrap[idx] = 0`), credits `+15 REQ` to that truck's faction, and emits amber sparks + `/iso/action`.

### 4.3 Requisition Economy & HQ Unit Production (`src/campaign.h`, `src/campaign.c`)

#### Economy State (`faction_econ_t`, sized with `CAMPAIGN_MAX_FACTIONS 4` for future 2–4p MP readiness; missions use `[0]` player, `[1]` AI)
```c
#define CAMPAIGN_MAX_FACTIONS 4
#define HQ_QUEUE_MAX 5

typedef struct {
    float req;                    /* current requisition credits */
    float req_rate;               /* last computed REQ/s (for HUD) */
    int8_t hq_bldg_id;            /* index in map_t.buildings[], -1 if none/destroyed */
    int16_t rally_tx, rally_ty;   /* rally point tile */
    uint8_t queue[HQ_QUEUE_MAX];  /* unit_kind_t FIFO build queue */
    int queue_count;
    float build_timer;            /* remaining build time for queue[0] */
    float build_total;            /* total build time for queue[0] */
    int pop_cap;                  /* max active units for this faction */
    float income_mult;            /* mission multiplier (1.0 player; 0.70..1.25 AI) */
    float ai_buy_timer;           /* AI production cadence timer */
    bool ai_hq_spotted;           /* true once AI observes player HQ in fog[1] */
} faction_econ_t;
```

#### Income Formula (computed every tick while `hq_bldg_id` is active)
- Base HQ income: **`+8.0 REQ/s`** (drops to `0.0` if HQ destroyed).
- Territorial control bonus per active non-shell (`building_damage_stage < 2`) building owned by faction `f` (and not enemy-occupied) OR neutral building garrisoned by faction `f`:
  - `BLDG_FACTORY`: **`+5.0 REQ/s`**
  - `BLDG_WAREHOUSE`: **`+3.0 REQ/s`**
  - `BLDG_CANTEEN`: **`+2.0 REQ/s`**
- Owned `TERRAIN_DEPOT`: **`+2.0 REQ/s`** per depot of faction `f`.
- **Contested neutral economy sites (`[Architect call]`):** `campaign_start_mission` places 2 extra **neutral** `BLDG_WAREHOUSE` supply points near the northern and southern bridge approaches (`DEPOT_FACTION_NEUTRAL`) in addition to the existing rear faction factories/warehouses from `map_generate_demo`. Garrisoning them with infantry claims `+3.0 REQ/s` each (and forces the enemy to contest them), while raiding enemy rear factories/warehouses permanently cuts enemy income. Existing `depots[i].faction` stays fixed (no depot-capture rewrite needed; `map_generate_demo` stays untouched).
- Total passive rate = `(base + buildings + depots) * income_mult`.
- Plus instant `w->bounty_earned[f]` drained into `econ[f].req` each tick (kill bounties + destroyed enemy buildings) plus `UNIT_SUPPLY` scrap salvage (`+15 REQ`).

#### Producible Unit Catalog (12 slots, exposed on HQ Production Bar & `F1..F12` / click)

| Slot (`F1..F12`) | Unit Kind | Label | REQ Cost | Build Time | Kill Bounty |
|---|---|---|---|---|---|
| F1 | `UNIT_SOLDIER` | `INF` | 40 | 3.0 s | 15 |
| F2 | `UNIT_GRENADIER` | `GRN` | 55 | 3.8 s | 20 |
| F3 | `UNIT_MG` | `MG` | 65 | 4.5 s | 24 |
| F4 | `UNIT_SNIPER` | `SNP` | 90 | 5.5 s | 32 |
| F5 | `UNIT_AT` | `AT` | 85 | 5.0 s | 30 |
| F6 | `UNIT_MEDIC` | `MED` | 60 | 4.5 s | 22 |
| F7 | `UNIT_SUPPLY` | `SUP` | 80 | 5.5 s | 28 |
| F8 | `UNIT_LIGHT_TANK` | `LTK` | 140 | 7.5 s | 50 |
| F9 | `UNIT_TANK` | `TNK` | 220 | 9.5 s | 80 |
| F10 | `UNIT_HEAVY_TANK` | `HTK` | 320 | 12.0 s | 115 |
| F11 | `UNIT_ARTILLERY` | `ART` | 240 | 10.5 s | 85 |
| F12 | `UNIT_DRONE` | `DRN` | 110 | 6.0 s | 38 |

- **Queueing & Cancelling:**
  - `campaign_hq_enqueue(camp, w, faction, kind)`: checks HQ active, `queue_count < HQ_QUEUE_MAX`, `econ->req >= cost`, and `active_faction_units + queue_count < pop_cap`. Deducts `cost` immediately; if `queue_count == 0`, starts `build_timer = build_total = time`.
  - `campaign_hq_cancel_last(camp, faction)`: cancels last queued item (RMB on queue badge or `Backspace` when HQ selected) and refunds 100% of its `REQ` cost.
  - **Spawning:** When `build_timer <= 0`, finds nearest passable perimeter tile around `BLDG_HQ` (respecting vehicle passability for vehicles), spawns a fresh `rank 0` recruit via `units_spawn`, sets `theta`/`facing` toward rally point, and if `rally_tx/ty` differs from spawn tile, enqueues an A* move order to `(rally_tx, rally_ty)` (for ground units) or direct flight waypoint (for `UNIT_DRONE`). If no perimeter tile is passable, holds `build_timer = 0.25f` and retries safely.
  - **AI Production & Honest FOW Assault (`[Architect call]`):** Every `ai_buy_timer` (`3.5..6.0 s`), if AI HQ is active and AI unit count + queue `< econ[1].pop_cap`, AI picks a balanced counter-mix (infantry/MG/AT/tanks/artillery/supply scaled by mission tier) it can afford and enqueues it. Spawned AI units rally forward and join `w->ai_attack_timer` waves. **Honest `fog[1]` POV is preserved:** AI does NOT know the player HQ's exact coordinates at `t = 0`; instead `campaign_tick` checks whether any tile of player HQ is `FOG_VISIBLE` in `fog[1]`, and only once `econ[1].ai_hq_spotted` becomes true (via scouts/drones or units pushing across the river) may AI waves rally directly onto the player's `BLDG_HQ` when no blue unit is currently in sight.

### 4.4 5-Mission Campaign & Veteran Roster Persistence (`src/campaign.h`, `src/campaign.c`)

#### Mission Table (ASCII-safe titles for `Semplice 8px`)

| # | Code & Title | Map | Seed | Weather / Temp | Player Start REQ / Force / Pop Cap | Player HQ HP | Enemy HQ HP | Enemy Start Force | AI Pop Cap / Income | Brief Focus |
|---|---|---|---|---|---|---|---|---|---|---|
| 1 | `OP.01 BRIDGEHEAD` | `96×96` | `101` | CLEAR `+12C` | `220` / `28` / `48` | `900` | `650` | `26` | `40` / `0.70×` | Cross central bridges, secure forward warehouses, destroy east HQ. |
| 2 | `OP.02 MUDDY FLANKS` | `112×112` | `207` | RAIN `+7C` | `260` / `34` / `60` | `950` | `850` | `38` | `55` / `0.85×` | Wet autumn mud slows armor; use infantry, artillery & supply trucks. |
| 3 | `OP.03 IRON FROST` | `112×112` | `313` | STORM `-12C` | `300` / `40` / `72` | `1000` | `1000` | `48` | `68` / `1.00×` | Frozen river enables flanking across ice; heavy enemy armor & bunkers. |
| 4 | `OP.04 RED CITADEL` | `128×128` | `419` | FOG `+4C` | `340` / `46` / `84` | `1050` | `1150` | `58` | `80` / `1.12×` | Low visibility; deploy recon drones/scouts to spot fortified east ridges. |
| 5 | `OP.05 FINAL BASTION` | `128×128` | `523` | STORM `-6C` | `400` / `52` / `96` | `1100` | `1350` | `72` | `96` / `1.25×` | Full combined-arms siege against heavily fortified eastern command bastion. |

*(Each mission places extra defensive bunkers/sandbags around the enemy HQ scaled by mission index `0..4`, plus 2 contested neutral warehouses near the north/south bridge approaches, and locks the starting weather/temperature to the mission's climate.)*

#### Veteran Carryover & Replay Rules (`[Architect call]`)
- Struct `veteran_entry_t { uint8_t kind; uint16_t xp; uint16_t frags; uint8_t rank; };` (fixed array `veteran_entry_t roster[128]`, `int roster_count`).
- **Mission Start & Reserve Policy:**
  - Deploys up to `max_deploy = econ[0].pop_cap - 8` top veterans from `roster` (sorted descending by XP/frags, leaving at least 8 pop-cap slots for live HQ reinforcement) on western staging/frontline positions with restored `hp = hp_max`, `ammo = ammo_max`, `supply = supply_max`, `morale = 100`, `suppression = 0` and preserved `kind, xp, frags, rank`.
  - Any excess veterans beyond `max_deploy` (`roster[max_deploy..roster_count-1]`) are **kept intact in reserve** (stored in `camp->reserve[]` for the duration of the mission and merged back with surviving deployed units upon Victory — never silently truncated!).
  - If deployed veteran count `< mission->player_start_units`, fills remaining starter slots with fresh `rank 0` combined-arms recruits.
- **Mission Victory & Replay Protection:**
  - **Frontier mission (`active_mission == current_mission`):** merges surviving deployed player units (`faction == 0u`) + preserved `camp->reserve[]`, sorts descending by `(xp, frags)`, keeps top `128` in `camp->roster`, advances `current_mission` and `unlocked_mission = max(unlocked_mission, active_mission + 1)` (capped at `4` for index `0..4`, with `campaign_completed = true` on mission 5), increments `missions_won`, and atomically saves `campaign.sav`.
  - **Replaying an already-completed mission (`active_mission < current_mission` via Mission Select):** displays full Victory statistics and allows `NEXT MISSION` / `MAIN MENU`, **without overwriting `camp->roster`, `current_mission`, or `unlocked_mission`** — preventing an earlier replay from regressing `CONTINUE CAMPAIGN` or wiping higher-tier veterans!
- **Mission Defeat / Retry:**
  - Does **NOT** overwrite `camp->roster` (keeps the pre-mission roster snapshot intact so `RETRY MISSION` restarts with the exact veterans you entered with).
- **Persistence Format (`~/.local/share/iso-sokol/campaign.sav`):**
  - Simple plain-text versioned key-value file written atomically via temp file + `rename()` (`mkdir -p` parent dir):
    ```text
    ISO_SOKOL_CAMPAIGN_V1
    unlocked 2
    current_mission 1
    missions_won 1
    roster_count 18
    u 1 420 5 2
    u 0 185 2 1
    ...
    ```
  - API exposes `campaign_save_to_path(const campaign_t*, const char* path)` and `campaign_load_from_path(campaign_t*, const char* path)` plus default `campaign_default_save_path(...)` so unit tests test real file round-trips in `/tmp` without touching the user's home directory.

#### Victory & Defeat Conditions (evaluated in `campaign_tick`, active only in `GAME_MODE_CAMPAIGN` + `SCREEN_PLAYING`)
- **VICTORY:** `econ[1].hq_bldg_id < 0 || !m->buildings[econ[1].hq_bldg_id].active || m->buildings[econ[1].hq_bldg_id].hp <= 0.0f`.
- **DEFEAT:**
  - Player HQ destroyed (`econ[0].hq_bldg_id < 0 || !m->buildings[econ[0].hq_bldg_id].active || m->buildings[econ[0].hq_bldg_id].hp <= 0.0f`), **OR**
  - Player has `0` active units AND `econ[0].queue_count == 0` AND `econ[0].req < 40.0f` (cannot even afford cheapest infantry — prevents unwinnable stall if HQ has 0 units and somehow stalled, though with active HQ `+8/s` player could wait 5s; therefore keep the second defeat clause strictly for `player_units == 0 && (!hq_active)` — wait: if player HQ is alive, player IS earning `+8 REQ/s` and can spawn infantry in `<= 5 s`! So **DEFEAT = player HQ destroyed**, which is crystal clear, symmetric with VICTORY, and never prematurely loses while your HQ is standing and producing reinforcements!).

### 4.5 Menu Screens, HQ Controls & HUD (`src/main.c`, `src/render.h`, `src/render.c`)

#### Screen State Machine (`app_screen_t`)
- `SCREEN_MAIN_MENU`: Live animated camera drifting over the central valley (paused combat, scenic 3D terrain visible behind translucent dark slate menu panel). Buttons:
  - `CONTINUE CAMPAIGN` (shown/enabled if save exists or campaign started; shows mission # & veteran count)
  - `NEW CAMPAIGN` (resets roster & unlocks mission 1, opens `SCREEN_BRIEFING`)
  - `MISSION SELECT` (opens `SCREEN_MISSION_SELECT` with 5 missions, showing locked/unlocked/completed status)
  - `SANDBOX BATTLE` (launches classic 128×128 sandbox immediately with all `1..4` / brush tools active)
  - `QUIT`
- `SCREEN_MISSION_SELECT`: Lists all 5 missions (`OP.01`..`OP.05`) with map size, weather, HQ HP, lock status (unlocked up to `unlocked_mission`, plus option to replay any unlocked mission), and `BACK`.
- `SCREEN_BRIEFING`: Shows mission title, tactical objective (`DESTROY ENEMY HQ`), terrain/weather summary, starting REQ, and carried-over veteran roster summary (count by rank: Elite / Veteran / Regular / Recruits), with `DEPLOY` (`Enter`) and `BACK` (`Esc`).
- `SCREEN_PLAYING`: Normal gameplay + Campaign HUD additions:
  - Top bar adds: `REQ: 420 (+14/s)  POP: 34/60  OUR HQ: 900/900  ENEMY HQ: 650/650`.
  - **Campaign Input Gating (`[Architect call]`):** In `GAME_MODE_CAMPAIGN`, editor/cheat keys (`1..4`, `T`, `F`, `X`, `C`, `V`, terrain/elevation brushes `B/R/M/L/N/Y`, and FOW toggle `I`) are disabled so missions stay fair; `[O]/[Z]` weather/temp demo toggles are also locked to mission climate in Campaign (all debug/brush/climate keys remain 100% active in `GAME_MODE_SANDBOX`!). Calling an airstrike (`J`) in Campaign requires both `air_cd[0] <= 0` AND **`120 REQ`** (deducted from `econ[0].req`; stays free on cooldown in Sandbox).
  - **HQ Selection & Production Bar:**
    - LMB-clicking player's `BLDG_HQ` (or pressing `Tab` / clicking a compact `[HQ]` button on the HUD) selects the HQ (`view.hq_selected = true`, clearing unit selection).
    - While HQ is selected:
      - RMB on terrain sets the HQ rally point (`econ[0].rally_tx/ty`) and draws a dashed rally line + flag marker from HQ to rally tile.
      - Bottom HUD replaces unit inspector with the **HQ Command & Production Bar**: 12 clickable unit cards (`[F1 INF 40]`..`[F12 DRN 110]`), active build progress bar, queue slots (`[Q: 2/5]`, RMB / `Backspace` cancels last), and current rally coordinates.
      - `F1..F12` ALWAYS queue units at the HQ during Campaign play (even without deselecting your army!), and clicking any card on the HQ bar queues that unit immediately (swallowing the mouse click so it doesn't deselect units on the map!).
  - `ESC` in `SCREEN_PLAYING`: clears active brush first; otherwise toggles `SCREEN_PAUSED`.
- `SCREEN_PAUSED`: Translucent overlay (`RESUME`, `RESTART MISSION`, `MAIN MENU`, `QUIT`).
- `SCREEN_VICTORY` / `SCREEN_DEFEAT`: Outcome banner, battle statistics (duration, enemy KIA, player losses, surviving veterans & promotions, carried-over count), and buttons (`NEXT MISSION` on Victory for missions 1..4 / `CAMPAIGN COMPLETE - MAIN MENU` on mission 5, `RETRY MISSION`, `MAIN MENU`).

#### CLI & Testing Compatibility
- `--smoke-frames=N` (and existing `--smoke-*` flags) force `GAME_MODE_SANDBOX` and `SCREEN_PLAYING` directly in `init()`, bypassing `SCREEN_MAIN_MENU` so automated smoke tests behave identically.
- Optional new CLI flag `--smoke-campaign` starts Mission 1 in `SCREEN_PLAYING` for automated headless campaign smoke verification!

#### Scaled Pixel Text (`src/render.c`)
- Add `push_semplice_text_scaled(r, atlas, x, y, text, color, int scale)` using integer `scale` (`1`, `2`, `3`) with nearest-neighbor `SPR_FONT_BASE` quads — crisp retro typography with zero font assets added.
- Shared UI layout helper (`ui_button_t` rect array populated cleanly or shared layout constants in `render.h` / `campaign.h`) so `main.c` mouse hit-testing and `render.c` button drawing use the **exact same rectangles** (zero click-offset drift on any window resolution!).

## 5. What Is Left to the Builder

- Exact pixel artwork inside `draw_hq_building()` for `SPR_BLDG_HQ_OK/DMG/SHELL` (within the `56×44` bounds at `y = 716..760`).
- Exact button dimensions, padding, hover highlight tint, and color accents within the existing dark tactical HUD palette (`abgr(10, 14, 16, ...)`).
- Exact mission-specific fortification positions (extra bunkers/sandbags around enemy HQ in missions 2–5), provided they keep roads and HQ perimeter passable for spawned units.
- Internal helper naming and static table structuring inside `src/campaign.c`.
