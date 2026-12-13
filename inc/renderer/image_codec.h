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

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "shared/shared.h"

// Decode PNG, JPEG, TGA, DDS, or KTX2 image data from memory into freshly allocated
// RGBA8 pixels (allocated via Z_TagMalloc(bytes, TAG_RENDERER)).
// Returns true on success and sets *out_w, *out_h, *out_rgba, and optional *out_has_alpha.
bool R_ImageCodec_DecodeMemory(const byte *data, size_t len, const char *ext_hint,
                               int *out_w, int *out_h, byte **out_rgba,
                               bool *out_has_alpha);

// Thread-safe variant allocating RGBA8 pixels via malloc() (caller frees with free())
// and touching no shared Zone or Com_SetLastError state (PERF-11 worker prefetch).
bool R_ImageCodec_DecodeMemoryMalloc(const byte *data, size_t len, const char *ext_hint,
                                     int *out_w, int *out_h, byte **out_rgba,
                                     bool *out_has_alpha);

// Write top-down tightly packed RGB24 pixels to disk in PNG, JPEG, or TGA format.
bool R_ImageCodec_WritePNG(const char *path, int width, int height,
                           const byte *rgb, int compression);
bool R_ImageCodec_WriteJPG(const char *path, int width, int height,
                           const byte *rgb, int quality);
bool R_ImageCodec_WriteTGA(const char *path, int width, int height,
                           const byte *rgb);
