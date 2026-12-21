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

#include <cstdint>
#include <string>
#include <vector>

namespace fntech2::ui {

/*
 * Synthesize a minimal, standards-compliant SFNT TrueType (.ttf) font binary
 * in memory from a 16x16-cell RGBA conchars bitmap atlas (ASCII 32..126).
 *
 * - Digits 0..9 and numeric punctuation keep strict tabular advance widths so
 *   live HUD counters never horizontally jitter.
 * - Alphabetic glyphs use tight proportional advances with clean inter-glyph
 *   breathing room.
 * - Dark baked drop-shadows inside classic game conchars are stripped when
 *   brighter glyph strokes exist, leaving crisp tintable rectilinear contours
 *   that scale sharply from 720p to 4K / 200% DPI under FreeType.
 *
 * Returns an empty vector if the atlas is invalid or contains too few glyphs.
 */
std::vector<uint8_t> BuildClassicTrueTypeFromConcharsRgba(
    const uint8_t *rgba,
    int atlas_w,
    int atlas_h,
    const std::string &family_name,
    bool bold_metrics = false);

/*
 * Synthesize fnTech2's clean-room built-in 8x8 retro geometric pixel font as a
 * TrueType (.ttf) binary in memory. Always succeeds (used both as the explicit
 * "Classic Pixel 8x8" HUD font choice and as a guaranteed fallback whenever a
 * game installation's conchars atlas is unavailable or in headless tests).
 */
std::vector<uint8_t> BuildBuiltinRetroPixelTrueType(
    const std::string &family_name = "fnTech2 Pixel",
    bool bold_metrics = false);

} // namespace fntech2::ui
