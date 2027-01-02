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

static inline float synth_rand_range(uint32_t* st, float lo, float hi) {
    return lo + synth_rand01(st) * (hi - lo);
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

static inline float synth_dust(uint32_t* st, float density, float inv_sr) {
    return (synth_rand01(st) < density * inv_sr) ? synth_rand01(st) : 0.0f;
}

static inline float synth_dust2(uint32_t* st, float density, float inv_sr) {
    return (synth_rand01(st) < density * inv_sr) ? synth_white(st) : 0.0f;
}

static inline float synth_sin_step(float* phase, float freq, float inv_sr) {
    float p = *phase;
    float y = sinf(SYNTH_TWO_PI * p);
    p += freq * inv_sr;
    if (p >= 1.0f) p -= floorf(p);
    *phase = p;
    return y;
}

static inline float synth_saw_step(float* phase, float freq, float inv_sr) {
    float p = *phase;
    float y = 2.0f * p - 1.0f;
    p += freq * inv_sr;
    if (p >= 1.0f) p -= floorf(p);
    *phase = p;
    return y;
}

static inline float synth_pulse_step(float* phase, float freq, float width, float inv_sr) {
    float p = *phase;
    float y = (p < width) ? 1.0f : -1.0f;
    p += freq * inv_sr;
    if (p >= 1.0f) p -= floorf(p);
    *phase = p;
    return y;
}

static inline void pan_gains(float pan, float* gl, float* gr) {
    float p = synth_clampf(pan, -1.0f, 1.0f);
    float ang = (p + 1.0f) * (0.25f * SYNTH_PI);
    *gl = cosf(ang);
    *gr = sinf(ang);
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

static inline void env_init(
    synth_env_t* e, float delay_s, float att_s, float rel_s, float curve_k, float sr)
{
    int d = (int)lroundf(delay_s * sr);
    int a = (int)lroundf(att_s * sr);
    int r = (int)lroundf(rel_s * sr);
    if (d < 0) d = 0;
    if (a < 1) a = 1;
    if (r < 1) r = 1;
    e->val = 0.0f;
    e->delay_rem = d;
    e->att_rem = a;
    e->rel_rem = r;
    e->att_step = 1.0f / (float)a;
    e->dec_mul = expf(-curve_k / (float)r);
}

static inline float env_tick(synth_env_t* e) {
    if (e->delay_rem > 0) {
        e->delay_rem--;
        return 0.0f;
    }
    if (e->att_rem > 0) {
        e->att_rem--;
        e->val += e->att_step;
        if (e->val > 1.0f) e->val = 1.0f;
        return e->val;
    }
    if (e->rel_rem > 0) {
        e->rel_rem--;
        e->val = synth_flush(e->val * e->dec_mul);
        return e->val;
    }
    e->val = 0.0f;
    return 0.0f;
}

static inline bool env_done(const synth_env_t* e) {
    return (e->delay_rem <= 0 && e->att_rem <= 0 && e->rel_rem <= 0);
}

static inline void xline_init(synth_xline_t* xl, float start, float end, float dur_s, float sr) {
    if (start < 1.0f) start = 1.0f;
    if (end < 1.0f) end = 1.0f;
    int n = (int)lroundf(dur_s * sr);
    if (n < 1) n = 1;
    xl->val = start;
    xl->target = end;
    xl->rem = n;
    xl->mul = powf(end / start, 1.0f / (float)n);
}

static inline float xline_tick(synth_xline_t* xl) {
    float v = xl->val;
    if (xl->rem > 0) {
        xl->val *= xl->mul;
        xl->rem--;
    } else {
        xl->val = xl->target;
    }
    return v;
}

static inline void xline_advance(synth_xline_t* xl, int n) {
    int step = (n < xl->rem) ? n : xl->rem;
    for (int i = 0; i < step; i++) xl->val *= xl->mul;
    xl->rem -= step;
    if (xl->rem <= 0) xl->val = xl->target;
}

static inline void ringz_init(
    synth_ringz_t* r, float freq, float decay_s, float gain, float delay_s, float sr)
{
    if (freq < 30.0f) freq = 30.0f;
    if (freq > 0.42f * sr) freq = 0.42f * sr;
    if (decay_s < 0.005f) decay_s = 0.005f;
    float radius = expf(-6.907755f / (decay_s * sr));
    float w = SYNTH_TWO_PI * freq / sr;
    r->y1 = 0.0f;
    r->y2 = 0.0f;
    r->a1 = -2.0f * radius * cosf(w);
    r->a2 = radius * radius;
    r->gain = gain * sinf(w);
    int d = (int)lroundf(delay_s * sr);
    r->delay_rem = (d > 0) ? d : 0;
    r->armed = true;
}

static inline float ringz_tick(synth_ringz_t* r, float extra_in) {
    float x = extra_in;
    if (r->armed) {
        if (r->delay_rem > 0) {
            r->delay_rem--;
        } else {
            x += 1.0f;
            r->armed = false;
        }
    }
    float y = synth_flush(x - r->a1 * r->y1 - r->a2 * r->y2);
    r->y2 = r->y1;
    r->y1 = y;
    return y * r->gain;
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

static uint8_t synth_cmd_priority(uint8_t kind, int a, int b) {
    switch ((synth_cmd_kind_t)kind) {
        case SYNTH_CMD_AIR:
        case SYNTH_CMD_COLLAPSE:
        case SYNTH_CMD_WEATHER:
            return 3u;
        case SYNTH_CMD_IMPACT:
            return (a == 2) ? 3u : 1u;
        case SYNTH_CMD_HIT:
            return (a == 1 && b == 1) ? 3u : 2u;
        case SYNTH_CMD_FIRE:
            return (a == 1 || a == 4 || a == 8 || a == 9) ? 3u : 2u;
        case SYNTH_CMD_PSYCH:
            return 2u;
        case SYNTH_CMD_STEP:
        case SYNTH_CMD_RELOAD:
        case SYNTH_CMD_ACTION:
        default:
            return 1u;
    }
}

static synth_voice_t* synth_alloc_voice(synth_audio_t* s, uint8_t priority) {
    for (int i = 0; i < SYNTH_MAX_VOICES; i++) {
        if (!s->voices[i].active) {
            memset(&s->voices[i], 0, sizeof(s->voices[i]));
            s->voices[i].active = 1u;
            s->voices[i].priority = priority;
            s->voices[i].birth_seq = ++s->voice_seq;
            s->voices[i].rng = synth_xorshift(&s->voice_seed);
            if (s->voices[i].rng == 0u) s->voices[i].rng = 0x12345678u;
            return &s->voices[i];
        }
    }

    int best_idx = -1;
    uint8_t best_prio = 255u;
    bool best_attacking = true;
    float best_energy = 1e30f;
    uint32_t best_seq = 0u;

    for (int i = 0; i < SYNTH_MAX_VOICES; i++) {
        const synth_voice_t* v = &s->voices[i];
        if (v->priority > priority) continue;
        bool attacking = (v->env0.delay_rem > 0 || v->env0.att_rem > 0);
        float energy = attacking ? v->amp : (v->env0.val * v->amp);
        bool better = false;
        if (best_idx < 0 || v->priority < best_prio) {
            better = true;
        } else if (v->priority == best_prio) {
            if (!attacking && best_attacking) {
                better = true;
            } else if (attacking == best_attacking) {
                if (energy < best_energy - 1e-4f) {
                    better = true;
                } else if (fabsf(energy - best_energy) <= 1e-4f &&
                           (int32_t)(v->birth_seq - best_seq) < 0) {
                    better = true;
                }
            }
        }
        if (better) {
            best_idx = i;
            best_prio = v->priority;
            best_attacking = attacking;
            best_energy = energy;
            best_seq = v->birth_seq;
        }
    }
    if (best_idx < 0) return NULL;

    synth_voice_t* dst = &s->voices[best_idx];
    memset(dst, 0, sizeof(*dst));
    dst->active = 1u;
    dst->priority = priority;
    dst->birth_seq = ++s->voice_seq;
    dst->rng = synth_xorshift(&s->voice_seed);
    if (dst->rng == 0u) dst->rng = 0x9E3779B1u;
    return dst;
}

static void synth_trigger_voice(synth_audio_t* s, const synth_cmd_t* c) {
    float sr = (float)s->sample_rate;
    uint8_t prio = synth_cmd_priority(c->kind, (int)c->a, (int)c->b);
    synth_voice_t* v = synth_alloc_voice(s, prio);
    if (!v) return;

    v->kind = c->kind;
    v->amp = c->amp;
    v->pan = c->pan;
    v->pan_step = 0.0f;
    pan_gains(v->pan, &v->gain_l, &v->gain_r);

    switch ((synth_cmd_kind_t)c->kind) {
        case SYNTH_CMD_STEP: {
            int terr = synth_clampi((int)c->a, 0, 9);
            int is_veh = (c->b > 0) ? 1 : 0;
            v->subtype = (uint8_t)terr;
            v->flag = (uint8_t)is_veh;
            if (is_veh) {
                static const float k_tread_f[5] = { 420.0f, 400.0f, 260.0f, 380.0f, 180.0f };
                int ti = synth_clampi(terr, 0, 4);
                env_init(&v->env0, 0.0f, 0.004f, 0.085f, 4.2f, sr);
                ringz_init(&v->ring[0], synth_rand_range(&v->rng, 340.0f, 560.0f), 0.045f, 0.40f, 0.0f, sr);
                v->f0 = k_tread_f[ti];
                v->f1 = synth_rand_range(&v->rng, 44.0f, 58.0f);
            } else {
                static const float k_dur[10] = { 0.032f, 0.035f, 0.055f, 0.068f, 0.095f, 0.045f, 0.040f, 0.064f, 0.052f, 0.060f };
                static const float k_grit[10] = { 1650.0f, 1450.0f, 620.0f, 1150.0f, 290.0f, 2100.0f, 1200.0f, 540.0f, 1380.0f, 480.0f };
                static const float k_thud[10] = { 175.0f, 160.0f, 95.0f, 110.0f, 72.0f, 190.0f, 140.0f, 88.0f, 130.0f, 84.0f };
                env_init(&v->env0, 0.0f, 0.003f, k_dur[terr], 4.6f, sr);
                env_init(&v->env1, 0.0f, 0.002f, 0.028f, 4.6f, sr);
                v->f0 = k_grit[terr] * synth_rand_range(&v->rng, 0.86f, 1.18f);
                v->f1 = k_thud[terr] * synth_rand_range(&v->rng, 0.90f, 1.10f);
            }
            break;
        }

        case SYNTH_CMD_FIRE: {
            int wk = synth_clampi((int)c->a, 0, 9);
            v->subtype = (uint8_t)wk;
            switch (wk) {
                case 0: /* Rifle */
                    env_init(&v->env0, 0.0f, 0.002f, 0.14f, 5.2f, sr);
                    env_init(&v->env1, 0.0f, 0.001f, 0.022f, 6.0f, sr);
                    v->f0 = synth_rand_range(&v->rng, 1600.0f, 2600.0f);
                    v->f1 = synth_rand_range(&v->rng, 650.0f, 1100.0f);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 380.0f, 520.0f), 85.0f, 0.035f, sr);
                    break;
                case 1: /* Tank Cannon */
                    env_init(&v->env0, 0.0f, 0.002f, 0.52f, 4.6f, sr);
                    env_init(&v->env1, 0.0f, 0.001f, 0.28f, 5.2f, sr);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 145.0f, 175.0f), 34.0f, 0.28f, sr);
                    xline_init(&v->xl[1], 3200.0f, 220.0f, 0.26f, sr);
                    ringz_init(&v->ring[0], synth_rand_range(&v->rng, 680.0f, 920.0f), 0.12f, 0.22f, 0.0f, sr);
                    break;
                case 2: /* Heavy MG */
                    env_init(&v->env0, 0.0f, 0.001f, 0.075f, 5.8f, sr);
                    v->f0 = synth_rand_range(&v->rng, 1200.0f, 1950.0f);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 260.0f, 340.0f), 75.0f, 0.025f, sr);
                    break;
                case 3: /* Sniper */
                    env_init(&v->env0, 0.0f, 0.004f, 0.34f, 4.6f, sr);
                    env_init(&v->env1, 0.0f, 0.0005f, 0.030f, 6.5f, sr);
                    v->f0 = synth_rand_range(&v->rng, 2400.0f, 3600.0f);
                    v->f1 = synth_rand_range(&v->rng, 520.0f, 900.0f);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 640.0f, 820.0f), 95.0f, 0.045f, sr);
                    break;
                case 4: /* Artillery */
                    env_init(&v->env0, 0.0f, 0.003f, 0.78f, 4.0f, sr);
                    env_init(&v->env1, 0.08f, 0.04f, 0.42f, 4.0f, sr);
                    xline_init(&v->xl[0], 125.0f, 26.0f, 0.45f, sr);
                    xline_init(&v->xl[1], 2200.0f, 140.0f, 0.55f, sr);
                    xline_init(&v->xl[2], 1150.0f, 420.0f, 0.48f, sr);
                    break;
                case 5: /* Grenadier */
                    env_init(&v->env0, 0.0f, 0.002f, 0.24f, 4.6f, sr);
                    env_init(&v->env1, 0.0f, 0.002f, 0.12f, 4.8f, sr);
                    v->f0 = synth_rand_range(&v->rng, 520.0f, 880.0f);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 220.0f, 280.0f), 68.0f, 0.08f, sr);
                    break;
                case 6: /* Bazooka */
                    env_init(&v->env0, 0.0f, 0.004f, 0.42f, 4.0f, sr);
                    env_init(&v->env1, 0.0f, 0.002f, 0.16f, 4.6f, sr);
                    xline_init(&v->xl[0], 180.0f, 44.0f, 0.14f, sr);
                    xline_init(&v->xl[1], 2600.0f, 460.0f, 0.36f, sr);
                    break;
                case 7: /* Light Tank Autocannon */
                    env_init(&v->env0, 0.0f, 0.001f, 0.28f, 5.2f, sr);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 210.0f, 260.0f), 56.0f, 0.14f, sr);
                    xline_init(&v->xl[1], 3400.0f, 520.0f, 0.18f, sr);
                    break;
                case 8: /* Heavy Tank Cannon */
                    env_init(&v->env0, 0.0f, 0.002f, 0.72f, 4.0f, sr);
                    xline_init(&v->xl[0], synth_rand_range(&v->rng, 118.0f, 142.0f), 24.0f, 0.42f, sr);
                    xline_init(&v->xl[1], 3600.0f, 160.0f, 0.42f, sr);
                    ringz_init(&v->ring[0], synth_rand_range(&v->rng, 520.0f, 740.0f), 0.18f, 0.26f, 0.0f, sr);
                    break;
                case 9: /* Heavy Siege Artillery */
                default:
                    env_init(&v->env0, 0.0f, 0.004f, 1.05f, 3.8f, sr);
                    env_init(&v->env1, 0.10f, 0.04f, 0.58f, 3.8f, sr);
                    xline_init(&v->xl[0], 98.0f, 20.0f, 0.65f, sr);
                    xline_init(&v->xl[1], 1800.0f, 110.0f, 0.78f, sr);
                    xline_init(&v->xl[2], 940.0f, 310.0f, 0.68f, sr);
                    break;
            }
            break;
        }

        case SYNTH_CMD_HIT: {
            int hk = synth_clampi((int)c->a, 0, 2);
            int fl = synth_clampi((int)c->b, 0, 2);
            v->subtype = (uint8_t)hk;
            v->flag = (uint8_t)fl;
            if (hk == 0) { /* Gore */
                float dur = (fl > 0) ? 0.16f : 0.065f;
                env_init(&v->env0, 0.0f, 0.002f, dur, 4.6f, sr);
                xline_init(&v->xl[0], synth_rand_range(&v->rng, 160.0f, 230.0f), 58.0f, 0.05f, sr);
                xline_init(&v->xl[1], synth_rand_range(&v->rng, 1200.0f, 1900.0f), 320.0f, dur, sr);
            } else if (hk == 1) { /* Armor / Wreck / Bounce */
                static const float k_dur[3] = { 0.18f, 0.88f, 0.24f };
                float dur = k_dur[fl];
                env_init(&v->env0, 0.0f, 0.002f, dur, 4.0f, sr);
                for (int r = 0; r < 3; r++) {
                    ringz_init(&v->ring[r], synth_rand_range(&v->rng, 540.0f, 1850.0f), 0.12f, 0.22f, 0.0f, sr);
                }
                xline_init(&v->xl[0], synth_rand_range(&v->rng, 2400.0f, 3400.0f),
                           synth_rand_range(&v->rng, 1100.0f, 1650.0f), 0.20f, sr);
                xline_init(&v->xl[1], 2400.0f, 140.0f, dur, sr);
                xline_init(&v->xl[2], 110.0f, 28.0f, dur * 0.7f, sr);
            } else { /* Masonry / Building Hit */
                env_init(&v->env0, 0.0f, 0.002f, 0.19f, 4.6f, sr);
                xline_init(&v->xl[0], synth_rand_range(&v->rng, 160.0f, 220.0f), 62.0f, 0.07f, sr);
                v->f0 = synth_rand_range(&v->rng, 850.0f, 1750.0f);
            }
            break;
        }

        case SYNTH_CMD_PSYCH: {
            int pk = synth_clampi((int)c->a, 0, 2);
            int fl = (c->b > 0) ? 1 : 0;
            v->subtype = (uint8_t)pk;
            v->flag = (uint8_t)fl;
            if (pk == 0) { /* Rout */
                env_init(&v->env0, 0.0f, 0.01f, 0.26f, 4.0f, sr);
                xline_init(&v->xl[0], 280.0f, 155.0f, 0.24f, sr);
            } else if (pk == 1) { /* Pinned */
                env_init(&v->env0, 0.0f, 0.004f, 0.11f, 4.6f, sr);
                xline_init(&v->xl[0], 140.0f, 62.0f, 0.08f, sr);
            } else { /* Vet chime */
                float dur = fl ? 0.36f : 0.14f;
                env_init(&v->env0, 0.0f, 0.003f, dur, 4.4f, sr);
                env_init(&v->env1, 0.025f, 0.010f, dur * 0.8f, 4.4f, sr);
                v->f0 = fl ? 587.0f : 660.0f;
                v->f1 = fl ? 880.0f : 990.0f;
            }
            break;
        }

        case SYNTH_CMD_COLLAPSE: {
            env_init(&v->env0, 0.0f, 0.01f, 1.35f, 3.8f, sr);
            env_init(&v->env1, 0.0f, 0.005f, 0.75f, 4.2f, sr);
            xline_init(&v->xl[0], 92.0f, 24.0f, 0.65f, sr);
            xline_init(&v->xl[1], 520.0f, 75.0f, 1.20f, sr);
            xline_init(&v->xl[2], 1800.0f, 420.0f, 1.10f, sr);
            break;
        }

        case SYNTH_CMD_WEATHER: {
            /* Thunderclap triggered by WEATHER flag=1 */
            v->flag = 1u;
            v->amp = 0.55f;
            v->pan = synth_rand_range(&v->rng, -0.45f, 0.45f);
            pan_gains(v->pan, &v->gain_l, &v->gain_r);
            env_init(&v->env0, 0.0f, 0.08f, 2.80f, 3.8f, sr);
            env_init(&v->env1, 0.0f, 0.005f, 0.22f, 5.2f, sr);
            v->lfo_val = 210.0f;
            v->lfo_target = 210.0f;
            v->lfo_rem = 0;
            break;
        }

        case SYNTH_CMD_RELOAD: {
            static const float k_dur[10]   = { 0.11f, 0.28f, 0.14f, 0.15f, 0.34f, 0.16f, 0.24f, 0.19f, 0.32f, 0.38f };
            static const float k_basef[10] = { 1850.0f, 460.0f, 1380.0f, 2150.0f, 380.0f, 920.0f, 640.0f, 720.0f, 390.0f, 310.0f };
            static const float k_del[10]   = { 0.042f, 0.110f, 0.055f, 0.062f, 0.130f, 0.065f, 0.095f, 0.075f, 0.125f, 0.145f };
            int wk = synth_clampi((int)c->a, 0, 9);
            int emp = (c->b > 0) ? 1 : 0;
            v->subtype = (uint8_t)wk;
            v->flag = (uint8_t)emp;
            float base_f = k_basef[wk] * synth_rand_range(&v->rng, 0.92f, 1.08f);
            v->f0 = base_f * 1.4f;
            env_init(&v->env0, 0.0f, 0.001f, k_dur[wk], 4.6f, sr);
            env_init(&v->env1, 0.0f, 0.005f, k_dur[wk] * 0.65f, 4.6f, sr);
            ringz_init(&v->ring[0], base_f, 0.032f, 0.65f, 0.0f, sr);
            if (!emp) {
                ringz_init(&v->ring[1], base_f * 1.28f, 0.045f, 0.72f, k_del[wk], sr);
            } else {
                ringz_init(&v->ring[2], 2600.0f, 0.015f, 0.85f, 0.0f, sr);
            }
            break;
        }

        case SYNTH_CMD_IMPACT: {
            int ik = synth_clampi((int)c->a, 0, 2);
            int ic = (c->b > 0) ? 1 : 0;
            v->subtype = (uint8_t)ik;
            v->flag = (uint8_t)ic;
            if (ik == 0) { /* Ricochet */
                env_init(&v->env0, 0.0f, 0.001f, 0.16f, 5.0f, sr);
                env_init(&v->env1, 0.0f, 0.001f, 0.045f, 5.0f, sr);
                xline_init(&v->xl[0], synth_rand_range(&v->rng, 1800.0f, 3400.0f),
                           synth_rand_range(&v->rng, 520.0f, 980.0f), 0.14f, sr);
                v->f0 = synth_rand_range(&v->rng, 900.0f, 1800.0f);
            } else if (ik == 1) { /* Debris shatter */
                env_init(&v->env0, 0.0f, 0.002f, 0.22f, 4.6f, sr);
                env_init(&v->env1, 0.0f, 0.001f, 0.065f, 5.0f, sr);
                v->f0 = synth_rand_range(&v->rng, 950.0f, 2100.0f);
                v->f1 = synth_rand_range(&v->rng, 420.0f, 1100.0f);
            } else { /* HE blast + optional ice crack */
                env_init(&v->env0, 0.0f, 0.003f, 0.68f, 4.0f, sr);
                xline_init(&v->xl[0], synth_rand_range(&v->rng, 98.0f, 132.0f), 26.0f, 0.38f, sr);
                xline_init(&v->xl[1], 1900.0f, 150.0f, 0.52f, sr);
                if (ic) {
                    ringz_init(&v->ring[0], synth_rand_range(&v->rng, 1600.0f, 3200.0f), 0.09f, 0.70f, 0.0f, sr);
                }
            }
            break;
        }

        case SYNTH_CMD_ACTION: {
            static const float k_dur[4] = { 0.14f, 0.18f, 0.11f, 0.10f };
            static const float k_frq[4] = { 220.0f, 1450.0f, 1180.0f, 680.0f };
            int ak = synth_clampi((int)c->a, 0, 3);
            v->subtype = (uint8_t)ak;
            env_init(&v->env0, 0.0f, 0.003f, k_dur[ak], 4.6f, sr);
            v->f0 = k_frq[ak] * synth_rand_range(&v->rng, 0.92f, 1.08f);
            if (ak == 0) {
                xline_init(&v->xl[0], 150.0f, 55.0f, 0.08f, sr);
            } else if (ak == 2) {
                ringz_init(&v->ring[0], v->f0, 0.06f, 0.55f, 0.0f, sr);
            }
            break;
        }

        case SYNTH_CMD_AIR: {
            int fac = (c->a != 0) ? 1 : 0;
            int fly = (c->b > 0) ? 1 : 0;
            v->subtype = (uint8_t)fac;
            v->flag = (uint8_t)fly;
            if (!fly) { /* Radio target call chirp */
                env_init(&v->env0, 0.0f, 0.005f, 0.32f, 3.6f, sr);
                env_init(&v->env1, 0.0f, 0.003f, 0.085f, 4.6f, sr);
                v->total_samples = (int)lroundf(0.085f * sr);
            } else { /* Sweeping Doppler jet flyover */
                float dir = (fac == 0) ? 1.0f : -1.0f;
                float dur = 2.35f;
                env_init(&v->env0, 0.0f, 0.45f, dur - 0.45f, 3.0f, sr);
                xline_init(&v->xl[0], 220.0f, 72.0f, dur, sr);
                xline_init(&v->xl[1], 1650.0f, 240.0f, dur, sr);
                v->pan = -0.85f * dir;
                v->pan_step = (1.70f * dir) / (dur * sr);
                pan_gains(v->pan, &v->gain_l, &v->gain_r);
            }
            break;
        }

        default:
            v->active = 0u;
            break;
    }
}

static void synth_voice_step_block(synth_audio_t* s, synth_voice_t* v, int n, float* mix_l, float* mix_r) {
    const float inv_sr = s->inv_sr;

    /* Update dynamic pan for sweeping Doppler flyover */
    if (v->pan_step != 0.0f) {
        pan_gains(v->pan, &v->gain_l, &v->gain_r);
        v->pan = synth_clampf(v->pan + v->pan_step * (float)n, -1.0f, 1.0f);
    }

    /* Precompute per-block SVF coefficients */
    svf_coeff_t c0 = { 0 }, c1 = { 0 };
    switch ((synth_cmd_kind_t)v->kind) {
        case SYNTH_CMD_STEP:
            if (v->flag) {
                c0 = svf_make(v->f0, 0.50f, inv_sr);
                c1 = svf_make(130.0f, 1.41421356f, inv_sr);
            } else {
                c0 = svf_make(v->f0, 0.48f, inv_sr);
            }
            break;
        case SYNTH_CMD_FIRE:
            switch (v->subtype) {
                case 0: c0 = svf_make(v->f0, 1.41421356f, inv_sr); c1 = svf_make(v->f1, 0.70f, inv_sr); break;
                case 1: c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr); break;
                case 2: c0 = svf_make(v->f0, 0.55f, inv_sr); break;
                case 3: c0 = svf_make(v->f0, 1.41421356f, inv_sr); c1 = svf_make(v->f1, 0.50f, inv_sr); break;
                case 4: c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr); break;
                case 5: c0 = svf_make(v->f0, 0.45f, inv_sr); break;
                case 6: c0 = svf_make(v->xl[1].val, 0.38f, inv_sr); break;
                case 7: c0 = svf_make(v->xl[1].val, 0.50f, inv_sr); break;
                case 8: c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr); break;
                default: c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr); break;
            }
            break;
        case SYNTH_CMD_HIT:
            if (v->subtype == 0) c0 = svf_make(v->xl[1].val, 0.35f, inv_sr);
            else if (v->subtype == 1) c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr);
            else c0 = svf_make(v->f0, 0.42f, inv_sr);
            break;
        case SYNTH_CMD_PSYCH:
            if (v->subtype == 0) c0 = svf_make(750.0f, 1.41421356f, inv_sr);
            else if (v->subtype == 1) c0 = svf_make(420.0f, 1.41421356f, inv_sr);
            break;
        case SYNTH_CMD_COLLAPSE:
            c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr);
            c1 = svf_make(v->xl[2].val, 0.40f, inv_sr);
            break;
        case SYNTH_CMD_WEATHER: /* Thunder */
            if (v->lfo_rem <= 0) {
                int period = (int)lroundf((float)s->sample_rate / 3.5f);
                if (period < 64) period = 64;
                v->lfo_target = 95.0f + synth_rand01(&v->rng) * 285.0f;
                v->lfo_step = (v->lfo_target - v->lfo_val) / (float)period;
                v->lfo_rem = period;
            }
            v->lfo_val += v->lfo_step * (float)n;
            v->lfo_rem -= n;
            c0 = svf_make(650.0f, 1.41421356f, inv_sr);
            c1 = svf_make(v->lfo_val, 1.41421356f, inv_sr);
            break;
        case SYNTH_CMD_RELOAD:
            c0 = svf_make(v->f0, 0.25f, inv_sr);
            break;
        case SYNTH_CMD_IMPACT:
            if (v->subtype == 0) c0 = svf_make(v->f0, 0.50f, inv_sr);
            else if (v->subtype == 1) { c0 = svf_make(v->f0, 0.35f, inv_sr); c1 = svf_make(v->f1, 0.50f, inv_sr); }
            else { c0 = svf_make(v->xl[1].val, 1.41421356f, inv_sr); c1 = svf_make(1200.0f, 1.41421356f, inv_sr); }
            break;
        case SYNTH_CMD_ACTION:
            if (v->subtype == 0) c0 = svf_make(320.0f, 1.41421356f, inv_sr);
            else if (v->subtype == 1) c0 = svf_make(1600.0f, 0.35f, inv_sr);
            else if (v->subtype == 2) c0 = svf_make(1900.0f, 0.30f, inv_sr);
            else c0 = svf_make(v->f0, 0.45f, inv_sr);
            break;
        case SYNTH_CMD_AIR:
            if (!v->flag) {
                c0 = svf_make(1800.0f, 0.40f, inv_sr);
            } else {
                c0 = svf_make(v->xl[1].val, 0.42f, inv_sr);
                c1 = svf_make(520.0f, 1.41421356f, inv_sr);
            }
            break;
        default:
            break;
    }

    const float gl = v->gain_l;
    const float gr = v->gain_r;
    const float amp = v->amp;

    for (int i = 0; i < n; i++) {
        float e0 = env_tick(&v->env0);
        float sig = 0.0f;

        switch ((synth_cmd_kind_t)v->kind) {
            case SYNTH_CMD_STEP: {
                if (v->flag) { /* Tread */
                    float clank = ringz_tick(&v->ring[0], 0.0f);
                    float nb = synth_brown(&v->rng, &v->brown) + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.4f;
                    float crunch = 0.0f, rumble = 0.0f;
                    svf_tick(&v->svf0, &c0, nb, NULL, &crunch, NULL);
                    float saw = synth_saw_step(&v->phase0, v->f1, inv_sr);
                    svf_tick(&v->svf1, &c1, saw, &rumble, NULL, NULL);
                    sig = (clank + crunch + rumble * 0.35f) * e0 * amp * 0.32f;
                } else { /* Footstep */
                    float e1 = env_tick(&v->env1);
                    float nsrc = synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.85f + synth_white(&v->rng) * 0.25f;
                    float grit = 0.0f;
                    svf_tick(&v->svf0, &c0, nsrc, NULL, &grit, NULL);
                    float thud = synth_sin_step(&v->phase0, v->f1, inv_sr) * e1;
                    sig = (grit * 1.25f + thud * 0.40f) * e0 * amp * 0.28f;
                }
                break;
            }

            case SYNTH_CMD_FIRE: {
                switch (v->subtype) {
                    case 0: { /* Rifle */
                        float e1 = env_tick(&v->env1);
                        float crack = 0.0f, tail = 0.0f;
                        svf_tick(&v->svf0, &c0, synth_white(&v->rng), NULL, NULL, &crack);
                        svf_tick(&v->svf1, &c1, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.85f, NULL, &tail, NULL);
                        float punch = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e1 * 0.55f;
                        sig = tanhf(crack * e1 + punch + tail * e0 * 0.65f) * amp * 0.38f;
                        break;
                    }
                    case 1: { /* Tank Cannon */
                        float e1 = env_tick(&v->env1);
                        float sub = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e0 * 1.1f;
                        float nb = synth_white(&v->rng) + synth_brown(&v->rng, &v->brown) * 0.9f;
                        float blast = 0.0f;
                        svf_tick(&v->svf0, &c0, nb, &blast, NULL, NULL);
                        float ring = ringz_tick(&v->ring[0], 0.0f);
                        sig = tanhf(sub + blast * e1 + ring) * amp * 0.62f;
                        break;
                    }
                    case 2: { /* Heavy MG */
                        float snap = 0.0f;
                        svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 1.2f, NULL, &snap, NULL);
                        float bolt = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.7f;
                        sig = tanhf((snap + bolt) * e0) * amp * 0.36f;
                        break;
                    }
                    case 3: { /* Sniper */
                        float e1 = env_tick(&v->env1);
                        float whip = 0.0f, echo = 0.0f;
                        svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 1.3f, NULL, NULL, &whip);
                        svf_tick(&v->svf1, &c1, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.85f, NULL, &echo, NULL);
                        float core = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e1 * 0.7f;
                        sig = tanhf(whip * e1 + core + echo * e0 * 0.55f) * amp * 0.44f;
                        break;
                    }
                    case 4: { /* Artillery */
                        float e1 = env_tick(&v->env1);
                        float sub = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e0 * 1.3f;
                        float nb = synth_brown(&v->rng, &v->brown) * 1.4f + synth_white(&v->rng) * 0.7f;
                        float blast = 0.0f;
                        svf_tick(&v->svf0, &c0, nb, &blast, NULL, NULL);
                        float whistle = synth_sin_step(&v->phase1, xline_tick(&v->xl[2]), inv_sr) * e1 * 0.11f;
                        sig = tanhf(sub + blast * e0 + whistle) * amp * 0.68f;
                        break;
                    }
                    case 5: { /* Grenadier */
                        float e1 = env_tick(&v->env1);
                        float pop = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e0 * 1.1f;
                        float puff = 0.0f;
                        svf_tick(&v->svf0, &c0, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.9f, NULL, &puff, NULL);
                        sig = tanhf(pop + puff * e1) * amp * 0.44f;
                        break;
                    }
                    case 6: { /* Bazooka */
                        float e1 = env_tick(&v->env1);
                        float nw = synth_white(&v->rng) * 1.2f + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.7f;
                        float whoosh = 0.0f;
                        svf_tick(&v->svf0, &c0, nw, NULL, &whoosh, NULL);
                        float thump = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e1 * 0.9f;
                        sig = tanhf(whoosh * e0 + thump) * amp * 0.52f;
                        break;
                    }
                    case 7: { /* Light Cannon */
                        float bark = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.95f;
                        float crack = 0.0f;
                        svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 1.2f, NULL, &crack, NULL);
                        sig = tanhf((bark + crack) * e0) * amp * 0.50f;
                        break;
                    }
                    case 8: { /* Heavy Tank Cannon */
                        float sub = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e0 * 1.4f;
                        float nb = synth_white(&v->rng) * 1.1f + synth_brown(&v->rng, &v->brown) * 1.2f;
                        float blast = 0.0f;
                        svf_tick(&v->svf0, &c0, nb, &blast, NULL, NULL);
                        float ring = ringz_tick(&v->ring[0], 0.0f) * e0;
                        sig = tanhf(sub + blast * e0 + ring) * amp * 0.70f;
                        break;
                    }
                    default: { /* Heavy Artillery */
                        float e1 = env_tick(&v->env1);
                        float sub = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e0 * 1.5f;
                        float nb = synth_brown(&v->rng, &v->brown) * 1.5f + synth_white(&v->rng) * 0.8f;
                        float blast = 0.0f;
                        svf_tick(&v->svf0, &c0, nb, &blast, NULL, NULL);
                        float whistle = synth_sin_step(&v->phase1, xline_tick(&v->xl[2]), inv_sr) * e1 * 0.12f;
                        sig = tanhf(sub + blast * e0 + whistle) * amp * 0.74f;
                        break;
                    }
                }
                break;
            }

            case SYNTH_CMD_HIT: {
                if (v->subtype == 0) { /* Gore */
                    float thud = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.7f;
                    float wet = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2), NULL, &wet, NULL);
                    float kill_boost = (v->flag > 0) ? 1.3f : 0.75f;
                    sig = (thud + wet * kill_boost) * e0 * amp * 0.34f;
                } else if (v->subtype == 1) { /* Armor / Wreck / Bounce */
                    float clang = (ringz_tick(&v->ring[0], 0.0f) + ringz_tick(&v->ring[1], 0.0f) + ringz_tick(&v->ring[2], 0.0f)) * 0.65f;
                    float ping = (v->flag == 2) ? (synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.45f) : 0.0f;
                    float nb = synth_brown(&v->rng, &v->brown) * 1.2f + synth_white(&v->rng) * 0.6f;
                    float boom = 0.0f;
                    svf_tick(&v->svf0, &c0, nb, &boom, NULL, NULL);
                    boom *= (v->flag == 1) ? 1.30f : 0.38f;
                    float sub = (v->flag == 1) ? (synth_sin_step(&v->phase1, xline_tick(&v->xl[2]), inv_sr) * 0.85f) : 0.0f;
                    sig = tanhf(clang + ping + boom + sub) * e0 * amp * 0.52f;
                } else { /* Masonry */
                    float thud = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.65f;
                    float ns = synth_dust2(&v->rng, 65.0f, inv_sr) * 1.6f + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.85f;
                    float brick = 0.0f;
                    svf_tick(&v->svf0, &c0, ns, NULL, &brick, NULL);
                    sig = tanhf(thud + brick * 1.15f) * e0 * amp * 0.36f;
                }
                break;
            }

            case SYNTH_CMD_PSYCH: {
                if (v->subtype == 0) { /* Rout */
                    float pw = synth_pulse_step(&v->phase0, xline_tick(&v->xl[0]), 0.35f, inv_sr);
                    float lp = 0.0f;
                    svf_tick(&v->svf0, &c0, pw, &lp, NULL, NULL);
                    sig = lp * e0 * amp * 0.22f;
                } else if (v->subtype == 1) { /* Pinned */
                    float thud = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2), &thud, NULL, NULL);
                    float body = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.65f;
                    sig = (thud + body) * e0 * amp * 0.28f;
                } else { /* Vet chime */
                    float e1 = env_tick(&v->env1);
                    float t1 = synth_sin_step(&v->phase0, v->f0, inv_sr) * 0.55f;
                    float t2 = synth_sin_step(&v->phase1, v->f1, inv_sr) * e1 * 0.50f;
                    sig = (t1 + t2) * e0 * amp * 0.22f;
                }
                break;
            }

            case SYNTH_CMD_COLLAPSE: {
                float e1 = env_tick(&v->env1);
                float rumble = 0.0f, rubble = 0.0f;
                svf_tick(&v->svf0, &c0, synth_brown(&v->rng, &v->brown) * 1.5f, &rumble, NULL, NULL);
                float ns = synth_dust2(&v->rng, 48.0f, inv_sr) * 1.8f + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.50f;
                svf_tick(&v->svf1, &c1, ns, NULL, &rubble, NULL);
                float sub = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * e1 * 0.90f;
                sig = tanhf(rumble * e0 + rubble * e0 + sub) * amp * 0.62f;
                break;
            }

            case SYNTH_CMD_WEATHER: { /* Thunder */
                float e1 = env_tick(&v->env1);
                float crack = 0.0f, roll = 0.0f;
                svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 0.75f, NULL, NULL, &crack);
                float nb = synth_brown(&v->rng, &v->brown) * 1.3f + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.45f;
                svf_tick(&v->svf1, &c1, nb, &roll, NULL, NULL);
                sig = tanhf(crack * e1 + roll * e0) * amp;
                break;
            }

            case SYNTH_CMD_RELOAD: {
                float e1 = env_tick(&v->env1);
                float cl = ringz_tick(&v->ring[0], 0.0f);
                if (!v->flag) cl += ringz_tick(&v->ring[1], 0.0f);
                else cl += ringz_tick(&v->ring[2], 0.0f);
                float slide = 0.0f;
                svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 0.65f, NULL, &slide, NULL);
                sig = tanhf(cl + slide * e1) * e0 * amp * 0.34f;
                break;
            }

            case SYNTH_CMD_IMPACT: {
                if (v->subtype == 0) { /* Ricochet */
                    float e1 = env_tick(&v->env1);
                    float whiz = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.42f;
                    float dirt = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 0.9f, NULL, &dirt, NULL);
                    sig = tanhf(whiz + dirt * e1) * e0 * amp * 0.30f;
                } else if (v->subtype == 1) { /* Debris shatter */
                    float e1 = env_tick(&v->env1);
                    float snap = 0.0f, crunch = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 1.2f, NULL, &snap, NULL);
                    float ns = synth_dust2(&v->rng, 55.0f, inv_sr) * 1.6f + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.75f;
                    svf_tick(&v->svf1, &c1, ns, NULL, &crunch, NULL);
                    sig = tanhf(snap * e1 + crunch * e0) * e0 * amp * 0.36f;
                } else { /* HE blast + optional ice crack */
                    float sub = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 1.15f;
                    float nb = synth_brown(&v->rng, &v->brown) * 1.3f + synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.75f;
                    float dirt = 0.0f;
                    svf_tick(&v->svf0, &c0, nb, &dirt, NULL, NULL);
                    float ice = 0.0f;
                    if (v->flag) {
                        float ri = ringz_tick(&v->ring[0], synth_dust(&v->rng, 28.0f, inv_sr) * 1.5f);
                        svf_tick(&v->svf1, &c1, ri, NULL, NULL, &ice);
                        ice *= 0.70f;
                    }
                    sig = tanhf((sub + dirt + ice) * e0) * amp * 0.56f;
                }
                break;
            }

            case SYNTH_CMD_ACTION: {
                if (v->subtype == 0) {
                    float d = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_brown(&v->rng, &v->brown), &d, NULL, NULL);
                    float th = synth_sin_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr) * 0.7f;
                    sig = tanhf(d + th) * e0 * amp * 0.28f;
                } else if (v->subtype == 1) {
                    float b = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.75f, NULL, &b, NULL);
                    float t = synth_sin_step(&v->phase0, 520.0f, inv_sr) * 0.26f;
                    sig = tanhf(b + t) * e0 * amp * 0.28f;
                } else if (v->subtype == 2) {
                    float cl = ringz_tick(&v->ring[0], 0.0f);
                    float b = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_white(&v->rng) * 0.45f, NULL, &b, NULL);
                    sig = tanhf(cl + b) * e0 * amp * 0.28f;
                } else {
                    float b = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 1.15f, NULL, &b, NULL);
                    sig = tanhf(b) * e0 * amp * 0.28f;
                }
                break;
            }

            case SYNTH_CMD_AIR: {
                if (!v->flag) { /* Radio target call chirp */
                    float e1 = env_tick(&v->env1);
                    float t1 = synth_sin_step(&v->phase0, 1180.0f, inv_sr) * e1;
                    float t2_env = 0.0f;
                    if (v->age_samples >= v->total_samples) {
                        int dt_s = v->age_samples - v->total_samples;
                        float sec = (float)dt_s * inv_sr;
                        if (sec < 0.14f) t2_env = expf(-4.6f * sec / 0.14f);
                    }
                    float t2 = synth_sin_step(&v->phase1, 1480.0f, inv_sr) * t2_env;
                    float st = 0.0f;
                    svf_tick(&v->svf0, &c0, synth_pink(&v->rng, &v->pink_b0, &v->pink_b1, &v->pink_b2) * 0.55f, NULL, &st, NULL);
                    sig = tanhf((t1 + t2 + st) * 0.55f) * e0 * amp * 0.58f;
                } else { /* Sweeping Doppler jet flyover */
                    float nw = synth_white(&v->rng) * 1.1f + synth_brown(&v->rng, &v->brown) * 1.0f;
                    float jet = 0.0f, turb = 0.0f;
                    svf_tick(&v->svf0, &c0, nw, NULL, &jet, NULL);
                    float saw = synth_saw_step(&v->phase0, xline_tick(&v->xl[0]), inv_sr);
                    svf_tick(&v->svf1, &c1, saw, &turb, NULL, NULL);
                    sig = tanhf(jet + turb * 0.45f) * e0 * amp * 0.58f;
                }
                break;
            }

            default:
                break;
        }

        mix_l[i] += sig * gl;
        mix_r[i] += sig * gr;
        v->age_samples++;
    }

    /* Advance block-rate filter cutoff XLines */
    if (v->kind == SYNTH_CMD_FIRE && (v->subtype == 1 || v->subtype == 4 || v->subtype == 6 ||
                                      v->subtype == 7 || v->subtype == 8 || v->subtype == 9)) {
        xline_advance(&v->xl[1], n);
    } else if (v->kind == SYNTH_CMD_HIT && (v->subtype == 0 || v->subtype == 1)) {
        xline_advance(&v->xl[1], n);
    } else if (v->kind == SYNTH_CMD_COLLAPSE) {
        xline_advance(&v->xl[1], n);
        xline_advance(&v->xl[2], n);
    } else if (v->kind == SYNTH_CMD_IMPACT && v->subtype == 2) {
        xline_advance(&v->xl[1], n);
    } else if (v->kind == SYNTH_CMD_AIR && v->flag) {
        xline_advance(&v->xl[1], n);
    }

    if (env_done(&v->env0)) {
        v->active = 0u;
    }
}

static void synth_handle_cmd(synth_audio_t* s, const synth_cmd_t* raw, bool allow_triggers) {
    synth_cmd_t c = *raw;
    c.pan = isfinite(c.pan) ? synth_clampf(c.pan, -1.0f, 1.0f) : 0.0f;
    c.amp = isfinite(c.amp) ? synth_clampf(c.amp, 0.0f, 2.0f) : 0.0f;

    switch ((synth_cmd_kind_t)c.kind) {
        case SYNTH_CMD_WEATHER: {
            int wk = synth_clampi((int)c.a, 0, 3);
            s->weather.target_amp = synth_clampf(c.amp, 0.0f, 1.0f);
            s->weather.target_rain = (wk == 1 || wk == 3) ? 1.0f : 0.0f;
            s->weather.target_storm = (wk == 3) ? 1.0f : 0.0f;
            if (allow_triggers && c.b > 0) {
                synth_trigger_voice(s, &c);
            }
            break;
        }
        case SYNTH_CMD_STEP:
        case SYNTH_CMD_FIRE:
        case SYNTH_CMD_HIT:
        case SYNTH_CMD_PSYCH:
        case SYNTH_CMD_COLLAPSE:
        case SYNTH_CMD_RELOAD:
        case SYNTH_CMD_IMPACT:
        case SYNTH_CMD_ACTION:
        case SYNTH_CMD_AIR:
            if (allow_triggers && c.amp > 1e-4f) {
                synth_trigger_voice(s, &c);
            }
            break;
        default:
            break;
    }
}

static void synth_drain_commands(synth_audio_t* s, bool allow_triggers) {
    uint32_t r = atomic_load_explicit(&s->q_read, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&s->q_write, memory_order_acquire);
    while (r != w) {
        synth_cmd_t cmd = s->queue[r & (SYNTH_CMD_QUEUE_CAP - 1u)];
        synth_handle_cmd(s, &cmd, allow_triggers);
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

    bool enabled = (atomic_load_explicit(&s->target_enabled, memory_order_acquire) != 0);
    synth_drain_commands(s, enabled);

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

        for (int vi = 0; vi < SYNTH_MAX_VOICES; vi++) {
            if (s->voices[vi].active) {
                synth_voice_step_block(s, &s->voices[vi], n, mix_l, mix_r);
            }
        }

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

    int active_n = 0;
    for (int vi = 0; vi < SYNTH_MAX_VOICES; vi++) {
        if (s->voices[vi].active) active_n++;
    }
    atomic_store_explicit(&s->active_voice_count, active_n, memory_order_release);

    if (!enabled && s->enable_gain <= 0.0f && !s->was_silenced) {
        synth_clear_active_state(s);
        s->was_silenced = true;
    }
}
