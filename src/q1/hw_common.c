/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 1997-1998 Raven Software Corp.
Copyright (C) 2005-2012 O.Sezer <sezero@users.sourceforge.net>
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "q1/hw_defs.h"
#include "q1/q1_net.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/intreadwrite.h"
#include "system/system.h"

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
#define HW_INVALID_SOCK ((intptr_t)INVALID_SOCKET)
#define HW_TO_OS_SOCK(s) ((SOCKET)(s))
#define HW_CLOSE_SOCK(s) closesocket((SOCKET)(s))
#else
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#define HW_INVALID_SOCK ((intptr_t)-1)
#define HW_TO_OS_SOCK(s) ((int)(s))
#define HW_CLOSE_SOCK(s) close((int)(s))
#endif

/* =========================================================================
 * Raven Software HexenWorld Static Huffman Packet Compression
 * (Frequency table and canonical tree algorithm per Raven Software GPL
 *  HexenWorld / Hammer of Thyrion uhexen2 huffman.c + hufffreq.h)
 * ========================================================================= */

typedef struct hw_huffnode_s {
    struct hw_huffnode_s *zero;
    struct hw_huffnode_s *one;
    float                 freq;
    byte                  val;
} hw_huffnode_t;

typedef struct {
    uint32_t    bits;
    int         len;
} hw_hufftab_t;

static const float hw_huff_freq[256] = {
    0.14473691f, 0.01147017f, 0.00167522f, 0.03831121f,
    0.00356579f, 0.03811315f, 0.00178254f, 0.00199644f,
    0.00183511f, 0.00225716f, 0.00211240f, 0.00308829f,
    0.00172852f, 0.00186608f, 0.00215921f, 0.00168891f,
    0.00168603f, 0.00218586f, 0.00284414f, 0.00161833f,
    0.00196043f, 0.00151029f, 0.00173932f, 0.00218370f,
    0.00934121f, 0.00220530f, 0.00381211f, 0.00185456f,
    0.00194675f, 0.00161977f, 0.00186680f, 0.00182071f,
    0.06421956f, 0.00537786f, 0.00514019f, 0.00487155f,
    0.00493925f, 0.00503143f, 0.00514019f, 0.00453520f,
    0.00454241f, 0.00485642f, 0.00422407f, 0.00593387f,
    0.00458130f, 0.00343687f, 0.00342823f, 0.00531592f,
    0.00324890f, 0.00333388f, 0.00308613f, 0.00293776f,
    0.00258918f, 0.00259278f, 0.00377105f, 0.00267488f,
    0.00227516f, 0.00415997f, 0.00248763f, 0.00301555f,
    0.00220962f, 0.00206990f, 0.00270369f, 0.00231694f,
    0.00273826f, 0.00450928f, 0.00384380f, 0.00504728f,
    0.00221251f, 0.00376961f, 0.00232990f, 0.00312574f,
    0.00291688f, 0.00280236f, 0.00252436f, 0.00229461f,
    0.00294353f, 0.00241201f, 0.00366590f, 0.00199860f,
    0.00257838f, 0.00225860f, 0.00260646f, 0.00187256f,
    0.00266552f, 0.00242641f, 0.00219450f, 0.00192082f,
    0.00182071f, 0.02185930f, 0.00157439f, 0.00164353f,
    0.00161401f, 0.00187544f, 0.00186248f, 0.03338637f,
    0.00186968f, 0.00172132f, 0.00148509f, 0.00177749f,
    0.00144620f, 0.00192442f, 0.00169683f, 0.00209439f,
    0.00209439f, 0.00259062f, 0.00194531f, 0.00182359f,
    0.00159096f, 0.00145196f, 0.00128199f, 0.00158376f,
    0.00171412f, 0.00243433f, 0.00345704f, 0.00156359f,
    0.00145700f, 0.00157007f, 0.00232342f, 0.00154198f,
    0.00140730f, 0.00288807f, 0.00152830f, 0.00151246f,
    0.00250203f, 0.00224420f, 0.00161761f, 0.00714383f,
    0.08188576f, 0.00802537f, 0.00119484f, 0.00123805f,
    0.05632671f, 0.00305156f, 0.00105584f, 0.00105368f,
    0.00099246f, 0.00090459f, 0.00109473f, 0.00115379f,
    0.00261223f, 0.00105656f, 0.00124381f, 0.00100326f,
    0.00127550f, 0.00089739f, 0.00162481f, 0.00100830f,
    0.00097229f, 0.00078864f, 0.00107240f, 0.00084409f,
    0.00265760f, 0.00116891f, 0.00073102f, 0.00075695f,
    0.00093916f, 0.00106880f, 0.00086786f, 0.00185600f,
    0.00608367f, 0.00133600f, 0.00075695f, 0.00122077f,
    0.00566955f, 0.00108249f, 0.00259638f, 0.00077063f,
    0.00166586f, 0.00090387f, 0.00087074f, 0.00084914f,
    0.00130935f, 0.00162409f, 0.00085922f, 0.00093340f,
    0.00093844f, 0.00087722f, 0.00108249f, 0.00098598f,
    0.00095933f, 0.00427593f, 0.00496661f, 0.00102775f,
    0.00159312f, 0.00118404f, 0.00114947f, 0.00104936f,
    0.00154342f, 0.00140082f, 0.00115883f, 0.00110769f,
    0.00161112f, 0.00169107f, 0.00107816f, 0.00142747f,
    0.00279804f, 0.00085922f, 0.00116315f, 0.00119484f,
    0.00128559f, 0.00146204f, 0.00130215f, 0.00101551f,
    0.00091756f, 0.00161184f, 0.00236375f, 0.00131872f,
    0.00214120f, 0.00088875f, 0.00138570f, 0.00211960f,
    0.00094060f, 0.00088083f, 0.00094564f, 0.00090243f,
    0.00106160f, 0.00088659f, 0.00114514f, 0.00095861f,
    0.00108753f, 0.00124165f, 0.00427016f, 0.00159384f,
    0.00170547f, 0.00104431f, 0.00091395f, 0.00095789f,
    0.00134681f, 0.00095213f, 0.00105944f, 0.00094132f,
    0.00141883f, 0.00102127f, 0.00101911f, 0.00082105f,
    0.00158448f, 0.00102631f, 0.00087938f, 0.00139290f,
    0.00114658f, 0.00095501f, 0.00161329f, 0.00126542f,
    0.00113218f, 0.00123661f, 0.00101695f, 0.00112930f,
    0.00317976f, 0.00085346f, 0.00101190f, 0.00189849f,
    0.00105728f, 0.00186824f, 0.00092908f, 0.00160896f
};

static hw_huffnode_t hw_huff_nodes[512];
static hw_huffnode_t *hw_huff_tree = NULL;
static hw_hufftab_t  hw_huff_lookup[256];
static bool          hw_huff_ready = false;

static const byte hw_bit_masks[8] = {
    0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80
};

static inline void HW_PutBit(byte *buf, int pos, int bit)
{
    if (bit) {
        buf[pos >> 3] |= hw_bit_masks[pos & 7];
    } else {
        buf[pos >> 3] &= (byte)~hw_bit_masks[pos & 7];
    }
}

static inline int HW_GetBit(const byte *buf, int pos)
{
    return (buf[pos >> 3] & hw_bit_masks[pos & 7]) ? 1 : 0;
}

static void HW_FindTab(const hw_huffnode_t *node, int len, uint32_t bits)
{
    if (!node || len >= 32) {
        return;
    }
    if (node->zero) {
        HW_FindTab(node->zero, len + 1, bits << 1);
        HW_FindTab(node->one,  len + 1, (bits << 1) | 1u);
        return;
    }
    hw_huff_lookup[node->val].len = len;
    hw_huff_lookup[node->val].bits = bits;
}

void HW_Huff_Init(void)
{
    if (hw_huff_ready) {
        return;
    }

    memset(hw_huff_nodes, 0, sizeof(hw_huff_nodes));
    memset(hw_huff_lookup, 0, sizeof(hw_huff_lookup));

    hw_huffnode_t *work[256];
    hw_huffnode_t *tmp = hw_huff_nodes;

    for (int i = 0; i < 256; i++, tmp++) {
        tmp->val  = (byte)i;
        tmp->freq = hw_huff_freq[i];
        tmp->zero = NULL;
        tmp->one  = NULL;
        work[i]   = tmp;
    }

    for (int i = 0; i < 255; i++, tmp++) {
        int minat1 = -1, minat2 = -1;
        float min1 = 1e30f, min2 = 1e30f;

        for (int j = 0; j < 256; j++) {
            if (!work[j]) {
                continue;
            }
            if (work[j]->freq < min1) {
                minat2 = minat1;
                min2   = min1;
                minat1 = j;
                min1   = work[j]->freq;
            } else if (work[j]->freq < min2) {
                minat2 = j;
                min2   = work[j]->freq;
            }
        }

        if (minat1 < 0 || minat2 < 0) {
            return;
        }
        tmp->zero    = work[minat2];
        tmp->one     = work[minat1];
        tmp->freq    = work[minat2]->freq + work[minat1]->freq;
        tmp->val     = 0xff;
        work[minat1] = tmp;
        work[minat2] = NULL;
    }

    hw_huff_tree = --tmp;
    HW_FindTab(hw_huff_tree, 0, 0);
    hw_huff_ready = true;
}

bool HW_Huff_Encode(const byte *in, int inlen, byte *out, int out_cap, int *outlen)
{
    if (!hw_huff_ready) {
        HW_Huff_Init();
    }
    if (!out || !outlen || inlen < 0 || out_cap < 1) {
        return false;
    }
    if (inlen == 0) {
        out[0] = 0xff;
        *outlen = 1;
        return true;
    }
    if (!in || out_cap < inlen + 1) {
        return false;
    }

    int max_payload_bits = (inlen) * 8;
    int bitat = 0;

    for (int i = 0; i < inlen; i++) {
        int len = hw_huff_lookup[in[i]].len;
        if (len <= 0 || bitat + len >= max_payload_bits) {
            /* Would not shrink below raw size: emit uncompressed escape (0xff) */
            out[0] = 0xff;
            memcpy(out + 1, in, (size_t)inlen);
            *outlen = inlen + 1;
            return true;
        }
        uint32_t t = hw_huff_lookup[in[i]].bits;
        for (int j = 0; j < len; j++) {
            HW_PutBit(out + 1, bitat + len - j - 1, (int)(t & 1u));
            t >>= 1;
        }
        bitat += len;
    }

    int encoded_len = 1 + (bitat + 7) / 8;
    if (encoded_len >= inlen + 1) {
        out[0] = 0xff;
        memcpy(out + 1, in, (size_t)inlen);
        *outlen = inlen + 1;
        return true;
    }

    out[0] = (byte)(8 * (encoded_len - 1) - bitat);
    *outlen = encoded_len;
    return true;
}

bool HW_Huff_Decode(const byte *in, int inlen, byte *out, int out_cap, int *outlen)
{
    if (!hw_huff_ready) {
        HW_Huff_Init();
    }
    if (!outlen) {
        return false;
    }
    *outlen = 0;
    if (!in || !out || inlen <= 0 || out_cap < 0) {
        return false;
    }

    int payload_bytes = inlen - 1;
    if (in[0] == 0xff) {
        if (payload_bytes > out_cap) {
            return false;
        }
        if (payload_bytes > 0) {
            memcpy(out, in + 1, (size_t)payload_bytes);
        }
        *outlen = payload_bytes;
        return true;
    }

    int pad_bits = in[0];
    if (pad_bits > 7) {
        return false;
    }
    int tbits = payload_bytes * 8 - pad_bits;
    if (tbits < 0) {
        return false;
    }

    int bits = 0;
    int produced = 0;
    while (bits < tbits) {
        const hw_huffnode_t *node = hw_huff_tree;
        while (node && node->zero) {
            if (bits >= tbits) {
                /* Truncated codeword */
                return false;
            }
            node = HW_GetBit(in + 1, bits) ? node->one : node->zero;
            bits++;
        }
        if (!node || produced >= out_cap) {
            return false;
        }
        out[produced++] = node->val;
    }

    *outlen = produced;
    return true;
}

/* =========================================================================
 * HexenWorld Usercmd Wire Codec (exact msg_io.c #ifdef H2W layout)
 * ========================================================================= */

static int HW_Angle2Short(float x)
{
    if (x >= 0.0f) {
        return ((int)(x * (65536.0f / 360.0f) + 0.5f)) & 65535;
    }
    return ((int)(x * (65536.0f / 360.0f) - 0.5f)) & 65535;
}

static float HW_Short2Angle(int16_t x)
{
    return (float)x * (360.0f / 65536.0f);
}

static int8_t HW_ClampMoveChar(int16_t move)
{
    int v = (int)(move * 0.25f);
    if (v < -127) v = -127;
    if (v >  127) v =  127;
    return (int8_t)v;
}

void HW_MSG_WriteUsercmd(sizebuf_t *buf, const hw_usercmd_t *cmd, bool long_msg)
{
    if (!buf || !cmd) {
        return;
    }

    int bits = 0;
    if (cmd->angles[0] != 0.0f) bits |= HW_CM_ANGLE1;
    if (cmd->angles[2] != 0.0f) bits |= HW_CM_ANGLE3;
    if (cmd->forwardmove != 0)  bits |= HW_CM_FORWARD;
    if (cmd->sidemove != 0)     bits |= HW_CM_SIDE;
    if (cmd->upmove != 0)       bits |= HW_CM_UP;
    if (cmd->buttons != 0)      bits |= HW_CM_BUTTONS;
    if (cmd->impulse != 0)      bits |= HW_CM_IMPULSE;
    if (cmd->msec != 0)         bits |= HW_CM_MSEC;

    SZ_WriteByte(buf, bits);
    if (long_msg) {
        SZ_WriteByte(buf, cmd->light_level);
    }

    if (bits & HW_CM_ANGLE1) {
        SZ_WriteShort(buf, HW_Angle2Short(cmd->angles[0]));
    }
    SZ_WriteShort(buf, HW_Angle2Short(cmd->angles[1]));
    if (bits & HW_CM_ANGLE3) {
        SZ_WriteShort(buf, HW_Angle2Short(cmd->angles[2]));
    }

    if (bits & HW_CM_FORWARD) {
        SZ_WriteByte(buf, (byte)HW_ClampMoveChar(cmd->forwardmove));
    }
    if (bits & HW_CM_SIDE) {
        SZ_WriteByte(buf, (byte)HW_ClampMoveChar(cmd->sidemove));
    }
    if (bits & HW_CM_UP) {
        SZ_WriteByte(buf, (byte)HW_ClampMoveChar(cmd->upmove));
    }

    if (bits & HW_CM_BUTTONS) {
        SZ_WriteByte(buf, cmd->buttons);
    }
    if (bits & HW_CM_IMPULSE) {
        SZ_WriteByte(buf, cmd->impulse);
    }
    if (bits & HW_CM_MSEC) {
        SZ_WriteByte(buf, cmd->msec);
    }
}

void HW_MSG_ReadUsercmd(sizebuf_t *msg, hw_usercmd_t *move, bool long_msg)
{
    if (!msg || !move) {
        return;
    }
    memset(move, 0, sizeof(*move));

    int bits = SZ_ReadByte(msg);
    if (bits < 0) {
        return;
    }
    if (long_msg) {
        int ll = SZ_ReadByte(msg);
        move->light_level = (ll >= 0) ? (byte)ll : 0;
    }

    if (bits & HW_CM_ANGLE1) {
        move->angles[0] = HW_Short2Angle((int16_t)SZ_ReadShort(msg));
    }
    move->angles[1] = HW_Short2Angle((int16_t)SZ_ReadShort(msg));
    if (bits & HW_CM_ANGLE3) {
        move->angles[2] = HW_Short2Angle((int16_t)SZ_ReadShort(msg));
    }

    if (bits & HW_CM_FORWARD) {
        move->forwardmove = (int16_t)((int8_t)Q1_MSG_ReadChar(msg) * 4);
    }
    if (bits & HW_CM_SIDE) {
        move->sidemove = (int16_t)((int8_t)Q1_MSG_ReadChar(msg) * 4);
    }
    if (bits & HW_CM_UP) {
        move->upmove = (int16_t)((int8_t)Q1_MSG_ReadChar(msg) * 4);
    }

    if (bits & HW_CM_BUTTONS) {
        move->buttons = (byte)SZ_ReadByte(msg);
    }
    if (bits & HW_CM_IMPULSE) {
        move->impulse = (byte)SZ_ReadByte(msg);
    }
    if (bits & HW_CM_MSEC) {
        move->msec = (byte)SZ_ReadByte(msg);
    }
}

/* Portable 28-byte HexenWorld .qwd usercmd layout:
 * Matches retail 32-bit C struct usercmd_t on disk:
 *   0: byte msec + 3 pad bytes
 *   4: float angles[3] (12 bytes)
 *  16: short forwardmove, sidemove, upmove (6 bytes)
 *  22: byte buttons, impulse, light_level + 3 pad bytes -> 28 bytes total */
void HW_WriteDemoUsercmd(byte out[HW_DEMO_USERCMD_BYTES], const hw_usercmd_t *cmd)
{
    memset(out, 0, HW_DEMO_USERCMD_BYTES);
    if (!cmd) {
        return;
    }
    out[0] = cmd->msec;
    for (int i = 0; i < 3; i++) {
        union { float f; uint32_t u; } v;
        v.f = cmd->angles[i];
        WL32(out + 4 + i * 4, v.u);
    }
    WL16(out + 16, (uint16_t)cmd->forwardmove);
    WL16(out + 18, (uint16_t)cmd->sidemove);
    WL16(out + 20, (uint16_t)cmd->upmove);
    out[22] = cmd->buttons;
    out[23] = cmd->impulse;
    out[24] = cmd->light_level;
}

void HW_ReadDemoUsercmd(const byte in[HW_DEMO_USERCMD_BYTES], hw_usercmd_t *cmd)
{
    memset(cmd, 0, sizeof(*cmd));
    if (!in) {
        return;
    }
    cmd->msec = in[0];
    for (int i = 0; i < 3; i++) {
        union { float f; uint32_t u; } v;
        v.u = RL32(in + 4 + i * 4);
        cmd->angles[i] = v.f;
    }
    cmd->forwardmove = (int16_t)RL16(in + 16);
    cmd->sidemove    = (int16_t)RL16(in + 18);
    cmd->upmove      = (int16_t)RL16(in + 20);
    cmd->buttons     = in[22];
    cmd->impulse     = in[23];
    cmd->light_level = in[24];
}

/* =========================================================================
 * HexenWorld 40-bit packed missile encoding (svc_packmissile)
 * ========================================================================= */

void HW_PackMissileBits(const vec3_t origin, int type, byte out_bits[5])
{
    int x = ((int)(origin[0] + 4096.0f)) >> 1;
    int y = ((int)(origin[1] + 4096.0f)) >> 1;
    int z = ((int)(origin[2] + 4096.0f)) >> 1;
    x &= 4095;
    y &= 4095;
    z &= 4095;
    type &= 15;

    out_bits[0] = (byte)(x & 0xff);
    out_bits[1] = (byte)(((x >> 8) & 0x0f) | ((y & 0x0f) << 4));
    out_bits[2] = (byte)((y >> 4) & 0xff);
    out_bits[3] = (byte)(z & 0xff);
    out_bits[4] = (byte)(((z >> 8) & 0x0f) | (type << 4));
}

void HW_UnpackMissileBits(const byte bits[5], vec3_t out_origin, int *out_type)
{
    int x = bits[0] + ((bits[1] & 15) << 8);
    int y = (bits[1] >> 4) + (bits[2] << 4);
    int z = bits[3] + ((bits[4] & 15) << 8);
    int type = (bits[4] >> 4) & 15;

    out_origin[0] = (float)((x << 1) - 4096);
    out_origin[1] = (float)((y << 1) - 4096);
    out_origin[2] = (float)((z << 1) - 4096);
    if (out_type) {
        *out_type = type;
    }
}

/* =========================================================================
 * HexenWorld Demo Frame Header Parser
 * ========================================================================= */

bool HW_ParseDemoFrameHeader(const byte *buf, size_t len,
                             double *out_time, int *out_type,
                             size_t *out_header_bytes)
{
    if (!buf || len < 5u) {
        return false;
    }
    union { uint32_t u; float f; } t;
    t.u = RL32(buf);
    if (!isfinite(t.f)) {
        return false;
    }
    int type = buf[4];
    if (type != HW_DEM_CMD && type != HW_DEM_READ && type != HW_DEM_SET) {
        return false;
    }
    if (out_time) *out_time = (double)t.f;
    if (out_type) *out_type = type;
    if (out_header_bytes) *out_header_bytes = 5u;
    return true;
}

/* =========================================================================
 * Dual Transport: Loopback Queue + Huffman-Framed Non-Blocking IPv4 UDP
 * ========================================================================= */

#define HW_LOOP_QUEUE_MASK      63
#define HW_MAX_UDP_PACKET       (HW_MAX_MSGLEN + 64)

typedef struct {
    byte        data[HW_MAX_UDP_PACKET];
    int         len;
} hw_loopmsg_t;

typedef struct {
    hw_loopmsg_t    msgs[HW_LOOP_QUEUE_MASK + 1];
    int             get;
    int             send;
} hw_loopback_t;

static hw_loopback_t hw_loopbacks[2];
static intptr_t      hw_udp_sockets[2] = { HW_INVALID_SOCK, HW_INVALID_SOCK };
static int           hw_listen_port = 0;
static bool          hw_net_inited = false;
#ifdef _WIN32
static bool          hw_wsa_started = false;
#endif

static void HW_NET_EnsureSocketsReady(void)
{
#ifdef _WIN32
    if (!hw_wsa_started) {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
            hw_wsa_started = true;
        }
    }
#endif
}

static intptr_t HW_NET_OpenUDPSocket(int port, bool reuse)
{
    HW_NET_EnsureSocketsReady();

    intptr_t s = (intptr_t)socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == HW_INVALID_SOCK) {
        return HW_INVALID_SOCK;
    }

#ifdef _WIN32
    u_long nonblock = 1;
    ioctlsocket(HW_TO_OS_SOCK(s), FIONBIO, &nonblock);
#else
    int flags = fcntl(HW_TO_OS_SOCK(s), F_GETFL, 0);
    if (flags >= 0) {
        fcntl(HW_TO_OS_SOCK(s), F_SETFL, flags | O_NONBLOCK);
    }
#endif

    if (reuse) {
        int one = 1;
        setsockopt(HW_TO_OS_SOCK(s), SOL_SOCKET, SO_REUSEADDR,
                   (const char *)&one, sizeof(one));
    }

    int rcvbuf = 131072;
    setsockopt(HW_TO_OS_SOCK(s), SOL_SOCKET, SO_RCVBUF,
               (const char *)&rcvbuf, sizeof(rcvbuf));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = (port > 0) ? htons((uint16_t)port) : 0;

    if (bind(HW_TO_OS_SOCK(s), (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        HW_CLOSE_SOCK(s);
        return HW_INVALID_SOCK;
    }
    return s;
}

void HW_NET_Init(void)
{
    HW_Huff_Init();
    if (hw_net_inited) {
        return;
    }
    HW_NET_EnsureSocketsReady();
    memset(hw_loopbacks, 0, sizeof(hw_loopbacks));
    hw_udp_sockets[QW_NS_CLIENT] = HW_INVALID_SOCK;
    hw_udp_sockets[QW_NS_SERVER] = HW_INVALID_SOCK;
    hw_listen_port = 0;
    hw_net_inited = true;
}

void HW_NET_Shutdown(void)
{
    for (int i = 0; i < 2; i++) {
        if (hw_udp_sockets[i] != HW_INVALID_SOCK) {
            HW_CLOSE_SOCK(hw_udp_sockets[i]);
            hw_udp_sockets[i] = HW_INVALID_SOCK;
        }
    }
    hw_listen_port = 0;
    memset(hw_loopbacks, 0, sizeof(hw_loopbacks));
    hw_net_inited = false;
}

void HW_NET_ClearLoopback(void)
{
    memset(hw_loopbacks, 0, sizeof(hw_loopbacks));
}

bool HW_NET_Listen(bool enable, int port)
{
    if (!hw_net_inited) {
        HW_NET_Init();
    }
    if (!enable) {
        if (hw_udp_sockets[QW_NS_SERVER] != HW_INVALID_SOCK) {
            HW_CLOSE_SOCK(hw_udp_sockets[QW_NS_SERVER]);
            hw_udp_sockets[QW_NS_SERVER] = HW_INVALID_SOCK;
        }
        hw_listen_port = 0;
        return true;
    }

    if (port <= 0) {
        port = HW_PORT_SERVER;
    }
    if (hw_udp_sockets[QW_NS_SERVER] != HW_INVALID_SOCK && hw_listen_port == port) {
        return true;
    }
    if (hw_udp_sockets[QW_NS_SERVER] != HW_INVALID_SOCK) {
        HW_CLOSE_SOCK(hw_udp_sockets[QW_NS_SERVER]);
        hw_udp_sockets[QW_NS_SERVER] = HW_INVALID_SOCK;
    }

    intptr_t s = HW_NET_OpenUDPSocket(port, true);
    if (s == HW_INVALID_SOCK) {
        Com_WPrintf("HexenWorld: failed to bind UDP port %d\n", port);
        hw_listen_port = 0;
        return false;
    }

    struct sockaddr_in bound;
    socklen_t blen = sizeof(bound);
    if (getsockname(HW_TO_OS_SOCK(s), (struct sockaddr *)&bound, &blen) == 0) {
        hw_listen_port = ntohs(bound.sin_port);
    } else {
        hw_listen_port = port;
    }

    hw_udp_sockets[QW_NS_SERVER] = s;
    Com_Printf("HexenWorld UDP socket bound to port %d (Huffman compression active)\n",
               hw_listen_port);
    return true;
}

bool HW_NET_IsListening(void)
{
    return hw_udp_sockets[QW_NS_SERVER] != HW_INVALID_SOCK;
}

int HW_NET_ListenPort(void)
{
    return hw_listen_port;
}

void HW_NET_EnsureClientSocket(void)
{
    if (!hw_net_inited) {
        HW_NET_Init();
    }
    if (hw_udp_sockets[QW_NS_CLIENT] == HW_INVALID_SOCK) {
        hw_udp_sockets[QW_NS_CLIENT] = HW_NET_OpenUDPSocket(0, false);
    }
}

void HW_NET_SendPacket(qw_netsrc_t sock, int length, const void *data, const qw_netadr_t *to)
{
    if (!data || !to || length <= 0 || length > HW_MAX_MSGLEN + HW_PACKET_HEADER) {
        return;
    }
    if (!hw_net_inited) {
        HW_NET_Init();
    }

    /* HexenWorld Huffman-compresses EVERY packet (OOB and connected) at the
     * transport layer so both loopback and UDP exercise the exact wire format. */
    byte huffbuf[HW_MAX_UDP_PACKET];
    int hufflen = 0;
    if (!HW_Huff_Encode((const byte *)data, length, huffbuf, (int)sizeof(huffbuf), &hufflen)) {
        return;
    }

    if (to->type == QW_NA_LOOPBACK) {
        qw_netsrc_t dst = (sock == QW_NS_CLIENT) ? QW_NS_SERVER : QW_NS_CLIENT;
        hw_loopback_t *loop = &hw_loopbacks[dst];
        int slot = loop->send & HW_LOOP_QUEUE_MASK;
        loop->send++;
        memcpy(loop->msgs[slot].data, huffbuf, (size_t)hufflen);
        loop->msgs[slot].len = hufflen;
        return;
    }

    if (to->type != QW_NA_IP) {
        return;
    }

    if (sock == QW_NS_CLIENT && hw_udp_sockets[QW_NS_CLIENT] == HW_INVALID_SOCK) {
        HW_NET_EnsureClientSocket();
    }
    intptr_t os_sock = hw_udp_sockets[sock];
    if (os_sock == HW_INVALID_SOCK) {
        return;
    }

    struct sockaddr_in sadr;
    memset(&sadr, 0, sizeof(sadr));
    sadr.sin_family = AF_INET;
    memcpy(&sadr.sin_addr, to->ip, 4);
    sadr.sin_port = to->port;

    (void)sendto(HW_TO_OS_SOCK(os_sock), (const char *)huffbuf, hufflen, 0,
                 (const struct sockaddr *)&sadr, sizeof(sadr));
}

bool HW_NET_GetPacket(qw_netsrc_t sock, qw_netadr_t *from, sizebuf_t *msg)
{
    if (!from || !msg || !msg->data || msg->maxsize <= 0) {
        return false;
    }
    if (!hw_net_inited) {
        HW_NET_Init();
    }

    /* 1. Drain loopback queue first */
    hw_loopback_t *loop = &hw_loopbacks[sock];
    if (loop->send - loop->get > HW_LOOP_QUEUE_MASK + 1) {
        loop->get = loop->send - (HW_LOOP_QUEUE_MASK + 1);
    }
    while (loop->get < loop->send) {
        int slot = loop->get & HW_LOOP_QUEUE_MASK;
        loop->get++;

        int decoded_len = 0;
        if (!HW_Huff_Decode(loop->msgs[slot].data, loop->msgs[slot].len,
                            msg->data, (int)msg->maxsize, &decoded_len)) {
            continue;
        }
        msg->cursize = (size_t)decoded_len;
        msg->readcount = 0;
        msg->overflowed = false;
        memset(from, 0, sizeof(*from));
        from->type = QW_NA_LOOPBACK;
        return true;
    }

    /* 2. Poll non-blocking IPv4 UDP socket */
    intptr_t os_sock = hw_udp_sockets[sock];
    if (os_sock == HW_INVALID_SOCK) {
        return false;
    }

    byte huffbuf[HW_MAX_UDP_PACKET];
    struct sockaddr_in sadr;
    socklen_t slen = sizeof(sadr);
    int ret = (int)recvfrom(HW_TO_OS_SOCK(os_sock), (char *)huffbuf,
                            (int)sizeof(huffbuf), 0,
                            (struct sockaddr *)&sadr, &slen);
    if (ret <= 0) {
        return false;
    }

    int decoded_len = 0;
    if (!HW_Huff_Decode(huffbuf, ret, msg->data, (int)msg->maxsize, &decoded_len)) {
        return false;
    }

    memset(from, 0, sizeof(*from));
    from->type = QW_NA_IP;
    memcpy(from->ip, &sadr.sin_addr, 4);
    from->port = sadr.sin_port;

    msg->cursize = (size_t)decoded_len;
    msg->readcount = 0;
    msg->overflowed = false;
    return true;
}

/* =========================================================================
 * HexenWorld Netchan (8-byte sequence/ack header, no qport)
 * ========================================================================= */

void HW_Netchan_Init(void)
{
    HW_Huff_Init();
}

void HW_Netchan_Setup(qw_netsrc_t sock, hw_netchan_t *chan, const qw_netadr_t *adr)
{
    if (!chan || !adr) {
        return;
    }
    memset(chan, 0, sizeof(*chan));
    chan->sock = sock;
    chan->remote_address = *adr;
    chan->rate = 1.0 / 2500.0;
    chan->outgoing_sequence = 1;
    SZ_InitWrite(&chan->message, chan->message_buf, sizeof(chan->message_buf));
    chan->message.allowoverflow = true;
}

bool HW_Netchan_CanPacket(const hw_netchan_t *chan, double curtime)
{
    if (!chan) {
        return false;
    }
    if (chan->remote_address.type == QW_NA_LOOPBACK) {
        return true;
    }
    return chan->cleartime < curtime + 200.0 * chan->rate;
}

bool HW_Netchan_CanReliable(const hw_netchan_t *chan, double curtime)
{
    if (!chan || chan->reliable_length > 0) {
        return false;
    }
    return HW_Netchan_CanPacket(chan, curtime);
}

void HW_Netchan_OutOfBand(qw_netsrc_t sock, const qw_netadr_t *adr, int length, const byte *data)
{
    if (!adr || !data || length < 0 || length > HW_MAX_MSGLEN) {
        return;
    }
    byte send_buf[HW_MAX_MSGLEN + HW_PACKET_HEADER];
    sizebuf_t send;
    SZ_InitWrite(&send, send_buf, sizeof(send_buf));
    SZ_WriteLong(&send, -1);
    if (length > 0) {
        SZ_Write(&send, data, (size_t)length);
    }
    HW_NET_SendPacket(sock, (int)send.cursize, send.data, adr);
}

void HW_Netchan_OutOfBandPrint(qw_netsrc_t sock, const qw_netadr_t *adr, const char *fmt, ...)
{
    char string[HW_MAX_MSGLEN];
    va_list args;
    va_start(args, fmt);
    int len = Q_vsnprintf(string, sizeof(string), fmt, args);
    va_end(args);
    if (len < 0) {
        return;
    }
    if (len >= (int)sizeof(string)) {
        len = (int)sizeof(string) - 1;
    }
    HW_Netchan_OutOfBand(sock, adr, len, (const byte *)string);
}

void HW_Netchan_Transmit(hw_netchan_t *chan, int length, const byte *data, double curtime)
{
    if (!chan) {
        return;
    }
    if (chan->message.overflowed) {
        chan->fatal_error = true;
        Com_WPrintf("HexenWorld: %s outgoing reliable message overflow\n",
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
        chan->message.cursize = 0;
        chan->reliable_sequence ^= 1;
        send_reliable = true;
    }

    byte send_buf[HW_MAX_MSGLEN + HW_PACKET_HEADER];
    sizebuf_t send;
    SZ_InitWrite(&send, send_buf, sizeof(send_buf));

    uint32_t w1 = ((uint32_t)chan->outgoing_sequence & 0x7fffffffu) |
                  ((uint32_t)(send_reliable ? 1u : 0u) << 31);
    uint32_t w2 = ((uint32_t)chan->incoming_sequence & 0x7fffffffu) |
                  ((uint32_t)(chan->incoming_reliable_sequence & 1) << 31);

    chan->outgoing_sequence++;

    SZ_WriteLong(&send, (int)w1);
    SZ_WriteLong(&send, (int)w2);

    if (send_reliable && chan->reliable_length > 0) {
        SZ_Write(&send, chan->reliable_buf, (size_t)chan->reliable_length);
        chan->last_reliable_sequence = chan->outgoing_sequence - 1;
    }

    if (length > 0 && data && send.maxsize - send.cursize >= (size_t)length) {
        SZ_Write(&send, data, (size_t)length);
    }

    HW_NET_SendPacket(chan->sock, (int)send.cursize, send.data, &chan->remote_address);

    if (chan->cleartime < curtime) {
        chan->cleartime = curtime + (double)send.cursize * chan->rate;
    } else {
        chan->cleartime += (double)send.cursize * chan->rate;
    }
}

bool HW_Netchan_Process(hw_netchan_t *chan, sizebuf_t *msg, double curtime)
{
    if (!chan || !msg || msg->cursize < HW_PACKET_HEADER) {
        return false;
    }

    msg->readcount = 0;
    uint32_t sequence     = (uint32_t)SZ_ReadLong(msg);
    uint32_t sequence_ack = (uint32_t)SZ_ReadLong(msg);
    if (msg->readcount > msg->cursize) {
        return false;
    }

    int reliable_message = (int)((sequence >> 31) & 1u);
    int reliable_ack     = (int)((sequence_ack >> 31) & 1u);

    sequence     &= ~(1u << 31);
    sequence_ack &= ~(1u << 31);

    if ((int)sequence <= chan->incoming_sequence) {
        return false;
    }

    chan->dropped = (int)sequence - (chan->incoming_sequence + 1);
    if (chan->dropped < 0) {
        chan->dropped = 0;
    }
    if (chan->dropped == 0) {
        chan->good_count++;
    }

    if (reliable_ack == chan->reliable_sequence) {
        chan->reliable_length = 0;
    }

    chan->incoming_sequence = (int)sequence;
    chan->incoming_acknowledged = (int)sequence_ack;
    chan->incoming_reliable_acknowledged = reliable_ack;
    if (reliable_message) {
        chan->incoming_reliable_sequence ^= 1;
    }
    chan->last_received = curtime;
    return true;
}
