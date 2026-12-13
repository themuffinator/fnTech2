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
*/

#ifndef RENDERER_HDR_OUTPUT_H
#define RENDERER_HDR_OUTPUT_H

#include "shared/shared.h"
#include "renderer/hdr_params.h"
#include <math.h>
#include <stdio.h>

typedef enum {
    R_COLOR_PIPELINE_LEGACY = 0,
    R_COLOR_PIPELINE_LINEAR = 1,
} r_color_pipeline_t;

typedef enum {
    R_HDR_OUT_SDR = 0,
    R_HDR_OUT_SCRGB = 1,    /* Linear Rec.709 FP16 where 1.0 == 80 nits (Windows scRGB / EDR) */
    R_HDR_OUT_HDR10_PQ = 2, /* Rec.2020 SMPTE ST 2084 10-bit PQ (1.0 == 10000 nits) */
} r_hdr_output_mode_t;

#define R_HDR_PAPER_WHITE_DEFAULT   200.0f
#define R_HDR_PAPER_WHITE_MIN       80.0f
#define R_HDR_PAPER_WHITE_MAX       500.0f
#define R_HDR_MAX_NITS_DEFAULT      1000.0f
#define R_HDR_MAX_NITS_MIN          250.0f
#define R_HDR_MAX_NITS_MAX          10000.0f
#define R_HDR_SCRGB_REF_NITS        80.0f
#define R_HDR_PQ_PEAK_NITS          10000.0f

static inline r_color_pipeline_t R_ColorPipeline_Parse(const char *val)
{
    if (!val || !*val)
        return R_COLOR_PIPELINE_LEGACY;
    if (!Q_stricmp(val, "linear") || !Q_stricmp(val, "1") || !Q_stricmp(val, "hdr"))
        return R_COLOR_PIPELINE_LINEAR;
    return R_COLOR_PIPELINE_LEGACY;
}

static inline const char *R_ColorPipeline_Name(r_color_pipeline_t mode)
{
    return (mode == R_COLOR_PIPELINE_LINEAR) ? "linear" : "legacy";
}

static inline float R_HdrOutput_ClampPaperWhite(float nits)
{
    if (!isfinite(nits))
        return R_HDR_PAPER_WHITE_DEFAULT;
    return Q_clipf(nits, R_HDR_PAPER_WHITE_MIN, R_HDR_PAPER_WHITE_MAX);
}

static inline float R_HdrOutput_ClampMaxNits(float nits)
{
    if (!isfinite(nits))
        return R_HDR_MAX_NITS_DEFAULT;
    return Q_clipf(nits, R_HDR_MAX_NITS_MIN, R_HDR_MAX_NITS_MAX);
}

static inline int R_HdrOutput_ClampCalibration(int mode)
{
    if (mode < 0)
        return 0;
    if (mode > 2)
        return 2;
    return mode;
}

/* SMPTE ST 2084 (Perceptual Quantizer) OETF: linear nits [0..10000] -> PQ [0..1]. */
static inline float R_Hdr_NitsToPQ(float nits)
{
    if (!isfinite(nits) || nits <= 0.0f)
        return 0.0f;
    const float y = Q_clipf(nits / R_HDR_PQ_PEAK_NITS, 0.0f, 1.0f);
    const float m1 = 2610.0f / 16384.0f;
    const float m2 = (2523.0f / 4096.0f) * 128.0f;
    const float c1 = 3424.0f / 4096.0f;
    const float c2 = (2413.0f / 4096.0f) * 32.0f;
    const float c3 = (2392.0f / 4096.0f) * 32.0f;
    const float ym1 = powf(y, m1);
    const float num = c1 + c2 * ym1;
    const float den = 1.0f + c3 * ym1;
    return Q_clipf(powf(max(num / max(den, 1e-6f), 0.0f), m2), 0.0f, 1.0f);
}

/* SMPTE ST 2084 inverse EOTF: PQ [0..1] -> linear nits [0..10000]. */
static inline float R_Hdr_PQToNits(float pq)
{
    if (!isfinite(pq) || pq <= 0.0f)
        return 0.0f;
    const float e = Q_clipf(pq, 0.0f, 1.0f);
    const float inv_m1 = 16384.0f / 2610.0f;
    const float inv_m2 = 4096.0f / (2523.0f * 128.0f);
    const float c1 = 3424.0f / 4096.0f;
    const float c2 = (2413.0f / 4096.0f) * 32.0f;
    const float c3 = (2392.0f / 4096.0f) * 32.0f;
    const float ep = powf(e, inv_m2);
    const float num = max(ep - c1, 0.0f);
    const float den = max(c2 - c3 * ep, 1e-6f);
    return powf(num / den, inv_m1) * R_HDR_PQ_PEAK_NITS;
}

/* Exact Rec.709 (sRGB linear primaries) -> Rec.2020 (BT.2020 linear primaries). */
static inline void R_Hdr_Rec709ToRec2020(const float in[3], float out[3])
{
    const float r = (isfinite(in[0]) && in[0] > 0.0f) ? in[0] : 0.0f;
    const float g = (isfinite(in[1]) && in[1] > 0.0f) ? in[1] : 0.0f;
    const float b = (isfinite(in[2]) && in[2] > 0.0f) ? in[2] : 0.0f;
    out[0] = 0.6274040f * r + 0.3292820f * g + 0.0433136f * b;
    out[1] = 0.0690970f * r + 0.9195400f * g + 0.0113612f * b;
    out[2] = 0.0163916f * r + 0.0880132f * g + 0.8955950f * b;
}

/* Soft shoulder highlight compression for HDR display peak nits while preserving
 * diffuse radiance up to paper_white_nits verbatim. */
static inline float R_Hdr_CompressPeakNits(float linear_scene,
                                           float paper_white_nits,
                                           float max_nits)
{
    if (!isfinite(linear_scene) || linear_scene <= 0.0f)
        return 0.0f;
    const float pw = R_HdrOutput_ClampPaperWhite(paper_white_nits);
    const float peak = max(R_HdrOutput_ClampMaxNits(max_nits), pw * 1.25f);
    const float nits = linear_scene * pw;
    const float knee = pw * 0.85f;
    if (nits <= knee)
        return nits;
    const float headroom = max(peak - knee, 1.0f);
    const float over = nits - knee;
    return knee + headroom * (over / (over + headroom));
}

/* Encode scene-referred linear Rec.709 RGB into the target display signal. */
static inline void R_Hdr_EncodeDisplaySignal(r_hdr_output_mode_t mode,
                                             const float linear_rgb[3],
                                             float paper_white_nits,
                                             float max_nits,
                                             float out_rgb[3])
{
    if (mode == R_HDR_OUT_SCRGB) {
        const float inv_ref = 1.0f / R_HDR_SCRGB_REF_NITS;
        for (int i = 0; i < 3; ++i) {
            out_rgb[i] = R_Hdr_CompressPeakNits(linear_rgb[i], paper_white_nits, max_nits) * inv_ref;
        }
        return;
    }
    if (mode == R_HDR_OUT_HDR10_PQ) {
        float nits709[3];
        for (int i = 0; i < 3; ++i) {
            nits709[i] = R_Hdr_CompressPeakNits(linear_rgb[i], paper_white_nits, max_nits);
        }
        float nits2020[3];
        R_Hdr_Rec709ToRec2020(nits709, nits2020);
        for (int i = 0; i < 3; ++i) {
            out_rgb[i] = R_Hdr_NitsToPQ(nits2020[i]);
        }
        return;
    }
    for (int i = 0; i < 3; ++i) {
        out_rgb[i] = R_Hdr_LinearToSrgb(Q_clipf(linear_rgb[i], 0.0f, 1.0f));
    }
}

/* 1-LSB triangular PDF dither offset in [-1/levels, +1/levels] matching GPU shaders. */
static inline float R_Hdr_TriangularDitherOffset(int px, int py, float levels)
{
    const float inv = (levels > 1.0f) ? (1.0f / levels) : (1.0f / 255.0f);
    const float ign1 = fmodf(52.9829189f * fmodf((float)px * 0.06711056f + (float)py * 0.00583715f, 1.0f), 1.0f);
    const float ign2 = fmodf(52.9829189f * fmodf((float)(px + 17) * 0.06711056f + (float)(py + 31) * 0.00583715f, 1.0f), 1.0f);
    const float tpdf = (ign1 + ign2) - 1.0f; /* [-1, +1] triangular distribution */
    return tpdf * inv;
}

/* Exposure discontinuity guard: forces instant auto-exposure snap on map loads,
 * camera teleports (>256 units), or color-pipeline/HDR-mode domain transitions. */
typedef struct {
    bool     initialized;
    uint32_t map_generation;
    uint32_t domain_key;
    vec3_t   last_vieworg;
} r_exposure_guard_t;

static inline bool R_ExposureGuard_ShouldSnap(r_exposure_guard_t *guard,
                                              uint32_t map_generation,
                                              uint32_t domain_key,
                                              const vec3_t vieworg)
{
    if (!guard)
        return false;
    bool snap = false;
    if (!guard->initialized ||
        guard->map_generation != map_generation ||
        guard->domain_key != domain_key) {
        snap = true;
    } else if (vieworg) {
        const float dx = vieworg[0] - guard->last_vieworg[0];
        const float dy = vieworg[1] - guard->last_vieworg[1];
        const float dz = vieworg[2] - guard->last_vieworg[2];
        if (dx * dx + dy * dy + dz * dz > (256.0f * 256.0f)) {
            snap = true;
        }
    }
    guard->initialized = true;
    guard->map_generation = map_generation;
    guard->domain_key = domain_key;
    if (vieworg) {
        VectorCopy(vieworg, guard->last_vieworg);
    }
    return snap;
}

/* Diagnostic Portable FloatMap (.pfm) linear HDR RGB writer (little-endian).
 * rgb_floats is bottom-to-top or top-to-bottom (controlled by flip_y) tightly
 * packed 3 floats per pixel. */
static inline bool R_Hdr_WritePFM(const char *path, int width, int height,
                                  const float *rgb_floats, bool flip_y)
{
    if (!path || !*path || width <= 0 || height <= 0 || !rgb_floats)
        return false;
    FILE *fp = fopen(path, "wb");
    if (!fp)
        return false;
    if (fprintf(fp, "PF\n%d %d\n-1.0\n", width, height) < 0) {
        fclose(fp);
        return false;
    }
    const size_t row_floats = (size_t)width * 3u;
    for (int y = 0; y < height; ++y) {
        const int src_y = flip_y ? (height - 1 - y) : y;
        const float *row = rgb_floats + (size_t)src_y * row_floats;
        if (fwrite(row, sizeof(float), row_floats, fp) != row_floats) {
            fclose(fp);
            return false;
        }
    }
    fclose(fp);
    return true;
}

#endif /* RENDERER_HDR_OUTPUT_H */
