# Built-In Real-Time C11 Procedural Audio Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add a zero-dependency, real-time polyphonic C11 procedural audio synthesizer (`src/synth_audio.h/.c`) wired to `sokol_audio.h` (PulseAudio/ALSA on Linux, WASAPI on Windows) as the default audio backend on both platforms, while preserving SuperCollider OSC as a switchable mode via `[U]` and `--sc-audio`.

**Architecture:** `src/synth_audio.h/.c` implements a standalone 48-voice procedural DSP engine (lock-free C11 `<stdatomic.h>` SPSC ring, 24 sounds covering all 10 `AUDIO_EVT_*` classes, continuous slewed stereo weather bed, Doppler flyover, outdoor FreeVerb-style stereo reverb, and `tanh` limiter) with zero OS/Sokol header dependencies so it is headlessly testable under ASan+UBSan and Wine. `src/osc_audio.h/.c` owns the shared FOW, spatialization, and rate-limiting pipeline and dispatches to either `synth_audio_push()` (`AUDIO_MODE_BUILTIN`) or UDP OSC (`AUDIO_MODE_OSC`). `src/main.c` integrates `sokol_audio.h` lazily with strict `saudio_shutdown()` ordering before `free(g_app)`, wires `[U]` 3-way cycling and `--sc-audio`, and `src/render.h/.c` displays `AUD:INT` / `AUD:OSC` / `AUD:MUTE`.

**Tech Stack:** C11 (`-std=c11 -Wall -Wextra`, `<stdatomic.h>`), `../sokol/sokol_audio.h` (Linux PulseAudio default / optional ALSA, Windows WASAPI via `-lole32`), GNU Make, MinGW-w64 (`x86_64-w64-mingw32-gcc`), Wine, ASan+UBSan.

**Spec:** [docs/superpowers/specs/2027-01-02-builtin-sokol-audio-design.md](../specs/2027-01-02-builtin-sokol-audio-design.md)

## Global Constraints

- Pure C11 (`-std=c11 -Wall -Wextra`), 0 warnings across Linux (`BACKEND=gles3`, `BACKEND=glcore`, `AUDIO_BACKEND=pulse`, `AUDIO_BACKEND=alsa`, `test_engine`) and Windows x86_64 (`win64`, `win64-gl`, `test_engine.exe`).
- `src/synth_audio.h/.c` must NOT include `sokol_audio.h`, `units.h`, or any OS audio headers; `test_engine`, `test_engine.exe`, and `bench_engine` must NOT link PulseAudio, ALSA, or WASAPI.
- Zero heap allocations, zero mutex locks, zero syscalls, and zero logging inside `synth_audio_render()` / the audio stream callback thread.
- Lock-free SPSC ring (`SYNTH_CMD_QUEUE_CAP = 256`, power of 2) using C11 `<stdatomic.h>` acquire/release semantics; static `synth_audio_t` footprint (~130 KB) supporting sample rates `22050..96000` Hz and channel counts `1`, `2`, `>2`.
- All 85 existing unit tests in `tests/test_engine.c` (including the 7 dry-run `osc_audio` tests that set `a.enabled = true` without opening a socket) must pass completely unchanged.
- Strict shutdown order in `src/main.c` (`cleanup()` and `atexit_audio_cleanup()`): if `saudio_started`, call `saudio_shutdown()` (guarded so it is never double-called) **before** `osc_audio_shutdown()` and `free(g_app)`.
- `--no-audio` and `--smoke-frames=N` (`N > 0`, taking precedence over `--sc-audio`) must start in `AUDIO_MODE_MUTE` without calling `saudio_setup()` or spawning `sclang`.

## Review Focus

1. **Sanitization of malformed/NaN `synth_cmd_t` inputs:** `NaN`/`Inf` or out-of-range `pan`, `amp`, `a`, `b`, or unknown `kind` pushed to `synth_audio_push()` must clamp/ignore safely without `NaN`/`Inf` output or out-of-bounds table reads (pinned in Task 1).
2. **Non-power-of-two callback frame counts and extra output channels:** WASAPI/PulseAudio may request arbitrary `num_frames` (`0`, `1`, `7`, `137`, `1024`) or `num_channels` (`1`, `2`, `4`); `synth_audio_render()` must align sub-blocks cleanly, never access OOB, and zero channels `>= 2` (pinned in Task 1).
3. **Extreme simultaneous battlefield burst stability:** 200+ concurrent explosions, building collapses, thunderclaps, and full storm must keep `active_voices <= 48`, preserve hero sounds over foley, and keep every rendered sample finite within `[-0.95f, +0.95f]` with zero filter blow-up or denormal drift (pinned in Task 2).
4. **Legacy dry-run `osc_audio_t` compatibility and `synth == NULL` safety:** Existing callers setting `a.enabled = true` with `mode == AUDIO_MODE_MUTE` and `sock_fd == -1` must still count dry-run OSC packets, while `osc_audio_set_mode(a, AUDIO_MODE_BUILTIN)` with `synth == NULL` must fall back cleanly to `AUDIO_MODE_MUTE` instead of dereferencing NULL (pinned in Task 3).
5. **Missing audio hardware fallback & `[U]` anti-deadlock:** Failed `saudio_setup()` on startup must fall back to `MUTE` without spawning `sclang`, while manual `[U]` from `MUTE` on a machine where `saudio_setup()` fails must skip directly to `OSC` rather than trapping the user in `MUTE`; `--smoke-frames` + `--sc-audio` must stay muted with `slog_errors=0` (pinned in Task 4).

---

## File Map

| File | Action | Responsibility |
|---|---|---|
| `src/synth_audio.h` | Create | Public types (`synth_cmd_kind_t`, `synth_cmd_t`, `synth_audio_t`) and C11 API for the standalone procedural DSP synthesizer |
| `src/synth_audio.c` | Create | Lock-free SPSC ring, noise/SVF/Ringz/envelope primitives, 48-voice priority pool, all 10 event classes (24 sounds), stereo weather bed, FreeVerb-style outdoor stereo reverb, `tanh` soft limiter |
| `src/osc_audio.h` | Modify | Add `audio_mode_t`, `synth` pointer & `synth_events_sent` fields, `osc_audio_attach_synth`, `osc_audio_set_mode`, and `osc_audio_resolve_mode_step` helper |
| `src/osc_audio.c` | Modify | Internal `osc_effective_mode()`, shared dispatch in `osc_audio_emit_events_for()` and `osc_audio_send_weather()` routing to `synth_audio_push()` or UDP OSC, mode transitions |
| `src/render.h` | Modify | Add `int audio_mode` to `render_view_t` |
| `src/render.c` | Modify | Render `AUD:INT`/`AUD:OSC`/`AUD:MUTE` across Sandbox, Campaign, and MP HUDs; update `U:OSC` hints to `U:Aud` |
| `src/main.c` | Modify | Include `sokol_audio.h` & `synth_audio.h`; lazy `saudio_setup()` with failure handling; `--sc-audio` CLI flag; `[U]` 3-way cycling with anti-deadlock fallback; strict `saudio_shutdown()` before `free(g_app)` |
| `Makefile` | Modify | Add `src/synth_audio.c` to `CORE_SRCS`; add Linux `AUDIO_BACKEND ?= pulse` (`-lpulse-simple -lpulse`) / `alsa` (`-DSAUDIO_USE_ALSA -lasound`) on `iso-sokol` target |
| `tests/test_engine.c` | Modify | Add 4 new unit test suites covering Tasks 1–4 without altering any of the 85 existing tests |
| `README.md` | Modify | Document built-in audio default, `[U]` 3-way cycling, `--sc-audio`, and Linux `AUDIO_BACKEND=alsa` option |

---

### Task 1: Core `synth_audio` Infrastructure — SPSC Ring, DSP Primitives, Weather Bed, Outdoor Reverb & Limiter

**Files:**
- Create: `src/synth_audio.h`
- Create: `src/synth_audio.c`
- Modify: `Makefile:32-34` (`CORE_SRCS`)
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: C11 standard headers only (`<stdbool.h>`, `<stdint.h>`, `<stddef.h>`, `<stdatomic.h>`, `<math.h>`, `<string.h>`).
- Produces (in `src/synth_audio.h`):
  - `#define SYNTH_CMD_QUEUE_CAP 256u`
  - `#define SYNTH_MAX_VOICES 48`
  - `typedef enum { SYNTH_CMD_NONE = 0, SYNTH_CMD_STEP, SYNTH_CMD_FIRE, SYNTH_CMD_HIT, SYNTH_CMD_PSYCH, SYNTH_CMD_COLLAPSE, SYNTH_CMD_WEATHER, SYNTH_CMD_RELOAD, SYNTH_CMD_IMPACT, SYNTH_CMD_ACTION, SYNTH_CMD_AIR } synth_cmd_kind_t;`
  - `typedef struct { uint8_t kind; int8_t a; int8_t b; uint8_t pad; float pan; float amp; } synth_cmd_t;`
  - `typedef struct synth_audio synth_audio_t;`
  - `void synth_audio_init(synth_audio_t* s, int sample_rate);`
  - `void synth_audio_set_enabled(synth_audio_t* s, bool enabled);`
  - `void synth_audio_set_sample_rate(synth_audio_t* s, int sample_rate);`
  - `bool synth_audio_push(synth_audio_t* s, const synth_cmd_t* cmd);`
  - `void synth_audio_render(synth_audio_t* s, float* out, int num_frames, int num_channels);`
  - `int synth_audio_active_voices(const synth_audio_t* s);`
  - `uint32_t synth_audio_dropped_cmds(const synth_audio_t* s);`

- [ ] **Step 1: Create `src/synth_audio.h` and register `src/synth_audio.c` in `Makefile`**

Define the public header `src/synth_audio.h` with the exact interface above, static buffers for 48 voices, 256-slot SPSC ring (`_Atomic uint32_t q_write, q_read, dropped_cmds`, `_Atomic int target_enabled, req_sample_rate`), stereo weather state, and static 4-comb + 2-allpass outdoor stereo reverb buffers sized for up to `96000` Hz. Add `src/synth_audio.c` to `CORE_SRCS` in `Makefile`.

- [ ] **Step 2: Write the failing test `test_synth_ring_weather_reverb_and_rates` in `tests/test_engine.c`**

Add `#include "synth_audio.h"` and test function `test_synth_ring_weather_reverb_and_rates` (and register it in `main()`):
- Allocate `synth_audio_t* s = calloc(1, sizeof(*s))` and call `synth_audio_init(s, 48000); synth_audio_set_enabled(s, true);`.
- **SPSC ring overflow & wrap-around:** push `1000` `SYNTH_CMD_WEATHER` commands without rendering; assert first `256` return `true`, next `744` return `false`, and `synth_audio_dropped_cmds(s) == 744u`. Drain via `synth_audio_render(s, buf, 64, 2)` and repeat push/drain across `4` full 256-slot wrap cycles (`1024` total commands), asserting zero drops on subsequent batches of `200`.
- **Weather bed RMS progression & mute ramp:** push `WEATHER_CLEAR` (`a=0, amp=0.18f, b=0`), render `2.0 s` (`96000` frames in `1024`-frame chunks), measure last `0.25 s` stereo RMS (`rms_clear > 0.002f`, all finite, `peak <= 0.95f`). Push `WEATHER_STORM` (`a=3, amp=1.0f, b=0`), render `2.0 s`, measure last `0.25 s` RMS (`rms_storm > rms_clear * 2.5f`). Call `synth_audio_set_enabled(s, false)`, render `4800` frames (`100 ms`), assert max sample-to-sample jump `< 0.35f` (smooth ramp, no hard discontinuity) and final `1024` frames are exact `0.0f` silence.
- **Review Focus #1 (NaN/Inf & OOB sanitization):** re-enable, push commands with `pan = NAN`, `amp = INFINITY`, `amp = -5.0f`, `a = -99`, `a = 127`, `b = -50`, `kind = 250`; render `2048` frames and assert every sample satisfies `isfinite(x) && fabsf(x) <= 0.95f`.
- **Review Focus #2 (odd frame counts, channels 1/2/4, sample rates 44100/48000/96000):** call `synth_audio_render(s, buf, 0, 2)` (safe no-op), then render `num_frames = 1, 7, 137, 1024` at `num_channels = 1, 2, 4` (asserting channels `2` and `3` are exact `0.0f` for `num_channels == 4`), and test atomic rate switching `synth_audio_set_sample_rate(s, 44100)` and `synth_audio_set_sample_rate(s, 96000)` + rendering `2048` frames each without ASan/UBSan errors or non-finite samples.

- [ ] **Step 3: Run `make test` to verify RED failure**

Run: `make test`
Expected: FAIL (missing `src/synth_audio.c` / undefined `synth_audio_*` symbols).

- [ ] **Step 4: Implement core `src/synth_audio.c`**

Implement:
- `synth_audio_init`, `synth_audio_set_enabled`, `synth_audio_set_sample_rate`, `synth_audio_push`, `synth_audio_active_voices`, `synth_audio_dropped_cmds`.
- Atomic SPSC consumer drain + atomic `req_sample_rate` reconfiguration (`22050..96000` Hz) + atomic `target_enabled` 10 ms linear gain ramp (clearing voices and zeroing reverb state once faded to `0.0f` when disabled).
- Sanitization helper clamping `pan` to `[-1, 1]` (`0.0f` if non-finite) and `amp` to `[0, 2.0f]` (`0.0f` if non-finite).
- Core DSP helpers (`xorshift32` white noise, 3-state Paul Kellet pink noise, leaky brown noise, `Dust`/`Dust2`, unconditionally stable 2-pole SVF with `fc ∈ [20, 0.42*sr]` and `damp >= 0.08`, 2-pole `Ringz` resonator, curved percussive envelope, multiplicative `XLine` glide, denormal flush).
- Continuous stereo weather bed (`SYNTH_CMD_WEATHER`, 1.2 s one-pole slews for `amp`, `rain_mix`, `storm_mix`, 0.18 Hz interpolated wind LFO `160..420 + storm*240 Hz`, 110 Hz brown drone, 900–4800 Hz stereo rain).
- Outdoor stereo FreeVerb-style reverb (`4` damped combs `~25.3..36.7 ms` + `+0.52 ms` R spread, `room = 0.56`, `damp = 0.68`, `2` series allpasses `~5.1, 12.6 ms`, `mix = 0.18`, lengths scaled proportionally to `sample_rate` within static 96 kHz buffers).
- Soft limiter `0.90f * tanhf(x / 0.90f)` + `isfinite()` guard + channel routing for `1`, `2`, and `>2` channels, rendering in sub-blocks of up to `64` frames.

- [ ] **Step 5: Run `make test` to verify GREEN pass**

Run: `make test`
Expected: PASS (`86 run, 0 failed`, 0 compiler warnings, 0 ASan/UBSan findings).

- [ ] **Step 6: Commit Task 1**

```bash
git add Makefile src/synth_audio.h src/synth_audio.c tests/test_engine.c
git commit -m "feat(audio): add standalone C11 synth_audio core, SPSC ring, weather bed and stereo reverb"
```

---

### Task 2: All 10 Event Classes (24 Procedural Voices), Equal-Power Panning, Doppler Flyover & Priority Stealing

**Files:**
- Modify: `src/synth_audio.c`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: Task 1 `synth_audio.h` public API and internal DSP primitives (`svf`, `ringz`, `xline`, `perc_env`, `noise`, reverb, limiter).
- Produces: Complete synthesis for all 10 `SYNTH_CMD_*` event classes (24 distinct sounds matching `audio/iso_sokol_audio.scd` Section 6.3 table) and 48-voice priority stealing (`Hero=3 > Combat=2 > Foley=1`).

- [ ] **Step 1: Write the failing test `test_synth_all_voices_panning_doppler_and_stealing` in `tests/test_engine.c`**

Register `test_synth_all_voices_panning_doppler_and_stealing` in `main()`:
- **All 24 distinct sounds sanity & auto-release:** For each of:
  - `SYNTH_CMD_STEP`: `a = 0..9, b = 0` (infantry footsteps) and `a = 2, b = 1` (vehicle tread)
  - `SYNTH_CMD_FIRE`: `a = 0..9` (all 10 weapons: rifle through heavy arty)
  - `SYNTH_CMD_HIT`: `(0,0)` gore hit, `(0,1)` gore kill, `(1,0)` armor pen, `(1,1)` armor kill, `(1,2)` armor bounce, `(2,0)` building masonry
  - `SYNTH_CMD_PSYCH`: `(0,0)` rout, `(1,0)` pinned, `(2,0)` vet frag, `(2,1)` vet rank-up
  - `SYNTH_CMD_COLLAPSE`: `(0,0)`
  - `SYNTH_CMD_WEATHER`: `(3,1)` thunderclap (with weather intensity `0.0f` so only thunder is measured)
  - `SYNTH_CMD_RELOAD`: `a = 0..9, b = 0` and `a = 0, b = 1` (empty dry click)
  - `SYNTH_CMD_IMPACT`: `(0,0)` ricochet, `(1,0)` debris shatter, `(2,0)` HE blast, `(2,1)` HE blast + ice crack
  - `SYNTH_CMD_ACTION`: `a = 0..3` (garrison, medic, ammo crate, cover)
  - `SYNTH_CMD_AIR`: `(0,0)` radio chirp, `(0,1)` West->East Doppler jet flyover, `(1,1)` East->West flyover
  Push each command into a freshly initialized enabled synth (`weather intensity = 0.0f`), render up to `3.2 s`, assert every sample is finite, `0.005f <= peak <= 0.95f`, and `synth_audio_active_voices(s) == 0` at the end.
- **Equal-power stereo panning:** Trigger `SYNTH_CMD_FIRE` (`a=0, pan=-1.0f, amp=0.8f`), render `0.2 s`, assert `rms_L > rms_R * 2.0f`; repeat with `pan=+1.0f`, assert `rms_R > rms_L * 2.0f`.
- **Doppler jet flyover stereo sweep:** Trigger `SYNTH_CMD_AIR` (`a=0, b=1, amp=0.8f`), render `2.4 s`: assert first `0.5 s` has `rms_L > rms_R` and final `0.5 s` (frames `1.75s..2.25s`) has `rms_R > rms_L`; verify opposite direction (`a=1, b=1`) sweeps `R -> L`.
- **48-voice saturation & priority stealing:** Push `64` simultaneous `SYNTH_CMD_STEP` (priority 1) + `1` `SYNTH_CMD_FIRE` (`a=8` heavy cannon, priority 3); render `64` frames and assert `synth_audio_active_voices(s) == SYNTH_MAX_VOICES` and at least one voice with priority 3 survived (observable via sub-bass / duration exceeding footstep max `0.12 s` -> `synth_audio_active_voices(s) >= 1` after `0.25 s`). Then fill `48` `SYNTH_CMD_COLLAPSE` (priority 3) voices and push `10` `SYNTH_CMD_STEP` (priority 1); assert all `48` remain active past `0.3 s` (foley did NOT steal hero voices).
- **Review Focus #3 (sustained battlefield stress):** Push `200` mixed heavy fires, collapses, HE blasts, armor kills, thunderclaps, and full storm over `1.5 s` of rendering; assert `0` non-finite samples and `peak <= 0.95f`.

- [ ] **Step 2: Run `make test` to verify RED failure**

Run: `make test`
Expected: FAIL (voices not yet synthesized -> `peak < 0.005f` / `active_voices == 0`).

- [ ] **Step 3: Implement all 24 procedural voices and priority voice stealing in `src/synth_audio.c`**

Implement voice allocation (`synth_alloc_voice` with priority `1..3`, stealing lowest `priority <= incoming.priority` with lowest remaining energy / oldest normalized age, dropping incoming if all active voices have strictly higher priority), equal-power stereo panning (`cos/sin`), and sample-accurate synthesis for every row in Spec Section 6.3 (`STEP`, `TREAD`, `FIRE[0..9]`, `HIT[0..2]`, `PSYCH[0..2]`, `COLLAPSE`, `THUNDER`, `RELOAD[0..9]`, `IMPACT[0..2]`, `ACTION[0..3]`, `AIR` radio & pan-sweeping Doppler flyover).

- [ ] **Step 4: Run `make test` to verify GREEN pass**

Run: `make test`
Expected: PASS (`87 run, 0 failed`, 0 warnings, 0 ASan/UBSan findings).

- [ ] **Step 5: Commit Task 2**

```bash
git add src/synth_audio.c tests/test_engine.c
git commit -m "feat(audio): synthesize all 10 battlefield event classes, Doppler jet and 48-voice priority pool"
```

---

### Task 3: Shared `osc_audio` 3-Way Dispatch (`BUILTIN` / `OSC` / `MUTE`) & Dry-Run Compatibility

**Files:**
- Modify: `src/osc_audio.h:1-63`
- Modify: `src/osc_audio.c:1-633`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: `synth_audio.h` (`synth_audio_t`, `synth_cmd_t`, `synth_audio_push`).
- Produces (in `src/osc_audio.h`):
  - `typedef enum { AUDIO_MODE_MUTE = 0, AUDIO_MODE_BUILTIN = 1, AUDIO_MODE_OSC = 2 } audio_mode_t;`
  - Fields on `osc_audio_t`: `audio_mode_t mode; synth_audio_t* synth; uint64_t synth_events_sent;`
  - `void osc_audio_attach_synth(osc_audio_t* a, synth_audio_t* synth);`
  - `audio_mode_t osc_audio_set_mode(osc_audio_t* a, audio_mode_t mode);`
  - `audio_mode_t osc_audio_cycle_mode(audio_mode_t cur);` (`BUILTIN -> OSC -> MUTE -> BUILTIN`)
  - Preserves all existing `osc_audio_*` function signatures and behavior unchanged.

- [ ] **Step 1: Write the failing test `test_osc_audio_builtin_dispatch_and_modes` in `tests/test_engine.c`**

Register `test_osc_audio_builtin_dispatch_and_modes` in `main()`:
- **Review Focus #4 (`synth == NULL` safety):** Initialize `osc_audio_t a; osc_audio_init(&a, "127.0.0.1", 57120, false);`; assert `osc_audio_set_mode(&a, AUDIO_MODE_BUILTIN) == AUDIO_MODE_MUTE`, `!a.enabled`, `a.mode == AUDIO_MODE_MUTE`.
- **BUILTIN shared dispatch (FOW + spatialization + rate limit + PCM verification):** Attach enabled `synth_audio_t* s`, call `ASSERT_EQ_INT(osc_audio_set_mode(&a, AUDIO_MODE_BUILTIN), AUDIO_MODE_BUILTIN); ASSERT_TRUE(a.enabled); ASSERT_EQ_INT(a.sock_fd, -1);`.
  - Push a visible `AUDIO_EVT_FIRE` (faction 0), an unexplored-tile `AUDIO_EVT_FIRE` (with `fog_enabled = true`, `local_faction = 0` -> must be filtered by FOW!), an out-of-viewport `AUDIO_EVT_STEP`, a duplicate rapid `AUDIO_EVT_FIRE` within cooldown (`0.01 s` -> throttled), and an `AUDIO_EVT_WEATHER` (`WEATHER_STORM`, `flag = 1` thunder).
  - Call `osc_audio_emit_events_for(&a, w, cam.x, cam.y, 2.0f, 1280.0f, 720.0f, 5.0, 0u);`.
  - Assert `a.packets_sent == 0u`, `a.synth_events_sent >= 2u` (fire + weather), `a.last_weather_sent_kind == WEATHER_STORM`, `w->audio_event_count == 0`, and rendering `2048` frames from `s` yields finite non-silent stereo PCM (`peak > 0.01f`).
- **MUTE clearing & `osc_audio_launch_sc` guard:** Assert `osc_audio_launch_sc(&a, "audio/iso_sokol_audio.scd") == false` while in `AUDIO_MODE_BUILTIN`. Switch to `AUDIO_MODE_MUTE`, push `AUDIO_EVT_FIRE`, emit -> assert `synth_events_sent` unchanged and `w->audio_event_count == 0`.
- **Dry-run legacy compatibility:** Initialize `osc_audio_t leg; osc_audio_init(&leg, "127.0.0.1", 57120, false); leg.enabled = true;` (do NOT change `leg.mode`), emit a visible `AUDIO_EVT_FIRE` + `osc_audio_send_weather(&leg, WEATHER_RAIN, 0.65f, 0)` -> assert `leg.packets_sent >= 2u` and `leg.synth_events_sent == 0u`.
- **Mode cycle helper:** Assert `osc_audio_cycle_mode(AUDIO_MODE_BUILTIN) == AUDIO_MODE_OSC`, `osc_audio_cycle_mode(AUDIO_MODE_OSC) == AUDIO_MODE_MUTE`, `osc_audio_cycle_mode(AUDIO_MODE_MUTE) == AUDIO_MODE_BUILTIN`.

- [ ] **Step 2: Run `make test` to verify RED failure**

Run: `make test`
Expected: FAIL (missing `AUDIO_MODE_BUILTIN`, `osc_audio_attach_synth`, `osc_audio_set_mode`, `osc_audio_cycle_mode`).

- [ ] **Step 3: Implement 3-way dispatch and compatibility contract in `src/osc_audio.h` and `src/osc_audio.c`**

Implement:
- `audio_mode_t`, `osc_audio_attach_synth`, `osc_audio_set_mode`, `osc_audio_cycle_mode`, and internal `osc_effective_mode()` per Spec Section 6.5.
- Update `osc_audio_init`, `osc_audio_set_enabled`, `osc_audio_launch_sc`, `osc_audio_send_weather`, `osc_audio_emit_events_for`, and `osc_audio_shutdown` so all 10 `AUDIO_EVT_*` event kinds translate cleanly to `synth_cmd_t` in `AUDIO_MODE_BUILTIN` while preserving exact UDP OSC behavior in `AUDIO_MODE_OSC` and dry-run tests.

- [ ] **Step 4: Run `make test` to verify GREEN pass**

Run: `make test`
Expected: PASS (`88 run, 0 failed` — all 85 original tests + 3 new audio tests pass with 0 warnings).

- [ ] **Step 5: Commit Task 3**

```bash
git add src/osc_audio.h src/osc_audio.c tests/test_engine.c
git commit -m "feat(audio): route osc_audio FOW and spatialization pipeline to built-in synth or OSC"
```

---

### Task 4: `sokol_audio.h` Runtime Integration, `[U]` Cycling, CLI `--sc-audio`, HUD, Makefile & Cross-Platform Verification

**Files:**
- Modify: `src/osc_audio.h` & `src/osc_audio.c` (pure transition policy helper `osc_audio_resolve_transition` for unit testing Review Focus #5)
- Modify: `src/render.h:40-52`
- Modify: `src/render.c:1745-1780`, `2215-2236`
- Modify: `src/main.c:1-40`, `85-130`, `920-975`, `1185-1205`, `1460-1475`, `1845-1905`
- Modify: `Makefile:1-55`
- Modify: `README.md`
- Test: `tests/test_engine.c`

**Interfaces:**
- Consumes: `synth_audio.h`, `osc_audio.h`, `../sokol/sokol_audio.h`.
- Produces:
  - `audio_mode_t osc_audio_resolve_transition(audio_mode_t target, bool from_user_toggle, bool builtin_ok, bool osc_ok);` (pure transition/fallback helper encoding Spec Section 5.1–5.2 and Review Focus #5).
  - `render_view_t::audio_mode` (`0=MUTE, 1=INT, 2=OSC`).
  - CLI `--sc-audio` (in addition to existing `--no-audio` and `--smoke-frames=N`).
  - `Makefile` Linux `AUDIO_BACKEND ?= pulse` (`-lpulse-simple -lpulse`) and `AUDIO_BACKEND=alsa` (`-DSAUDIO_USE_ALSA -lasound`).

- [ ] **Step 1: Write the failing test `test_audio_mode_cycle_and_fallback` in `tests/test_engine.c`**

Register `test_audio_mode_cycle_and_fallback` in `main()` covering Review Focus #5:
- Startup (`from_user_toggle = false`):
  - `osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, false, true, true) == AUDIO_MODE_BUILTIN`
  - `osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, false, false, true) == AUDIO_MODE_MUTE` (failed `saudio_setup()` on startup falls back to `MUTE`, never auto-spawns `sclang`)
  - `osc_audio_resolve_transition(AUDIO_MODE_OSC, false, true, true) == AUDIO_MODE_OSC` (`--sc-audio`)
  - `osc_audio_resolve_transition(AUDIO_MODE_OSC, false, true, false) == AUDIO_MODE_MUTE` (socket failure)
- Manual `[U]` toggle (`from_user_toggle = true`):
  - `osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, true, false, true) == AUDIO_MODE_OSC` (anti-deadlock: skips straight to `OSC` when `saudio_setup()` fails!)
  - `osc_audio_resolve_transition(AUDIO_MODE_BUILTIN, true, false, false) == AUDIO_MODE_MUTE` (both failed -> `MUTE`)
  - `osc_audio_resolve_transition(AUDIO_MODE_MUTE, true, true, true) == AUDIO_MODE_MUTE`

- [ ] **Step 2: Run `make test` to verify RED failure**

Run: `make test`
Expected: FAIL (undefined `osc_audio_resolve_transition`).

- [ ] **Step 3: Implement transition helper, `sokol_audio.h` runtime wiring, HUD, Makefile & README**

1. Add `osc_audio_resolve_transition()` to `src/osc_audio.h/.c`.
2. Update `src/render.h` (`int audio_mode;`) and `src/render.c`:
   - Helper `audio_mode_label(int m)` returning `"INT"`, `"OSC"`, or `"MUTE"`.
   - Sandbox HUD row 2: `OSC:%s` -> `AUD:%s`; Campaign & MP HUD row 2: append `  AUD:%s`.
   - Help rows (`src/render.c:1759, 1774, 2232`): `U:OSC` -> `U:Aud`.
3. Update `src/main.c`:
   - Include `"synth_audio.h"` and `"sokol_audio.h"` (after `"sokol_time.h"` under `#define SOKOL_IMPL`).
   - Add `synth_audio_t synth;`, `bool saudio_started;`, `bool cli_sc_audio;` to `app_state_t` (and `g_cli_sc_audio` static).
   - Parse `--sc-audio` in `sokol_main()`.
   - Add `audio_stream_cb(float* buf, int num_frames, int num_channels, void* user_data)` delegating directly to `synth_audio_render((synth_audio_t*)user_data, buf, num_frames, num_channels)`.
   - Add `app_ensure_saudio_started()` and `app_stop_saudio()` (guarded by `g_app->saudio_started` so `saudio_shutdown()` is never double-called and always called if `saudio_setup()` ran even when `!saudio_isvalid()`).
   - Add `app_apply_audio_mode(audio_mode_t target, bool from_user_toggle)` implementing Spec Section 5.1–5.2 using `osc_audio_resolve_transition()`:
     - Lazily calls `app_ensure_saudio_started()` when entering `AUDIO_MODE_BUILTIN`, synchronizes `synth_audio_set_sample_rate(&g_app->synth, saudio_sample_rate())` and `synth_audio_set_enabled(&g_app->synth, true)`, sets `osc_audio_set_mode`, resets `last_weather_sync_sec = -10.0`, and syncs `view.audio_mode` & `view.audio_enabled`.
     - Silences synth (`synth_audio_set_enabled(&g_app->synth, false)`) when leaving `BUILTIN`.
     - Launches `sclang` in `OSC` only if `!g_app->cli_no_audio && g_app->smoke_frames <= 0`.
   - In `init()`: attach `&g_app->synth` via `osc_audio_attach_synth(&g_app->audio, &g_app->synth)`. Determine startup target: if `cli_no_audio || smoke_frames > 0` -> `AUDIO_MODE_MUTE`; else if `cli_sc_audio` -> `AUDIO_MODE_OSC`; else -> `AUDIO_MODE_BUILTIN`. Call `app_apply_audio_mode(target, false)`.
   - In `frame()`: weather periodic sync guarded by `g_app->audio.mode != AUDIO_MODE_MUTE`.
   - In `event()` `SAPP_KEYCODE_U`: call `app_apply_audio_mode(osc_audio_cycle_mode(g_app->audio.mode), true)`.
   - In `cleanup()` and `atexit_audio_cleanup()`: call `app_stop_saudio()` **BEFORE** `osc_audio_shutdown(&g_app->audio)`, `render_shutdown()`, and `free(g_app)`.
4. Update `Makefile`: add Linux `AUDIO_BACKEND ?= pulse` (`-lpulse-simple -lpulse`) / `alsa` (`-DSAUDIO_USE_ALSA -lasound`) on `iso-sokol` target only (keep `test_engine` and `bench_engine` free of audio libs; Win64 already links `-lole32`).
5. Update `README.md`: document built-in procedural audio default on Linux & Windows, `[U]` cycle (`INT / OSC / MUTE`), `--sc-audio`, and `AUDIO_BACKEND=alsa`.

- [ ] **Step 4: Run full Linux + Win64/Wine build, test & smoke verification matrix**

Run:
```bash
make test && make BACKEND=gles3 && make BACKEND=glcore && make AUDIO_BACKEND=alsa && make BACKEND=gles3 && make win64 win64-gl win64-test
```
And smoke-test headless CLI paths (with zero `slog_errors`):
```bash
./iso-sokol --smoke-frames=15 && ./iso-sokol --smoke-frames=15 --sc-audio
```
Expected:
- `test_engine` (Linux ASan+UBSan): `89 run, 0 failed`, 0 warnings.
- `test_engine.exe` (Wine): `89 run, 0 failed`, 0 warnings.
- All 5 binary builds (`gles3`, `glcore`, `alsa`, `iso-sokol.exe`, `iso-sokol-gl.exe`) succeed with 0 warnings.
- Both smoke runs print `SMOKE OK ... slog_errors=0` and exit 0.

- [ ] **Step 5: Commit Task 4**

```bash
git add src/osc_audio.h src/osc_audio.c src/render.h src/render.c src/main.c Makefile README.md tests/test_engine.c
git commit -m "feat(audio): integrate sokol_audio runtime, [U] 3-way cycling, --sc-audio and HUD indicator"
```
