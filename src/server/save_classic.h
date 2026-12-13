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
 * Authentic classic retail Quake II (3.05..3.21, demos, and Oct 1997 q2test)
 * binary savegame metadata codec & validator:
 *   - server.ssv: comment[32] + mapcmd[128] + N * (cvar_name[128] + cvar_val[128])
 *   - <map>.sv2:  configstrings[2080][64] + int32 portalopen[1024] (137,216 bytes)
 */

#pragma once

#include "shared/shared.h"
#include "common/protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CLASSIC_SAVE_COMMENT_SIZE       32
#define CLASSIC_SAVE_MAPCMD_SIZE        128
#define CLASSIC_SAVE_CVAR_NAME_SIZE     128
#define CLASSIC_SAVE_CVAR_VAL_SIZE      128
#define CLASSIC_SAVE_CVAR_PAIR_SIZE     (CLASSIC_SAVE_CVAR_NAME_SIZE + CLASSIC_SAVE_CVAR_VAL_SIZE)
#define CLASSIC_SAVE_HEADER_SIZE        (CLASSIC_SAVE_COMMENT_SIZE + CLASSIC_SAVE_MAPCMD_SIZE)
#define CLASSIC_SAVE_MAX_CVARS          256

#define CLASSIC_SAVE_MAX_CONFIGSTRINGS  MAX_CONFIGSTRINGS_OLD /* 2080 */
#define CLASSIC_SAVE_CS_STRIDE          64
#define CLASSIC_SAVE_MAX_PORTALS        1024
#define CLASSIC_SAVE_PORTAL_BYTES       (CLASSIC_SAVE_MAX_PORTALS / 8) /* 128 */
#define CLASSIC_SAVE_SV2_SIZE           (CLASSIC_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE + CLASSIC_SAVE_MAX_PORTALS * 4)

typedef struct {
    char    name[CLASSIC_SAVE_CVAR_NAME_SIZE];
    char    value[CLASSIC_SAVE_CVAR_VAL_SIZE];
} classic_save_cvar_t;

typedef struct {
    char                comment[CLASSIC_SAVE_COMMENT_SIZE];
    char                mapcmd[CLASSIC_SAVE_MAPCMD_SIZE];
    bool                is_autosave;
    size_t              num_cvars;
    classic_save_cvar_t cvars[CLASSIC_SAVE_MAX_CVARS];
} classic_server_save_t;

/*
 * Validate and parse a retail Quake II server.ssv payload.
 * Returns true on valid classic server.ssv, false on malformed/truncated data.
 */
bool SV_ClassicSave_ParseServer(const byte *data, size_t len, classic_server_save_t *out);

/*
 * Encode a classic_server_save_t into retail Quake II server.ssv format.
 * Returns total bytes written, or 0 on error / insufficient capacity.
 */
size_t SV_ClassicSave_WriteServer(const classic_server_save_t *in, byte *out, size_t capacity);

/*
 * Pack flat configstring table (num_configstrings entries of cs_stride bytes)
 * and portalbits into authentic 137,216-byte retail Quake II <map>.sv2 format.
 */
bool SV_ClassicSave_WriteLevelHeader(const char *configstrings_base, size_t num_configstrings,
                                     size_t cs_stride,
                                     const byte *portalbits, size_t portal_bytes,
                                     byte *out, size_t out_size);

/*
 * Validate and unpack an authentic 137,216-byte retail Quake II <map>.sv2 file
 * into a flat configstring table (num_configstrings entries of cs_stride bytes).
 * out_portalbits must be at least CLASSIC_SAVE_PORTAL_BYTES (128) bytes.
 */
bool SV_ClassicSave_ParseLevelHeader(const byte *data, size_t len,
                                     char *out_configstrings_base, size_t num_configstrings,
                                     size_t cs_stride,
                                     byte *out_portalbits, size_t portalbits_capacity);

/* -------------------------------------------------------------------------
 * Authentic retail Heretic II binary savegame metadata codec & validator:
 *   - server.ssv: comment[64] + mapcmd[128] + N * (cvar_name[128] + cvar_val[128])
 *   - <map>.sv2:  configstrings[1860][64] + int32 portalopen[1024] (123,136 bytes)
 * ------------------------------------------------------------------------- */
#define H2_SAVE_COMMENT_SIZE            64
#define H2_SAVE_HEADER_SIZE             (H2_SAVE_COMMENT_SIZE + CLASSIC_SAVE_MAPCMD_SIZE)
#define H2_SAVE_MAX_CONFIGSTRINGS       1860
#define H2_SAVE_SV2_SIZE                (H2_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE + CLASSIC_SAVE_MAX_PORTALS * 4)

typedef struct {
    char                comment[H2_SAVE_COMMENT_SIZE];
    char                mapcmd[CLASSIC_SAVE_MAPCMD_SIZE];
    bool                is_autosave;
    size_t              num_cvars;
    classic_save_cvar_t cvars[CLASSIC_SAVE_MAX_CVARS];
} h2_server_save_t;

bool SV_Heretic2Save_ParseServer(const byte *data, size_t len, h2_server_save_t *out);
size_t SV_Heretic2Save_WriteServer(const h2_server_save_t *in, byte *out, size_t capacity);
bool SV_Heretic2Save_WriteLevelHeader(const char *configstrings_base, size_t num_configstrings,
                                      size_t cs_stride,
                                      const byte *portalbits, size_t portal_bytes,
                                      byte *out, size_t out_size);
bool SV_Heretic2Save_ParseLevelHeader(const byte *data, size_t len,
                                      char *out_configstrings_base, size_t num_configstrings,
                                      size_t cs_stride,
                                      byte *out_portalbits, size_t portalbits_capacity);

#ifdef __cplusplus
}
#endif
