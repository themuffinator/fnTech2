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

#include "rml_classic_font.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace fntech2::ui {
namespace {

constexpr int kFirstChar = 32;
constexpr int kLastChar  = 126;
constexpr int kCharCount = (kLastChar - kFirstChar) + 1; /* 95 printable ASCII chars */
constexpr int kNumGlyphs = kCharCount + 1;               /* glyph 0 = .notdef, 1..95 = ASCII 32..126 */
constexpr int kUnitsPerEm = 1024;
constexpr int kAscender   = 896;
constexpr int kDescender  = -128;

/*
 * Clean-room 8x8 geometric retro FPS bitmap font for ASCII 32..126.
 * Bit 7 = leftmost pixel (col 0), Bit 0 = rightmost pixel (col 7).
 * Uppercase letters & digits occupy rows 0..6 (sitting cleanly on baseline y=0),
 * leaving row 7 for lowercase descenders (g, j, p, q, y) and comma/semicolon.
 */
static const uint8_t kRetroFont8x8[kCharCount][8] = {
    /* 32 ' ' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 33 '!' */ {0x30, 0x30, 0x30, 0x30, 0x30, 0x00, 0x30, 0x00},
    /* 34 '"' */ {0x6C, 0x6C, 0x48, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 35 '#' */ {0x6C, 0xFE, 0x6C, 0x6C, 0xFE, 0x6C, 0x00, 0x00},
    /* 36 '$' */ {0x18, 0x7E, 0xC0, 0x7C, 0x06, 0xFC, 0x18, 0x00},
    /* 37 '%' */ {0xC6, 0xCC, 0x18, 0x30, 0x66, 0xC6, 0x00, 0x00},
    /* 38 '&' */ {0x38, 0x6C, 0x38, 0x76, 0xDC, 0xCC, 0x76, 0x00},
    /* 39 ''' */ {0x30, 0x30, 0x60, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 40 '(' */ {0x18, 0x30, 0x60, 0x60, 0x60, 0x30, 0x18, 0x00},
    /* 41 ')' */ {0x60, 0x30, 0x18, 0x18, 0x18, 0x30, 0x60, 0x00},
    /* 42 '*' */ {0x00, 0x66, 0x3C, 0xFF, 0x3C, 0x66, 0x00, 0x00},
    /* 43 '+' */ {0x00, 0x18, 0x18, 0x7E, 0x18, 0x18, 0x00, 0x00},
    /* 44 ',' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x30, 0x60},
    /* 45 '-' */ {0x00, 0x00, 0x00, 0x7E, 0x00, 0x00, 0x00, 0x00},
    /* 46 '.' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x30, 0x30, 0x00},
    /* 47 '/' */ {0x06, 0x0C, 0x18, 0x30, 0x60, 0xC0, 0x80, 0x00},
    /* 48 '0' */ {0x7C, 0xC6, 0xCE, 0xDE, 0xF6, 0xE6, 0x7C, 0x00},
    /* 49 '1' */ {0x30, 0x70, 0x30, 0x30, 0x30, 0x30, 0xFC, 0x00},
    /* 50 '2' */ {0x7C, 0xC6, 0x06, 0x3C, 0x60, 0xC0, 0xFE, 0x00},
    /* 51 '3' */ {0x7C, 0xC6, 0x06, 0x3C, 0x06, 0xC6, 0x7C, 0x00},
    /* 52 '4' */ {0x1C, 0x3C, 0x6C, 0xCC, 0xFE, 0x0C, 0x0C, 0x00},
    /* 53 '5' */ {0xFE, 0xC0, 0xFC, 0x06, 0x06, 0xC6, 0x7C, 0x00},
    /* 54 '6' */ {0x7C, 0xC0, 0xFC, 0xC6, 0xC6, 0xC6, 0x7C, 0x00},
    /* 55 '7' */ {0xFE, 0xC6, 0x0C, 0x18, 0x30, 0x30, 0x30, 0x00},
    /* 56 '8' */ {0x7C, 0xC6, 0xC6, 0x7C, 0xC6, 0xC6, 0x7C, 0x00},
    /* 57 '9' */ {0x7C, 0xC6, 0xC6, 0x7E, 0x06, 0x0C, 0x78, 0x00},
    /* 58 ':' */ {0x00, 0x30, 0x30, 0x00, 0x30, 0x30, 0x00, 0x00},
    /* 59 ';' */ {0x00, 0x30, 0x30, 0x00, 0x30, 0x30, 0x60, 0x00},
    /* 60 '<' */ {0x0C, 0x18, 0x30, 0x60, 0x30, 0x18, 0x0C, 0x00},
    /* 61 '=' */ {0x00, 0x00, 0x7E, 0x00, 0x7E, 0x00, 0x00, 0x00},
    /* 62 '>' */ {0x60, 0x30, 0x18, 0x0C, 0x18, 0x30, 0x60, 0x00},
    /* 63 '?' */ {0x7C, 0xC6, 0x0C, 0x18, 0x18, 0x00, 0x18, 0x00},
    /* 64 '@' */ {0x7C, 0xC6, 0xDE, 0xDE, 0xDC, 0xC0, 0x7C, 0x00},
    /* 65 'A' */ {0x38, 0x6C, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0x00},
    /* 66 'B' */ {0xFC, 0xC6, 0xC6, 0xFC, 0xC6, 0xC6, 0xFC, 0x00},
    /* 67 'C' */ {0x7C, 0xC6, 0xC0, 0xC0, 0xC0, 0xC6, 0x7C, 0x00},
    /* 68 'D' */ {0xF8, 0xCC, 0xC6, 0xC6, 0xC6, 0xCC, 0xF8, 0x00},
    /* 69 'E' */ {0xFE, 0xC0, 0xC0, 0xF8, 0xC0, 0xC0, 0xFE, 0x00},
    /* 70 'F' */ {0xFE, 0xC0, 0xC0, 0xF8, 0xC0, 0xC0, 0xC0, 0x00},
    /* 71 'G' */ {0x7C, 0xC6, 0xC0, 0xCE, 0xC6, 0xC6, 0x7E, 0x00},
    /* 72 'H' */ {0xC6, 0xC6, 0xC6, 0xFE, 0xC6, 0xC6, 0xC6, 0x00},
    /* 73 'I' */ {0x78, 0x30, 0x30, 0x30, 0x30, 0x30, 0x78, 0x00},
    /* 74 'J' */ {0x1E, 0x0C, 0x0C, 0x0C, 0xCC, 0xCC, 0x78, 0x00},
    /* 75 'K' */ {0xC6, 0xCC, 0xD8, 0xF0, 0xD8, 0xCC, 0xC6, 0x00},
    /* 76 'L' */ {0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xC0, 0xFE, 0x00},
    /* 77 'M' */ {0xC6, 0xEE, 0xFE, 0xD6, 0xC6, 0xC6, 0xC6, 0x00},
    /* 78 'N' */ {0xC6, 0xE6, 0xF6, 0xDE, 0xCE, 0xC6, 0xC6, 0x00},
    /* 79 'O' */ {0x7C, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00},
    /* 80 'P' */ {0xFC, 0xC6, 0xC6, 0xFC, 0xC0, 0xC0, 0xC0, 0x00},
    /* 81 'Q' */ {0x7C, 0xC6, 0xC6, 0xC6, 0xD6, 0xCC, 0x76, 0x00},
    /* 82 'R' */ {0xFC, 0xC6, 0xC6, 0xFC, 0xD8, 0xCC, 0xC6, 0x00},
    /* 83 'S' */ {0x7C, 0xC6, 0xC0, 0x7C, 0x06, 0xC6, 0x7C, 0x00},
    /* 84 'T' */ {0xFC, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x00},
    /* 85 'U' */ {0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0xC6, 0x7C, 0x00},
    /* 86 'V' */ {0xC6, 0xC6, 0xC6, 0xC6, 0x6C, 0x38, 0x10, 0x00},
    /* 87 'W' */ {0xC6, 0xC6, 0xC6, 0xD6, 0xFE, 0xEE, 0xC6, 0x00},
    /* 88 'X' */ {0xC6, 0x6C, 0x38, 0x38, 0x6C, 0xC6, 0xC6, 0x00},
    /* 89 'Y' */ {0xCC, 0xCC, 0x78, 0x30, 0x30, 0x30, 0x30, 0x00},
    /* 90 'Z' */ {0xFE, 0x06, 0x0C, 0x18, 0x30, 0x60, 0xFE, 0x00},
    /* 91 '[' */ {0x78, 0x60, 0x60, 0x60, 0x60, 0x60, 0x78, 0x00},
    /* 92 '\' */ {0xC0, 0x60, 0x30, 0x18, 0x0C, 0x06, 0x02, 0x00},
    /* 93 ']' */ {0x78, 0x18, 0x18, 0x18, 0x18, 0x18, 0x78, 0x00},
    /* 94 '^' */ {0x10, 0x38, 0x6C, 0xC6, 0x00, 0x00, 0x00, 0x00},
    /* 95 '_' */ {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFE, 0x00},
    /* 96 '`' */ {0x60, 0x30, 0x18, 0x00, 0x00, 0x00, 0x00, 0x00},
    /* 97 'a' */ {0x00, 0x00, 0x7C, 0x06, 0x7E, 0xC6, 0x7E, 0x00},
    /* 98 'b' */ {0xC0, 0xC0, 0xFC, 0xC6, 0xC6, 0xC6, 0xFC, 0x00},
    /* 99 'c' */ {0x00, 0x00, 0x7C, 0xC6, 0xC0, 0xC6, 0x7C, 0x00},
    /* 100 'd' */ {0x06, 0x06, 0x7E, 0xC6, 0xC6, 0xC6, 0x7E, 0x00},
    /* 101 'e' */ {0x00, 0x00, 0x7C, 0xC6, 0xFE, 0xC0, 0x7C, 0x00},
    /* 102 'f' */ {0x3C, 0x60, 0xF8, 0x60, 0x60, 0x60, 0x60, 0x00},
    /* 103 'g' */ {0x00, 0x00, 0x7E, 0xC6, 0xC6, 0x7E, 0x06, 0x7C},
    /* 104 'h' */ {0xC0, 0xC0, 0xFC, 0xC6, 0xC6, 0xC6, 0xC6, 0x00},
    /* 105 'i' */ {0x30, 0x00, 0x70, 0x30, 0x30, 0x30, 0x78, 0x00},
    /* 106 'j' */ {0x18, 0x00, 0x38, 0x18, 0x18, 0x18, 0x98, 0x70},
    /* 107 'k' */ {0xC0, 0xC0, 0xCC, 0xD8, 0xF0, 0xD8, 0xCC, 0x00},
    /* 108 'l' */ {0x70, 0x30, 0x30, 0x30, 0x30, 0x30, 0x78, 0x00},
    /* 109 'm' */ {0x00, 0x00, 0xEC, 0xFE, 0xD6, 0xC6, 0xC6, 0x00},
    /* 110 'n' */ {0x00, 0x00, 0xFC, 0xC6, 0xC6, 0xC6, 0xC6, 0x00},
    /* 111 'o' */ {0x00, 0x00, 0x7C, 0xC6, 0xC6, 0xC6, 0x7C, 0x00},
    /* 112 'p' */ {0x00, 0x00, 0xFC, 0xC6, 0xC6, 0xFC, 0xC0, 0xC0},
    /* 113 'q' */ {0x00, 0x00, 0x7E, 0xC6, 0xC6, 0x7E, 0x06, 0x06},
    /* 114 'r' */ {0x00, 0x00, 0xDC, 0xE6, 0xC0, 0xC0, 0xC0, 0x00},
    /* 115 's' */ {0x00, 0x00, 0x7E, 0xC0, 0x7C, 0x06, 0xFC, 0x00},
    /* 116 't' */ {0x30, 0x30, 0xFC, 0x30, 0x30, 0x36, 0x1C, 0x00},
    /* 117 'u' */ {0x00, 0x00, 0xC6, 0xC6, 0xC6, 0xC6, 0x7E, 0x00},
    /* 118 'v' */ {0x00, 0x00, 0xC6, 0xC6, 0x6C, 0x38, 0x10, 0x00},
    /* 119 'w' */ {0x00, 0x00, 0xC6, 0xC6, 0xD6, 0xFE, 0x6C, 0x00},
    /* 120 'x' */ {0x00, 0x00, 0xC6, 0x6C, 0x38, 0x6C, 0xC6, 0x00},
    /* 121 'y' */ {0x00, 0x00, 0xC6, 0xC6, 0xC6, 0x7E, 0x06, 0x7C},
    /* 122 'z' */ {0x00, 0x00, 0xFE, 0x0C, 0x38, 0x60, 0xFE, 0x00},
    /* 123 '{' */ {0x1C, 0x30, 0x30, 0xE0, 0x30, 0x30, 0x1C, 0x00},
    /* 124 '|' */ {0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x30, 0x00},
    /* 125 '}' */ {0xE0, 0x30, 0x30, 0x1C, 0x30, 0x30, 0xE0, 0x00},
    /* 126 '~' */ {0x76, 0xDC, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00},
};

struct RectBox {
    int16_t x0, y0, x1, y1;
};

struct GlyphData {
    std::vector<RectBox> rects;
    uint16_t advance = 768;
    int16_t lsb = 0;
    int16_t xMin = 0, yMin = 0, xMax = 0, yMax = 0;
};

void PushU8(std::vector<uint8_t> &buf, uint8_t v)
{
    buf.push_back(v);
}

void PushU16(std::vector<uint8_t> &buf, uint16_t v)
{
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void PushI16(std::vector<uint8_t> &buf, int16_t v)
{
    PushU16(buf, static_cast<uint16_t>(v));
}

void PushU32(std::vector<uint8_t> &buf, uint32_t v)
{
    buf.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    buf.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    buf.push_back(static_cast<uint8_t>(v & 0xFFu));
}

void WriteU32At(std::vector<uint8_t> &buf, size_t offset, uint32_t v)
{
    buf[offset + 0] = static_cast<uint8_t>((v >> 24) & 0xFFu);
    buf[offset + 1] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    buf[offset + 2] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    buf[offset + 3] = static_cast<uint8_t>(v & 0xFFu);
}

uint32_t CalcTableChecksum(const std::vector<uint8_t> &data)
{
    uint32_t sum = 0;
    const size_t n = data.size();
    for (size_t i = 0; i < n; i += 4) {
        uint32_t w = 0;
        for (size_t b = 0; b < 4; ++b) {
            w = (w << 8) | ((i + b < n) ? static_cast<uint32_t>(data[i + b]) : 0u);
        }
        sum += w;
    }
    return sum;
}

bool IsTabularChar(int ch)
{
    return (ch >= '0' && ch <= '9') ||
           ch == '+' || ch == '-' || ch == '/' || ch == '$' || ch == '%';
}

/* Convert a square grid_dim x grid_dim binary pixel mask (row-major, top-to-bottom)
 * into disjoint merged rectilinear TrueType boxes. */
GlyphData BuildGlyphFromMask(const uint8_t *mask, int grid_dim, int ascii_ch, bool force_tabular)
{
    GlyphData g;
    const int step = kUnitsPerEm / grid_dim;

    int min_c = grid_dim, max_c = -1;
    int min_r = grid_dim, max_r = -1;
    for (int r = 0; r < grid_dim; ++r) {
        for (int c = 0; c < grid_dim; ++c) {
            if (mask[r * grid_dim + c]) {
                min_c = std::min(min_c, c);
                max_c = std::max(max_c, c);
                min_r = std::min(min_r, r);
                max_r = std::max(max_r, r);
            }
        }
    }

    if (max_c < min_c) {
        /* Whitespace or blank glyph */
        g.advance = (ascii_ch == ' ') ? static_cast<uint16_t>((grid_dim * 5 / 8) * step)
                                      : static_cast<uint16_t>((grid_dim * 6 / 8) * step);
        g.lsb = 0;
        return g;
    }

    const bool tabular = force_tabular || IsTabularChar(ascii_ch);
    const int glyph_cols = (max_c - min_c) + 1;
    const int gap_cols = std::max(1, grid_dim / 8);
    int x_shift = 0;
    if (tabular) {
        /* Center narrow tabular glyphs (like '1' or '+') cleanly inside a fixed box
         * while guaranteeing at least 1 cell of breathing room on full-width glyphs. */
        const int adv_cols = std::max(grid_dim, glyph_cols + gap_cols);
        const int pad_left = std::max(0, (adv_cols - gap_cols - glyph_cols) / 2);
        x_shift = (pad_left - min_c) * step;
        g.advance = static_cast<uint16_t>(adv_cols * step);
    } else {
        /* Trim excess empty columns while preserving crisp 1-cell proportional gap */
        const int min_adv_cols = std::max(3, (grid_dim * 3) / 8);
        const int adv_cols = std::clamp(glyph_cols + gap_cols, min_adv_cols, grid_dim + gap_cols);
        x_shift = -min_c * step;
        g.advance = static_cast<uint16_t>(adv_cols * step);
    }

    /* Extract horizontal runs per row and vertically merge identical [c0, c1) spans */
    struct RowRun { int c0, c1, r0, r1; };
    std::vector<RowRun> active;
    std::vector<RowRun> finished;

    for (int r = 0; r < grid_dim; ++r) {
        std::vector<std::pair<int, int>> runs;
        int c = 0;
        while (c < grid_dim) {
            if (!mask[r * grid_dim + c]) {
                ++c;
                continue;
            }
            int c0 = c;
            while (c < grid_dim && mask[r * grid_dim + c]) ++c;
            runs.emplace_back(c0, c);
        }

        std::vector<RowRun> next_active;
        std::vector<bool> matched(runs.size(), false);
        for (const auto &a : active) {
            bool extended = false;
            for (size_t i = 0; i < runs.size(); ++i) {
                if (!matched[i] && runs[i].first == a.c0 && runs[i].second == a.c1) {
                    RowRun rr = a;
                    rr.r1 = r + 1;
                    next_active.push_back(rr);
                    matched[i] = true;
                    extended = true;
                    break;
                }
            }
            if (!extended) {
                finished.push_back(a);
            }
        }
        for (size_t i = 0; i < runs.size(); ++i) {
            if (!matched[i]) {
                next_active.push_back(RowRun{ runs[i].first, runs[i].second, r, r + 1 });
            }
        }
        active = std::move(next_active);
    }
    for (const auto &a : active) finished.push_back(a);

    bool first_box = true;
    for (const auto &rr : finished) {
        RectBox box;
        box.x0 = static_cast<int16_t>(rr.c0 * step + x_shift);
        box.x1 = static_cast<int16_t>(rr.c1 * step + x_shift);
        box.y1 = static_cast<int16_t>(kAscender - rr.r0 * step);
        box.y0 = static_cast<int16_t>(kAscender - rr.r1 * step);
        if (box.x1 <= box.x0 || box.y1 <= box.y0) continue;
        g.rects.push_back(box);
        if (first_box) {
            g.xMin = box.x0; g.xMax = box.x1;
            g.yMin = box.y0; g.yMax = box.y1;
            first_box = false;
        } else {
            g.xMin = std::min(g.xMin, box.x0);
            g.xMax = std::max(g.xMax, box.x1);
            g.yMin = std::min(g.yMin, box.y0);
            g.yMax = std::max(g.yMax, box.y1);
        }
    }
    g.lsb = first_box ? 0 : g.xMin;
    return g;
}

std::vector<uint8_t> AssembleSfntTrueType(
    const std::array<GlyphData, kNumGlyphs> &glyphs,
    const std::string &family_name,
    bool bold_metrics)
{
    /* 1. Build glyf & loca (32-bit offsets) */
    std::vector<uint8_t> glyf;
    std::vector<uint32_t> loca_offsets;
    loca_offsets.reserve(kNumGlyphs + 1);

    int16_t font_xMin = 0, font_yMin = 0, font_xMax = 0, font_yMax = 0;
    bool have_bbox = false;
    uint16_t max_points = 0;
    uint16_t max_contours = 0;
    uint16_t max_advance = 0;
    int16_t min_lsb = 0;
    int16_t min_rsb = 0;
    int16_t max_x_extent = 0;
    uint32_t sum_adv = 0;

    for (int i = 0; i < kNumGlyphs; ++i) {
        const GlyphData &g = glyphs[i];
        max_advance = std::max(max_advance, g.advance);
        sum_adv += g.advance;
        if (!g.rects.empty()) {
            int16_t rsb = static_cast<int16_t>(static_cast<int>(g.advance) - g.xMax);
            if (!have_bbox) {
                font_xMin = g.xMin; font_yMin = g.yMin;
                font_xMax = g.xMax; font_yMax = g.yMax;
                min_lsb = g.lsb;
                min_rsb = rsb;
                max_x_extent = g.xMax;
                have_bbox = true;
            } else {
                font_xMin = std::min(font_xMin, g.xMin);
                font_yMin = std::min(font_yMin, g.yMin);
                font_xMax = std::max(font_xMax, g.xMax);
                font_yMax = std::max(font_yMax, g.yMax);
                min_lsb = std::min(min_lsb, g.lsb);
                min_rsb = std::min(min_rsb, rsb);
                max_x_extent = std::max(max_x_extent, g.xMax);
            }
        }

        loca_offsets.push_back(static_cast<uint32_t>(glyf.size()));
        if (g.rects.empty()) {
            continue;
        }

        const uint16_t ncontours = static_cast<uint16_t>(g.rects.size());
        const uint16_t npts = static_cast<uint16_t>(ncontours * 4u);
        max_contours = std::max(max_contours, ncontours);
        max_points = std::max(max_points, npts);

        PushI16(glyf, static_cast<int16_t>(ncontours));
        PushI16(glyf, g.xMin);
        PushI16(glyf, g.yMin);
        PushI16(glyf, g.xMax);
        PushI16(glyf, g.yMax);

        for (uint16_t c = 0; c < ncontours; ++c) {
            PushU16(glyf, static_cast<uint16_t>(c * 4u + 3u));
        }
        PushU16(glyf, 0); /* instructionLength = 0 */

        /* Flags: 0x01 = ON_CURVE, full int16 deltas for x & y */
        for (uint16_t p = 0; p < npts; ++p) {
            PushU8(glyf, 0x01u);
        }

        /* X coordinates (clockwise rectangle: (x0,y0) -> (x0,y1) -> (x1,y1) -> (x1,y0)) */
        int16_t prev_x = 0;
        for (const auto &r : g.rects) {
            const int16_t xs[4] = { r.x0, r.x0, r.x1, r.x1 };
            for (int k = 0; k < 4; ++k) {
                PushI16(glyf, static_cast<int16_t>(xs[k] - prev_x));
                prev_x = xs[k];
            }
        }

        /* Y coordinates */
        int16_t prev_y = 0;
        for (const auto &r : g.rects) {
            const int16_t ys[4] = { r.y0, r.y1, r.y1, r.y0 };
            for (int k = 0; k < 4; ++k) {
                PushI16(glyf, static_cast<int16_t>(ys[k] - prev_y));
                prev_y = ys[k];
            }
        }

        while ((glyf.size() & 3u) != 0u) PushU8(glyf, 0);
    }
    loca_offsets.push_back(static_cast<uint32_t>(glyf.size()));

    std::vector<uint8_t> loca;
    loca.reserve(loca_offsets.size() * 4u);
    for (uint32_t off : loca_offsets) PushU32(loca, off);

    /* 2. head (54 bytes) */
    std::vector<uint8_t> head;
    head.reserve(54);
    PushU32(head, 0x00010000u); /* major=1, minor=0 */
    PushU32(head, 0x00010000u); /* fontRevision 1.0 */
    PushU32(head, 0u);          /* checkSumAdjustment (patched at end) */
    PushU32(head, 0x5F0F3CF5u); /* magicNumber */
    PushU16(head, 0x000Bu);     /* flags: baseline y=0, lsb x=0, integer ppem */
    PushU16(head, static_cast<uint16_t>(kUnitsPerEm));
    PushU32(head, 0u); PushU32(head, 0u); /* created */
    PushU32(head, 0u); PushU32(head, 0u); /* modified */
    PushI16(head, font_xMin);
    PushI16(head, font_yMin);
    PushI16(head, font_xMax);
    PushI16(head, font_yMax);
    PushU16(head, bold_metrics ? 1u : 0u); /* macStyle */
    PushU16(head, 8u);                     /* lowestRecPPEM */
    PushI16(head, 2);                      /* fontDirectionHint */
    PushI16(head, 1);                      /* indexToLocFormat = 1 (long) */
    PushI16(head, 0);                      /* glyphDataFormat */

    /* 3. hhea (36 bytes) */
    std::vector<uint8_t> hhea;
    hhea.reserve(36);
    PushU32(hhea, 0x00010000u);
    PushI16(hhea, static_cast<int16_t>(kAscender));
    PushI16(hhea, static_cast<int16_t>(kDescender));
    PushI16(hhea, 0); /* lineGap */
    PushU16(hhea, max_advance);
    PushI16(hhea, min_lsb);
    PushI16(hhea, min_rsb);
    PushI16(hhea, max_x_extent);
    PushI16(hhea, 1); /* caretSlopeRise */
    PushI16(hhea, 0); /* caretSlopeRun */
    PushI16(hhea, 0); /* caretOffset */
    PushI16(hhea, 0); PushI16(hhea, 0); PushI16(hhea, 0); PushI16(hhea, 0);
    PushI16(hhea, 0); /* metricDataFormat */
    PushU16(hhea, static_cast<uint16_t>(kNumGlyphs));

    /* 4. hmtx */
    std::vector<uint8_t> hmtx;
    hmtx.reserve(kNumGlyphs * 4u);
    for (int i = 0; i < kNumGlyphs; ++i) {
        PushU16(hmtx, glyphs[i].advance);
        PushI16(hmtx, glyphs[i].lsb);
    }

    /* 5. maxp (32 bytes, version 1.0) */
    std::vector<uint8_t> maxp;
    maxp.reserve(32);
    PushU32(maxp, 0x00010000u);
    PushU16(maxp, static_cast<uint16_t>(kNumGlyphs));
    PushU16(maxp, max_points);
    PushU16(maxp, max_contours);
    PushU16(maxp, 0u); /* maxCompositePoints */
    PushU16(maxp, 0u); /* maxCompositeContours */
    PushU16(maxp, 1u); /* maxZones */
    PushU16(maxp, 0u); /* maxTwilightPoints */
    PushU16(maxp, 0u); /* maxStorage */
    PushU16(maxp, 0u); /* maxFunctionDefs */
    PushU16(maxp, 0u); /* maxInstructionDefs */
    PushU16(maxp, 0u); /* maxStackElements */
    PushU16(maxp, 0u); /* maxSizeOfInstructions */
    PushU16(maxp, 0u); /* maxComponentElements */
    PushU16(maxp, 0u); /* maxComponentDepth */

    /* 6. cmap (Format 4, two encoding records pointing to same subtable) */
    std::vector<uint8_t> fmt4;
    PushU16(fmt4, 4u);   /* format */
    PushU16(fmt4, 32u);  /* length (14 header + 2*4 arrays + 2 pad = 32) */
    PushU16(fmt4, 0u);   /* language */
    PushU16(fmt4, 4u);   /* segCountX2 = 2 * 2 */
    PushU16(fmt4, 4u);   /* searchRange = 2 * 2 */
    PushU16(fmt4, 1u);   /* entrySelector = log2(2) */
    PushU16(fmt4, 0u);   /* rangeShift */
    PushU16(fmt4, static_cast<uint16_t>(kLastChar));  /* endCode[0] */
    PushU16(fmt4, 0xFFFFu);                           /* endCode[1] */
    PushU16(fmt4, 0u);                                /* reservedPad */
    PushU16(fmt4, static_cast<uint16_t>(kFirstChar)); /* startCode[0] */
    PushU16(fmt4, 0xFFFFu);                           /* startCode[1] */
    /* idDelta[0]: (codepoint + idDelta) mod 65536 = glyphId -> 1 - 32 = -31 */
    PushI16(fmt4, static_cast<int16_t>(1 - kFirstChar));
    PushI16(fmt4, 1); /* idDelta[1]: 0xFFFF + 1 = 0 (.notdef) */
    PushU16(fmt4, 0u); PushU16(fmt4, 0u); /* idRangeOffset[0..1] */

    std::vector<uint8_t> cmap;
    PushU16(cmap, 0u);  /* version */
    PushU16(cmap, 2u);  /* numTables */
    const uint32_t sub_off = 4u + 2u * 8u;
    PushU16(cmap, 0u); PushU16(cmap, 3u); PushU32(cmap, sub_off); /* Unicode BMP */
    PushU16(cmap, 3u); PushU16(cmap, 1u); PushU32(cmap, sub_off); /* Windows Unicode BMP */
    cmap.insert(cmap.end(), fmt4.begin(), fmt4.end());

    /* 7. name (Platform 3, Encoding 1, UTF-16BE) */
    const std::string fam = family_name.empty() ? "fnTech2 Pixel" : family_name;
    const std::string sub = bold_metrics ? "Bold" : "Regular";
    const std::string full = fam + " " + sub;
    std::string ps_name;
    for (char c : fam) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            ps_name.push_back(c);
    }
    if (ps_name.empty()) ps_name = "fnTech2Pixel";
    ps_name += bold_metrics ? "-Bold" : "-Regular";

    struct NameRec { uint16_t id; std::string val; };
    const NameRec recs[4] = {
        { 1u, fam }, { 2u, sub }, { 4u, full }, { 6u, ps_name }
    };
    std::vector<uint8_t> name_str;
    std::vector<uint8_t> name;
    PushU16(name, 0u); /* format */
    PushU16(name, 4u); /* count */
    PushU16(name, static_cast<uint16_t>(6u + 4u * 12u)); /* stringOffset */
    for (const auto &r : recs) {
        uint16_t off = static_cast<uint16_t>(name_str.size());
        for (unsigned char c : r.val) {
            PushU8(name_str, 0u);
            PushU8(name_str, c);
        }
        uint16_t len = static_cast<uint16_t>(name_str.size() - off);
        PushU16(name, 3u);      /* platformID = Windows */
        PushU16(name, 1u);      /* encodingID = Unicode BMP */
        PushU16(name, 0x0409u); /* languageID = en-US */
        PushU16(name, r.id);
        PushU16(name, len);
        PushU16(name, off);
    }
    name.insert(name.end(), name_str.begin(), name_str.end());

    /* 8. OS/2 (version 4, 96 bytes) */
    std::vector<uint8_t> os2;
    os2.reserve(96);
    PushU16(os2, 4u); /* version */
    PushI16(os2, static_cast<int16_t>(sum_adv / kNumGlyphs));
    PushU16(os2, bold_metrics ? 700u : 400u); /* usWeightClass */
    PushU16(os2, 5u);                         /* usWidthClass = Medium */
    PushU16(os2, 0u);                         /* fsType */
    PushI16(os2, 650); PushI16(os2, 600); PushI16(os2, 0); PushI16(os2, 140);
    PushI16(os2, 650); PushI16(os2, 600); PushI16(os2, 0); PushI16(os2, 480);
    PushI16(os2, 64);  PushI16(os2, 320); /* strikeout */
    PushI16(os2, 0);                      /* sFamilyClass */
    for (int i = 0; i < 10; ++i) PushU8(os2, 0u); /* panose */
    PushU32(os2, 1u); PushU32(os2, 0u); PushU32(os2, 0u); PushU32(os2, 0u); /* ulUnicodeRange */
    PushU8(os2, 'F'); PushU8(os2, 'N'); PushU8(os2, 'T'); PushU8(os2, '2'); /* achVendID */
    PushU16(os2, bold_metrics ? 0x0020u : 0x0040u); /* fsSelection */
    PushU16(os2, static_cast<uint16_t>(kFirstChar));
    PushU16(os2, static_cast<uint16_t>(kLastChar));
    PushI16(os2, static_cast<int16_t>(kAscender));
    PushI16(os2, static_cast<int16_t>(kDescender));
    PushI16(os2, 0);
    PushU16(os2, static_cast<uint16_t>(kAscender));
    PushU16(os2, static_cast<uint16_t>(-kDescender));
    PushU32(os2, 1u); PushU32(os2, 0u); /* ulCodePageRange */
    PushI16(os2, 640);                  /* sxHeight */
    PushI16(os2, static_cast<int16_t>(kAscender)); /* sCapHeight */
    PushU16(os2, 0u);                   /* usDefaultChar */
    PushU16(os2, static_cast<uint16_t>(' ')); /* usBreakChar */
    PushU16(os2, 1u);                   /* usMaxContext */

    /* 9. post (format 3.0, 32 bytes) */
    std::vector<uint8_t> post;
    post.reserve(32);
    PushU32(post, 0x00030000u);
    PushU32(post, 0u); /* italicAngle */
    PushI16(post, -128);
    PushI16(post, 64);
    PushU32(post, 0u); /* isFixedPitch */
    PushU32(post, 0u); PushU32(post, 0u); PushU32(post, 0u); PushU32(post, 0u);

    /* 10. Assemble SFNT with alphabetically sorted tags */
    struct TableEntry {
        const char *tag;
        const std::vector<uint8_t> *data;
        uint32_t offset = 0;
        uint32_t checksum = 0;
    };
    TableEntry tables[10] = {
        { "OS/2", &os2 },
        { "cmap", &cmap },
        { "glyf", &glyf },
        { "head", &head },
        { "hhea", &hhea },
        { "hmtx", &hmtx },
        { "loca", &loca },
        { "maxp", &maxp },
        { "name", &name },
        { "post", &post },
    };

    const uint16_t num_tables = 10u;
    const uint16_t search_range = 8u * 16u;
    const uint16_t entry_selector = 3u;
    const uint16_t range_shift = num_tables * 16u - search_range;

    std::vector<uint8_t> out;
    PushU32(out, 0x00010000u);
    PushU16(out, num_tables);
    PushU16(out, search_range);
    PushU16(out, entry_selector);
    PushU16(out, range_shift);

    uint32_t cur_offset = 12u + num_tables * 16u;
    size_t head_offset = 0;
    for (auto &t : tables) {
        t.offset = cur_offset;
        t.checksum = CalcTableChecksum(*t.data);
        if (std::memcmp(t.tag, "head", 4) == 0) head_offset = cur_offset;
        for (int b = 0; b < 4; ++b) PushU8(out, static_cast<uint8_t>(t.tag[b]));
        PushU32(out, t.checksum);
        PushU32(out, t.offset);
        PushU32(out, static_cast<uint32_t>(t.data->size()));
        cur_offset += static_cast<uint32_t>((t.data->size() + 3u) & ~3u);
    }

    for (const auto &t : tables) {
        out.insert(out.end(), t.data->begin(), t.data->end());
        while ((out.size() & 3u) != 0u) PushU8(out, 0u);
    }

    const uint32_t whole_sum = CalcTableChecksum(out);
    const uint32_t adj = 0xB1B0AFBAu - whole_sum;
    WriteU32At(out, head_offset + 8u, adj);
    return out;
}

GlyphData BuildNotdefGlyph()
{
    uint8_t mask[64] = {};
    for (int i = 1; i <= 6; ++i) {
        mask[1 * 8 + i] = 1;
        mask[6 * 8 + i] = 1;
        mask[i * 8 + 1] = 1;
        mask[i * 8 + 6] = 1;
    }
    return BuildGlyphFromMask(mask, 8, 0, true);
}

} // namespace

std::vector<uint8_t> BuildBuiltinRetroPixelTrueType(
    const std::string &family_name,
    bool bold_metrics)
{
    std::array<GlyphData, kNumGlyphs> glyphs;
    glyphs[0] = BuildNotdefGlyph();

    for (int ch = kFirstChar; ch <= kLastChar; ++ch) {
        uint8_t mask[64] = {};
        const uint8_t *rows = kRetroFont8x8[ch - kFirstChar];
        for (int r = 0; r < 8; ++r) {
            uint8_t bits = rows[r];
            for (int c = 0; c < 8; ++c) {
                mask[r * 8 + c] = (bits & (0x80u >> c)) ? 1u : 0u;
            }
        }
        glyphs[(ch - kFirstChar) + 1] = BuildGlyphFromMask(mask, 8, ch, false);
    }
    return AssembleSfntTrueType(glyphs, family_name, bold_metrics);
}

std::vector<uint8_t> BuildClassicTrueTypeFromConcharsRgba(
    const uint8_t *rgba,
    int atlas_w,
    int atlas_h,
    const std::string &family_name,
    bool bold_metrics)
{
    if (!rgba || atlas_w < 64 || atlas_h < 64 || atlas_w > 4096 || atlas_h > 4096) {
        return {};
    }
    const int cell_w = atlas_w / 16;
    const int cell_h = atlas_h / 16;
    if (cell_w < 4 || cell_h < 4) {
        return {};
    }

    /* Choose 8x8 grid for classic 128x128 conchars, or 16x16 grid for HD/Q2RE/SoF/Heretic2 */
    const int grid_dim = (cell_w >= 14 && cell_h >= 14) ? 16 : 8;
    std::vector<uint8_t> mask(static_cast<size_t>(grid_dim * grid_dim), 0u);
    std::array<GlyphData, kNumGlyphs> glyphs;
    glyphs[0] = BuildNotdefGlyph();

    int populated_glyphs = 0;
    for (int ch = kFirstChar; ch <= kLastChar; ++ch) {
        const int cell_col = ch & 15;
        const int cell_row = (ch >> 4) & 15;
        const int ox = cell_col * cell_w;
        const int oy = cell_row * cell_h;

        /* First pass: inspect cell alpha & peak luminance to cleanly strip dark drop-shadows */
        bool has_transparent = false;
        int max_luma = 0;
        for (int y = 0; y < cell_h; ++y) {
            for (int x = 0; x < cell_w; ++x) {
                const uint8_t *px = rgba + ((oy + y) * atlas_w + (ox + x)) * 4;
                if (px[3] < 128u) {
                    has_transparent = true;
                } else {
                    int luma = (px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8;
                    if (luma > max_luma) max_luma = luma;
                }
            }
        }

        const int luma_thresh = has_transparent
            ? (max_luma >= 80 ? std::max(26, (max_luma * 20) / 100) : 18)
            : (max_luma >= 80 ? std::max(44, (max_luma * 32) / 100) : 36);

        std::fill(mask.begin(), mask.end(), 0u);
        int set_count = 0;
        for (int gr = 0; gr < grid_dim; ++gr) {
            const int y0 = (gr * cell_h) / grid_dim;
            const int y1 = std::max(y0 + 1, ((gr + 1) * cell_h) / grid_dim);
            for (int gc = 0; gc < grid_dim; ++gc) {
                const int x0 = (gc * cell_w) / grid_dim;
                const int x1 = std::max(x0 + 1, ((gc + 1) * cell_w) / grid_dim);
                int hits = 0;
                int total = 0;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        const uint8_t *px = rgba + ((oy + y) * atlas_w + (ox + x)) * 4;
                        int luma = (px[0] * 77 + px[1] * 150 + px[2] * 29) >> 8;
                        bool opaque = has_transparent ? (px[3] >= 128u) : true;
                        if (opaque && luma >= luma_thresh) ++hits;
                        ++total;
                    }
                }
                if (total > 0 && hits * 2 >= total) {
                    mask[static_cast<size_t>(gr * grid_dim + gc)] = 1u;
                    ++set_count;
                }
            }
        }

        if (ch != ' ' && set_count > 0 && set_count < grid_dim * grid_dim) {
            ++populated_glyphs;
        }
        glyphs[(ch - kFirstChar) + 1] = BuildGlyphFromMask(mask.data(), grid_dim, ch, false);
    }

    if (populated_glyphs < 40) {
        return {};
    }
    return AssembleSfntTrueType(glyphs, family_name, bold_metrics);
}

} // namespace fntech2::ui
