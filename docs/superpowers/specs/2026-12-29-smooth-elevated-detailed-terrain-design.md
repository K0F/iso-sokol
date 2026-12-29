# Smooth, Elevated & Detailed 3D Terrain Mesh (Slopes, Shadows & Rich Landscape) Design

**Status:** Approved by user (`ok`, 2026-12-29)
**Scope:** Replace flat stepped `32×16` terrain tiles (`0..3`, max `18 px`) with a continuous vertex-elevated 3D isometric terrain mesh (`0..8`, max `52 px`), directional NW hillshading + precomputed cast heightfield shadows, opaque `24×24` square terrain textures, automatic steep-slope scree/earth exposure, smooth biome edge blending, and richer landscape micro-props packed into the unused `y = 622..1024` region of the `512×1024` atlas.

## 1. Intent & Why
The user requested smoother terrain, significantly greater vertical elevation with visible slopes and shadows (`make terrain more smooth more elevated`, `landscape more detailed`, `vyhladit se sklony a stiny`). Today `iso-sokol` renders every tile as a flat horizontal diamond with a hard `6 px` vertical cliff wall at every 1-level change, caps elevation at `3` (`18 px` max relief across a `128×128` map), and uses sharp rectangular shelves plus single-tile forest/rock height spikes in `map_generate_demo`. Upgrading to a continuous vertex-elevated terrain mesh with 3D hillshading, cast ridge shadows, taller multi-octave rolling topography, higher-density square tile textures, and natural landscape scatter turns the battlefield into a readable, dramatic 3D landscape while preserving the crisp pixel-art aesthetic and every tactical elevation rule.

## 2. Approaches Considered
1. **Continuous Vertex-Elevated 3D Terrain Mesh (`terrain.glsl`) + Smooth Rolling Relief (`0..8`) + Cast Shadows + Rich `24×24` Textures & Micro-Props (CHOSEN):**
   - Renders each tile as a 4-triangle center-fan over continuous corner heights `vheight[(w+1)×(h+1)]` through a lightweight Sokol shader (`terrain.glsl`) sampling `24×24` opaque pixel-art textures (`SG_FILTER_NEAREST`) from the existing `512×1024` atlas.
   - Delivers truly smooth rolling slopes, directional WNW 3D hillshading, real precomputed cast hill shadows, taller hills (`52 px` span), organic biome blending, and double the per-tile texture pixel density — in a single GPU draw call and zero per-frame heap allocations.
2. **Pure 2D Stepped-Tile Expansion with Fixed Sloped Ramp Sprites (REJECTED):**
   - Keeps only `sprite.glsl` and adds ~14 fixed OpenTTD/RA2-style ramp sprites, but quantizes slopes into rigid 1-tile archetypes and cannot produce smooth continuous rolling curvature, per-vertex 3D hillshading, or soft cast ridge shadows.

## 3. Goals, Non-Goals & Anti-Goals
- **Goals:**
  - **Smooth continuous slopes:** Adjacent tiles with `|dh| <= 1` share continuous floating-point corner heights (`vheight`), rendered as a 4-triangle center-fan (`NW, NE, SE, SW, C`) so saddle tiles never fold asymmetrically and slopes are 100% crack-free.
  - **Higher elevation relief:** Expand `MAP_MAX_HEIGHT` from `3u` to `8u` and `ISO_ELEV_STEP` from `6.0f` to `6.5f` (`52.0 px` max vertical span, ~2.9× higher than today). Because `2 * ISO_HALF_H - 2 * ISO_ELEV_STEP = 16.0 - 13.0 = 3.0 px > 0`, even the steepest traversable `+1/+1` back-facing diagonal ramp stays strictly positive and never collapses or inverts.
  - **Slopes & shadows:** Per-vertex 3D normal hillshading from a true screen-WNW overcast sun (world-space direction `L = normalize(-0.74f, +0.28f, 0.61f)`, projecting to screen WNW so left/SW faces catch warm light and right/SE faces drop into cool shadow, matching existing buildings, cliffs, and drone/aircraft shadows), valley ambient occlusion, precomputed raymarched heightfield cast shadows `vshadow` (rebuilt only when `m->generation` changes, `0 ms/frame`), soft ground contact shadows around buildings and standing trees, and automatic steep-slope rock/earth texture transition.
  - **Detailed landscape:** New `24×24` opaque square terrain textures (`576 px` vs `256 px` per tile) with meadow wildflowers, fallow furrows, wet mud ruts, gravel shoals, weathered cobbles, pine-needle humus, shallow/deep river water, cracked ice, connected trenches, steep slope scree, and cliff faces; smooth per-vertex biome edge color blending; rural dirt tracks; and 6 new landscape micro-props (`PROP_BOULDER`, `PROP_LOG`, `PROP_TALL_GRASS`, `PROP_HAYSTACK`, `PROP_STONE_WALL`, `PROP_BRIDGE_POST`).
  - **Exact gameplay/rendering parity:** `map_get_height_at` evaluates the exact 4-triangle center-fan height used by the GPU mesh; `map_screen_to_world_h` raycasts accurately onto `0..8` slopes/peaks; `[G]` grid conforms to corner heights; `[Y]` brush smoothly sculpts rolling hills (`map_sculpt_height`).
- **Non-Goals:**
  - Dynamic moving sun / real-time time-of-day shadow animation (sun remains fixed WNW matching all building and rock sprites).
  - Tunnels, concave overhangs, multi-level bridges, or changing the `|dh| <= 1` traversability / `|dh| >= 2` cliff gameplay rules.
  - Changing the Layer 1/Layer 2 instanced sprite renderer for units, decals, props, or buildings.
- **Anti-Goals:**
  - Breaking existing M1–M3B-1 invariants (`test_atlas_integrity` rect coordinates in `y = 0..616`, `map_init` zeroing, frozen river crossings, flat building pads, A\* admissibility, FOW/LOS invariants). Note: `test_m3ap_demo_height_invariants_and_raycast` (`tests/test_engine.c:2434`) currently allocates a fixed `int h_counts[4]` stack array and must be updated to `int h_counts[MAP_MAX_HEIGHT + 1]` with expanded highland assertions (`h >= 4`, `max_h >= 6`) alongside the valley/urban tier checks.
  - Creating hairline alpha cracks between tiles, inverted back-slopes, tilted water surfaces, floating/sinking buildings, or terrain clipping unit treads/feet.
  - Introducing per-frame or per-tick heap allocations or regressing below `3.0 ms/tick` @ 500 units, `8.5 ms/tick` @ 1000 units, or 60 FPS on Intel HD 3000 (`GLES3`).

## 4. Constraints
- C11 zero-dependency codebase (`-std=c11 -Wall -Wextra`), supporting both `SOKOL_GLES3` (default, Intel HD 3000) and `SOKOL_GLCORE`.
- Shader compilation via `~/.local/bin/sokol-shdc` (`glsl410:glsl300es`).
- Single `512×1024` RGBA8 sprite atlas with `SG_FILTER_NEAREST`; all existing sprite rectangles (`y <= 620`) remain byte-for-byte intact in layout and dimensions.
- `map_t` is always heap-allocated (inside `app_state_t` or `calloc` in tests), never stack-allocated.
- `render_frame` keeps its `const map_t* m` signature; shadow recomputation runs before `render_frame` (and inside `map_generate_demo` / `map_sculpt_height`).

## 5. Architecture & Key Specifications

### 5.1 Projection & Vertical Scale (`src/iso.h`)
- Set `#define ISO_ELEV_STEP 6.5f`.
- Keep `ISO_TILE_W = 32.0f`, `ISO_TILE_H = 16.0f`, `ISO_HALF_W = 16.0f`, `ISO_HALF_H = 8.0f`, `iso_world_to_screen`, and `iso_world_to_screen_h` unchanged in signature.

### 5.2 Continuous Heightfield, Cliffs, Shadows & Props (`src/map.h`, `src/map.c`)
- `#define MAP_MAX_HEIGHT 8u`
- `#define MAP_MAX_VERTS ((MAP_MAX_W + 1) * (MAP_MAX_H + 1))`
- Extend `map_t` with:
  - `float vheight[MAP_MAX_VERTS];` — continuous corner elevation in `[0.0f, (float)MAP_MAX_HEIGHT]`, indexed as `vy * (m->w + 1) + vx` (`0 <= vx <= m->w`, `0 <= vy <= m->h`).
  - `float vshadow[MAP_MAX_VERTS];` — precomputed soft cast-shadow factor in `[0.62f, 1.0f]`, indexed identically.
  - `uint32_t light_generation;` — last `m->generation` for which `vshadow` was computed (`0` when stale).
- Extend `map_prop_t`:
  - `PROP_BOULDER = 16` (durable mossy hillside fieldstones; inf cover `0.68` dmg / `0.70` supp)
  - `PROP_LOG = 17` (destructible fallen log, hp 35; cover `0.65` / `0.68`)
  - `PROP_TALL_GRASS = 18` (destructible meadow grass/heather tuft, hp 10; cover `0.85` / `0.85`)
  - `PROP_HAYSTACK = 19` (destructible rural haystack, hp 30; cover `0.60` / `0.62`)
  - `PROP_STONE_WALL = 20` (destructible low fieldstone terrace wall, hp 65 -> `PROP_RUINED_WALL`; cover `0.55` / `0.58`)
  - `PROP_BRIDGE_POST = 21` (destructible bridge side bollard, hp 25; scenic, no extra cover)
- **Per-tile corner height resolution (`map_tile_corner_heights`):**
  - `void map_tile_corner_heights(const map_t* m, int tx, int ty, float out_h[4]);` (`0=NW, 1=NE, 2=SE, 3=SW`).
  - Rules (using **edge-connected equivalence classes** around each corner so mixed ramp+cliff corners like `{0,0,1,2}` never tear `|dh| == 1` edges):
    1. Out of bounds: all `0.0f`.
    2. `TERRAIN_WATER`: all `0.0f` (flat river surface).
    3. Active building tile (`m->bldg_at[idx] >= 0`): all `(float)m->height[idx]` (level building foundation).
    4. Otherwise, for each of the 4 corners `(vx, vy)` surrounded by up to 4 tiles in cyclic 2×2 order `T[0]=(vx-1,vy-1), T[1]=(vx,vy-1), T[2]=(vx,vy), T[3]=(vx-1,vy)`:
       - Define edge-link compatibility between two orthogonally adjacent in-bounds tiles `A` and `B` touching `(vx, vy)`: they are **linked** iff:
         - `abs((int)m->height[A] - (int)m->height[B]) <= 1`, AND
         - neither is a bridge/road edge across water: `!((tA == TERRAIN_ROAD || tA == TERRAIN_DEPOT) && tB == TERRAIN_WATER)` and `!((tB == TERRAIN_ROAD || tB == TERRAIN_DEPOT) && tA == TERRAIN_WATER)`.
       - Compute the **connected component** `C` of `(tx, ty)` among the 4 corner tiles via those links (BFS/union over 4 nodes).
       - Evaluate `C` in priority order:
         1. If any tile in `C` is `TERRAIN_WATER`: return `0.0f` (natural riverbanks slope smoothly down to water level `0.0f` with zero shoreline step and exact C0 frozen-river continuity; bridge decks `ROAD`/`DEPOT` are unlinked from `WATER`, stay at `1.0f`, and naturally form stone bridge abutments against the sloping bank).
         2. Else if any tile in `C` has an active building (`bldg_at >= 0`): return `(float)m->height[bldg_tile]` (or average of buildings in `C` if multiple), ensuring zero cracks around building pads.
         3. Else if `C` contains **all** in-bounds tiles touching `(vx, vy)` (i.e. no cliff discontinuity or bridge/water split at this corner, including mixed ramp corners `{0,0,1,2}` where the cliff tapers smoothly into the ramp): return `m->vheight[vy * (m->w + 1) + vx]` directly (exact shared vertex).
         4. Else (`C` is split from another component by a true `|dh| >= 2` cliff or bridge-over-water edge): return the average of `(float)m->height` over the tiles in `C` (keeping upper cliff rims and bridge decks crisp and lower valley floors crisp, so `render.c` stitches the exact height gap with a shaded cliff/abutment quad).
- **Exact mesh-aligned surface query (`map_get_height_at`):**
  - Calls `map_tile_corner_heights(m, tx, ty, ch)`, computes `hc = 0.25f * (ch[0] + ch[1] + ch[2] + ch[3])`, and evaluates barycentric interpolation on whichever of the 4 center-fan triangles `(NW,NE,C)`, `(NE,SE,C)`, `(SE,SW,C)`, `(SW,NW,C)` contains `(fx, fy) = (wx - tx, wy - ty)`.
  - Guarantees C0 continuity across all `|dh| <= 1` edges (including natural riverbanks and mixed ramp+cliff corners) and exact 0.00 px alignment between rendered mesh and units/decals/props/overlays.
- **Vertex synchronization on discrete edits:**
  - `map_init` zeroes `height`, `vheight`, sets `vshadow` to `1.0f`, and sets `light_generation = m->generation`.
  - `map_set_height`, `map_set_terrain`, and `map_add_building` synchronize affected corner vertices in `vheight`: any vertex touching `TERRAIN_WATER` (without a bridge/depot override) is pinned to `0.0f`; any vertex touching an active building is pinned to `base_h`; all other affected vertices average their surrounding tile heights, and `m->generation++` marks shadows stale.
  - New `void map_sculpt_height(map_t* m, int tx, int ty, float delta);` smoothly adds `delta * weight(r)` to `vheight` in a radial `r <= 2.2` kernel (skipping vertices touching any `TERRAIN_WATER` tile or active building tile), clamps to `[0, MAP_MAX_HEIGHT]`, updates discrete `m->height[idx]` from the rounded average of each tile's 4 corners (preserving water = `0` and active buildings), bumps `m->generation++`, and recomputes shadows.
- **Precomputed cast hill shadows (`map_recompute_shadows`):**
  - `void map_recompute_shadows(map_t* m);`
  - Marches from each vertex `(vx, vy)` for `s = 1..14` along the true screen-WNW sun ray in world tile coordinates `(-0.94f, +0.34f)` (projecting to screen WNW `(-20.5, -4.8)`, casting shadows screen-ESE to match existing building, cliff, drone, and aircraft lighting) with elevation slope `tan_sun = 0.34f` levels/tile, sampling bilinear `vheight`.
  - Tracks maximum horizon excess `occl = max_s(sample_h - (vh0 + s * tan_sun))`, maps `raw = 1.0f - clamp(occl * 0.42f, 0.0f, 0.38f)` (range `[0.62f, 1.0f]`), applies 1 pass of 3×3 smoothing for soft overcast penumbra, stores in `m->vshadow[]`, and sets `m->light_generation = m->generation`.
- **3D cursor raycast (`map_screen_to_world_h`):**
  - Marches `fh` from `(float)MAP_MAX_HEIGHT` down to `0.0f` in `0.20f` steps; on first hit where `map_in_bounds` and `map_get_height_at(m, wp.x, wp.y) >= fh - 0.01f`, runs 4 steps of binary refinement between `[fh, min(fh + 0.20f, MAP_MAX_HEIGHT)]` to pinpoint the intersection on sloped surfaces and tall peaks.
- **Demo map topography & detailed landscape (`map_generate_demo`):**
  - Replaces the old rectangular box + forest/rock `+1` spikes with 3-octave cosine-interpolated value noise + broad valley-to-flank ridge profile on `vheight`:
    - River channel: `0.0f` (all vertices touching `TERRAIN_WATER` pinned to `0.0f` except bridge deck override)
    - Floodplains, banks & bridges: `0.8..1.8f` (bridges leveled at `1.0f`)
    - Vinohrady urban river hills: `2.0..3.8f` (with building pads flattened cleanly after placement)
    - Mid-countryside rolling hills & saddles: `2.5..5.5f`
    - Commanding western/eastern flank ridges: `5.5..8.0f`
  - Target height distribution on `128×128` demo map preserves all valley/urban tiers (`h=0 > 200`, `h=1 > 1500`, `h=2 > 1000`, `h=3 > 500`) while populating broad elevated terrain (`h >= 4 > 2000`, `h >= 6 > 300`, `max_h >= 6`).
  - Runs 4 weighted Laplacian smoothing passes on `vheight` (holding river-touching vertices at `0.0f`, bridge decks at `1.0f`, and depot staging pads at `1.0f`), quantizes `m->height[idx]`, and enforces `|dh| <= 1` along all roads, bridges, and riverbanks (preserving frozen-river crossing and full connectivity) while allowing occasional dramatic `|dh| >= 2` rocky cliff scarps on high outcrops away from roads.
  - Adds secondary rural dirt tracks connecting cottages/barns to main roads, and populates the 6 new micro-props by biome & elevation (`PROP_BOULDER` on rocky hillsides/banks, `PROP_LOG` in forest clearings, `PROP_TALL_GRASS` across meadows/hills, `PROP_HAYSTACK` near barns/cottages, `PROP_STONE_WALL` along terraced village/hill edges, `PROP_BRIDGE_POST` flanking bridge edges).
  - Finishes by flattening all placed building vertex rings and calling `map_recompute_shadows(m)`.

### 5.3 Simulation & Combat Parity (`src/units.c`)
- In `units_update_fog`, cap height vision bonus to `fminf((float)sh * 0.50f, 3.5f)` so `h = 0..8` peaks reward reconnaissance without revealing half the map.
- Extend vehicle prop-crushing and explosive blast prop-damage checks to handle `PROP_LOG`, `PROP_TALL_GRASS`, `PROP_HAYSTACK`, `PROP_STONE_WALL`, and `PROP_BRIDGE_POST` (leaving `PROP_BOULDER` durable against rifle/vehicle crush).

### 5.4 Procedural Atlas Additions (`src/atlas.h`, `src/atlas.c`)
- Preserve every existing sprite rectangle in `y = 0..620` untouched.
- Pack 33 opaque `24×24` square terrain textures (`26 px` stride, 19/row: 19 in `y = 622..646`, 14 in `y = 648..672`) in `y = 622..674`:
  - `SPR_MESH_GRASS0..3`, `SPR_MESH_MUD0..2`, `SPR_MESH_SAND0..2`, `SPR_MESH_ROAD0..3`, `SPR_MESH_DEPOT`, `SPR_MESH_FOREST0..2`, `SPR_MESH_RUBBLE0..2`, `SPR_MESH_WATER0..1`, `SPR_MESH_ICE0..1`, `SPR_MESH_TRENCH_PIT`, `SPR_MESH_TRENCH_NS`, `SPR_MESH_TRENCH_EW`, `SPR_MESH_TRENCH_HUB`, `SPR_MESH_SLOPE_EARTH`, `SPR_MESH_SLOPE_ROCK`, `SPR_MESH_CLIFF_EARTH`, `SPR_MESH_CLIFF_STONE`.
  - Every `SPR_MESH_*` texture is 100% opaque (`alpha = 255`) with rich natural pixel detail (tufts, wildflowers, fallow furrows, ruts, pebbles, cobbles, pine needles, water ripples, ice cracks, duckboards, stratified rock/clay).
- Pack 9 new landscape detail prop sprites in `y = 682..710`:
  - `SPR_PROP_BOULDER0/1` (`16×12`), `SPR_PROP_LOG0/1` (`18×10`), `SPR_PROP_TALL_GRASS0/1` (`16×10`), `SPR_PROP_HAYSTACK` (`18×14`), `SPR_PROP_STONE_WALL` (`22×12`), `SPR_PROP_BRIDGE_POST` (`8×12`).

### 5.5 Smooth Terrain Shader & Renderer (`src/terrain.glsl`, `src/render.h`, `src/render.c`, `Makefile`)
- **`src/terrain.glsl` -> `src/terrain.glsl.h`:**
  - Vertex inputs: `pos` (`FLOAT2`, iso world px), `uv` (`FLOAT2`), `color` (`UBYTE4N`).
  - Uniform block `terrain_vs_params`: `viewport (vec2)`, `cam_pos (vec2)`, `cam_zoom (float)`, `_pad (float)`.
  - Fragment shader multiplies `texture(sampler2D(tex, smp), v_uv)` (`SG_FILTER_NEAREST`) by smoothly interpolated `v_color`.
- **`src/render.h` & `src/render.c`:**
  - Add `terrain_vtx_t` (`20 bytes`), `terrain_pip`, transient `terrain_vb` (`RENDER_MAX_TERRAIN_VERTS = 131072`), transient `terrain_ib` (`RENDER_MAX_TERRAIN_INDICES = 262144`, `SG_INDEXTYPE_UINT32`).
  - Increase `iso_visible_tile_bounds` padding from `6` to `10` so elevated `h = 8` hills near the bottom screen edge never clip prematurely.
  - Per-vertex lighting & shading helper:
    - Computes 3D normal from central differences of `vheight` (`k_slope = 0.90f`), dots with world-space sun vector `L = normalize(-0.74f, +0.28f, 0.61f)` (true screen WNW, lighting SW/left slopes warm up to `~1.22×` and shading SE/right slopes cool slate down to `~0.68×`, consistent with existing building, cliff, drone, and aircraft shadows).
    - Adds local concavity valley AO + gentle height lift (`0.92..1.10×`).
    - Multiplies by precomputed cast hill shadow `m->vshadow[vidx]`.
    - Adds subtle ground contact shadow (`-10..16%`) on vertices adjacent to active buildings or standing trees (stronger on the screen-ESE shadow side `+x, -y`).
    - Blends subtle per-vertex color modulation across bordering natural biomes (grass/sand/mud/forest) to soften diamond seams; applies shoreline depth shading + gentle animated wave highlight on liquid water.
    - Applies frost tint and 3-state FOW darkening per vertex.
  - For each visible tile `(tx, ty)` back-to-front:
    - Resolves `ch[4]` via `map_tile_corner_heights` and center height `hc`.
    - Selects `SPR_MESH_*` texture; automatically switches steep natural slopes (`max(|dhdx|, |dhdy|) > 0.72f` or `max_corner - min_corner > 1.15f`) on grass/sand/mud to `SPR_MESH_SLOPE_EARTH` / `SPR_MESH_SLOPE_ROCK` for natural exposed hillside detail.
    - Emits shaded cliff-face quads (`SPR_MESH_CLIFF_EARTH` or `SPR_MESH_CLIFF_STONE`) along SW (`ty+1`) and SE (`tx+1`) edges whenever tile corner height exceeds the adjacent neighbor's matching corner height by `> 0.08f` (true `|dh| >= 2` cliffs and bridge embankments over water).
    - Emits the 4-triangle center-fan (`5` verts, `12` indices) with half-texel UV inset inside the `24×24` square tile so neighboring atlas texels never bleed.
  - Draw pass order stays strictly layered:
    1. `terrain_pip` (smooth 3D terrain mesh + cliff skirts)
    2. `pip` (Layer 1 decals & flat props -> Layer 2 depth-sorted standing rocks/trees/new micro-props/buildings/units/particles -> Layer 3 drones/CAS)
    3. `sgl_draw()` (smooth-terrain-conforming `[G]` grid, range rings, A\* paths, tracers, weather, marquee)
    4. `pip` (screen-space HUD)
- **`src/main.c`:**
  - `[Y]` brush calls `map_sculpt_height(&g_app->map, tx, ty, delta > 0 ? +0.65f : -0.65f)` (allowing continuous dragging across tiles to sculpt smooth hills).
  - Before `render_frame`, checks `if (g_app->map.light_generation != g_app->map.generation) map_recompute_shadows(&g_app->map);`.

### 5.6 What Is Left to the Builder
- Exact procedural pixel-art drawing details inside each `24×24` `SPR_MESH_*` tile and the 6 new micro-prop sprites, keeping the existing somber Eastern-Front / Central-European muted palette.
- Exact noise seed frequencies and smoothing weights in `map_generate_demo` provided the topography satisfies all height distribution (`max_h >= 6`, all tiers represented, smooth average slope, zero cliff breaks on roads/bridges/frozen-river approaches) and visual clarity goals.
- Exact color coefficients for NW warm sun vs SE cool slate shadow tuning.
