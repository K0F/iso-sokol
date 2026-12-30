# Design Spec: Massive Campaign Missions (5 Distinct Maps & Scenarios), Barracks & Tank Factory Production, and Tree/Urban Detail

**Date:** 2026-12-30
**Status:** Ready for user approval (builder-checked; all 4 findings resolved as `[Architect call]`)
**Target:** `iso-sokol` (Linux `GLES3`/`GLCore` + Windows x86_64 `D3D11`/`GLCore`)

---

## 1. Intent & Why

Currently, all 5 Campaign missions call the exact same `map_generate_demo` vertical-river template with small skirmish armies (`26–72` starting units on `96×96`–`128×128` maps), a single `BLDG_HQ` builds all 12 unit classes sequentially, maps hit the `MAP_MAX_BUILDINGS = 64` ceiling, forests stamp 4 identical `22×26` tree ellipses, and urban facades use flat 2×2-pixel windows without architectural trim or street furniture.

The goal is to transform Campaign into **5 genuinely distinct large-scale operations (different map topology, orientation, and tactical scenario per mission; hundreds of units per side on `128×128`–`160×160` maps)**, introduce dedicated destructible **Barracks (`BLDG_BARRACKS`)** and **Tank Factory (`BLDG_TANK_FACTORY`)** production facilities running in parallel under a single unified command bar, expand urban scenes into dense multi-block quarters, and substantially upgrade pixel-art detail on trees and city architecture — while keeping simulation deterministic so a follow-up **Multiplayer** project can layer cleanly on top.

---

## 2. Approaches Considered

### Approach A — Dedicated Base Complex (`HQ + Barracks + Tank Factory`), `MAP_MAX_BUILDINGS = 120`, 5 Dedicated Mission Map Generators, Multi-Variant Trees & Detailed Urban Blocks within `512×1024` Atlas *(Selected)*
- Adds `2×2` `BLDG_BARRACKS` (infantry/support parallel queue + `16 HP/s` infantry rear heal + `+2 REQ/s`) and `2×2` `BLDG_TANK_FACTORY` (vehicle/armor/artillery parallel queue + `24 HP/s` vehicle rear repair + `+4 REQ/s`) alongside `BLDG_HQ` (command core + `DRN` + airstrikes).
- Keeps `ATLAS_H = 1024` (uses free rows `y = 764..890`), keeps `int8_t` building indices (`MAP_MAX_BUILDINGS = 120`), scales missions to `128×128..160×160` and `120–240` pop-cap per side (up to `480` concurrent units), adds `map_generate_campaign` with 5 distinct map topologies and scenarios, upgrades all 4 tree species in-place (`22×26`) + adds 2 silhouette variants each (`24×28`, 12 tree sprites total), overhauls urban building facades + adds a 4th townhouse variant and 4 urban street props.
- **Why selected:** Delivers distinct mission variety, massive combined-arms armies ("stovky jednotek"), tactical production targeting, dense cityscapes, and rich tree/facade detail with zero save-format breakage, zero `int8_t`/`ATLAS_H` churn, and smooth performance on Intel HD 3000 (`t520`).

### Approach B — Repurpose Existing `BLDG_FACTORY` + Add Only `BLDG_BARRACKS`
- Smaller diff (~5 files), but conflates neutral/capturable map industrial factories with faction armored assembly plants, provides weaker base silhouettes, and leaves forests without multi-variant silhouettes.

### Approach C — Expand Atlas to `512×1536` + Migrate to `int16_t` (`256` Buildings) + `192×192` Megacities
- Breaks existing `ATLAS_H == 1024` test and `int8_t` struct contracts across `map.h`/`units.h`/`campaign.h`, and increases GPU vertex/sort load disproportionately on integrated graphics (`t520`).

---

## 3. Goals, Non-Goals & Anti-Goals

### Goals
1. **Parallel Base Production (`HQ + Barracks + Tank Factory`):**
   - Both player and AI start every Campaign mission with a full fortified base complex: `BLDG_HQ`, `BLDG_BARRACKS`, and `BLDG_TANK_FACTORY`.
   - 3 independent production queues per faction (`HQ_QUEUE_MAX = 6` each) run simultaneously in parallel; units physically emerge from their matching building's perimeter gate.
   - Unified Campaign command bar (Model 1): clicking HQ, Barracks, or Tank Factory (or pressing `Tab`) selects the base complex; `F1–F12` routes each class automatically to its facility; `Backspace` cancels the most recently queued unit across queues; `RMB` sets the shared faction rally point.
   - Destroying an enemy Barracks or Tank Factory cuts off that production branch (`BRK:LOST` / `TFAC:LOST`) without ending the mission (HQ remains the sole Victory/Defeat objective).
2. **5 Distinct Massive Mission Maps & Scenarios:**
   - Dedicated `map_generate_campaign(map_t* m, int mission_idx, int w, int h, uint32_t seed, campaign_map_layout_t* out_layout)` generating 5 genuinely distinct battlefield geographies, deployment axes (W→E, SW→NE, S→N, Lowland→Highland, Urban Metropolis Siege), and forward garrisons/objectives — while keeping `map_generate_demo` intact for Sandbox and existing tests (and enriching its `w >= 96` urban quarter).
   - Raise `MAP_MAX_BUILDINGS` from `64` → `120` (valid in `int8_t` `0..119`) and `CAMPAIGN_MAX_ROSTER` from `128` → `256` (backward-compatible `ISO_SOKOL_CAMPAIGN_V1` save format).
   - Scale all 5 Campaign missions to `128×128`–`160×160` maps with `56–160` starting units per side (`pop_cap 120–240`, up to `480` concurrent units), staged in tactical divisions around HQ, Barracks, and Tank Factory, with camera dynamically framing the player's actual HQ on mission launch.
   - Expand terrain mesh buffers (`RENDER_MAX_TERRAIN_VERTS = 196608`, `RENDER_MAX_TERRAIN_INDICES = 393216`) so zooming all the way out on `160×160` never clips tiles.
3. **Tree & Urban Architectural Detail:**
   - Rework all 4 existing tree sprites (`BIRCH`, `PINE`, `OAK`, `LINDEN`, preserving `22×26` rects) with layered volumetric crowns, internal limbs/boughs, bark grain, root flare, crown shading, and ground shadow — plus add 2 distinct `24×28` silhouette variants per species (**12 tree sprites total**, selected deterministically by `m->variant[idx] % 3u`).
   - Overhaul existing urban building renderers (`draw_iso_building`, `draw_m3app_building`) with framed multi-pane windows, sills/lintels/shutters, arched doors & shopfront awnings, balconies, chimneys, dormers, roof tile ribbing, factory crane/vent pipes, and richer `DMG`/`SHELL` rafters & soot — plus add a 4th Vinohrady townhouse variant (`SPR_BLDG_HOUSE3_OK/DMG/SHELL`) and 4 urban street props (`PROP_STREETLAMP`, `PROP_BARRICADE`, `PROP_KIOSK`, `PROP_FOUNTAIN`).

### Non-Goals
- **Multiplayer networking/lobby/lockstep:** Explicitly deferred to the next standalone project right after this work lands (simulation remains strictly deterministic to support it).
- Interactive base building / engineer construction of new buildings mid-mission.
- Separate per-building rally points or separate per-building selection sub-tabs.
- Changing `ATLAS_H` from `1024` or migrating `bldg_at`/`garrison_bldg` from `int8_t` to `int16_t`.
- Changing Campaign win/loss rules (still Enemy HQ destroyed = Victory, Player HQ destroyed = Defeat).

### Anti-Goals
- Do not break legacy standalone HQ-only unit tests (`test_campaign_economy_production_rally_and_scrap`, `test_campaign_ai_production_and_honest_fow_hq_spot`) that initialize `campaign_t` via `memset` without placing Barracks/Tank Factory.
- Do not allow heap allocations inside `units_tick` or `render_frame`.
- Do not introduce non-ASCII characters (`> 126`) in `Semplice 8px` HUD/UI strings.
- Do not let AI production or assault waves hijack `retreating` units or choke base exits.

---

## 4. Detailed Architecture & Specifications

### 4.1 New Buildings & Urban Props (`src/map.h`, `src/map.c`, `src/units.c`)
- **`MAP_MAX_BUILDINGS`:** `64` → `120` (`int8_t` indices `0..119` remain valid; `bldg_at` initialized to `-1`).
- **New `building_kind_t` values:**
  - `BLDG_BARRACKS = 10`: `2×2` footprint, `hp = 550.0f`, `capacity = 8`, `cover_dmg = 0.24f`, `cover_supp = 0.28f`, collapse scrap `60`.
  - `BLDG_TANK_FACTORY = 11`: `2×2` footprint, `hp = 750.0f`, `capacity = 6`, `cover_dmg = 0.22f`, `cover_supp = 0.26f`, collapse scrap `75`.
  - Helper `map_place_facility(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, float hp)` (shared logic with `map_place_hq`: clears `2×2` pad to `TERRAIN_ROAD` and clears props, refuses `TERRAIN_WATER`/`TERRAIN_DEPOT`/building overlap, sets custom HP if `hp > 0`).
- **New `map_prop_t` values:**
  - `PROP_STREETLAMP = 22` (`hp = 20`, destructible, `cover_dmg = 0.95f`, `cover_supp = 0.95f`, passable).
  - `PROP_BARRICADE = 23` (`hp = 65`, destructible, `cover_dmg = 0.45f`, `cover_supp = 0.48f`, passable).
  - `PROP_KIOSK = 24` (`hp = 55`, destructible, `cover_dmg = 0.58f`, `cover_supp = 0.60f`, passable).
  - `PROP_FOUNTAIN = 25` (`hp = 90`, destructible, `cover_dmg = 0.56f`, `cover_supp = 0.58f`, passable).
- **[Architect call] Prop destruction & armored crushing rules (`src/map.c`, `src/units.c`):**
  - `map_damage_prop` **never** mutates `m->terrain` (keeps road avenues & bridgeheads passable!). When `prop_hp` reaches `0`:
    - `PROP_BARRICADE` converts to `PROP_SCRAP` via `map_add_scrap(m, tx, ty, 25)` (salvageable `+15 REQ` without turning crossroads into permanent `TERRAIN_RUBBLE`).
    - `PROP_KIOSK` converts to `PROP_SCRAP` via `map_add_scrap(m, tx, ty, 15)`.
    - `PROP_STREETLAMP` and `PROP_FOUNTAIN` clear cleanly to `PROP_NONE`.
  - Stray-shot collateral prop allowlist (`src/units.c:3215`) includes all 4 new props (`PROP_STREETLAMP`, `PROP_BARRICADE`, `PROP_KIOSK`, `PROP_FOUNTAIN`).
  - Armored-vehicle crushing (`src/units.c:4438`) automatically crushes `PROP_STREETLAMP`, `PROP_BARRICADE`, and `PROP_KIOSK` (via `map_damage_prop(..., 999)` + debris particles + brief speed drag), while stone `PROP_FOUNTAIN` is only destroyed by gunfire/HE splash.
- **Combat & Repair Integration (`src/units.c`):**
  - Helper `building_is_military_base(uint8_t kind)` (`BLDG_HQ || BLDG_BARRACKS || BLDG_TANK_FACTORY`):
    - Enemy `RMB` (`units_order_building_interact`) on empty enemy `BLDG_BARRACKS`/`BLDG_TANK_FACTORY` ALWAYS attacks (never garrisons), while friendly `RMB` allows garrisoning.
    - Standing units auto-target visible enemy `BLDG_BARRACKS` and `BLDG_TANK_FACTORY` (same targeting rule as `BLDG_HQ`).
  - Rear repair & resupply integration (`unit_repair_aura_state`, `find_nearest_repair_ex`, `has_fixed_veh`/`has_fixed_inf`):
    - Active friendly `BLDG_BARRACKS` (`stage < 2`, `dist2_point_to_bldg <= 3.5^2`): infantry-only repair/heal at **`16 HP/s`** (non-stacking max) + infantry ammo/supply refill (`+18 supply/s`, `+10 ammo/s`) and medic cargo refill (`+35/s`).
    - Active friendly `BLDG_TANK_FACTORY` (`stage < 2`, `dist2_point_to_bldg <= 3.5^2`): vehicle-only repair at **`24 HP/s`** (non-stacking max, highest fixed vehicle rate) + vehicle ammo/supply refill (`+25 supply/s`, `+12 ammo/s`) and supply-truck cargo refill (`+60/s`, `+40 ammo/s`).
    - `BLDG_HQ` retains `20 HP/s` for both vehicles & infantry.

### 4.2 Parallel Production Queues & Economy (`src/campaign.h`, `src/campaign.c`)
- **[Architect call] `HQ_QUEUE_MAX`: intentionally raised from `5` → `6`** per branch (`6` HQ + `6` Barracks + `6` Tank Factory = `18` aggregate queued slots; `cancel_history[HQ_QUEUE_MAX * 3]`).
- **Production slots & building routing (`prod_branch_t`):**
  - `PROD_BRANCH_HQ = 0`: `UNIT_DRONE` (plus fallback for ALL classes when `e->prod_split == false` so legacy standalone HQ-only tests work unchanged).
  - `PROD_BRANCH_BARRACKS = 1`: `UNIT_SOLDIER`, `UNIT_GRENADIER`, `UNIT_MG`, `UNIT_SNIPER`, `UNIT_AT`, `UNIT_MEDIC` (and `UNIT_SCOUT` if ever enqueued).
  - `PROD_BRANCH_TANK_FACTORY = 2`: `UNIT_SUPPLY`, `UNIT_LIGHT_TANK`, `UNIT_TANK`, `UNIT_HEAVY_TANK`, `UNIT_ARTILLERY` (and `UNIT_HEAVY_ARTY` if ever enqueued).
  - Expose `int campaign_unit_branch(unit_kind_t k);` (`0=HQ, 1=BRK, 2=TFAC`) and `int campaign_total_queued(const faction_econ_t* e);`.
- **`faction_econ_t` extensions (preserving existing field names):**
  - Keep `hq_bldg_id`, `queue[HQ_QUEUE_MAX]`, `queue_count`, `build_timer`, `build_total` for the HQ queue.
  - Add `typedef struct { uint8_t items[HQ_QUEUE_MAX]; int count; float timer; float total; } prod_queue_t;`
  - Add fields to `faction_econ_t`:
    - `int8_t barracks_bldg_id;` (`-1` when none)
    - `int8_t tank_factory_bldg_id;` (`-1` when none)
    - `bool prod_split;` (`true` in `campaign_start_mission`; `false` when zero-initialized by legacy unit tests)
    - `prod_queue_t barracks_q;`
    - `prod_queue_t tank_q;`
    - `uint8_t cancel_history[HQ_QUEUE_MAX * 3]; int cancel_history_count;` (LIFO stack of branches `0/1/2` so `Backspace` / `campaign_hq_cancel_last` cancels and refunds the most recently queued item across all 3 parallel queues).
- **[Architect call] Build speed, queue capacity, pop-cap & destruction rules:**
  - Base `k_produce` build times stay unchanged (`3.0 s..12.0 s`), preserving exact tick timing in legacy `prod_split == false` tests.
  - Under `prod_split == true`, all 3 base production buildings (`HQ`, `BARRACKS`, `TANK_FACTORY`) tick simultaneously at **`1.25×` speed** when `stage < 2` (`OK`/`DMG`) and **`0.60×` speed** when `stage == 2` (`SHELL`).
  - `campaign_hq_enqueue(c, m, w, faction, kind)`: checks `hq_alive(e, m)` AND target branch building alive (`active && hp > 0.0f` and matching `kind`), branch queue `< HQ_QUEUE_MAX`, `req >= cost`, `pop + campaign_total_queued(e) < pop_cap`, and `< MAX_UNITS`. Deducts `cost`, appends to branch queue, pushes branch to `cancel_history`.
  - When a Barracks or Tank Factory collapses (`!active || hp <= 0.0f`), its pending queue is cleared cleanly (no refund for destroyed factory materiel) and matching branch entries are pruned from `cancel_history`.
  - Spawn point: generalized `find_bldg_spawn_tile(m, prod_bldg, rally_tx, rally_ty, is_veh, &sx, &sy)` so infantry exits Barracks, armor exits Tank Factory, and drones launch from HQ.
  - **Income (`tick_income`):** `BLDG_BARRACKS` (`stage < 2`) grants `+2.0 REQ/s`; `BLDG_TANK_FACTORY` (`stage < 2`) grants `+4.0 REQ/s`; existing `HQ (+8)`, `FACTORY (+5)`, `WAREHOUSE (+3)`, `CANTEEN (+2)`, `DEPOT (+2)` unchanged.

### 4.3 Five Distinct Campaign Maps, Layouts & Tactical Scenarios (`src/map.h`, `src/map.c`, `src/campaign.c`)

Add `campaign_map_layout_t` in `src/map.h` populated by `void map_generate_campaign(map_t* m, int mission_idx, int w, int h, uint32_t seed, campaign_map_layout_t* out_layout);`:
```c
typedef struct {
    int16_t hq_tx[2], hq_ty[2];
    int16_t brk_tx[2], brk_ty[2];
    int16_t tfac_tx[2], tfac_ty[2];
    int16_t rally_tx[2], rally_ty[2];
    int16_t forward_tx, forward_ty;     /* optional contested/enemy forward strongpoint */
    int     forward_enemy_units;        /* subset of enemy_start_units deployed forward */
    int     extra_enemy_bunkers;        /* perimeter bunkers around enemy HQ */
} campaign_map_layout_t;
```

| Op | Title | Map & Axis | Weather / Temp | Start REQ | Player Start / Cap | Enemy Start / Cap | Our / Enemy HQ HP | AI Income | Distinct Map Topology & Scenario |
|----|-------|------------|----------------|-----------|--------------------|-------------------|-------------------|-----------|----------------------------------|
| 0 | `OP.01 BRIDGEHEAD` | `128×128` **W → E** | CLEAR `+12C` | `420` | `56 / 120` | `60 / 110` | `1200 / 1000` | `0.85×` | **Urban River Crossing:** Winding N–S river through expanded Vinohrady multi-block riverside town (3 stone bridges, central plazas with fountains/kiosks/streetlamps, Stalingrad riverfront shells, barricaded bridgeheads, 2 neutral forward warehouses + 2 factories). Classic frontal & flank bridgehead battle. |
| 1 | `OP.02 FOREST SALIENT` | `144×144` **SW → NE** | RAIN `+7C` | `500` | `72 / 150` | `84 / 145` | `1350 / 1250` | `0.95×` | **Woodland & Mud Marsh Salient (NO river):** Broad central mud marsh & dense mixed pine/oak/birch woods split by two winding paved flank highways (NW & SE rural hamlets with cottages/barns/factories/warehouses) + a central stone logging village & trench salient held by `24` forward enemy infantry/AT/MG defenders. Rain/mud slows off-road tanks; infantry owns the woods while armor fights the highways. |
| 2 | `OP.03 IRON FROST` | `144×144` **S → N** | STORM `-12C` | `580` | `88 / 180` | `108 / 175` | `1500 / 1500` | `1.08×` | **Frozen Lake & Island Fortress:** Wide frozen central lake (`~22` tiles wide E–W) enclosing a fortified **central industrial island** (`24×18` land mass with 2 factories, 2 warehouses, neutral depot, ring trenches & bunkers) linked by only 2 narrow N/S causeway bridges. Deep `-12C` ice opens wide flanking across the frozen lake — while artillery can crack the ice! Enemy deploys `32` forward garrison units on the island. |
| 3 | `OP.04 RED CITADEL` | `160×160` **W → E (Uphill)** | FOG `+4C` | `660` | `108 / 210` | `132 / 210` | `1650 / 1750` | `1.20×` | **Highland Escarpment & 3 Fortified Passes (NO river):** Dramatic N–S rock/cliff ridge (`h = 5..8`) across the center cut by **3 fortified passes** (North narrow canyon, Central ruined hillside town + church switchback, South industrial quarry pass), rising to the terraced Eastern Highland Citadel (`h = 5..6`). `36` enemy defenders + artillery batteries overlook the passes in dense fog; recon drones & snipers are decisive. |
| 4 | `OP.05 FINAL BASTION` | `160×160` **W → E** | STORM `-6C` | `760` | `128 / 240` | `160 / 240` | `1800 / 2100` | `1.32×` | **Stalingrad Grand Metropolis Siege:** Dense urban cityscape covering ~60% of the map — grand E–W boulevard, N–S ring avenues, West Factory Quarter, Central Cathedral Square (twin churches, fountains, kiosks, streetlamps, barricades, ruined shells, held by `44` forward enemy troops), narrow frozen Eastern Canal Moat with 4 urban bridges, and fortified Eastern Government Citadel (`480`-unit peak combined-arms climax!). |

- **Base Complex Placement, Divisional Staging & AI Orientation:**
  - `campaign_start_mission` places `BLDG_HQ`, `BLDG_BARRACKS`, and `BLDG_TANK_FACTORY` at the layout coordinates via `place_facility_near` (with connecting `TERRAIN_ROAD` spur lines linking all 3 base gates to the nearest depot/highway, guaranteed clear of building/water collisions).
  - Starter deployment (`spawn_starter`, spiral up to radius `18`, 24 angles): stages infantry/support around `BLDG_BARRACKS`, armored/artillery/supply units around `BLDG_TANK_FACTORY`, and HQ reserve around `BLDG_HQ`; deploys `layout.forward_enemy_units` at `(forward_tx, forward_ty)` with `has_post = true` so forward strongpoints actively defend their sector!
  - `launch_campaign_mission` (`src/main.c`): focuses camera dynamically on player's `hq_bldg_id` nudged 8 tiles toward `(rally_tx, rally_ty)` instead of hardcoded `(0.36*w, 0.50*h)`.
  - `ai_recon_timer` (`src/units.c:4547`): probes randomized mid-map targets across `(w/4 .. 3*w/4, h/4 .. 3*h/4)` so AI scouts work naturally on SW→NE and S→N maps too.
  - `tick_ai_production`: ticks every `2.0..3.5 s` and enqueues into **both** Barracks (infantry mix) and Tank Factory (armor/arty/supply mix) + HQ drone (OP.03–05) simultaneously.
  - Wave sizes: `tick_ai_hq_spot_and_wave` cap `12 → 24`; `ai_attack_timer` wave cap `16 → 28` when `idle_n > 24` (both skip `retreating` units).
  - `map_generate_demo` (`src/map.c`) remains intact for Sandbox and existing tests, and for `w >= 96` gains the enriched Vinohrady multi-block city quarter + streetlamps, barricades, kiosks, and fountains (staying well inside `MAP_MAX_BUILDINGS = 120`, typically ~60–82 buildings on `160×160` Campaign).

### 4.4 Atlas Budget & Visual Detail Overhaul (`src/atlas.h`, `src/atlas.c`, `src/render.c`)
Strictly inside `ATLAS_W = 512`, `ATLAS_H = 1024`:

| Atlas Row / Y Range | Sprites | Dimensions | Notes |
|---|---|---|---|
| Existing `y = 178..204` | `SPR_TREE_BIRCH/PINE/OAK/LINDEN` | **`22×26`** *(preserved!)* | In-place overhaul: multi-lobe crowns, internal limbs, bark grain, root flare, directional lighting |
| Existing `y = 252..328` | `HOUSE 0..2`, `COTTAGE`, `BUNKER`, `CANTEEN`, `WAREHOUSE` | existing rects | In-place facade & roof detail overhaul (sills, lintels, mullions, shutters, shopfront awnings, chimneys, dormers, balconies, tile ribs, soot/rafters) |
| Existing `y = 400..496` | `CHURCH`, `BARN`, `CORNER 0..1`, `FACTORY` | existing rects | In-place architectural detail overhaul (buttresses, rose/gothic arches, wrought-iron balconies, mansard dormers, crane rail/vents) |
| **Row 28 (`y = 764..810`)** | `SPR_BLDG_BARRACKS_OK/DMG/SHELL` (`x=2,62,122`) + `SPR_BLDG_TANK_FACTORY_OK/DMG/SHELL` (`x=190,250,310`) | `56×44`, `56×46` | Distinct `2×2` military compounds: Barracks (drill-hall, arched portico, pitched roof, sandbag guardhouse, flag mast) & Tank Factory (heavy concrete/brick assembly hall, twin armored vehicle bay doors, overhead gantry crane beam, sawtooth glass roof, twin exhaust stacks) |
| **Row 29 (`y = 816..846`)** | `SPR_TREE_BIRCH1..2`, `PINE1..2`, `OAK1..2`, `LINDEN1..2` (`x=2..210`, step `26`) + `SPR_PROP_STREETLAMP` (`12×22`, `x=220`), `SPR_PROP_BARRICADE` (`26×16`, `x=236`), `SPR_PROP_KIOSK` (`22×22`, `x=266`), `SPR_PROP_FOUNTAIN` (`26×18`, `x=292`) | `24×28` trees + urban props | 3 silhouettes per tree species (selected by `m->variant[idx] % 3u` in `prop_sprite_id`) + 4 urban street props |
| **Row 30 (`y = 854..890`)** | `SPR_BLDG_HOUSE3_OK/DMG/SHELL` (`x=2,36,70`) | `32×36` | 4th Vinohrady Art Nouveau townhouse (pale sage-cream facade, arched shopfront, balconies, mansard dormers; `building_sprite_id` uses `b->variant % 4u`) |

### 4.5 Campaign HUD, Selection & Garrison Extraction (`src/render.h`, `src/render.c`, `src/main.c`)
- **`src/render.h`:** bump `RENDER_MAX_TERRAIN_VERTS` to `196608` and `RENDER_MAX_TERRAIN_INDICES` to `393216`.
- **[Architect call] Base selection & garrison extraction (`src/main.c`):**
  - Move `SAPP_KEYCODE_K` (`units_eject_garrison_selected`) into shared playing keys so `K` works in **both** Campaign and Sandbox!
  - LMB-clicking a friendly base building (`HQ`, `BARRACKS`, `TANK_FACTORY`):
    - If `b->occupant_count > 0 && b->occupant_faction == 0 && (g_app->view.hq_selected || g_app->shift_down)`: select its garrisoned occupants so `K` or `RMB` immediately deploys them.
    - Otherwise: call `set_hq_selected(true)` to open the unified base command bar.
  - All 3 player production buildings render faction-tinted silhouettes, overhead tags (`HQ`, `BRK`, `TFAC`; enemy `TARGET HQ`, `E-BRK`, `E-TFAC`) + HP bars, and green selection corner brackets when `view->hq_selected` is active.
- **Unified Production Bar (`render_build_ui`, `draw_campaign_hud` in `src/render.c`):**
  - Each of the 12 production cards (`F1–F12`) is enabled only when `HQ` AND its required branch building (`BRK` for `INF..MED`, `TFAC` for `SUP..ART`, `HQ` for `DRN`) are alive, its branch queue `< HQ_QUEUE_MAX`, `req >= cost`, and `pop + campaign_total_queued(e) < pop_cap`.
  - Bottom production header shows all 3 parallel queues in pure ASCII (`BRK:INF 42%(2/6)  TFAC:TNK 75%(1/6)  HQ:RDY(0/6)  RALLY:(56,64)  BSP:CANCEL`, or `BRK:LOST` / `TFAC:LOST` in warning red/amber when destroyed) with 3 compact mini progress bars.
  - Top Campaign HUD row 1 shows `OUR HQ`, `BRK:OK/LOST`, `TFAC:OK/LOST`, and `ENEMY HQ`.

---

## 5. Testing & Verification Plan

1. **Updated Existing Campaign Tests (`tests/test_engine.c`):**
   - Update `test_campaign_5_missions_victory_defeat_and_veteran_carryover` for the 5 distinct massive missions (`128..160`, higher HQ HP, `BLDG_BARRACKS` & `BLDG_TANK_FACTORY` placed & alive for both factions, distinct map checks per mission: OP.01 river, OP.02 no river + mud/forest + SW→NE base axis, OP.03 frozen lake + central island + S→N axis, OP.04 highland escarpment `h >= 5` + no river, OP.05 high urban building count `>= 30` + canal bridges).
   - Update `test_campaign_save_load_reserve_and_replay_protection` seed roster count (`132` -> `112` deployed + `20` reserve on OP.01 `pop_cap = 120`).
   - Preserve `test_campaign_economy_production_rally_and_scrap` and `test_campaign_ai_production_and_honest_fow_hq_spot` untouched (`prod_split == false` legacy HQ fallback).
2. **New Dedicated Unit Tests (`tests/test_engine.c`):**
   - `test_barracks_tank_factory_parallel_production_and_lockout`: 3 parallel queues (`1.25×` normal / `0.60×` `SHELL`), distinct spawn gates (Barracks vs Tank Factory vs HQ), cross-queue LIFO `Backspace` cancel/refund, lockout & queue clear upon Barracks/Tank Factory collapse, repair rates (`16 HP/s` inf at Barracks, `24 HP/s` veh at Tank Factory), passive income (`+2` / `+4 REQ/s`), enemy `RMB` attack-not-garrison, and victory strictly on `BLDG_HQ`.
   - `test_massive_mission_scenes_atlas_trees_and_urban_detail`: atlas integrity (`ATLAS_H == 1024`, zero overlaps, non-empty opaque pixels) for Barracks, Tank Factory, House3, all 12 tree sprites (`SPR_TREE_BIRCH..LINDEN2`), and 4 urban props (`SPR_PROP_STREETLAMP..FOUNTAIN`); prop destruction preserving `TERRAIN_ROAD` and dropping `PROP_SCRAP` on barricade/kiosk; armored crush of barricade/streetlamp/kiosk vs stone fountain; OP.05 starts cleanly with `>= 128` player + `>= 160` enemy units and ticks 120 frames cleanly.
3. **Cross-Platform Verification:**
   - Linux: `make test` (ASan+UBSan, 0 warnings), `BACKEND=glcore`, `BACKEND=gles3`, Sandbox & Campaign `--smoke-frames=30 --no-audio` (`slog_errors=0`).
   - Windows x86_64: `make -B win64`, `make -B win64-gl`, `make -B test_engine.exe`, `wine ./test_engine.exe`, Wine D3D11 Campaign smoke (`LIBGL_ALWAYS_SOFTWARE=1`, `slog_errors=0`).

---

## 6. Left to the Builder
- Exact pixel-level shading coefficients within the established somber Central-European / Vinohrady-Stalingrad visual direction in `src/atlas.c`.
- Exact coordinate offsets of additional urban blocks, plazas, and street props inside `map_generate_campaign` / `map_generate_demo` as long as roads, passes, bridges, and base exits remain passable and `|dh| <= 1` ramp invariants hold.
- Exact visual spacing of the 3 mini progress bars inside the `56 px` bottom production bar in `src/render.c`.
