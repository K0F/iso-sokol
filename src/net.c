#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif
#include "net.h"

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
typedef SOCKET net_os_sock_t;
#define NET_INVALID_OS_SOCK INVALID_SOCKET
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int net_os_sock_t;
#define NET_INVALID_OS_SOCK (-1)
#endif

static bool net_platform_init(void) {
#ifdef _WIN32
    static bool s_inited = false;
    static bool s_ok = false;
    if (!s_inited) {
        WSADATA wsa;
        s_ok = (WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
        s_inited = true;
    }
    return s_ok;
#else
    static bool s_sig = false;
    if (!s_sig) {
        signal(SIGPIPE, SIG_IGN);
        s_sig = true;
    }
    return true;
#endif
}

static void net_close_sock(intptr_t* ps) {
    if (!ps || *ps < 0) return;
#ifdef _WIN32
    closesocket((SOCKET)(*ps));
#else
    close((int)(*ps));
#endif
    *ps = -1;
}

static bool net_set_nonblocking(net_os_sock_t s) {
#ifdef _WIN32
    u_long nb = 1;
    return ioctlsocket(s, FIONBIO, &nb) == 0;
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(s, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

static void net_set_nodelay(net_os_sock_t s) {
    int one = 1;
    (void)setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
}

static bool net_last_wouldblock(void) {
#ifdef _WIN32
    int e = WSAGetLastError();
    return e == WSAEWOULDBLOCK || e == WSAEINPROGRESS || e == WSAEINTR;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS || errno == EINTR;
#endif
}

static void net_sanitize_ascii(char* dst, size_t cap, const char* src, const char* fallback) {
    if (!dst || cap == 0u) return;
    size_t out = 0u;
    if (src) {
        for (size_t i = 0u; src[i] != '\0' && out + 1u < cap; i++) {
            unsigned char ch = (unsigned char)src[i];
            if (ch >= 32u && ch <= 126u) dst[out++] = (char)ch;
        }
    }
    dst[out] = '\0';
    if (out == 0u && fallback) {
        snprintf(dst, cap, "%s", fallback);
    }
}

/* Manual little-endian byte stream helpers */
typedef struct {
    uint8_t* data;
    uint32_t pos;
    uint32_t cap;
    bool err;
} net_wr_t;

typedef struct {
    const uint8_t* data;
    uint32_t pos;
    uint32_t len;
    bool err;
} net_rd_t;

static inline void wr_u8(net_wr_t* w, uint8_t v) {
    if (w->err || w->pos + 1u > w->cap) { w->err = true; return; }
    w->data[w->pos++] = v;
}
static inline void wr_u16(net_wr_t* w, uint16_t v) {
    if (w->err || w->pos + 2u > w->cap) { w->err = true; return; }
    w->data[w->pos++] = (uint8_t)(v & 0xFFu);
    w->data[w->pos++] = (uint8_t)((v >> 8) & 0xFFu);
}
static inline void wr_i16(net_wr_t* w, int16_t v) { wr_u16(w, (uint16_t)v); }
static inline void wr_u32(net_wr_t* w, uint32_t v) {
    if (w->err || w->pos + 4u > w->cap) { w->err = true; return; }
    w->data[w->pos++] = (uint8_t)(v & 0xFFu);
    w->data[w->pos++] = (uint8_t)((v >> 8) & 0xFFu);
    w->data[w->pos++] = (uint8_t)((v >> 16) & 0xFFu);
    w->data[w->pos++] = (uint8_t)((v >> 24) & 0xFFu);
}
static inline void wr_f32(net_wr_t* w, float v) {
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    wr_u32(w, u);
}
static inline void wr_bytes(net_wr_t* w, const void* p, uint32_t n) {
    if (w->err || w->pos + n > w->cap) { w->err = true; return; }
    if (n > 0u) memcpy(w->data + w->pos, p, n);
    w->pos += n;
}

static inline uint8_t rd_u8(net_rd_t* r) {
    if (r->err || r->pos + 1u > r->len) { r->err = true; return 0u; }
    return r->data[r->pos++];
}
static inline uint16_t rd_u16(net_rd_t* r) {
    if (r->err || r->pos + 2u > r->len) { r->err = true; return 0u; }
    uint16_t v = (uint16_t)r->data[r->pos] | ((uint16_t)r->data[r->pos + 1] << 8);
    r->pos += 2u;
    return v;
}
static inline int16_t rd_i16(net_rd_t* r) { return (int16_t)rd_u16(r); }
static inline uint32_t rd_u32(net_rd_t* r) {
    if (r->err || r->pos + 4u > r->len) { r->err = true; return 0u; }
    uint32_t v = (uint32_t)r->data[r->pos]
               | ((uint32_t)r->data[r->pos + 1] << 8)
               | ((uint32_t)r->data[r->pos + 2] << 16)
               | ((uint32_t)r->data[r->pos + 3] << 24);
    r->pos += 4u;
    return v;
}
static inline float rd_f32(net_rd_t* r) {
    uint32_t u = rd_u32(r);
    float v = 0.0f;
    memcpy(&v, &u, sizeof(v));
    return v;
}
static inline void rd_bytes(net_rd_t* r, void* dst, uint32_t n) {
    if (r->err || r->pos + n > r->len) { r->err = true; return; }
    if (n > 0u) memcpy(dst, r->data + r->pos, n);
    r->pos += n;
}

/* PackBits-style RLE for uint8_t arrays:
 * ctrl & 0x80 => repeat next byte ((ctrl & 0x7F) + 2) times (2..129)
 * else        => copy next (ctrl + 1) literal bytes (1..128) */
static void wr_rle_u8(net_wr_t* w, const uint8_t* src, uint32_t count) {
    uint32_t i = 0u;
    while (i < count && !w->err) {
        uint32_t run = 1u;
        while (i + run < count && run < 129u && src[i + run] == src[i]) run++;
        if (run >= 3u) {
            wr_u8(w, (uint8_t)(0x80u | (run - 2u)));
            wr_u8(w, src[i]);
            i += run;
        } else {
            uint32_t lit_start = i;
            uint32_t lit = 0u;
            while (i < count && lit < 128u) {
                if (i + 2u < count && src[i] == src[i + 1u] && src[i] == src[i + 2u]) break;
                i++;
                lit++;
            }
            if (lit == 0u) { lit = 1u; i++; }
            wr_u8(w, (uint8_t)(lit - 1u));
            wr_bytes(w, src + lit_start, lit);
        }
    }
}

static void rd_rle_u8(net_rd_t* r, uint8_t* dst, uint32_t count) {
    uint32_t out = 0u;
    while (out < count && !r->err) {
        uint8_t ctrl = rd_u8(r);
        if (r->err) break;
        if (ctrl & 0x80u) {
            uint32_t run = (uint32_t)(ctrl & 0x7Fu) + 2u;
            uint8_t val = rd_u8(r);
            if (r->err || out + run > count) { r->err = true; break; }
            memset(dst + out, val, run);
            out += run;
        } else {
            uint32_t lit = (uint32_t)ctrl + 1u;
            if (out + lit > count) { r->err = true; break; }
            rd_bytes(r, dst + out, lit);
            out += lit;
        }
    }
    if (out != count) r->err = true;
}

static void wr_rle_u16(net_wr_t* w, const uint16_t* src, uint32_t count) {
    uint32_t i = 0u;
    while (i < count && !w->err) {
        uint32_t run = 1u;
        while (i + run < count && run < 129u && src[i + run] == src[i]) run++;
        if (run >= 2u) {
            wr_u8(w, (uint8_t)(0x80u | (run - 2u)));
            wr_u16(w, src[i]);
            i += run;
        } else {
            uint32_t lit_start = i;
            uint32_t lit = 0u;
            while (i < count && lit < 128u) {
                if (i + 1u < count && src[i] == src[i + 1u]) break;
                i++;
                lit++;
            }
            if (lit == 0u) { lit = 1u; i++; }
            wr_u8(w, (uint8_t)(lit - 1u));
            for (uint32_t k = 0u; k < lit; k++) wr_u16(w, src[lit_start + k]);
        }
    }
}

static void rd_rle_u16(net_rd_t* r, uint16_t* dst, uint32_t count) {
    uint32_t out = 0u;
    while (out < count && !r->err) {
        uint8_t ctrl = rd_u8(r);
        if (r->err) break;
        if (ctrl & 0x80u) {
            uint32_t run = (uint32_t)(ctrl & 0x7Fu) + 2u;
            uint16_t val = rd_u16(r);
            if (r->err || out + run > count) { r->err = true; break; }
            for (uint32_t k = 0u; k < run; k++) dst[out++] = val;
        } else {
            uint32_t lit = (uint32_t)ctrl + 1u;
            if (out + lit > count) { r->err = true; break; }
            for (uint32_t k = 0u; k < lit; k++) dst[out++] = rd_u16(r);
        }
    }
    if (out != count) r->err = true;
}

void net_init(net_session_t* n) {
    if (!n) return;
    memset(n, 0, sizeof(*n));
    n->listen_sock = -1;
    n->peer_sock = -1;
    n->disc_sock = -1;
    n->interp_dt = 0.05f;
    n->lobby.fow_enabled = true;
    snprintf(n->lobby.host_name, sizeof(n->lobby.host_name), "HOST");
    snprintf(n->lobby.client_name, sizeof(n->lobby.client_name), "CLIENT");
}

void net_discovery_stop(net_session_t* n) {
    if (!n) return;
    net_close_sock(&n->disc_sock);
}

static void net_disconnect_internal(net_session_t* n, const char* status_msg, bool send_bye) {
    if (!n) return;
    bool was_live = (n->peer_sock >= 0 && n->state != NET_STATE_DISCONNECTED && n->state != NET_STATE_IDLE);
    n->state = NET_STATE_DISCONNECTED;
    if (send_bye && was_live) {
        if (n->send_len + 5u <= NET_BUF_CAP) {
            uint8_t* dst = n->send_buf + n->send_len;
            dst[0] = 0u; dst[1] = 0u; dst[2] = 0u; dst[3] = 0u;
            dst[4] = (uint8_t)NET_MSG_BYE;
            n->send_len += 5u;
        }
        /* Best-effort single-pass non-recursive flush before closing */
        while (n->send_len > 0u) {
#ifdef _WIN32
            int sent = send((SOCKET)n->peer_sock, (const char*)n->send_buf, (int)n->send_len, 0);
#else
            ssize_t sent = send((int)n->peer_sock, n->send_buf, n->send_len, MSG_NOSIGNAL);
#endif
            if (sent > 0) {
                uint32_t u = (uint32_t)sent;
                if (u < n->send_len) memmove(n->send_buf, n->send_buf + u, n->send_len - u);
                n->send_len -= u;
            } else {
                break;
            }
        }
    }
    net_close_sock(&n->peer_sock);
    net_close_sock(&n->listen_sock);
    net_discovery_stop(n);
    n->send_len = 0u;
    n->recv_len = 0u;
    n->peer_eof = false;
    n->lobby.client_connected = false;
    n->lobby.host_ready = false;
    n->lobby.client_ready = false;
    if (status_msg && status_msg[0]) {
        net_sanitize_ascii(n->status_msg, sizeof(n->status_msg), status_msg, "DISCONNECTED");
    }
}

void net_disconnect(net_session_t* n, const char* status_msg) {
    net_disconnect_internal(n, status_msg, true);
}

void net_shutdown(net_session_t* n) {
    if (!n) return;
    net_close_sock(&n->peer_sock);
    net_close_sock(&n->listen_sock);
    net_discovery_stop(n);
    n->send_len = 0u;
    n->recv_len = 0u;
    n->peer_eof = false;
    n->role = NET_ROLE_NONE;
    n->state = NET_STATE_IDLE;
}

static void net_host_drop_peer_only(net_session_t* n, const char* reason) {
    net_close_sock(&n->peer_sock);
    n->send_len = 0u;
    n->recv_len = 0u;
    n->peer_eof = false;
    n->lobby.client_connected = false;
    n->lobby.client_ready = false;
    n->lobby.rtt_ms = 0;
    snprintf(n->lobby.client_name, sizeof(n->lobby.client_name), "WAITING...");
    if (reason && reason[0]) {
        net_sanitize_ascii(n->status_msg, sizeof(n->status_msg), reason, "WAITING FOR OPPONENT...");
    }
    if (n->state == NET_STATE_IN_MATCH) {
        n->end_reason = NET_END_CLIENT_QUIT;
        n->winner_faction = n->local_faction;
        n->state = NET_STATE_RESULT;
    } else if (n->state == NET_STATE_RESULT) {
        /* Stay on result screen; do not flip to LOBBY or accept new background joiners */
    } else if (n->listen_sock >= 0) {
        n->state = NET_STATE_LOBBY;
    } else {
        n->state = NET_STATE_DISCONNECTED;
    }
}

static void net_handle_peer_drop(net_session_t* n, const char* msg) {
    if (!n) return;
    if (n->role == NET_ROLE_HOST) {
        net_host_drop_peer_only(n, msg);
        return;
    }
    if (n->state == NET_STATE_RESULT) {
        net_close_sock(&n->peer_sock);
        n->send_len = 0u;
        n->recv_len = 0u;
        n->peer_eof = false;
        n->lobby.client_connected = false;
        if (msg && msg[0]) net_sanitize_ascii(n->status_msg, sizeof(n->status_msg), msg, "HOST LEFT");
        return;
    }
    if (n->state == NET_STATE_IN_MATCH) {
        n->end_reason = NET_END_HOST_QUIT;
        n->winner_faction = 255u;
        net_close_sock(&n->peer_sock);
        n->send_len = 0u;
        n->recv_len = 0u;
        n->peer_eof = false;
        n->state = NET_STATE_RESULT;
        if (msg && msg[0]) net_sanitize_ascii(n->status_msg, sizeof(n->status_msg), msg, "CONNECTION LOST");
        return;
    }
    net_disconnect_internal(n, msg, false);
}

bool net_flush(net_session_t* n) {
    if (!n || n->peer_sock < 0) return false;
    while (n->send_len > 0u) {
#ifdef _WIN32
        int sent = send((SOCKET)n->peer_sock, (const char*)n->send_buf, (int)n->send_len, 0);
#else
        ssize_t sent = send((int)n->peer_sock, n->send_buf, n->send_len, MSG_NOSIGNAL);
#endif
        if (sent > 0) {
            uint32_t u = (uint32_t)sent;
            if (u < n->send_len) {
                memmove(n->send_buf, n->send_buf + u, n->send_len - u);
            }
            n->send_len -= u;
        } else if (sent < 0 && net_last_wouldblock()) {
            return true;
        } else {
            net_handle_peer_drop(n, (n->role == NET_ROLE_HOST) ? "OPPONENT DISCONNECTED" : "CONNECTION LOST");
            return false;
        }
    }
    return true;
}

bool net_send_raw_for_test(net_session_t* n, const uint8_t* raw, uint32_t len) {
    if (!n || n->peer_sock < 0 || !raw || len == 0u) return false;
    if (n->send_len + len > NET_BUF_CAP) return false;
    memcpy(n->send_buf + n->send_len, raw, len);
    n->send_len += len;
    return net_flush(n);
}

bool net_send_frame(net_session_t* n, uint8_t type, const uint8_t* payload, uint32_t len) {
    if (!n || n->peer_sock < 0) return false;
    if (len > NET_MAX_FRAME_BYTES) return false;
    if (n->send_len + 5u + len > NET_BUF_CAP) return false;
    uint8_t* dst = n->send_buf + n->send_len;
    dst[0] = (uint8_t)(len & 0xFFu);
    dst[1] = (uint8_t)((len >> 8) & 0xFFu);
    dst[2] = (uint8_t)((len >> 16) & 0xFFu);
    dst[3] = (uint8_t)((len >> 24) & 0xFFu);
    dst[4] = type;
    if (len > 0u && payload) memcpy(dst + 5u, payload, len);
    n->send_len += 5u + len;
    return net_flush(n);
}

static bool net_pump_recv(net_session_t* n) {
    if (!n || n->peer_sock < 0) return false;
    if (n->peer_eof) return true;
    for (int iter = 0; iter < 16; iter++) {
        uint32_t space = NET_BUF_CAP - n->recv_len;
        if (space == 0u) break;
#ifdef _WIN32
        int got = recv((SOCKET)n->peer_sock, (char*)(n->recv_buf + n->recv_len), (int)space, 0);
#else
        ssize_t got = recv((int)n->peer_sock, n->recv_buf + n->recv_len, space, 0);
#endif
        if (got > 0) {
            n->recv_len += (uint32_t)got;
            n->since_rx_sec = 0.0f;
        } else if (got == 0) {
            n->peer_eof = true;
            break;
        } else {
            if (net_last_wouldblock()) break;
            net_handle_peer_drop(n, (n->role == NET_ROLE_HOST) ? "OPPONENT DISCONNECTED" : "CONNECTION LOST");
            return false;
        }
    }
    return true;
}

int net_recv_frame(net_session_t* n, uint8_t* out_type, uint8_t* out_payload, uint32_t max_len, uint32_t* out_len) {
    if (!n || n->peer_sock < 0) return -1;
    if (n->recv_len < 5u && !n->peer_eof) {
        if (!net_pump_recv(n)) return -1;
    }
    if (n->recv_len < 5u) {
        if (n->peer_eof) {
            net_handle_peer_drop(n, (n->role == NET_ROLE_HOST) ? "OPPONENT DISCONNECTED" : "CONNECTION CLOSED");
            return -1;
        }
        return 0;
    }

    uint32_t plen = (uint32_t)n->recv_buf[0]
                  | ((uint32_t)n->recv_buf[1] << 8)
                  | ((uint32_t)n->recv_buf[2] << 16)
                  | ((uint32_t)n->recv_buf[3] << 24);
    uint8_t mtype = n->recv_buf[4];
    if (plen > NET_MAX_FRAME_BYTES) {
        net_handle_peer_drop(n, "PROTOCOL ERROR");
        return -1;
    }
    uint32_t total = 5u + plen;
    if (n->recv_len < total) {
        if (!n->peer_eof && !net_pump_recv(n)) return -1;
        if (n->recv_len < total) {
            if (n->peer_eof) {
                net_handle_peer_drop(n, (n->role == NET_ROLE_HOST) ? "OPPONENT DISCONNECTED" : "CONNECTION CLOSED");
                return -1;
            }
            return 0;
        }
    }
    if (plen > max_len) {
        net_handle_peer_drop(n, "FRAME TOO LARGE");
        return -1;
    }
    if (out_type) *out_type = mtype;
    if (out_len) *out_len = plen;
    if (plen > 0u && out_payload) memcpy(out_payload, n->recv_buf + 5u, plen);
    uint32_t rem = n->recv_len - total;
    if (rem > 0u) memmove(n->recv_buf, n->recv_buf + total, rem);
    n->recv_len = rem;
    return 1;
}

bool net_host_start(net_session_t* n, uint16_t port, const char* callsign, int mission_idx, bool fow_enabled) {
    if (!n || !net_platform_init()) return false;
    net_shutdown(n);
    net_init(n);

    net_os_sock_t ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == NET_INVALID_OS_SOCK) {
        snprintf(n->status_msg, sizeof(n->status_msg), "SOCKET FAILED");
        return false;
    }
    int one = 1;
    (void)setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
    if (!net_set_nonblocking(ls)) {
        intptr_t tmp = (intptr_t)ls;
        net_close_sock(&tmp);
        return false;
    }

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(ls, (struct sockaddr*)&addr, sizeof(addr)) != 0 || listen(ls, 4) != 0) {
        intptr_t tmp = (intptr_t)ls;
        net_close_sock(&tmp);
        snprintf(n->status_msg, sizeof(n->status_msg), "PORT IN USE");
        return false;
    }

    struct sockaddr_in bound;
    socklen_t blen = (socklen_t)sizeof(bound);
    memset(&bound, 0, sizeof(bound));
    if (getsockname(ls, (struct sockaddr*)&bound, &blen) == 0) {
        n->listen_port = ntohs(bound.sin_port);
    } else {
        n->listen_port = port;
    }

    n->listen_sock = (intptr_t)ls;
    n->role = NET_ROLE_HOST;
    n->state = NET_STATE_LOBBY;
    n->local_faction = 0u;
    n->lobby.host_faction = 0u;
    n->lobby.mission_idx = (mission_idx >= 0 && mission_idx < CAMPAIGN_MISSION_COUNT) ? mission_idx : 0;
    n->lobby.fow_enabled = fow_enabled;
    n->lobby.host_ready = true;
    n->lobby.client_ready = false;
    n->lobby.client_connected = false;
    net_sanitize_ascii(n->lobby.host_name, sizeof(n->lobby.host_name), callsign, "HOST");
    snprintf(n->lobby.client_name, sizeof(n->lobby.client_name), "WAITING...");
    snprintf(n->status_msg, sizeof(n->status_msg), "HOSTING ON PORT %u", (unsigned)n->listen_port);

    /* Open UDP LAN broadcast socket only when hosting on a non-ephemeral port */
    n->send_beacons = (port != 0u);
    if (n->send_beacons) {
        net_os_sock_t ds = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (ds != NET_INVALID_OS_SOCK) {
            int bc = 1;
            (void)setsockopt(ds, SOL_SOCKET, SO_BROADCAST, (const char*)&bc, sizeof(bc));
            (void)net_set_nonblocking(ds);
            n->disc_sock = (intptr_t)ds;
        }
    }
    return true;
}

bool net_client_connect(net_session_t* n, const char* ip, uint16_t port, const char* callsign) {
    if (!n || !ip || !ip[0] || port == 0u || !net_platform_init()) return false;
    uint8_t saved_override = n->proto_ver_override;
    net_shutdown(n);
    net_init(n);
    n->proto_ver_override = saved_override;

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    if (inet_pton(AF_INET, ip, &addr.sin_addr) != 1) {
        snprintf(n->status_msg, sizeof(n->status_msg), "INVALID IP ADDRESS");
        n->state = NET_STATE_DISCONNECTED;
        return false;
    }

    net_os_sock_t cs = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (cs == NET_INVALID_OS_SOCK) {
        snprintf(n->status_msg, sizeof(n->status_msg), "SOCKET FAILED");
        n->state = NET_STATE_DISCONNECTED;
        return false;
    }
    if (!net_set_nonblocking(cs)) {
        intptr_t tmp = (intptr_t)cs;
        net_close_sock(&tmp);
        return false;
    }
    net_set_nodelay(cs);

    int rc = connect(cs, (struct sockaddr*)&addr, sizeof(addr));
    if (rc != 0 && !net_last_wouldblock()) {
        intptr_t tmp = (intptr_t)cs;
        net_close_sock(&tmp);
        snprintf(n->status_msg, sizeof(n->status_msg), "CONNECTION REFUSED");
        n->state = NET_STATE_DISCONNECTED;
        return false;
    }

    n->peer_sock = (intptr_t)cs;
    n->role = NET_ROLE_CLIENT;
    n->state = NET_STATE_CONNECTING;
    n->local_faction = 1u;
    n->connect_timer = 0.0f;
    net_sanitize_ascii(n->lobby.client_name, sizeof(n->lobby.client_name), callsign, "PLAYER");
    snprintf(n->status_msg, sizeof(n->status_msg), "CONNECTING TO %s:%u...", ip, (unsigned)port);

    if (rc == 0) {
        uint8_t hello[20];
        net_wr_t w = { hello, 0u, sizeof(hello), false };
        wr_u8(&w, n->proto_ver_override ? n->proto_ver_override : (uint8_t)NET_PROTO_VERSION);
        wr_bytes(&w, n->lobby.client_name, NET_CALLSIGN_MAX);
        (void)net_send_frame(n, NET_MSG_HELLO, hello, w.pos);
        n->connect_timer = -1.0f; /* negative => HELLO already sent */
    }
    return true;
}

bool net_discovery_start(net_session_t* n) {
    if (!n || !net_platform_init()) return false;
    net_discovery_stop(n);
    n->lan_host_count = 0;
    memset(n->lan_hosts, 0, sizeof(n->lan_hosts));

    net_os_sock_t ds = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (ds == NET_INVALID_OS_SOCK) return false;
    int one = 1;
    (void)setsockopt(ds, SOL_SOCKET, SO_REUSEADDR, (const char*)&one, sizeof(one));
#ifdef SO_REUSEPORT
    (void)setsockopt(ds, SOL_SOCKET, SO_REUSEPORT, (const char*)&one, sizeof(one));
#endif
    if (!net_set_nonblocking(ds)) {
        intptr_t tmp = (intptr_t)ds;
        net_close_sock(&tmp);
        return false;
    }
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons((uint16_t)NET_DISCOVERY_PORT);
    if (bind(ds, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
        intptr_t tmp = (intptr_t)ds;
        net_close_sock(&tmp);
        return false;
    }
    n->disc_sock = (intptr_t)ds;
    return true;
}

void net_discovery_poll(net_session_t* n, float dt) {
    if (!n) return;
    for (int i = 0; i < NET_MAX_LAN_HOSTS; i++) {
        if (!n->lan_hosts[i].active) continue;
        n->lan_hosts[i].age_sec += dt;
        if (n->lan_hosts[i].age_sec > 4.0f) {
            n->lan_hosts[i].active = false;
        }
    }
    if (n->disc_sock < 0) return;

    for (int iter = 0; iter < 8; iter++) {
        uint8_t pkt[64];
        struct sockaddr_in from;
        socklen_t flen = (socklen_t)sizeof(from);
        memset(&from, 0, sizeof(from));
        int got = (int)recvfrom((net_os_sock_t)n->disc_sock, (char*)pkt, sizeof(pkt), 0,
                                (struct sockaddr*)&from, &flen);
        if (got < 28) break;
        if (pkt[0] != 'I' || pkt[1] != 'S' || pkt[2] != 'M' || pkt[3] != 'P') continue;
        if (pkt[4] != (uint8_t)NET_PROTO_VERSION) continue;
        uint16_t tport = (uint16_t)pkt[5] | ((uint16_t)pkt[6] << 8);
        uint8_t midx = pkt[7];
        bool fow = pkt[8] != 0u;
        uint8_t pcur = pkt[9];
        uint8_t pmax = pkt[10];
        char hname[NET_CALLSIGN_MAX];
        memcpy(hname, pkt + 11, NET_CALLSIGN_MAX);
        hname[NET_CALLSIGN_MAX - 1] = '\0';
        char ipbuf[48] = "";
        if (!inet_ntop(AF_INET, &from.sin_addr, ipbuf, sizeof(ipbuf))) continue;

        int slot = -1;
        for (int i = 0; i < NET_MAX_LAN_HOSTS; i++) {
            if (n->lan_hosts[i].active &&
                n->lan_hosts[i].port == tport &&
                strcmp(n->lan_hosts[i].ip, ipbuf) == 0) {
                slot = i;
                break;
            }
        }
        if (slot < 0) {
            for (int i = 0; i < NET_MAX_LAN_HOSTS; i++) {
                if (!n->lan_hosts[i].active) { slot = i; break; }
            }
        }
        if (slot < 0) continue;
        net_lan_host_t* h = &n->lan_hosts[slot];
        net_sanitize_ascii(h->name, sizeof(h->name), hname, "HOST");
        snprintf(h->ip, sizeof(h->ip), "%s", ipbuf);
        h->port = tport;
        h->mission_idx = midx;
        h->fow_enabled = fow;
        h->players_cur = pcur;
        h->players_max = pmax;
        h->age_sec = 0.0f;
        h->active = true;
    }

    int cnt = 0;
    for (int i = 0; i < NET_MAX_LAN_HOSTS; i++) {
        if (n->lan_hosts[i].active) cnt++;
    }
    n->lan_host_count = cnt;
}

static void net_host_send_beacon(net_session_t* n) {
    if (!n || !n->send_beacons || n->disc_sock < 0 || n->state != NET_STATE_LOBBY) return;
    uint8_t pkt[48];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 'I'; pkt[1] = 'S'; pkt[2] = 'M'; pkt[3] = 'P';
    pkt[4] = (uint8_t)NET_PROTO_VERSION;
    pkt[5] = (uint8_t)(n->listen_port & 0xFFu);
    pkt[6] = (uint8_t)((n->listen_port >> 8) & 0xFFu);
    pkt[7] = (uint8_t)n->lobby.mission_idx;
    pkt[8] = n->lobby.fow_enabled ? 1u : 0u;
    pkt[9] = n->lobby.client_connected ? 2u : 1u;
    pkt[10] = 2u;
    memcpy(pkt + 11, n->lobby.host_name, NET_CALLSIGN_MAX);

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    dst.sin_addr.s_addr = htonl(INADDR_BROADCAST);
    dst.sin_port = htons((uint16_t)NET_DISCOVERY_PORT);
    (void)sendto((net_os_sock_t)n->disc_sock, (const char*)pkt, sizeof(pkt), 0,
                 (const struct sockaddr*)&dst, sizeof(dst));
}

bool net_host_send_lobby_state(net_session_t* n) {
    if (!n || n->role != NET_ROLE_HOST || n->peer_sock < 0) return false;
    uint8_t buf[64];
    net_wr_t w = { buf, 0u, sizeof(buf), false };
    wr_u8(&w, (uint8_t)n->lobby.mission_idx);
    wr_u8(&w, n->lobby.host_faction);
    wr_u8(&w, n->lobby.fow_enabled ? 1u : 0u);
    wr_u8(&w, n->lobby.host_ready ? 1u : 0u);
    wr_u8(&w, n->lobby.client_ready ? 1u : 0u);
    wr_u8(&w, n->lobby.client_connected ? 1u : 0u);
    wr_u16(&w, (uint16_t)(n->lobby.rtt_ms > 0 ? n->lobby.rtt_ms : 0));
    wr_bytes(&w, n->lobby.host_name, NET_CALLSIGN_MAX);
    wr_bytes(&w, n->lobby.client_name, NET_CALLSIGN_MAX);
    if (w.err) return false;
    return net_send_frame(n, NET_MSG_LOBBY_STATE, buf, w.pos);
}

bool net_client_set_ready(net_session_t* n, bool ready) {
    if (!n || n->role != NET_ROLE_CLIENT || n->peer_sock < 0) return false;
    n->lobby.client_ready = ready;
    uint8_t b = ready ? 1u : 0u;
    return net_send_frame(n, NET_MSG_LOBBY_READY, &b, 1u);
}

uint32_t net_encode_map_init(
    const map_t* m, const campaign_t* c, const unit_world_t* w,
    uint8_t client_faction, uint8_t* out_buf, uint32_t cap)
{
    if (!m || !c || !w || !out_buf || cap < 128u || client_faction >= 2u) return 0u;
    net_wr_t wr = { out_buf, 0u, cap, false };
    uint32_t ncells = (uint32_t)(m->w * m->h);
    uint32_t nverts = (uint32_t)((m->w + 1) * (m->h + 1));

    wr_u16(&wr, (uint16_t)m->w);
    wr_u16(&wr, (uint16_t)m->h);
    wr_u8(&wr, (uint8_t)c->active_mission);
    wr_u8(&wr, w->weather.kind);
    wr_f32(&wr, m->temperature_c);
    wr_f32(&wr, m->freeze_level);
    wr_u8(&wr, w->fog_enabled ? 1u : 0u);
    wr_u8(&wr, client_faction);

    wr_rle_u8(&wr, m->terrain, ncells);
    wr_rle_u8(&wr, m->height, ncells);
    wr_rle_u8(&wr, m->variant, ncells);
    wr_rle_u8(&wr, m->prop_kind, ncells);
    wr_rle_u8(&wr, m->prop_hp, ncells);

    static uint16_t qvh[MAP_MAX_VERTS];
    for (uint32_t v = 0u; v < nverts; v++) {
        float fh = m->vheight[v];
        if (fh < 0.0f) fh = 0.0f;
        if (fh > 16.0f) fh = 16.0f;
        qvh[v] = (uint16_t)lroundf(fh * 256.0f);
    }
    wr_rle_u16(&wr, qvh, nverts);

    wr_u8(&wr, (uint8_t)m->depot_count);
    for (int d = 0; d < m->depot_count; d++) {
        wr_i16(&wr, m->depots[d].tx);
        wr_i16(&wr, m->depots[d].ty);
        wr_u8(&wr, m->depots[d].faction);
    }

    wr_u8(&wr, (uint8_t)m->building_count);
    for (int b = 0; b < m->building_count; b++) {
        const building_t* bl = &m->buildings[b];
        wr_i16(&wr, bl->tx);
        wr_i16(&wr, bl->ty);
        wr_u8(&wr, bl->w);
        wr_u8(&wr, bl->h);
        wr_u8(&wr, bl->kind);
        wr_u8(&wr, bl->variant);
        wr_u8(&wr, bl->faction);
        wr_u8(&wr, bl->capacity);
        wr_f32(&wr, bl->hp);
        wr_f32(&wr, bl->hp_max);
        wr_u8(&wr, bl->active ? 1u : 0u);
    }

    /* Client-only economy: never leak host's req or rally in MAP_INIT */
    const faction_econ_t* ce = &c->econ[client_faction];
    wr_u8(&wr, (uint8_t)ce->hq_bldg_id);
    wr_u8(&wr, (uint8_t)ce->barracks_bldg_id);
    wr_u8(&wr, (uint8_t)ce->tank_factory_bldg_id);
    wr_u8(&wr, ce->prod_split ? 1u : 0u);
    wr_f32(&wr, ce->req);
    wr_f32(&wr, ce->req_rate);
    wr_u16(&wr, (uint16_t)ce->pop_cap);
    wr_i16(&wr, ce->rally_tx);
    wr_i16(&wr, ce->rally_ty);

    return wr.err ? 0u : wr.pos;
}

bool net_decode_map_init(
    const uint8_t* buf, uint32_t len,
    map_t* m, campaign_t* c, unit_world_t* w, uint8_t* out_client_faction)
{
    if (!buf || len < 24u || !m || !c || !w) return false;
    net_rd_t rd = { buf, 0u, len, false };

    uint16_t mw = rd_u16(&rd);
    uint16_t mh = rd_u16(&rd);
    if (rd.err || mw < 16u || mh < 16u || mw > MAP_MAX_W || mh > MAP_MAX_H) return false;
    uint8_t midx = rd_u8(&rd);
    uint8_t wkind = rd_u8(&rd);
    float temp_c = rd_f32(&rd);
    float freeze = rd_f32(&rd);
    bool fow = rd_u8(&rd) != 0u;
    uint8_t cf = rd_u8(&rd);
    if (rd.err || cf >= 2u || midx >= CAMPAIGN_MISSION_COUNT) return false;

    map_init(m, (int)mw, (int)mh, TERRAIN_GRASS);
    uint32_t ncells = (uint32_t)mw * (uint32_t)mh;
    uint32_t nverts = (uint32_t)(mw + 1u) * (uint32_t)(mh + 1u);

    rd_rle_u8(&rd, m->terrain, ncells);
    rd_rle_u8(&rd, m->height, ncells);
    rd_rle_u8(&rd, m->variant, ncells);
    rd_rle_u8(&rd, m->prop_kind, ncells);
    rd_rle_u8(&rd, m->prop_hp, ncells);

    static uint16_t qvh[MAP_MAX_VERTS];
    rd_rle_u16(&rd, qvh, nverts);
    if (rd.err) return false;
    for (uint32_t v = 0u; v < nverts; v++) {
        m->vheight[v] = (float)qvh[v] / 256.0f;
    }

    uint8_t dcnt = rd_u8(&rd);
    if (rd.err || dcnt > MAP_MAX_DEPOTS) return false;
    m->depot_count = (int)dcnt;
    for (int d = 0; d < m->depot_count; d++) {
        m->depots[d].tx = rd_i16(&rd);
        m->depots[d].ty = rd_i16(&rd);
        m->depots[d].faction = rd_u8(&rd);
    }

    uint8_t bcnt = rd_u8(&rd);
    if (rd.err || bcnt > MAP_MAX_BUILDINGS) return false;
    m->building_count = (int)bcnt;
    memset(m->bldg_at, -1, sizeof(m->bldg_at));
    for (int b = 0; b < m->building_count; b++) {
        building_t* bl = &m->buildings[b];
        memset(bl, 0, sizeof(*bl));
        bl->tx = rd_i16(&rd);
        bl->ty = rd_i16(&rd);
        bl->w = rd_u8(&rd);
        bl->h = rd_u8(&rd);
        bl->kind = rd_u8(&rd);
        bl->variant = rd_u8(&rd);
        bl->faction = rd_u8(&rd);
        bl->capacity = rd_u8(&rd);
        bl->hp = rd_f32(&rd);
        bl->hp_max = rd_f32(&rd);
        bl->active = rd_u8(&rd) != 0u;
        bl->occupant_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
        bl->occupant_count = 0u;
        if (bl->active) {
            for (int dy = 0; dy < (int)bl->h; dy++) {
                for (int dx = 0; dx < (int)bl->w; dx++) {
                    int nx = (int)bl->tx + dx, ny = (int)bl->ty + dy;
                    if (map_in_bounds(m, nx, ny)) m->bldg_at[ny * m->w + nx] = (int8_t)b;
                }
            }
        }
    }

    campaign_init(c);
    c->pvp_mode = true;
    c->active_mission = (int)midx;
    faction_econ_t* ce = &c->econ[cf];
    ce->hq_bldg_id = (int8_t)rd_u8(&rd);
    ce->barracks_bldg_id = (int8_t)rd_u8(&rd);
    ce->tank_factory_bldg_id = (int8_t)rd_u8(&rd);
    ce->prod_split = rd_u8(&rd) != 0u;
    ce->req = rd_f32(&rd);
    ce->req_rate = rd_f32(&rd);
    ce->pop_cap = (int)rd_u16(&rd);
    ce->rally_tx = rd_i16(&rd);
    ce->rally_ty = rd_i16(&rd);
    ce->income_mult = 1.0f;
    if (rd.err) return false;

    m->temperature_c = temp_c;
    m->freeze_level = freeze;
    m->generation = 1u;
    map_recompute_shadows(m);

    units_init(w);
    w->ai_enabled = false;
    w->pvp_mode = true;
    w->fog_enabled = fow;
    w->weather.auto_weather = false;
    w->weather.auto_temp = false;
    w->weather.kind = wkind;
    w->air_cd[0] = 0.0f;
    w->air_cd[1] = 0.0f;
    units_update_fog(w, m);

    if (out_client_faction) *out_client_faction = cf;
    return true;
}

bool net_host_start_match(net_session_t* n, const map_t* m, const campaign_t* c, const unit_world_t* w) {
    if (!n || n->role != NET_ROLE_HOST || n->peer_sock < 0 || !n->lobby.client_connected) return false;
    uint8_t cf = (n->lobby.host_faction == 0u) ? 1u : 0u;
    n->local_faction = n->lobby.host_faction;
    uint32_t mlen = net_encode_map_init(m, c, w, cf, n->scratch_frame, sizeof(n->scratch_frame));
    if (mlen == 0u) return false;
    if (!net_send_frame(n, NET_MSG_MAP_INIT, n->scratch_frame, mlen)) return false;

    uint8_t start_p[8];
    net_wr_t wr = { start_p, 0u, sizeof(start_p), false };
    wr_u32(&wr, 0u);
    wr_u8(&wr, cf);
    if (!net_send_frame(n, NET_MSG_MATCH_START, start_p, wr.pos)) return false;

    n->state = NET_STATE_IN_MATCH;
    net_reset_match_baselines(n, m, w);
    n->enemy_hq_known = !w->fog_enabled;
    return true;
}

static void net_push_chat(net_session_t* n, uint8_t faction, const char* sender, const char* text) {
    if (!n || !text) return;
    char clean[NET_CHAT_MAX_LEN];
    net_sanitize_ascii(clean, sizeof(clean), text, "");
    if (!clean[0]) return;
    if (n->chat_count >= NET_CHAT_LOG_MAX) {
        memmove(&n->chat_log[0], &n->chat_log[1], sizeof(net_chat_entry_t) * (NET_CHAT_LOG_MAX - 1));
        n->chat_count = NET_CHAT_LOG_MAX - 1;
    }
    net_chat_entry_t* e = &n->chat_log[n->chat_count++];
    memset(e, 0, sizeof(*e));
    net_sanitize_ascii(e->sender, sizeof(e->sender), sender, (faction == 0u) ? "WEST" : "EAST");
    snprintf(e->text, sizeof(e->text), "%s", clean);
    e->faction = faction & 1u;
    e->age_sec = 0.0f;
    e->active = true;
}

static void net_age_chat(net_session_t* n, float dt) {
    if (!n || dt <= 0.0f) return;
    for (int i = 0; i < n->chat_count; i++) {
        if (n->chat_log[i].active) n->chat_log[i].age_sec += dt;
    }
}

bool net_send_chat(net_session_t* n, uint8_t sender_faction, const char* text) {
    if (!n || !text) return false;
    char clean[NET_CHAT_MAX_LEN];
    net_sanitize_ascii(clean, sizeof(clean), text, "");
    if (!clean[0]) return false;
    uint8_t sf = sender_faction & 1u;
    const char* sname = (sf == n->lobby.host_faction) ? n->lobby.host_name : n->lobby.client_name;
    net_push_chat(n, sf, sname, clean);
    if (n->peer_sock < 0) return true;

    uint8_t buf[NET_CHAT_MAX_LEN + 4];
    net_wr_t wr = { buf, 0u, sizeof(buf), false };
    uint32_t tlen = (uint32_t)strlen(clean);
    if (tlen >= NET_CHAT_MAX_LEN) tlen = NET_CHAT_MAX_LEN - 1u;
    wr_u8(&wr, sf);
    wr_u8(&wr, (uint8_t)tlen);
    wr_bytes(&wr, clean, tlen);
    if (wr.err) return false;
    return net_send_frame(n, NET_MSG_CHAT, buf, wr.pos);
}

static void net_handle_chat_frame(net_session_t* n, const uint8_t* payload, uint32_t plen) {
    if (!n || !payload || plen < 2u) return;
    uint8_t sf = payload[0] & 1u;
    uint8_t tlen = payload[1];
    if (tlen == 0u || tlen >= NET_CHAT_MAX_LEN || (uint32_t)tlen + 2u > plen) return;
    char msg[NET_CHAT_MAX_LEN];
    memcpy(msg, payload + 2u, tlen);
    msg[tlen] = '\0';
    if (n->role == NET_ROLE_HOST) {
        /* Host enforces authentic client faction & callsign */
        sf = (n->lobby.host_faction == 0u) ? 1u : 0u;
        net_push_chat(n, sf, n->lobby.client_name, msg);
    } else {
        const char* sname = (sf == n->lobby.host_faction) ? n->lobby.host_name : n->lobby.client_name;
        net_push_chat(n, sf, sname, msg);
    }
}

static void net_send_ping(net_session_t* n) {
    if (!n || n->peer_sock < 0) return;
    uint8_t buf[8];
    net_wr_t wr = { buf, 0u, sizeof(buf), false };
    n->ping_seq++;
    n->last_ping_sent_sec = n->clock_sec;
    wr_u32(&wr, n->ping_seq);
    wr_u32(&wr, (uint32_t)(n->clock_sec * 1000.0f));
    (void)net_send_frame(n, NET_MSG_PING, buf, wr.pos);
}

static void net_handle_common_ping_pong(net_session_t* n, uint8_t mtype, const uint8_t* payload, uint32_t plen) {
    if (mtype == NET_MSG_PING && plen >= 8u) {
        (void)net_send_frame(n, NET_MSG_PONG, payload, 8u);
    } else if (mtype == NET_MSG_PONG && plen >= 8u) {
        net_rd_t rd = { payload, 0u, plen, false };
        uint32_t seq = rd_u32(&rd);
        (void)rd_u32(&rd);
        if (seq == n->ping_seq) {
            int rtt = (int)lroundf((n->clock_sec - n->last_ping_sent_sec) * 1000.0f);
            if (rtt < 0) rtt = 0;
            if (rtt > 9999) rtt = 9999;
            n->lobby.rtt_ms = rtt;
        }
    }
}

void net_lobby_poll(net_session_t* n, float dt) {
    if (!n) return;
    if (dt < 0.0f) dt = 0.0f;
    n->clock_sec += dt;
    net_age_chat(n, dt);

    if (n->role == NET_ROLE_HOST) {
        if (n->send_beacons && n->state == NET_STATE_LOBBY) {
            n->beacon_timer += dt;
            if (n->beacon_timer >= 1.0f) {
                n->beacon_timer = 0.0f;
                net_host_send_beacon(n);
            }
        }
        /* Accept incoming client TCP connection */
        if (n->listen_sock >= 0) {
            struct sockaddr_in caddr;
            socklen_t clen = (socklen_t)sizeof(caddr);
            net_os_sock_t cs = accept((net_os_sock_t)n->listen_sock, (struct sockaddr*)&caddr, &clen);
            if (cs != NET_INVALID_OS_SOCK) {
                net_set_nonblocking(cs);
                net_set_nodelay(cs);
                if (n->peer_sock >= 0 || n->state != NET_STATE_LOBBY) {
                    /* Reject busy host cleanly */
                    uint8_t rej[24];
                    memset(rej, 0, sizeof(rej));
                    uint8_t hdr[5] = { 19u, 0u, 0u, 0u, (uint8_t)NET_MSG_HELLO_ACK };
                    rej[0] = 0u; /* rejected */
                    rej[1] = 2u; /* lobby full */
                    (void)send(cs, (const char*)hdr, 5, 0);
                    (void)send(cs, (const char*)rej, 19, 0);
                    intptr_t tmp = (intptr_t)cs;
                    net_close_sock(&tmp);
                } else {
                    n->peer_sock = (intptr_t)cs;
                    n->send_len = 0u;
                    n->recv_len = 0u;
                    n->peer_eof = false;
                    n->since_rx_sec = 0.0f;
                    n->ping_timer = 0.0f;
                }
            }
        }

        if (n->peer_sock >= 0) {
            (void)net_flush(n);
            n->since_rx_sec += dt;
            n->ping_timer += dt;
            if (n->lobby.client_connected && n->ping_timer >= 1.0f) {
                n->ping_timer = 0.0f;
                net_send_ping(n);
            }
            if (n->since_rx_sec >= 10.0f) {
                net_host_drop_peer_only(n, "OPPONENT TIMED OUT");
                return;
            }
            uint8_t mtype = 0u;
            uint32_t plen = 0u;
            for (int iter = 0; iter < 16 && n->peer_sock >= 0; iter++) {
                int rc = net_recv_frame(n, &mtype, n->scratch_frame, sizeof(n->scratch_frame), &plen);
                if (rc <= 0) break;
                if (mtype == NET_MSG_HELLO && plen >= 1u + NET_CALLSIGN_MAX) {
                    uint8_t pver = n->scratch_frame[0];
                    uint8_t ack[20];
                    net_wr_t wr = { ack, 0u, sizeof(ack), false };
                    if (pver != (uint8_t)NET_PROTO_VERSION) {
                        wr_u8(&wr, 0u); /* rejected */
                        wr_u8(&wr, 1u); /* version mismatch */
                        wr_u8(&wr, 0u);
                        wr_bytes(&wr, n->lobby.host_name, NET_CALLSIGN_MAX);
                        (void)net_send_frame(n, NET_MSG_HELLO_ACK, ack, wr.pos);
                        (void)net_flush(n);
                        net_host_drop_peer_only(n, "CLIENT VERSION MISMATCH");
                        break;
                    }
                    char cname[NET_CALLSIGN_MAX];
                    memcpy(cname, n->scratch_frame + 1u, NET_CALLSIGN_MAX);
                    cname[NET_CALLSIGN_MAX - 1] = '\0';
                    net_sanitize_ascii(n->lobby.client_name, sizeof(n->lobby.client_name), cname, "PLAYER");
                    n->lobby.client_connected = true;
                    n->lobby.client_ready = false;
                    snprintf(n->status_msg, sizeof(n->status_msg), "%s JOINED", n->lobby.client_name);

                    wr_u8(&wr, 1u); /* accepted */
                    wr_u8(&wr, 0u);
                    wr_u8(&wr, (n->lobby.host_faction == 0u) ? 1u : 0u);
                    wr_bytes(&wr, n->lobby.host_name, NET_CALLSIGN_MAX);
                    (void)net_send_frame(n, NET_MSG_HELLO_ACK, ack, wr.pos);
                    (void)net_host_send_lobby_state(n);
                } else if (mtype == NET_MSG_LOBBY_READY && plen >= 1u) {
                    n->lobby.client_ready = (n->scratch_frame[0] != 0u);
                    (void)net_host_send_lobby_state(n);
                } else if (mtype == NET_MSG_CHAT) {
                    net_handle_chat_frame(n, n->scratch_frame, plen);
                } else if (mtype == NET_MSG_PING || mtype == NET_MSG_PONG) {
                    net_handle_common_ping_pong(n, mtype, n->scratch_frame, plen);
                } else if (mtype == NET_MSG_BYE) {
                    net_host_drop_peer_only(n, "OPPONENT LEFT LOBBY");
                    break;
                }
            }
        }
        return;
    }

    if (n->role == NET_ROLE_CLIENT && n->peer_sock >= 0) {
        if (n->state == NET_STATE_CONNECTING && n->connect_timer >= 0.0f) {
            n->connect_timer += dt;
            if (n->connect_timer >= 5.0f) {
                net_disconnect(n, "CONNECTION TIMEOUT");
                return;
            }
            fd_set wfds, efds;
            FD_ZERO(&wfds);
            FD_ZERO(&efds);
            net_os_sock_t os = (net_os_sock_t)n->peer_sock;
            FD_SET(os, &wfds);
            FD_SET(os, &efds);
            struct timeval tv = { 0, 0 };
            int sel = select((int)os + 1, NULL, &wfds, &efds, &tv);
            if (sel > 0) {
                int so_err = 0;
                socklen_t slen = (socklen_t)sizeof(so_err);
                (void)getsockopt(os, SOL_SOCKET, SO_ERROR, (char*)&so_err, &slen);
                if (so_err != 0 || FD_ISSET(os, &efds)) {
                    net_disconnect(n, "CONNECTION REFUSED");
                    return;
                }
                if (FD_ISSET(os, &wfds)) {
                    uint8_t hello[20];
                    net_wr_t w = { hello, 0u, sizeof(hello), false };
                    wr_u8(&w, n->proto_ver_override ? n->proto_ver_override : (uint8_t)NET_PROTO_VERSION);
                    wr_bytes(&w, n->lobby.client_name, NET_CALLSIGN_MAX);
                    (void)net_send_frame(n, NET_MSG_HELLO, hello, w.pos);
                    n->connect_timer = -1.0f;
                }
            }
            return;
        }

        (void)net_flush(n);
        n->since_rx_sec += dt;
        n->ping_timer += dt;
        if (n->state == NET_STATE_LOBBY && n->ping_timer >= 1.0f) {
            n->ping_timer = 0.0f;
            net_send_ping(n);
        }
        if (n->since_rx_sec >= 10.0f) {
            net_disconnect(n, "CONNECTION TIMED OUT");
            return;
        }

        uint8_t mtype = 0u;
        uint32_t plen = 0u;
        for (int iter = 0; iter < 16 && n->peer_sock >= 0; iter++) {
            int rc = net_recv_frame(n, &mtype, n->scratch_frame, sizeof(n->scratch_frame), &plen);
            if (rc <= 0) break;
            if (mtype == NET_MSG_HELLO_ACK && plen >= 3u + NET_CALLSIGN_MAX) {
                uint8_t accepted = n->scratch_frame[0];
                uint8_t reason = n->scratch_frame[1];
                uint8_t cfac = n->scratch_frame[2];
                if (!accepted) {
                    const char* msg = (reason == 1u) ? "VERSION MISMATCH"
                                    : ((reason == 2u) ? "LOBBY FULL" : "REJECTED");
                    net_disconnect(n, msg);
                    break;
                }
                char hname[NET_CALLSIGN_MAX];
                memcpy(hname, n->scratch_frame + 3u, NET_CALLSIGN_MAX);
                hname[NET_CALLSIGN_MAX - 1] = '\0';
                net_sanitize_ascii(n->lobby.host_name, sizeof(n->lobby.host_name), hname, "HOST");
                n->local_faction = (cfac < 2u) ? cfac : 1u;
                n->lobby.host_faction = (n->local_faction == 0u) ? 1u : 0u;
                n->lobby.client_connected = true;
                n->state = NET_STATE_LOBBY;
                snprintf(n->status_msg, sizeof(n->status_msg), "CONNECTED TO %s", n->lobby.host_name);
            } else if (mtype == NET_MSG_LOBBY_STATE && plen >= 8u + 2u * NET_CALLSIGN_MAX) {
                net_rd_t rd = { n->scratch_frame, 0u, plen, false };
                n->lobby.mission_idx = (int)rd_u8(&rd);
                n->lobby.host_faction = rd_u8(&rd) & 1u;
                n->local_faction = (n->lobby.host_faction == 0u) ? 1u : 0u;
                n->lobby.fow_enabled = rd_u8(&rd) != 0u;
                n->lobby.host_ready = rd_u8(&rd) != 0u;
                n->lobby.client_ready = rd_u8(&rd) != 0u;
                n->lobby.client_connected = rd_u8(&rd) != 0u;
                uint16_t hrtt = rd_u16(&rd);
                if (n->lobby.rtt_ms == 0 && hrtt > 0u) n->lobby.rtt_ms = (int)hrtt;
                char hbuf[NET_CALLSIGN_MAX], cbuf[NET_CALLSIGN_MAX];
                rd_bytes(&rd, hbuf, NET_CALLSIGN_MAX);
                rd_bytes(&rd, cbuf, NET_CALLSIGN_MAX);
                hbuf[NET_CALLSIGN_MAX - 1] = '\0';
                cbuf[NET_CALLSIGN_MAX - 1] = '\0';
                net_sanitize_ascii(n->lobby.host_name, sizeof(n->lobby.host_name), hbuf, "HOST");
                net_sanitize_ascii(n->lobby.client_name, sizeof(n->lobby.client_name), cbuf, "PLAYER");
            } else if (mtype == NET_MSG_CHAT) {
                net_handle_chat_frame(n, n->scratch_frame, plen);
            } else if (mtype == NET_MSG_PING || mtype == NET_MSG_PONG) {
                net_handle_common_ping_pong(n, mtype, n->scratch_frame, plen);
            } else if (mtype == NET_MSG_BYE) {
                net_disconnect(n, "HOST CLOSED LOBBY");
                break;
            }
        }
    }
}

bool net_apply_command(
    const net_cmd_t* cmd, map_t* m, unit_world_t* w, campaign_t* c,
    astar_ctx_t* astar, path_queue_t* q, bool is_local_ui)
{
    if (!cmd || !m || !w || !c || !astar || !q || cmd->faction >= 2u) return false;
    int cnt = (cmd->unit_count > NET_MAX_CMD_UNITS) ? NET_MAX_CMD_UNITS : (int)cmd->unit_count;
    switch ((net_cmd_kind_t)cmd->kind) {
        case NET_CMD_MOVE:
            if (cnt <= 0) return false;
            units_order_move_list(w, m, astar, q, cmd->faction, cmd->unit_ids, cnt,
                                  (int)cmd->arg0, (int)cmd->arg1, is_local_ui);
            return true;
        case NET_CMD_BLDG_INTERACT:
            if (cnt <= 0) return false;
            units_order_building_interact_list(w, m, astar, q, cmd->faction,
                                               cmd->unit_ids, cnt, (int)cmd->arg0, is_local_ui);
            return true;
        case NET_CMD_RETREAT:
            if (cnt <= 0) return false;
            return units_order_retreat_to_repair_list(w, m, astar, q, cmd->faction,
                                                      cmd->unit_ids, cnt) > 0;
        case NET_CMD_EJECT:
            if (cnt <= 0) return false;
            units_eject_garrison_list(w, m, cmd->faction, cmd->unit_ids, cnt);
            return true;
        case NET_CMD_PRODUCE:
            if (cmd->arg0 < 0 || cmd->arg0 >= UNIT_KIND_COUNT) return false;
            return campaign_hq_enqueue(c, m, w, cmd->faction, (unit_kind_t)cmd->arg0);
        case NET_CMD_CANCEL:
            return campaign_hq_cancel_last(c, cmd->faction);
        case NET_CMD_RALLY:
            campaign_hq_set_rally(c, m, cmd->faction, (int)cmd->arg0, (int)cmd->arg1);
            return true;
        case NET_CMD_AIRSTRIKE: {
            if (!isfinite(cmd->fx) || !isfinite(cmd->fy)) return false;
            faction_econ_t* e = &c->econ[cmd->faction];
            if (e->req >= 120.0f && w->air_cd[cmd->faction] <= 0.0f) {
                if (units_call_airstrike(w, m, cmd->faction, cmd->fx, cmd->fy)) {
                    e->req -= 120.0f;
                    return true;
                }
            }
            return false;
        }
        default:
            return false;
    }
}

bool net_send_command(net_session_t* n, const net_cmd_t* cmd) {
    if (!n || !cmd || n->peer_sock < 0) return false;
    uint16_t cnt = (cmd->unit_count > NET_MAX_CMD_UNITS) ? (uint16_t)NET_MAX_CMD_UNITS : cmd->unit_count;
    uint8_t buf[32 + NET_MAX_CMD_UNITS * 2];
    net_wr_t wr = { buf, 0u, (uint32_t)sizeof(buf), false };
    wr_u8(&wr, cmd->kind);
    wr_u8(&wr, cmd->faction);
    wr_i16(&wr, cmd->arg0);
    wr_i16(&wr, cmd->arg1);
    wr_f32(&wr, cmd->fx);
    wr_f32(&wr, cmd->fy);
    wr_u16(&wr, cnt);
    for (uint16_t i = 0u; i < cnt; i++) wr_u16(&wr, cmd->unit_ids[i]);
    if (wr.err) return false;
    return net_send_frame(n, NET_MSG_CMD, buf, wr.pos);
}

static bool net_decode_command(const uint8_t* payload, uint32_t plen, net_cmd_t* out) {
    if (!payload || plen < 16u || !out) return false;
    memset(out, 0, sizeof(*out));
    net_rd_t rd = { payload, 0u, plen, false };
    out->kind = rd_u8(&rd);
    out->faction = rd_u8(&rd);
    out->arg0 = rd_i16(&rd);
    out->arg1 = rd_i16(&rd);
    out->fx = rd_f32(&rd);
    out->fy = rd_f32(&rd);
    uint16_t cnt = rd_u16(&rd);
    if (rd.err || cnt > NET_MAX_CMD_UNITS) return false;
    out->unit_count = cnt;
    for (uint16_t i = 0u; i < cnt; i++) out->unit_ids[i] = rd_u16(&rd);
    return !rd.err;
}

static inline int16_t quant_pos64(float v) {
    float s = v * 64.0f;
    if (s < -32767.0f) s = -32767.0f;
    if (s >  32767.0f) s =  32767.0f;
    return (int16_t)lroundf(s);
}

static inline uint16_t clamp_u16_f(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 65535.0f) return 65535u;
    return (uint16_t)lroundf(v);
}

static inline uint8_t clamp_u8_pct(float v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return (uint8_t)lroundf(v);
}

static net_unit_snap_t make_unit_snap(int id, const unit_t* u) {
    net_unit_snap_t s;
    memset(&s, 0, sizeof(s));
    s.id = (uint16_t)id;
    s.x_q = quant_pos64(u->x);
    s.y_q = quant_pos64(u->y);
    s.vx_q = quant_pos64(u->vx);
    s.vy_q = quant_pos64(u->vy);
    s.hp = clamp_u16_f(u->hp);
    s.hp_max = clamp_u16_f(u->hp_max);
    s.ammo = u->ammo;
    s.ammo_max = u->ammo_max;
    s.xp = u->xp;
    s.kind = u->kind;
    s.faction = u->faction;
    s.facing = u->facing;
    s.packed_flags = (uint8_t)((u->state & 3u)
                             | ((u->psych_state & 3u) << 2)
                             | ((u->rank & 3u) << 4)
                             | (u->retreating ? 0x40u : 0u)
                             | (u->garrison_bldg >= 0 ? 0x80u : 0u));
    s.garrison_bldg = u->garrison_bldg;
    s.supply_pct = clamp_u8_pct(u->supply);
    s.morale_pct = clamp_u8_pct(u->morale);
    s.supp_pct = clamp_u8_pct(u->suppression);
    s.anim_q = (uint8_t)(((int)floorf(u->anim_phase * 4.0f)) & 255);
    s.heal_flag = (u->heal_fx_timer > 0.0f) ? 1u : 0u;
    return s;
}

static void wr_unit_snap(net_wr_t* wr, const net_unit_snap_t* s) {
    wr_u16(wr, s->id);
    wr_i16(wr, s->x_q);
    wr_i16(wr, s->y_q);
    wr_i16(wr, s->vx_q);
    wr_i16(wr, s->vy_q);
    wr_u16(wr, s->hp);
    wr_u16(wr, s->hp_max);
    wr_u16(wr, s->ammo);
    wr_u16(wr, s->ammo_max);
    wr_u16(wr, s->xp);
    wr_u8(wr, s->kind);
    wr_u8(wr, s->faction);
    wr_u8(wr, s->facing);
    wr_u8(wr, s->packed_flags);
    wr_u8(wr, (uint8_t)s->garrison_bldg);
    wr_u8(wr, s->supply_pct);
    wr_u8(wr, s->morale_pct);
    wr_u8(wr, s->supp_pct);
    wr_u8(wr, s->anim_q);
    wr_u8(wr, s->heal_flag);
}

static void rd_unit_snap(net_rd_t* rd, net_unit_snap_t* s) {
    s->id = rd_u16(rd);
    s->x_q = rd_i16(rd);
    s->y_q = rd_i16(rd);
    s->vx_q = rd_i16(rd);
    s->vy_q = rd_i16(rd);
    s->hp = rd_u16(rd);
    s->hp_max = rd_u16(rd);
    s->ammo = rd_u16(rd);
    s->ammo_max = rd_u16(rd);
    s->xp = rd_u16(rd);
    s->kind = rd_u8(rd);
    s->faction = rd_u8(rd);
    s->facing = rd_u8(rd);
    s->packed_flags = rd_u8(rd);
    s->garrison_bldg = (int8_t)rd_u8(rd);
    s->supply_pct = rd_u8(rd);
    s->morale_pct = rd_u8(rd);
    s->supp_pct = rd_u8(rd);
    s->anim_q = rd_u8(rd);
    s->heal_flag = rd_u8(rd);
}

static void wr_prod_q(net_wr_t* wr, const uint8_t* items, int count, float timer, float total) {
    if (count < 0) count = 0;
    if (count > HQ_QUEUE_MAX) count = HQ_QUEUE_MAX;
    wr_u8(wr, (uint8_t)count);
    wr_f32(wr, timer);
    wr_f32(wr, total);
    for (int i = 0; i < count; i++) wr_u8(wr, items[i]);
}

static void rd_prod_q(net_rd_t* rd, uint8_t* items, int* out_count, float* out_timer, float* out_total) {
    uint8_t cnt = rd_u8(rd);
    float timer = rd_f32(rd);
    float total = rd_f32(rd);
    if (cnt > HQ_QUEUE_MAX) { rd->err = true; return; }
    *out_count = (int)cnt;
    *out_timer = timer;
    *out_total = total;
    for (uint8_t i = 0u; i < cnt; i++) items[i] = rd_u8(rd);
}

void net_reset_match_baselines(net_session_t* n, const map_t* m, const unit_world_t* w) {
    if (!n) return;
    memset(n->prev_unit_sent, 0, sizeof(n->prev_unit_sent));
    memset(n->prev_units, 0, sizeof(n->prev_units));
    memset(n->prev_bldg_sent, 0, sizeof(n->prev_bldg_sent));
    memset(n->prev_bldgs, 0, sizeof(n->prev_bldgs));
    memset(n->prev_wp_sig, 0, sizeof(n->prev_wp_sig));
    memset(n->interp, 0, sizeof(n->interp));
    n->pending_audio_count = 0;
    n->tiles_dirty = false;
    n->snap_accum = 0.05f;
    n->interp_elapsed = 0.0f;
    n->interp_dt = 0.05f;

    if (m) {
        int ncells = m->w * m->h;
        if (ncells > MAP_MAX_CELLS) ncells = MAP_MAX_CELLS;
        memcpy(n->prev_terrain, m->terrain, (size_t)ncells);
        memcpy(n->prev_prop_kind, m->prop_kind, (size_t)ncells);
        memcpy(n->prev_prop_hp, m->prop_hp, (size_t)ncells);
        memcpy(n->prev_ice, m->ice_broken, (size_t)ncells);
        memcpy(n->prev_scrap, m->scrap, (size_t)ncells);
        n->last_sent_map_gen = m->generation;
        n->last_sent_visual_gen = m->visual_gen;
        for (int b = 0; b < m->building_count && b < MAP_MAX_BUILDINGS; b++) {
            n->bldg_vis_hp[b] = clamp_u16_f(m->buildings[b].hp);
        }
        uint8_t cf = (n->lobby.host_faction == 0u) ? 1u : 0u;
        for (int y = 0; y < m->h; y++) {
            for (int x = 0; x < m->w; x++) {
                int idx = y * m->w + x;
                n->prev_tile_fog_seen[idx] = (w && w->fog_enabled)
                    ? (units_tile_fog(w, cf, x, y) != FOG_UNEXPLORED ? 1u : 0u)
                    : 1u;
            }
        }
    }
    if (w) {
        n->last_tracer_head = w->tracer_head;
        n->last_tracer_count = w->tracer_count;
        n->last_decal_head = w->decal_head;
        n->last_decal_count = w->decal_count;
        n->last_particle_head = w->particle_head;
        n->last_particle_count = w->particle_count;
    }
}

static void net_host_capture_audio(net_session_t* n, const unit_world_t* w, uint8_t cf) {
    if (!n || !w) return;
    for (int i = 0; i < w->audio_event_count && n->pending_audio_count < 32; i++) {
        const audio_event_t* ev = &w->audio_events[i];
        bool ok = !w->fog_enabled;
        if (!ok) {
            if (ev->kind == AUDIO_EVT_WEATHER) ok = true;
            else if (ev->kind == AUDIO_EVT_AIR && ev->subtype == cf) ok = true;
            else ok = (units_tile_fog(w, cf, (int)floorf(ev->wx), (int)floorf(ev->wy)) == FOG_VISIBLE);
        }
        if (ok) {
            n->pending_audio[n->pending_audio_count++] = *ev;
        }
    }
}

static void net_host_send_unit_paths(net_session_t* n, const unit_world_t* w, uint8_t cf) {
    if (!n || !w || n->peer_sock < 0) return;
    if (n->send_len > NET_BACKPRESSURE_LIMIT) return;
    uint16_t changed_ids[MAX_UNITS];
    uint16_t changed_sigs[MAX_UNITS];
    int changed_n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        if (!u->active || u->faction != cf || u->state != UNIT_STATE_MOVING || u->wp_count == 0u || u->wp_idx >= u->wp_count) {
            n->prev_wp_sig[i] = 0u;
            continue;
        }
        const astar_wp_t* last = &u->wps[u->wp_count - 1u];
        uint32_t h = (uint32_t)u->wp_count * 2654435761u
                   ^ ((uint32_t)(uint16_t)u->goal_tx << 16)
                   ^ (uint32_t)(uint16_t)u->goal_ty
                   ^ ((uint32_t)(uint16_t)quant_pos64(last->x) * 40503u)
                   ^ ((uint32_t)(uint16_t)quant_pos64(last->y) * 65521u);
        uint16_t sig = (uint16_t)((h ^ (h >> 16)) & 0xFFFFu);
        if (sig == 0u) sig = 1u;
        if (sig != n->prev_wp_sig[i]) {
            changed_ids[changed_n] = (uint16_t)i;
            changed_sigs[changed_n] = sig;
            changed_n++;
        }
    }
    if (changed_n <= 0) return;

    net_wr_t wr = { n->scratch_frame, 0u, (uint32_t)sizeof(n->scratch_frame), false };
    int cap_n = (changed_n > 128) ? 128 : changed_n;
    wr_u16(&wr, (uint16_t)cap_n);
    for (int k = 0; k < cap_n; k++) {
        uint16_t id = changed_ids[k];
        const unit_t* u = &w->units[id];
        int rem = (int)u->wp_count - (int)u->wp_idx;
        if (rem < 0) rem = 0;
        int out_n = (rem <= 16) ? rem : 16;
        wr_u16(&wr, id);
        wr_u8(&wr, (uint8_t)out_n);
        for (int p = 0; p < out_n; p++) {
            int src_idx = (out_n == rem) ? ((int)u->wp_idx + p)
                        : ((p == out_n - 1) ? ((int)u->wp_count - 1)
                                            : ((int)u->wp_idx + (p * (rem - 1)) / (out_n - 1)));
            wr_i16(&wr, quant_pos64(u->wps[src_idx].x));
            wr_i16(&wr, quant_pos64(u->wps[src_idx].y));
        }
    }
    if (!wr.err && net_send_frame(n, NET_MSG_UNIT_PATHS, n->scratch_frame, wr.pos)) {
        for (int k = 0; k < cap_n; k++) {
            n->prev_wp_sig[changed_ids[k]] = changed_sigs[k];
        }
    }
}

static void net_host_send_snapshot(
    net_session_t* n, const map_t* m, const unit_world_t* w, const campaign_t* c, uint32_t sim_tick)
{
    if (!n || !m || !w || !c || n->peer_sock < 0) return;
    if (n->send_len > NET_BACKPRESSURE_LIMIT) return; /* backpressure skip without mutating baselines */

    uint8_t hf = n->lobby.host_faction & 1u;
    uint8_t cf = (hf == 0u) ? 1u : 0u;

    net_wr_t wr = { n->scratch_frame, 0u, (uint32_t)sizeof(n->scratch_frame), false };

    /* 1. Header */
    wr_u32(&wr, sim_tick);
    wr_f32(&wr, c->mission_time);
    wr_u8(&wr, w->weather.kind);
    wr_i16(&wr, (int16_t)lroundf(m->temperature_c * 10.0f));
    wr_u8(&wr, clamp_u8_pct(m->freeze_level * 255.0f));
    wr_u8(&wr, clamp_u8_pct(w->weather.lightning_flash * 255.0f));
    wr_u16(&wr, clamp_u16_f(w->air_cd[cf] * 100.0f));
    wr_u32(&wr, w->kia_by_faction[0]);
    wr_u32(&wr, w->kia_by_faction[1]);

    /* 2. Client's own economy + strict FOW enemy HQ objective summary */
    const faction_econ_t* ce = &c->econ[cf];
    wr_f32(&wr, ce->req);
    wr_f32(&wr, ce->req_rate);
    wr_u16(&wr, (uint16_t)ce->pop_cap);
    wr_i16(&wr, ce->rally_tx);
    wr_i16(&wr, ce->rally_ty);
    wr_u8(&wr, (uint8_t)ce->hq_bldg_id);
    wr_u8(&wr, (uint8_t)ce->barracks_bldg_id);
    wr_u8(&wr, (uint8_t)ce->tank_factory_bldg_id);
    wr_u8(&wr, ce->prod_split ? 1u : 0u);
    wr_prod_q(&wr, ce->queue, ce->queue_count, ce->build_timer, ce->build_total);
    wr_prod_q(&wr, ce->barracks_q.items, ce->barracks_q.count, ce->barracks_q.timer, ce->barracks_q.total);
    wr_prod_q(&wr, ce->tank_q.items, ce->tank_q.count, ce->tank_q.timer, ce->tank_q.total);

    int ehq_id = c->econ[hf].hq_bldg_id;
    const building_t* ehq = (ehq_id >= 0 && ehq_id < m->building_count) ? &m->buildings[ehq_id] : NULL;
    bool ehq_known = (ehq != NULL) && (!w->fog_enabled || units_bldg_fog(w, cf, ehq) != FOG_UNEXPLORED);
    wr_u8(&wr, ehq_known ? 1u : 0u);
    wr_f32(&wr, ehq_known ? ehq->hp : 0.0f);
    wr_f32(&wr, ehq_known ? ehq->hp_max : 0.0f);

    /* 3. Unit removals & quantized FOW-filtered delta updates */
    uint16_t rem_ids[MAX_UNITS];
    int rem_n = 0;
    net_unit_snap_t upd[MAX_UNITS];
    int upd_n = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        const unit_t* u = &w->units[i];
        bool vis = u->active &&
                   (u->faction == cf || !w->fog_enabled ||
                    units_tile_fog(w, cf, (int)floorf(u->x), (int)floorf(u->y)) == FOG_VISIBLE);
        if (!vis) {
            if (n->prev_unit_sent[i]) {
                rem_ids[rem_n++] = (uint16_t)i;
                n->prev_unit_sent[i] = false;
            }
        } else {
            net_unit_snap_t cur = make_unit_snap(i, u);
            if (!n->prev_unit_sent[i] || memcmp(&cur, &n->prev_units[i], sizeof(cur)) != 0) {
                upd[upd_n++] = cur;
                n->prev_units[i] = cur;
                n->prev_unit_sent[i] = true;
            }
        }
    }
    wr_u16(&wr, (uint16_t)rem_n);
    for (int i = 0; i < rem_n; i++) wr_u16(&wr, rem_ids[i]);
    wr_u16(&wr, (uint16_t)upd_n);
    for (int i = 0; i < upd_n; i++) wr_unit_snap(&wr, &upd[i]);

    /* 4. Building deltas (strict wire-level FOW honesty) */
    net_bldg_snap_t b_upd[MAP_MAX_BUILDINGS];
    int b_upd_n = 0;
    for (int b = 0; b < m->building_count && b < MAP_MAX_BUILDINGS; b++) {
        const building_t* bl = &m->buildings[b];
        uint8_t bfog = w->fog_enabled ? units_bldg_fog(w, cf, bl) : FOG_VISIBLE;
        if (bl->faction != cf && bfog == FOG_UNEXPLORED) continue;
        uint16_t raw_hp = clamp_u16_f(bl->hp);
        uint16_t raw_max = clamp_u16_f(bl->hp_max);
        bool live_hp = (bl->faction == cf) || (bl->kind == BLDG_HQ) || (bfog == FOG_VISIBLE) || (!bl->active);
        if (live_hp) n->bldg_vis_hp[b] = raw_hp;

        net_bldg_snap_t bs;
        bs.id = (uint8_t)b;
        bs.active = bl->active ? 1u : 0u;
        bs.hp_q = live_hp ? raw_hp : n->bldg_vis_hp[b];
        bs.hp_max_q = raw_max;
        if (bl->occupant_faction == cf || bfog == FOG_VISIBLE) {
            bs.occ_count = bl->occupant_count;
            bs.occ_faction = bl->occupant_faction;
        } else {
            bs.occ_count = 0u;
            bs.occ_faction = (uint8_t)DEPOT_FACTION_NEUTRAL;
        }
        if (!n->prev_bldg_sent[b] || memcmp(&bs, &n->prev_bldgs[b], sizeof(bs)) != 0) {
            b_upd[b_upd_n++] = bs;
            n->prev_bldgs[b] = bs;
            n->prev_bldg_sent[b] = true;
        }
    }
    wr_u16(&wr, (uint16_t)b_upd_n);
    for (int i = 0; i < b_upd_n; i++) {
        wr_u8(&wr, b_upd[i].id);
        wr_u8(&wr, b_upd[i].active);
        wr_u8(&wr, b_upd[i].occ_count);
        wr_u8(&wr, b_upd[i].occ_faction);
        wr_u16(&wr, b_upd[i].hp_q);
        wr_u16(&wr, b_upd[i].hp_max_q);
    }

    /* 5. Dirty tile deltas (FOW-gated until tile becomes explored) */
    if (m->generation != n->last_sent_map_gen || m->visual_gen != n->last_sent_visual_gen) {
        n->tiles_dirty = true;
        n->last_sent_map_gen = m->generation;
        n->last_sent_visual_gen = m->visual_gen;
    }
    uint16_t tile_idx[2048];
    int tile_n = 0;
    bool any_hidden_dirty = false;
    if (n->tiles_dirty) {
        int ncells = m->w * m->h;
        for (int idx = 0; idx < ncells; idx++) {
            bool diff = (m->terrain[idx] != n->prev_terrain[idx]) ||
                        (m->prop_kind[idx] != n->prev_prop_kind[idx]) ||
                        (m->prop_hp[idx] != n->prev_prop_hp[idx]) ||
                        (m->ice_broken[idx] != n->prev_ice[idx]) ||
                        (m->scrap[idx] != n->prev_scrap[idx]);
            if (!diff) continue;
            int tx = idx % m->w, ty = idx / m->w;
            if (w->fog_enabled && units_tile_fog(w, cf, tx, ty) == FOG_UNEXPLORED) {
                any_hidden_dirty = true;
                continue;
            }
            if (tile_n < 2048) {
                tile_idx[tile_n++] = (uint16_t)idx;
                n->prev_terrain[idx] = m->terrain[idx];
                n->prev_prop_kind[idx] = m->prop_kind[idx];
                n->prev_prop_hp[idx] = m->prop_hp[idx];
                n->prev_ice[idx] = m->ice_broken[idx];
                n->prev_scrap[idx] = m->scrap[idx];
                n->prev_tile_fog_seen[idx] = 1u;
            } else {
                any_hidden_dirty = true;
            }
        }
        n->tiles_dirty = any_hidden_dirty;
    }
    wr_u16(&wr, (uint16_t)tile_n);
    for (int i = 0; i < tile_n; i++) {
        uint16_t idx = tile_idx[i];
        wr_u16(&wr, idx);
        wr_u8(&wr, m->terrain[idx]);
        wr_u8(&wr, m->prop_kind[idx]);
        wr_u8(&wr, m->prop_hp[idx]);
        wr_u8(&wr, m->ice_broken[idx]);
        wr_u8(&wr, m->scrap[idx]);
    }

    /* 6. New FOW-filtered tracers */
    tracer_t t_out[96];
    int t_out_n = 0;
    int t_new = w->tracer_head - n->last_tracer_head;
    if (t_new < 0) t_new += UNIT_MAX_TRACERS;
    if (t_new > w->tracer_count) t_new = w->tracer_count;
    if (t_new > 96) t_new = 96;
    for (int k = 0; k < t_new; k++) {
        int ti = (w->tracer_head - t_new + k + UNIT_MAX_TRACERS) % UNIT_MAX_TRACERS;
        const tracer_t* tr = &w->tracers[ti];
        if (tr->life <= 0.0f) continue;
        bool vis = (tr->faction == cf) || !w->fog_enabled ||
                   units_tile_fog(w, cf, (int)floorf(tr->x0), (int)floorf(tr->y0)) == FOG_VISIBLE ||
                   units_tile_fog(w, cf, (int)floorf(tr->x1), (int)floorf(tr->y1)) == FOG_VISIBLE;
        if (vis && t_out_n < 96) t_out[t_out_n++] = *tr;
    }
    n->last_tracer_head = w->tracer_head;
    n->last_tracer_count = w->tracer_count;
    wr_u16(&wr, (uint16_t)t_out_n);
    for (int i = 0; i < t_out_n; i++) {
        wr_i16(&wr, quant_pos64(t_out[i].x0));
        wr_i16(&wr, quant_pos64(t_out[i].y0));
        wr_i16(&wr, quant_pos64(t_out[i].x1));
        wr_i16(&wr, quant_pos64(t_out[i].y1));
        wr_u16(&wr, clamp_u16_f(t_out[i].max_life * 1000.0f));
        wr_u8(&wr, t_out[i].kind);
        wr_u8(&wr, t_out[i].faction);
    }

    /* 7. New FOW-filtered decals */
    decal_t d_out[64];
    int d_out_n = 0;
    int d_new = w->decal_head - n->last_decal_head;
    if (d_new < 0) d_new += UNIT_MAX_DECALS;
    if (d_new > w->decal_count) d_new = w->decal_count;
    if (d_new > 64) d_new = 64;
    for (int k = 0; k < d_new; k++) {
        int di = (w->decal_head - d_new + k + UNIT_MAX_DECALS) % UNIT_MAX_DECALS;
        const decal_t* d = &w->decals[di];
        uint8_t dfog = w->fog_enabled ? units_tile_fog(w, cf, (int)floorf(d->x), (int)floorf(d->y)) : FOG_VISIBLE;
        bool vis = (d->kind == DECAL_TRACK) ? (d->faction == cf || dfog == FOG_VISIBLE) : (dfog != FOG_UNEXPLORED);
        if (vis && d_out_n < 64) d_out[d_out_n++] = *d;
    }
    n->last_decal_head = w->decal_head;
    n->last_decal_count = w->decal_count;
    wr_u16(&wr, (uint16_t)d_out_n);
    for (int i = 0; i < d_out_n; i++) {
        wr_i16(&wr, quant_pos64(d_out[i].x));
        wr_i16(&wr, quant_pos64(d_out[i].y));
        wr_u8(&wr, d_out[i].kind);
        wr_u8(&wr, d_out[i].dir);
        wr_u8(&wr, d_out[i].faction);
        wr_u8(&wr, d_out[i].terrain);
        wr_u8(&wr, d_out[i].subtype);
    }

    /* 8. New FOW-filtered particles (cap 64) */
    particle_t p_out[64];
    int p_out_n = 0;
    int p_new = w->particle_head - n->last_particle_head;
    if (p_new < 0) p_new += UNIT_MAX_PARTICLES;
    if (p_new > w->particle_count) p_new = w->particle_count;
    if (p_new > 64) p_new = 64;
    for (int k = 0; k < p_new; k++) {
        int pi = (w->particle_head - p_new + k + UNIT_MAX_PARTICLES) % UNIT_MAX_PARTICLES;
        const particle_t* pt = &w->particles[pi];
        if (pt->life <= 0.0f) continue;
        if (!w->fog_enabled || units_tile_fog(w, cf, (int)floorf(pt->x), (int)floorf(pt->y)) == FOG_VISIBLE) {
            if (p_out_n < 64) p_out[p_out_n++] = *pt;
        }
    }
    n->last_particle_head = w->particle_head;
    n->last_particle_count = w->particle_count;
    wr_u16(&wr, (uint16_t)p_out_n);
    for (int i = 0; i < p_out_n; i++) {
        wr_i16(&wr, quant_pos64(p_out[i].x));
        wr_i16(&wr, quant_pos64(p_out[i].y));
        wr_i16(&wr, quant_pos64(p_out[i].z));
        wr_i16(&wr, quant_pos64(p_out[i].vx));
        wr_i16(&wr, quant_pos64(p_out[i].vy));
        wr_i16(&wr, quant_pos64(p_out[i].vz));
        wr_u16(&wr, clamp_u16_f(p_out[i].max_life * 1000.0f));
        wr_u8(&wr, p_out[i].kind);
        wr_u32(&wr, p_out[i].color);
    }

    /* 9. Pending FOW-filtered audio events (cap 32) */
    wr_u8(&wr, (uint8_t)n->pending_audio_count);
    for (int i = 0; i < n->pending_audio_count; i++) {
        const audio_event_t* ev = &n->pending_audio[i];
        wr_i16(&wr, quant_pos64(ev->wx));
        wr_i16(&wr, quant_pos64(ev->wy));
        wr_u8(&wr, ev->kind);
        wr_u8(&wr, ev->subtype);
        wr_u8(&wr, ev->flag);
        wr_u8(&wr, ev->intensity);
    }
    n->pending_audio_count = 0;

    /* 10. Active FOW-filtered airstrikes */
    int as_n = 0;
    const airstrike_t* as_list[MAX_AIRSTRIKES];
    for (int a = 0; a < MAX_AIRSTRIKES; a++) {
        const airstrike_t* as = &w->airstrikes[a];
        if (!as->active) continue;
        bool vis = (as->faction == cf) || !w->fog_enabled ||
                   units_tile_fog(w, cf, (int)floorf(as->target_x), (int)floorf(as->target_y)) == FOG_VISIBLE ||
                   units_tile_fog(w, cf, (int)floorf(as->x), (int)floorf(as->y)) == FOG_VISIBLE;
        if (vis) as_list[as_n++] = as;
    }
    wr_u8(&wr, (uint8_t)as_n);
    for (int a = 0; a < as_n; a++) {
        const airstrike_t* as = as_list[a];
        wr_f32(&wr, as->x);
        wr_f32(&wr, as->y);
        wr_f32(&wr, as->target_x);
        wr_f32(&wr, as->target_y);
        wr_f32(&wr, as->warning_timer);
        wr_u8(&wr, as->faction);
        wr_u8(&wr, as->bombs_left);
    }

    if (!wr.err) {
        (void)net_send_frame(n, NET_MSG_SNAPSHOT, n->scratch_frame, wr.pos);
    }
}

void net_host_step(
    net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c,
    astar_ctx_t* astar, path_queue_t* q, float real_dt, uint32_t sim_tick)
{
    if (!n || n->role != NET_ROLE_HOST) return;
    if (real_dt < 0.0f) real_dt = 0.0f;
    n->clock_sec += real_dt;
    net_age_chat(n, real_dt);

    if (n->peer_sock < 0) return;

    uint8_t hf = n->lobby.host_faction & 1u;
    uint8_t cf = (hf == 0u) ? 1u : 0u;
    if (m && w && c) {
        int ehq_id = c->econ[cf].hq_bldg_id;
        if (ehq_id >= 0 && ehq_id < m->building_count) {
            const building_t* ehq = &m->buildings[ehq_id];
            n->enemy_hq_known = !w->fog_enabled || units_bldg_fog(w, hf, ehq) != FOG_UNEXPLORED;
            n->enemy_hq_hp = n->enemy_hq_known ? ehq->hp : 0.0f;
            n->enemy_hq_hp_max = n->enemy_hq_known ? ehq->hp_max : 0.0f;
        }
        net_host_capture_audio(n, w, cf);
    }

    (void)net_flush(n);
    n->since_rx_sec += real_dt;
    n->ping_timer += real_dt;
    if (n->ping_timer >= 1.0f) {
        n->ping_timer = 0.0f;
        net_send_ping(n);
    }
    if (n->since_rx_sec >= 10.0f) {
        net_host_drop_peer_only(n, "OPPONENT TIMED OUT");
        return;
    }

    uint8_t mtype = 0u;
    uint32_t plen = 0u;
    for (int iter = 0; iter < 32 && n->peer_sock >= 0; iter++) {
        int rc = net_recv_frame(n, &mtype, n->scratch_frame, sizeof(n->scratch_frame), &plen);
        if (rc <= 0) break;
        if (mtype == NET_MSG_CMD && n->state == NET_STATE_IN_MATCH) {
            net_cmd_t cmd;
            if (net_decode_command(n->scratch_frame, plen, &cmd)) {
                cmd.faction = cf; /* enforce authentic client faction */
                (void)net_apply_command(&cmd, m, w, c, astar, q, false);
            }
        } else if (mtype == NET_MSG_CHAT) {
            net_handle_chat_frame(n, n->scratch_frame, plen);
        } else if (mtype == NET_MSG_PING || mtype == NET_MSG_PONG) {
            net_handle_common_ping_pong(n, mtype, n->scratch_frame, plen);
        } else if (mtype == NET_MSG_BYE) {
            net_host_drop_peer_only(n, "OPPONENT LEFT MATCH");
            return;
        }
    }

    if (n->state == NET_STATE_IN_MATCH && n->peer_sock >= 0 && m && w && c) {
        net_host_send_unit_paths(n, w, cf);
        n->snap_accum += real_dt;
        if (n->snap_accum >= 0.05f) {
            n->snap_accum -= 0.05f;
            if (n->snap_accum > 0.05f) n->snap_accum = 0.05f;
            net_host_send_snapshot(n, m, w, c, sim_tick);
        }
    }
}

static void net_client_apply_snapshot(
    net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c,
    const uint8_t* payload, uint32_t plen)
{
    if (!n || !m || !w || !c || !payload || plen < 28u) return;
    net_rd_t rd = { payload, 0u, plen, false };

    (void)rd_u32(&rd); /* sim_tick */
    c->mission_time = rd_f32(&rd);
    w->weather.kind = rd_u8(&rd);
    m->temperature_c = (float)rd_i16(&rd) * 0.1f;
    m->freeze_level = (float)rd_u8(&rd) / 255.0f;
    w->weather.lightning_flash = (float)rd_u8(&rd) / 255.0f;
    uint8_t lf = n->local_faction & 1u;
    w->air_cd[lf] = (float)rd_u16(&rd) * 0.01f;
    w->kia_by_faction[0] = rd_u32(&rd);
    w->kia_by_faction[1] = rd_u32(&rd);
    c->player_kia = w->kia_by_faction[lf];
    c->enemy_kia = w->kia_by_faction[lf ^ 1u];

    faction_econ_t* ce = &c->econ[lf];
    ce->req = rd_f32(&rd);
    ce->req_rate = rd_f32(&rd);
    ce->pop_cap = (int)rd_u16(&rd);
    ce->rally_tx = rd_i16(&rd);
    ce->rally_ty = rd_i16(&rd);
    ce->hq_bldg_id = (int8_t)rd_u8(&rd);
    ce->barracks_bldg_id = (int8_t)rd_u8(&rd);
    ce->tank_factory_bldg_id = (int8_t)rd_u8(&rd);
    ce->prod_split = rd_u8(&rd) != 0u;
    rd_prod_q(&rd, ce->queue, &ce->queue_count, &ce->build_timer, &ce->build_total);
    rd_prod_q(&rd, ce->barracks_q.items, &ce->barracks_q.count, &ce->barracks_q.timer, &ce->barracks_q.total);
    rd_prod_q(&rd, ce->tank_q.items, &ce->tank_q.count, &ce->tank_q.timer, &ce->tank_q.total);

    n->enemy_hq_known = rd_u8(&rd) != 0u;
    n->enemy_hq_hp = rd_f32(&rd);
    n->enemy_hq_hp_max = rd_f32(&rd);
    if (rd.err) return;

    /* Prepare smooth interpolation window from last rendered positions */
    if (n->interp_elapsed > 0.005f) {
        float dt = n->interp_elapsed;
        if (dt < 0.03f) dt = 0.03f;
        if (dt > 0.12f) dt = 0.12f;
        n->interp_dt = dt;
    }
    n->interp_elapsed = 0.0f;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active) {
            n->interp[i].prev_x = w->units[i].x;
            n->interp[i].prev_y = w->units[i].y;
        }
    }

    /* Unit removals */
    uint16_t rem_n = rd_u16(&rd);
    if (rd.err || rem_n > MAX_UNITS) return;
    for (uint16_t i = 0u; i < rem_n; i++) {
        uint16_t id = rd_u16(&rd);
        if (id < MAX_UNITS) {
            w->units[id].active = false;
            w->units[id].selected = false;
            w->units[id].wp_count = 0u;
            n->interp[id].valid = false;
        }
    }

    /* Unit updates */
    uint16_t upd_n = rd_u16(&rd);
    if (rd.err || upd_n > MAX_UNITS) return;
    for (uint16_t i = 0u; i < upd_n; i++) {
        net_unit_snap_t s;
        rd_unit_snap(&rd, &s);
        if (rd.err) return;
        if (s.id >= MAX_UNITS) continue;
        unit_t* u = &w->units[s.id];
        bool was_active = u->active;
        bool was_sel = was_active && u->selected && u->faction == lf;
        float nx = (float)s.x_q / 64.0f;
        float ny = (float)s.y_q / 64.0f;

        u->active = true;
        u->selected = was_sel && (s.faction == lf);
        u->kind = s.kind;
        u->faction = s.faction;
        u->facing = s.facing;
        u->vx = (float)s.vx_q / 64.0f;
        u->vy = (float)s.vy_q / 64.0f;
        u->hp = (float)s.hp;
        u->hp_max = (float)s.hp_max;
        u->ammo = s.ammo;
        u->ammo_max = s.ammo_max;
        u->xp = s.xp;
        u->state = (uint8_t)(s.packed_flags & 3u);
        u->psych_state = (uint8_t)((s.packed_flags >> 2) & 3u);
        u->rank = (uint8_t)((s.packed_flags >> 4) & 3u);
        u->retreating = (s.packed_flags & 0x40u) != 0u;
        u->garrison_bldg = (s.packed_flags & 0x80u) ? s.garrison_bldg : -1;
        u->supply = (float)s.supply_pct;
        u->morale = (float)s.morale_pct;
        u->suppression = (float)s.supp_pct;
        u->anim_phase = (float)s.anim_q * 0.25f;
        u->heal_fx_timer = s.heal_flag ? 0.35f : 0.0f;
        if (u->state != UNIT_STATE_MOVING) u->wp_count = 0u;

        net_unit_interp_t* ip = &n->interp[s.id];
        float dx = nx - ip->prev_x, dy = ny - ip->prev_y;
        if (!was_active || !ip->valid || u->garrison_bldg >= 0 || (dx * dx + dy * dy) > 9.0f) {
            ip->prev_x = nx;
            ip->prev_y = ny;
            u->x = nx;
            u->y = ny;
        }
        ip->curr_x = nx;
        ip->curr_y = ny;
        ip->valid = true;
    }

    int act_cnt = 0;
    for (int i = 0; i < MAX_UNITS; i++) {
        if (w->units[i].active) act_cnt++;
    }
    w->active_count = act_cnt;

    /* Building deltas */
    uint16_t b_n = rd_u16(&rd);
    if (rd.err || b_n > MAP_MAX_BUILDINGS) return;
    bool bldg_collapsed = false;
    for (uint16_t i = 0u; i < b_n; i++) {
        uint8_t bid = rd_u8(&rd);
        uint8_t act = rd_u8(&rd);
        uint8_t oc = rd_u8(&rd);
        uint8_t ofac = rd_u8(&rd);
        uint16_t hp = rd_u16(&rd);
        uint16_t hpm = rd_u16(&rd);
        if (rd.err) return;
        if ((int)bid < m->building_count) {
            building_t* bl = &m->buildings[bid];
            bool was_act = bl->active;
            bl->active = act != 0u;
            bl->occupant_count = oc;
            bl->occupant_faction = ofac;
            bl->hp = (float)hp;
            bl->hp_max = (float)hpm;
            if (was_act && !bl->active) {
                bldg_collapsed = true;
                for (int dy = 0; dy < (int)bl->h; dy++) {
                    for (int dx = 0; dx < (int)bl->w; dx++) {
                        int nx = (int)bl->tx + dx, ny = (int)bl->ty + dy;
                        if (map_in_bounds(m, nx, ny)) m->bldg_at[ny * m->w + nx] = -1;
                    }
                }
            }
        }
    }

    /* Tile deltas */
    uint16_t t_n = rd_u16(&rd);
    if (rd.err) return;
    int ncells = m->w * m->h;
    for (uint16_t i = 0u; i < t_n; i++) {
        uint16_t idx = rd_u16(&rd);
        uint8_t ter = rd_u8(&rd);
        uint8_t pk = rd_u8(&rd);
        uint8_t php = rd_u8(&rd);
        uint8_t ice = rd_u8(&rd);
        uint8_t scr = rd_u8(&rd);
        if (rd.err) return;
        if ((int)idx < ncells) {
            m->terrain[idx] = ter;
            m->prop_kind[idx] = pk;
            m->prop_hp[idx] = php;
            m->ice_broken[idx] = ice;
            m->scrap[idx] = scr;
        }
    }
    if (t_n > 0u || bldg_collapsed) {
        m->generation++;
    }

    /* Tracers */
    uint16_t tr_n = rd_u16(&rd);
    if (rd.err) return;
    for (uint16_t i = 0u; i < tr_n; i++) {
        int16_t x0 = rd_i16(&rd), y0 = rd_i16(&rd), x1 = rd_i16(&rd), y1 = rd_i16(&rd);
        uint16_t ml_ms = rd_u16(&rd);
        uint8_t tk = rd_u8(&rd), tf = rd_u8(&rd);
        if (rd.err) return;
        float ml = (ml_ms > 0u) ? ((float)ml_ms * 0.001f) : 0.12f;
        tracer_t* tr = &w->tracers[w->tracer_head];
        w->tracer_head = (w->tracer_head + 1) % UNIT_MAX_TRACERS;
        if (w->tracer_count < UNIT_MAX_TRACERS) w->tracer_count++;
        *tr = (tracer_t){
            .x0 = (float)x0 / 64.0f, .y0 = (float)y0 / 64.0f,
            .x1 = (float)x1 / 64.0f, .y1 = (float)y1 / 64.0f,
            .life = ml, .max_life = ml, .kind = tk, .faction = tf
        };
    }

    /* Decals */
    uint16_t dc_n = rd_u16(&rd);
    if (rd.err) return;
    for (uint16_t i = 0u; i < dc_n; i++) {
        int16_t dx = rd_i16(&rd), dy = rd_i16(&rd);
        uint8_t dk = rd_u8(&rd), dd = rd_u8(&rd), df = rd_u8(&rd), dt = rd_u8(&rd), ds = rd_u8(&rd);
        if (rd.err) return;
        decal_t* d = &w->decals[w->decal_head];
        w->decal_head = (w->decal_head + 1) % UNIT_MAX_DECALS;
        if (w->decal_count < UNIT_MAX_DECALS) w->decal_count++;
        *d = (decal_t){
            .x = (float)dx / 64.0f, .y = (float)dy / 64.0f,
            .age = 0.0f, .smoke_timer = 0.0f,
            .kind = dk, .dir = dd, .faction = df, .terrain = dt, .subtype = ds
        };
    }

    /* Particles */
    uint16_t pt_n = rd_u16(&rd);
    if (rd.err) return;
    for (uint16_t i = 0u; i < pt_n; i++) {
        int16_t px = rd_i16(&rd), py = rd_i16(&rd), pz = rd_i16(&rd);
        int16_t vx = rd_i16(&rd), vy = rd_i16(&rd), vz = rd_i16(&rd);
        uint16_t ml_ms = rd_u16(&rd);
        uint8_t pk = rd_u8(&rd);
        uint32_t col = rd_u32(&rd);
        if (rd.err) return;
        float ml = (ml_ms > 0u) ? ((float)ml_ms * 0.001f) : 0.4f;
        particle_t* pt = &w->particles[w->particle_head];
        w->particle_head = (w->particle_head + 1) % UNIT_MAX_PARTICLES;
        if (w->particle_count < UNIT_MAX_PARTICLES) w->particle_count++;
        *pt = (particle_t){
            .x = (float)px / 64.0f, .y = (float)py / 64.0f, .z = (float)pz / 64.0f,
            .vx = (float)vx / 64.0f, .vy = (float)vy / 64.0f, .vz = (float)vz / 64.0f,
            .life = ml, .max_life = ml, .kind = pk, .color = col
        };
    }

    /* Audio events */
    uint8_t au_n = rd_u8(&rd);
    if (rd.err) return;
    for (uint8_t i = 0u; i < au_n; i++) {
        int16_t ax = rd_i16(&rd), ay = rd_i16(&rd);
        uint8_t ak = rd_u8(&rd), asub = rd_u8(&rd), aflg = rd_u8(&rd), aint = rd_u8(&rd);
        if (rd.err) return;
        if (w->audio_event_count < UNIT_MAX_AUDIO_EVENTS) {
            w->audio_events[w->audio_event_count++] = (audio_event_t){
                .wx = (float)ax / 64.0f, .wy = (float)ay / 64.0f,
                .kind = ak, .subtype = asub, .flag = aflg, .intensity = aint
            };
        }
    }

    /* Airstrikes */
    uint8_t as_n = rd_u8(&rd);
    if (rd.err || as_n > MAX_AIRSTRIKES) return;
    memset(w->airstrikes, 0, sizeof(w->airstrikes));
    for (uint8_t a = 0u; a < as_n; a++) {
        airstrike_t* as = &w->airstrikes[a];
        as->active = true;
        as->x = rd_f32(&rd);
        as->y = rd_f32(&rd);
        as->target_x = rd_f32(&rd);
        as->target_y = rd_f32(&rd);
        as->warning_timer = rd_f32(&rd);
        as->faction = rd_u8(&rd);
        as->bombs_left = rd_u8(&rd);
    }

    /* Local client Fog of War computation (0 wire bytes!) */
    units_update_fog(w, m);
}

static void net_client_apply_unit_paths(unit_world_t* w, const uint8_t* payload, uint32_t plen) {
    if (!w || !payload || plen < 2u) return;
    net_rd_t rd = { payload, 0u, plen, false };
    uint16_t cnt = rd_u16(&rd);
    if (rd.err) return;
    for (uint16_t k = 0u; k < cnt; k++) {
        uint16_t id = rd_u16(&rd);
        uint8_t wpn = rd_u8(&rd);
        if (rd.err || wpn > 16u) return;
        if (id < MAX_UNITS) {
            unit_t* u = &w->units[id];
            u->wp_idx = 0u;
            u->wp_count = wpn;
            u->path_fade = 1.0f;
            for (uint8_t p = 0u; p < wpn; p++) {
                u->wps[p].x = (float)rd_i16(&rd) / 64.0f;
                u->wps[p].y = (float)rd_i16(&rd) / 64.0f;
            }
        } else {
            for (uint8_t p = 0u; p < wpn; p++) { (void)rd_i16(&rd); (void)rd_i16(&rd); }
        }
    }
}

void net_client_step(net_session_t* n, map_t* m, unit_world_t* w, campaign_t* c, float real_dt) {
    if (!n || n->role != NET_ROLE_CLIENT) return;
    if (real_dt < 0.0f) real_dt = 0.0f;
    n->clock_sec += real_dt;
    net_age_chat(n, real_dt);

    if (n->peer_sock < 0) return;

    /* Handle non-blocking connect completion */
    if (n->state == NET_STATE_CONNECTING && n->connect_timer >= 0.0f) {
        n->connect_timer += real_dt;
        if (n->connect_timer >= 5.0f) {
            net_disconnect(n, "CONNECTION TIMEOUT");
            return;
        }
        fd_set wfds, efds;
        FD_ZERO(&wfds);
        FD_ZERO(&efds);
        net_os_sock_t os = (net_os_sock_t)n->peer_sock;
        FD_SET(os, &wfds);
        FD_SET(os, &efds);
        struct timeval tv = { 0, 0 };
        int sel = select((int)os + 1, NULL, &wfds, &efds, &tv);
        if (sel > 0) {
            int so_err = 0;
            socklen_t slen = (socklen_t)sizeof(so_err);
            (void)getsockopt(os, SOL_SOCKET, SO_ERROR, (char*)&so_err, &slen);
            if (so_err != 0 || FD_ISSET(os, &efds)) {
                net_disconnect(n, "CONNECTION REFUSED");
                return;
            }
            if (FD_ISSET(os, &wfds)) {
                uint8_t hello[20];
                net_wr_t wr = { hello, 0u, sizeof(hello), false };
                wr_u8(&wr, n->proto_ver_override ? n->proto_ver_override : (uint8_t)NET_PROTO_VERSION);
                wr_bytes(&wr, n->lobby.client_name, NET_CALLSIGN_MAX);
                (void)net_send_frame(n, NET_MSG_HELLO, hello, wr.pos);
                n->connect_timer = -1.0f;
            }
        }
        return;
    }

    (void)net_flush(n);
    n->since_rx_sec += real_dt;
    n->ping_timer += real_dt;
    if (n->state != NET_STATE_CONNECTING && n->ping_timer >= 1.0f) {
        n->ping_timer = 0.0f;
        net_send_ping(n);
    }
    if (n->since_rx_sec >= 10.0f) {
        if (n->state == NET_STATE_IN_MATCH) {
            n->end_reason = NET_END_TIMEOUT;
            n->winner_faction = 255u;
            n->state = NET_STATE_RESULT;
            net_close_sock(&n->peer_sock);
            snprintf(n->status_msg, sizeof(n->status_msg), "CONNECTION TIMED OUT");
        } else {
            net_disconnect(n, "CONNECTION TIMED OUT");
        }
        return;
    }

    uint8_t mtype = 0u;
    uint32_t plen = 0u;
    for (int iter = 0; iter < 32 && n->peer_sock >= 0; iter++) {
        int rc = net_recv_frame(n, &mtype, n->scratch_frame, sizeof(n->scratch_frame), &plen);
        if (rc <= 0) {
            if (rc < 0 && n->state == NET_STATE_IN_MATCH) {
                n->end_reason = NET_END_HOST_QUIT;
                n->winner_faction = 255u;
                n->state = NET_STATE_RESULT;
            }
            break;
        }
        if (mtype == NET_MSG_HELLO_ACK && plen >= 3u + NET_CALLSIGN_MAX) {
            uint8_t accepted = n->scratch_frame[0];
            uint8_t reason = n->scratch_frame[1];
            uint8_t cfac = n->scratch_frame[2];
            if (!accepted) {
                const char* msg = (reason == 1u) ? "VERSION MISMATCH"
                                : ((reason == 2u) ? "LOBBY FULL" : "REJECTED");
                net_disconnect(n, msg);
                break;
            }
            char hname[NET_CALLSIGN_MAX];
            memcpy(hname, n->scratch_frame + 3u, NET_CALLSIGN_MAX);
            hname[NET_CALLSIGN_MAX - 1] = '\0';
            net_sanitize_ascii(n->lobby.host_name, sizeof(n->lobby.host_name), hname, "HOST");
            n->local_faction = (cfac < 2u) ? cfac : 1u;
            n->lobby.host_faction = (n->local_faction == 0u) ? 1u : 0u;
            n->lobby.client_connected = true;
            n->state = NET_STATE_LOBBY;
            snprintf(n->status_msg, sizeof(n->status_msg), "CONNECTED TO %s", n->lobby.host_name);
        } else if (mtype == NET_MSG_LOBBY_STATE && plen >= 8u + 2u * NET_CALLSIGN_MAX) {
            net_rd_t rd = { n->scratch_frame, 0u, plen, false };
            n->lobby.mission_idx = (int)rd_u8(&rd);
            n->lobby.host_faction = rd_u8(&rd) & 1u;
            n->local_faction = (n->lobby.host_faction == 0u) ? 1u : 0u;
            n->lobby.fow_enabled = rd_u8(&rd) != 0u;
            n->lobby.host_ready = rd_u8(&rd) != 0u;
            n->lobby.client_ready = rd_u8(&rd) != 0u;
            n->lobby.client_connected = rd_u8(&rd) != 0u;
            uint16_t hrtt = rd_u16(&rd);
            if (n->lobby.rtt_ms == 0 && hrtt > 0u) n->lobby.rtt_ms = (int)hrtt;
            char hbuf[NET_CALLSIGN_MAX], cbuf[NET_CALLSIGN_MAX];
            rd_bytes(&rd, hbuf, NET_CALLSIGN_MAX);
            rd_bytes(&rd, cbuf, NET_CALLSIGN_MAX);
            hbuf[NET_CALLSIGN_MAX - 1] = '\0';
            cbuf[NET_CALLSIGN_MAX - 1] = '\0';
            net_sanitize_ascii(n->lobby.host_name, sizeof(n->lobby.host_name), hbuf, "HOST");
            net_sanitize_ascii(n->lobby.client_name, sizeof(n->lobby.client_name), cbuf, "PLAYER");
        } else if (mtype == NET_MSG_MAP_INIT && m && w && c) {
            uint8_t cf = 1u;
            if (net_decode_map_init(n->scratch_frame, plen, m, c, w, &cf)) {
                n->local_faction = cf;
                n->map_init_received = true;
                n->enemy_hq_known = !w->fog_enabled;
                n->enemy_hq_hp = 0.0f;
                n->enemy_hq_hp_max = 0.0f;
                memset(n->interp, 0, sizeof(n->interp));
                n->interp_elapsed = 0.0f;
                n->interp_dt = 0.05f;
            }
        } else if (mtype == NET_MSG_MATCH_START && plen >= 5u) {
            net_rd_t rd = { n->scratch_frame, 0u, plen, false };
            n->start_tick = rd_u32(&rd);
            n->local_faction = rd_u8(&rd) & 1u;
            if (n->map_init_received) {
                n->state = NET_STATE_IN_MATCH;
            }
        } else if (mtype == NET_MSG_SNAPSHOT && n->state == NET_STATE_IN_MATCH) {
            net_client_apply_snapshot(n, m, w, c, n->scratch_frame, plen);
        } else if (mtype == NET_MSG_UNIT_PATHS && n->state == NET_STATE_IN_MATCH && w) {
            net_client_apply_unit_paths(w, n->scratch_frame, plen);
        } else if (mtype == NET_MSG_MATCH_END && plen >= 14u) {
            net_rd_t rd = { n->scratch_frame, 0u, plen, false };
            n->winner_faction = rd_u8(&rd);
            n->end_reason = rd_u8(&rd);
            n->end_mission_time = rd_f32(&rd);
            n->end_kia[0] = rd_u32(&rd);
            n->end_kia[1] = rd_u32(&rd);
            n->state = NET_STATE_RESULT;
        } else if (mtype == NET_MSG_RETURN_LOBBY) {
            n->lobby.client_ready = false;
            n->map_init_received = false;
            n->enemy_hq_known = false;
            memset(n->interp, 0, sizeof(n->interp));
            n->state = NET_STATE_LOBBY;
        } else if (mtype == NET_MSG_CHAT) {
            net_handle_chat_frame(n, n->scratch_frame, plen);
        } else if (mtype == NET_MSG_PING || mtype == NET_MSG_PONG) {
            net_handle_common_ping_pong(n, mtype, n->scratch_frame, plen);
        } else if (mtype == NET_MSG_BYE) {
            if (n->state == NET_STATE_RESULT) {
                net_close_sock(&n->peer_sock);
                n->send_len = 0u;
                n->recv_len = 0u;
                n->peer_eof = false;
                n->lobby.client_connected = false;
                snprintf(n->status_msg, sizeof(n->status_msg), "HOST LEFT");
            } else if (n->state == NET_STATE_IN_MATCH) {
                n->end_reason = NET_END_HOST_QUIT;
                n->winner_faction = 255u;
                net_close_sock(&n->peer_sock);
                n->state = NET_STATE_RESULT;
                snprintf(n->status_msg, sizeof(n->status_msg), "HOST LEFT MATCH");
            } else {
                net_disconnect(n, "HOST CLOSED LOBBY");
            }
            break;
        }
    }
}

void net_client_tick_visuals(net_session_t* n, map_t* m, unit_world_t* w, float real_dt) {
    (void)m;
    if (!n || !w || real_dt <= 0.0f) return;
    n->interp_elapsed += real_dt;
    float denom = (n->interp_dt > 0.01f) ? n->interp_dt : 0.05f;
    float t = n->interp_elapsed / denom;
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;

    for (int i = 0; i < MAX_UNITS; i++) {
        unit_t* u = &w->units[i];
        if (!u->active) continue;
        if (n->interp[i].valid && u->garrison_bldg < 0) {
            u->x = n->interp[i].prev_x + (n->interp[i].curr_x - n->interp[i].prev_x) * t;
            u->y = n->interp[i].prev_y + (n->interp[i].curr_y - n->interp[i].prev_y) * t;
        }
        if (u->path_fade > 0.0f) {
            u->path_fade -= real_dt / UNIT_PATH_FADE_SEC;
            if (u->path_fade < 0.0f) u->path_fade = 0.0f;
        }
        if (u->heal_fx_timer > 0.0f) {
            u->heal_fx_timer -= real_dt;
            if (u->heal_fx_timer < 0.0f) u->heal_fx_timer = 0.0f;
        }
    }

    if (w->move_marker_timer > 0.0f) {
        w->move_marker_timer -= real_dt;
        if (w->move_marker_timer < 0.0f) w->move_marker_timer = 0.0f;
    }
    if (w->weather.lightning_flash > 0.0f) {
        w->weather.lightning_flash -= real_dt;
        if (w->weather.lightning_flash < 0.0f) w->weather.lightning_flash = 0.0f;
    }

    /* Advance tracers & particles & decals smoothly at 60 FPS */
    for (int i = 0; i < w->tracer_count; i++) {
        if (w->tracers[i].life > 0.0f) {
            w->tracers[i].life -= real_dt;
            if (w->tracers[i].life < 0.0f) w->tracers[i].life = 0.0f;
        }
    }
    for (int i = 0; i < w->particle_count; i++) {
        particle_t* pt = &w->particles[i];
        if (pt->life > 0.0f) {
            pt->life -= real_dt;
            pt->x += pt->vx * real_dt;
            pt->y += pt->vy * real_dt;
            pt->z += pt->vz * real_dt;
            if (pt->z < 0.0f) pt->z = 0.0f;
            if (pt->life < 0.0f) pt->life = 0.0f;
        }
    }
    for (int i = 0; i < w->decal_count; i++) {
        w->decals[i].age += real_dt;
    }
}

bool net_host_send_match_end(net_session_t* n, uint8_t winner_faction, uint8_t reason, const campaign_t* c) {
    if (!n || n->role != NET_ROLE_HOST) return false;
    n->winner_faction = winner_faction;
    n->end_reason = reason;
    n->end_mission_time = c ? c->mission_time : 0.0f;
    n->end_kia[0] = c ? c->player_kia : 0u;
    n->end_kia[1] = c ? c->enemy_kia : 0u;
    n->state = NET_STATE_RESULT;
    if (n->peer_sock < 0) return true;

    uint8_t buf[16];
    net_wr_t wr = { buf, 0u, sizeof(buf), false };
    wr_u8(&wr, winner_faction);
    wr_u8(&wr, reason);
    wr_f32(&wr, n->end_mission_time);
    wr_u32(&wr, n->end_kia[0]);
    wr_u32(&wr, n->end_kia[1]);
    if (wr.err) return false;
    return net_send_frame(n, NET_MSG_MATCH_END, buf, wr.pos);
}

bool net_host_return_to_lobby(net_session_t* n) {
    if (!n || n->role != NET_ROLE_HOST) return false;
    n->lobby.host_ready = true;
    n->lobby.client_ready = false;
    n->enemy_hq_known = false;
    n->enemy_hq_hp = 0.0f;
    n->enemy_hq_hp_max = 0.0f;
    net_reset_match_baselines(n, NULL, NULL);
    n->state = NET_STATE_LOBBY;
    if (n->peer_sock >= 0) {
        (void)net_send_frame(n, NET_MSG_RETURN_LOBBY, NULL, 0u);
        (void)net_host_send_lobby_state(n);
    }
    return true;
}
