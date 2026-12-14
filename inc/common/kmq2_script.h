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
 * Shared KMQuake2 / Blendo Games model skin and world texture .script
 * material parser & registry. Consumed symmetrically by both OpenGL and
 * Vulkan renderers for feature parity.
 */

#pragma once

#include "shared/shared.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KMQ2_MAX_SCRIPT_SKINS       32
#define KMQ2_SCRIPT_MAX_ANIM_FRAMES 16
#define KMQ2_WORLD_MAX_SCRIPTS      512

typedef enum {
    KMQ2_WAVE_NONE = 0,
    KMQ2_WAVE_SIN,
    KMQ2_WAVE_TRIANGLE,
    KMQ2_WAVE_SQUARE,
    KMQ2_WAVE_SAWTOOTH,
    KMQ2_WAVE_INVERSESAWTOOTH,
    KMQ2_WAVE_NOISE
} kmq2_wave_type_t;

typedef struct {
    kmq2_wave_type_t    type;
    float               base;
    float               amp;
    float               phase;
    float               freq;
} kmq2_wave_t;

typedef struct kmq2_skin_script_s {
    bool        has_script;
    bool        twosided;
    bool        alphatest;
    bool        fullbright;
    bool        nodraw;
    bool        noshadow;
    bool        nodiffuse;
    bool        lightmap;       /* keep lightmap on translucent surfaces (glass) */
    bool        mirror;         /* planar reflection / func_reflect mirror surface */
    bool        portal;         /* REND-17: linked teleport / window portal surface */
    char        camera_target[64]; /* REND-17: targetname of security camera entity */
    bool        blend_alpha;
    bool        blend_add;
    float       alpha;
    float       envmap;
    char        glow_image[MAX_QPATH];
    kmq2_wave_t glow_wave;
    int         anim_count;
    float       anim_freq;
    char        anim_images[KMQ2_SCRIPT_MAX_ANIM_FRAMES][MAX_QPATH];
    char        detail_image[MAX_QPATH];
    float       detail_scale[2];
    bool        has_tcmod_scroll;
    float       tcmod_scroll[2];
    bool        has_tcmod_turb;
    float       tcmod_turb[4];
    bool        has_tcmod_rotate;
    float       tcmod_rotate;
    bool        has_tcmod_scale;
    float       tcmod_scale[2];
    bool        has_tcmod_stretch;
    kmq2_wave_t tcmod_stretch;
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
    /* REND-16: Extended PBR .script directives */
    bool        has_subsurface_strength;
    bool        has_subsurface_color;
    bool        has_clearcoat_strength;
    bool        has_clearcoat_roughness;
    bool        has_wetness_scale;
    float       subsurface_strength;
    float       subsurface_color[3];
    float       clearcoat_strength;
    float       clearcoat_roughness;
    float       wetness_scale;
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

typedef struct {
    char                name[MAX_QPATH]; /* normalized lowercase without textures/ or ext */
    kmq2_skin_script_t  material;
} kmq2_world_script_entry_t;

void Kmq2Script_InitMaterial(kmq2_skin_script_t *mat);
void Kmq2Script_NormalizeTexName(const char *raw, char *out, size_t out_size);

void Kmq2Script_ParseBuffer(const char *text, const char *mesh_name, kmq2_model_script_t *out);
const kmq2_skin_script_t *Kmq2Script_ForSkin(const kmq2_model_script_t *script, int skinnum);

size_t Kmq2Script_ParseWorldBuffer(const char *text,
                                   kmq2_world_script_entry_t *entries,
                                   size_t max_entries,
                                   size_t *io_count);

float Kmq2Script_EvalWave(const kmq2_wave_t *wave, float time_sec);
void Kmq2Script_EvalUV(const kmq2_skin_script_t *sc, float time_sec,
                       float u_in, float v_in, float *u_out, float *v_out);

#ifndef KMQ2_SCRIPT_NO_FS
bool Kmq2Script_LoadForModel(const char *model_name, const char *mesh_name, kmq2_model_script_t *out);
void Kmq2Script_LoadWorldScripts(void);
void Kmq2Script_ShutdownWorldScripts(void);
const kmq2_skin_script_t *Kmq2Script_FindWorldMaterial(const char *texname);
#endif

#ifdef __cplusplus
}
#endif
