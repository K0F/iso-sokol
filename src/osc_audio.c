#define _POSIX_C_SOURCE 200809L
#include "osc_audio.h"
#include "iso.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <math.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static size_t osc_put_str(uint8_t* buf, size_t pos, size_t cap, const char* s) {
    size_t len = strlen(s) + 1u;
    size_t pad = (4u - (len & 3u)) & 3u;
    if (pos + len + pad > cap) return 0u;
    memcpy(buf + pos, s, len);
    if (pad > 0u) memset(buf + pos + len, 0, pad);
    return pos + len + pad;
}

static size_t osc_put_i32(uint8_t* buf, size_t pos, size_t cap, int32_t v) {
    if (pos + 4u > cap) return 0u;
    uint32_t u = (uint32_t)v;
    buf[pos + 0] = (uint8_t)((u >> 24) & 0xFFu);
    buf[pos + 1] = (uint8_t)((u >> 16) & 0xFFu);
    buf[pos + 2] = (uint8_t)((u >>  8) & 0xFFu);
    buf[pos + 3] = (uint8_t)( u        & 0xFFu);
    return pos + 4u;
}

static size_t osc_put_f32(uint8_t* buf, size_t pos, size_t cap, float v) {
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    return osc_put_i32(buf, pos, cap, (int32_t)u);
}

size_t osc_encode_iff(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, float c) {
    size_t pos = osc_put_str(buf, 0u, cap, addr);
    if (!pos) return 0u;
    pos = osc_put_str(buf, pos, cap, ",iff");
    if (!pos) return 0u;
    pos = osc_put_i32(buf, pos, cap, a);
    if (!pos) return 0u;
    pos = osc_put_f32(buf, pos, cap, b);
    if (!pos) return 0u;
    pos = osc_put_f32(buf, pos, cap, c);
    return pos;
}

size_t osc_encode_iffi(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, float c, int32_t d) {
    size_t pos = osc_put_str(buf, 0u, cap, addr);
    if (!pos) return 0u;
    pos = osc_put_str(buf, pos, cap, ",iffi");
    if (!pos) return 0u;
    pos = osc_put_i32(buf, pos, cap, a);
    if (!pos) return 0u;
    pos = osc_put_f32(buf, pos, cap, b);
    if (!pos) return 0u;
    pos = osc_put_f32(buf, pos, cap, c);
    if (!pos) return 0u;
    pos = osc_put_i32(buf, pos, cap, d);
    return pos;
}

static bool osc_open_socket(osc_audio_t* a) {
    if (a->sock_fd >= 0) return true;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    a->sock_fd = fd;
    return true;
}

void osc_audio_init(osc_audio_t* a, const char* host, uint16_t port, bool enabled) {
    memset(a, 0, sizeof(*a));
    a->sock_fd = -1;
    a->port = port ? port : (uint16_t)ISO_OSC_DEFAULT_PORT;
    a->enabled = false;
    a->last_step_t = -10.0;
    a->last_tread_t = -10.0;
    a->last_rifle_t = -10.0;
    a->last_cannon_t = -10.0;
    a->last_gore_t = -10.0;
    a->last_wreck_t = -10.0;
    a->last_psych_t = -10.0;

    struct in_addr ia;
    if (!host || inet_pton(AF_INET, host, &ia) != 1) {
        ia.s_addr = htonl(INADDR_LOOPBACK);
    }
    a->addr_be = ia.s_addr;

    if (enabled) {
        a->enabled = osc_open_socket(a);
    }
}

bool osc_audio_set_enabled(osc_audio_t* a, bool enabled) {
    if (!a) return false;
    if (!enabled) {
        a->enabled = false;
        return false;
    }
    if (!osc_open_socket(a)) {
        a->enabled = false;
        return false;
    }
    a->enabled = true;
    return true;
}

void osc_audio_shutdown(osc_audio_t* a) {
    if (a->sock_fd >= 0) {
        close(a->sock_fd);
        a->sock_fd = -1;
    }
}

static void osc_send_packet(osc_audio_t* a, const uint8_t* buf, size_t len) {
    if (len == 0u) return;
    if (a->sock_fd >= 0) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(a->port);
        dst.sin_addr.s_addr = a->addr_be;
        (void)sendto(a->sock_fd, buf, len, 0, (const struct sockaddr*)&dst, sizeof(dst));
    }
    a->packets_sent++;
}

static bool spatialize(
    float wx, float wy,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    float* out_pan, float* out_amp)
{
    iso_vec2_t p = iso_world_to_screen(wx, wy);
    float sx = (p.x - cam_x) * zoom;
    float sy = (p.y - cam_y) * zoom;
    float nx = sx / (vp_w > 1.0f ? vp_w * 0.5f : 640.0f);
    float ny = sy / (vp_h > 1.0f ? vp_h * 0.5f : 360.0f);
    float dist = sqrtf(nx * nx + ny * ny);
    if (dist > 1.35f) return false; // off-screen / out of earshot

    float pan = nx;
    if (pan < -1.0f) pan = -1.0f;
    if (pan >  1.0f) pan =  1.0f;

    float att = 1.0f - (dist / 1.35f);
    float zoom_gain = 0.55f + 0.45f * ((zoom - 1.0f) / 3.0f);
    if (zoom_gain < 0.45f) zoom_gain = 0.45f;
    if (zoom_gain > 1.0f) zoom_gain = 1.0f;

    float amp = att * att * zoom_gain;
    if (amp < 0.04f) return false;

    *out_pan = pan;
    *out_amp = amp;
    return true;
}

void osc_audio_emit_events(
    osc_audio_t* a, unit_world_t* w,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    double now_sec)
{
    if (!a || !w) return;
    if (!a->enabled) {
        units_clear_audio_events(w);
        return;
    }

    uint8_t pkt[128];
    for (int i = 0; i < w->audio_event_count; i++) {
        const audio_event_t* e = &w->audio_events[i];
        float pan = 0.0f, amp = 0.0f;
        if (!spatialize(e->wx, e->wy, cam_x, cam_y, zoom, vp_w, vp_h, &pan, &amp)) continue;

        size_t len = 0u;
        switch ((audio_evt_kind_t)e->kind) {
            case AUDIO_EVT_STEP:
                if (e->flag) {
                    if (now_sec - a->last_tread_t < 0.095) continue;
                    a->last_tread_t = now_sec;
                } else {
                    if (now_sec - a->last_step_t < 0.065) continue;
                    a->last_step_t = now_sec;
                }
                len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/step", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                break;

            case AUDIO_EVT_FIRE:
                if (e->subtype == 1u) {
                    if (now_sec - a->last_cannon_t < 0.080) continue;
                    a->last_cannon_t = now_sec;
                } else {
                    if (now_sec - a->last_rifle_t < 0.032) continue;
                    a->last_rifle_t = now_sec;
                }
                len = osc_encode_iff(pkt, sizeof(pkt), "/iso/fire", (int32_t)e->subtype, pan, amp);
                break;

            case AUDIO_EVT_HIT:
                if (e->subtype != 0u) {
                    if (now_sec - a->last_wreck_t < 0.065) continue;
                    a->last_wreck_t = now_sec;
                } else {
                    if (now_sec - a->last_gore_t < 0.045) continue;
                    a->last_gore_t = now_sec;
                }
                len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/hit", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                break;

            case AUDIO_EVT_PSYCH:
                if (now_sec - a->last_psych_t < 0.45) continue;
                a->last_psych_t = now_sec;
                len = osc_encode_iff(pkt, sizeof(pkt), "/iso/psych", (int32_t)e->subtype, pan, amp);
                break;

            case AUDIO_EVT_COLLAPSE:
            case AUDIO_EVT_WEATHER:
                break;
        }
        if (len > 0u) osc_send_packet(a, pkt, len);
    }

    units_clear_audio_events(w);
}
