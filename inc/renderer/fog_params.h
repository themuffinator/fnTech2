/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#pragma once

#include "shared/shared.h"

#include <math.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Exact IEC 61966-2-1 sRGB -> linear-light channel conversion.
 * Applied once per frame on the CPU to fog and volumetric media colors
 * whenever the linear HDR pipeline is active (zero GPU ALU overhead). */
static inline float R_Fog_SrgbToLinear(float c)
{
    if (!isfinite(c) || c <= 0.0f) {
        return 0.0f;
    }
    if (c <= 0.04045f) {
        return c * (1.0f / 12.92f);
    }
    return powf((c + 0.055f) * (1.0f / 1.055f), 2.4f);
}

static inline void R_Fog_ColorToPipeline(const vec3_t srgb,
                                         bool linear_pipeline,
                                         vec3_t out)
{
    const float r = isfinite(srgb[0]) ? max(srgb[0], 0.0f) : 0.0f;
    const float g = isfinite(srgb[1]) ? max(srgb[1], 0.0f) : 0.0f;
    const float b = isfinite(srgb[2]) ? max(srgb[2], 0.0f) : 0.0f;
    if (linear_pipeline) {
        out[0] = R_Fog_SrgbToLinear(r);
        out[1] = R_Fog_SrgbToLinear(g);
        out[2] = R_Fog_SrgbToLinear(b);
    } else {
        out[0] = r;
        out[1] = g;
        out[2] = b;
    }
}

/* Normalize RGB triplets that may be authored either in [0..1] or [0..255]. */
static inline void R_Fog_NormalizeRgb(float r, float g, float b, vec3_t out)
{
    if (!isfinite(r)) r = 0.0f;
    if (!isfinite(g)) g = 0.0f;
    if (!isfinite(b)) b = 0.0f;
    if (r > 1.0f || g > 1.0f || b > 1.0f) {
        r *= (1.0f / 255.0f);
        g *= (1.0f / 255.0f);
        b *= (1.0f / 255.0f);
    }
    out[0] = Q_clipf(r, 0.0f, 1.0f);
    out[1] = Q_clipf(g, 0.0f, 1.0f);
    out[2] = Q_clipf(b, 0.0f, 1.0f);
}

/* Overflow-free, NaN-free, division-by-zero-free, horizon-seam-free CPU mirror
 * of the OpenGL and Vulkan height-fog shader evaluation.
 *
 * Uses the exact algebraic identity:
 *   (exp(-k*eye) - exp(-k*pos)) / (k * dir_z)
 *   == dist * exp(-k * min(eye, pos)) * ((1 - exp(-k * |dz|)) / (k * |dz|))
 * with exponent clamping to [-80, 40] (eliminating float32 exp(+108) -> Inf-Inf
 * NaNs on maps such as mgu5trial / mgu5m3 where start_dist=2000, falloff=0.06),
 * single-start_dist height fraction (pos / (end_dist - start_dist)), and a
 * zero-span guard when start_dist == end_dist. */
static inline void R_Fog_EvalHeightFog(const vec3_t view_org,
                                       const vec3_t world_pos,
                                       float frag_depth,
                                       const player_heightfog_t *hf,
                                       bool linear_pipeline,
                                       vec3_t out_color,
                                       float *out_fog)
{
    VectorClear(out_color);
    if (out_fog) {
        *out_fog = 0.0f;
    }
    if (!hf || hf->density <= 0.0f || hf->falloff <= 0.0f ||
        !isfinite(frag_depth) || frag_depth <= 0.0f) {
        return;
    }

    vec3_t delta;
    VectorSubtract(world_pos, view_org, delta);
    const float dist = VectorLength(delta);
    if (!isfinite(dist) || dist <= 0.0f) {
        return;
    }

    const float eye = view_org[2] - hf->start.dist;
    const float pos = world_pos[2] - hf->start.dist;
    const float k = hf->falloff;
    const float min_h = (eye < pos) ? eye : pos;
    const float m = Q_clipf(-k * min_h, -80.0f, 40.0f);
    const float u = k * fabsf(delta[2]);
    const float ratio = (u > 1e-3f)
        ? ((1.0f - expf(-u)) / u)
        : (1.0f - u * (0.5f - u * (1.0f / 6.0f)));
    const float density = dist * expf(m) * ratio;
    const float extinction = 1.0f - expf(-max(density, 0.0f));

    const float span = hf->end.dist - hf->start.dist;
    const float fraction = (fabsf(span) > 1e-4f)
        ? Q_clipf(pos / span, 0.0f, 1.0f)
        : 0.0f;

    vec3_t mixed_srgb;
    for (int i = 0; i < 3; ++i) {
        const float sc = isfinite(hf->start.color[i]) ? max(hf->start.color[i], 0.0f) : 0.0f;
        const float ec = isfinite(hf->end.color[i]) ? max(hf->end.color[i], 0.0f) : 0.0f;
        mixed_srgb[i] = (sc + (ec - sc) * fraction) * extinction;
    }
    R_Fog_ColorToPipeline(mixed_srgb, linear_pipeline, out_color);
    if (out_fog) {
        *out_fog = (1.0f - expf(-(hf->density * frag_depth))) * extinction;
    }
}

#ifdef __cplusplus
}
#endif
