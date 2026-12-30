# iso-sokol (`v0.5.0`)

Lightweight C11 + [Sokol](https://github.com/floooh/sokol) isometric tactical RTS engine with zero external runtime dependencies, procedural pixel sprite atlas, smooth 3D terrain mesh, combined-arms combat, 5-mission campaign with persistent veteran carryover, and optional SuperCollider OSC sonification.

## Features
- **5-Mission Campaign & Persistent Veterans:** Destructible `2×2` home & enemy `BLDG_HQ` command bases, requisition economy (HQ base, factories, warehouses, canteens, depots, kill bounties, supply-truck scrap salvage), 12-class HQ production queue with rally points, symmetric AI reinforcement under honest Fog of War, and atomic save/load (`campaign.sav`).
- **Tactical Combat & Simulation:** 14 unit classes (infantry, grenadiers, MG, sniper, AT, medic, supply truck, scout, light/medium/heavy tanks, artillery, heavy artillery, recon drone), steep rookie-to-elite accuracy & survivability scaling, one-shot anti-insta-kill survival cushion with defensive armor smoke, long-range direct-fire damage falloff, autonomous & manual retreat-to-repair (`BLDG_HQ`, `BLDG_FACTORY`, `BLDG_CANTEEN`, `TERRAIN_DEPOT`, `UNIT_SUPPLY`, `UNIT_MEDIC`), suppression/morale/pinning/routing, building garrisoning & demolition, weather & river/mud freezing, airstrikes, and budgeted A* pathfinding.
- **Smooth 3D Terrain & Pixel Renderer:** Continuous sloped heightfield with cast shadows, cliff skirts, procedural `512×1024` sprite atlas, and scaled `Semplice 8px` retro UI.
- **Cross-Platform Backends:** Linux (`GLES3` / `GLCore`), Windows x86_64 native (`Direct3D 11` / `GLCore` via MinGW-w64).
- **Optional Audio:** Real-time spatialized SuperCollider OSC engine (`audio/iso_sokol_audio.scd`, toggle with `U` or disable with `--no-audio`).

## Build

Requires `sokol` headers in `../sokol` (override via `SOKOL=/path/to/sokol`).

### Linux
```bash
make                        # GLES3 (default)
make BACKEND=glcore         # Desktop OpenGL 4.1 Core
make test                   # 77 ASan + UBSan engine unit tests
make bench                  # A* & simulation throughput benchmark
```

### Windows x86_64 Cross-Compile (from Linux via MinGW-w64)
```bash
make win64                  # iso-sokol.exe (Direct3D 11, standalone static-libgcc)
make win64-gl               # iso-sokol-gl.exe (OpenGL 4.1 Core fallback)
make win64-dist             # dist/iso-sokol-win64/ (exe + audio script)
make win64-test             # cross-compile & run test_engine.exe under Wine
```

### Shaders
```bash
make shader                 # regenerates src/*.glsl.h for glsl410:glsl300es:hlsl5 via sokol-shdc
```

## Controls
- **Camera:** `WASD` / arrows / middle-mouse drag, mouse wheel zoom
- **Select & Order:** `LMB` click or drag box (`Shift` additive, double-click selects class), `RMB` move / attack / garrison / demolish (overrides retreat for 8 s), `R` (Campaign) / `Shift+R` (Campaign & Sandbox) retreat selected units to nearest rear repair/medical station
- **Campaign HQ:** `Tab` or click HQ / `[HQ]` button, `F1`–`F12` or click cards to produce, `Backspace` cancels last queued unit, `RMB` sets rally point, `J` calls airstrike (`120 REQ`)
- **Overlays & System:** `E` enemy ranges, `P` path display mode, `G` tile grid, `H` HUD toggle, `U` SuperCollider OSC audio, `[`/`]`/`0` sim speed, `Space` pause sim, `Esc` pause menu
- **Sandbox Mode:** accessible from the main menu with full terrain/elevation brushes and debug tools (`1`–`4`, `B`, `R`, `M`, `L`, `N`, `Y`, `I`, `O`, `Z`, `T`, `F`, `X`, `C`, `V`)

## CLI Flags
- `--no-audio` — disable SuperCollider OSC auto-launch
- `--smoke-frames=N` — run N frames headless and exit (`--smoke-campaign` for Campaign OP.01)
