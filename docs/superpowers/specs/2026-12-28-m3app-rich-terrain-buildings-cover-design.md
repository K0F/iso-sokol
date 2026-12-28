# Milestone 3A++ — Rich Anti-Copy-Paste Terrain, New Building Types, Less Panic & In-Place / Debris Cover Design

**Status:** Approved by user (`ok`, 2026-12-28)
**Scope:** Eliminate visual copy-paste repetition across terrain, rocks, trenches, and urban/suburban buildings; add 4 new 3-stage building archetypes and destructible/dynamic micro-cover props (bushes, sandbags, craters, reeds, poles); make debris/wrecks/craters provide real cover to incoming troops; and tune infantry psychology for less panic/routing and active in-place cover seeking.

## 1. Intent & Why
Visual inspection of Milestone 3A+ (`1b89965`) confirmed clean terrain elevation and zero sprite clipping, while highlighting three immediate gameplay & visual opportunities:
1. Repetitive terrain clusters (30 identical pyramid rocks, isolated identical square trench pits, limited grass/mud/road tile variants and only 5 building types).
2. Infantry routing too aggressively back to the rear depot instead of hugging local cover and holding the line (`less panic and more in place cover`).
3. Fresh battle debris — collapsed buildings, ruined walls, destroyed vehicle wrecks, and artillery shell craters — should become real tactical cover for advancing waves (`debris makes cover for new comming troops`).

## 2. Approaches Considered
1. **Expand Procedural Atlas to `512×1024` + Tile-Neighbor Trench/Variant Selection + Local Micro-Cover AI (CHOSEN):**
   - Doubling `ATLAS_H` from `512` to `1024` (`2 MB` RGBA8, single texture, zero heap allocations, well within Intel HD 3000 `8192` limit) preserves every existing sprite coordinate (`y = 0..346`) while opening 670 vertical rows for terrain variants, 4 rock silhouettes, 4 connected trench orientations, 5 new micro-props, and 4 new 3-stage building types.
   - `m->variant[idx]` widens from `0..3` to `0..15` (`uint8_t`, zero memory growth) for non-repeating spatial variation.
   - Dynamic debris (`PROP_SCRAP` on vehicle death + building collapse, `PROP_CRATER` on heavy shell impact, `PROP_RUINED_WALL` on wall blast) integrates directly into `map_tile_cover_dmg/supp` and infantry in-place cover seeking (`r <= 3`).
2. **External PNG Tilesets (REJECTED):** Breaks the zero-dependency self-contained procedural C11 architecture.

## 3. Goals, Non-Goals & Anti-Goals
- **Goals:**
  - Rich visual variety: 4 grass, 3 mud, 3 sand, 4 road, 3 forest-floor, 3 rubble, 2 water, 2 ice, 4 distinct rock formations, 4 neighbor-connected trench styles, 2 bush styles, sandbags, 2 crater styles, river reeds, roadside telegraph poles.
  - 4 new 3-stage destructible building types (`BLDG_CHURCH`, `BLDG_FACTORY` 2×2, `BLDG_BARN`, `BLDG_CORNER_BLOCK` × 2 color variants), mixed organically across Vinohrady town and muddy outskirts.
  - Debris/wreck/crater/sandbag/bush cover: collapsed rubble (`0.45×` dmg / `0.50×` supp), scrap/vehicle wreck (`0.52×` / `0.55×`), ruined wall (`0.52×` / `0.55×`), shell crater (`0.55×` / `0.55×`), sandbags (`0.42×` / `0.48×`), bush (`0.72×` / `0.75×`).
  - Less panic & more in-place cover: lower raw combat morale shock, `ROUTED` threshold `15.0` open / `8.0` in cover or garrison, faster recovery (`40.0`), prone `PINNED` damage reduction (`0.72×`), and automatic short-range (`r <= 3`) micro-cover seeking by `IDLE` suppressed exposed infantry (including fresh craters, rubble, wrecks, sandbags, trenches, forests, or adjacent empty buildings).
  - Keep strict terrain-below-movable-sprites separation (land never clips movable units or tracks).
- **Non-Goals:** Fog of War, command hierarchy, formations, enemy POV AI (all reserved for Milestone 3B).
- **Anti-Goals:**
  - Breaking any of the 48 existing M1–M3A+ unit tests (including `test_faction_depot_and_supply_isolation` rout trigger at `morale = 10 < 15`, `test_psychology_pinning_death_shock_and_aura`, and `test_m3a_forest_props_destruction_and_los`).
  - Breaking `500 units < 3.0 ms/tick` or `1000 units < 8.5 ms/tick` simulation budget.
  - Overlapping atlas rects or per-frame heap allocations.

## 4. Key Specifications
- **`src/map.h/.c`:**
  - New props in `map_prop_t`: `PROP_BUSH = 11`, `PROP_SANDBAGS = 12`, `PROP_CRATER = 13`, `PROP_REEDS = 14`, `PROP_POLE = 15`.
  - New buildings in `building_kind_t`: `BLDG_CHURCH = 5` (`1×1`, `hp 320`, `cap 6`, `cover_dmg 0.22`, `cover_supp 0.26`), `BLDG_FACTORY = 6` (`2×2`, `hp 340`, `cap 10`, `cover_dmg 0.26`, `cover_supp 0.30`), `BLDG_BARN = 7` (`1×1`, `hp 160`, `cap 5`, `cover_dmg 0.34`, `cover_supp 0.38`), `BLDG_CORNER_BLOCK = 8` (`1×1`, `hp 240`, `cap 6`, `cover_dmg 0.25`, `cover_supp 0.30`).
  - Helper `void map_create_crater(map_t* m, int tx, int ty);` (turns open ground `GRASS`/`SAND`/`MUD`/`ROAD` with `PROP_NONE` and no building/depot into `PROP_CRATER`).
  - `map_tile_cover_dmg` & `map_tile_cover_supp` take into account `TERRAIN_RUBBLE` (`0.45×`/`0.50×`), `PROP_SANDBAGS` (`0.42×`/`0.48×`), `PROP_SCRAP` & `PROP_RUINED_WALL` (`0.52×`/`0.55×`), `PROP_CRATER` (`0.55×`/`0.55×`), `PROP_BUSH` (`0.72×`/`0.75×`) taking the strongest (minimum) infantry cover factor on the tile.
  - `map_generate_demo` replaces blocky rock walls with smaller organic boulder outcrops interspersed with bushes/poles/reeds/sandbags, adds churches, factory, barns, and corner Vinohrady blocks, and sets rich `m->variant[idx] = rng & 15u`.
- **`src/units.c`:**
  - Destroyed vehicles (`kill_unit` when `unit_is_vehicle`) drop `PROP_SCRAP` + `scrap += 35` on their passable ground tile (if `prop_kind == PROP_NONE && bldg_at < 0 && terrain != WATER`) so wrecks immediately form cover for incoming troops.
  - Heavy shells (`blast_props_and_ice` for `TANK`/`ARTILLERY`) call `map_create_crater(m, cx, cy)` on open ground so artillery/tank fire dynamically creates foxhole/crater cover.
  - Less panic: reduce raw combat `morale_hit` (`~0.68×`); reduce ally death shock by `50%` when in cover (`cov_s <= 0.65f || garrison_bldg >= 0`); reduce suppression morale drain (`-1.5/s` exposed, `-0.5/s` in cover); add `+6.0/s` suppression decay in cover; lower rout threshold to `15.0f` open / `8.0f` in cover or garrison; recover from `ROUTED` at `morale >= 40.0f`; `PSYCH_PINNED` prone infantry takes `0.72×` direct damage.
  - In-place cover seeking: `IDLE` non-routed exposed infantry (`!is_veh && garrison_bldg < 0 && cov_d > 0.78f`) with `suppression >= 22.0f` (throttled per-unit via `cover_seek_cd`) scans `r <= 3` reachable tiles (`map_is_passable && |dh| <= 1`) for cover (`cov_d <= 0.65f` — trenches, rubble, scrap/wrecks, craters, sandbags, ruined walls, forests) or adjacent enterable building (`r <= 2.5`) and moves directly into it without retreating to the depot.
- **`src/atlas.h/.c`, `src/render.c`, `src/main.c`:**
  - `ATLAS_H = 1024`, zero sprite overlap (`test_atlas_integrity`), crisp procedural pixel art for all new terrain variants, 4 rock silhouettes, 4 connected trench sprites, 5 new props, and 4 new 3-stage buildings.
  - `render.c` selects terrain/rock variants from `m->variant[idx]`, trench orientation from 4-neighbor `TERRAIN_TRENCH` bitmask, keeps Layer 0 (terrain+cliffs) -> Layer 1 (decals + flat props incl. craters/scrap/stumps/ruined walls) -> Layer 2 (depth-sorted standing entities incl. bushes/sandbags/reeds/poles/buildings/units) so land never clips movable sprites.
  - `main.c` `main_building_sprite_id` supports all 9 building kinds (`BLDG_HOUSE..BLDG_CORNER_BLOCK`) for exact bbox picking.
