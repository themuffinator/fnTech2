/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-14: Shared Forward+ Hi-Z Screen-Space Reflections (r_ssr) and
 * Screen-Space Contact Shadows (r_contact_shadows) math, octahedral normal
 * packing, hit confidence, tier downgrading, and telemetry.
 */

#pragma once

#include "shared/shared.h"
#include "renderer/hw_caps.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_CONTACT_SHADOW_VM_DEPTH_CUTOFF 0.305f
#define R_CONTACT_SHADOW_MAX_DIST        96.0f
#define R_SSR_MODE_RT                    3

typedef struct {
    int   ssr_requested;             /* 0=off, 1=half-res Hi-Z, 2=temporal Hi-Z + cone, 3=raytraced (Vulkan) */
    int   ssr_effective;             /* 0 on Tier 0/1 (fallback to REND-10 probes) */
    float ssr_max_roughness;         /* 0.05..0.95 */
    float ssr_thickness;             /* 1.0..64.0 world units */
    bool  contact_shadows;           /* r_contact_shadows 0|1 */
    float contact_shadows_strength;  /* 0.0..1.0 */
    float contact_shadows_distance;  /* 8.0..96.0 world units */
} r_ssr_frame_params_t;

typedef struct {
    int      ssr_mode;
    bool     contact_shadows;
    uint32_t target_width;
    uint32_t target_height;
    uint64_t vram_bytes;
    float    gpu_ms;
} r_ssr_stats_t;

/* Lifecycle & cvars */
void R_SSR_RegisterCvars(void);
int  R_SSR_GetRequestedMode(void);
void R_SSR_GetFrameParams(r_render_tier_t active_tier, r_ssr_frame_params_t *out);
int  R_SSR_ResolveEffectiveMode(int requested_mode, r_render_tier_t active_tier);

/* Octahedral unit-normal pack/unpack in [-1, 1]^2 (Cigolle et al. 2014) */
void R_SSR_EncodeOctNormal(const vec3_t normal, float *out_x, float *out_y);
void R_SSR_DecodeOctNormal(float ox, float oy, vec3_t out_normal);

/* Screen-space hit confidence combining screen edge fade, roughness fade,
 * ray-travel distance fade, and backward-facing grazing falloff. */
float R_SSR_EvalHitConfidence(float hit_u, float hit_v,
                              float roughness, float max_roughness,
                              float ray_view_z, float hit_step_frac);

/* Contact-shadow eligibility gate (excludes viewmodel depth, indoor non-direct
 * surfaces, and back-facing normals). */
float R_SSR_EvalContactShadowGate(float raw_depth, float ndotl,
                                  float sky_or_direct_mask,
                                  float dist_from_cam, float max_dist);

/* Stats & telemetry */
void   R_SSR_SetRuntimeStats(const r_ssr_stats_t *stats);
void   R_SSR_GetRuntimeStats(r_ssr_stats_t *out);
size_t R_SSR_FormatTelemetryJson(char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
