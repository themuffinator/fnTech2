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

/*
 * Shared KMQuake2 / Blendo Games model skin .script material parser.
 * Consumed by both OpenGL and Vulkan renderers for feature parity.
 */

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KMQ2_MAX_SCRIPT_SKINS   32

typedef enum {
    KMQ2_WAVE_NONE = 0,
    KMQ2_WAVE_SIN,
    KMQ2_WAVE_TRIANGLE,
    KMQ2_WAVE_SQUARE,
    KMQ2_WAVE_SAWTOOTH,
    KMQ2_WAVE_INVERSESAWTOOTH
} kmq2_wave_type_t;

typedef struct {
    kmq2_wave_type_t    type;
    float               base;
    float               amp;
    float               phase;
    float               freq;
} kmq2_wave_t;

typedef struct {
    bool        has_script;
    bool        twosided;
    bool        alphatest;
    bool        fullbright;
    bool        nodraw;
    bool        noshadow;
    bool        nodiffuse;
    bool        blend_alpha;
    bool        blend_add;
    float       alpha;
    float       envmap;
    char        glow_image[MAX_QPATH];
    kmq2_wave_t glow_wave;
    bool        has_tcmod_scroll;
    float       tcmod_scroll[2];
    bool        has_tcmod_turb;
    float       tcmod_turb[4];
    /* REND-10: Opt-in PBR extensions to .script material blocks */
    bool        has_pbr;
    bool        has_roughness;
    bool        has_metallic;
    bool        has_normal_scale;
    bool        has_ao;
    bool        has_emissive_scale;
    bool        has_parallax_scale;
    bool        has_ior;
    bool        has_alpha_cutoff;
    bool        dx_normal_y;
    float       roughness;
    float       metallic;
    float       normal_scale;
    float       ao_strength;
    float       emissive_scale;
    float       parallax_scale;
    float       ior;
    float       alpha_cutoff;
    char        normal_image[MAX_QPATH];
    char        orm_image[MAX_QPATH];
    char        roughness_image[MAX_QPATH];
    char        metallic_image[MAX_QPATH];
    char        ao_image[MAX_QPATH];
    char        height_image[MAX_QPATH];
} kmq2_skin_script_t;

typedef struct {
    bool                loaded;
    kmq2_skin_script_t  skins[KMQ2_MAX_SCRIPT_SKINS];
} kmq2_model_script_t;

void Kmq2Script_ParseBuffer(const char *text, const char *mesh_name, kmq2_model_script_t *out);
bool Kmq2Script_LoadForModel(const char *model_name, const char *mesh_name, kmq2_model_script_t *out);
const kmq2_skin_script_t *Kmq2Script_ForSkin(const kmq2_model_script_t *script, int skinnum);
float Kmq2Script_EvalWave(const kmq2_wave_t *wave, float time_sec);

#ifdef __cplusplus
}
#endif
