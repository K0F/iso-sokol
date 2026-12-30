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

void net_disconnect(net_session_t* n, const char* status_msg) {
    if (!n) return;
    if (n->peer_sock >= 0 && n->state != NET_STATE_DISCONNECTED && n->state != NET_STATE_IDLE) {
        (void)net_send_frame(n, NET_MSG_BYE, NULL, 0u);
        (void)net_flush(n);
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
    n->state = NET_STATE_DISCONNECTED;
    if (status_msg && status_msg[0]) {
        net_sanitize_ascii(n->status_msg, sizeof(n->status_msg), status_msg, "DISCONNECTED");
    }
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
    } else if (n->listen_sock >= 0) {
        n->state = NET_STATE_LOBBY;
    } else {
        n->state = NET_STATE_DISCONNECTED;
    }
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
            if (n->role == NET_ROLE_HOST) net_host_drop_peer_only(n, "OPPONENT DISCONNECTED");
            else net_disconnect(n, "CONNECTION LOST");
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
            if (n->role == NET_ROLE_HOST) net_host_drop_peer_only(n, "OPPONENT DISCONNECTED");
            else net_disconnect(n, "CONNECTION LOST");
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
            if (n->role == NET_ROLE_HOST) net_host_drop_peer_only(n, "OPPONENT DISCONNECTED");
            else net_disconnect(n, "CONNECTION CLOSED");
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
        if (n->role == NET_ROLE_HOST) net_host_drop_peer_only(n, "PROTOCOL ERROR");
        else net_disconnect(n, "PROTOCOL ERROR");
        return -1;
    }
    uint32_t total = 5u + plen;
    if (n->recv_len < total) {
        if (!n->peer_eof && !net_pump_recv(n)) return -1;
        if (n->recv_len < total) {
            if (n->peer_eof) {
                if (n->role == NET_ROLE_HOST) net_host_drop_peer_only(n, "OPPONENT DISCONNECTED");
                else net_disconnect(n, "CONNECTION CLOSED");
                return -1;
            }
            return 0;
        }
    }
    if (plen > max_len) {
        if (n->role == NET_ROLE_HOST) net_host_drop_peer_only(n, "FRAME TOO LARGE");
        else net_disconnect(n, "FRAME TOO LARGE");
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
    n->snap_accum = 0.05f; /* send first full snapshot immediately */
    n->enemy_hq_known = !w->fog_enabled;
    return true;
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
            } else if (mtype == NET_MSG_PING || mtype == NET_MSG_PONG) {
                net_handle_common_ping_pong(n, mtype, n->scratch_frame, plen);
            } else if (mtype == NET_MSG_BYE) {
                net_disconnect(n, "HOST CLOSED LOBBY");
                break;
            }
        }
    }
}
