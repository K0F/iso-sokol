# Milestone 3A++ — Rich Terrain, New Buildings, Less Panic & In-Place / Debris Cover Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans (preserving user's Native execution choice) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Eliminate copy-paste repetition across terrain, rocks, trenches, and buildings via a `512×1024` procedural atlas with 4 new 3-stage building types and 5 micro-cover props, make battle debris/wrecks/craters provide real cover to incoming troops, and tune infantry psychology for less panic and active in-place cover seeking.

**Architecture:** `map_t` keeps its zero-allocation flat arrays (`variant` widened to `0..15`, new `map_prop_t` and `building_kind_t` values, `map_create_crater`, stronger debris/wreck/crater/sandbag cover). `units.c` drops `PROP_SCRAP` on vehicle wrecks, stamps `PROP_CRATER` on heavy shell impacts, reduces panic/routing while granting prone cover, and runs a cheap throttled `r <= 3` in-place cover scan for suppressed idle infantry. `atlas.h/.c` expands `ATLAS_H` to `1024` (`y = 350..496`) and `render.c` renders neighbor-connected trenches, multi-variant terrain/rocks, and all 9 building types while preserving strict terrain-below-sprites separation.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), GNU Make, Sokol (`SOKOL_GLES3` default / `SOKOL_GLCORE` optional), ASan+UBSan tests.

**Spec:** [2026-12-28-m3app-rich-terrain-buildings-cover-design.md](file:///home/kof/src/iso-sokol/docs/superpowers/specs/2026-12-28-m3app-rich-terrain-buildings-cover-design.md)

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), zero external C libraries, zero per-tick/per-frame `malloc`/`free`, 0-warning builds on both `BACKEND=gles3` and `BACKEND=glcore`.
- All 48 existing M1–M3A+ tests MUST continue passing untouched.
- `512×1024` atlas MUST have zero overlapping sprite rects (`test_atlas_integrity`).
- Strict terrain-below-movable-sprites separation preserved (no terrain tile may clip moving units or decals).
- Performance floor: `BENCH SIM 500 units < 3.0 ms/tick`, `BENCH SIM 1000 units < 8.5 ms/tick`.

## Review Focus

1. **Dynamic debris/wreck/crater cover for incoming troops:** Collapsing a building (`TERRAIN_RUBBLE` + `PROP_SCRAP`), destroying a tank (drops `PROP_SCRAP`), blasting a wall (`PROP_RUINED_WALL`), or landing an artillery shell (`PROP_CRATER`) immediately improves `map_tile_cover_dmg/supp` on that tile (`<= 0.55×`) without overwriting buildings, depots, or water. *(Pinned in Task 1 & 2: `test_m3app_new_buildings_props_and_debris_cover`, `test_m3app_less_panic_prone_and_inplace_cover`)*
2. **In-place cover seeking never overrides player move orders or crosses cliffs:** Only `UNIT_STATE_IDLE` exposed infantry under suppression (`>= 22`) scans `r <= 3` reachable tiles (`|dh| <= 1`) for nearby cover (including fresh rubble/wrecks/craters/sandbags/trenches/buildings); moving/routed units and vehicles are never hijacked. *(Pinned in Task 2: `test_m3app_less_panic_prone_and_inplace_cover`)*
3. **Less panic preserves M1/M2 rout contracts:** Infantry in cover holds the line down to `morale < 8` and stays `PINNED` with `0.72×` prone cover instead of mass-routing, while open-field morale collapse (`< 15`) still triggers `UNIT_STATE_ROUTED` to friendly depot cleanly. *(Pinned in Task 2: `test_m3app_less_panic_prone_and_inplace_cover` + existing `test_faction_depot_and_supply_isolation`)*
4. **All 9 building kinds handled across map, renderer & `main.c` bbox picking:** `BLDG_CHURCH`, `BLDG_FACTORY` (`2×2` footprint flattened on placement & rubble collapse), `BLDG_BARN`, `BLDG_CORNER_BLOCK` have valid HP/capacity/cover, 3 damage stages, and accurate screen-space hit-testing without `-Wswitch` warnings. *(Pinned in Task 1, 3 & 4)*
5. **`512×1024` atlas zero-overlap & connected trench bitmask bounds:** All new terrain variants, 4 rock variants, 4 trench sprites, 5 new props, and 15 new building sprites fit cleanly inside `512×1024` with zero overlap and safe map-edge neighbor reads. *(Pinned in Task 3: `test_atlas_integrity` + Xvfb visual screenshots)*

---

### Task 1: New Building Archetypes, Micro-Cover Props, Debris Cover & Organic Demo Map (`map.h/.c`)

**Files:**
- Modify: `src/map.h`, `src/map.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Produces in `src/map.h`:
  - `map_prop_t` extended: `PROP_BUSH = 11`, `PROP_SANDBAGS = 12`, `PROP_CRATER = 13`, `PROP_REEDS = 14`, `PROP_POLE = 15`
  - `building_kind_t` extended: `BLDG_CHURCH = 5`, `BLDG_FACTORY = 6`, `BLDG_BARN = 7`, `BLDG_CORNER_BLOCK = 8`
  - `void map_create_crater(map_t* m, int tx, int ty);`

- [ ] **Step 1: Add failing test `test_m3app_new_buildings_props_and_debris_cover` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies `BLDG_CHURCH`, `BLDG_FACTORY` (`2×2` flat footprint + collapse into 4 passable rubble/scrap tiles), `BLDG_BARN`, `BLDG_CORNER_BLOCK` placement/HP/capacity/cover; verifies `PROP_SANDBAGS` (`0.42×`), `TERRAIN_RUBBLE` (`0.45×`), `PROP_SCRAP` (`0.52×`), `PROP_RUINED_WALL` (`0.52×`), `PROP_CRATER` (`0.55×`), `PROP_BUSH` (`0.72×`); verifies `map_create_crater` never overwrites water/buildings/depots; verifies `map_generate_demo` spawns the new building types, varied `variant` (`0..15`), sandbags, bushes, reeds, and poles.
- [ ] **Step 2: Implement new building kinds, props, `map_create_crater`, enhanced debris cover, and organic anti-copy-paste `map_generate_demo` in `src/map.h/.c`**
  - Keep `map_damage_prop` destructible for `PROP_BUSH` (`-> PROP_NONE`), `PROP_SANDBAGS` (`-> PROP_NONE`), `PROP_POLE` (`-> PROP_NONE`), while `PROP_CRATER` / `PROP_SCRAP` / `PROP_RUINED_WALL` remain durable debris cover.
  - Break blocky rock blobs into smaller organic 1–2 tile clusters interspersed with bushes/poles/sandbags; place church, 2×2 factory, corner Vinohrady blocks, suburban barns, riverbank reeds, and roadside sandbag/pole positions in `map_generate_demo`.
- [ ] **Step 3: Run `make test` (GREEN)**
  - Expected: `49 run, 0 failed` under ASan+UBSan, 0 warnings.
- [ ] **Step 4: Commit**
  - `git add src/map.h src/map.c tests/test_engine.c && git commit -m "feat: add 4 new building archetypes, micro-cover props, crater/debris cover, and organic demo layout"`

---

### Task 2: Less Panic, Prone Cover, Wreck/Crater Debris Drops & Automatic In-Place Cover Seeking (`units.h/.c`)

**Files:**
- Modify: `src/units.h`, `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`PROP_BUSH`, `PROP_SANDBAGS`, `PROP_CRATER`, `PROP_SCRAP`, `map_create_crater`, `map_tile_cover_dmg/supp`).
- Produces in `src/units.h`:
  - `unit_t.cover_seek_cd` (`float`)

- [ ] **Step 1: Add failing test `test_m3app_less_panic_prone_and_inplace_cover` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies: (a) destroyed tank drops `PROP_SCRAP` debris on ground giving incoming infantry `<= 0.55×` cover; (b) artillery shell on open grass stamps `PROP_CRATER` giving `<= 0.55×` cover; (c) infantry in trench/rubble holds position at `morale = 12` (stays `PINNED`, NOT `ROUTED`) whereas open-field morale `10` still routs; (d) `PSYCH_PINNED` soldier takes less damage than `PSYCH_STEADY` soldier on open grass; (e) `IDLE` exposed infantry under suppression (`>= 25`) automatically moves into adjacent crater/debris/sandbags (`r <= 3`), while a player-ordered moving unit is NOT hijacked.
- [ ] **Step 2: Implement dynamic debris/crater drops, reduced panic, prone cover, and throttled `r <= 3` in-place cover seeking in `src/units.h/.c`**
  - Vehicle death in `kill_unit` adds `PROP_SCRAP` (`+35` scrap) when standing on passable non-water ground without an existing stronger prop.
  - `blast_props_and_ice` calls `map_create_crater(m, cx, cy)` for heavy shells (`radius >= 1.2f`).
  - Tank crushing destroys `PROP_BUSH`/`PROP_SANDBAGS`/`PROP_POLE` (never `PROP_CRATER`/`PROP_SCRAP`).
  - Reduced combat morale shock (`~0.68×`), cover-halved death shock, `-1.5/s` open / `-0.5/s` cover suppression drain, `+6.0/s` cover suppression decay, rout threshold `15.0f` open / `8.0f` cover/garrison, rally at `40.0f`, `0.72×` prone `PINNED` damage multiplier, and throttled (`1.5 s`) `seek_local_cover()` for idle exposed suppressed infantry.
- [ ] **Step 3: Run `make test` (GREEN) and `make bench`**
  - Expected: `50 run, 0 failed`, `500 units < 3.0 ms/tick`, `1000 units < 8.5 ms/tick`.
- [ ] **Step 4: Commit**
  - `git add src/units.h src/units.c tests/test_engine.c && git commit -m "feat: add dynamic wreck/crater cover, less panic, prone cover, and in-place cover seeking"`

---

### Task 3: `512×1024` Anti-Copy-Paste Sprite Atlas & Rich Connected-Trench Renderer (`atlas.h/.c`, `render.c`)

**Files:**
- Modify: `src/atlas.h`, `src/atlas.c`, `src/render.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`PROP_BUSH..PROP_POLE`, `BLDG_CHURCH..BLDG_CORNER_BLOCK`, `m->variant[]`).
- Produces in `src/atlas.h`:
  - `#define ATLAS_H 1024`
  - New terrain/rock/trench/prop/building sprite IDs (`SPR_TILE_GRASS2..3`, `SPR_TILE_MUD1..2`, `SPR_TILE_SAND1..2`, `SPR_TILE_ROAD2..3`, `SPR_TILE_FOREST_FLOOR1..2`, `SPR_TILE_RUBBLE1..2`, `SPR_TILE_WATER1`, `SPR_TILE_ICE1`, `SPR_TILE_ROCK1..3`, `SPR_TILE_TRENCH_NS/EW/HUB`, `SPR_PROP_BUSH0..1`, `SPR_PROP_SANDBAGS`, `SPR_PROP_CRATER0..1`, `SPR_PROP_REEDS`, `SPR_PROP_POLE`, `SPR_BLDG_CHURCH/BARN/CORNER0/CORNER1/FACTORY` × `_OK/_DMG/_SHELL`).

- [ ] **Step 1: Extend `test_atlas_integrity` in `tests/test_engine.c` for `ATLAS_H == 1024` and new sprite dimensions; run `make test` (RED)**
- [ ] **Step 2: Generate all new crisp procedural sprites in `src/atlas.h/.c` (`y = 350..496`)**
  - Distinct silhouettes for all 4 rocks, neighbor-connected trench orientations with wooden duckboards & sandbags, detailed church spire, 2×2 brick factory with smokestack & sawtooth skylights, rustic wooden barn, ornate corner Vinohrady apartment block with bay window & turret, and crisp bushes/sandbags/craters/reeds/poles.
- [ ] **Step 3: Update `src/render.c` to select multi-variant tiles/rocks, 4-neighbor trench shapes, new props (craters in flat Layer 1; bushes/sandbags/reeds/poles in standing Layer 2), and all 9 building archetypes**
  - Preserve strict Layer 0 (terrain+cliffs) -> Layer 1 (decals + flat props incl. craters/scrap/stumps/ruined walls) -> Layer 2 (standing entities) separation.
- [ ] **Step 4: Run `make test` (GREEN, 0 atlas overlap) and compile-check `src/render.c` on both `SOKOL_GLES3` and `SOKOL_GLCORE` (`-Wall -Wextra`, 0 warnings)**
- [ ] **Step 5: Commit**
  - `git add src/atlas.h src/atlas.c src/render.c tests/test_engine.c && git commit -m "feat: expand atlas to 512x1024 with terrain/rock/trench variants, micro-props, and 4 new 3-stage buildings"`

---

### Task 4: Main Integration (`main.c`), Dual-Backend Build & Visual Verification

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Task 1–3 (`BLDG_CHURCH..BLDG_CORNER_BLOCK`, `SPR_BLDG_*`).

- [ ] **Step 1: Update `main_building_sprite_id` in `src/main.c` for all 9 building kinds (0 `-Wswitch` warnings)**
- [ ] **Step 2: Full verification**
  - `make test && make bench`
  - `make BACKEND=glcore clean && make BACKEND=glcore && make clean && make` (0 warnings both backends)
  - Live GLES 3.0 smoke (`DISPLAY=:0 vblank_mode=0 ./iso-sokol --smoke-frames=120 --smoke-march`)
  - Capture and visually inspect via `read_file` two Xvfb screenshots (`m3app_rich_urban.png` and `m3app_rich_blizzard.png`) verifying varied rocks, connected trenches, church/factory/barn/corner-block silhouettes, bushes/sandbags/reeds/poles/craters, less panic / in-place cover behavior, and zero land/sprite clipping.
- [ ] **Step 3: Commit**
  - `git add src/main.c && git commit -m "feat: wire all 9 M3A++ building archetypes into exact screen-space picking"`
