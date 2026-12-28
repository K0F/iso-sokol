# Milestone 3A+ — Terrain Elevation (Heights, Cliffs, Riverbed & High-Ground Tactics) Design

**Status:** Approved by user (`potvrzuji`, 2026-12-28)
**Scope:** Add stepped C&C Red Alert 2 / Tiberian Sun–style terrain elevation (`height[MAP_MAX_CELLS]`, levels `0..3`) with visible shaded cliff/bank walls, recessed riverbed, unified depth sorting, 3D cursor raycasting, and tactical A\*/LOS/combat high-ground effects on top of `main` (`0f13a3b`).

## 1. Intent & Why
Milestone 3A delivered urban Vinohrady blocks, forests, trenches, freezing physics, and 7 ground unit types, but the ground remained completely flat (`z = 0`). Visible terrain elevation turns the river valley, Vinohrady hills, and fortified high ground into a true 3D tactical battlefield where ridges block direct line of sight, cliffs channel movement onto slopes/ramps, and holding higher ground extends direct-fire range and lethality.

## 2. Approaches Considered
1. **Stepped Dimetric Elevation in Existing Sprite-Atlas Pipeline (CHOSEN):**
   - `uint8_t height[MAP_MAX_CELLS]` (`0..3`, `ISO_ELEV_STEP = 6.0f` px/level).
   - Procedural left/right shaded cliff/embankment wall sprites packed into free space (`y = 330..360`) of the existing `512×512` atlas.
   - Unified per-tile bucket depth sort (`tx + ty + layer_offset`) so hills naturally occlude units behind them while keeping decals/units on hilltops cleanly on top — still zero heap allocations and one instanced world pass.
2. **Triangulated 3D Heightmap Mesh (REJECTED):**
   - Breaks the crisp 2:1 pixel-art sprite-atlas pipeline, requires a second terrain shader and UV-mapped slope meshes, and undermines the C&C tiny-pixel aesthetic.

## 3. Goals, Non-Goals & Anti-Goals
- **Goals:**
  - Immediate visual readability of hills, valleys, and recessed riverbed (`h = 0` river, `h = 1` riverbanks/bridges/suburbs, `h = 2` Vinohrady hills & forested slopes, `h = 3` commanding ridges).
  - Exact elevated cursor picking (`map_screen_to_world_h`) so clicking/box-selecting/painting on hilltops hits the visual tile under the cursor.
  - Tactical realism: cliffs (`|dh| >= 2`) block movement; slopes (`dh == +1`) slow units and increase A\* cost; intervening hills block direct LOS (indirect artillery still fires over hills); shooting downhill grants `+1.0` direct range/level and `+15%` damage/suppression (`-15%` uphill).
  - Interactive `[Y]` elevation brush (LMB raise, RMB lower) and unit elevation readout (`H:<n>`) in HUD.
- **Non-Goals:** Smooth arbitrary floating-point meshes, tunnels/overpasses, bridges spanning multi-level chasms, Fog of War (3B).
- **Anti-Goals:**
  - Breaking existing flat-map M1/M2/M3A tests (`map_init` defaults `height[] = 0` so all 44 existing tests stay 100% green).
  - Freezing river becoming unreachable from riverbanks (river is `h = 0`, banks are `h = 1`, so `|dh| == 1` keeps frozen-river crossings traversable!).
  - Units behind a hill bleeding through the cliff face, or units/decals on a hilltop disappearing beneath the tile.
  - Any per-tick/per-frame `malloc`/`free` or regression below `3.0 ms/tick` @ 500 units / `8.5 ms/tick` @ 1000 units.

## 4. Architecture & Key Specifications
- **`src/iso.h`:**
  - `#define ISO_ELEV_STEP 6.0f`
  - `iso_world_to_screen_h(float wx, float wy, float h)` shifts `y` by `-h * ISO_ELEV_STEP`.
  - Keep `iso_world_to_screen(wx, wy)` unchanged (`h = 0`) for backward compatibility.
- **`src/map.h/.c`:**
  - `#define MAP_MAX_HEIGHT 3u`
  - `uint8_t height[MAP_MAX_CELLS]` inside `map_t`.
  - `map_get_height(m, tx, ty)`, `map_set_height(m, tx, ty, h)` (clamps `0..3`, keeps `TERRAIN_WATER` at `0`, keeps 2×2 building footprints flat, bumps `m->generation++`).
  - `map_get_height_at(m, wx, wy)` smoothly interpolates across gentle `|dh| == 1` tile transitions while keeping `|dh| >= 2` cliffs crisp.
  - `map_step_traversable(m, sx, sy, nx, ny)` returns `abs(h1 - h0) <= 1` and prevents diagonal corner-climbing across `|dh| >= 2` cliffs.
  - `map_screen_to_world_h(m, ix, iy, &out_world)` raycasts from `h = 3` down to `0` (`0.5`-level steps) to return the visual elevated world coordinate under `(ix, iy)`.
  - `map_generate_demo` sculpts recessed river (`h = 0`), riverbanks & bridges (`h = 1`, ensuring `|dh| <= 1` along all roads/bridges/frozen river approaches), Vinohrady urban terrace & wooded slopes (`h = 2`), and western/eastern commanding hills (`h = 3`) with gradual `h = 2` ramps and occasional `h = 2 -> 0` rocky bluffs away from bridges; `map_add_building` flattens its `w × h` footprint to anchor tile height.
- **`src/astar.c`:**
  - Respects `map_step_traversable` in neighbor expansion and `astar_segment_clear` smoothing.
  - Adds uphill step cost (`+35u` infantry, `+75u` vehicle per `+1` level; `ASTAR_MIN_TERRAIN_COST = 75u` remains admissible).
  - `astar_los_clear_ex` traces 3D elevation ray `z(t) = lerp(h0 + eye, h1 + eye, t)` and returns `false` if any intermediate tile has `height > z(t) + 0.05f`.
- **`src/units.c`:**
  - Uphill/downhill movement speed multiplier (`dh > 0`: `0.80×` inf / `0.68×` veh; `dh < 0`: `1.08×`).
  - Direct-fire high-ground range modifier: `clamp((float)dh, -1.5f, +2.5f)` tiles (capped search radius `eff_range + 2.5f`, exact per-target check).
  - Direct-fire high-ground damage & suppression multiplier: `1.0f + 0.15f * clamp(dh, -2, +2)` (`0.70×..1.30×`).
  - Indirect `UNIT_ARTILLERY` ignores ridge elevation in LOS and keeps fixed `4.0..14.5` range envelope.
- **`src/atlas.h/.c` & `src/render.h/.c`:**
  - Add 4 cliff/embankment wall sprites (`SPR_CLIFF_EARTH_L/R`, `SPR_CLIFF_STONE_L/R`, `16×14` each) in `y = 330..348` of `512×512` atlas.
  - Subtle elevation luminance grading (`h=0: -7%`, `h=1: 0%`, `h=2: +7%`, `h=3: +14%`) so contour terraces read clearly from above.
  - Unified tile-bucket depth sort (`RENDER_MAX_SORT = 32768`):
    - Terrain tile `(tx, ty)` (its SE/SW cliff walls down to front neighbor heights + top diamond): `depth = (float)(tx + ty) + 0.00f`
    - Ground decals on `(dtx, dty)`: `depth = (float)(dtx + dty) + 0.15f`
    - Flat props (`STUMP`, `SCRAP`, `RUINED_WALL`): `depth = (float)(tx + ty) + 0.25f`
    - Standing props, rocks, buildings, units (with shadow + selection ring emitted immediately before unit sprite), particles: `depth = (float)(tx + ty) + 0.35f + 0.48f * frac_depth` (strictly `< (tx+ty) + 1.00f`, guaranteeing front hills properly occlude rear units without ever hiding units/decals standing on top of the hill!).
  - Elevated world-to-viewport projection for all overlays (grid, range ellipses, A\* paths, tracers, parabolic arcs, move marker).
- **`src/main.c`:**
  - Elevated cursor picking via `map_screen_to_world_h`, elevated unit/building screen hit tests, `[Y]` elevation brush (`brush_mode = 6`, LMB raise / RMB lower), HUD `Y:Elev` and unit `H:<n>`.
