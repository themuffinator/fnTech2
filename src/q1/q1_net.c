/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/q1_net.h"
#include "q1/h2_defs.h"
#include "q1/qw_defs.h"
#include "q1/hw_defs.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/zone.h"
#include "system/system.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET q1_os_sock_t;
#define Q1_INVALID_SOCK ((intptr_t)INVALID_SOCKET)
#define Q1_TO_OS_SOCK(s) ((SOCKET)(s))
#define Q1_CLOSE_SOCK(s) closesocket((SOCKET)(s))
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
typedef int q1_os_sock_t;
#define Q1_INVALID_SOCK ((intptr_t)-1)
#define Q1_TO_OS_SOCK(s) ((int)(s))
#define Q1_CLOSE_SOCK(s) close((int)(s))
#endif

#define Q1_MAX_QSOCKETS         64
#define Q1_LOOP_BUF_CAPACITY    (Q1_MAX_MSGLEN * 4)
#define Q1_LOOP_HDR_SIZE        5

static q1_qsocket_t  q1_sockets[Q1_MAX_QSOCKETS];
static q1_qsocket_t *q1_loop_pending_server;
static q1_qsocket_t *q1_relay_pending_servers[Q1_MAX_QSOCKETS];
static int           q1_relay_pending_count;
static q1_qsocket_t *q1_udp_pending_servers[Q1_MAX_QSOCKETS];
static int           q1_udp_pending_count;
static const q1_net_relay_ops_t *q1_relay_ops;
static intptr_t      q1_udp_accept_sock = Q1_INVALID_SOCK;
static bool          q1_udp_listening;
static int           q1_udp_listen_port = Q1_DEFAULT_PORT;
static struct in_addr q1_udp_bind_addr;
static cvar_t       *q1_sv_natfix;
static cvar_t       *q1_rcon_password;
static cvar_t       *q1_sv_password;
static cvar_t       *q1_cl_password;
static q1_net_rcon_exec_t q1_rcon_exec_fn;
static bool          q1_net_initialized;

/* Per-source-IP rate limiting for failed OOB rcon authentication attempts (#79) */
#define Q1_RCON_RATELIMIT_SLOTS     32
#define Q1_RCON_FAIL_WINDOW_SEC     5.0
#define Q1_RCON_MAX_FAILS_PER_WIN   3

typedef struct {
    uint32_t    addr_be;
    double      window_start;
    int         fail_count;
} q1_rcon_fail_slot_t;

static q1_rcon_fail_slot_t q1_rcon_fail_slots[Q1_RCON_RATELIMIT_SLOTS];

static bool Q1_NET_ConstantTimeEqual(const char *a, const char *b)
{
    if (!a || !b) {
        return false;
    }
    size_t la = strlen(a);
    size_t lb = strlen(b);
    size_t max_len = (la > lb) ? la : lb;
    unsigned char diff = (unsigned char)(la != lb);
    for (size_t i = 0; i < max_len; i++) {
        unsigned char ca = (i < la) ? (unsigned char)a[i] : 0u;
        unsigned char cb = (i < lb) ? (unsigned char)b[i] : 0u;
        diff |= (unsigned char)(ca ^ cb);
    }
    return diff == 0u;
}

static bool Q1_NET_RconIsRateLimited(uint32_t addr_be, double now)
{
    for (int i = 0; i < Q1_RCON_RATELIMIT_SLOTS; i++) {
        if (q1_rcon_fail_slots[i].addr_be == addr_be) {
            if ((now - q1_rcon_fail_slots[i].window_start) >= Q1_RCON_FAIL_WINDOW_SEC) {
                q1_rcon_fail_slots[i].fail_count = 0;
                q1_rcon_fail_slots[i].window_start = now;
                return false;
            }
            return q1_rcon_fail_slots[i].fail_count >= Q1_RCON_MAX_FAILS_PER_WIN;
        }
    }
    return false;
}

static void Q1_NET_RconRecordFailure(uint32_t addr_be, double now)
{
    int oldest = 0;
    for (int i = 0; i < Q1_RCON_RATELIMIT_SLOTS; i++) {
        if (q1_rcon_fail_slots[i].addr_be == addr_be) {
            if ((now - q1_rcon_fail_slots[i].window_start) >= Q1_RCON_FAIL_WINDOW_SEC) {
                q1_rcon_fail_slots[i].window_start = now;
                q1_rcon_fail_slots[i].fail_count = 1;
            } else {
                q1_rcon_fail_slots[i].fail_count++;
            }
            return;
        }
        if (q1_rcon_fail_slots[i].addr_be == 0u ||
            q1_rcon_fail_slots[i].window_start < q1_rcon_fail_slots[oldest].window_start) {
            oldest = i;
        }
    }
    q1_rcon_fail_slots[oldest].addr_be = addr_be;
    q1_rcon_fail_slots[oldest].window_start = now;
    q1_rcon_fail_slots[oldest].fail_count = 1;
}

static void Q1_NET_RconResetFailure(uint32_t addr_be)
{
    for (int i = 0; i < Q1_RCON_RATELIMIT_SLOTS; i++) {
        if (q1_rcon_fail_slots[i].addr_be == addr_be) {
            q1_rcon_fail_slots[i].addr_be = 0u;
            q1_rcon_fail_slots[i].fail_count = 0;
            q1_rcon_fail_slots[i].window_start = 0.0;
            return;
        }
    }
}

void Q1_NET_SetRconExecutor(q1_net_rcon_exec_t exec_fn)
{
    q1_rcon_exec_fn = exec_fn;
}

bool Q1_NET_ParseRconPacket(const char *payload, size_t len,
                            char *out_pass, size_t pass_sz,
                            char *out_cmd, size_t cmd_sz)
{
    if (out_pass && pass_sz) out_pass[0] = '\0';
    if (out_cmd && cmd_sz) out_cmd[0] = '\0';
    if (!payload || len < 6u) {
        return false;
    }

    /* Trim trailing NUL / CR / LF */
    while (len > 0 && (payload[len - 1] == '\0' || payload[len - 1] == '\n' || payload[len - 1] == '\r')) {
        len--;
    }
    if (len < 6u || Q_strncasecmp(payload, "rcon", 4) != 0 ||
        (payload[4] != ' ' && payload[4] != '\t')) {
        return false;
    }

    size_t pos = 5u;
    while (pos < len && (payload[pos] == ' ' || payload[pos] == '\t')) {
        pos++;
    }
    if (pos >= len) {
        return false;
    }

    size_t pass_start = pos;
    while (pos < len && payload[pos] != ' ' && payload[pos] != '\t') {
        pos++;
    }
    size_t pass_len = pos - pass_start;
    if (pass_len == 0u) {
        return false;
    }
    if (out_pass && pass_sz > 0) {
        size_t copy = (pass_len < pass_sz - 1u) ? pass_len : (pass_sz - 1u);
        memcpy(out_pass, payload + pass_start, copy);
        out_pass[copy] = '\0';
    }

    while (pos < len && (payload[pos] == ' ' || payload[pos] == '\t')) {
        pos++;
    }
    if (pos >= len) {
        return false;
    }

    size_t cmd_len = len - pos;
    if (out_cmd && cmd_sz > 0) {
        size_t copy = (cmd_len < cmd_sz - 1u) ? cmd_len : (cmd_sz - 1u);
        memcpy(out_cmd, payload + pos, copy);
        out_cmd[copy] = '\0';
    }
    return true;
}

static void Q1_NET_SendOOBReply(intptr_t fd, const struct sockaddr_in *to, const char *text)
{
    if (fd == Q1_INVALID_SOCK || !to || !text) {
        return;
    }
    size_t total = strlen(text);
    size_t offset = 0;
    const size_t max_chunk = 1200u;
    do {
        size_t chunk = (total - offset > max_chunk) ? max_chunk : (total - offset);
        byte pkt[5 + 1200 + 1];
        pkt[0] = 0xffu;
        pkt[1] = 0xffu;
        pkt[2] = 0xffu;
        pkt[3] = 0xffu;
        pkt[4] = (byte)'n';
        if (chunk > 0) {
            memcpy(pkt + 5, text + offset, chunk);
        }
        pkt[5 + chunk] = '\0';
        (void)sendto(Q1_TO_OS_SOCK(fd), (const char *)pkt, (int)(5 + chunk), 0,
                     (const struct sockaddr *)to, sizeof(*to));
        offset += chunk;
    } while (offset < total);
}

static void Q1_NET_HandleOOBPacket(intptr_t fd, const struct sockaddr_in *from,
                                   const byte *payload, size_t len, double now)
{
    if (!from || !payload || len < 6u) {
        return;
    }

    char pass[128], cmd[1024];
    if (!Q1_NET_ParseRconPacket((const char *)payload, len, pass, sizeof(pass), cmd, sizeof(cmd))) {
        return;
    }

    cvar_t *pw_cv = q1_rcon_password ? q1_rcon_password : Cvar_FindVar("rcon_password");
    if (!pw_cv || !pw_cv->string || !pw_cv->string[0]) {
        /* Rcon disabled when rcon_password is empty; drop silently to prevent amplification */
        return;
    }

    if (Q1_NET_RconIsRateLimited(from->sin_addr.s_addr, now)) {
        return;
    }

    if (!Q1_NET_ConstantTimeEqual(pass, pw_cv->string)) {
        Q1_NET_RconRecordFailure(from->sin_addr.s_addr, now);
        Q1_NET_SendOOBReply(fd, from, "Bad rcon_password.\n");
        return;
    }

    Q1_NET_RconResetFailure(from->sin_addr.s_addr);

    char reply[4096];
    reply[0] = '\0';
    if (q1_rcon_exec_fn) {
        q1_rcon_exec_fn(cmd, reply, sizeof(reply));
    } else {
        Q_strlcpy(reply, "Rcon command handler unavailable.\n", sizeof(reply));
    }
    if (reply[0]) {
        Q1_NET_SendOOBReply(fd, from, reply);
    }
}
#ifdef _WIN32
static bool          q1_wsa_started;
#endif

static inline uint32_t Q1_ReadBE32(const byte *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void Q1_WriteBE32(byte *p, uint32_t v)
{
    p[0] = (byte)((v >> 24) & 0xffu);
    p[1] = (byte)((v >> 16) & 0xffu);
    p[2] = (byte)((v >> 8)  & 0xffu);
    p[3] = (byte)(v & 0xffu);
}

static inline uint32_t Q1_FloatToU32(float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static double Q1_NET_Time(void)
{
    return (double)Sys_Milliseconds() * 0.001;
}

static bool Q1_NET_WouldBlock(void)
{
#ifdef _WIN32
    int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAECONNRESET || err == WSAEMSGSIZE;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINTR || errno == ECONNREFUSED;
#endif
}

static bool Q1_NET_SetNonBlocking(q1_os_sock_t fd)
{
#ifdef _WIN32
    u_long mode = 1;
    return ioctlsocket(fd, FIONBIO, &mode) == 0;
#else
    int flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0) return false;
    return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
}

static bool Q1_NET_GetBindAddr(struct in_addr *out)
{
    if (!out) return false;
    out->s_addr = htonl(INADDR_ANY);

    cvar_t *net_ip = Cvar_FindVar("net_ip");
    if (!net_ip || !net_ip->string || !net_ip->string[0] ||
        !strcmp(net_ip->string, "0.0.0.0") || !strcmp(net_ip->string, "*")) {
        return false;
    }

    if (!Q_stricmp(net_ip->string, "localhost")) {
        out->s_addr = htonl(INADDR_LOOPBACK);
        return true;
    }

    if (inet_pton(AF_INET, net_ip->string, out) == 1) {
        return out->s_addr != htonl(INADDR_ANY);
    }

    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(net_ip->string, NULL, &hints, &res) == 0 && res) {
        const struct sockaddr_in *sa = (const struct sockaddr_in *)res->ai_addr;
        *out = sa->sin_addr;
        freeaddrinfo(res);
        return out->s_addr != htonl(INADDR_ANY);
    }
    return false;
}

static bool Q1_NET_IsPrivateOrLocalIPv4(uint32_t addr_be)
{
    uint32_t h = ntohl(addr_be);
    uint8_t a = (uint8_t)(h >> 24);
    uint8_t b = (uint8_t)((h >> 16) & 0xffu);
    if (a == 127u) return true;                             /* 127.0.0.0/8 loopback */
    if (a == 10u) return true;                              /* 10.0.0.0/8 RFC1918 */
    if (a == 172u && (b >= 16u && b <= 31u)) return true;   /* 172.16.0.0/12 RFC1918 */
    if (a == 192u && b == 168u) return true;                /* 192.168.0.0/16 RFC1918 */
    if (a == 100u && (b >= 64u && b <= 127u)) return true;  /* 100.64.0.0/10 CGNAT / Tailscale */
    if (a == 169u && b == 254u) return true;                /* 169.254.0.0/16 link-local */
    return false;
}

static intptr_t Q1_NET_OpenUDPSocket(int port, bool bind_net_ip)
{
    q1_os_sock_t fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
    if (fd == INVALID_SOCKET) return Q1_INVALID_SOCK;
#else
    if (fd < 0) return Q1_INVALID_SOCK;
#endif

    if (!Q1_NET_SetNonBlocking(fd)) {
        Q1_CLOSE_SOCK(fd);
        return Q1_INVALID_SOCK;
    }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, (const char *)&opt, sizeof(opt));

    int rcvbuf = 262144;
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, (const char *)&rcvbuf, sizeof(rcvbuf));
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, (const char *)&rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind_net_ip) {
        Q1_NET_GetBindAddr(&addr.sin_addr);
    }
    addr.sin_port = htons((uint16_t)port);

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        Q1_CLOSE_SOCK(fd);
        return Q1_INVALID_SOCK;
    }

    return (intptr_t)fd;
}

static inline int Q1_NET_DefaultPort(void);

static void Q1_NET_FormatServerAddress(const struct sockaddr_in *peer, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;

    struct in_addr chosen;
    chosen.s_addr = htonl(INADDR_ANY);

    if (q1_udp_bind_addr.s_addr != htonl(INADDR_ANY)) {
        chosen = q1_udp_bind_addr;
    } else {
        /* Route-table lookup via UDP connect() (sends zero packets on wire) */
        q1_os_sock_t probe = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
#ifdef _WIN32
        if (probe != INVALID_SOCKET) {
#else
        if (probe >= 0) {
#endif
            struct sockaddr_in target;
            memset(&target, 0, sizeof(target));
            target.sin_family = AF_INET;
            if (peer && peer->sin_addr.s_addr != 0 &&
                peer->sin_addr.s_addr != htonl(INADDR_BROADCAST)) {
                target.sin_addr = peer->sin_addr;
                target.sin_port = peer->sin_port ? peer->sin_port : htons((uint16_t)Q1_NET_DefaultPort());
            } else {
                /* RFC 5737 TEST-NET-1: resolves default route NIC without transmitting */
                inet_pton(AF_INET, "192.0.2.1", &target.sin_addr);
                target.sin_port = htons(53);
            }
            if (connect(probe, (const struct sockaddr *)&target, sizeof(target)) == 0) {
                struct sockaddr_in local;
                socklen_t locallen = sizeof(local);
                memset(&local, 0, sizeof(local));
                if (getsockname(probe, (struct sockaddr *)&local, &locallen) == 0 &&
                    local.sin_addr.s_addr != 0 &&
                    local.sin_addr.s_addr != htonl(INADDR_ANY)) {
                    chosen = local.sin_addr;
                }
            }
            Q1_CLOSE_SOCK(probe);
        }
    }

    if (chosen.s_addr == htonl(INADDR_ANY)) {
        chosen.s_addr = htonl(INADDR_LOOPBACK);
    }

    char ipstr[INET_ADDRSTRLEN];
    if (!inet_ntop(AF_INET, &chosen, ipstr, sizeof(ipstr))) {
        Q_strlcpy(ipstr, "127.0.0.1", sizeof(ipstr));
    }
    Q_snprintf(out, out_size, "%s:%d", ipstr, q1_udp_listen_port);
}

static uint16_t Q1_NET_GetLocalPort(intptr_t sock_fd)
{
    if (sock_fd == Q1_INVALID_SOCK) return 0;
    struct sockaddr_in addr;
    socklen_t addrlen = sizeof(addr);
    memset(&addr, 0, sizeof(addr));
    if (getsockname(Q1_TO_OS_SOCK(sock_fd), (struct sockaddr *)&addr, &addrlen) != 0) {
        return 0;
    }
    return ntohs(addr.sin_port);
}

static void Q1_NET_SockaddrToNetadr(const struct sockaddr_in *sa, netadr_t *out)
{
    memset(out, 0, sizeof(*out));
    out->type = NA_IP;
    out->ip.u32[0] = sa->sin_addr.s_addr;
    out->port = sa->sin_port;
}

static void Q1_NET_NetadrToSockaddr(const netadr_t *adr, struct sockaddr_in *out)
{
    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_addr.s_addr = adr->ip.u32[0];
    out->sin_port = adr->port;
}

static bool Q1_NET_AddrEqual(const netadr_t *a, const netadr_t *b)
{
    return a->type == NA_IP && b->type == NA_IP &&
           a->ip.u32[0] == b->ip.u32[0] && a->port == b->port;
}

static bool Q1_NET_AddrSameHost(const netadr_t *a, const netadr_t *b)
{
    return a->type == NA_IP && b->type == NA_IP &&
           a->ip.u32[0] == b->ip.u32[0];
}

static void Q1_NET_FormatAddr(const netadr_t *adr, char *out, size_t out_size)
{
    if (!out || out_size == 0) return;
    if (adr->type != NA_IP) {
        Q_strlcpy(out, "unknown", out_size);
        return;
    }
    const byte *ip = adr->ip.u8;
    uint16_t port = ntohs(adr->port);
    Q_snprintf(out, out_size, "%u.%u.%u.%u:%u",
               (unsigned)ip[0], (unsigned)ip[1], (unsigned)ip[2], (unsigned)ip[3],
               (unsigned)port);
}

static q1_qsocket_t *Q1_NET_AllocSocket(void)
{
    for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
        if (!q1_sockets[i].in_use) {
            q1_qsocket_t *s = &q1_sockets[i];
            memset(s, 0, sizeof(*s));
            s->in_use = true;
            s->can_send = true;
            s->udp_sock = Q1_INVALID_SOCK;
            s->connect_time = Q1_NET_Time();
            s->last_message_time = s->connect_time;
            return s;
        }
    }
    return NULL;
}

static bool Q1_NET_ResolveHost(const char *host, int default_port, struct sockaddr_in *out)
{
    if (!host || !host[0] || !out) return false;

    char hostbuf[256];
    Q_strlcpy(hostbuf, host, sizeof(hostbuf));

    int port = default_port;
    char *colon = strrchr(hostbuf, ':');
    if (colon) {
        *colon = '\0';
        int parsed = atoi(colon + 1);
        if (parsed > 0 && parsed <= 65535) {
            port = parsed;
        }
    }

    if (!hostbuf[0] || !Q_stricmp(hostbuf, "localhost")) {
        Q_strlcpy(hostbuf, "127.0.0.1", sizeof(hostbuf));
    }

    memset(out, 0, sizeof(*out));
    out->sin_family = AF_INET;
    out->sin_port = htons((uint16_t)port);

    if (inet_pton(AF_INET, hostbuf, &out->sin_addr) == 1) {
        return true;
    }

    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    if (getaddrinfo(hostbuf, NULL, &hints, &res) != 0 || !res) {
        return false;
    }

    const struct sockaddr_in *sa = (const struct sockaddr_in *)res->ai_addr;
    out->sin_addr = sa->sin_addr;
    freeaddrinfo(res);
    return true;
}

/* =========================================================================
 * Protocol-aware scalar message read / write
 * ========================================================================= */

void Q1_MSG_WriteFloat(sizebuf_t *sb, float f)
{
    SZ_WriteLong(sb, (int)Q1_FloatToU32(f));
}

float Q1_MSG_ReadFloat(sizebuf_t *sb)
{
    return SZ_ReadFloat(sb);
}

int Q1_MSG_ReadChar(sizebuf_t *sb)
{
    int c = SZ_ReadByte(sb);
    if (c < 0) return -1;
    return (int)(int8_t)(c & 0xff);
}

size_t Q1_MSG_ReadString(sizebuf_t *sb, char *out, size_t out_size)
{
    size_t len = 0;
    for (;;) {
        int c = SZ_ReadByte(sb);
        if (c <= 0) break;
        if (out && len + 1 < out_size) {
            out[len] = (char)c;
        }
        len++;
    }
    if (out && out_size > 0) {
        out[len < out_size ? len : (out_size - 1)] = '\0';
    }
    return len;
}

bool Q1_MSG_ReadBad(const sizebuf_t *sb)
{
    return !sb || sb->readcount > sb->cursize;
}

void Q1_MSG_WriteCoord(sizebuf_t *sb, float f, uint32_t pflags)
{
    if (pflags & Q1_PRFL_FLOATCOORD) {
        Q1_MSG_WriteFloat(sb, f);
    } else if (pflags & Q1_PRFL_INT32COORD) {
        SZ_WriteLong(sb, (int)lrintf(f * 16.0f));
    } else if (pflags & Q1_PRFL_24BITCOORD) {
        int32_t v = (int32_t)lrintf(f * 256.0f);
        int16_t whole = (int16_t)(v >> 8);
        int frac = (int)(v & 0xff);
        SZ_WriteShort(sb, whole);
        SZ_WriteByte(sb, frac);
    } else {
        /* Standard NetQuake 15 / FitzQuake 666: signed 13.3 fixed-point */
        int v = (int)lrintf(f * 8.0f);
        if (v < -32768) v = -32768;
        if (v > 32767) v = 32767;
        SZ_WriteShort(sb, v);
    }
}

float Q1_MSG_ReadCoord(sizebuf_t *sb, uint32_t pflags)
{
    if (pflags & Q1_PRFL_FLOATCOORD) {
        return Q1_MSG_ReadFloat(sb);
    }
    if (pflags & Q1_PRFL_INT32COORD) {
        return (float)SZ_ReadLong(sb) * (1.0f / 16.0f);
    }
    if (pflags & Q1_PRFL_24BITCOORD) {
        int whole = SZ_ReadShort(sb);
        int frac = SZ_ReadByte(sb);
        if (frac < 0) frac = 0;
        return (float)whole + (float)frac * (1.0f / 256.0f);
    }
    return (float)SZ_ReadShort(sb) * (1.0f / 8.0f);
}

void Q1_MSG_WriteAngle(sizebuf_t *sb, float f, uint32_t pflags)
{
    if (pflags & Q1_PRFL_FLOATANGLE) {
        Q1_MSG_WriteFloat(sb, f);
    } else if (pflags & Q1_PRFL_SHORTANGLE) {
        Q1_MSG_WriteAngle16(sb, f, pflags);
    } else {
        SZ_WriteByte(sb, ((int)floorf(f * (256.0f / 360.0f) + 0.5f)) & 0xff);
    }
}

float Q1_MSG_ReadAngle(sizebuf_t *sb, uint32_t pflags)
{
    if (pflags & Q1_PRFL_FLOATANGLE) {
        return Q1_MSG_ReadFloat(sb);
    }
    if (pflags & Q1_PRFL_SHORTANGLE) {
        return Q1_MSG_ReadAngle16(sb, pflags);
    }
    return (float)Q1_MSG_ReadChar(sb) * (360.0f / 256.0f);
}

void Q1_MSG_WriteAngle16(sizebuf_t *sb, float f, uint32_t pflags)
{
    if (pflags & Q1_PRFL_FLOATANGLE) {
        Q1_MSG_WriteFloat(sb, f);
    } else {
        SZ_WriteShort(sb, ((int)floorf(f * (65536.0f / 360.0f) + 0.5f)) & 0xffff);
    }
}

float Q1_MSG_ReadAngle16(sizebuf_t *sb, uint32_t pflags)
{
    if (pflags & Q1_PRFL_FLOATANGLE) {
        return Q1_MSG_ReadFloat(sb);
    }
    return (float)SZ_ReadWord(sb) * (360.0f / 65536.0f);
}

/* =========================================================================
 * UDP reliable chunk transmission helpers
 * ========================================================================= */

static int Q1_NET_SendUDPChunk(q1_qsocket_t *sock, bool resend)
{
    if (!sock || sock->udp_sock == Q1_INVALID_SOCK) return -1;

    int remaining = sock->send_len - sock->send_offset;
    if (remaining <= 0) {
        sock->can_send = true;
        sock->send_in_progress = false;
        return 1;
    }

    int data_len = remaining;
    uint32_t eom = Q1_NETFLAG_EOM;
    if (data_len > Q1_MAX_UDP_PAYLOAD) {
        data_len = Q1_MAX_UDP_PAYLOAD;
        eom = 0;
    }

    byte pkt[Q1_NET_HEADERSIZE + Q1_MAX_UDP_PAYLOAD];
    uint32_t pkt_len = (uint32_t)(Q1_NET_HEADERSIZE + data_len);
    uint32_t seq = resend ? (sock->send_sequence - 1u) : sock->send_sequence++;

    Q1_WriteBE32(pkt + 0, pkt_len | Q1_NETFLAG_DATA | eom);
    Q1_WriteBE32(pkt + 4, seq);
    memcpy(pkt + Q1_NET_HEADERSIZE, sock->send_buf + sock->send_offset, (size_t)data_len);

    struct sockaddr_in dst;
    Q1_NET_NetadrToSockaddr(&sock->remote_addr, &dst);
    int sent = sendto(Q1_TO_OS_SOCK(sock->udp_sock), (const char *)pkt, (int)pkt_len, 0,
                      (const struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0 && !Q1_NET_WouldBlock()) {
        return -1;
    }

    sock->last_sent_chunk = data_len;
    sock->last_send_time = Q1_NET_Time();
    return 1;
}

static void Q1_NET_SendControlReply(intptr_t sock_fd, const struct sockaddr_in *dst,
                                    const byte *payload, size_t payload_len)
{
    if (sock_fd == Q1_INVALID_SOCK || !dst || payload_len + 4 > Q1_MAX_UDP_PAYLOAD) return;
    byte pkt[Q1_MAX_UDP_PAYLOAD];
    uint32_t total = (uint32_t)(payload_len + 4);
    Q1_WriteBE32(pkt, Q1_NETFLAG_CTL | (total & Q1_NETFLAG_LENGTH_MASK));
    memcpy(pkt + 4, payload, payload_len);
    sendto(Q1_TO_OS_SOCK(sock_fd), (const char *)pkt, (int)total, 0,
           (const struct sockaddr *)dst, sizeof(*dst));
}

/* =========================================================================
 * Transport lifecycle
 * ========================================================================= */

static inline int Q1_NET_DefaultPort(void)
{
    if (Com_GameIsHexenWorld()) {
        return HW_PORT_SERVER;
    }
    if (Com_GameIsQW()) {
        return QW_PORT_SERVER;
    }
    return Com_GameIsHexen2() ? H2_DEFAULT_PORT : Q1_DEFAULT_PORT;
}

static inline const char *Q1_NET_GameToken(void)
{
    return Com_GameIsHexen2() ? H2_NET_GAME_NAME : "QUAKE";
}

void Q1_NET_Init(void)
{
    if (q1_net_initialized) return;

    memset(q1_sockets, 0, sizeof(q1_sockets));
    for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
        q1_sockets[i].udp_sock = Q1_INVALID_SOCK;
    }
    q1_loop_pending_server = NULL;
    q1_udp_pending_count = 0;
    q1_udp_accept_sock = Q1_INVALID_SOCK;
    q1_udp_listening = false;
    q1_udp_listen_port = Q1_NET_DefaultPort();
    q1_udp_bind_addr.s_addr = htonl(INADDR_ANY);
    memset(q1_rcon_fail_slots, 0, sizeof(q1_rcon_fail_slots));
    q1_sv_natfix = Cvar_Get("sv_natfix", "1", CVAR_ARCHIVE);
    q1_rcon_password = Cvar_Get("rcon_password", "", CVAR_PRIVATE);
    q1_sv_password = Cvar_Get("sv_password", "", CVAR_PRIVATE);
    q1_cl_password = Cvar_Get("password", "", CVAR_USERINFO);

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
        q1_wsa_started = true;
    }
#endif

    q1_net_initialized = true;
}

void Q1_NET_Shutdown(void)
{
    if (!q1_net_initialized) return;

    for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
        if (q1_sockets[i].in_use) {
            Q1_NET_Close(&q1_sockets[i]);
        }
    }
    q1_loop_pending_server = NULL;

    Q1_NET_Listen(false, q1_udp_listen_port);

#ifdef _WIN32
    if (q1_wsa_started) {
        WSACleanup();
        q1_wsa_started = false;
    }
#endif

    q1_net_initialized = false;
}

void Q1_NET_Listen(bool enable, int port)
{
    if (Com_GameIsHexenWorld()) {
        HW_SV_Listen(enable, (port > 0 && port <= 65535) ? port : HW_PORT_SERVER);
        return;
    }
    if (Com_GameIsQW()) {
        QW_SV_Listen(enable, (port > 0 && port <= 65535) ? port : QW_PORT_SERVER);
        return;
    }
    if (!q1_net_initialized) Q1_NET_Init();
    if (port <= 0 || port > 65535) port = Q1_NET_DefaultPort();

    struct in_addr desired_bind;
    Q1_NET_GetBindAddr(&desired_bind);

    if (!enable) {
        q1_udp_pending_count = 0;
        for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
            if (q1_sockets[i].in_use && q1_sockets[i].shared_udp_sock) {
                q1_sockets[i].disconnected = true;
                q1_sockets[i].udp_sock = Q1_INVALID_SOCK;
                q1_sockets[i].shared_udp_sock = false;
            }
        }
        if (q1_udp_accept_sock != Q1_INVALID_SOCK) {
            Q1_CLOSE_SOCK(q1_udp_accept_sock);
            q1_udp_accept_sock = Q1_INVALID_SOCK;
        }
        q1_udp_listening = false;
        q1_udp_bind_addr.s_addr = htonl(INADDR_ANY);
        return;
    }

    if (q1_udp_listening && q1_udp_accept_sock != Q1_INVALID_SOCK &&
        q1_udp_listen_port == port && q1_udp_bind_addr.s_addr == desired_bind.s_addr) {
        return;
    }

    if (q1_udp_accept_sock != Q1_INVALID_SOCK) {
        q1_udp_pending_count = 0;
        for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
            if (q1_sockets[i].in_use && q1_sockets[i].shared_udp_sock) {
                q1_sockets[i].disconnected = true;
                q1_sockets[i].udp_sock = Q1_INVALID_SOCK;
                q1_sockets[i].shared_udp_sock = false;
            }
        }
        Q1_CLOSE_SOCK(q1_udp_accept_sock);
        q1_udp_accept_sock = Q1_INVALID_SOCK;
    }

    q1_udp_accept_sock = Q1_NET_OpenUDPSocket(port, true);
    if (q1_udp_accept_sock == Q1_INVALID_SOCK) {
        Com_WPrintf("Q1_NET: failed to bind UDP port %d\n", port);
        q1_udp_listening = false;
        q1_udp_bind_addr.s_addr = htonl(INADDR_ANY);
        return;
    }

    q1_udp_bind_addr = desired_bind;
    q1_udp_listen_port = (int)Q1_NET_GetLocalPort(q1_udp_accept_sock);
    if (q1_udp_listen_port == 0) q1_udp_listen_port = port;
    q1_udp_listening = true;
    char listen_addr[64];
    Q1_NET_FormatServerAddress(NULL, listen_addr, sizeof(listen_addr));
    Com_Printf("Q1_NET: UDP listening on %s (single-port NAT mux %s)\n",
               listen_addr, (!q1_sv_natfix || q1_sv_natfix->integer) ? "on" : "off");
}

void Q1_NET_GetListenAddress(char *out, size_t out_size)
{
    Q1_NET_FormatServerAddress(NULL, out, out_size);
}

bool Q1_NET_IsListening(void)
{
    return q1_udp_listening && q1_udp_accept_sock != Q1_INVALID_SOCK;
}

void Q1_NET_SetRelayTransport(const q1_net_relay_ops_t *ops)
{
    q1_relay_ops = ops;
}

static bool Q1_NET_RelayAvailable(void)
{
    return q1_relay_ops && q1_relay_ops->available && q1_relay_ops->send &&
           q1_relay_ops->poll && q1_relay_ops->available();
}

static q1_qsocket_t *Q1_NET_FindRelaySocket(uint64_t peer_id)
{
    for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
        q1_qsocket_t *s = &q1_sockets[i];
        if (s->in_use && s->is_relay && !s->disconnected && s->relay_peer_id == peer_id) {
            return s;
        }
    }
    return NULL;
}

static int Q1_NET_RelayEnqueue(q1_qsocket_t *dst, byte type, const byte *payload, uint32_t len)
{
    if (!dst || !dst->in_use || dst->disconnected || !dst->relay_buf) {
        return -1;
    }
    if (!payload || len == 0u) {
        return 1;
    }
    size_t needed = Q1_LOOP_HDR_SIZE + (size_t)len;
    if (dst->relay_buf_len + needed > dst->relay_buf_cap) {
        if (type == 2) {
            return 1;
        }
        return -1;
    }
    byte *p = dst->relay_buf + dst->relay_buf_len;
    p[0] = type;
    WL32(p + 1, len);
    memcpy(p + Q1_LOOP_HDR_SIZE, payload, len);
    dst->relay_buf_len += needed;
    return 1;
}

static void Q1_NET_PumpRelayPackets(bool accept_new)
{
    if (!Q1_NET_RelayAvailable()) {
        return;
    }
    static byte pkt[Q1_MAX_MSGLEN + 1];
    for (int iter = 0; iter < 64; iter++) {
        uint64_t peer_id = 0ull;
        uint32_t channel = 0u;
        uint32_t pkt_len = 0u;
        int rc = q1_relay_ops->poll(&peer_id, &channel, pkt, (uint32_t)sizeof(pkt), &pkt_len);
        if (rc <= 0 || peer_id == 0ull || pkt_len < 2u) {
            break;
        }
        byte msg_type = pkt[0];
        if (msg_type != 1u && msg_type != 2u) {
            continue;
        }

        q1_qsocket_t *sock = Q1_NET_FindRelaySocket(peer_id);
        if (!sock && accept_new) {
            sock = Q1_NET_AllocSocket();
            if (!sock) {
                continue;
            }
            sock->is_relay = true;
            sock->relay_peer_id = peer_id;
            sock->relay_channel = channel;
            sock->relay_buf_cap = Q1_LOOP_BUF_CAPACITY;
            sock->relay_buf = Z_Mallocz(sock->relay_buf_cap);
            sock->can_send = true;
            Q_snprintf(sock->address, sizeof(sock->address),
                       "relay:%016" PRIx64, peer_id);
            if (q1_relay_pending_count < Q1_MAX_QSOCKETS) {
                q1_relay_pending_servers[q1_relay_pending_count++] = sock;
            }
        }
        if (sock) {
            (void)Q1_NET_RelayEnqueue(sock, msg_type, pkt + 1, pkt_len - 1u);
        }
    }
}

int Q1_NET_ListenPort(void)
{
    return q1_udp_listen_port;
}

/* =========================================================================
 * Loopback & UDP connection management
 * ========================================================================= */

q1_qsocket_t *Q1_NET_Connect(const char *host)
{
    if (!q1_net_initialized) Q1_NET_Init();
    if (!host || !host[0]) return NULL;

    /* Loopback connection ("local") */
    if (!Q_stricmp(host, "local")) {
        if (q1_loop_pending_server) {
            Q1_NET_Close(q1_loop_pending_server);
            q1_loop_pending_server = NULL;
        }

        q1_qsocket_t *cl = Q1_NET_AllocSocket();
        q1_qsocket_t *sv = Q1_NET_AllocSocket();
        if (!cl || !sv) {
            if (cl) Q1_NET_Close(cl);
            if (sv) Q1_NET_Close(sv);
            return NULL;
        }

        cl->is_loopback = true;
        sv->is_loopback = true;
        cl->loop_peer = sv;
        sv->loop_peer = cl;
        cl->loop_buf_cap = Q1_LOOP_BUF_CAPACITY;
        sv->loop_buf_cap = Q1_LOOP_BUF_CAPACITY;
        cl->loop_buf = Z_Mallocz(cl->loop_buf_cap);
        sv->loop_buf = Z_Mallocz(sv->loop_buf_cap);
        Q_strlcpy(cl->address, "local", sizeof(cl->address));
        Q_strlcpy(sv->address, "local", sizeof(sv->address));

        q1_loop_pending_server = sv;
        return cl;
    }

    /* Optional virtual relay connection ("relay:<hex_peer_id>[:channel]") */
    if (!Q_strncasecmp(host, "relay:", 6)) {
        if (!Q1_NET_RelayAvailable()) {
            return NULL;
        }
        const char *peer_str = host + 6;
        char *endptr = NULL;
        uint64_t peer_id = strtoull(peer_str, &endptr, 16);
        if (!endptr || endptr == peer_str || peer_id == 0ull) {
            return NULL;
        }
        uint32_t channel = 0u;
        if (*endptr == ':') {
            char *cend = NULL;
            unsigned long ch = strtoul(endptr + 1, &cend, 10);
            if (!cend || *cend != '\0' || ch > 65535ul) {
                return NULL;
            }
            channel = (uint32_t)ch;
        } else if (*endptr != '\0') {
            return NULL;
        }

        q1_qsocket_t *sock = Q1_NET_AllocSocket();
        if (!sock) {
            return NULL;
        }
        sock->is_relay = true;
        sock->relay_peer_id = peer_id;
        sock->relay_channel = channel;
        sock->relay_buf_cap = Q1_LOOP_BUF_CAPACITY;
        sock->relay_buf = Z_Mallocz(sock->relay_buf_cap);
        sock->can_send = true;
        Q_snprintf(sock->address, sizeof(sock->address),
                   "relay:%016" PRIx64, peer_id);
        return sock;
    }

    /* UDP connection via NetQuake Protocol 3 CCREQ_CONNECT handshake */
    struct sockaddr_in dst;
    if (!Q1_NET_ResolveHost(host, Q1_NET_DefaultPort(), &dst)) {
        Com_Printf("Q1_NET: could not resolve host '%s'\n", host);
        return NULL;
    }

    intptr_t fd = Q1_NET_OpenUDPSocket(0, false);
    if (fd == Q1_INVALID_SOCK) {
        Com_Printf("Q1_NET: could not open client UDP socket\n");
        return NULL;
    }

    byte req_body[160];
    sizebuf_t req;
    SZ_InitWrite(&req, req_body, sizeof(req_body));
    SZ_WriteByte(&req, Q1_CCREQ_CONNECT);
    SZ_WriteString(&req, Q1_NET_GameToken());
    SZ_WriteByte(&req, Q1_NET_PROTOCOL_VERSION);
    /* Optional password extension (#79): omitted completely when password is empty
     * so retail NetQuake/FitzQuake/RMQ servers receive the exact retail packet. */
    cvar_t *pw_cv = q1_cl_password ? q1_cl_password : Cvar_FindVar("password");
    if (pw_cv && pw_cv->string && pw_cv->string[0]) {
        char pw_tok[128];
        Q_snprintf(pw_tok, sizeof(pw_tok), "password=%s", pw_cv->string);
        SZ_WriteString(&req, pw_tok);
    }

    bool accepted = false;
    int accepted_port = 0;
    struct sockaddr_in accepted_from = dst;
    char reject_reason[128] = { 0 };

    for (int attempt = 0; attempt < 3 && !accepted && !reject_reason[0]; attempt++) {
        Q1_NET_SendControlReply(fd, &dst, req.data, req.cursize);

        double deadline = Q1_NET_Time() + 1.0;
        while (Q1_NET_Time() < deadline) {
            fd_set readfds;
            FD_ZERO(&readfds);
            FD_SET(Q1_TO_OS_SOCK(fd), &readfds);
            struct timeval tv;
            tv.tv_sec = 0;
            tv.tv_usec = 20000; /* 20ms */
#ifdef _WIN32
            int ready = select(0, &readfds, NULL, NULL, &tv);
#else
            int ready = select(Q1_TO_OS_SOCK(fd) + 1, &readfds, NULL, NULL, &tv);
#endif
            if (ready <= 0) continue;

            byte resp_buf[Q1_MAX_UDP_PAYLOAD];
            struct sockaddr_in from;
            socklen_t fromlen = sizeof(from);
            int n = recvfrom(Q1_TO_OS_SOCK(fd), (char *)resp_buf, sizeof(resp_buf), 0,
                             (struct sockaddr *)&from, &fromlen);
            if (n < 5) continue;
            if (from.sin_port != dst.sin_port) {
                continue;
            }
            if (from.sin_addr.s_addr != dst.sin_addr.s_addr) {
                /* Multi-NIC / VPN / LAN reply tolerance: allow cross-interface reply
                 * from another private/VPN/local address on the exact listen port,
                 * while keeping public-internet spoofing protection strict. */
                bool allow_multihomed =
                    (dst.sin_addr.s_addr == htonl(INADDR_BROADCAST)) ||
                    (Q1_NET_IsPrivateOrLocalIPv4(dst.sin_addr.s_addr) &&
                     Q1_NET_IsPrivateOrLocalIPv4(from.sin_addr.s_addr));
                if (!allow_multihomed) {
                    continue;
                }
            }

            uint32_t control = Q1_ReadBE32(resp_buf);
            if ((control & ~Q1_NETFLAG_LENGTH_MASK) != Q1_NETFLAG_CTL) continue;
            if ((control & Q1_NETFLAG_LENGTH_MASK) != (uint32_t)n) continue;

            sizebuf_t sb;
            SZ_InitRead(&sb, resp_buf + 4, (size_t)(n - 4));
            int cmd = SZ_ReadByte(&sb);
            if (cmd == Q1_CCREP_ACCEPT) {
                accepted_port = SZ_ReadLong(&sb);
                if (accepted_port > 0 && accepted_port <= 65535) {
                    accepted_from = from;
                    accepted = true;
                    break;
                }
            } else if (cmd == Q1_CCREP_REJECT) {
                Q1_MSG_ReadString(&sb, reject_reason, sizeof(reject_reason));
                break;
            }
        }
    }

    if (!accepted) {
        Q1_CLOSE_SOCK(fd);
        if (reject_reason[0]) {
            Com_Printf("Q1_NET: connection rejected: %s\n", reject_reason);
        } else {
            Com_Printf("Q1_NET: no response from %s\n", host);
        }
        return NULL;
    }

    q1_qsocket_t *sock = Q1_NET_AllocSocket();
    if (!sock) {
        Q1_CLOSE_SOCK(fd);
        return NULL;
    }

    sock->is_loopback = false;
    sock->udp_sock = fd;
    Q1_NET_SockaddrToNetadr(&accepted_from, &sock->remote_addr);
    sock->remote_addr.port = htons((uint16_t)accepted_port);
    Q1_NET_FormatAddr(&sock->remote_addr, sock->address, sizeof(sock->address));
    Com_Printf("Q1_NET: connection accepted by %s\n", sock->address);
    return sock;
}

static int Q1_NET_MuxEnqueue(q1_qsocket_t *dst, byte type, const byte *payload, uint32_t len)
{
    if (!dst || !dst->in_use || dst->disconnected) return -1;
    if (!payload || len == 0u) return 1;

    size_t needed = Q1_LOOP_HDR_SIZE + (size_t)len;
    if (dst->mux_buf_len + needed > dst->mux_buf_cap) {
        size_t max_cap = Q1_MAX_MSGLEN * 2u;
        size_t new_cap = dst->mux_buf_cap ? dst->mux_buf_cap : 16384u;
        while (new_cap < dst->mux_buf_len + needed && new_cap < max_cap) {
            new_cap *= 2u;
        }
        if (dst->mux_buf_len + needed > new_cap) {
            if (type == 2) {
                return 1; /* Drop unreliable datagram cleanly if queue saturated */
            }
            return -1;
        }
        byte *grown = Z_Malloc(new_cap);
        if (dst->mux_buf && dst->mux_buf_len > 0) {
            memcpy(grown, dst->mux_buf, dst->mux_buf_len);
        }
        Z_Freep(&dst->mux_buf);
        dst->mux_buf = grown;
        dst->mux_buf_cap = new_cap;
    }

    byte *p = dst->mux_buf + dst->mux_buf_len;
    p[0] = type;
    WL32(p + 1, len);
    memcpy(p + Q1_LOOP_HDR_SIZE, payload, len);
    dst->mux_buf_len += needed;
    return 1;
}

static int Q1_NET_ProcessUDPPacket(q1_qsocket_t *sock, const byte *pkt, int n,
                                   const struct sockaddr_in *from, double now,
                                   sizebuf_t *direct_out_msg)
{
    if (!sock || n < Q1_NET_HEADERSIZE) return 0;

    uint32_t header = Q1_ReadBE32(pkt + 0);
    uint32_t flags = header & ~Q1_NETFLAG_LENGTH_MASK;
    uint32_t length = header & Q1_NETFLAG_LENGTH_MASK;

    if (flags & Q1_NETFLAG_CTL) return 0;
    if (length < Q1_NET_HEADERSIZE || length > (uint32_t)n) return 0;

    uint32_t seq = Q1_ReadBE32(pkt + 4);
    sock->last_message_time = now;

    if (flags & Q1_NETFLAG_UNRELIABLE) {
        if (seq < sock->unreliable_receive_sequence) {
            return 0;
        }
        sock->unreliable_receive_sequence = seq + 1u;
        uint32_t payload_len = length - Q1_NET_HEADERSIZE;
        if (direct_out_msg) {
            if (payload_len > direct_out_msg->maxsize) return 0;
            SZ_Clear(direct_out_msg);
            SZ_Write(direct_out_msg, pkt + Q1_NET_HEADERSIZE, payload_len);
            return 2;
        }
        (void)Q1_NET_MuxEnqueue(sock, 2, pkt + Q1_NET_HEADERSIZE, payload_len);
        return 0;
    }

    if (flags & Q1_NETFLAG_ACK) {
        if (sock->send_in_progress && seq == (sock->send_sequence - 1u)) {
            sock->send_offset += sock->last_sent_chunk;
            if (sock->send_offset >= sock->send_len) {
                sock->send_len = 0;
                sock->send_offset = 0;
                sock->send_in_progress = false;
                sock->can_send = true;
            } else {
                if (Q1_NET_SendUDPChunk(sock, false) == -1) return -1;
            }
        }
        return 0;
    }

    if (flags & Q1_NETFLAG_DATA) {
        byte ack[Q1_NET_HEADERSIZE];
        Q1_WriteBE32(ack + 0, Q1_NET_HEADERSIZE | Q1_NETFLAG_ACK);
        Q1_WriteBE32(ack + 4, seq);
        sendto(Q1_TO_OS_SOCK(sock->udp_sock), (const char *)ack, sizeof(ack), 0,
               (const struct sockaddr *)from, sizeof(*from));

        if (seq != sock->receive_sequence) {
            return 0;
        }
        sock->receive_sequence++;

        uint32_t payload_len = length - Q1_NET_HEADERSIZE;
        if ((uint32_t)sock->recv_len + payload_len > sizeof(sock->recv_buf)) {
            sock->recv_len = 0;
            return -1;
        }
        memcpy(sock->recv_buf + sock->recv_len, pkt + Q1_NET_HEADERSIZE, payload_len);
        sock->recv_len += (int)payload_len;

        if (flags & Q1_NETFLAG_EOM) {
            if (direct_out_msg) {
                if ((uint32_t)sock->recv_len > direct_out_msg->maxsize) {
                    sock->recv_len = 0;
                    return -1;
                }
                SZ_Clear(direct_out_msg);
                SZ_Write(direct_out_msg, sock->recv_buf, (size_t)sock->recv_len);
                sock->recv_len = 0;
                return 1;
            }
            int rc = Q1_NET_MuxEnqueue(sock, 1, sock->recv_buf, (uint32_t)sock->recv_len);
            sock->recv_len = 0;
            return (rc < 0) ? -1 : 0;
        }
    }

    return 0;
}

static q1_qsocket_t *Q1_NET_FindSharedUDPSocket(const netadr_t *from_adr)
{
    for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
        q1_qsocket_t *s = &q1_sockets[i];
        if (s->in_use && s->shared_udp_sock && !s->disconnected &&
            Q1_NET_AddrEqual(&s->remote_addr, from_adr)) {
            return s;
        }
    }
    return NULL;
}

static void Q1_NET_PumpSharedUDPSocket(void)
{
    if (!q1_udp_listening || q1_udp_accept_sock == Q1_INVALID_SOCK) {
        return;
    }

    double now = Q1_NET_Time();
    for (int iter = 0; iter < 64; iter++) {
        static byte buf[Q1_NET_HEADERSIZE + Q1_MAX_MSGLEN];
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(Q1_TO_OS_SOCK(q1_udp_accept_sock), (char *)buf, sizeof(buf), 0,
                         (struct sockaddr *)&from, &fromlen);
        if (n <= 0) break;
        if (n < 5) continue;

        uint32_t header = Q1_ReadBE32(buf);
        if (header == 0xFFFFFFFFu) {
            /* DarkPlaces / QSS / QuakeWorld connectionless OOB packet (e.g. rcon; #79) */
            Q1_NET_HandleOOBPacket(q1_udp_accept_sock, &from, buf + 4, (size_t)(n - 4), now);
            continue;
        }
        uint32_t flags = header & ~Q1_NETFLAG_LENGTH_MASK;
        uint32_t length = header & Q1_NETFLAG_LENGTH_MASK;

        if (!(flags & Q1_NETFLAG_CTL)) {
            /* Gameplay packet arriving on shared single-port listen socket */
            netadr_t from_adr;
            Q1_NET_SockaddrToNetadr(&from, &from_adr);
            q1_qsocket_t *peer = Q1_NET_FindSharedUDPSocket(&from_adr);
            if (peer) {
                (void)Q1_NET_ProcessUDPPacket(peer, buf, n, &from, now, NULL);
            }
            continue;
        }

        if (flags != Q1_NETFLAG_CTL || length != (uint32_t)n) continue;

        sizebuf_t sb;
        SZ_InitRead(&sb, buf + 4, (size_t)(n - 4));
        int command = SZ_ReadByte(&sb);

        if (command == Q1_CCREQ_SERVER_INFO) {
            char game[32];
            Q1_MSG_ReadString(&sb, game, sizeof(game));
            if (strcmp(game, Q1_NET_GameToken()) != 0) continue;

            q1_net_server_info_t info;
            memset(&info, 0, sizeof(info));
            Q1_NET_GetServerInfoCallback(&info);
            if (!info.server_active) continue;

            byte rep_body[512];
            sizebuf_t rep;
            SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
            SZ_WriteByte(&rep, Q1_CCREP_SERVER_INFO);

            char local_addr[64];
            Q1_NET_FormatServerAddress(&from, local_addr, sizeof(local_addr));
            SZ_WriteString(&rep, local_addr);
            SZ_WriteString(&rep, info.hostname ? info.hostname : "fnTech2 Quake");
            SZ_WriteString(&rep, info.mapname ? info.mapname : "");
            SZ_WriteByte(&rep, info.active_players);
            SZ_WriteByte(&rep, info.max_players);
            SZ_WriteByte(&rep, Q1_NET_PROTOCOL_VERSION);

            Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
            continue;
        }

        if (command == Q1_CCREQ_PLAYER_INFO) {
            int pnum = SZ_ReadByte(&sb);
            char pname[64] = { 0 };
            char paddr[64] = { 0 };
            int pcolors = 0, pfrags = 0, ptime = 0;
            bool found = false;
            Q1_NET_GetPlayerInfoCallback(pnum, pname, sizeof(pname),
                                         &pcolors, &pfrags, &ptime,
                                         paddr, sizeof(paddr), &found);
            if (!found) continue;

            byte rep_body[256];
            sizebuf_t rep;
            SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
            SZ_WriteByte(&rep, Q1_CCREP_PLAYER_INFO);
            SZ_WriteByte(&rep, pnum);
            SZ_WriteString(&rep, pname);
            SZ_WriteLong(&rep, pcolors);
            SZ_WriteLong(&rep, pfrags);
            SZ_WriteLong(&rep, ptime);
            SZ_WriteString(&rep, paddr);
            Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
            continue;
        }

        if (command == Q1_CCREQ_RULE_INFO) {
            byte rep_body[16];
            sizebuf_t rep;
            SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
            SZ_WriteByte(&rep, Q1_CCREP_RULE_INFO);
            SZ_WriteString(&rep, "");
            Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
            continue;
        }

        if (command != Q1_CCREQ_CONNECT) continue;

        char game[32];
        Q1_MSG_ReadString(&sb, game, sizeof(game));
        if (strcmp(game, Q1_NET_GameToken()) != 0) continue;

        int ver = SZ_ReadByte(&sb);
        if (ver != Q1_NET_PROTOCOL_VERSION) {
            byte rep_body[128];
            sizebuf_t rep;
            SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
            SZ_WriteByte(&rep, Q1_CCREP_REJECT);
            SZ_WriteString(&rep, "Incompatible version.\n");
            Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
            continue;
        }

        /* Optional server join password check (#79): skipped completely when sv_password
         * is empty so retail NetQuake/FitzQuake/RMQ clients remain 100% compatible. */
        cvar_t *sv_pw_cv = q1_sv_password ? q1_sv_password : Cvar_FindVar("sv_password");
        if (sv_pw_cv && sv_pw_cv->string && sv_pw_cv->string[0]) {
            char client_pw_raw[128];
            client_pw_raw[0] = '\0';
            if (sb.readcount < sb.cursize) {
                Q1_MSG_ReadString(&sb, client_pw_raw, sizeof(client_pw_raw));
            }
            const char *client_pw = client_pw_raw;
            if (!Q_strncasecmp(client_pw, "password=", 9)) {
                client_pw += 9;
            }
            if (!Q1_NET_ConstantTimeEqual(client_pw, sv_pw_cv->string)) {
                byte rep_body[128];
                sizebuf_t rep;
                SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
                SZ_WriteByte(&rep, Q1_CCREP_REJECT);
                SZ_WriteString(&rep, client_pw[0] ? "Invalid password.\n"
                                                  : "Server requires a password.\n");
                Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
                continue;
            }
        }

        q1_net_server_info_t info;
        memset(&info, 0, sizeof(info));
        Q1_NET_GetServerInfoCallback(&info);
        if (!info.server_active) continue;

        netadr_t client_adr;
        Q1_NET_SockaddrToNetadr(&from, &client_adr);

        /* Handle duplicate CCREQ_CONNECT retries from same host:port within 2 seconds */
        bool handled_dup = false;
        for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
            q1_qsocket_t *existing = &q1_sockets[i];
            if (!existing->in_use || existing->is_loopback || existing->is_relay) continue;
            if (Q1_NET_AddrEqual(&existing->remote_addr, &client_adr)) {
                if ((now - existing->connect_time) < 2.0) {
                    uint16_t eph_port = existing->shared_udp_sock
                                            ? (uint16_t)q1_udp_listen_port
                                            : Q1_NET_GetLocalPort(existing->udp_sock);
                    byte rep_body[16];
                    sizebuf_t rep;
                    SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
                    SZ_WriteByte(&rep, Q1_CCREP_ACCEPT);
                    SZ_WriteLong(&rep, (int)eph_port);
                    Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
                    handled_dup = true;
                }
                break;
            }
            (void)Q1_NET_AddrSameHost;
        }
        if (handled_dup) continue;

        if (info.active_players >= info.max_players ||
            q1_udp_pending_count >= Q1_MAX_QSOCKETS) {
            byte rep_body[128];
            sizebuf_t rep;
            SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
            SZ_WriteByte(&rep, Q1_CCREP_REJECT);
            SZ_WriteString(&rep, "Server is full.\n");
            Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
            continue;
        }

        q1_qsocket_t *sock = Q1_NET_AllocSocket();
        if (!sock) {
            byte rep_body[128];
            sizebuf_t rep;
            SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
            SZ_WriteByte(&rep, Q1_CCREP_REJECT);
            SZ_WriteString(&rep, "Server is full.\n");
            Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);
            continue;
        }

        uint16_t assigned_port = 0;
        bool use_natfix = (!q1_sv_natfix || q1_sv_natfix->integer != 0);
        if (use_natfix) {
            sock->udp_sock = q1_udp_accept_sock;
            sock->shared_udp_sock = true;
            assigned_port = (uint16_t)q1_udp_listen_port;
        } else {
            intptr_t client_fd = Q1_NET_OpenUDPSocket(0, true);
            if (client_fd == Q1_INVALID_SOCK) {
                Q1_NET_Close(sock);
                continue;
            }
            sock->udp_sock = client_fd;
            sock->shared_udp_sock = false;
            assigned_port = Q1_NET_GetLocalPort(client_fd);
        }

        sock->is_loopback = false;
        sock->remote_addr = client_adr;
        Q1_NET_FormatAddr(&sock->remote_addr, sock->address, sizeof(sock->address));

        byte rep_body[16];
        sizebuf_t rep;
        SZ_InitWrite(&rep, rep_body, sizeof(rep_body));
        SZ_WriteByte(&rep, Q1_CCREP_ACCEPT);
        SZ_WriteLong(&rep, (int)assigned_port);
        Q1_NET_SendControlReply(q1_udp_accept_sock, &from, rep.data, rep.cursize);

        q1_udp_pending_servers[q1_udp_pending_count++] = sock;
    }
}

q1_qsocket_t *Q1_NET_CheckNewConnections(void)
{
    if (!q1_net_initialized) return NULL;

    /* Deliver pending loopback server socket first */
    if (q1_loop_pending_server) {
        q1_qsocket_t *sv = q1_loop_pending_server;
        q1_loop_pending_server = NULL;
        return sv;
    }

    /* Deliver pending virtual relay peer sockets when bridge is active */
    if (Q1_NET_RelayAvailable()) {
        Q1_NET_PumpRelayPackets(true);
        if (q1_relay_pending_count > 0) {
            q1_qsocket_t *sv = q1_relay_pending_servers[0];
            q1_relay_pending_count--;
            if (q1_relay_pending_count > 0) {
                memmove(&q1_relay_pending_servers[0], &q1_relay_pending_servers[1],
                        (size_t)q1_relay_pending_count * sizeof(q1_relay_pending_servers[0]));
            }
            return sv;
        }
    }

    if (!q1_udp_listening || q1_udp_accept_sock == Q1_INVALID_SOCK) {
        return NULL;
    }

    Q1_NET_PumpSharedUDPSocket();
    if (q1_udp_pending_count > 0) {
        q1_qsocket_t *sv = q1_udp_pending_servers[0];
        q1_udp_pending_count--;
        if (q1_udp_pending_count > 0) {
            memmove(&q1_udp_pending_servers[0], &q1_udp_pending_servers[1],
                    (size_t)q1_udp_pending_count * sizeof(q1_udp_pending_servers[0]));
        }
        return sv;
    }

    return NULL;
}

void Q1_NET_Close(q1_qsocket_t *sock)
{
    if (!sock || !sock->in_use) return;

    if (sock == q1_loop_pending_server) {
        q1_loop_pending_server = NULL;
    }
    for (int i = 0; i < q1_udp_pending_count; i++) {
        if (q1_udp_pending_servers[i] == sock) {
            q1_udp_pending_count--;
            if (i < q1_udp_pending_count) {
                memmove(&q1_udp_pending_servers[i], &q1_udp_pending_servers[i + 1],
                        (size_t)(q1_udp_pending_count - i) * sizeof(q1_udp_pending_servers[0]));
            }
            break;
        }
    }

    if (sock->is_loopback) {
        if (sock->loop_peer) {
            sock->loop_peer->disconnected = true;
            sock->loop_peer->loop_peer = NULL;
            sock->loop_peer = NULL;
        }
        if (sock->loop_buf) {
            Z_Free(sock->loop_buf);
            sock->loop_buf = NULL;
        }
    } else if (sock->is_relay) {
        for (int i = 0; i < q1_relay_pending_count; i++) {
            if (q1_relay_pending_servers[i] == sock) {
                q1_relay_pending_count--;
                if (i < q1_relay_pending_count) {
                    memmove(&q1_relay_pending_servers[i], &q1_relay_pending_servers[i + 1],
                            (size_t)(q1_relay_pending_count - i) * sizeof(q1_relay_pending_servers[0]));
                }
                break;
            }
        }
        if (q1_relay_ops && q1_relay_ops->close && sock->relay_peer_id != 0ull) {
            q1_relay_ops->close(sock->relay_peer_id);
        }
        if (sock->relay_buf) {
            Z_Free(sock->relay_buf);
            sock->relay_buf = NULL;
        }
        sock->is_relay = false;
        sock->relay_peer_id = 0ull;
    } else {
        if (sock->mux_buf) {
            Z_Free(sock->mux_buf);
            sock->mux_buf = NULL;
        }
        sock->mux_buf_cap = 0;
        sock->mux_buf_len = 0;
        if (sock->shared_udp_sock) {
            /* Shared listen socket remains open for other peers */
            sock->udp_sock = Q1_INVALID_SOCK;
            sock->shared_udp_sock = false;
        } else if (sock->udp_sock != Q1_INVALID_SOCK) {
            Q1_CLOSE_SOCK(sock->udp_sock);
            sock->udp_sock = Q1_INVALID_SOCK;
        }
    }

    sock->in_use = false;
    sock->disconnected = true;
}

void Q1_NET_Poll(void)
{
    if (Q1_NET_RelayAvailable()) {
        Q1_NET_PumpRelayPackets(false);
    }
    if (q1_udp_listening && q1_udp_accept_sock != Q1_INVALID_SOCK) {
        Q1_NET_PumpSharedUDPSocket();
    }
    double now = Q1_NET_Time();
    for (int i = 0; i < Q1_MAX_QSOCKETS; i++) {
        q1_qsocket_t *s = &q1_sockets[i];
        if (!s->in_use || s->is_loopback || s->is_relay || s->disconnected) continue;
        if (!s->can_send && s->send_in_progress && (now - s->last_send_time) > 1.0) {
            Q1_NET_SendUDPChunk(s, true);
        }
    }
}

/* =========================================================================
 * Messaging (loopback + UDP)
 * ========================================================================= */

static int Q1_NET_LoopEnqueue(q1_qsocket_t *dst, byte type, const sizebuf_t *data)
{
    if (!dst || !dst->in_use || dst->disconnected || !dst->loop_buf) return -1;
    if (!data || data->cursize == 0) return 1;

    size_t needed = Q1_LOOP_HDR_SIZE + data->cursize;
    if (dst->loop_buf_len + needed > dst->loop_buf_cap) {
        if (type == 2) {
            /* Drop unreliable frame cleanly if queue is momentarily full */
            return 1;
        }
        return -1;
    }

    byte *p = dst->loop_buf + dst->loop_buf_len;
    p[0] = type;
    WL32(p + 1, (uint32_t)data->cursize);
    memcpy(p + Q1_LOOP_HDR_SIZE, data->data, data->cursize);
    dst->loop_buf_len += needed;
    return 1;
}

bool Q1_NET_CanSendMessage(q1_qsocket_t *sock)
{
    if (!sock || !sock->in_use || sock->disconnected) return false;
    if (sock->is_loopback) {
        return sock->loop_peer != NULL && !sock->loop_peer->disconnected;
    }
    if (sock->is_relay) {
        return Q1_NET_RelayAvailable();
    }
    return sock->can_send;
}

int Q1_NET_SendMessage(q1_qsocket_t *sock, const sizebuf_t *data)
{
    if (!sock || !sock->in_use || sock->disconnected) return -1;
    if (!data || data->cursize == 0) return 1;
    if (data->cursize > Q1_MAX_MSGLEN) return -1;

    if (sock->is_loopback) {
        return Q1_NET_LoopEnqueue(sock->loop_peer, 1, data);
    }
    if (sock->is_relay) {
        if (!Q1_NET_RelayAvailable() || data->cursize + 1u > 4096u) {
            return -1;
        }
        byte pkt[4096];
        pkt[0] = 1u;
        memcpy(pkt + 1, data->data, data->cursize);
        return q1_relay_ops->send(sock->relay_peer_id, sock->relay_channel, true,
                                  pkt, (uint32_t)(data->cursize + 1u)) ? 1 : -1;
    }

    if (!sock->can_send) return 0;

    memcpy(sock->send_buf, data->data, data->cursize);
    sock->send_len = (int)data->cursize;
    sock->send_offset = 0;
    sock->can_send = false;
    sock->send_in_progress = true;
    return Q1_NET_SendUDPChunk(sock, false);
}

int Q1_NET_SendUnreliableMessage(q1_qsocket_t *sock, const sizebuf_t *data)
{
    if (!sock || !sock->in_use || sock->disconnected) return -1;
    if (!data || data->cursize == 0) return 1;
    if (data->cursize > Q1_MAX_DATAGRAM) return -1;

    if (sock->is_loopback) {
        return Q1_NET_LoopEnqueue(sock->loop_peer, 2, data);
    }
    if (sock->is_relay) {
        if (!Q1_NET_RelayAvailable() || data->cursize + 1u > 4096u) {
            return -1;
        }
        byte pkt[4096];
        pkt[0] = 2u;
        memcpy(pkt + 1, data->data, data->cursize);
        return q1_relay_ops->send(sock->relay_peer_id, sock->relay_channel, false,
                                  pkt, (uint32_t)(data->cursize + 1u)) ? 1 : -1;
    }

    if (sock->udp_sock == Q1_INVALID_SOCK) return -1;

    static byte pkt[Q1_NET_HEADERSIZE + Q1_MAX_DATAGRAM];
    uint32_t pkt_len = (uint32_t)(Q1_NET_HEADERSIZE + data->cursize);
    Q1_WriteBE32(pkt + 0, pkt_len | Q1_NETFLAG_UNRELIABLE);
    Q1_WriteBE32(pkt + 4, sock->unreliable_send_sequence++);
    memcpy(pkt + Q1_NET_HEADERSIZE, data->data, data->cursize);

    struct sockaddr_in dst;
    Q1_NET_NetadrToSockaddr(&sock->remote_addr, &dst);
    int sent = sendto(Q1_TO_OS_SOCK(sock->udp_sock), (const char *)pkt, (int)pkt_len, 0,
                      (const struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0 && !Q1_NET_WouldBlock()) {
        return -1;
    }
    return 1;
}

int Q1_NET_GetMessage(q1_qsocket_t *sock, sizebuf_t *out_msg)
{
    if (!sock || !sock->in_use || !out_msg) return -1;

    if (sock->is_loopback) {
        if (sock->loop_buf_len >= Q1_LOOP_HDR_SIZE) {
            byte type = sock->loop_buf[0];
            uint32_t len = RL32(sock->loop_buf + 1);
            size_t total = Q1_LOOP_HDR_SIZE + len;
            if (total > sock->loop_buf_len || len > out_msg->maxsize) {
                sock->loop_buf_len = 0;
                return -1;
            }
            SZ_Clear(out_msg);
            SZ_Write(out_msg, sock->loop_buf + Q1_LOOP_HDR_SIZE, len);
            size_t rem = sock->loop_buf_len - total;
            if (rem > 0) {
                memmove(sock->loop_buf, sock->loop_buf + total, rem);
            }
            sock->loop_buf_len = rem;
            sock->last_message_time = Q1_NET_Time();
            return (int)type;
        }
        return sock->disconnected ? -1 : 0;
    }

    if (sock->is_relay) {
        Q1_NET_PumpRelayPackets(false);
        if (sock->relay_buf && sock->relay_buf_len >= Q1_LOOP_HDR_SIZE) {
            byte type = sock->relay_buf[0];
            uint32_t len = RL32(sock->relay_buf + 1);
            size_t total = Q1_LOOP_HDR_SIZE + (size_t)len;
            if (total > sock->relay_buf_len || len > out_msg->maxsize) {
                sock->relay_buf_len = 0;
                return -1;
            }
            SZ_Clear(out_msg);
            SZ_Write(out_msg, sock->relay_buf + Q1_LOOP_HDR_SIZE, len);
            size_t rem = sock->relay_buf_len - total;
            if (rem > 0) {
                memmove(sock->relay_buf, sock->relay_buf + total, rem);
            }
            sock->relay_buf_len = rem;
            sock->last_message_time = Q1_NET_Time();
            return (int)type;
        }
        return sock->disconnected ? -1 : 0;
    }

    if (sock->disconnected || sock->udp_sock == Q1_INVALID_SOCK) return -1;

    double now = Q1_NET_Time();
    if (!sock->can_send && sock->send_in_progress && (now - sock->last_send_time) > 1.0) {
        if (Q1_NET_SendUDPChunk(sock, true) == -1) return -1;
    }

    if (sock->shared_udp_sock) {
        Q1_NET_PumpSharedUDPSocket();
        if (sock->mux_buf && sock->mux_buf_len >= Q1_LOOP_HDR_SIZE) {
            byte type = sock->mux_buf[0];
            uint32_t len = RL32(sock->mux_buf + 1);
            size_t total = Q1_LOOP_HDR_SIZE + (size_t)len;
            if (total > sock->mux_buf_len || len > out_msg->maxsize) {
                sock->mux_buf_len = 0;
                return -1;
            }
            SZ_Clear(out_msg);
            SZ_Write(out_msg, sock->mux_buf + Q1_LOOP_HDR_SIZE, len);
            size_t rem = sock->mux_buf_len - total;
            if (rem > 0) {
                memmove(sock->mux_buf, sock->mux_buf + total, rem);
            }
            sock->mux_buf_len = rem;
            sock->last_message_time = now;
            return (int)type;
        }
        return sock->disconnected ? -1 : 0;
    }

    for (;;) {
        static byte pkt[Q1_NET_HEADERSIZE + Q1_MAX_MSGLEN];
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(Q1_TO_OS_SOCK(sock->udp_sock), (char *)pkt, sizeof(pkt), 0,
                         (struct sockaddr *)&from, &fromlen);
        if (n == 0) break;
        if (n < 0) {
            if (Q1_NET_WouldBlock()) break;
            return -1;
        }

        netadr_t from_adr;
        Q1_NET_SockaddrToNetadr(&from, &from_adr);
        if (!Q1_NET_AddrEqual(&from_adr, &sock->remote_addr)) {
            continue;
        }

        int rc = Q1_NET_ProcessUDPPacket(sock, pkt, n, &from, now, out_msg);
        if (rc != 0) {
            return rc;
        }
    }

    return 0;
}

bool Q1_NET_SendRcon(const char *host, const char *password, const char *command,
                     char *reply_buf, size_t reply_sz)
{
    if (reply_buf && reply_sz > 0) {
        reply_buf[0] = '\0';
    }
    if (!q1_net_initialized) {
        Q1_NET_Init();
    }
    if (!host || !host[0] || !password || !password[0] || !command || !command[0]) {
        return false;
    }

    struct sockaddr_in dst;
    if (!Q1_NET_ResolveHost(host, Q1_NET_DefaultPort(), &dst)) {
        return false;
    }

    intptr_t fd = Q1_NET_OpenUDPSocket(0, false);
    if (fd == Q1_INVALID_SOCK) {
        return false;
    }

    char pkt[1400];
    pkt[0] = (char)0xff;
    pkt[1] = (char)0xff;
    pkt[2] = (char)0xff;
    pkt[3] = (char)0xff;
    int body_len = Q_snprintf(pkt + 4, sizeof(pkt) - 4u, "rcon %s %s", password, command);
    if (body_len <= 0 || (size_t)body_len >= sizeof(pkt) - 4u) {
        Q1_CLOSE_SOCK(fd);
        return false;
    }

    int sent = sendto(Q1_TO_OS_SOCK(fd), pkt, 4 + body_len, 0,
                      (const struct sockaddr *)&dst, sizeof(dst));
    if (sent < 0) {
        Q1_CLOSE_SOCK(fd);
        return false;
    }

    bool got_reply = false;
    size_t out_len = 0;
    double deadline = Q1_NET_Time() + 0.40;
    double idle_deadline = deadline;

    while (Q1_NET_Time() < deadline && (!got_reply || Q1_NET_Time() < idle_deadline)) {
        /* Pump in-process listener so loopback rcon (and unit tests) responds synchronously */
        if (q1_udp_listening && q1_udp_accept_sock != Q1_INVALID_SOCK) {
            Q1_NET_PumpSharedUDPSocket();
        }

        fd_set readfds;
        FD_ZERO(&readfds);
        FD_SET(Q1_TO_OS_SOCK(fd), &readfds);
        struct timeval tv;
        tv.tv_sec = 0;
        tv.tv_usec = 10000; /* 10ms */
#ifdef _WIN32
        int ready = select(0, &readfds, NULL, NULL, &tv);
#else
        int ready = select(Q1_TO_OS_SOCK(fd) + 1, &readfds, NULL, NULL, &tv);
#endif
        if (ready <= 0) {
            continue;
        }

        byte rbuf[1500];
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(Q1_TO_OS_SOCK(fd), (char *)rbuf, sizeof(rbuf) - 1u, 0,
                         (struct sockaddr *)&from, &fromlen);
        if (n < 5) {
            continue;
        }
        if (from.sin_port != dst.sin_port) {
            continue;
        }
        if (Q1_ReadBE32(rbuf) != 0xFFFFFFFFu) {
            continue;
        }
        rbuf[n] = '\0';
        const char *text = NULL;
        if (rbuf[4] == (byte)'n') {
            text = (const char *)(rbuf + 5);
        } else if (n >= 10 && !memcmp(rbuf + 4, "print\n", 6)) {
            text = (const char *)(rbuf + 10);
        } else {
            continue;
        }

        got_reply = true;
        idle_deadline = Q1_NET_Time() + 0.05;
        if (reply_buf && reply_sz > 1u && text[0]) {
            size_t tlen = strlen(text);
            size_t avail = (out_len < reply_sz - 1u) ? (reply_sz - 1u - out_len) : 0u;
            size_t copy = (tlen < avail) ? tlen : avail;
            if (copy > 0) {
                memcpy(reply_buf + out_len, text, copy);
                out_len += copy;
                reply_buf[out_len] = '\0';
            }
        }
    }

    Q1_CLOSE_SOCK(fd);
    return got_reply;
}
