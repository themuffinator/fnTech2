/*
Copyright (C) 2026 WORR / fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "shared/shared.h"
#include "renderer/ktx2.h"

typedef void *(*r_dds_alloc_fn)(size_t size);

/* Parse a DDS texture (legacy DXT1/3/5/ATI1/ATI2 or DX10 BC1-BC7) retaining all
   valid pre-authored mip levels for direct GPU compressed texture upload (PERF-08).
   Returns Q_ERR_SUCCESS on compressed BC1-BC7 parse, Q_ERR_UNKNOWN_FORMAT if the
   DDS is uncompressed (caller falls back to R_DecodeDDS), or a negative Q_ERR_*. */
int R_ParseDDS(const byte *rawdata, size_t rawlen,
               r_compressed_image_t *out_img,
               r_dds_alloc_fn alloc_fn,
               void (*free_fn)(void *));

int R_DecodeDDS(const byte *rawdata, size_t rawlen,
                int *out_width, int *out_height,
                byte **out_rgba, bool *out_has_alpha,
                r_dds_alloc_fn alloc_fn);

/* Decode a single 16-byte Khronos BC7 block into 4x4 RGBA8 pixels. */
void R_DDS_DecodeBC7Block(const byte *block, uint8_t out_rgba[16][4], bool *has_alpha);
