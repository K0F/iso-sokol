# Milestone 3B-1 — Combined-Arms Specialists, Light/Heavy Armor, Heavy Artillery, Recon Drones, 3-State Fog of War & Close Air Support Design

**Status:** Approved by user (`ok`, 2026-12-28)
**Scope:** Expand the tactical roster from 7 to 14 unit classes (adding Grenadier, Scout, Bazooka AT, Light Tank, Heavy Tank, Heavy Artillery, and flying Recon Drone while strengthening Sniper/Scout synergy), implement a fast 3-state per-faction Fog of War (`[I]`) with honest enemy POV AI, and add callable Close Air Support bombing runs (`[J]`) with procedural aircraft sprites and SuperCollider audio.

## 1. Intent & Why
With rich Central-European terrain, 9 destructible building types, local cover, ms-granular reloading, frag/XP progression, and battle sonification merged on `main` (`6c03975`), the battlefield needs true combined-arms rock-paper-scissors depth and reconnaissance:
1. Light/medium/heavy armor tiers (`LTNK` / `TANK` / `HTNK`) countered by infantry `AT` (bazooka), `GRENADIER` clearing trenches/buildings, and `HEAVY_ARTY` shattering fortifications.
2. Unarmed flying `UNIT_DRONE` and fast `UNIT_SCOUT` providing real reconnaissance under **3-state Fog of War** (`UNEXPLORED` / `EXPLORED` / `VISIBLE`) and spotting for `SNIPER` and both artillery classes.
3. Tactical **Close Air Support (`[J]`)** rewarding recon spotting with high-altitude fighter-bomber flyovers dropping 4-bomb sticks.

## 2. Approaches Considered
1. **Flat Fixed-Enum Extension + 10 Hz `fog[2][MAP_MAX_CELLS]` + Fixed `airstrike_t` Pool in Existing `512×1024` Atlas (CHOSEN):**
   - Extends `unit_kind_t` (`7..13`), weapon kinds (`0..9`), and `atlas.h/.c` rows `y = 500..620` (still leaving `404` free rows in `512×1024`).
   - Zero heap allocations per tick/frame; `fog[2][MAP_MAX_CELLS]` is `32 KB` embedded inside `unit_world_t`, refreshed at `10 Hz` (`< 0.1 ms/tick`).
   - `units_init()` defaults `fog_enabled = false` so all 53 existing M1–M3A++ tests remain 100% deterministic and untouched, while `units_spawn_demo_army()` enables `fog_enabled = true` and runs initial visibility stamping.
2. **External Data-Driven Unit Registry / Dynamic Entity Pools (REJECTED):** Breaks zero-bloat pure-C11 stack and adds unnecessary parser/allocation surface.

## 3. Goals, Non-Goals & Anti-Goals
- **Goals:**
  - 7 new unit classes (`UNIT_GRENADIER`, `UNIT_SCOUT`, `UNIT_AT`, `UNIT_LIGHT_TANK`, `UNIT_HEAVY_TANK`, `UNIT_HEAVY_ARTY`, `UNIT_DRONE`) with distinct silhouettes, ballistics, armor deflection, target prioritization, wrecks, and SuperCollider synths.
  - Flying `UNIT_DRONE`: bypasses ground obstacles/water/cliffs/buildings/unit-separation, animated twin-frame rotors, offset ground shadow, `15.0` unobstructed vision radius, targetable by enemy small arms/MG/snipers.
  - Recon spotting synergy: enemies within `UNIT_SCOUT` (`8.5` LOS) or `UNIT_DRONE` (`15.0`) vision grant friendly `SNIPER`, `ARTILLERY`, and `HEAVY_ARTY` `+1.5` effective range and `+12%` precision.
  - 3-state Fog of War (`0=UNEXPLORED`, `1=EXPLORED`, `2=VISIBLE`) per faction, toggled via `[I]`: hides unexplored/non-visible enemies, enemy tracers, and enemy range rings; gates combat auto-acquisition; powers honest Enemy POV AI (`fog[1]`, tracking last-seen player coordinates + forwarding red drones/scouts).
  - Tactical Close Air Support (`[J]`, `25 s` player cooldown, `45 s` enemy AI cooldown on spotted clusters `>= 3` blue units): requires explored/visible target tile when FOW is enabled, spawns warning flare + high-altitude aircraft (`32×26`) + gliding ground shadow dropping 4 heavy aerial bombs (`r = 3.4`, `dmg_inf 90`, `dmg_veh 110`, `3.2×` structural, craters + ice cracking) + Doppler flyover audio (`/iso/air`).
- **Non-Goals:** Command hierarchy (General/Captains/Sergeants), squad formations, anti-drone dedicated flak turrets, radar buildings, engineers/civilians/economy (reserved for M3B-2 / M3C / M3D).
- **Anti-Goals:**
  - Breaking any of the 53 existing M1–M3A++ unit tests.
  - Exceeding `BENCH SIM 500 units < 3.0 ms/tick` (nominal unthrottled clock) or introducing atlas overlaps / compiler warnings on `gles3` or `glcore`.
  - Using `==` on SuperCollider UGens (`OutputProxy`).

## 4. Key Specifications
- **`src/units.h/.c`:**
  - `unit_kind_t`: `UNIT_GRENADIER = 7`, `UNIT_SCOUT = 8`, `UNIT_AT = 9`, `UNIT_LIGHT_TANK = 10`, `UNIT_HEAVY_TANK = 11`, `UNIT_HEAVY_ARTY = 12`, `UNIT_DRONE = 13`, `UNIT_KIND_COUNT = 14`.
  - Helpers: `bool unit_is_air(unit_kind_t k);`, `bool unit_is_armored(unit_kind_t k);`, `float unit_vision_range(unit_kind_t k);`.
  - Armor deflection matrix:
    - `UNIT_HEAVY_TANK`: small arms `0.05×`, `UNIT_LIGHT_TANK` `0.45×`, `UNIT_AT` / `UNIT_HEAVY_TANK` / `ARTY` full damage.
    - `UNIT_TANK` (medium): small arms `0.15×`, `UNIT_AT` full `115` damage.
    - `UNIT_LIGHT_TANK`: small arms `0.40×`, `UNIT_AT` / tanks full damage.
  - Target prioritization: `UNIT_AT` strongly prefers armored vehicles and hostile buildings/bunkers over riflemen when both are in range/LOS.
  - Grenadier (`UNIT_GRENADIER`): short parabolic arc (`wkind = 5`, fires over low walls/trenches/fences without ground LOS block from props, blocked only by solid rocks/buildings/cliffs), `r = 1.9` splash, trench/sandbag cover floor `>= 0.85×` (flushes dug-in infantry!).
  - Fog of War: `uint8_t fog[2][MAP_MAX_CELLS]`, `bool fog_enabled`, `float fog_timer`, `void units_update_fog(unit_world_t* w, const map_t* m);`, `uint8_t units_tile_fog(const unit_world_t* w, uint8_t faction, int tx, int ty);`.
  - Air Support: `MAX_AIRSTRIKES = 8`, `airstrike_t` (active, faction, x/y, vx/vy, target_x/y, warning_timer, bombs_left, bomb_cd), `float air_cd[2]`, `bool units_call_airstrike(unit_world_t* w, const map_t* m, uint8_t faction, float tx, float ty);`.
- **`src/atlas.h/.c`:** Rows 18–23 (`y = 500..620` inside existing `512×1024`), zero overlap (`test_atlas_integrity`).
- **`src/osc_audio.h/.c` & `audio/iso_sokol_audio.scd`:** Expand `last_fire_t[10]`, add `AUDIO_EVT_AIR = 9` (`/iso/air`), add `\iso_grenade`, `\iso_bazooka`, `\iso_light_cannon`, `\iso_heavy_cannon`, `\iso_heavy_arty`, `\iso_air_flyover` (all `Select.kr` UGen-safe).
- **`src/render.h/.c` & `src/main.c`:** 3-state FOW visual darkening & enemy culling (`[I]`), elevated drone/aircraft rendering with offset shadows and target flare marker (`[J]`), HUD status (`FOW:ON/OFF`, `AIR:RDY/Xs`, full 14-class group counts).
