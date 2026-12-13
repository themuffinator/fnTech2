/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "renderer/fx_atlas.h"

#include <math.h>
#include <string.h>

void R_Particle_GenerateBasicRGBA(int style, byte *rgba_out_16x16)
{
    if (!rgba_out_16x16)
        return;

    const int clamped = R_Particles_ClampStyle(style);
    if (clamped == R_PARTICLES_CLASSIC) {
        memset(rgba_out_16x16, 0, 16 * 16 * 4);
        for (int y = 3; y <= 12; y++) {
            for (int x = 3; x <= 12; x++) {
                byte *dst = rgba_out_16x16 + (y * 16 + x) * 4;
                dst[0] = 255;
                dst[1] = 255;
                dst[2] = 255;
                dst[3] = (byte)(255.0f * 0.6f);
            }
        }
        return;
    }

    /* Soft anti-aliased radial particle (16x16) */
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            float dx = ((float)x + 0.5f - 8.0f) / 7.0f;
            float dy = ((float)y + 0.5f - 8.0f) / 7.0f;
            float r = sqrtf(dx * dx + dy * dy);
            float a = Q_clipf(1.0f - r, 0.0f, 1.0f);
            a = a * a * (3.0f - 2.0f * a);
            byte *dst = rgba_out_16x16 + (y * 16 + x) * 4;
            dst[0] = 255;
            dst[1] = 255;
            dst[2] = 255;
            dst[3] = (byte)Q_clip((int)(a * 255.0f + 0.5f), 0, 255);
        }
    }
}

static float R_Part_Hash2D(int x, int y, uint32_t seed)
{
    uint32_t h = (uint32_t)(x * 374761393) ^ (uint32_t)(y * 668265263) ^ (seed * 2246822519u);
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= (h >> 16);
    return (float)(h & 0xffffu) * (1.0f / 65535.0f);
}

static float R_Part_Noise(float x, float y, uint32_t seed)
{
    int ix = (int)floorf(x);
    int iy = (int)floorf(y);
    float fx = x - (float)ix;
    float fy = y - (float)iy;
    fx = fx * fx * (3.0f - 2.0f * fx);
    fy = fy * fy * (3.0f - 2.0f * fy);
    float a = R_Part_Hash2D(ix, iy, seed) +
              (R_Part_Hash2D(ix + 1, iy, seed) - R_Part_Hash2D(ix, iy, seed)) * fx;
    float b = R_Part_Hash2D(ix, iy + 1, seed) +
              (R_Part_Hash2D(ix + 1, iy + 1, seed) - R_Part_Hash2D(ix, iy + 1, seed)) * fx;
    return a + (b - a) * fy;
}

void R_Particle_GenerateEnhancedAtlasRGBA(byte *rgba_out_256x64)
{
    if (!rgba_out_256x64)
        return;

    memset(rgba_out_256x64, 0, R_PARTICLE_ATLAS_WIDTH * R_PARTICLE_ATLAS_HEIGHT * 4);

    for (int tile = 0; tile < R_PARTICLE_ATLAS_COLS; tile++) {
        for (int py = 0; py < R_PARTICLE_ATLAS_TILE_SIZE; py++) {
            for (int px = 0; px < R_PARTICLE_ATLAS_TILE_SIZE; px++) {
                const float u = ((float)px + 0.5f) / (float)R_PARTICLE_ATLAS_TILE_SIZE;
                const float v = ((float)py + 0.5f) / (float)R_PARTICLE_ATLAS_TILE_SIZE;
                const float dx = u * 2.0f - 1.0f;
                const float dy = v * 2.0f - 1.0f;
                const float dist = sqrtf(dx * dx + dy * dy);
                float lum = 1.0f;
                float a = 0.0f;

                if (tile == R_PART_TILE_EMBER) {
                    /* Soft glowing ember with bright hot core */
                    float fall = Q_clipf(1.0f - dist, 0.0f, 1.0f);
                    a = powf(fall, 1.85f);
                    lum = 0.75f + 0.25f * powf(fall, 3.0f);
                } else if (tile == R_PART_TILE_SMOKE) {
                    /* Wispy multi-octave smoke puff */
                    float n = R_Part_Noise(u * 5.0f, v * 5.0f, 19u) * 0.65f +
                              R_Part_Noise(u * 11.0f, v * 11.0f, 47u) * 0.35f;
                    float radial = Q_clipf(1.0f - dist / (0.76f + n * 0.24f), 0.0f, 1.0f);
                    a = powf(radial, 1.45f) * (0.55f + 0.45f * n);
                    lum = 0.82f + 0.18f * n;
                } else if (tile == R_PART_TILE_SPARK) {
                    /* Directional bright spark streak (elongated along X) */
                    float sx = dx * 0.85f;
                    float sy = dy * 2.65f;
                    float sd = sqrtf(sx * sx + sy * sy);
                    float core = Q_clipf(1.0f - sd, 0.0f, 1.0f);
                    float halo = Q_clipf(1.0f - dist, 0.0f, 1.0f);
                    a = Q_clipf(powf(core, 1.6f) * 0.95f + powf(halo, 3.0f) * 0.35f, 0.0f, 1.0f);
                    lum = 0.85f + 0.15f * core;
                } else {
                    /* Tile 3: hollow underwater bubble / glossy droplet ring */
                    float ring = Q_clipf(1.0f - fabsf(dist - 0.64f) / 0.24f, 0.0f, 1.0f);
                    float spec_d = sqrtf((dx + 0.28f) * (dx + 0.28f) + (dy + 0.28f) * (dy + 0.28f));
                    float spec = Q_clipf(1.0f - spec_d / 0.26f, 0.0f, 1.0f);
                    float fill = Q_clipf(1.0f - dist / 0.85f, 0.0f, 1.0f) * 0.24f;
                    a = Q_clipf(ring * 0.82f + spec * 0.90f + fill, 0.0f, 1.0f);
                    lum = 0.78f + 0.22f * spec;
                }

                float border = Q_clipf((0.96f - dist) / 0.08f, 0.0f, 1.0f);
                a *= border;

                const int gx = tile * R_PARTICLE_ATLAS_TILE_SIZE + px;
                byte *dst = rgba_out_256x64 + (py * R_PARTICLE_ATLAS_WIDTH + gx) * 4;
                byte c = (byte)Q_clip((int)(lum * 255.0f + 0.5f), 0, 255);
                dst[0] = c;
                dst[1] = c;
                dst[2] = c;
                dst[3] = (byte)Q_clip((int)(a * 255.0f + 0.5f), 0, 255);
            }
        }
    }
}

void R_Particle_ClassifyEnhanced(color_t rgba, float alpha, bool underwater,
                                 r_particle_tile_t *out_tile,
                                 bool *out_additive,
                                 float *out_scale_mult)
{
    (void)alpha;
    const float r = rgba.r * (1.0f / 255.0f);
    const float g = rgba.g * (1.0f / 255.0f);
    const float b = rgba.b * (1.0f / 255.0f);
    const float maxc = max(r, max(g, b));
    const float minc = min(r, min(g, b));
    const float sat = (maxc > 0.01f) ? ((maxc - minc) / maxc) : 0.0f;

    r_particle_tile_t tile = R_PART_TILE_EMBER;
    bool additive = false;
    float scale_mult = 1.25f;

    if (underwater && b >= r * 0.95f && maxc > 0.35f) {
        tile = R_PART_TILE_BUBBLE;
        additive = false;
        scale_mult = 1.35f;
    } else if (sat < 0.22f) {
        /* Neutral gray / white smoke & dust plumes */
        tile = R_PART_TILE_SMOKE;
        additive = false;
        scale_mult = 1.85f;
    } else if (r > 0.35f && g < r * 0.32f && b < r * 0.32f) {
        /* Deep crimson blood droplets */
        tile = R_PART_TILE_SMOKE;
        additive = false;
        scale_mult = 1.35f;
    } else if (maxc > 0.72f && ((r > 0.75f && g > 0.35f) || (b > 0.65f && g > 0.55f))) {
        /* Hot yellow/orange sparks & bright cyan rail/plasma sparks */
        tile = R_PART_TILE_SPARK;
        additive = true;
        scale_mult = 1.55f;
    } else {
        /* Glowing warm/colored embers */
        tile = R_PART_TILE_EMBER;
        additive = maxc > 0.55f;
        scale_mult = 1.35f;
    }

    if (out_tile)
        *out_tile = tile;
    if (out_additive)
        *out_additive = additive;
    if (out_scale_mult)
        *out_scale_mult = scale_mult;
}
