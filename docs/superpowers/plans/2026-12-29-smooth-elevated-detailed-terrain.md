# Smooth, Elevated & Detailed 3D Terrain Mesh Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace flat stepped `32×16` terrain tiles (`0..3`, `18 px`) with a smooth vertex-elevated 4-triangle-per-tile 3D terrain mesh (`0..8`, `52 px`), directional screen-WNW hillshading, precomputed cast hill shadows, `24×24` opaque square terrain textures, and richer natural landscape micro-props.

**Architecture:** `map_t` stores continuous corner heights `vheight[(w+1)×(h+1)]` and precomputed raymarched shadows `vshadow[]` alongside discrete `height[]` (`0..8`). `map_tile_corner_heights` resolves corners via edge-connected `|dh| <= 1` equivalence classes so gentle slopes and riverbanks are C0-continuous while `|dh| >= 2` cliffs and bridge abutments remain sharp. A lightweight Sokol shader (`src/terrain.glsl`) renders the visible terrain mesh and cliff skirts in one GPU draw call using new opaque `24×24` square atlas textures (`y = 622..674`), strictly underneath decals, props, buildings, and units.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), Sokol (`sokol_gfx`, `sokol_app`, `sokol_gl`, `SOKOL_GLES3` / `SOKOL_GLCORE`), `sokol-shdc` (`~/.local/bin/sokol-shdc`), AddressSanitizer/UBSan test harness (`tests/test_engine.c`).

**Spec:** `docs/superpowers/specs/2026-12-29-smooth-elevated-detailed-terrain-design.md`

## Global Constraints

- C11 zero-dependency codebase (`-std=c11 -Wall -Wextra`), clean build under both `BACKEND=gles3` (Intel HD 3000) and `BACKEND=glcore`.
- Shaders compiled via `~/.local/bin/sokol-shdc -l glsl410:glsl300es -f sokol --ifdef`.
- Single `512×1024` RGBA8 sprite atlas with `SG_FILTER_NEAREST`; all existing sprite rects (`y <= 620`) remain unchanged in position and dimensions.
- Zero per-frame or per-tick heap allocations; `map_t` is never stack-allocated.
- `render_frame` preserves its `const map_t* m` signature; shadow recomputation runs before `render_frame` and inside `map_generate_demo` / `map_sculpt_height`.
- Performance budget: `500 units < 3.0 ms/tick`, `1000 units < 8.5 ms/tick`, 60 FPS on Intel HD 3000.
- `ISO_ELEV_STEP = 6.5f` and `MAP_MAX_HEIGHT = 8u` (`2 * ISO_HALF_H - 2 * ISO_ELEV_STEP = 3.0f > 0` prevents back-slope inversion).

## Review Focus

1. **Mixed ramp + cliff corner (`{0, 0, 1, 2}`):** Must form a single `|dh| <= 1` connected component so both ramp edges stay C0-continuous without tearing or emitting spurious cliff quads (pinned in Task 1).
2. **Riverbank + bridge abutment corner (`{ROAD(1), GRASS(1), WATER(0)}`):** Water stays `0.0f`, natural bank slopes smoothly to `0.0f` at waterline (C0 onto frozen ice), while bridge deck stays flat at `1.0f` (pinned in Task 1 & Task 2).
3. **Map border vertices (`vx ∈ {0, w}`, `vy ∈ {0, h}`):** Corner resolution, sculpting, and shadow raymarching must never read out of bounds under ASan/UBSan and must clamp cleanly (pinned in Task 1).
4. **High-peak & mid-slope cursor raycasting (`h = 0..8`):** `map_screen_to_world_h` must round-trip accurately onto `h = 8` peaks and fractional sloped surfaces without overshooting into rear tiles (pinned in Task 1).
5. **100% opaque `24×24` `SPR_MESH_*` tiles & zero atlas overlap:** Every pixel inside every `SPR_MESH_*` rect must have `alpha == 255` (zero hairline cracks) and zero pairwise overlap across all `SPR_COUNT` rects (pinned in Task 3).

---

### Task 1: Continuous Heightfield, Connected-Component Corners, Cast Shadows, Raycast & New Props

**Files:**
- Modify: `src/iso.h:10`
- Modify: `src/map.h:14,40-50,85-105,135-146`
- Modify: `src/map.c:170-190,490-600,614-775`
- Modify: `src/units.c:740-760,1795-1810,2640-2655,3595-3610`
- Modify: `src/render.c:21-25` (bounds-safe `apply_elev_shade` clamp so `make iso-sokol` stays warning/UB-free across intermediate commits)
- Test: `tests/test_engine.c:2428-2498,3695-3705`

**Interfaces:**
- Consumes: Existing `map_t`, `iso_world_to_screen_h`, `iso_screen_to_world`, `units_update_fog`.
- Produces:
  - `ISO_ELEV_STEP 6.5f` (`src/iso.h`)
  - `MAP_MAX_HEIGHT 8u`, `MAP_MAX_VERTS ((MAP_MAX_W + 1) * (MAP_MAX_H + 1))` (`src/map.h`)
  - `map_t` fields: `float vheight[MAP_MAX_VERTS]`, `float vshadow[MAP_MAX_VERTS]`, `uint32_t light_generation`
  - `map_prop_t` entries: `PROP_BOULDER = 16`, `PROP_LOG = 17`, `PROP_TALL_GRASS = 18`, `PROP_HAYSTACK = 19`, `PROP_STONE_WALL = 20`, `PROP_BRIDGE_POST = 21`
  - `void map_tile_corner_heights(const map_t* m, int tx, int ty, float out_h[4]);` (`[0]=NW, [1]=NE, [2]=SE, [3]=SW`)
  - `void map_sculpt_height(map_t* m, int tx, int ty, float delta);`
  - `void map_recompute_shadows(map_t* m);`
  - Updated `float map_get_height_at(const map_t* m, float wx, float wy);` (exact 4-triangle center-fan interpolation)
  - Updated `bool map_screen_to_world_h(const map_t* m, float ix, float iy, iso_vec2_t* out_world);` (`0..8`, `0.20` step + 4-step bisection)

- [ ] **Step 1: Write failing unit tests in `tests/test_engine.c`**

Add two new test functions and register them in `main()` right after `test_m3ap_fix_map_init_continuity_los_and_bldg_range`, and widen `h_counts[4]` in `test_m3ap_demo_height_invariants_and_raycast` to `int h_counts[MAP_MAX_HEIGHT + 1] = { 0 };`:

```c
static void test_smooth_terrain_vheight_continuity_and_slopes(void) {
    map_t* m = calloc(1, sizeof(map_t));
    map_init(m, 32, 32, TERRAIN_GRASS);

    // 1. Mixed ramp+cliff corner {0, 0, 1, 2}: C0 continuity across both |dh|==1 ramp borders
    map_set_height(m, 10, 10, 0u);
    map_set_height(m, 11, 10, 0u);
    map_set_height(m, 11, 11, 1u);
    map_set_height(m, 10, 11, 2u);
    float h_left = map_get_height_at(m, 10.999f, 11.20f);
    float h_right = map_get_height_at(m, 11.001f, 11.20f);
    ASSERT_TRUE(fabsf(h_left - h_right) < 0.02f);
    float h_top = map_get_height_at(m, 11.20f, 10.999f);
    float h_bot = map_get_height_at(m, 11.20f, 11.001f);
    ASSERT_TRUE(fabsf(h_top - h_bot) < 0.02f);

    // 2. Pure cliff |dh|==2 preserves sharp step across (15,10) [h=0] vs (16,10) [h=2]
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 8; y <= 14; y++) {
        for (int x = 16; x <= 20; x++) map_set_height(m, x, y, 2u);
    }
    float c_lo = map_get_height_at(m, 15.999f, 11.5f);
    float c_hi = map_get_height_at(m, 16.001f, 11.5f);
    ASSERT_TRUE(c_hi - c_lo >= 1.5f);

    // 3. Riverbank slopes smoothly to 0.0 at water; bridge road stays flat at 1.0
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int y = 0; y < 32; y++) {
        for (int x = 0; x < 32; x++) map_set_height(m, x, y, 1u);
    }
    for (int y = 0; y < 32; y++) map_set_terrain(m, 15, y, TERRAIN_WATER);
    map_set_terrain(m, 15, 16, TERRAIN_ROAD);
    map_set_height(m, 15, 16, 1u);
    float w_ch[4], bank_ch[4], br_ch[4];
    map_tile_corner_heights(m, 15, 12, w_ch);
    map_tile_corner_heights(m, 14, 12, bank_ch);
    map_tile_corner_heights(m, 15, 16, br_ch);
    for (int k = 0; k < 4; k++) ASSERT_NEAR(w_ch[k], 0.0f, 1e-4);
    ASSERT_NEAR(bank_ch[1], 0.0f, 1e-4); /* NE corner touching water */
    ASSERT_NEAR(bank_ch[2], 0.0f, 1e-4); /* SE corner touching water */
    for (int k = 0; k < 4; k++) ASSERT_NEAR(br_ch[k], 1.0f, 1e-4);

    // 4. Flat building foundation & border vertex safety under ASan
    map_set_height(m, 6, 6, 4u);
    int bid = map_add_building(m, 6, 6, BLDG_HOUSE, 0u, 0u);
    ASSERT_TRUE(bid >= 0);
    float b_ch[4];
    map_tile_corner_heights(m, 6, 6, b_ch);
    for (int k = 0; k < 4; k++) ASSERT_NEAR(b_ch[k], 4.0f, 1e-4);
    float edge_ch[4];
    map_tile_corner_heights(m, 0, 0, edge_ch);
    map_tile_corner_heights(m, 31, 31, edge_ch);

    // 5. Smooth radial sculpting (map_sculpt_height) raises hill without lifting water/buildings
    map_init(m, 32, 32, TERRAIN_GRASS);
    map_set_terrain(m, 10, 10, TERRAIN_WATER);
    map_sculpt_height(m, 16, 16, 3.0f);
    ASSERT_TRUE(map_get_height_at(m, 16.5f, 16.5f) >= 2.0f);
    ASSERT_TRUE(map_get_height_at(m, 17.5f, 16.5f) > 0.2f);
    map_sculpt_height(m, 10, 10, 3.0f);
    ASSERT_EQ_INT(map_get_height(m, 10, 10), 0);
    map_sculpt_height(m, 0, 0, 2.0f); /* border clamp safety */

    // 6. New landscape prop cover & destruction
    map_init(m, 32, 32, TERRAIN_GRASS);
    m->prop_kind[10 * m->w + 10] = (uint8_t)PROP_STONE_WALL; m->prop_hp[10 * m->w + 10] = 65u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 10, 10, false, false), 0.55f, 0.02);
    ASSERT_TRUE(map_damage_prop(m, 10, 10, 80));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 10], PROP_RUINED_WALL);
    m->prop_kind[10 * m->w + 11] = (uint8_t)PROP_BOULDER; m->prop_hp[10 * m->w + 11] = 0u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 11, 10, false, false), 0.68f, 0.02);
    ASSERT_TRUE(!map_damage_prop(m, 11, 10, 80));
    m->prop_kind[10 * m->w + 12] = (uint8_t)PROP_HAYSTACK; m->prop_hp[10 * m->w + 12] = 30u;
    ASSERT_NEAR(map_tile_cover_dmg(m, 12, 10, false, false), 0.60f, 0.02);
    ASSERT_TRUE(map_damage_prop(m, 12, 10, 40));
    ASSERT_EQ_INT(m->prop_kind[10 * m->w + 12], PROP_NONE);

    free(m);
}

static void test_terrain_cast_shadows_and_raycast_high_peaks(void) {
    map_t* m = calloc(1, sizeof(map_t));
    map_init(m, 40, 40, TERRAIN_GRASS);

    // Tall h=7 ridge running N-S at x=16..18, y=8..32 (casts shadow along +x, -y screen-ESE)
    for (int y = 8; y <= 32; y++) {
        for (int x = 16; x <= 18; x++) map_set_height(m, x, y, 7u);
    }
    map_recompute_shadows(m);
    ASSERT_EQ_INT((int)m->light_generation, (int)m->generation);
    int stride = m->w + 1;
    // Lee side (SE/ESE in screen = higher x, slightly lower y: x=22, y=19) receives cast shadow
    float s_lee = m->vshadow[19 * stride + 22];
    // Sunlit side (WNW in screen = lower x, slightly higher y: x=12, y=21) stays sunlit
    float s_sun = m->vshadow[21 * stride + 12];
    ASSERT_TRUE(s_lee < 0.85f);
    ASSERT_TRUE(s_sun > 0.96f);

    // 3D raycast round-trip on tall h=8 pyramid & fractional mid-slope
    map_init(m, 32, 32, TERRAIN_GRASS);
    for (int lvl = 1; lvl <= 8; lvl++) {
        int lo = 6 + lvl, hi = 24 - lvl;
        for (int y = lo; y <= hi; y++) {
            for (int x = lo; x <= hi; x++) map_set_height(m, x, y, (uint8_t)lvl);
        }
    }
    const float qpts[4][2] = { { 4.5f, 4.5f }, { 10.3f, 15.5f }, { 13.7f, 15.5f }, { 15.5f, 15.5f } };
    for (int i = 0; i < 4; i++) {
        float eh = map_get_height_at(m, qpts[i][0], qpts[i][1]);
        iso_vec2_t iso = iso_world_to_screen_h(qpts[i][0], qpts[i][1], eh);
        iso_vec2_t out = { 0 };
        ASSERT_TRUE(map_screen_to_world_h(m, iso.x, iso.y, &out));
        ASSERT_NEAR(out.x, qpts[i][0], 0.12);
        ASSERT_NEAR(out.y, qpts[i][1], 0.12);
    }

    free(m);
}
```

- [ ] **Step 2: Run `make test` to verify compilation failure (missing symbols)**

Run: `make test`
Expected: FAIL with undeclared `map_tile_corner_heights`, `map_sculpt_height`, `map_recompute_shadows`, `PROP_STONE_WALL`, etc.

- [ ] **Step 3: Implement `iso.h`, `map.h`, `map.c`, `units.c`, and `render.c` clamp**

1. `src/iso.h`: update `ISO_ELEV_STEP` to `6.5f`.
2. `src/map.h`: set `MAP_MAX_HEIGHT 8u`, add `MAP_MAX_VERTS ((MAP_MAX_W + 1) * (MAP_MAX_H + 1))`, add `PROP_BOULDER = 16` .. `PROP_BRIDGE_POST = 21`, add `vheight`, `vshadow`, `light_generation` to `map_t`, and declare `map_tile_corner_heights`, `map_sculpt_height`, `map_recompute_shadows`.
3. `src/map.c`:
   - Implement `map_sync_vertex_around(map_t* m, int tx, int ty)` updating the 4 surrounding corner vertices of `(tx, ty)` (water-touching non-bridge vertices pinned to `0.0f`; active building vertices pinned to building height; otherwise average of adjacent tile heights). Call from `map_set_height`, `map_set_terrain`, and `map_add_building` (flattening `(w+1)×(h+1)` vertex ring for buildings).
   - Zero `vheight` and fill `vshadow = 1.0f` (`light_generation = m->generation`) in `map_init`.
   - Implement `map_tile_corner_heights` using the 4-node cyclic edge-connected component BFS specified in Spec §5.2.
   - Implement exact 4-triangle center-fan `map_get_height_at` (`fx = wx - tx`, `fy = wy - ty`; compare `fx + fy < 1` and `fx < fy` to select the exact quadrant triangle and interpolate linearly from `hc` and its 2 corners).
   - Implement `map_sculpt_height(m, tx, ty, delta)` with radial `r <= 2.2` smoothstep/Gaussian falloff skipping vertices touching `TERRAIN_WATER` or active buildings, updating `height[]` from rounded 4-corner average (preserving water=`0` and active buildings), bumping `generation`, and calling `map_recompute_shadows`.
   - Implement `map_recompute_shadows(m)` marching `s = 1..14` along `(-0.94f, +0.34f)` with `tan_sun = 0.34f`, mapping `occl` into `[0.62f, 1.0f]`, applying 1 pass of 3×3 smoothing (using a `static float tmp_sh[MAP_MAX_VERTS]` scratch buffer so zero stack/heap allocation), and updating `light_generation = m->generation`.
   - Upgrade `map_screen_to_world_h` to march `MAP_MAX_HEIGHT` down to `0.0f` in `0.20f` steps against `map_get_height_at`, followed by 4-iteration binary refinement once crossed.
   - Add cover (`map_tile_cover_dmg` / `map_tile_cover_supp`) and destructibility (`map_damage_prop`) for `PROP_BOULDER..PROP_BRIDGE_POST` per Spec §5.2.
4. `src/units.c`:
   - In `units_update_fog`, replace `+ (float)sh * 0.75f` with `float h_vis = (float)sh * 0.50f; if (h_vis > 3.5f) h_vis = 3.5f; float vr = unit_vision_range(uk) * w_vis_mult + h_vis;`.
   - Extend prop-crush / blast-destruction prop checks to include `PROP_LOG`, `PROP_TALL_GRASS`, `PROP_HAYSTACK`, `PROP_STONE_WALL`, `PROP_BRIDGE_POST` (leaving `PROP_BOULDER` durable).
5. `src/render.c`: in `apply_elev_shade`, clamp `h` index safely to `3` temporarily (`(h <= 3u) ? h : 3u`) so `iso-sokol` builds cleanly before Task 4 replaces terrain shading.

- [ ] **Step 4: Run tests and verify build**

Run: `make test && make iso-sokol`
Expected: All existing + 2 new tests PASS with 0 ASan/UBSan errors; `iso-sokol` compiles with 0 warnings.

- [ ] **Step 5: Commit**

```bash
git add src/iso.h src/map.h src/map.c src/units.c src/render.c tests/test_engine.c
git commit -m "feat: add continuous vertex heightfield, connected-component slopes, cast shadows, and new landscape props"
```

---

### Task 2: Multi-Octave Rolling Relief & Detailed Demo Landscape Generation

**Files:**
- Modify: `src/map.c:995-1255`
- Test: `tests/test_engine.c:2428-2475,2685-2715`

**Interfaces:**
- Consumes: `map_t::vheight`, `MAP_MAX_HEIGHT`, `PROP_BOULDER..PROP_BRIDGE_POST`, `map_add_building`, `map_recompute_shadows`.
- Produces: Smooth multi-octave rolling `0..8` demo topography with leveled urban terraces, rural dirt tracks, biomechanical micro-prop scatter, and precomputed `vshadow` inside `map_generate_demo`.

- [ ] **Step 1: Add failing highland & landscape-detail assertions in `tests/test_engine.c`**

1. In `test_m3ap_demo_height_invariants_and_raycast`, after counting `h_counts[0..MAP_MAX_HEIGHT]`, assert:
   - `h_counts[0] > 200`, `h_counts[1] > 1500`, `h_counts[2] > 1000`, `h_counts[3] > 500`
   - `int high_tiles = 0, peak_tiles = 0, max_h = 0;` across `4..MAP_MAX_HEIGHT` and `6..MAP_MAX_HEIGHT` -> `ASSERT_TRUE(max_h >= 6)`, `ASSERT_TRUE(high_tiles > 2000)`, `ASSERT_TRUE(peak_tiles > 300)`.
   - Road/bridge continuity check: every `TERRAIN_ROAD`/`TERRAIN_DEPOT` tile has `abs(h - nb_h) <= 1` with all adjacent `TERRAIN_ROAD`/`TERRAIN_DEPOT` tiles.
   - Building vertex ring flatness: for every active building, `map_tile_corner_heights` on every footprint tile returns all 4 corners equal to `(float)h0`.
   - Shadows precomputed: `ASSERT_EQ_INT((int)m->light_generation, (int)m->generation)` and at least 500 vertices on the demo map have `vshadow < 0.90f`.
2. Add `test_demo_landscape_detail_props` (registered in `main()`): runs `map_generate_demo(m, 128, 128, 42u)` and asserts `n_boulder >= 15`, `n_log >= 12`, `n_tall_grass >= 60`, `n_haystack >= 4`, `n_stone_wall >= 10`, `n_bridge_post >= 8`.

- [ ] **Step 2: Run `make test` to verify new assertions fail against old flat demo generator**

Run: `make test`
Expected: FAIL on `max_h >= 6`, `high_tiles > 2000`, and `test_demo_landscape_detail_props` counts = 0.

- [ ] **Step 3: Rewrite elevation sculpting & landscape detail pass in `map_generate_demo` (`src/map.c`)**

- Implement deterministic 2D cosine-interpolated value noise helper `smooth_noise2d(float x, float y, uint32_t seed)` (3 octaves fBm: coarse macro hills, medium ridges/saddles, fine gentle undulations).
- Generate `m->vheight` on the `(w+1)×(h+1)` vertex grid for maps `w >= 32 && h >= 32`:
  - Valley envelope rising smoothly with distance from `river_center_x`: river-touching vertices = `0.0f`; near-bank floodplains `0.8..1.8f`; Vinohrady urban terrace zone `2.0..3.6f`; mid-countryside rolling hills `2.5..5.6f`; western/eastern commanding flank ridges `5.5..8.0f` modulated by multi-octave fBm + directional ridge crests.
  - Run 4 weighted Laplacian smoothing passes on `vheight` keeping river-touching vertices at `0.0f`, bridge deck vertices at `1.0f`, and depot staging pad vertices at `1.0f`.
  - Quantize `m->height[idx] = clamp(lroundf(avg_4_corners), 0, MAP_MAX_HEIGHT)` (keeping water = `0`, bridges/depots = `1`).
  - Run road/bridge/riverbank `|dh| <= 1` ramp enforcement (plus smooth vertex re-sync on clamped tiles) while keeping natural rocky bluffs (`|dh| >= 2`) only on steep highland `TERRAIN_ROCK` outcrops away from roads/riverbanks.
- After Section 5 building placement:
  - Add narrow rural dirt tracks (`TERRAIN_ROAD` / `TERRAIN_SAND` mixed footpath) linking northern & southern cottages/barns to main roads.
  - Re-flatten every placed building's `(w+1)×(h+1)` vertex ring in `vheight` to `(float)h0` so hillside buildings sit flush on terraced foundations.
  - Scatter landscape micro-props by biome & elevation (never overwriting roads/depots/buildings/existing props):
    - `PROP_BRIDGE_POST` flanking bridge entrances (`rx ± 3`, `by ± 2`).
    - `PROP_HAYSTACK` beside rural cottages & barns.
    - `PROP_STONE_WALL` along terraced Vinohrady edges & mid-hill contours (`h = 2..4`).
    - `PROP_LOG` along forest margins and clearings.
    - `PROP_BOULDER` near rocky outcrops, river bends, and steep slopes (`h >= 3` or near `TERRAIN_ROCK`).
    - `PROP_TALL_GRASS` generously scattered across open meadows and rolling grass hills.
  - Call `map_recompute_shadows(m)` before resetting `m->generation = 1u; m->light_generation = 1u;`.

- [ ] **Step 4: Run `make test` to verify all invariants pass**

Run: `make test`
Expected: PASS on all tests including `test_m3ap_demo_height_invariants_and_raycast`, `test_demo_landscape_detail_props`, and frozen-river crossing.

- [ ] **Step 5: Commit**

```bash
git add src/map.c tests/test_engine.c
git commit -m "feat: generate smooth multi-octave 0..8 rolling topography and detailed landscape props"
```

---

### Task 3: Procedural `24×24` Opaque Square Mesh Textures & Landscape Prop Sprites

**Files:**
- Modify: `src/atlas.h:190-200`
- Modify: `src/atlas.c:2135-2148` (plus new procedural drawing helpers)
- Test: `tests/test_engine.c:950-975`

**Interfaces:**
- Consumes: Existing `atlas_t`, `register_rect`, `put_px`, `shade_rgb`, `hash2d` in `src/atlas.c`.
- Produces:
  - 33 opaque `24×24` mesh terrain texture IDs (`SPR_MESH_GRASS0..3`, `SPR_MESH_MUD0..2`, `SPR_MESH_SAND0..2`, `SPR_MESH_ROAD0..3`, `SPR_MESH_DEPOT`, `SPR_MESH_FOREST0..2`, `SPR_MESH_RUBBLE0..2`, `SPR_MESH_WATER0..1`, `SPR_MESH_ICE0..1`, `SPR_MESH_TRENCH_PIT`, `SPR_MESH_TRENCH_NS`, `SPR_MESH_TRENCH_EW`, `SPR_MESH_TRENCH_HUB`, `SPR_MESH_SLOPE_EARTH`, `SPR_MESH_SLOPE_ROCK`, `SPR_MESH_CLIFF_EARTH`, `SPR_MESH_CLIFF_STONE`) packed in `y = 622..674` (19 in row 1, 14 in row 2).
  - 9 new landscape prop sprite IDs (`SPR_PROP_BOULDER0/1`, `SPR_PROP_LOG0/1`, `SPR_PROP_TALL_GRASS0/1`, `SPR_PROP_HAYSTACK`, `SPR_PROP_STONE_WALL`, `SPR_PROP_BRIDGE_POST`) packed in `y = 682..710`.

- [ ] **Step 1: Add failing atlas assertions in `test_atlas_integrity` (`tests/test_engine.c`)**

Before the pairwise non-overlap loop in `test_atlas_integrity`, verify:
- Every `id` from `SPR_MESH_GRASS0` through `SPR_MESH_CLIFF_STONE` has `pw == 24`, `ph == 24`, `py >= 622`, `py + ph <= 680`, and **every pixel `(x, y)` inside `[px..px+23] × [py..py+23]` has `(pixel >> 24) == 255u`** (100% opaque, zero hairline cracks).
- All 9 new `SPR_PROP_*` sprites have expected dimensions (`16×12`, `18×10`, `16×10`, `18×14`, `22×12`, `8×12`), lie within `y = 680..720`, and contain non-zero opaque pixels.
- Existing pairwise non-overlap loop automatically verifies zero collisions across all `SPR_COUNT`.

- [ ] **Step 2: Run `make test` to verify compilation failure**

Run: `make test`
Expected: FAIL with undeclared `SPR_MESH_GRASS0`, `SPR_PROP_BOULDER0`, etc.

- [ ] **Step 3: Implement `SPR_MESH_*` and new `SPR_PROP_*` generators in `src/atlas.h` and `src/atlas.c`**

1. Append the 33 `SPR_MESH_*` and 9 `SPR_PROP_*` enum entries before `SPR_COUNT` in `src/atlas.h`.
2. In `src/atlas.c`, add `draw_mesh_terrain_tile(atlas_t* a, sprite_id_t id, int ox, int oy, int kind, uint32_t salt)` filling all `24×24` pixels (`alpha = 255`) with rich, somber, non-repeating procedural pixel art aligned cleanly to isometric tile `(u, v)` axes (grass blades + clover + wildflowers + fallow furrows, wet mud wheel ruts + puddles, gravel/pebble sand, cobble/asphalt/cart-track/bridge roads, concrete hazard depot pad, pine-needle/moss/leaf forest humus, brick/stone rubble, water current/ripples, fractured/snowy ice, duckboard trenches along `u`/`v`/hub/pit, stratified hillside clay/scree slope tiles, and earth/masonry cliff-face textures).
3. Add `draw_landscape_detail_props(atlas_t* a, int ox, int oy)` drawing crisp outlined pixel-art sprites for mossy boulders (2 variants), fallen logs (2 variants), meadow tall grass/heather tufts (2 variants), rural haystack, low mossy fieldstone terrace wall, and timber/stone bridge post.
4. Invoke both at the end of `atlas_generate` in rows `y = 622` (19 tiles), `y = 648` (14 tiles), and `y = 682` (9 props).

- [ ] **Step 4: Run `make test` to verify 100% opacity and zero overlap**

Run: `make test`
Expected: PASS (`test_atlas_integrity` passes all checks including full 24×24 opacity and zero pairwise overlap).

- [ ] **Step 5: Commit**

```bash
git add src/atlas.h src/atlas.c tests/test_engine.c
git commit -m "feat: add 33 opaque 24x24 mesh terrain textures and 9 landscape detail prop sprites to atlas"
```

---

### Task 4: Smooth 3D Terrain Mesh Shader, Hillshading, Cast Shadows, Cliff Skirts & Smooth `[Y]` Sculpting

**Files:**
- Create: `src/terrain.glsl`
- Create (generated via `sokol-shdc`): `src/terrain.glsl.h`
- Modify: `Makefile:20-26`
- Modify: `src/render.h:15-66`
- Modify: `src/render.c:1-60,155-300,325-490,1030-1180,1410-1522`
- Modify: `src/main.c:325-350,480-520`

**Interfaces:**
- Consumes: `ISO_ELEV_STEP`, `MAP_MAX_HEIGHT`, `map_tile_corner_heights`, `map_get_height_at`, `map_sculpt_height`, `map_recompute_shadows`, `map_t::vheight`, `map_t::vshadow`, `map_t::light_generation`, `SPR_MESH_*`, `SPR_PROP_BOULDER0..SPR_PROP_BRIDGE_POST`.
- Produces:
  - Compiled `src/terrain.glsl.h` (`terrain_terrain_shader_desc`, `UB_terrain_vs_params`, `ATTR_terrain_terrain_pos/uv/color`, `VIEW_terrain_tex`, `SMP_terrain_smp`)
  - Smooth sloped 3D terrain rendering with WNW hillshading, cast hill shadows, building/tree contact shadows, biome blending, steep-slope scree, cliff/abutment skirts, terrain-hugging `[G]` grid, and smooth `[Y]` brush sculpting.

- [ ] **Step 1: Write `src/terrain.glsl`, update `Makefile`, and compile `src/terrain.glsl.h`**

Write `src/terrain.glsl` (`@module terrain`, `@vs vs` projecting `(pos - cam_pos) * cam_zoom + viewport * 0.5` to NDC, forwarding `v_uv` and `v_color`; `@fs fs` sampling `tex`/`smp` * `v_color`). Update `Makefile` `shader` target and `iso-sokol` prerequisites to build `src/terrain.glsl.h`.
Run: `make shader`
Expected: `src/terrain.glsl.h` generated cleanly with exit code 0.

- [ ] **Step 2: Add terrain mesh pipeline and buffers in `src/render.h` and `src/render.c`**

1. `src/render.h`: define `RENDER_MAX_TERRAIN_VERTS 131072`, `RENDER_MAX_TERRAIN_INDICES 262144`, `terrain_vtx_t { float x, y, u, v; uint32_t color; }`, and add `terrain_pip`, `terrain_vb`, `terrain_ib`, `terrain_verts[]`, `terrain_indices[]`, `terrain_vert_count`, `terrain_idx_count` to `render_state_t`.
2. `src/render.c`:
   - Initialize and destroy `terrain_vb` (`write_transient = true`), `terrain_ib` (`index_buffer = true, write_transient = true`), and `terrain_pip` (`SG_INDEXTYPE_UINT32`, `terrain_terrain_shader_desc`) in `render_init` / `render_shutdown`.
   - Update `prop_sprite_id` to map `PROP_BOULDER`, `PROP_LOG`, `PROP_TALL_GRASS`, `PROP_HAYSTACK`, `PROP_STONE_WALL`, `PROP_BRIDGE_POST` to their new `SPR_PROP_*` sprites.
   - Implement `mesh_tile_sprite(const map_t* m, int tx, int ty, const float ch[4], uint32_t* out_tint)` selecting the `24×24` `SPR_MESH_*` texture (including neighbor-connected trenches, bridge paving on road-adjacent-to-water, and auto-switching natural `GRASS`/`SAND`/`MUD` to `SPR_MESH_SLOPE_EARTH`/`SPR_MESH_SLOPE_ROCK` when `max_c - min_c > 1.15f`).
   - Implement per-vertex lighting helper `compute_vertex_color(...)`:
     - Central-difference 3D normal `(dhdx, dhdy)` with `k_slope = 0.90f` dotted with world-space screen-WNW sun `L = normalize(-0.74f, +0.28f, 0.61f)` -> warm highlight on sunlit SW/NW slopes (`~1.22×`), cool slate shadow on SE slopes (`~0.68×`).
     - Concavity valley AO + subtle height lift (`0.92..1.10×`).
     - Multiply by `m->vshadow[vidx]` (cast hill shadow).
     - Subtle ground contact shadow (`-10..16%`) adjacent to active buildings or standing trees (stronger on screen-ESE shadow side `+x, -y`).
     - Gentle per-vertex biome tint blend across natural neighbors (`GRASS`/`SAND`/`MUD`/`FOREST`) and shoreline depth + animated wave shimmer (`view->anim_time`) on liquid `TERRAIN_WATER`.
     - Apply frost tint and 3-state FOW shading (`FOG_UNEXPLORED`/`FOG_EXPLORED`/`FOG_VISIBLE`).
   - In `render_frame`:
     - Increase `iso_visible_tile_bounds` padding from `6` to `10`.
     - Emit each visible tile `(tx, ty)` back-to-front into `terrain_verts` / `terrain_indices`:
       - Emit vertex-matched shaded cliff/abutment quads (`SPR_MESH_CLIFF_EARTH` or `SPR_MESH_CLIFF_STONE`, lit on SW side, darkened on SE side) whenever SW (`ty+1`) or SE (`tx+1`) corner heights exceed the adjacent tile's matching corners by `> 0.08f`.
       - Emit 4-triangle center-fan (`5` verts, `12` indices) using half-texel inset UVs inside the `24×24` `SPR_MESH_*` tile.
     - Keep Layer 1 (craters, decals, flat props) and Layer 2 (depth-sorted rocks, trees, all new micro-props, buildings, units, particles) and Layer 3 (drones, CAS) cleanly drawn on top of the terrain mesh!
     - Upload `terrain_vb` & `terrain_ib` via `sg_write_buffer_transient` and draw `terrain_pip` first inside `sg_begin_pass`, before the world sprite batch.
   - Update `[G]` grid in `draw_overlays` to trace each tile's exact `map_tile_corner_heights` edges (`NW->NE`, `NW->SW`).

- [ ] **Step 3: Wire smooth `[Y]` brush & lazy shadow sync in `src/main.c`**

1. In `paint_elev_at_screen`: call `map_sculpt_height(&g_app->map, tx, ty, (delta > 0) ? 0.65f : -0.65f)`.
2. In `frame()` right before `render_frame`: `if (g_app->map.light_generation != g_app->map.generation) map_recompute_shadows(&g_app->map);`.

- [ ] **Step 4: Build both GLES3 & GLCore, run full test suite, benchmark, and smoke run**

Run:
```bash
make test && make bench && make clean && make BACKEND=glcore iso-sokol && make clean && make BACKEND=gles3 iso-sokol && ./iso-sokol --smoke-frames 30 --no-audio
```
(If headless without X display, run smoke test under `xvfb-run -a` or verify X11 display.)
Expected:
- `make test`: 100% PASS, 0 ASan/UBSan errors.
- `make bench`: 500 units `< 3.0 ms/tick`, 1000 units `< 8.5 ms/tick`.
- Both `glcore` and `gles3` builds succeed with 0 compiler warnings.
- Smoke test prints `SMOKE OK ... slog_errors=0`.

- [ ] **Step 5: Commit**

```bash
git add src/terrain.glsl src/terrain.glsl.h Makefile src/render.h src/render.c src/main.c
git commit -m "feat: render smooth 3D sloped terrain mesh with hillshading, cast shadows, and cliff skirts"
```
