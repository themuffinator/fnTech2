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

#include "shared/shared.h"
#include "common/common.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "format/sin.h"

#include <ctype.h>
#include <string.h>

#define SIN_SWL_MAX_DIM 4096u

bool Sin_ParseSWLHeader(const byte *rawdata, size_t rawlen, sin_swl_info_t *out_info)
{
    if (!rawdata || rawlen < SIN_SWL_HEADER_SIZE || !out_info)
        return false;

    memset(out_info, 0, sizeof(*out_info));

    size_t nlen = Q_strnlen((const char *)rawdata, SIN_SWL_NAME_LEN - 1);
    memcpy(out_info->name, rawdata, nlen);
    out_info->name[nlen] = '\0';

    uint32_t w = RL32(rawdata + 64);
    uint32_t h = RL32(rawdata + 68);
    if (w < 1 || h < 1 || w > SIN_SWL_MAX_DIM || h > SIN_SWL_MAX_DIM)
        return false;

    uint32_t offsets[SIN_SWL_MIPLEVELS];
    for (int i = 0; i < SIN_SWL_MIPLEVELS; i++)
        offsets[i] = RL32(rawdata + SIN_SWL_OFFSETS_OFS + (size_t)i * 4);

    if (offsets[0] < SIN_SWL_HEADER_SIZE || offsets[0] >= rawlen)
        return false;

    uint64_t mip0_bytes = (uint64_t)w * (uint64_t)h;
    if ((uint64_t)offsets[0] + mip0_bytes > rawlen)
        return false;

    out_info->width = w;
    out_info->height = h;
    for (int i = 0; i < SIN_SWL_MIPLEVELS; i++)
        out_info->offsets[i] = offsets[i];

    size_t alen = Q_strnlen((const char *)(rawdata + SIN_SWL_ANIMNAME_OFS), SIN_SWL_NAME_LEN - 1);
    memcpy(out_info->animname, rawdata + SIN_SWL_ANIMNAME_OFS, alen);
    out_info->animname[alen] = '\0';

    const byte *p = rawdata + SIN_SWL_PROPS_OFS;
    out_info->flags        = RL32(p + 0);
    out_info->contents     = RL32(p + 4);
    out_info->value        = RL32(p + 8);
    out_info->animtime     = LongToFloat(RL32(p + 12));
    out_info->nonlit       = LongToFloat(RL32(p + 16));
    out_info->translucence = LongToFloat(RL32(p + 28));
    out_info->friction     = LongToFloat(RL32(p + 32));
    out_info->restitution  = LongToFloat(RL32(p + 36));
    out_info->trans_mag    = LongToFloat(RL32(p + 40));
    out_info->color[0]     = LongToFloat(RL32(p + 44));
    out_info->color[1]     = LongToFloat(RL32(p + 48));
    out_info->color[2]     = LongToFloat(RL32(p + 52));

    const byte *pal = rawdata + SIN_SWL_PALETTE_OFS;
    bool has_magenta = false;
    for (int i = 0; i < 256; i++) {
        const byte *c = pal + (size_t)i * 4u;
        if (c[0] == 255 && c[1] == 0 && c[2] == 255) {
            has_magenta = true;
            break;
        }
    }
    out_info->has_alpha = has_magenta || ((out_info->flags & SIN_SWL_FLAG_MASKED) != 0u);

    return true;
}

bool Sin_DecodeSWL(const byte *rawdata, size_t rawlen, sin_swl_info_t *out_info, byte **out_rgba)
{
    sin_swl_info_t local_info;
    sin_swl_info_t *info = out_info ? out_info : &local_info;

    if (!out_rgba)
        return false;
    *out_rgba = NULL;

    if (!Sin_ParseSWLHeader(rawdata, rawlen, info))
        return false;

    const uint32_t w = info->width;
    const uint32_t h = info->height;
    const size_t pixels = (size_t)w * (size_t)h;
    if (pixels > SIZE_MAX / 4u)
        return false;

    byte *rgba = Z_Malloc(pixels * 4u);
    if (!rgba)
        return false;

    const byte *pal = rawdata + SIN_SWL_PALETTE_OFS;
    const byte *src = rawdata + info->offsets[0];

    bool is_key[256];
    bool any_magenta = false;
    for (int i = 0; i < 256; i++) {
        const byte *c = pal + (size_t)i * 4u;
        is_key[i] = (c[0] == 255 && c[1] == 0 && c[2] == 255);
        if (is_key[i])
            any_magenta = true;
    }
    if (!any_magenta && (info->flags & SIN_SWL_FLAG_MASKED))
        is_key[255] = true;

    bool saw_alpha = false;

    for (uint32_t y = 0; y < h; y++) {
        for (uint32_t x = 0; x < w; x++) {
            size_t idx = (size_t)y * w + x;
            byte p = src[idx];
            byte *dst = rgba + idx * 4u;

            if (is_key[p]) {
                saw_alpha = true;
                // Sample a non-transparent neighbor to eliminate dark/magenta fringes under bilinear filtering.
                int nb = -1;
                if (y > 0 && !is_key[src[idx - w]])
                    nb = src[idx - w];
                else if (y + 1 < h && !is_key[src[idx + w]])
                    nb = src[idx + w];
                else if (x > 0 && !is_key[src[idx - 1]])
                    nb = src[idx - 1];
                else if (x + 1 < w && !is_key[src[idx + 1]])
                    nb = src[idx + 1];

                if (nb >= 0) {
                    const byte *c = pal + (size_t)nb * 4u;
                    dst[0] = c[0];
                    dst[1] = c[1];
                    dst[2] = c[2];
                } else {
                    dst[0] = 0;
                    dst[1] = 0;
                    dst[2] = 0;
                }
                dst[3] = 0;
            } else {
                const byte *c = pal + (size_t)p * 4u;
                dst[0] = c[0];
                dst[1] = c[1];
                dst[2] = c[2];
                dst[3] = 255;
            }
        }
    }

    info->has_alpha = saw_alpha;
    *out_rgba = rgba;
    return true;
}

bool Sin_GetSWLDimensions(const char *path_or_stem, int *out_width, int *out_height)
{
    if (!path_or_stem || !path_or_stem[0] || !out_width || !out_height)
        return false;

    char path[MAX_QPATH];
    if (Q_strlcpy(path, path_or_stem, sizeof(path)) >= sizeof(path))
        return false;

    char *ext = COM_FileExtension(path);
    if (ext && *ext) {
        size_t base_len = (size_t)(ext - path);
        if (base_len + 4 >= sizeof(path))
            return false;
        memcpy(path + base_len, ".swl", 5);
    } else if (Q_strlcat(path, ".swl", sizeof(path)) >= sizeof(path)) {
        return false;
    }

    qhandle_t f = 0;
    FS_OpenFile(path, &f, FS_MODE_READ | FS_FLAG_LOADFILE);
    if (!f)
        return false;

    byte hdr[72];
    int rd = FS_Read(hdr, sizeof(hdr), f);
    FS_CloseFile(f);
    if (rd != (int)sizeof(hdr))
        return false;

    uint32_t w = RL32(hdr + 64);
    uint32_t h = RL32(hdr + 68);
    if (w < 1 || h < 1 || w > SIN_SWL_MAX_DIM || h > SIN_SWL_MAX_DIM)
        return false;

    *out_width = (int)w;
    *out_height = (int)h;
    return true;
}

void Sin_ResolveModelPath(const char *name, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!name || !name[0])
        return;

    if (name[0] == '*' || !Q_strncasecmp(name, "models/", 7) ||
        !Q_strncasecmp(name, "sprites/", 8) || strchr(name, '/') || strchr(name, '\\')) {
        Q_strlcpy(out, name, out_size);
    } else {
        const char *ext = COM_FileExtension(name);
        if (ext && !Q_stricmp(ext, ".spr"))
            Q_concat(out, out_size, "sprites/", name);
        else
            Q_concat(out, out_size, "models/", name);
    }
    FS_NormalizePath(out);
}

void Sin_ResolveSpritePath(const char *name, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!name || !name[0])
        return;

    if (!Q_strncasecmp(name, "sprites/", 8) || strchr(name, '/') || strchr(name, '\\'))
        Q_strlcpy(out, name, out_size);
    else
        Q_concat(out, out_size, "sprites/", name);
    FS_NormalizePath(out);
}

static bool sin_next_line_token(const char **cursor, char *tok, size_t tok_size)
{
    const char *p = *cursor;
    while (*p == ' ' || *p == '\t')
        p++;
    if (!*p || *p == '\r' || *p == '\n') {
        *cursor = p;
        return false;
    }
    if (p[0] == '/' && p[1] == '/') {
        while (*p && *p != '\r' && *p != '\n')
            p++;
        *cursor = p;
        return false;
    }

    size_t len = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && *p != '\r' && *p != '\n') {
            if (len + 1 < tok_size)
                tok[len++] = *p;
            p++;
        }
        if (*p == '"')
            p++;
    } else {
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n') {
            if (p[0] == '/' && p[1] == '/')
                break;
            if (len + 1 < tok_size)
                tok[len++] = *p;
            p++;
        }
    }
    tok[len] = '\0';
    *cursor = p;
    return len > 0;
}

bool Sin_ParseSpriteText(const byte *raw, size_t len, sin_sprite_data_t *out_sprite)
{
    if (!raw || len < 4 || !out_sprite)
        return false;
    if (memcmp(raw, "SPRT", 4) != 0)
        return false;

    memset(out_sprite, 0, sizeof(*out_sprite));
    out_sprite->scale = 1.0f;

    char *copy = Z_Malloc(len + 1);
    memcpy(copy, raw, len);
    copy[len] = '\0';

    const char *p = copy;
    // Skip first line ("SPRT")
    while (*p && *p != '\n')
        p++;
    if (*p == '\n')
        p++;

    while (*p) {
        char tok[MAX_QPATH];
        if (sin_next_line_token(&p, tok, sizeof(tok))) {
            if (!Q_stricmp(tok, "path")) {
                char val[MAX_QPATH];
                if (sin_next_line_token(&p, val, sizeof(val))) {
                    Q_strlcpy(out_sprite->path, val, sizeof(out_sprite->path));
                    FS_NormalizePath(out_sprite->path);
                }
            } else if (!Q_stricmp(tok, "scale")) {
                char val[64];
                if (sin_next_line_token(&p, val, sizeof(val))) {
                    float s = (float)atof(val);
                    if (s > 0.0f && s < 1000.0f)
                        out_sprite->scale = s;
                }
            } else if (!Q_stricmp(tok, "type")) {
                char val[64];
                if (sin_next_line_token(&p, val, sizeof(val))) {
                    if (!Q_stricmp(val, "parallel_oriented"))
                        out_sprite->type = 1;
                    else if (!Q_stricmp(val, "oriented"))
                        out_sprite->type = 2;
                    else
                        out_sprite->type = 0;
                }
            } else if (!Q_stricmp(tok, "glow")) {
                out_sprite->glow = true;
            } else if (!Q_stricmp(tok, "decal")) {
                out_sprite->decal = true;
            } else if (!Q_stricmp(tok, "worldlit")) {
                out_sprite->worldlit = true;
            } else if (!Q_stricmp(tok, "soft") || !Q_stricmp(tok, "additive") ||
                       !Q_stricmp(tok, "alphatest") || !Q_stricmp(tok, "nodraw")) {
                // Known sprite modifiers (consume optional argument on line)
            } else {
                const char *ext = COM_FileExtension(tok);
                if (ext && (!Q_stricmp(ext, ".tga") || !Q_stricmp(ext, ".pcx") ||
                            !Q_stricmp(ext, ".swl") || !Q_stricmp(ext, ".png") ||
                            !Q_stricmp(ext, ".dds"))) {
                    if (out_sprite->num_frames < SIN_SPRITE_MAX_FRAMES) {
                        char full[MAX_QPATH];
                        if (out_sprite->path[0] && !strchr(tok, '/') && !strchr(tok, '\\'))
                            Q_concat(full, sizeof(full), out_sprite->path, "/", tok);
                        else
                            Q_strlcpy(full, tok, sizeof(full));
                        FS_NormalizePath(full);
                        Q_strlcpy(out_sprite->frames[out_sprite->num_frames++], full,
                                  sizeof(out_sprite->frames[0]));
                    }
                }
            }
        }
        while (*p && *p != '\n')
            p++;
        if (*p == '\n')
            p++;
    }

    Z_Free(copy);
    return out_sprite->num_frames > 0;
}

int Sin_MusicMoodFromName(const char *name)
{
    static const char *const mood_names[SIN_MUSIC_MAX_MOODS] = {
        "none", "normal", "action", "suspense",
        "mystery", "success", "failure", "surprise",
        "special", "aux1", "aux2", "aux3",
        "aux4", "aux5", "aux6", "aux7"
    };
    if (!name || !name[0])
        return 0;
    for (int i = 0; i < SIN_MUSIC_MAX_MOODS; i++) {
        if (!Q_stricmp(name, mood_names[i]))
            return i;
    }
    return -1;
}

bool Sin_ParseMusicScript(const char *text, size_t len, sin_music_script_t *out_script)
{
    if (!text || !len || !out_script)
        return false;

    memset(out_script, 0, sizeof(*out_script));
    for (int i = 0; i < SIN_MUSIC_MAX_MOODS; i++)
        out_script->moods[i].volume = 1.0f;

    char *copy = Z_Malloc(len + 1);
    memcpy(copy, text, len);
    copy[len] = '\0';

    bool any_track = false;
    const char *p = copy;
    while (*p) {
        char tok[MAX_QPATH];
        if (sin_next_line_token(&p, tok, sizeof(tok))) {
            if (!Q_stricmp(tok, "path")) {
                char val[MAX_QPATH];
                if (sin_next_line_token(&p, val, sizeof(val))) {
                    Q_strlcpy(out_script->base_path, val, sizeof(out_script->base_path));
                    FS_NormalizePath(out_script->base_path);
                }
            } else if (tok[0] == '!') {
                int mood = Sin_MusicMoodFromName(tok + 1);
                if (mood > 0 && mood < SIN_MUSIC_MAX_MOODS) {
                    char attr[64];
                    while (sin_next_line_token(&p, attr, sizeof(attr))) {
                        if (!Q_stricmp(attr, "loop"))
                            out_script->moods[mood].loop = true;
                        else if (!Q_stricmp(attr, "interrupt"))
                            out_script->moods[mood].interrupt = true;
                        else if (!Q_stricmp(attr, "restart"))
                            out_script->moods[mood].restart = true;
                        else if (!Q_stricmp(attr, "volume")) {
                            char vstr[32];
                            if (sin_next_line_token(&p, vstr, sizeof(vstr)))
                                out_script->moods[mood].volume = Q_clipf((float)atof(vstr), 0.0f, 1.0f);
                        }
                    }
                }
            } else {
                int mood = Sin_MusicMoodFromName(tok);
                if (mood > 0 && mood < SIN_MUSIC_MAX_MOODS) {
                    char file[MAX_QPATH];
                    if (sin_next_line_token(&p, file, sizeof(file))) {
                        char full[MAX_QPATH];
                        if (out_script->base_path[0] && !strchr(file, '/') && !strchr(file, '\\'))
                            Q_concat(full, sizeof(full), out_script->base_path, "/", file);
                        else
                            Q_strlcpy(full, file, sizeof(full));
                        FS_NormalizePath(full);
                        Q_strlcpy(out_script->moods[mood].path, full,
                                  sizeof(out_script->moods[mood].path));
                        any_track = true;
                    }
                }
            }
        }
        while (*p && *p != '\n')
            p++;
        if (*p == '\n')
            p++;
    }

    Z_Free(copy);
    return any_track;
}

bool Sin_LoadMusicScript(const char *soundtrack_name, sin_music_script_t *out_script)
{
    if (!soundtrack_name || !soundtrack_name[0] || !out_script)
        return false;

    char path[MAX_QPATH];
    if (strchr(soundtrack_name, '/') || strchr(soundtrack_name, '\\'))
        Q_strlcpy(path, soundtrack_name, sizeof(path));
    else
        Q_concat(path, sizeof(path), "music/", soundtrack_name);
    COM_DefaultExtension(path, ".mus", sizeof(path));
    FS_NormalizePath(path);

    char *buf = NULL;
    int len = FS_LoadFile(path, (void **)&buf);
    if (len <= 0 || !buf) {
        if (buf)
            FS_FreeFile(buf);
        return false;
    }

    bool ok = Sin_ParseMusicScript(buf, (size_t)len, out_script);
    FS_FreeFile(buf);
    return ok;
}
