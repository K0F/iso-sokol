#ifndef ISO_OSC_AUDIO_H
#define ISO_OSC_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "units.h"

#define ISO_OSC_DEFAULT_PORT 57120u

typedef struct {
    int sock_fd;
    bool enabled;
    uint16_t port;
    uint32_t addr_be;
    double last_step_t;
    double last_tread_t;
    double last_rifle_t;
    double last_cannon_t;
    double last_gore_t;
    double last_wreck_t;
    double last_psych_t;
    uint64_t packets_sent;
} osc_audio_t;

size_t osc_encode_iff(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, float c);
size_t osc_encode_iffi(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, float c, int32_t d);

void osc_audio_init(osc_audio_t* a, const char* host, uint16_t port, bool enabled);
bool osc_audio_set_enabled(osc_audio_t* a, bool enabled);
void osc_audio_shutdown(osc_audio_t* a);
void osc_audio_emit_events(
    osc_audio_t* a, unit_world_t* w,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    double now_sec);

#endif
