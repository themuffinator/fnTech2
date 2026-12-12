/*
===========================================================================
Copyright (C) 1997-2001 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * October 1997 Quake II Technology Test (q2-test) protocol 25 demo decoder.
 * Wire layout empirically verified against retail Q2TEST baseq2/pak0.pak
 * demos/demo1.dm2 (590/590 packets, 0 errors).
 */

#include "demo_q2test.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/protocol.h"

#include <string.h>

void Q2TestDemo_Init(q2test_demo_ctx_t *ctx)
{
    if (!ctx)
        return;
    memset(ctx, 0, sizeof(*ctx));
}

bool Q2TestDemo_IsProtocol25Packet(const byte *data, size_t len)
{
    if (!data || len < 5)
        return false;
    if (data[0] != Q2T_SVC_SERVERDATA)
        return false;
    int32_t proto = (int32_t)RL32(data + 1);
    return proto == Q2TEST_PROTOCOL_VERSION;
}

static inline bool q2t_avail(const sizebuf_t *msg, size_t n)
{
    return msg && msg->readcount <= msg->cursize && (msg->cursize - msg->readcount) >= n;
}

static bool q2t_read_u8(sizebuf_t *msg, uint8_t *out)
{
    if (!q2t_avail(msg, 1))
        return false;
    *out = msg->data[msg->readcount++];
    return true;
}

static bool q2t_read_i8(sizebuf_t *msg, int8_t *out)
{
    uint8_t v = 0;
    if (!q2t_read_u8(msg, &v))
        return false;
    *out = (int8_t)v;
    return true;
}

static bool q2t_read_u16(sizebuf_t *msg, uint16_t *out)
{
    if (!q2t_avail(msg, 2))
        return false;
    *out = RL16(msg->data + msg->readcount);
    msg->readcount += 2;
    return true;
}

static bool q2t_read_i16(sizebuf_t *msg, int16_t *out)
{
    uint16_t v = 0;
    if (!q2t_read_u16(msg, &v))
        return false;
    *out = (int16_t)v;
    return true;
}

static bool q2t_read_u32(sizebuf_t *msg, uint32_t *out)
{
    if (!q2t_avail(msg, 4))
        return false;
    *out = RL32(msg->data + msg->readcount);
    msg->readcount += 4;
    return true;
}

static bool q2t_read_i32(sizebuf_t *msg, int32_t *out)
{
    uint32_t v = 0;
    if (!q2t_read_u32(msg, &v))
        return false;
    *out = (int32_t)v;
    return true;
}

static bool q2t_read_string(sizebuf_t *msg, q2proto_string_t *out)
{
    if (!msg || msg->readcount >= msg->cursize)
        return false;
    size_t start = msg->readcount;
    size_t pos = start;
    while (pos < msg->cursize && msg->data[pos] != 0)
        pos++;
    if (pos >= msg->cursize)
        return false; /* unterminated string */
    out->str = (const char *)(msg->data + start);
    out->len = pos - start;
    msg->readcount = pos + 1;
    return true;
}

static bool q2t_read_pos(sizebuf_t *msg, q2proto_vec3_t out)
{
    int16_t c[3];
    if (!q2t_read_i16(msg, &c[0]) || !q2t_read_i16(msg, &c[1]) || !q2t_read_i16(msg, &c[2]))
        return false;
    out[0] = c[0] * 0.125f;
    out[1] = c[1] * 0.125f;
    out[2] = c[2] * 0.125f;
    return true;
}

static bool q2t_read_entity_delta(sizebuf_t *msg, uint16_t w0, q2proto_entity_state_delta_t *delta)
{
    memset(delta, 0, sizeof(*delta));

    uint8_t low = (uint8_t)(w0 & 0x3fu);
    uint16_t hi = 0;
    uint8_t ext = 0;

    if (low & 0x20u) {
        if (!q2t_read_u16(msg, &hi))
            return false;
    }
    if (low & 0x10u) {
        if (!q2t_read_u8(msg, &ext))
            return false;
    }

    if (hi & 0x0008u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_MODELINDEX;
        delta->modelindex = v;
    }
    if (hi & 0x0800u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_MODELINDEX2;
        delta->modelindex2 = v;
    }
    if (hi & 0x1000u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_MODELINDEX3;
        delta->modelindex3 = v;
    }
    if (hi & 0x2000u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_MODELINDEX4;
        delta->modelindex4 = v;
    }

    if (low & 0x08u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_FRAME;
        delta->frame = v;
    }
    if (hi & 0x0100u) {
        uint16_t v = 0;
        if (!q2t_read_u16(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_FRAME;
        delta->frame = v;
    }

    if (hi & 0x8000u) {
        uint32_t v = 0;
        if (!q2t_read_u32(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_SKINNUM;
        delta->skinnum = v;
    } else if (hi & 0x0400u) {
        uint16_t v = 0;
        if (!q2t_read_u16(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_SKINNUM;
        delta->skinnum = v;
    } else if (hi & 0x0020u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_SKINNUM;
        delta->skinnum = v;
    }

    if ((hi & 0x00c0u) == 0x00c0u) {
        uint32_t v = 0;
        if (!q2t_read_u32(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_EFFECTS;
        delta->effects = Q2Test_TranslateEffects(v);
    } else if (hi & 0x0080u) {
        uint16_t v = 0;
        if (!q2t_read_u16(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_EFFECTS;
        delta->effects = Q2Test_TranslateEffects(v);
    } else if (hi & 0x0040u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_EFFECTS;
        delta->effects = Q2Test_TranslateEffects(v);
    }

    if ((hi & 0x0210u) == 0x0210u) {
        uint32_t v = 0;
        if (!q2t_read_u32(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_RENDERFX;
        delta->renderfx = (uint32_t)Q2Test_TranslateRenderfx((int)v);
    } else if (hi & 0x0200u) {
        uint16_t v = 0;
        if (!q2t_read_u16(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_RENDERFX;
        delta->renderfx = (uint32_t)Q2Test_TranslateRenderfx((int)v);
    } else if (hi & 0x0010u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_RENDERFX;
        delta->renderfx = (uint32_t)Q2Test_TranslateRenderfx((int)v);
    }

    for (int axis = 0; axis < 3; axis++) {
        if (low & (1u << axis)) {
            int16_t c = 0;
            if (!q2t_read_i16(msg, &c)) return false;
            delta->origin.read.value.delta_bits |= (uint8_t)(1u << axis);
            q2proto_var_coords_set_short_comp(&delta->origin.read.value.values, axis, c);
        }
    }

    for (int axis = 0; axis < 3; axis++) {
        if (hi & (1u << axis)) {
            int8_t a = 0;
            if (!q2t_read_i8(msg, &a)) return false;
            delta->angle.delta_bits |= (uint8_t)(1u << axis);
            q2proto_var_angles_set_char_comp(&delta->angle.values, axis, a);
        }
    }

    if (hi & 0x4000u) {
        int16_t oo[3];
        if (!q2t_read_i16(msg, &oo[0]) || !q2t_read_i16(msg, &oo[1]) || !q2t_read_i16(msg, &oo[2]))
            return false;
        delta->delta_bits |= Q2P_ESD_OLD_ORIGIN;
        q2proto_var_coords_set_short(&delta->old_origin, oo);
    }

    if (ext & 0x01u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_SOUND;
        delta->sound = v;
    }

    if (ext & 0x02u) {
        uint8_t v = 0;
        if (!q2t_read_u8(msg, &v)) return false;
        delta->delta_bits |= Q2P_ESD_EVENT;
        delta->event = v;
    }

    return true;
}

static bool q2t_read_playerinfo(sizebuf_t *msg, q2proto_svc_playerstate_t *ps)
{
    memset(ps, 0, sizeof(*ps));

    uint16_t flags = 0;
    if (!q2t_read_u16(msg, &flags))
        return false;

    int16_t org[3];
    if (!q2t_read_i16(msg, &org[0]) || !q2t_read_i16(msg, &org[1]) || !q2t_read_i16(msg, &org[2]))
        return false;
    ps->pm_origin.read.value.delta_bits = 0x07;
    ps->pm_origin.read.diff_bits = 0;
    q2proto_var_coords_set_short(&ps->pm_origin.read.value.values, org);

    int16_t ang[3];
    if (!q2t_read_i16(msg, &ang[0]) || !q2t_read_i16(msg, &ang[1]) || !q2t_read_i16(msg, &ang[2]))
        return false;
    ps->viewangles.delta_bits = 0x07;
    q2proto_var_angles_set_short(&ps->viewangles.values, ang);

    if (flags & 0x0010u) {
        int16_t da[3];
        if (!q2t_read_i16(msg, &da[0]) || !q2t_read_i16(msg, &da[1]) || !q2t_read_i16(msg, &da[2]))
            return false;
        ps->delta_bits |= Q2P_PSD_PM_DELTA_ANGLES;
        q2proto_var_angles_set_short(&ps->pm_delta_angles, da);
    }

    if (flags & 0x0004u) {
        uint16_t gi = 0;
        if (!q2t_read_u16(msg, &gi))
            return false;
        ps->delta_bits |= Q2P_PSD_GUNINDEX;
        ps->gunindex = gi;
    }

    if (flags & 0x0008u) {
        uint8_t gunframe = 0, recoil = 0;
        int8_t ga[3], go[3];
        if (!q2t_read_u8(msg, &gunframe) || !q2t_read_u8(msg, &recoil) ||
            !q2t_read_i8(msg, &ga[0]) || !q2t_read_i8(msg, &ga[1]) || !q2t_read_i8(msg, &ga[2]) ||
            !q2t_read_i8(msg, &go[0]) || !q2t_read_i8(msg, &go[1]) || !q2t_read_i8(msg, &go[2]))
            return false;
        (void)recoil;
        ps->delta_bits |= Q2P_PSD_GUNFRAME;
        ps->gunframe = gunframe;
        ps->gunangles.delta_bits = 0x07;
        q2proto_var_small_angles_set_char(&ps->gunangles.values, ga);
        ps->gunoffset.delta_bits = 0x07;
        q2proto_var_small_offsets_set_char(&ps->gunoffset.values, go);
    }

    if (flags & 0x0001u) {
        uint8_t blend[4];
        if (!q2t_read_u8(msg, &blend[0]) || !q2t_read_u8(msg, &blend[1]) ||
            !q2t_read_u8(msg, &blend[2]) || !q2t_read_u8(msg, &blend[3]))
            return false;
        ps->blend.delta_bits = 0x0f;
        q2proto_var_color_set_byte(&ps->blend.values, blend);
    }

    uint32_t statbits = 0;
    if (!q2t_read_u32(msg, &statbits))
        return false;
    ps->statbits = statbits;
    for (int i = 0; i < Q2TEST_MAX_STATS; i++) {
        if (statbits & (1u << i)) {
            if (!q2t_read_i16(msg, &ps->stats[i]))
                return false;
        }
    }

    ps->delta_bits |= Q2P_PSD_PM_TYPE | Q2P_PSD_PM_FLAGS | Q2P_PSD_FOV;
    ps->pm_type  = ((statbits & (1u << STAT_HEALTH)) && ps->stats[STAT_HEALTH] <= 0) ? G3PM_DEAD : G3PM_NORMAL;
    ps->pm_flags = G3PMF_NO_PREDICTION;
    ps->fov      = 90;
    return true;
}

q2proto_error_t Q2TestDemo_ReadMessage(q2test_demo_ctx_t *ctx, sizebuf_t *msg, q2proto_svc_message_t *out)
{
    if (!ctx || !msg || !out)
        return Q2P_ERR_BAD_DATA;

    memset(out, 0, sizeof(*out));

    if (ctx->in_packetentities) {
        uint16_t w0 = 0;
        if (!q2t_read_u16(msg, &w0))
            return Q2P_ERR_BAD_DATA;

        out->type = Q2P_SVC_FRAME_ENTITY_DELTA;
        if (w0 == 0) {
            ctx->in_packetentities = false;
            out->frame_entity_delta.newnum = 0;
            return Q2P_ERR_SUCCESS;
        }

        uint16_t entnum = (uint16_t)(w0 >> 6);
        if (entnum < 1 || entnum >= Q2TEST_MAX_EDICTS)
            return Q2P_ERR_BAD_DATA;

        out->frame_entity_delta.newnum = entnum;
        if (!q2t_read_entity_delta(msg, w0, &out->frame_entity_delta.entity_delta))
            return Q2P_ERR_BAD_DATA;
        return Q2P_ERR_SUCCESS;
    }

    if (msg->readcount >= msg->cursize)
        return Q2P_ERR_NO_MORE_INPUT;

    uint8_t cmd = 0;
    if (!q2t_read_u8(msg, &cmd))
        return Q2P_ERR_BAD_DATA;

    switch (cmd) {
    case Q2T_SVC_NOP:
        out->type = Q2P_SVC_NOP;
        return Q2P_ERR_SUCCESS;

    case Q2T_SVC_DISCONNECT:
        out->type = Q2P_SVC_DISCONNECT;
        return Q2P_ERR_SUCCESS;

    case Q2T_SVC_RECONNECT:
        out->type = Q2P_SVC_RECONNECT;
        return Q2P_ERR_SUCCESS;

    case Q2T_SVC_SOUND: {
        uint8_t flags = 0, soundnum = 0;
        if (!q2t_read_u8(msg, &flags) || !q2t_read_u8(msg, &soundnum))
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_SOUND;
        out->sound.flags = flags;
        out->sound.index = soundnum;
        if (flags & SND_VOLUME) {
            if (!q2t_read_u8(msg, &out->sound.volume)) return Q2P_ERR_BAD_DATA;
        }
        if (flags & SND_ATTENUATION) {
            if (!q2t_read_u8(msg, &out->sound.attenuation)) return Q2P_ERR_BAD_DATA;
        }
        if (flags & SND_OFFSET) {
            if (!q2t_read_u8(msg, &out->sound.timeofs)) return Q2P_ERR_BAD_DATA;
        }
        if (flags & SND_ENT) {
            uint16_t ec = 0;
            if (!q2t_read_u16(msg, &ec)) return Q2P_ERR_BAD_DATA;
            out->sound.entity  = (uint16_t)(ec >> 3);
            out->sound.channel = (uint8_t)(ec & 7u);
        }
        if (flags & SND_POS) {
            int16_t p[3];
            if (!q2t_read_i16(msg, &p[0]) || !q2t_read_i16(msg, &p[1]) || !q2t_read_i16(msg, &p[2]))
                return Q2P_ERR_BAD_DATA;
            q2proto_var_coords_set_short(&out->sound.pos, p);
        }
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_PRINT: {
        uint8_t level = 0;
        if (!q2t_read_u8(msg, &level) || !q2t_read_string(msg, &out->print.string))
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_PRINT;
        out->print.level = level;
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_STUFFTEXT:
        if (!q2t_read_string(msg, &out->stufftext.string))
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_STUFFTEXT;
        return Q2P_ERR_SUCCESS;

    case Q2T_SVC_SERVERDATA: {
        int32_t proto = 0, svcount = 0;
        uint8_t attract = 0;
        int16_t clientnum = 0;
        if (!q2t_read_i32(msg, &proto) || !q2t_read_i32(msg, &svcount) ||
            !q2t_read_u8(msg, &attract) || !q2t_read_string(msg, &out->serverdata.gamedir) ||
            !q2t_read_i16(msg, &clientnum) || !q2t_read_string(msg, &out->serverdata.levelname))
            return Q2P_ERR_BAD_DATA;
        if (proto != Q2TEST_PROTOCOL_VERSION)
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_SERVERDATA;
        out->serverdata.protocol    = proto;
        out->serverdata.servercount = svcount;
        out->serverdata.attractloop = attract != 0;
        out->serverdata.clientnum   = clientnum;
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_CONFIGSTRING: {
        uint16_t index = 0;
        if (!q2t_read_u16(msg, &index) || !q2t_read_string(msg, &out->configstring.value))
            return Q2P_ERR_BAD_DATA;
        if (index >= MAX_CONFIGSTRINGS_OLD)
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_CONFIGSTRING;
        out->configstring.index = index;
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_SPAWNBASELINE: {
        uint16_t w0 = 0;
        if (!q2t_read_u16(msg, &w0))
            return Q2P_ERR_BAD_DATA;
        uint16_t entnum = (uint16_t)(w0 >> 6);
        if (entnum < 1 || entnum >= Q2TEST_MAX_EDICTS)
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_SPAWNBASELINE;
        out->spawnbaseline.entnum = entnum;
        if (!q2t_read_entity_delta(msg, w0, &out->spawnbaseline.delta_state))
            return Q2P_ERR_BAD_DATA;
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_TEMP_ENTITY: {
        uint8_t q2t_te = 0;
        if (!q2t_read_u8(msg, &q2t_te))
            return Q2P_ERR_BAD_DATA;
        int retail_te = Q2Test_TranslateTempEntity(q2t_te);
        if (retail_te < 0)
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_TEMP_ENTITY;
        out->temp_entity.type = (uint8_t)retail_te;
        switch (q2t_te) {
        case Q2T_TE_GUNSHOT:
        case Q2T_TE_BLOOD:
        case Q2T_TE_BLASTER:
        case Q2T_TE_SHOTGUN:
        case Q2T_TE_SPARKS:
        case Q2T_TE_BULLET_SPARKS: {
            uint8_t dir = 0;
            if (!q2t_read_pos(msg, out->temp_entity.position1) || !q2t_read_u8(msg, &dir))
                return Q2P_ERR_BAD_DATA;
            if (dir >= NUMVERTEXNORMALS)
                return Q2P_ERR_BAD_DATA;
            VectorCopy(bytedirs[dir], out->temp_entity.direction);
            return Q2P_ERR_SUCCESS;
        }
        case Q2T_TE_SPLASH: {
            uint8_t count = 0, dir = 0, color = 0;
            if (!q2t_read_u8(msg, &count) || !q2t_read_pos(msg, out->temp_entity.position1) ||
                !q2t_read_u8(msg, &dir) || !q2t_read_u8(msg, &color))
                return Q2P_ERR_BAD_DATA;
            if (dir >= NUMVERTEXNORMALS)
                return Q2P_ERR_BAD_DATA;
            out->temp_entity.count = count;
            VectorCopy(bytedirs[dir], out->temp_entity.direction);
            out->temp_entity.color = color;
            return Q2P_ERR_SUCCESS;
        }
        case Q2T_TE_EXPLOSION1:
        case Q2T_TE_EXPLOSION2:
        case Q2T_TE_ROCKET_EXPLOSION:
            if (!q2t_read_pos(msg, out->temp_entity.position1))
                return Q2P_ERR_BAD_DATA;
            return Q2P_ERR_SUCCESS;
        default:
            return Q2P_ERR_BAD_DATA;
        }
    }

    case Q2T_SVC_CENTERPRINT:
        if (!q2t_read_string(msg, &out->centerprint.message))
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_CENTERPRINT;
        return Q2P_ERR_SUCCESS;

    case Q2T_SVC_MUZZLEFLASH:
    case Q2T_SVC_MUZZLEFLASH2: {
        int16_t ent = 0;
        uint8_t w = 0;
        if (!q2t_read_i16(msg, &ent) || !q2t_read_u8(msg, &w))
            return Q2P_ERR_BAD_DATA;
        if (ent < 0 || ent >= Q2TEST_MAX_EDICTS)
            return Q2P_ERR_BAD_DATA;
        out->type = (cmd == Q2T_SVC_MUZZLEFLASH) ? Q2P_SVC_MUZZLEFLASH : Q2P_SVC_MUZZLEFLASH2;
        out->muzzleflash.entity   = ent;
        out->muzzleflash.weapon   = (uint16_t)(w & 0x7fu);
        out->muzzleflash.silenced = (w & 0x80u) != 0;
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_FRAME: {
        int32_t sf = 0;
        uint8_t ab_len = 0;
        if (!q2t_read_i32(msg, &sf) || !q2t_read_u8(msg, &ab_len))
            return Q2P_ERR_BAD_DATA;
        if (sf < 0 || ab_len > sizeof(ctx->areabits_buf) || !q2t_avail(msg, ab_len))
            return Q2P_ERR_BAD_DATA;
        if (ab_len > 0) {
            memcpy(ctx->areabits_buf, msg->data + msg->readcount, ab_len);
            msg->readcount += ab_len;
        }

        uint8_t sub_cmd = 0;
        if (!q2t_read_u8(msg, &sub_cmd) || sub_cmd != Q2T_SVC_PLAYERINFO)
            return Q2P_ERR_BAD_DATA;

        out->type = Q2P_SVC_FRAME;
        out->frame.serverframe    = sf;
        out->frame.deltaframe     = -1; /* Q2Test protocol 25 sends non-delta frames */
        out->frame.suppress_count = 0;
        out->frame.areabits_len   = ab_len;
        out->frame.areabits       = ctx->areabits_buf;

        if (!q2t_read_playerinfo(msg, &out->frame.playerstate))
            return Q2P_ERR_BAD_DATA;

        if (!q2t_read_u8(msg, &sub_cmd) || sub_cmd != Q2T_SVC_PACKETENTITIES)
            return Q2P_ERR_BAD_DATA;

        ctx->in_packetentities = true;
        return Q2P_ERR_SUCCESS;
    }

    case Q2T_SVC_INVENTORY:
        out->type = Q2P_SVC_INVENTORY;
        for (int i = 0; i < Q2PROTO_INVENTORY_ITEMS; i++) {
            if (!q2t_read_i16(msg, &out->inventory.inventory[i]))
                return Q2P_ERR_BAD_DATA;
        }
        return Q2P_ERR_SUCCESS;

    case Q2T_SVC_LAYOUT:
        if (!q2t_read_string(msg, &out->layout.layout_str))
            return Q2P_ERR_BAD_DATA;
        out->type = Q2P_SVC_LAYOUT;
        return Q2P_ERR_SUCCESS;

    default:
        return Q2P_ERR_BAD_DATA;
    }
}
