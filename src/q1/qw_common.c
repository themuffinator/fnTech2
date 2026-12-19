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

#include "q1/qw_defs.h"
#include "q1/q1_net.h"
#include "common/common.h"
#include "common/crc.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/mdfour.h"
#include "system/system.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET qw_os_sock_t;
#define QW_INVALID_SOCK ((intptr_t)INVALID_SOCKET)
#define QW_TO_OS_SOCK(s) ((SOCKET)(s))
#define QW_CLOSE_SOCK(s) closesocket((SOCKET)(s))
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
typedef int qw_os_sock_t;
#define QW_INVALID_SOCK ((intptr_t)-1)
#define QW_TO_OS_SOCK(s) ((int)(s))
#define QW_CLOSE_SOCK(s) close((int)(s))
#endif

/* =========================================================================
 * Exact QuakeWorld Protocol 28 clc_move proxy-protection checksum
 * ========================================================================= */

static const byte qw_chktbl[1024 + 4] = {
    0x78,0xd2,0x94,0xe3,0x41,0xec,0xd6,0xd5,0xcb,0xfc,0xdb,0x8a,0x4b,0xcc,0x85,0x01,
    0x23,0xd2,0xe5,0xf2,0x29,0xa7,0x45,0x94,0x4a,0x62,0xe3,0xa5,0x6f,0x3f,0xe1,0x7a,
    0x64,0xed,0x5c,0x99,0x29,0x87,0xa8,0x78,0x59,0x0d,0xaa,0x0f,0x25,0x0a,0x5c,0x58,
    0xfb,0x00,0xa7,0xa8,0x8a,0x1d,0x86,0x80,0xc5,0x1f,0xd2,0x28,0x69,0x71,0x58,0xc3,
    0x51,0x90,0xe1,0xf8,0x6a,0xf3,0x8f,0xb0,0x68,0xdf,0x95,0x40,0x5c,0xe4,0x24,0x6b,
    0x29,0x19,0x71,0x3f,0x42,0x63,0x6c,0x48,0xe7,0xad,0xa8,0x4b,0x91,0x8f,0x42,0x36,
    0x34,0xe7,0x32,0x55,0x59,0x2d,0x36,0x38,0x38,0x59,0x9b,0x08,0x16,0x4d,0x8d,0xf8,
    0x0a,0xa4,0x52,0x01,0xbb,0x52,0xa9,0xfd,0x40,0x18,0x97,0x37,0xff,0xc9,0x82,0x27,
    0xb2,0x64,0x60,0xce,0x00,0xd9,0x04,0xf0,0x9e,0x99,0xbd,0xce,0x8f,0x90,0x4a,0xdd,
    0xe1,0xec,0x19,0x14,0xb1,0xfb,0xca,0x1e,0x98,0x0f,0xd4,0xcb,0x80,0xd6,0x05,0x63,
    0xfd,0xa0,0x74,0xa6,0x86,0xf6,0x19,0x98,0x76,0x27,0x68,0xf7,0xe9,0x09,0x9a,0xf2,
    0x2e,0x42,0xe1,0xbe,0x64,0x48,0x2a,0x74,0x30,0xbb,0x07,0xcc,0x1f,0xd4,0x91,0x9d,
    0xac,0x55,0x53,0x25,0xb9,0x64,0xf7,0x58,0x4c,0x34,0x16,0xbc,0xf6,0x12,0x2b,0x65,
    0x68,0x25,0x2e,0x29,0x1f,0xbb,0xb9,0xee,0x6d,0x0c,0x8e,0xbb,0xd2,0x5f,0x1d,0x8f,
    0xc1,0x39,0xf9,0x8d,0xc0,0x39,0x75,0xcf,0x25,0x17,0xbe,0x96,0xaf,0x98,0x9f,0x5f,
    0x65,0x15,0xc4,0x62,0xf8,0x55,0xfc,0xab,0x54,0xcf,0xdc,0x14,0x06,0xc8,0xfc,0x42,
    0xd3,0xf0,0xad,0x10,0x08,0xcd,0xd4,0x11,0xbb,0xca,0x67,0xc6,0x48,0x5f,0x9d,0x59,
    0xe3,0xe8,0x53,0x67,0x27,0x2d,0x34,0x9e,0x9e,0x24,0x29,0xdb,0x69,0x99,0x86,0xf9,
    0x20,0xb5,0xbb,0x5b,0xb0,0xf9,0xc3,0x67,0xad,0x1c,0x9c,0xf7,0xcc,0xef,0xce,0x69,
    0xe0,0x26,0x8f,0x79,0xbd,0xca,0x10,0x17,0xda,0xa9,0x88,0x57,0x9b,0x15,0x24,0xba,
    0x84,0xd0,0xeb,0x4d,0x14,0xf5,0xfc,0xe6,0x51,0x6c,0x6f,0x64,0x6b,0x73,0xec,0x85,
    0xf1,0x6f,0xe1,0x67,0x25,0x10,0x77,0x32,0x9e,0x85,0x6e,0x69,0xb1,0x83,0x00,0xe4,
    0x13,0xa4,0x45,0x34,0x3b,0x40,0xff,0x41,0x82,0x89,0x79,0x57,0xfd,0xd2,0x8e,0xe8,
    0xfc,0x1d,0x19,0x21,0x12,0x00,0xd7,0x66,0xe5,0xc7,0x10,0x1d,0xcb,0x75,0xe8,0xfa,
    0xb6,0xee,0x7b,0x2f,0x1a,0x25,0x24,0xb9,0x9f,0x1d,0x78,0xfb,0x84,0xd0,0x17,0x05,
    0x71,0xb3,0xc8,0x18,0xff,0x62,0xee,0xed,0x53,0xab,0x78,0xd3,0x65,0x2d,0xbb,0xc7,
    0xc1,0xe7,0x70,0xa2,0x43,0x2c,0x7c,0xc7,0x16,0x04,0xd2,0x45,0xd5,0x6b,0x6c,0x7a,
    0x5e,0xa1,0x50,0x2e,0x31,0x5b,0xcc,0xe8,0x65,0x8b,0x16,0x85,0xbf,0x82,0x83,0xfb,
    0xde,0x9f,0x36,0x48,0x32,0x79,0xd6,0x9b,0xfb,0x52,0x45,0xbf,0x43,0xf7,0x0b,0x0b,
    0x19,0x19,0x31,0xc3,0x85,0xec,0x1d,0x8c,0x20,0xf0,0x3a,0xfa,0x80,0x4d,0x2c,0x7d,
    0xac,0x60,0x09,0xc0,0x40,0xee,0xb9,0xeb,0x13,0x5b,0xe8,0x2b,0xb1,0x20,0xf0,0xce,
    0x4c,0xbd,0xc6,0x04,0x86,0x70,0xc6,0x33,0xc3,0x15,0x0f,0x65,0x19,0xfd,0xc2,0xd3,
    0x00,0x00,0x00,0x00
};

byte QW_BlockSequenceCRCByte(const byte *base, int length, int sequence)
{
    byte chkb[60 + 4];
    if (!base || length < 0) {
        return 0;
    }

    uint32_t seq = (uint32_t)sequence;
    const byte *p = qw_chktbl + (seq % (sizeof(qw_chktbl) - 8u));

    if (length > 60) {
        length = 60;
    }
    if (length > 0) {
        memcpy(chkb, base, (size_t)length);
    }

    chkb[length + 0] = (byte)((seq & 0xffu) ^ p[0]);
    chkb[length + 1] = p[1];
    chkb[length + 2] = (byte)(((seq >> 8) & 0xffu) ^ p[2]);
    chkb[length + 3] = p[3];

    uint16_t crc = CRC_Block(chkb, (size_t)(length + 4));
    return (byte)(crc & 0xffu);
}

/* =========================================================================
 * Bounds-checked backslash-delimited info strings (\key\value\...)
 * ========================================================================= */

const char *QW_Info_ValueForKey(const char *s, const char *key)
{
    static char values[4][512];
    static int value_idx = 0;

    if (!s || !key || !key[0]) {
        return "";
    }

    value_idx = (value_idx + 1) & 3;
    char *out_buf = values[value_idx];
    out_buf[0] = '\0';

    if (*s == '\\') {
        s++;
    }

    char pkey[512];
    while (*s) {
        size_t ki = 0;
        while (*s && *s != '\\') {
            if (ki + 1 < sizeof(pkey)) {
                pkey[ki++] = *s;
            }
            s++;
        }
        pkey[ki] = '\0';
        if (!*s) {
            return "";
        }
        s++;

        size_t vi = 0;
        while (*s && *s != '\\') {
            if (vi + 1 < sizeof(values[0])) {
                out_buf[vi++] = *s;
            }
            s++;
        }
        out_buf[vi] = '\0';

        if (!strcmp(key, pkey)) {
            return out_buf;
        }
        if (!*s) {
            return "";
        }
        s++;
    }

    return "";
}

void QW_Info_RemoveKey(char *s, const char *key)
{
    if (!s || !key || !key[0] || strchr(key, '\\')) {
        return;
    }

    char pkey[512];
    while (*s) {
        char *start = s;
        if (*s == '\\') {
            s++;
        }
        size_t ki = 0;
        while (*s && *s != '\\') {
            if (ki + 1 < sizeof(pkey)) {
                pkey[ki++] = *s;
            }
            s++;
        }
        pkey[ki] = '\0';
        if (!*s) {
            return;
        }
        s++;
        while (*s && *s != '\\') {
            s++;
        }
        if (!strcmp(key, pkey)) {
            memmove(start, s, strlen(s) + 1u);
            return;
        }
    }
}

void QW_Info_RemovePrefixedKeys(char *start, char prefix)
{
    if (!start || !prefix) {
        return;
    }

    char *s = start;
    char pkey[512];
    while (*s) {
        if (*s == '\\') {
            s++;
        }
        size_t ki = 0;
        while (*s && *s != '\\') {
            if (ki + 1 < sizeof(pkey)) {
                pkey[ki++] = *s;
            }
            s++;
        }
        pkey[ki] = '\0';
        if (!*s) {
            return;
        }
        s++;
        while (*s && *s != '\\') {
            s++;
        }
        if (pkey[0] == prefix) {
            QW_Info_RemoveKey(start, pkey);
            s = start;
        }
    }
}

bool QW_Info_SetValueForStarKey(char *s, const char *key, const char *value, size_t maxsize)
{
    if (!s || !key || !key[0] || maxsize < 4u) {
        return false;
    }
    if (!value) {
        value = "";
    }
    if (strchr(key, '\\') || strchr(value, '\\') || strchr(key, '"') || strchr(value, '"')) {
        return false;
    }
    if (strlen(key) >= QW_MAX_INFO_KEY || strlen(value) >= QW_MAX_INFO_KEY) {
        return false;
    }

    QW_Info_RemoveKey(s, key);
    if (!value[0]) {
        return true;
    }

    char clean_val[QW_MAX_INFO_KEY];
    size_t vi = 0;
    for (const char *p = value; *p && vi + 1 < sizeof(clean_val); p++) {
        unsigned char c = (unsigned char)*p;
        c &= 0x7fu;
        if (c > 13u && c != '\\' && c != '"') {
            clean_val[vi++] = (char)c;
        }
    }
    clean_val[vi] = '\0';
    if (!clean_val[0]) {
        return true;
    }

    char pair[QW_MAX_INFO_KEY * 2 + 8];
    int pair_len = Q_snprintf(pair, sizeof(pair), "\\%s\\%s", key, clean_val);
    if (pair_len <= 0 || (size_t)pair_len >= sizeof(pair)) {
        return false;
    }

    size_t cur_len = strlen(s);
    if (cur_len + (size_t)pair_len >= maxsize) {
        return false;
    }

    memcpy(s + cur_len, pair, (size_t)pair_len + 1u);
    return true;
}

bool QW_Info_SetValueForKey(char *s, const char *key, const char *value, size_t maxsize)
{
    if (!key || key[0] == '*') {
        return false;
    }
    return QW_Info_SetValueForStarKey(s, key, value, maxsize);
}

/* =========================================================================
 * Protocol 28 delta usercmd codec & portable 24-byte .qwd usercmd codec
 * ========================================================================= */

static inline int16_t QW_AngleToShort(float a)
{
    return (int16_t)((int)floorf(a * (65536.0f / 360.0f) + 0.5f) & 65535);
}

static inline float QW_ShortToAngle(int16_t s)
{
    return (float)s * (360.0f / 65536.0f);
}

void QW_MSG_WriteDeltaUsercmd(sizebuf_t *buf, const qw_usercmd_t *from, const qw_usercmd_t *cmd)
{
    if (!buf || !from || !cmd) {
        return;
    }

    int bits = 0;
    if (cmd->angles[0] != from->angles[0]) bits |= QW_CM_ANGLE1;
    if (cmd->angles[1] != from->angles[1]) bits |= QW_CM_ANGLE2;
    if (cmd->angles[2] != from->angles[2]) bits |= QW_CM_ANGLE3;
    if (cmd->forwardmove != from->forwardmove) bits |= QW_CM_FORWARD;
    if (cmd->sidemove != from->sidemove) bits |= QW_CM_SIDE;
    if (cmd->upmove != from->upmove) bits |= QW_CM_UP;
    if (cmd->buttons != from->buttons) bits |= QW_CM_BUTTONS;
    if (cmd->impulse != from->impulse) bits |= QW_CM_IMPULSE;

    SZ_WriteByte(buf, bits);
    if (bits & QW_CM_ANGLE1) SZ_WriteShort(buf, QW_AngleToShort(cmd->angles[0]));
    if (bits & QW_CM_ANGLE2) SZ_WriteShort(buf, QW_AngleToShort(cmd->angles[1]));
    if (bits & QW_CM_ANGLE3) SZ_WriteShort(buf, QW_AngleToShort(cmd->angles[2]));
    if (bits & QW_CM_FORWARD) SZ_WriteShort(buf, cmd->forwardmove);
    if (bits & QW_CM_SIDE) SZ_WriteShort(buf, cmd->sidemove);
    if (bits & QW_CM_UP) SZ_WriteShort(buf, cmd->upmove);
    if (bits & QW_CM_BUTTONS) SZ_WriteByte(buf, cmd->buttons);
    if (bits & QW_CM_IMPULSE) SZ_WriteByte(buf, cmd->impulse);
    SZ_WriteByte(buf, cmd->msec);
}

void QW_MSG_ReadDeltaUsercmd(sizebuf_t *msg, const qw_usercmd_t *from, qw_usercmd_t *move)
{
    if (!msg || !from || !move) {
        return;
    }

    *move = *from;
    int bits = SZ_ReadByte(msg);
    if (bits < 0) {
        move->msec = 0;
        return;
    }

    if (bits & QW_CM_ANGLE1) move->angles[0] = QW_ShortToAngle((int16_t)SZ_ReadShort(msg));
    if (bits & QW_CM_ANGLE2) move->angles[1] = QW_ShortToAngle((int16_t)SZ_ReadShort(msg));
    if (bits & QW_CM_ANGLE3) move->angles[2] = QW_ShortToAngle((int16_t)SZ_ReadShort(msg));
    if (bits & QW_CM_FORWARD) move->forwardmove = (int16_t)SZ_ReadShort(msg);
    if (bits & QW_CM_SIDE) move->sidemove = (int16_t)SZ_ReadShort(msg);
    if (bits & QW_CM_UP) move->upmove = (int16_t)SZ_ReadShort(msg);
    if (bits & QW_CM_BUTTONS) move->buttons = (byte)SZ_ReadByte(msg);
    if (bits & QW_CM_IMPULSE) move->impulse = (byte)SZ_ReadByte(msg);
    int msec = SZ_ReadByte(msg);
    move->msec = (msec >= 0) ? (byte)msec : 0;
}

void QW_WriteDemoUsercmd(byte out[24], const qw_usercmd_t *cmd)
{
    memset(out, 0, 24);
    out[0] = cmd->msec;
    uint32_t u0, u1, u2;
    memcpy(&u0, &cmd->angles[0], 4);
    memcpy(&u1, &cmd->angles[1], 4);
    memcpy(&u2, &cmd->angles[2], 4);
    WL32(out + 4, u0);
    WL32(out + 8, u1);
    WL32(out + 12, u2);
    WL16(out + 16, (uint16_t)cmd->forwardmove);
    WL16(out + 18, (uint16_t)cmd->sidemove);
    WL16(out + 20, (uint16_t)cmd->upmove);
    out[22] = cmd->buttons;
    out[23] = cmd->impulse;
}

void QW_ReadDemoUsercmd(const byte in[24], qw_usercmd_t *cmd)
{
    memset(cmd, 0, sizeof(*cmd));
    cmd->msec = in[0];
    uint32_t u0 = RL32(in + 4);
    uint32_t u1 = RL32(in + 8);
    uint32_t u2 = RL32(in + 12);
    memcpy(&cmd->angles[0], &u0, 4);
    memcpy(&cmd->angles[1], &u1, 4);
    memcpy(&cmd->angles[2], &u2, 4);
    cmd->forwardmove = (int16_t)RL16(in + 16);
    cmd->sidemove = (int16_t)RL16(in + 18);
    cmd->upmove = (int16_t)RL16(in + 20);
    cmd->buttons = in[22];
    cmd->impulse = in[23];
}

/* =========================================================================
 * Demo header parser & download path containment helpers
 * ========================================================================= */

bool QW_ParseDemoFrameHeader(const byte *buf, size_t len, bool is_mvd,
                             double *out_time_or_msec, int *out_type,
                             uint32_t *out_mask_or_to, size_t *out_header_bytes)
{
    if (!buf || len < 2u) {
        return false;
    }

    if (!is_mvd) {
        if (len < 5u) {
            return false;
        }
        uint32_t raw_t = RL32(buf);
        float t = 0.0f;
        memcpy(&t, &raw_t, 4);
        if (!isfinite(t) || t < -1.0f || t > 1e8f) {
            return false;
        }
        int type = (int)buf[4];
        if (type != QW_DEM_CMD && type != QW_DEM_READ && type != QW_DEM_SET) {
            return false;
        }
        if (out_time_or_msec) *out_time_or_msec = (double)t;
        if (out_type) *out_type = type;
        if (out_mask_or_to) *out_mask_or_to = 0u;
        if (out_header_bytes) *out_header_bytes = 5u;
        return true;
    }

    /* MVD: [byte msec_delta][byte cmd_byte] (+ [uint32 mask] for dem_multiple) */
    byte msec = buf[0];
    byte cmd = buf[1];
    int type = (int)(cmd & QW_DEM_TYPE_MASK);
    uint32_t target = (uint32_t)(cmd >> 3);
    size_t hdr = 2u;

    if (type == QW_DEM_MULTIPLE) {
        if (len < 6u) {
            return false;
        }
        target = RL32(buf + 2);
        hdr = 6u;
    } else if (type > QW_DEM_ALL) {
        return false;
    }

    if (out_time_or_msec) *out_time_or_msec = (double)msec;
    if (out_type) *out_type = type;
    if (out_mask_or_to) *out_mask_or_to = target;
    if (out_header_bytes) *out_header_bytes = hdr;
    return true;
}

bool QW_ValidateDownloadPath(const char *rel_path)
{
    if (!rel_path || !rel_path[0]) {
        return false;
    }
    if (rel_path[0] == '/' || rel_path[0] == '\\' || rel_path[0] == '.') {
        return false;
    }
    if (strstr(rel_path, "..") || strchr(rel_path, ':') || strchr(rel_path, '\\')) {
        return false;
    }
    size_t len = strlen(rel_path);
    if (len >= MAX_QPATH) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)rel_path[i];
        if (c < 0x20u || c == 0x7fu || c == ';' || c == '"' || c == '*' || c == '?' ||
            c == '<' || c == '>' || c == '|') {
            return false;
        }
    }

    /* Allow only standard QuakeWorld game asset directories */
    static const char *const allowed_prefixes[] = {
        "maps/", "models/", "progs/", "sound/", "skins/", "gfx/", "locs/", "sprites/"
    };
    bool ok_prefix = false;
    for (size_t i = 0; i < q_countof(allowed_prefixes); i++) {
        size_t plen = strlen(allowed_prefixes[i]);
        if (!Q_strncasecmp(rel_path, allowed_prefixes[i], plen) && rel_path[plen] != '\0') {
            ok_prefix = true;
            break;
        }
    }
    if (!ok_prefix) {
        return false;
    }

    /* Never allow downloading executable, library, config, or progs files */
    static const char *const blocked_exts[] = {
        ".exe", ".dll", ".so", ".dylib", ".bat", ".cmd", ".sh", ".cfg", ".rc", ".dat", ".pak"
    };
    for (size_t i = 0; i < q_countof(blocked_exts); i++) {
        size_t elen = strlen(blocked_exts[i]);
        if (len >= elen && !Q_stricmp(rel_path + len - elen, blocked_exts[i])) {
            return false;
        }
    }
    return true;
}

bool QW_ParseServerDataProtocol(sizebuf_t *msg, int *out_proto,
                                uint32_t *out_fte1, uint32_t *out_fte2,
                                uint32_t *out_mvd1)
{
    uint32_t fte1 = 0, fte2 = 0, mvd1 = 0;
    if (!msg)
        return false;

    for (int iter = 0; iter < 8; iter++) {
        if (SZ_Remaining(msg) < 4u)
            return false;
        int32_t proto = SZ_ReadLong(msg);
        if (proto == (int32_t)QW_PROTOCOL_VERSION_FTE1) {
            if (SZ_Remaining(msg) < 4u)
                return false;
            fte1 = (uint32_t)SZ_ReadLong(msg);
            continue;
        }
        if (proto == (int32_t)QW_PROTOCOL_VERSION_FTE2) {
            if (SZ_Remaining(msg) < 4u)
                return false;
            fte2 = (uint32_t)SZ_ReadLong(msg);
            continue;
        }
        if (proto == (int32_t)QW_PROTOCOL_VERSION_MVD1) {
            if (SZ_Remaining(msg) < 4u)
                return false;
            mvd1 = (uint32_t)SZ_ReadLong(msg);
            continue;
        }

        if (out_proto) *out_proto = (int)proto;
        if (out_fte1)  *out_fte1  = fte1;
        if (out_fte2)  *out_fte2  = fte2;
        if (out_mvd1)  *out_mvd1  = mvd1;
        return true;
    }

    return false;
}

/* =========================================================================
 * Dual transport: In-process loopback ring + non-blocking IPv4 UDP sockets
 * ========================================================================= */

#define QW_LOOP_QUEUE_MASK  63
#define QW_LOOP_QUEUE_LEN   64

typedef struct {
    byte        data[QW_MAX_MSGLEN + 64];
    int         len;
} qw_loop_msg_t;

typedef struct {
    qw_loop_msg_t   msgs[QW_LOOP_QUEUE_LEN];
    int             get;
    int             send;
} qw_loopback_t;

static qw_loopback_t    qw_loopbacks[2];
static intptr_t         qw_udp_sock[2] = { QW_INVALID_SOCK, QW_INVALID_SOCK };
static bool             qw_sv_listening;
static int              qw_sv_listen_port = QW_PORT_SERVER;
static bool             qw_net_inited;

static bool QW_NET_WouldBlock(void)
{
#ifdef _WIN32
    int err = WSAGetLastError();
    return err == WSAEWOULDBLOCK || err == WSAECONNRESET || err == WSAEMSGSIZE;
#else
    return errno == EWOULDBLOCK || errno == EAGAIN || errno == ECONNREFUSED;
#endif
}

static intptr_t QW_NET_OpenUDPSocket(int port)
{
    qw_os_sock_t s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if ((intptr_t)s == QW_INVALID_SOCK) {
        return QW_INVALID_SOCK;
    }

#ifdef _WIN32
    u_long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);
    /* Suppress Windows UDP ICMP unreachable WSAECONNRESET errors */
    BOOL new_behavior = FALSE;
    DWORD bytes_returned = 0;
    WSAIoctl(s, (DWORD)0x9800000Cu, &new_behavior, sizeof(new_behavior),
             NULL, 0, &bytes_returned, NULL, NULL);
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(s, F_SETFL, flags | O_NONBLOCK);
    }
#endif

    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char *)&reuse, sizeof(reuse));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)(port > 0 ? port : 0));

    if (bind(s, (const struct sockaddr *)&addr, sizeof(addr)) != 0) {
        QW_CLOSE_SOCK(s);
        return QW_INVALID_SOCK;
    }

    return (intptr_t)s;
}

void QW_NET_Init(void)
{
    if (qw_net_inited) {
        return;
    }
#ifdef _WIN32
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
#endif
    memset(qw_loopbacks, 0, sizeof(qw_loopbacks));
    qw_udp_sock[QW_NS_CLIENT] = QW_INVALID_SOCK;
    qw_udp_sock[QW_NS_SERVER] = QW_INVALID_SOCK;
    qw_sv_listening = false;
    qw_sv_listen_port = QW_PORT_SERVER;
    qw_net_inited = true;
}

void QW_NET_Shutdown(void)
{
    if (!qw_net_inited) {
        return;
    }
    for (int i = 0; i < 2; i++) {
        if (qw_udp_sock[i] != QW_INVALID_SOCK) {
            QW_CLOSE_SOCK(qw_udp_sock[i]);
            qw_udp_sock[i] = QW_INVALID_SOCK;
        }
    }
    memset(qw_loopbacks, 0, sizeof(qw_loopbacks));
    qw_sv_listening = false;
    qw_net_inited = false;
}

void QW_NET_ClearLoopback(void)
{
    memset(qw_loopbacks, 0, sizeof(qw_loopbacks));
}

bool QW_NET_Listen(bool enable, int port)
{
    if (!qw_net_inited) {
        QW_NET_Init();
    }
    if (!enable) {
        if (qw_udp_sock[QW_NS_SERVER] != QW_INVALID_SOCK) {
            QW_CLOSE_SOCK(qw_udp_sock[QW_NS_SERVER]);
            qw_udp_sock[QW_NS_SERVER] = QW_INVALID_SOCK;
        }
        qw_sv_listening = false;
        return true;
    }

    if (port <= 0 || port > 65535) {
        port = QW_PORT_SERVER;
    }
    if (qw_sv_listening && qw_udp_sock[QW_NS_SERVER] != QW_INVALID_SOCK &&
        qw_sv_listen_port == port) {
        return true;
    }
    if (qw_udp_sock[QW_NS_SERVER] != QW_INVALID_SOCK) {
        QW_CLOSE_SOCK(qw_udp_sock[QW_NS_SERVER]);
        qw_udp_sock[QW_NS_SERVER] = QW_INVALID_SOCK;
    }

    qw_udp_sock[QW_NS_SERVER] = QW_NET_OpenUDPSocket(port);
    if (qw_udp_sock[QW_NS_SERVER] == QW_INVALID_SOCK) {
        Com_WPrintf("QW_NET_Listen: failed to bind UDP port %d\n", port);
        qw_sv_listening = false;
        return false;
    }

    qw_sv_listen_port = port;
    qw_sv_listening = true;
    Com_Printf("QuakeWorld UDP listening on port %d\n", port);
    return true;
}

bool QW_NET_IsListening(void)
{
    return qw_sv_listening && qw_udp_sock[QW_NS_SERVER] != QW_INVALID_SOCK;
}

int QW_NET_ListenPort(void)
{
    return qw_sv_listen_port;
}

void QW_NET_EnsureClientSocket(void)
{
    if (!qw_net_inited) {
        QW_NET_Init();
    }
    if (qw_udp_sock[QW_NS_CLIENT] == QW_INVALID_SOCK) {
        qw_udp_sock[QW_NS_CLIENT] = QW_NET_OpenUDPSocket(0);
    }
}

bool QW_NET_CompareAdr(const qw_netadr_t *a, const qw_netadr_t *b)
{
    if (!a || !b || a->type != b->type) {
        return false;
    }
    if (a->type == QW_NA_LOOPBACK) {
        return true;
    }
    if (a->type == QW_NA_IP) {
        return memcmp(a->ip, b->ip, 4) == 0 && a->port == b->port;
    }
    return false;
}

bool QW_NET_CompareBaseAdr(const qw_netadr_t *a, const qw_netadr_t *b)
{
    if (!a || !b || a->type != b->type) {
        return false;
    }
    if (a->type == QW_NA_LOOPBACK) {
        return true;
    }
    if (a->type == QW_NA_IP) {
        return memcmp(a->ip, b->ip, 4) == 0;
    }
    return false;
}

const char *QW_NET_AdrToString(const qw_netadr_t *a)
{
    static char bufs[4][64];
    static int idx = 0;
    idx = (idx + 1) & 3;
    char *out = bufs[idx];

    if (!a || a->type == QW_NA_NONE) {
        Q_strlcpy(out, "none", sizeof(bufs[0]));
    } else if (a->type == QW_NA_LOOPBACK) {
        Q_strlcpy(out, "loopback", sizeof(bufs[0]));
    } else {
        Q_snprintf(out, sizeof(bufs[0]), "%u.%u.%u.%u:%u",
                   a->ip[0], a->ip[1], a->ip[2], a->ip[3], (unsigned)ntohs(a->port));
    }
    return out;
}

const char *QW_NET_BaseAdrToString(const qw_netadr_t *a)
{
    static char bufs[4][64];
    static int idx = 0;
    idx = (idx + 1) & 3;
    char *out = bufs[idx];

    if (!a || a->type == QW_NA_NONE) {
        Q_strlcpy(out, "none", sizeof(bufs[0]));
    } else if (a->type == QW_NA_LOOPBACK) {
        Q_strlcpy(out, "loopback", sizeof(bufs[0]));
    } else {
        Q_snprintf(out, sizeof(bufs[0]), "%u.%u.%u.%u",
                   a->ip[0], a->ip[1], a->ip[2], a->ip[3]);
    }
    return out;
}

bool QW_NET_StringToAdr(const char *s, qw_netadr_t *a, int default_port)
{
    if (!s || !s[0] || !a) {
        return false;
    }
    memset(a, 0, sizeof(*a));

    if (!Q_stricmp(s, "local") || !Q_stricmp(s, "loopback")) {
        a->type = QW_NA_LOOPBACK;
        return true;
    }

    if (!qw_net_inited) {
        QW_NET_Init();
    }

    char host[256];
    Q_strlcpy(host, s, sizeof(host));
    int port = (default_port > 0) ? default_port : QW_PORT_SERVER;

    char *colon = strchr(host, ':');
    if (colon) {
        *colon++ = '\0';
        int parsed = atoi(colon);
        if (parsed > 0 && parsed <= 65535) {
            port = parsed;
        }
    }

    struct in_addr ia;
    if (inet_pton(AF_INET, host, &ia) == 1) {
        a->type = QW_NA_IP;
        memcpy(a->ip, &ia.s_addr, 4);
        a->port = htons((uint16_t)port);
        return true;
    }

    struct addrinfo hints;
    struct addrinfo *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res) {
        return false;
    }
    const struct sockaddr_in *sin = (const struct sockaddr_in *)res->ai_addr;
    a->type = QW_NA_IP;
    memcpy(a->ip, &sin->sin_addr.s_addr, 4);
    a->port = htons((uint16_t)port);
    freeaddrinfo(res);
    return true;
}

void QW_NET_SendPacket(qw_netsrc_t sock, int length, const void *data, const qw_netadr_t *to)
{
    if (!data || length <= 0 || !to || to->type == QW_NA_NONE) {
        return;
    }
    if (!qw_net_inited) {
        QW_NET_Init();
    }

    if (to->type == QW_NA_LOOPBACK) {
        qw_loopback_t *loop = &qw_loopbacks[(int)sock ^ 1];
        int i = loop->send & QW_LOOP_QUEUE_MASK;
        loop->send++;
        if (length > (int)sizeof(loop->msgs[i].data)) {
            length = (int)sizeof(loop->msgs[i].data);
        }
        memcpy(loop->msgs[i].data, data, (size_t)length);
        loop->msgs[i].len = length;
        return;
    }

    if (sock == QW_NS_CLIENT && qw_udp_sock[QW_NS_CLIENT] == QW_INVALID_SOCK) {
        QW_NET_EnsureClientSocket();
    }
    intptr_t fd = qw_udp_sock[(int)sock];
    if (fd == QW_INVALID_SOCK) {
        return;
    }

    struct sockaddr_in dst;
    memset(&dst, 0, sizeof(dst));
    dst.sin_family = AF_INET;
    memcpy(&dst.sin_addr.s_addr, to->ip, 4);
    dst.sin_port = to->port;

    (void)sendto(QW_TO_OS_SOCK(fd), (const char *)data, length, 0,
                 (const struct sockaddr *)&dst, sizeof(dst));
}

bool QW_NET_GetPacket(qw_netsrc_t sock, qw_netadr_t *from, sizebuf_t *msg)
{
    if (!from || !msg || !msg->data || msg->maxsize == 0) {
        return false;
    }
    if (!qw_net_inited) {
        QW_NET_Init();
    }

    /* 1. Drain loopback queue first */
    qw_loopback_t *loop = &qw_loopbacks[(int)sock];
    if (loop->send - loop->get > QW_LOOP_QUEUE_LEN) {
        loop->get = loop->send - QW_LOOP_QUEUE_LEN;
    }
    if (loop->get < loop->send) {
        int i = loop->get & QW_LOOP_QUEUE_MASK;
        loop->get++;
        int len = loop->msgs[i].len;
        if (len > (int)msg->maxsize) {
            len = (int)msg->maxsize;
        }
        memcpy(msg->data, loop->msgs[i].data, (size_t)len);
        msg->cursize = (uint32_t)len;
        msg->readcount = 0;
        msg->overflowed = false;
        memset(from, 0, sizeof(*from));
        from->type = QW_NA_LOOPBACK;
        return true;
    }

    /* 2. Poll non-blocking IPv4 UDP socket */
    intptr_t fd = qw_udp_sock[(int)sock];
    if (fd == QW_INVALID_SOCK) {
        return false;
    }

    struct sockaddr_in sin;
    socklen_t sinlen = sizeof(sin);
    int n = recvfrom(QW_TO_OS_SOCK(fd), (char *)msg->data, (int)msg->maxsize, 0,
                     (struct sockaddr *)&sin, &sinlen);
    if (n <= 0) {
        (void)QW_NET_WouldBlock();
        return false;
    }

    memset(from, 0, sizeof(*from));
    from->type = QW_NA_IP;
    memcpy(from->ip, &sin.sin_addr.s_addr, 4);
    from->port = sin.sin_port;

    msg->cursize = (uint32_t)n;
    msg->readcount = 0;
    msg->overflowed = false;
    return true;
}

/* =========================================================================
 * Protocol 28 Netchan (reliable + unreliable sequenced framing)
 * ========================================================================= */

void QW_Netchan_Init(void)
{
    QW_NET_Init();
}

void QW_Netchan_Setup(qw_netsrc_t sock, qw_netchan_t *chan, const qw_netadr_t *adr, int qport)
{
    memset(chan, 0, sizeof(*chan));
    chan->sock = sock;
    if (adr) {
        chan->remote_address = *adr;
    }
    chan->qport = qport & 0xffff;
    chan->rate = 1.0 / 2500.0;
    chan->outgoing_sequence = 1;
    SZ_Init(&chan->message, chan->message_buf, sizeof(chan->message_buf), "qw_netchan");
    chan->message.allowoverflow = true;
}

bool QW_Netchan_CanPacket(const qw_netchan_t *chan, double curtime)
{
    if (!chan) {
        return false;
    }
    if (chan->remote_address.type == QW_NA_LOOPBACK) {
        return true;
    }
    return chan->cleartime < curtime + 0.25;
}

bool QW_Netchan_CanReliable(const qw_netchan_t *chan, double curtime)
{
    if (!chan || chan->reliable_length > 0) {
        return false;
    }
    return QW_Netchan_CanPacket(chan, curtime);
}

void QW_Netchan_OutOfBand(qw_netsrc_t sock, const qw_netadr_t *adr, int length, const byte *data)
{
    if (!adr || !data || length < 0) {
        return;
    }
    byte send_buf[QW_MAX_MSGLEN + 64];
    if (length + 4 > (int)sizeof(send_buf)) {
        length = (int)sizeof(send_buf) - 4;
    }
    send_buf[0] = 0xff;
    send_buf[1] = 0xff;
    send_buf[2] = 0xff;
    send_buf[3] = 0xff;
    if (length > 0) {
        memcpy(send_buf + 4, data, (size_t)length);
    }
    QW_NET_SendPacket(sock, length + 4, send_buf, adr);
}

void QW_Netchan_OutOfBandPrint(qw_netsrc_t sock, const qw_netadr_t *adr, const char *fmt, ...)
{
    char text[QW_MAX_MSGLEN];
    va_list args;
    va_start(args, fmt);
    int len = Q_vsnprintf(text, sizeof(text), fmt, args);
    va_end(args);
    if (len < 0) {
        return;
    }
    if ((size_t)len >= sizeof(text)) {
        len = (int)sizeof(text) - 1;
    }
    QW_Netchan_OutOfBand(sock, adr, len, (const byte *)text);
}

void QW_Netchan_Transmit(qw_netchan_t *chan, int length, const byte *data, double curtime)
{
    if (!chan) {
        return;
    }

    if (chan->message.overflowed) {
        chan->fatal_error = true;
        Com_WPrintf("QW_Netchan_Transmit: %s outgoing reliable buffer overflow\n",
                    QW_NET_AdrToString(&chan->remote_address));
        return;
    }

    bool send_reliable = false;
    if (chan->incoming_acknowledged > chan->last_reliable_sequence &&
        chan->incoming_reliable_acknowledged != chan->reliable_sequence) {
        send_reliable = true;
    }

    if (!chan->reliable_length && chan->message.cursize > 0) {
        memcpy(chan->reliable_buf, chan->message_buf, chan->message.cursize);
        chan->reliable_length = (int)chan->message.cursize;
        SZ_Clear(&chan->message);
        chan->reliable_sequence ^= 1;
        send_reliable = true;
    }

    byte send_buf[QW_MAX_MSGLEN + 64];
    sizebuf_t send;
    SZ_InitWrite(&send, send_buf, sizeof(send_buf));

    uint32_t w1 = ((uint32_t)chan->outgoing_sequence & 0x7fffffffu) |
                  ((uint32_t)(send_reliable ? 1u : 0u) << 31);
    uint32_t w2 = ((uint32_t)chan->incoming_sequence & 0x7fffffffu) |
                  ((uint32_t)(chan->incoming_reliable_sequence & 1) << 31);

    chan->outgoing_sequence++;

    SZ_WriteLong(&send, (int)w1);
    SZ_WriteLong(&send, (int)w2);

    /* Client -> Server packets always include 16-bit qport */
    if (chan->sock == QW_NS_CLIENT) {
        SZ_WriteShort(&send, chan->qport);
    }

    if (send_reliable) {
        SZ_Write(&send, chan->reliable_buf, (size_t)chan->reliable_length);
        chan->last_reliable_sequence = chan->outgoing_sequence - 1;
    }

    if (length > 0 && data) {
        if (send.cursize + (uint32_t)length <= send.maxsize) {
            SZ_Write(&send, data, (size_t)length);
        }
    }

    QW_NET_SendPacket(chan->sock, (int)send.cursize, send.data, &chan->remote_address);

    if (chan->cleartime < curtime) {
        chan->cleartime = curtime + (double)send.cursize * chan->rate;
    } else {
        chan->cleartime += (double)send.cursize * chan->rate;
    }
}

bool QW_Netchan_Process(qw_netchan_t *chan, sizebuf_t *msg, double curtime)
{
    if (!chan || !msg || msg->cursize < 8u) {
        return false;
    }

    msg->readcount = 0;
    uint32_t seq = (uint32_t)SZ_ReadLong(msg);
    uint32_t seq_ack = (uint32_t)SZ_ReadLong(msg);

    /* Server reading from client skips 16-bit qport */
    if (chan->sock == QW_NS_SERVER) {
        if (SZ_Remaining(msg) < 2u) {
            return false;
        }
        (void)SZ_ReadShort(msg);
    }

    int reliable_message = (int)((seq >> 31) & 1u);
    int reliable_ack = (int)((seq_ack >> 31) & 1u);
    int sequence = (int)(seq & 0x7fffffffu);
    int sequence_ack = (int)(seq_ack & 0x7fffffffu);

    if (sequence <= chan->incoming_sequence) {
        return false;
    }

    chan->dropped = sequence - (chan->incoming_sequence + 1);
    if (chan->dropped == 0) {
        chan->good_count++;
    }

    if (reliable_ack == chan->reliable_sequence) {
        chan->reliable_length = 0;
    }

    chan->incoming_sequence = sequence;
    chan->incoming_acknowledged = sequence_ack;
    chan->incoming_reliable_acknowledged = reliable_ack;
    if (reliable_message) {
        chan->incoming_reliable_sequence ^= 1;
    }

    chan->last_received = curtime;
    return true;
}

uint32_t QW_ComputeVFSFileChecksum(const char *vfs_path)
{
    if (!vfs_path || !vfs_path[0]) {
        return 0u;
    }
    void *data = NULL;
    int len = FS_LoadFile(vfs_path, &data);
    if (!data || len <= 0) {
        if (data) {
            FS_FreeFile(data);
        }
        return 0u;
    }
    /* QuakeWorld pmodel/emodel userinfo values use 16-bit CCITT CRC_Block
     * (retail progs/player.mdl = 33168, progs/eyes.mdl = 6967). */
    uint32_t sum = (uint32_t)CRC_Block((const byte *)data, (size_t)len);
    FS_FreeFile(data);
    return sum;
}
