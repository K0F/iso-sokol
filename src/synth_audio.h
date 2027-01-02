#ifndef ISO_SYNTH_AUDIO_H
#define ISO_SYNTH_AUDIO_H

#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SYNTH_CMD_QUEUE_CAP 256u
#define SYNTH_MAX_VOICES    48
#define SYNTH_MIN_SR        22050
#define SYNTH_MAX_SR        96000
#define SYNTH_COMB_MAX      3648
#define SYNTH_AP_MAX        1280

typedef enum {
    SYNTH_CMD_NONE = 0,
    SYNTH_CMD_STEP,       /* a=terrain (0..9), b=is_vehicle (0/1) */
    SYNTH_CMD_FIRE,       /* a=weapon_kind (0..9) */
    SYNTH_CMD_HIT,        /* a=kind (0=gore,1=armor,2=bldg), b=flag (0=hit/pen,1=kill,2=bounce) */
    SYNTH_CMD_PSYCH,      /* a=kind (0=rout,1=pinned,2=vet), b=flag (rankUp) */
    SYNTH_CMD_COLLAPSE,   /* a=bldg_kind */
    SYNTH_CMD_WEATHER,    /* a=weather_kind (0..3), amp=intensity (0..1), b=thunder (0/1) */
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

typedef struct {
    float ic1eq;
    float ic2eq;
} synth_svf_t;

typedef struct {
    float y1;
    float y2;
    float a1;
    float a2;
    float gain;
    int   delay_rem;
    bool  armed;
} synth_ringz_t;

typedef struct {
    float val;
    float mul;
    float target;
    int   rem;
} synth_xline_t;

typedef struct {
    float val;
    float att_step;
    float dec_mul;
    int   delay_rem;
    int   att_rem;
    int   rel_rem;
} synth_env_t;

typedef struct {
    uint8_t active;
    uint8_t kind;
    uint8_t subtype;
    uint8_t flag;
    uint8_t priority;
    uint32_t rng;
    float pink_b0, pink_b1, pink_b2;
    float brown;
    float phase0, phase1;
    float amp;
    float pan, pan_step;
    float gain_l, gain_r;
    float f0, f1, q0, q1;
    float lfo_val, lfo_target, lfo_step;
    int   lfo_rem;
    int   age_samples;
    int   total_samples;
    uint32_t birth_seq;
    synth_svf_t   svf0, svf1;
    synth_ringz_t ring[3];
    synth_xline_t xl[3];
    synth_env_t   env0, env1;
} synth_voice_t;

typedef struct {
    uint32_t rng[2];
    float pink_b0[2], pink_b1[2], pink_b2[2];
    float brown[2];
    synth_svf_t wind_bpf[2];
    synth_svf_t drone_lpf[2];
    synth_svf_t rain_lpf[2];
    synth_svf_t rain_hpf[2];
    float target_amp;
    float target_rain;
    float target_storm;
    float cur_amp;
    float cur_rain;
    float cur_storm;
    float lfo_val;
    float lfo_target;
    float lfo_step;
    int   lfo_rem;
    uint32_t lfo_rng;
} synth_weather_t;

typedef struct {
    float comb_buf[2][4][SYNTH_COMB_MAX];
    float comb_store[2][4];
    int   comb_idx[2][4];
    int   comb_len[2][4];
    float ap_buf[2][2][SYNTH_AP_MAX];
    int   ap_idx[2][2];
    int   ap_len[2][2];
} synth_reverb_t;

typedef struct synth_audio {
    _Atomic uint32_t q_write;
    _Atomic uint32_t q_read;
    _Atomic uint32_t dropped_cmds;
    _Atomic int      target_enabled;
    _Atomic int      req_sample_rate;
    _Atomic int      active_voice_count;

    synth_cmd_t     queue[SYNTH_CMD_QUEUE_CAP];
    int             sample_rate;
    float           inv_sr;
    float           enable_gain;
    bool            was_silenced;
    uint32_t        voice_seed;
    uint32_t        voice_seq;

    synth_voice_t   voices[SYNTH_MAX_VOICES];
    synth_weather_t weather;
    synth_reverb_t  reverb;
} synth_audio_t;

void     synth_audio_init(synth_audio_t* s, int sample_rate);
void     synth_audio_set_enabled(synth_audio_t* s, bool enabled);
void     synth_audio_set_sample_rate(synth_audio_t* s, int sample_rate);
bool     synth_audio_push(synth_audio_t* s, const synth_cmd_t* cmd);
void     synth_audio_render(synth_audio_t* s, float* out, int num_frames, int num_channels);
int      synth_audio_active_voices(const synth_audio_t* s);
uint32_t synth_audio_dropped_cmds(const synth_audio_t* s);

#endif
