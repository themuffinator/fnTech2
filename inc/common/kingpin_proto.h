/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

Clean-room Kingpin: Life of Crime Protocol 31/32 wire & .dm2 demo codec.
Isolated from upstream q2proto so all non-Kingpin protocols remain untouched.

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/shared.h"
#include "shared/kingpin_game.h"
#include "common/sizebuf.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint8_t     modelindex;
    uint8_t     invisible_objects;
    uint8_t     skinnum[KP_MAX_MODELPART_OBJECTS];
} kp_net_model_part_t;

typedef struct {
    uint8_t     num_dir_lights;
    uint16_t    light_indexes[KP_MAX_MODEL_DIR_LIGHTS];
} kp_net_model_lighting_t;

typedef struct {
    int32_t                 number;
    vec3_t                  origin;
    vec3_t                  angles;
    vec3_t                  old_origin;
    int32_t                 modelindex;
    int32_t                 frame;
    int32_t                 skinnum;
    uint32_t                effects;
    int32_t                 renderfx;
    int32_t                 renderfx2;
    uint16_t                solid;
    uint16_t                sound;
    uint8_t                 event;
    uint8_t                 num_parts;
    kp_net_model_part_t     model_parts[KP_MAX_MODEL_PARTS];
    kp_net_model_lighting_t model_lighting;
    float                   scale;
} kp_net_entity_t;

typedef struct {
    int32_t                 pm_type;
    int16_t                 origin[3];
    int16_t                 velocity[3];
    uint8_t                 pm_flags;
    uint8_t                 pm_time;
    int16_t                 gravity;
    int16_t                 delta_angles[3];
    uint8_t                 runscale;

    vec3_t                  viewangles;
    vec3_t                  viewoffset;
    vec3_t                  kick_angles;
    vec3_t                  gunangles;
    vec3_t                  gunoffset;
    uint8_t                 gunindex;
    uint8_t                 gunframe;

    float                   blend[4];
    float                   fov;
    int32_t                 rdflags;
    int16_t                 stats[KP_MAX_STATS];

    kp_net_model_part_t     model_parts[KP_MAX_MODEL_PARTS];
} kp_net_player_state_t;

typedef struct {
    uint8_t     flags;
    uint16_t    soundindex;
    float       volume;
    float       attenuation;
    float       timeofs;
    int32_t     entity;
    int32_t     channel;
    vec3_t      pos;
    bool        has_pos;
    bool        has_ent;
    float       voice_pitch;
} kp_net_sound_t;

/* Conversion helpers between Kingpin ABI structs and compact wire structs */
void KP_EntityFromABI(kp_net_entity_t *out, const kp_entity_state_t *in);
void KP_EntityFromDemoABI(kp_net_entity_t *out, const kp_entity_state_demo_t *in);
void KP_PlayerStateFromABI(kp_net_player_state_t *out, const kp_player_state_t *in);

/* Entity delta wire codec (Protocol 31/32) */
void KP_WriteDeltaEntity(sizebuf_t *msg,
                         const kp_net_entity_t *from,
                         const kp_net_entity_t *to,
                         bool force, bool newentity);
void KP_WriteRemoveEntity(sizebuf_t *msg, int number);
int  KP_ReadEntityBits(sizebuf_t *msg, uint32_t *out_bits);
bool KP_ReadDeltaEntity(sizebuf_t *msg,
                        const kp_net_entity_t *from,
                        kp_net_entity_t *to,
                        int number, uint32_t bits);

/* Playerstate delta wire codec (Protocol 31/32) */
void KP_WriteDeltaPlayerstate(sizebuf_t *msg,
                              const kp_net_player_state_t *from,
                              const kp_net_player_state_t *to);
bool KP_ReadDeltaPlayerstate(sizebuf_t *msg,
                             const kp_net_player_state_t *from,
                             kp_net_player_state_t *to);

/* Individual svc_* writers/readers (Protocol 31/32) */
void KP_WriteServerData(sizebuf_t *msg, int protocol, int servercount,
                        bool attractloop, const char *gamedir,
                        int clientnum, const char *levelname);
void KP_WriteConfigstring(sizebuf_t *msg, int index, const char *val, size_t len);
void KP_WriteSpawnBaseline(sizebuf_t *msg, const kp_net_entity_t *ent);
void KP_WriteSound(sizebuf_t *msg, const kp_net_sound_t *snd);
bool KP_ReadSound(sizebuf_t *msg, kp_net_sound_t *out);
void KP_WritePrint(sizebuf_t *msg, int level, const char *str, size_t len);
void KP_WriteCenterprint(sizebuf_t *msg, const char *str, size_t len);
void KP_WriteStufftext(sizebuf_t *msg, const char *str, size_t len);
void KP_WriteDownload(sizebuf_t *msg, int size, int percent, const void *data);
void KP_WriteFrameHeader(sizebuf_t *msg, int serverframe, int deltaframe,
                         uint8_t suppress_count, const byte *areabits, int areabytes);
void KP_WriteNop(sizebuf_t *msg);
void KP_WriteDisconnect(sizebuf_t *msg);
void KP_WriteReconnect(sizebuf_t *msg);

/* Pure SV_SkinIndex 3-char slot packing helper (unit-testable) */
int  KP_PackSkinIndex(char *cs_buf, size_t cs_cap, const char *skin_name, bool *out_changed);

#ifdef __cplusplus
}
#endif
