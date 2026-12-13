/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Clean-room Heretic II Protocol 51 wire and .dm2 demo codec implementation.
 */

#include "common/heretic2_proto.h"
#include "common/intreadwrite.h"

#include <string.h>

static bool h2_sb_write_u8(sizebuf_t *sb, uint8_t v)
{
    byte *p = SZ_GetSpace(sb, 1);
    if (!p || sb->overflowed)
        return false;
    p[0] = v;
    return true;
}

static bool h2_sb_write_u16(sizebuf_t *sb, uint16_t v)
{
    byte *p = SZ_GetSpace(sb, 2);
    if (!p || sb->overflowed)
        return false;
    WL16(p, v);
    return true;
}

static bool h2_sb_write_u32(sizebuf_t *sb, uint32_t v)
{
    byte *p = SZ_GetSpace(sb, 4);
    if (!p || sb->overflowed)
        return false;
    WL32(p, v);
    return true;
}

static bool h2_sb_write_u64(sizebuf_t *sb, uint64_t v)
{
    byte *p = SZ_GetSpace(sb, 8);
    if (!p || sb->overflowed)
        return false;
    WL64(p, v);
    return true;
}

static bool h2_sb_write_f32(sizebuf_t *sb, float f)
{
    uint32_t u = 0;
    memcpy(&u, &f, sizeof(u));
    return h2_sb_write_u32(sb, u);
}

static bool h2_sb_write_vec3(sizebuf_t *sb, const vec3_t v)
{
    return h2_sb_write_f32(sb, v[0]) &&
           h2_sb_write_f32(sb, v[1]) &&
           h2_sb_write_f32(sb, v[2]);
}

static bool h2_sb_write_str(sizebuf_t *sb, const char *s)
{
    if (!s)
        s = "";
    size_t len = strlen(s) + 1;
    byte *p = SZ_GetSpace(sb, len);
    if (!p || sb->overflowed)
        return false;
    memcpy(p, s, len);
    return true;
}

static bool h2_sb_read_u8(sizebuf_t *sb, uint8_t *out)
{
    byte *p = SZ_ReadData(sb, 1);
    if (!p)
        return false;
    *out = p[0];
    return true;
}

static bool h2_sb_read_u16(sizebuf_t *sb, uint16_t *out)
{
    byte *p = SZ_ReadData(sb, 2);
    if (!p)
        return false;
    *out = RL16(p);
    return true;
}

static bool h2_sb_read_u32(sizebuf_t *sb, uint32_t *out)
{
    byte *p = SZ_ReadData(sb, 4);
    if (!p)
        return false;
    *out = RL32(p);
    return true;
}

static bool h2_sb_read_u64(sizebuf_t *sb, uint64_t *out)
{
    byte *p = SZ_ReadData(sb, 8);
    if (!p)
        return false;
    *out = RL64(p);
    return true;
}

static bool h2_sb_read_f32(sizebuf_t *sb, float *out)
{
    uint32_t u = 0;
    if (!h2_sb_read_u32(sb, &u))
        return false;
    memcpy(out, &u, sizeof(*out));
    return true;
}

static bool h2_sb_read_vec3(sizebuf_t *sb, vec3_t out)
{
    return h2_sb_read_f32(sb, &out[0]) &&
           h2_sb_read_f32(sb, &out[1]) &&
           h2_sb_read_f32(sb, &out[2]);
}

static bool h2_sb_read_str(sizebuf_t *sb, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return false;
    size_t pos = 0;
    for (;;) {
        uint8_t c = 0;
        if (!h2_sb_read_u8(sb, &c))
            return false;
        if (c == 0) {
            out[pos] = '\0';
            return true;
        }
        if (pos + 1 < out_size)
            out[pos++] = (char)c;
    }
}

bool H2_Proto_WriteServerData(sizebuf_t *sb, const h2_proto_serverdata_t *sd)
{
    if (!sb || !sd)
        return false;
    return h2_sb_write_u8(sb, H2_SVC_SERVERDATA) &&
           h2_sb_write_u32(sb, (uint32_t)sd->protocol) &&
           h2_sb_write_u32(sb, (uint32_t)sd->servercount) &&
           h2_sb_write_u8(sb, sd->attractloop) &&
           h2_sb_write_str(sb, sd->gamedir) &&
           h2_sb_write_u16(sb, (uint16_t)sd->playernum) &&
           h2_sb_write_str(sb, sd->levelname);
}

bool H2_Proto_ReadServerData(sizebuf_t *sb, h2_proto_serverdata_t *out)
{
    if (!sb || !out)
        return false;
    memset(out, 0, sizeof(*out));
    uint8_t op = 0;
    uint32_t proto = 0, scount = 0;
    uint16_t pnum = 0;
    if (!h2_sb_read_u8(sb, &op) || op != H2_SVC_SERVERDATA)
        return false;
    if (!h2_sb_read_u32(sb, &proto) || proto != H2_PROTOCOL_VERSION)
        return false;
    if (!h2_sb_read_u32(sb, &scount) ||
        !h2_sb_read_u8(sb, &out->attractloop) ||
        !h2_sb_read_str(sb, out->gamedir, sizeof(out->gamedir)) ||
        !h2_sb_read_u16(sb, &pnum) ||
        !h2_sb_read_str(sb, out->levelname, sizeof(out->levelname)))
        return false;
    out->protocol = (int32_t)proto;
    out->servercount = (int32_t)scount;
    out->playernum = (int16_t)pnum;
    return true;
}

bool H2_Proto_WriteConfigstring(sizebuf_t *sb, int index, const char *str)
{
    if (!sb || index < 0 || index >= H2_MAX_CONFIGSTRINGS)
        return false;
    return h2_sb_write_u8(sb, H2_SVC_CONFIGSTRING) &&
           h2_sb_write_u16(sb, (uint16_t)index) &&
           h2_sb_write_str(sb, str ? str : "");
}

bool H2_Proto_ReadConfigstring(sizebuf_t *sb, int *out_index, char *out_str, size_t out_size)
{
    if (!sb || !out_index || !out_str || out_size == 0)
        return false;
    uint8_t op = 0;
    uint16_t idx = 0;
    if (!h2_sb_read_u8(sb, &op) || op != H2_SVC_CONFIGSTRING)
        return false;
    if (!h2_sb_read_u16(sb, &idx) || idx >= H2_MAX_CONFIGSTRINGS)
        return false;
    if (!h2_sb_read_str(sb, out_str, out_size))
        return false;
    *out_index = (int)idx;
    return true;
}

bool H2_Proto_WriteEntityDelta(sizebuf_t *sb, const h2_entity_state_t *from,
                               const h2_entity_state_t *to, bool force, bool remove_ent)
{
    if (!sb || !to || to->number < 0 || to->number >= H2_MAX_EDICTS)
        return false;

    h2_entity_state_t null_ent;
    if (!from) {
        memset(&null_ent, 0, sizeof(null_ent));
        from = &null_ent;
    }

    if (remove_ent) {
        return h2_sb_write_u16(sb, (uint16_t)to->number) &&
               h2_sb_write_u32(sb, H2_U_REMOVE);
    }

    uint32_t bits = 0;
    if (to->origin[0] != from->origin[0]) bits |= H2_U_ORIGIN1;
    if (to->origin[1] != from->origin[1]) bits |= H2_U_ORIGIN2;
    if (to->origin[2] != from->origin[2]) bits |= H2_U_ORIGIN3;
    if (to->angles[0] != from->angles[0]) bits |= H2_U_ANGLE1;
    if (to->angles[1] != from->angles[1]) bits |= H2_U_ANGLE2;
    if (to->angles[2] != from->angles[2]) bits |= H2_U_ANGLE3;
    if (!VectorCompare(to->old_origin, from->old_origin)) bits |= H2_U_OLDORIGIN;
    if (to->modelindex != from->modelindex) bits |= H2_U_MODEL;
    if (to->frame != from->frame) bits |= H2_U_FRAME;
    if (to->skinnum != from->skinnum) bits |= H2_U_SKIN;
    if (to->scale != from->scale) bits |= H2_U_SCALE;
    if (to->effects != from->effects) bits |= H2_U_EFFECTS;
    if (to->renderfx != from->renderfx) bits |= H2_U_RENDERFX;
    if (to->solid != from->solid) bits |= H2_U_SOLID;
    if (to->sound != from->sound) bits |= H2_U_SOUND;
    if (to->event != 0) bits |= H2_U_EVENT;

    uint16_t node_mask = 0;
    for (int i = 0; i < H2_MAX_FM_MESH_NODES; i++) {
        if (memcmp(&to->fmnodeinfo[i], &from->fmnodeinfo[i], sizeof(h2_fmnodeinfo_t)) != 0)
            node_mask |= (uint16_t)(1u << i);
    }
    if (node_mask != 0)
        bits |= H2_U_FMNODES;

    if (to->skeletalType != from->skeletalType || to->swapFrame != from->swapFrame)
        bits |= H2_U_SKELETAL;

    if (!bits && !force)
        return true;

    if (!h2_sb_write_u16(sb, (uint16_t)to->number) || !h2_sb_write_u32(sb, bits))
        return false;

    if ((bits & H2_U_ORIGIN1) && !h2_sb_write_f32(sb, to->origin[0])) return false;
    if ((bits & H2_U_ORIGIN2) && !h2_sb_write_f32(sb, to->origin[1])) return false;
    if ((bits & H2_U_ORIGIN3) && !h2_sb_write_f32(sb, to->origin[2])) return false;
    if ((bits & H2_U_ANGLE1) && !h2_sb_write_f32(sb, to->angles[0])) return false;
    if ((bits & H2_U_ANGLE2) && !h2_sb_write_f32(sb, to->angles[1])) return false;
    if ((bits & H2_U_ANGLE3) && !h2_sb_write_f32(sb, to->angles[2])) return false;
    if ((bits & H2_U_OLDORIGIN) && !h2_sb_write_vec3(sb, to->old_origin)) return false;
    if ((bits & H2_U_MODEL) && !h2_sb_write_u8(sb, to->modelindex)) return false;
    if ((bits & H2_U_FRAME) && !h2_sb_write_u16(sb, (uint16_t)to->frame)) return false;
    if ((bits & H2_U_SKIN) && !h2_sb_write_u32(sb, (uint32_t)to->skinnum)) return false;
    if ((bits & H2_U_SCALE) && !h2_sb_write_f32(sb, to->scale)) return false;
    if ((bits & H2_U_EFFECTS) && !h2_sb_write_u32(sb, to->effects)) return false;
    if ((bits & H2_U_RENDERFX) && !h2_sb_write_u32(sb, (uint32_t)to->renderfx)) return false;
    if ((bits & H2_U_SOLID) && !h2_sb_write_u32(sb, (uint32_t)to->solid)) return false;
    if ((bits & H2_U_SOUND) && !h2_sb_write_u16(sb, (uint16_t)to->sound)) return false;
    if ((bits & H2_U_EVENT) && !h2_sb_write_u8(sb, (uint8_t)to->event)) return false;

    if (bits & H2_U_FMNODES) {
        if (!h2_sb_write_u16(sb, node_mask))
            return false;
        for (int i = 0; i < H2_MAX_FM_MESH_NODES; i++) {
            if (!(node_mask & (1u << i)))
                continue;
            if (!h2_sb_write_u32(sb, to->fmnodeinfo[i].flags) ||
                !h2_sb_write_u32(sb, to->fmnodeinfo[i].color) ||
                !h2_sb_write_u32(sb, (uint32_t)to->fmnodeinfo[i].skin) ||
                !h2_sb_write_u32(sb, (uint32_t)to->fmnodeinfo[i].frame))
                return false;
        }
    }

    if (bits & H2_U_SKELETAL) {
        if (!h2_sb_write_u32(sb, (uint32_t)to->skeletalType) ||
            !h2_sb_write_u32(sb, (uint32_t)to->swapFrame))
            return false;
    }

    return true;
}

bool H2_Proto_ReadEntityDelta(sizebuf_t *sb, const h2_entity_state_t *from,
                              h2_entity_state_t *to, bool *out_removed)
{
    if (!sb || !to)
        return false;
    if (out_removed)
        *out_removed = false;

    if (from)
        *to = *from;
    else
        memset(to, 0, sizeof(*to));
    to->event = 0;

    uint16_t number = 0;
    uint32_t bits = 0;
    if (!h2_sb_read_u16(sb, &number) || number >= H2_MAX_EDICTS)
        return false;
    if (!h2_sb_read_u32(sb, &bits))
        return false;

    to->number = (int16_t)number;
    if (bits & H2_U_REMOVE) {
        if (out_removed)
            *out_removed = true;
        return true;
    }

    if ((bits & H2_U_ORIGIN1) && !h2_sb_read_f32(sb, &to->origin[0])) return false;
    if ((bits & H2_U_ORIGIN2) && !h2_sb_read_f32(sb, &to->origin[1])) return false;
    if ((bits & H2_U_ORIGIN3) && !h2_sb_read_f32(sb, &to->origin[2])) return false;
    if ((bits & H2_U_ANGLE1) && !h2_sb_read_f32(sb, &to->angles[0])) return false;
    if ((bits & H2_U_ANGLE2) && !h2_sb_read_f32(sb, &to->angles[1])) return false;
    if ((bits & H2_U_ANGLE3) && !h2_sb_read_f32(sb, &to->angles[2])) return false;
    if ((bits & H2_U_OLDORIGIN) && !h2_sb_read_vec3(sb, to->old_origin)) return false;
    if ((bits & H2_U_MODEL) && !h2_sb_read_u8(sb, &to->modelindex)) return false;
    if (bits & H2_U_FRAME) {
        uint16_t fr = 0;
        if (!h2_sb_read_u16(sb, &fr)) return false;
        to->frame = (int16_t)fr;
    }
    if (bits & H2_U_SKIN) {
        uint32_t sk = 0;
        if (!h2_sb_read_u32(sb, &sk)) return false;
        to->skinnum = (int32_t)sk;
    }
    if ((bits & H2_U_SCALE) && !h2_sb_read_f32(sb, &to->scale)) return false;
    if ((bits & H2_U_EFFECTS) && !h2_sb_read_u32(sb, &to->effects)) return false;
    if (bits & H2_U_RENDERFX) {
        uint32_t rf = 0;
        if (!h2_sb_read_u32(sb, &rf)) return false;
        to->renderfx = (int32_t)rf;
    }
    if (bits & H2_U_SOLID) {
        uint32_t sol = 0;
        if (!h2_sb_read_u32(sb, &sol)) return false;
        to->solid = (int32_t)sol;
    }
    if (bits & H2_U_SOUND) {
        uint16_t snd = 0;
        if (!h2_sb_read_u16(sb, &snd)) return false;
        to->sound = (int32_t)snd;
    }
    if (bits & H2_U_EVENT) {
        uint8_t ev = 0;
        if (!h2_sb_read_u8(sb, &ev)) return false;
        to->event = (int32_t)ev;
    }

    if (bits & H2_U_FMNODES) {
        uint16_t node_mask = 0;
        if (!h2_sb_read_u16(sb, &node_mask))
            return false;
        for (int i = 0; i < H2_MAX_FM_MESH_NODES; i++) {
            if (!(node_mask & (1u << i)))
                continue;
            uint32_t sk = 0, fr = 0;
            if (!h2_sb_read_u32(sb, &to->fmnodeinfo[i].flags) ||
                !h2_sb_read_u32(sb, &to->fmnodeinfo[i].color) ||
                !h2_sb_read_u32(sb, &sk) ||
                !h2_sb_read_u32(sb, &fr))
                return false;
            to->fmnodeinfo[i].skin = (int32_t)sk;
            to->fmnodeinfo[i].frame = (int32_t)fr;
        }
    }

    if (bits & H2_U_SKELETAL) {
        uint32_t st = 0, sf = 0;
        if (!h2_sb_read_u32(sb, &st) || !h2_sb_read_u32(sb, &sf))
            return false;
        to->skeletalType = (int32_t)st;
        to->swapFrame = (int32_t)sf;
    }

    return true;
}

bool H2_Proto_WritePlayerStateDelta(sizebuf_t *sb, const h2_player_state_t *from,
                                    const h2_player_state_t *to)
{
    if (!sb || !to)
        return false;

    h2_player_state_t null_ps;
    if (!from) {
        memset(&null_ps, 0, sizeof(null_ps));
        from = &null_ps;
    }

    uint32_t bits = 0;
    if (to->pmove.pm_type != from->pmove.pm_type) bits |= H2_PS_PM_TYPE;
    if (memcmp(to->pmove.origin, from->pmove.origin, sizeof(to->pmove.origin)) != 0) bits |= H2_PS_PM_ORIGIN;
    if (memcmp(to->pmove.velocity, from->pmove.velocity, sizeof(to->pmove.velocity)) != 0) bits |= H2_PS_PM_VELOCITY;
    if (to->pmove.pm_flags != from->pmove.pm_flags) bits |= H2_PS_PM_FLAGS;
    if (to->pmove.pm_time != from->pmove.pm_time) bits |= H2_PS_PM_TIME;
    if (to->pmove.gravity != from->pmove.gravity) bits |= H2_PS_PM_GRAVITY;
    if (memcmp(to->pmove.delta_angles, from->pmove.delta_angles, sizeof(to->pmove.delta_angles)) != 0) bits |= H2_PS_PM_DELTA_ANGLES;
    if (!VectorCompare(to->viewangles, from->viewangles)) bits |= H2_PS_VIEWANGLES;
    if (!VectorCompare(to->offsetangles, from->offsetangles)) bits |= H2_PS_OFFSETANGLES;
    if (!VectorCompare(to->viewoffset, from->viewoffset)) bits |= H2_PS_VIEWOFFSET;
    if (to->fov != from->fov) bits |= H2_PS_FOV;
    if (memcmp(to->blend, from->blend, sizeof(to->blend)) != 0) bits |= H2_PS_BLEND;
    if (to->rdflags != from->rdflags) bits |= H2_PS_RDFLAGS;

    uint64_t statbits = 0;
    for (int i = 0; i < H2_MAX_STATS; i++) {
        if (to->stats[i] != from->stats[i])
            statbits |= (UINT64_C(1) << i);
    }
    if (statbits != 0)
        bits |= H2_PS_STATS;

    if (!h2_sb_write_u8(sb, H2_SVC_PLAYERINFO) || !h2_sb_write_u32(sb, bits))
        return false;

    if ((bits & H2_PS_PM_TYPE) && !h2_sb_write_u8(sb, (uint8_t)to->pmove.pm_type)) return false;
    if (bits & H2_PS_PM_ORIGIN) {
        for (int i = 0; i < 3; i++)
            if (!h2_sb_write_u16(sb, (uint16_t)to->pmove.origin[i])) return false;
    }
    if (bits & H2_PS_PM_VELOCITY) {
        for (int i = 0; i < 3; i++)
            if (!h2_sb_write_u16(sb, (uint16_t)to->pmove.velocity[i])) return false;
    }
    if ((bits & H2_PS_PM_FLAGS) && !h2_sb_write_u8(sb, to->pmove.pm_flags)) return false;
    if ((bits & H2_PS_PM_TIME) && !h2_sb_write_u8(sb, to->pmove.pm_time)) return false;
    if ((bits & H2_PS_PM_GRAVITY) && !h2_sb_write_u16(sb, (uint16_t)to->pmove.gravity)) return false;
    if (bits & H2_PS_PM_DELTA_ANGLES) {
        for (int i = 0; i < 3; i++)
            if (!h2_sb_write_u16(sb, (uint16_t)to->pmove.delta_angles[i])) return false;
    }
    if ((bits & H2_PS_VIEWANGLES) && !h2_sb_write_vec3(sb, to->viewangles)) return false;
    if ((bits & H2_PS_OFFSETANGLES) && !h2_sb_write_vec3(sb, to->offsetangles)) return false;
    if ((bits & H2_PS_VIEWOFFSET) && !h2_sb_write_vec3(sb, to->viewoffset)) return false;
    if ((bits & H2_PS_FOV) && !h2_sb_write_f32(sb, to->fov)) return false;
    if (bits & H2_PS_BLEND) {
        for (int i = 0; i < 4; i++)
            if (!h2_sb_write_f32(sb, to->blend[i])) return false;
    }
    if ((bits & H2_PS_RDFLAGS) && !h2_sb_write_u32(sb, (uint32_t)to->rdflags)) return false;
    if (bits & H2_PS_STATS) {
        if (!h2_sb_write_u64(sb, statbits))
            return false;
        for (int i = 0; i < H2_MAX_STATS; i++) {
            if (statbits & (UINT64_C(1) << i)) {
                if (!h2_sb_write_u16(sb, (uint16_t)to->stats[i]))
                    return false;
            }
        }
    }
    return true;
}

bool H2_Proto_ReadPlayerStateDelta(sizebuf_t *sb, const h2_player_state_t *from,
                                   h2_player_state_t *to)
{
    if (!sb || !to)
        return false;

    if (from)
        *to = *from;
    else
        memset(to, 0, sizeof(*to));

    uint8_t op = 0;
    uint32_t bits = 0;
    if (!h2_sb_read_u8(sb, &op) || op != H2_SVC_PLAYERINFO)
        return false;
    if (!h2_sb_read_u32(sb, &bits))
        return false;

    if (bits & H2_PS_PM_TYPE) {
        uint8_t t = 0;
        if (!h2_sb_read_u8(sb, &t)) return false;
        to->pmove.pm_type = (int32_t)t;
    }
    if (bits & H2_PS_PM_ORIGIN) {
        for (int i = 0; i < 3; i++) {
            uint16_t v = 0;
            if (!h2_sb_read_u16(sb, &v)) return false;
            to->pmove.origin[i] = (int16_t)v;
        }
    }
    if (bits & H2_PS_PM_VELOCITY) {
        for (int i = 0; i < 3; i++) {
            uint16_t v = 0;
            if (!h2_sb_read_u16(sb, &v)) return false;
            to->pmove.velocity[i] = (int16_t)v;
        }
    }
    if ((bits & H2_PS_PM_FLAGS) && !h2_sb_read_u8(sb, &to->pmove.pm_flags)) return false;
    if ((bits & H2_PS_PM_TIME) && !h2_sb_read_u8(sb, &to->pmove.pm_time)) return false;
    if (bits & H2_PS_PM_GRAVITY) {
        uint16_t g = 0;
        if (!h2_sb_read_u16(sb, &g)) return false;
        to->pmove.gravity = (int16_t)g;
    }
    if (bits & H2_PS_PM_DELTA_ANGLES) {
        for (int i = 0; i < 3; i++) {
            uint16_t v = 0;
            if (!h2_sb_read_u16(sb, &v)) return false;
            to->pmove.delta_angles[i] = (int16_t)v;
        }
    }
    if ((bits & H2_PS_VIEWANGLES) && !h2_sb_read_vec3(sb, to->viewangles)) return false;
    if ((bits & H2_PS_OFFSETANGLES) && !h2_sb_read_vec3(sb, to->offsetangles)) return false;
    if ((bits & H2_PS_VIEWOFFSET) && !h2_sb_read_vec3(sb, to->viewoffset)) return false;
    if ((bits & H2_PS_FOV) && !h2_sb_read_f32(sb, &to->fov)) return false;
    if (bits & H2_PS_BLEND) {
        for (int i = 0; i < 4; i++)
            if (!h2_sb_read_f32(sb, &to->blend[i])) return false;
    }
    if (bits & H2_PS_RDFLAGS) {
        uint32_t rd = 0;
        if (!h2_sb_read_u32(sb, &rd)) return false;
        to->rdflags = (int32_t)rd;
    }
    if (bits & H2_PS_STATS) {
        uint64_t statbits = 0;
        if (!h2_sb_read_u64(sb, &statbits))
            return false;
        for (int i = 0; i < H2_MAX_STATS; i++) {
            if (statbits & (UINT64_C(1) << i)) {
                uint16_t s = 0;
                if (!h2_sb_read_u16(sb, &s))
                    return false;
                to->stats[i] = (int16_t)s;
            }
        }
    }
    return true;
}

bool H2_Proto_WriteEffect(sizebuf_t *sb, const h2_proto_effect_t *fx)
{
    if (!sb || !fx)
        return false;
    return h2_sb_write_u8(sb, fx->op) &&
           h2_sb_write_u16(sb, (uint16_t)fx->ent_num) &&
           h2_sb_write_u8(sb, fx->fx_type) &&
           h2_sb_write_u8(sb, fx->fx_flags) &&
           h2_sb_write_vec3(sb, fx->origin) &&
           h2_sb_write_u8(sb, fx->param_b) &&
           h2_sb_write_u16(sb, (uint16_t)fx->param_s) &&
           h2_sb_write_vec3(sb, fx->param_v);
}

bool H2_Proto_ReadEffect(sizebuf_t *sb, h2_proto_effect_t *out)
{
    if (!sb || !out)
        return false;
    memset(out, 0, sizeof(*out));
    uint16_t ent = 0, ps = 0;
    if (!h2_sb_read_u8(sb, &out->op))
        return false;
    if (out->op != H2_SVC_CREATE_EFFECT && out->op != H2_SVC_REMOVE_EFFECTS &&
        out->op != H2_SVC_PERSISTANT_EFFECT && out->op != H2_SVC_REMOVE_PERSISTANT)
        return false;
    if (!h2_sb_read_u16(sb, &ent) ||
        !h2_sb_read_u8(sb, &out->fx_type) ||
        !h2_sb_read_u8(sb, &out->fx_flags) ||
        !h2_sb_read_vec3(sb, out->origin) ||
        !h2_sb_read_u8(sb, &out->param_b) ||
        !h2_sb_read_u16(sb, &ps) ||
        !h2_sb_read_vec3(sb, out->param_v))
        return false;
    out->ent_num = (int16_t)ent;
    out->param_s = (int16_t)ps;
    return true;
}

bool H2_Proto_WriteUsercmdDelta(sizebuf_t *sb, const h2_usercmd_t *from,
                                const h2_usercmd_t *to)
{
    if (!sb || !to)
        return false;

    h2_usercmd_t null_cmd;
    if (!from) {
        memset(&null_cmd, 0, sizeof(null_cmd));
        from = &null_cmd;
    }

    uint16_t bits = 0;
    if (to->angles[0] != from->angles[0]) bits |= H2_CM_ANGLE1;
    if (to->angles[1] != from->angles[1]) bits |= H2_CM_ANGLE2;
    if (to->angles[2] != from->angles[2]) bits |= H2_CM_ANGLE3;
    if (to->aimangles[0] != from->aimangles[0]) bits |= H2_CM_AIM1;
    if (to->aimangles[1] != from->aimangles[1]) bits |= H2_CM_AIM2;
    if (to->aimangles[2] != from->aimangles[2]) bits |= H2_CM_AIM3;
    if (to->forwardmove != from->forwardmove) bits |= H2_CM_FORWARD;
    if (to->sidemove != from->sidemove) bits |= H2_CM_SIDE;
    if (to->upmove != from->upmove) bits |= H2_CM_UP;
    if (to->buttons != from->buttons) bits |= H2_CM_BUTTONS;
    if (to->lightlevel != from->lightlevel) bits |= H2_CM_LIGHTLEVEL;

    if (!h2_sb_write_u16(sb, bits) || !h2_sb_write_u8(sb, to->msec))
        return false;
    if ((bits & H2_CM_ANGLE1) && !h2_sb_write_u16(sb, (uint16_t)to->angles[0])) return false;
    if ((bits & H2_CM_ANGLE2) && !h2_sb_write_u16(sb, (uint16_t)to->angles[1])) return false;
    if ((bits & H2_CM_ANGLE3) && !h2_sb_write_u16(sb, (uint16_t)to->angles[2])) return false;
    if ((bits & H2_CM_AIM1) && !h2_sb_write_u16(sb, (uint16_t)to->aimangles[0])) return false;
    if ((bits & H2_CM_AIM2) && !h2_sb_write_u16(sb, (uint16_t)to->aimangles[1])) return false;
    if ((bits & H2_CM_AIM3) && !h2_sb_write_u16(sb, (uint16_t)to->aimangles[2])) return false;
    if ((bits & H2_CM_FORWARD) && !h2_sb_write_u16(sb, (uint16_t)to->forwardmove)) return false;
    if ((bits & H2_CM_SIDE) && !h2_sb_write_u16(sb, (uint16_t)to->sidemove)) return false;
    if ((bits & H2_CM_UP) && !h2_sb_write_u16(sb, (uint16_t)to->upmove)) return false;
    if ((bits & H2_CM_BUTTONS) && !h2_sb_write_u16(sb, to->buttons)) return false;
    if ((bits & H2_CM_LIGHTLEVEL) && !h2_sb_write_u8(sb, to->lightlevel)) return false;
    return true;
}

bool H2_Proto_ReadUsercmdDelta(sizebuf_t *sb, const h2_usercmd_t *from,
                               h2_usercmd_t *to)
{
    if (!sb || !to)
        return false;
    if (from)
        *to = *from;
    else
        memset(to, 0, sizeof(*to));

    uint16_t bits = 0;
    if (!h2_sb_read_u16(sb, &bits) || !h2_sb_read_u8(sb, &to->msec))
        return false;

    uint16_t v = 0;
    if (bits & H2_CM_ANGLE1)  { if (!h2_sb_read_u16(sb, &v)) return false; to->angles[0] = (int16_t)v; }
    if (bits & H2_CM_ANGLE2)  { if (!h2_sb_read_u16(sb, &v)) return false; to->angles[1] = (int16_t)v; }
    if (bits & H2_CM_ANGLE3)  { if (!h2_sb_read_u16(sb, &v)) return false; to->angles[2] = (int16_t)v; }
    if (bits & H2_CM_AIM1)    { if (!h2_sb_read_u16(sb, &v)) return false; to->aimangles[0] = (int16_t)v; }
    if (bits & H2_CM_AIM2)    { if (!h2_sb_read_u16(sb, &v)) return false; to->aimangles[1] = (int16_t)v; }
    if (bits & H2_CM_AIM3)    { if (!h2_sb_read_u16(sb, &v)) return false; to->aimangles[2] = (int16_t)v; }
    if (bits & H2_CM_FORWARD) { if (!h2_sb_read_u16(sb, &v)) return false; to->forwardmove = (int16_t)v; }
    if (bits & H2_CM_SIDE)    { if (!h2_sb_read_u16(sb, &v)) return false; to->sidemove = (int16_t)v; }
    if (bits & H2_CM_UP)      { if (!h2_sb_read_u16(sb, &v)) return false; to->upmove = (int16_t)v; }
    if (bits & H2_CM_BUTTONS) { if (!h2_sb_read_u16(sb, &to->buttons)) return false; }
    if (bits & H2_CM_LIGHTLEVEL) { if (!h2_sb_read_u8(sb, &to->lightlevel)) return false; }
    return true;
}

bool H2_Proto_WriteDemoBlock(sizebuf_t *dst, const void *payload, uint32_t payload_len)
{
    if (!dst || (!payload && payload_len > 0) || payload_len > H2_PROTO_MAX_DEMO_BLOCK)
        return false;
    if (!h2_sb_write_u32(dst, payload_len))
        return false;
    if (payload_len > 0) {
        byte *p = SZ_GetSpace(dst, payload_len);
        if (!p || dst->overflowed)
            return false;
        memcpy(p, payload, payload_len);
    }
    return true;
}

bool H2_Proto_ReadDemoBlock(sizebuf_t *src, void *out_payload, uint32_t max_len,
                            uint32_t *out_len)
{
    if (!src || !out_len)
        return false;
    *out_len = 0;

    uint32_t len = 0;
    if (!h2_sb_read_u32(src, &len))
        return false;
    if (len == 0xFFFFFFFFu) {
        /* EOF sentinel */
        return false;
    }
    if (len > H2_PROTO_MAX_DEMO_BLOCK || len > max_len)
        return false;
    if (len > 0) {
        byte *p = SZ_ReadData(src, len);
        if (!p)
            return false;
        if (out_payload)
            memcpy(out_payload, p, len);
    }
    *out_len = len;
    return true;
}
