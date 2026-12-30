# Massive Campaign Missions (5 Distinct Maps & Scenarios), Barracks & Tank Factory Production, and Tree/Urban Detail Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Scale `iso-sokol`'s 5-mission Campaign to massive combined-arms battles (`128×128`–`160×160`, up to `480` concurrent units) across 5 distinct map topologies and scenarios, add parallel `BLDG_BARRACKS` + `BLDG_TANK_FACTORY` production alongside `BLDG_HQ` under a unified command bar, and upgrade pixel-art detail on trees and urban architecture within the existing `512×1024` atlas.

**Architecture:** Extend `src/map.h/.c` with `MAP_MAX_BUILDINGS = 120`, `BLDG_BARRACKS`, `BLDG_TANK_FACTORY`, 4 urban street props (`PROP_STREETLAMP..FOUNTAIN`), and `map_generate_campaign` (5 distinct topologies returning `campaign_map_layout_t`); extend `src/units.c` for base-building combat/repair auras and urban prop crushing; extend `src/campaign.h/.c` with `HQ_QUEUE_MAX = 6`, `CAMPAIGN_MAX_ROSTER = 256`, 3 parallel queues (`HQ`, `BARRACKS`, `TANK_FACTORY`), LIFO cross-queue cancel, divisional deployment, and parallel AI production; overhaul tree/urban pixel art and add new sprites in `src/atlas.h/.c` (`y = 764..890`); and wire expanded terrain mesh buffers, unified 3-queue HUD, dynamic HQ camera framing, and Campaign `K` garrison eject in `src/render.h/.c` and `src/main.c`.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), Sokol (`sokol_app`, `sokol_gfx`, `sokol_gl`), Linux (`gles3` + `glcore`), Windows x86_64 (`d3d11` + `glcore` via MinGW-w64), ASan+UBSan and Wine unit test suites (`tests/test_engine.c`).

**Spec:** `docs/superpowers/specs/2026-12-30-massive-missions-production-detail-design.md`

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), zero external dependencies, zero compiler warnings on Linux (`gles3`, `glcore`) and Windows (`win64`, `win64-gl`, `test_engine.exe`).
- Keep `ATLAS_W = 512`, `ATLAS_H = 1024`, `SPR_TREE_BIRCH` (`22×26`), `SPR_BLDG_FACTORY` (`56×44`), and signed `int8_t` building indices (`MAP_MAX_BUILDINGS = 120`, `0..119`).
- Zero heap allocations inside `units_tick` and `render_frame`.
- ASCII-only (`32..126`) text in `Semplice 8px` HUD/UI strings.
- Preserve deterministic PRNG simulation (no nondeterministic wall-clock/pointer dependencies in sim logic, preparing for follow-up Multiplayer).
- Preserve legacy standalone HQ-only unit tests (`test_campaign_economy_production_rally_and_scrap`, `test_campaign_ai_production_and_honest_fow_hq_spot`) via `prod_split == false` fallback and preserve `map_generate_demo` invariants for Sandbox/existing tests.

## Review Focus

1. **Destroyed Barracks or Tank Factory with queued items and mixed LIFO `cancel_history`** must clear only the destroyed branch's queue, prune its stale entries from `cancel_history` (no ghost refunds or out-of-bounds access on `Backspace`), lock only that branch's cards, and let surviving facilities continue producing — pinned in Task 2.
2. **Legacy standalone HQ-only callers (`memset(c, 0, sizeof(*c))`, `prod_split == false`)** must still build all classes via HQ's `queue[]` at `1.0×` speed without misreading zero-initialized `barracks_bldg_id == 0` as an active Barracks — pinned in Task 2.
3. **Destroying `PROP_BARRICADE` on a central road/bridgehead tile (by gunfire or armored vehicle crush)** must keep `TERRAIN_ROAD` intact underneath (never converting road to slow `TERRAIN_RUBBLE`) while dropping salvageable `PROP_SCRAP`, whereas stone `PROP_FOUNTAIN` resists vehicle crushing and is destroyed only by gunfire/HE — pinned in Task 1.
4. **All 5 distinct Campaign mission maps (`128×128..160×160`, including SW→NE, S→N, and highland `h=5..8` passes)** must have valid passable exits around HQ/Barracks/Tank Factory, `|dh| <= 1` road steps, `building_count <= 120`, distinct per-mission geography, and zero dropped starting units (`56..160` spawned cleanly) — pinned in Task 2.
5. **Atlas packing after adding Barracks, Tank Factory, House3, 8 tree variants, and 4 urban props** must fit strictly within `512×1024`, preserve `SPR_TREE_BIRCH` (`22×26`) and `SPR_BLDG_FACTORY` (`56×44`), have zero overlapping rects, and draw non-empty opaque pixels for every new sprite — pinned in Task 3.

---

### Task 1: `BLDG_BARRACKS`, `BLDG_TANK_FACTORY`, Urban Street Props, Combat/Repair Integration & `MAP_MAX_BUILDINGS = 120`

**Files:**
- Modify: `src/map.h`
- Modify: `src/map.c`
- Modify: `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: existing `map_t`, `building_t`, `map_add_building`, `map_place_hq`, `map_damage_prop`, `unit_repair_aura_state`, `find_nearest_repair_ex`, `units_order_building_interact`, `units_tick`.
- Produces:
  - `src/map.h`: `#define MAP_MAX_BUILDINGS 120`, `BLDG_BARRACKS = 10`, `BLDG_TANK_FACTORY = 11`, `PROP_STREETLAMP = 22`, `PROP_BARRICADE = 23`, `PROP_KIOSK = 24`, `PROP_FOUNTAIN = 25`, `int map_place_facility(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, float hp);`.
  - `src/units.c`: `BLDG_BARRACKS` (`16 HP/s` infantry rear heal/resupply) & `BLDG_TANK_FACTORY` (`24 HP/s` vehicle rear repair/resupply) in `unit_repair_aura_state`, `find_nearest_repair_ex`, `has_fixed_veh`/`has_fixed_inf`; `building_is_military_base` (enemy `RMB` attacks not garrisons, auto-targeting); stray-shot prop allowlist & armored crushing of `PROP_STREETLAMP`/`PROP_BARRICADE`/`PROP_KIOSK` (not `PROP_FOUNTAIN`).

- [ ] **Step 1: Write the failing test**

Add `test_barracks_tank_factory_buildings_props_and_repair` to `tests/test_engine.c` and register it in `main()`:
- Verify `MAP_MAX_BUILDINGS == 120` and placing `100` buildings succeeds with valid `int8_t` `bldg_at` indices.
- Place friendly `BLDG_BARRACKS` (`hp=550`, `2×2`, `cap=8`) and `BLDG_TANK_FACTORY` (`hp=750`, `2×2`, `cap=6`) via `map_place_facility` (and confirm refusal on `TERRAIN_WATER`/`TERRAIN_DEPOT`).
- Verify `BLDG_BARRACKS` repairs nearby infantry at `~16 HP/s` (2.0 s -> `+32 HP`, plus ammo/supply refill) and does NOT repair vehicles; verify `BLDG_TANK_FACTORY` repairs nearby vehicles at `~24 HP/s` (2.0 s -> `+48 HP`, overriding `BLDG_HQ`'s `20 HP/s` non-stacking) and does NOT repair infantry; verify SHELL (`stage == 2`) disables both repair auras.
- Verify `units_find_nearest_repair` routes damaged infantry to `BLDG_BARRACKS` and damaged tank to `BLDG_TANK_FACTORY`.
- Verify enemy `RMB` (`units_order_building_interact`) on empty enemy `BLDG_BARRACKS` and `BLDG_TANK_FACTORY` sets `target_bldg` (attacks) instead of `enter_bldg` (never garrisons), while friendly `RMB` sets `enter_bldg`; verify standing infantry auto-targets visible enemy `BLDG_BARRACKS` / `BLDG_TANK_FACTORY`.
- Verify `PROP_BARRICADE` cover (`0.45f`), `PROP_KIOSK` (`0.58f`), `PROP_FOUNTAIN` (`0.56f`), `PROP_STREETLAMP` (`0.95f`).
- Verify `map_damage_prop` on `PROP_BARRICADE` placed on `TERRAIN_ROAD` preserves `TERRAIN_ROAD` and leaves `PROP_SCRAP` (`scrap >= 25`); `PROP_KIOSK` leaves `PROP_SCRAP` (`>= 15`); `PROP_STREETLAMP` and `PROP_FOUNTAIN` clear to `PROP_NONE`.
- Verify moving `UNIT_TANK` crushes `PROP_BARRICADE`, `PROP_STREETLAMP`, and `PROP_KIOSK` on its tile (preserving `TERRAIN_ROAD`), while `PROP_FOUNTAIN` survives tank passage intact.

- [ ] **Step 2: Run test to verify RED**

Run: `make test`
Expected: FAIL to compile (`BLDG_BARRACKS`, `BLDG_TANK_FACTORY`, `PROP_BARRICADE`, `map_place_facility` undeclared).

- [ ] **Step 3: Implement Task 1 in `src/map.h`, `src/map.c`, and `src/units.c`**

- In `src/map.h`:
  - Raise `#define MAP_MAX_BUILDINGS 120`.
  - Add `PROP_STREETLAMP = 22`, `PROP_BARRICADE = 23`, `PROP_KIOSK = 24`, `PROP_FOUNTAIN = 25` to `map_prop_t`.
  - Add `BLDG_BARRACKS = 10`, `BLDG_TANK_FACTORY = 11` to `building_kind_t`.
  - Declare `int map_place_facility(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, float hp);`.
- In `src/map.c`:
  - Update `building_cover_dmg`, `building_cover_supp`, `map_add_building` (`2×2` footprint, `BLDG_BARRACKS` `hp=550, cap=8`, `BLDG_TANK_FACTORY` `hp=750, cap=6`), and `map_damage_building` collapse scrap (`60` / `75`).
  - Implement `map_place_facility` (clears `2×2` pad to `TERRAIN_ROAD`, refuses water/depot/building overlap, calls `map_add_building`, overrides `hp`/`hp_max` if `hp > 0`); have `map_place_hq` delegate to `map_place_facility(m, tx, ty, BLDG_HQ, faction, hp)`.
  - Update `map_damage_prop`: never mutate `m->terrain`; on `prop_hp == 0`, `PROP_BARRICADE` calls `map_add_scrap(m, tx, ty, 25)`, `PROP_KIOSK` calls `map_add_scrap(m, tx, ty, 15)`, `PROP_STREETLAMP`/`PROP_FOUNTAIN` set `PROP_NONE`.
  - Update `map_tile_cover_dmg` and `map_tile_cover_supp` for `PROP_STREETLAMP` (`0.95/0.95`), `PROP_BARRICADE` (`0.45/0.48`), `PROP_KIOSK` (`0.58/0.60`), `PROP_FOUNTAIN` (`0.56/0.58`).
- In `src/units.c`:
  - Add static `building_is_military_base(uint8_t kind)` (`BLDG_HQ || BLDG_BARRACKS || BLDG_TANK_FACTORY`) and use it in `units_order_building_interact` (enemy `RMB` always attacks) and auto-combat building targeting (section 4c).
  - Add `BLDG_BARRACKS` (`16 HP/s` inf + inf supply/ammo + medic cargo) and `BLDG_TANK_FACTORY` (`24 HP/s` veh + veh supply/ammo + supply-truck cargo) to `unit_repair_aura_state`, `find_nearest_repair_ex`, `has_fixed_veh`/`has_fixed_inf` in section 3, and section 5 resupply/repair + shelled-garrison eject checks (allow garrisoned retreating infantry to stay inside active `BLDG_HQ` or `BLDG_BARRACKS`, eject if `stage >= 2`).
  - Add `PROP_STREETLAMP`, `PROP_BARRICADE`, `PROP_KIOSK`, `PROP_FOUNTAIN` to stray-shot collateral prop damage allowlist (`src/units.c:3215`), and add `PROP_STREETLAMP`, `PROP_BARRICADE`, `PROP_KIOSK` (not `PROP_FOUNTAIN`) to armored crushing (`src/units.c:4438`).

- [ ] **Step 4: Run test to verify GREEN**

Run: `make test`
Expected: `Summary: 78 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.

- [ ] **Step 5: Commit Task 1**

```bash
git add src/map.h src/map.c src/units.c tests/test_engine.c
git commit -m "feat: add Barracks, Tank Factory, urban street props, and 120-building cap"
```

---

### Task 2: Parallel 3-Queue Production, Massive Mission Table & 5 Distinct Campaign Map Generators (`map_generate_campaign`)

**Files:**
- Modify: `src/map.h`
- Modify: `src/map.c`
- Modify: `src/campaign.h`
- Modify: `src/campaign.c`
- Modify: `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`MAP_MAX_BUILDINGS = 120`, `BLDG_BARRACKS`, `BLDG_TANK_FACTORY`, `map_place_facility`, `PROP_STREETLAMP..FOUNTAIN`).
- Produces:
  - `src/map.h`: `campaign_map_layout_t` struct and `void map_generate_campaign(map_t* m, int mission_idx, int w, int h, uint32_t seed, campaign_map_layout_t* out_layout);`.
  - `src/campaign.h`: `#define HQ_QUEUE_MAX 6`, `#define CAMPAIGN_MAX_ROSTER 256`, `PROD_BRANCH_HQ = 0`, `PROD_BRANCH_BARRACKS = 1`, `PROD_BRANCH_TANK_FACTORY = 2`, `prod_queue_t`, `faction_econ_t` (`barracks_bldg_id`, `tank_factory_bldg_id`, `prod_split`, `barracks_q`, `tank_q`, `cancel_history`, `cancel_history_count`), `int campaign_unit_branch(unit_kind_t k);`, `int campaign_total_queued(const faction_econ_t* e);`, `bool campaign_branch_alive(const campaign_t* c, const map_t* m, uint8_t faction, int branch);`.

- [ ] **Step 1: Write the failing tests (and update mission-table assertions)**

In `tests/test_engine.c`:
- Add `test_barracks_tank_factory_parallel_production_and_lockout` and register in `main()`:
  - **Parallel 3-queue build & distinct spawn gates:** place `BLDG_HQ` (`(6, 16)`), `BLDG_BARRACKS` (`(6, 6)`), `BLDG_TANK_FACTORY` (`(6, 26)`), set `prod_split = true`, `req = 1000`, `pop_cap = 40`, `income_mult = 0`:
    - Enqueue `UNIT_SOLDIER` (→ `barracks_q`), `UNIT_TANK` (→ `tank_q`), `UNIT_DRONE` (→ HQ `queue`) on tick 0; verify `campaign_total_queued == 3`, `barracks_q.count == 1`, `tank_q.count == 1`, `queue_count == 1`.
    - Test LIFO cross-queue cancel: enqueue one more `UNIT_MG` (→ `barracks_q`, `count == 2`), call `campaign_hq_cancel_last` → refunds `65 REQ` and pops `UNIT_MG` from `barracks_q` (`count == 1`) while `tank_q` & HQ `queue` stay intact.
    - Tick `8.0 s` (`480` ticks, since `1.25×` speed builds tank `9.5 / 1.25 = 7.6 s`, drone `6.0 / 1.25 = 4.8 s`, soldier `3.0 / 1.25 = 2.4 s`): verify ALL 3 units spawned in parallel, soldier spawned near `y ≈ 6` (Barracks), tank spawned near `y ≈ 26` (Tank Factory), drone spawned near `y ≈ 16` (HQ)!
  - **`SHELL` (`stage == 2`) `0.60×` slowdown + collapse lockout + `cancel_history` pruning:**
    - Damage `BLDG_BARRACKS` to `stage == 2`, enqueue `UNIT_SOLDIER` (`3.0 / 0.60 = 5.0 s`), verify NOT spawned at `3.2 s`, spawned by `5.5 s`.
    - Enqueue `UNIT_SOLDIER` (`barracks_q`) and `UNIT_TANK` (`tank_q`), then collapse `BLDG_BARRACKS` (`map_damage_building(..., 9999)`), tick once: verify `barracks_q.count == 0`, `campaign_hq_enqueue(..., UNIT_SOLDIER)` returns `false`, `campaign_hq_enqueue(..., UNIT_TANK)` still returns `true`, `campaign_hq_cancel_last` cleanly cancels `UNIT_TANK` from `tank_q` (stale Barracks entries pruned from `cancel_history` without crash or ghost refund), and `campaign_check_outcome` is still `CAMP_OUTCOME_NONE` until `BLDG_HQ` collapses.
  - **Income & legacy `prod_split == false` guard:**
    - Verify `BLDG_BARRACKS` adds `+2.0 REQ/s` and `BLDG_TANK_FACTORY` adds `+4.0 REQ/s` (`stage < 2`).
    - Verify zero-initialized `campaign_t` (`memset`, `prod_split == false`, `barracks_bldg_id == 0` matching `buildings[0] == BLDG_HQ`) still enqueues `UNIT_SOLDIER` and `UNIT_TANK` into HQ `queue[]` cleanly.
- Update `test_campaign_5_missions_victory_defeat_and_veteran_carryover`:
  - Update expected dimensions (`128×128`, `144×144`, `144×144`, `160×160`, `160×160`), enemy HQ HPs (`1000`, `1250`, `1500`, `1750`, `2100`), verify `barracks_bldg_id >= 0` (`BLDG_BARRACKS`) and `tank_factory_bldg_id >= 0` (`BLDG_TANK_FACTORY`) for both factions in all 5 missions, verify starting counts match `ms->player_start_units` (`56..128`) and `ms->enemy_start_units` (`60..160`), verify `m->building_count <= MAP_MAX_BUILDINGS`, and verify **distinct per-mission geography**:
    - OP.01: has water river + `>= 20` urban buildings (houses/corners/churches).
    - OP.02: zero water tiles + mud & forest + SW→NE player/enemy HQ axis (`phq.tx < m->w/3 && phq.ty > 2*m->h/3`, `ehq.tx > 2*m->w/3 && ehq.ty < m->h/3`).
    - OP.03: frozen water lake (`freeze_level == 1.0f`) + central island buildings + S→N axis (`phq.ty > 2*m->h/3 && ehq.ty < m->h/3`).
    - OP.04: zero water tiles + highland escarpment (`max height >= 6`) + elevated East Citadel (`map_get_height(ehq) >= 4`).
    - OP.05: Stalingrad urban metropolis (`>= 28` urban buildings + streetlamps/barricades/kiosks/fountains) + ticks 60 frames cleanly with `288+` starting units.
- Update `test_campaign_save_load_reserve_and_replay_protection`: seed `132` veterans (above OP.01 `max_deploy = 120 - 8 = 112`) and assert `deployed_veterans == 112`, `reserve_count == 20`, `roster_count == 132`.

- [ ] **Step 2: Run test to verify RED**

Run: `make test`
Expected: FAIL to compile (`campaign_unit_branch`, `barracks_bldg_id`, `prod_split`, `barracks_q` undeclared).

- [ ] **Step 3: Implement Task 2 in `src/map.h`, `src/map.c`, `src/campaign.h`, `src/campaign.c`, and `src/units.c`**

- In `src/map.h` & `src/map.c`:
  - Define `campaign_map_layout_t` and implement `map_generate_campaign(map_t* m, int mission_idx, int w, int h, uint32_t seed, campaign_map_layout_t* out_layout)` with 5 distinct generators:
    - `mission_idx == 0` (**OP.01 BRIDGEHEAD**, W→E): calls enriched `map_generate_demo` (`w >= 96` expanded Vinohrady multi-block town + plazas with `PROP_FOUNTAIN`/`PROP_KIOSK`/`PROP_STREETLAMP`/`PROP_BARRICADE`, 4 townhouse variants `0..3`, 4 riverfront Stalingrad shells) and populates West/East HQ, Barracks, Tank Factory, and rally coordinates.
    - `mission_idx == 1` (**OP.02 FOREST SALIENT**, SW→NE, no river): rolling elevation (`h = 1..6`), broad central mud marsh + dense mixed forest valley, twin paved highways skirting North & South through rural hamlets (cottages, barns, factories, neutral warehouses), central stone logging village + trench salient (`forward_tx/ty` center, `24` enemy defenders), SW player base & NE enemy base.
    - `mission_idx == 2` (**OP.03 IRON FROST**, S→N): wide E–W central frozen lake (`~22` tiles N–S) surrounding a `24×18` fortified central industrial island (2 factories, 2 warehouses, neutral depot, ring trenches, bunkers, `32` enemy defenders), twin narrow N/S road causeways, South player base & North enemy base, deep freeze `-12°C`.
    - `mission_idx == 3` (**OP.04 RED CITADEL**, W→E uphill, no river): West lowland valley (`h = 1..2`), dramatic central N–S rock/cliff escarpment (`h = 6..8`) cut by 3 graded pass roads (`|dh| <= 1` enforced via ramp clamping: North canyon, Central ruined hillside town + church switchback, South quarry/factory pass), East highland Citadel plateau (`h = 5`), `36` forward ridge defenders.
    - `mission_idx == 4` (**OP.05 FINAL BASTION**, W→E): Stalingrad Grand Metropolis spanning ~60% of the map — grand E–W avenue, N–S ring avenues, West Railway/Factory Quarter (factories, warehouses, cottages), Central Cathedral Square (dense multi-block Vinohrady grid, twin churches, fountains, kiosks, streetlamps, barricades, Stalingrad shells, craters, `44` forward defenders), narrow frozen Eastern Canal Moat with 4 urban bridges, and fortified Eastern Citadel.
  - Also enrich `map_generate_demo` for `w >= 96 && h >= 96` with the expanded Vinohrady multi-block city + streetlamps, barricades, kiosks, fountains, and 4 townhouse variants (`0..3`), while preserving `< 96` behavior and `|dh| <= 1` road/bridge invariants.
- In `src/campaign.h` & `src/campaign.c`:
  - Raise `HQ_QUEUE_MAX` to `6`, `CAMPAIGN_MAX_ROSTER` to `256`.
  - Add `PROD_BRANCH_HQ/BARRACKS/TANK_FACTORY`, `prod_queue_t`, `faction_econ_t` fields, `campaign_unit_branch`, `campaign_total_queued`, `campaign_branch_alive`.
  - Update `campaign_init`, `campaign_hq_enqueue`, `campaign_hq_cancel_last` (LIFO via `cancel_history`, pruning dead branch entries), `tick_income` (`+2` Barracks, `+4` Tank Factory), `tick_production` (3 parallel queues, `1.25×` when `stage < 2`, `0.60×` when `stage == 2` under `prod_split == true`; `1.0×` when `prod_split == false`; clear queue + prune `cancel_history` on building collapse; spawn at `find_bldg_spawn_tile`), `tick_ai_production` (every `2.0..3.5 s`, enqueues into both Barracks and Tank Factory + HQ drone on OP.03–05), `tick_ai_hq_spot_and_wave` (wave cap `24`, skipping `retreating`).
  - Update `k_missions[5]` with the massive mission table (`128..160`, `56..160` starters, `120..240` cap, `1000..2100` HQ HP).
  - Update `campaign_start_mission`: call `map_generate_campaign`, place HQ + Barracks + Tank Factory for both factions via `place_facility_near` + connecting road spurs, deploy player/enemy armies in divisions (infantry by Barracks, vehicles by Tank Factory, reserve by HQ, `layout.forward_enemy_units` at `forward_tx/ty` with `has_post = true`), spiral `spawn_starter` up to radius `18` (`24` angles) so zero starters are dropped.
- In `src/units.c`:
  - Update `ai_recon_timer` probe target from hardcoded `m->w / 2 + 2` to randomized mid-map `(m->w / 4 .. 3 * m->w / 4, m->h / 4 .. 3 * m->h / 4)`.
  - Scale `ai_attack_timer` wave cap from `16` to `28` when `idle_n > 24` (`wave_ids[28]`).

- [ ] **Step 4: Run test to verify GREEN**

Run: `make test`
Expected: `Summary: 79 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.

- [ ] **Step 5: Commit Task 2**

```bash
git add src/map.h src/map.c src/campaign.h src/campaign.c src/units.c tests/test_engine.c
git commit -m "feat: add parallel Barracks/Tank Factory production, massive missions, and 5 distinct maps"
```

---

### Task 3: Atlas Overhaul — Barracks, Tank Factory, House3, 12 Detailed Trees & Urban Architectural Detail

**Files:**
- Modify: `src/atlas.h`
- Modify: `src/atlas.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: existing `atlas_t`, `register_rect`, `put_px`, `shade_rgb`, `hash2d`, `ATLAS_W = 512`, `ATLAS_H = 1024`.
- Produces:
  - `src/atlas.h`: `SPR_BLDG_BARRACKS_OK/DMG/SHELL`, `SPR_BLDG_TANK_FACTORY_OK/DMG/SHELL`, `SPR_TREE_BIRCH1..2`, `SPR_TREE_PINE1..2`, `SPR_TREE_OAK1..2`, `SPR_TREE_LINDEN1..2`, `SPR_PROP_STREETLAMP`, `SPR_PROP_BARRICADE`, `SPR_PROP_KIOSK`, `SPR_PROP_FOUNTAIN`, `SPR_BLDG_HOUSE3_OK/DMG/SHELL`.
  - `src/atlas.c`: upgraded `draw_tree_sprite` (`22×26`), new `draw_tree_variant` (`24×28`), new `draw_barracks_building` (`56×44`), `draw_tank_factory_building` (`56×46`), `draw_urban_detail_props`, upgraded `draw_iso_building` (including `variant == 3` Art Nouveau `HOUSE3` `32×36`) and `draw_m3app_building`.

- [ ] **Step 1: Write the failing test**

Add `test_massive_mission_scenes_atlas_trees_and_urban_detail` to `tests/test_engine.c` and register in `main()`:
- Generate `atlas_t` via `atlas_generate(a)`:
  - Assert `ATLAS_W == 512 && ATLAS_H == 1024`.
  - Assert `SPR_BLDG_BARRACKS_OK..SHELL` (`56×44`), `SPR_BLDG_TANK_FACTORY_OK..SHELL` (`56×46`), `SPR_BLDG_HOUSE3_OK..SHELL` (`32×36`), `SPR_TREE_BIRCH1..LINDEN2` (`24×28`), and `SPR_PROP_STREETLAMP..FOUNTAIN` all fit in `[0, ATLAS_W) × [764, ATLAS_H)`, contain `>= 30` opaque pixels each, and have ZERO rect overlaps against ALL other sprites `0..SPR_COUNT-1`.
  - Verify visual variety: pixel buffers of `SPR_TREE_PINE` vs `SPR_TREE_PINE1` vs `SPR_TREE_PINE2` differ (non-identical silhouettes), and `SPR_BLDG_BARRACKS_OK` differs from `SPR_BLDG_BARRACKS_SHELL` and `SPR_BLDG_TANK_FACTORY_OK`.

- [ ] **Step 2: Run test to verify RED**

Run: `make test`
Expected: FAIL to compile (`SPR_BLDG_BARRACKS_OK`, `SPR_TREE_PINE1`, `SPR_PROP_STREETLAMP` undeclared).

- [ ] **Step 3: Implement Task 3 in `src/atlas.h` and `src/atlas.c`**

- In `src/atlas.h`: append the new sprite IDs cleanly before `SPR_COUNT`.
- In `src/atlas.c`:
  - Overhaul `draw_tree_sprite` (preserving exact `22×26` rects at `y = 178`) and add `draw_tree_variant` (`24×28` at `y = 816`, variants `1` mature broad & `2` windswept/twin-fork): ground-contact root shadow ellipse, flared roots + 3–4px textured bark + visible inner fork/boughs, 4–6 overlapping foliage lobes with WNW sunlight highlights & SE deep undercanopy shading, species details (birch white lenticels & wispy catkins, pine tiered swept boughs, oak gnarled limbs & russet/olive mottling, linden wrought-iron base grate & layered sage dome).
  - Overhaul `draw_iso_building` & `draw_m3app_building`: rusticated ground plinth + arched shopfront entrances/striped awnings, framed windows with stone sills/dark lintels/mullions/shutters & occasional warm lit panes, wrought-iron balconies, roof tile ribbing, dormers, brick chimneys with terracotta pots, factory crane/vent pipes, and richer `DMG`/`SHELL` vertical soot streaks, broken roof rafters, and exposed brickwork. Support `variant == 3` (`SPR_BLDG_HOUSE3_OK/DMG/SHELL`, `32×36` pale sage-cream Art Nouveau at `y = 854`).
  - Implement `draw_barracks_building` (`56×44` × 3 at `y = 764, x = 2, 62, 122`): `2×2` military drill-hall with pitched roof, arched entrance portico, sandbagged guardhouse corner, rows of tall barracks windows, courtyard drill pad, and flag mast.
  - Implement `draw_tank_factory_building` (`56×46` × 3 at `y = 764, x = 190, 250, 310`): `2×2` heavy concrete & red-brick armored assembly plant with twin tall open/armored vehicle bay doors, overhead yellow-ochre/steel gantry crane beam, sawtooth north-light skylights, and twin smokestacks.
  - Implement `draw_urban_detail_props` at `y = 816` (`SPR_PROP_STREETLAMP` `12×22` at `x=220`, `SPR_PROP_BARRICADE` `26×16` at `x=236`, `SPR_PROP_KIOSK` `22×22` at `x=266`, `SPR_PROP_FOUNTAIN` `26×18` at `x=292`).

- [ ] **Step 4: Run test to verify GREEN**

Run: `make test`
Expected: `Summary: 80 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.

- [ ] **Step 5: Commit Task 3**

```bash
git add src/atlas.h src/atlas.c tests/test_engine.c
git commit -m "feat: add Barracks/Tank Factory/House3 sprites, 12 detailed trees, and urban architecture detail"
```

---

### Task 4: Renderer Integration, Expanded Terrain Buffers, Unified 3-Queue HUD, Dynamic Camera & Cross-Platform Verification

**Files:**
- Modify: `src/render.h`
- Modify: `src/render.c`
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Task 1 (`BLDG_BARRACKS`, `BLDG_TANK_FACTORY`, `PROP_STREETLAMP..FOUNTAIN`), Task 2 (`barracks_bldg_id`, `tank_factory_bldg_id`, `prod_split`, `barracks_q`, `tank_q`, `campaign_unit_branch`, `campaign_total_queued`, `campaign_branch_alive`, `HQ_QUEUE_MAX = 6`), Task 3 (`SPR_BLDG_BARRACKS_*`, `SPR_BLDG_TANK_FACTORY_*`, `SPR_BLDG_HOUSE3_*`, `SPR_TREE_*1..2`, `SPR_PROP_STREETLAMP..FOUNTAIN`).
- Produces: complete visual rendering of all new buildings/trees/urban props, non-clipping `160×160` terrain buffers, unified 3-queue Campaign HUD + base selection/garrison extraction, and dynamic HQ camera framing across all 5 missions.

- [ ] **Step 1: Update `src/render.h` and `src/render.c`**

- In `src/render.h`: bump `RENDER_MAX_TERRAIN_VERTS` to `196608` and `RENDER_MAX_TERRAIN_INDICES` to `393216`.
- In `src/render.c`:
  - `building_sprite_id`: map `BLDG_HOUSE` with `b->variant % 4u` (`3` → `SPR_BLDG_HOUSE3_OK + st`), `BLDG_BARRACKS` → `SPR_BLDG_BARRACKS_OK + st`, `BLDG_TANK_FACTORY` → `SPR_BLDG_TANK_FACTORY_OK + st`.
  - `prop_sprite_id`: select among 3 tree silhouettes per species via `var % 3u` (`BIRCH/PINE/OAK/LINDEN` → base / `1` / `2`), and map `PROP_STREETLAMP`, `PROP_BARRICADE`, `PROP_KIOSK`, `PROP_FOUNTAIN` to their new sprites.
  - World building rendering (`render_frame` `it->kind == 3u`): apply subtle faction tint, overhead tags (`HQ`/`BRK`/`TFAC` for friendly, `TARGET HQ`/`E-BRK`/`E-TFAC` for visible/explored enemy), HP bars, and green selection corner brackets when `view->hq_selected` is active on all 3 friendly base buildings.
  - `render_build_ui`: enable each of the 12 production cards (`F1–F12`) based on `hq_alive`, `campaign_branch_alive(c, m, 0u, br)`, branch queue `< HQ_QUEUE_MAX`, `req >= cost`, and `pop + campaign_total_queued(e) < e->pop_cap`; enable `BSP: CANCEL Q` whenever `campaign_total_queued(e) > 0`.
  - `draw_campaign_hud`:
    - Top row 1 shows `OUR HQ`, `BRK:OK/LOST`, `TFAC:OK/LOST`, and `ENEMY HQ`.
    - Bottom production bar shows compact ASCII readouts + 3 mini progress bars for `BRK`, `TFAC`, and `HQ` simultaneously (highlighting `BRK:LOST` / `TFAC:LOST` in warning red when destroyed), plus shared rally & `BSP:CANCEL`.
    - Update `SCREEN_BRIEFING` hint line to mention Barracks + Tank Factory parallel production and `K:EJECT`.

- [ ] **Step 2: Update `src/main.c`**

- In `launch_campaign_mission`: dynamically center camera on player's `econ[0].hq_bldg_id` nudged 8 tiles toward `(rally_tx, rally_ty)` (fallback to map center if HQ missing) so SW→NE (OP.02) and S→N (OP.03) launch cleanly framed on the player's army & base.
- In `handle_lmb_click`: treat friendly `BLDG_HQ`, `BLDG_BARRACKS`, and `BLDG_TANK_FACTORY` identically as the selectable base complex; if `b->occupant_count > 0 && b->occupant_faction == 0 && (g_app->view.hq_selected || additive)`, select the garrisoned units inside so `K` or `RMB` can deploy them, otherwise call `set_hq_selected(true)`.
- Move `case SAPP_KEYCODE_K:` (`units_eject_garrison_selected`) from Sandbox-only into the shared playing key switch so `K` works in both Campaign and Sandbox.

- [ ] **Step 3: Run full Linux + Win64 verification matrix**

Run:
```bash
make test
make -B BACKEND=glcore iso-sokol
make -B BACKEND=gles3 iso-sokol
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --no-audio
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --smoke-campaign --no-audio
make -B win64 && make -B win64-gl && make win64-dist && make -B test_engine.exe
WINEDEBUG=-all wine ./test_engine.exe
DISPLAY=:0 LIBGL_ALWAYS_SOFTWARE=1 WINEDEBUG=-all timeout 25 wine ./iso-sokol.exe --smoke-frames=30 --smoke-campaign --no-audio | cat
```
Expected:
- Linux `make test`: `Summary: 80 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.
- Wine `test_engine.exe`: `Summary: 80 run, 0 failed`, 0 warnings.
- All Linux (`gles3`, `glcore`) and Win64 (`d3d11`, `glcore`) builds exit 0 with 0 compiler warnings.
- Linux Sandbox & Campaign smoke and Wine D3D11 Campaign smoke: `SMOKE OK ... slog_errors=0`.

- [ ] **Step 4: Commit Task 4**

```bash
git add src/render.h src/render.c src/main.c
git commit -m "feat: wire 3-queue Barracks/Tank Factory HUD, 160x160 buffers, dynamic camera, and tree/urban rendering"
```
