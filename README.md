# iso-sokol (`v0.6.0`)

Lightweight C11 + [Sokol](https://github.com/floooh/sokol) isometric tactical RTS engine with zero external runtime dependencies, procedural pixel sprite atlas, smooth 3D terrain mesh, combined-arms combat, 5-mission campaign with persistent veteran carryover, built-in real-time procedural audio (`sokol_audio`), and optional SuperCollider OSC sonification.

## Features
- **5-Mission Campaign & Persistent Veterans:** 5 distinct scenario maps (`128×128` to `160×160`), destructible `2×2` home & enemy `BLDG_HQ` command bases plus parallel `BLDG_BARRACKS` and `BLDG_TANK_FACTORY` queues, requisition economy, massive starting armies, symmetric AI reinforcement under honest Fog of War, and atomic save/load (`campaign.sav`).
- **2-Player LAN/IP Multiplayer:** Host-authoritative 60 Hz real-time 1v1 PvP (`West` vs `East`) across all 5 campaign maps with zero external networking dependencies (POSIX sockets + Winsock2), UDP LAN auto-discovery (`27451`) and direct `IP:port` TCP (`27450`), 20 Hz wire-level FOW-filtered delta snapshots with 60 FPS client interpolation, in-lobby and in-match `Enter`-to-chat opponent messaging, and instant post-match rematch flow.
- **Tactical Combat & Simulation:** 14 unit classes (infantry, grenadiers, MG, sniper, AT, medic, supply truck, scout, light/medium/heavy tanks, artillery, heavy artillery, recon drone), steep rookie-to-elite accuracy & survivability scaling, one-shot anti-insta-kill survival cushion with defensive armor smoke, long-range direct-fire damage falloff, autonomous & manual retreat-to-repair (`BLDG_HQ`, `BLDG_FACTORY`, `BLDG_CANTEEN`, `TERRAIN_DEPOT`, `UNIT_SUPPLY`, `UNIT_MEDIC`), suppression/morale/pinning/routing, building garrisoning & demolition, weather & river/mud freezing, airstrikes, and budgeted A* pathfinding.
- **Smooth 3D Terrain & Pixel Renderer:** Continuous sloped heightfield with cast shadows, cliff skirts, procedural `512×1024` sprite atlas, and scaled `Semplice 8px` retro UI.
- **Cross-Platform Backends:** Linux (`GLES3` / `GLCore`), Windows x86_64 native (`Direct3D 11` / `GLCore` via MinGW-w64).
- **Built-In Procedural Audio & Optional SuperCollider OSC:** Real-time 48 kHz stereo C11 polyphonic DSP synthesizer (`src/synth_audio.c` via `sokol_audio.h`: PulseAudio/ALSA on Linux, WASAPI on Windows) plays all 10 battlefield sound classes, stereo weather bed, Doppler jet flyover, and outdoor reverb out of the box with zero external dependencies; press `U` to cycle `INT → OSC → MUTE`, or pass `--sc-audio` for external SuperCollider (`audio/iso_sokol_audio.scd`) / `--no-audio` to start muted.

## Build

Requires `sokol` headers in `../sokol` (override via `SOKOL=/path/to/sokol`).

### Linux
```bash
make                        # GLES3 + PulseAudio (default)
make BACKEND=glcore         # Desktop OpenGL 4.1 Core
make AUDIO_BACKEND=alsa     # Direct ALSA backend instead of PulseAudio
make test                   # 89 ASan + UBSan engine & DSP unit tests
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
- **Overlays & System:** `E` enemy ranges, `P` path display mode, `G` tile grid, `H` HUD toggle, `U` cycle audio (`INT` / `OSC` / `MUTE`), `[`/`]`/`0` sim speed, `Space` pause sim, `Esc` pause menu
- **Multiplayer (`LAN / IP`):** `Enter` opens/sends opponent chat (`Esc` cancels) in lobby and live match; `Esc` opens non-blocking match menu while the match runs live; `Tab`/`F1`–`F12`/`R`/`K`/`J`/`RMB` work symmetrically for both `West` and `East`
- **Sandbox Mode:** accessible from the main menu with full terrain/elevation brushes and debug tools (`1`–`4`, `B`, `R`, `M`, `L`, `N`, `Y`, `I`, `O`, `Z`, `T`, `F`, `X`, `C`, `V`)

## CLI Flags
- `--sc-audio` — start directly in external SuperCollider OSC audio mode
- `--no-audio` — start muted (do not open audio device or launch SuperCollider)
- `--smoke-frames=N` — run N frames headless and exit (`--smoke-campaign` for Campaign OP.01)
- `--mp-host[=PORT]` — launch directly into Multiplayer Host lobby (default TCP port `27450`)
- `--mp-join=IP[:PORT]` — launch directly and connect to a Multiplayer Host
- `--mp-map=0..4` — initial Multiplayer Host map index (`OP.01`..`OP.05`)
