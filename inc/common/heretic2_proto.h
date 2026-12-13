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
 * Clean-room Heretic II Protocol 51 wire and .dm2 demo codec.
 * Keeps q2proto upstream-clean by isolating all Heretic II Protocol 51
 * framing, 1860-slot configstrings, 16-node fmnodeinfo entity deltas,
 * 64-stat player state deltas, Client Effects packets, and 36-byte usercmds.
 */

#pragma once

#include "shared/heretic2_game.h"
#include "common/sizebuf.h"

#ifdef __cplusplus
extern "C" {
#endif

#define H2_PROTO_MAX_DEMO_BLOCK     0x20000u

/* Entity delta bitmasks for Protocol 51 packet entities */
#define H2_U_ORIGIN1                (1u << 0)
#define H2_U_ORIGIN2                (1u << 1)
#define H2_U_ORIGIN3                (1u << 2)
#define H2_U_ANGLE1                 (1u << 3)
#define H2_U_ANGLE2                 (1u << 4)
#define H2_U_ANGLE3                 (1u << 5)
#define H2_U_OLDORIGIN              (1u << 6)
#define H2_U_MODEL                  (1u << 7)
#define H2_U_FRAME                  (1u << 8)
#define H2_U_SKIN                   (1u << 9)
#define H2_U_SCALE                  (1u << 10)
#define H2_U_EFFECTS                (1u << 11)
#define H2_U_RENDERFX               (1u << 12)
#define H2_U_SOLID                  (1u << 13)
#define H2_U_SOUND                  (1u << 14)
#define H2_U_EVENT                  (1u << 15)
#define H2_U_FMNODES                (1u << 16)
#define H2_U_SKELETAL               (1u << 17)
#define H2_U_REMOVE                 (1u << 18)

/* Player state delta bitmasks for Protocol 51 */
#define H2_PS_PM_TYPE               (1u << 0)
#define H2_PS_PM_ORIGIN             (1u << 1)
#define H2_PS_PM_VELOCITY           (1u << 2)
#define H2_PS_PM_FLAGS              (1u << 3)
#define H2_PS_PM_TIME               (1u << 4)
#define H2_PS_PM_GRAVITY            (1u << 5)
#define H2_PS_PM_DELTA_ANGLES       (1u << 6)
#define H2_PS_VIEWANGLES            (1u << 7)
#define H2_PS_OFFSETANGLES          (1u << 8)
#define H2_PS_VIEWOFFSET            (1u << 9)
#define H2_PS_FOV                   (1u << 10)
#define H2_PS_BLEND                 (1u << 11)
#define H2_PS_RDFLAGS               (1u << 12)
#define H2_PS_STATS                 (1u << 13)

/* Usercmd delta bitmasks for Protocol 51 */
#define H2_CM_ANGLE1                (1u << 0)
#define H2_CM_ANGLE2                (1u << 1)
#define H2_CM_ANGLE3                (1u << 2)
#define H2_CM_AIM1                  (1u << 3)
#define H2_CM_AIM2                  (1u << 4)
#define H2_CM_AIM3                  (1u << 5)
#define H2_CM_FORWARD               (1u << 6)
#define H2_CM_SIDE                  (1u << 7)
#define H2_CM_UP                    (1u << 8)
#define H2_CM_BUTTONS               (1u << 9)
#define H2_CM_LIGHTLEVEL            (1u << 10)

typedef struct {
    int32_t     protocol;
    int32_t     servercount;
    uint8_t     attractloop;
    char        gamedir[MAX_QPATH];
    int16_t     playernum;
    char        levelname[MAX_QPATH];
} h2_proto_serverdata_t;

typedef struct {
    uint8_t     op;         /* H2_SVC_CREATE_EFFECT / REMOVE / PERSISTANT / REMOVE_PERSISTANT */
    int16_t     ent_num;
    uint8_t     fx_type;
    uint8_t     fx_flags;
    vec3_t      origin;
    uint8_t     param_b;
    int16_t     param_s;
    vec3_t      param_v;
} h2_proto_effect_t;

bool H2_Proto_WriteServerData(sizebuf_t *sb, const h2_proto_serverdata_t *sd);
bool H2_Proto_ReadServerData(sizebuf_t *sb, h2_proto_serverdata_t *out);

bool H2_Proto_WriteConfigstring(sizebuf_t *sb, int index, const char *str);
bool H2_Proto_ReadConfigstring(sizebuf_t *sb, int *out_index, char *out_str, size_t out_size);

bool H2_Proto_WriteEntityDelta(sizebuf_t *sb, const h2_entity_state_t *from,
                               const h2_entity_state_t *to, bool force, bool remove_ent);
bool H2_Proto_ReadEntityDelta(sizebuf_t *sb, const h2_entity_state_t *from,
                              h2_entity_state_t *to, bool *out_removed);

bool H2_Proto_WritePlayerStateDelta(sizebuf_t *sb, const h2_player_state_t *from,
                                    const h2_player_state_t *to);
bool H2_Proto_ReadPlayerStateDelta(sizebuf_t *sb, const h2_player_state_t *from,
                                   h2_player_state_t *to);

bool H2_Proto_WriteEffect(sizebuf_t *sb, const h2_proto_effect_t *fx);
bool H2_Proto_ReadEffect(sizebuf_t *sb, h2_proto_effect_t *out);

bool H2_Proto_WriteUsercmdDelta(sizebuf_t *sb, const h2_usercmd_t *from,
                                const h2_usercmd_t *to);
bool H2_Proto_ReadUsercmdDelta(sizebuf_t *sb, const h2_usercmd_t *from,
                               h2_usercmd_t *to);

bool H2_Proto_WriteDemoBlock(sizebuf_t *dst, const void *payload, uint32_t payload_len);
bool H2_Proto_ReadDemoBlock(sizebuf_t *src, void *out_payload, uint32_t max_len,
                            uint32_t *out_len);

#ifdef __cplusplus
}
#endif
