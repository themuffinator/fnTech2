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

#include "save_classic.h"
#include "common/intreadwrite.h"

#include <string.h>

static bool is_valid_nul_terminated_field(const byte *field, size_t field_size, bool require_nonempty)
{
    const void *nul = memchr(field, 0, field_size);
    if (!nul)
        return false;
    size_t len = (size_t)((const byte *)nul - field);
    if (require_nonempty && len == 0)
        return false;
    for (size_t i = 0; i < len; i++) {
        byte c = field[i];
        if (c < 0x09 || (c > 0x0d && c < 0x20) || c == 0x7f)
            return false;
    }
    return true;
}

bool SV_ClassicSave_ParseServer(const byte *data, size_t len, classic_server_save_t *out)
{
    if (!data || !out)
        return false;
    memset(out, 0, sizeof(*out));

    if (len < CLASSIC_SAVE_HEADER_SIZE)
        return false;

    size_t rem = len - CLASSIC_SAVE_HEADER_SIZE;
    if ((rem % CLASSIC_SAVE_CVAR_PAIR_SIZE) != 0)
        return false;

    size_t num_cvars = rem / CLASSIC_SAVE_CVAR_PAIR_SIZE;
    if (num_cvars > CLASSIC_SAVE_MAX_CVARS)
        return false;

    const byte *comment_field = data;
    const byte *mapcmd_field  = data + CLASSIC_SAVE_COMMENT_SIZE;

    if (!is_valid_nul_terminated_field(comment_field, CLASSIC_SAVE_COMMENT_SIZE, false))
        return false;
    if (!is_valid_nul_terminated_field(mapcmd_field, CLASSIC_SAVE_MAPCMD_SIZE, true))
        return false;

    Q_strlcpy(out->comment, (const char *)comment_field, sizeof(out->comment));
    Q_strlcpy(out->mapcmd, (const char *)mapcmd_field, sizeof(out->mapcmd));
    out->is_autosave = (strncmp(out->comment, "ENTERING ", 9) == 0);

    const byte *cursor = data + CLASSIC_SAVE_HEADER_SIZE;
    for (size_t i = 0; i < num_cvars; i++) {
        const byte *cname = cursor;
        const byte *cval  = cursor + CLASSIC_SAVE_CVAR_NAME_SIZE;
        cursor += CLASSIC_SAVE_CVAR_PAIR_SIZE;

        if (!is_valid_nul_terminated_field(cname, CLASSIC_SAVE_CVAR_NAME_SIZE, true))
            return false;
        if (!is_valid_nul_terminated_field(cval, CLASSIC_SAVE_CVAR_VAL_SIZE, false))
            return false;

        Q_strlcpy(out->cvars[i].name, (const char *)cname, sizeof(out->cvars[i].name));
        Q_strlcpy(out->cvars[i].value, (const char *)cval, sizeof(out->cvars[i].value));
    }

    out->num_cvars = num_cvars;
    return true;
}

size_t SV_ClassicSave_WriteServer(const classic_server_save_t *in, byte *out, size_t capacity)
{
    if (!in || !out || !in->mapcmd[0] || in->num_cvars > CLASSIC_SAVE_MAX_CVARS)
        return 0;

    size_t needed = CLASSIC_SAVE_HEADER_SIZE + in->num_cvars * CLASSIC_SAVE_CVAR_PAIR_SIZE;
    if (capacity < needed)
        return 0;

    memset(out, 0, needed);
    Q_strlcpy((char *)out, in->comment, CLASSIC_SAVE_COMMENT_SIZE);
    Q_strlcpy((char *)(out + CLASSIC_SAVE_COMMENT_SIZE), in->mapcmd, CLASSIC_SAVE_MAPCMD_SIZE);

    byte *cursor = out + CLASSIC_SAVE_HEADER_SIZE;
    for (size_t i = 0; i < in->num_cvars; i++) {
        Q_strlcpy((char *)cursor, in->cvars[i].name, CLASSIC_SAVE_CVAR_NAME_SIZE);
        Q_strlcpy((char *)(cursor + CLASSIC_SAVE_CVAR_NAME_SIZE), in->cvars[i].value, CLASSIC_SAVE_CVAR_VAL_SIZE);
        cursor += CLASSIC_SAVE_CVAR_PAIR_SIZE;
    }

    return needed;
}

bool SV_ClassicSave_WriteLevelHeader(const char *configstrings_base, size_t num_configstrings,
                                     size_t cs_stride,
                                     const byte *portalbits, size_t portal_bytes,
                                     byte *out, size_t out_size)
{
    if (!configstrings_base || cs_stride == 0 || !out || out_size < CLASSIC_SAVE_SV2_SIZE)
        return false;

    memset(out, 0, CLASSIC_SAVE_SV2_SIZE);

    size_t cs_count = min(num_configstrings, (size_t)CLASSIC_SAVE_MAX_CONFIGSTRINGS);
    for (size_t i = 0; i < cs_count; i++) {
        const char *src = configstrings_base + i * cs_stride;
        if (i == CS_STATUSBAR && cs_count >= (size_t)CS_STATUSBAR + 24u) {
            /* Classic Q2 statusbar spans 24 contiguous slots (5..28, up to CS_AIRACCEL). */
            size_t src_cap = 24u * cs_stride;
            size_t dst_cap = 24u * CLASSIC_SAVE_CS_STRIDE;
            size_t slen = Q_strnlen(src, min(src_cap, dst_cap) - 1u);
            if (slen > 0)
                memcpy(out + (size_t)CS_STATUSBAR * CLASSIC_SAVE_CS_STRIDE, src, slen);
            i = (size_t)CS_STATUSBAR + 23u;
            continue;
        }
        if (src[0]) {
            size_t slen = Q_strnlen(src, min(cs_stride - 1, (size_t)(CLASSIC_SAVE_CS_STRIDE - 1)));
            memcpy(out + i * CLASSIC_SAVE_CS_STRIDE, src, slen);
        }
    }

    byte *portal_out = out + CLASSIC_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE;
    if (portalbits && portal_bytes > 0) {
        size_t max_portals = min(portal_bytes * 8, (size_t)CLASSIC_SAVE_MAX_PORTALS);
        for (size_t i = 0; i < max_portals; i++) {
            uint32_t open = Q_IsBitSet(portalbits, i) ? 1u : 0u;
            WL32(portal_out + i * 4, open);
        }
    }

    return true;
}

bool SV_ClassicSave_ParseLevelHeader(const byte *data, size_t len,
                                     char *out_configstrings_base, size_t num_configstrings,
                                     size_t cs_stride,
                                     byte *out_portalbits, size_t portalbits_capacity)
{
    if (!data || !out_configstrings_base || !out_portalbits ||
        len != CLASSIC_SAVE_SV2_SIZE || cs_stride == 0 ||
        portalbits_capacity < CLASSIC_SAVE_PORTAL_BYTES)
        return false;

    size_t cs_count = min(num_configstrings, (size_t)CLASSIC_SAVE_MAX_CONFIGSTRINGS);
    for (size_t i = 0; i < cs_count; i++) {
        if (i == CS_STATUSBAR && cs_count >= (size_t)CS_STATUSBAR + 24u) {
            /* Classic Q2 statusbar spans 24 contiguous slots (5..28, up to CS_AIRACCEL). */
            size_t src_cap = 24u * CLASSIC_SAVE_CS_STRIDE;
            size_t dst_cap = 24u * cs_stride;
            const char *src = (const char *)(data + (size_t)CS_STATUSBAR * CLASSIC_SAVE_CS_STRIDE);
            char *dst = out_configstrings_base + (size_t)CS_STATUSBAR * cs_stride;
            memset(dst, 0, dst_cap);
            size_t slen = Q_strnlen(src, min(src_cap, dst_cap) - 1u);
            if (slen > 0)
                memcpy(dst, src, slen);
            i = (size_t)CS_STATUSBAR + 23u;
            continue;
        }
        const char *src = (const char *)(data + i * CLASSIC_SAVE_CS_STRIDE);
        size_t slen = Q_strnlen(src, CLASSIC_SAVE_CS_STRIDE - 1);
        Q_strnlcpy(out_configstrings_base + i * cs_stride, src, slen, cs_stride);
    }

    memset(out_portalbits, 0, CLASSIC_SAVE_PORTAL_BYTES);
    const byte *portal_in = data + CLASSIC_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE;
    for (size_t i = 0; i < CLASSIC_SAVE_MAX_PORTALS; i++) {
        uint32_t open = RL32(portal_in + i * 4);
        if (open > 1u)
            return false; /* corrupt boolean portal state */
        if (open)
            Q_SetBit(out_portalbits, i);
    }

    return true;
}

bool SV_Heretic2Save_ParseServer(const byte *data, size_t len, h2_server_save_t *out)
{
    if (!data || !out)
        return false;
    memset(out, 0, sizeof(*out));

    if (len < H2_SAVE_HEADER_SIZE)
        return false;

    size_t rem = len - H2_SAVE_HEADER_SIZE;
    if ((rem % CLASSIC_SAVE_CVAR_PAIR_SIZE) != 0)
        return false;

    size_t num_cvars = rem / CLASSIC_SAVE_CVAR_PAIR_SIZE;
    if (num_cvars > CLASSIC_SAVE_MAX_CVARS)
        return false;

    const byte *comment_field = data;
    const byte *mapcmd_field  = data + H2_SAVE_COMMENT_SIZE;

    if (!is_valid_nul_terminated_field(comment_field, H2_SAVE_COMMENT_SIZE, false))
        return false;
    if (!is_valid_nul_terminated_field(mapcmd_field, CLASSIC_SAVE_MAPCMD_SIZE, true))
        return false;

    Q_strlcpy(out->comment, (const char *)comment_field, sizeof(out->comment));
    Q_strlcpy(out->mapcmd, (const char *)mapcmd_field, sizeof(out->mapcmd));
    out->is_autosave = (strncmp(out->comment, "ENTERING ", 9) == 0);

    const byte *cursor = data + H2_SAVE_HEADER_SIZE;
    for (size_t i = 0; i < num_cvars; i++) {
        const byte *cname = cursor;
        const byte *cval  = cursor + CLASSIC_SAVE_CVAR_NAME_SIZE;
        cursor += CLASSIC_SAVE_CVAR_PAIR_SIZE;

        if (!is_valid_nul_terminated_field(cname, CLASSIC_SAVE_CVAR_NAME_SIZE, true))
            return false;
        if (!is_valid_nul_terminated_field(cval, CLASSIC_SAVE_CVAR_VAL_SIZE, false))
            return false;

        Q_strlcpy(out->cvars[i].name, (const char *)cname, sizeof(out->cvars[i].name));
        Q_strlcpy(out->cvars[i].value, (const char *)cval, sizeof(out->cvars[i].value));
    }

    out->num_cvars = num_cvars;
    return true;
}

size_t SV_Heretic2Save_WriteServer(const h2_server_save_t *in, byte *out, size_t capacity)
{
    if (!in || !out || !in->mapcmd[0] || in->num_cvars > CLASSIC_SAVE_MAX_CVARS)
        return 0;

    size_t needed = H2_SAVE_HEADER_SIZE + in->num_cvars * CLASSIC_SAVE_CVAR_PAIR_SIZE;
    if (capacity < needed)
        return 0;

    memset(out, 0, needed);
    Q_strlcpy((char *)out, in->comment, H2_SAVE_COMMENT_SIZE);
    Q_strlcpy((char *)(out + H2_SAVE_COMMENT_SIZE), in->mapcmd, CLASSIC_SAVE_MAPCMD_SIZE);

    byte *cursor = out + H2_SAVE_HEADER_SIZE;
    for (size_t i = 0; i < in->num_cvars; i++) {
        Q_strlcpy((char *)cursor, in->cvars[i].name, CLASSIC_SAVE_CVAR_NAME_SIZE);
        Q_strlcpy((char *)(cursor + CLASSIC_SAVE_CVAR_NAME_SIZE), in->cvars[i].value, CLASSIC_SAVE_CVAR_VAL_SIZE);
        cursor += CLASSIC_SAVE_CVAR_PAIR_SIZE;
    }

    return needed;
}

bool SV_Heretic2Save_WriteLevelHeader(const char *configstrings_base, size_t num_configstrings,
                                      size_t cs_stride,
                                      const byte *portalbits, size_t portal_bytes,
                                      byte *out, size_t out_size)
{
    if (!configstrings_base || cs_stride == 0 || !out || out_size < H2_SAVE_SV2_SIZE)
        return false;

    memset(out, 0, H2_SAVE_SV2_SIZE);

    size_t cs_count = min(num_configstrings, (size_t)H2_SAVE_MAX_CONFIGSTRINGS);
    for (size_t i = 0; i < cs_count; i++) {
        const char *src = configstrings_base + i * cs_stride;
        if (i == 6 && cs_stride == CLASSIC_SAVE_CS_STRIDE && cs_count >= 30) {
            /* Heretic II statusbar spans 24 contiguous 64-byte configstring slots (6..29). */
            size_t sb_cap = 24u * CLASSIC_SAVE_CS_STRIDE;
            size_t slen = Q_strnlen(src, sb_cap - 1u);
            if (slen > 0)
                memcpy(out + 6u * CLASSIC_SAVE_CS_STRIDE, src, slen);
            i = 29;
            continue;
        }
        if (src[0]) {
            size_t slen = Q_strnlen(src, min(cs_stride - 1, (size_t)(CLASSIC_SAVE_CS_STRIDE - 1)));
            memcpy(out + i * CLASSIC_SAVE_CS_STRIDE, src, slen);
        }
    }

    byte *portal_out = out + H2_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE;
    if (portalbits && portal_bytes > 0) {
        size_t max_portals = min(portal_bytes * 8, (size_t)CLASSIC_SAVE_MAX_PORTALS);
        for (size_t i = 0; i < max_portals; i++) {
            uint32_t open = Q_IsBitSet(portalbits, i) ? 1u : 0u;
            WL32(portal_out + i * 4, open);
        }
    }

    return true;
}

bool SV_Heretic2Save_ParseLevelHeader(const byte *data, size_t len,
                                      char *out_configstrings_base, size_t num_configstrings,
                                      size_t cs_stride,
                                      byte *out_portalbits, size_t portalbits_capacity)
{
    if (!data || !out_configstrings_base || !out_portalbits ||
        len != H2_SAVE_SV2_SIZE || cs_stride == 0 ||
        portalbits_capacity < CLASSIC_SAVE_PORTAL_BYTES)
        return false;

    size_t cs_count = min(num_configstrings, (size_t)H2_SAVE_MAX_CONFIGSTRINGS);
    for (size_t i = 0; i < cs_count; i++) {
        if (i == 6 && cs_stride == CLASSIC_SAVE_CS_STRIDE && cs_count >= 30) {
            /* Heretic II statusbar spans 24 contiguous 64-byte configstring slots (6..29). */
            size_t sb_cap = 24u * CLASSIC_SAVE_CS_STRIDE;
            const char *src = (const char *)(data + 6u * CLASSIC_SAVE_CS_STRIDE);
            char *dst = out_configstrings_base + 6u * cs_stride;
            memset(dst, 0, sb_cap);
            size_t slen = Q_strnlen(src, sb_cap - 1u);
            if (slen > 0)
                memcpy(dst, src, slen);
            i = 29;
            continue;
        }
        const char *src = (const char *)(data + i * CLASSIC_SAVE_CS_STRIDE);
        size_t slen = Q_strnlen(src, CLASSIC_SAVE_CS_STRIDE - 1);
        Q_strnlcpy(out_configstrings_base + i * cs_stride, src, slen, cs_stride);
    }

    memset(out_portalbits, 0, CLASSIC_SAVE_PORTAL_BYTES);
    const byte *portal_in = data + H2_SAVE_MAX_CONFIGSTRINGS * CLASSIC_SAVE_CS_STRIDE;
    for (size_t i = 0; i < CLASSIC_SAVE_MAX_PORTALS; i++) {
        uint32_t open = RL32(portal_in + i * 4);
        if (open > 1u)
            return false;
        if (open)
            Q_SetBit(out_portalbits, i);
    }

    return true;
}
