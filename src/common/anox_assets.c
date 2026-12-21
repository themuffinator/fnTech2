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

#include "format/anachronox.h"
#include "common/intreadwrite.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#if USE_ZLIB
#include <zlib.h>
#endif

static uint32_t anox_hash_istr(const char *s)
{
    uint32_t h = 2166136261u;
    for (; *s; s++) {
        unsigned char c = (unsigned char)tolower((unsigned char)*s);
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

static size_t anox_next_pow2(size_t n)
{
    size_t cap = 64;
    while (cap < n)
        cap <<= 1;
    return cap;
}

static void anox_entity_table_build_index(anox_entity_table_t *tbl)
{
    free(tbl->hash_slots);
    tbl->hash_slots = NULL;
    tbl->hash_cap = 0;
    if (tbl->count == 0)
        return;

    size_t cap = anox_next_pow2(tbl->count * 2u);
    uint32_t *slots = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!slots)
        return;
    memset(slots, 0xFF, cap * sizeof(uint32_t));
    size_t mask = cap - 1u;
    for (size_t i = 0; i < tbl->count; i++) {
        const char *cls = tbl->defs[i].classname;
        if (!cls[0])
            continue;
        size_t pos = anox_hash_istr(cls) & mask;
        while (slots[pos] != UINT32_MAX) {
            /* Preserve first-match semantics on duplicate classnames */
            if (!Q_stricmp(tbl->defs[slots[pos]].classname, cls))
                goto next_def;
            pos = (pos + 1u) & mask;
        }
        slots[pos] = (uint32_t)i;
    next_def:;
    }
    tbl->hash_slots = slots;
    tbl->hash_cap = cap;
}

static void anox_gdb_table_build_index(anox_gdb_table_t *tbl)
{
    free(tbl->class_slots);
    free(tbl->name_slots);
    tbl->class_slots = NULL;
    tbl->name_slots = NULL;
    tbl->hash_cap = 0;
    if (tbl->count == 0)
        return;

    size_t cap = anox_next_pow2(tbl->count * 2u);
    uint32_t *cslots = (uint32_t *)malloc(cap * sizeof(uint32_t));
    uint32_t *nslots = (uint32_t *)malloc(cap * sizeof(uint32_t));
    if (!cslots || !nslots) {
        free(cslots);
        free(nslots);
        return;
    }
    memset(cslots, 0xFF, cap * sizeof(uint32_t));
    memset(nslots, 0xFF, cap * sizeof(uint32_t));
    size_t mask = cap - 1u;
    for (size_t i = 0; i < tbl->count; i++) {
        if (tbl->items[i].classname[0]) {
            size_t pos = anox_hash_istr(tbl->items[i].classname) & mask;
            bool dup = false;
            while (cslots[pos] != UINT32_MAX) {
                if (!Q_stricmp(tbl->items[cslots[pos]].classname, tbl->items[i].classname)) {
                    dup = true;
                    break;
                }
                pos = (pos + 1u) & mask;
            }
            if (!dup)
                cslots[pos] = (uint32_t)i;
        }
        if (tbl->items[i].name[0]) {
            size_t pos = anox_hash_istr(tbl->items[i].name) & mask;
            bool dup = false;
            while (nslots[pos] != UINT32_MAX) {
                if (!Q_stricmp(tbl->items[nslots[pos]].name, tbl->items[i].name)) {
                    dup = true;
                    break;
                }
                pos = (pos + 1u) & mask;
            }
            if (!dup)
                nslots[pos] = (uint32_t)i;
        }
    }
    tbl->class_slots = cslots;
    tbl->name_slots = nslots;
    tbl->hash_cap = cap;
}

static void anox_trim_inplace(char *s)
{
    if (!s)
        return;
    char *start = s;
    while (*start && isspace((unsigned char)*start))
        start++;
    if (start != s)
        memmove(s, start, strlen(start) + 1);
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
}

static void anox_strip_quotes(char *s)
{
    anox_trim_inplace(s);
    size_t len = strlen(s);
    if (len >= 2 && s[0] == '"' && s[len - 1] == '"') {
        memmove(s, s + 1, len - 2);
        s[len - 2] = '\0';
    }
}

static void anox_normalize_vpath(const char *in, char *out, size_t out_size)
{
    if (!out || out_size == 0)
        return;
    out[0] = '\0';
    if (!in)
        return;
    while (*in == '/' || *in == '\\' || isspace((unsigned char)*in))
        in++;
    size_t dst = 0;
    while (*in && dst + 1 < out_size) {
        char c = *in++;
        if (c == '\\')
            c = '/';
        out[dst++] = c;
    }
    out[dst] = '\0';
    while (dst > 0 && isspace((unsigned char)out[dst - 1]))
        out[--dst] = '\0';
}

/* =========================================================================
 * ADAT Archive Helpers
 * ========================================================================= */

const char *Anox_AdatVirtualPrefix(const char *archive_filename)
{
    static const struct {
        const char *dat_name;
        const char *prefix;
    } known[] = {
        { "maps.dat",      "maps/" },
        { "textures.dat",  "textures/" },
        { "models.dat",    "models/" },
        { "graphics.dat",  "graphics/" },
        { "sound.dat",     "sound/" },
        { "gameflow.dat",  "gameflow/" },
        { "objects.dat",   "objects/" },
        { "particles.dat", "particles/" },
        { "scripts.dat",   "scripts/" },
        { "battle.dat",    "battle/" },
        { "sprites.dat",   "sprites/" },
        { "music.dat",     "music/" },
        { "configs.dat",   "configs/" },
    };

    if (!archive_filename || !archive_filename[0])
        return NULL;

    const char *base = archive_filename;
    for (const char *p = archive_filename; *p; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }

    for (size_t i = 0; i < q_countof(known); i++) {
        if (!Q_stricmp(base, known[i].dat_name))
            return known[i].prefix;
    }
    return NULL;
}

bool Anox_ValidateAdatHeader(const byte *hdr, uint64_t file_size,
                             uint32_t *out_dirofs, uint32_t *out_dirlen,
                             uint32_t *out_count)
{
    if (!hdr || file_size < ANOX_ADAT_HEADER_SIZE)
        return false;

    uint32_t magic = RL32(hdr);
    uint32_t dirofs = RL32(hdr + 4);
    uint32_t dirlen = RL32(hdr + 8);
    uint32_t version = RL32(hdr + 12);

    if (magic != ANOX_ADAT_MAGIC || version != ANOX_ADAT_VERSION)
        return false;
    if (dirlen == 0 || (dirlen % ANOX_ADAT_ENTRY_SIZE) != 0)
        return false;
    if (dirlen > 32u * 1024u * 1024u)
        return false;
    if ((uint64_t)dirofs + (uint64_t)dirlen > file_size)
        return false;

    uint32_t count = dirlen / ANOX_ADAT_ENTRY_SIZE;
    if (count == 0 || count > 65535u)
        return false;

    if (out_dirofs) *out_dirofs = dirofs;
    if (out_dirlen) *out_dirlen = dirlen;
    if (out_count)  *out_count  = count;
    return true;
}

bool Anox_ParseAdatEntry(const byte *rec, uint64_t file_size, anox_adat_entry_t *out)
{
    if (!rec || !out)
        return false;

    memset(out, 0, sizeof(*out));
    uint32_t fpos = RL32(rec + 128);
    uint32_t ulen = RL32(rec + 132);
    uint32_t clen = RL32(rec + 136);
    uint32_t csum = RL32(rec + 140);

    uint32_t stored = clen > 0u ? clen : ulen;
    if (ulen > (uint32_t)INT32_MAX || clen > (uint32_t)INT32_MAX)
        return false;
    if ((uint64_t)fpos + (uint64_t)stored > file_size)
        return false;

    size_t nlen = 0;
    while (nlen < ANOX_ADAT_NAME_LEN && rec[nlen] != '\0')
        nlen++;
    if (nlen == 0 || nlen >= sizeof(out->name))
        return false;

    memcpy(out->name, rec, nlen);
    out->name[nlen] = '\0';
    for (size_t i = 0; i < nlen; i++) {
        if (out->name[i] == '\\')
            out->name[i] = '/';
        if (out->name[i] == ':')
            return false;
    }

    /* Reject absolute paths and '..' traversal segments. */
    if (out->name[0] == '/')
        return false;
    for (const char *seg = out->name; *seg; ) {
        const char *slash = strchr(seg, '/');
        size_t seglen = slash ? (size_t)(slash - seg) : strlen(seg);
        if (seglen == 2 && seg[0] == '.' && seg[1] == '.')
            return false;
        if (!slash)
            break;
        seg = slash + 1;
    }

    out->filepos = fpos;
    out->uncomp_len = ulen;
    out->comp_len = clen;
    out->checksum = csum;
    return true;
}

bool Anox_DecompressZlib(const byte *src, size_t src_len,
                         byte *dst, size_t expected_len)
{
    if (!dst && expected_len > 0)
        return false;
    if (expected_len == 0)
        return true;
    if (!src || src_len == 0)
        return false;

#if USE_ZLIB
    z_stream strm;
    memset(&strm, 0, sizeof(strm));
    if (inflateInit(&strm) != Z_OK)
        return false;

    strm.next_in = (Bytef *)src;
    strm.avail_in = (uInt)src_len;
    strm.next_out = (Bytef *)dst;
    strm.avail_out = (uInt)expected_len;

    int ret = inflate(&strm, Z_FINISH);
    size_t written = (size_t)strm.total_out;
    inflateEnd(&strm);

    return (ret == Z_STREAM_END || (ret == Z_OK && written == expected_len)) &&
           written == expected_len;
#else
    (void)src;
    (void)src_len;
    (void)dst;
    (void)expected_len;
    return false;
#endif
}

/* =========================================================================
 * BSP Surface Flag Sanitization & textureinfo.dat
 * ========================================================================= */

static bool anox_tex_is_invisible_editor(const char *texname)
{
    if (!texname || !texname[0])
        return false;

    const char *base = texname;
    for (const char *p = texname; *p; p++) {
        if (*p == '/' || *p == '\\')
            base = p + 1;
    }
    return !Q_stricmp(base, "clip") ||
           !Q_stricmp(base, "clear") ||
           !Q_stricmp(base, "null") ||
           !Q_stricmp(base, "nodraw") ||
           !Q_stricmp(base, "trigger");
}

uint32_t Anox_SanitizeSurfFlags(uint32_t raw_flags, const char *texname)
{
    /* Preserve standard Quake II surface flags; strip Anachronox material/footstep
     * high bits (0x400..0x40000000) so they never collide with Q2RE SURF_N64_* flags. */
    uint32_t out = raw_flags & (SURF_LIGHT | SURF_SLICK | SURF_SKY | SURF_WARP |
                                SURF_TRANS33 | SURF_TRANS66 | SURF_FLOWING | SURF_NODRAW);

    /* Anachronox sky faces (e.g. whitendon/Sky 0x84, whitendon/Skycolor 0x85)
     * frequently carry SURF_NODRAW alongside SURF_SKY; strip SURF_NODRAW so sky
     * portals render cleanly on both OpenGL and Vulkan. */
    if (out & SURF_SKY) {
        out &= ~(uint32_t)SURF_NODRAW;
        return out;
    }

    if (anox_tex_is_invisible_editor(texname)) {
        out |= SURF_NODRAW;
    }

    return out;
}

anox_material_t Anox_MaterialFromSurfFlags(uint32_t raw_flags)
{
    if (raw_flags & 0x00008000u) return ANOX_MAT_SNOW;
    if (raw_flags & 0x00000400u) return ANOX_MAT_WOOD;
    if (raw_flags & 0x00000800u) return ANOX_MAT_METAL;
    if (raw_flags & 0x00001000u) return ANOX_MAT_STONE;
    if (raw_flags & SURF_WARP)   return ANOX_MAT_WATER;
    return ANOX_MAT_DEFAULT;
}

static anox_material_t anox_parse_material_tag(const char *tag)
{
    if (!Q_stricmp(tag, "carpet")) return ANOX_MAT_CARPET;
    if (!Q_stricmp(tag, "grass"))  return ANOX_MAT_GRASS;
    if (!Q_stricmp(tag, "gravel")) return ANOX_MAT_GRAVEL;
    if (!Q_stricmp(tag, "hollow")) return ANOX_MAT_HOLLOW;
    if (!Q_stricmp(tag, "metal"))  return ANOX_MAT_METAL;
    if (!Q_stricmp(tag, "snow"))   return ANOX_MAT_SNOW;
    if (!Q_stricmp(tag, "stone"))  return ANOX_MAT_STONE;
    if (!Q_stricmp(tag, "wood"))   return ANOX_MAT_WOOD;
    if (!Q_stricmp(tag, "water"))  return ANOX_MAT_WATER;
    return ANOX_MAT_DEFAULT;
}

bool Anox_ParseTextureInfo(const char *text, size_t len, anox_texinfo_table_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!text || len == 0)
        return false;

    anox_material_t cur_mat = ANOX_MAT_DEFAULT;
    const char *p = text;
    const char *end = text + len;

    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r')
            nl++;

        char line[128];
        size_t llen = (size_t)(nl - p);
        if (llen >= sizeof(line))
            llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';
        anox_trim_inplace(line);

        if (line[0] == '#') {
            cur_mat = anox_parse_material_tag(line + 1);
        } else if (line[0] && !(line[0] == '/' && line[1] == '/') && cur_mat != ANOX_MAT_DEFAULT) {
            if (out->count == out->capacity) {
                size_t new_cap = out->capacity ? out->capacity * 2u : 64u;
                anox_texinfo_entry_t *ne = realloc(out->entries, new_cap * sizeof(*ne));
                if (!ne) {
                    Anox_FreeTextureInfo(out);
                    return false;
                }
                out->entries = ne;
                out->capacity = new_cap;
            }
            anox_texinfo_entry_t *e = &out->entries[out->count++];
            anox_normalize_vpath(line, e->texname, sizeof(e->texname));
            e->material = cur_mat;
        }

        p = nl;
        while (p < end && (*p == '\n' || *p == '\r'))
            p++;
    }

    return out->count > 0;
}

void Anox_FreeTextureInfo(anox_texinfo_table_t *tbl)
{
    if (!tbl)
        return;
    free(tbl->entries);
    memset(tbl, 0, sizeof(*tbl));
}

anox_material_t Anox_LookupTextureMaterial(const anox_texinfo_table_t *tbl, const char *texname)
{
    if (!tbl || !texname || !texname[0])
        return ANOX_MAT_DEFAULT;
    char norm[64];
    anox_normalize_vpath(texname, norm, sizeof(norm));
    for (size_t i = 0; i < tbl->count; i++) {
        if (!Q_stricmp(tbl->entries[i].texname, norm))
            return tbl->entries[i].material;
    }
    return ANOX_MAT_DEFAULT;
}

/* =========================================================================
 * ATD1 Procedural & Animated Texture Decoder (.atd)
 * ========================================================================= */

bool Anox_ParseATD(const char *text, size_t len, anox_atd_desc_t *out)
{
    if (!text || len < 4 || !out)
        return false;
    memset(out, 0, sizeof(*out));
    out->width = 64;
    out->height = 64;
    out->colortype = 4;
    out->bilinear = true;

    const char *p = text;
    const char *end = text + len;

    /* Skip leading whitespace/BOM */
    while (p < end && isspace((unsigned char)*p))
        p++;
    if ((size_t)(end - p) < 4 || memcmp(p, "ATD1", 4) != 0)
        return false;
    while (p < end && *p != '\n' && *p != '\r')
        p++;

    bool in_bitmap = false;

    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r')
            nl++;

        char line[256];
        size_t llen = (size_t)(nl - p);
        if (llen >= sizeof(line))
            llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';

        /* Strip '#' comments */
        char *hash = strchr(line, '#');
        if (hash)
            *hash = '\0';
        anox_trim_inplace(line);

        if (line[0] == '!') {
            in_bitmap = !Q_stricmp(line, "!bitmap");
        } else if (line[0]) {
            char *eq = strchr(line, '=');
            if (eq) {
                *eq = '\0';
                char *key = line;
                char *val = eq + 1;
                anox_trim_inplace(key);
                anox_strip_quotes(val);

                if (!Q_stricmp(key, "type")) {
                    if (!Q_stricmp(val, "animation"))
                        out->type = ANOX_ATD_ANIMATION;
                    else if (!Q_stricmp(val, "interform"))
                        out->type = ANOX_ATD_INTERFORM;
                    else if (!Q_stricmp(val, "whitenoise"))
                        out->type = ANOX_ATD_WHITENOISE;
                } else if (!Q_stricmp(key, "width")) {
                    int w = atoi(val);
                    if (w >= 1 && w <= 2048) out->width = w;
                } else if (!Q_stricmp(key, "height")) {
                    int h = atoi(val);
                    if (h >= 1 && h <= 2048) out->height = h;
                } else if (!Q_stricmp(key, "colortype")) {
                    out->colortype = atoi(val);
                } else if (!Q_stricmp(key, "bilinear")) {
                    out->bilinear = atoi(val) != 0;
                } else if (!Q_stricmp(key, "clamp")) {
                    out->clamp = atoi(val) != 0;
                } else if (!Q_stricmp(key, "file") && in_bitmap && !out->primary_bitmap[0]) {
                    anox_normalize_vpath(val, out->primary_bitmap, sizeof(out->primary_bitmap));
                } else if (!Q_stricmp(key, "mother")) {
                    anox_normalize_vpath(val, out->mother, sizeof(out->mother));
                } else if (!Q_stricmp(key, "father")) {
                    anox_normalize_vpath(val, out->father, sizeof(out->father));
                } else if (!Q_stricmp(key, "palette")) {
                    anox_normalize_vpath(val, out->palette, sizeof(out->palette));
                }
            }
        }

        p = nl;
        while (p < end && (*p == '\n' || *p == '\r'))
            p++;
    }

    return out->type != ANOX_ATD_UNKNOWN;
}

static bool anox_rgba_has_transparency(const byte *rgba, int w, int h)
{
    size_t count = (size_t)w * (size_t)h;
    for (size_t i = 0; i < count; i++) {
        if (rgba[i * 4u + 3u] < 255u)
            return true;
    }
    return false;
}

bool Anox_SynthesizeATD(const anox_atd_desc_t *desc,
                        anox_rgba_loader_fn loader,
                        anox_rgba_free_fn loader_free,
                        void *loader_user,
                        void *(*alloc_fn)(size_t),
                        byte **out_rgba,
                        int *out_w,
                        int *out_h,
                        bool *out_has_alpha)
{
    if (!desc || !out_rgba || !out_w || !out_h)
        return false;
    if (!alloc_fn)
        alloc_fn = malloc;

    *out_rgba = NULL;
    *out_w = 0;
    *out_h = 0;
    if (out_has_alpha)
        *out_has_alpha = false;

    if (desc->type == ANOX_ATD_ANIMATION) {
        if (!loader || !desc->primary_bitmap[0])
            return false;
        byte *src = NULL;
        int sw = 0, sh = 0;
        if (!loader(desc->primary_bitmap, &src, &sw, &sh, loader_user) || !src || sw < 1 || sh < 1)
            return false;
        size_t bytes = (size_t)sw * (size_t)sh * 4u;
        byte *dst = alloc_fn(bytes);
        if (!dst) {
            if (loader_free) loader_free(src);
            return false;
        }
        memcpy(dst, src, bytes);
        if (loader_free) loader_free(src);
        *out_rgba = dst;
        *out_w = sw;
        *out_h = sh;
        if (out_has_alpha)
            *out_has_alpha = anox_rgba_has_transparency(dst, sw, sh);
        return true;
    }

    if (desc->type == ANOX_ATD_WHITENOISE) {
        int w = (desc->width >= 1 && desc->width <= 1024) ? desc->width : 64;
        int h = (desc->height >= 1 && desc->height <= 1024) ? desc->height : 64;
        byte *dst = alloc_fn((size_t)w * (size_t)h * 4u);
        if (!dst)
            return false;
        uint32_t rng = 0x51A7BEEFu;
        for (int i = 0; i < w * h; i++) {
            rng = rng * 1664525u + 1013904223u;
            byte v = (byte)(rng >> 24);
            dst[i * 4 + 0] = v;
            dst[i * 4 + 1] = v;
            dst[i * 4 + 2] = v;
            dst[i * 4 + 3] = 255;
        }
        *out_rgba = dst;
        *out_w = w;
        *out_h = h;
        return true;
    }

    if (desc->type == ANOX_ATD_INTERFORM) {
        int w = (desc->width >= 1 && desc->width <= 1024) ? desc->width : 64;
        int h = (desc->height >= 1 && desc->height <= 1024) ? desc->height : 64;
        byte *m_rgba = NULL, *f_rgba = NULL, *p_rgba = NULL;
        int mw = 0, mh = 0, fw = 0, fh = 0, pw = 0, ph = 0;

        if (loader && desc->mother[0])
            loader(desc->mother, &m_rgba, &mw, &mh, loader_user);
        if (loader && desc->father[0])
            loader(desc->father, &f_rgba, &fw, &fh, loader_user);
        if (loader && desc->palette[0])
            loader(desc->palette, &p_rgba, &pw, &ph, loader_user);

        byte *dst = alloc_fn((size_t)w * (size_t)h * 4u);
        if (!dst) {
            if (loader_free) {
                if (m_rgba) loader_free(m_rgba);
                if (f_rgba) loader_free(f_rgba);
                if (p_rgba) loader_free(p_rgba);
            }
            return false;
        }

        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                int mv = 128, fv = 128;
                if (m_rgba && mw > 0 && mh > 0) {
                    int mx = (x * mw) / w;
                    int my = (y * mh) / h;
                    const byte *mp = m_rgba + ((size_t)my * (size_t)mw + (size_t)mx) * 4u;
                    mv = (mp[0] * 77 + mp[1] * 150 + mp[2] * 29) >> 8;
                }
                if (f_rgba && fw > 0 && fh > 0) {
                    int fx = ((x + w / 3) % w) * fw / w;
                    int fy = ((y + h / 4) % h) * fh / h;
                    const byte *fp = f_rgba + ((size_t)fy * (size_t)fw + (size_t)fx) * 4u;
                    fv = (fp[0] * 77 + fp[1] * 150 + fp[2] * 29) >> 8;
                }
                int idx = (mv + fv) >> 1;
                byte *dp = dst + ((size_t)y * (size_t)w + (size_t)x) * 4u;
                if (p_rgba && pw > 0 && ph > 0) {
                    int px = (idx * (pw - 1)) / 255;
                    const byte *pp = p_rgba + (size_t)px * 4u;
                    dp[0] = pp[0];
                    dp[1] = pp[1];
                    dp[2] = pp[2];
                    dp[3] = 255;
                } else {
                    /* Fallback molten/organic tint if palette not present */
                    dp[0] = (byte)min(255, idx + 40);
                    dp[1] = (byte)((idx * 3) >> 2);
                    dp[2] = (byte)(idx >> 1);
                    dp[3] = 255;
                }
            }
        }

        if (loader_free) {
            if (m_rgba) loader_free(m_rgba);
            if (f_rgba) loader_free(f_rgba);
            if (p_rgba) loader_free(p_rgba);
        }

        *out_rgba = dst;
        *out_w = w;
        *out_h = h;
        return true;
    }

    return false;
}

/* =========================================================================
 * Windows BMP Decoder (8/24/32-bit uncompressed)
 * ========================================================================= */

bool Anox_DecodeBMP(const byte *raw, size_t raw_len,
                    void *(*alloc_fn)(size_t),
                    byte **out_rgba, int *out_w, int *out_h,
                    bool *out_has_alpha)
{
    if (!raw || raw_len < 54 || !out_rgba || !out_w || !out_h)
        return false;
    if (raw[0] != 'B' || raw[1] != 'M')
        return false;

    uint32_t data_ofs = RL32(raw + 10);
    uint32_t hdr_size = RL32(raw + 14);
    int32_t  w        = (int32_t)RL32(raw + 18);
    int32_t  h_signed = (int32_t)RL32(raw + 22);
    uint16_t planes   = RL16(raw + 26);
    uint16_t bpp      = RL16(raw + 28);
    uint32_t comp     = RL32(raw + 30);

    bool top_down = h_signed < 0;
    if (h_signed == INT32_MIN)
        return false;
    int32_t h = top_down ? -h_signed : h_signed;

    if (hdr_size < 40 || planes != 1 || comp != 0)
        return false;
    if (w < 1 || h < 1 || w > 4096 || h > 4096)
        return false;
    if (bpp != 8 && bpp != 24 && bpp != 32)
        return false;

    size_t row_bytes = (((size_t)w * (size_t)bpp + 31u) / 32u) * 4u;
    if ((uint64_t)data_ofs + (uint64_t)row_bytes * (uint64_t)h > raw_len)
        return false;

    const byte *pal = NULL;
    uint32_t pal_entries = 0;
    if (bpp == 8) {
        uint64_t pal_ofs = 14ULL + (uint64_t)hdr_size;
        uint32_t clr_used = RL32(raw + 46);
        pal_entries = clr_used ? clr_used : 256u;
        if (pal_entries > 256u) pal_entries = 256u;
        if (pal_ofs > (uint64_t)raw_len ||
            (uint64_t)pal_entries * 4ULL > (uint64_t)raw_len - pal_ofs)
            return false;
        pal = raw + (size_t)pal_ofs;
    }

    if (!alloc_fn)
        alloc_fn = malloc;
    byte *rgba = alloc_fn((size_t)w * (size_t)h * 4u);
    if (!rgba)
        return false;

    bool has_alpha = false;
    for (int32_t y = 0; y < h; y++) {
        int32_t src_y = top_down ? y : (h - 1 - y);
        const byte *src = raw + data_ofs + (size_t)src_y * row_bytes;
        byte *dst = rgba + (size_t)y * (size_t)w * 4u;

        if (bpp == 8) {
            for (int32_t x = 0; x < w; x++) {
                uint32_t idx = src[x];
                if (idx < pal_entries) {
                    dst[x * 4 + 0] = pal[idx * 4 + 2];
                    dst[x * 4 + 1] = pal[idx * 4 + 1];
                    dst[x * 4 + 2] = pal[idx * 4 + 0];
                } else {
                    dst[x * 4 + 0] = dst[x * 4 + 1] = dst[x * 4 + 2] = 0;
                }
                dst[x * 4 + 3] = 255;
            }
        } else if (bpp == 24) {
            for (int32_t x = 0; x < w; x++) {
                dst[x * 4 + 0] = src[x * 3 + 2];
                dst[x * 4 + 1] = src[x * 3 + 1];
                dst[x * 4 + 2] = src[x * 3 + 0];
                dst[x * 4 + 3] = 255;
            }
        } else {
            for (int32_t x = 0; x < w; x++) {
                dst[x * 4 + 0] = src[x * 4 + 2];
                dst[x * 4 + 1] = src[x * 4 + 1];
                dst[x * 4 + 2] = src[x * 4 + 0];
                dst[x * 4 + 3] = src[x * 4 + 3];
                if (src[x * 4 + 3] < 255)
                    has_alpha = true;
            }
        }
    }

    *out_rgba = rgba;
    *out_w = (int)w;
    *out_h = (int)h;
    if (out_has_alpha)
        *out_has_alpha = has_alpha;
    return true;
}

/* =========================================================================
 * MODELS.dat/entity.dat Pipe-Delimited Entity Table
 * ========================================================================= */

bool Anox_ParseEntityTable(const char *text, size_t len, anox_entity_table_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!text || len == 0)
        return false;

    const char *p = text;
    const char *end = text + len;

    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r')
            nl++;

        char line[512];
        size_t llen = (size_t)(nl - p);
        if (llen >= sizeof(line))
            llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';
        anox_trim_inplace(line);

        if (line[0] && !(line[0] == '/' && line[1] == '/') && strchr(line, '|')) {
            char *fields[26];
            int nfields = 0;
            char *cur = line;
            while (cur && nfields < 26) {
                fields[nfields++] = cur;
                char *bar = strchr(cur, '|');
                if (bar) {
                    *bar = '\0';
                    cur = bar + 1;
                } else {
                    cur = NULL;
                }
            }
            for (int i = 0; i < nfields; i++)
                anox_trim_inplace(fields[i]);

            if (nfields >= 12 && fields[0][0]) {
                if (out->count == out->capacity) {
                    size_t new_cap = out->capacity ? out->capacity * 2u : 256u;
                    anox_entity_def_t *nd = realloc(out->defs, new_cap * sizeof(*nd));
                    if (!nd) {
                        Anox_FreeEntityTable(out);
                        return false;
                    }
                    out->defs = nd;
                    out->capacity = new_cap;
                }
                anox_entity_def_t *d = &out->defs[out->count++];
                memset(d, 0, sizeof(*d));
                Q_strlcpy(d->classname, fields[0], sizeof(d->classname));
                anox_normalize_vpath(fields[1], d->model_path, sizeof(d->model_path));
                d->scale[0] = (float)atof(fields[2]);
                d->scale[1] = (float)atof(fields[3]);
                d->scale[2] = (float)atof(fields[4]);
                if (d->scale[0] <= 0.0f) d->scale[0] = 1.0f;
                if (d->scale[1] <= 0.0f) d->scale[1] = 1.0f;
                if (d->scale[2] <= 0.0f) d->scale[2] = 1.0f;
                Q_strlcpy(d->entity_type, fields[5], sizeof(d->entity_type));
                d->mins[0] = (float)atof(fields[6]);
                d->mins[1] = (float)atof(fields[7]);
                d->mins[2] = (float)atof(fields[8]);
                d->maxs[0] = (float)atof(fields[9]);
                d->maxs[1] = (float)atof(fields[10]);
                d->maxs[2] = (float)atof(fields[11]);
                if (nfields > 12) d->noshadow = !Q_stricmp(fields[12], "noshadow");
                if (nfields > 13) d->solidflag = atoi(fields[13]);
                if (nfields > 14) d->walk_speed = (float)atof(fields[14]);
                if (nfields > 15) d->run_speed = (float)atof(fields[15]);
                if (nfields > 16) d->speed = (float)atof(fields[16]);
                if (nfields > 17) d->lighting = atoi(fields[17]);
                if (nfields > 18) d->blending = atoi(fields[18]);
                if (nfields > 19) Q_strlcpy(d->target_seq, fields[19], sizeof(d->target_seq));
                if (nfields > 22) Q_strlcpy(d->spawn_seq, fields[22], sizeof(d->spawn_seq));
                if (nfields > 23) Q_strlcpy(d->description, fields[23], sizeof(d->description));
            }
        }

        p = nl;
        while (p < end && (*p == '\n' || *p == '\r'))
            p++;
    }

    if (out->count > 0)
        anox_entity_table_build_index(out);

    return out->count > 0;
}

void Anox_FreeEntityTable(anox_entity_table_t *tbl)
{
    if (!tbl)
        return;
    free(tbl->defs);
    free(tbl->hash_slots);
    memset(tbl, 0, sizeof(*tbl));
}

const anox_entity_def_t *Anox_FindEntityDef(const anox_entity_table_t *tbl, const char *classname)
{
    if (!tbl || !classname || !classname[0])
        return NULL;
    if (tbl->hash_slots && tbl->hash_cap > 0) {
        size_t mask = tbl->hash_cap - 1u;
        size_t pos = anox_hash_istr(classname) & mask;
        while (tbl->hash_slots[pos] != UINT32_MAX) {
            uint32_t idx = tbl->hash_slots[pos];
            if (idx < tbl->count && !Q_stricmp(tbl->defs[idx].classname, classname))
                return &tbl->defs[idx];
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
    for (size_t i = 0; i < tbl->count; i++) {
        if (!Q_stricmp(tbl->defs[i].classname, classname))
            return &tbl->defs[i];
    }
    return NULL;
}

/* =========================================================================
 * OBJECTS.dat .gdb Database Parser
 * ========================================================================= */

bool Anox_ParseGdb(const char *text, size_t len, anox_gdb_table_t *out)
{
    if (!out)
        return false;
    if (!text || len == 0)
        return false;

    const char *p = text;
    const char *end = text + len;
    anox_gdb_object_t *cur = NULL;
    bool in_block = false;
    size_t added = 0;

    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r')
            nl++;

        char line[384];
        size_t llen = (size_t)(nl - p);
        if (llen >= sizeof(line))
            llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';

        /* Strip // comments outside quotes */
        bool in_q = false;
        for (char *c = line; *c; c++) {
            if (*c == '"') in_q = !in_q;
            else if (!in_q && c[0] == '/' && c[1] == '/') {
                *c = '\0';
                break;
            }
        }
        anox_trim_inplace(line);

        if (line[0] == '#') {
            char *sp = line + 1;
            while (*sp && !isspace((unsigned char)*sp))
                sp++;
            char sec[32] = { 0 };
            size_t slen = (size_t)(sp - (line + 1));
            if (slen >= sizeof(sec)) slen = sizeof(sec) - 1;
            memcpy(sec, line + 1, slen);
            while (*sp && isspace((unsigned char)*sp))
                sp++;

            if (out->count == out->capacity) {
                size_t new_cap = out->capacity ? out->capacity * 2u : 64u;
                anox_gdb_object_t *ni = realloc(out->items, new_cap * sizeof(*ni));
                if (!ni)
                    return false;
                out->items = ni;
                out->capacity = new_cap;
            }
            cur = &out->items[out->count++];
            memset(cur, 0, sizeof(*cur));
            Q_strlcpy(cur->section, sec, sizeof(cur->section));
            Q_strlcpy(cur->name, sp, sizeof(cur->name));
            cur->hp_multiplier = 1.0f;
            cur->dmg_multiplier = 1.0f;
            in_block = false;
            added++;
        } else if (line[0] == '{') {
            in_block = (cur != NULL);
        } else if (line[0] == '}') {
            in_block = false;
            cur = NULL;
        } else if (in_block && cur && line[0]) {
            /* Format: <key> <type> <value> */
            char *s = line;
            char *kstart = s;
            while (*s && !isspace((unsigned char)*s)) s++;
            if (!*s) goto next_line;
            *s++ = '\0';
            while (*s && isspace((unsigned char)*s)) s++;
            /* skip type token (string, int, float, file) */
            while (*s && !isspace((unsigned char)*s)) s++;
            while (*s && isspace((unsigned char)*s)) s++;
            anox_strip_quotes(s);

            if (!Q_stricmp(kstart, "classname")) Q_strlcpy(cur->classname, s, sizeof(cur->classname));
            else if (!Q_stricmp(kstart, "type")) Q_strlcpy(cur->type, s, sizeof(cur->type));
            else if (!Q_stricmp(kstart, "subtype")) Q_strlcpy(cur->subtype, s, sizeof(cur->subtype));
            else if (!Q_stricmp(kstart, "owner")) Q_strlcpy(cur->owner, s, sizeof(cur->owner));
            else if (!Q_stricmp(kstart, "color")) Q_strlcpy(cur->color, s, sizeof(cur->color));
            else if (!Q_stricmp(kstart, "desc")) Q_strlcpy(cur->desc, s, sizeof(cur->desc));
            else if (!Q_stricmp(kstart, "effect")) Q_strlcpy(cur->effect, s, sizeof(cur->effect));
            else if (!Q_stricmp(kstart, "damage")) Q_strlcpy(cur->damage, s, sizeof(cur->damage));
            else if (!Q_stricmp(kstart, "range_damage")) Q_strlcpy(cur->range_damage, s, sizeof(cur->range_damage));
            else if (!Q_stricmp(kstart, "battle_drop")) Q_strlcpy(cur->battle_drop, s, sizeof(cur->battle_drop));
            else if (!Q_stricmp(kstart, "use_description")) Q_strlcpy(cur->use_description, s, sizeof(cur->use_description));
            else if (!Q_stricmp(kstart, "buy_value")) cur->buy_value = atoi(s);
            else if (!Q_stricmp(kstart, "sell_value")) cur->sell_value = atoi(s);
            else if (!Q_stricmp(kstart, "maxhp")) cur->maxhp = atoi(s);
            else if (!Q_stricmp(kstart, "maxenergy")) cur->maxenergy = atoi(s);
            else if (!Q_stricmp(kstart, "xp_shares")) cur->xp_shares = (float)atof(s);
            else if (!Q_stricmp(kstart, "hp_multiplier")) cur->hp_multiplier = (float)atof(s);
            else if (!Q_stricmp(kstart, "dmg_multiplier")) cur->dmg_multiplier = (float)atof(s);
        }

next_line:
        p = nl;
        while (p < end && (*p == '\n' || *p == '\r'))
            p++;
    }

    if (added > 0)
        anox_gdb_table_build_index(out);

    return added > 0;
}

void Anox_FreeGdb(anox_gdb_table_t *tbl)
{
    if (!tbl)
        return;
    free(tbl->items);
    free(tbl->class_slots);
    free(tbl->name_slots);
    memset(tbl, 0, sizeof(*tbl));
}

const anox_gdb_object_t *Anox_FindGdbByClass(const anox_gdb_table_t *tbl, const char *classname)
{
    if (!tbl || !classname || !classname[0])
        return NULL;
    if (tbl->class_slots && tbl->hash_cap > 0) {
        size_t mask = tbl->hash_cap - 1u;
        size_t pos = anox_hash_istr(classname) & mask;
        while (tbl->class_slots[pos] != UINT32_MAX) {
            uint32_t idx = tbl->class_slots[pos];
            if (idx < tbl->count && !Q_stricmp(tbl->items[idx].classname, classname))
                return &tbl->items[idx];
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
    for (size_t i = 0; i < tbl->count; i++) {
        if (tbl->items[i].classname[0] && !Q_stricmp(tbl->items[i].classname, classname))
            return &tbl->items[i];
    }
    return NULL;
}

const anox_gdb_object_t *Anox_FindGdbByName(const anox_gdb_table_t *tbl, const char *name)
{
    if (!tbl || !name || !name[0])
        return NULL;
    if (tbl->name_slots && tbl->hash_cap > 0) {
        size_t mask = tbl->hash_cap - 1u;
        size_t pos = anox_hash_istr(name) & mask;
        while (tbl->name_slots[pos] != UINT32_MAX) {
            uint32_t idx = tbl->name_slots[pos];
            if (idx < tbl->count && !Q_stricmp(tbl->items[idx].name, name))
                return &tbl->items[idx];
            pos = (pos + 1u) & mask;
        }
        return NULL;
    }
    for (size_t i = 0; i < tbl->count; i++) {
        if (tbl->items[i].name[0] && !Q_stricmp(tbl->items[i].name, name))
            return &tbl->items[i];
    }
    return NULL;
}

/* =========================================================================
 * GAMEFLOW.dat .ape Binary Script Extractor
 * ========================================================================= */

bool Anox_ParseApeSequenceKey(const char *seq_str, uint32_t *out_seq_id)
{
    if (!seq_str || !seq_str[0] || !out_seq_id)
        return false;
    const char *colon = strchr(seq_str, ':');
    if (!colon)
        return false;
    char *e1 = NULL, *e2 = NULL;
    unsigned long file_num = strtoul(seq_str, &e1, 10);
    unsigned long entry_num = strtoul(colon + 1, &e2, 10);
    if (e1 != colon || e2 == colon + 1 || file_num > 400000ul || entry_num >= 10000ul)
        return false;
    *out_seq_id = (uint32_t)(file_num * 10000ul + entry_num);
    return true;
}

static bool anox_is_printable_text(const byte *buf, size_t len)
{
    if (len < 6)
        return false;
    size_t alpha = 0;
    size_t spaces = 0;
    for (size_t i = 0; i < len; i++) {
        byte c = buf[i];
        if (c < 0x20 || c > 0x7E)
            return false;
        if (isalpha(c)) alpha++;
        if (c == ' ') spaces++;
    }
    /* Reject file paths and raw console commands when extracting dialogue */
    if (alpha < 4)
        return false;
    if (spaces == 0 && len > 24)
        return false;
    return true;
}

static bool anox_looks_like_path_or_cmd(const char *s)
{
    if (!s || !s[0])
        return true;
    if (strstr(s, ".pcx") || strstr(s, ".tga") || strstr(s, ".png") ||
        strstr(s, ".wav") || strstr(s, ".mp3") || strstr(s, ".atd") ||
        strstr(s, ".md2") || strstr(s, ".mda") || strstr(s, "sendernet/"))
        return true;
    if (!Q_stricmpn(s, "playlevelmusic", 14) || !Q_stricmpn(s, "bind ", 5) ||
        !Q_stricmpn(s, "invoke ", 7) || !Q_stricmpn(s, "loopscene", 9) ||
        !Q_stricmpn(s, "stopscene", 9) || !Q_stricmpn(s, "anox_", 5) ||
        !Q_stricmpn(s, "APE_", 4) || !Q_stricmpn(s, "gamevar ", 8))
        return true;
    return false;
}

bool Anox_ParseApe(const byte *raw, size_t raw_len, anox_ape_data_t *out)
{
    if (!out)
        return false;
    memset(out, 0, sizeof(*out));
    if (!raw || raw_len < 16)
        return false;

    /* Validate APE compiled header version dword (0x0000013d = 317 in retail/demo) */
    uint32_t ver = RL32(raw);
    if (ver == 0 || ver > 4096u)
        return false;

    /* 1. Extract first non-empty playlevelmusic directive */
    const char *needle = "playlevelmusic ";
    const size_t nlen = strlen(needle);
    for (size_t i = 0; i + nlen < raw_len; i++) {
        if (memcmp(raw + i, needle, nlen) == 0) {
            size_t j = i + nlen;
            while (j < raw_len && (raw[j] == ' ' || raw[j] == '"'))
                j++;
            size_t start = j;
            while (j < raw_len && raw[j] >= 0x20 && raw[j] <= 0x7E &&
                   raw[j] != '"' && raw[j] != ';' && raw[j] != '\r' && raw[j] != '\n')
                j++;
            size_t mlen = j - start;
            if (mlen > 4 && mlen < sizeof(out->level_music) - 8) {
                char track[MAX_QPATH];
                memcpy(track, raw + start, mlen);
                track[mlen] = '\0';
                for (size_t k = 0; k < mlen; k++) {
                    if (track[k] == '\\') track[k] = '/';
                }
                if (!Q_stricmpn(track, "music/", 6)) {
                    Q_strlcpy(out->level_music, track, sizeof(out->level_music));
                } else {
                    Q_snprintf(out->level_music, sizeof(out->level_music), "music/%s", track);
                }
                break;
            }
        }
    }

    /* 2. Extract readable dialogue windows bounded safely across the APE blob */
    uint32_t current_seq = RL32(raw + 8);
    char last_speaker[64] = { 0 };
    size_t i = 12;

    while (i < raw_len && out->num_dialogues < 256u) {
        /* Detect APE sequence/window boundary tag: 0x00 0x00 followed by plausible id */
        if (i + 6 < raw_len && raw[i] == 'W' && raw[i + 1] == 0x05) {
            if (i >= 4) {
                uint32_t cand = RL32(raw + i - 4);
                if (cand >= 10000u && cand <= 4000000000u)
                    current_seq = cand;
            }
        }

        if (raw[i] >= 0x20 && raw[i] <= 0x7E) {
            size_t start = i;
            while (i < raw_len && raw[i] >= 0x20 && raw[i] <= 0x7E)
                i++;
            size_t slen = i - start;
            if (slen >= 6 && slen < 250 && anox_is_printable_text(raw + start, slen)) {
                char buf[256];
                memcpy(buf, raw + start, slen);
                buf[slen] = '\0';
                anox_trim_inplace(buf);

                if (!anox_looks_like_path_or_cmd(buf)) {
                    /* Short Title-Case strings without sentence punctuation are speaker titles */
                    if (slen <= 36 && !strchr(buf, '.') && !strchr(buf, '!') && !strchr(buf, '?') &&
                        isupper((unsigned char)buf[0])) {
                        Q_strlcpy(last_speaker, buf, sizeof(last_speaker));
                    } else if (slen >= 18 && strchr(buf, ' ')) {
                        if (out->num_dialogues == out->cap_dialogues) {
                            size_t ncap = out->cap_dialogues ? out->cap_dialogues * 2u : 32u;
                            anox_ape_dialogue_t *nd = realloc(out->dialogues, ncap * sizeof(*nd));
                            if (!nd)
                                break;
                            out->dialogues = nd;
                            out->cap_dialogues = ncap;
                        }
                        anox_ape_dialogue_t *d = &out->dialogues[out->num_dialogues++];
                        d->seq_id = current_seq;
                        Q_strlcpy(d->speaker, last_speaker[0] ? last_speaker : "Anachronox", sizeof(d->speaker));
                        Q_strlcpy(d->text, buf, sizeof(d->text));
                    }
                }
            }
        } else {
            i++;
        }
    }

    return true;
}

void Anox_FreeApe(anox_ape_data_t *ape)
{
    if (!ape)
        return;
    free(ape->dialogues);
    memset(ape, 0, sizeof(*ape));
}

const anox_ape_dialogue_t *Anox_FindApeDialogue(const anox_ape_data_t *ape, uint32_t seq_id)
{
    if (!ape || ape->num_dialogues == 0)
        return NULL;
    for (size_t i = 0; i < ape->num_dialogues; i++) {
        if (ape->dialogues[i].seq_id == seq_id)
            return &ape->dialogues[i];
    }
    return &ape->dialogues[seq_id % ape->num_dialogues];
}

/* =========================================================================
 * BATTLE.dat .bed Arena Parser
 * ========================================================================= */

bool Anox_ParseBed(const char *text, size_t len, anox_bed_arena_t *out)
{
    if (!text || len == 0 || !out)
        return false;
    memset(out, 0, sizeof(*out));
    out->radius = 448.0f;
    out->height = 256.0f;

    const char *p = text;
    const char *end = text + len;
    bool in_ent = false;
    bool is_mgr = false;
    bool found_mgr = false;
    anox_bed_arena_t tmp;
    memset(&tmp, 0, sizeof(tmp));

    while (p < end) {
        const char *nl = p;
        while (nl < end && *nl != '\n' && *nl != '\r')
            nl++;

        char line[256];
        size_t llen = (size_t)(nl - p);
        if (llen >= sizeof(line))
            llen = sizeof(line) - 1;
        memcpy(line, p, llen);
        line[llen] = '\0';
        anox_trim_inplace(line);

        if (line[0] == '{') {
            in_ent = true;
            is_mgr = false;
            memset(&tmp, 0, sizeof(tmp));
            tmp.radius = 448.0f;
            tmp.height = 256.0f;
        } else if (line[0] == '}') {
            if (is_mgr) {
                *out = tmp;
                found_mgr = true;
            }
            in_ent = false;
            is_mgr = false;
        } else if (in_ent && line[0] == '"') {
            char *q1 = strchr(line + 1, '"');
            char *q2 = q1 ? strchr(q1 + 1, '"') : NULL;
            char *q3 = q2 ? strchr(q2 + 1, '"') : NULL;
            if (q1 && q2 && q3) {
                *q1 = '\0';
                *q3 = '\0';
                const char *k = line + 1;
                const char *v = q2 + 1;
                if (!Q_stricmp(k, "classname") && !Q_stricmp(v, "info_battle_manager")) {
                    is_mgr = true;
                } else if (!Q_stricmp(k, "origin")) {
                    sscanf(v, "%f %f %f", &tmp.origin[0], &tmp.origin[1], &tmp.origin[2]);
                } else if (!Q_stricmp(k, "angles")) {
                    sscanf(v, "%f %f %f", &tmp.angles[0], &tmp.angles[1], &tmp.angles[2]);
                } else if (!Q_stricmp(k, "volumeradius")) {
                    tmp.radius = (float)atof(v);
                } else if (!Q_stricmp(k, "volumeheight")) {
                    tmp.height = (float)atof(v);
                } else if (!Q_stricmp(k, "music")) {
                    anox_normalize_vpath(v, tmp.music, sizeof(tmp.music));
                } else if (!Q_stricmp(k, "bosses")) {
                    tmp.is_boss = atoi(v) != 0;
                }
            }
        }

        p = nl;
        while (p < end && (*p == '\n' || *p == '\r'))
            p++;
    }

    return found_mgr;
}
