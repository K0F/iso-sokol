# Damage Survival Cushion, Rear Repair Facilities & Autonomous Retreat Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Give damaged ground units a realistic chance to survive high-damage spikes and autonomously (or manually via `R`/`Shift+R`) retreat to friendly repair/medical stations (`BLDG_HQ`, `BLDG_FACTORY`, `BLDG_CANTEEN`, `TERRAIN_DEPOT`, `UNIT_SUPPLY`, `UNIT_MEDIC`) and stay until repaired.

**Architecture:** Extend `unit_t` in `src/units.h` with lightweight retreat and survival-cushion state fields (`retreating`, `retreat_manual`, `survival_saved`, `retreat_fail_count`, `retreat_override_cd`, `retreat_repath_cd`), integrate direct-fire long-range falloff, one-shot anti-insta-kill clamping, strict active-threat target priority, expanded fixed-facility repair auras, and threat-aware retreat pathfinding into `src/units.c`, and expose retreat visuals, inspector readouts, and `R`/`Shift+R` controls in `src/render.c` and `src/main.c`.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), Sokol (`sokol_app`, `sokol_gfx`, `sokol_gl`), Linux (`gles3` + `glcore`) and Windows x86_64 (`d3d11` + `glcore` via MinGW-w64), ASan+UBSan and Wine unit test suites (`tests/test_engine.c`).

**Spec:** `docs/superpowers/specs/2026-12-29-damage-survival-retreat-design.md`

## Global Constraints

- Zero external dependencies; pure C11 (`-std=c11 -Wall -Wextra`) with zero compiler warnings under Linux (`BACKEND=gles3`, `BACKEND=glcore`) and Windows (`make win64`, `make win64-gl`).
- Zero heap allocations inside `units_tick` and `render_frame`.
- ASCII-only (`32..126`) HUD and inspector text (`Semplice 8px`).
- Preserve all 73 existing unit tests (Linux ASan+UBSan and Wine Win64), existing `UNIT_SUPPLY` vehicle repair rate (`14 HP/s`, `0.5 cargo/HP`), `INJURY_NONE > 65%` / `INJURY_LIGHT 30..65%` / `INJURY_HEAVY < 30%` thresholds, and Sandbox's plain `R` Road brush.
- Survival cushion never triggers on indirect artillery (`UNIT_ARTILLERY`, `UNIT_HEAVY_ARTY`), airstrikes, building collapse crush, `UNIT_DRONE`, or `units_debug_wound_selected`.

## Review Focus

1. **Missed stray direct-fire HE shot (tank / heavy tank / grenadier / AT) vs healthy/mid-HP target (`> 25% HP`)** must honor the same one-shot survival cushion as a direct hit, while indirect artillery (`UNIT_ARTILLERY` / `UNIT_HEAVY_ARTY`) bypasses it — pinned in Task 1.
2. **Frontline mobile `UNIT_SUPPLY`/`UNIT_MEDIC` inside active enemy fire (`<= 6.5` tiles)** must NOT freeze a retreating unit unarmed on the frontline when a safer rear base exists, and a unit already stationary inside a besieged repair aura MUST still return fire in self-defense — pinned in Task 2.
3. **Unreachable repair station across unbridged water (`ASTAR_NO_PATH` or stalled partial path)** must strictly obey `2.0 s` repath throttling, fall back to a reachable fixed base on the same bank, and abort retreat cleanly after 2 failed attempts (never exhausting A* budget or stranding the unit unarmed) — pinned in Task 2.
4. **Manual `R` / `Shift+R` retreat on a healthy (`100% HP`) unit near a frontline medic** must route all the way back to a rear fixed base rather than immediately clearing retreat on tick 1 — pinned in Task 2.
5. **Explicit player `RMB` move/attack/garrison order on a critically damaged retreating unit** must cancel retreat and suppress auto-retreat re-entry for `8.0 s` (`retreat_override_cd`) so player last-stand orders are respected — pinned in Task 2.

---

### Task 1: Survival Cushion, Long-Range Falloff & Strict Retreating-Target Deprioritization

**Files:**
- Modify: `src/units.h`
- Modify: `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: existing `unit_t`, `units_tick` section 4b/4d combat pipeline, `unit_damage_mult`, `unit_damage_taken_mult`, `unit_supp_taken_mult`, `armor_dmg_mult`, `spawn_armor_burst`, `push_particle`.
- Produces:
  - `src/units.h`: `unit_t` fields `bool retreating;`, `bool retreat_manual;`, `bool survival_saved;`, `uint8_t retreat_fail_count;`, `float retreat_override_cd;`, `float retreat_repath_cd;`.
  - `src/units.c`: internal helper `apply_direct_unit_damage(unit_world_t* w, map_t* m, path_queue_t* q, int tgt_id, int atk_id, float eff_dmg, float hit_dx, float hit_dy, bool allow_cushion, bool armor_bounce)` used across all direct-fire unit damage sites (`best_e`, stray non-splash `near_e`, and direct-fire `!is_indirect` HE splash).

- [ ] **Step 1: Write the failing test**

Add `test_damage_survival_cushion_falloff_and_deprioritization` to `tests/test_engine.c` and register in `main()`:
- **Survival cushion one-shot + reset + bypass:**
  - Spawn rank-3 `UNIT_AT` (`dmg_veh = 115 * ~2.05 = ~235`) firing at a `UNIT_LIGHT_TANK` (`hp_max = 175`, `hp = 80`, i.e., `45.7% > 25%`): after opening lethal shot, target survives (`active == true`), `hp` clamped to `175 * 0.15f` (`±0.5f`), `survival_saved == true`, gray `PARTICLE_SMOKE` burst spawned (`>= 6` smoke particles), and a second direct shot kills it (`active == false`).
  - Verify reset: another target triggered to `survival_saved = true`, then healed above `65%` HP (`hp = hp_max * 0.70f`), ticks once -> `survival_saved == false` (eligible for cushion again).
  - Verify direct-fire HE splash (`UNIT_HEAVY_TANK`, `!is_indirect`) on a bystander at `40% HP` ALSO honors the cushion (clamps to `15% HP` instead of killing outright).
  - Verify indirect artillery (`UNIT_HEAVY_ARTY`, `is_indirect`) on a target at `40% HP` (`hp = 40` soldier) BYPASSES the cushion and kills outright (`active == false`).
  - Verify `units_debug_wound_selected(..., 500.0f)` bypasses cushion and kills outright.
- **Direct-fire long-range falloff vs preserved short-range damage:**
  - Two identical `UNIT_SOLDIER` shooters firing opening shots (`first_aimed`) at identical rank-0 targets: one at `d = 2.5` (`45%` range, `<= 65%`), one at `d = 5.3` (`96%` range, `> 65%`) -> far target loses strictly less HP (`<= 0.85x` of close target's HP loss), while close target loses exact unattenuated `14.0f`.
  - Verify `UNIT_SNIPER` at `d = 9.5` vs `d = 3.0` has NO range falloff (`ASSERT_NEAR(loss_far, loss_close, 0.05)`).
- **Strict two-tier target deprioritization + moving retreating evasion:**
  - Place a `UNIT_AT` (`faction 0`) with a retreating `UNIT_TANK` (`faction 1`, `retreating = true`) at `d = 4.0` AND an active fighting `UNIT_SOLDIER` (`faction 1`, `retreating = false`) at `d = 6.0`: `UNIT_AT` shoots the active soldier first (soldier HP drops, retreating tank HP untouched).
  - Place a `UNIT_ARTILLERY` (`faction 0`) with a retreating soldier at `d = 6.0` and an active soldier at `d = 13.0`: artillery targets the active soldier at `d = 13.0`.
  - When ONLY a retreating unit is in range, shooter engages it normally; over 50 shots against a moving retreating target (`vx = 1.5f`), direct hits are strictly fewer than against an identical stationary non-retreating target, and an opening hit deals `0.85×` damage.

- [ ] **Step 2: Run tests to verify RED**

Run: `make test`
Expected: FAIL (compile error on missing `retreating`, `survival_saved` fields on `unit_t`).

- [ ] **Step 3: Implement `unit_t` fields in `src/units.h` and combat/cushion/deprioritization logic in `src/units.c`**

- Add `bool retreating;`, `bool retreat_manual;`, `bool survival_saved;`, `uint8_t retreat_fail_count;`, `float retreat_override_cd;`, `float retreat_repath_cd;` to `unit_t` in `src/units.h`.
- In `src/units.c` section 4b: for any candidate `e` with `e->retreating || e->state == UNIT_STATE_ROUTED`, add `+1000.0f` to `score` and skip `UNIT_AT` armor bonus and `-45.0f` mutual-aid bonus.
- In `src/units.c` section 4d:
  - Apply direct-fire long-range falloff (`!is_indirect && uk != UNIT_SNIPER`, `d_frac > 0.65f` -> linear ramp `1.00f` down to `0.80f` at `1.00+`).
  - Apply moving-retreating target evasion (`(tgt->retreating || tgt->state == UNIT_STATE_ROUTED) && hypotf(tgt->vx, tgt->vy) > 0.35f` -> `-0.10f` to `hit_prob` and `0.85f` to direct-hit `eff_dmg`).
  - Add static helper `apply_direct_unit_damage(...)` implementing the one-shot survival cushion (`prev_hp > hp_max * 0.25f && !survival_saved && !is_air` -> clamp `0.15f * hp_max`, `survival_saved = true`, `+22` suppression, `-15` morale, 8 gray `PARTICLE_SMOKE` puffs + sparks for armor) and wire it into direct hits (`best_e`), non-splash stray hits (`near_e`), and `!is_indirect` HE splash (`has_splash && !is_indirect`). Keep `is_indirect` splash, airstrikes, collapse, and `units_debug_wound_selected` bypassing cushion.
- In `src/units.c` section 5: reset `u->survival_saved = false` whenever `u->hp >= u->hp_max * 0.65f`.

- [ ] **Step 4: Run tests to verify GREEN**

Run: `make test`
Expected: `Summary: 74 run, 0 failed`, zero compiler warnings, zero ASan/UBSan errors.

- [ ] **Step 5: Commit Task 1**

```bash
git add src/units.h src/units.c tests/test_engine.c
git commit -m "feat: add survival cushion, long-range damage falloff, and retreating target deprioritization"
```

---

### Task 2: Expanded Rear Repair Facilities, Autonomous Retreat State Machine & Manual Retreat API

**Files:**
- Modify: `src/units.h`
- Modify: `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 `unit_t` fields (`retreating`, `retreat_manual`, `survival_saved`, `retreat_fail_count`, `retreat_override_cd`, `retreat_repath_cd`), existing `find_bldg_repair_approach`, `dist2_point_to_bldg`, `building_damage_stage`, `eject_unit_from_garrison`, `path_queue_enqueue_ex`, `path_queue_cancel_unit`.
- Produces (`src/units.h`):
  - `bool units_find_nearest_repair(const unit_world_t* w, const map_t* m, const unit_t* u, int* out_tx, int* out_ty);`
  - `int units_order_retreat_to_repair(unit_world_t* w, map_t* m, astar_ctx_t* astar, path_queue_t* q);`

- [ ] **Step 1: Write the failing tests**

Add `test_repair_facilities_auto_retreat_and_manual_override` and `test_retreat_unreachable_fallback_and_frontline_safety` to `tests/test_engine.c` and register both in `main()`:
- `test_repair_facilities_auto_retreat_and_manual_override`:
  - **Expanded fixed repair auras:**
    - Damaged friendly `UNIT_TANK` and `UNIT_SOLDIER` beside friendly non-shell `BLDG_HQ` (within `3.5` tiles) repair at `~20 HP/s` (`+38..42 HP` in `2.0 s`), refill ammo/supply, and emit spark/heal FX; enemy or SHELL (`stage >= 2`) `BLDG_HQ` does NOT repair.
    - Damaged friendly `UNIT_TANK` beside friendly `BLDG_FACTORY` repairs at `~22 HP/s`, while infantry beside `BLDG_FACTORY` does NOT heal.
    - Damaged friendly `UNIT_SOLDIER` beside friendly `BLDG_CANTEEN` heals at `~14 HP/s`, while tank beside `BLDG_CANTEEN` does NOT repair.
    - Overlapping `BLDG_HQ` + `TERRAIN_DEPOT` applies single max fixed rate (`20 HP/s`), NOT stacked `35 HP/s`.
  - **Auto-retreat + emergency speed + stay-until-80% + completion:**
    - Map with friendly `BLDG_HQ` at `(4, 15)` and damaged `UNIT_TANK` at `(18, 15)` (`hp = 70/300`, `< 30%`): on tick, `retreating == true`, armored smoke burst spawned, moves toward `(4, 15)` faster than `0.35×` (`>= 0.75×` base speed), holds fire while moving, stops inside HQ repair aura, stays `retreating == true` while `hp < 240`, and clears `retreating == false` once `hp >= 240` (`80%`).
  - **Routed -> retreating handoff:**
    - Wounded (`hp = 20/100`) routed soldier rallies to `morale >= 40` near a depot -> exits `UNIT_STATE_ROUTED` and immediately transitions to `retreating == true` until `hp >= 80`.
  - **Player `RMB` override grace (`8.0 s`) & manual `units_order_retreat_to_repair`:**
    - Critically damaged (`hp = 60/300`) retreating tank receives `units_order_move(..., 26, 15)`: `retreating` clears to `false`, `retreat_override_cd >= 7.9f`, and tank keeps advancing for `2.0 s` without auto-retreating back.
    - Calling `units_order_retreat_to_repair` on selected healthy (`100% HP`) soldier near a frontline medic routes it to the rear `BLDG_HQ` (`retreating == true`, `retreat_manual == true`, `goal_tx <= 8`), NOT stopping on tick 1 at the frontline medic.
- `test_retreat_unreachable_fallback_and_frontline_safety`:
  - **Frontline mobile support safety + besieged self-defense:**
    - Friendly `BLDG_HQ` at `(4, 15)`, friendly `UNIT_SUPPLY` at `(18, 15)`, enemy `UNIT_SOLDIER` at `(21, 15)` (`d = 3 <= 6.5`), damaged friendly `UNIT_TANK` (`hp = 70/300`) at `(17, 15)`: tank does NOT freeze next to frontline truck under fire — routes back toward rear `BLDG_HQ` (`goal_tx <= 8`).
    - When a retreating `UNIT_TANK` IS stationary inside its `BLDG_HQ` repair aura (`at_repair == true`) and an enemy enters range (`d = 5`), the repairing tank returns fire in self-defense (enemy loses HP).
  - **Unreachable repair station across unbridged water:**
    - Split `32×24` map with vertical `TERRAIN_WATER` wall at `x = 16`: friendly `UNIT_SUPPLY` on east bank `(18, 12)`, friendly `BLDG_HQ` on west bank `(4, 12)`, damaged friendly `UNIT_TANK` on west bank `(14, 12)`. If initially targeting east truck (`ASTAR_NO_PATH`), tank does NOT thrash A* every tick (`total_astar_queries` over `180` ticks `<= 6`) and cleanly falls back to west-bank `BLDG_HQ`.
    - Map with friendly `BLDG_HQ` ONLY on unreachable east bank (no west repair at all): within `6.0 s`, `retreat_fail_count` hits `2` and aborts retreat cleanly (`retreating == false`, `retreat_override_cd > 0`) so tank can fight again.

- [ ] **Step 2: Run tests to verify RED**

Run: `make test`
Expected: FAIL (undefined reference to `units_find_nearest_repair`, `units_order_retreat_to_repair`).

- [ ] **Step 3: Implement repair facilities, threat-aware finder, retreat state machine, and order hooks in `src/units.h` and `src/units.c`**

- Declare `units_find_nearest_repair` and `units_order_retreat_to_repair` in `src/units.h`.
- In `src/units.c`:
  - Add static helpers `is_friendly_facility_active(const building_t* bl, uint8_t uf)`, `point_under_enemy_threat(w, uf, x, y, 6.5f)`, `find_nearest_repair_ex(w, m, u, bool fixed_only, int skip_tx, int skip_ty, int* out_tx, int* out_ty)`, and `unit_repair_aura_state(w, m, u, &fixed_rate, &at_fixed, &at_mobile)` (reused by both healing loop and retreat hold checks).
  - Implement public `units_find_nearest_repair` and `units_order_retreat_to_repair`.
  - Update `units_order_move`, `units_order_building_interact`, and `units_order_all_cross_map` (inside `order_group_to_tile` / explicit order paths) to clear `retreating = false; retreat_manual = false; retreat_fail_count = 0u;` and set `retreat_override_cd = 8.0f` when `is_player_order` / explicit order is issued (keep AI waves/auto-cover unaffected!).
  - Update `process_path_queue` (`r.status == ASTAR_NO_PATH || r.count == 0`): increment `u->retreat_fail_count` when `u->retreating`.
  - Update section 4 (combat fire): skip firing for `u->retreating` ONLY when NOT stationary inside a repair aura (`u->retreating && (u->state != UNIT_STATE_IDLE || !at_repair_station)`).
  - Update section 5:
    - Decrement `u->retreat_override_cd` and `u->retreat_repath_cd`.
    - Apply single max fixed-facility HP repair rate (`TERRAIN_DEPOT` `15`, `BLDG_HQ` `20`, `BLDG_FACTORY` `22` veh, `BLDG_CANTEEN` `14` inf) + `BLDG_HQ` full resupply/rearm/cargo/morale + spark/heal FX.
    - Handle `UNIT_STATE_ROUTED` -> `retreating` handoff on rally when `u->hp < u->hp_max * 0.65f`.
    - Run autonomous retreat entry, arrival hold (`at_safe_repair`), `2.0 s`-throttled repath + fallback/abort after 2 failures, and `80%`/`90%` completion (returning AI defenders to `post_x, post_y`).
    - Apply emergency withdrawal speed (`inj_mult >= 0.80f`, eased pinned penalty `0.65f`/`0.85f`) while `u->retreating || u->state == UNIT_STATE_ROUTED`.

- [ ] **Step 4: Run tests to verify GREEN**

Run: `make test`
Expected: `Summary: 76 run, 0 failed`, zero compiler warnings, zero ASan/UBSan errors.

- [ ] **Step 5: Commit Task 2**

```bash
git add src/units.h src/units.c tests/test_engine.c
git commit -m "feat: add rear repair facilities, autonomous retreat-to-repair loop, and manual retreat API"
```

---

### Task 3: Retreat Visuals, HUD/Inspector Feedback, Hotkeys & Cross-Platform Verification

**Files:**
- Modify: `src/render.c`
- Modify: `src/main.c`

**Interfaces:**
- Consumes: Task 1 (`u->retreating`), Task 2 (`units_order_retreat_to_repair`).
- Produces: user-facing `R` (Campaign) / `Shift+R` (Campaign & Sandbox) retreat hotkey, cyan retreat path overlay, `STATE:RETREAT` & `RET:%d` inspector readouts, and Campaign HUD `R:RETREAT` prompt.

- [ ] **Step 1: Add retreat visuals and inspector/HUD readouts in `src/render.c`**

- In `draw_overlays` (path line coloring): if `u->state == UNIT_STATE_ROUTED` draw orange `(255, 160, 50, alpha)`, else if `u->retreating` draw cyan `(95, 215, 255, alpha)`, else green `(115, 255, 145, alpha)`.
- In `hud_sel_t` / `hud_sel_collect`: track `int sel_retreating;` (`if (u->retreating) s.sel_retreating++;`).
- In `emit_unit_inspector`:
  - Single-unit readout: show `"RETREAT"` when `u->retreating && u->state != UNIT_STATE_ROUTED` (otherwise `k_st[u->state]`).
  - Group readout: append `RET:%d` alongside `GAR/WND/PIN/RT`.
- In `draw_campaign_hud`: include `R:RETREAT` in the controls hint line (`TAB/[HQ]:SELECT HQ  R:RETREAT  F1-F12:PRODUCE ...`).
- In `render_frame` overhead micro-icon block: when `u->retreating && u->psych_state != PSYCH_ROUTED`, show `SPR_ICON_HEAL` if `u->heal_fx_timer > 0.0f` else `SPR_ICON_INJURED`.

- [ ] **Step 2: Wire `R` (Campaign) and `Shift+R` (Campaign & Sandbox) retreat hotkey in `src/main.c`**

- In `event()` `SAPP_EVENTTYPE_KEY_DOWN` shared playing keys (before mode split):
  - If `g_app->shift_down && ev->key_code == SAPP_KEYCODE_R`: call `(void)units_order_retreat_to_repair(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);` and `break;` (so Sandbox does not toggle Road brush on `Shift+R`).
- In `GAME_MODE_CAMPAIGN` key switch:
  - Add `case SAPP_KEYCODE_R:` calling `(void)units_order_retreat_to_repair(&g_app->world, &g_app->map, &g_app->astar, &g_app->queue);`.

- [ ] **Step 3: Run full Linux + Win64 verification matrix**

Run:
```bash
make test
make -B BACKEND=glcore iso-sokol
make -B BACKEND=gles3 iso-sokol
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --no-audio
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --smoke-campaign --no-audio
make -B win64 && make -B win64-gl && make win64-dist && make -B test_engine.exe
WINEDEBUG=-all wine ./test_engine.exe
DISPLAY=:0 LIBGL_ALWAYS_SOFTWARE=1 WINEDEBUG=-all timeout 25 wine ./iso-sokol.exe --smoke-frames=30 --smoke-campaign --no-audio | cat
```
Expected:
- Linux `make test`: `Summary: 76 run, 0 failed`, 0 warnings, 0 ASan/UBSan errors.
- Wine `test_engine.exe`: `Summary: 76 run, 0 failed`.
- All Linux (`gles3`, `glcore`) and Win64 (`d3d11`, `glcore`) builds: exit 0, 0 compiler warnings.
- Linux and Wine smoke runs: `SMOKE OK ... slog_errors=0`.

- [ ] **Step 4: Commit Task 3**

```bash
git add src/render.c src/main.c
git commit -m "feat: add retreat path visuals, HUD/inspector indicators, and R/Shift+R retreat hotkey"
```
