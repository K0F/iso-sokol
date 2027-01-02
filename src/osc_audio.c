#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "osc_audio.h"
#include "iso.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#endif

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

size_t osc_encode_ifi(uint8_t* buf, size_t cap, const char* addr, int32_t a, float b, int32_t c) {
    size_t pos = osc_put_str(buf, 0u, cap, addr);
    if (!pos) return 0u;
    pos = osc_put_str(buf, pos, cap, ",ifi");
    if (!pos) return 0u;
    pos = osc_put_i32(buf, pos, cap, a);
    if (!pos) return 0u;
    pos = osc_put_f32(buf, pos, cap, b);
    if (!pos) return 0u;
    pos = osc_put_i32(buf, pos, cap, c);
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

#ifdef _WIN32
static bool osc_wsa_ensure(void) {
    static bool s_inited = false;
    static bool s_ok = false;
    if (!s_inited) {
        WSADATA wsa;
        s_ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
        s_inited = true;
    }
    return s_ok;
}
#endif

static bool osc_open_socket(osc_audio_t* a) {
#ifdef _WIN32
    if (a->sock_fd >= 0 && a->win_sock != (uintptr_t)INVALID_SOCKET) return true;
    if (!osc_wsa_ensure()) return false;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    u_long nb = 1;
    (void)ioctlsocket(s, FIONBIO, &nb);
    a->win_sock = (uintptr_t)s;
    a->sock_fd = 1;
    return true;
#else
    if (a->sock_fd >= 0) return true;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    a->sock_fd = fd;
    return true;
#endif
}

static void osc_send_packet(osc_audio_t* a, const uint8_t* buf, size_t len) {
    if (len == 0u) return;
#ifdef _WIN32
    if (a->sock_fd >= 0 && a->win_sock != (uintptr_t)INVALID_SOCKET) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(a->port);
        dst.sin_addr.s_addr = a->addr_be;
        (void)sendto((SOCKET)a->win_sock, (const char*)buf, (int)len, 0,
                     (const struct sockaddr*)&dst, (int)sizeof(dst));
    }
#else
    if (a->sock_fd >= 0) {
        struct sockaddr_in dst;
        memset(&dst, 0, sizeof(dst));
        dst.sin_family = AF_INET;
        dst.sin_port = htons(a->port);
        dst.sin_addr.s_addr = a->addr_be;
        (void)sendto(a->sock_fd, buf, len, 0, (const struct sockaddr*)&dst, sizeof(dst));
    }
#endif
    a->packets_sent++;
}

static audio_mode_t osc_effective_mode(const osc_audio_t* a) {
    if (!a) return AUDIO_MODE_MUTE;
    if (a->mode == AUDIO_MODE_BUILTIN && a->synth != NULL) return AUDIO_MODE_BUILTIN;
    if (a->mode == AUDIO_MODE_OSC || a->enabled) return AUDIO_MODE_OSC;
    return AUDIO_MODE_MUTE;
}

static void osc_send_udp_silence(osc_audio_t* a) {
    if (!a || a->sock_fd < 0) return;
    uint8_t pkt[128];
    size_t len = osc_encode_ifi(pkt, sizeof(pkt), "/iso/weather", 0, 0.0f, 0);
    if (len > 0u) {
        osc_send_packet(a, pkt, len);
        a->last_weather_sent_kind = 0;
        a->last_weather_sent_int = 0.0f;
    }
}

void osc_audio_attach_synth(osc_audio_t* a, synth_audio_t* synth) {
    if (!a) return;
    a->synth = synth;
}

audio_mode_t osc_audio_cycle_mode(audio_mode_t cur) {
    switch (cur) {
        case AUDIO_MODE_BUILTIN: return AUDIO_MODE_OSC;
        case AUDIO_MODE_OSC:     return AUDIO_MODE_MUTE;
        case AUDIO_MODE_MUTE:
        default:                 return AUDIO_MODE_BUILTIN;
    }
}

audio_mode_t osc_audio_resolve_transition(
    audio_mode_t target, bool from_user_toggle, bool builtin_ok, bool osc_ok)
{
    if (target == AUDIO_MODE_BUILTIN) {
        if (builtin_ok) return AUDIO_MODE_BUILTIN;
        if (from_user_toggle && osc_ok) return AUDIO_MODE_OSC;
        return AUDIO_MODE_MUTE;
    }
    if (target == AUDIO_MODE_OSC) {
        return osc_ok ? AUDIO_MODE_OSC : AUDIO_MODE_MUTE;
    }
    return AUDIO_MODE_MUTE;
}

void osc_audio_init(osc_audio_t* a, const char* host, uint16_t port, bool enabled) {
    memset(a, 0, sizeof(*a));
    a->sock_fd = -1;
    a->sc_pid = -1;
#ifdef _WIN32
    a->win_sock = (uintptr_t)INVALID_SOCKET;
    a->win_sc_proc = NULL;
    (void)osc_wsa_ensure();
#endif
    a->port = port ? port : (uint16_t)ISO_OSC_DEFAULT_PORT;
    a->enabled = false;
    a->mode = AUDIO_MODE_MUTE;
    a->synth = NULL;
    a->last_step_t = -10.0;
    a->last_tread_t = -10.0;
    for (int i = 0; i < 10; i++) a->last_fire_t[i] = -10.0;
    a->last_gore_t = -10.0;
    a->last_wreck_t = -10.0;
    a->last_bldg_hit_t = -10.0;
    a->last_rout_t = -10.0;
    a->last_pinned_t = -10.0;
    a->last_vet_t = -10.0;
    a->last_collapse_t = -10.0;
    a->last_reload_t = -10.0;
    a->last_impact_t = -10.0;
    a->last_blast_t = -10.0;
    a->last_action_t = -10.0;
    a->last_air_t = -10.0;
    a->last_weather_sent_kind = -1;
    a->last_weather_sent_int = -1.0f;
    a->last_amp_sent = 0.0f;

    struct in_addr ia;
    if (!host || inet_pton(AF_INET, host, &ia) != 1) {
        ia.s_addr = htonl(INADDR_LOOPBACK);
    }
    a->addr_be = ia.s_addr;

    if (enabled) {
        a->enabled = osc_open_socket(a);
        a->mode = a->enabled ? AUDIO_MODE_OSC : AUDIO_MODE_MUTE;
    }
}

void osc_audio_send_weather(osc_audio_t* a, int weather_kind, float intensity, int thunder_flag) {
    if (!a) return;
    audio_mode_t eff = osc_effective_mode(a);
    if (eff == AUDIO_MODE_BUILTIN) {
        synth_cmd_t cmd = {
            .kind = SYNTH_CMD_WEATHER,
            .a = (int8_t)weather_kind,
            .b = (int8_t)thunder_flag,
            .pan = 0.0f,
            .amp = intensity
        };
        (void)synth_audio_push(a->synth, &cmd);
        a->synth_events_sent++;
        a->last_weather_sent_kind = weather_kind;
        a->last_weather_sent_int = intensity;
        return;
    }
    if (eff != AUDIO_MODE_OSC && intensity > 0.0f) return;
    uint8_t pkt[128];
    size_t len = osc_encode_ifi(pkt, sizeof(pkt), "/iso/weather", (int32_t)weather_kind, intensity, (int32_t)thunder_flag);
    if (len > 0u) {
        osc_send_packet(a, pkt, len);
        a->last_weather_sent_kind = weather_kind;
        a->last_weather_sent_int = intensity;
    }
}

audio_mode_t osc_audio_set_mode(osc_audio_t* a, audio_mode_t mode) {
    if (!a) return AUDIO_MODE_MUTE;
    if (mode == AUDIO_MODE_BUILTIN) {
        if (a->mode == AUDIO_MODE_OSC && a->sock_fd >= 0) {
            osc_send_udp_silence(a);
        }
        if (!a->synth) {
            a->mode = AUDIO_MODE_MUTE;
            a->enabled = false;
            return AUDIO_MODE_MUTE;
        }
        a->mode = AUDIO_MODE_BUILTIN;
        a->enabled = true;
        a->last_weather_sent_kind = -1;
        return AUDIO_MODE_BUILTIN;
    }
    if (mode == AUDIO_MODE_OSC) {
        if (!osc_open_socket(a)) {
            a->mode = AUDIO_MODE_MUTE;
            a->enabled = false;
            return AUDIO_MODE_MUTE;
        }
        a->mode = AUDIO_MODE_OSC;
        a->enabled = true;
        a->last_weather_sent_kind = -1;
        return AUDIO_MODE_OSC;
    }
    if (a->sock_fd >= 0 && (a->mode == AUDIO_MODE_OSC || a->enabled)) {
        osc_send_udp_silence(a);
    }
    a->mode = AUDIO_MODE_MUTE;
    a->enabled = false;
    return AUDIO_MODE_MUTE;
}

bool osc_audio_set_enabled(osc_audio_t* a, bool enabled) {
    if (!a) return false;
    (void)osc_audio_set_mode(a, enabled ? AUDIO_MODE_OSC : AUDIO_MODE_MUTE);
    return a->enabled;
}

static bool port_already_bound(uint16_t port) {
#ifdef _WIN32
    if (!osc_wsa_ensure()) return false;
    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) return false;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool in_use = (bind(s, (const struct sockaddr*)&addr, (int)sizeof(addr)) == SOCKET_ERROR &&
                   WSAGetLastError() == WSAEADDRINUSE);
    closesocket(s);
    return in_use;
#else
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return false;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool in_use = (bind(fd, (const struct sockaddr*)&addr, sizeof(addr)) != 0 && errno == EADDRINUSE);
    close(fd);
    return in_use;
#endif
}

bool osc_audio_launch_sc(osc_audio_t* a, const char* script_path) {
    if (!a || osc_effective_mode(a) != AUDIO_MODE_OSC) return false;

#ifdef _WIN32
    if (a->win_sc_proc) {
        if (WaitForSingleObject((HANDLE)a->win_sc_proc, 0) == WAIT_TIMEOUT) {
            return true;
        }
        CloseHandle((HANDLE)a->win_sc_proc);
        a->win_sc_proc = NULL;
        a->sc_pid = -1;
    }
    if (port_already_bound(a->port)) return true;

    char resolved[MAX_PATH + 32];
    const char* use_path = NULL;
    if (script_path && GetFileAttributesA(script_path) != INVALID_FILE_ATTRIBUTES) {
        use_path = script_path;
    } else {
        char exe_buf[MAX_PATH];
        DWORD n = GetModuleFileNameA(NULL, exe_buf, (DWORD)sizeof(exe_buf));
        if (n > 0 && n < (DWORD)sizeof(exe_buf)) {
            char* slash = strrchr(exe_buf, '\\');
            char* fslash = strrchr(exe_buf, '/');
            if (fslash && (!slash || fslash > slash)) slash = fslash;
            if (slash) {
                *slash = '\0';
                snprintf(resolved, sizeof(resolved), "%s\\audio\\iso_sokol_audio.scd", exe_buf);
                if (GetFileAttributesA(resolved) != INVALID_FILE_ATTRIBUTES) use_path = resolved;
            }
        }
    }
    if (!use_path) return false;

    char cmd[MAX_PATH + 96];
    if (a->port != ISO_OSC_DEFAULT_PORT) {
        snprintf(cmd, sizeof(cmd), "sclang.exe -u %u \"%s\"", (unsigned)a->port, use_path);
    } else {
        snprintf(cmd, sizeof(cmd), "sclang.exe \"%s\"", use_path);
    }
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = (DWORD)sizeof(si);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return false;
    }
    CloseHandle(pi.hThread);
    a->win_sc_proc = (void*)pi.hProcess;
    a->sc_pid = (int)pi.dwProcessId;
    return true;
#else
    // Already running our own child?
    if (a->sc_pid > 0) {
        int st = 0;
        if (waitpid((pid_t)a->sc_pid, &st, WNOHANG) == 0) {
            return true;
        }
        a->sc_pid = -1;
    }

    // External SuperCollider already bound on this port?
    if (port_already_bound(a->port)) {
        return true;
    }

    char resolved[512];
    const char* use_path = NULL;
    if (script_path && access(script_path, R_OK) == 0) {
        use_path = script_path;
    } else {
        char exe_buf[448];
        ssize_t n = readlink("/proc/self/exe", exe_buf, sizeof(exe_buf) - 1u);
        if (n > 0) {
            exe_buf[n] = '\0';
            char* slash = strrchr(exe_buf, '/');
            if (slash) {
                *slash = '\0';
                snprintf(resolved, sizeof(resolved), "%s/audio/iso_sokol_audio.scd", exe_buf);
                if (access(resolved, R_OK) == 0) use_path = resolved;
            }
        }
    }
    if (!use_path) return false;

    char port_str[16];
    snprintf(port_str, sizeof(port_str), "%u", (unsigned)a->port);

    const char* rt_dir = getenv("XDG_RUNTIME_DIR");
    if (!rt_dir || rt_dir[0] == '\0' || access(rt_dir, W_OK) != 0) {
        rt_dir = "/tmp";
    }
    char cfg_dir[256];
    char log_path[256];
    unsigned uid = (unsigned)getuid();
    int ppid = (int)getpid();
    snprintf(cfg_dir, sizeof(cfg_dir), "%s/iso_sokol_sc_cfg_%u_%d", rt_dir, uid, ppid);
    snprintf(log_path, sizeof(log_path), "%s/iso_sokol_sc_%u_%d.log", rt_dir, uid, ppid);
    (void)mkdir(cfg_dir, 0700);

    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        (void)setpgid(0, 0);
        setenv("XDG_CONFIG_HOME", cfg_dir, 1);
        setenv("SC_JACK_DEFAULT_OUTPUTS", "system", 1);
        setenv("SC_JACK_DEFAULT_INPUTS", "", 1);
        setenv("PIPEWIRE_LATENCY", "1024/48000", 1);
        setenv("QT_QPA_PLATFORM", "offscreen", 1);

        int devnull = open("/dev/null", O_RDONLY);
        if (devnull >= 0) { dup2(devnull, STDIN_FILENO); close(devnull); }
        int logfd = open(log_path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (logfd >= 0) {
            dup2(logfd, STDOUT_FILENO);
            dup2(logfd, STDERR_FILENO);
            close(logfd);
        }

        if (a->port != ISO_OSC_DEFAULT_PORT) {
            char* argv_pw[] = { "pw-jack", "sclang", "-u", port_str, (char*)use_path, NULL };
            execvp("pw-jack", argv_pw);
            execvp("sclang", argv_pw + 1);
        } else {
            char* argv_pw[] = { "pw-jack", "sclang", (char*)use_path, NULL };
            execvp("pw-jack", argv_pw);
            execvp("sclang", argv_pw + 1);
        }
        _exit(127);
    }

    (void)setpgid(pid, pid);
    a->sc_pid = (int)pid;
    return true;
#endif
}

void osc_audio_shutdown(osc_audio_t* a) {
    if (!a) return;
#ifdef _WIN32
    if (a->sock_fd >= 0 && a->win_sock != (uintptr_t)INVALID_SOCKET) {
        osc_send_udp_silence(a);
        closesocket((SOCKET)a->win_sock);
        a->win_sock = (uintptr_t)INVALID_SOCKET;
        a->sock_fd = -1;
    }
    if (a->win_sc_proc) {
        (void)TerminateProcess((HANDLE)a->win_sc_proc, 0);
        (void)WaitForSingleObject((HANDLE)a->win_sc_proc, 250);
        CloseHandle((HANDLE)a->win_sc_proc);
        a->win_sc_proc = NULL;
        a->sc_pid = -1;
    }
    a->enabled = false;
    a->mode = AUDIO_MODE_MUTE;
#else
    if (a->sock_fd >= 0) {
        osc_send_udp_silence(a);
        close(a->sock_fd);
        a->sock_fd = -1;
    }
    if (a->sc_pid > 0) {
        pid_t pg = (pid_t)a->sc_pid;
        (void)kill(-pg, SIGTERM);
        struct timespec ts = { .tv_sec = 0, .tv_nsec = 10000000L }; /* 10 ms */
        bool leader_reaped = false;
        for (int tries = 0; tries < 25; tries++) {
            if (!leader_reaped) {
                int st = 0;
                pid_t wr = waitpid(pg, &st, WNOHANG);
                if (wr == pg || (wr < 0 && errno == ECHILD)) {
                    leader_reaped = true;
                }
            }
            if (leader_reaped && kill(-pg, 0) != 0 && errno == ESRCH) {
                break;
            }
            nanosleep(&ts, NULL);
        }
        if (kill(-pg, 0) == 0) {
            (void)kill(-pg, SIGKILL);
        }
        if (!leader_reaped) {
            int st = 0;
            while (waitpid(pg, &st, 0) < 0 && errno == EINTR) {}
        }
        a->sc_pid = -1;
    }
    a->enabled = false;
    a->mode = AUDIO_MODE_MUTE;
#endif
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
    if (dist > 1.35f) return false;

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

float osc_audio_scale_amp(float base_amp, uint8_t intensity) {
    float scale = (intensity == 0u) ? 1.0f : ((float)intensity / 128.0f);
    float out = base_amp * scale;
    if (out < 0.06f) out = 0.06f;
    if (out > 1.45f) out = 1.45f;
    return out;
}

void osc_audio_emit_events_for(
    osc_audio_t* a, unit_world_t* w,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    double now_sec, uint8_t local_faction)
{
    if (!a || !w) return;
    audio_mode_t eff = osc_effective_mode(a);
    if (eff == AUDIO_MODE_MUTE) {
        units_clear_audio_events(w);
        return;
    }
    const uint8_t lf = local_faction & 1u;

    static const double k_fire_cd[10] = {
        0.032, 0.080, 0.026, 0.090, 0.120,
        0.065, 0.085, 0.055, 0.110, 0.145
    };

    uint8_t pkt[128];
    for (int i = 0; i < w->audio_event_count; i++) {
        const audio_event_t* e = &w->audio_events[i];

        if ((audio_evt_kind_t)e->kind == AUDIO_EVT_WEATHER) {
            float inten = (e->subtype == WEATHER_CLEAR) ? 0.18f
                        : ((e->subtype == WEATHER_FOG) ? 0.35f
                        : ((e->subtype == WEATHER_RAIN) ? 0.65f : 1.0f));
            osc_audio_send_weather(a, (int)e->subtype, inten, (int)e->flag);
            continue;
        }

        if (w->fog_enabled) {
            bool is_friendly_air = ((audio_evt_kind_t)e->kind == AUDIO_EVT_AIR && e->subtype == lf);
            if (!is_friendly_air &&
                units_tile_fog(w, lf, (int)floorf(e->wx), (int)floorf(e->wy)) != FOG_VISIBLE) {
                continue;
            }
        }

        float pan = 0.0f, amp = 0.0f;
        if (!spatialize(e->wx, e->wy, cam_x, cam_y, zoom, vp_w, vp_h, &pan, &amp)) continue;
        amp = osc_audio_scale_amp(amp, e->intensity);

        size_t len = 0u;
        synth_cmd_t scmd = { 0 };
        switch ((audio_evt_kind_t)e->kind) {
            case AUDIO_EVT_STEP:
                if (e->flag) {
                    if (now_sec - a->last_tread_t < 0.095) continue;
                    a->last_tread_t = now_sec;
                } else {
                    if (now_sec - a->last_step_t < 0.065) continue;
                    a->last_step_t = now_sec;
                }
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_STEP, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/step", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_FIRE: {
                int wk = (e->subtype < 10u) ? (int)e->subtype : 0;
                if (now_sec - a->last_fire_t[wk] < k_fire_cd[wk]) continue;
                a->last_fire_t[wk] = now_sec;
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_FIRE, .a = (int8_t)wk, .b = 0, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iff(pkt, sizeof(pkt), "/iso/fire", (int32_t)wk, pan, amp);
                }
                break;
            }

            case AUDIO_EVT_HIT:
                if (e->subtype == 2u) {
                    if (now_sec - a->last_bldg_hit_t < 0.055) continue;
                    a->last_bldg_hit_t = now_sec;
                } else if (e->subtype != 0u) {
                    if (now_sec - a->last_wreck_t < 0.065) continue;
                    a->last_wreck_t = now_sec;
                } else {
                    if (now_sec - a->last_gore_t < 0.045) continue;
                    a->last_gore_t = now_sec;
                }
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_HIT, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/hit", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_PSYCH:
                if (e->subtype == 0u) {
                    if (now_sec - a->last_rout_t < 0.35) continue;
                    a->last_rout_t = now_sec;
                } else if (e->subtype == 1u) {
                    if (now_sec - a->last_pinned_t < 0.25) continue;
                    a->last_pinned_t = now_sec;
                } else {
                    if (now_sec - a->last_vet_t < 0.14) continue;
                    a->last_vet_t = now_sec;
                }
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_PSYCH, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/psych", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_COLLAPSE:
                if (now_sec - a->last_collapse_t < 0.15) continue;
                a->last_collapse_t = now_sec;
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_COLLAPSE, .a = (int8_t)e->subtype, .b = 0, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iff(pkt, sizeof(pkt), "/iso/collapse", (int32_t)e->subtype, pan, amp);
                }
                break;

            case AUDIO_EVT_RELOAD:
                if (now_sec - a->last_reload_t < 0.042) continue;
                a->last_reload_t = now_sec;
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_RELOAD, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/reload", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_IMPACT:
                if (e->subtype == 2u) {
                    if (now_sec - a->last_blast_t < 0.065) continue;
                    a->last_blast_t = now_sec;
                } else {
                    if (now_sec - a->last_impact_t < 0.038) continue;
                    a->last_impact_t = now_sec;
                }
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_IMPACT, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/impact", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_ACTION:
                if (now_sec - a->last_action_t < 0.095) continue;
                a->last_action_t = now_sec;
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_ACTION, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/action", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_AIR:
                if (now_sec - a->last_air_t < 0.20) continue;
                a->last_air_t = now_sec;
                if (eff == AUDIO_MODE_BUILTIN) {
                    scmd = (synth_cmd_t){ .kind = SYNTH_CMD_AIR, .a = (int8_t)e->subtype, .b = (int8_t)e->flag, .pan = pan, .amp = amp };
                } else {
                    len = osc_encode_iffi(pkt, sizeof(pkt), "/iso/air", (int32_t)e->subtype, pan, amp, (int32_t)e->flag);
                }
                break;

            case AUDIO_EVT_WEATHER:
                break;
        }
        if (eff == AUDIO_MODE_BUILTIN) {
            if (scmd.kind != SYNTH_CMD_NONE) {
                a->last_amp_sent = amp;
                (void)synth_audio_push(a->synth, &scmd);
                a->synth_events_sent++;
            }
        } else if (len > 0u) {
            a->last_amp_sent = amp;
            osc_send_packet(a, pkt, len);
        }
    }

    units_clear_audio_events(w);
}

void osc_audio_emit_events(
    osc_audio_t* a, unit_world_t* w,
    float cam_x, float cam_y, float zoom, float vp_w, float vp_h,
    double now_sec)
{
    osc_audio_emit_events_for(a, w, cam_x, cam_y, zoom, vp_w, vp_h, now_sec, 0u);
}
