/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-15: Single-TMU projected light cookie, 360-degree octahedral gobo,
 * and clean-room IESNA LM-63 photometric atlas, plus depth-occluded HDR
 * light coronas and dynamic visibility-aware multi-bounce GI helpers.
 */

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"
#include "renderer/map_lights.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_LIGHT_COOKIE_DIM       128
#define R_LIGHT_COOKIE_MAX_LAYERS 32  /* 128*128*32*4 = 2.0 MiB <= 4 MiB cap */
#define R_CORONA_MAX_DRAW         64

typedef enum {
    R_COOKIE_NONE             = 0, /* neutral 1.0 white */
    R_COOKIE_FLASHLIGHT_OPTIC = 1, /* 2D spotlight Fresnel flashlight lens */
    R_COOKIE_GRATE_SPOT       = 2, /* 2D industrial metal grate / projector */
    R_COOKIE_CAGE_OCTA        = 3, /* 360-deg octahedral lamp cage gobo */
    R_COOKIE_HAZARD_BEACON    = 4, /* 360-deg rotating dual-beam hazard beacon */
    R_COOKIE_STAINED_GLASS    = 5, /* 2D/octahedral stained-glass window filter */
    R_COOKIE_WATER_CAUSTIC    = 6, /* overhead water-caustic ceiling filter */
    R_COOKIE_IES_SCONCE       = 7, /* built-in IESNA LM-63 architectural sconce */
    R_COOKIE_BUILTIN_COUNT    = 8
} r_cookie_builtin_t;

typedef struct {
    bool  valid;
    int   num_vertical_angles;
    int   num_horizontal_angles;
    float max_candela;
    float vertical_angles[181];    /* degrees [0..180] */
    float horizontal_angles[361];  /* degrees [0..360], supports 1-deg full 360 */
    float normalized_profile[181]; /* azimuthally averaged [0..1] by vertical angle */
} r_ies_profile_t;

typedef struct {
    bool  cookies_enabled;  /* r_light_cookies 0|1 */
    bool  ies_enabled;      /* r_light_ies 0|1 */
    bool  coronas_enabled;  /* r_coronas 0|1 */
    float corona_scale;     /* r_corona_scale 0.25..4.0 */
    int   layer_count;      /* active slices in cookie atlas */
    uint32_t atlas_generation;
    uint64_t atlas_vram_bytes;
} r_light_cookies_params_t;

typedef struct {
    vec3_t origin;
    vec3_t color;
    float  radius;
    float  intensity;
} r_corona_draw_t;

/* Lifecycle & cvars */
void R_LightCookies_RegisterCvars(void);
void R_LightCookies_Init(void);
void R_LightCookies_Shutdown(void);
void R_LightCookies_ResetForMap(void);
void R_LightCookies_GetParams(r_light_cookies_params_t *out);
bool R_LightCookies_IsAtlasActive(void);

/* Octahedral 360-degree gobo direction <-> UV [0, 1]^2 projection */
void R_LightCookies_DirToOctUV(const vec3_t dir, float *out_u, float *out_v);
void R_LightCookies_OctUVToDir(float u, float v, vec3_t out_dir);

/* Clean-room IESNA LM-63 parser & radial/octahedral sampler */
bool  R_LightCookies_ParseIESBuffer(const char *text, r_ies_profile_t *out);
float R_LightCookies_EvalIESAngle(const r_ies_profile_t *ies, float vertical_deg);
void  R_LightCookies_BakeIESToSliceRgba(const r_ies_profile_t *ies,
                                        int dim, bool octahedral,
                                        byte *out_rgba);

/* Atlas management (strictly <= 4 MiB RGBA8 array; 0 B when disabled) */
int  R_LightCookies_RegisterCustom(const char *path, bool is_ies);
const byte *R_LightCookies_GetAtlasRgba(int *out_dim, int *out_layers,
                                        uint32_t *out_generation);
int  R_LightCookies_AssignDefaultCookie(const dlight_t *dl, bool cookies_on,
                                        bool ies_on);

/* Bit-exact float packing into dlight shadow_pages1.w (values 0..4095, exact in fp32):
 * bit 0: owner_weapon_spot, bits 1..5: cookie_index (0..31), bits 6..11: rotation (0..63). */
static inline float R_LightCookies_PackPages1W(bool owner_weapon_spot,
                                               int cookie_index,
                                               float cookie_rotation_deg)
{
    int idx = (cookie_index > 0 && cookie_index < R_LIGHT_COOKIE_MAX_LAYERS) ? cookie_index : 0;
    float r = fmodf(cookie_rotation_deg, 360.0f);
    if (r < 0.0f) {
        r += 360.0f;
    }
    int rquant = (int)(r * (64.0f / 360.0f) + 0.5f) & 63;
    int packed = (rquant << 6) | ((idx & 31) << 1) | (owner_weapon_spot ? 1 : 0);
    return (float)packed;
}

/* Depth-occluded HDR corona collector (zero CPU traces; GPU depth fade) */
uint32_t R_Coronas_Collect(const refdef_t *fd,
                           const r_map_light_t *map_lights,
                           uint32_t map_light_count,
                           r_corona_draw_t *out_coronas,
                           uint32_t max_coronas);

#ifdef __cplusplus
}
#endif
