/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "shared/shared.h"

/*
 * REND-06: Tiered Procedural GPU Particle FX Atlas & Classifier.
 *
 *   r_particles_style 0 ("classic"):  authentic crisp 1997 square pixel
 *   r_particles_style 1 ("soft"):     smooth anti-aliased radial particle
 *   r_particles_style 2 ("enhanced"): zero-retail-asset 4x1 procedural atlas
 *       tile 0: glowing ember / soft spark
 *       tile 1: wispy smoke plume
 *       tile 2: velocity-stretched directional spark streak
 *       tile 3: blood droplet / hollow underwater bubble ring
 */

enum {
    R_PARTICLES_CLASSIC  = 0,
    R_PARTICLES_SOFT     = 1,
    R_PARTICLES_ENHANCED = 2,
};

#define R_PARTICLE_ATLAS_COLS       4
#define R_PARTICLE_ATLAS_TILE_SIZE  64
#define R_PARTICLE_ATLAS_WIDTH      (R_PARTICLE_ATLAS_COLS * R_PARTICLE_ATLAS_TILE_SIZE)
#define R_PARTICLE_ATLAS_HEIGHT     R_PARTICLE_ATLAS_TILE_SIZE

typedef enum {
    R_PART_TILE_EMBER  = 0,
    R_PART_TILE_SMOKE  = 1,
    R_PART_TILE_SPARK  = 2,
    R_PART_TILE_BUBBLE = 3,
} r_particle_tile_t;

static inline int R_Particles_ClampStyle(int style)
{
    if (style <= R_PARTICLES_CLASSIC)
        return R_PARTICLES_CLASSIC;
    if (style >= R_PARTICLES_ENHANCED)
        return R_PARTICLES_ENHANCED;
    return R_PARTICLES_SOFT;
}

/* Generates a 16x16 RGBA8 texture for classic (square) or soft (radial AA). */
void R_Particle_GenerateBasicRGBA(int style, byte *rgba_out_16x16);

/* Generates the 256x64 (4x1 tiles) enhanced procedural RGBA8 particle atlas. */
void R_Particle_GenerateEnhancedAtlasRGBA(byte *rgba_out_256x64);

/* Deterministic cross-renderer classification for enhanced particles. */
void R_Particle_ClassifyEnhanced(color_t rgba, float alpha, bool underwater,
                                 r_particle_tile_t *out_tile,
                                 bool *out_additive,
                                 float *out_scale_mult);
