# Campaign, Menu, Home/Enemy HQ, Economy & Veteran Carryover Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a native pixel menu, 5-mission escalating campaign, destructible `2×2` player/enemy `BLDG_HQ` command bases, requisition economy with 12-class HQ unit production and symmetric AI reinforcement, persistent veteran carryover (`campaign.sav`), and experience-scaled unit survivability to `iso-sokol`.

**Architecture:** Build cleanly on top of the existing C11/Sokol engine: add veteran survivability queries, `BLDG_HQ` map/atlas/combat hooks, and per-tick bounty counters into `map.c`/`atlas.c`/`units.c`; isolate all campaign progression, 5-mission definitions, requisition economy, build queues, scrap salvage, and atomic disk persistence inside a new `src/campaign.h/.c` core module (sized with `CAMPAIGN_MAX_FACTIONS 4` for future multiplayer readiness); wire screen state machine, scaled `Semplice` menu/HUD panels, HQ selection/production bar, and input gating into `src/render.h/.c` and `src/main.c`.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`), Sokol (`sokol_app`, `sokol_gfx`, `sokol_gl`, GLES3 + GLCore), zero external libraries, ASan+UBSan unit test suite (`tests/test_engine.c`).

**Spec:** `docs/superpowers/specs/2026-12-29-campaign-menu-hq-economy-design.md`

## Global Constraints

- Zero external dependencies; pure C11 (`-std=c11 -Wall -Wextra`) with zero compiler warnings under both `BACKEND=gles3` and `BACKEND=glcore`.
- Zero per-frame or per-tick heap allocations (`malloc`/`calloc` forbidden inside `units_tick`, `campaign_tick`, `render_frame`).
- UI text is strictly ASCII `32..126` (built-in `Semplice 8px` atlas font, scaled by integer factors `1, 2, 3`).
- Preserve existing atlas layout `y <= 710` untouched; new `SPR_BLDG_HQ_*` sprites live at `y = 716..760`.
- Preserve `map_generate_demo` output, Sandbox behavior, all 66 existing unit tests, and `--smoke-frames=*` CLI behavior (`slog_errors=0`, bypassing menus into `SCREEN_PLAYING`).
- Never silently truncate saved veterans; never allow infantry to garrison an enemy `BLDG_HQ`; keep AI `fog[1]` POV honest.

## Review Focus

1. **RMB-clicking an empty (`occupant_count == 0`) enemy `BLDG_HQ` with infantry or mixed squads** must always issue an attack/demolition order (`target_bldg`), never a garrison order (`enter_bldg`) — pinned in Task 1.
2. **HQ perimeter temporarily blocked when `build_timer <= 0`** must hold the front queue slot (`build_timer = 0.25f`) and retry without dropping the paid unit, refunding twice, or spawning inside impassable terrain — pinned in Task 2.
3. **Veteran roster overflow (`roster_count > pop_cap - 8`) and replaying an earlier mission (`active_mission < current_mission`)** must preserve undeployed veterans in reserve and leave frontier progression/roster intact on replay — pinned in Task 3.
4. **Missing, truncated, or malformed `campaign.sav` (out-of-range mission index, bad unit kind, oversized roster count)** must fall back safely to clean defaults with zero ASan/UBSan violations — pinned in Task 3.
5. **Menu/HQ-bar clicks must consume mouse events without leaking clicks to terrain or deselecting units**, and `--smoke-frames=30` (both Sandbox and `--smoke-campaign`) must bypass `SCREEN_MAIN_MENU` cleanly — pinned in Task 4.

---

### Task 1: Veteran Survivability, `BLDG_HQ` Map/Combat Hooks, Bounty Counters & HQ Sprites

**Files:**
- Modify: `src/map.h`, `src/map.c`
- Modify: `src/atlas.h`, `src/atlas.c`
- Modify: `src/units.h`, `src/units.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: existing `building_t`, `map_add_building`, `building_damage_stage`, `unit_rank_from_xp`, `unit_precision`, `units_tile_fog`, `atlas_t`.
- Produces:
  - `src/map.h`: `BLDG_HQ = 9` in `building_kind_t`; `int map_place_hq(map_t* m, int tx, int ty, uint8_t faction, float hp);`
  - `src/atlas.h`: `SPR_BLDG_HQ_OK`, `SPR_BLDG_HQ_DMG`, `SPR_BLDG_HQ_SHELL`
  - `src/units.h`: `float unit_damage_taken_mult(const unit_t* u);`, `float unit_supp_taken_mult(const unit_t* u);`, `uint8_t units_bldg_fog(const unit_world_t* w, uint8_t faction, const building_t* b);`, `uint32_t bounty_earned[2];` on `unit_world_t`, `uint32_t unit_kill_bounty(unit_kind_t k);`

- [ ] **Step 1: Write the failing tests**

Add `test_veteran_survivability_and_evasion` and `test_bldg_hq_placement_combat_bounty_and_atlas` to `tests/test_engine.c` and register both in `main()`:
- `test_veteran_survivability_and_evasion`:
  - Verify `unit_damage_taken_mult`: rank-0 rookie (`xp=0, frags=0`) == `1.00f` (`1e-4`), rank-1 regular (`xp=120, frags=2`) in `[0.76f, 0.84f]`, rank-2 veteran (`xp=350, frags=4`) in `[0.58f, 0.66f]`, rank-3 elite (`xp=750, frags=8`) == `0.46f` (`0.02f`).
  - Verify `unit_supp_taken_mult`: rank-0 == `1.00f`, rank-2 <= `0.74f`, rank-3 == `0.55f` (`0.02f`).
  - Controlled firefight: identical rank-2 shooters firing equal opening shots (`first_aimed`) at a rank-0 rookie target vs. rank-3 elite target -> elite loses `<= 0.50×` the HP and `<= 0.62×` the suppression of the rookie; over 50 follow-up shots (`shots_fired >= 1`), direct hits on rank-3 elite target are strictly fewer than on rank-0 target.
  - Verify `units_debug_wound_selected(..., 42.0f)` still deals exact `42.0f` to a rank-3 elite (debug tool unaffected).
- `test_bldg_hq_placement_combat_bounty_and_atlas`:
  - `map_place_hq(m, 10, 10, 1u, 650.0f)` returns `bid >= 0`, `w == 2, h == 2`, `hp == 650.0f`, `hp_max == 650.0f`, `kind == BLDG_HQ`, refuses overlapping `TERRAIN_DEPOT` (returns `-1` and keeps depot intact).
  - RMB `units_order_building_interact` on empty (`occupant_count == 0`) enemy `BLDG_HQ` with selected `UNIT_SOLDIER` + `UNIT_TANK` sets `target_bldg == bid` and `enter_bldg == -1` for BOTH infantry and tank (never garrisons enemy HQ). Friendly infantry RMB on own `BLDG_HQ` (`faction == 0`) sets `enter_bldg == bid`.
  - Standing `UNIT_SOLDIER` with no enemy unit in range auto-targets visible enemy `BLDG_HQ` and damages it; `units_bldg_fog` returns `FOG_VISIBLE` when only the SE tile `(tx+1, ty+1)` of `2×2` HQ is visible.
  - Destroying an enemy unit and collapsing enemy `BLDG_HQ` increments `w->bounty_earned[0]` (`> 0`).
  - Atlas test: `SPR_BLDG_HQ_OK/DMG/SHELL` have `pw == 56, ph == 44`, `py >= 716`, non-empty pixels, and zero overlap with existing `SPR_COUNT` rectangles.

- [ ] **Step 2: Run tests to verify RED**

Run: `make test`
Expected: FAIL (compile error on missing `BLDG_HQ`, `map_place_hq`, `unit_damage_taken_mult`, `SPR_BLDG_HQ_OK`).

- [ ] **Step 3: Implement `BLDG_HQ` in `src/map.h` and `src/map.c`**

- Add `BLDG_HQ = 9` to `building_kind_t` (`src/map.h`).
- Update `map_add_building` (`bw = 2, bh = 2`, `hp = 900.0f`, `cap = 6u`), `building_cover_dmg` (`0.20f`), `building_cover_supp` (`0.25f`).
- Implement `int map_place_hq(map_t* m, int tx, int ty, uint8_t faction, float hp)`: validates `2×2` bounds and rejects if any cell is `TERRAIN_WATER`, `TERRAIN_DEPOT`, or already `bldg_at >= 0`; clears rocks/props on `2×2` to `TERRAIN_ROAD`, calls `map_add_building(m, tx, ty, BLDG_HQ, faction, 0u)`, overrides `hp = hp_max = hp` (when `hp > 0.0f`), and returns `bid`.

- [ ] **Step 4: Implement `SPR_BLDG_HQ_OK/DMG/SHELL` in `src/atlas.h` and `src/atlas.c`**

- Add `SPR_BLDG_HQ_OK`, `SPR_BLDG_HQ_DMG`, `SPR_BLDG_HQ_SHELL` right before `SPR_COUNT` in `src/atlas.h`.
- Draw 3 stages (`56×44`, `x = 2, 62, 122`, `y = 716`, pivot matching `BLDG_FACTORY`) in `src/atlas.c`: reinforced concrete command bastion, angled sandbag parapet, twin communications radio mast + flag pennant, progressive battle scars/shell damage on stages 1 & 2.

- [ ] **Step 5: Implement veteran survivability, HQ combat rules, `units_bldg_fog`, and bounty counters in `src/units.h` and `src/units.c`**

- Add `unit_damage_taken_mult`, `unit_supp_taken_mult`, `units_bldg_fog`, `unit_kill_bounty`, and `uint32_t bounty_earned[2]` to `src/units.h`.
- Implement formulas from Spec §4.1 (`unit_damage_taken_mult` clamped `[0.46f, 1.00f]`, `unit_supp_taken_mult` clamped `[0.55f, 1.00f]`, target evasion `-0.04f * target_rk` on direct fire `hit_prob`).
- Apply `unit_damage_taken_mult` and `unit_supp_taken_mult` to all combat damage/suppression sites (direct hits, HE splash, stray near-hits, garrison splash, airstrike blasts), NOT to `units_debug_wound_selected` or building collapse crush.
- Guard `units_order_building_interact` (`can_inf_enter` requires `b->kind != BLDG_HQ || b->faction == 0u`); extend section 4c auto-targeting so all armed units auto-target hostile visible `BLDG_HQ` (using `units_bldg_fog`); credit `w->bounty_earned[killer_f]` on enemy kills (`unit_kill_bounty`) and hostile building collapses (`120` for `BLDG_HQ`, `60` for `BLDG_FACTORY`/`BLDG_WAREHOUSE`/`BLDG_BUNKER`, `40` for others).

- [ ] **Step 6: Run tests to verify GREEN**

Run: `make test`
Expected: `Summary: 68 run, 0 failed`, zero compiler warnings, zero ASan/UBSan errors.

- [ ] **Step 7: Commit Task 1**

```bash
git add src/map.h src/map.c src/atlas.h src/atlas.c src/units.h src/units.c tests/test_engine.c
git commit -m "feat: add veteran survivability, BLDG_HQ command base, HQ sprites, and kill bounties"
```

---

### Task 2: Campaign Core — Requisition Economy, HQ Production Queue, Scrap Salvage & AI Production

**Files:**
- Create: `src/campaign.h`, `src/campaign.c`
- Modify: `Makefile` (add `src/campaign.c` to `CORE_SRCS`)
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: `BLDG_HQ`, `map_place_hq`, `building_damage_stage`, `units_spawn`, `units_bldg_fog`, `w->bounty_earned[2]`, `path_queue_enqueue_ex`, `map_tile_move_cost`.
- Produces (`src/campaign.h`):
  - `CAMPAIGN_MAX_FACTIONS 4`, `HQ_QUEUE_MAX 5`, `CAMPAIGN_MISSION_COUNT 5`, `CAMPAIGN_MAX_ROSTER 128`, `CAMP_PRODUCE_COUNT 12`
  - Enums: `app_screen_t`, `game_mode_t`, `campaign_outcome_t`
  - Structs: `faction_econ_t`, `veteran_entry_t`, `campaign_mission_t`, `campaign_t`
  - Functions:
    - `uint32_t campaign_unit_cost(unit_kind_t k);`
    - `float campaign_unit_build_time(unit_kind_t k);`
    - `unit_kind_t campaign_produce_kind(int slot);` (`0..11`)
    - `const char* campaign_produce_label(int slot);`
    - `bool campaign_hq_enqueue(campaign_t* c, const map_t* m, const unit_world_t* w, uint8_t faction, unit_kind_t kind);`
    - `bool campaign_hq_cancel_last(campaign_t* c, uint8_t faction);`
    - `void campaign_hq_set_rally(campaign_t* c, const map_t* m, uint8_t faction, int tx, int ty);`
    - `int campaign_count_faction_units(const unit_world_t* w, uint8_t faction);`
    - `void campaign_tick(campaign_t* c, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q, float dt);`

- [ ] **Step 1: Write the failing tests**

Add `test_campaign_economy_production_rally_and_scrap` and `test_campaign_ai_production_and_honest_fow_hq_spot` to `tests/test_engine.c` and register in `main()`:
- `test_campaign_economy_production_rally_and_scrap`:
  - Setup `32×32` map with player `BLDG_HQ` (`(6,10)`), player `BLDG_WAREHOUSE` (`(10,10)`), neutral `BLDG_FACTORY` (`(14,10)` occupied by player infantry), player `TERRAIN_DEPOT` (`(8,14)`), and `PROP_SCRAP` tile at `(16,14)`.
  - Verify `econ[0].req_rate` equals `8 + 3 + 5 + 2 = 18.0f` REQ/s; destroying warehouse drops rate to `15.0f`; destroying HQ drops passive rate to `0.0f`.
  - Verify `campaign_hq_enqueue(..., UNIT_SOLDIER)` deducts `40 REQ`, `campaign_hq_cancel_last` refunds `40 REQ`; queueing `UNIT_TANK` (`220 REQ`, `9.5 s`) with rally point `(18, 10)` spawns a `rank 0` `UNIT_TANK` after `9.5 s` and orders it moving toward `(18, 10)`.
  - Verify perimeter-blocked HQ (surrounded completely by `TERRAIN_ROCK` ring): when `build_timer` hits `0`, unit stays in `queue[0]` (`build_timer > 0`, no double charge, no spawn on rock); clearing 1 perimeter tile spawns the queued unit on the next tick.
  - Verify `UNIT_SUPPLY` within `2.5` tiles of `PROP_SCRAP` salvages `+15 REQ`, clears `PROP_SCRAP` (`m->scrap == 0`), and obeys `1.0 s` per-truck throttle on two adjacent scrap tiles.
- `test_campaign_ai_production_and_honest_fow_hq_spot`:
  - Setup map with player HQ at `(6, 10)` and AI HQ at `(24, 10)`, `fog_enabled = true`, AI `req = 400.0f`, `pop_cap = 20`, `income_mult = 1.0f`.
  - Tick `10.0 s`: AI produces at least 1 unit from its HQ (`ai_count > 0`) and spends REQ; `econ[1].ai_hq_spotted` remains `false` (player HQ outside `fog[1]`), and AI units do NOT receive blind orders to `(6, 10)`.
  - Spawn an AI `UNIT_DRONE` near `(8, 10)` so `fog[1]` observes player HQ -> within `1.0 s`, `econ[1].ai_hq_spotted == true` and AI wave orders units toward player HQ.

- [ ] **Step 2: Run tests to verify RED**

Run: `make test`
Expected: FAIL (`campaign.h: No such file or directory`).

- [ ] **Step 3: Create `src/campaign.h` and `src/campaign.c` (economy, production, scrap, AI) and add to `Makefile`**

- Add `src/campaign.c` to `CORE_SRCS` in `Makefile`.
- Define all structs/enums/catalog functions cleanly in `src/campaign.h` and implement in `src/campaign.c` matching Spec §4.2 & §4.3 exact costs, build times, income weights (`+8/+5/+3/+2/+2`), `PROP_SCRAP` salvage (`+15 REQ`, `1.0 s` per-truck cooldown stored on `campaign_t` array `float salvage_cd[MAX_UNITS]`), perimeter spawn search with vehicle passability + `0.25 s` blocked retry, AI production cadence (`3.5..6.0 s`), and honest `fog[1]` HQ spotting.

- [ ] **Step 4: Run tests to verify GREEN**

Run: `make test`
Expected: `Summary: 70 run, 0 failed`, zero compiler warnings, zero ASan/UBSan errors.

- [ ] **Step 5: Commit Task 2**

```bash
git add Makefile src/campaign.h src/campaign.c tests/test_engine.c
git commit -m "feat: add campaign requisition economy, HQ production queue, scrap salvage, and AI reinforcements"
```

---

### Task 3: 5-Mission Progression, Veteran Roster Carryover, Reserve Preservation & Atomic Persistence

**Files:**
- Modify: `src/campaign.h`, `src/campaign.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 (`map_place_hq`, `units_spawn`, `unit_rank_from_xp`), Task 2 (`campaign_t`, `faction_econ_t`, `campaign_tick`).
- Produces (`src/campaign.h`):
  - `const campaign_mission_t* campaign_get_mission(int idx);` (`0..4`)
  - `void campaign_init(campaign_t* c);`
  - `void campaign_new(campaign_t* c);`
  - `void campaign_start_mission(campaign_t* c, int mission_idx, map_t* m, unit_world_t* w, astar_ctx_t* astar, path_queue_t* q);`
  - `campaign_outcome_t campaign_check_outcome(const campaign_t* c, const map_t* m);`
  - `void campaign_on_victory(campaign_t* c, const unit_world_t* w, const char* save_path_or_null);`
  - `void campaign_on_defeat(campaign_t* c);`
  - `bool campaign_default_save_path(char* out_buf, size_t cap);`
  - `bool campaign_save_to_path(const campaign_t* c, const char* path);`
  - `bool campaign_load_from_path(campaign_t* c, const char* path);`

- [ ] **Step 1: Write the failing tests**

Add `test_campaign_5_missions_victory_defeat_and_veteran_carryover` and `test_campaign_save_load_reserve_and_replay_protection` to `tests/test_engine.c` and register in `main()`:
- `test_campaign_5_missions_victory_defeat_and_veteran_carryover`:
  - Verify all 5 missions (`0..4`) start cleanly via `campaign_start_mission` with exact map dimensions (`96, 112, 112, 128, 128`), active player & enemy `BLDG_HQ` (`hq_bldg_id >= 0`, exact mission HP), at least 2 neutral warehouses placed, and mission climate applied (Mission 3 `freeze_level == 1.0f`, `temperature_c == -12.0f`).
  - Start Mission 0, award XP/frags to 3 surviving player units, damage them to 25% HP and 0 ammo, collapse enemy `BLDG_HQ` -> `campaign_check_outcome == CAMP_OUTCOME_VICTORY` -> `campaign_on_victory(c, w, NULL)` advances `current_mission == 1`, `unlocked_mission == 1`, `missions_won == 1`, stores survivors sorted by XP descending.
  - Start Mission 1 -> carried veterans spawn with preserved `kind, xp, frags, rank` and restored `hp == hp_max`, `ammo == ammo_max`, `supply == supply_max`.
  - Collapse player `BLDG_HQ` -> `campaign_check_outcome == CAMP_OUTCOME_DEFEAT` -> `campaign_on_defeat` preserves pre-mission `roster` intact for retry.
- `test_campaign_save_load_reserve_and_replay_protection`:
  - Populate `c->roster` with `60` veterans (`xp = 100..690`), start Mission 0 (`pop_cap = 48` -> `max_deploy = 40`): verify 40 top veterans deploy, `reserve_count == 20`, and on Victory surviving deployed + 20 reserve merge back into `c->roster` without dropping the 20 reserve units.
  - Set `c->unlocked_mission = 3`, `c->current_mission = 3`, `c->missions_won = 3`, save roster snapshot; start & win Mission 0 (replay): verify `c->current_mission` stays `3`, `c->unlocked_mission` stays `3`, `c->missions_won` stays `3`, and frontier `c->roster` is unchanged!
  - Save to `/tmp/iso_sokol_test_camp.sav`, load into a fresh `campaign_t`, verify exact field & roster equality (`unlink` temp file).
  - Write truncated/corrupt/out-of-bounds save file (`/tmp/iso_sokol_test_corrupt.sav`) with `unlocked 99`, `roster_count 9999`, `u 99 500 2 9` -> `campaign_load_from_path` returns `false` and leaves `campaign_t` in clean valid defaults (`unlocked == 0, roster_count == 0`, zero ASan/UBSan issues).

- [ ] **Step 2: Run tests to verify RED**

Run: `make test`
Expected: FAIL (undefined reference to `campaign_init`, `campaign_start_mission`, etc.).

- [ ] **Step 3: Implement 5-mission loader, veteran carryover/reserve, outcome checks, and atomic persistence in `src/campaign.h` and `src/campaign.c`**

- Encode the exact 5-mission table from Spec §4.4 (`OP.01 BRIDGEHEAD` .. `OP.05 FINAL BASTION`).
- In `campaign_start_mission`: generate map via `map_generate_demo`, apply mission climate (`weather.auto_weather = false; auto_temp = false;`, set `weather.kind`, `temperature_c`, `freeze_level`), place player & enemy `BLDG_HQ` via `map_place_hq` (with fallback spiral search around `west_dx - 3, mid_y - 1` / `east_dx + 2, mid_y - 1`), place 2 neutral bridgehead `BLDG_WAREHOUSE`s + mission-scaled defensive bunkers/sandbags around enemy HQ, initialize `econ[0..1]` (`pop_cap`, `req`, `income_mult`, rally points), deploy top `min(roster_count, econ[0].pop_cap - 8)` veterans + stash overflow in `reserve[]`, fill up to `player_start_units` with `rank 0` recruits, spawn enemy defenders & bunker garrisons, and compute initial fog (`units_update_fog`).
- Implement `campaign_on_victory` (frontier vs. replay protection), `campaign_on_defeat`, atomic `campaign_save_to_path` (`<path>.tmp` + `rename`, recursive parent dir creation), and defensive `campaign_load_from_path`.

- [ ] **Step 4: Run tests to verify GREEN**

Run: `make test`
Expected: `Summary: 72 run, 0 failed`, zero compiler warnings, zero ASan/UBSan errors.

- [ ] **Step 5: Commit Task 3**

```bash
git add src/campaign.h src/campaign.c tests/test_engine.c
git commit -m "feat: add 5-mission campaign progression, veteran carryover/reserve, and atomic save/load"
```

---

### Task 4: Native Pixel Menu UI, HQ Selection & Production Bar, Campaign HUD & App Integration

**Files:**
- Modify: `src/render.h`, `src/render.c`
- Modify: `src/main.c`
- Test: `tests/test_engine.c` (UI hit-test & button rect helper test if in `campaign.h` or pure layout check)

**Interfaces:**
- Consumes: Task 1 (`BLDG_HQ`, `SPR_BLDG_HQ_OK/DMG/SHELL`, `units_bldg_fog`), Task 2 & 3 (`campaign_t`, `app_screen_t`, `game_mode_t`, `campaign_hq_enqueue`, `campaign_hq_cancel_last`, `campaign_hq_set_rally`, `campaign_start_mission`, `campaign_tick`, `campaign_check_outcome`, `campaign_on_victory`, `campaign_on_defeat`, `campaign_save_to_path`, `campaign_load_from_path`).
- Produces:
  - `src/render.h`: `render_view_t` fields (`screen`, `game_mode`, `hq_selected`, `menu_cursor`, `mouse_x`, `mouse_y`, `const campaign_t* campaign`, `ui_button_t ui_buttons[24]`, `int ui_button_count`)
  - `src/campaign.h` / `src/campaign.c`: `ui_button_t` struct (`x, y, w, h`, `int action`, `const char* label`, `bool enabled`) and pure `int ui_hit_test(const ui_button_t* btns, int count, float sx, float sy);` (unit-tested in `tests/test_engine.c`)

- [ ] **Step 1: Add scaled text renderer, `BLDG_HQ` world visuals, Campaign HUD, HQ Production Bar & Menu Overlays in `src/render.h` and `src/render.c`**

- Add `push_semplice_text_scaled(r, atlas, x, y, text, color, int scale)` (`scale = 1, 2, 3`).
- Wire `BLDG_HQ` in `building_sprite_id` (`SPR_BLDG_HQ_OK + st`), tint own/enemy HQ cleanly, draw overhead world HP bar + pulsing red `TARGET HQ` marker above explored/visible enemy HQ and green `HQ` marker above player HQ, and draw dashed rally line + rally flag when `view->hq_selected`.
- Update `render_frame` to populate `view->ui_buttons[]` identically for both drawing and `main.c` click handling (`render_ui_hit_test` returns button action ID or `-1`):
  - `SCREEN_MAIN_MENU`: `CONTINUE`, `NEW CAMPAIGN`, `MISSION SELECT`, `SANDBOX`, `QUIT` centered over live scenic map.
  - `SCREEN_MISSION_SELECT`: 5 mission rows (locked/unlocked/done badge, map/climate/HQ HP) + `BACK`.
  - `SCREEN_BRIEFING`: mission title, objective (`DESTROY ENEMY HQ`), climate, starting REQ, carried-over veteran rank breakdown, `DEPLOY`, `BACK`.
  - `SCREEN_PLAYING` (Campaign): top bar displays `REQ: N (+R/s)  POP: A/B  OUR HQ: H/M  ENEMY HQ: H/M` + clickable `[HQ]` button; when `hq_selected` (or always compact bar when no units selected), bottom bar renders the 12 clickable production cards (`F1 INF 40`..`F12 DRN 110`), active build progress bar, queue slots (`Q: N/5`, RMB cancels), and rally point; unit inspector stays visible when units are selected.
  - `SCREEN_PAUSED`: `RESUME`, `RESTART MISSION`, `MAIN MENU`, `QUIT`.
  - `SCREEN_VICTORY` / `SCREEN_DEFEAT`: outcome banner, KIA/losses/surviving veterans stats, `NEXT MISSION` (or `CAMPAIGN COMPLETE`), `RETRY MISSION`, `MAIN MENU`.

- [ ] **Step 2: Wire Campaign state machine, menu input, HQ controls, input gating & CLI flags in `src/main.c`**

- Add `campaign_t campaign;` and `char save_path[512];` to `app_state_t`.
- On `init()`:
  - Load `campaign.sav` via `campaign_default_save_path` + `campaign_load_from_path`.
  - If `--smoke-frames > 0`: if `--smoke-campaign`, start Mission 0 in `GAME_MODE_CAMPAIGN` + `SCREEN_PLAYING`; else start classic 128×128 sandbox in `GAME_MODE_SANDBOX` + `SCREEN_PLAYING`.
  - Otherwise boot into `SCREEN_MAIN_MENU` with scenic camera framing the central valley (drifting gently on menu background while combat is paused).
- On `frame()`:
  - Only step `units_tick` (and `campaign_tick` + `campaign_check_outcome` in `GAME_MODE_CAMPAIGN`) when `screen == SCREEN_PLAYING && !paused`.
  - On `CAMP_OUTCOME_VICTORY` -> call `campaign_on_victory(&g_app->campaign, &g_app->world, g_app->save_path)`, transition to `SCREEN_VICTORY`.
  - On `CAMP_OUTCOME_DEFEAT` -> call `campaign_on_defeat(&g_app->campaign)`, transition to `SCREEN_DEFEAT`.
- Update `main_building_sprite_id` to handle `BLDG_HQ` (`SPR_BLDG_HQ_OK + st`) and use `units_bldg_fog` in `pick_building_at_screen` so `2×2` HQ selection/targeting works from all sides.
- On `event()`:
  - Route LMB clicks through `ui_hit_test(g_app->view.ui_buttons, g_app->view.ui_button_count, x, y)` FIRST; if hit, execute button action and **consume event** (never leak to terrain/selection!). Also add `test_ui_hit_test_bounds_and_disabled` in `tests/test_engine.c`.
  - Support keyboard menu navigation (`Up/Down/W/S`, `Enter/Space`, `Esc`).
  - In `SCREEN_PLAYING` + `GAME_MODE_CAMPAIGN`:
    - LMB on player `BLDG_HQ` or `Tab` selects HQ (`hq_selected = true`, clears unit selection); selecting units clears `hq_selected`.
    - RMB on terrain while `hq_selected` sets HQ rally point (`campaign_hq_set_rally`).
    - `F1..F12` always queues slots `0..11` at player HQ; `Backspace` cancels last queued unit.
    - Disable debug/editor/cheat keys (`1..4`, `T`, `F`, `X`, `C`, `V`, `B`, `R`, `M`, `L`, `N`, `Y`, `I`, `O`, `Z`).
    - `J` airstrike checks `econ[0].req >= 120.0f` and `air_cd[0] <= 0.0f`, deducting `120.0f` REQ on launch.
    - `ESC` opens `SCREEN_PAUSED` (if no brush active).
  - In `GAME_MODE_SANDBOX`, preserve all existing keybindings/brushes/free airstrike unchanged; `ESC` toggles `SCREEN_PAUSED` when no brush is active (so player can return to Main Menu cleanly).

- [ ] **Step 3: Run full verification suite (tests, both GL backends, Sandbox + Campaign headless smoke)**

Run:
```bash
make test
make clean && make BACKEND=glcore iso-sokol
make clean && make BACKEND=gles3 iso-sokol
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --no-audio
DISPLAY=:0 ./iso-sokol --smoke-frames=30 --smoke-campaign --no-audio
```
Expected:
- `make test`: `Summary: 72 run, 0 failed`, 0 ASan/UBSan errors, 0 warnings.
- Both `glcore` and `gles3` builds: exit 0, 0 compiler warnings.
- Both `--smoke-frames=30` runs: `SMOKE OK ... slog_errors=0`.

- [ ] **Step 4: Commit Task 4**

```bash
git add src/render.h src/render.c src/main.c
git commit -m "feat: add pixel menu UI, HQ production bar, campaign flow, and input gating"
```
