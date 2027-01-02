#include "synth_audio.h"

#include <math.h>
#include <string.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define SYNTH_PI      3.14159265358979323846f
#define SYNTH_TWO_PI  6.28318530717958647692f
#define SYNTH_BLOCK   64

static inline float synth_flush(float x) {
    return (fabsf(x) < 1e-20f) ? 0.0f : x;
}

static inline float synth_clampf(float v, float lo, float hi) {
    if (!isfinite(v)) return lo;
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline int synth_clampi(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static inline uint32_t synth_xorshift(uint32_t* st) {
    uint32_t x = *st;
    if (x == 0u) x = 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *st = x;
    return x;
}

static inline float synth_rand01(uint32_t* st) {
    return (float)(synth_xorshift(st) >> 8) * (1.0f / 16777216.0f);
}

static inline float synth_white(uint32_t* st) {
    return synth_rand01(st) * 2.0f - 1.0f;
}

static inline float synth_pink(uint32_t* st, float* b0, float* b1, float* b2) {
    float w = synth_white(st);
    *b0 = synth_flush(0.99765f * (*b0) + w * 0.0990460f);
    *b1 = synth_flush(0.96300f * (*b1) + w * 0.2965164f);
    *b2 = synth_flush(0.57000f * (*b2) + w * 1.0526913f);
    return (*b0 + *b1 + *b2 + w * 0.1848f) * 0.30f;
}

static inline float synth_brown(uint32_t* st, float* b) {
    float w = synth_white(st);
    float v = 0.992f * (*b) + 0.085f * w;
    if (v > 1.5f) v = 1.5f;
    if (v < -1.5f) v = -1.5f;
    *b = synth_flush(v);
    return v;
}

typedef struct {
    float a1;
    float a2;
    float a3;
    float k;
} svf_coeff_t;

static inline svf_coeff_t svf_make(float fc, float rq, float inv_sr) {
    float sr = 1.0f / inv_sr;
    if (fc < 20.0f) fc = 20.0f;
    if (fc > 0.42f * sr) fc = 0.42f * sr;
    float k = rq;
    if (k < 0.08f) k = 0.08f;
    if (k > 2.5f) k = 2.5f;
    float g = tanf(SYNTH_PI * fc * inv_sr);
    float a1 = 1.0f / (1.0f + g * (g + k));
    float a2 = g * a1;
    float a3 = g * a2;
    return (svf_coeff_t){ a1, a2, a3, k };
}

static inline void svf_tick(
    synth_svf_t* st, const svf_coeff_t* c, float v0,
    float* out_lp, float* out_bp, float* out_hp)
{
    float v3 = v0 - st->ic2eq;
    float v1 = c->a1 * st->ic1eq + c->a2 * v3;
    float v2 = st->ic2eq + c->a2 * st->ic1eq + c->a3 * v3;
    st->ic1eq = synth_flush(2.0f * v1 - st->ic1eq);
    st->ic2eq = synth_flush(2.0f * v2 - st->ic2eq);
    if (out_lp) *out_lp = v2;
    if (out_bp) *out_bp = c->k * v1;
    if (out_hp) *out_hp = v0 - c->k * v1 - v2;
}

static void reverb_configure(synth_reverb_t* r, int sample_rate) {
    static const float k_comb_ms[4] = { 25.306f, 28.957f, 32.245f, 36.667f };
    static const float k_ap_ms[2]   = { 5.102f, 12.608f };
    static const float k_spread_ms  = 0.522f;

    float sr_ms = (float)sample_rate * 0.001f;
    for (int ch = 0; ch < 2; ch++) {
        float sp = (ch == 1) ? k_spread_ms : 0.0f;
        for (int i = 0; i < 4; i++) {
            int len = (int)lroundf((k_comb_ms[i] + sp) * sr_ms);
            len = synth_clampi(len, 64, SYNTH_COMB_MAX - 1);
            r->comb_len[ch][i] = len;
            r->comb_idx[ch][i] = 0;
            r->comb_store[ch][i] = 0.0f;
            memset(r->comb_buf[ch][i], 0, sizeof(r->comb_buf[ch][i]));
        }
        for (int i = 0; i < 2; i++) {
            int len = (int)lroundf((k_ap_ms[i] + sp) * sr_ms);
            len = synth_clampi(len, 32, SYNTH_AP_MAX - 1);
            r->ap_len[ch][i] = len;
            r->ap_idx[ch][i] = 0;
            memset(r->ap_buf[ch][i], 0, sizeof(r->ap_buf[ch][i]));
        }
    }
}

static void reverb_clear_state(synth_reverb_t* r) {
    for (int ch = 0; ch < 2; ch++) {
        for (int i = 0; i < 4; i++) {
            r->comb_store[ch][i] = 0.0f;
            r->comb_idx[ch][i] = 0;
            memset(r->comb_buf[ch][i], 0, sizeof(r->comb_buf[ch][i]));
        }
        for (int i = 0; i < 2; i++) {
            r->ap_idx[ch][i] = 0;
            memset(r->ap_buf[ch][i], 0, sizeof(r->ap_buf[ch][i]));
        }
    }
}

static inline void reverb_process(synth_reverb_t* r, float in_l, float in_r, float* out_l, float* out_r) {
    const float room = 0.80f;
    const float damp = 0.48f;
    const float damp1 = 1.0f - damp;
    const float mix = 0.18f;
    const float dry = 1.0f - mix;
    const float in_scale = 0.16f;

    float ins[2] = { (in_l + in_r * 0.25f) * in_scale, (in_r + in_l * 0.25f) * in_scale };
    float wets[2] = { 0.0f, 0.0f };

    for (int ch = 0; ch < 2; ch++) {
        float acc = 0.0f;
        for (int i = 0; i < 4; i++) {
            int idx = r->comb_idx[ch][i];
            float y = r->comb_buf[ch][i][idx];
            float st = synth_flush(y * damp1 + r->comb_store[ch][i] * damp);
            r->comb_store[ch][i] = st;
            r->comb_buf[ch][i][idx] = synth_flush(ins[ch] + st * room);
            idx++;
            if (idx >= r->comb_len[ch][i]) idx = 0;
            r->comb_idx[ch][i] = idx;
            acc += y;
        }
        float v = acc;
        for (int i = 0; i < 2; i++) {
            int idx = r->ap_idx[ch][i];
            float bufout = r->ap_buf[ch][i][idx];
            float y = -v + bufout;
            r->ap_buf[ch][i][idx] = synth_flush(v + bufout * 0.5f);
            idx++;
            if (idx >= r->ap_len[ch][i]) idx = 0;
            r->ap_idx[ch][i] = idx;
            v = y;
        }
        wets[ch] = v;
    }

    *out_l = in_l * dry + wets[0] * mix;
    *out_r = in_r * dry + wets[1] * mix;
}

static void synth_apply_sample_rate(synth_audio_t* s, int sample_rate) {
    int sr = synth_clampi(sample_rate, SYNTH_MIN_SR, SYNTH_MAX_SR);
    s->sample_rate = sr;
    s->inv_sr = 1.0f / (float)sr;
    reverb_configure(&s->reverb, sr);
    s->weather.lfo_rem = 0;
}

void synth_audio_init(synth_audio_t* s, int sample_rate) {
    if (!s) return;
    memset(s, 0, sizeof(*s));
    atomic_init(&s->q_write, 0u);
    atomic_init(&s->q_read, 0u);
    atomic_init(&s->dropped_cmds, 0u);
    atomic_init(&s->target_enabled, 0);
    atomic_init(&s->req_sample_rate, 0);
    atomic_init(&s->active_voice_count, 0);

    s->voice_seed = 0x13579BDFu;
    s->enable_gain = 0.0f;
    s->was_silenced = true;

    s->weather.rng[0] = 0xA341316Cu;
    s->weather.rng[1] = 0xC8013EA4u;
    s->weather.lfo_rng = 0x9E3779B9u;
    s->weather.lfo_val = 280.0f;
    s->weather.lfo_target = 280.0f;
    s->weather.target_amp = 0.18f;
    s->weather.cur_amp = 0.0f;

    synth_apply_sample_rate(s, (sample_rate > 0) ? sample_rate : 48000);
}

void synth_audio_set_enabled(synth_audio_t* s, bool enabled) {
    if (!s) return;
    atomic_store_explicit(&s->target_enabled, enabled ? 1 : 0, memory_order_release);
}

void synth_audio_set_sample_rate(synth_audio_t* s, int sample_rate) {
    if (!s || sample_rate <= 0) return;
    int sr = synth_clampi(sample_rate, SYNTH_MIN_SR, SYNTH_MAX_SR);
    atomic_store_explicit(&s->req_sample_rate, sr, memory_order_release);
}

bool synth_audio_push(synth_audio_t* s, const synth_cmd_t* cmd) {
    if (!s || !cmd) return false;
    uint32_t w = atomic_load_explicit(&s->q_write, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&s->q_read, memory_order_acquire);
    if ((uint32_t)(w - r) >= SYNTH_CMD_QUEUE_CAP) {
        atomic_fetch_add_explicit(&s->dropped_cmds, 1u, memory_order_relaxed);
        return false;
    }
    s->queue[w & (SYNTH_CMD_QUEUE_CAP - 1u)] = *cmd;
    atomic_store_explicit(&s->q_write, w + 1u, memory_order_release);
    return true;
}

int synth_audio_active_voices(const synth_audio_t* s) {
    if (!s) return 0;
    return atomic_load_explicit(&s->active_voice_count, memory_order_acquire);
}

uint32_t synth_audio_dropped_cmds(const synth_audio_t* s) {
    if (!s) return 0u;
    return atomic_load_explicit(&s->dropped_cmds, memory_order_acquire);
}

static void synth_handle_cmd(synth_audio_t* s, const synth_cmd_t* raw) {
    synth_cmd_t c = *raw;
    c.pan = isfinite(c.pan) ? synth_clampf(c.pan, -1.0f, 1.0f) : 0.0f;
    c.amp = isfinite(c.amp) ? synth_clampf(c.amp, 0.0f, 2.0f) : 0.0f;

    switch ((synth_cmd_kind_t)c.kind) {
        case SYNTH_CMD_WEATHER: {
            int wk = synth_clampi((int)c.a, 0, 3);
            s->weather.target_amp = synth_clampf(c.amp, 0.0f, 1.0f);
            s->weather.target_rain = (wk == 1 || wk == 3) ? 1.0f : 0.0f;
            s->weather.target_storm = (wk == 3) ? 1.0f : 0.0f;
            break;
        }
        default:
            break;
    }
}

static void synth_drain_commands(synth_audio_t* s) {
    uint32_t r = atomic_load_explicit(&s->q_read, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&s->q_write, memory_order_acquire);
    while (r != w) {
        synth_cmd_t cmd = s->queue[r & (SYNTH_CMD_QUEUE_CAP - 1u)];
        synth_handle_cmd(s, &cmd);
        r++;
    }
    atomic_store_explicit(&s->q_read, r, memory_order_release);
}

static void synth_clear_active_state(synth_audio_t* s) {
    memset(s->voices, 0, sizeof(s->voices));
    reverb_clear_state(&s->reverb);
    for (int ch = 0; ch < 2; ch++) {
        memset(&s->weather.wind_bpf[ch], 0, sizeof(synth_svf_t));
        memset(&s->weather.drone_lpf[ch], 0, sizeof(synth_svf_t));
        memset(&s->weather.rain_lpf[ch], 0, sizeof(synth_svf_t));
        memset(&s->weather.rain_hpf[ch], 0, sizeof(synth_svf_t));
    }
    atomic_store_explicit(&s->active_voice_count, 0, memory_order_release);
}

static void synth_weather_step_block(synth_audio_t* s, int n, float* mix_l, float* mix_r) {
    synth_weather_t* w = &s->weather;
    float dt = (float)n * s->inv_sr;
    /* 1.2s 60dB Lag.kr slew */
    float alpha = 1.0f - expf(-6.907755f * dt / 1.2f);
    w->cur_amp += (w->target_amp - w->cur_amp) * alpha;
    w->cur_rain += (w->target_rain - w->cur_rain) * alpha;
    w->cur_storm += (w->target_storm - w->cur_storm) * alpha;

    if (w->lfo_rem <= 0) {
        int period = (int)lroundf((float)s->sample_rate / 0.18f);
        if (period < 64) period = 64;
        w->lfo_target = 160.0f + synth_rand01(&w->lfo_rng) * 260.0f;
        w->lfo_step = (w->lfo_target - w->lfo_val) / (float)period;
        w->lfo_rem = period;
    }
    w->lfo_val += w->lfo_step * (float)n;
    w->lfo_rem -= n;

    float wind_fc = w->lfo_val + w->cur_storm * 240.0f;
    svf_coeff_t c_wind = svf_make(wind_fc, 0.35f, s->inv_sr);
    svf_coeff_t c_drone = svf_make(110.0f, 1.41421356f, s->inv_sr);
    svf_coeff_t c_rlp = svf_make(4800.0f, 1.41421356f, s->inv_sr);
    svf_coeff_t c_rhp = svf_make(900.0f, 1.41421356f, s->inv_sr);

    float wind_gain = (0.22f + w->cur_storm * 0.48f);
    float rain_gain = w->cur_rain * 0.28f;
    float total_gain = w->cur_amp * 0.42f;
    if (total_gain < 1e-6f) return;

    for (int i = 0; i < n; i++) {
        float ch_out[2];
        for (int ch = 0; ch < 2; ch++) {
            float p = synth_pink(&w->rng[ch], &w->pink_b0[ch], &w->pink_b1[ch], &w->pink_b2[ch]);
            float b = synth_brown(&w->rng[ch], &w->brown[ch]);
            float wh = synth_white(&w->rng[ch]);

            float w_bp = 0.0f;
            svf_tick(&w->wind_bpf[ch], &c_wind, p * 0.45f, NULL, &w_bp, NULL);

            float d_lp = 0.0f;
            svf_tick(&w->drone_lpf[ch], &c_drone, b * 0.45f, &d_lp, NULL, NULL);

            float r_lp = 0.0f, r_hp = 0.0f;
            svf_tick(&w->rain_lpf[ch], &c_rlp, wh * 0.35f, &r_lp, NULL, NULL);
            svf_tick(&w->rain_hpf[ch], &c_rhp, r_lp, NULL, NULL, &r_hp);

            ch_out[ch] = (w_bp * wind_gain + d_lp * 0.32f + r_hp * rain_gain) * total_gain;
        }
        mix_l[i] += ch_out[0];
        mix_r[i] += ch_out[1];
    }
}

void synth_audio_render(synth_audio_t* s, float* out, int num_frames, int num_channels) {
    if (!s || !out || num_frames <= 0 || num_channels <= 0) return;

    int req_sr = atomic_load_explicit(&s->req_sample_rate, memory_order_acquire);
    if (req_sr > 0 && req_sr != s->sample_rate) {
        synth_apply_sample_rate(s, req_sr);
    }

    synth_drain_commands(s);

    bool enabled = (atomic_load_explicit(&s->target_enabled, memory_order_acquire) != 0);
    if (!enabled && s->enable_gain <= 0.0f) {
        if (!s->was_silenced) {
            synth_clear_active_state(s);
            s->was_silenced = true;
        }
        memset(out, 0, (size_t)num_frames * (size_t)num_channels * sizeof(float));
        return;
    }
    if (enabled) {
        s->was_silenced = false;
    }

    /* 10 ms smooth enable/disable ramp */
    float ramp_step = 1.0f / (0.010f * (float)s->sample_rate);
    float target_g = enabled ? 1.0f : 0.0f;

    float mix_l[SYNTH_BLOCK];
    float mix_r[SYNTH_BLOCK];

    int offset = 0;
    while (offset < num_frames) {
        int n = num_frames - offset;
        if (n > SYNTH_BLOCK) n = SYNTH_BLOCK;

        if (!enabled && s->enable_gain <= 0.0f) {
            if (!s->was_silenced) {
                synth_clear_active_state(s);
                s->was_silenced = true;
            }
            memset(out + (size_t)offset * (size_t)num_channels, 0,
                   (size_t)n * (size_t)num_channels * sizeof(float));
            offset += n;
            continue;
        }

        memset(mix_l, 0, (size_t)n * sizeof(float));
        memset(mix_r, 0, (size_t)n * sizeof(float));

        synth_weather_step_block(s, n, mix_l, mix_r);

        for (int i = 0; i < n; i++) {
            float rl = 0.0f, rr = 0.0f;
            reverb_process(&s->reverb, mix_l[i], mix_r[i], &rl, &rr);

            if (s->enable_gain < target_g) {
                s->enable_gain += ramp_step;
                if (s->enable_gain > target_g) s->enable_gain = target_g;
            } else if (s->enable_gain > target_g) {
                s->enable_gain -= ramp_step;
                if (s->enable_gain < target_g) s->enable_gain = target_g;
            }

            float g = s->enable_gain;
            float sl = 0.90f * tanhf((rl * g) / 0.90f);
            float sr = 0.90f * tanhf((rr * g) / 0.90f);
            if (!isfinite(sl)) sl = 0.0f;
            if (!isfinite(sr)) sr = 0.0f;

            float* dst = out + (size_t)(offset + i) * (size_t)num_channels;
            if (num_channels == 2) {
                dst[0] = sl;
                dst[1] = sr;
            } else if (num_channels == 1) {
                dst[0] = 0.5f * (sl + sr);
            } else {
                dst[0] = sl;
                dst[1] = sr;
                for (int ch = 2; ch < num_channels; ch++) dst[ch] = 0.0f;
            }
        }

        offset += n;
    }

    if (!enabled && s->enable_gain <= 0.0f && !s->was_silenced) {
        synth_clear_active_state(s);
        s->was_silenced = true;
    }
}
