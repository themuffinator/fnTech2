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

#include "common/relight.h"
#include "common/common.h"
#include "common/files.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/mdfour.h"
#include "common/zone.h"
#include "format/bsp.h"

#define JSMN_STATIC
#include "common/jsmn.h"

#if USE_ZLIB
#include <zlib.h>
#endif

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * Runtime configuration state (synced from cvars in BSP_Init)
 * ========================================================================= */

static rlit_config_t rlit_cfg = {
    .enabled            = true,
    .verify_mode        = RLIT_VERIFY_STRICT,
    .variant            = "",
    .use_indirect       = false,
    .use_color_pipeline = true,
    .use_atmosphere     = true,
    .use_deluxemap      = true,
};

void RLIT_SetConfig(const rlit_config_t *cfg)
{
    if (!cfg) {
        return;
    }
    rlit_cfg = *cfg;
    rlit_cfg.variant[sizeof(rlit_cfg.variant) - 1] = '\0';
}

const rlit_config_t *RLIT_GetConfig(void)
{
    return &rlit_cfg;
}

bool RLIT_UseIndirectLightmaps(void)
{
    return rlit_cfg.use_indirect;
}

bool RLIT_ColorPipelineEnabled(void)
{
    return rlit_cfg.use_color_pipeline;
}

bool RLIT_AtmosphereEnabled(void)
{
    return rlit_cfg.use_atmosphere;
}

bool RLIT_DeluxemapEnabled(void)
{
    return rlit_cfg.use_deluxemap;
}

/* =========================================================================
 * Error formatting helper
 * ========================================================================= */

static void rlit_set_err(char *err, size_t err_sz, const char *fmt, ...)
{
    if (!err || err_sz == 0) {
        return;
    }
    va_list ap;
    va_start(ap, fmt);
    Q_vsnprintf(err, err_sz, fmt, ap);
    va_end(ap);
}

/* =========================================================================
 * IEEE 802.3 CRC-32
 * ========================================================================= */

static uint32_t rlit_crc32_table[256];
static bool     rlit_crc32_ready = false;

static void rlit_crc32_init(void)
{
    if (rlit_crc32_ready) {
        return;
    }
    for (uint32_t i = 0; i < 256u; i++) {
        uint32_t c = i;
        for (int b = 0; b < 8; b++) {
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        }
        rlit_crc32_table[i] = c;
    }
    rlit_crc32_ready = true;
}

static uint32_t rlit_crc32_update(uint32_t crc, const void *data, size_t len)
{
    rlit_crc32_init();
    const byte *p = (const byte *)data;
    for (size_t i = 0; i < len; i++) {
        crc = rlit_crc32_table[(crc ^ p[i]) & 0xFFu] ^ (crc >> 8);
    }
    return crc;
}

uint32_t RLIT_Crc32(const void *data, size_t len)
{
    return rlit_crc32_update(0xFFFFFFFFu, data, len) ^ 0xFFFFFFFFu;
}

/* =========================================================================
 * FIPS 180-4 SHA-256
 * ========================================================================= */

typedef struct {
    uint32_t state[8];
    uint64_t total_bytes;
    byte     block[64];
    size_t   block_used;
} rlit_sha256_ctx_t;

static const uint32_t rlit_sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
};

static inline uint32_t rlit_rotr32(uint32_t v, unsigned s)
{
    return (v >> s) | (v << (32u - s));
}

static inline uint32_t rlit_load_be32(const byte *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8)  | (uint32_t)p[3];
}

static inline void rlit_store_be32(byte *p, uint32_t v)
{
    p[0] = (byte)((v >> 24) & 0xFFu);
    p[1] = (byte)((v >> 16) & 0xFFu);
    p[2] = (byte)((v >> 8)  & 0xFFu);
    p[3] = (byte)(v & 0xFFu);
}

static inline void rlit_store_be64(byte *p, uint64_t v)
{
    for (int i = 0; i < 8; i++) {
        p[i] = (byte)((v >> (56 - i * 8)) & 0xFFu);
    }
}

static void rlit_sha256_init(rlit_sha256_ctx_t *ctx)
{
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->total_bytes = 0;
    ctx->block_used = 0;
}

static void rlit_sha256_compress(rlit_sha256_ctx_t *ctx, const byte blk[64])
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++) {
        w[i] = rlit_load_be32(blk + (size_t)i * 4u);
    }
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = rlit_rotr32(w[i - 15], 7) ^ rlit_rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        uint32_t s1 = rlit_rotr32(w[i - 2], 17) ^ rlit_rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    uint32_t a = ctx->state[0];
    uint32_t b = ctx->state[1];
    uint32_t c = ctx->state[2];
    uint32_t d = ctx->state[3];
    uint32_t e = ctx->state[4];
    uint32_t f = ctx->state[5];
    uint32_t g = ctx->state[6];
    uint32_t h = ctx->state[7];

    for (int i = 0; i < 64; i++) {
        uint32_t S1 = rlit_rotr32(e, 6) ^ rlit_rotr32(e, 11) ^ rlit_rotr32(e, 25);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + rlit_sha256_k[i] + w[i];
        uint32_t S0 = rlit_rotr32(a, 2) ^ rlit_rotr32(a, 13) ^ rlit_rotr32(a, 22);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    ctx->state[0] += a;
    ctx->state[1] += b;
    ctx->state[2] += c;
    ctx->state[3] += d;
    ctx->state[4] += e;
    ctx->state[5] += f;
    ctx->state[6] += g;
    ctx->state[7] += h;
}

static void rlit_sha256_update(rlit_sha256_ctx_t *ctx, const void *data, size_t len)
{
    const byte *p = (const byte *)data;
    ctx->total_bytes += (uint64_t)len;

    if (ctx->block_used > 0) {
        size_t take = min(64u - ctx->block_used, len);
        memcpy(ctx->block + ctx->block_used, p, take);
        ctx->block_used += take;
        p += take;
        len -= take;
        if (ctx->block_used == 64u) {
            rlit_sha256_compress(ctx, ctx->block);
            ctx->block_used = 0;
        }
    }

    while (len >= 64u) {
        rlit_sha256_compress(ctx, p);
        p += 64u;
        len -= 64u;
    }

    if (len > 0) {
        memcpy(ctx->block, p, len);
        ctx->block_used = len;
    }
}

static void rlit_sha256_update_u32(rlit_sha256_ctx_t *ctx, uint32_t v)
{
    byte buf[4];
    WL32(buf, v);
    rlit_sha256_update(ctx, buf, 4);
}

static void rlit_sha256_update_i32(rlit_sha256_ctx_t *ctx, int32_t v)
{
    rlit_sha256_update_u32(ctx, (uint32_t)v);
}

static void rlit_sha256_final(rlit_sha256_ctx_t *ctx, uint8_t out[32])
{
    uint64_t total_bits = ctx->total_bytes * 8ull;
    ctx->block[ctx->block_used++] = 0x80u;
    if (ctx->block_used > 56u) {
        memset(ctx->block + ctx->block_used, 0, 64u - ctx->block_used);
        rlit_sha256_compress(ctx, ctx->block);
        ctx->block_used = 0;
    }
    memset(ctx->block + ctx->block_used, 0, 56u - ctx->block_used);
    rlit_store_be64(ctx->block + 56u, total_bits);
    rlit_sha256_compress(ctx, ctx->block);

    for (int i = 0; i < 8; i++) {
        rlit_store_be32(out + (size_t)i * 4u, ctx->state[i]);
    }
}

void RLIT_Sha256(const void *data, size_t len, uint8_t out[32])
{
    rlit_sha256_ctx_t ctx;
    rlit_sha256_init(&ctx);
    if (data && len > 0) {
        rlit_sha256_update(&ctx, data, len);
    }
    rlit_sha256_final(&ctx, out);
}

void RLIT_HexFormat(const uint8_t *bytes, size_t len, char *out, size_t out_size)
{
    static const char hex[] = "0123456789abcdef";
    if (!out || out_size == 0) {
        return;
    }
    size_t pos = 0;
    for (size_t i = 0; i < len && pos + 2 < out_size; i++) {
        out[pos++] = hex[(bytes[i] >> 4) & 0x0Fu];
        out[pos++] = hex[bytes[i] & 0x0Fu];
    }
    out[pos] = '\0';
}

/* =========================================================================
 * OpenGL 4.6 E5BGR9 shared-exponent RGB9E5 helpers
 * ========================================================================= */

void RLIT_UnpackRGB9E5(uint32_t packed, float out_rgb[3])
{
    uint32_t rm = packed & 0x1FFu;
    uint32_t gm = (packed >> 9) & 0x1FFu;
    uint32_t bm = (packed >> 18) & 0x1FFu;
    int exp = (int)((packed >> 27) & 0x1Fu) - 24;
    float scale = ldexpf(1.0f, exp);
    out_rgb[0] = (float)rm * scale;
    out_rgb[1] = (float)gm * scale;
    out_rgb[2] = (float)bm * scale;
}

uint32_t RLIT_PackRGB9E5(const float rgb[3])
{
    const float max_rep = (511.0f / 512.0f) * 65536.0f;
    float r = isfinite(rgb[0]) ? Q_clipf(rgb[0], 0.0f, max_rep) : 0.0f;
    float g = isfinite(rgb[1]) ? Q_clipf(rgb[1], 0.0f, max_rep) : 0.0f;
    float b = isfinite(rgb[2]) ? Q_clipf(rgb[2], 0.0f, max_rep) : 0.0f;

    float max_c = max(r, max(g, b));
    if (max_c <= 0.0f) {
        return 0u;
    }

    int exp_shared = max(-16, (int)floorf(log2f(max_c))) + 16;
    float denom = ldexpf(1.0f, exp_shared - 24);
    int max_s = (int)floorf(max_c / denom + 0.5f);
    if (max_s >= 512) {
        exp_shared++;
    }
    exp_shared = Q_clip(exp_shared, 0, 31);
    float scale = ldexpf(1.0f, exp_shared - 24);

    uint32_t ri = (uint32_t)Q_clip((int)floorf(r / scale + 0.5f), 0, 511);
    uint32_t gi = (uint32_t)Q_clip((int)floorf(g / scale + 0.5f), 0, 511);
    uint32_t bi = (uint32_t)Q_clip((int)floorf(b / scale + 0.5f), 0, 511);

    return ((uint32_t)exp_shared << 27) | (bi << 18) | (gi << 9) | ri;
}

uint32_t RLIT_ScaleRGB9E5(uint32_t packed, float scale)
{
    if (packed == 0u || scale <= 0.0f) {
        return 0u;
    }
    float rgb[3];
    RLIT_UnpackRGB9E5(packed, rgb);
    rgb[0] *= scale;
    rgb[1] *= scale;
    rgb[2] *= scale;
    return RLIT_PackRGB9E5(rgb);
}

/* =========================================================================
 * BSP family helpers & canonical SLOP_GEOM_V1 inspection
 * ========================================================================= */

const char *RLIT_BspFamilyName(rlit_bsp_family_t family)
{
    switch (family) {
    case RLIT_BSP_Q1_BSP29:   return "q1_bsp29";
    case RLIT_BSP_Q1_BSP2:    return "q1_bsp2";
    case RLIT_BSP_Q1_BSP2RMQ: return "q1_bsp2rmq";
    case RLIT_BSP_H2_BSP29:   return "h2_bsp29";
    case RLIT_BSP_H2_BSP2:    return "h2_bsp2";
    case RLIT_BSP_H2_BSP2RMQ: return "h2_bsp2rmq";
    case RLIT_BSP_HL_BSP30:   return "hl_bsp30";
    case RLIT_BSP_Q2_IBSP38:  return "q2_ibsp38";
    case RLIT_BSP_Q2_QBISM38: return "q2_qbism38";
    default:                  return "unknown";
    }
}

bool RLIT_FamilyHasRgbLightmap(rlit_bsp_family_t family)
{
    return family == RLIT_BSP_Q2_IBSP38 ||
           family == RLIT_BSP_Q2_QBISM38 ||
           family == RLIT_BSP_HL_BSP30;
}

static bool rlit_range_ok(uint64_t ofs, uint64_t len, size_t total)
{
    return ofs <= (uint64_t)total && len <= (uint64_t)total - ofs;
}

static inline uint64_t rlit_rl64(const byte *p)
{
    return (uint64_t)RL32(p) | ((uint64_t)RL32(p + 4) << 32);
}

bool RLIT_InspectRawBsp(const byte *bsp_data, size_t bsp_len, bool is_hexen2,
                        rlit_bsp_info_t *out_info, char *err, size_t err_sz)
{
    if (!bsp_data || bsp_len < 16 || !out_info) {
        rlit_set_err(err, err_sz, "invalid BSP buffer");
        return false;
    }

    memset(out_info, 0, sizeof(*out_info));

    uint32_t magic = RL32(bsp_data);
    bool is_q2 = false;
    bool is_wide = false;
    size_t lump_table_ofs = 4u;
    size_t num_header_lumps = 15u;
    size_t idx_planes = 1u, idx_verts = 3u, idx_faces = 7u;
    size_t idx_edges = 12u, idx_surfedges = 13u, idx_models = 14u;
    size_t model_disk_size = 64u;
    size_t model_firstface_ofs = 56u;

    const uint32_t qbsp_magic = MakeLittleLong('Q', 'B', 'S', 'P');
    if (magic == IDBSPHEADER || magic == qbsp_magic) {
        int32_t ver = (int32_t)RL32(bsp_data + 4);
        if (ver != BSPVERSION) {
            rlit_set_err(err, err_sz, "unsupported Q2 BSP version %d for RLIT", ver);
            return false;
        }
        is_q2 = true;
        is_wide = (magic == qbsp_magic);
        out_info->family = is_wide ? RLIT_BSP_Q2_QBISM38 : RLIT_BSP_Q2_IBSP38;
        out_info->ident = magic;
        out_info->version = ver;
        lump_table_ofs = 8u;
        num_header_lumps = 19u;
        idx_planes = 1u;
        idx_verts = 2u;
        idx_faces = 6u;
        idx_edges = 11u;
        idx_surfedges = 12u;
        idx_models = 13u;
        model_disk_size = 48u;
        model_firstface_ofs = 40u;
    } else if (magic == 29u ||
               magic == MakeLittleLong('B', 'S', 'P', '2') ||
               magic == MakeLittleLong('2', 'P', 'S', 'B')) {
        is_wide = (magic != 29u);
        out_info->ident = magic;
        out_info->version = (magic == 29u) ? 29 : 0;
        /* Auto-detect Hexen II if model lump length is divisible by 80 and not 64 */
        if (!is_hexen2 && bsp_len >= 4u + 15u * 8u) {
            uint32_t mlen = RL32(bsp_data + 4u + idx_models * 8u + 4u);
            if (mlen > 0 && (mlen % 80u) == 0 && (mlen % 64u) != 0) {
                is_hexen2 = true;
            }
        }
        if (magic == 29u) {
            out_info->family = is_hexen2 ? RLIT_BSP_H2_BSP29 : RLIT_BSP_Q1_BSP29;
        } else if (magic == MakeLittleLong('B', 'S', 'P', '2')) {
            out_info->family = is_hexen2 ? RLIT_BSP_H2_BSP2 : RLIT_BSP_Q1_BSP2;
        } else {
            out_info->family = is_hexen2 ? RLIT_BSP_H2_BSP2RMQ : RLIT_BSP_Q1_BSP2RMQ;
        }
        model_disk_size = is_hexen2 ? 80u : 64u;
        model_firstface_ofs = is_hexen2 ? 72u : 56u;
    } else if (magic == 30u) {
        out_info->family = RLIT_BSP_HL_BSP30;
        out_info->ident = 30u;
        out_info->version = 30;
        model_disk_size = 64u;
        model_firstface_ofs = 56u;
    } else {
        rlit_set_err(err, err_sz, "unsupported BSP ident 0x%08x for RLIT", magic);
        return false;
    }

    (void)is_q2;

    if (bsp_len < lump_table_ofs + num_header_lumps * 8u) {
        rlit_set_err(err, err_sz, "truncated BSP lump header");
        return false;
    }

    uint32_t p_ofs = RL32(bsp_data + lump_table_ofs + idx_planes * 8u);
    uint32_t p_len = RL32(bsp_data + lump_table_ofs + idx_planes * 8u + 4u);
    uint32_t v_ofs = RL32(bsp_data + lump_table_ofs + idx_verts * 8u);
    uint32_t v_len = RL32(bsp_data + lump_table_ofs + idx_verts * 8u + 4u);
    uint32_t e_ofs = RL32(bsp_data + lump_table_ofs + idx_edges * 8u);
    uint32_t e_len = RL32(bsp_data + lump_table_ofs + idx_edges * 8u + 4u);
    uint32_t se_ofs = RL32(bsp_data + lump_table_ofs + idx_surfedges * 8u);
    uint32_t se_len = RL32(bsp_data + lump_table_ofs + idx_surfedges * 8u + 4u);
    uint32_t f_ofs = RL32(bsp_data + lump_table_ofs + idx_faces * 8u);
    uint32_t f_len = RL32(bsp_data + lump_table_ofs + idx_faces * 8u + 4u);
    uint32_t m_ofs = RL32(bsp_data + lump_table_ofs + idx_models * 8u);
    uint32_t m_len = RL32(bsp_data + lump_table_ofs + idx_models * 8u + 4u);

    size_t edge_disk_size = is_wide ? 8u : 4u;
    size_t face_disk_size = is_wide ? 28u : 20u;

    if (!rlit_range_ok(p_ofs, p_len, bsp_len) || (p_len % 20u) != 0 ||
        !rlit_range_ok(v_ofs, v_len, bsp_len) || (v_len % 12u) != 0 ||
        !rlit_range_ok(e_ofs, e_len, bsp_len) || (e_len % edge_disk_size) != 0 ||
        !rlit_range_ok(se_ofs, se_len, bsp_len) || (se_len % 4u) != 0 ||
        !rlit_range_ok(f_ofs, f_len, bsp_len) || (f_len % face_disk_size) != 0 ||
        !rlit_range_ok(m_ofs, m_len, bsp_len) || (m_len % model_disk_size) != 0) {
        rlit_set_err(err, err_sz, "BSP geometry lump out of bounds or misaligned");
        return false;
    }

    uint32_t plane_count    = p_len / 20u;
    uint32_t vertex_count   = v_len / 12u;
    uint32_t edge_count     = (uint32_t)(e_len / edge_disk_size);
    uint32_t surfedge_count = se_len / 4u;
    uint32_t face_count     = (uint32_t)(f_len / face_disk_size);
    uint32_t model_count    = (uint32_t)(m_len / model_disk_size);

    out_info->file_size    = (uint64_t)bsp_len;
    out_info->md4_checksum = Com_BlockChecksum(bsp_data, bsp_len);
    out_info->face_count   = face_count;
    out_info->vertex_count = vertex_count;
    out_info->model_count  = model_count;
    RLIT_Sha256(bsp_data, bsp_len, out_info->bsp_sha256);

    /* Canonical geometry hash: SLOP_GEOM_V1 */
    static const byte domain_tag[13] = {
        'S', 'L', 'O', 'P', '_', 'G', 'E', 'O', 'M', '_', 'V', '1', 0
    };
    rlit_sha256_ctx_t gh;
    rlit_sha256_init(&gh);
    rlit_sha256_update(&gh, domain_tag, sizeof(domain_tag));

    rlit_sha256_update_u32(&gh, (uint32_t)out_info->family);
    rlit_sha256_update_u32(&gh, face_count);
    rlit_sha256_update_u32(&gh, vertex_count);
    rlit_sha256_update_u32(&gh, model_count);

    /* Planes: normal[3] (f32), dist (f32), type (i32) — 20 bytes verbatim LE */
    rlit_sha256_update_u32(&gh, plane_count);
    if (p_len > 0) {
        rlit_sha256_update(&gh, bsp_data + p_ofs, p_len);
    }

    /* Vertices: f32[3] — 12 bytes verbatim LE */
    if (v_len > 0) {
        rlit_sha256_update(&gh, bsp_data + v_ofs, v_len);
    }

    /* Edges: u32[2] */
    rlit_sha256_update_u32(&gh, edge_count);
    if (is_wide) {
        if (e_len > 0) {
            rlit_sha256_update(&gh, bsp_data + e_ofs, e_len);
        }
    } else {
        const byte *ep = bsp_data + e_ofs;
        for (uint32_t i = 0; i < edge_count; i++, ep += 4) {
            rlit_sha256_update_u32(&gh, (uint32_t)RL16(ep));
            rlit_sha256_update_u32(&gh, (uint32_t)RL16(ep + 2));
        }
    }

    /* Surfedges: i32 — 4 bytes verbatim LE */
    rlit_sha256_update_u32(&gh, surfedge_count);
    if (se_len > 0) {
        rlit_sha256_update(&gh, bsp_data + se_ofs, se_len);
    }

    /* Faces: u32 planenum, i32 side, i32 firstedge, i32 numedges, i32 texinfo */
    const byte *fp = bsp_data + f_ofs;
    for (uint32_t i = 0; i < face_count; i++, fp += face_disk_size) {
        if (is_wide) {
            rlit_sha256_update(&gh, fp, 20u);
        } else {
            uint32_t planenum  = (uint32_t)RL16(fp + 0);
            int32_t  side      = (int32_t)(int16_t)RL16(fp + 2);
            int32_t  firstedge = (int32_t)RL32(fp + 4);
            int32_t  numedges  = (int32_t)(int16_t)RL16(fp + 8);
            int32_t  texinfo   = (int32_t)(int16_t)RL16(fp + 10);
            rlit_sha256_update_u32(&gh, planenum);
            rlit_sha256_update_i32(&gh, side);
            rlit_sha256_update_i32(&gh, firstedge);
            rlit_sha256_update_i32(&gh, numedges);
            rlit_sha256_update_i32(&gh, texinfo);
        }
    }

    /* Models: mins[3], maxs[3], origin[3] (36B), firstface (i32), numfaces (i32) */
    const byte *mp = bsp_data + m_ofs;
    for (uint32_t i = 0; i < model_count; i++, mp += model_disk_size) {
        rlit_sha256_update(&gh, mp, 36u);
        rlit_sha256_update(&gh, mp + model_firstface_ofs, 8u);
    }

    rlit_sha256_final(&gh, out_info->geom_sha256);
    return true;
}

/* =========================================================================
 * Known RLIT v1.0 lump registry
 * ========================================================================= */

static bool rlit_is_known_lump(const char *name)
{
    static const char *const known[] = {
        "LIGHTING",
        "RGBLIGHTING",
        "LIGHTING_E5BGR9",
        "INDIRECT_RGBLIGHTING",
        "INDIRECT_HDRLIGHTING",
        "LIGHTINGDIR",
        "LMOFFSET",
        "LMSHIFT",
        "LMSTYLE",
        "LMSTYLE16",
        "DECOUPLED_LM",
        "FACENORMALS",
        "LIGHTGRID_OCTREE",
        "LIGHTGRIDS",
        "LIGHTGRID_OCTREE_HDR",
        "LIGHTGRIDS_HDR",
        "ENTITY_LIGHTS",
        "LIGHTING_ENTITIES",
        "LIGHTSTYLES",
        "COLOR_PIPELINE",
        "ATMOSPHERE",
        "SURFACE_MATERIALS",
        "REFLECTION_PROBES",
        "METADATA",
        "LIGHTING_SETTINGS",
    };
    for (size_t i = 0; i < q_countof(known); i++) {
        if (strcmp(name, known[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* =========================================================================
 * Container parser with forward-compatibility & zlib decompression
 * ========================================================================= */

void RLIT_FreeParsed(rlit_parsed_file_t *file)
{
    if (!file) {
        return;
    }
    if (file->lumps) {
        for (uint32_t i = 0; i < file->num_lumps; i++) {
            Z_Free(file->lumps[i].data);
        }
        Z_Free(file->lumps);
    }
    memset(file, 0, sizeof(*file));
}

const rlit_lump_t *RLIT_FindLump(const rlit_parsed_file_t *file, const char *name)
{
    if (!file || !file->lumps || !name) {
        return NULL;
    }
    for (uint32_t i = 0; i < file->num_lumps; i++) {
        if (!file->lumps[i].skipped && strcmp(file->lumps[i].name, name) == 0) {
            return &file->lumps[i];
        }
    }
    return NULL;
}

static bool rlit_decompress_zlib(const byte *src, size_t src_len,
                                 size_t expected_len, byte **out_data,
                                 char *err, size_t err_sz)
{
#if USE_ZLIB
    byte *dst = expected_len > 0 ? Z_Malloc(expected_len) : NULL;
    z_stream zs;
    memset(&zs, 0, sizeof(zs));
    if (inflateInit(&zs) != Z_OK) {
        Z_Free(dst);
        rlit_set_err(err, err_sz, "zlib inflateInit failed");
        return false;
    }

    size_t in_pos = 0;
    size_t out_pos = 0;
    int zret = Z_OK;
    byte scratch[64];

    while (zret != Z_STREAM_END) {
        if (zs.avail_in == 0 && in_pos < src_len) {
            size_t chunk = min(src_len - in_pos, (size_t)0x40000000u);
            zs.next_in = (Bytef *)(src + in_pos);
            zs.avail_in = (uInt)chunk;
            in_pos += chunk;
        }
        if (out_pos < expected_len) {
            size_t chunk = min(expected_len - out_pos, (size_t)0x40000000u);
            zs.next_out = dst + out_pos;
            zs.avail_out = (uInt)chunk;
        } else {
            zs.next_out = scratch;
            zs.avail_out = sizeof(scratch);
        }

        size_t before_out = zs.avail_out;
        zret = inflate(&zs, Z_NO_FLUSH);
        size_t produced = before_out - zs.avail_out;
        if (out_pos < expected_len && zs.next_out != scratch + produced) {
            out_pos += produced;
        } else if (produced > 0) {
            inflateEnd(&zs);
            Z_Free(dst);
            rlit_set_err(err, err_sz, "zlib stream exceeded declared uncompressed length");
            return false;
        }

        if (zret == Z_STREAM_END) {
            break;
        }
        if (zret != Z_OK) {
            inflateEnd(&zs);
            Z_Free(dst);
            rlit_set_err(err, err_sz, "zlib inflate failed (code %d)", zret);
            return false;
        }
        if (zs.avail_in == 0 && in_pos >= src_len && produced == 0) {
            inflateEnd(&zs);
            Z_Free(dst);
            rlit_set_err(err, err_sz, "truncated zlib stream");
            return false;
        }
    }

    bool trailing = (zs.avail_in != 0 || in_pos != src_len);
    inflateEnd(&zs);

    if (out_pos != expected_len) {
        Z_Free(dst);
        rlit_set_err(err, err_sz, "zlib uncompressed length mismatch (got %zu, expected %zu)",
                     out_pos, expected_len);
        return false;
    }
    if (trailing) {
        Z_Free(dst);
        rlit_set_err(err, err_sz, "zlib stream has trailing unconsumed bytes");
        return false;
    }

    *out_data = dst;
    return true;
#else
    (void)src; (void)src_len; (void)expected_len; (void)out_data;
    rlit_set_err(err, err_sz, "RLIT lump uses zlib compression but fnTech2 was built without zlib");
    return false;
#endif
}

bool RLIT_ParseBytes(const byte *data, size_t len, rlit_parsed_file_t *out,
                     char *err, size_t err_sz)
{
    if (!data || !out) {
        rlit_set_err(err, err_sz, "null RLIT input");
        return false;
    }

    memset(out, 0, sizeof(*out));

    if (len < RLIT_HEADER_MIN_SIZE) {
        rlit_set_err(err, err_sz, "RLIT file too small (%zu < %u bytes)",
                     len, RLIT_HEADER_MIN_SIZE);
        return false;
    }

    if (RL32(data + 0) != RLIT_MAGIC_U32) {
        rlit_set_err(err, err_sz, "invalid RLIT magic");
        return false;
    }

    rlit_header_t *h = &out->header;
    h->version_major     = RL16(data + 4);
    h->version_minor     = RL16(data + 6);
    h->min_reader_major  = RL16(data + 8);
    h->min_reader_minor  = RL16(data + 10);
    h->header_size       = RL32(data + 12);
    h->lump_entry_size   = RL32(data + 16);
    h->num_lumps         = RL32(data + 20);
    h->lump_table_offset = rlit_rl64(data + 24);
    h->total_file_size   = rlit_rl64(data + 32);
    h->flags             = rlit_rl64(data + 40);
    h->required_features = rlit_rl64(data + 48);
    h->bsp_ident         = RL32(data + 56);
    h->bsp_version       = (int32_t)RL32(data + 60);
    h->bsp_family        = (rlit_bsp_family_t)RL32(data + 64);
    h->bsp_md4_checksum  = RL32(data + 68);
    h->bsp_file_size     = rlit_rl64(data + 72);
    h->face_count        = RL32(data + 80);
    h->vertex_count      = RL32(data + 84);
    h->model_count       = RL32(data + 88);
    h->header_crc32      = RL32(data + 92);
    memcpy(h->bsp_sha256,  data + 96,  32);
    memcpy(h->geom_sha256, data + 128, 32);
    memcpy(h->creator,     data + 160, RLIT_CREATOR_SIZE);
    h->creator[RLIT_CREATOR_SIZE] = '\0';

    if (h->version_major != RLIT_VERSION_MAJOR) {
        rlit_set_err(err, err_sz, "unsupported RLIT major version %u (expected %u)",
                     h->version_major, RLIT_VERSION_MAJOR);
        return false;
    }

    if (h->min_reader_major == 0 ||
        h->min_reader_major > h->version_major ||
        (h->min_reader_major == h->version_major && h->min_reader_minor > h->version_minor)) {
        rlit_set_err(err, err_sz, "invalid RLIT min_reader version %u.%u for file %u.%u",
                     h->min_reader_major, h->min_reader_minor,
                     h->version_major, h->version_minor);
        return false;
    }

    if (h->min_reader_major > RLIT_READER_MAJOR ||
        (h->min_reader_major == RLIT_READER_MAJOR && h->min_reader_minor > RLIT_READER_MINOR)) {
        rlit_set_err(err, err_sz, "RLIT requires reader >= %u.%u (this reader supports %u.%u)",
                     h->min_reader_major, h->min_reader_minor,
                     RLIT_READER_MAJOR, RLIT_READER_MINOR);
        return false;
    }

    if (h->header_size < RLIT_HEADER_MIN_SIZE || (h->header_size % 8u) != 0 ||
        h->header_size > len) {
        rlit_set_err(err, err_sz, "invalid RLIT header_size %u", h->header_size);
        return false;
    }

    if (h->lump_entry_size < RLIT_LUMP_ENTRY_MIN_SIZE || (h->lump_entry_size % 8u) != 0) {
        rlit_set_err(err, err_sz, "invalid RLIT lump_entry_size %u", h->lump_entry_size);
        return false;
    }

    if (h->total_file_size != (uint64_t)len) {
        rlit_set_err(err, err_sz, "RLIT total_file_size mismatch (header %" PRIu64 ", actual %zu)",
                     h->total_file_size, len);
        return false;
    }

    if (h->num_lumps > RLIT_MAX_LUMPS) {
        rlit_set_err(err, err_sz, "RLIT num_lumps %u exceeds limit %u",
                     h->num_lumps, RLIT_MAX_LUMPS);
        return false;
    }

    if (h->lump_table_offset < h->header_size || (h->lump_table_offset % 8u) != 0) {
        rlit_set_err(err, err_sz, "invalid RLIT lump_table_offset %" PRIu64,
                     h->lump_table_offset);
        return false;
    }

    uint64_t lump_table_bytes = (uint64_t)h->num_lumps * (uint64_t)h->lump_entry_size;
    if (!rlit_range_ok(h->lump_table_offset, lump_table_bytes, len)) {
        rlit_set_err(err, err_sz, "RLIT lump table extends past end of file");
        return false;
    }

    if ((h->required_features & ~RLIT_REQ_KNOWN_MASK) != 0) {
        rlit_set_err(err, err_sz, "RLIT requires unsupported feature bits 0x%" PRIx64,
                     h->required_features & ~RLIT_REQ_KNOWN_MASK);
        return false;
    }
#if !USE_ZLIB
    if (h->required_features & RLIT_REQ_ZLIB_COMPRESSION) {
        rlit_set_err(err, err_sz, "RLIT requires zlib compression (not compiled in)");
        return false;
    }
#endif

    if (h->bsp_family < RLIT_BSP_Q1_BSP29 || h->bsp_family > RLIT_BSP_Q2_QBISM38) {
        rlit_set_err(err, err_sz, "invalid RLIT bsp_family %u", (unsigned)h->bsp_family);
        return false;
    }

    /* Verify header CRC-32 over [0..header_size) with [92..96) zeroed */
    static const byte zeros4[4] = { 0, 0, 0, 0 };
    uint32_t crc = 0xFFFFFFFFu;
    crc = rlit_crc32_update(crc, data, 92u);
    crc = rlit_crc32_update(crc, zeros4, 4u);
    crc = rlit_crc32_update(crc, data + 96u, h->header_size - 96u);
    crc ^= 0xFFFFFFFFu;
    if (crc != h->header_crc32) {
        rlit_set_err(err, err_sz, "RLIT header CRC-32 mismatch (expected 0x%08x, got 0x%08x)",
                     h->header_crc32, crc);
        return false;
    }

    uint64_t min_payload_ofs = h->lump_table_offset + lump_table_bytes;
    min_payload_ofs = (min_payload_ofs + 7ull) & ~7ull;

    out->num_lumps = h->num_lumps;
    if (h->num_lumps > 0) {
        out->lumps = Z_Mallocz(sizeof(rlit_lump_t) * h->num_lumps);
    }

    for (uint32_t i = 0; i < h->num_lumps; i++) {
        const byte *ep = data + h->lump_table_offset + (uint64_t)i * h->lump_entry_size;
        rlit_lump_t *l = &out->lumps[i];

        /* Name must be NUL-terminated and non-empty */
        bool has_nul = false;
        for (size_t k = 0; k < RLIT_LUMP_NAME_SIZE; k++) {
            if (ep[k] == 0) {
                has_nul = true;
                break;
            }
        }
        if (!has_nul || ep[0] == 0) {
            rlit_set_err(err, err_sz, "RLIT lump %u has invalid or unterminated name", i);
            goto fail;
        }
        memcpy(l->name, ep, RLIT_LUMP_NAME_SIZE);

        /* Reject duplicate lump names */
        for (uint32_t prev = 0; prev < i; prev++) {
            if (strcmp(out->lumps[prev].name, l->name) == 0) {
                rlit_set_err(err, err_sz, "duplicate RLIT lump '%s'", l->name);
                goto fail;
            }
        }

        l->offset              = rlit_rl64(ep + 32);
        l->stored_length       = rlit_rl64(ep + 40);
        l->uncompressed_length = rlit_rl64(ep + 48);
        l->flags               = RL32(ep + 56);
        l->payload_crc32       = RL32(ep + 60);
        l->lump_version        = RL16(ep + 64);
        l->min_lump_version    = RL16(ep + 66);

        if (l->min_lump_version < 1u || l->min_lump_version > l->lump_version) {
            rlit_set_err(err, err_sz, "RLIT lump '%s' has invalid version %u (min %u)",
                         l->name, l->lump_version, l->min_lump_version);
            goto fail;
        }

        if (l->stored_length > 0) {
            if (l->offset < min_payload_ofs || (l->offset % 8u) != 0 ||
                !rlit_range_ok(l->offset, l->stored_length, len)) {
                rlit_set_err(err, err_sz, "RLIT lump '%s' payload out of bounds or unaligned",
                             l->name);
                goto fail;
            }
        } else if (l->offset != 0 && ((l->offset % 8u) != 0 || l->offset > len)) {
            rlit_set_err(err, err_sz, "RLIT empty lump '%s' has invalid offset", l->name);
            goto fail;
        }

        /* Pairwise payload overlap check */
        if (l->stored_length > 0) {
            uint64_t a0 = l->offset;
            uint64_t a1 = l->offset + l->stored_length;
            for (uint32_t prev = 0; prev < i; prev++) {
                const rlit_lump_t *pl = &out->lumps[prev];
                if (pl->stored_length == 0) {
                    continue;
                }
                uint64_t b0 = pl->offset;
                uint64_t b1 = pl->offset + pl->stored_length;
                if (a0 < b1 && b0 < a1) {
                    rlit_set_err(err, err_sz, "RLIT lumps '%s' and '%s' overlap",
                                 pl->name, l->name);
                    goto fail;
                }
            }
        }

        uint32_t critical = l->flags & RLIT_LUMP_CRITICAL_MASK;
        if ((critical & ~RLIT_LUMP_CRITICAL_KNOWN_MASK) != 0) {
            rlit_set_err(err, err_sz, "RLIT lump '%s' has unknown critical flags 0x%x",
                         l->name, critical);
            goto fail;
        }

        bool required = (critical & RLIT_LUMP_FLAG_REQUIRED) != 0;
        bool known    = rlit_is_known_lump(l->name);

        if (!known) {
            if (required) {
                rlit_set_err(err, err_sz, "RLIT contains unknown required lump '%s'", l->name);
                goto fail;
            }
            /* Forward compatibility: ignore unknown optional lump regardless of codec/version */
            l->skipped = true;
            continue;
        }

        if (l->min_lump_version > 1u) {
            rlit_set_err(err, err_sz, "RLIT lump '%s' requires unsupported lump version %u",
                         l->name, l->min_lump_version);
            goto fail;
        }

        if (l->uncompressed_length > RLIT_MAX_UNCOMPRESSED_LUMP) {
            rlit_set_err(err, err_sz, "RLIT lump '%s' exceeds max uncompressed size", l->name);
            goto fail;
        }

        uint32_t codec = l->flags & RLIT_LUMP_CODEC_MASK;
        if (codec == RLIT_CODEC_NONE) {
            if (l->stored_length != l->uncompressed_length) {
                rlit_set_err(err, err_sz, "RLIT uncompressed lump '%s' stored != uncompressed length",
                             l->name);
                goto fail;
            }
            l->data_len = (size_t)l->uncompressed_length;
            if (l->data_len > 0) {
                l->data = Z_Malloc(l->data_len);
                memcpy(l->data, data + l->offset, l->data_len);
            }
        } else if (codec == RLIT_CODEC_ZLIB) {
            if (!(h->required_features & RLIT_REQ_ZLIB_COMPRESSION)) {
                rlit_set_err(err, err_sz,
                             "RLIT lump '%s' uses zlib without required_features zlib bit",
                             l->name);
                goto fail;
            }
            l->data_len = (size_t)l->uncompressed_length;
            if (!rlit_decompress_zlib(data + l->offset, (size_t)l->stored_length,
                                      l->data_len, &l->data, err, err_sz)) {
                goto fail;
            }
        } else {
            rlit_set_err(err, err_sz, "RLIT lump '%s' uses unknown codec %u", l->name, codec);
            goto fail;
        }

        uint32_t actual_crc = RLIT_Crc32(l->data ? l->data : (const byte *)"", l->data_len);
        if (actual_crc != l->payload_crc32) {
            rlit_set_err(err, err_sz, "RLIT lump '%s' CRC-32 mismatch (expected 0x%08x, got 0x%08x)",
                         l->name, l->payload_crc32, actual_crc);
            goto fail;
        }
    }

    return true;

fail:
    RLIT_FreeParsed(out);
    return false;
}

/* =========================================================================
 * Lightweight JSMN JSON helpers (zero external deps, fully bounds-checked)
 * ========================================================================= */

typedef struct {
    const char *src;
    size_t      len;
    jsmntok_t  *tokens;
    int         count;
} rlit_json_doc_t;

static bool rlit_json_parse(const byte *data, size_t len, rlit_json_doc_t *doc,
                            char *err, size_t err_sz)
{
    memset(doc, 0, sizeof(*doc));
    if (!data || len == 0) {
        rlit_set_err(err, err_sz, "empty JSON payload");
        return false;
    }

    jsmn_parser p;
    jsmn_init(&p);
    int n = jsmn_parse(&p, (const char *)data, len, NULL, 0);
    if (n <= 0) {
        rlit_set_err(err, err_sz, "invalid JSON syntax (code %d)", n);
        return false;
    }
    if (n > 262144) {
        rlit_set_err(err, err_sz, "JSON token count %d exceeds safety limit", n);
        return false;
    }

    doc->tokens = Z_Malloc((size_t)n * sizeof(jsmntok_t));
    jsmn_init(&p);
    int n2 = jsmn_parse(&p, (const char *)data, len, doc->tokens, (unsigned)n);
    if (n2 != n || doc->tokens[0].type != JSMN_OBJECT) {
        Z_Free(doc->tokens);
        doc->tokens = NULL;
        rlit_set_err(err, err_sz, "JSON root must be an object");
        return false;
    }

    doc->src = (const char *)data;
    doc->len = len;
    doc->count = n2;
    return true;
}

static void rlit_json_free(rlit_json_doc_t *doc)
{
    if (doc && doc->tokens) {
        Z_Free(doc->tokens);
        doc->tokens = NULL;
        doc->count = 0;
    }
}

static int rlit_json_skip_r(const rlit_json_doc_t *doc, int idx, int depth)
{
    if (idx < 0 || idx >= doc->count || depth >= 64) {
        return doc->count;
    }
    const jsmntok_t *t = &doc->tokens[idx];
    int next = idx + 1;
    if (t->type == JSMN_OBJECT) {
        for (int i = 0; i < t->size && next < doc->count; i++) {
            next = rlit_json_skip_r(doc, next, depth + 1); /* key */
            next = rlit_json_skip_r(doc, next, depth + 1); /* value */
        }
    } else if (t->type == JSMN_ARRAY) {
        for (int i = 0; i < t->size && next < doc->count; i++) {
            next = rlit_json_skip_r(doc, next, depth + 1);
        }
    }
    return next;
}

static int rlit_json_skip(const rlit_json_doc_t *doc, int idx)
{
    return rlit_json_skip_r(doc, idx, 0);
}

static bool rlit_json_tok_eq(const rlit_json_doc_t *doc, int idx, const char *s)
{
    if (idx < 0 || idx >= doc->count) {
        return false;
    }
    const jsmntok_t *t = &doc->tokens[idx];
    if (t->type != JSMN_STRING && t->type != JSMN_PRIMITIVE) {
        return false;
    }
    size_t slen = strlen(s);
    return (size_t)(t->end - t->start) == slen &&
           memcmp(doc->src + t->start, s, slen) == 0;
}

static int rlit_json_find_key(const rlit_json_doc_t *doc, int obj_idx, const char *key)
{
    if (obj_idx < 0 || obj_idx >= doc->count || doc->tokens[obj_idx].type != JSMN_OBJECT) {
        return -1;
    }
    int pairs = doc->tokens[obj_idx].size;
    int cur = obj_idx + 1;
    for (int i = 0; i < pairs && cur < doc->count; i++) {
        int val = cur + 1;
        if (val >= doc->count) {
            break;
        }
        if (rlit_json_tok_eq(doc, cur, key)) {
            return val;
        }
        cur = rlit_json_skip(doc, val);
    }
    return -1;
}

static bool rlit_json_get_string(const rlit_json_doc_t *doc, int idx, char *out, size_t out_sz)
{
    if (!out || out_sz == 0) {
        return false;
    }
    out[0] = '\0';
    if (idx < 0 || idx >= doc->count || doc->tokens[idx].type != JSMN_STRING) {
        return false;
    }
    const char *p = doc->src + doc->tokens[idx].start;
    const char *end = doc->src + doc->tokens[idx].end;
    size_t pos = 0;
    while (p < end && pos + 1 < out_sz) {
        if (*p == '\\' && p + 1 < end) {
            p++;
            switch (*p) {
            case '"':  out[pos++] = '"';  break;
            case '\\': out[pos++] = '\\'; break;
            case '/':  out[pos++] = '/';  break;
            case 'n':  out[pos++] = '\n'; break;
            case 'r':  out[pos++] = '\r'; break;
            case 't':  out[pos++] = '\t'; break;
            default:   out[pos++] = *p;   break;
            }
            p++;
        } else {
            out[pos++] = *p++;
        }
    }
    out[pos] = '\0';
    return true;
}

static bool rlit_json_get_double(const rlit_json_doc_t *doc, int idx, double *out_val)
{
    if (idx < 0 || idx >= doc->count || doc->tokens[idx].type != JSMN_PRIMITIVE) {
        return false;
    }
    const jsmntok_t *t = &doc->tokens[idx];
    size_t n = (size_t)(t->end - t->start);
    if (n == 0 || n >= 64) {
        return false;
    }
    char buf[64];
    memcpy(buf, doc->src + t->start, n);
    buf[n] = '\0';
    if (buf[0] != '-' && buf[0] != '+' && !(buf[0] >= '0' && buf[0] <= '9')) {
        return false;
    }
    char *ep = NULL;
    double v = strtod(buf, &ep);
    if (!ep || ep != buf + n || !isfinite(v)) {
        return false;
    }
    *out_val = v;
    return true;
}

static bool rlit_json_get_float(const rlit_json_doc_t *doc, int idx, float *out_val)
{
    double d = 0.0;
    if (!rlit_json_get_double(doc, idx, &d)) {
        return false;
    }
    *out_val = (float)d;
    return true;
}

static bool rlit_json_get_int(const rlit_json_doc_t *doc, int idx, int *out_val)
{
    double d = 0.0;
    if (!rlit_json_get_double(doc, idx, &d)) {
        return false;
    }
    if (d < -2147483648.0 || d > 2147483647.0) {
        return false;
    }
    *out_val = (int)d;
    return true;
}

static bool rlit_json_get_bool(const rlit_json_doc_t *doc, int idx, bool *out_val)
{
    if (idx < 0 || idx >= doc->count || doc->tokens[idx].type != JSMN_PRIMITIVE) {
        return false;
    }
    if (rlit_json_tok_eq(doc, idx, "true")) {
        *out_val = true;
        return true;
    }
    if (rlit_json_tok_eq(doc, idx, "false")) {
        *out_val = false;
        return true;
    }
    return false;
}

static bool rlit_json_get_vec3(const rlit_json_doc_t *doc, int idx, vec3_t out_v)
{
    if (idx < 0 || idx >= doc->count || doc->tokens[idx].type != JSMN_ARRAY ||
        doc->tokens[idx].size < 3) {
        return false;
    }
    int cur = idx + 1;
    for (int i = 0; i < 3; i++) {
        if (!rlit_json_get_float(doc, cur, &out_v[i])) {
            return false;
        }
        cur = rlit_json_skip(doc, cur);
    }
    return true;
}

static bool rlit_json_check_schema(const rlit_json_doc_t *doc, const char *expected_schema,
                                   int expected_ver, char *err, size_t err_sz)
{
    char schema[96];
    int ver = 0;
    int s_tok = rlit_json_find_key(doc, 0, "schema");
    int v_tok = rlit_json_find_key(doc, 0, "schema_version");
    if (!rlit_json_get_string(doc, s_tok, schema, sizeof(schema)) ||
        strcmp(schema, expected_schema) != 0 ||
        !rlit_json_get_int(doc, v_tok, &ver) ||
        ver != expected_ver) {
        rlit_set_err(err, err_sz, "JSON lump has invalid schema/schema_version (expected %s v%d)",
                     expected_schema, expected_ver);
        return false;
    }
    return true;
}

/* =========================================================================
 * Unified 4-format Lightgrid parser & validator
 * ========================================================================= */

static void rlit_free_lightgrid(rlit_lightgrid_t *lg)
{
    if (!lg) {
        return;
    }
    if (lg->subgrids) {
        for (uint32_t i = 0; i < lg->num_subgrids; i++) {
            Z_Free(lg->subgrids[i].node_points);
            Z_Free(lg->subgrids[i].node_children);
            Z_Free(lg->subgrids[i].leafs);
            Z_Free(lg->subgrids[i].cells);
            Z_Free(lg->subgrids[i].samples);
        }
        Z_Free(lg->subgrids);
    }
    memset(lg, 0, sizeof(*lg));
}

typedef struct {
    const byte *data;
    size_t      len;
    size_t      pos;
} rlit_reader_t;

static bool rlit_rd_bytes(rlit_reader_t *r, void *dst, size_t n)
{
    if (n > r->len - r->pos) {
        return false;
    }
    if (dst && n > 0) {
        memcpy(dst, r->data + r->pos, n);
    }
    r->pos += n;
    return true;
}

static bool rlit_rd_u8(rlit_reader_t *r, uint8_t *out)
{
    if (r->pos >= r->len) return false;
    *out = r->data[r->pos++];
    return true;
}

static bool rlit_rd_u32(rlit_reader_t *r, uint32_t *out)
{
    if (r->len - r->pos < 4u) return false;
    *out = RL32(r->data + r->pos);
    r->pos += 4u;
    return true;
}

static bool rlit_rd_f32(rlit_reader_t *r, float *out)
{
    uint32_t bits = 0;
    if (!rlit_rd_u32(r, &bits)) return false;
    *out = LongToFloat(bits);
    return true;
}

static bool rlit_parse_lg_subgrid(rlit_reader_t *r, bool is_hdr, bool is_directional,
                                  rlit_lg_subgrid_t *out_sg, bool populate)
{
    /* Header: vec3 step (12B), int32 size[3] (12B), vec3 mins (12B),
     * uint8 numstyles (1B), uint32 rootnode (4B) = 41 bytes */
    vec3_t step, mins;
    uint32_t size[3];
    uint8_t numstyles = 0;
    uint32_t rootnode = 0;

    if (!rlit_rd_f32(r, &step[0]) || !rlit_rd_f32(r, &step[1]) || !rlit_rd_f32(r, &step[2]) ||
        !rlit_rd_u32(r, &size[0]) || !rlit_rd_u32(r, &size[1]) || !rlit_rd_u32(r, &size[2]) ||
        !rlit_rd_f32(r, &mins[0]) || !rlit_rd_f32(r, &mins[1]) || !rlit_rd_f32(r, &mins[2]) ||
        !rlit_rd_u8(r, &numstyles) || !rlit_rd_u32(r, &rootnode)) {
        return false;
    }

    for (int a = 0; a < 3; a++) {
        if (!isfinite(step[a]) || step[a] <= 0.0f || !isfinite(mins[a]) ||
            (int32_t)size[a] <= 0 || size[a] > (1u << 20)) {
            return false;
        }
    }

    uint32_t numnodes = 0;
    if (!rlit_rd_u32(r, &numnodes) || numnodes > (1u << 22)) {
        return false;
    }
    if ((uint64_t)numnodes * 44ull > (uint64_t)(r->len - r->pos)) {
        return false;
    }

    size_t nodes_pos = r->pos;
    r->pos += (size_t)numnodes * 44u;

    uint32_t numleafs = 0;
    if (!rlit_rd_u32(r, &numleafs) || numleafs > (1u << 22)) {
        return false;
    }

    /* Pass 1 over leafs: validate & count cells + samples */
    size_t leafs_pos = r->pos;
    uint64_t total_cells = 0;
    uint64_t total_samples = 0;
    size_t color_bytes_per_style = (is_directional ? 6u : 1u) * (is_hdr ? 4u : 3u);

    for (uint32_t li = 0; li < numleafs; li++) {
        uint32_t lmins[3], lsize[3];
        if (!rlit_rd_u32(r, &lmins[0]) || !rlit_rd_u32(r, &lmins[1]) || !rlit_rd_u32(r, &lmins[2]) ||
            !rlit_rd_u32(r, &lsize[0]) || !rlit_rd_u32(r, &lsize[1]) || !rlit_rd_u32(r, &lsize[2])) {
            return false;
        }
        uint64_t cells = 1;
        for (int a = 0; a < 3; a++) {
            if ((int32_t)lsize[a] <= 0 || (uint64_t)lsize[a] > (1ull << 24) / cells) {
                return false;
            }
            cells *= (uint64_t)lsize[a];
        }
        if (total_cells + cells > (1ull << 26)) {
            return false;
        }
        total_cells += cells;

        for (uint64_t c = 0; c < cells; c++) {
            uint8_t sc = 0;
            if (!rlit_rd_u8(r, &sc)) {
                return false;
            }
            if (sc == 0xFFu) {
                continue;
            }
            if (sc > 4u) {
                return false;
            }
            size_t skip = (size_t)sc * (1u + color_bytes_per_style);
            if (!rlit_rd_bytes(r, NULL, skip)) {
                return false;
            }
            total_samples += sc;
        }
    }

    if (!populate || !out_sg) {
        return true;
    }

    /* Validate node child links before allocating */
    for (uint32_t ni = 0; ni < numnodes; ni++) {
        const byte *np = r->data + nodes_pos + (size_t)ni * 44u;
        for (int ch = 0; ch < 8; ch++) {
            uint32_t cidx = RL32(np + 12u + (size_t)ch * 4u);
            if (cidx == 0xFFFFFFFFu) {
                continue;
            }
            if (cidx & (1u << 31)) {
                uint32_t lidx = cidx & ~(1u << 31);
                if (lidx >= numleafs) return false;
            } else {
                if (cidx >= numnodes) return false;
            }
        }
    }
    if (rootnode != 0xFFFFFFFFu) {
        if (rootnode & (1u << 31)) {
            if ((rootnode & ~(1u << 31)) >= numleafs) return false;
        } else if (rootnode >= numnodes) {
            return false;
        }
    }

    memset(out_sg, 0, sizeof(*out_sg));
    VectorCopy(step, out_sg->step);
    out_sg->inv_step[0] = 1.0f / step[0];
    out_sg->inv_step[1] = 1.0f / step[1];
    out_sg->inv_step[2] = 1.0f / step[2];
    VectorCopy(mins, out_sg->mins);
    out_sg->size[0] = size[0];
    out_sg->size[1] = size[1];
    out_sg->size[2] = size[2];
    out_sg->rootnode = rootnode;
    out_sg->numnodes = numnodes;
    out_sg->numleafs = numleafs;
    out_sg->numcells = (uint32_t)total_cells;
    out_sg->numsamples = (uint32_t)total_samples;
    out_sg->max_styles = numstyles ? numstyles : 4u;

    if ((uint64_t)numnodes * 8ull * sizeof(uint32_t) > SIZE_MAX ||
        (uint64_t)numleafs * sizeof(rlit_lg_leaf_t) > SIZE_MAX ||
        total_cells * sizeof(rlit_lg_cell_t) > SIZE_MAX ||
        total_samples > (UINT64_MAX / sizeof(rlit_lg_sample_t)) ||
        total_samples * sizeof(rlit_lg_sample_t) > (256ull * 1024ull * 1024ull) ||
        total_samples * sizeof(rlit_lg_sample_t) > SIZE_MAX) {
        return false;
    }

    if (numnodes > 0) {
        out_sg->node_points   = Z_Malloc((size_t)numnodes * 3u * sizeof(uint32_t));
        out_sg->node_children = Z_Malloc((size_t)numnodes * 8u * sizeof(uint32_t));
        for (uint32_t ni = 0; ni < numnodes; ni++) {
            const byte *np = r->data + nodes_pos + (size_t)ni * 44u;
            for (int a = 0; a < 3; a++) {
                out_sg->node_points[ni * 3u + a] = RL32(np + (size_t)a * 4u);
            }
            for (int ch = 0; ch < 8; ch++) {
                out_sg->node_children[ni * 8u + ch] = RL32(np + 12u + (size_t)ch * 4u);
            }
        }
    }

    if (numleafs > 0) {
        out_sg->leafs = Z_Mallocz((size_t)numleafs * sizeof(rlit_lg_leaf_t));
    }
    if (total_cells > 0) {
        out_sg->cells = Z_Mallocz((size_t)total_cells * sizeof(rlit_lg_cell_t));
    }
    if (total_samples > 0) {
        out_sg->samples = Z_Mallocz((size_t)total_samples * sizeof(rlit_lg_sample_t));
    }

    /* Pass 2: populate leafs, cells, and decoded samples */
    size_t saved_end = r->pos;
    r->pos = leafs_pos;
    uint32_t cell_cur = 0;
    uint32_t samp_cur = 0;

    for (uint32_t li = 0; li < numleafs; li++) {
        rlit_lg_leaf_t *leaf = &out_sg->leafs[li];
        rlit_rd_u32(r, &leaf->mins[0]);
        rlit_rd_u32(r, &leaf->mins[1]);
        rlit_rd_u32(r, &leaf->mins[2]);
        rlit_rd_u32(r, &leaf->size[0]);
        rlit_rd_u32(r, &leaf->size[1]);
        rlit_rd_u32(r, &leaf->size[2]);
        uint32_t cells = leaf->size[0] * leaf->size[1] * leaf->size[2];
        leaf->first_cell = cell_cur;
        leaf->num_cells  = cells;

        for (uint32_t c = 0; c < cells; c++) {
            uint8_t sc = 0;
            rlit_rd_u8(r, &sc);
            rlit_lg_cell_t *cell = &out_sg->cells[cell_cur++];
            cell->stylecount = sc;
            cell->first_sample = samp_cur;
            if (sc == 0xFFu) {
                continue;
            }
            for (uint8_t s = 0; s < sc; s++) {
                rlit_lg_sample_t *dst = &out_sg->samples[samp_cur++];
                rlit_rd_u8(r, &dst->style);
                if (is_directional) {
                    vec3_t avg = { 0.0f, 0.0f, 0.0f };
                    for (int side = 0; side < 6; side++) {
                        if (is_hdr) {
                            uint32_t pk = 0;
                            rlit_rd_u32(r, &pk);
                            float tmp[3];
                            RLIT_UnpackRGB9E5(pk, tmp);
                            dst->cube[side][0] = tmp[0] * RLIT_HDR_ONE;
                            dst->cube[side][1] = tmp[1] * RLIT_HDR_ONE;
                            dst->cube[side][2] = tmp[2] * RLIT_HDR_ONE;
                        } else {
                            byte b[3];
                            rlit_rd_bytes(r, b, 3);
                            dst->cube[side][0] = (float)b[0];
                            dst->cube[side][1] = (float)b[1];
                            dst->cube[side][2] = (float)b[2];
                        }
                        avg[0] += dst->cube[side][0];
                        avg[1] += dst->cube[side][1];
                        avg[2] += dst->cube[side][2];
                    }
                    dst->rgb[0] = avg[0] * (1.0f / 6.0f);
                    dst->rgb[1] = avg[1] * (1.0f / 6.0f);
                    dst->rgb[2] = avg[2] * (1.0f / 6.0f);
                } else {
                    if (is_hdr) {
                        uint32_t pk = 0;
                        rlit_rd_u32(r, &pk);
                        float tmp[3];
                        RLIT_UnpackRGB9E5(pk, tmp);
                        dst->rgb[0] = tmp[0] * RLIT_HDR_ONE;
                        dst->rgb[1] = tmp[1] * RLIT_HDR_ONE;
                        dst->rgb[2] = tmp[2] * RLIT_HDR_ONE;
                    } else {
                        byte b[3];
                        rlit_rd_bytes(r, b, 3);
                        dst->rgb[0] = (float)b[0];
                        dst->rgb[1] = (float)b[1];
                        dst->rgb[2] = (float)b[2];
                    }
                    for (int side = 0; side < 6; side++) {
                        VectorCopy(dst->rgb, dst->cube[side]);
                    }
                }
            }
        }
    }

    r->pos = saved_end;
    return true;
}

static bool rlit_parse_lightgrid_lump(const byte *data, size_t len,
                                      rlit_lg_type_t type, rlit_lightgrid_t *out_lg,
                                      bool populate)
{
    if (!data || len < 4u) {
        return false;
    }

    bool is_hdr = (type == RLIT_LG_OCTREE_HDR || type == RLIT_LG_CUBE_HDR);
    bool is_dir = (type == RLIT_LG_CUBE_LDR   || type == RLIT_LG_CUBE_HDR);
    rlit_reader_t rd = { data, len, 0 };

    uint32_t count = 1u;
    if (is_dir) {
        if (!rlit_rd_u32(&rd, &count) || count == 0 || count > 256u) {
            return false;
        }
    }

    if (populate && out_lg) {
        rlit_free_lightgrid(out_lg);
        out_lg->type = type;
        out_lg->is_hdr = is_hdr;
        out_lg->is_directional = is_dir;
        out_lg->num_subgrids = count;
        out_lg->subgrids = Z_Mallocz((size_t)count * sizeof(rlit_lg_subgrid_t));
    }

    for (uint32_t i = 0; i < count; i++) {
        rlit_lg_subgrid_t *sg = (populate && out_lg) ? &out_lg->subgrids[i] : NULL;
        if (!rlit_parse_lg_subgrid(&rd, is_hdr, is_dir, sg, populate)) {
            if (populate && out_lg) {
                rlit_free_lightgrid(out_lg);
            }
            return false;
        }
    }

    if (rd.pos != rd.len) {
        if (populate && out_lg) {
            rlit_free_lightgrid(out_lg);
        }
        return false;
    }

    return true;
}

/* =========================================================================
 * Verification against target BSP
 * ========================================================================= */

static bool rlit_verify_json_lump(const rlit_lump_t *lump, const char *schema,
                                  char *err, size_t err_sz)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, err, err_sz)) {
        return false;
    }
    bool ok = rlit_json_check_schema(&doc, schema, 1, err, err_sz);
    if (ok && strcmp(schema, "slopstudio.relight.color-pipeline") == 0) {
        char cs[32];
        double ob = 0.0;
        int cs_tok = rlit_json_find_key(&doc, 0, "colorspace");
        int ob_tok = rlit_json_find_key(&doc, 0, "overbright_scale");
        if (!rlit_json_get_string(&doc, cs_tok, cs, sizeof(cs)) ||
            (strcmp(cs, "linear") != 0 && strcmp(cs, "srgb") != 0)) {
            rlit_set_err(err, err_sz, "COLOR_PIPELINE colorspace must be 'linear' or 'srgb'");
            ok = false;
        } else if (!rlit_json_get_double(&doc, ob_tok, &ob) || ob <= 0.0) {
            rlit_set_err(err, err_sz, "COLOR_PIPELINE overbright_scale must be > 0");
            ok = false;
        }
    }
    rlit_json_free(&doc);
    return ok;
}

bool RLIT_VerifyAgainstBsp(const rlit_parsed_file_t *file,
                           const rlit_bsp_info_t *bsp_info,
                           rlit_verify_mode_t mode,
                           char *err, size_t err_sz)
{
    if (!file || !bsp_info) {
        rlit_set_err(err, err_sz, "null verification input");
        return false;
    }

    const rlit_header_t *h = &file->header;

    if (h->bsp_family != bsp_info->family) {
        rlit_set_err(err, err_sz, "RLIT BSP family mismatch (%s vs %s)",
                     RLIT_BspFamilyName(h->bsp_family),
                     RLIT_BspFamilyName(bsp_info->family));
        return false;
    }

    if (h->face_count != bsp_info->face_count ||
        h->vertex_count != bsp_info->vertex_count ||
        h->model_count != bsp_info->model_count) {
        rlit_set_err(err, err_sz,
                     "RLIT BSP counts mismatch (faces %u/%u, verts %u/%u, models %u/%u)",
                     h->face_count, bsp_info->face_count,
                     h->vertex_count, bsp_info->vertex_count,
                     h->model_count, bsp_info->model_count);
        return false;
    }

    if (memcmp(h->geom_sha256, bsp_info->geom_sha256, 32) != 0) {
        rlit_set_err(err, err_sz, "RLIT canonical geometry SHA-256 mismatch");
        return false;
    }

    if (mode == RLIT_VERIFY_STRICT) {
        if (h->bsp_ident != bsp_info->ident || h->bsp_version != bsp_info->version) {
            rlit_set_err(err, err_sz, "RLIT BSP ident/version mismatch");
            return false;
        }
        if (h->bsp_file_size != bsp_info->file_size) {
            rlit_set_err(err, err_sz, "RLIT BSP file size mismatch (%" PRIu64 " vs %" PRIu64 ")",
                         h->bsp_file_size, bsp_info->file_size);
            return false;
        }
        if (h->bsp_md4_checksum != bsp_info->md4_checksum) {
            rlit_set_err(err, err_sz, "RLIT BSP MD4 checksum mismatch (0x%08x vs 0x%08x)",
                         h->bsp_md4_checksum, bsp_info->md4_checksum);
            return false;
        }
        if (memcmp(h->bsp_sha256, bsp_info->bsp_sha256, 32) != 0) {
            rlit_set_err(err, err_sz, "RLIT BSP SHA-256 mismatch (use r_relight_verify geom to match geometry only)");
            return false;
        }
    }

    /* Validate every present known lump */
    const rlit_lump_t *l_rgb  = RLIT_FindLump(file, "RGBLIGHTING");
    const rlit_lump_t *l_hdr  = RLIT_FindLump(file, "LIGHTING_E5BGR9");
    const rlit_lump_t *l_irgb = RLIT_FindLump(file, "INDIRECT_RGBLIGHTING");
    const rlit_lump_t *l_ihdr = RLIT_FindLump(file, "INDIRECT_HDRLIGHTING");
    const rlit_lump_t *l_dir  = RLIT_FindLump(file, "LIGHTINGDIR");
    const rlit_lump_t *l_ofs  = RLIT_FindLump(file, "LMOFFSET");
    const rlit_lump_t *l_shf  = RLIT_FindLump(file, "LMSHIFT");
    const rlit_lump_t *l_st8  = RLIT_FindLump(file, "LMSTYLE");
    const rlit_lump_t *l_st16 = RLIT_FindLump(file, "LMSTYLE16");
    const rlit_lump_t *l_dec  = RLIT_FindLump(file, "DECOUPLED_LM");
    const rlit_lump_t *l_nrm  = RLIT_FindLump(file, "FACENORMALS");
    const rlit_lump_t *l_lgo  = RLIT_FindLump(file, "LIGHTGRID_OCTREE");
    const rlit_lump_t *l_lgs  = RLIT_FindLump(file, "LIGHTGRIDS");
    const rlit_lump_t *l_lgoh = RLIT_FindLump(file, "LIGHTGRID_OCTREE_HDR");
    const rlit_lump_t *l_lgsh = RLIT_FindLump(file, "LIGHTGRIDS_HDR");

    if (l_rgb && (l_rgb->data_len % 3u) != 0) {
        rlit_set_err(err, err_sz, "RGBLIGHTING length is not divisible by 3");
        return false;
    }
    if (l_hdr && (l_hdr->data_len % 4u) != 0) {
        rlit_set_err(err, err_sz, "LIGHTING_E5BGR9 length is not divisible by 4");
        return false;
    }
    if (l_irgb && ((l_irgb->data_len % 3u) != 0 || (l_rgb && l_irgb->data_len != l_rgb->data_len))) {
        rlit_set_err(err, err_sz, "INDIRECT_RGBLIGHTING length mismatch");
        return false;
    }
    if (l_ihdr && ((l_ihdr->data_len % 4u) != 0 || (l_hdr && l_ihdr->data_len != l_hdr->data_len))) {
        rlit_set_err(err, err_sz, "INDIRECT_HDRLIGHTING length mismatch");
        return false;
    }
    if (l_dir && (l_dir->data_len % 3u) != 0) {
        rlit_set_err(err, err_sz, "LIGHTINGDIR length is not divisible by 3");
        return false;
    }
    if (l_ofs && l_ofs->data_len != (size_t)bsp_info->face_count * 4u) {
        rlit_set_err(err, err_sz, "LMOFFSET size mismatch");
        return false;
    }
    if (l_shf) {
        if (l_shf->data_len != (size_t)bsp_info->face_count) {
            rlit_set_err(err, err_sz, "LMSHIFT size mismatch");
            return false;
        }
        for (size_t i = 0; i < l_shf->data_len; i++) {
            if (l_shf->data[i] > 7u) {
                rlit_set_err(err, err_sz, "LMSHIFT entry %zu out of range (%u)", i, l_shf->data[i]);
                return false;
            }
        }
    }
    if (l_st8) {
        if (bsp_info->face_count == 0) {
            if (l_st8->data_len != 0) {
                rlit_set_err(err, err_sz, "LMSTYLE non-empty for zero-face map");
                return false;
            }
        } else if (l_st8->data_len == 0 || (l_st8->data_len % bsp_info->face_count) != 0) {
            rlit_set_err(err, err_sz, "LMSTYLE length not divisible by face_count");
            return false;
        }
    }
    if (l_st16) {
        if (bsp_info->face_count == 0) {
            if (l_st16->data_len != 0) {
                rlit_set_err(err, err_sz, "LMSTYLE16 non-empty for zero-face map");
                return false;
            }
        } else if (l_st16->data_len == 0 || (l_st16->data_len % ((size_t)bsp_info->face_count * 2u)) != 0) {
            rlit_set_err(err, err_sz, "LMSTYLE16 length not divisible by 2 * face_count");
            return false;
        }
    }
    if (l_dec && l_dec->data_len != (size_t)bsp_info->face_count * 40u) {
        rlit_set_err(err, err_sz, "DECOUPLED_LM size mismatch");
        return false;
    }
    if (l_nrm) {
        if (l_nrm->data_len < 4u) {
            rlit_set_err(err, err_sz, "FACENORMALS too small");
            return false;
        }
        uint32_t nn = RL32(l_nrm->data);
        if ((uint64_t)nn * 12ull + 4ull > (uint64_t)l_nrm->data_len) {
            rlit_set_err(err, err_sz, "FACENORMALS vertex normal array out of bounds");
            return false;
        }
    }
    if (l_lgo && !rlit_parse_lightgrid_lump(l_lgo->data, l_lgo->data_len, RLIT_LG_OCTREE_LDR, NULL, false)) {
        rlit_set_err(err, err_sz, "invalid LIGHTGRID_OCTREE lump");
        return false;
    }
    if (l_lgs && !rlit_parse_lightgrid_lump(l_lgs->data, l_lgs->data_len, RLIT_LG_CUBE_LDR, NULL, false)) {
        rlit_set_err(err, err_sz, "invalid LIGHTGRIDS lump");
        return false;
    }
    if (l_lgoh && !rlit_parse_lightgrid_lump(l_lgoh->data, l_lgoh->data_len, RLIT_LG_OCTREE_HDR, NULL, false)) {
        rlit_set_err(err, err_sz, "invalid LIGHTGRID_OCTREE_HDR lump");
        return false;
    }
    if (l_lgsh && !rlit_parse_lightgrid_lump(l_lgsh->data, l_lgsh->data_len, RLIT_LG_CUBE_HDR, NULL, false)) {
        rlit_set_err(err, err_sz, "invalid LIGHTGRIDS_HDR lump");
        return false;
    }

    static const struct { const char *lump; const char *schema; } json_checks[] = {
        { "ENTITY_LIGHTS",     "slopstudio.relight.entity-lights" },
        { "LIGHTSTYLES",       "slopstudio.relight.lightstyles" },
        { "COLOR_PIPELINE",    "slopstudio.relight.color-pipeline" },
        { "ATMOSPHERE",        "slopstudio.relight.atmosphere" },
        { "SURFACE_MATERIALS", "slopstudio.relight.surface-materials" },
        { "REFLECTION_PROBES", "slopstudio.relight.reflection-probes" },
        { "METADATA",          "slopstudio.relight.metadata" },
        { "LIGHTING_SETTINGS", "vibeymaptools.light-settings" },
    };
    for (size_t i = 0; i < q_countof(json_checks); i++) {
        const rlit_lump_t *jl = RLIT_FindLump(file, json_checks[i].lump);
        if (jl && !rlit_verify_json_lump(jl, json_checks[i].schema, err, err_sz)) {
            return false;
        }
    }

    const rlit_lump_t *l_ent = RLIT_FindLump(file, "LIGHTING_ENTITIES");
    if (l_ent) {
        if (l_ent->data_len == 0) {
            rlit_set_err(err, err_sz, "LIGHTING_ENTITIES lump is empty");
            return false;
        }
        /* Must contain worldspawn */
        bool found_ws = false;
        const char *s = (const char *)l_ent->data;
        const char *needle = "worldspawn";
        size_t nlen = 10u;
        for (size_t i = 0; i + nlen <= l_ent->data_len; i++) {
            if (memcmp(s + i, needle, nlen) == 0) {
                found_ws = true;
                break;
            }
        }
        if (!found_ws) {
            rlit_set_err(err, err_sz, "LIGHTING_ENTITIES does not contain worldspawn");
            return false;
        }
    }

    return true;
}

/* =========================================================================
 * JSON lump decoders into bsp_relight_t
 * ========================================================================= */

static void rlit_decode_lightstyles_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rl->has_lightstyles = true;
    bool preserved = false;
    if (rlit_json_get_bool(&doc, rlit_json_find_key(&doc, 0, "preserved_bsp_styles"), &preserved)) {
        rl->preserved_bsp_styles = preserved;
    }

    int arr = rlit_json_find_key(&doc, 0, "styles");
    if (arr >= 0 && doc.tokens[arr].type == JSMN_ARRAY && doc.tokens[arr].size > 0) {
        uint32_t cap = (uint32_t)min(doc.tokens[arr].size, 1024);
        rl->lightstyles = Z_Mallocz(sizeof(rlit_lightstyle_entry_t) * cap);
        int cur = arr + 1;
        for (int i = 0; i < doc.tokens[arr].size && rl->num_lightstyles < cap && cur < doc.count; i++) {
            if (doc.tokens[cur].type == JSMN_OBJECT) {
                rlit_lightstyle_entry_t *e = &rl->lightstyles[rl->num_lightstyles];
                int st = -1;
                if (rlit_json_get_int(&doc, rlit_json_find_key(&doc, cur, "style"), &st) &&
                    st >= 0 && st < 65535) {
                    e->style = st;
                    rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "kind"), e->kind, sizeof(e->kind));
                    rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "targetname"), e->targetname, sizeof(e->targetname));
                    rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "start_off"), &e->start_off);
                    e->has_pattern = rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "pattern"), e->pattern, sizeof(e->pattern));
                    rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "used_by_surfaces"), &e->used_by_surfaces);
                    rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "used_by_lightgrid"), &e->used_by_lightgrid);
                    rl->num_lightstyles++;
                }
            }
            cur = rlit_json_skip(&doc, cur);
        }
    }

    rlit_json_free(&doc);
}

static void rlit_normalize_color_rgb(vec3_t c)
{
    float m = max(c[0], max(c[1], c[2]));
    if (m > 1.001f) {
        c[0] /= 255.0f;
        c[1] /= 255.0f;
        c[2] /= 255.0f;
    }
}

static void rlit_decode_entity_lights_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rl->has_entity_lights = true;

    int ws = rlit_json_find_key(&doc, 0, "worldspawn");
    if (ws >= 0 && doc.tokens[ws].type == JSMN_OBJECT) {
        if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, ws, "ambient"), rl->world_ambient)) {
            rl->has_world_ambient = true;
        }
    }

    int lights_arr = rlit_json_find_key(&doc, 0, "lights");
    if (lights_arr >= 0 && doc.tokens[lights_arr].type == JSMN_ARRAY && doc.tokens[lights_arr].size > 0) {
        uint32_t cap = (uint32_t)min(doc.tokens[lights_arr].size, 4096);
        rl->lights = Z_Mallocz(sizeof(rlit_light_def_t) * cap);
        int cur = lights_arr + 1;
        for (int i = 0; i < doc.tokens[lights_arr].size && rl->num_lights < cap && cur < doc.count; i++) {
            if (doc.tokens[cur].type == JSMN_OBJECT) {
                rlit_light_def_t *ld = &rl->lights[rl->num_lights];
                VectorSet(ld->color, 1.0f, 1.0f, 1.0f);
                ld->intensity = 300.0f;
                ld->radius = 300.0f;
                ld->bake_mode = RLIT_BAKE_BAKED;

                char tmp[32];
                if (rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "kind"), tmp, sizeof(tmp))) {
                    if (!Q_stricmp(tmp, "spot"))        ld->kind = RLIT_LIGHT_SPOT;
                    else if (!Q_stricmp(tmp, "sun"))    ld->kind = RLIT_LIGHT_SUN;
                    else if (!Q_stricmp(tmp, "area"))   ld->kind = RLIT_LIGHT_AREA;
                    else if (!Q_stricmp(tmp, "surface"))ld->kind = RLIT_LIGHT_SURFACE;
                    else                                ld->kind = RLIT_LIGHT_POINT;
                }
                if (rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "bake_mode"), tmp, sizeof(tmp))) {
                    if (!Q_stricmp(tmp, "realtime"))        ld->bake_mode = RLIT_BAKE_REALTIME;
                    else if (!Q_stricmp(tmp, "stationary")) ld->bake_mode = RLIT_BAKE_STATIONARY;
                    else                                    ld->bake_mode = RLIT_BAKE_BAKED;
                }
                rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "origin"), ld->origin);
                if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "color"), ld->color)) {
                    rlit_normalize_color_rgb(ld->color);
                }
                rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "intensity"), &ld->intensity);
                if (!rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "radius"), &ld->radius)) {
                    ld->radius = fabsf(ld->intensity);
                }
                rlit_json_get_int(&doc, rlit_json_find_key(&doc, cur, "style"), &ld->style);
                if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "direction"), ld->direction)) {
                    if (VectorNormalize(ld->direction) > 1e-4f) {
                        ld->has_direction = true;
                    }
                }
                rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "cone_inner_deg"), &ld->cone_inner_deg);
                rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "cone_outer_deg"), &ld->cone_outer_deg);
                rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "volumetric_intensity"), &ld->volumetric_intensity);
                rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "cookie"), ld->cookie, sizeof(ld->cookie));
                rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "negative"), &ld->negative);

                rl->num_lights++;
            }
            cur = rlit_json_skip(&doc, cur);
        }
    }

    int models_arr = rlit_json_find_key(&doc, 0, "models");
    if (models_arr >= 0 && doc.tokens[models_arr].type == JSMN_ARRAY && doc.tokens[models_arr].size > 0) {
        uint32_t cap = (uint32_t)min(doc.tokens[models_arr].size, 1024);
        rl->models = Z_Mallocz(sizeof(rlit_model_override_t) * cap);
        int cur = models_arr + 1;
        for (int i = 0; i < doc.tokens[models_arr].size && rl->num_models < cap && cur < doc.count; i++) {
            if (doc.tokens[cur].type == JSMN_OBJECT) {
                rlit_model_override_t *mo = &rl->models[rl->num_models];
                int midx = -1;
                if (rlit_json_get_int(&doc, rlit_json_find_key(&doc, cur, "model_index"), &midx) && midx >= 0) {
                    mo->model_index = midx;
                    mo->has_minlight = rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "minlight"), &mo->minlight);
                    if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "minlight_color"), mo->minlight_color)) {
                        rlit_normalize_color_rgb(mo->minlight_color);
                        mo->has_minlight_color = true;
                    }
                    mo->has_cast_shadows = rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "cast_shadows"), &mo->cast_shadows);
                    mo->has_receive_shadows = rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "receive_shadows"), &mo->receive_shadows);
                    rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "lightignore"), &mo->lightignore);
                    rl->num_models++;
                }
            }
            cur = rlit_json_skip(&doc, cur);
        }
    }

    rlit_json_free(&doc);
}

static void rlit_decode_color_pipeline_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rlit_color_pipeline_t *cp = &rl->color_pipeline;
    cp->present = true;
    cp->lightmap_gamma = 1.0f;
    cp->overbright_scale = RLIT_FamilyHasRgbLightmap(rl->bsp_family) ? 1.0f : 2.0f;
    cp->exposure = 0.0f;
    cp->compensation = 0.5f;
    cp->whitepoint = 1.0f;
    Q_strlcpy(cp->sdr_tonemap, "clamp", sizeof(cp->sdr_tonemap));
    cp->lightgrid_scale = 1.0f;
    cp->lightgrid_ambient_scale = 1.0f;

    char cs[32];
    if (rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "colorspace"), cs, sizeof(cs))) {
        cp->is_srgb = (Q_stricmp(cs, "srgb") == 0);
    }
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "lightmap_gamma"), &cp->lightmap_gamma);
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "overbright_scale"), &cp->overbright_scale);
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "exposure"), &cp->exposure);
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "compensation"), &cp->compensation);
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "whitepoint"), &cp->whitepoint);
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "sdr_tonemap"), cp->sdr_tonemap, sizeof(cp->sdr_tonemap));
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "lightgrid_scale"), &cp->lightgrid_scale);
    rlit_json_get_float(&doc, rlit_json_find_key(&doc, 0, "lightgrid_ambient_scale"), &cp->lightgrid_ambient_scale);
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "hdr_encoding"), cp->hdr_encoding, sizeof(cp->hdr_encoding));

    if (cp->lightgrid_scale <= 0.0f) cp->lightgrid_scale = 1.0f;
    if (cp->lightgrid_ambient_scale <= 0.0f) cp->lightgrid_ambient_scale = 1.0f;

    rlit_json_free(&doc);
}

static void rlit_decode_liquid_fog(const rlit_json_doc_t *doc, int obj, rlit_liquid_fog_t *out)
{
    if (obj < 0 || doc->tokens[obj].type != JSMN_OBJECT) {
        return;
    }
    vec3_t col = { 0.0f, 0.0f, 0.0f };
    float dens = 0.0f;
    bool has_c = rlit_json_get_vec3(doc, rlit_json_find_key(doc, obj, "color"), col);
    bool has_d = rlit_json_get_float(doc, rlit_json_find_key(doc, obj, "density"), &dens);
    if (has_c || has_d) {
        rlit_normalize_color_rgb(col);
        VectorCopy(col, out->color);
        out->density = max(0.0f, dens);
        out->present = true;
    }
}

static void rlit_decode_atmosphere_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rlit_atmosphere_t *at = &rl->atmosphere;
    at->present = true;

    int sky = rlit_json_find_key(&doc, 0, "sky");
    if (sky >= 0 && doc.tokens[sky].type == JSMN_OBJECT) {
        at->has_sky = true;
        rlit_json_get_string(&doc, rlit_json_find_key(&doc, sky, "skybox"), at->skybox, sizeof(at->skybox));
        at->has_rotation_axis = rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, sky, "rotation_axis"), at->rotation_axis);
        at->has_rotation_speed = rlit_json_get_float(&doc, rlit_json_find_key(&doc, sky, "rotation_speed"), &at->rotation_speed);
        if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, sky, "tint"), at->sky_tint)) {
            rlit_normalize_color_rgb(at->sky_tint);
            at->has_sky_tint = true;
        }
        if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, sky, "sun_direction"), at->sun_direction)) {
            if (VectorNormalize(at->sun_direction) > 1e-4f) {
                at->has_sun = true;
                VectorSet(at->sun_color, 1.0f, 1.0f, 1.0f);
                at->sun_intensity = 1.0f;
                if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, sky, "sun_color"), at->sun_color)) {
                    rlit_normalize_color_rgb(at->sun_color);
                }
                rlit_json_get_float(&doc, rlit_json_find_key(&doc, sky, "sun_intensity"), &at->sun_intensity);
            }
        }
    }

    int fog = rlit_json_find_key(&doc, 0, "fog");
    if (fog >= 0 && doc.tokens[fog].type == JSMN_OBJECT) {
        at->has_fog = true;
        at->fog_enabled = true;
        rlit_json_get_bool(&doc, rlit_json_find_key(&doc, fog, "enabled"), &at->fog_enabled);
        if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, fog, "color"), at->fog_color)) {
            rlit_normalize_color_rgb(at->fog_color);
        }
        rlit_json_get_float(&doc, rlit_json_find_key(&doc, fog, "density"), &at->fog_density);
        at->has_fog_sky_factor = rlit_json_get_float(&doc, rlit_json_find_key(&doc, fog, "sky_factor"), &at->fog_sky_factor);
    }

    int hfog = rlit_json_find_key(&doc, 0, "height_fog");
    if (hfog >= 0 && doc.tokens[hfog].type == JSMN_OBJECT) {
        at->has_height_fog = true;
        at->height_fog_enabled = true;
        rlit_json_get_bool(&doc, rlit_json_find_key(&doc, hfog, "enabled"), &at->height_fog_enabled);
        if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, hfog, "start_color"), at->hf_start_color)) {
            rlit_normalize_color_rgb(at->hf_start_color);
        }
        rlit_json_get_float(&doc, rlit_json_find_key(&doc, hfog, "start_dist"), &at->hf_start_dist);
        if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, hfog, "end_color"), at->hf_end_color)) {
            rlit_normalize_color_rgb(at->hf_end_color);
        }
        rlit_json_get_float(&doc, rlit_json_find_key(&doc, hfog, "end_dist"), &at->hf_end_dist);
        rlit_json_get_float(&doc, rlit_json_find_key(&doc, hfog, "density"), &at->hf_density);
        rlit_json_get_float(&doc, rlit_json_find_key(&doc, hfog, "falloff"), &at->hf_falloff);
    }

    int lfog = rlit_json_find_key(&doc, 0, "liquid_fog");
    if (lfog >= 0 && doc.tokens[lfog].type == JSMN_OBJECT) {
        rlit_decode_liquid_fog(&doc, rlit_json_find_key(&doc, lfog, "water"), &at->water_fog);
        rlit_decode_liquid_fog(&doc, rlit_json_find_key(&doc, lfog, "slime"), &at->slime_fog);
        rlit_decode_liquid_fog(&doc, rlit_json_find_key(&doc, lfog, "lava"),  &at->lava_fog);
    }

    int pp = rlit_json_find_key(&doc, 0, "post_process");
    if (pp >= 0 && doc.tokens[pp].type == JSMN_OBJECT) {
        at->has_post_process = true;
        at->has_bloom_threshold = rlit_json_get_float(&doc, rlit_json_find_key(&doc, pp, "bloom_threshold"), &at->bloom_threshold);
        at->has_bloom_intensity = rlit_json_get_float(&doc, rlit_json_find_key(&doc, pp, "bloom_intensity"), &at->bloom_intensity);
    }

    rlit_json_free(&doc);
}

static void rlit_decode_surface_materials_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rl->has_surface_materials = true;

    int mats = rlit_json_find_key(&doc, 0, "materials");
    if (mats >= 0 && doc.tokens[mats].type == JSMN_ARRAY && doc.tokens[mats].size > 0) {
        uint32_t cap = (uint32_t)min(doc.tokens[mats].size, 4096);
        rl->surface_materials = Z_Mallocz(sizeof(rlit_surface_mat_t) * cap);
        int cur = mats + 1;
        for (int i = 0; i < doc.tokens[mats].size && rl->num_surface_materials < cap && cur < doc.count; i++) {
            if (doc.tokens[cur].type == JSMN_OBJECT) {
                rlit_surface_mat_t *m = &rl->surface_materials[rl->num_surface_materials];
                if (rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "name"), m->name, sizeof(m->name)) &&
                    m->name[0]) {
                    m->emissive_scale = 1.0f;
                    m->bounce_scale = 1.0f;
                    VectorSet(m->emissive_color, 1.0f, 1.0f, 1.0f);
                    VectorSet(m->bounce_color, 1.0f, 1.0f, 1.0f);
                    bool hi = rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "emissive_intensity"), &m->emissive_intensity);
                    bool hs = rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "emissive_scale"), &m->emissive_scale);
                    bool hc = rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "emissive_color"), m->emissive_color);
                    if (hc) rlit_normalize_color_rgb(m->emissive_color);
                    m->has_emissive = hi || hs || hc;
                    bool hb1 = rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "bounce_scale"), &m->bounce_scale);
                    bool hb2 = rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "bounce_color"), m->bounce_color);
                    if (hb2) rlit_normalize_color_rgb(m->bounce_color);
                    m->has_bounce = hb1 || hb2;
                    m->has_roughness = rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "roughness"), &m->roughness);
                    rl->num_surface_materials++;
                }
            }
            cur = rlit_json_skip(&doc, cur);
        }
    }

    int movers = rlit_json_find_key(&doc, 0, "movers");
    if (movers >= 0 && doc.tokens[movers].type == JSMN_ARRAY && doc.tokens[movers].size > 0) {
        uint32_t cap = (uint32_t)min(doc.tokens[movers].size, 1024);
        rl->movers = Z_Mallocz(sizeof(rlit_mover_override_t) * cap);
        int cur = movers + 1;
        for (int i = 0; i < doc.tokens[movers].size && rl->num_movers < cap && cur < doc.count; i++) {
            if (doc.tokens[cur].type == JSMN_OBJECT) {
                rlit_mover_override_t *mv = &rl->movers[rl->num_movers];
                int midx = -1;
                if (rlit_json_get_int(&doc, rlit_json_find_key(&doc, cur, "model_index"), &midx) && midx >= 0) {
                    mv->model_index = midx;
                    mv->has_dynamic_lightgrid = rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "dynamic_lightgrid"), &mv->dynamic_lightgrid);
                    mv->has_cast_shadows = rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "cast_shadows"), &mv->cast_shadows);
                    rl->num_movers++;
                }
            }
            cur = rlit_json_skip(&doc, cur);
        }
    }

    rlit_json_free(&doc);
}

static void rlit_decode_reflection_probes_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rl->has_reflection_probes = true;

    int probes = rlit_json_find_key(&doc, 0, "probes");
    if (probes >= 0 && doc.tokens[probes].type == JSMN_ARRAY && doc.tokens[probes].size > 0) {
        uint32_t cap = (uint32_t)min(doc.tokens[probes].size, 1024);
        rl->reflection_probes = Z_Mallocz(sizeof(rlit_reflection_probe_t) * cap);
        int cur = probes + 1;
        for (int i = 0; i < doc.tokens[probes].size && rl->num_reflection_probes < cap && cur < doc.count; i++) {
            if (doc.tokens[cur].type == JSMN_OBJECT) {
                rlit_reflection_probe_t *rp = &rl->reflection_probes[rl->num_reflection_probes];
                rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "name"), rp->name, sizeof(rp->name));
                rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "origin"), rp->origin);
                if (!rlit_json_get_float(&doc, rlit_json_find_key(&doc, cur, "radius"), &rp->radius) || rp->radius <= 0.0f) {
                    rp->radius = 256.0f;
                }
                rlit_json_get_bool(&doc, rlit_json_find_key(&doc, cur, "parallax_correct"), &rp->parallax_correct);
                rlit_json_get_int(&doc, rlit_json_find_key(&doc, cur, "priority"), &rp->priority);
                rlit_json_get_string(&doc, rlit_json_find_key(&doc, cur, "cubemap"), rp->cubemap, sizeof(rp->cubemap));
                if (rlit_json_get_vec3(&doc, rlit_json_find_key(&doc, cur, "irradiance_rgb"), rp->irradiance_rgb)) {
                    rlit_normalize_color_rgb(rp->irradiance_rgb);
                    rp->has_irradiance = true;
                }
                rl->num_reflection_probes++;
            }
            cur = rlit_json_skip(&doc, cur);
        }
    }

    rlit_json_free(&doc);
}

static void rlit_decode_metadata_json(bsp_relight_t *rl, const rlit_lump_t *lump)
{
    rlit_json_doc_t doc;
    if (!rlit_json_parse(lump->data, lump->data_len, &doc, NULL, 0)) {
        return;
    }

    rl->metadata.present = true;
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "title"),       rl->metadata.title,       sizeof(rl->metadata.title));
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "variant"),     rl->metadata.variant,     sizeof(rl->metadata.variant));
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "author"),      rl->metadata.author,      sizeof(rl->metadata.author));
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "description"), rl->metadata.description, sizeof(rl->metadata.description));
    rlit_json_get_string(&doc, rlit_json_find_key(&doc, 0, "license"),     rl->metadata.license,     sizeof(rl->metadata.license));

    rlit_json_free(&doc);
}

/* =========================================================================
 * Apply parsed RLIT data onto a loaded bsp_t
 * ========================================================================= */

static void rlit_append_lump_name(bsp_relight_t *rl, const char *name)
{
    if (!name || !*name) return;
    if (rl->loaded_lumps[0]) {
        Q_strlcat(rl->loaded_lumps, ",", sizeof(rl->loaded_lumps));
    }
    Q_strlcat(rl->loaded_lumps, name, sizeof(rl->loaded_lumps));
}

static q_unused uint32_t *rlit_alloc_scaled_hdr(const byte *src, size_t byte_len, size_t *out_luxels)
{
    size_t n = byte_len / 4u;
    *out_luxels = n;
    if (n == 0) {
        return NULL;
    }
    uint32_t *dst = Z_Malloc(n * sizeof(uint32_t));
    for (size_t i = 0; i < n; i++) {
        uint32_t pk = RL32(src + i * 4u);
        dst[i] = RLIT_ScaleRGB9E5(pk, RLIT_HDR_TO_ATLAS_SCALE);
    }
    return dst;
}

static q_unused byte *rlit_alloc_sdr_from_hdr(const uint32_t *atlas_hdr, size_t num_luxels)
{
    if (!atlas_hdr || num_luxels == 0) {
        return NULL;
    }
    byte *rgb = Z_Malloc(num_luxels * 3u);
    for (size_t i = 0; i < num_luxels; i++) {
        float c[3];
        RLIT_UnpackRGB9E5(atlas_hdr[i], c);
        float r = c[0] * 255.0f;
        float g = c[1] * 255.0f;
        float b = c[2] * 255.0f;
        float mx = max(r, max(g, b));
        if (mx > 255.0f) {
            float inv = 255.0f / mx;
            r *= inv; g *= inv; b *= inv;
        }
        rgb[i * 3u + 0] = (byte)Q_clip((int)(r + 0.5f), 0, 255);
        rgb[i * 3u + 1] = (byte)Q_clip((int)(g + 0.5f), 0, 255);
        rgb[i * 3u + 2] = (byte)Q_clip((int)(b + 0.5f), 0, 255);
    }
    return rgb;
}

#if USE_REF
static void rlit_compute_lm_bounds_for_shift(const bsp_t *bsp, const mface_t *face, uint8_t shift,
                                             uint16_t *out_w, uint16_t *out_h,
                                             vec3_t out_axis[2], vec2_t out_offset, vec2_t out_scale)
{
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!bsp || !face || !face->texinfo || !face->numsurfedges || shift > 7u) {
        return;
    }
    const mtexinfo_t *ti = face->texinfo;
    double step = (double)(1u << shift);
    double inv_step = 1.0 / step;
    double mins[2] = { 1e30, 1e30 };
    double maxs[2] = { -1e30, -1e30 };

    for (uint16_t e = 0; e < face->numsurfedges; e++) {
        const msurfedge_t *se = &face->firstsurfedge[e];
        const vec_t *pt = bsp->vertices[bsp->edges[se->edge].v[se->vert]].point;
        for (int a = 0; a < 2; a++) {
            double val = (double)pt[0] * (double)ti->axis[a][0]
                       + (double)pt[1] * (double)ti->axis[a][1]
                       + (double)pt[2] * (double)ti->axis[a][2]
                       + (double)ti->offset[a];
            if (val < mins[a]) mins[a] = val;
            if (val > maxs[a]) maxs[a] = val;
        }
    }

    int bmin0 = (int)floor(mins[0] * inv_step);
    int bmax0 = (int)ceil(maxs[0] * inv_step);
    int bmin1 = (int)floor(mins[1] * inv_step);
    int bmax1 = (int)ceil(maxs[1] * inv_step);

    if (out_axis) {
        VectorScale(ti->axis[0], (float)inv_step, out_axis[0]);
        VectorScale(ti->axis[1], (float)inv_step, out_axis[1]);
    }
    if (out_offset) {
        out_offset[0] = (float)((double)ti->offset[0] * inv_step - (double)bmin0);
        out_offset[1] = (float)((double)ti->offset[1] * inv_step - (double)bmin1);
    }
    if (out_scale) {
        out_scale[0] = (float)step;
        out_scale[1] = (float)step;
    }
    if (out_w) *out_w = (uint16_t)Q_clip(bmax0 - bmin0 + 1, 1, 512);
    if (out_h) *out_h = (uint16_t)Q_clip(bmax1 - bmin1 + 1, 1, 512);
}

static void rlit_recompute_lm_bounds_for_shift(const bsp_t *bsp, mface_t *face, uint8_t shift)
{
    rlit_compute_lm_bounds_for_shift(bsp, face, shift,
                                     &face->lm_width, &face->lm_height,
                                     face->lm_axis, face->lm_offset, face->lm_scale);
}

static bool rlit_decode_facenormals(bsp_t *bsp, bsp_relight_t *rl, const rlit_lump_t *lump)
{
    if (!bsp || !lump || lump->data_len < 4u) {
        return false;
    }
    uint32_t num_normals = RL32(lump->data);
    if (num_normals == 0) {
        return false;
    }
    size_t off = 4u;
    uint64_t nbytes = (uint64_t)num_normals * 12ull;
    if (off + nbytes > lump->data_len) {
        return false;
    }

    size_t num_indices = 0;
    for (int i = 0; i < bsp->numfaces; i++) {
        num_indices += bsp->faces[i].numsurfedges;
    }
    if (off + nbytes + (uint64_t)num_indices * 12ull > lump->data_len) {
        return false;
    }

    vec3_t *normals = Z_Malloc((size_t)num_normals * sizeof(vec3_t));
    for (uint32_t i = 0; i < num_normals; i++) {
        const byte *p = lump->data + off + (size_t)i * 12u;
        normals[i][0] = LongToFloat(RL32(p + 0));
        normals[i][1] = LongToFloat(RL32(p + 4));
        normals[i][2] = LongToFloat(RL32(p + 8));
    }
    off += (size_t)nbytes;

    uint32_t *n_idx = num_indices ? Z_Malloc(num_indices * sizeof(uint32_t)) : NULL;
    uint32_t *t_idx = num_indices ? Z_Malloc(num_indices * sizeof(uint32_t)) : NULL;
    uint32_t *b_idx = num_indices ? Z_Malloc(num_indices * sizeof(uint32_t)) : NULL;

    for (size_t i = 0; i < num_indices; i++) {
        uint32_t ni = RL32(lump->data + off + 0);
        uint32_t ti = RL32(lump->data + off + 4);
        uint32_t bi = RL32(lump->data + off + 8);
        off += 12u;
        if (ni >= num_normals || ti >= num_normals || bi >= num_normals) {
            Z_Free(normals);
            Z_Free(n_idx);
            Z_Free(t_idx);
            Z_Free(b_idx);
            return false;
        }
        n_idx[i] = ni;
        t_idx[i] = ti;
        b_idx[i] = bi;
    }

    /* Replace any prior BSPX normals cleanly */
    Z_Free(bsp->normals.normals);
    Z_Free(bsp->normals.normal_indices);
    bsp->normals.num_normals = num_normals;
    bsp->normals.normals = normals;
    bsp->normals.normal_indices = n_idx;

    rl->num_normal_indices = num_indices;
    rl->tangent_indices = t_idx;
    rl->bitangent_indices = b_idx;
    rl->has_facenormals = true;
    return true;
}
#endif

bsp_relight_t *RLIT_ApplyToBsp(bsp_t *bsp,
                               const rlit_parsed_file_t *parsed,
                               const rlit_bsp_info_t *bsp_info,
                               const char *source_path,
                               rlit_verify_mode_t verify_mode,
                               char *err, size_t err_sz)
{
    if (!bsp || !parsed || !bsp_info) {
        rlit_set_err(err, err_sz, "invalid arguments to RLIT_ApplyToBsp");
        return NULL;
    }

    bsp_relight_t *rl = Z_Mallocz(sizeof(*rl));
    Q_strlcpy(rl->source_path, source_path ? source_path : "", sizeof(rl->source_path));
    rl->version_major = parsed->header.version_major;
    rl->version_minor = parsed->header.version_minor;
    rl->flags         = parsed->header.flags;
    rl->bsp_family    = parsed->header.bsp_family;
    Q_strlcpy(rl->creator, parsed->header.creator, sizeof(rl->creator));
    memcpy(rl->bsp_sha256,  parsed->header.bsp_sha256,  32);
    memcpy(rl->geom_sha256, parsed->header.geom_sha256, 32);
    rl->verify_mode = verify_mode;
    rl->geom_only_match = (memcmp(parsed->header.bsp_sha256, bsp_info->bsp_sha256, 32) != 0);

    /* Record all decoded non-skipped lump names for diagnostics */
    for (uint32_t i = 0; i < parsed->num_lumps; i++) {
        if (!parsed->lumps[i].skipped) {
            rlit_append_lump_name(rl, parsed->lumps[i].name);
        }
    }

    /* Decode JSON & text metadata lumps (work identically on client and ded server) */
    const rlit_lump_t *l_ls   = RLIT_FindLump(parsed, "LIGHTSTYLES");
    const rlit_lump_t *l_el   = RLIT_FindLump(parsed, "ENTITY_LIGHTS");
    const rlit_lump_t *l_ent  = RLIT_FindLump(parsed, "LIGHTING_ENTITIES");
    const rlit_lump_t *l_cp   = RLIT_FindLump(parsed, "COLOR_PIPELINE");
    const rlit_lump_t *l_atm  = RLIT_FindLump(parsed, "ATMOSPHERE");
    const rlit_lump_t *l_mat  = RLIT_FindLump(parsed, "SURFACE_MATERIALS");
    const rlit_lump_t *l_prb  = RLIT_FindLump(parsed, "REFLECTION_PROBES");
    const rlit_lump_t *l_meta = RLIT_FindLump(parsed, "METADATA");
    const rlit_lump_t *l_set  = RLIT_FindLump(parsed, "LIGHTING_SETTINGS");

    if (l_ls)   rlit_decode_lightstyles_json(rl, l_ls);
    if (l_el)   rlit_decode_entity_lights_json(rl, l_el);
    if (l_cp)   rlit_decode_color_pipeline_json(rl, l_cp);
    if (l_atm)  rlit_decode_atmosphere_json(rl, l_atm);
    if (l_mat)  rlit_decode_surface_materials_json(rl, l_mat);
    if (l_prb)  rlit_decode_reflection_probes_json(rl, l_prb);
    if (l_meta) rlit_decode_metadata_json(rl, l_meta);

    if (l_ent && l_ent->data_len > 0) {
        rl->lighting_entities = Z_Malloc(l_ent->data_len + 1u);
        memcpy(rl->lighting_entities, l_ent->data, l_ent->data_len);
        rl->lighting_entities[l_ent->data_len] = '\0';
        rl->lighting_entities_len = l_ent->data_len;
    }
    if (l_set && l_set->data_len > 0) {
        rl->lighting_settings_json = Z_Malloc(l_set->data_len + 1u);
        memcpy(rl->lighting_settings_json, l_set->data, l_set->data_len);
        rl->lighting_settings_json[l_set->data_len] = '\0';
        rl->lighting_settings_len = l_set->data_len;
    }

    /* Decode highest-fidelity lightgrid lump available:
     * LIGHTGRIDS_HDR > LIGHTGRID_OCTREE_HDR > LIGHTGRIDS > LIGHTGRID_OCTREE */
    const rlit_lump_t *l_lgsh = RLIT_FindLump(parsed, "LIGHTGRIDS_HDR");
    const rlit_lump_t *l_lgoh = RLIT_FindLump(parsed, "LIGHTGRID_OCTREE_HDR");
    const rlit_lump_t *l_lgs  = RLIT_FindLump(parsed, "LIGHTGRIDS");
    const rlit_lump_t *l_lgo  = RLIT_FindLump(parsed, "LIGHTGRID_OCTREE");

    if (l_lgsh) {
        rlit_parse_lightgrid_lump(l_lgsh->data, l_lgsh->data_len, RLIT_LG_CUBE_HDR, &rl->lightgrid, true);
    } else if (l_lgoh) {
        rlit_parse_lightgrid_lump(l_lgoh->data, l_lgoh->data_len, RLIT_LG_OCTREE_HDR, &rl->lightgrid, true);
    } else if (l_lgs) {
        rlit_parse_lightgrid_lump(l_lgs->data, l_lgs->data_len, RLIT_LG_CUBE_LDR, &rl->lightgrid, true);
    } else if (l_lgo) {
        rlit_parse_lightgrid_lump(l_lgo->data, l_lgo->data_len, RLIT_LG_OCTREE_LDR, &rl->lightgrid, true);
    }

#if USE_REF
    /* Surface lightmap lumps */
    const rlit_lump_t *l_grey = RLIT_FindLump(parsed, "LIGHTING");
    const rlit_lump_t *l_rgb  = RLIT_FindLump(parsed, "RGBLIGHTING");
    const rlit_lump_t *l_hdr  = RLIT_FindLump(parsed, "LIGHTING_E5BGR9");
    const rlit_lump_t *l_irgb = RLIT_FindLump(parsed, "INDIRECT_RGBLIGHTING");
    const rlit_lump_t *l_ihdr = RLIT_FindLump(parsed, "INDIRECT_HDRLIGHTING");
    const rlit_lump_t *l_dir  = RLIT_FindLump(parsed, "LIGHTINGDIR");
    const rlit_lump_t *l_ofs  = RLIT_FindLump(parsed, "LMOFFSET");
    const rlit_lump_t *l_shf  = RLIT_FindLump(parsed, "LMSHIFT");
    const rlit_lump_t *l_st8  = RLIT_FindLump(parsed, "LMSTYLE");
    const rlit_lump_t *l_st16 = RLIT_FindLump(parsed, "LMSTYLE16");
    const rlit_lump_t *l_dec  = RLIT_FindLump(parsed, "DECOUPLED_LM");
    const rlit_lump_t *l_nrm  = RLIT_FindLump(parsed, "FACENORMALS");

    if (l_nrm) {
        rlit_decode_facenormals(bsp, rl, l_nrm);
    }

    const bool has_surf_data = (l_rgb || l_hdr || l_grey);
    const bool family_rgb_ofs = RLIT_FamilyHasRgbLightmap(rl->bsp_family);

    if (has_surf_data && bsp->numfaces > 0 && bsp->faces) {
        rl->has_surface_lightmaps = true;

        if (l_hdr && l_hdr->data_len >= 4u) {
            rl->direct_hdr = rlit_alloc_scaled_hdr(l_hdr->data, l_hdr->data_len, &rl->direct_hdr_luxels);
        }

        if (l_rgb && l_rgb->data_len >= 3u) {
            rl->direct_rgb_bytes = l_rgb->data_len;
            rl->direct_rgb = Z_Malloc(l_rgb->data_len);
            memcpy(rl->direct_rgb, l_rgb->data, l_rgb->data_len);
        } else if (rl->direct_hdr && rl->direct_hdr_luxels > 0) {
            rl->direct_rgb_bytes = rl->direct_hdr_luxels * 3u;
            rl->direct_rgb = rlit_alloc_sdr_from_hdr(rl->direct_hdr, rl->direct_hdr_luxels);
        } else if (l_grey && l_grey->data_len > 0) {
            rl->direct_rgb_bytes = l_grey->data_len * 3u;
            rl->direct_rgb = Z_Malloc(rl->direct_rgb_bytes);
            for (size_t i = 0; i < l_grey->data_len; i++) {
                byte v = l_grey->data[i];
                rl->direct_rgb[i * 3u + 0] = v;
                rl->direct_rgb[i * 3u + 1] = v;
                rl->direct_rgb[i * 3u + 2] = v;
            }
        }

        if (l_ihdr && l_ihdr->data_len >= 4u) {
            rl->indirect_hdr = rlit_alloc_scaled_hdr(l_ihdr->data, l_ihdr->data_len, &rl->indirect_hdr_luxels);
            rl->has_indirect_lightmaps = true;
        }
        if (l_irgb && l_irgb->data_len >= 3u) {
            rl->indirect_rgb_bytes = l_irgb->data_len;
            rl->indirect_rgb = Z_Malloc(l_irgb->data_len);
            memcpy(rl->indirect_rgb, l_irgb->data, l_irgb->data_len);
            rl->has_indirect_lightmaps = true;
        } else if (rl->indirect_hdr && rl->indirect_hdr_luxels > 0) {
            rl->indirect_rgb_bytes = rl->indirect_hdr_luxels * 3u;
            rl->indirect_rgb = rlit_alloc_sdr_from_hdr(rl->indirect_hdr, rl->indirect_hdr_luxels);
        }

        if (l_dir && l_dir->data_len >= 3u) {
            rl->deluxemap_bytes = l_dir->data_len;
            rl->deluxemap = Z_Malloc(l_dir->data_len);
            memcpy(rl->deluxemap, l_dir->data, l_dir->data_len);
            rl->has_deluxemap = true;
        }

        /* Save original BSP lightmap buffer before replacing so we can preserve
         * per-face offsets if the RLIT omitted both DECOUPLED_LM and LMOFFSET. */
        const byte *orig_lm = bsp->lightmap;
        const int orig_lm_bytes = bsp->numlightmapbytes;

        /* Point bsp_t surface lightmap buffers to RLIT direct buffers (owned by rl) */
        if (rl->direct_rgb && rl->direct_rgb_bytes > 0) {
            bsp->lightmap = rl->direct_rgb;
            bsp->numlightmapbytes = (int)min(rl->direct_rgb_bytes, (size_t)INT_MAX);
        }
        if (rl->direct_hdr && rl->direct_hdr_luxels > 0) {
            bsp->lightmap_hdr = rl->direct_hdr;
            bsp->numlightmap_hdr_luxels = (int)min(rl->direct_hdr_luxels, (size_t)INT_MAX);
        } else {
            bsp->lightmap_hdr = NULL;
            bsp->numlightmap_hdr_luxels = 0;
        }

        /* Per-face metadata & style table */
        rl->num_faces = bsp->numfaces;
        rl->face_info = Z_Mallocz((size_t)bsp->numfaces * sizeof(rlit_face_info_t));

        size_t styles_per_face = 0;
        bool styles_16 = false;
        if (l_st16 && bsp->numfaces > 0) {
            styles_per_face = l_st16->data_len / ((size_t)bsp->numfaces * 2u);
            styles_16 = true;
        } else if (l_st8 && bsp->numfaces > 0) {
            styles_per_face = l_st8->data_len / (size_t)bsp->numfaces;
        }

        if (styles_per_face > 0) {
            rl->face_styles = Z_Malloc((size_t)bsp->numfaces * styles_per_face * sizeof(uint16_t));
        }

        const size_t total_rgb_luxels = rl->direct_rgb_bytes / 3u;
        uint32_t style_cursor = 0;

        for (int i = 0; i < bsp->numfaces; i++) {
            mface_t *face = &bsp->faces[i];
            rlit_face_info_t *fi = &rl->face_info[i];
            fi->luxel_offset = UINT32_MAX;
            fi->lmshift = 0xFFu;

            /* 1. Per-face styles override (LMSTYLE16 > LMSTYLE > existing BSP styles) */
            if (styles_per_face > 0) {
                fi->first_style = style_cursor;
                uint16_t count = 0;
                for (size_t s = 0; s < styles_per_face && count < UINT16_MAX; s++) {
                    uint16_t st = styles_16
                        ? RL16(l_st16->data + ((size_t)i * styles_per_face + s) * 2u)
                        : (uint16_t)l_st8->data[(size_t)i * styles_per_face + s];
                    uint16_t unused_sentinel = styles_16 ? 0xFFFFu : 0xFFu;
                    if (st == unused_sentinel) {
                        break;
                    }
                    rl->face_styles[style_cursor++] = st;
                    if (count < MAX_LIGHTMAPS) {
                        face->styles[count] = (byte)(st < MAX_LIGHTSTYLES ? st : 0u);
                    }
                    count++;
                }
                fi->num_styles = count;
                face->numstyles = (byte)min((int)count, MAX_LIGHTMAPS);
                for (int s = face->numstyles; s < MAX_LIGHTMAPS; s++) {
                    face->styles[s] = 255;
                }
                if (count > MAX_LIGHTMAPS) {
                    rl->any_face_exceeds_4_styles = true;
                }
            } else {
                fi->num_styles = face->numstyles;
            }

            /* 2. Per-face lightmap dimensions & offset (DECOUPLED_LM > LMSHIFT + LMOFFSET > preserved BSP offset) */
            bool has_luxel_ofs = false;
            uint64_t luxel_ofs = 0;
            uint16_t check_w = face->lm_width;
            uint16_t check_h = face->lm_height;

            if (l_dec) {
                const byte *dp = l_dec->data + (size_t)i * 40u;
                uint16_t lm_w = RL16(dp + 0);
                uint16_t lm_h = RL16(dp + 2);
                int32_t raw_ofs = (int32_t)RL32(dp + 4);
                for (int a = 0; a < 2; a++) {
                    const byte *vp = dp + 8u + (size_t)a * 16u;
                    face->lm_axis[a][0] = LongToFloat(RL32(vp + 0));
                    face->lm_axis[a][1] = LongToFloat(RL32(vp + 4));
                    face->lm_axis[a][2] = LongToFloat(RL32(vp + 8));
                    face->lm_offset[a]  = LongToFloat(RL32(vp + 12));
                    float len = VectorLength(face->lm_axis[a]);
                    face->lm_scale[a] = (len > 1e-6f) ? (1.0f / len) : 16.0f;
                }
                face->lm_width  = lm_w;
                face->lm_height = lm_h;
                check_w = lm_w;
                check_h = lm_h;
                rl->has_decoupled_lm = true;
                bsp->lm_decoupled = true;
                bsp->has_bspx = true;
                if (raw_ofs >= 0) {
                    if (family_rgb_ofs) {
                        if ((raw_ofs % 3) == 0) {
                            luxel_ofs = (uint64_t)(raw_ofs / 3);
                            has_luxel_ofs = true;
                        }
                    } else {
                        luxel_ofs = (uint64_t)raw_ofs;
                        has_luxel_ofs = true;
                    }
                }
            } else {
                if (l_shf) {
                    uint8_t sh = l_shf->data[i];
                    fi->lmshift = sh;
                    rlit_recompute_lm_bounds_for_shift(bsp, face, sh);
                    check_w = face->lm_width;
                    check_h = face->lm_height;
                    rl->has_lmshift = true;
                    bsp->lm_decoupled = true;
                    bsp->has_bspx = true;
                } else if (check_w == 0 || check_h == 0) {
                    /* Non-decoupled Q2/QBSP faces compute lm_width/lm_height lazily
                     * inside the renderer using default 16-unit (shift=4) grid. */
                    rlit_compute_lm_bounds_for_shift(bsp, face, 4u, &check_w, &check_h,
                                                     NULL, NULL, NULL);
                }
                if (l_ofs) {
                    int32_t raw_ofs = (int32_t)RL32(l_ofs->data + (size_t)i * 4u);
                    if (raw_ofs >= 0) {
                        if (family_rgb_ofs) {
                            if ((raw_ofs % 3) == 0) {
                                luxel_ofs = (uint64_t)(raw_ofs / 3);
                                has_luxel_ofs = true;
                            }
                        } else {
                            luxel_ofs = (uint64_t)raw_ofs;
                            has_luxel_ofs = true;
                        }
                    }
                } else if (face->lightmap && orig_lm && orig_lm_bytes > 0) {
                    ptrdiff_t byte_ofs = face->lightmap - orig_lm;
                    if (byte_ofs >= 0 && byte_ofs < orig_lm_bytes && (byte_ofs % 3) == 0) {
                        luxel_ofs = (uint64_t)(byte_ofs / 3);
                        has_luxel_ofs = true;
                    }
                }
            }

            if (!has_luxel_ofs || check_w == 0 || check_h == 0 || fi->num_styles == 0) {
                face->lightmap = NULL;
                face->lightmap_hdr = NULL;
                face->deluxemap = NULL;
                continue;
            }

            uint64_t need_luxels = (uint64_t)check_w * (uint64_t)check_h * (uint64_t)fi->num_styles;
            if (need_luxels == 0 || luxel_ofs > total_rgb_luxels || need_luxels > total_rgb_luxels - luxel_ofs) {
                face->lightmap = NULL;
                face->lightmap_hdr = NULL;
                face->deluxemap = NULL;
                continue;
            }

            fi->luxel_offset = (uint32_t)luxel_ofs;
            face->lightmap = rl->direct_rgb + (size_t)luxel_ofs * 3u;
            if (rl->direct_hdr && luxel_ofs <= rl->direct_hdr_luxels &&
                need_luxels <= rl->direct_hdr_luxels - luxel_ofs) {
                face->lightmap_hdr = rl->direct_hdr + (size_t)luxel_ofs;
            } else {
                face->lightmap_hdr = NULL;
            }
            if (rl->deluxemap && luxel_ofs <= rl->deluxemap_bytes / 3u &&
                need_luxels <= (rl->deluxemap_bytes / 3u) - luxel_ofs) {
                face->deluxemap = rl->deluxemap + (size_t)luxel_ofs * 3u;
            } else {
                face->deluxemap = NULL;
            }
        }
        rl->total_face_styles = style_cursor;
    }
#endif

    if (bsp->relight) {
#if USE_REF
        if (bsp->relight->has_surface_lightmaps && !rl->has_surface_lightmaps) {
            /* Prevent dangling lightmap pointers into the freed old relight buffers
             * while preserving any original BSP lightmap pointers untouched. */
            const bsp_relight_t *old = bsp->relight;
            if (bsp->lightmap == old->direct_rgb) {
                bsp->lightmap = NULL;
                bsp->numlightmapbytes = 0;
            }
            if (bsp->lightmap_hdr == old->direct_hdr) {
                bsp->lightmap_hdr = NULL;
                bsp->numlightmap_hdr_luxels = 0;
            }
            const uintptr_t old_rgb_lo = (uintptr_t)old->direct_rgb;
            const uintptr_t old_rgb_hi = old->direct_rgb ? (old_rgb_lo + old->direct_rgb_bytes) : 0;
            const uintptr_t old_hdr_lo = (uintptr_t)old->direct_hdr;
            const uintptr_t old_hdr_hi = old->direct_hdr ? (old_hdr_lo + old->direct_hdr_luxels * sizeof(uint32_t)) : 0;
            const uintptr_t old_dlx_lo = (uintptr_t)old->deluxemap;
            const uintptr_t old_dlx_hi = old->deluxemap ? (old_dlx_lo + old->deluxemap_bytes) : 0;
            for (int i = 0; i < bsp->numfaces; i++) {
                uintptr_t p_lm = (uintptr_t)bsp->faces[i].lightmap;
                if (old_rgb_hi && p_lm >= old_rgb_lo && p_lm < old_rgb_hi)
                    bsp->faces[i].lightmap = NULL;
                uintptr_t p_hdr = (uintptr_t)bsp->faces[i].lightmap_hdr;
                if (old_hdr_hi && p_hdr >= old_hdr_lo && p_hdr < old_hdr_hi)
                    bsp->faces[i].lightmap_hdr = NULL;
                uintptr_t p_dlx = (uintptr_t)bsp->faces[i].deluxemap;
                if (old_dlx_hi && p_dlx >= old_dlx_lo && p_dlx < old_dlx_hi)
                    bsp->faces[i].deluxemap = NULL;
            }
        }
#endif
        RLIT_Free(bsp->relight);
    }
    bsp->relight = rl;
    return rl;
}

/* =========================================================================
 * Runtime face & lightgrid & probe & material queries
 * ========================================================================= */

#if USE_REF
static uint64_t rlit_face_needed_luxels(const bsp_t *bsp, const bsp_relight_t *rl, int face_index)
{
    const mface_t *face = &bsp->faces[face_index];
    uint16_t styles = rl->face_info[face_index].num_styles;
    if (styles == 0)
        styles = face->numstyles;
    if (styles == 0)
        styles = 1;
    uint64_t w = face->lm_width ? (uint64_t)face->lm_width : 1ULL;
    uint64_t h = face->lm_height ? (uint64_t)face->lm_height : 1ULL;
    return w * h * (uint64_t)styles;
}
#endif

const byte *RLIT_FaceLightmapRGB(const bsp_t *bsp, int face_index)
{
#if USE_REF
    if (!bsp || face_index < 0 || face_index >= bsp->numfaces) {
        return NULL;
    }
    const mface_t *face = &bsp->faces[face_index];
    const bsp_relight_t *rl = bsp->relight;
    if (rl && rl->has_surface_lightmaps && rl->face_info && face_index < rl->num_faces) {
        uint32_t ofs = rl->face_info[face_index].luxel_offset;
        if (ofs == UINT32_MAX) {
            return NULL;
        }
        uint64_t need = rlit_face_needed_luxels(bsp, rl, face_index);
        size_t total_ind = rl->indirect_rgb_bytes / 3u;
        if (rlit_cfg.use_indirect && rl->indirect_rgb &&
            (size_t)ofs <= total_ind && need <= (uint64_t)(total_ind - (size_t)ofs)) {
            return rl->indirect_rgb + (size_t)ofs * 3u;
        }
        size_t total_dir = rl->direct_rgb_bytes / 3u;
        if (rl->direct_rgb &&
            (size_t)ofs <= total_dir && need <= (uint64_t)(total_dir - (size_t)ofs)) {
            return rl->direct_rgb + (size_t)ofs * 3u;
        }
        return NULL;
    }
    return face->lightmap;
#else
    (void)bsp; (void)face_index;
    return NULL;
#endif
}

const uint32_t *RLIT_FaceLightmapHDR(const bsp_t *bsp, int face_index)
{
#if USE_REF
    if (!bsp || face_index < 0 || face_index >= bsp->numfaces) {
        return NULL;
    }
    const mface_t *face = &bsp->faces[face_index];
    const bsp_relight_t *rl = bsp->relight;
    if (rl && rl->has_surface_lightmaps && rl->face_info && face_index < rl->num_faces) {
        uint32_t ofs = rl->face_info[face_index].luxel_offset;
        if (ofs == UINT32_MAX) {
            return NULL;
        }
        uint64_t need = rlit_face_needed_luxels(bsp, rl, face_index);
        if (rlit_cfg.use_indirect && rl->indirect_hdr &&
            (size_t)ofs <= rl->indirect_hdr_luxels &&
            need <= (uint64_t)(rl->indirect_hdr_luxels - (size_t)ofs)) {
            return rl->indirect_hdr + (size_t)ofs;
        }
        if (rl->direct_hdr &&
            (size_t)ofs <= rl->direct_hdr_luxels &&
            need <= (uint64_t)(rl->direct_hdr_luxels - (size_t)ofs)) {
            return rl->direct_hdr + (size_t)ofs;
        }
        return NULL;
    }
    return face->lightmap_hdr;
#else
    (void)bsp; (void)face_index;
    return NULL;
#endif
}

const byte *RLIT_FaceDeluxemap(const bsp_t *bsp, int face_index)
{
#if USE_REF
    if (!bsp || !bsp->relight || !rlit_cfg.use_deluxemap) {
        return NULL;
    }
    const bsp_relight_t *rl = bsp->relight;
    if (!rl->has_deluxemap || !rl->deluxemap || !rl->face_info ||
        face_index < 0 || face_index >= bsp->numfaces || face_index >= rl->num_faces) {
        return NULL;
    }
    uint32_t ofs = rl->face_info[face_index].luxel_offset;
    uint64_t need = rlit_face_needed_luxels(bsp, rl, face_index);
    size_t total_dlx = rl->deluxemap_bytes / 3u;
    if (ofs == UINT32_MAX || (size_t)ofs > total_dlx ||
        need > (uint64_t)(total_dlx - (size_t)ofs)) {
        return NULL;
    }
    return rl->deluxemap + (size_t)ofs * 3u;
#else
    (void)bsp; (void)face_index;
    return NULL;
#endif
}

int RLIT_FaceStyleCount(const bsp_t *bsp, int face_index)
{
#if USE_REF
    if (!bsp || face_index < 0 || face_index >= bsp->numfaces) {
        return 0;
    }
    const bsp_relight_t *rl = bsp->relight;
    if (rl && rl->face_info && rl->face_styles && face_index < rl->num_faces) {
        return (int)rl->face_info[face_index].num_styles;
    }
    return (int)bsp->faces[face_index].numstyles;
#else
    (void)bsp; (void)face_index;
    return 0;
#endif
}

int RLIT_FaceStyleAt(const bsp_t *bsp, int face_index, int slot)
{
#if USE_REF
    if (!bsp || face_index < 0 || face_index >= bsp->numfaces || slot < 0) {
        return 255;
    }
    const bsp_relight_t *rl = bsp->relight;
    if (rl && rl->face_info && rl->face_styles && face_index < rl->num_faces) {
        const rlit_face_info_t *fi = &rl->face_info[face_index];
        if (slot >= (int)fi->num_styles) {
            return 255;
        }
        uint32_t idx = fi->first_style + (uint32_t)slot;
        if (idx >= rl->total_face_styles) {
            return 255;
        }
        return (int)rl->face_styles[idx];
    }
    if (slot >= bsp->faces[face_index].numstyles || slot >= MAX_LIGHTMAPS) {
        return 255;
    }
    return (int)bsp->faces[face_index].styles[slot];
#else
    (void)bsp; (void)face_index; (void)slot;
    return 255;
#endif
}

/* =========================================================================
 * Unified 4-format Lightgrid sampling
 * ========================================================================= */

static const rlit_lg_cell_t *rlit_lg_lookup_cell(const rlit_lg_subgrid_t *sg, const uint32_t pt[3])
{
    uint32_t node = sg->rootnode;
    uint32_t steps = 0;
    while (node != 0xFFFFFFFFu && steps++ <= sg->numnodes) {
        if (node & (1u << 31)) {
            uint32_t lidx = node & ~(1u << 31);
            if (lidx >= sg->numleafs) return NULL;
            const rlit_lg_leaf_t *leaf = &sg->leafs[lidx];
            if (pt[0] < leaf->mins[0] || pt[1] < leaf->mins[1] || pt[2] < leaf->mins[2]) {
                return NULL;
            }
            uint32_t rx = pt[0] - leaf->mins[0];
            uint32_t ry = pt[1] - leaf->mins[1];
            uint32_t rz = pt[2] - leaf->mins[2];
            if (rx >= leaf->size[0] || ry >= leaf->size[1] || rz >= leaf->size[2]) {
                return NULL;
            }
            uint32_t idx = leaf->first_cell + ((rz * leaf->size[1] + ry) * leaf->size[0] + rx);
            if (idx >= sg->numcells) return NULL;
            return &sg->cells[idx];
        }
        if (node >= sg->numnodes) return NULL;
        const uint32_t *mid = &sg->node_points[node * 3u];
        uint32_t child = 0;
        if (pt[0] >= mid[0]) child |= 4u;
        if (pt[1] >= mid[1]) child |= 2u;
        if (pt[2] >= mid[2]) child |= 1u;
        node = sg->node_children[node * 8u + child];
    }
    return NULL;
}

static bool rlit_sample_subgrid(const rlit_lg_subgrid_t *sg, bool is_directional,
                                const vec3_t origin,
                                const float *style_weights, int num_style_weights,
                                float lg_scale, float lg_ambient_scale,
                                vec3_t out_ambient, vec3_t out_dir, float out_cube[6][3])
{
    vec3_t pt;
    uint32_t pi[3], pn[3];
    for (int a = 0; a < 3; a++) {
        pt[a] = (origin[a] - sg->mins[a]) * sg->inv_step[a];
        if (!isfinite(pt[a]) || sg->size[a] == 0 ||
            pt[a] < 0.0f || pt[a] > (float)(sg->size[a] - 1u)) {
            return false;
        }
        pi[a] = (uint32_t)floorf(pt[a]);
        pn[a] = min(pi[a] + 1u, sg->size[a] - 1u);
    }

    vec3_t corner_amb[8];
    float  corner_cube[8][6][3];
    vec3_t avg_amb = { 0, 0, 0 };
    float  avg_cube[6][3];
    memset(avg_cube, 0, sizeof(avg_cube));

    int mask = 0;
    int valid_cnt = 0;

    for (int i = 0; i < 8; i++) {
        uint32_t p[3] = {
            (i & 1) ? pn[0] : pi[0],
            (i & 2) ? pn[1] : pi[1],
            (i & 4) ? pn[2] : pi[2],
        };
        const rlit_lg_cell_t *cell = rlit_lg_lookup_cell(sg, p);
        if (!cell || cell->stylecount == 0xFFu) {
            continue;
        }

        VectorClear(corner_amb[i]);
        memset(corner_cube[i], 0, sizeof(corner_cube[i]));

        for (uint8_t s = 0; s < cell->stylecount; s++) {
            uint32_t sidx = cell->first_sample + s;
            if (sidx >= sg->numsamples) break;
            const rlit_lg_sample_t *smp = &sg->samples[sidx];
            float w = 1.0f;
            if (style_weights && smp->style < (uint32_t)num_style_weights) {
                w = style_weights[smp->style];
            }
            VectorMA(corner_amb[i], w, smp->rgb, corner_amb[i]);
            if (is_directional) {
                for (int side = 0; side < 6; side++) {
                    VectorMA(corner_cube[i][side], w, smp->cube[side], corner_cube[i][side]);
                }
            }
        }

        mask |= (1 << i);
        valid_cnt++;
        VectorAdd(avg_amb, corner_amb[i], avg_amb);
        if (is_directional) {
            for (int side = 0; side < 6; side++) {
                VectorAdd(avg_cube[side], corner_cube[i][side], avg_cube[side]);
            }
        }
    }

    if (mask == 0) {
        return false;
    }

    if (mask != 255) {
        float inv = 1.0f / (float)valid_cnt;
        VectorScale(avg_amb, inv, avg_amb);
        if (is_directional) {
            for (int side = 0; side < 6; side++) {
                VectorScale(avg_cube[side], inv, avg_cube[side]);
            }
        }
        for (int i = 0; i < 8; i++) {
            if (!(mask & (1 << i))) {
                VectorCopy(avg_amb, corner_amb[i]);
                if (is_directional) {
                    memcpy(corner_cube[i], avg_cube, sizeof(avg_cube));
                }
            }
        }
    }

    float fx = pt[0] - (float)pi[0];
    float fy = pt[1] - (float)pi[1];
    float fz = pt[2] - (float)pi[2];
    float bx = 1.0f - fx, by = 1.0f - fy, bz = 1.0f - fz;

    /* Trilinear interpolation for ambient */
    vec3_t lx[4], ly[2], res_amb;
    LerpVector2(corner_amb[0], corner_amb[1], bx, fx, lx[0]);
    LerpVector2(corner_amb[2], corner_amb[3], bx, fx, lx[1]);
    LerpVector2(corner_amb[4], corner_amb[5], bx, fx, lx[2]);
    LerpVector2(corner_amb[6], corner_amb[7], bx, fx, lx[3]);
    LerpVector2(lx[0], lx[1], by, fy, ly[0]);
    LerpVector2(lx[2], lx[3], by, fy, ly[1]);
    LerpVector2(ly[0], ly[1], bz, fz, res_amb);

    float total_amb_scale = lg_scale * lg_ambient_scale;
    VectorScale(res_amb, total_amb_scale, out_ambient);

    float res_cube[6][3];
    if (is_directional) {
        for (int side = 0; side < 6; side++) {
            LerpVector2(corner_cube[0][side], corner_cube[1][side], bx, fx, lx[0]);
            LerpVector2(corner_cube[2][side], corner_cube[3][side], bx, fx, lx[1]);
            LerpVector2(corner_cube[4][side], corner_cube[5][side], bx, fx, lx[2]);
            LerpVector2(corner_cube[6][side], corner_cube[7][side], bx, fx, lx[3]);
            LerpVector2(lx[0], lx[1], by, fy, ly[0]);
            LerpVector2(lx[2], lx[3], by, fy, ly[1]);
            LerpVector2(ly[0], ly[1], bz, fz, res_cube[side]);
            VectorScale(res_cube[side], lg_scale, res_cube[side]);
        }
    } else {
        for (int side = 0; side < 6; side++) {
            VectorCopy(out_ambient, res_cube[side]);
        }
    }

    if (out_cube) {
        memcpy(out_cube, res_cube, sizeof(res_cube));
    }

    if (out_dir) {
        if (is_directional) {
            /* +X, -X, +Y, -Y, +Z, -Z luminance gradient gives dominant incoming direction */
            float lum[6];
            for (int s = 0; s < 6; s++) {
                lum[s] = 0.2126f * res_cube[s][0] + 0.7152f * res_cube[s][1] + 0.0722f * res_cube[s][2];
            }
            vec3_t dir = { lum[0] - lum[1], lum[2] - lum[3], lum[4] - lum[5] };
            if (VectorNormalize(dir) < 1e-4f) {
                VectorSet(dir, 0.0f, 0.0f, 1.0f);
            }
            VectorCopy(dir, out_dir);
        } else {
            VectorSet(out_dir, 0.0f, 0.0f, 1.0f);
        }
    }

    return true;
}

bool RLIT_SampleLightgrid(const bsp_relight_t *rl,
                          const vec3_t origin,
                          const float *style_weights, int num_style_weights,
                          vec3_t out_ambient,
                          vec3_t out_dir,
                          float out_cube[6][3])
{
    if (!rl || !origin || !out_ambient || rl->lightgrid.type == RLIT_LG_NONE ||
        rl->lightgrid.num_subgrids == 0) {
        return false;
    }

    float lg_scale = 1.0f;
    float lg_amb   = 1.0f;
    if (rlit_cfg.use_color_pipeline && rl->color_pipeline.present) {
        lg_scale = rl->color_pipeline.lightgrid_scale;
        lg_amb   = rl->color_pipeline.lightgrid_ambient_scale;
    }

    /* Choose highest-resolution (smallest voxel volume) subgrid containing origin */
    int best_idx = -1;
    float best_vol = 1e30f;

    for (uint32_t i = 0; i < rl->lightgrid.num_subgrids; i++) {
        const rlit_lg_subgrid_t *sg = &rl->lightgrid.subgrids[i];
        bool inside = true;
        for (int a = 0; a < 3; a++) {
            float p = (origin[a] - sg->mins[a]) * sg->inv_step[a];
            if (!isfinite(p) || p < 0.0f || p > (float)(sg->size[a] - 1u)) {
                inside = false;
                break;
            }
        }
        if (!inside) continue;
        float vol = sg->step[0] * sg->step[1] * sg->step[2];
        if (vol < best_vol) {
            best_vol = vol;
            best_idx = (int)i;
        }
    }

    if (best_idx >= 0) {
        if (rlit_sample_subgrid(&rl->lightgrid.subgrids[best_idx], rl->lightgrid.is_directional,
                                origin, style_weights, num_style_weights,
                                lg_scale, lg_amb, out_ambient, out_dir, out_cube)) {
            return true;
        }
    }

    /* Fallback: try any other containing subgrid in case the finest one was occluded */
    for (uint32_t i = 0; i < rl->lightgrid.num_subgrids; i++) {
        if ((int)i == best_idx) continue;
        if (rlit_sample_subgrid(&rl->lightgrid.subgrids[i], rl->lightgrid.is_directional,
                                origin, style_weights, num_style_weights,
                                lg_scale, lg_amb, out_ambient, out_dir, out_cube)) {
            return true;
        }
    }

    return false;
}

bool RLIT_SampleReflectionProbes(const bsp_relight_t *rl,
                                 const vec3_t origin,
                                 vec3_t out_irradiance_rgb,
                                 const rlit_reflection_probe_t **out_primary)
{
    if (out_primary) *out_primary = NULL;
    if (!rl || !origin || !out_irradiance_rgb || !rl->has_reflection_probes ||
        rl->num_reflection_probes == 0) {
        return false;
    }

    int best_prio = INT_MIN;
    float total_w = 0.0f;
    vec3_t accum = { 0.0f, 0.0f, 0.0f };
    const rlit_reflection_probe_t *primary = NULL;
    float primary_w = -1.0f;

    /* Single-pass priority selection with squared-distance reject before sqrtf */
    for (uint32_t i = 0; i < rl->num_reflection_probes; i++) {
        const rlit_reflection_probe_t *rp = &rl->reflection_probes[i];
        if (!rp->has_irradiance || rp->radius <= 0.0f || rp->priority < best_prio) {
            continue;
        }
        vec3_t diff;
        VectorSubtract(origin, rp->origin, diff);
        float r2 = rp->radius * rp->radius;
        float d2 = DotProduct(diff, diff);
        if (d2 > r2) {
            continue;
        }
        if (rp->priority > best_prio) {
            best_prio = rp->priority;
            VectorClear(accum);
            total_w = 0.0f;
            primary = NULL;
            primary_w = -1.0f;
        }
        float d = sqrtf(d2);
        float w = 1.0f - (d / rp->radius);
        w = max(w * w, 0.001f);
        VectorMA(accum, w, rp->irradiance_rgb, accum);
        total_w += w;
        if (w > primary_w) {
            primary_w = w;
            primary = rp;
        }
    }

    if (total_w <= 0.0f) {
        return false;
    }

    VectorScale(accum, 1.0f / total_w, out_irradiance_rgb);
    if (out_primary) *out_primary = primary;
    return true;
}

const rlit_surface_mat_t *RLIT_FindSurfaceMaterial(const bsp_relight_t *rl, const char *texname)
{
    if (!rl || !texname || !*texname || !rl->surface_materials) {
        return NULL;
    }
    for (uint32_t i = 0; i < rl->num_surface_materials; i++) {
        if (Q_stricmp(rl->surface_materials[i].name, texname) == 0) {
            return &rl->surface_materials[i];
        }
    }
    return NULL;
}

const rlit_mover_override_t *RLIT_FindMoverOverride(const bsp_relight_t *rl, int model_index)
{
    if (!rl || model_index < 0 || !rl->movers) {
        return NULL;
    }
    for (uint32_t i = 0; i < rl->num_movers; i++) {
        if (rl->movers[i].model_index == model_index) {
            return &rl->movers[i];
        }
    }
    return NULL;
}

const rlit_model_override_t *RLIT_FindModelOverride(const bsp_relight_t *rl, int model_index)
{
    if (!rl || model_index < 0 || !rl->models) {
        return NULL;
    }
    for (uint32_t i = 0; i < rl->num_models; i++) {
        if (rl->models[i].model_index == model_index) {
            return &rl->models[i];
        }
    }
    return NULL;
}

/* =========================================================================
 * VFS discovery, verification command, cleanup, and diagnostics
 * ========================================================================= */

void RLIT_Free(bsp_relight_t *rl)
{
    if (!rl) {
        return;
    }
    Z_Free(rl->direct_rgb);
    Z_Free(rl->direct_hdr);
    Z_Free(rl->indirect_rgb);
    Z_Free(rl->indirect_hdr);
    Z_Free(rl->deluxemap);
    Z_Free(rl->face_info);
    Z_Free(rl->face_styles);
    Z_Free(rl->tangent_indices);
    Z_Free(rl->bitangent_indices);
    rlit_free_lightgrid(&rl->lightgrid);
    Z_Free(rl->lightstyles);
    Z_Free(rl->lights);
    Z_Free(rl->models);
    Z_Free(rl->lighting_entities);
    Z_Free(rl->surface_materials);
    Z_Free(rl->movers);
    Z_Free(rl->reflection_probes);
    Z_Free(rl->lighting_settings_json);
    Z_Free(rl);
}

static void rlit_strip_bsp_ext(const char *bsp_name, char *stem, size_t stem_sz)
{
    Q_strlcpy(stem, bsp_name ? bsp_name : "", stem_sz);
    size_t len = strlen(stem);
    if (len > 4 && Q_stricmp(stem + len - 4, ".bsp") == 0) {
        stem[len - 4] = '\0';
    }
}

bool RLIT_TryLoadForBsp(bsp_t *bsp, const char *bsp_name,
                        const byte *raw_bsp, size_t raw_bsp_len,
                        bool is_hexen2)
{
    if (!rlit_cfg.enabled || !bsp || !bsp_name || !raw_bsp || raw_bsp_len == 0) {
        return false;
    }

    /* Fast O(searchpaths) check: skip probing when no .relight files exist in VFS. */
    if (!FS_HasAnyFileWithExt(FS_EXT_BIT_RELIGHT, 0)) {
        return false;
    }

    char stem[MAX_QPATH];
    rlit_strip_bsp_ext(bsp_name, stem, sizeof(stem));
    if (!stem[0]) {
        return false;
    }

    char candidates[3][MAX_QPATH];
    int num_candidates = 0;

    if (rlit_cfg.variant[0]) {
        Q_snprintf(candidates[num_candidates++], sizeof(candidates[0]),
                   "%s.%s.relight", stem, rlit_cfg.variant);
        Q_snprintf(candidates[num_candidates++], sizeof(candidates[0]),
                   "%s_%s.relight", stem, rlit_cfg.variant);
    }
    Q_snprintf(candidates[num_candidates++], sizeof(candidates[0]), "%s.relight", stem);

    byte *rl_buf = NULL;
    int rl_len = -1;
    const char *chosen_path = NULL;

    for (int i = 0; i < num_candidates; i++) {
        rl_len = FS_LoadFile(candidates[i], (void **)&rl_buf);
        if (rl_len > 0 && rl_buf) {
            chosen_path = candidates[i];
            break;
        }
        if (rl_buf) {
            FS_FreeFile(rl_buf);
            rl_buf = NULL;
        }
    }

    if (!chosen_path || !rl_buf || rl_len <= 0) {
        return false;
    }

    /* Parse and validate .relight before spending SHA-256/CRC32 work hashing the BSP. */
    char err[256] = "";
    rlit_parsed_file_t parsed;
    if (!RLIT_ParseBytes(rl_buf, (size_t)rl_len, &parsed, err, sizeof(err))) {
        Com_WPrintf("RLIT: rejected '%s': %s\n", chosen_path, err);
        FS_FreeFile(rl_buf);
        return false;
    }
    FS_FreeFile(rl_buf);

    rlit_bsp_info_t bsp_info;
    if (!RLIT_InspectRawBsp(raw_bsp, raw_bsp_len, is_hexen2, &bsp_info, err, sizeof(err))) {
        Com_WPrintf("RLIT: cannot inspect BSP '%s' for '%s': %s\n", bsp_name, chosen_path, err);
        RLIT_FreeParsed(&parsed);
        return false;
    }

    if (!RLIT_VerifyAgainstBsp(&parsed, &bsp_info, rlit_cfg.verify_mode, err, sizeof(err))) {
        Com_WPrintf("RLIT: verification failed for '%s' against '%s': %s\n",
                    chosen_path, bsp_name, err);
        RLIT_FreeParsed(&parsed);
        return false;
    }

    bsp_relight_t *rl = RLIT_ApplyToBsp(bsp, &parsed, &bsp_info, chosen_path,
                                        rlit_cfg.verify_mode, err, sizeof(err));
    RLIT_FreeParsed(&parsed);
    if (!rl) {
        Com_WPrintf("RLIT: failed to apply '%s': %s\n", chosen_path, err);
        return false;
    }

    Com_Printf("RLIT: loaded '%s' (v%u.%u, creator='%s', family=%s, mode=%s%s, lumps=[%s])\n",
               rl->source_path, rl->version_major, rl->version_minor,
               rl->creator[0] ? rl->creator : "unknown",
               RLIT_BspFamilyName(rl->bsp_family),
               rl->verify_mode == RLIT_VERIFY_STRICT ? "strict" : "geom",
               rl->geom_only_match ? "/geom-match" : "",
               rl->loaded_lumps);
    return true;
}

bool RLIT_CheckFiles(const char *bsp_path, const char *relight_path,
                     rlit_verify_mode_t mode, bool is_hexen2,
                     char *report, size_t report_sz)
{
    if (!bsp_path || !*bsp_path) {
        rlit_set_err(report, report_sz, "usage: relightcheck <map.bsp> [map.relight] [strict|geom]");
        return false;
    }

    char auto_rl[MAX_QPATH];
    if (!relight_path || !*relight_path) {
        char stem[MAX_QPATH];
        rlit_strip_bsp_ext(bsp_path, stem, sizeof(stem));
        Q_snprintf(auto_rl, sizeof(auto_rl), "%s.relight", stem);
        relight_path = auto_rl;
    }

    byte *bsp_buf = NULL;
    int bsp_len = FS_LoadFile(bsp_path, (void **)&bsp_buf);
    if (bsp_len <= 0 || !bsp_buf) {
        if (bsp_buf)
            FS_FreeFile(bsp_buf);
        rlit_set_err(report, report_sz, "could not load BSP '%s'", bsp_path);
        return false;
    }

    byte *rl_buf = NULL;
    int rl_len = FS_LoadFile(relight_path, (void **)&rl_buf);
    if (rl_len <= 0 || !rl_buf) {
        if (rl_buf)
            FS_FreeFile(rl_buf);
        FS_FreeFile(bsp_buf);
        rlit_set_err(report, report_sz, "could not load RLIT '%s'", relight_path);
        return false;
    }

    char err[256] = "";
    rlit_bsp_info_t info;
    if (!RLIT_InspectRawBsp(bsp_buf, (size_t)bsp_len, is_hexen2, &info, err, sizeof(err))) {
        FS_FreeFile(bsp_buf);
        FS_FreeFile(rl_buf);
        rlit_set_err(report, report_sz, "BSP inspect failed: %s", err);
        return false;
    }
    FS_FreeFile(bsp_buf);

    rlit_parsed_file_t parsed;
    if (!RLIT_ParseBytes(rl_buf, (size_t)rl_len, &parsed, err, sizeof(err))) {
        FS_FreeFile(rl_buf);
        rlit_set_err(report, report_sz, "RLIT parse failed: %s", err);
        return false;
    }
    FS_FreeFile(rl_buf);

    bool ok = RLIT_VerifyAgainstBsp(&parsed, &info, mode, err, sizeof(err));
    if (!ok) {
        rlit_set_err(report, report_sz, "RLIT verify failed: %s", err);
        RLIT_FreeParsed(&parsed);
        return false;
    }

    char geom_hex[65];
    RLIT_HexFormat(parsed.header.geom_sha256, 32, geom_hex, sizeof(geom_hex));
    rlit_set_err(report, report_sz,
                 "OK: '%s' matches '%s' (RLIT v%u.%u, creator='%s', family=%s, mode=%s, %u lumps, geom=%.16s...)",
                 relight_path, bsp_path,
                 parsed.header.version_major, parsed.header.version_minor,
                 parsed.header.creator, RLIT_BspFamilyName(parsed.header.bsp_family),
                 mode == RLIT_VERIFY_STRICT ? "strict" : "geom",
                 parsed.num_lumps, geom_hex);
    RLIT_FreeParsed(&parsed);
    return true;
}

void RLIT_PrintSummary(const bsp_t *bsp)
{
    if (!bsp || !bsp->relight) {
        Com_Printf("RLIT     : none\n");
        return;
    }
    const bsp_relight_t *rl = bsp->relight;
    char sha_hex[65], geom_hex[65];
    RLIT_HexFormat(rl->bsp_sha256, 32, sha_hex, sizeof(sha_hex));
    RLIT_HexFormat(rl->geom_sha256, 32, geom_hex, sizeof(geom_hex));

    Com_Printf("RLIT     : %s (v%u.%u, creator='%s', family=%s, verify=%s%s)\n",
               rl->source_path, rl->version_major, rl->version_minor,
               rl->creator, RLIT_BspFamilyName(rl->bsp_family),
               rl->verify_mode == RLIT_VERIFY_STRICT ? "strict" : "geom",
               rl->geom_only_match ? ", geom-only" : "");
    Com_Printf("  Lumps  : %s\n", rl->loaded_lumps[0] ? rl->loaded_lumps : "(none)");
    Com_Printf("  SHA256 : bsp=%.16s... geom=%.16s...\n", sha_hex, geom_hex);

    if (rl->metadata.present) {
        Com_Printf("  Meta   : title='%s' variant='%s' author='%s'\n",
                   rl->metadata.title, rl->metadata.variant, rl->metadata.author);
    }
    if (rl->lightgrid.type != RLIT_LG_NONE) {
        static const char *const lg_names[] = { "none", "octree-ldr", "octree-hdr", "cube-ldr", "cube-hdr" };
        Com_Printf("  LGrid  : %s (%u subgrid(s))\n",
                   lg_names[rl->lightgrid.type], rl->lightgrid.num_subgrids);
    }
    if (rl->has_entity_lights) {
        Com_Printf("  Lights : %u light(s), %u model override(s)\n", rl->num_lights, rl->num_models);
    }
    if (rl->has_lightstyles) {
        Com_Printf("  Styles : %u entries (preserved=%d, >4-per-face=%d)\n",
                   rl->num_lightstyles, rl->preserved_bsp_styles ? 1 : 0,
                   rl->any_face_exceeds_4_styles ? 1 : 0);
    }
    if (rl->color_pipeline.present) {
        Com_Printf("  Color  : %s exposure=%.2f whitepoint=%.2f tonemap=%s lg_scale=%.2f\n",
                   rl->color_pipeline.is_srgb ? "srgb" : "linear",
                   rl->color_pipeline.exposure, rl->color_pipeline.whitepoint,
                   rl->color_pipeline.sdr_tonemap, rl->color_pipeline.lightgrid_scale);
    }
    if (rl->atmosphere.present) {
        Com_Printf("  Atmos  : sky='%s' fog=%d hfog=%d sun=%d\n",
                   rl->atmosphere.skybox, rl->atmosphere.has_fog ? 1 : 0,
                   rl->atmosphere.has_height_fog ? 1 : 0, rl->atmosphere.has_sun ? 1 : 0);
    }
    if (rl->has_surface_materials || rl->has_reflection_probes) {
        Com_Printf("  Extra  : %u surface material(s), %u mover(s), %u reflection probe(s)\n",
                   rl->num_surface_materials, rl->num_movers, rl->num_reflection_probes);
    }
}
