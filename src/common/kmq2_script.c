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
#endif

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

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

static void parse_skin_block(const char **pp, kmq2_skin_script_t *skin)
{
    char tok[MAX_QPATH];
    char arg[MAX_QPATH];

    while (next_token(pp, tok, sizeof(tok))) {
        if (!strcmp(tok, "}"))
            return;

        if (!skin) {
            if (!strcmp(tok, "{"))
                parse_skin_block(pp, NULL);
            continue;
        }

        if (!Q_stricmp(tok, "twosided")) {
            skin->twosided = true;
        } else if (!Q_stricmp(tok, "alphatest")) {
            skin->alphatest = true;
        } else if (!Q_stricmp(tok, "fullbright")) {
            skin->fullbright = true;
        } else if (!Q_stricmp(tok, "nodraw")) {
            skin->nodraw = true;
        } else if (!Q_stricmp(tok, "noshadow")) {
            skin->noshadow = true;
        } else if (!Q_stricmp(tok, "nodiffuse")) {
            skin->nodiffuse = true;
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
        out->skins[i].alpha = 1.0f;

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

#ifndef KMQ2_SCRIPT_NO_FS
bool Kmq2Script_LoadForModel(const char *model_name, const char *mesh_name, kmq2_model_script_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < KMQ2_MAX_SCRIPT_SKINS; i++)
        out->skins[i].alpha = 1.0f;

    if (!model_name || !model_name[0])
        return false;

    char script_path[MAX_QPATH];
    COM_StripExtension(script_path, model_name, sizeof(script_path));
    if (Q_strlcat(script_path, ".script", sizeof(script_path)) >= sizeof(script_path))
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
#endif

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
    default:
        val = 0.0f;
        break;
    }

    return Q_clipf(wave->base + wave->amp * val, 0.0f, 1.0f);
}
