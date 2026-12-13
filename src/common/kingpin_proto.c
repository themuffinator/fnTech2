/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime Protocol 31/32 wire & .dm2 demo codec.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "shared/shared.h"
#include "common/kingpin_proto.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/sizebuf.h"

#include <math.h>
#include <string.h>

static void kp_sz_write_byte(sizebuf_t *sb, int c)
{
    byte *buf = (byte *)SZ_GetSpace(sb, 1);
    buf[0] = (byte)(c & 0xFF);
}

static void kp_sz_write_char(sizebuf_t *sb, int c)
{
    kp_sz_write_byte(sb, c);
}

static void kp_sz_write_short(sizebuf_t *sb, int c)
{
    byte *buf = (byte *)SZ_GetSpace(sb, 2);
    WL16(buf, (uint16_t)(c & 0xFFFF));
}

static void kp_sz_write_long(sizebuf_t *sb, int32_t c)
{
    byte *buf = (byte *)SZ_GetSpace(sb, 4);
    WL32(buf, (uint32_t)c);
}

static void kp_sz_write_coord(sizebuf_t *sb, float f)
{
    kp_sz_write_short(sb, COORD2SHORT(f));
}

static inline int kp_angle2byte(float f)
{
    return (int)(f * (256.0f / 360.0f)) & 255;
}

static void kp_sz_write_angle(sizebuf_t *sb, float f)
{
    kp_sz_write_byte(sb, kp_angle2byte(f));
}

static void kp_sz_write_angle16(sizebuf_t *sb, float f)
{
    kp_sz_write_short(sb, ANGLE2SHORT(f));
}

static void kp_sz_write_string_len(sizebuf_t *sb, const char *s, size_t len)
{
    if (!s || len == 0) {
        kp_sz_write_byte(sb, 0);
        return;
    }
    byte *buf = (byte *)SZ_GetSpace(sb, len + 1);
    memcpy(buf, s, len);
    buf[len] = 0;
}

static void kp_sz_write_string(sizebuf_t *sb, const char *s)
{
    if (!s) {
        kp_sz_write_byte(sb, 0);
        return;
    }
    kp_sz_write_string_len(sb, s, strlen(s));
}

static const byte *kp_sz_read_bytes(sizebuf_t *sb, size_t len)
{
    if (!sb || !sb->data || len > sb->cursize || sb->readcount > sb->cursize - len) {
        return NULL;
    }
    const byte *p = sb->data + sb->readcount;
    sb->readcount += len;
    return p;
}

static bool kp_sz_read_u8(sizebuf_t *sb, uint8_t *out)
{
    const byte *p = kp_sz_read_bytes(sb, 1);
    if (!p) {
        return false;
    }
    *out = p[0];
    return true;
}

static bool kp_sz_read_i8(sizebuf_t *sb, int8_t *out)
{
    uint8_t v = 0;
    if (!kp_sz_read_u8(sb, &v)) {
        return false;
    }
    *out = (int8_t)v;
    return true;
}

static bool kp_sz_read_i16(sizebuf_t *sb, int16_t *out)
{
    const byte *p = kp_sz_read_bytes(sb, 2);
    if (!p) {
        return false;
    }
    *out = (int16_t)RL16(p);
    return true;
}

static bool kp_sz_read_u16(sizebuf_t *sb, uint16_t *out)
{
    const byte *p = kp_sz_read_bytes(sb, 2);
    if (!p) {
        return false;
    }
    *out = RL16(p);
    return true;
}

static bool kp_sz_read_i32(sizebuf_t *sb, int32_t *out)
{
    const byte *p = kp_sz_read_bytes(sb, 4);
    if (!p) {
        return false;
    }
    *out = (int32_t)RL32(p);
    return true;
}

static bool kp_sz_read_coord(sizebuf_t *sb, float *out)
{
    int16_t s = 0;
    if (!kp_sz_read_i16(sb, &s)) {
        return false;
    }
    *out = SHORT2COORD(s);
    return true;
}

static bool kp_sz_read_angle(sizebuf_t *sb, float *out)
{
    uint8_t b = 0;
    if (!kp_sz_read_u8(sb, &b)) {
        return false;
    }
    *out = (float)b * (360.0f / 256.0f);
    return true;
}

static bool kp_sz_read_angle16(sizebuf_t *sb, float *out)
{
    int16_t s = 0;
    if (!kp_sz_read_i16(sb, &s)) {
        return false;
    }
    *out = SHORT2ANGLE(s);
    return true;
}

void KP_EntityFromABI(kp_net_entity_t *out, const kp_entity_state_t *in)
{
    memset(out, 0, sizeof(*out));
    if (!in) {
        return;
    }
    out->number = in->number;
    VectorCopy(in->origin, out->origin);
    VectorCopy(in->angles, out->angles);
    VectorCopy(in->old_origin, out->old_origin);
    out->modelindex = in->modelindex;
    out->frame = in->frame;
    out->skinnum = in->skinnum;
    out->effects = (uint32_t)in->effects;
    out->renderfx = in->renderfx;
    out->renderfx2 = in->renderfx2;
    out->solid = (uint16_t)(in->solid & 0xFFFF);
    out->sound = (uint16_t)(in->sound & 0xFFFF);
    out->event = (uint8_t)(in->event & 0xFF);
    out->num_parts = (uint8_t)Q_clip(in->num_parts, 0, KP_MAX_MODEL_PARTS);
    for (int i = 0; i < KP_MAX_MODEL_PARTS; i++) {
        out->model_parts[i].modelindex = (uint8_t)(in->model_parts[i].modelindex & 0xFF);
        out->model_parts[i].invisible_objects = in->model_parts[i].invisible_objects;
        memcpy(out->model_parts[i].skinnum, in->model_parts[i].skinnum, KP_MAX_MODELPART_OBJECTS);
    }
    int nl = Q_clip(in->model_lighting.num_dir_lights, 0, KP_MAX_MODEL_DIR_LIGHTS);
    out->model_lighting.num_dir_lights = (uint8_t)nl;
    for (int i = 0; i < nl; i++) {
        int idx = in->model_lighting.light_indexes[i];
        out->model_lighting.light_indexes[i] = (uint16_t)Q_clip(idx, 0, 1022);
    }
    out->scale = in->scale;
}

void KP_EntityFromDemoABI(kp_net_entity_t *out, const kp_entity_state_demo_t *in)
{
    memset(out, 0, sizeof(*out));
    if (!in) {
        return;
    }
    out->number = in->number;
    VectorCopy(in->origin, out->origin);
    VectorCopy(in->angles, out->angles);
    VectorCopy(in->old_origin, out->old_origin);
    out->modelindex = in->modelindex;
    out->frame = in->frame;
    out->skinnum = in->skinnum;
    out->effects = (uint32_t)in->effects;
    out->renderfx = in->renderfx;
    out->renderfx2 = in->renderfx2;
    out->solid = (uint16_t)(in->solid & 0xFFFF);
    out->sound = (uint16_t)(in->sound & 0xFFFF);
    out->event = (uint8_t)(in->event & 0xFF);
    out->num_parts = (uint8_t)Q_clip(in->num_parts, 0, KP_MAX_MODEL_PARTS);
    for (int i = 0; i < KP_MAX_MODEL_PARTS; i++) {
        out->model_parts[i].modelindex = (uint8_t)(in->model_parts[i].modelindex & 0xFF);
        out->model_parts[i].invisible_objects = in->model_parts[i].invisible_objects;
        memcpy(out->model_parts[i].skinnum, in->model_parts[i].skinnum, KP_MAX_MODELPART_OBJECTS);
    }
    int nl = Q_clip(in->model_lighting.num_dir_lights, 0, KP_MAX_MODEL_DIR_LIGHTS);
    out->model_lighting.num_dir_lights = (uint8_t)nl;
    for (int i = 0; i < nl; i++) {
        int idx = in->model_lighting.light_indexes[i];
        out->model_lighting.light_indexes[i] = (uint16_t)Q_clip(idx, 0, 1022);
    }
    out->scale = in->scale;
}

void KP_PlayerStateFromABI(kp_net_player_state_t *out, const kp_player_state_t *in)
{
    memset(out, 0, sizeof(*out));
    if (!in) {
        return;
    }
    out->pm_type = in->pmove.pm_type;
    for (int i = 0; i < 3; i++) {
        out->origin[i] = in->pmove.origin[i];
        out->velocity[i] = in->pmove.velocity[i];
        out->delta_angles[i] = in->pmove.delta_angles[i];
    }
    out->pm_flags = in->pmove.pm_flags;
    out->pm_time = in->pmove.pm_time;
    out->gravity = in->pmove.gravity;
    out->runscale = in->pmove.runscale;

    VectorCopy(in->viewangles, out->viewangles);
    VectorCopy(in->viewoffset, out->viewoffset);
    VectorCopy(in->kick_angles, out->kick_angles);
    VectorCopy(in->gunangles, out->gunangles);
    VectorCopy(in->gunoffset, out->gunoffset);
    out->gunindex = (uint8_t)(in->gunindex & 0xFF);
    out->gunframe = (uint8_t)(in->gunframe & 0xFF);

    Vector4Copy(in->blend, out->blend);
    out->fov = in->fov;
    out->rdflags = in->rdflags;
    memcpy(out->stats, in->stats, sizeof(out->stats));
    for (int i = 0; i < KP_MAX_MODEL_PARTS; i++) {
        out->model_parts[i].modelindex = (uint8_t)(in->model_parts[i].modelindex & 0xFF);
        out->model_parts[i].invisible_objects = in->model_parts[i].invisible_objects;
        memcpy(out->model_parts[i].skinnum, in->model_parts[i].skinnum, KP_MAX_MODELPART_OBJECTS);
    }
}

static void kp_write_model_parts_delta(sizebuf_t *msg,
                                       const kp_net_model_part_t from[KP_MAX_MODEL_PARTS],
                                       const kp_net_model_part_t to[KP_MAX_MODEL_PARTS])
{
    uint8_t part_mask = 0;
    for (int a = 0; a < KP_MAX_MODEL_PARTS; a++) {
        if (memcmp(&to[a], &from[a], sizeof(to[a])) != 0) {
            part_mask |= (uint8_t)(1u << a);
        }
    }
    kp_sz_write_byte(msg, part_mask);

    for (int a = 0; a < KP_MAX_MODEL_PARTS; a++) {
        if (!(part_mask & (1u << a))) {
            continue;
        }
        uint8_t field_mask = 0;
        if (to[a].modelindex != from[a].modelindex) {
            field_mask |= 1u;
        }
        if (to[a].invisible_objects != from[a].invisible_objects) {
            field_mask |= 2u;
        }
        if (memcmp(to[a].skinnum, from[a].skinnum, KP_MAX_MODELPART_OBJECTS) != 0) {
            field_mask |= 4u;
        }
        kp_sz_write_byte(msg, field_mask);
        if (field_mask & 1u) {
            kp_sz_write_byte(msg, to[a].modelindex);
        }
        if (field_mask & 2u) {
            kp_sz_write_byte(msg, to[a].invisible_objects);
        }
        if (field_mask & 4u) {
            uint8_t skin_mask = 0;
            for (int s = 0; s < KP_MAX_MODELPART_OBJECTS; s++) {
                if (to[a].skinnum[s] != from[a].skinnum[s]) {
                    skin_mask |= (uint8_t)(1u << s);
                }
            }
            kp_sz_write_byte(msg, skin_mask);
            for (int s = 0; s < KP_MAX_MODELPART_OBJECTS; s++) {
                if (skin_mask & (1u << s)) {
                    kp_sz_write_byte(msg, to[a].skinnum[s]);
                }
            }
        }
    }
}

static bool kp_read_model_parts_delta(sizebuf_t *msg,
                                      kp_net_model_part_t dst[KP_MAX_MODEL_PARTS])
{
    uint8_t part_mask = 0;
    if (!kp_sz_read_u8(msg, &part_mask)) {
        return false;
    }

    for (int a = 0; a < KP_MAX_MODEL_PARTS; a++) {
        if (!(part_mask & (1u << a))) {
            continue;
        }
        uint8_t field_mask = 0;
        if (!kp_sz_read_u8(msg, &field_mask)) {
            return false;
        }
        if (field_mask & 1u) {
            if (!kp_sz_read_u8(msg, &dst[a].modelindex)) {
                return false;
            }
        }
        if (field_mask & 2u) {
            if (!kp_sz_read_u8(msg, &dst[a].invisible_objects)) {
                return false;
            }
        }
        if (field_mask & 4u) {
            uint8_t skin_mask = 0;
            if (!kp_sz_read_u8(msg, &skin_mask)) {
                return false;
            }
            for (int s = 0; s < KP_MAX_MODELPART_OBJECTS; s++) {
                if (skin_mask & (1u << s)) {
                    if (!kp_sz_read_u8(msg, &dst[a].skinnum[s])) {
                        return false;
                    }
                }
            }
        }
    }
    return true;
}

void KP_WriteDeltaEntity(sizebuf_t *msg,
                         const kp_net_entity_t *from,
                         const kp_net_entity_t *to,
                         bool force, bool newentity)
{
    static const kp_net_entity_t zero_ent;
    if (!from) {
        from = &zero_ent;
    }
    if (!to || to->number <= 0 || to->number >= KP_MAX_EDICTS) {
        return;
    }

    uint32_t bits = 0;
    if (to->number >= 256) {
        bits |= KP_U_NUMBER16;
    }

    if (COORD2SHORT(to->origin[0]) != COORD2SHORT(from->origin[0])) {
        bits |= KP_U_ORIGIN1;
    }
    if (COORD2SHORT(to->origin[1]) != COORD2SHORT(from->origin[1])) {
        bits |= KP_U_ORIGIN2;
    }
    if (COORD2SHORT(to->origin[2]) != COORD2SHORT(from->origin[2])) {
        bits |= KP_U_ORIGIN3;
    }

    if (kp_angle2byte(to->angles[0]) != kp_angle2byte(from->angles[0])) {
        bits |= KP_U_ANGLE1;
    }
    if (kp_angle2byte(to->angles[1]) != kp_angle2byte(from->angles[1])) {
        bits |= KP_U_ANGLE2;
    }
    if (kp_angle2byte(to->angles[2]) != kp_angle2byte(from->angles[2])) {
        bits |= KP_U_ANGLE3;
    }

    if (to->skinnum != from->skinnum) {
        if ((uint32_t)to->skinnum < 256u) {
            bits |= KP_U_SKIN8;
        } else if ((uint32_t)to->skinnum < 0x10000u) {
            bits |= KP_U_SKIN16;
        } else {
            bits |= (KP_U_SKIN8 | KP_U_SKIN16);
        }
    }

    if (to->frame != from->frame) {
        if ((uint32_t)to->frame < 256u) {
            bits |= KP_U_FRAME8;
        } else {
            bits |= KP_U_FRAME16;
        }
    }

    if (to->effects != from->effects) {
        if (to->effects < 256u) {
            bits |= KP_U_EFFECTS8;
        } else if (to->effects < 0x8000u) {
            bits |= KP_U_EFFECTS16;
        } else {
            bits |= (KP_U_EFFECTS8 | KP_U_EFFECTS16);
        }
    }

    if (to->renderfx != from->renderfx || to->renderfx2 != from->renderfx2) {
        uint32_t v = ((uint32_t)to->renderfx2 > (uint32_t)to->renderfx)
                         ? (uint32_t)to->renderfx2
                         : (uint32_t)to->renderfx;
        if (v < 256u) {
            bits |= KP_U_RENDERFX8;
        } else if (v < 0x8000u) {
            bits |= KP_U_RENDERFX16;
        } else {
            bits |= (KP_U_RENDERFX8 | KP_U_RENDERFX16);
        }
    }

    if (to->solid != from->solid) {
        bits |= KP_U_SOLID;
    }
    if (to->event) {
        bits |= KP_U_EVENT;
    }
    if (to->modelindex != from->modelindex) {
        bits |= KP_U_MODEL;
    }

    if (to->modelindex != 255) {
        if (to->num_parts != from->num_parts) {
            bits |= KP_U_NUMPARTS;
        }
        if (memcmp(to->model_parts, from->model_parts, sizeof(to->model_parts)) != 0) {
            bits |= KP_U_MODELPARTS;
        }
    } else {
        if (to->model_parts[3].modelindex != from->model_parts[3].modelindex) {
            bits |= KP_U_PART3MODEL;
        }
    }

    if (to->sound != from->sound) {
        if (to->sound > 255u) {
            bits |= KP_U_SOUND16;
        } else {
            bits |= KP_U_SOUND;
        }
    }

    if ((to->renderfx & RF_BEAM) || (newentity && !VectorCompare(to->old_origin, to->origin))) {
        bits |= KP_U_OLDORIGIN;
    }

    if (memcmp(&from->model_lighting, &to->model_lighting, sizeof(from->model_lighting)) != 0) {
        bits |= KP_U_MODELLIGHT;
    }

    uint8_t to_scale_b = (uint8_t)Q_clip((int)((to->scale + 1.0f) * 127.0f + 0.5f), 0, 255);
    uint8_t from_scale_b = (uint8_t)Q_clip((int)((from->scale + 1.0f) * 127.0f + 0.5f), 0, 255);
    if (to_scale_b != from_scale_b) {
        bits |= KP_U_SCALE;
    }

    if (!bits && !force) {
        return;
    }

    if (bits & 0xFF000000u) {
        bits |= KP_U_MOREBITS3 | KP_U_MOREBITS2 | KP_U_MOREBITS1;
    } else if (bits & 0x00FF0000u) {
        bits |= KP_U_MOREBITS2 | KP_U_MOREBITS1;
    } else if (bits & 0x0000FF00u) {
        bits |= KP_U_MOREBITS1;
    }

    kp_sz_write_byte(msg, (int)(bits & 0xFFu));
    if (bits & 0xFF000000u) {
        kp_sz_write_byte(msg, (int)((bits >> 8) & 0xFFu));
        kp_sz_write_byte(msg, (int)((bits >> 16) & 0xFFu));
        kp_sz_write_byte(msg, (int)((bits >> 24) & 0xFFu));
    } else if (bits & 0x00FF0000u) {
        kp_sz_write_byte(msg, (int)((bits >> 8) & 0xFFu));
        kp_sz_write_byte(msg, (int)((bits >> 16) & 0xFFu));
    } else if (bits & 0x0000FF00u) {
        kp_sz_write_byte(msg, (int)((bits >> 8) & 0xFFu));
    }

    if (bits & KP_U_NUMBER16) {
        kp_sz_write_short(msg, to->number);
    } else {
        kp_sz_write_byte(msg, to->number);
    }

    if (bits & KP_U_MODEL) {
        kp_sz_write_byte(msg, to->modelindex);
    }
    if (bits & KP_U_NUMPARTS) {
        kp_sz_write_byte(msg, to->num_parts);
    }
    if (bits & KP_U_MODELPARTS) {
        kp_write_model_parts_delta(msg, from->model_parts, to->model_parts);
    }
    if (bits & KP_U_PART3MODEL) {
        kp_sz_write_byte(msg, to->model_parts[3].modelindex);
    }

    if (bits & KP_U_FRAME8) {
        kp_sz_write_byte(msg, to->frame);
    }
    if (bits & KP_U_FRAME16) {
        kp_sz_write_short(msg, to->frame);
    }

    if ((bits & (KP_U_SKIN8 | KP_U_SKIN16)) == (KP_U_SKIN8 | KP_U_SKIN16)) {
        kp_sz_write_long(msg, to->skinnum);
    } else if (bits & KP_U_SKIN8) {
        kp_sz_write_byte(msg, to->skinnum);
    } else if (bits & KP_U_SKIN16) {
        kp_sz_write_short(msg, to->skinnum);
    }

    if ((bits & (KP_U_EFFECTS8 | KP_U_EFFECTS16)) == (KP_U_EFFECTS8 | KP_U_EFFECTS16)) {
        kp_sz_write_long(msg, (int32_t)to->effects);
    } else if (bits & KP_U_EFFECTS8) {
        kp_sz_write_byte(msg, (int)to->effects);
    } else if (bits & KP_U_EFFECTS16) {
        kp_sz_write_short(msg, (int)to->effects);
    }

    if ((bits & (KP_U_RENDERFX8 | KP_U_RENDERFX16)) == (KP_U_RENDERFX8 | KP_U_RENDERFX16)) {
        kp_sz_write_long(msg, to->renderfx);
        kp_sz_write_long(msg, to->renderfx2);
    } else if (bits & KP_U_RENDERFX8) {
        kp_sz_write_byte(msg, to->renderfx);
        kp_sz_write_byte(msg, to->renderfx2);
    } else if (bits & KP_U_RENDERFX16) {
        kp_sz_write_short(msg, to->renderfx);
        kp_sz_write_short(msg, to->renderfx2);
    }

    if (bits & KP_U_ORIGIN1) {
        kp_sz_write_coord(msg, to->origin[0]);
    }
    if (bits & KP_U_ORIGIN2) {
        kp_sz_write_coord(msg, to->origin[1]);
    }
    if (bits & KP_U_ORIGIN3) {
        kp_sz_write_coord(msg, to->origin[2]);
    }

    if (bits & KP_U_ANGLE1) {
        kp_sz_write_angle(msg, to->angles[0]);
    }
    if (bits & KP_U_ANGLE2) {
        kp_sz_write_angle(msg, to->angles[1]);
    }
    if (bits & KP_U_ANGLE3) {
        kp_sz_write_angle(msg, to->angles[2]);
    }

    if (bits & KP_U_OLDORIGIN) {
        kp_sz_write_coord(msg, to->old_origin[0]);
        kp_sz_write_coord(msg, to->old_origin[1]);
        kp_sz_write_coord(msg, to->old_origin[2]);
    }

    if (bits & KP_U_SOUND) {
        kp_sz_write_byte(msg, to->sound);
    } else if (bits & KP_U_SOUND16) {
        kp_sz_write_short(msg, to->sound);
    }

    if (bits & KP_U_EVENT) {
        kp_sz_write_byte(msg, to->event);
    }

    if (bits & KP_U_SOLID) {
        kp_sz_write_short(msg, to->solid);
    }

    if (bits & KP_U_SCALE) {
        kp_sz_write_byte(msg, to_scale_b);
    }

    if (bits & KP_U_MODELLIGHT) {
        uint32_t packed = 0;
        uint8_t nl = to->model_lighting.num_dir_lights;
        if (nl > KP_MAX_MODEL_DIR_LIGHTS) {
            nl = KP_MAX_MODEL_DIR_LIGHTS;
        }
        for (uint8_t a = 0; a < nl; a++) {
            uint32_t enc = ((uint32_t)to->model_lighting.light_indexes[a] + 1u) & 0x3FFu;
            packed |= enc << (a * 10u);
        }
        kp_sz_write_long(msg, (int32_t)packed);
    }
}

void KP_WriteRemoveEntity(sizebuf_t *msg, int number)
{
    uint32_t bits = KP_U_REMOVE;
    if (number >= 256) {
        bits |= KP_U_NUMBER16 | KP_U_MOREBITS1;
    }
    kp_sz_write_byte(msg, (int)(bits & 0xFFu));
    if (bits & 0xFF00u) {
        kp_sz_write_byte(msg, (int)((bits >> 8) & 0xFFu));
    }
    if (bits & KP_U_NUMBER16) {
        kp_sz_write_short(msg, number);
    } else {
        kp_sz_write_byte(msg, number);
    }
}

int KP_ReadEntityBits(sizebuf_t *msg, uint32_t *out_bits)
{
    uint8_t b = 0;
    if (!kp_sz_read_u8(msg, &b)) {
        *out_bits = 0;
        return -1;
    }
    uint32_t total = b;

    if (total & KP_U_MOREBITS1) {
        if (!kp_sz_read_u8(msg, &b)) {
            *out_bits = 0;
            return -1;
        }
        total |= (uint32_t)b << 8;
    }
    if (total & KP_U_MOREBITS2) {
        if (!kp_sz_read_u8(msg, &b)) {
            *out_bits = 0;
            return -1;
        }
        total |= (uint32_t)b << 16;
    }
    if (total & KP_U_MOREBITS3) {
        if (!kp_sz_read_u8(msg, &b)) {
            *out_bits = 0;
            return -1;
        }
        total |= (uint32_t)b << 24;
    }

    int number = 0;
    if (total & KP_U_NUMBER16) {
        uint16_t s = 0;
        if (!kp_sz_read_u16(msg, &s)) {
            *out_bits = 0;
            return -1;
        }
        number = (int)s;
    } else {
        if (!kp_sz_read_u8(msg, &b)) {
            *out_bits = 0;
            return -1;
        }
        number = (int)b;
    }

    *out_bits = total;
    return number;
}

bool KP_ReadDeltaEntity(sizebuf_t *msg,
                        const kp_net_entity_t *from,
                        kp_net_entity_t *to,
                        int number, uint32_t bits)
{
    if (from) {
        *to = *from;
    } else {
        memset(to, 0, sizeof(*to));
    }
    VectorCopy(to->origin, to->old_origin);
    to->number = number;

    uint8_t u8 = 0;
    uint16_t u16 = 0;
    int32_t i32 = 0;

    if (bits & KP_U_MODEL) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->modelindex = u8;
    }
    if (bits & KP_U_NUMPARTS) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->num_parts = (u8 <= KP_MAX_MODEL_PARTS) ? u8 : KP_MAX_MODEL_PARTS;
    }
    if (bits & KP_U_MODELPARTS) {
        if (!kp_read_model_parts_delta(msg, to->model_parts)) return false;
    }
    if (bits & KP_U_PART3MODEL) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->model_parts[3].modelindex = u8;
    }

    if (bits & KP_U_FRAME8) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->frame = u8;
    }
    if (bits & KP_U_FRAME16) {
        if (!kp_sz_read_u16(msg, &u16)) return false;
        to->frame = u16;
    }

    if ((bits & (KP_U_SKIN8 | KP_U_SKIN16)) == (KP_U_SKIN8 | KP_U_SKIN16)) {
        if (!kp_sz_read_i32(msg, &i32)) return false;
        to->skinnum = i32;
    } else if (bits & KP_U_SKIN8) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->skinnum = u8;
    } else if (bits & KP_U_SKIN16) {
        if (!kp_sz_read_u16(msg, &u16)) return false;
        to->skinnum = u16;
    }

    if ((bits & (KP_U_EFFECTS8 | KP_U_EFFECTS16)) == (KP_U_EFFECTS8 | KP_U_EFFECTS16)) {
        if (!kp_sz_read_i32(msg, &i32)) return false;
        to->effects = (uint32_t)i32;
    } else if (bits & KP_U_EFFECTS8) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->effects = u8;
    } else if (bits & KP_U_EFFECTS16) {
        if (!kp_sz_read_u16(msg, &u16)) return false;
        to->effects = u16;
    }

    if ((bits & (KP_U_RENDERFX8 | KP_U_RENDERFX16)) == (KP_U_RENDERFX8 | KP_U_RENDERFX16)) {
        if (!kp_sz_read_i32(msg, &to->renderfx)) return false;
        if (!kp_sz_read_i32(msg, &to->renderfx2)) return false;
    } else if (bits & KP_U_RENDERFX8) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->renderfx = u8;
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->renderfx2 = u8;
    } else if (bits & KP_U_RENDERFX16) {
        if (!kp_sz_read_u16(msg, &u16)) return false;
        to->renderfx = u16;
        if (!kp_sz_read_u16(msg, &u16)) return false;
        to->renderfx2 = u16;
    }

    if (bits & KP_U_ORIGINDELTA) {
        if (bits & KP_U_ORIGIN1) {
            if (!kp_sz_read_u8(msg, &u8)) return false;
            to->origin[0] += ((float)u8 - 128.0f) * 0.25f;
        }
        if (bits & KP_U_ORIGIN2) {
            if (!kp_sz_read_u8(msg, &u8)) return false;
            to->origin[1] += ((float)u8 - 128.0f) * 0.25f;
        }
        if (bits & KP_U_ORIGIN3) {
            if (!kp_sz_read_u8(msg, &u8)) return false;
            to->origin[2] += ((float)u8 - 128.0f) * 0.25f;
        }
    } else {
        if (bits & KP_U_ORIGIN1) {
            if (!kp_sz_read_coord(msg, &to->origin[0])) return false;
        }
        if (bits & KP_U_ORIGIN2) {
            if (!kp_sz_read_coord(msg, &to->origin[1])) return false;
        }
        if (bits & KP_U_ORIGIN3) {
            if (!kp_sz_read_coord(msg, &to->origin[2])) return false;
        }
    }

    if (bits & KP_U_ANGLE1) {
        if (!kp_sz_read_angle(msg, &to->angles[0])) return false;
    }
    if (bits & KP_U_ANGLE2) {
        if (!kp_sz_read_angle(msg, &to->angles[1])) return false;
    }
    if (bits & KP_U_ANGLE3) {
        if (!kp_sz_read_angle(msg, &to->angles[2])) return false;
    }

    if (bits & KP_U_OLDORIGIN) {
        if (!kp_sz_read_coord(msg, &to->old_origin[0])) return false;
        if (!kp_sz_read_coord(msg, &to->old_origin[1])) return false;
        if (!kp_sz_read_coord(msg, &to->old_origin[2])) return false;
    }

    if (bits & KP_U_SOUND) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->sound = u8;
    } else if (bits & KP_U_SOUND16) {
        if (!kp_sz_read_u16(msg, &u16)) return false;
        to->sound = u16;
    }

    if (bits & KP_U_EVENT) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->event = u8;
    } else {
        to->event = 0;
    }

    if (bits & KP_U_SOLID) {
        if (!kp_sz_read_u16(msg, &to->solid)) return false;
    }

    if (bits & KP_U_SCALE) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->scale = ((float)u8 / 127.0f) - 1.0f;
    }

    if (bits & KP_U_MODELLIGHT) {
        if (!kp_sz_read_i32(msg, &i32)) return false;
        uint32_t packed = (uint32_t)i32;
        uint8_t count = 0;
        memset(&to->model_lighting, 0, sizeof(to->model_lighting));
        for (int a = 0; a < KP_MAX_MODEL_DIR_LIGHTS; a++) {
            uint32_t enc = (packed >> (a * 10u)) & 0x3FFu;
            if (enc > 0u) {
                to->model_lighting.light_indexes[count++] = (uint16_t)(enc - 1u);
            }
        }
        to->model_lighting.num_dir_lights = count;
    }

    return true;
}

void KP_WriteDeltaPlayerstate(sizebuf_t *msg,
                              const kp_net_player_state_t *from,
                              const kp_net_player_state_t *to)
{
    static const kp_net_player_state_t zero_ps;
    if (!from) {
        from = &zero_ps;
    }

    uint16_t pflags = 0;

    if (to->pm_type != from->pm_type) pflags |= KP_PS_M_TYPE;
    if (to->origin[0] != from->origin[0] ||
        to->origin[1] != from->origin[1] ||
        to->origin[2] != from->origin[2]) pflags |= KP_PS_M_ORIGIN;
    if (to->velocity[0] != from->velocity[0] ||
        to->velocity[1] != from->velocity[1] ||
        to->velocity[2] != from->velocity[2]) pflags |= KP_PS_M_VELOCITY;
    if (to->pm_time != from->pm_time) pflags |= KP_PS_M_TIME;
    if (to->pm_flags != from->pm_flags) pflags |= KP_PS_M_FLAGS;
    if (to->gravity != from->gravity) pflags |= KP_PS_M_GRAVITY;
    if (to->delta_angles[0] != from->delta_angles[0] ||
        to->delta_angles[1] != from->delta_angles[1] ||
        to->delta_angles[2] != from->delta_angles[2]) pflags |= KP_PS_M_DELTA_ANGLES;
    if (to->runscale != from->runscale) pflags |= KP_PS_M_RUNSCALE;

    if (to->viewoffset[0] != from->viewoffset[0] ||
        to->viewoffset[1] != from->viewoffset[1] ||
        to->viewoffset[2] != from->viewoffset[2]) pflags |= KP_PS_VIEWOFFSET;
    if (to->viewangles[0] != from->viewangles[0] ||
        to->viewangles[1] != from->viewangles[1] ||
        to->viewangles[2] != from->viewangles[2]) pflags |= KP_PS_VIEWANGLES;
    if (to->kick_angles[0] != from->kick_angles[0] ||
        to->kick_angles[1] != from->kick_angles[1] ||
        to->kick_angles[2] != from->kick_angles[2]) pflags |= KP_PS_KICKANGLES;

    if (to->blend[0] != from->blend[0] ||
        to->blend[1] != from->blend[1] ||
        to->blend[2] != from->blend[2] ||
        to->blend[3] != from->blend[3]) pflags |= KP_PS_BLEND;
    if (to->fov != from->fov) pflags |= KP_PS_FOV;
    if (to->rdflags != from->rdflags) pflags |= KP_PS_RDFLAGS;

    if (to->gunframe != from->gunframe ||
        !VectorCompare(to->gunoffset, from->gunoffset) ||
        !VectorCompare(to->gunangles, from->gunangles)) {
        pflags |= KP_PS_WEAPONFRAME;
    }

    if (to->gunindex != from->gunindex ||
        memcmp(to->model_parts, from->model_parts, sizeof(to->model_parts)) != 0) {
        pflags |= KP_PS_WEAPONINDEX;
    }

    kp_sz_write_byte(msg, KP_SVC_PLAYERINFO);
    kp_sz_write_short(msg, pflags);

    if (pflags & KP_PS_M_TYPE) kp_sz_write_byte(msg, to->pm_type);
    if (pflags & KP_PS_M_ORIGIN) {
        kp_sz_write_short(msg, to->origin[0]);
        kp_sz_write_short(msg, to->origin[1]);
        kp_sz_write_short(msg, to->origin[2]);
    }
    if (pflags & KP_PS_M_VELOCITY) {
        kp_sz_write_short(msg, to->velocity[0]);
        kp_sz_write_short(msg, to->velocity[1]);
        kp_sz_write_short(msg, to->velocity[2]);
    }
    if (pflags & KP_PS_M_TIME) kp_sz_write_byte(msg, to->pm_time);
    if (pflags & KP_PS_M_FLAGS) kp_sz_write_byte(msg, to->pm_flags);
    if (pflags & KP_PS_M_GRAVITY) kp_sz_write_short(msg, to->gravity);
    if (pflags & KP_PS_M_DELTA_ANGLES) {
        kp_sz_write_short(msg, to->delta_angles[0]);
        kp_sz_write_short(msg, to->delta_angles[1]);
        kp_sz_write_short(msg, to->delta_angles[2]);
    }
    if (pflags & KP_PS_M_RUNSCALE) {
        kp_sz_write_byte(msg, to->runscale);
    }

    if (pflags & KP_PS_VIEWOFFSET) {
        kp_sz_write_char(msg, Q_clip((int)(to->viewoffset[0] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->viewoffset[1] * 4.0f), -128, 127));
        kp_sz_write_angle16(msg, to->viewoffset[2]);
    }
    if (pflags & KP_PS_VIEWANGLES) {
        kp_sz_write_angle16(msg, to->viewangles[0]);
        kp_sz_write_angle16(msg, to->viewangles[1]);
        kp_sz_write_angle16(msg, to->viewangles[2]);
    }
    if (pflags & KP_PS_KICKANGLES) {
        kp_sz_write_char(msg, Q_clip((int)(to->kick_angles[0] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->kick_angles[1] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->kick_angles[2] * 4.0f), -128, 127));
    }

    if (pflags & KP_PS_WEAPONINDEX) {
        kp_sz_write_byte(msg, to->gunindex);
        kp_write_model_parts_delta(msg, from->model_parts, to->model_parts);
    }
    if (pflags & KP_PS_WEAPONFRAME) {
        kp_sz_write_byte(msg, to->gunframe);
        kp_sz_write_char(msg, Q_clip((int)(to->gunoffset[0] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->gunoffset[1] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->gunoffset[2] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->gunangles[0] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->gunangles[1] * 4.0f), -128, 127));
        kp_sz_write_char(msg, Q_clip((int)(to->gunangles[2] * 4.0f), -128, 127));
    }

    if (pflags & KP_PS_BLEND) {
        kp_sz_write_byte(msg, Q_clip((int)(to->blend[0] * 255.0f), 0, 255));
        kp_sz_write_byte(msg, Q_clip((int)(to->blend[1] * 255.0f), 0, 255));
        kp_sz_write_byte(msg, Q_clip((int)(to->blend[2] * 255.0f), 0, 255));
        kp_sz_write_byte(msg, Q_clip((int)(to->blend[3] * 255.0f), 0, 255));
    }
    if (pflags & KP_PS_FOV) {
        kp_sz_write_byte(msg, Q_clip((int)to->fov, 1, 179));
    }
    if (pflags & KP_PS_RDFLAGS) {
        kp_sz_write_byte(msg, to->rdflags & 0xFF);
    }

    uint32_t statbits = 0;
    for (int i = 0; i < KP_MAX_STATS; i++) {
        if (to->stats[i] != from->stats[i]) {
            statbits |= (1u << i);
        }
    }
    kp_sz_write_long(msg, (int32_t)statbits);
    for (int i = 0; i < KP_MAX_STATS; i++) {
        if (statbits & (1u << i)) {
            kp_sz_write_short(msg, to->stats[i]);
        }
    }
}

bool KP_ReadDeltaPlayerstate(sizebuf_t *msg,
                             const kp_net_player_state_t *from,
                             kp_net_player_state_t *to)
{
    if (from) {
        *to = *from;
    } else {
        memset(to, 0, sizeof(*to));
    }

    uint16_t flags = 0;
    if (!kp_sz_read_u16(msg, &flags)) {
        return false;
    }

    uint8_t u8 = 0;
    int8_t i8 = 0;
    int32_t i32 = 0;

    if (flags & KP_PS_M_TYPE) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->pm_type = u8;
    }
    if (flags & KP_PS_M_ORIGIN) {
        if (!kp_sz_read_i16(msg, &to->origin[0])) return false;
        if (!kp_sz_read_i16(msg, &to->origin[1])) return false;
        if (!kp_sz_read_i16(msg, &to->origin[2])) return false;
    }
    if (flags & KP_PS_M_VELOCITY) {
        if (!kp_sz_read_i16(msg, &to->velocity[0])) return false;
        if (!kp_sz_read_i16(msg, &to->velocity[1])) return false;
        if (!kp_sz_read_i16(msg, &to->velocity[2])) return false;
    }
    if (flags & KP_PS_M_TIME) {
        if (!kp_sz_read_u8(msg, &to->pm_time)) return false;
    }
    if (flags & KP_PS_M_FLAGS) {
        if (!kp_sz_read_u8(msg, &to->pm_flags)) return false;
    }
    if (flags & KP_PS_M_GRAVITY) {
        if (!kp_sz_read_i16(msg, &to->gravity)) return false;
    }
    if (flags & KP_PS_M_DELTA_ANGLES) {
        if (!kp_sz_read_i16(msg, &to->delta_angles[0])) return false;
        if (!kp_sz_read_i16(msg, &to->delta_angles[1])) return false;
        if (!kp_sz_read_i16(msg, &to->delta_angles[2])) return false;
    }
    if (flags & KP_PS_M_RUNSCALE) {
        if (!kp_sz_read_u8(msg, &to->runscale)) return false;
    }

    if (flags & KP_PS_VIEWOFFSET) {
        if (!kp_sz_read_i8(msg, &i8)) return false;
        to->viewoffset[0] = i8 * 0.25f;
        if (!kp_sz_read_i8(msg, &i8)) return false;
        to->viewoffset[1] = i8 * 0.25f;
        if (!kp_sz_read_angle16(msg, &to->viewoffset[2])) return false;
    }
    if (flags & KP_PS_VIEWANGLES) {
        if (!kp_sz_read_angle16(msg, &to->viewangles[0])) return false;
        if (!kp_sz_read_angle16(msg, &to->viewangles[1])) return false;
        if (!kp_sz_read_angle16(msg, &to->viewangles[2])) return false;
    }
    if (flags & KP_PS_KICKANGLES) {
        if (!kp_sz_read_i8(msg, &i8)) return false;
        to->kick_angles[0] = i8 * 0.25f;
        if (!kp_sz_read_i8(msg, &i8)) return false;
        to->kick_angles[1] = i8 * 0.25f;
        if (!kp_sz_read_i8(msg, &i8)) return false;
        to->kick_angles[2] = i8 * 0.25f;
    }

    if (flags & KP_PS_WEAPONINDEX) {
        if (!kp_sz_read_u8(msg, &to->gunindex)) return false;
        if (!kp_read_model_parts_delta(msg, to->model_parts)) return false;
    }
    if (flags & KP_PS_WEAPONFRAME) {
        if (!kp_sz_read_u8(msg, &to->gunframe)) return false;
        for (int i = 0; i < 3; i++) {
            if (!kp_sz_read_i8(msg, &i8)) return false;
            to->gunoffset[i] = i8 * 0.25f;
        }
        for (int i = 0; i < 3; i++) {
            if (!kp_sz_read_i8(msg, &i8)) return false;
            to->gunangles[i] = i8 * 0.25f;
        }
    }

    if (flags & KP_PS_BLEND) {
        for (int i = 0; i < 4; i++) {
            if (!kp_sz_read_u8(msg, &u8)) return false;
            to->blend[i] = (float)u8 * (1.0f / 255.0f);
        }
    }
    if (flags & KP_PS_FOV) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->fov = (float)u8;
    }
    if (flags & KP_PS_RDFLAGS) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        to->rdflags = u8;
    }

    if (!kp_sz_read_i32(msg, &i32)) return false;
    uint32_t statbits = (uint32_t)i32;
    for (int i = 0; i < KP_MAX_STATS; i++) {
        if (statbits & (1u << i)) {
            if (!kp_sz_read_i16(msg, &to->stats[i])) return false;
        }
    }
    return true;
}

void KP_WriteServerData(sizebuf_t *msg, int protocol, int servercount,
                        bool attractloop, const char *gamedir,
                        int clientnum, const char *levelname)
{
    kp_sz_write_byte(msg, KP_SVC_SERVERDATA);
    kp_sz_write_long(msg, protocol);
    kp_sz_write_long(msg, servercount);
    kp_sz_write_byte(msg, attractloop ? 1 : 0);
    kp_sz_write_string(msg, gamedir ? gamedir : "");
    kp_sz_write_short(msg, clientnum);
    kp_sz_write_string(msg, levelname ? levelname : "");
}

void KP_WriteConfigstring(sizebuf_t *msg, int index, const char *val, size_t len)
{
    kp_sz_write_byte(msg, KP_SVC_CONFIGSTRING);
    kp_sz_write_short(msg, index);
    kp_sz_write_string_len(msg, val, len);
}

void KP_WriteSpawnBaseline(sizebuf_t *msg, const kp_net_entity_t *ent)
{
    kp_sz_write_byte(msg, KP_SVC_SPAWNBASELINE);
    KP_WriteDeltaEntity(msg, NULL, ent, true, true);
}

void KP_WriteSound(sizebuf_t *msg, const kp_net_sound_t *snd)
{
    uint8_t flags = snd->flags & (KP_SND_VOLUME | KP_SND_ATTENUATION | KP_SND_POS | KP_SND_ENT | KP_SND_OFFSET);
    if (snd->soundindex >= 256u) {
        flags |= KP_SND_INDEX16;
    }
    if (snd->voice_pitch > 0.0f && fabsf(snd->voice_pitch - 1.0f) > 0.01f) {
        flags |= KP_SND_PITCH;
    }

    kp_sz_write_byte(msg, KP_SVC_SOUND);
    kp_sz_write_byte(msg, flags);
    if (flags & KP_SND_INDEX16) {
        kp_sz_write_short(msg, snd->soundindex);
    } else {
        kp_sz_write_byte(msg, snd->soundindex);
    }

    if (flags & KP_SND_VOLUME) {
        kp_sz_write_byte(msg, Q_clip((int)(snd->volume * 255.0f), 0, 255));
    }
    if (flags & KP_SND_ATTENUATION) {
        kp_sz_write_byte(msg, Q_clip((int)(snd->attenuation * 64.0f), 0, 255));
    }
    if (flags & KP_SND_OFFSET) {
        kp_sz_write_byte(msg, Q_clip((int)(snd->timeofs * 1000.0f), 0, 255));
    }
    if (flags & KP_SND_ENT) {
        uint16_t sendchan = (uint16_t)(((snd->entity & 0x1FFF) << 3) | (snd->channel & 7));
        kp_sz_write_short(msg, sendchan);
    }
    if (flags & KP_SND_POS) {
        kp_sz_write_coord(msg, snd->pos[0]);
        kp_sz_write_coord(msg, snd->pos[1]);
        kp_sz_write_coord(msg, snd->pos[2]);
    }
    if (flags & KP_SND_PITCH) {
        kp_sz_write_byte(msg, Q_clip((int)(snd->voice_pitch * 100.0f + 0.5f), 25, 255));
    }
}

bool KP_ReadSound(sizebuf_t *msg, kp_net_sound_t *out)
{
    memset(out, 0, sizeof(*out));
    out->volume = 1.0f;
    out->attenuation = 1.0f;
    out->voice_pitch = 1.0f;

    uint8_t flags = 0;
    if (!kp_sz_read_u8(msg, &flags)) return false;
    out->flags = flags;

    if (flags & KP_SND_INDEX16) {
        if (!kp_sz_read_u16(msg, &out->soundindex)) return false;
    } else {
        uint8_t idx = 0;
        if (!kp_sz_read_u8(msg, &idx)) return false;
        out->soundindex = idx;
    }

    uint8_t u8 = 0;
    if (flags & KP_SND_VOLUME) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        out->volume = (float)u8 * (1.0f / 255.0f);
    }
    if (flags & KP_SND_ATTENUATION) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        out->attenuation = (float)u8 * (1.0f / 64.0f);
    }
    if (flags & KP_SND_OFFSET) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        out->timeofs = (float)u8 * 0.001f;
    }
    if (flags & KP_SND_ENT) {
        uint16_t sendchan = 0;
        if (!kp_sz_read_u16(msg, &sendchan)) return false;
        out->entity = (int)(sendchan >> 3);
        out->channel = (int)(sendchan & 7);
        out->has_ent = true;
    }
    if (flags & KP_SND_POS) {
        if (!kp_sz_read_coord(msg, &out->pos[0])) return false;
        if (!kp_sz_read_coord(msg, &out->pos[1])) return false;
        if (!kp_sz_read_coord(msg, &out->pos[2])) return false;
        out->has_pos = true;
    }
    if (flags & KP_SND_PITCH) {
        if (!kp_sz_read_u8(msg, &u8)) return false;
        out->voice_pitch = (float)u8 * 0.01f;
    }
    return true;
}

void KP_WritePrint(sizebuf_t *msg, int level, const char *str, size_t len)
{
    kp_sz_write_byte(msg, KP_SVC_PRINT);
    kp_sz_write_byte(msg, level & 0xFF);
    kp_sz_write_string_len(msg, str, len);
}

void KP_WriteCenterprint(sizebuf_t *msg, const char *str, size_t len)
{
    kp_sz_write_byte(msg, KP_SVC_CENTERPRINT);
    kp_sz_write_string_len(msg, str, len);
}

void KP_WriteStufftext(sizebuf_t *msg, const char *str, size_t len)
{
    kp_sz_write_byte(msg, KP_SVC_STUFFTEXT);
    kp_sz_write_string_len(msg, str, len);
}

void KP_WriteDownload(sizebuf_t *msg, int size, int percent, const void *data)
{
    kp_sz_write_byte(msg, KP_SVC_DOWNLOAD);
    kp_sz_write_short(msg, size);
    kp_sz_write_byte(msg, percent);
    if (size > 0 && data) {
        void *dst = SZ_GetSpace(msg, (size_t)size);
        memcpy(dst, data, (size_t)size);
    }
}

void KP_WriteFrameHeader(sizebuf_t *msg, int serverframe, int deltaframe,
                         uint8_t suppress_count, const byte *areabits, int areabytes)
{
    kp_sz_write_byte(msg, KP_SVC_FRAME);
    kp_sz_write_long(msg, serverframe);
    kp_sz_write_long(msg, deltaframe);
    kp_sz_write_byte(msg, suppress_count);
    if (areabytes < 0) areabytes = 0;
    if (areabytes > 32) areabytes = 32;
    kp_sz_write_byte(msg, areabytes);
    if (areabytes > 0 && areabits) {
        void *dst = SZ_GetSpace(msg, (size_t)areabytes);
        memcpy(dst, areabits, (size_t)areabytes);
    }
}

void KP_WriteNop(sizebuf_t *msg)
{
    kp_sz_write_byte(msg, KP_SVC_NOP);
}

void KP_WriteDisconnect(sizebuf_t *msg)
{
    kp_sz_write_byte(msg, KP_SVC_DISCONNECT);
}

void KP_WriteReconnect(sizebuf_t *msg)
{
    kp_sz_write_byte(msg, KP_SVC_RECONNECT);
}

int KP_PackSkinIndex(char *cs_buf, size_t cs_cap, const char *skin_name, bool *out_changed)
{
    if (out_changed) {
        *out_changed = false;
    }
    if (!cs_buf || cs_cap < 2 || !skin_name || !skin_name[0]) {
        return 0;
    }

    size_t namelen = strlen(skin_name);
    size_t curlen = strnlen(cs_buf, cs_cap - 1);

    if (namelen == 3u) {
        for (size_t i = 0; i + 3u <= curlen; i += 3u) {
            if (Q_strncasecmp(cs_buf + i, skin_name, 3u) == 0) {
                return (int)i;
            }
        }
    } else {
        const char *found = strstr(cs_buf, skin_name);
        if (found) {
            return (int)(found - cs_buf);
        }
    }

    if (curlen + namelen >= cs_cap) {
        return 0;
    }

    memcpy(cs_buf + curlen, skin_name, namelen);
    cs_buf[curlen + namelen] = '\0';
    if (out_changed) {
        *out_changed = true;
    }
    return (int)curlen;
}
