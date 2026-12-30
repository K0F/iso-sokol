# Damage Survival Cushion, Rear Repair Facilities & Autonomous Retreat Design

**Date:** 2026-12-29  
**Project:** `iso-sokol` (C11 / Sokol isometric tactical RTS engine)  
**Status:** Ready for user approval (Builder Check resolved)

## 1. Intent & Why

In current combat (`src/units.c`), units rarely survive long enough to disengage and reach repair or medical support:
- Heavy injury (`< 30% HP`) slashes movement speed to **35%** (`inj_mult = 0.35f`), trapping wounded units in the kill zone (pinned infantry drop to ~11% speed).
- Damaged tanks only back up `3.5` tiles away from their shooter (still inside enemy range); artillery and supply trucks never auto-withdraw; infantry only fall back if a medic happens to be within `10` tiles.
- High-damage single hits (AT `115`, Heavy Tank `95`, Tank `58`, Sniper `44` × up to `2.05×` veteran multiplier) frequently kill units outright from `40–60% HP` in one spike before any retreat logic triggers.
- Enemy target acquisition treats fleeing damaged units equally with active frontline shooters.
- Friendly `BLDG_HQ`, `BLDG_FACTORY`, and `BLDG_CANTEEN` do not repair/heal unit HP (only `TERRAIN_DEPOT` at `12 HP/s` and mobile `UNIT_SUPPLY`/`UNIT_MEDIC`), and routed units immediately re-enter battle once `morale >= 40` even at `15% HP`.

The user wants units (both vehicles and infantry, especially valuable campaign veterans) to have a realistic chance to survive heavy hits, break contact, retreat to friendly repair/medical stations, stay until patched up, and return to the fight.

## 2. Goals, Non-Goals, Anti-Goals & Constraints

### Goals
1. **Anti-insta-kill survival cushion & long-range falloff:** A healthy/moderately wounded unit (`prev_hp > 25% hp_max`) hit by a lethal direct-fire spike gets a one-shot critical survival clamp at `15% hp_max` instead of evaporating instantly, plus gentle long-range damage falloff (`> 65%` weapon range) as units pull away.
2. **Evasive withdrawal & target deprioritization:** Retreating/routed units move at emergency withdrawal speed (`inj_mult` floor `0.80f`), armor pops defensive smoke on emergency disengage, enemy auto-targeting deprioritizes retreating/routed units behind active threats, and moving retreating targets suffer reduced incoming hit chance (`-10%`) and grazing damage (`0.85×`).
3. **Expanded friendly repair/medical stations:** Friendly `BLDG_HQ` (`20 HP/s` vehicles + infantry + full resupply/rearm), `BLDG_FACTORY` (`22 HP/s` vehicles), and `BLDG_CANTEEN` (`14 HP/s` infantry) act as repair/medical stations alongside `TERRAIN_DEPOT` (`15 HP/s` both), `UNIT_SUPPLY` (`14 HP/s` vehicles), and `UNIT_MEDIC` (`14 HP/s` infantry).
4. **Autonomous & manual retreat-to-repair loop:** Ground units dropping below critical HP (`< 30%` vehicles, `< 28%` infantry, or after triggering the survival cushion) automatically break contact, route to the nearest valid friendly repair/aid station, hold position inside the repair aura until restored to `>= 80% HP`, and then return to readiness (AI defenders return to `post_x, post_y`). Players can also trigger manual retreat via hotkey (`R` in Campaign, `Shift+R` in Campaign & Sandbox), and explicit player `RMB` move/attack/garrison orders override retreat with an `8.0 s` grace window.
5. **Clear visual & HUD feedback:** Distinct cyan retreat path line, `[RETREAT]` state readout in unit inspector and group summary (`RET:N`), defensive smoke particles on armored disengage, repair sparks/heal particles at HQ/Factory/Canteen.

### Non-Goals
- New `BLDG_REPAIR_BAY` building type, new atlas sprites, or map generator changes.
- Downed/incapacitated `DISABLED` revive state requiring manual tow/extraction.
- Friendly-fire HE splash or changing `UNIT_DRONE` air flight/scout behavior.
- External dependencies or per-tick heap allocations.

### Anti-Goals
- **Unkillable zombies:** The survival cushion triggers at most **once** per repair cycle (`!u->survival_saved`, reset only once `hp >= 0.65 * hp_max`), never triggers if `prev_hp <= 0.25 * hp_max`, and never applies to indirect artillery (`UNIT_ARTILLERY`, `UNIT_HEAVY_ARTY`), airstrikes, building collapse crush, `UNIT_DRONE`, or `units_debug_wound_selected`.
- **Breaking existing tests or player agency:** All 73 existing unit tests (Linux ASan+UBSan and Win64 Wine) must remain green. Explicit player `RMB` orders always override automatic retreat for `8.0 s`.
- **Pathfinding thrash when no repair station exists:** If a map has zero friendly repair/aid points, units must not enter an invalid retreat loop.

### Constraints
- Pure C11 (`-std=c11 -Wall -Wextra`), zero warnings across Linux (`gles3`, `glcore`) and Windows (`d3d11`, `glcore`).
- Zero heap allocations inside `units_tick` / `render_frame`.
- ASCII-only HUD/inspector strings (`Semplice 8px`).
- Existing `UNIT_SUPPLY` vehicle repair rate (`14 HP/s`, `0.5 cargo/HP`) and `INJURY_NONE > 65%`, `INJURY_LIGHT 30..65%`, `INJURY_HEAVY < 30%` thresholds stay intact.

## 3. Approaches Considered

| Approach | Summary | Trade-offs | Decision |
|---|---|---|---|
| **A (Selected)** | Survival cushion + long-range falloff + target deprioritization + emergency retreat speed + repair auras on existing `BLDG_HQ`/`BLDG_FACTORY`/`BLDG_CANTEEN`/`TERRAIN_DEPOT`/`UNIT_SUPPLY`/`UNIT_MEDIC` + autonomous & manual (`R` / `Shift+R`) retreat-to-repair loop. | Directly fixes all 5 root causes of frontline wipes, protects campaign veterans, requires zero atlas/map-gen changes, and preserves all 73 existing tests. | **Picked by user** |
| **B** | Approach A + dedicated `2×2` `BLDG_REPAIR_BAY` building (new atlas sprites) + downed `DISABLED` state requiring tow/medic revive before bleed-out. | Deeper salvage/medevac logistics, but ~2× scope (atlas, map placement, new lifecycle state, AI/HUD changes). | Rejected |
| **C** | Pure lethality tuning + manual retreat hotkey only (no autonomous retreat). | Full manual control, but unwatched squads/vehicles still die rapidly in multi-front engagements. | Rejected |

## 4. Detailed Architecture & Contracts

### 4.1 `unit_t` State Additions (`src/units.h`)

Add compact fields to `unit_t` (zero-initialized by `units_spawn`):
- `bool retreating;` — unit is actively withdrawing to or waiting for repair at a friendly repair/aid station.
- `bool retreat_manual;` — `true` when retreat was explicitly ordered via `R` / `Shift+R` (always routes to a rear fixed base when available, and holds there until reached even if already healthy).
- `bool survival_saved;` — one-shot anti-insta-kill cushion has been triggered; resets to `false` once `u->hp >= u->hp_max * 0.65f`.
- `uint8_t retreat_fail_count;` — consecutive unreachable/stalled path attempts during current retreat (aborts retreat cleanly after 2 failures with `retreat_override_cd = 6.0f` so units never loop A* or stay permanently unable to fight).
- `float retreat_override_cd;` — grace cooldown (`8.0 s`) set by explicit player `RMB` move/attack/building orders (and `units_order_all_cross_map`) so automatic HP-retreat does not fight direct orders; decremented by `dt` each tick.
- `float retreat_repath_cd;` — strict throttle (`2.0 s`) between re-queries of `units_find_nearest_repair` while retreating (tracks moving supply trucks/medics or switches if a station collapses; never bypassed by `UNIT_STATE_IDLE`).

Public API additions in `src/units.h`:
- `bool units_find_nearest_repair(const unit_world_t* w, const map_t* m, const unit_t* u, int* out_tx, int* out_ty);`
- `int units_order_retreat_to_repair(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q);`

### 4.2 Damage Calculation, Long-Range Falloff & Survival Cushion (`src/units.c`)

1. **Direct-fire long-range falloff (`!is_indirect`, `uk != UNIT_SNIPER`):**
   - `float d_frac = dist / (eff_range > 0.1f ? eff_range : 1.0f);`
   - For `d_frac <= 0.65f`: multiplier = **`1.00f`** (preserves all short/medium-range damage and existing controlled combat tests).
   - For `d_frac > 0.65f`: linear ramp from `1.00f` at `0.65` down to **`0.80f`** at `1.00+` (`float t = clamp((d_frac - 0.65f) / 0.35f, 0.0f, 1.0f); float dist_mult = 1.0f - 0.20f * t;`).
   - Applied to direct-fire `dmg_inf` and `dmg_veh` (not `UNIT_SNIPER`, not `is_indirect` artillery).
2. **Retreating/routed moving target evasion (`!is_indirect`):**
   - When shooting at a target unit `tgt` that is actively retreating or routed (`tgt->retreating || tgt->state == UNIT_STATE_ROUTED`) and moving (`hypotf(tgt->vx, tgt->vy) > 0.35f`):
     - Subtract `0.10f` from `hit_prob` (before `[0.06f, 0.98f]` clamp).
     - Multiply direct-hit `eff_dmg` by **`0.85f`** (glancing fire on evading target).
3. **One-shot anti-insta-kill survival cushion (`apply_direct_unit_damage` helper, `[Architect call]`):**
   - Applied at **all direct-fire (`!is_indirect`) unit damage sites** in `units_tick`: direct hits (`best_e`), stray non-splash hits (`near_e`), AND direct-fire HE splash (`has_splash && !is_indirect` for tanks, light/heavy tanks, grenadiers, AT rockets) — so a missed stray tank shot can never bypass the cushion that a direct hit honors!
   - Explicitly **bypassed** by indirect artillery (`UNIT_ARTILLERY`, `UNIT_HEAVY_ARTY`), airstrikes, building collapse crush, `UNIT_DRONE`, and `units_debug_wound_selected`.
   - Given `float prev_hp = tgt->hp;`:
     - Subtract `eff_dmg`.
     - If `tgt->hp <= 0.0f && prev_hp > tgt->hp_max * 0.25f && !tgt->survival_saved && !unit_is_air((unit_kind_t)tgt->kind)`:
       - Clamp `tgt->hp = tgt->hp_max * 0.15f;`
       - Set `tgt->survival_saved = true;`
       - Add trauma: `tgt->suppression = min(100.0f, tgt->suppression + 22.0f);`, `tgt->morale = max(0.0f, tgt->morale - 15.0f);`.
       - If `unit_is_armored((unit_kind_t)tgt->kind)`, spawn a defensive smoke burst (8 gray `PARTICLE_SMOKE` puffs + armor sparks) and emit `AUDIO_EVT_HIT` (non-kill).
   - Reset condition (in section 5 per-tick update): if `u->survival_saved && u->hp >= u->hp_max * 0.65f`, set `u->survival_saved = false;`.
4. **Enemy target deprioritization (section 4b, `[Architect call]`):**
   - Strict two-tier priority across all weapon classes (including `UNIT_AT` and long-range artillery): when scoring visible enemy candidates `e`, if `e->retreating || e->state == UNIT_STATE_ROUTED`, add **`+1000.0f`** to `score` (strictly exceeding max `d2` `361` + AT bonus `220`) and skip the `UNIT_AT` armor priority bonus and `-45.0f` mutual-aid bonus. Shooters thus always engage active fighting threats first and only fire on retreating/routed units when no active enemy is in range.

### 4.3 Expanded Repair & Medical Facilities (`src/units.c` section 5)

A building qualifies as a friendly active repair/aid facility for faction `uf` when `bl->active && bl->hp > 0.0f && building_damage_stage(bl) < 2` and either `(bl->faction == uf && (bl->occupant_count == 0u || bl->occupant_faction == uf))` or `(bl->faction == DEPOT_FACTION_NEUTRAL && bl->occupant_count > 0u && bl->occupant_faction == uf)`.

Distance to a building is measured from the building footprint (`dist2_point_to_bldg(u->x, u->y, bl)`, reusing the existing helper in `src/units.c`).

| Facility | Radius | Eligible Units | Heal / Repair Rate | Extra Effects |
|---|---|---|---|---|
| Friendly/neutral `TERRAIN_DEPOT` | `3.0` tiles (center) | Vehicles + Infantry | **`15.0 HP/s`** (up from `12.0`) | Existing supply `+25/s`, ammo `+12/s`, cargo refill |
| Friendly non-shell `BLDG_HQ` | `3.5` tiles (footprint) | Vehicles + Infantry | **`20.0 HP/s`** | Supply `+25/s`, ammo `+12/s`, cargo refill (`+60` sup / `+40` ammo/s), morale `+6/s`, spark/heal FX |
| Friendly non-shell `BLDG_FACTORY` | `3.5` tiles (footprint) | Ground Vehicles (`is_veh && !is_air`) | **`22.0 HP/s`** | Amber repair spark FX + `/iso/action` repair audio |
| Friendly non-shell `BLDG_CANTEEN` | `5.5` tiles (center) | Infantry (`!is_veh && !is_air`) | **`14.0 HP/s`** | Existing supply `+12/s`, morale `+8/s`, green heal FX |
| Friendly `UNIT_SUPPLY` (not self, `cargo_supply > 0`) | `2.5` tiles | Ground Vehicles (`is_veh && !is_air`) | **`14.0 HP/s`** (unchanged, `0.5 cargo/HP`) | Existing spark FX + audio |
| Friendly `UNIT_MEDIC` (not self, `cargo_supply > 0`) | `2.5` tiles | Infantry (`!is_veh && !is_air`) | **`14.0 HP/s`** (unchanged, `1.0 cargo/HP`) | Existing heal FX + suppression decay |

*(Repair/heal rates from multiple overlapping fixed facilities do NOT stack multiplicatively: apply the single highest fixed-facility rate per tick alongside mobile truck/medic auras so repair stays balanced and predictable.)*

### 4.4 Repair Destination Finder & Retreat State Machine (`src/units.c`)

1. **`units_find_nearest_repair(w, m, u, &out_tx, &out_ty)` (`[Architect call]` — threat-aware & fixed-base fallback):**
   - Ground units only (`!unit_is_air((unit_kind_t)u->kind)`).
   - Internal helper `find_nearest_repair_ex(..., bool fixed_only, int skip_tx, int skip_ty)` evaluates valid friendly repair/aid facilities for `u`'s class:
     - **Fixed rear facilities (always eligible):**
       - Vehicles: friendly non-shell `BLDG_FACTORY`, friendly non-shell `BLDG_HQ`, friendly/neutral `TERRAIN_DEPOT`.
       - Infantry: friendly non-shell `BLDG_CANTEEN`, friendly non-shell `BLDG_HQ`, friendly/neutral `TERRAIN_DEPOT`.
     - **Mobile field support (eligible when `!fixed_only`):**
       - Vehicles: friendly `UNIT_SUPPLY` (not self, `!routed`, `!retreating`, `cargo_supply > 15.0f`, within `18.0` tiles, score `dist - 3.0f`).
       - Infantry: friendly `UNIT_MEDIC` (not self, `!routed`, `!retreating`, `cargo_supply > 10.0f`, within `16.0` tiles, score `dist - 3.0f`).
   - **Frontline safety filter:** Any candidate tile `(rx, ry)` that has an active visible enemy combat unit within `6.5` tiles receives a **`+24.0`** score penalty (so units actively pull back to a rear base instead of freezing beside a frontline medic/truck under fire, while still using the nearest station if every station is under siege).
   - For buildings (`BLDG_HQ`, `BLDG_FACTORY`, `BLDG_CANTEEN`), resolves a passable perimeter tile via `find_bldg_repair_approach` respecting vehicle passability (`is_veh`). Candidates within 1 tile of `(skip_tx, skip_ty)` are skipped when retrying after a failed path.
   - Public `units_find_nearest_repair` calls `find_nearest_repair_ex(..., false, -1, -1)`. Returns `false` if no valid station exists.
2. **Automatic retreat trigger (section 5, ground units only):**
   - Condition: `!u->retreating && u->state != UNIT_STATE_ROUTED && u->retreat_override_cd <= 0.0f` AND:
     - `u->hp < u->hp_max * (is_veh ? 0.30f : 0.28f)` OR `(u->survival_saved && u->hp < u->hp_max * 0.35f)`.
   - Must find a valid repair destination via `units_find_nearest_repair` (if `false`, unit does NOT enter `retreating`; existing fallback behavior applies).
   - On entering `retreating = true` (`u->retreat_manual = false; u->retreat_fail_count = 0u;`):
     - If garrisoned inside a building that is NOT a friendly `BLDG_HQ` (or is damaged), eject from garrison (`eject_unit_from_garrison`) so the unit can reach aid.
     - Clear `u->enter_bldg = -1; u->target_bldg = -1; u->target_id = -1;`.
     - If armored (`unit_is_armored(uk)`), spawn defensive smoke cloud (8 gray `PARTICLE_SMOKE` puffs) to visually signal emergency disengage.
     - Compute `at_safe_repair`: `at_repair && (!mobile_only_under_fire)` — i.e., if the unit is ONLY inside a mobile truck/medic aura while an active enemy is within `6.5` tiles AND a safer rear fixed base exists, do NOT stop on the frontline; route to the rear base!
     - If `!at_safe_repair`, enqueue high-priority A* path (`priority = true`, `is_veh`) to `(rtx, rty)` with `u->state = UNIT_STATE_MOVING; u->retreat_repath_cd = 2.0f;`.
3. **Behavior while `u->retreating == true`:**
   - **Fire control (`[Architect call]`):** While actively **moving** to escape (`u->retreating && !at_repair`), section 4 suppresses firing so the unit focuses on breaking contact and avoids drawing mutual-aid aggro. Once **stationary inside a repair aura** (`u->retreating && at_repair`), the unit MAY return fire in self-defense if enemies approach its repair station (so units at a besieged HQ or frontline truck never sit helplessly without shooting back!).
   - **Emergency withdrawal mobility:** In section 5 speed calculation:
     - Normal (non-retreating, non-routed) `inj_mult` stays `1.0f` / `0.70f` / `0.35f` (preserving `test_tactical_attributes_and_speed` exact ordering!).
     - When `u->retreating || u->state == UNIT_STATE_ROUTED`: `inj_mult` uses floor **`0.80f`** (so `INJURY_HEAVY` no longer traps escaping units at 35%!), and `PSYCH_PINNED` speed penalty softens to `0.65f` (infantry) / `0.85f` (vehicles).
   - **Arrival & repair hold:** Once `at_safe_repair == true` (and for `u->retreat_manual`, inside a fixed rear base when one exists, or arrived within `3.5` tiles of its retreat goal), stop moving (`u->state = UNIT_STATE_IDLE`, cancel pending path, reset `u->retreat_fail_count = 0u`) while keeping `u->retreating = true` so the unit stays in the repair zone until fixed.
   - **Unreachable fallback & strict repath throttling (`[Architect call]`):**
     - In `process_path_queue`, if a retreating unit's A* returns `ASTAR_NO_PATH`, increment `u->retreat_fail_count` (never re-enqueue on the same tick!).
     - All retreat repathing in section 5 is **strictly gated by `u->retreat_repath_cd <= 0.0f`** (`2.0 s` interval, preventing 60 Hz A* budget exhaustion).
     - When `!at_safe_repair && u->retreat_repath_cd <= 0.0f`:
       - If the unit stalled (`u->state == UNIT_STATE_IDLE && !u->path_pending`) without reaching `at_safe_repair`, increment `u->retreat_fail_count`.
       - If `u->retreat_fail_count >= 2u`: abort retreat cleanly (`u->retreating = false; u->retreat_manual = false; u->retreat_fail_count = 0u; u->retreat_override_cd = 6.0f;`) so the unit can resume fighting instead of being stranded unarmed!
       - Otherwise, on retry (`retreat_fail_count == 1u`), call `find_nearest_repair_ex(..., /*fixed_only=*/true, u->goal_tx, u->goal_ty)` to try an alternate reachable rear base (e.g., HQ on the same riverbank instead of a truck across a river). If a valid target is found and either idle or target shifted `> 2` tiles, enqueue path and reset `u->retreat_repath_cd = 2.0f`; if no station exists anymore, clear `u->retreating = false`.
   - **Completion (repair done):**
     - Automatic retreat (`!u->retreat_manual`): completes once `u->hp >= u->hp_max * 0.80f`.
     - Manual retreat (`u->retreat_manual`): completes only after reaching `at_safe_repair` AND `u->hp >= u->hp_max * 0.90f` (so pressing `R` on a healthy squad actually pulls them all the way back to the rear base before finishing!).
     - On completion: clear `u->retreating = false; u->retreat_manual = false; u->retreat_fail_count = 0u; u->survival_saved = false;`. If AI unit (`u->faction == 1u && u->has_post`), enqueue return path to `(post_x, post_y)`.
   - **Transition from `UNIT_STATE_ROUTED`:** When a routed unit rallies (`u->morale >= 40.0f`), clear `UNIT_STATE_ROUTED` as today; if `u->hp < u->hp_max * 0.65f` and `units_find_nearest_repair` succeeds, immediately enter `u->retreating = true; u->retreat_manual = false;` (so wounded units finish repairing instead of charging back at 15% HP, while healthy routed units like in `test_enemy_line_formation_and_return` immediately return to post!).
4. **Player manual override & manual Retreat hotkey (`src/units.c`, `src/main.c`):**
   - Explicit `units_order_move`, `units_order_building_interact`, and `units_order_all_cross_map` clear `u->retreating = false; u->retreat_manual = false; u->retreat_fail_count = 0u;` and set `u->retreat_override_cd = 8.0f` on every ordered unit.
   - `units_order_retreat_to_repair(w, m, astar, q)` finds all selected active friendly (`faction == 0u`) non-air, non-routed units, clears `retreat_override_cd = 0.0f`, prefers rear fixed bases (`fixed_only = true`, falling back to `fixed_only = false` only if no fixed base exists), sets `retreating = true; retreat_manual = true; retreat_fail_count = 0u;`, and routes each unit to its rear repair station (returning count ordered).
   - `src/main.c`: bind **`R`** in `GAME_MODE_CAMPAIGN` and **`Shift+R`** in both `GAME_MODE_CAMPAIGN` and `GAME_MODE_SANDBOX` to `units_order_retreat_to_repair` (preserving Sandbox's plain `R` Road terrain brush untouched).

### 4.5 Visual & HUD Feedback (`src/render.c`)

- **Path overlay (`draw_overlays`):** Retreating units (`u->retreating`) draw their path in bright cyan `sgl_c4b(95, 215, 255, alpha)` (distinguishable from green move orders and orange panic rout).
- **Overhead micro-icon:** Retreating units show `SPR_ICON_HEAL` while actively repairing (`u->heal_fx_timer > 0.0f`) or `SPR_ICON_INJURED` while en route.
- **Inspector & HUD:**
  - Single-unit inspector displays `STATE:RETREAT` when `u->retreating` (and `STATE:ROUTED` / `MOVING` / `IDLE` otherwise).
  - Group inspector appends `RET:%d` count alongside `GAR/WND/PIN/RT`.
  - Campaign HUD help strip includes `R:RETREAT`.

## 5. What Is Left to the Builder

- Exact particle velocity/lifetime tuning for the armored disengage smoke cloud and HQ/Factory/Canteen repair sparks.
- Internal helper decomposition inside `src/units.c` (e.g., unifying fixed-facility repair lookup between `at_repair` and `units_find_nearest_repair`).
- Specific test map setups in `tests/test_engine.c` covering: survival cushion one-shot & reset, long-range falloff vs preserved short-range damage, HQ/Factory/Canteen repair rates, auto-retreat + emergency speed + stay-until-80%-repaired, enemy target deprioritization of retreating units, manual `units_order_retreat_to_repair`, and player RMB override grace cooldown.
