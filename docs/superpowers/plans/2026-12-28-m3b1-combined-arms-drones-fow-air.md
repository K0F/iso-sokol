# Milestone 3B-1 — Combined-Arms Specialists, Armor Tiers, Recon Drones, Fog of War & Close Air Support Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans (preserving user's Native execution choice) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add 7 new unit classes (Grenadier, Scout, Bazooka AT, Light Tank, Heavy Tank, Heavy Artillery, flying Recon Drone), 3-state per-faction Fog of War (`[I]`) with honest Enemy POV AI, and callable Close Air Support bombing runs (`[J]`) with procedural sprites and SuperCollider audio.

**Architecture:** Extend `unit_kind_t` (`7..13`), weapon kinds (`0..9`), `fog[2][MAP_MAX_CELLS]`, and `airstrike_t[8]` directly inside zero-allocation `unit_world_t`. Pack all new unit, wreck, drone, and aircraft sprites into free rows `y = 500..620` of the existing `512×1024` atlas. Wire 3-state FOW visual shading, elevated air layer rendering, `[I]`/`[J]` hotkeys, and 6 new SuperCollider SynthDefs.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), GNU Make, Sokol (`SOKOL_GLES3` default / `SOKOL_GLCORE` optional), ASan+UBSan tests, SuperCollider OSC.

**Spec:** [2026-12-28-m3b1-combined-arms-drones-fow-air-design.md](file:///home/kof/src/iso-sokol/docs/superpowers/specs/2026-12-28-m3b1-combined-arms-drones-fow-air-design.md)

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), zero external C libraries, zero per-tick/per-frame `malloc`/`free`, 0-warning builds on both `BACKEND=gles3` and `BACKEND=glcore`.
- All 53 existing M1–M3A++ tests MUST continue passing untouched.
- `512×1024` atlas MUST have zero overlapping sprite rects (`test_atlas_integrity`).
- Strict Layer 0 (terrain+cliffs) -> Layer 1 (craters+decals+flat props) -> Layer 2 (standing entities) -> Layer 3 (high-altitude air/drones/aircraft) separation preserved.
- SuperCollider `.scd` must NEVER use `==` on UGens (`OutputProxy`); always use `Select.kr(...)`.

## Review Focus

1. **Flying `UNIT_DRONE` physics & safety:** Drones ignore water, rocks, cliffs, buildings, garrison entry, obstacle pushout, prop crushing, and ground separation — moving straight to goal coordinates and staying within `[0.5, w-0.5] × [0.5, h-0.5]`, while still targetable by enemy rifle/MG/sniper fire. *(Pinned in Task 1: `test_m3b1_combined_arms_and_recon_drone`)*
2. **Armor deflection & AT prioritization:** Small arms bounce off `UNIT_HEAVY_TANK` (`0.05×`), `UNIT_TANK` (`0.15×`), and partially off `UNIT_LIGHT_TANK` (`0.40×`), while `UNIT_AT` prioritizes hostile armor/bunkers over infantry and punches through heavy armor cleanly. *(Pinned in Task 1: `test_m3b1_combined_arms_and_recon_drone`)*
3. **3-state Fog of War honesty & zero test regressions:** `units_init` keeps `fog_enabled = false` (53 existing tests untouched), while `fog_enabled = true` strictly hides non-visible enemies from combat auto-acquisition, gates enemy AI counter-attacks strictly to `fog[1]` last-known contacts, and allows `UNIT_DRONE` / `UNIT_SCOUT` spotting to unlock long-range `SNIPER`/`ARTILLERY`/`HEAVY_ARTY` fire. *(Pinned in Task 2: `test_m3b1_fog_of_war_pov_ai_and_airstrikes`)*
4. **Close Air Support cooldown, FOW gating, 4-bomb stick & cleanup:** `units_call_airstrike` rejects calls during cooldown or onto `UNEXPLORED` tiles when `fog_enabled == true`, spawns warning flare before flyover, drops exactly 4 bombs along the flight vector carving craters/breaking ice/damaging enemies and non-friendly buildings, and cleanly deactivates after leaving map bounds. *(Pinned in Task 2: `test_m3b1_fog_of_war_pov_ai_and_airstrikes`)*
5. **Atlas bounds (`y <= 620 < 1024`), 10-weapon OSC throttle bounds & SC boot:** All 7 new unit sprite sets, 4 wrecks, and aircraft sprites pack without overlap inside `512×1024`, `last_fire_t[10]` never overflows for `wkind = 0..9`, and `audio/iso_sokol_audio.scd` boots cleanly in `sclang` with 0 errors. *(Pinned in Task 3: `test_atlas_integrity` + `test_m3b1_audio_weapons_and_air` + live `sclang` check)*

---

### Task 1: 7 New Combined-Arms Unit Classes, Armor Deflection, Spotting & Flying Recon Drone (`units.h/.c`)

**Files:**
- Modify: `src/units.h`, `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Produces in `src/units.h`:
  - `unit_kind_t` extended: `UNIT_GRENADIER = 7`, `UNIT_SCOUT = 8`, `UNIT_AT = 9`, `UNIT_LIGHT_TANK = 10`, `UNIT_HEAVY_TANK = 11`, `UNIT_HEAVY_ARTY = 12`, `UNIT_DRONE = 13`, `UNIT_KIND_COUNT = 14`
  - `bool unit_is_air(unit_kind_t k);`
  - `bool unit_is_armored(unit_kind_t k);`
  - `float unit_vision_range(unit_kind_t k);`

- [ ] **Step 1: Add failing test `test_m3b1_combined_arms_and_recon_drone` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies all 7 new class stats/names/classification (`unit_is_vehicle`, `unit_is_air`, `unit_is_armored`, `unit_vision_range`); verifies `UNIT_GRENADIER` parabolic grenade flushes dug-in trench infantry (`>= 0.85×` cover bypass) and splashes nearby units; verifies `UNIT_AT` prioritizes hostile `UNIT_HEAVY_TANK` over closer rifleman and punches heavy armor (`>= 90` dmg) whereas rifleman bounces (`<= 3` dmg); verifies `UNIT_LIGHT_TANK` speed > `UNIT_TANK` > `UNIT_HEAVY_TANK`; verifies `UNIT_HEAVY_ARTY` indirect `19.0` range and `r = 4.2` siege blast; verifies `UNIT_DRONE` flies directly across impassable water + `h=3` cliff walls without A* blocking; verifies `UNIT_SCOUT` / `UNIT_DRONE` spotting boosts friendly `UNIT_SNIPER` range (`+1.5`) and precision (`+12%`).
- [ ] **Step 2: Implement all 7 unit classes, armor deflection matrix, AT target prioritization, grenadier trench-flushing arc, backblast FX, scout/drone spotting bonus, direct air flight, and updated `pick_army_kind` in `src/units.h/.c`**
- [ ] **Step 3: Run `make test` (GREEN)**
  - Expected: `54 run, 0 failed` under ASan+UBSan, 0 warnings.
- [ ] **Step 4: Commit**
  - `git add src/units.h src/units.c tests/test_engine.c && git commit -m "feat: add grenadier, scout, bazooka AT, light/heavy tanks, heavy artillery, and flying recon drone"`

---

### Task 2: 3-State Fog of War, Honest Enemy POV AI & Close Air Support (`units.h/.c`)

**Files:**
- Modify: `src/units.h`, `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`unit_is_air`, `unit_vision_range`, `UNIT_DRONE`, `UNIT_SCOUT`).
- Produces in `src/units.h`:
  - `FOG_UNEXPLORED = 0`, `FOG_EXPLORED = 1`, `FOG_VISIBLE = 2`
  - `MAX_AIRSTRIKES = 8`, `airstrike_t`, `AUDIO_EVT_AIR = 9`
  - `unit_world_t` fields: `fog[2][MAP_MAX_CELLS]`, `fog_enabled`, `fog_timer`, `airstrikes[MAX_AIRSTRIKES]`, `air_cd[2]`, `ai_has_contact`, `ai_contact_x`, `ai_contact_y`
  - `void units_update_fog(unit_world_t* w, const map_t* m);`
  - `uint8_t units_tile_fog(const unit_world_t* w, uint8_t faction, int tx, int ty);`
  - `bool units_call_airstrike(unit_world_t* w, const map_t* m, uint8_t faction, float tx, float ty);`

- [ ] **Step 1: Add failing test `test_m3b1_fog_of_war_pov_ai_and_airstrikes` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies 3-state FOW transitions (`0 -> 2 -> 1` when unit moves away); verifies `UNIT_DRONE` sees across `h=2` ridges while ground soldier is blocked; verifies `fog_enabled = true` stops `UNIT_ARTILLERY` from firing on unseen enemy until friendly `UNIT_DRONE` spots them; verifies honest Enemy POV AI does NOT attack unseen blue units behind fog, and attacks once a red `UNIT_DRONE` / `UNIT_SCOUT` spots them; verifies `units_call_airstrike` rejects `UNEXPLORED` target under FOW, succeeds on explored/visible tile, enforces cooldown, drops 4 bombs damaging enemies/buildings and carving craters, emits `AUDIO_EVT_AIR`, and cleanly deactivates after flyover.
- [ ] **Step 2: Implement 10 Hz `units_update_fog`, FOW combat gating, honest `fog[1]` Enemy POV AI + red recon probes, and `airstrike_t` CAS bombing runs in `src/units.h/.c`**
- [ ] **Step 3: Run `make test && make bench` (GREEN)**
  - Expected: `55 run, 0 failed`, 0 warnings, zero leaks.
- [ ] **Step 4: Commit**
  - `git add src/units.h src/units.c tests/test_engine.c && git commit -m "feat: add 3-state fog of war, honest enemy POV AI, and close air support bombing runs"`

---

### Task 3: Procedural Sprites (`y = 500..620` in `512×1024` Atlas) & Full SuperCollider Audio (`atlas.h/.c`, `osc_audio.h/.c`, `iso_sokol_audio.scd`)

**Files:**
- Modify: `src/atlas.h`, `src/atlas.c`, `src/osc_audio.h`, `src/osc_audio.c`, `audio/iso_sokol_audio.scd`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1–2 (`UNIT_GRENADIER..UNIT_DRONE`, `AUDIO_EVT_AIR`, weapon kinds `0..9`).
- Produces in `src/atlas.h`:
  - `SPR_GREN_WALK0/1/CRAWL_BASE`, `SPR_SCOUT_WALK0/1/CRAWL_BASE`, `SPR_AT_WALK0/1/CRAWL_BASE`
  - `SPR_DRONE0`, `SPR_DRONE1`, `SPR_WRECK_DRONE`
  - `SPR_LTANK_BASE` (16-dir) + `SPR_WRECK_LTANK`, `SPR_HTANK_BASE` (16-dir) + `SPR_WRECK_HTANK`, `SPR_HARTY_BASE` (16-dir) + `SPR_WRECK_HARTY`
  - `SPR_AIRCRAFT_E`, `SPR_AIRCRAFT_W`, `SPR_SHADOW_AIRCRAFT`, `SPR_AIR_MARKER`

- [ ] **Step 1: Extend `test_atlas_integrity` and add `test_m3b1_audio_weapons_and_air` in `tests/test_engine.c`; run `make test` (RED)**
- [ ] **Step 2: Implement all new procedural unit/wreck/drone/aircraft sprites in `src/atlas.h/.c`, expand `osc_audio.h/.c` for 10 weapon kinds + `/iso/air`, and add 6 new UGen-safe SynthDefs in `audio/iso_sokol_audio.scd`**
- [ ] **Step 3: Run `make test` (GREEN, `56 run, 0 failed`, 0 overlap) and verify `sclang` live boot with 0 errors**
- [ ] **Step 4: Commit**
  - `git add src/atlas.h src/atlas.c src/osc_audio.h src/osc_audio.c audio/iso_sokol_audio.scd tests/test_engine.c && git commit -m "feat: add procedural sprites and SuperCollider synths for 7 new classes, drones, and CAS aircraft"`

---

### Task 4: Fog of War & Air Layer Renderer, `[I]`/`[J]` Hotkeys, Dual-Backend Build & Visual Verification (`render.h/.c`, `main.c`)

**Files:**
- Modify: `src/render.h`, `src/render.c`, `src/main.c`

**Interfaces:**
- Consumes: Task 1–3 (`fog[]`, `units_tile_fog`, `airstrikes[]`, `units_call_airstrike`, new `SPR_*` IDs).

- [ ] **Step 1: Wire 3-state FOW shading & enemy culling, elevated `UNIT_DRONE` + `airstrike_t` aircraft/shadow/flare rendering, new rocket/grenade/heavy tracers, and 14-class HUD into `src/render.h/.c`**
- [ ] **Step 2: Wire `[I]` FOW toggle, `[J]` Air Support call-in at mouse cursor, and drone/heavy-tank picking into `src/main.c`**
- [ ] **Step 3: Full verification**
  - `make test && make bench` (`56 run, 0 failed`)
  - `make BACKEND=glcore clean && make BACKEND=glcore && make clean && make` (0 warnings both backends)
  - Live GLES 3.0 smoke (`DISPLAY=:0 vblank_mode=0 ./iso-sokol --smoke-frames=120 --smoke-march --no-audio`)
  - Capture and visually inspect via `read_file` two Xvfb screenshots (`m3b1_fow_combined_arms.png` and `m3b1_airstrike_revealed.png`) verifying Fog of War shading, light/heavy tanks, heavy artillery, flying drones, and aircraft bombing runs.
- [ ] **Step 4: Commit**
  - `git add src/render.h src/render.c src/main.c && git commit -m "feat: render 3-state fog of war, flying drones, CAS aircraft, and wire [I]/[J] controls"`
