# Milestone 3A+ — Terrain Elevation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans (preserving user's Native execution choice) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add stepped 0..3 dimetric terrain elevation with visible shaded cliff/embankment walls, recessed riverbed, unified hill-occluding depth sort, 3D cursor raycasting, and tactical A\*/LOS/combat high-ground effects.

**Architecture:** `uint8_t height[MAP_MAX_CELLS]` lives in `map_t` (zero heap allocations, defaults to `0` so all 44 existing flat-map tests stay untouched). `iso_world_to_screen_h` shifts screen Y by `-h * ISO_ELEV_STEP` (`6 px`), `astar.c` enforces `|dh| <= 1` traversability and 3D ridge LOS blocking, `units.c` applies slope speed and direct-fire high-ground range/damage modifiers, `atlas.c` packs 4 shaded cliff sprites into `y = 330..348`, and `render.c` unifies tiles, walls, decals, props, buildings, and units into a single tile-bucketed painter's sort pass (`depth = tx + ty + layer_offset`).

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), GNU Make, Sokol (`SOKOL_GLES3` default / `SOKOL_GLCORE` optional), ASan+UBSan tests.

**Spec:** [2026-12-28-m3ap-terrain-elevation-design.md](file:///home/kof/src/iso-sokol/docs/superpowers/specs/2026-12-28-m3ap-terrain-elevation-design.md)

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), zero external C libraries, zero per-tick/per-frame `malloc`/`free`, 0-warning builds on both `BACKEND=gles3` and `BACKEND=glcore`.
- All 44 existing M1/M2/M3A tests MUST continue passing untouched (`map_init` initializes `height[] = 0`).
- `ASTAR_MIN_TERRAIN_COST` stays `75u` (admissible heuristic for all elevations and classes).
- `512×512` atlas MUST have zero overlapping rects (`test_atlas_integrity`).
- Performance floor: `BENCH SIM 500 units < 3.0 ms/tick`, `BENCH SIM 1000 units < 8.5 ms/tick`.

## Review Focus

1. **Cliff blocking & diagonal anti-corner-climb:** A steep `|dh| >= 2` cliff blocks both orthogonal and diagonal A\* transitions and `astar_segment_clear` smoothing never cuts a straight path across a cliff drop. *(Pinned in Task 1: `test_m3ap_elevation_astar_cliffs_and_los`)*
2. **Frozen river bank traversability (`h=0` river ↔ `h=1` bank):** Sculpting the recessed riverbed (`h=0`) on `map_generate_demo` MUST leave `|dh| <= 1` along riverbanks and bridge approaches so winter `-12 °C` frozen river crossings remain 100% passable. *(Pinned in Task 1: `test_m3ap_demo_height_invariants_and_raycast`)*
3. **3D ridge LOS vs indirect artillery:** A `h = 2` ridge between two `h = 0` units blocks direct `astar_los_clear_ex` (soldiers/tanks cannot shoot through hills), while `UNIT_ARTILLERY` fires over the ridge uninterrupted. *(Pinned in Task 1 & 2: `test_m3ap_elevation_astar_cliffs_and_los`, `test_m3ap_high_ground_combat_and_slopes`)*
4. **High-ground direct-fire range & lethality symmetry:** Shooting downhill (`dh > 0`) extends direct-fire range (`+1.0/level`, clamped `[-1.5, +2.5]`) and boosts damage/suppression (`+15%/level`), while shooting uphill (`dh < 0`) reduces both; flat maps (`dh == 0`) remain unchanged. *(Pinned in Task 2: `test_m3ap_high_ground_combat_and_slopes`)*
5. **Elevated cursor raycast & hill occlusion:** Clicking on an elevated hilltop (`h = 2` or `h = 3`) resolves to the visual elevated tile via `map_screen_to_world_h`, and elevated foreground hills properly occlude rear units without hiding decals/units on hilltops. *(Pinned in Task 1 & 4: `test_m3ap_demo_height_invariants_and_raycast` + Xvfb visual inspection)*

---

### Task 1: Elevation Grid, Raycast, Sculpted Demo Map & Cliff/3D-LOS A\* (`iso.h`, `map.h/.c`, `astar.c`)

**Files:**
- Modify: `src/iso.h`, `src/map.h`, `src/map.c`, `src/astar.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Produces in `src/iso.h`:
  - `#define ISO_ELEV_STEP 6.0f`
  - `static inline iso_vec2_t iso_world_to_screen_h(float wx, float wy, float h)`
- Produces in `src/map.h`:
  - `#define MAP_MAX_HEIGHT 3u`
  - `uint8_t height[MAP_MAX_CELLS]` inside `map_t`
  - `uint8_t map_get_height(const map_t* m, int tx, int ty);`
  - `void map_set_height(map_t* m, int tx, int ty, uint8_t h);`
  - `float map_get_height_at(const map_t* m, float wx, float wy);`
  - `bool map_step_traversable(const map_t* m, int sx, int sy, int nx, int ny);`
  - `bool map_screen_to_world_h(const map_t* m, float ix, float iy, iso_vec2_t* out_world);`

- [ ] **Step 1: Add failing tests `test_m3ap_elevation_astar_cliffs_and_los` and `test_m3ap_demo_height_invariants_and_raycast` to `tests/test_engine.c`; run `make test` (RED)**
  - `test_m3ap_elevation_astar_cliffs_and_los`: builds a `h=2` wall across `x=10` with a `h=1` ramp only at `y=14`, verifies A\* routes around the `|dh|==2` cliff through the ramp (no diagonal cliff climbing), uphill cost exceeds flat cost (more for vehicles), and `astar_los_clear_ex` is blocked by the `h=2` ridge between two `h=0` points yet clear from the ridge crest (`h=2`) down to `h=0`.
  - `test_m3ap_demo_height_invariants_and_raycast`: generates `128×128` demo map, verifies non-trivial height distribution (`h=0` river, `h=1` banks/bridges, `h=2` Vinohrady hills, `h=3` ridges), verifies every 2×2 building footprint is flat, verifies frozen river (`-12 °C`) allows direct bank-to-river-to-bank A\* crossing (`|dh| <= 1`), and verifies `map_screen_to_world_h` round-trips `iso_world_to_screen_h(tx + 0.5f, ty + 0.5f, h)` for `h = 0, 1, 2, 3`.
- [ ] **Step 2: Implement elevation API, demo topography sculpting, cliff-aware A\*, and 3D ridge LOS in `src/iso.h`, `src/map.h/.c`, `src/astar.c`**
  - `map_add_building` flattens its `w × h` footprint to the anchor tile's height; `map_set_height` keeps `TERRAIN_WATER` at `0` and flattens entire building footprint if called on a building tile.
  - `map_generate_demo` sculpts river channel `h=0`, banks/bridges/suburbs `h=1`, Vinohrady urban terrace & woodland slopes `h=2`, and commanding flank hills `h=3` (smoothing any unintended `|dh| >= 2` steps along roads/bridges/depots/riverbanks).
- [ ] **Step 3: Run `make test` (GREEN)**
  - Expected: `46 run, 0 failed` under ASan+UBSan, 0 warnings.
- [ ] **Step 4: Commit**
  - `git add src/iso.h src/map.h src/map.c src/astar.c tests/test_engine.c && git commit -m "feat: add stepped terrain elevation grid, 3D raycast, cliff-aware A*, and ridge LOS"`

---

### Task 2: High-Ground Combat Advantage & Slope Movement Physics (`units.c`)

**Files:**
- Modify: `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`map_get_height`, `map_step_traversable`, `astar_los_clear_ex`).

- [ ] **Step 1: Add failing test `test_m3ap_high_ground_combat_and_slopes` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies: (a) soldier on `h=2` shoots enemy on `h=0` at `d = 7.0` (beyond flat `5.5` rifle range thanks to `+2.0` high-ground bonus) while enemy on `h=0` cannot return fire at `7.0`; (b) downhill hit deals strictly more damage & suppression than uphill hit at equal range (`+15%/level` vs `-15%/level`); (c) two `h=0` riflemen separated by a `h=2` ridge cannot shoot each other, while `UNIT_ARTILLERY` fires over the ridge; (d) tank climbing a `0→1→2` ramp covers less distance than on flat `0→0→0` grass.
- [ ] **Step 2: Implement slope speed modifiers and high-ground range/damage/suppression rules in `src/units.c`**
  - Direct-fire acquisition expands scan to `eff_range + 2.5f` and checks exact per-target range `eff_range + clamp((float)dh, -1.5f, +2.5f)` (minimum `1.5f`).
  - Direct-fire damage & suppression scale by `1.0f + 0.15f * clamp(dh, -2, +2)`.
  - Movement step checks `dh = h_next - h_cur`: uphill `0.80×` inf / `0.68×` veh, downhill `1.08×`; push-out/separation respects `map_step_traversable` so units are never shoved off cliffs (`|dh| >= 2`).
- [ ] **Step 3: Run `make test` (GREEN) and `make bench`**
  - Expected: `47 run, 0 failed`, `500 units < 3.0 ms/tick`, `1000 units < 8.5 ms/tick`.
- [ ] **Step 4: Commit**
  - `git add src/units.c tests/test_engine.c && git commit -m "feat: add high-ground range/damage advantage and uphill/downhill movement physics"`

---

### Task 3: Shaded Cliff/Embankment Sprites & Unified Elevated Depth-Sorted Renderer (`atlas.h/.c`, `render.h/.c`)

**Files:**
- Modify: `src/atlas.h`, `src/atlas.c`, `src/render.h`, `src/render.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`ISO_ELEV_STEP`, `iso_world_to_screen_h`, `map_get_height`, `map_get_height_at`).
- Produces in `src/atlas.h`:
  - `SPR_CLIFF_EARTH_L`, `SPR_CLIFF_EARTH_R`, `SPR_CLIFF_STONE_L`, `SPR_CLIFF_STONE_R`
- Produces in `src/render.h`:
  - `render_view_t.brush_mode` extended (`6 = elev`)
  - `render_sort_item_t.kind` (`0=unit, 1=rock, 2=particle, 3=building, 4=prop, 5=tile, 6=decal`)

- [ ] **Step 1: Extend `test_atlas_integrity` in `tests/test_engine.c` for the 4 cliff sprites; run `make test` (RED)**
- [ ] **Step 2: Generate shaded `16×14` left/right earth & stone embankment cliff sprites in `src/atlas.h/.c` (`y = 330..348`)**
  - Left (SW) face catches cool overcast light; right (SE) face is deeply shaded for instant 3D legibility; top lip matches grass/stone contour edge.
- [ ] **Step 3: Update `src/render.h/.c` for elevated rendering & unified tile-bucket depth sort**
  - Increase `iso_visible_tile_bounds` pad from `3` to `6`.
  - Apply subtle elevation luminance grading (`h=0..3`) before frost tinting.
  - Bucket all visible tiles (`+0.00f`, emitting SE/SW cliff walls down to front neighbor heights + top tile), decals (`+0.15f`), flat props (`+0.25f`), and standing props/rocks/buildings/units+shadows/particles (`+0.35f..+0.85f`) in one sorted world batch.
  - Project all vector overlays (`world_to_vp_h`) using `map_get_height_at(m, wx, wy)` so range circles, paths, tracers, parabolic arcs, and grid hug hills cleanly.
  - Update HUD (`BRUSH:ELEV`, `Y:Elev` legend, selected unit `H:<n>`).
- [ ] **Step 4: Run `make test` (GREEN, 0 atlas overlap) and compile-check `src/render.c` on both `SOKOL_GLES3` and `SOKOL_GLCORE` (`-Wall -Wextra`, 0 warnings)**
- [ ] **Step 5: Commit**
  - `git add src/atlas.h src/atlas.c src/render.h src/render.c tests/test_engine.c && git commit -m "feat: render stepped cliff walls, elevation shading, and unified hill-occluding depth sort"`

---

### Task 4: Elevated Picking, `[Y]` Elevation Brush, Dual-Backend Build & Visual Verification (`main.c`)

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Tasks 1–3 (`iso_world_to_screen_h`, `map_get_height_at`, `map_screen_to_world_h`, `map_set_height`, `brush_mode = 6`).

- [ ] **Step 1: Update `src/main.c`**
  - Update `world_to_screen_px`, `pick_friendly_unit`, `pick_building_at_screen`, `select_box`, `select_same_visible_kind` to project at tile/unit elevation `map_get_height_at`.
  - Use `map_screen_to_world_h` for `RMB` move orders, `LMB` ground clicks, and terrain/elevation brush painting.
  - Wire `[Y]` key for `brush_mode = 6` (LMB raises tile height `+1` up to `3`, RMB lowers `-1` down to `0`, clamping water at `0`).
  - Frame initial camera using elevated central bridge coordinate `iso_world_to_screen_h(58.0f, 64.0f, ...)`.
- [ ] **Step 2: Full verification**
  - `make test && make bench`
  - `make BACKEND=glcore clean && make BACKEND=glcore && make clean && make` (0 warnings both backends)
  - Live GLES 3.0 smoke (`DISPLAY=:0 vblank_mode=0 ./iso-sokol --smoke-frames=120 --smoke-march`)
  - Capture and visually inspect via `read_file` two Xvfb screenshots (`m3ap_elev_urban.png` and `m3ap_elev_blizzard.png`) confirming visible cliffs, recessed riverbanks, elevated Vinohrady hills, unit/building placement on hills, and zero occlusion glitches.
- [ ] **Step 3: Commit**
  - `git add src/main.c && git commit -m "feat: add 3D elevated cursor raycasting, hill-aware selection, and [Y] elevation brush"`
