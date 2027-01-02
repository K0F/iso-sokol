# Design Spec: Built-In Real-Time C11 Procedural Audio (`sokol_audio.h` + `synth_audio`)

**Date:** 2027-01-02  
**Project:** `iso-sokol` (C11 / Sokol isometric tactical RTS engine)  
**Status:** Draft (pending Builder Check and user approval)

---

## 1. Intent & Why

Today `iso-sokol` produces audio solely by emitting UDP OSC packets (`/iso/*`) to an external SuperCollider runtime (`sclang audio/iso_sokol_audio.scd`). On Linux this requires PipeWire/JACK + SuperCollider installed; on standalone Windows (`iso-sokol.exe`) players have no SuperCollider installed at all, so the game launches completely silent out of the box.

Adding a built-in, zero-dependency, real-time C11 procedural synthesizer backed by `sokol_audio.h` (PulseAudio/ALSA on Linux, WASAPI on Windows) makes both Linux and Windows standalone builds produce rich battlefield audio immediately on first launch, while preserving the existing SuperCollider OSC engine as an optional switchable mode.

---

## 2. Goals, Non-Goals & Anti-Goals

### Goals
- **Out-of-the-box sound on Linux and Windows:** Standalone `./iso-sokol` and `iso-sokol.exe` play full procedural battlefield audio at startup with zero external audio assets (`.wav`/`.ogg`) and zero external runtimes.
- **Full event parity with SuperCollider (`audio/iso_sokol_audio.scd`):** Synthesize all 10 `AUDIO_EVT_*` classes (24 distinct sounds) — terrain footsteps, vehicle treads, all 10 weapon fire classes, flesh/armor/masonry hits, psych cues, building collapse, continuous stereo weather bed + thunder, 10-class reloads, ricochet/debris/HE+ice impacts, 4 tactical actions, and radio/Doppler jet flyover — plus outdoor stereo reverb and master limiting.
- **Seamless coexistence with SuperCollider OSC:** Built-in synth (`BUILTIN`) is the startup default on both Linux and Windows; `[U]` cycles `BUILTIN -> OSC -> MUTE -> BUILTIN`; `--sc-audio` boots directly into SuperCollider OSC mode; `--no-audio` and `--smoke-frames` boot muted without touching audio devices or spawning `sclang`.
- **Single source of truth for game audio logic:** Built-in synth and SuperCollider OSC share the exact same FOW visibility filter (`local_faction`), camera-relative stereo spatialization (`pan`, distance `amp`), intensity scaling, and per-class rate limiters in `src/osc_audio.c`.
- **Headless deterministic testability:** `src/synth_audio.h/.c` has zero dependency on `sokol_audio.h` or OS audio APIs, enabling headless PCM verification under Linux ASan+UBSan (`test_engine`) and Wine (`test_engine.exe`).

### Non-Goals
- Sample playback, `.wav`/`.ogg` loading, music tracks, or voice-over lines.
- Runtime audio settings menu, volume sliders, or device picker UI (master level is calibrated internally; `[U]` switches mode).
- Removing or modifying `audio/iso_sokol_audio.scd` or breaking existing `osc_audio_*` public APIs and unit tests.
- WebAssembly / macOS / mobile audio backends (only Linux and Windows x86_64 are targeted by the project Makefile).

### Anti-Goals (What Would Constitute Failure)
- Heap allocations, mutex locks, syscalls, or `printf`/logging on the real-time audio callback thread.
- Crashes, hangs, or data races during startup, `[U]` mode switching, headless `--smoke-frames`, missing audio devices, or shutdown (`saudio_shutdown()` must always complete before `g_app` memory is freed).
- Audio clipping, runaway filter instability (`NaN`/`Inf`), DC drift, denormal CPU spikes, or audible clicks/pops on mute/unmute transitions.
- Regression in any of the 85 existing unit tests in `tests/test_engine.c` or compiler warnings under `-std=c11 -Wall -Wextra` on Linux or MinGW-w64.

---

## 3. Constraints

- **Language & Build:** Pure C11 (`-std=c11 -Wall -Wextra`), 0 warnings on Linux (`BACKEND=gles3`, `BACKEND=glcore`, `AUDIO_BACKEND=pulse`, `AUDIO_BACKEND=alsa`, `test_engine`) and MinGW-w64 (`win64`, `win64-gl`, `test_engine.exe`).
- **Platform Backends (`../sokol/sokol_audio.h`):**
  - **Linux:** PulseAudio (`-lpulse-simple -lpulse`) by default so PipeWire/PulseAudio mixes cleanly alongside `sclang` when switching `[U]`; optional `AUDIO_BACKEND=alsa` (`-DSAUDIO_USE_ALSA -lasound`) in `Makefile`.
  - **Windows x86_64:** Native WASAPI (automatic in `sokol_audio.h` on `_WIN32`); `-lole32` is already linked in `Makefile`.
  - `test_engine`, `test_engine.exe`, and `bench_engine` must NOT link PulseAudio, ALSA, or WASAPI.
- **Concurrency:** Lock-free SPSC command ring using C11 `<stdatomic.h>` (verified supported on both host `cc -std=c11` and `x86_64-w64-mingw32-gcc -std=c11`).
- **Memory & Latency:** All DSP state, 48 voices, 256-slot SPSC ring, and stereo reverb delay buffers live statically inside `synth_audio_t` (~130 KB total, allocated once inside `g_app` via `calloc`), zero runtime `malloc`/`free`. Target streaming parameters: 48000 Hz, 2 channels, `buffer_frames = 1024` (~21.3 ms latency), while adapting cleanly if the OS backend provides a different actual sample rate (`22050..96000` Hz) or channel count (`1` or `2+`).

---

## 4. Approaches Considered

1. **Real-Time Polyphonic C11 DSP Synthesizer (`src/synth_audio.h/.c` + `sokol_audio.h`) — PICKED BY USER**
   - Ports the 24 SuperCollider SynthDefs directly to real-time C11 DSP (noise generators, 2-pole SVF filters, `Ringz` resonators, curved percussion envelopes, exponential pitch sweeps, continuous slewed stereo weather bed, Doppler pan-sweeping jet flyover, 4-comb + 2-allpass outdoor stereo reverb, `tanh` limiter), driven via a lock-free SPSC ring from the main thread into `sokol_audio.h`'s stream callback.
   - *Trade-offs:* ~800–1100 lines of DSP code; yields authentic live pitch/filter variation, smooth continuous weather transitions, dynamic Doppler flyover panning, near-zero RAM footprint (~130 KB), and exact acoustic kinship with `iso_sokol_audio.scd`.

2. **Startup Pre-Baked Procedural PCM One-Shots + Continuous Weather Loop**
   - Pre-renders ~24 short PCM buffers in RAM at init and mixes them with pitch randomization and stereo panning.
   - *Trade-offs:* Smaller callback loop, but uses multi-megabyte RAM buffers, causes noticeable repetition under dense automatic fire, and still needs real-time DSP for dynamic weather transitions and sweeping Doppler flyovers.

3. **Minimal Chiptune / 8-Bit Retro Mixer**
   - Simple square/triangle/LFSR-noise waveforms on 16 channels.
   - *Trade-offs:* Smallest implementation (~300 lines), but clashes with the grounded tactical aesthetic and loses the acoustic differentiation across 10 weapons, 10 terrain surfaces, armor ricochets, masonry collapse, and weather.

**User Decision:** Approach 1 (Real-time polyphonic C11 DSP) with `BUILTIN` default on both Linux and Windows and `[U]` 3-way cycling (`BUILTIN -> OSC -> MUTE`).

---

## 5. User-Approved Behavior & UX

### 5.1 Audio Modes & Startup Rules
Define `audio_mode_t` in `src/osc_audio.h`:
```c
typedef enum {
    AUDIO_MODE_MUTE    = 0,
    AUDIO_MODE_BUILTIN = 1,
    AUDIO_MODE_OSC     = 2
} audio_mode_t;
```

| CLI Flags | Startup Mode | `saudio_setup()` called? | UDP OSC / `sclang` started? |
|---|---|---|---|
| *(default)* | `AUDIO_MODE_BUILTIN` | Yes (falls back to `MUTE` if `!saudio_isvalid()`) | No |
| `--sc-audio` | `AUDIO_MODE_OSC` | No | Yes (UDP socket + `osc_audio_launch_sc`) |
| `--no-audio` | `AUDIO_MODE_MUTE` | No | No |
| `--smoke-frames=N` (`N > 0`) | `AUDIO_MODE_MUTE` | No | No (takes precedence over `--sc-audio`) |

### 5.2 `[U]` Hotkey Mode Cycling
In `SCREEN_PLAYING` (`src/main.c` shared keys — active in Sandbox, Campaign, and Multiplayer):
- Pressing `[U]` cycles deterministically:
  `AUDIO_MODE_BUILTIN -> AUDIO_MODE_OSC -> AUDIO_MODE_MUTE -> AUDIO_MODE_BUILTIN`
- **Transition to `BUILTIN` (from `MUTE`):**
  1. If `!g_app->saudio_started`, lazily initialize `sokol_audio` (Section 6.4).
  2. **[Architect call — no `[U]` deadlock]:** If `sokol_audio` initialization fails (`!saudio_isvalid()`), immediately call `saudio_shutdown()`, keep `saudio_started = false`, and **skip directly to `AUDIO_MODE_OSC`** (instead of bouncing back to `MUTE`, which would permanently lock out SuperCollider/JACK on systems without PulseAudio/WASAPI). On *startup* without `--sc-audio`, a failed `saudio_setup()` still falls back cleanly to `AUDIO_MODE_MUTE` so `sclang` is never spawned unexpectedly.
  3. On success: enable synth (`synth_audio_set_enabled(&g_app->synth, true)`), switch `osc_audio_set_mode(&g_app->audio, AUDIO_MODE_BUILTIN)`, and force weather resync (`last_weather_sync_sec = -10.0`).
- **Transition to `OSC` (from `BUILTIN`, or skipped from `MUTE` if `saudio` failed):**
  1. Silence built-in synth if started (`synth_audio_set_enabled(&g_app->synth, false)` — fades smoothly to `0.0f` over ~10 ms and keeps `saudio` open so there is no blocking `pa_simple_drain` or WASAPI COM teardown on the UI thread).
  2. Enable OSC UDP socket (`osc_audio_set_mode(&g_app->audio, AUDIO_MODE_OSC)`). If socket open fails, fall back to `AUDIO_MODE_MUTE`.
  3. If `!g_app->cli_no_audio && g_app->smoke_frames <= 0`, call `osc_audio_launch_sc(&g_app->audio, "audio/iso_sokol_audio.scd")`. Even if `sclang` is absent (e.g. Windows without SuperCollider), stay in `AUDIO_MODE_OSC` so an externally started SuperCollider listener can receive UDP packets.
  4. Force weather resync (`last_weather_sync_sec = -10.0`).
- **Transition to `MUTE` (from `OSC`):**
  1. Silence built-in synth if started (`synth_audio_set_enabled(&g_app->synth, false)`).
  2. Silence OSC (`osc_audio_set_mode(&g_app->audio, AUDIO_MODE_MUTE)`, which sends `/iso/weather 0 0.0 0` if socket was open). Do **not** kill an already-running `sclang` child during `[U]` toggle so cycling back to `OSC` is instant; `osc_audio_shutdown()` terminates it on exit.

### 5.3 HUD Updates (`src/render.h`, `src/render.c`)
- Add `int audio_mode;` (`0=MUTE`, `1=BUILTIN`, `2=OSC`) to `render_view_t`; keep `bool audio_enabled` synced (`audio_mode != AUDIO_MODE_MUTE`).
- Display tag `AUD:INT`, `AUD:OSC`, or `AUD:MUTE`:
  - Sandbox HUD row 2 (`src/render.c:2217`): replace `OSC:%s` with `AUD:%s`.
  - Campaign & Multiplayer HUD row 2 (`src/render.c:1749`, `1764`): append `  AUD:%s` at the end of line 2 (fits well within 1280 px viewport width).
- Update help hints (`src/render.c:1759`, `1774`, `2232`): change `U:OSC` to `U:Aud`.

---

## 6. Architecture & Technical Design

### 6.1 Module Boundaries & File Ownership
- **New `src/synth_audio.h` & `src/synth_audio.c` (added to `CORE_SRCS`):**
  - Pure C11 procedural DSP engine + lock-free SPSC command ring + 48-voice polyphonic mixer + stereo weather bed + stereo reverb + soft limiter.
  - Zero includes of `sokol_audio.h`, `units.h`, or OS audio headers.
- **Modified `src/osc_audio.h` & `src/osc_audio.c`:**
  - Owns `audio_mode_t`, optional `synth_audio_t* synth` sink, and `uint64_t synth_events_sent` counter.
  - Keeps all existing `osc_audio_*` function signatures and behavior intact so existing tests pass unchanged.
  - Routes FOW-filtered, spatialized, intensity-scaled, rate-limited events from `osc_audio_emit_events_for()` and `osc_audio_send_weather()` either to `synth_audio_push()` (when `AUDIO_MODE_BUILTIN`) or UDP OSC (when `AUDIO_MODE_OSC`).
- **Modified `src/main.c`:**
  - Includes `"sokol_audio.h"` under existing `#define SOKOL_IMPL` and `"synth_audio.h"`.
  - Owns `synth_audio_t synth` (inside heap-allocated `app_state_t`) and `bool saudio_started`, plus `--sc-audio` CLI parsing, lazy `saudio_setup()`, `[U]` mode cycling, and strict `saudio_shutdown()` ordering in `cleanup()` and `atexit_audio_cleanup()`.
- **Modified `src/render.h` & `src/render.c`:**
  - `view->audio_mode` field and `AUD:INT` / `AUD:OSC` / `AUD:MUTE` + `U:Aud` HUD text.
- **Modified `Makefile` & `README.md`:**
  - Add `src/synth_audio.c` to `CORE_SRCS`; add Linux `AUDIO_BACKEND ?= pulse` (`-lpulse-simple -lpulse`) / `alsa` (`-DSAUDIO_USE_ALSA -lasound`) flags on the Linux `iso-sokol` target only; document built-in audio and `--sc-audio` in `README.md`.

### 6.2 Lock-Free SPSC Command Ring & Thread Safety
```c
#define SYNTH_CMD_QUEUE_CAP 256u   /* power of 2 */
#define SYNTH_MAX_VOICES    48

typedef enum {
    SYNTH_CMD_NONE = 0,
    SYNTH_CMD_STEP,       /* a=terrain (0..9), b=is_vehicle (0/1) */
    SYNTH_CMD_FIRE,       /* a=weapon_kind (0..9) */
    SYNTH_CMD_HIT,        /* a=kind (0=gore,1=armor,2=bldg), b=flag (0/1/2) */
    SYNTH_CMD_PSYCH,      /* a=kind (0=rout,1=pinned,2=vet), b=flag (rankUp) */
    SYNTH_CMD_COLLAPSE,   /* a=bldg_kind */
    SYNTH_CMD_WEATHER,    /* a=weather_kind (0..3), amp=intensity, b=thunder (0/1) */
    SYNTH_CMD_RELOAD,     /* a=weapon_kind (0..9), b=is_empty (0/1) */
    SYNTH_CMD_IMPACT,     /* a=kind (0=ricochet,1=debris,2=blast), b=ice_crack (0/1) */
    SYNTH_CMD_ACTION,     /* a=kind (0=garrison,1=heal,2=resupply,3=cover), b=flag */
    SYNTH_CMD_AIR         /* a=faction (0/1), b=is_flyover (0/1) */
} synth_cmd_kind_t;

typedef struct {
    uint8_t kind;
    int8_t  a;
    int8_t  b;
    uint8_t pad;
    float   pan;
    float   amp;
} synth_cmd_t;
```

- **Queue Synchronization (Single Producer = main thread, Single Consumer = audio thread):**
  - `_Atomic uint32_t q_write` and `_Atomic uint32_t q_read` (monotonically incrementing unsigned 32-bit counters; slot index is `idx & (SYNTH_CMD_QUEUE_CAP - 1u)`).
  - Producer `synth_audio_push(s, cmd)`:
    - Loads `w = atomic_load_explicit(&s->q_write, memory_order_relaxed)` and `r = atomic_load_explicit(&s->q_read, memory_order_acquire)`.
    - If `(uint32_t)(w - r) >= SYNTH_CMD_QUEUE_CAP`: increments `_Atomic uint32_t dropped_cmds` and returns `false` (never blocks).
    - Writes `s->queue[w & 255u] = *cmd` and publishes `atomic_store_explicit(&s->q_write, w + 1u, memory_order_release)`.
  - Consumer (at top of `synth_audio_render()`):
    - Loads `r = atomic_load_explicit(&s->q_read, memory_order_relaxed)` and `w = atomic_load_explicit(&s->q_write, memory_order_acquire)`.
    - Pops commands while `r != w`, updating `atomic_store_explicit(&s->q_read, r, memory_order_release)` after draining.
- **Race-Free Enable & Sample-Rate Control:**
  - `_Atomic int target_enabled` (`0` or `1`): checked every audio block so mute/unmute can never be lost even if the command ring is momentarily full. Drives a ~10 ms linear master enable gain ramp (`enable_gain`: `0.0f <-> 1.0f`). When `enable_gain` reaches `0.0f` while disabled, active voices are cleared, reverb delay lines are zeroed, and the render loop outputs `0.0f` directly (zero idle CPU).
  - `_Atomic int req_sample_rate`: set by main thread via `synth_audio_set_sample_rate(s, saudio_sample_rate())` after `saudio_setup()` returns and *before* enabling. Checked by consumer at start of `synth_audio_render()`; if non-zero and different from `s->sample_rate`, the audio thread safely updates `s->sample_rate` (clamped to `[22050, 96000]`), `s->inv_sr`, and reverb delay taps with zero data race.

### 6.3 DSP Engine Specification (`src/synth_audio.c`)

#### Core Primitives
- **Block Processing:** Render internally in sub-blocks of up to 64 frames (matching SuperCollider's `blockSize = 64` at 48 kHz = 1.33 ms) for smooth control-rate slews and LFO updates while running oscillators, filters, and envelopes at full sample rate.
- **Noise & Randomness:** Per-voice and per-weather-channel `xorshift32` PRNG (seeded deterministically from `synth_audio_init` seed + voice counter, zero global mutable state):
  - White noise `[-1, 1]`.
  - Economy 3-state Paul Kellet pink noise filter (`-3 dB/oct`).
  - Leaky-integrated brown noise (`b = 0.992f * b + 0.06f * white`, clamped to `[-1.5f, 1.5f]`).
  - `Dust` / `Dust2` stochastic impulse generator (`prob = density * inv_sr`) for masonry/debris/ice crackle.
- **2-Pole State-Variable Filter (Chamberlin/Cytomic SVF):** Provides LP, BP, and HP outputs simultaneously; cutoff frequency clamped to `[20.0f, 0.42f * sr]` and damping `d >= 0.08f` so filters are unconditionally stable across `22050..96000` Hz.
- **2-Pole Resonator (`Ringz` equivalent):** Damped biquad resonator (`r = expf(-6.907755f / (decay_sec * sr))`, `a1 = -2*r*cosf(w)`, `a2 = r*r`) excited by unit impulse (with sample-counted delayed second impulse for dual-click weapon reloads).
- **Envelopes & Pitch Sweeps:**
  - Percussive curved envelope (`attack`, `release`, exponential decay constant `k ∈ [3.0, 7.5]`): linear ramp on attack, multiplicative exponential decay `env *= decay_mul` on release (zero per-sample `expf`).
  - Exponential pitch/cutoff glide (`XLine`): multiplicative `val *= mul` clamped to target after `dur` (zero per-sample `powf`).
- **Equal-Power Stereo Panning:** For `pan ∈ [-1, 1]`, `angle = (pan + 1.0f) * (0.25f * M_PI)`, `gain_l = cosf(angle)`, `gain_r = sinf(angle)`.
- **Numeric Safety:** Denormal flush (`fabsf(x) < 1e-20f ? 0.0f : x`) on recursive filter/reverb states; `isfinite()` guard before writing final output samples.

#### Voice Pool & Priority Stealing (`SYNTH_MAX_VOICES = 48`)
Each voice carries a `priority` (`1..3`):
- **Priority 3 (Hero):** `AIR` (radio/flyover), `THUNDER`, `COLLAPSE`, `IMPACT` blast (`kind==2`), `HIT` armor kill (`kind==1, flag==1`), heavy `FIRE` (`cannon=1`, `arty=4`, `heavy_cannon=8`, `heavy_arty=9`).
- **Priority 2 (Combat):** light `FIRE` (`rifle=0`, `mg=2`, `sniper=3`, `grenade=5`, `bazooka=6`, `light_cannon=7`), `HIT` gore/pen/bounce/bldg, `PSYCH`.
- **Priority 1 (Foley):** `STEP`, `TREAD`, `RELOAD`, `IMPACT` ricochet/debris, `ACTION`.

When all 48 voices are active:
1. Steal the active voice with the lowest `priority <= incoming.priority`, breaking ties by lowest remaining envelope energy (or highest age fraction `t / dur`).
2. If all 48 active voices have strictly higher priority than `incoming`, drop the incoming foley event rather than interrupting a hero sound.

#### Complete Procedural Voice Map (1-to-1 Parity with `audio/iso_sokol_audio.scd`)
| Event / Subtype | Core DSP Topology | Duration |
|---|---|---|
| `STEP` (`flag=0`, `terrain 0..9`) | Terrain-tuned BPF pink+white grit (`290..2100 Hz` ± jitter) + short sine thud (`72..190 Hz`) | `0.032..0.095 s` |
| `TREAD` (`flag=1`, `terrain 0..4`) | `Ringz` clank (`340..560 Hz`) + terrain BPF brown+pink crunch + LPF sawtooth diesel (`44..58 Hz`) | `0.085 s` |
| `FIRE[0]` Rifle | HPF white crack (`1.6–2.6 kHz`) + sine punch (`380–520 -> 85 Hz`) + BPF pink tail (`650–1100 Hz`), `tanh` | `0.14 s` |
| `FIRE[1]` Tank Cannon | Sub sine (`145–175 -> 34 Hz`) + sweeping LPF white+brown (`3200 -> 220 Hz`) + `Ringz` (`680–920 Hz`), `tanh` | `0.52 s` |
| `FIRE[2]` Heavy MG | BPF white snap (`1.2–1.95 kHz`) + sine bolt (`260–340 -> 75 Hz`), `tanh` | `0.075 s` |
| `FIRE[3]` Sniper | HPF white whip (`2.4–3.6 kHz`) + sine core (`640–820 -> 95 Hz`) + BPF pink outdoor echo (`520–900 Hz`), `tanh` | `0.34 s` |
| `FIRE[4]` Artillery | Sub sine (`125 -> 26 Hz`) + sweeping LPF brown+white (`2200 -> 140 Hz`) + delayed falling whistle (`1150 -> 420 Hz`), `tanh` | `0.78 s` |
| `FIRE[5]` Grenadier | Hollow sine pop (`220–280 -> 68 Hz`) + BPF pink puff (`520–880 Hz`), `tanh` | `0.24 s` |
| `FIRE[6]` Bazooka | Sweeping BPF white+pink rocket whoosh (`2600 -> 460 Hz`) + sine thump (`180 -> 44 Hz`), `tanh` | `0.42 s` |
| `FIRE[7]` Light Cannon | Snappy sine bark (`210–260 -> 56 Hz`) + sweeping BPF white (`3400 -> 520 Hz`), `tanh` | `0.28 s` |
| `FIRE[8]` Heavy Cannon | Massive sub (`118–142 -> 24 Hz`) + sweeping LPF white+brown (`3600 -> 160 Hz`) + `Ringz` (`520–740 Hz`), `tanh` | `0.72 s` |
| `FIRE[9]` Heavy Arty | 155mm sub (`98 -> 20 Hz`) + sweeping LPF brown+white (`1800 -> 110 Hz`) + delayed whistle (`940 -> 310 Hz`), `tanh` | `1.05 s` |
| `HIT[0]` Gore (`flag=isKill`) | Sine thud (`160–230 -> 58 Hz`) + sweeping BPF pink wet splat (`1200–1900 -> 320 Hz`) | `0.065 / 0.16 s` |
| `HIT[1]` Armor/Wreck (`0=pen,1=kill,2=bounce`) | 3-mode `Ringz` clang (`540–1850 Hz`) + bounce sine ping (`2.4–3.4k -> 1.1–1.65k`) + sweeping LPF boom + kill sub (`110 -> 28 Hz`), `tanh` | `0.18 / 0.88 / 0.24 s` |
| `HIT[2]` Masonry Hit | Sine thud (`160–220 -> 62 Hz`) + BPF `Dust2`+pink brick shatter (`850–1750 Hz`), `tanh` | `0.19 s` |
| `PSYCH[0]` Rout | LPF pulse wave (`280 -> 155 Hz`, duty `0.35`, LPF `750 Hz`) | `0.26 s` |
| `PSYCH[1]` Pinned | LPF pink thud (`420 Hz`) + body drop sine (`140 -> 62 Hz`) | `0.11 s` |
| `PSYCH[2]` Vet Chime (`flag=rankUp`) | Dual sine chime (`660/990 Hz` frag, `587/880 Hz` rank-up with delayed upper harmonic) | `0.14 / 0.36 s` |
| `COLLAPSE` | Sweeping LPF brown rumble (`520 -> 75 Hz`) + BPF `Dust2`+pink rubble (`1800 -> 420 Hz`) + sub (`92 -> 24 Hz`), `tanh` | `1.35 s` |
| `RELOAD` (`0..9`, `flag=isEmpty`) | Class-tuned `Ringz` click #1 + sample-delayed `Ringz` click #2 (`42..145 ms`, suppressed if `isEmpty`) + BPF white slide + HPF dry impulse, `tanh` | `0.11..0.38 s` |
| `IMPACT[0]` Ricochet | Downward sine whiz (`1.8–3.4k -> 520–980 Hz`) + BPF white dirt kickup (`900–1800 Hz`), `tanh` | `0.16 s` |
| `IMPACT[1]` Debris Shatter | BPF white snap (`950–2100 Hz`) + BPF `Dust2`+pink crunch (`420–1100 Hz`), `tanh` | `0.22 s` |
| `IMPACT[2]` HE Blast (`flag=iceCrack`) | Sub (`98–132 -> 26 Hz`) + sweeping LPF brown+pink (`1900 -> 150 Hz`) + optional HPF `Ringz`/`Dust` ice crack (`1.6–3.2 kHz`), `tanh` | `0.68 s` |
| `ACTION[0..3]` | `0`: door LPF brown + sine thud; `1`: bandage BPF pink + 520 Hz sine; `2`: ammo `Ringz` clink + BPF white; `3`: cover BPF pink | `0.10..0.18 s` |
| `AIR` (`flag=0` radio / `1` flyover) | `0`: 1180/1480 Hz dual-tone chirp + BPF pink static; `1`: sweeping BPF jet (`1650 -> 240 Hz`) + LPF sawtooth turbine (`220 -> 72 Hz`) + live stereo pan sweep (`-0.85*dir -> +0.85*dir`, `dir = faction==0 ? +1 : -1`) | `0.32 / 2.35 s` |
| `WEATHER` + `THUNDER` (`flag=1`) | **Bed:** Stereo independent pink/brown/white generators, 1.2s one-pole parameter slew (`intensity`, `rain_mix`, `storm_mix`), 0.18 Hz interpolated wind LFO (`160..420 + storm*240 Hz`), 110 Hz brown drone, 900–4800 Hz stereo rain. **Thunder:** HPF white crack (`650 Hz`) + 2.8s modulated LPF brown+pink roll (`95..380 Hz`), random pan `[-0.45, +0.45]`, `tanh`. | continuous / `2.88 s` |

#### Master Bus (Stereo Outdoor Reverb + Soft Limiter)
- **Outdoor Reverb (FreeVerb-style Schroeder network):**
  - Per channel (L and R): 4 parallel damped comb filters (`~25.3, 29.0, 32.3, 36.7 ms` on L, `+0.52 ms` stereo spread on R, feedback `room = 0.56`, low-pass damping `damp = 0.68`) summed into 2 series allpass diffusers (`~5.1, 12.6 ms`, feedback `0.5`).
  - Wet/dry mix `0.18` (matching `FreeVerb2.ar(..., mix: 0.18, room: 0.56, damp: 0.68)`).
  - Delay buffers statically sized for up to `96000 Hz` (~106 KB total inside `synth_audio_t`); active tap length scales linearly with `sample_rate` and clamps safely within buffer capacity.
- **Master Limiter & Channel Output:**
  - Soft ceiling `out = 0.90f * tanhf(x / 0.90f)` multiplied by `enable_gain` (`0..1` smooth 10 ms ramp).
  - Supports `num_channels == 2` (interleaved L, R), `num_channels == 1` (`0.5f * (L + R)`), and `num_channels > 2` (L, R on channels 0–1, `0.0f` on channels `2..N-1`).

### 6.4 `sokol_audio.h` Lifecycle & Shutdown Safety (`src/main.c`)
- Include `"sokol_audio.h"` right after `"sokol_time.h"` under `#define SOKOL_IMPL` (verified 0 warnings on Linux `cc -std=c11` and MinGW-w64 `SOKOL_D3D11` and `SOKOL_GLCORE`).
- Lazy helper `static bool app_ensure_saudio_started(void)`:
  1. If `g_app->saudio_started`, return `true`.
  2. Call `synth_audio_init(&g_app->synth, 48000)` (initializes with `target_enabled = 0`, deterministic seed).
  3. Call `saudio_setup(&(saudio_desc){ .sample_rate = 48000, .num_channels = 2, .buffer_frames = 1024, .stream_userdata_cb = audio_stream_cb, .user_data = &g_app->synth, .logger.func = slog_func })`.
     - Note: uses `slog_func` (not `app_log_func`) so a missing audio device on a headless machine logs cleanly without bumping `slog_errors` or aborting.
  4. If `!saudio_isvalid()`: call `saudio_shutdown()` immediately (required because `sokol_audio.h` leaves `_saudio.setup_called = true` even when backend init fails), leave `g_app->saudio_started = false`, and return `false`.
  5. Otherwise: set `g_app->saudio_started = true`, call `synth_audio_set_sample_rate(&g_app->synth, saudio_sample_rate())`, and return `true`.
- **Strict Shutdown Order (in BOTH `cleanup()` and `atexit_audio_cleanup()`):**
  1. If `g_app->saudio_started`: set `g_app->saudio_started = false` and call `saudio_shutdown()` **FIRST** (blocks until the PulseAudio/ALSA/WASAPI streaming thread exits and joins!).
  2. Only **AFTER** `saudio_shutdown()` has returned: call `osc_audio_shutdown(&g_app->audio)`, `render_shutdown(&g_app->render)`, and `free(g_app); g_app = NULL;`.
  - Guarantee: the streaming callback can **never** dereference freed `g_app->synth` memory, and `saudio_shutdown()` can **never** be double-called.

### 6.5 `osc_audio.c` Integration Contract (`a->mode` & `a->enabled` Compatibility)
- Add fields to `osc_audio_t`:
  - `audio_mode_t mode;`
  - `synth_audio_t* synth;`
  - `uint64_t synth_events_sent;`
- New functions in `src/osc_audio.h`:
  - `void osc_audio_attach_synth(osc_audio_t* a, synth_audio_t* synth);`
  - `audio_mode_t osc_audio_set_mode(osc_audio_t* a, audio_mode_t mode);`
- **Effective Mode Resolution (preserves all 7 existing dry-run tests in `tests/test_engine.c` unchanged):**
  - Existing unit tests initialize `osc_audio_init(&a, ..., false)` (leaving `sock_fd == -1`, `mode == AUDIO_MODE_MUTE`) and directly set `a.enabled = true` to dry-run OSC encoding/throttling without opening a socket.
  - Define internal helper `osc_effective_mode(const osc_audio_t* a)`:
    - `if (a->mode == AUDIO_MODE_BUILTIN && a->synth != NULL) return AUDIO_MODE_BUILTIN;`
    - `if (a->mode == AUDIO_MODE_OSC || a->enabled) return AUDIO_MODE_OSC;`
    - `return AUDIO_MODE_MUTE;`
- **Semantics of `osc_audio_set_mode(osc_audio_t* a, audio_mode_t mode)`:**
  - `AUDIO_MODE_BUILTIN`: if `a->synth == NULL`, fall back to `AUDIO_MODE_MUTE` (`a->mode = AUDIO_MODE_MUTE; a->enabled = false; return AUDIO_MODE_MUTE;`). Otherwise, if previously in `AUDIO_MODE_OSC` with `a->sock_fd >= 0`, send `/iso/weather 0 0.0 0` over UDP to silence SC; set `a->mode = AUDIO_MODE_BUILTIN`, `a->enabled = true` (so `a->enabled` consistently means "active audio in either BUILTIN or OSC", keeping `src/main.c`'s periodic weather sync working for both modes), reset `a->last_weather_sent_kind = -1`, and return `AUDIO_MODE_BUILTIN`.
  - `AUDIO_MODE_OSC`: open UDP socket via `osc_open_socket(a)`. If socket open fails, fall back to `AUDIO_MODE_MUTE` (`a->enabled = false`) and return `AUDIO_MODE_MUTE`. Otherwise set `a->mode = AUDIO_MODE_OSC`, `a->enabled = true`, reset `a->last_weather_sent_kind = -1`, and return `AUDIO_MODE_OSC`.
  - `AUDIO_MODE_MUTE`: if `a->sock_fd >= 0` and previously in `AUDIO_MODE_OSC`, send `/iso/weather 0 0.0 0` over UDP; set `a->mode = AUDIO_MODE_MUTE`, `a->enabled = false`, and return `AUDIO_MODE_MUTE`.
- **Behavior of existing functions (100% backward compatible):**
  - `osc_audio_init(a, host, port, enabled)`: sets `a->mode = a->enabled ? AUDIO_MODE_OSC : AUDIO_MODE_MUTE; a->synth = NULL; a->synth_events_sent = 0;`.
  - `osc_audio_set_enabled(a, enabled)`: delegates to `osc_audio_set_mode(a, enabled ? AUDIO_MODE_OSC : AUDIO_MODE_MUTE)` and returns `a->enabled`.
  - `osc_audio_launch_sc(a, script_path)`: guards `if (!a || osc_effective_mode(a) != AUDIO_MODE_OSC) return false;` so `sclang` is never spawned in `BUILTIN` or `MUTE` mode while staying identical for `OSC` / legacy callers.
  - `osc_audio_emit_events_for(...)`:
    - Computes `audio_mode_t eff = osc_effective_mode(a);`. If `eff == AUDIO_MODE_MUTE`, clears `w->audio_events` and returns.
    - Runs identical FOW check (`local_faction`), `spatialize(...)`, `osc_audio_scale_amp(...)`, and per-class cooldown checks.
    - When `eff == AUDIO_MODE_BUILTIN`: pushes corresponding `synth_cmd_t` via `synth_audio_push(a->synth, &cmd)`, updates `a->last_amp_sent = amp`, and increments `a->synth_events_sent` (without touching `a->packets_sent` or opening UDP sockets).
    - When `eff == AUDIO_MODE_OSC`: encodes and sends UDP OSC packet identically to today (including dry-run when `sock_fd == -1`).
  - `osc_audio_send_weather(a, weather_kind, intensity, thunder_flag)`:
    - Computes `audio_mode_t eff = osc_effective_mode(a);`.
    - When `eff == AUDIO_MODE_BUILTIN`: pushes `SYNTH_CMD_WEATHER` (`a = weather_kind`, `amp = intensity`, `b = thunder_flag`) to `a->synth` and updates `last_weather_sent_kind` / `last_weather_sent_int`.
    - When `eff == AUDIO_MODE_OSC` (or shutdown/mute silence with `a->sock_fd >= 0 && intensity == 0.0f`): encodes and sends `/iso/weather` UDP packet identically to today.
    - When `eff == AUDIO_MODE_MUTE` and `intensity > 0.0f`: no-op.
- **Main-loop periodic weather sync (`src/main.c`):** Guarded by `if (g_app->audio.mode != AUDIO_MODE_MUTE)` (which matches `g_app->audio.enabled`), keeping weather refreshed in both `BUILTIN` and `OSC`.

### 6.6 `Makefile` Updates
- `CORE_SRCS += src/synth_audio.c` (links into `iso-sokol`, `iso-sokol.exe`, `iso-sokol-gl.exe`, `test_engine`, `test_engine.exe`, `bench_engine`).
- Linux audio backend switch (default `pulse`):
  ```makefile
  AUDIO_BACKEND ?= pulse
  ifeq ($(AUDIO_BACKEND),alsa)
      AUDIO_DEFS := -DSAUDIO_USE_ALSA
      AUDIO_LIBS := -lasound
  else
      AUDIO_DEFS :=
      AUDIO_LIBS := -lpulse-simple -lpulse
  endif
  ```
- `iso-sokol` links `$(AUDIO_DEFS)` and `$(AUDIO_LIBS)`; `test_engine` and `bench_engine` do NOT link audio libraries.
- Windows `iso-sokol.exe` and `iso-sokol-gl.exe` require no new linker flags (`-lole32` is already present in both).

---

## 7. Verification Strategy

### Headless Automated Tests (`tests/test_engine.c` — Linux ASan+UBSan & Wine)
1. **All 10 Event Classes / 24 Sounds PCM Sanity:** Render each sound class/subtype individually at 48 kHz stereo; assert every sample is `isfinite`, peak is within `[0.005f, 0.95f]`, and `active_voices` returns to `0` after the voice's nominal duration + safety margin.
2. **Stereo Spatialization & Doppler Pan Sweep:** Assert `pan = -1.0f` produces `rms_L > rms_R * 2.0f`, `pan = +1.0f` produces `rms_R > rms_L * 2.0f`, and `SYNTH_CMD_AIR` (`is_flyover = 1, faction = 0`) flips stereo balance from `rms_L > rms_R` in the first 0.5 s to `rms_R > rms_L` in the final 0.5 s.
3. **Continuous Weather Bed & Mute Ramp:** Assert `WEATHER_STORM` (`intensity = 1.0f`) renders higher RMS than `WEATHER_CLEAR` (`intensity = 0.18f`) after 1.5 s slew; disabling (`synth_audio_set_enabled(false)`) decays output to exact `0.0f` silence within 50 ms without clicks (`max |delta|` bounded).
4. **SPSC Ring Wrap-Around & Overflow:** Push 1000 commands without rendering; assert 256 enqueued, 744 recorded in `dropped_cmds`, zero corruption on drain, and repeat across 4 full wrap-around cycles.
5. **48-Voice Saturation & Priority Stealing:** Flood 64 simultaneous `STEP` (priority 1) voices + 1 `FIRE` heavy cannon (priority 3); assert `active_voices <= 48`, priority-3 voice is present, and mixed PCM stays strictly bounded `|x| <= 0.95f` and finite.
6. **Multi-Rate & Channel Robustness:** Render at `44100`, `48000`, and `96000` Hz (including mid-init rate reconfiguration via `synth_audio_set_sample_rate`) and with `num_channels = 1`, `2`, and `4` (asserting channels 2–3 are `0.0f`), cleanly under ASan+UBSan.
7. **Shared `osc_audio` Dispatch & 3-Way Mode Switching:** Attach `synth_audio_t` to `osc_audio_t`, verify `AUDIO_MODE_BUILTIN` honors FOW (`local_faction`), spatialization, and rate limiters while pushing to synth (`synth_events_sent > 0`, `packets_sent == 0`), switching to `AUDIO_MODE_MUTE` clears events without pushing, and all 85 existing engine tests remain green.

### Build & Live Smoke Verification
- `make test` (Linux ASan+UBSan, 0 warnings)
- `make BACKEND=gles3` and `make BACKEND=glcore` and `make AUDIO_BACKEND=alsa` (0 warnings)
- `make win64 win64-gl win64-test` (MinGW-w64 D3D11 + OpenGL + Wine `test_engine.exe`, 0 warnings)
- `./iso-sokol --smoke-frames=15` and `./iso-sokol --smoke-frames=15 --sc-audio` (`slog_errors=0`, zero audio device init in smoke mode)

---

## 8. Left to the Builder

- Exact per-voice gain trim constants and filter Q tuning within the acoustic ranges specified in Section 6.3 (as long as peak levels stay natural, balanced against the weather bed, and within the automated PCM bounds).
- Exact prime-number delay lengths for the 4 comb + 2 allpass outdoor reverb taps around the specified millisecond targets (`25.3..36.7 ms` comb, `5.1..12.6 ms` allpass).
- Exact helper decomposition inside `src/synth_audio.c` (e.g., whether voice types share a unified `synth_voice_t` struct with stage parameters or tagged union sub-structs — as long as `sizeof(synth_audio_t)` remains compact, statically allocated, and warning-free).
- Exact timing/order of `README.md` documentation updates alongside the implementation commits.
