#ifndef ISO_OSC_AUDIO_H
#define ISO_OSC_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "synth_audio.h"
#include "units.h"

#define ISO_OSC_DEFAULT_PORT 57120u

typedef enum {
    AUDIO_MODE_MUTE    = 0,
    AUDIO_MODE_BUILTIN = 1,
    AUDIO_MODE_OSC     = 2
} audio_mode_t;

typedef struct {
    int sock_fd;
    int sc_pid;
#ifdef _WIN32
    uintptr_t win_sock;
    void* win_sc_proc;
#endif
    bool enabled;
    audio_mode_t mode;
    synth_audio_t* synth;
    uint16_t port;
    uint32_t addr_be;
    double last_step_t;
    double last_tread_t;
    double last_fire_t[10];
    double last_gore_t;
    double last_wreck_t;
    double last_bldg_hit_t;
    double last_rout_t;
    double last_pinned_t;
    double last_vet_t;
    double last_collapse_t;
    double last_reload_t;
    double last_impact_t;
    double last_blast_t;
    double last_action_t;
    double last_air_t;
    int last_weather_sent_kind;
    float last_weather_sent_int;
    float last_amp_sent;
    uint64_t packets_sent;
    uint64_t synth_events_sent;
} osc_audio_t;

float osc_audio_scale_amp(float base_amp, uint8_t intensity);

size_t osc_encode_iff(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, float c);
size_t osc_encode_ifi(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, int32_t c);
size_t osc_encode_iffi(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, float c, int32_t d);

void osc_audio_init(osc_audio_t* a, const char* host, uint16_t port, bool enabled);
void osc_audio_attach_synth(osc_audio_t* a, synth_audio_t* synth);
audio_mode_t osc_audio_set_mode(osc_audio_t* a, audio_mode_t mode);
audio_mode_t osc_audio_cycle_mode(audio_mode_t cur);
audio_mode_t osc_audio_resolve_transition(
    audio_mode_t target, bool from_user_toggle, bool builtin_ok, bool osc_ok);
bool osc_audio_set_enabled(osc_audio_t* a, bool enabled);
bool osc_audio_launch_sc(osc_audio_t* a, const char* script_path);
void osc_audio_send_weather(osc_audio_t* a, int weather_kind, float intensity, int thunder_flag);
void osc_audio_shutdown(osc_audio_t* a);
void osc_audio_emit_events_for(
    osc_audio_t* a, unit_world_t* w,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    double now_sec, uint8_t local_faction);
void osc_audio_emit_events(
    osc_audio_t* a, unit_world_t* w,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    double now_sec);

#endif
