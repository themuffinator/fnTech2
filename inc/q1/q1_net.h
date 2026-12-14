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

#pragma once

#include "q1/q1_defs.h"
#include "common/sizebuf.h"
#include "common/net/net.h"

#ifdef __cplusplus
extern "C" {
#endif

/* NetQuake UDP datagram framing flags (big-endian 32-bit header on wire) */
#define Q1_NETFLAG_LENGTH_MASK  0x0000FFFFu
#define Q1_NETFLAG_DATA         0x00010000u
#define Q1_NETFLAG_ACK          0x00020000u
#define Q1_NETFLAG_NAK          0x00040000u
#define Q1_NETFLAG_EOM          0x00080000u
#define Q1_NETFLAG_UNRELIABLE   0x00100000u
#define Q1_NETFLAG_CTL          0x80000000u

#define Q1_NET_PROTOCOL_VERSION 3

/* Control packet opcodes */
#define Q1_CCREQ_CONNECT        0x01
#define Q1_CCREQ_SERVER_INFO    0x02
#define Q1_CCREQ_PLAYER_INFO    0x03
#define Q1_CCREQ_RULE_INFO      0x04

#define Q1_CCREP_ACCEPT         0x81
#define Q1_CCREP_REJECT         0x82
#define Q1_CCREP_SERVER_INFO    0x83
#define Q1_CCREP_PLAYER_INFO    0x84
#define Q1_CCREP_RULE_INFO      0x85

#define Q1_NET_HEADERSIZE       8
#define Q1_MAX_UDP_PAYLOAD      1024

typedef struct q1_qsocket_s {
    bool        in_use;
    bool        is_loopback;
    bool        is_relay;
    bool        disconnected;
    bool        can_send;
    double      connect_time;
    double      last_message_time;
    char        address[64];

    /* Optional relay transport peer (q1re online bridge, zero overhead when unused) */
    uint64_t    relay_peer_id;
    uint32_t    relay_channel;
    byte        *relay_buf;
    size_t      relay_buf_cap;
    size_t      relay_buf_len;

    /* Loopback partner (for local SP/host) */
    struct q1_qsocket_s *loop_peer;
    byte        *loop_buf;
    size_t      loop_buf_cap;
    size_t      loop_buf_len;

    /* UDP socket state */
    intptr_t    udp_sock;
    bool        shared_udp_sock;
    byte        *mux_buf;
    size_t      mux_buf_cap;
    size_t      mux_buf_len;
    netadr_t    remote_addr;

    uint32_t    send_sequence;
    uint32_t    unreliable_send_sequence;
    byte        send_buf[Q1_MAX_MSGLEN];
    int         send_len;
    int         send_offset;
    int         last_sent_chunk;
    double      last_send_time;
    bool        send_in_progress;

    uint32_t    receive_sequence;
    uint32_t    unreliable_receive_sequence;
    byte        recv_buf[Q1_MAX_MSGLEN];
    int         recv_len;
    bool        recv_complete;
    bool        recv_unreliable_ready;
    byte        unreliable_buf[Q1_MAX_DATAGRAM];
    int         unreliable_len;
} q1_qsocket_t;

/* Optional external relay transport ops (registered only when q1re online bridge is active). */
typedef struct q1_net_relay_ops_s {
    bool (*available)(void);
    bool (*send)(uint64_t peer_id, uint32_t channel, bool reliable,
                 const void *data, uint32_t data_size);
    int  (*poll)(uint64_t *out_peer_id, uint32_t *out_channel,
                 void *buf, uint32_t capacity, uint32_t *out_size);
    void (*close)(uint64_t peer_id);
} q1_net_relay_ops_t;

void Q1_NET_SetRelayTransport(const q1_net_relay_ops_t *ops);

/* Transport lifecycle */
void Q1_NET_Init(void);
void Q1_NET_Shutdown(void);
void Q1_NET_Listen(bool enable, int port);
bool Q1_NET_IsListening(void);
int  Q1_NET_ListenPort(void);
void Q1_NET_GetListenAddress(char *out, size_t out_size);

/* Connections */
q1_qsocket_t *Q1_NET_Connect(const char *host);
q1_qsocket_t *Q1_NET_CheckNewConnections(void);
void Q1_NET_Close(q1_qsocket_t *sock);
void Q1_NET_Poll(void);

/* Messaging:
 * Q1_NET_GetMessage returns:
 *   0 = no message
 *   1 = reliable message
 *   2 = unreliable message
 *  -1 = error / disconnected
 */
int  Q1_NET_GetMessage(q1_qsocket_t *sock, sizebuf_t *out_msg);
int  Q1_NET_SendMessage(q1_qsocket_t *sock, const sizebuf_t *data);
int  Q1_NET_SendUnreliableMessage(q1_qsocket_t *sock, const sizebuf_t *data);
bool Q1_NET_CanSendMessage(q1_qsocket_t *sock);

/* Protocol-aware scalar read/write helpers (NetQuake 15, FitzQuake 666, RMQ 999) */
void  Q1_MSG_WriteCoord(sizebuf_t *sb, float f, uint32_t pflags);
void  Q1_MSG_WriteAngle(sizebuf_t *sb, float f, uint32_t pflags);
void  Q1_MSG_WriteAngle16(sizebuf_t *sb, float f, uint32_t pflags);
float Q1_MSG_ReadCoord(sizebuf_t *sb, uint32_t pflags);
float Q1_MSG_ReadAngle(sizebuf_t *sb, uint32_t pflags);
float Q1_MSG_ReadAngle16(sizebuf_t *sb, uint32_t pflags);
float Q1_MSG_ReadFloat(sizebuf_t *sb);
void  Q1_MSG_WriteFloat(sizebuf_t *sb, float f);
int   Q1_MSG_ReadChar(sizebuf_t *sb);
size_t Q1_MSG_ReadString(sizebuf_t *sb, char *out, size_t out_size);
bool  Q1_MSG_ReadBad(const sizebuf_t *sb);

/* Server info callback hooks used by Q1_NET control packet handler */
typedef struct {
    const char  *hostname;
    const char  *mapname;
    int         active_players;
    int         max_players;
    bool        server_active;
} q1_net_server_info_t;

void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out);
void Q1_NET_GetPlayerInfoCallback(int active_index, char *name_out, size_t name_size,
                                  int *colors_out, int *frags_out, int *connect_time_out,
                                  char *addr_out, size_t addr_size, bool *found_out);

/* NetQuake / DarkPlaces OOB rcon & optional server password helpers (#79) */
typedef void (*q1_net_rcon_exec_t)(const char *command, char *reply_buf, size_t reply_sz);

void Q1_NET_SetRconExecutor(q1_net_rcon_exec_t exec_fn);
bool Q1_NET_ParseRconPacket(const char *payload, size_t len,
                            char *out_pass, size_t pass_sz,
                            char *out_cmd, size_t cmd_sz);
bool Q1_NET_SendRcon(const char *host, const char *password, const char *command,
                     char *reply_buf, size_t reply_sz);

#ifdef __cplusplus
}
#endif
