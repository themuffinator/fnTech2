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

/*
 * Versioned fixed-width OpenGL shader program key (PERF-12).
 *
 * Replaces the single 64-bit glStateBits_t shader lookup key (which reached
 * 56/64 bits used) with an extensible 192-bit versioned key supporting
 * PERF-08 (GPU lightstyles), PERF-09 (instancing, bindless, MDI, GPU
 * dotshading/colorize), PERF-12 (SSBO lights/shadows), and future REND-09..12
 * features without 64-bit bitmask overflow.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GL_PROGRAM_KEY_VERSION 2u

/* Extended shader flags (ext_bits, 64 fresh bits beyond legacy glStateBits_t) */
#define GLSEXT_NONE                 0ULL
#define GLSEXT_GPU_LIGHTSTYLES      (1ULL << 0)  /* PERF-08: GPU 4-style lightmap blend */
#define GLSEXT_SSBO_LIGHTS          (1ULL << 1)  /* PERF-12: Tier 2+ SSBO light/shadow tables */
#define GLSEXT_INSTANCED_MESH       (1ULL << 2)  /* PERF-09: GPU instanced MD2/MD3/MD5 */
#define GLSEXT_INSTANCED_BMODEL     (1ULL << 3)  /* PERF-09: GPU instanced bmodels */
#define GLSEXT_INSTANCED_PARTICLE   (1ULL << 4)  /* PERF-09: GPU instanced particles/beams */
#define GLSEXT_BINDLESS_WORLD       (1ULL << 5)  /* PERF-09: GL_ARB_bindless_texture + MDI */
#define GLSEXT_GPU_DOTSHADING       (1ULL << 6)  /* PERF-09: GPU dot-product alias shading */
#define GLSEXT_GPU_ITEM_COLORIZE    (1ULL << 7)  /* PERF-09: Single-pass item colorize */
#define GLSEXT_LINEAR_HDR           (1ULL << 8)  /* Reserved for REND-09 linear HDR */
#define GLSEXT_PBR_MATERIAL         (1ULL << 9)  /* Reserved for REND-10 PBR */
#define GLSEXT_VOLUMETRIC_FOG       (1ULL << 10) /* Reserved for REND-12 volumetrics */
#define GLSEXT_MESH_ENVMAP          (1ULL << 11) /* KMQuake2 / Blendo spherical envmap UVs */
#define GLSEXT_RETRO_3D             (1ULL << 12) /* PSX vertex snap/affine UV or N64 3-point filter */
#define GLSEXT_DEPTH_FADE           (1ULL << 13) /* REND-08: depth-fade soft particles */
#define GLSEXT_PLAYER_RIMLIGHT      (1ULL << 14) /* Single-pass Fresnel player rimlight */
#define GLSEXT_PLAYER_OUTLINE       (1ULL << 15) /* Clip-space normal-extruded player outline */
#define GLSEXT_DEFERRED_CAUSTICS    (1ULL << 16) /* Ultra deferred screen-space underwater caustics */
#define GLSEXT_LAVA_HEAT_HAZE       (1ULL << 17) /* Volumetric solid-occluded lava heat haze */
#define GLSEXT_VOLUMETRIC_OPAQUE    (1ULL << 18) /* REND-12: pre-transparent bilateral opaque volumetric blend */
#define GLSEXT_ENHANCED_FX          (1ULL << 19) /* REND-22: GPU-instanced premultiplied Enhanced FX & Gore FX */
#define GLSEXT_FX_DISTORTION        (1ULL << 20) /* REND-22: Depth-validated refractive FX distortion */
#define GLSEXT_BLOOD_DECALS         (1ULL << 21) /* REND-22: PBR wet-blood surface decals (Pass 2: scatter + meniscus spec) */
#define GLSEXT_BLOOD_DECALS_STAIN   (1ULL << 22) /* REND-22: Optical Beer-Lambert blood stain (Pass 1: multiplicative absorb) */

typedef struct {
    uint64_t core_bits;     /* GLS_SHADER_MASK bits (0..63) */
    uint64_t ext_bits;      /* GLSEXT_* bits (64..127) */
    uint32_t variant_flags; /* Extra specialization / pass variant bits */
    uint32_t key_version;   /* GL_PROGRAM_KEY_VERSION */
} glProgramKey_t;

_Static_assert(sizeof(glProgramKey_t) == 24, "glProgramKey_t must be packed 24 bytes");

static inline glProgramKey_t GL_MakeProgramKey(uint64_t core_bits,
                                               uint64_t ext_bits,
                                               uint32_t variant_flags)
{
    glProgramKey_t k;
    k.core_bits = core_bits;
    k.ext_bits = ext_bits;
    k.variant_flags = variant_flags;
    k.key_version = GL_PROGRAM_KEY_VERSION;
    return k;
}

static inline uint32_t GL_ProgramKey_Hash(const void *key_ptr)
{
    const glProgramKey_t *k = (const glProgramKey_t *)key_ptr;
    uint64_t h = UINT64_C(0x9e3779b97f4a7c15);
    uint64_t v0 = k->core_bits;
    uint64_t v1 = k->ext_bits;
    uint64_t v2 = ((uint64_t)k->key_version << 32) | (uint64_t)k->variant_flags;

    v0 ^= v0 >> 30;
    v0 *= UINT64_C(0xbf58476d1ce4e5b9);
    v0 ^= v0 >> 27;
    v0 *= UINT64_C(0x94d049bb133111eb);
    h ^= v0 ^ (v0 >> 31);

    h = (h * UINT64_C(0x100000001b3)) ^ v1;
    h ^= h >> 33;
    h *= UINT64_C(0xff51afd7ed558ccd);
    h ^= h >> 33;

    h = (h * UINT64_C(0x100000001b3)) ^ v2;
    h ^= h >> 33;
    h *= UINT64_C(0xc4ceb9fe1a85ec53);
    h ^= h >> 33;

    return (uint32_t)(h ^ (h >> 32));
}

static inline bool GL_ProgramKey_Equal(const void *a_ptr, const void *b_ptr)
{
    const glProgramKey_t *a = (const glProgramKey_t *)a_ptr;
    const glProgramKey_t *b = (const glProgramKey_t *)b_ptr;
    return a->core_bits == b->core_bits &&
           a->ext_bits == b->ext_bits &&
           a->variant_flags == b->variant_flags &&
           a->key_version == b->key_version;
}

#ifdef __cplusplus
}
#endif
