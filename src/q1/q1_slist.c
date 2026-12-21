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

#include "q1/q1_slist.h"
#include "q1/q1_net.h"
#include "q1/h2_defs.h"
#include "q1/qw_defs.h"
#include "q1/hw_defs.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/game_cvar_profile.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/sizebuf.h"
#include "system/system.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET q1_sl_sock_t;
#define Q1_SL_INVALID_SOCK INVALID_SOCKET
#define Q1_SL_CLOSESOCK(s) closesocket(s)
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
typedef int q1_sl_sock_t;
#define Q1_SL_INVALID_SOCK (-1)
#define Q1_SL_CLOSESOCK(s) close(s)
#endif

#define Q1_DP_MASTER_PORT       27950
#define Q1_SLIST_TIMEOUT_MS     3000u

static q1_sl_sock_t     q1_sl_sock = Q1_SL_INVALID_SOCK;
static q1_slist_entry_t q1_sl_entries[Q1_SLIST_MAX_SERVERS];
static int              q1_sl_count;
static bool             q1_sl_searching;
static unsigned         q1_sl_query_start_ms;
static bool             q1_sl_print_on_finish;
#ifdef _WIN32
static bool             q1_sl_wsa_started;
#endif

static inline uint32_t q1_sl_rb32(const byte *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  |  (uint32_t)p[3];
}

static inline void q1_sl_wb32(byte *p, uint32_t v)
{
    p[0] = (byte)(v >> 24);
    p[1] = (byte)(v >> 16);
    p[2] = (byte)(v >> 8);
    p[3] = (byte)(v);
}

size_t Q1_SList_BuildServerInfoRequest(byte *out_buf, size_t out_cap)
{
    /* NetQuake / Hexen II CCREQ_SERVER_INFO:
     *   uint32_be(Q1_NETFLAG_CTL | total_len)
     *   byte(Q1_CCREQ_SERVER_INFO)
     *   string("QUAKE" or "HEXENII")
     *   byte(Q1_NET_PROTOCOL_VERSION / H2_NET_PROTOCOL_VERSION)
     */
    const bool is_h2 = Com_GameIsHexen2();
    const char *game_name = is_h2 ? H2_NET_GAME_NAME : "QUAKE";
    const size_t name_len = strlen(game_name) + 1u;
    const byte proto_ver = is_h2 ? H2_NET_PROTOCOL_VERSION : Q1_NET_PROTOCOL_VERSION;
    const size_t total = 4u + 1u + name_len + 1u;
    if (!out_buf || out_cap < total) {
        return 0;
    }
    q1_sl_wb32(out_buf, Q1_NETFLAG_CTL | (uint32_t)total);
    out_buf[4] = Q1_CCREQ_SERVER_INFO;
    memcpy(out_buf + 5, game_name, name_len);
    out_buf[5 + name_len] = proto_ver;
    return total;
}

static bool Q1_SL_ReadCString(const byte *data, size_t len, size_t *pos,
                              char *dst, size_t dst_sz)
{
    if (!pos || *pos >= len || !dst || !dst_sz) return false;
    size_t i = 0;
    while (*pos < len) {
        byte c = data[(*pos)++];
        if (c == 0) {
            dst[i] = '\0';
            return true;
        }
        if (i + 1 < dst_sz) {
            dst[i++] = (char)c;
        }
    }
    dst[i] = '\0';
    return false;
}

bool Q1_SList_ParseServerInfoReply(const byte *data, size_t len,
                                   const char *sender_addr, int ping_ms,
                                   q1_slist_entry_t *out_entry)
{
    if (!data || len < 10 || !out_entry) {
        return false;
    }
    uint32_t hdr = q1_sl_rb32(data);
    if (!(hdr & Q1_NETFLAG_CTL)) {
        return false;
    }
    uint32_t pkt_len = hdr & Q1_NETFLAG_LENGTH_MASK;
    if (pkt_len < 10 || pkt_len > len) {
        return false;
    }
    if (data[4] != Q1_CCREP_SERVER_INFO) {
        return false;
    }

    size_t pos = 5;
    char reported_addr[64] = { 0 };
    char hostname[64] = { 0 };
    char mapname[32] = { 0 };

    if (!Q1_SL_ReadCString(data, pkt_len, &pos, reported_addr, sizeof(reported_addr))) return false;
    if (!Q1_SL_ReadCString(data, pkt_len, &pos, hostname, sizeof(hostname))) return false;
    if (!Q1_SL_ReadCString(data, pkt_len, &pos, mapname, sizeof(mapname))) return false;
    if (pos + 3 > pkt_len) return false;

    int players = data[pos++];
    int maxplayers = data[pos++];
    int proto = data[pos++];

    memset(out_entry, 0, sizeof(*out_entry));
    if (sender_addr && sender_addr[0]) {
        Q_strlcpy(out_entry->address, sender_addr, sizeof(out_entry->address));
    } else {
        Q_strlcpy(out_entry->address, reported_addr, sizeof(out_entry->address));
    }
    Q_strlcpy(out_entry->hostname, hostname[0] ? hostname : "Quake Server", sizeof(out_entry->hostname));
    Q_strlcpy(out_entry->mapname, mapname[0] ? mapname : "unknown", sizeof(out_entry->mapname));
    out_entry->players = players;
    out_entry->maxplayers = maxplayers;
    out_entry->protocol = proto;
    out_entry->ping_ms = max(0, ping_ms);
    return true;
}

static bool Q1_SL_EnsureSocket(void)
{
    if (q1_sl_sock != Q1_SL_INVALID_SOCK) {
        return true;
    }
#ifdef _WIN32
    if (!q1_sl_wsa_started) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
            q1_sl_wsa_started = true;
        }
    }
#endif
    q1_sl_sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (q1_sl_sock == Q1_SL_INVALID_SOCK) {
        return false;
    }

    int bcast = 1;
    setsockopt(q1_sl_sock, SOL_SOCKET, SO_BROADCAST, (const char *)&bcast, sizeof(bcast));

#ifdef _WIN32
    u_long nb = 1;
    ioctlsocket(q1_sl_sock, FIONBIO, &nb);
#else
    int flags = fcntl(q1_sl_sock, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(q1_sl_sock, F_SETFL, flags | O_NONBLOCK);
    }
#endif
    return true;
}

static const char *Q1_SL_PortSuffix(const char *addr)
{
    const char *colon = addr ? strrchr(addr, ':') : NULL;
    return colon ? colon : "";
}

static bool Q1_SL_IsLoopbackAddr(const char *addr)
{
    return addr && !strncmp(addr, "127.", 4);
}

static void Q1_SL_AddOrUpdate(const q1_slist_entry_t *entry)
{
    if (!entry || !entry->address[0]) return;
    const char *port = Q1_SL_PortSuffix(entry->address);
    for (int i = 0; i < q1_sl_count; i++) {
        if (!Q_stricmp(q1_sl_entries[i].address, entry->address)) {
            q1_sl_entries[i] = *entry;
            return;
        }
        /* Collapse dual loopback + LAN-NIC responses from the same local server */
        if ((Q1_SL_IsLoopbackAddr(q1_sl_entries[i].address) || Q1_SL_IsLoopbackAddr(entry->address)) &&
            !strcmp(Q1_SL_PortSuffix(q1_sl_entries[i].address), port) &&
            !strcmp(q1_sl_entries[i].hostname, entry->hostname) &&
            !strcmp(q1_sl_entries[i].mapname, entry->mapname) &&
            q1_sl_entries[i].maxplayers == entry->maxplayers) {
            if (Q1_SL_IsLoopbackAddr(entry->address) || !Q1_SL_IsLoopbackAddr(q1_sl_entries[i].address)) {
                q1_sl_entries[i] = *entry;
            }
            return;
        }
    }
    if (q1_sl_count < Q1_SLIST_MAX_SERVERS) {
        q1_sl_entries[q1_sl_count++] = *entry;
    }
}

static void Q1_SL_SendServerInfoToAddr(const struct sockaddr_in *dst)
{
    if (q1_sl_sock == Q1_SL_INVALID_SOCK || !dst) return;
    if (Com_GameIsHexenWorld()) {
        static const byte hw_status[] = "\xff\xff\xff\xffstatus\n";
        byte huff[64];
        int huff_len = 0;
        if (HW_Huff_Encode(hw_status, (int)(sizeof(hw_status) - 1), huff, (int)sizeof(huff), &huff_len)) {
            sendto(q1_sl_sock, (const char *)huff, huff_len, 0,
                   (const struct sockaddr *)dst, sizeof(*dst));
        }
        return;
    }
    if (Com_GameIsQW()) {
        static const char qw_status[] = "\xff\xff\xff\xffstatus\n";
        sendto(q1_sl_sock, qw_status, (int)(sizeof(qw_status) - 1), 0,
               (const struct sockaddr *)dst, sizeof(*dst));
        return;
    }
    byte req[32];
    size_t req_len = Q1_SList_BuildServerInfoRequest(req, sizeof(req));
    if (req_len > 0) {
        sendto(q1_sl_sock, (const char *)req, (int)req_len, 0,
               (const struct sockaddr *)dst, sizeof(*dst));
    }
}

static bool QW_SList_ParseStatusReply(const byte *data, size_t len,
                                      const char *sender_addr, int ping_ms,
                                      q1_slist_entry_t *out_entry)
{
    if (!data || len < 6 || !out_entry) return false;
    if (data[0] != 0xff || data[1] != 0xff || data[2] != 0xff || data[3] != 0xff ||
        data[4] != (byte)QW_A2C_PRINT) {
        return false;
    }
    char body[1400];
    size_t n = min(len - 5u, sizeof(body) - 1u);
    memcpy(body, data + 5, n);
    body[n] = '\0';

    char *nl = strchr(body, '\n');
    int players = 0;
    if (nl) {
        *nl++ = '\0';
        const char *p = nl;
        while (*p) {
            while (*p == '\r' || *p == '\n') p++;
            if (!*p) break;
            players++;
            while (*p && *p != '\n') p++;
        }
    }

    const char *host = QW_Info_ValueForKey(body, "hostname");
    const char *map  = QW_Info_ValueForKey(body, "map");
    const char *maxc = QW_Info_ValueForKey(body, "maxclients");
    if (!host[0] && !map[0]) {
        return false;
    }

    memset(out_entry, 0, sizeof(*out_entry));
    Q_strlcpy(out_entry->address, sender_addr ? sender_addr : "", sizeof(out_entry->address));
    Q_strlcpy(out_entry->hostname,
              host[0] ? host : (Com_GameIsHexenWorld() ? "HexenWorld Server" : "QuakeWorld Server"),
              sizeof(out_entry->hostname));
    Q_strlcpy(out_entry->mapname, map[0] ? map : "unknown", sizeof(out_entry->mapname));
    out_entry->players = players;
    out_entry->maxplayers = maxc[0] ? atoi(maxc) : 8;
    out_entry->protocol = Com_GameIsHexenWorld() ? HW_PROTOCOL_VERSION : QW_PROTOCOL_VERSION;
    out_entry->ping_ms = max(0, ping_ms);
    return true;
}

static void Q1_SL_QueryMaster(const char *host)
{
    if (!host || !host[0] || q1_sl_sock == Q1_SL_INVALID_SOCK) return;

    char hostbuf[128];
    Q_strlcpy(hostbuf, host, sizeof(hostbuf));
    int port = Com_GameIsQW() ? QW_PORT_MASTER : Q1_DP_MASTER_PORT;
    char *colon = strchr(hostbuf, ':');
    if (colon) {
        *colon = '\0';
        int p = atoi(colon + 1);
        if (p > 0 && p <= 65535) port = p;
    }

    struct addrinfo hints;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;

    char portstr[16];
    Q_snprintf(portstr, sizeof(portstr), "%d", port);

    struct addrinfo *res = NULL;
    if (getaddrinfo(hostbuf, portstr, &hints, &res) != 0 || !res) {
        return;
    }

    if (Com_GameIsQW()) {
        /* QuakeWorld binary master query: 'c\n\0' */
        static const char qw_q[3] = { 'c', '\n', '\0' };
        sendto(q1_sl_sock, qw_q, (int)sizeof(qw_q), 0, res->ai_addr, (int)res->ai_addrlen);
    } else {
        static const char q[] = "\xff\xff\xff\xffgetservers DarkPlaces-Quake 3 empty full\n";
        sendto(q1_sl_sock, q, (int)(sizeof(q) - 1), 0, res->ai_addr, (int)res->ai_addrlen);
    }
    freeaddrinfo(res);
}

void Q1_SList_Init(void)
{
    q1_sl_count = 0;
    q1_sl_searching = false;
    q1_sl_print_on_finish = false;
}

void Q1_SList_Shutdown(void)
{
    if (q1_sl_sock != Q1_SL_INVALID_SOCK) {
        Q1_SL_CLOSESOCK(q1_sl_sock);
        q1_sl_sock = Q1_SL_INVALID_SOCK;
    }
    q1_sl_count = 0;
    q1_sl_searching = false;
    q1_sl_print_on_finish = false;
}

void Q1_SList_Refresh(bool query_lan, bool query_master)
{
    q1_sl_count = 0;
    q1_sl_searching = false;

    if (!Q1_SL_EnsureSocket()) {
        Com_WPrintf("slist: unable to create UDP discovery socket\n");
        return;
    }

    q1_sl_query_start_ms = Sys_Milliseconds();
    q1_sl_searching = true;

    if (query_lan) {
        int default_port = Com_GameCvar_DefaultPort(Com_ActiveGameProfileId());
        int port = default_port;
        cvar_t *port_cv = Cvar_FindVar("port");
        if (port_cv && port_cv->integer > 0 && port_cv->integer <= 65535) {
            port = port_cv->integer;
        }

        /* Probe LAN broadcast */
        struct sockaddr_in bcast;
        memset(&bcast, 0, sizeof(bcast));
        bcast.sin_family = AF_INET;
        bcast.sin_port = htons((uint16_t)port);
        bcast.sin_addr.s_addr = htonl(INADDR_BROADCAST);
        Q1_SL_SendServerInfoToAddr(&bcast);

        /* Also probe loopback so local dedicated servers on the same host respond */
        struct sockaddr_in lo;
        memset(&lo, 0, sizeof(lo));
        lo.sin_family = AF_INET;
        lo.sin_port = htons((uint16_t)port);
        lo.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        Q1_SL_SendServerInfoToAddr(&lo);

        if (port != default_port) {
            bcast.sin_port = htons((uint16_t)default_port);
            lo.sin_port = htons((uint16_t)default_port);
            Q1_SL_SendServerInfoToAddr(&bcast);
            Q1_SL_SendServerInfoToAddr(&lo);
        }
    }

    if (query_master) {
        cvar_t *master = Cvar_FindVar("cl_q1_master");
        if (master && master->string[0]) {
            Q1_SL_QueryMaster(master->string);
        }
    }
}

void Q1_SList_SetConsolePrint(bool enable)
{
    q1_sl_print_on_finish = enable;
}

void Q1_SList_Poll(void)
{
    if (!q1_sl_searching || q1_sl_sock == Q1_SL_INVALID_SOCK) {
        return;
    }

    unsigned now = Sys_Milliseconds();
    int elapsed = (int)(now - q1_sl_query_start_ms);

    for (int iter = 0; iter < 64; iter++) {
        byte buf[1500];
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        int n = recvfrom(q1_sl_sock, (char *)buf, sizeof(buf), 0,
                         (struct sockaddr *)&from, &fromlen);
        if (n <= 0) {
            break;
        }

        /* Handle QuakeWorld binary master response: \xff\xff\xff\xffd\n + 6-byte IPv4/port tuples */
        if (Com_GameIsQW() && n >= 6 &&
            buf[0] == 0xff && buf[1] == 0xff && buf[2] == 0xff && buf[3] == 0xff &&
            buf[4] == 'd' && buf[5] == '\n') {
            qw_master_server_t servers[64];
            int scount = QW_SList_ParseMasterReply(buf, (size_t)n, servers, (int)q_countof(servers));
            for (int si = 0; si < scount && si < 32; si++) {
                struct sockaddr_in srv;
                memset(&srv, 0, sizeof(srv));
                srv.sin_family = AF_INET;
                memcpy(&srv.sin_addr.s_addr, servers[si].ip, 4);
                srv.sin_port = htons(servers[si].port);
                Q1_SL_SendServerInfoToAddr(&srv);
            }
            continue;
        }

        /* Handle DP master server response: \xff\xff\xff\xffgetserversResponse\... */
        if (n > 23 && buf[0] == 0xff && buf[1] == 0xff && buf[2] == 0xff && buf[3] == 0xff &&
            !memcmp(buf + 4, "getserversResponse", 18)) {
            int pos = 22;
            int probed = 0;
            while (pos + 7 <= n && probed < 32) {
                if (buf[pos] != '\\') {
                    pos++;
                    continue;
                }
                if (pos + 4 <= n && !memcmp(buf + pos + 1, "EOT", 3)) {
                    break;
                }
                if (pos + 7 > n) break;
                struct sockaddr_in srv;
                memset(&srv, 0, sizeof(srv));
                srv.sin_family = AF_INET;
                memcpy(&srv.sin_addr.s_addr, buf + pos + 1, 4);
                memcpy(&srv.sin_port, buf + pos + 5, 2);
                if (srv.sin_addr.s_addr != 0 && srv.sin_port != 0) {
                    Q1_SL_SendServerInfoToAddr(&srv);
                    probed++;
                }
                pos += 7;
            }
            continue;
        }

        char addrstr[64];
        char ipstr[32];
        inet_ntop(AF_INET, &from.sin_addr, ipstr, sizeof(ipstr));
        Q_snprintf(addrstr, sizeof(addrstr), "%s:%u", ipstr, (unsigned)ntohs(from.sin_port));

        q1_slist_entry_t entry;
        bool parsed = false;
        if (Com_GameIsHexenWorld()) {
            byte decoded[1500];
            int dec_len = 0;
            if (HW_Huff_Decode(buf, n, decoded, (int)sizeof(decoded), &dec_len)) {
                parsed = QW_SList_ParseStatusReply(decoded, (size_t)dec_len, addrstr, elapsed, &entry);
            }
        } else if (Com_GameIsQW()) {
            parsed = QW_SList_ParseStatusReply(buf, (size_t)n, addrstr, elapsed, &entry);
        } else {
            parsed = Q1_SList_ParseServerInfoReply(buf, (size_t)n, addrstr, elapsed, &entry);
        }
        if (parsed) {
            int prev_count = q1_sl_count;
            Q1_SL_AddOrUpdate(&entry);
            if (q1_sl_print_on_finish && q1_sl_count > prev_count) {
                Com_Printf("  [%2d] %-22s  %-20s  %-12s  %d/%d  %dms\n",
                           q1_sl_count, entry.address, entry.hostname, entry.mapname,
                           entry.players, entry.maxplayers, entry.ping_ms);
            }
        }
    }

    if ((unsigned)(now - q1_sl_query_start_ms) >= Q1_SLIST_TIMEOUT_MS) {
        q1_sl_searching = false;
        if (q1_sl_print_on_finish) {
            q1_sl_print_on_finish = false;
            if (q1_sl_count == 0) {
                Com_Printf("No Quake servers found.\n");
            } else {
                Com_Printf("Found %d Quake server(s):\n", q1_sl_count);
                for (int i = 0; i < q1_sl_count; i++) {
                    const q1_slist_entry_t *e = &q1_sl_entries[i];
                    Com_Printf("  [%2d] %-22s  %-20s  %-12s  %d/%d  %dms\n",
                               i + 1, e->address, e->hostname, e->mapname,
                               e->players, e->maxplayers, e->ping_ms);
                }
            }
        }
    }
}

bool Q1_SList_IsSearching(void)
{
    return q1_sl_searching;
}

int Q1_SList_Count(void)
{
    return q1_sl_count;
}

const q1_slist_entry_t *Q1_SList_Get(int index)
{
    if (index < 0 || index >= q1_sl_count) {
        return NULL;
    }
    return &q1_sl_entries[index];
}
