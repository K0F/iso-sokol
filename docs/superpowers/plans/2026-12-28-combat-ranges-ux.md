# Milestone 2: Enemy Line, Ranges, Tank Tracks, Psychology, Animated Gore & SuperCollider Audio — Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans (preserving user's Native execution choice) to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Extend `~/src/iso-sokol` with an east-bank enemy line, water-crossing/rock-blocked shooting ranges & live combat, persistent tank tread tracks, Close-Combat-style battlefield psychology (`STEADY/PINNED/ROUTED`), animated tiny-pixel gore/wrecks, double-click same-unit selection, fading motion lines, and live SuperCollider UDP OSC audio for footsteps, treads, gunfire, and impacts.

**Architecture:** All simulation state (combat, psychology, `decals[4096]`, `particles[1024]`, `tracers[512]`, `audio_events[128]`) lives in zero-allocation flat pools inside `units.c`. Ground decals (tracks, expanding blood pools, 4-frame falling corpses, smoking wrecks) live in the `512×512` procedural atlas and render in a dedicated instanced batch strictly beneath shadows and living units. `src/osc_audio.c` drains `audio_events[]` into rate-limited spatialized UDP OSC packets consumed by `audio/iso_sokol_audio.scd`.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), GNU Make, Sokol `09558a10` (`SOKOL_GLES3` default / `SOKOL_GLCORE` optional), POSIX UDP sockets (`sys/socket.h`, `arpa/inet.h`), SuperCollider (`sclang` + `scsynth` via `pw-jack`), ASan+UBSan tests.

**Spec:** [2026-12-28-combat-ranges-ux-design.md](file:///home/kof/src/iso-sokol/docs/superpowers/specs/2026-12-28-combat-ranges-ux-design.md)

## Global Constraints

- Pure C11, zero external C libraries, zero per-tick/per-frame `malloc`/`free`, clean builds on both `BACKEND=gles3` and `BACKEND=glcore`.
- Exact weapon/range numerics: `UNIT_SOLDIER` range `5.5f`, cd `0.75f`, dmg `14.0f`, morale `-7.0f`, supp `+22.0f`; `UNIT_TANK` range `9.0f`, cd `2.10f`, dmg `58.0f`, morale `-24.0f`, supp `+55.0f` (+`25.0f` splash `<= 2.5`); `UNIT_SUPPLY` range `0.0f`, aura `2.5f`.
- Sight LOS (`astar_los_clear`): crosses `TERRAIN_WATER`, blocked ONLY by `TERRAIN_ROCK` or map OOB (including diagonal corners).
- Decals & particles: fixed ring buffers (`UNIT_MAX_DECALS 4096`, `UNIT_MAX_PARTICLES 1024`, `UNIT_MAX_TRACERS 512`, `UNIT_MAX_AUDIO_EVENTS 128`).
- `sgl_desc_t.max_vertices = 262144`, `max_commands = 8192`; `RENDER_MAX_INSTANCES = 49152` (headroom for terrain + 4096 decals + 1024 shadows/rings + 1024 units + 1024 particles).
- OSC UDP audio: non-blocking, safe when SuperCollider is not running, default `127.0.0.1:57120`, `--no-audio` disables socket emission, strict 4-byte OSC padding and big-endian floats/ints.

## Review Focus

1. **Shooting over water vs rock corners:** `astar_los_clear` allows fire over `TERRAIN_WATER` and blocks on `TERRAIN_ROCK` and exact diagonal rock pairs. *(Pinned in Task 1: `test_los_shoots_over_water_blocked_by_rock`)*
2. **Psychology state transitions (`STEADY ↔ PINNED ↔ ROUTED`) & ally death shock:** Sustained suppression pins soldiers (`0.32×` speed, prone pose), witnessing an ally die within `4.5` tiles drops morale, and tank/veteran proximity mitigates morale loss. *(Pinned in Task 1: `test_psychology_pinning_death_shock_and_aura`)*
3. **Tank tracks & animated gore ring buffers under sustained battle:** Moving tanks emit tracks on grass/sand/mud/road (never water), soldier deaths emit animated 4-frame corpses + 3-stage blood pools + ballistic blood particles, tank deaths emit smoking wrecks + sparks without overflowing ring buffers. *(Pinned in Task 1: `test_tracks_and_animated_gore_pools`)*
4. **OSC packet binary framing & rate limiting:** Encoded OSC messages are strictly 4-byte aligned with big-endian `int32`/`float32` payloads, and mass-army audio emission stays bounded under rate limits without blocking. *(Pinned in Task 4: `test_osc_packet_encoding_and_throttle`)*
5. **Ground decal Z-order & double-click isolation:** Tracks/blood/corpses draw strictly beneath shadows and living units; double-clicking selects only on-screen Faction-0 units of matching `kind` and never selects enemy Faction-1 units. *(Verified in Tasks 3 & 5 + Xvfb visual screenshot)*

---

### Task 1: Sight LOS, Enemy Line, Combat, Psychology, Tank Tracks, Animated Gore & Audio Event Ring (`astar.h/.c`, `units.h/.c`)

**Files:**
- Modify: `src/astar.h`, `src/astar.c`
- Modify: `src/units.h`, `src/units.c`
- Modify: `tests/test_engine.c`

**Interfaces:**
- Produces:
  - `src/astar.h`: `bool astar_los_clear(const map_t* m, float x0, float y0, float x1, float y1);`
  - `src/units.h`:
    - `UNIT_MAX_TRACERS 512`, `UNIT_MAX_DECALS 4096`, `UNIT_MAX_PARTICLES 1024`, `UNIT_MAX_AUDIO_EVENTS 128`, `UNIT_PATH_FADE_SEC 2.5f`
    - `typedef enum { PSYCH_STEADY=0, PSYCH_PINNED=1, PSYCH_ROUTED=2 } psych_state_t;`
    - `typedef enum { DECAL_TRACK=0, DECAL_BLOOD_POOL=1, DECAL_CORPSE=2, DECAL_WRECK=3 } decal_kind_t;`
    - `typedef enum { PARTICLE_BLOOD=0, PARTICLE_SPARK=1, PARTICLE_SMOKE=2 } particle_kind_t;`
    - `typedef enum { AUDIO_EVT_STEP=0, AUDIO_EVT_FIRE=1, AUDIO_EVT_HIT=2, AUDIO_EVT_PSYCH=3 } audio_evt_kind_t;`
    - Structs `tracer_t`, `decal_t` (`x, y, age, smoke_timer`, `kind, dir, faction, terrain, subtype`), `particle_t` (`x, y, z, vx, vy, vz, life, max_life`, `kind`, `uint32_t color`), `audio_event_t` (`wx, wy`, `kind, subtype, flag`).
    - Added to `unit_t`: `float fire_cd, path_fade, suppression, track_accum, blood_drip_accum, post_x, post_y; int16_t target_id; uint8_t psych_state; bool has_post; int last_step_half;`
    - Added to `unit_world_t`: `tracer_t tracers[UNIT_MAX_TRACERS]; int tracer_count; decal_t decals[UNIT_MAX_DECALS]; int decal_head, decal_count; particle_t particles[UNIT_MAX_PARTICLES]; int particle_count; audio_event_t audio_events[UNIT_MAX_AUDIO_EVENTS]; int audio_event_count; uint64_t total_shots_fired, total_casualties;`
    - `float unit_attack_range(unit_kind_t k);`, `float unit_supply_aura_range(unit_kind_t k);`, `float unit_fire_cooldown(unit_kind_t k);`, `const char* unit_psych_name(uint8_t psych);`

- [ ] **Step 1: Add 6 failing tests to `tests/test_engine.c` and update `test_500_unit_simulation_stability`**
  - `test_los_shoots_over_water_blocked_by_rock`
  - `test_enemy_line_formation_and_return`
  - `test_combat_ranges_ammo_morale_xp_and_casualties`
  - `test_psychology_pinning_death_shock_and_aura`
  - `test_tracks_and_animated_gore_pools`
  - `test_motion_line_fadeout`
- [ ] **Step 2: Run `make test` to observe RED**
- [ ] **Step 3: Implement `astar_los_clear` and full Milestone 2 simulation in `units.h/.c`**
  - Push `AUDIO_EVT_STEP` on soldier stride crossings (`floorf(anim_phase)` changes) and periodic tank tread movement; `AUDIO_EVT_FIRE` on shots; `AUDIO_EVT_HIT` on damage/kills; `AUDIO_EVT_PSYCH` when entering `PSYCH_ROUTED`. Reset `w->audio_event_count = 0` at start of each `units_tick` (or drain via `units_consume_audio_events`). Better: accumulate in `audio_events[]` until caller calls `units_clear_audio_events(w)` once per frame (so multiple fixed substeps never drop audio events!).
- [ ] **Step 4: Run `make test && make bench` to verify GREEN (28/28 PASS, 0 ASan/UBSan)**
- [ ] **Step 5: Commit**

---

### Task 2: Procedural Atlas Additions & Semplice Regular 8px Bitmap Font (`font_semplice8.h`, `atlas.h`, `atlas.c`)

**Files:**
- Create: `src/font_semplice8.h` (1-bit bitmap glyphs ASCII 32..126 baked deterministically from `/home/kof/.fonts/SempliceRegular.ttf` at 8px with exact per-glyph pixel advance & bbox)
- Modify: `src/atlas.h`, `src/atlas.c`
- Modify: `tests/test_engine.c` (extend `test_atlas_integrity`)

**Interfaces:**
- Produces new `sprite_id_t` entries packed cleanly below `y = 104` in the `512×512` atlas:
  - `SPR_TRACK_BASE` (+8 directions, `10×6` twin parallel tread segments)
  - `SPR_BLOOD_POOL0`, `SPR_BLOOD_POOL1`, `SPR_BLOOD_POOL2` (`6×4`, `10×6`, `14×8` organic pixel blood pools)
  - `SPR_CORPSE_ANIM0..3` (`8×8`, 4-frame tiny soldier collapse from staggering → kneeling → falling → fallen prone body in tintable neutral uniform)
  - `SPR_WRECK_TANK` (`20×16` charred cratered hull) & `SPR_WRECK_SUPPLY` (`18×14` burnt frame)
  - `SPR_ICON_PINNED` (`3×3` yellow down-chevron micro indicator)
  - `SPR_FONT_BASE` (+95 ASCII glyphs `32..126` from `font_semplice8.h` with `atlas->font_adv[95]`, `atlas->font_yoff[95]`, `ATLAS_FONT_LINE_H = 11`)

- [ ] **Step 1: Extend `test_atlas_integrity` in `tests/test_engine.c` for all new sprite IDs, exact dimensions, and Semplice Regular 8px glyph metrics/non-overlap; run `make test` (RED)**
- [ ] **Step 2: Generate `src/font_semplice8.h` from `/home/kof/.fonts/SempliceRegular.ttf` at 8px and implement crisp pixel-art & font atlas blitting in `src/atlas.h` / `src/atlas.c`**
- [ ] **Step 3: Run `make test` (GREEN, 0 overlap, 0 UBSan)**
- [ ] **Step 4: Commit**

---

### Task 3: Renderer — Ground Decal Batch, Animated Gore/Smoke Particles, Dimetric Ranges, Tracers & Fading Paths (`render.h`, `render.c`)

**Files:**
- Modify: `src/render.h`, `src/render.c`

**Interfaces:**
- Consumes: `units.h` (`decals[]`, `particles[]`, `tracers[]`, `psych_state`, `suppression`, `path_fade`), `atlas.h` (new `SPR_*` IDs).
- Produces: `render_view_t` with `int path_mode;` (`0=FADE`, `1=ALWAYS`, `2=OFF`) and `bool show_enemy_ranges;`, `RENDER_MAX_INSTANCES 49152`.

- [ ] **Step 1: Update `src/render.h` and `src/render.c`**
  - 4 instanced sprite batches in ONE transient upload (`sg_write_buffer_transient`):
    1. Flat terrain tiles
    2. **Ground decals** (tank tracks with terrain-adapted tint, 3-stage expanding blood pools by `age`, 4-frame collapsing/fallen soldier corpses by `age`, charred vehicle wrecks) — rendered strictly UNDER shadows and living units!
    3. Shadows + selection rings + move chevron
    4. Depth-sorted living units (with `PSYCH_PINNED` soldiers dropping to `SPR_SOLDIER_CRAWL_BASE` + `SPR_ICON_PINNED` pip) + elevated rocks + airborne ballistic particles (`PARTICLE_BLOOD`, `PARTICLE_SPARK`, `PARTICLE_SMOKE` offset vertically by `-z * 6.0f`) + micro HP bars.
  - `sokol_gl` (`max_vertices = 262144`, `max_commands = 8192`): dimetric 2:1 range ellipses (selected friendly + `[E]` enemy line fire zones), fading A\* motion lines (`path_mode`: `FADE`/`ALWAYS`/`OFF`), rifle & tank tracers + impact bursts.
  - 5th screen-space HUD batch (`cam_pos = (vp_w*0.5, vp_h*0.5), cam_zoom = 1.0`) drawn with the same instanced sprite pipeline AFTER `sgl_draw()`: translucent dark HUD backdrop strips (`SPR_WHITE_PX`) + pixel-exact native 1:1 **`Semplice Regular 8px`** text (`SPR_FONT_BASE`) showing telemetry, `PSYCH` + `SUPP`, `CASUALTIES`, `PATHS:FADE|ON|OFF`, `ERANGE:ON|OFF`, `OSC` status — removing `sokol_debugtext.h` completely!
- [ ] **Step 2: Compile-check `src/render.c` under both `SOKOL_GLES3` and `SOKOL_GLCORE`**
- [ ] **Step 3: Commit**

---

### Task 4: Pure C11 UDP OSC Audio Bridge & SuperCollider Synth Engine (`osc_audio.h/.c`, `audio/iso_sokol_audio.scd`, `Makefile`)

**Files:**
- Create: `src/osc_audio.h`, `src/osc_audio.c`
- Create: `audio/iso_sokol_audio.scd`
- Modify: `Makefile` (add `src/osc_audio.c` to `CORE_SRCS`, add `make audio` target running `PIPEWIRE_LATENCY=1024/48000 pw-jack sclang audio/iso_sokol_audio.scd`)
- Modify: `tests/test_engine.c`

**Interfaces:**
- Produces:
  - `src/osc_audio.h`:
    - `typedef struct { int sock_fd; bool enabled; uint16_t port; double last_step_t, last_tread_t, last_rifle_t, last_cannon_t, last_hit_t, last_psych_t; uint64_t packets_sent; } osc_audio_t;`
    - `size_t osc_encode_msg(uint8_t* buf, size_t cap, const char* addr, const char* tags, const void* const* args);` (or typed helpers `osc_encode_ifif`, `osc_encode_iff`, `osc_encode_iffi` — clean, type-safe C11!)
    - `void osc_audio_init(osc_audio_t* a, const char* host, uint16_t port, bool enabled);`
    - `void osc_audio_shutdown(osc_audio_t* a);`
    - `void osc_audio_emit_events(osc_audio_t* a, unit_world_t* w, float cam_x, float cam_y, float zoom, float vp_w, float vp_h, double now_sec);`

- [ ] **Step 1: Add failing `test_osc_packet_encoding_and_throttle` to `tests/test_engine.c`; run `make test` (RED)**
  - Verifies 4-byte padded OSC address/typetags, exact IEEE-754 big-endian float & int32 byte order, and rate-limiter capping burst step/fire floods cleanly.
- [ ] **Step 2: Implement `src/osc_audio.h`, `src/osc_audio.c`, and `audio/iso_sokol_audio.scd`**
  - `audio/iso_sokol_audio.scd`: boots `scsynth`, defines clean procedural SynthDefs (`\iso_step` filtered noise bursts tuned per terrain grass/road/sand/mud, `\iso_tread` low mechanical clank, `\iso_rifle` crisp high-passed transient crack + body tail, `\iso_cannon` punchy sub-drop + bandpass blast + metallic ring, `\iso_gore` low wet thud/splat, `\iso_wreck` resonant metallic crunch + filtered boom, `\iso_rout` subtle tense pulse) and binds `OSCdef` listeners on port `57120` (`/iso/step`, `/iso/fire`, `/iso/hit`, `/iso/psych`).
- [ ] **Step 3: Run `make test` (GREEN) and verify `sclang` parses `audio/iso_sokol_audio.scd` cleanly (syntax check)**
- [ ] **Step 4: Commit**

---

### Task 5: App Integration (`main.c`), Double-Click Select, Live GLES 3.0 & Combat Visual Verification

**Files:**
- Modify: `src/main.c`

**Interfaces:**
- Consumes: `render.h`, `units.h`, `osc_audio.h`.

- [ ] **Step 1: Update `src/main.c`**
  - Restrict player selection (`select_click`, `select_box`, `Ctrl+A`) to `faction == 0u`.
  - Add LMB double-click detection (`<= 0.35 s`, `<= 10 px` on a friendly unit) → `select_same_visible_kind(kind, shift_down)`.
  - Refresh `path_fade = 0.85f` when selecting a moving unit.
  - Wire `[P]` (`path_mode = (path_mode + 1) % 3`), `[E]` (`show_enemy_ranges`), `[U]` (mute/unmute OSC audio), CLI `--no-audio`, and call `osc_audio_emit_events(...)` once per frame.
  - Launch camera on `(56.0f, 64.0f)` at `zoom = 1.85f` framing both West vanguard and East red defensive line across the central bridge + firing ranges.
- [ ] **Step 2: Build both `glcore` & `gles3`, run `make test && make bench`, live GLES 3.0 smoke on `t520`, and capture Xvfb mid-combat screenshot (`--smoke-frames=360 --smoke-march`)**
  - Visually inspect the screenshot via `read_file` to verify tank tread tracks behind moving tanks, red enemy line, dimetric shooting/supply ellipses, live tracers, blood pools/corpses/particles, pinned soldiers, and fading motion lines!
- [ ] **Step 3: Commit**
