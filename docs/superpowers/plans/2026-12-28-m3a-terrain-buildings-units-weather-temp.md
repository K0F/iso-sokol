# Milestone 3A — Zákopové město, vinohradské domy, lesy/aleje, teplota a zamrzání, budovy s garrisonem, 7 tříd jednotek, počasí a auto-start SuperCollideru — Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans (preserving user's Native execution choice) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Upgrade `~/src/iso-sokol` into a somber Central-European tactical urban/suburban battlefield with Vinohrady apartment blocks, muddy outskirts, mixed birch/pine/oak forests & roadside alleys, destructible props/scrap & 4-stage Stalingrad building destruction with infantry garrisoning and field canteens, 7 ground unit types (`SOLDIER`, `MG`, `SNIPER`, `MEDIC`, `TANK`, `ARTILLERY`, `SUPPLY`), dynamic weather & freezing mud/river physics, and auto-launched SuperCollider audio ("sound on").

**Architecture:** All map terrain, destructible props (`prop_kind[]`, `prop_hp[]`), salvageable scrap (`scrap[]`), freeze/ice state (`temperature_c`, `freeze_level`, `ice_broken[]`), and 64 buildings (`buildings[]`, `bldg_at[]`) live in flat zero-allocation arrays inside `map_t`. Simulation (`units.c`) uses class-aware A\* (`is_vehicle`), unified `apply_building_hit()`, realistic terrain & armor ballistics, medic/canteen loops, and weather/temperature transitions. All new pixel art packs into `y = 176..350` of the existing `512×512` atlas and renders in a single `sg_write_buffer_transient` pass (`RENDER_MAX_INSTANCES = 65536`). `osc_audio.c` spawns/cleans up `pw-jack sclang audio/iso_sokol_audio.scd` automatically on non-smoke runs.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), GNU Make, Sokol `09558a10` (`SOKOL_GLES3` default / `SOKOL_GLCORE` optional), POSIX sockets/process groups (`fork`, `setpgid`, `kill`, `waitpid`), SuperCollider (`pw-jack sclang`), ASan+UBSan tests.

**Spec:** [2026-12-28-m3a-terrain-buildings-units-weather-temp-design.md](file:///home/kof/src/iso-sokol/docs/superpowers/specs/2026-12-28-m3a-terrain-buildings-units-weather-temp-design.md)

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), zero external C libraries, zero per-tick/per-frame `malloc`/`free`, clean 0-warning builds on both `BACKEND=gles3` and `BACKEND=glcore`.
- Preserve existing M1/M2 stats for `UNIT_SOLDIER` (`hp 100, speed 2.10, ammo 30`), `UNIT_TANK` (`hp 300, speed 2.80, ammo 24`), `UNIT_SUPPLY` (`hp 150, speed 2.50, cargo_supply 600, cargo_ammo 400`), and preserve `WASD`, `[F]`, `[X]`, `[V]` bindings.
- `map_is_passable(m, tx, ty)` returns `false` on active buildings (`bldg_at[c] >= 0`) and `true` on unbroken frozen water (`TERRAIN_WATER && map_is_river_frozen(m) && !ice_broken[c]`).
- `ASTAR_MIN_TERRAIN_COST` stays `75u` (admissible heuristic for both infantry and vehicles, frozen and unfrozen).
- Single `512×512` procedural atlas with zero overlapping sprite rects (`test_atlas_integrity`).
- Auto-launched SuperCollider process MUST run in its own process group (`setpgid(0, 0)`), MUST NEVER launch when `--no-audio` or `--smoke-frames > 0` or during unit tests, and MUST cleanly terminate (`SIGTERM`→`waitpid`→`SIGKILL`) on exit leaving zero orphan `sclang`/`scsynth` processes.

## Review Focus

1. **Mixed-selection RMB safety & empty building capture:** Right-clicking an empty neutral/friendly building with mixed infantry+tanks orders infantry to enter (`enter_bldg`) and moves vehicles beside it without friendly tanks blowing up the building; infantry entering an empty enemy bunker/canteen captures its `faction`. *(Pinned in Task 2: `test_m3a_garrison_capture_collapse_and_mixed_rmb`)*
2. **Temperature equilibrium, ice cracking & safe thaw ejection:** `-3 °C` freezes mud (`freeze_level` equilibrates at `0.42 < 0.70`, river stays liquid) while `-12 °C` freezes river (`1.00 >= 0.70`); shells crack ice tiles back to impassable water; warming above `0 °C` safely ejects units off thawing river onto nearest passable shore without stranding anyone. *(Pinned in Task 1 & 2: `test_m3a_temperature_freeze_ice_crack_and_thaw`)*
3. **Destructible trees/props opening LOS & removing cover:** Standing forest trees (`> 2` tiles) block `astar_los_clear_ex` and grant `0.48×` infantry cover; blasting or tank-crushing trees turns them into `PROP_STUMP`, opening LOS and degrading cover to `0.82×`. *(Pinned in Task 1 & 2: `test_m3a_forest_props_destruction_and_los`)*
4. **4-stage smart building destruction & garrison casualties:** `INTACT → DAMAGED → SHELL` (still garrisonable, canteen aura disabled in `SHELL`) `→ COLLAPSED` (`TERRAIN_RUBBLE` + `PROP_SCRAP` + `generation++`, `70% hp_max` collapse damage, survivors ejected onto rubble, dead drop corpses). *(Pinned in Task 2: `test_m3a_garrison_capture_collapse_and_mixed_rmb`)*
5. **Auto-start SuperCollider lifecycle & zero orphan processes:** Port probe prevents duplicate launches; unit tests and `--smoke-frames` never spawn `sclang`; live launch + exit leaves zero `sclang`/`scsynth` orphans. *(Pinned in Task 5 & 6: `test_m3a_osc_new_events_and_no_test_spawn` + live process-table check)*

---

### Task 1: Map Terrains, Destructible Props/Scrap, Freezing Layer, Buildings & Class-Aware A\*/LOS (`map.h/.c`, `astar.h/.c`)

**Files:**
- Modify: `src/map.h`, `src/map.c`
- Modify: `src/astar.h`, `src/astar.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Produces in `src/map.h`:
  - `TERRAIN_FOREST = 7`, `TERRAIN_RUBBLE = 8`, `TERRAIN_TRENCH = 9`, `TERRAIN_COUNT = 10`
  - `typedef enum { PROP_NONE=0, PROP_BIRCH=1, PROP_PINE=2, PROP_OAK=3, PROP_ALLEY_BIRCH=4, PROP_ALLEY_LINDEN=5, PROP_FENCE=6, PROP_WALL=7, PROP_STUMP=8, PROP_RUINED_WALL=9, PROP_SCRAP=10 } map_prop_t;`
  - `typedef enum { BLDG_HOUSE=0, BLDG_BUNKER=1, BLDG_WAREHOUSE=2, BLDG_CANTEEN=3, BLDG_COTTAGE=4 } building_kind_t;`
  - `#define MAP_MAX_BUILDINGS 64`
  - `building_t`: `int16_t tx, ty; uint8_t w, h, kind, variant, faction, occupant_faction, occupant_count, capacity; float hp, hp_max, smoke_timer; bool active;`
  - Added to `map_t`: `uint8_t prop_kind[MAP_MAX_CELLS]; uint8_t prop_hp[MAP_MAX_CELLS]; uint8_t scrap[MAP_MAX_CELLS]; uint8_t ice_broken[MAP_MAX_CELLS]; float ice_refreeze[MAP_MAX_CELLS]; int8_t bldg_at[MAP_MAX_CELLS]; building_t buildings[MAP_MAX_BUILDINGS]; int building_count; float temperature_c; float freeze_level;`
  - Functions:
    - `bool map_is_mud_frozen(const map_t* m);`
    - `bool map_is_river_frozen(const map_t* m);`
    - `bool map_update_temperature(map_t* m, float target_temp_c, float dt);` (returns `true` if `river_frozen` state flipped!)
    - `void map_break_ice(map_t* m, int tx, int ty, float radius);`
    - `bool map_tile_has_standing_tree(const map_t* m, int tx, int ty);`
    - `bool map_damage_prop(map_t* m, int tx, int ty, int dmg);` (returns `true` when destroyed to stump/ruined wall)
    - `void map_add_scrap(map_t* m, int tx, int ty, int amount);`
    - `int map_add_building(map_t* m, int tx, int ty, building_kind_t kind, uint8_t faction, uint8_t variant);`
    - `int building_damage_stage(const building_t* b);` (`0=INTACT`, `1=DAMAGED`, `2=SHELL`, `3=COLLAPSED`)
    - `bool map_damage_building(map_t* m, int bldg_id, float dmg);` (returns `true` on collapse; clears `bldg_at`, sets footprint to `TERRAIN_RUBBLE` + `PROP_SCRAP` + `scrap`, bumps `m->generation++`)
    - `uint32_t map_tile_move_cost(const map_t* m, int tx, int ty, bool is_vehicle);`
    - `float map_tile_speed_mult(const map_t* m, int tx, int ty, bool is_vehicle);`
    - `float map_tile_supply_mult(const map_t* m, int tx, int ty, bool is_vehicle);`
    - `float map_tile_cover_dmg(const map_t* m, int tx, int ty, bool is_vehicle, bool is_indirect);`
    - `float map_tile_cover_supp(const map_t* m, int tx, int ty, bool is_vehicle);`
    - `bool map_is_passable(const map_t* m, int tx, int ty);` (updated: blocks active buildings, allows unbroken frozen water)
- Produces in `src/astar.h`:
  - `path_req_t.is_vehicle` (`bool`)
  - `void path_queue_enqueue_ex(path_queue_t* q, uint16_t unit_id, int16_t gx, int16_t gy, float sub_ox, float sub_oy, bool priority, bool is_vehicle);` (`path_queue_enqueue` forwards `is_vehicle = false`)
  - `bool astar_los_clear_ex(const map_t* m, float x0, float y0, float x1, float y1, int ignore_bldg_a, int ignore_bldg_b);` (`astar_los_clear` forwards `-1, -1`)
  - `astar_result_t astar_find_path_ex(astar_ctx_t* ctx, const map_t* m, int sx, int sy, int gx, int gy, astar_mode_t mode, bool smooth, bool is_vehicle, astar_wp_t* out_wps, uint16_t max_out);` (`astar_find_path` forwards `is_vehicle = false`)

- [ ] **Step 1: Add failing tests to `tests/test_engine.c`**
  - `test_m3a_terrain_class_astar_and_cover`: verifies vehicle A\* routes around forest/trench while infantry crosses forest; trench gives `0.28×` direct vs `0.75×` indirect cover; road gives `1.20×` exposed dmg.
  - `test_m3a_forest_props_destruction_and_los`: verifies `> 2` standing forest trees block `astar_los_clear_ex`, destroying trees with `map_damage_prop` turns them into `PROP_STUMP`, opens LOS, and degrades cover from `0.48×` to `0.82×`.
  - `test_m3a_buildings_stages_collapse_and_passability`: verifies `BLDG_HOUSE/BUNKER/WAREHOUSE/CANTEEN/COTTAGE` block `map_is_passable` & LOS, progress `0→1→2→3` via `building_damage_stage`, and collapse flips footprint to passable `TERRAIN_RUBBLE` + `PROP_SCRAP` + `generation++`.
  - `test_m3a_temperature_freeze_mud_and_river`: verifies `-3 °C` equilibrates `freeze_level` around `0.42` (mud frozen `0.92×`, river still impassable), `-12 °C` reaches `>= 0.70` (river becomes passable & A\* crosses directly), `map_break_ice` cracks water tile back to impassable + `generation++`.
- [ ] **Step 2: Run `make test` and observe RED**
  - Expected: compile/assertion failure before implementation.
- [ ] **Step 3: Implement `src/map.h/.c` and `src/astar.h/.c`**
  - Include rich Vinohrady urban center + roadside birch/linden alleys + muddy suburban outskirts + trenches + mixed forests + pre-scarred Stalingrad shells/scrap in `map_generate_demo` while keeping all 3 bridges, both depots, and spawn lanes passable.
- [ ] **Step 4: Run `make test` and verify GREEN**
  - Expected: `36 run, 0 failed` under ASan+UBSan, 0 warnings.
- [ ] **Step 5: Commit**
  - `git add src/map.h src/map.c src/astar.h src/astar.c tests/test_engine.c && git commit -m "feat: add forests, trenches, freezing physics, destructible props/buildings, and class-aware A*"`

---

### Task 2: 7 Ground Unit Types, Realistic Combat, Garrisoning, Smart Building Damage, Weather/Temp & Medic/Canteen Loops (`units.h/.c`)

**Files:**
- Modify: `src/units.h`, `src/units.c`
- Modify: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`map.h`, `astar.h`).
- Produces in `src/units.h`:
  - `unit_kind_t`: `UNIT_SOLDIER=0`, `UNIT_TANK=1`, `UNIT_SUPPLY=2`, `UNIT_MG=3`, `UNIT_SNIPER=4`, `UNIT_ARTILLERY=5`, `UNIT_MEDIC=6`, `UNIT_KIND_COUNT=7`
  - `bool unit_is_vehicle(unit_kind_t k);`
  - `float unit_min_attack_range(unit_kind_t k);`
  - `float unit_heal_aura_range(unit_kind_t k);`
  - `typedef enum { WEATHER_CLEAR=0, WEATHER_RAIN=1, WEATHER_FOG=2, WEATHER_STORM=3, WEATHER_COUNT=4 } weather_kind_t;`
  - `weather_state_t`: `uint8_t kind; bool auto_weather; bool auto_temp; uint8_t manual_temp_step; float weather_timer; float temp_timer; float lightning_flash; float lightning_cd;`
  - `PARTICLE_DEBRIS=3`, `PARTICLE_HEAL=4`; `AUDIO_EVT_COLLAPSE=4`, `AUDIO_EVT_WEATHER=5`; `tracer.kind` `0=rifle, 1=cannon, 2=mg, 3=sniper, 4=artillery`
  - Added to `unit_t`: `int8_t garrison_bldg, enter_bldg, target_bldg; float heal_fx_timer;`
  - Added to `unit_world_t`: `weather_state_t weather;`
  - Updated signature: `void units_tick(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, float dt);` (mutable `map_t*` for building/prop damage, ice cracking, and freeze progression!)
  - New commands:
    - `void units_order_building_interact(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q, int bldg_id);` (mixed-selection safe: infantry enter friendly/empty building while vehicles move beside; hostile/vehicle-only targets `target_bldg`)
    - `void units_eject_garrison_selected(unit_world_t* w, map_t* m);` (`[K]`)
    - `void units_cycle_weather(unit_world_t* w);` (`[O]`)
    - `void units_cycle_temperature(unit_world_t* w, map_t* m);` (`[Z]`: `+12 -> -3 -> -12 -> AUTO`)
    - `const char* units_weather_name(const unit_world_t* w, const map_t* m);` (returns `CLR`, `RAIN`, `SNOW`, `FOG`, `STRM`, `BLIZ`)

- [ ] **Step 1: Add failing tests to `tests/test_engine.c` (and adapt the 2 bunker-garrison lines in existing tests)**
  - `test_m3a_new_unit_classes_and_ballistics`: verifies `MG` suppression & move penalty, `SNIPER` forest `0.90×` speed & anti-infantry vs `0.15×` tank bounce, `ARTILLERY` indirect firing over rock/building with `min_range 4.0` & `max_range 14.5`, `MEDIC` healing HP/suppression & auto-moving to wounded ally.
  - `test_m3a_garrison_capture_collapse_and_mixed_rmb`: verifies infantry enters neutral/empty enemy bunker & captures `faction`, mixed infantry+tank RMB on neutral house does NOT order tank to shoot house, `+1.5` garrison range bonus, `apply_building_hit` structural+covered damage, `CANTEEN` `5.5`-tile morale/warmth aura disabled in `SHELL`, and collapse (`70% hp_max` damage, survivors ejected to `TERRAIN_RUBBLE`, `[K]` eject).
  - `test_m3a_weather_cold_thaw_and_prop_crush`: verifies weather direct-range reduction (excluding `ARTILLERY`), `-12 °C` cold drain mitigated inside building / near canteen, tank crushing standing forest tree into `PROP_STUMP`, artillery cracking frozen river ice, and thaw (`+12 °C`) safely ejecting units off river onto passable shore.
- [ ] **Step 2: Run `make test` and observe RED**
- [ ] **Step 3: Implement `src/units.h/.c`**
  - Update `units_spawn_demo_army` with 7-unit combined arms, east bunker/Vinohrady initial garrisons, and `post_x/y` on adjacent passable tiles.
- [ ] **Step 4: Run `make test && make bench` and verify GREEN**
  - Expected: `39 run, 0 failed` under ASan+UBSan, `500` units `< 3.0 ms/tick`, `1000` units `< 8.5 ms/tick`.
- [ ] **Step 5: Commit**
  - `git add src/units.h src/units.c tests/test_engine.c && git commit -m "feat: add 7 unit classes, garrisoning, smart building damage, medics, canteens, and weather/freeze simulation"`

---

### Task 3: Somber Procedural Atlas — Vinohrady Houses (3 Variants × 3 Stages), Cottages, Bunkers, Canteen, Warehouses, Mixed Trees/Stumps, Scrap & 4 New Units (`atlas.h/.c`)

**Files:**
- Modify: `src/atlas.h`, `src/atlas.c`
- Modify: `tests/test_engine.c` (extend `test_atlas_integrity`)

**Interfaces:**
- Produces new `sprite_id_t` enums packed in `y = 176..350`:
  - Terrains: `SPR_TILE_FOREST_FLOOR`, `SPR_TILE_RUBBLE`, `SPR_TILE_TRENCH`, `SPR_TILE_ICE`
  - Props: `SPR_TREE_BIRCH`, `SPR_TREE_PINE`, `SPR_TREE_OAK`, `SPR_TREE_LINDEN`, `SPR_TREE_STUMP`, `SPR_PROP_FENCE`, `SPR_PROP_WALL`, `SPR_PROP_WALL_RUINED`, `SPR_PROP_SCRAP0`, `SPR_PROP_SCRAP1`
  - Units: `SPR_MG_WALK0/1/CRAWL_BASE` (+24), `SPR_SNIPER_WALK0/1/CRAWL_BASE` (+24), `SPR_MEDIC_WALK0/1/CRAWL_BASE` (+24), `SPR_ARTY_BASE` (+16), `SPR_WRECK_ARTY`
  - Icons: `SPR_ICON_HEAL`, `SPR_ICON_GARRISON`, `SPR_ICON_COLD`
  - Buildings (3 stages each: `OK`, `DMG`, `SHELL`): `SPR_BLDG_HOUSE0..2_OK/DMG/SHELL`, `SPR_BLDG_COTTAGE_OK/DMG/SHELL`, `SPR_BLDG_BUNKER_OK/DMG/SHELL`, `SPR_BLDG_CANTEEN_OK/DMG/SHELL`, `SPR_BLDG_WAREHOUSE_OK/DMG/SHELL`

- [ ] **Step 1: Extend `test_atlas_integrity` in `tests/test_engine.c` for all new sprite IDs & non-overlap; run `make test` (RED)**
- [ ] **Step 2: Implement somber palette refresh and all new crisp procedural sprites in `src/atlas.h` & `src/atlas.c`**
  - Pay special care to the 3 detailed Vinohrady apartment facades (`32×34`, cornices, multi-story dark recessed windows, mansard roofs & chimneys, plus gutted Stalingrad jagged brick `SHELL` variants!) and distinct white-barked `SPR_TREE_BIRCH`.
- [ ] **Step 3: Run `make test` (GREEN, 0 overlap, 0 UBSan)**
- [ ] **Step 4: Commit**
  - `git add src/atlas.h src/atlas.c tests/test_engine.c && git commit -m "feat: add somber palette, Vinohrady 3-stage buildings, mixed trees/scrap, and MG/Sniper/Medic/Artillery sprites"`

---

### Task 4: Renderer — Depth-Sorted Buildings & Mixed Trees/Scrap, Parabolic Artillery Arcs, Somber Frost/Weather Overlays & HUD (`render.h/.c`)

**Files:**
- Modify: `src/render.h`, `src/render.c`

**Interfaces:**
- Consumes: Tasks 1–3 (`map.h`, `units.h`, `atlas.h`).
- Produces: `RENDER_MAX_INSTANCES 65536`, `RENDER_MAX_SORT 32768`, `render_sort_item_t.kind` (`0=unit, 1=rock, 2=particle, 3=building, 4=prop`), `render_view_t.brush_mode` (`0=select, 1=rock, 2=road, 3=mud, 4=forest, 5=trench`).

- [ ] **Step 1: Update `src/render.h` and `src/render.c`**
  - Somber overcast clear color (`#16191d`), frost/winter tinting proportional to `m->freeze_level`, `TERRAIN_WATER` switching to `SPR_TILE_ICE` (unless `ice_broken[c]`).
  - Depth-sorted `building_t` (selecting `OK`/`DMG`/`SHELL` by `building_damage_stage`, micro HP bar on damaged buildings, crisp faction garrison count pill, warm amber glow for intact/damaged `BLDG_CANTEEN`) and `prop_kind[]` (birches/pines/oaks/lindens/stumps/walls/scrap).
  - Living units: skip rendering infantry sprites while `u->garrison_bldg >= 0`; draw all 7 unit sprites + `SPR_ICON_HEAL`/`SPR_ICON_COLD`; draw colored range ellipses for all 7 classes (`ARTILLERY` outer `14.5` + inner `4.0`, `MEDIC` `2.5` green-white, `CANTEEN` `5.5` warm amber when hovered/selected).
  - Parabolic multi-segment `tracer.kind == 4` artillery arcs + bright impact rings + screen-space weather overlays (slanted rain, drifting white snow when `temp <= 0`, cool fog haze, storm darkening + lightning flash, subtle somber vignette).
  - Update Semplice Regular 8px HUD with temperature (`+10C`/`-12C`), weather (`CLR/RAIN/SNOW/FOG/STRM/BLIZ`), frozen river/mud indicator, and new key legend (`[O]WTH [Z]TMP [K]EJECT [L]FOR [N]TRN`).
- [ ] **Step 2: Compile-check `src/render.c` under both `SOKOL_GLES3` and `SOKOL_GLCORE` with `-Wall -Wextra`**
  - Expected: 0 warnings, 0 errors.
- [ ] **Step 3: Commit**
  - `git add src/render.h src/render.c && git commit -m "feat: render Vinohrady 3-stage buildings, mixed trees/scrap, parabolic artillery, frost/weather overlays, and HUD"`

---

### Task 5: Auto-Start SuperCollider ("Sound On") & Extended SynthDefs (`osc_audio.h/.c`, `audio/iso_sokol_audio.scd`)

**Files:**
- Modify: `src/osc_audio.h`, `src/osc_audio.c`
- Modify: `audio/iso_sokol_audio.scd`
- Modify: `tests/test_engine.c`

**Interfaces:**
- Consumes: `units.h` (`AUDIO_EVT_COLLAPSE`, `AUDIO_EVT_WEATHER`, `/iso/fire` kinds `0..4`).
- Produces in `src/osc_audio.h`:
  - `osc_audio_t.sc_pid` (`int`, `-1` when not owned), `last_collapse_t`, `last_weather_sent_kind`
  - `bool osc_audio_launch_sc(osc_audio_t* a, const char* script_path);`
  - `void osc_audio_send_weather(osc_audio_t* a, int weather_kind, float intensity, int thunder_flag);`

- [ ] **Step 1: Add failing `test_m3a_osc_new_events_and_no_test_spawn` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies `/iso/collapse` & `/iso/weather` packet framing, independent rate-limiting for collapse & all 5 fire weapon kinds (`0..4`), and confirms `osc_audio_init` + `osc_audio_set_enabled` keep `sc_pid == -1` (never auto-spawn during tests).
- [ ] **Step 2: Implement `src/osc_audio.h/.c` and extend `audio/iso_sokol_audio.scd`**
  - `osc_audio_launch_sc`: probes `bind(127.0.0.1:port)` (`EADDRINUSE` → external SC running, return `true` without spawning); locates `audio/iso_sokol_audio.scd` (CWD or `/proc/self/exe` relative); `fork()` + `setpgid(0, 0)` + `PIPEWIRE_LATENCY=1024/48000` + `QT_QPA_PLATFORM=offscreen` + `/tmp/iso_sokol_sc.log` + `execvp("pw-jack", ...)` (fallback `sclang`).
  - `osc_audio_shutdown`: sends `/iso/weather [0, 0.0, 0]`, then kills `-sc_pid` cleanly (`SIGTERM` → up to 250ms `waitpid(WNOHANG)` → `SIGKILL`).
  - `audio/iso_sokol_audio.scd`: adds `\iso_mg`, `\iso_sniper`, `\iso_arty`, `\iso_collapse`, continuous somber wind/rain/snow/storm `\iso_weather` bed (soft brooding wind even at `CLEAR`), and `\iso_thunder`.
- [ ] **Step 3: Run `make test` (GREEN) and syntax-check `audio/iso_sokol_audio.scd` via `sclang`**
  - Expected: `40 run, 0 failed`, `SC_SYNTAX_OK`.
- [ ] **Step 4: Commit**
  - `git add src/osc_audio.h src/osc_audio.c audio/iso_sokol_audio.scd tests/test_engine.c && git commit -m "feat: add auto-start SuperCollider launcher and M3A weapon, collapse, and somber weather synths"`

---

### Task 6: App Integration (`main.c`), Garrison/Building UX, Dual-Backend Build & Live + Visual Verification

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Tasks 1–5 (`map.h`, `units.h`, `render.h`, `osc_audio.h`).

- [ ] **Step 1: Update `src/main.c`**
  - Wire `osc_audio_launch_sc(&g_app->audio, "audio/iso_sokol_audio.scd")` on startup (when `!cli_no_audio && smoke_frames <= 0`) and on `[U]` unmute, plus `atexit` cleanup safety hook.
  - Wire `LMB` click on friendly-occupied building to select its garrison; `RMB` click on intact building calls `units_order_building_interact()` with mixed-selection safety; `[K]` calls `units_eject_garrison_selected()`.
  - Wire `[O]` weather cycle, `[Z]` temperature cycle, `[L]` forest brush, `[N]` trench brush, and CLI `--smoke-freeze` (starts at `-12 °C` Blizzard for automated winter/frozen-river verification).
  - Update `units_tick(&g_app->world, &g_app->map, ...)` call for mutable `map_t*` and sync continuous weather audio updates.
- [ ] **Step 2: Full verification**
  - `make test && make bench`
  - `make BACKEND=glcore clean && make BACKEND=glcore && make clean && make`
  - Live GLES 3.0 smoke on `t520` (`DISPLAY=:0 vblank_mode=0 ./iso-sokol --smoke-frames=120 --smoke-march`)
  - Xvfb visual screenshots:
    1. Somber Vinohrady urban/trench battle (`--smoke-frames=360 --smoke-march`) — visually inspect via `read_file` for Vinohrady facades, birches/alleys, trenches, bunkers, artillery arcs, damaged/shell buildings, medics, canteen.
    2. Frozen winter blizzard (`--smoke-frames=240 --smoke-march --smoke-freeze`) — visually inspect via `read_file` for frozen river, frosted palette, snow/blizzard streaks, `-12C BLIZ` HUD.
  - Live SuperCollider auto-launch + clean shutdown test (brief 3s launch without `--no-audio` → confirm `sclang` starts and `pgrep -f iso_sokol_audio` is EMPTY after exit!).
- [ ] **Step 3: Commit**
  - `git add src/main.c && git commit -m "feat: wire M3A building garrison/attack UX, weather/temp controls, and auto-start SuperCollider"`
