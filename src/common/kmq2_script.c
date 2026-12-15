/*
===========================================================================
Copyright (C) 2001-2026 Knightmare (KMQuake2)
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#include "common/kmq2_script.h"
#ifndef KMQ2_SCRIPT_NO_FS
#include "common/files.h"
#include "common/zone.h"
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

void Kmq2Script_InitMaterial(kmq2_skin_script_t *mat)
{
    if (!mat)
        return;
    memset(mat, 0, sizeof(*mat));
    mat->alpha = 1.0f;
    mat->detail_scale[0] = 4.0f;
    mat->detail_scale[1] = 4.0f;
}

void Kmq2Script_NormalizeTexName(const char *raw, char *out, size_t out_size)
{
    if (!out || !out_size)
        return;
    out[0] = '\0';
    if (!raw || !raw[0])
        return;

    char tmp[MAX_QPATH];
    size_t len = 0;
    for (const char *p = raw; *p && len + 1 < sizeof(tmp); p++) {
        char c = (*p == '\\') ? '/' : (char)tolower((unsigned char)*p);
        if (c == '/' && len == 0)
            continue;
        tmp[len++] = c;
    }
    tmp[len] = '\0';

    const char *start = tmp;
    if (!strncmp(start, "textures/", 9))
        start += 9;

    Q_strlcpy(out, start, out_size);

    char *dot = strrchr(out, '.');
    if (dot && (!strcmp(dot, ".wal") || !strcmp(dot, ".tga") || !strcmp(dot, ".png") ||
                !strcmp(dot, ".jpg") || !strcmp(dot, ".pcx") || !strcmp(dot, ".swl") ||
                !strcmp(dot, ".m8")  || !strcmp(dot, ".m32"))) {
        *dot = '\0';
    }
}

static void skip_ws_and_comments(const char **pp)
{
    const char *p = *pp;
    while (*p) {
        while (*p && (unsigned char)*p <= ' ')
            p++;
        if (p[0] == '/' && p[1] == '/') {
            p += 2;
            while (*p && *p != '\n')
                p++;
            continue;
        }
        if (p[0] == '/' && p[1] == '*') {
            p += 2;
            while (*p && !(p[0] == '*' && p[1] == '/'))
                p++;
            if (p[0] == '*' && p[1] == '/')
                p += 2;
            continue;
        }
        break;
    }
    *pp = p;
}

static bool next_token_on_line(const char **pp, char *out, size_t out_size)
{
    const char *p = *pp;
    while (*p && *p != '\n' && *p != '\r' && (unsigned char)*p <= ' ')
        p++;
    if (!*p || *p == '\n' || *p == '\r') {
        *pp = p;
        return false;
    }
    if (p[0] == '/' && p[1] == '/') {
        while (*p && *p != '\n')
            p++;
        *pp = p;
        return false;
    }

    size_t len = 0;
    if (*p == '"') {
        p++;
        while (*p && *p != '"' && *p != '\n' && *p != '\r') {
            if (len + 1 < out_size)
                out[len++] = *p;
            p++;
        }
        if (*p == '"')
            p++;
    } else if (*p == '{' || *p == '}') {
        if (len + 1 < out_size)
            out[len++] = *p;
        p++;
    } else {
        while (*p && (unsigned char)*p > ' ' && *p != '{' && *p != '}') {
            if (p[0] == '/' && (p[1] == '/' || p[1] == '*'))
                break;
            if (len + 1 < out_size)
                out[len++] = *p;
            p++;
        }
    }

    out[len] = '\0';
    *pp = p;
    return len > 0;
}

static bool next_token(const char **pp, char *out, size_t out_size)
{
    skip_ws_and_comments(pp);
    return next_token_on_line(pp, out, out_size);
}

static kmq2_wave_type_t parse_wave_type(const char *s)
{
    if (!Q_stricmp(s, "sin"))             return KMQ2_WAVE_SIN;
    if (!Q_stricmp(s, "triangle"))        return KMQ2_WAVE_TRIANGLE;
    if (!Q_stricmp(s, "square"))          return KMQ2_WAVE_SQUARE;
    if (!Q_stricmp(s, "sawtooth"))        return KMQ2_WAVE_SAWTOOTH;
    if (!Q_stricmp(s, "inversesawtooth")) return KMQ2_WAVE_INVERSESAWTOOTH;
    if (!Q_stricmp(s, "noise"))           return KMQ2_WAVE_NOISE;
    return KMQ2_WAVE_NONE;
}

static int parse_section_skin(const char *header, const char *mesh_name)
{
    if (!header || !header[0])
        return -1;

    const char *dot = strrchr(header, '.');
    if (dot) {
        size_t prefix_len = (size_t)(dot - header);
        const char *expected = (mesh_name && mesh_name[0]) ? mesh_name : "md2mesh";
        bool match = (strlen(expected) == prefix_len && !Q_strncasecmp(header, expected, prefix_len)) ||
                     (prefix_len == 7 && !Q_strncasecmp(header, "md2mesh", 7));
        if (!match)
            return -1;

        const char *num = dot + 1;
        if (!isdigit((unsigned char)*num))
            return -1;
        int idx = atoi(num);
        return (idx >= 0 && idx < KMQ2_MAX_SCRIPT_SKINS) ? idx : -1;
    }

    if (isdigit((unsigned char)header[0])) {
        int idx = atoi(header);
        return (idx >= 0 && idx < KMQ2_MAX_SCRIPT_SKINS) ? idx : -1;
    }

    if (!Q_stricmp(header, "md2mesh") || (mesh_name && !Q_stricmp(header, mesh_name)))
        return 0;

    return -1;
}

static void parse_stage_block_r(const char **pp, kmq2_skin_script_t *skin, int depth)
{
    if (depth >= 16)
        return;
    char tok[MAX_QPATH];
    char arg[MAX_QPATH];
    char stage_map[MAX_QPATH] = "";
    bool stage_is_add = false;
    bool stage_is_detail = false;
    bool stage_is_env = false;

    while (next_token(pp, tok, sizeof(tok))) {
        if (!strcmp(tok, "}"))
            break;
        if (!strcmp(tok, "{")) {
            parse_stage_block_r(pp, NULL, depth + 1);
            continue;
        }
        if (!skin) {
            while (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!strcmp(arg, "}"))
                    return;
            }
            continue;
        }

        if (!Q_stricmp(tok, "map") || !Q_stricmp(tok, "clampmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!Q_stricmp(arg, "$lightmap")) {
                    skin->lightmap = true;
                } else {
                    Q_strlcpy(stage_map, arg, sizeof(stage_map));
                }
            }
        } else if (!Q_stricmp(tok, "animmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                float freq = (float)atof(arg);
                if (freq <= 0.0f)
                    freq = 1.0f;
                skin->anim_freq = freq;
                skin->anim_count = 0;
                while (skin->anim_count < KMQ2_SCRIPT_MAX_ANIM_FRAMES &&
                       next_token_on_line(pp, arg, sizeof(arg))) {
                    if (!strcmp(arg, "}"))
                        goto finish_stage;
                    Q_strlcpy(skin->anim_images[skin->anim_count++], arg, MAX_QPATH);
                }
            }
        } else if (!Q_stricmp(tok, "blendfunc")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!Q_stricmp(arg, "add")) {
                    stage_is_add = true;
                } else if (!Q_stricmp(arg, "gl_dst_color")) {
                    char dst[MAX_QPATH];
                    if (next_token_on_line(pp, dst, sizeof(dst)) && !Q_stricmp(dst, "gl_src_color"))
                        stage_is_detail = true;
                } else if (!Q_stricmp(arg, "blend")) {
                    skin->blend_alpha = true;
                } else {
                    char dst[MAX_QPATH];
                    if (next_token_on_line(pp, dst, sizeof(dst))) {
                        if (!Q_stricmp(dst, "gl_one"))
                            stage_is_add = true;
                        else
                            skin->blend_alpha = true;
                    }
                }
            }
        } else if (!Q_stricmp(tok, "tcgen")) {
            if (next_token_on_line(pp, arg, sizeof(arg)) && !Q_stricmp(arg, "environment")) {
                stage_is_env = true;
                if (skin->envmap <= 0.0f)
                    skin->envmap = 0.5f;
            }
        } else if (!Q_stricmp(tok, "alphafunc")) {
            skin->alphatest = true;
        } else if (!Q_stricmp(tok, "tcmod")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!Q_stricmp(arg, "scroll")) {
                    char a0[32], a1[32];
                    if (next_token_on_line(pp, a0, sizeof(a0)) &&
                        next_token_on_line(pp, a1, sizeof(a1))) {
                        skin->has_tcmod_scroll = true;
                        skin->tcmod_scroll[0] = (float)atof(a0);
                        skin->tcmod_scroll[1] = (float)atof(a1);
                    }
                } else if (!Q_stricmp(arg, "turb")) {
                    char a0[32], a1[32], a2[32], a3[32];
                    if (next_token_on_line(pp, a0, sizeof(a0)) &&
                        next_token_on_line(pp, a1, sizeof(a1)) &&
                        next_token_on_line(pp, a2, sizeof(a2)) &&
                        next_token_on_line(pp, a3, sizeof(a3))) {
                        skin->has_tcmod_turb = true;
                        skin->tcmod_turb[0] = (float)atof(a0);
                        skin->tcmod_turb[1] = (float)atof(a1);
                        skin->tcmod_turb[2] = (float)atof(a2);
                        skin->tcmod_turb[3] = (float)atof(a3);
                    }
                } else if (!Q_stricmp(arg, "rotate")) {
                    char a0[32];
                    if (next_token_on_line(pp, a0, sizeof(a0))) {
                        skin->has_tcmod_rotate = true;
                        skin->tcmod_rotate = (float)atof(a0);
                    }
                } else if (!Q_stricmp(arg, "scale")) {
                    char a0[32], a1[32];
                    if (next_token_on_line(pp, a0, sizeof(a0)) &&
                        next_token_on_line(pp, a1, sizeof(a1))) {
                        skin->has_tcmod_scale = true;
                        skin->tcmod_scale[0] = (float)atof(a0);
                        skin->tcmod_scale[1] = (float)atof(a1);
                        if (stage_is_detail) {
                            skin->detail_scale[0] = skin->tcmod_scale[0];
                            skin->detail_scale[1] = skin->tcmod_scale[1];
                        }
                    }
                }
            }
        } else if (!Q_stricmp(tok, "detail")) {
            stage_is_detail = true;
        }

        while (next_token_on_line(pp, arg, sizeof(arg))) {
            if (!strcmp(arg, "}"))
                goto finish_stage;
        }
    }

finish_stage:
    if (skin && stage_map[0]) {
        if (stage_is_detail && !skin->detail_image[0]) {
            Q_strlcpy(skin->detail_image, stage_map, sizeof(skin->detail_image));
        } else if (stage_is_add && !stage_is_env && !skin->glow_image[0]) {
            Q_strlcpy(skin->glow_image, stage_map, sizeof(skin->glow_image));
        }
    }
}

static void parse_stage_block(const char **pp, kmq2_skin_script_t *skin)
{
    parse_stage_block_r(pp, skin, 0);
}

static void parse_skin_block(const char **pp, kmq2_skin_script_t *skin)
{
    char tok[MAX_QPATH];
    char arg[MAX_QPATH];

    while (next_token(pp, tok, sizeof(tok))) {
        if (!strcmp(tok, "}"))
            return;

        if (!strcmp(tok, "{")) {
            parse_stage_block(pp, skin);
            continue;
        }

        if (!skin) {
            while (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!strcmp(arg, "}"))
                    return;
            }
            continue;
        }

        if (!Q_stricmp(tok, "twosided")) {
            skin->twosided = true;
        } else if (!Q_stricmp(tok, "cull")) {
            if (next_token_on_line(pp, arg, sizeof(arg)) &&
                (!Q_stricmp(arg, "none") || !Q_stricmp(arg, "disable") || !Q_stricmp(arg, "twosided"))) {
                skin->twosided = true;
            }
        } else if (!Q_stricmp(tok, "alphatest") || !Q_stricmp(tok, "alphafunc")) {
            skin->alphatest = true;
        } else if (!Q_stricmp(tok, "fullbright")) {
            skin->fullbright = true;
        } else if (!Q_stricmp(tok, "nodraw")) {
            skin->nodraw = true;
        } else if (!Q_stricmp(tok, "noshadow")) {
            skin->noshadow = true;
        } else if (!Q_stricmp(tok, "nodiffuse")) {
            skin->nodiffuse = true;
        } else if (!Q_stricmp(tok, "lightmap") || !Q_stricmp(tok, "lightmapped")) {
            skin->lightmap = true;
        } else if (!Q_stricmp(tok, "mirror") || !Q_stricmp(tok, "reflect")) {
            skin->mirror = true;
        } else if (!Q_stricmp(tok, "portal")) {
            skin->portal = true;
        } else if (!Q_stricmp(tok, "camera") || !Q_stricmp(tok, "camera_target")) {
            char arg[64];
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->camera_target, arg, sizeof(skin->camera_target));
            }
        } else if (!Q_stricmp(tok, "warp")) {
            skin->has_tcmod_turb = true;
            skin->tcmod_turb[0] = 0.0f;
            skin->tcmod_turb[1] = 0.0625f;
            skin->tcmod_turb[2] = 0.0f;
            skin->tcmod_turb[3] = 1.0f;
        } else if (!Q_stricmp(tok, "envmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg)))
                skin->envmap = Q_clipf((float)atof(arg), 0.0f, 1.0f);
            else
                skin->envmap = 0.5f;
        } else if (!Q_stricmp(tok, "trans") || !Q_stricmp(tok, "alpha")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->alpha = Q_clipf((float)atof(arg), 0.0f, 1.0f);
                if (skin->alpha < 1.0f)
                    skin->blend_alpha = true;
            }
        } else if (!Q_stricmp(tok, "blendfunc")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!Q_stricmp(arg, "add")) {
                    skin->blend_add = true;
                    skin->blend_alpha = false;
                } else if (!Q_stricmp(arg, "blend") || !Q_stricmp(arg, "filter")) {
                    skin->blend_alpha = true;
                    skin->blend_add = false;
                } else {
                    char dst[MAX_QPATH];
                    if (next_token_on_line(pp, dst, sizeof(dst))) {
                        if (!Q_stricmp(dst, "gl_one")) {
                            skin->blend_add = true;
                            skin->blend_alpha = false;
                        } else {
                            skin->blend_alpha = true;
                            skin->blend_add = false;
                        }
                    }
                }
            }
        } else if (!Q_stricmp(tok, "animmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                float freq = (float)atof(arg);
                if (freq <= 0.0f)
                    freq = 1.0f;
                skin->anim_freq = freq;
                skin->anim_count = 0;
                while (skin->anim_count < KMQ2_SCRIPT_MAX_ANIM_FRAMES &&
                       next_token_on_line(pp, arg, sizeof(arg))) {
                    if (!strcmp(arg, "}"))
                        return;
                    Q_strlcpy(skin->anim_images[skin->anim_count++], arg, MAX_QPATH);
                }
            }
        } else if (!Q_stricmp(tok, "detail")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->detail_image, arg, sizeof(skin->detail_image));
                skin->detail_scale[0] = 4.0f;
                skin->detail_scale[1] = 4.0f;
                char s0[32], s1[32];
                if (next_token_on_line(pp, s0, sizeof(s0))) {
                    float sx = (float)atof(s0);
                    if (sx != 0.0f) {
                        skin->detail_scale[0] = sx;
                        skin->detail_scale[1] = sx;
                    }
                    if (next_token_on_line(pp, s1, sizeof(s1))) {
                        float sy = (float)atof(s1);
                        if (sy != 0.0f)
                            skin->detail_scale[1] = sy;
                    }
                }
            }
        } else if (!Q_stricmp(tok, "scroll")) {
            char a0[32], a1[32];
            if (next_token_on_line(pp, a0, sizeof(a0)) &&
                next_token_on_line(pp, a1, sizeof(a1))) {
                skin->has_tcmod_scroll = true;
                skin->tcmod_scroll[0] = (float)atof(a0);
                skin->tcmod_scroll[1] = (float)atof(a1);
            }
        } else if (!Q_stricmp(tok, "turb")) {
            char a0[32], a1[32], a2[32], a3[32];
            if (next_token_on_line(pp, a0, sizeof(a0)) &&
                next_token_on_line(pp, a1, sizeof(a1)) &&
                next_token_on_line(pp, a2, sizeof(a2)) &&
                next_token_on_line(pp, a3, sizeof(a3))) {
                skin->has_tcmod_turb = true;
                skin->tcmod_turb[0] = (float)atof(a0);
                skin->tcmod_turb[1] = (float)atof(a1);
                skin->tcmod_turb[2] = (float)atof(a2);
                skin->tcmod_turb[3] = (float)atof(a3);
            }
        } else if (!Q_stricmp(tok, "glow")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->glow_image, arg, sizeof(skin->glow_image));
                if (next_token_on_line(pp, arg, sizeof(arg)) && !Q_stricmp(arg, "wave")) {
                    char wtype[32], w0[32], w1[32], w2[32], w3[32];
                    if (next_token_on_line(pp, wtype, sizeof(wtype)) &&
                        next_token_on_line(pp, w0, sizeof(w0)) &&
                        next_token_on_line(pp, w1, sizeof(w1)) &&
                        next_token_on_line(pp, w2, sizeof(w2)) &&
                        next_token_on_line(pp, w3, sizeof(w3))) {
                        skin->glow_wave.type  = parse_wave_type(wtype);
                        skin->glow_wave.base  = (float)atof(w0);
                        skin->glow_wave.amp   = (float)atof(w1);
                        skin->glow_wave.phase = (float)atof(w2);
                        skin->glow_wave.freq  = (float)atof(w3);
                    }
                }
            }
        } else if (!Q_stricmp(tok, "tcmod")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                if (!Q_stricmp(arg, "scroll")) {
                    char a0[32], a1[32];
                    if (next_token_on_line(pp, a0, sizeof(a0)) &&
                        next_token_on_line(pp, a1, sizeof(a1))) {
                        skin->has_tcmod_scroll = true;
                        skin->tcmod_scroll[0] = (float)atof(a0);
                        skin->tcmod_scroll[1] = (float)atof(a1);
                    }
                } else if (!Q_stricmp(arg, "turb")) {
                    char a0[32], a1[32], a2[32], a3[32];
                    if (next_token_on_line(pp, a0, sizeof(a0)) &&
                        next_token_on_line(pp, a1, sizeof(a1)) &&
                        next_token_on_line(pp, a2, sizeof(a2)) &&
                        next_token_on_line(pp, a3, sizeof(a3))) {
                        skin->has_tcmod_turb = true;
                        skin->tcmod_turb[0] = (float)atof(a0);
                        skin->tcmod_turb[1] = (float)atof(a1);
                        skin->tcmod_turb[2] = (float)atof(a2);
                        skin->tcmod_turb[3] = (float)atof(a3);
                    }
                } else if (!Q_stricmp(arg, "rotate")) {
                    char a0[32];
                    if (next_token_on_line(pp, a0, sizeof(a0))) {
                        skin->has_tcmod_rotate = true;
                        skin->tcmod_rotate = (float)atof(a0);
                    }
                } else if (!Q_stricmp(arg, "scale")) {
                    char a0[32], a1[32];
                    if (next_token_on_line(pp, a0, sizeof(a0)) &&
                        next_token_on_line(pp, a1, sizeof(a1))) {
                        skin->has_tcmod_scale = true;
                        skin->tcmod_scale[0] = (float)atof(a0);
                        skin->tcmod_scale[1] = (float)atof(a1);
                    }
                } else if (!Q_stricmp(arg, "stretch")) {
                    char wtype[32], w0[32], w1[32], w2[32], w3[32];
                    if (next_token_on_line(pp, wtype, sizeof(wtype)) &&
                        next_token_on_line(pp, w0, sizeof(w0)) &&
                        next_token_on_line(pp, w1, sizeof(w1)) &&
                        next_token_on_line(pp, w2, sizeof(w2)) &&
                        next_token_on_line(pp, w3, sizeof(w3))) {
                        skin->has_tcmod_stretch = true;
                        skin->tcmod_stretch.type  = parse_wave_type(wtype);
                        skin->tcmod_stretch.base  = (float)atof(w0);
                        skin->tcmod_stretch.amp   = (float)atof(w1);
                        skin->tcmod_stretch.phase = (float)atof(w2);
                        skin->tcmod_stretch.freq  = (float)atof(w3);
                    }
                }
            }
        } else if (!Q_stricmp(tok, "roughness")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->roughness = Q_clipf((float)atof(arg), 0.04f, 1.0f);
                skin->has_roughness = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "metallic") || !Q_stricmp(tok, "metalness")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->metallic = Q_clipf((float)atof(arg), 0.0f, 1.0f);
                skin->has_metallic = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "normalscale")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->normal_scale = Q_clipf((float)atof(arg), 0.0f, 4.0f);
                skin->has_normal_scale = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "ao")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->ao_strength = Q_clipf((float)atof(arg), 0.0f, 1.0f);
                skin->has_ao = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "emissivescale")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->emissive_scale = Q_clipf((float)atof(arg), 0.0f, 16.0f);
                skin->has_emissive_scale = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "parallaxscale")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->parallax_scale = Q_clipf((float)atof(arg), 0.0f, 0.25f);
                skin->has_parallax_scale = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "ior")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->ior = Q_clipf((float)atof(arg), 1.0f, 3.0f);
                skin->has_ior = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "alphacutoff")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->alpha_cutoff = Q_clipf((float)atof(arg), 0.0f, 1.0f);
                skin->has_alpha_cutoff = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "dxnormaly")) {
            skin->dx_normal_y = true;
            skin->has_pbr = true;
        } else if (!Q_stricmp(tok, "normalmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->normal_image, arg, sizeof(skin->normal_image));
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "ormmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->orm_image, arg, sizeof(skin->orm_image));
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "roughnessmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->roughness_image, arg, sizeof(skin->roughness_image));
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "metallicmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->metallic_image, arg, sizeof(skin->metallic_image));
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "aomap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->ao_image, arg, sizeof(skin->ao_image));
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "heightmap")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                Q_strlcpy(skin->height_image, arg, sizeof(skin->height_image));
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "subsurface") || !Q_stricmp(tok, "subsurfacestrength")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->subsurface_strength = Q_clipf((float)atof(arg), 0.0f, 1.0f);
                skin->has_subsurface_strength = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "subsurfacecolor")) {
            char c0[32], c1[32], c2[32];
            if (next_token_on_line(pp, c0, sizeof(c0)) &&
                next_token_on_line(pp, c1, sizeof(c1)) &&
                next_token_on_line(pp, c2, sizeof(c2))) {
                skin->subsurface_color[0] = Q_clipf((float)atof(c0), 0.0f, 1.0f);
                skin->subsurface_color[1] = Q_clipf((float)atof(c1), 0.0f, 1.0f);
                skin->subsurface_color[2] = Q_clipf((float)atof(c2), 0.0f, 1.0f);
                skin->has_subsurface_color = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "clearcoat") || !Q_stricmp(tok, "clearcoatstrength")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->clearcoat_strength = Q_clipf((float)atof(arg), 0.0f, 1.0f);
                skin->has_clearcoat_strength = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "clearcoatroughness")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->clearcoat_roughness = Q_clipf((float)atof(arg), 0.04f, 1.0f);
                skin->has_clearcoat_roughness = true;
                skin->has_pbr = true;
            }
        } else if (!Q_stricmp(tok, "wetnessscale")) {
            if (next_token_on_line(pp, arg, sizeof(arg))) {
                skin->wetness_scale = Q_clipf((float)atof(arg), 0.0f, 2.0f);
                skin->has_wetness_scale = true;
                skin->has_pbr = true;
            }
        }

        /* Drain any remaining tokens on the current line */
        while (next_token_on_line(pp, arg, sizeof(arg))) {
            if (!strcmp(arg, "}"))
                return;
        }
    }
}

void Kmq2Script_ParseBuffer(const char *text, const char *mesh_name, kmq2_model_script_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < KMQ2_MAX_SCRIPT_SKINS; i++)
        Kmq2Script_InitMaterial(&out->skins[i]);

    if (!text || !text[0])
        return;

    const char *p = text;
    char header[MAX_QPATH];
    char brace[16];

    while (next_token(&p, header, sizeof(header))) {
        if (!strcmp(header, "{")) {
            parse_skin_block(&p, NULL);
            continue;
        }
        if (!next_token(&p, brace, sizeof(brace)))
            break;
        if (strcmp(brace, "{") != 0)
            continue;

        int skin_idx = parse_section_skin(header, mesh_name);
        if (skin_idx >= 0) {
            kmq2_skin_script_t *skin = &out->skins[skin_idx];
            skin->has_script = true;
            out->loaded = true;
            parse_skin_block(&p, skin);
        } else {
            parse_skin_block(&p, NULL);
        }
    }
}

size_t Kmq2Script_ParseWorldBuffer(const char *text,
                                   kmq2_world_script_entry_t *entries,
                                   size_t max_entries,
                                   size_t *io_count)
{
    if (!text || !text[0] || !entries || !max_entries || !io_count)
        return 0;

    const char *p = text;
    char header[MAX_QPATH];
    char brace[16];
    size_t parsed = 0;

    while (next_token(&p, header, sizeof(header))) {
        if (!strcmp(header, "{")) {
            parse_skin_block(&p, NULL);
            continue;
        }
        if (!next_token(&p, brace, sizeof(brace)))
            break;
        if (strcmp(brace, "{") != 0)
            continue;

        char norm[MAX_QPATH];
        Kmq2Script_NormalizeTexName(header, norm, sizeof(norm));
        if (!norm[0]) {
            parse_skin_block(&p, NULL);
            continue;
        }

        kmq2_skin_script_t mat;
        Kmq2Script_InitMaterial(&mat);
        mat.has_script = true;
        parse_skin_block(&p, &mat);

        bool replaced = false;
        for (size_t i = 0; i < *io_count; i++) {
            if (!Q_stricmp(entries[i].name, norm)) {
                entries[i].material = mat;
                replaced = true;
                parsed++;
                break;
            }
        }
        if (!replaced && *io_count < max_entries) {
            Q_strlcpy(entries[*io_count].name, norm, sizeof(entries[*io_count].name));
            entries[*io_count].material = mat;
            (*io_count)++;
            parsed++;
        }
    }

    return parsed;
}

const kmq2_skin_script_t *Kmq2Script_ForSkin(const kmq2_model_script_t *script, int skinnum)
{
    if (!script || !script->loaded)
        return NULL;
    if (skinnum >= 0 && skinnum < KMQ2_MAX_SCRIPT_SKINS && script->skins[skinnum].has_script)
        return &script->skins[skinnum];
    return NULL;
}

float Kmq2Script_EvalWave(const kmq2_wave_t *wave, float time_sec)
{
    if (!wave || wave->type == KMQ2_WAVE_NONE)
        return 1.0f;

    float t = wave->phase + time_sec * wave->freq;
    float frac = t - floorf(t);
    float val = 0.0f;

    switch (wave->type) {
    case KMQ2_WAVE_SIN:
        val = sinf(t * 2.0f * M_PIf);
        break;
    case KMQ2_WAVE_TRIANGLE:
        val = (frac < 0.5f) ? (4.0f * frac - 1.0f) : (3.0f - 4.0f * frac);
        break;
    case KMQ2_WAVE_SQUARE:
        val = (frac < 0.5f) ? 1.0f : -1.0f;
        break;
    case KMQ2_WAVE_SAWTOOTH:
        val = frac;
        break;
    case KMQ2_WAVE_INVERSESAWTOOTH:
        val = 1.0f - frac;
        break;
    case KMQ2_WAVE_NOISE: {
        /* Deterministic pseudo-random wave sample per cycle step */
        uint32_t k = (uint32_t)(int)floorf(t * 8.0f);
        k = (k ^ 61u) ^ (k >> 16);
        k *= 9u;
        k ^= (k >> 4);
        k *= 0x27d4eb2du;
        k ^= (k >> 15);
        val = ((float)(k & 0xffffu) / 32767.5f) - 1.0f;
        break;
    }
    default:
        val = 0.0f;
        break;
    }

    return Q_clipf(wave->base + wave->amp * val, 0.0f, 1.0f);
}

void Kmq2Script_EvalUV(const kmq2_skin_script_t *sc, float time_sec,
                       float u_in, float v_in, float *u_out, float *v_out)
{
    float u = u_in;
    float v = v_in;

    if (sc) {
        if (sc->has_tcmod_scale) {
            u *= sc->tcmod_scale[0];
            v *= sc->tcmod_scale[1];
        }
        if (sc->has_tcmod_stretch) {
            float s = Kmq2Script_EvalWave(&sc->tcmod_stretch, time_sec);
            float inv = (fabsf(s) > 0.001f) ? (1.0f / s) : 1.0f;
            u = (u - 0.5f) * inv + 0.5f;
            v = (v - 0.5f) * inv + 0.5f;
        }
        if (sc->has_tcmod_rotate) {
            float rad = -sc->tcmod_rotate * time_sec * (M_PIf / 180.0f);
            float cs = cosf(rad);
            float sn = sinf(rad);
            float du = u - 0.5f;
            float dv = v - 0.5f;
            u = du * cs - dv * sn + 0.5f;
            v = du * sn + dv * cs + 0.5f;
        }
        if (sc->has_tcmod_scroll) {
            u += sc->tcmod_scroll[0] * time_sec;
            v += sc->tcmod_scroll[1] * time_sec;
        }
        if (sc->has_tcmod_turb) {
            float phase = (sc->tcmod_turb[2] + time_sec * sc->tcmod_turb[3]) * 2.0f * M_PIf;
            float u0 = u;
            float v0 = v;
            u = u0 + sinf((v0 * 2.0f) + phase) * sc->tcmod_turb[1];
            v = v0 + sinf((u0 * 2.0f) + phase) * sc->tcmod_turb[1];
        }
    }

    if (u_out) *u_out = u;
    if (v_out) *v_out = v;
}

#ifndef KMQ2_SCRIPT_NO_FS

bool Kmq2Script_LoadForModel(const char *model_name, const char *mesh_name, kmq2_model_script_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < KMQ2_MAX_SCRIPT_SKINS; i++)
        Kmq2Script_InitMaterial(&out->skins[i]);

    if (!model_name || !model_name[0])
        return false;

    if (!FS_HasAnyFileWithExt(FS_EXT_BIT_SCRIPT, 0))
        return false;

    char stem[MAX_QPATH];
    COM_StripExtension(stem, model_name, sizeof(stem));
    if (!(FS_QueryStemExts(stem, 0) & FS_EXT_BIT_SCRIPT))
        return false;

    char script_path[MAX_QPATH];
    if (Q_snprintf(script_path, sizeof(script_path), "%s.script", stem) >= sizeof(script_path))
        return false;

    void *raw = NULL;
    int len = FS_LoadFile(script_path, &raw);
    if (len <= 0 || !raw) {
        if (raw)
            FS_FreeFile(raw);
        return false;
    }

    Kmq2Script_ParseBuffer((const char *)raw, mesh_name, out);
    FS_FreeFile(raw);
    return out->loaded;
}

static uint32_t kmq2_hash_ci(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        h ^= (uint32_t)(unsigned char)Q_tolower(*s);
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static kmq2_world_script_entry_t *g_world_scripts;
static size_t                     g_world_script_count;
static bool                       g_world_scripts_loaded;
static uint64_t                   g_world_scripts_fs_gen;

/* Power-of-two open-addressed index into g_world_scripts[] (stores index + 1, 0 = empty). */
#define KMQ2_WORLD_HASH_SIZE 2048u
static uint16_t                   g_world_script_hash[KMQ2_WORLD_HASH_SIZE];

/* Pre-indexed set of textures/<name>.script files actually present in VFS so
 * Kmq2Script_FindWorldMaterial() does ZERO VFS probes when no sidecars exist. */
static char                     **g_tex_script_names;
static uint32_t                  *g_tex_script_hashes;
static int                        g_tex_script_count;
static bool                       g_tex_script_scanned;

static void kmq2_world_hash_clear(void)
{
    memset(g_world_script_hash, 0, sizeof(g_world_script_hash));
}

static void kmq2_world_hash_insert(size_t idx)
{
    if (!g_world_scripts || idx >= g_world_script_count)
        return;
    const char *name = g_world_scripts[idx].name;
    uint32_t h = kmq2_hash_ci(name);
    uint32_t mask = KMQ2_WORLD_HASH_SIZE - 1u;
    uint32_t pos = h & mask;
    for (uint32_t probe = 0; probe < KMQ2_WORLD_HASH_SIZE; probe++) {
        uint16_t cur = g_world_script_hash[pos];
        if (cur == 0) {
            g_world_script_hash[pos] = (uint16_t)(idx + 1u);
            return;
        }
        if (!Q_stricmp(g_world_scripts[cur - 1u].name, name)) {
            g_world_script_hash[pos] = (uint16_t)(idx + 1u);
            return;
        }
        pos = (pos + 1u) & mask;
    }
}

static void kmq2_world_hash_rebuild(void)
{
    kmq2_world_hash_clear();
    for (size_t i = 0; i < g_world_script_count; i++) {
        kmq2_world_hash_insert(i);
    }
}

static int kmq2_world_hash_find(const char *norm)
{
    if (!g_world_scripts || g_world_script_count == 0)
        return -1;
    uint32_t h = kmq2_hash_ci(norm);
    uint32_t mask = KMQ2_WORLD_HASH_SIZE - 1u;
    uint32_t pos = h & mask;
    for (uint32_t probe = 0; probe < KMQ2_WORLD_HASH_SIZE; probe++) {
        uint16_t cur = g_world_script_hash[pos];
        if (cur == 0)
            return -1;
        if (!Q_stricmp(g_world_scripts[cur - 1u].name, norm))
            return (int)(cur - 1u);
        pos = (pos + 1u) & mask;
    }
    return -1;
}

static void kmq2_free_tex_script_index(void)
{
    if (g_tex_script_names) {
        FS_FreeList((void **)g_tex_script_names);
        g_tex_script_names = NULL;
    }
    Z_Free(g_tex_script_hashes);
    g_tex_script_hashes = NULL;
    g_tex_script_count = 0;
    g_tex_script_scanned = false;
}

static void kmq2_scan_tex_scripts(void)
{
    kmq2_free_tex_script_index();
    g_tex_script_scanned = true;

    if (!FS_HasAnyFileWithExt(FS_EXT_BIT_SCRIPT, 0))
        return;

    int count = 0;
    void **files = FS_ListFiles("textures", ".script",
                                FS_SEARCH_RECURSIVE | FS_SEARCH_SAVEPATH, &count);
    if (!files || count <= 0) {
        if (files)
            FS_FreeList(files);
        return;
    }

    g_tex_script_names = (char **)files;
    g_tex_script_count = count;
    g_tex_script_hashes = Z_Malloc((size_t)count * sizeof(uint32_t));
    for (int i = 0; i < count; i++) {
        const char *f = g_tex_script_names[i];
        g_tex_script_hashes[i] = f ? kmq2_hash_ci(f) : 0u;
    }
}

static bool kmq2_tex_script_exists(const char *sidecar)
{
    if (!g_tex_script_scanned)
        kmq2_scan_tex_scripts();
    if (g_tex_script_count <= 0)
        return false;

    uint32_t h = kmq2_hash_ci(sidecar);
    for (int i = 0; i < g_tex_script_count; i++) {
        if (g_tex_script_hashes[i] == h && g_tex_script_names[i] &&
            !Q_stricmp(g_tex_script_names[i], sidecar)) {
            return true;
        }
    }
    return false;
}

static void load_world_scripts_pass(unsigned flags)
{
    if (!FS_HasAnyFileWithExt(FS_EXT_BIT_SCRIPT, flags & (FS_TYPE_REAL | FS_TYPE_PAK)))
        return;

    int count = 0;
    void **files = FS_ListFiles("scripts", ".script", flags, &count);
    if (!files || count <= 0) {
        if (files)
            FS_FreeList(files);
        return;
    }

    for (int i = 0; i < count; i++) {
        const char *name = (const char *)files[i];
        if (!name || !name[0])
            continue;
        char path[MAX_QPATH];
        if (Q_snprintf(path, sizeof(path), "scripts/%s", name) >= sizeof(path))
            continue;
        void *raw = NULL;
        int len = FS_LoadFileEx(path, &raw, flags & (FS_TYPE_REAL | FS_TYPE_PAK), TAG_GENERAL);
        if (len > 0 && raw) {
            Kmq2Script_ParseWorldBuffer((const char *)raw, g_world_scripts,
                                        KMQ2_WORLD_MAX_SCRIPTS, &g_world_script_count);
        }
        if (raw)
            FS_FreeFile(raw);
    }

    FS_FreeList(files);
}

void Kmq2Script_ShutdownWorldScripts(void)
{
    Z_Free(g_world_scripts);
    g_world_scripts = NULL;
    g_world_script_count = 0;
    g_world_scripts_loaded = false;
    g_world_scripts_fs_gen = 0;
    kmq2_world_hash_clear();
    kmq2_free_tex_script_index();
}

void Kmq2Script_LoadWorldScripts(void)
{
    uint64_t fs_gen = FS_GetGeneration();
    if (g_world_scripts_loaded && g_world_scripts_fs_gen == fs_gen)
        return;

    if (!g_world_scripts)
        g_world_scripts = Z_Mallocz(sizeof(kmq2_world_script_entry_t) * KMQ2_WORLD_MAX_SCRIPTS);
    g_world_script_count = 0;

    load_world_scripts_pass(FS_TYPE_PAK);
    load_world_scripts_pass(FS_TYPE_REAL);
    kmq2_world_hash_rebuild();
    kmq2_scan_tex_scripts();
    g_world_scripts_loaded = true;
    g_world_scripts_fs_gen = fs_gen;
}

const kmq2_skin_script_t *Kmq2Script_FindWorldMaterial(const char *texname)
{
    if (!texname || !texname[0])
        return NULL;
    if (!g_world_scripts_loaded || g_world_scripts_fs_gen != FS_GetGeneration())
        Kmq2Script_LoadWorldScripts();

    if (g_world_script_count == 0 && g_tex_script_count == 0)
        return NULL;

    char norm[MAX_QPATH];
    Kmq2Script_NormalizeTexName(texname, norm, sizeof(norm));
    if (!norm[0])
        return NULL;

    int found = kmq2_world_hash_find(norm);
    if (found >= 0)
        return &g_world_scripts[found].material;

    /* Optional per-texture sidecar script: textures/<name>.script (O(1) fast-out when absent) */
    if (g_tex_script_count > 0) {
        char sidecar[MAX_QPATH];
        if (Q_snprintf(sidecar, sizeof(sidecar), "textures/%s.script", norm) < sizeof(sidecar) &&
            kmq2_tex_script_exists(sidecar)) {
            void *raw = NULL;
            int len = FS_LoadFile(sidecar, &raw);
            if (len > 0 && raw) {
                size_t before = g_world_script_count;
                Kmq2Script_ParseWorldBuffer((const char *)raw, g_world_scripts,
                                            KMQ2_WORLD_MAX_SCRIPTS, &g_world_script_count);
                FS_FreeFile(raw);
                for (size_t i = before; i < g_world_script_count; i++) {
                    kmq2_world_hash_insert(i);
                }
                found = kmq2_world_hash_find(norm);
                if (found >= 0)
                    return &g_world_scripts[found].material;
            } else if (raw) {
                FS_FreeFile(raw);
            }
        }
    }

    return NULL;
}

#endif /* !KMQ2_SCRIPT_NO_FS */
