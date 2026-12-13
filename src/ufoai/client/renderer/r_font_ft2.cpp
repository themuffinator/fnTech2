/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

/*
 * Direct FreeType 2 UTF-8 font renderer for UFO: Alien Invasion 2.5
 * (replaces SDL_ttf; uploads RGBA8 string textures to fnTech2 refexport_t so
 * typography works identically on both OpenGL and Vulkan, including live
 * renderer switching).
 */

#include "../../ufoai_platform.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_SYNTHESIS_H

#include "r_local.h"
#include "r_font.h"
#include "r_draw.h"
#include "../../shared/utf8.h"

#include <unordered_map>

namespace ufoai {

/* Internal helper exported from r_fntech2.cpp for GPU texture upload/release/draw */
extern uint32_t R_FnTech2_UploadRawRGBA(const char* name, int w, int h, const byte* rgba, bool repeat);
extern void R_FnTech2_FreeRawTexture(uint32_t handle);
extern void R_FnTech2_DrawVirtualQuad(float vx, float vy, float vw, float vh,
                                      float s0, float t0, float s1, float t1,
                                      uint32_t texhandle, const vec4_t color);
extern void R_FnTech2_GetCurrentColor(vec4_t out);

enum {
    FT_STYLE_NORMAL    = 0,
    FT_STYLE_BOLD      = 1,
    FT_STYLE_ITALIC    = 2,
    FT_STYLE_UNDERLINE = 4
};

static FT_Library g_ft = nullptr;
static std::vector<font_t> g_fonts;
static std::string g_trunc_marker = "...";

struct GlyphMetrics {
    int advance;
    int width;
};

struct CachedLineTex {
    uint32_t texhandle = 0;
    int w = 0;
    int h = 0;
    uint64_t last_use = 0;
};

static std::unordered_map<std::string, CachedLineTex> g_line_cache;
static uint64_t g_cache_clock = 0;
static uint64_t g_tex_serial = 0;
static const size_t MAX_LINE_CACHE_ENTRIES = 1024;

static uint32_t decode_utf8(const char*& p, const char* end) {
    if (p >= end) return 0;
    unsigned char c0 = (unsigned char)*p++;
    if (c0 < 0x80) return c0;
    if ((c0 & 0xE0) == 0xC0 && p < end) {
        unsigned char c1 = (unsigned char)*p++;
        return ((uint32_t)(c0 & 0x1F) << 6) | (uint32_t)(c1 & 0x3F);
    }
    if ((c0 & 0xF0) == 0xE0 && p + 1 < end) {
        unsigned char c1 = (unsigned char)*p++;
        unsigned char c2 = (unsigned char)*p++;
        return ((uint32_t)(c0 & 0x0F) << 12) | ((uint32_t)(c1 & 0x3F) << 6) | (uint32_t)(c2 & 0x3F);
    }
    if ((c0 & 0xF8) == 0xF0 && p + 2 < end) {
        unsigned char c1 = (unsigned char)*p++;
        unsigned char c2 = (unsigned char)*p++;
        unsigned char c3 = (unsigned char)*p++;
        return ((uint32_t)(c0 & 0x07) << 18) | ((uint32_t)(c1 & 0x3F) << 12) |
               ((uint32_t)(c2 & 0x3F) << 6) | (uint32_t)(c3 & 0x3F);
    }
    return '?';
}

static int measure_utf8_span(const font_t* font, const char* text, size_t len) {
    if (!font || !font->face || !text || len == 0) return 0;
    FT_Face face = (FT_Face)font->face;
    const char* p = text;
    const char* end = text + len;
    int pen_x = 0;
    FT_UInt prev_glyph = 0;
    const bool has_kern = FT_HAS_KERNING(face) != 0;

    while (p < end) {
        uint32_t cp = decode_utf8(p, end);
        if (cp == 0) break;
        FT_UInt gidx = FT_Get_Char_Index(face, cp);
        if (has_kern && prev_glyph && gidx) {
            FT_Vector delta;
            if (FT_Get_Kerning(face, prev_glyph, gidx, FT_KERNING_DEFAULT, &delta) == 0)
                pen_x += (int)(delta.x >> 6);
        }
        if (FT_Load_Glyph(face, gidx, FT_LOAD_DEFAULT) == 0) {
            if (font->style & FT_STYLE_BOLD)
                FT_GlyphSlot_Embolden(face->glyph);
            pen_x += (int)(face->glyph->advance.x >> 6);
        }
        prev_glyph = gidx;
    }
    return pen_x;
}

struct WrappedLine {
    std::string text;
    int width;
    bool truncated;
};

static std::vector<WrappedLine> wrap_text(const font_t* font, const char* text,
                                          int maxWidth, longlines_t method,
                                          bool* out_truncated) {
    std::vector<WrappedLine> lines;
    if (out_truncated) *out_truncated = false;
    if (!font || !text) return lines;

    const int trunc_w = !g_trunc_marker.empty()
        ? measure_utf8_span(font, g_trunc_marker.data(), g_trunc_marker.size())
        : 0;

    const char* p = text;
    while (true) {
        /* Find explicit newline (\n or UFO:AI's \ escape newline) */
        const char* nl = p;
        while (*nl && *nl != '\n') ++nl;
        std::string para(p, (size_t)(nl - p));
        /* Strip trailing CR */
        if (!para.empty() && para.back() == '\r') para.pop_back();

        if (para.empty()) {
            lines.push_back(WrappedLine{ "", 0, false });
        } else if (maxWidth <= 0) {
            int w = measure_utf8_span(font, para.data(), para.size());
            lines.push_back(WrappedLine{ std::move(para), w, false });
        } else {
            int full_w = measure_utf8_span(font, para.data(), para.size());
            if (full_w <= maxWidth) {
                lines.push_back(WrappedLine{ std::move(para), full_w, false });
            } else if (method == LONGLINES_WRAP) {
                size_t pos = 0;
                while (pos < para.size()) {
                    while (pos < para.size() && para[pos] == ' ' && pos > 0) ++pos;
                    if (pos >= para.size()) break;

                    size_t best_end = pos;
                    size_t last_space = std::string::npos;
                    const char* cur = para.data() + pos;
                    const char* end = para.data() + para.size();
                    int cur_w = 0;
                    FT_Face face = (FT_Face)font->face;
                    FT_UInt prev_g = 0;
                    const bool has_kern = face && FT_HAS_KERNING(face);

                    while (cur < end) {
                        const char* prev_ptr = cur;
                        uint32_t cp = decode_utf8(cur, end);
                        int adv = 0;
                        if (face) {
                            FT_UInt g = FT_Get_Char_Index(face, cp);
                            if (has_kern && prev_g && g) {
                                FT_Vector d;
                                if (FT_Get_Kerning(face, prev_g, g, FT_KERNING_DEFAULT, &d) == 0)
                                    adv += (int)(d.x >> 6);
                            }
                            if (FT_Load_Glyph(face, g, FT_LOAD_DEFAULT) == 0) {
                                if (font->style & FT_STYLE_BOLD)
                                    FT_GlyphSlot_Embolden(face->glyph);
                                adv += (int)(face->glyph->advance.x >> 6);
                            }
                            prev_g = g;
                        }
                        if (cur_w + adv > maxWidth && prev_ptr > para.data() + pos) {
                            break;
                        }
                        cur_w += adv;
                        best_end = (size_t)(cur - para.data());
                        if (cp == ' ' || cp == '\t') {
                            last_space = (size_t)(prev_ptr - para.data());
                        }
                    }

                    size_t take_end = best_end;
                    if (best_end < para.size() && last_space != std::string::npos && last_space > pos) {
                        take_end = last_space;
                    }
                    if (take_end <= pos) {
                        /* Always advance at least one UTF-8 character */
                        const char* tmp = para.data() + pos;
                        decode_utf8(tmp, para.data() + para.size());
                        take_end = (size_t)(tmp - para.data());
                    }

                    std::string seg = para.substr(pos, take_end - pos);
                    while (!seg.empty() && seg.back() == ' ') seg.pop_back();
                    int seg_w = measure_utf8_span(font, seg.data(), seg.size());
                    lines.push_back(WrappedLine{ std::move(seg), seg_w, false });
                    pos = take_end;
                    while (pos < para.size() && para[pos] == ' ') ++pos;
                }
            } else {
                /* CHOP or PRETTYCHOP */
                const bool pretty = (method == LONGLINES_PRETTYCHOP);
                const int target_w = pretty ? std::max(0, maxWidth - trunc_w) : maxWidth;
                const char* cur = para.data();
                const char* end = para.data() + para.size();
                size_t best_len = 0;
                int cur_w = 0;
                FT_Face face = (FT_Face)font->face;
                FT_UInt prev_g = 0;
                const bool has_kern = face && FT_HAS_KERNING(face);

                while (cur < end) {
                    const char* prev_ptr = cur;
                    uint32_t cp = decode_utf8(cur, end);
                    int adv = 0;
                    if (face) {
                        FT_UInt g = FT_Get_Char_Index(face, cp);
                        if (has_kern && prev_g && g) {
                            FT_Vector d;
                            if (FT_Get_Kerning(face, prev_g, g, FT_KERNING_DEFAULT, &d) == 0)
                                adv += (int)(d.x >> 6);
                        }
                        if (FT_Load_Glyph(face, g, FT_LOAD_DEFAULT) == 0) {
                            if (font->style & FT_STYLE_BOLD)
                                FT_GlyphSlot_Embolden(face->glyph);
                            adv += (int)(face->glyph->advance.x >> 6);
                        }
                        prev_g = g;
                    }
                    if (cur_w + adv > target_w) break;
                    cur_w += adv;
                    best_len = (size_t)(cur - para.data());
                    (void)prev_ptr;
                }
                std::string seg = para.substr(0, best_len);
                if (pretty) seg += g_trunc_marker;
                int seg_w = measure_utf8_span(font, seg.data(), seg.size());
                if (out_truncated) *out_truncated = true;
                lines.push_back(WrappedLine{ std::move(seg), seg_w, true });
            }
        }

        if (*nl == '\0') break;
        p = nl + 1;
    }

    if (lines.empty()) {
        lines.push_back(WrappedLine{ "", 0, false });
    }
    return lines;
}

static void evict_line_cache_if_needed() {
    if (g_line_cache.size() < MAX_LINE_CACHE_ENTRIES) return;
    /* Evict oldest quarter */
    std::vector<std::pair<uint64_t, std::string>> entries;
    entries.reserve(g_line_cache.size());
    for (const auto& kv : g_line_cache) {
        entries.push_back({ kv.second.last_use, kv.first });
    }
    std::sort(entries.begin(), entries.end());
    size_t to_remove = entries.size() / 4;
    for (size_t i = 0; i < to_remove; ++i) {
        auto it = g_line_cache.find(entries[i].second);
        if (it != g_line_cache.end()) {
            if (it->second.texhandle) R_FnTech2_FreeRawTexture(it->second.texhandle);
            g_line_cache.erase(it);
        }
    }
}

static const CachedLineTex* get_or_render_line(const font_t* font, const std::string& line) {
    if (!font || !font->face || line.empty()) return nullptr;

    std::string key;
    key.reserve(strlen(font->name) + 2 + line.size());
    key += font->name;
    key.push_back('\x1f');
    key += line;

    auto it = g_line_cache.find(key);
    if (it != g_line_cache.end() && it->second.texhandle != 0) {
        it->second.last_use = ++g_cache_clock;
        return &it->second;
    }

    evict_line_cache_if_needed();

    FT_Face face = (FT_Face)font->face;
    const int w = std::max(1, measure_utf8_span(font, line.data(), line.size()) + 4);
    const int h = std::max(1, font->height + 4);
    std::vector<byte> rgba((size_t)w * (size_t)h * 4u, 0);

    int pen_x = 1;
    const int baseline = font->ascent + 2;
    FT_UInt prev_g = 0;
    const bool has_kern = FT_HAS_KERNING(face) != 0;
    const char* p = line.data();
    const char* end = line.data() + line.size();

    while (p < end) {
        uint32_t cp = decode_utf8(p, end);
        if (cp == 0) break;
        FT_UInt g = FT_Get_Char_Index(face, cp);
        if (has_kern && prev_g && g) {
            FT_Vector d;
            if (FT_Get_Kerning(face, prev_g, g, FT_KERNING_DEFAULT, &d) == 0)
                pen_x += (int)(d.x >> 6);
        }
        if (FT_Load_Glyph(face, g, FT_LOAD_DEFAULT) == 0) {
            if (font->style & FT_STYLE_BOLD)
                FT_GlyphSlot_Embolden(face->glyph);
            if (FT_Render_Glyph(face->glyph, FT_RENDER_MODE_NORMAL) == 0) {
                const FT_Bitmap& bm = face->glyph->bitmap;
                const int gx0 = pen_x + face->glyph->bitmap_left;
                const int gy0 = baseline - face->glyph->bitmap_top;
                for (unsigned row = 0; row < bm.rows; ++row) {
                    int dy = gy0 + (int)row;
                    if (dy < 0 || dy >= h) continue;
                    const byte* src_row = bm.buffer + (size_t)row * (size_t)abs(bm.pitch);
                    for (unsigned col = 0; col < bm.width; ++col) {
                        int dx = gx0 + (int)col;
                        if (dx < 0 || dx >= w) continue;
                        byte alpha = (bm.pixel_mode == FT_PIXEL_MODE_MONO)
                            ? ((src_row[col >> 3] & (0x80u >> (col & 7u))) ? 255u : 0u)
                            : src_row[col];
                        if (!alpha) continue;
                        byte* dst = &rgba[((size_t)dy * (size_t)w + (size_t)dx) * 4u];
                        dst[0] = 255;
                        dst[1] = 255;
                        dst[2] = 255;
                        if (alpha > dst[3]) dst[3] = alpha;
                    }
                }
            }
            pen_x += (int)(face->glyph->advance.x >> 6);
        }
        prev_g = g;
    }

    if (font->style & FT_STYLE_UNDERLINE) {
        int uy = std::min(h - 1, baseline + 2);
        if (uy >= 0) {
            for (int x = 1; x < std::min(w - 1, pen_x); ++x) {
                byte* dst = &rgba[((size_t)uy * (size_t)w + (size_t)x) * 4u];
                dst[0] = dst[1] = dst[2] = dst[3] = 255;
            }
        }
    }

    char tex_name[64];
    snprintf(tex_name, sizeof(tex_name), "**ufoai_ft_%llu**", (unsigned long long)(++g_tex_serial));
    uint32_t handle = R_FnTech2_UploadRawRGBA(tex_name, w, h, rgba.data(), false);
    if (!handle) return nullptr;

    CachedLineTex entry;
    entry.texhandle = handle;
    entry.w = w;
    entry.h = h;
    entry.last_use = ++g_cache_clock;
    auto res = g_line_cache.emplace(std::move(key), entry);
    if (!res.second) {
        if (res.first->second.texhandle) R_FnTech2_FreeRawTexture(res.first->second.texhandle);
        res.first->second = entry;
    }
    return &res.first->second;
}

void R_FontInit(void) {
    R_FontShutdown();
    if (FT_Init_FreeType(&g_ft) != 0) {
        Com_Printf("UFO:AI: FreeType2 initialization failed!\n");
        g_ft = nullptr;
    } else {
        FT_Int maj = 0, min = 0, pat = 0;
        FT_Library_Version(g_ft, &maj, &min, &pat);
        Com_Printf("UFO:AI: FreeType %d.%d.%d font engine initialized.\n", maj, min, pat);
    }
}

void R_FontCleanCache(void) {
    for (auto& kv : g_line_cache) {
        if (kv.second.texhandle) {
            R_FnTech2_FreeRawTexture(kv.second.texhandle);
        }
    }
    g_line_cache.clear();
}

void R_FontShutdown(void) {
    R_FontCleanCache();
    for (auto& f : g_fonts) {
        if (f.face) FT_Done_Face((FT_Face)f.face);
        if (f.buffer) FS_FreeFile(f.buffer);
        if (f.name) free((void*)f.name);
    }
    g_fonts.clear();
    if (g_ft) {
        FT_Done_FreeType(g_ft);
        g_ft = nullptr;
    }
}

void R_FontListCache_f(void) {
    Com_Printf("UFO:AI FreeType font cache: %zu fonts, %zu cached text lines\n",
               g_fonts.size(), g_line_cache.size());
}

void R_FontSetTruncationMarker(const char* marker) {
    g_trunc_marker = marker ? marker : "...";
    R_FontCleanCache();
}

void R_FontRegister(const char* name, int size, const char* path, const char* style) {
    if (!g_ft || !name || !*name || !path || !*path) return;
    if (size < 6) size = 12;

    int flags = FT_STYLE_NORMAL;
    if (style && *style) {
        if (Q_strcasecmp(style, "TTF_STYLE_BOLD") == 0) flags |= FT_STYLE_BOLD;
        else if (Q_strcasecmp(style, "TTF_STYLE_ITALIC") == 0) flags |= FT_STYLE_ITALIC;
        else if (Q_strcasecmp(style, "TTF_STYLE_UNDERLINE") == 0) flags |= FT_STYLE_UNDERLINE;
    }

    byte* buf = nullptr;
    int len = FS_LoadFile(path, &buf);
    if (len <= 0 || !buf) {
        Com_Printf("R_FontRegister: could not load font '%s' from '%s'\n", name, path);
        return;
    }

    FT_Face face = nullptr;
    if (FT_New_Memory_Face(g_ft, (const FT_Byte*)buf, (FT_Long)len, 0, &face) != 0 || !face) {
        Com_Printf("R_FontRegister: FreeType failed to parse '%s'\n", path);
        FS_FreeFile(buf);
        return;
    }

    FT_Select_Charmap(face, FT_ENCODING_UNICODE);
    FT_Set_Pixel_Sizes(face, 0, (FT_UInt)size);

    /* Replace if font name already registered */
    for (auto& existing : g_fonts) {
        if (Q_streq(existing.name, name)) {
            if (existing.face) FT_Done_Face((FT_Face)existing.face);
            if (existing.buffer) FS_FreeFile(existing.buffer);
            existing.face = face;
            existing.buffer = buf;
            existing.bufferSize = len;
            existing.pixelSize = size;
            existing.style = flags;
            existing.ascent = std::max(1, (int)(face->size->metrics.ascender >> 6));
            int descent = (int)(-face->size->metrics.descender >> 6);
            existing.height = std::max(size, existing.ascent + std::max(0, descent));
            existing.lineSkip = std::max(existing.height, (int)(face->size->metrics.height >> 6));
            R_FontCleanCache();
            return;
        }
    }

    font_t f;
    OBJZERO(f);
    f.name = strdup(name);
    f.face = face;
    f.buffer = buf;
    f.bufferSize = len;
    f.pixelSize = size;
    f.style = flags;
    f.ascent = std::max(1, (int)(face->size->metrics.ascender >> 6));
    int descent = (int)(-face->size->metrics.descender >> 6);
    f.height = std::max(size, f.ascent + std::max(0, descent));
    f.lineSkip = std::max(f.height, (int)(face->size->metrics.height >> 6));
    g_fonts.push_back(f);
}

font_t* R_GetFont(const char* name) {
    if (name && *name) {
        for (auto& f : g_fonts) {
            if (Q_streq(f.name, name)) return &f;
        }
    }
    return g_fonts.empty() ? nullptr : &g_fonts[0];
}

void R_FontTextSize(const char* fontId, const char* text, int maxWidth, longlines_t method,
                    int* width, int* height, int* lines, bool* isTruncated) {
    const font_t* font = R_GetFont(fontId);
    if (!font || !text) {
        if (width) *width = 0;
        if (height) *height = 0;
        if (lines) *lines = 0;
        if (isTruncated) *isTruncated = false;
        return;
    }

    bool trunc = false;
    auto wrapped = wrap_text(font, text, maxWidth, method, &trunc);
    int max_w = 0;
    for (const auto& l : wrapped) {
        if (l.width > max_w) max_w = l.width;
    }
    if (width) *width = max_w;
    if (height) *height = std::max(0, (int)wrapped.size() - 1) * font->lineSkip + font->height;
    if (lines) *lines = (int)wrapped.size();
    if (isTruncated) *isTruncated = trunc;
}

int R_FontDrawString(const char* fontId, align_t align, int x, int y, int absX, int maxWidth,
                     int lineHeight, const char* c, int boxHeight, int scrollPos,
                     int* curLine, longlines_t method) {
    const font_t* font = R_GetFont(fontId);
    if (!font || !c || !*c) return 0;

    if (lineHeight <= 0) lineHeight = font->lineSkip > 0 ? font->lineSkip : font->height;
    const int avail_w = maxWidth > 0 ? std::max(1, maxWidth - (x - absX)) : 0;
    auto wrapped = wrap_text(font, c, avail_w, method, nullptr);

    const int numLines = (int)wrapped.size();
    if (boxHeight <= 0) boxHeight = numLines;

    const int halign = ((int)align) % 3; /* 0 = left, 1 = center, 2 = right */
    vec4_t color;
    R_FnTech2_GetCurrentColor(color);

    for (int i = 0; i < numLines; ++i) {
        int linenum = i + (curLine ? *curLine : 0);
        if (linenum < scrollPos || linenum >= scrollPos + boxHeight)
            continue;
        const auto& l = wrapped[(size_t)i];
        if (l.text.empty()) continue;

        const CachedLineTex* tex = get_or_render_line(font, l.text);
        if (!tex || !tex->texhandle) continue;

        int xalign = 0;
        if (halign == 1) xalign = -(l.width / 2);
        else if (halign == 2) xalign = -l.width;

        const float dx = (float)(x + xalign);
        const float dy = (float)(y + (linenum - scrollPos) * lineHeight);
        R_FnTech2_DrawVirtualQuad(dx, dy, (float)tex->w, (float)tex->h,
                                  0.0f, 0.0f, 1.0f, 1.0f,
                                  tex->texhandle, color);
    }
    return numLines;
}

} // namespace ufoai
