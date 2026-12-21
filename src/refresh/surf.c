/*
Copyright (C) 2003-2006 Andrey Nazarov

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
 * gl_surf.c -- surface post-processing code
 *
 */
#include "gl.h"
#include "renderer/decals.h"
#include "common/game_profile.h"
#include "common/jobs.h"
#include "common/relight.h"
#include "format/heretic2.h"
#include "q1/q1_bsp.h"
#include "q1/q1_client.h"
#include "renderer/hdr_params.h"
#include "renderer/asset_residency.h"
#include "renderer/image_codec.h"
#include "renderer/liquids.h"
#include "renderer/map_lights.h"
#include "renderer/material.h"

lightmap_builder_t lm;
static bool gl_lm_cached_relight_indirect;
static uint32_t gl_lm_cached_sky_gen;
static bool gl_hiz_programs_attempted;
#define LM_MAX_TOTAL_BYTES (64u * 1024u * 1024u)

/*
=============================================================================

PERF-08: GPU COMPUTE LIGHTMAP COMPOSITION (r_gpu_lightstyles 1, rollback 0)

=============================================================================
*/

typedef struct {
    uint32_t atlas_x;
    uint32_t atlas_y;
    uint32_t width;
    uint32_t height;
    uint32_t luxel_offset;
    uint32_t num_styles_flags; /* bits 0..7 = numstyles, bit 31 = is_hdr_rgb9e5 */
    uint32_t packed_styles;    /* styles[0..3] packed 8 bits each */
    uint32_t page_index;
} gl_gpu_lm_face_t;

typedef struct {
    float    weights[MAX_LIGHTSTYLES];
    int32_t  shift;
    int32_t  cap;
    float    scale;
    uint32_t num_tiles;
} gl_gpu_lm_params_t;

typedef struct {
    GLuint            program_ldr;
    GLuint            program_hdr;
    GLint             loc_tile_base_ldr;
    GLint             loc_tile_base_hdr;
    bool              program_ldr_attempted;
    bool              program_hdr_attempted;

    GLuint            face_ssbo;
    GLuint            luxel_ssbo;
    GLuint            tile_ssbo[GL_RING_FRAMES];
    size_t            tile_ssbo_cap[GL_RING_FRAMES];
    GLuint            params_ssbo[GL_RING_FRAMES];
    uint32_t          ring_cursor;

    gl_gpu_lm_face_t *faces;
    mface_t         **face_ptrs;
    uint32_t          num_faces;
    uint32_t         *animated_indices;
    uint32_t          num_animated;

    uint32_t         *tile_scratch; /* pairs of uint32_t: (face_idx, (tx<<16)|ty) */
    size_t            tile_scratch_cap;

    float             cached_styles[MAX_LIGHTSTYLES];
    bool              cached_styles_valid;
    int               cached_shift;
    int               cached_cap;
    float             cached_scale;
    bool              active;
    bool              build_attempted;
    bool              is_hdr;
} gl_gpu_lm_state_t;

static gl_gpu_lm_state_t gl_gpu_lm;

static bool GL_GpuLm_HardwareSupported(void)
{
    const uint32_t req = QGL_CAP_COMPUTE_SHADER | QGL_CAP_SHADER_STORAGE | QGL_CAP_IMAGE_LOAD_STORE;
    return !gl_config.ver_es &&
           gl_config.ver_gl >= QGL_VER(4, 3) &&
           gl_static.use_shaders &&
           gl_backend && gl_backend->use_per_pixel_lighting &&
           gl_backend->use_per_pixel_lighting() &&
           (gl_config.caps & req) == req &&
           qglDispatchCompute && qglMemoryBarrier && qglBindImageTexture;
}

static GLuint GL_GpuLm_CompileProgram(bool is_hdr)
{
    static const char *const src_ldr =
        "#version 430 core\n"
        "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
        "struct LmFace {\n"
        "  uint atlas_x; uint atlas_y; uint width; uint height;\n"
        "  uint luxel_offset; uint num_styles_flags; uint packed_styles; uint page_index;\n"
        "};\n"
        "layout(std430, binding = 4) readonly buffer FaceTable { LmFace faces[]; };\n"
        "layout(std430, binding = 5) readonly buffer LuxelData { uint luxels[]; };\n"
        "layout(std430, binding = 6) readonly buffer TileList { uvec2 tiles[]; };\n"
        "layout(std430, binding = 7) readonly buffer StyleParams {\n"
        "  float weights[256]; int shift_val; int cap_val; float sat_scale; uint num_tiles;\n"
        "};\n"
        "uniform int u_tile_base;\n"
        "layout(rgba8, binding = 0) writeonly uniform image2D u_atlas;\n"
        "void main() {\n"
        "  uint tid = uint(u_tile_base) + gl_WorkGroupID.x;\n"
        "  if (tid >= num_tiles) return;\n"
        "  uvec2 tile = tiles[tid];\n"
        "  LmFace f = faces[tile.x];\n"
        "  uint ox = (tile.y >> 16u) * 8u + gl_LocalInvocationID.x;\n"
        "  uint oy = (tile.y & 0xFFFFu) * 8u + gl_LocalInvocationID.y;\n"
        "  if (ox >= f.width || oy >= f.height) return;\n"
        "  uint nstyles = f.num_styles_flags & 0xFFu;\n"
        "  uint stride = f.width * f.height;\n"
        "  uint local_idx = oy * f.width + ox;\n"
        "  vec3 sum = vec3(0.0);\n"
        "  for (uint s = 0u; s < nstyles; ++s) {\n"
        "    uint raw = luxels[f.luxel_offset + s * stride + local_idx];\n"
        "    int r = int(raw & 0xFFu);\n"
        "    int g = int((raw >> 8u) & 0xFFu);\n"
        "    int b = int((raw >> 16u) & 0xFFu);\n"
        "    if (shift_val > 0) {\n"
        "      r <<= shift_val; g <<= shift_val; b <<= shift_val;\n"
        "      if ((r | g | b) > 255) {\n"
        "        int m = max(r, max(g, b));\n"
        "        r = (r * 255) / m; g = (g * 255) / m; b = (b * 255) / m;\n"
        "      }\n"
        "    } else if (shift_val < 0) {\n"
        "      int ns = -shift_val;\n"
        "      r >>= ns; g >>= ns; b >>= ns;\n"
        "    }\n"
        "    if (cap_val < 255) {\n"
        "      r = min(r, cap_val); g = min(g, cap_val); b = min(b, cap_val);\n"
        "    }\n"
        "    uint st = (f.packed_styles >> (s * 8u)) & 0xFFu;\n"
        "    sum += vec3(float(r), float(g), float(b)) * weights[st];\n"
        "  }\n"
        "  sum = max(sum, vec3(0.0));\n"
        "  float mx = max(sum.r, max(sum.g, sum.b));\n"
        "  if (mx > 255.0) sum *= (255.0 / mx);\n"
        "  if (sat_scale != 1.0) {\n"
        "    float y = dot(sum, vec3(0.2126, 0.7152, 0.0722));\n"
        "    sum = mix(vec3(y), sum, sat_scale);\n"
        "  }\n"
        "  float sky_exp = float((f.num_styles_flags >> 16u) & 0xFFu) / 255.0;\n"
        "  if ((f.num_styles_flags & 0x40000000u) != 0u && nstyles > 0u) {\n"
        "    sky_exp = float((luxels[f.luxel_offset + local_idx] >> 24u) & 0xFFu) / 255.0;\n"
        "  }\n"
        "  imageStore(u_atlas, ivec2(int(f.atlas_x + ox), int(f.atlas_y + oy)),\n"
        "             vec4(floor(sum) / 255.0, sky_exp));\n"
        "}\n";

    static const char *const src_hdr =
        "#version 430 core\n"
        "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
        "struct LmFace {\n"
        "  uint atlas_x; uint atlas_y; uint width; uint height;\n"
        "  uint luxel_offset; uint num_styles_flags; uint packed_styles; uint page_index;\n"
        "};\n"
        "layout(std430, binding = 4) readonly buffer FaceTable { LmFace faces[]; };\n"
        "layout(std430, binding = 5) readonly buffer LuxelData { uint luxels[]; };\n"
        "layout(std430, binding = 6) readonly buffer TileList { uvec2 tiles[]; };\n"
        "layout(std430, binding = 7) readonly buffer StyleParams {\n"
        "  float weights[256]; int shift_val; int cap_val; float sat_scale; uint num_tiles;\n"
        "};\n"
        "uniform int u_tile_base;\n"
        "layout(rgba16f, binding = 0) writeonly uniform image2D u_atlas;\n"
        "vec3 decode_rgb9e5(uint p) {\n"
        "  float sc = exp2(float(int((p >> 27u) & 0x1Fu) - 24));\n"
        "  return vec3(float(p & 0x1FFu), float((p >> 9u) & 0x1FFu), float((p >> 18u) & 0x1FFu)) * sc;\n"
        "}\n"
        "void main() {\n"
        "  uint tid = uint(u_tile_base) + gl_WorkGroupID.x;\n"
        "  if (tid >= num_tiles) return;\n"
        "  uvec2 tile = tiles[tid];\n"
        "  LmFace f = faces[tile.x];\n"
        "  uint ox = (tile.y >> 16u) * 8u + gl_LocalInvocationID.x;\n"
        "  uint oy = (tile.y & 0xFFFFu) * 8u + gl_LocalInvocationID.y;\n"
        "  if (ox >= f.width || oy >= f.height) return;\n"
        "  uint nstyles = f.num_styles_flags & 0xFFu;\n"
        "  bool hdr_src = (f.num_styles_flags & 0x80000000u) != 0u;\n"
        "  uint stride = f.width * f.height;\n"
        "  uint local_idx = oy * f.width + ox;\n"
        "  float shift_scale = (shift_val > 0) ? float(1 << shift_val) :\n"
        "                      (shift_val < 0) ? (1.0 / float(1 << (-shift_val))) : 1.0;\n"
        "  vec3 sum = vec3(0.0);\n"
        "  for (uint s = 0u; s < nstyles; ++s) {\n"
        "    uint raw = luxels[f.luxel_offset + s * stride + local_idx];\n"
        "    uint st = (f.packed_styles >> (s * 8u)) & 0xFFu;\n"
        "    if (hdr_src) {\n"
        "      sum += decode_rgb9e5(raw) * (weights[st] * shift_scale);\n"
        "    } else {\n"
        "      int r = int(raw & 0xFFu); int g = int((raw >> 8u) & 0xFFu); int b = int((raw >> 16u) & 0xFFu);\n"
        "      if (shift_val > 0) {\n"
        "        r <<= shift_val; g <<= shift_val; b <<= shift_val;\n"
        "        if ((r | g | b) > 255) {\n"
        "          int m = max(r, max(g, b));\n"
        "          r = (r * 255) / m; g = (g * 255) / m; b = (b * 255) / m;\n"
        "        }\n"
        "      } else if (shift_val < 0) {\n"
        "        int ns = -shift_val; r >>= ns; g >>= ns; b >>= ns;\n"
        "      }\n"
        "      if (cap_val < 255) { r = min(r, cap_val); g = min(g, cap_val); b = min(b, cap_val); }\n"
        "      sum += (vec3(float(r), float(g), float(b)) / 255.0) * weights[st];\n"
        "    }\n"
        "  }\n"
        "  sum = max(sum, vec3(0.0));\n"
        "  if (sat_scale != 1.0) {\n"
        "    float y = dot(sum, vec3(0.2126, 0.7152, 0.0722));\n"
        "    sum = mix(vec3(y), sum, sat_scale);\n"
        "  }\n"
        "  float sky_exp = float((f.num_styles_flags >> 16u) & 0xFFu) / 255.0;\n"
        "  if (!hdr_src && (f.num_styles_flags & 0x40000000u) != 0u && nstyles > 0u) {\n"
        "    sky_exp = float((luxels[f.luxel_offset + local_idx] >> 24u) & 0xFFu) / 255.0;\n"
        "  }\n"
        "  imageStore(u_atlas, ivec2(int(f.atlas_x + ox), int(f.atlas_y + oy)),\n"
        "             vec4(min(sum, vec3(65000.0)), sky_exp));\n"
        "}\n";

    const char *src = is_hdr ? src_hdr : src_ldr;
    const uint64_t aux_id = is_hdr ? UINT64_C(0x4750554C4D484452) : UINT64_C(0x4750554C4D4C4452);
    uint64_t aux_hash = 0;
    GLuint cached = GL_Shader_CacheLoadAux(aux_id, src, strlen(src), &aux_hash);
    if (cached)
        return cached;

    GLuint sh = qglCreateShader(GL_COMPUTE_SHADER);
    if (!sh)
        return 0;
    qglShaderSource(sh, 1, &src, NULL);
    qglCompileShader(sh);
    GLint ok = 0;
    qglGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        qglGetShaderInfoLog(sh, sizeof(log), NULL, log);
        Com_WPrintf("OpenGL: GPU lightmap compute shader compile failed: %s\n", log);
        qglDeleteShader(sh);
        return 0;
    }

    GLuint prog = qglCreateProgram();
    qglAttachShader(prog, sh);
    if ((gl_config.caps & QGL_CAP_PROGRAM_BINARY) && qglProgramParameteri)
        qglProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    qglLinkProgram(prog);
    qglDeleteShader(sh);
    qglGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        qglGetProgramInfoLog(prog, sizeof(log), NULL, log);
        Com_WPrintf("OpenGL: GPU lightmap compute program link failed: %s\n", log);
        qglDeleteProgram(prog);
        return 0;
    }
    GL_Shader_CacheStoreAux(aux_id, aux_hash, prog);
    return prog;
}

static void GL_GpuLm_FreeMapData(void)
{
    if (gl_gpu_lm.face_ssbo) {
        qglDeleteBuffers(1, &gl_gpu_lm.face_ssbo);
        gl_gpu_lm.face_ssbo = 0;
    }
    if (gl_gpu_lm.luxel_ssbo) {
        qglDeleteBuffers(1, &gl_gpu_lm.luxel_ssbo);
        gl_gpu_lm.luxel_ssbo = 0;
    }
    if (gl_gpu_lm.tile_ssbo[0]) {
        qglDeleteBuffers(GL_RING_FRAMES, gl_gpu_lm.tile_ssbo);
        memset(gl_gpu_lm.tile_ssbo, 0, sizeof(gl_gpu_lm.tile_ssbo));
        memset(gl_gpu_lm.tile_ssbo_cap, 0, sizeof(gl_gpu_lm.tile_ssbo_cap));
    }
    if (gl_gpu_lm.params_ssbo[0]) {
        qglDeleteBuffers(GL_RING_FRAMES, gl_gpu_lm.params_ssbo);
        memset(gl_gpu_lm.params_ssbo, 0, sizeof(gl_gpu_lm.params_ssbo));
    }
    gl_gpu_lm.ring_cursor = 0;
    Z_Free(gl_gpu_lm.faces);
    Z_Free(gl_gpu_lm.face_ptrs);
    Z_Free(gl_gpu_lm.animated_indices);
    Z_Free(gl_gpu_lm.tile_scratch);
    gl_gpu_lm.faces = NULL;
    gl_gpu_lm.face_ptrs = NULL;
    gl_gpu_lm.animated_indices = NULL;
    gl_gpu_lm.tile_scratch = NULL;
    gl_gpu_lm.num_faces = 0;
    gl_gpu_lm.num_animated = 0;
    gl_gpu_lm.tile_scratch_cap = 0;
    gl_gpu_lm.cached_styles_valid = false;
    gl_gpu_lm.active = false;
    gl_gpu_lm.build_attempted = false;
}

static bool no_lightmaps(void);

/*
=============================================================================

PERF-09: OPENGL BINDLESS WORLD MDI + GPU COMPUTE CULLING + HI-Z + INSTANCING

=============================================================================
*/

#define GL_HIZ_WIDTH     256
#define GL_HIZ_HEIGHT    128
#define GL_HIZ_MIPS      9

typedef struct {
    uint32_t vis_count;
    uint32_t cmd_count;
    uint32_t face_count;
    uint32_t tri_count;
    uint64_t dlight_bits;
    bool     active;
} gl_world_mdi_pass_t;

static gl_world_mdi_pass_t gl_mdi_pass;

static void GL_WorldMdi_Build(void);

static bool GL_WorldMdi_WantEnabled(void)
{
    if (!r_gl_mdi)
        return false;
    if (r_gl_mdi->integer == 0)
        return false;
    if (r_gl_mdi->integer > 0)
        return true;
    /* Auto (-1): enable GL bindless MDI on discrete Tier 3 GPUs where
     * GL_ARB_bindless_texture + indirect draw outperforms bucketed TMU binds. */
    return gl_config.hw_caps.effective_tier >= R_TIER_GPU_DRIVEN &&
           gl_config.hw_caps.info.gpu_class == R_GPU_CLASS_DISCRETE;
}

static bool GL_WorldMdi_HardwareSupported(void)
{
    const uint32_t req = QGL_CAP_BINDLESS_TEXTURE | QGL_CAP_MULTI_DRAW_INDIRECT |
                         QGL_CAP_SHADER_STORAGE | QGL_CAP_COMPUTE_SHADER;
    return !gl_config.ver_es &&
           gl_config.ver_gl >= QGL_VER(4, 6) &&
           gl_static.use_shaders &&
           !gl_static.world.vertices &&
           gl_static.world.index_buffer != 0 &&
           (gl_config.caps & req) == req &&
           qglGetTextureHandleARB && qglMakeTextureHandleResidentARB &&
           qglMakeTextureHandleNonResidentARB && qglMultiDrawElementsIndirect &&
           qglDispatchCompute && qglMemoryBarrier;
}

static GLuint GL_CompileComputeSource(uint64_t aux_id, const char *src, const char *label)
{
    uint64_t aux_hash = 0;
    GLuint cached = GL_Shader_CacheLoadAux(aux_id, src, strlen(src), &aux_hash);
    if (cached)
        return cached;

    GLuint sh = qglCreateShader(GL_COMPUTE_SHADER);
    if (!sh)
        return 0;
    qglShaderSource(sh, 1, &src, NULL);
    qglCompileShader(sh);
    GLint ok = 0;
    qglGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        qglGetShaderInfoLog(sh, sizeof(log), NULL, log);
        Com_WPrintf("OpenGL: %s compute shader compile failed: %s\n", label, log);
        qglDeleteShader(sh);
        return 0;
    }
    GLuint prog = qglCreateProgram();
    qglAttachShader(prog, sh);
    if ((gl_config.caps & QGL_CAP_PROGRAM_BINARY) && qglProgramParameteri)
        qglProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    qglLinkProgram(prog);
    qglDeleteShader(sh);
    qglGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        qglGetProgramInfoLog(prog, sizeof(log), NULL, log);
        Com_WPrintf("OpenGL: %s compute program link failed: %s\n", label, log);
        qglDeleteProgram(prog);
        return 0;
    }
    GL_Shader_CacheStoreAux(aux_id, aux_hash, prog);
    return prog;
}

static void GL_WorldMdi_EnsurePrograms(void)
{
    if (gl_static.mdi_programs_attempted)
        return;
    gl_static.mdi_programs_attempted = true;

    static const char *const cull_src =
        "#version 430 core\n"
        "layout(local_size_x = 64, local_size_y = 1, local_size_z = 1) in;\n"
        "struct CullSurf {\n"
        "  vec4 bounds_min;\n"
        "  vec4 bounds_max;\n"
        "  vec4 plane;\n"
        "  uint material_index;\n"
        "  uint draw_flags;\n"
        "  int  vertex_offset;\n"
        "  uint batch_id;\n"
        "};\n"
        "layout(std430, binding = 0) readonly buffer CullUniform {\n"
        "  vec4 frustum_planes[6];\n"
        "  mat4 view_proj;\n"
        "  vec4 view_origin;\n"
        "  uint surface_count;\n"
        "  uint hiz_width;\n"
        "  uint hiz_height;\n"
        "  uint hiz_mip_count;\n"
        "};\n"
        "layout(std430, binding = 1) readonly buffer CullSurfaces { CullSurf b_surfs[]; };\n"
        "layout(std430, binding = 4) readonly buffer VisIds { uint b_vis_ids[]; };\n"
        "layout(std430, binding = 5) writeonly buffer IndirectCmds { uint b_cmds[]; };\n"
        "layout(std430, binding = 7) buffer DrawCount { uint b_draw_count[]; };\n"
        "uniform sampler2D u_hiz_depth;\n"
        "void main() {\n"
        "  uint tid = gl_GlobalInvocationID.x;\n"
        "  if (tid >= surface_count) return;\n"
        "  uint idx = b_vis_ids[tid];\n"
        "  CullSurf s = b_surfs[idx];\n"
        "  uint first_index = floatBitsToUint(s.bounds_min.w);\n"
        "  uint index_count = floatBitsToUint(s.bounds_max.w);\n"
        "  bool visible = true;\n"
        "  int cull_mode = int(view_origin.w + 0.5);\n"
        "  uint hiz_mips = hiz_mip_count & 0xFFFFu;\n"
        "  bool compact = (hiz_mip_count & 0x80000000u) != 0u;\n"
        "  if (cull_mode >= 1 && (s.draw_flags & 4u) == 0u) {\n"
        "    if ((s.draw_flags & 1u) != 0u) {\n"
        "      if (dot(view_origin.xyz, s.plane.xyz) - s.plane.w < -0.01)\n"
        "        visible = false;\n"
        "    }\n"
        "    if (visible) {\n"
        "      vec3 bmin = s.bounds_min.xyz;\n"
        "      vec3 bmax = s.bounds_max.xyz;\n"
        "      for (int p = 0; p < 6; ++p) {\n"
        "        vec4 pl = frustum_planes[p];\n"
        "        vec3 pos = mix(bmin, bmax, greaterThan(pl.xyz, vec3(0.0)));\n"
        "        if (dot(pl.xyz, pos) + pl.w < 0.0) { visible = false; break; }\n"
        "      }\n"
        "    }\n"
        "    if (visible && cull_mode >= 2 && hiz_mips > 0u) {\n"
        "      vec3 bmin = s.bounds_min.xyz;\n"
        "      vec3 bmax = s.bounds_max.xyz;\n"
        "      vec3 ndc_min = vec3(1e30);\n"
        "      vec3 ndc_max = vec3(-1e30);\n"
        "      bool valid_proj = true;\n"
        "      for (int c = 0; c < 8; ++c) {\n"
        "        vec3 corner = vec3((c & 1) != 0 ? bmax.x : bmin.x,\n"
        "                           (c & 2) != 0 ? bmax.y : bmin.y,\n"
        "                           (c & 4) != 0 ? bmax.z : bmin.z);\n"
        "        vec4 clip = view_proj * vec4(corner, 1.0);\n"
        "        if (clip.w <= 0.1) { valid_proj = false; break; }\n"
        "        vec3 ndc = clip.xyz / clip.w;\n"
        "        ndc_min = min(ndc_min, ndc);\n"
        "        ndc_max = max(ndc_max, ndc);\n"
        "      }\n"
        "      if (valid_proj && ndc_min.x >= -1.0 && ndc_max.x <= 1.0 &&\n"
        "          ndc_min.y >= -1.0 && ndc_max.y <= 1.0) {\n"
        "        vec2 uv_min = clamp(ndc_min.xy * 0.5 + 0.5, vec2(0.0), vec2(1.0));\n"
        "        vec2 uv_max = clamp(ndc_max.xy * 0.5 + 0.5, vec2(0.0), vec2(1.0));\n"
        "        float min_depth = clamp(ndc_min.z * 0.5 + 0.5, 0.0, 1.0);\n"
        "        vec2 span = (uv_max - uv_min) * vec2(float(hiz_width), float(hiz_height));\n"
        "        float max_span = max(span.x, span.y);\n"
        "        float mip = clamp(ceil(log2(max(max_span, 1.0))), 0.0, float(hiz_mips - 1u));\n"
        "        float z0 = textureLod(u_hiz_depth, vec2(uv_min.x, uv_min.y), mip).r;\n"
        "        float z1 = textureLod(u_hiz_depth, vec2(uv_max.x, uv_min.y), mip).r;\n"
        "        float z2 = textureLod(u_hiz_depth, vec2(uv_min.x, uv_max.y), mip).r;\n"
        "        float z3 = textureLod(u_hiz_depth, vec2(uv_max.x, uv_max.y), mip).r;\n"
        "        float max_z = max(max(z0, z1), max(z2, z3));\n"
        "        if (max_z > 0.0 && max_z < 0.99999 && min_depth > max_z + 0.004)\n"
        "          visible = false;\n"
        "      }\n"
        "    }\n"
        "  }\n"
        "  if (compact) {\n"
        "    if (!visible) return;\n"
        "    uint slot = atomicAdd(b_draw_count[0], 1u);\n"
        "    uint base = slot * 5u;\n"
        "    b_cmds[base + 0u] = index_count;\n"
        "    b_cmds[base + 1u] = 1u;\n"
        "    b_cmds[base + 2u] = first_index;\n"
        "    b_cmds[base + 3u] = uint(s.vertex_offset);\n"
        "    b_cmds[base + 4u] = s.material_index;\n"
        "  } else {\n"
        "    uint base = tid * 5u;\n"
        "    b_cmds[base + 0u] = index_count;\n"
        "    b_cmds[base + 1u] = visible ? 1u : 0u;\n"
        "    b_cmds[base + 2u] = first_index;\n"
        "    b_cmds[base + 3u] = uint(s.vertex_offset);\n"
        "    b_cmds[base + 4u] = s.material_index;\n"
        "  }\n"
        "}\n";

    gl_static.mdi_cull_program = GL_CompileComputeSource(UINT64_C(0x4D444943554C4C31), cull_src, "MDI cull");
    if (gl_static.mdi_cull_program) {
        qglUseProgram(gl_static.mdi_cull_program);
        GLint loc = qglGetUniformLocation(gl_static.mdi_cull_program, "u_hiz_depth");
        if (loc != -1)
            qglUniform1i(loc, 0);
    }
    GL_RestoreShaderProgram();
}

static void GL_WorldMdi_EnsureHiZPrograms(void)
{
    if (gl_hiz_programs_attempted)
        return;
    gl_hiz_programs_attempted = true;

    if (!((gl_config.caps & QGL_CAP_IMAGE_LOAD_STORE) && qglBindImageTexture))
        return;

    static const char *const hiz_build_src =
        "#version 430 core\n"
        "layout(local_size_x = 16, local_size_y = 16, local_size_z = 1) in;\n"
        "uniform sampler2D u_src_depth;\n"
        "layout(r32f, binding = 0) writeonly uniform image2D u_mip0;\n"
        "layout(r32f, binding = 1) writeonly uniform image2D u_mip1;\n"
        "layout(r32f, binding = 2) writeonly uniform image2D u_mip2;\n"
        "layout(r32f, binding = 3) writeonly uniform image2D u_mip3;\n"
        "layout(r32f, binding = 4) writeonly uniform image2D u_mip4;\n"
        "shared float s_z[16][16];\n"
        "void main() {\n"
        "  ivec2 dst_size = imageSize(u_mip0);\n"
        "  ivec2 gid = ivec2(gl_GlobalInvocationID.xy);\n"
        "  uint lx = gl_LocalInvocationID.x;\n"
        "  uint ly = gl_LocalInvocationID.y;\n"
        "  float max_z = 0.0;\n"
        "  if (gid.x < dst_size.x && gid.y < dst_size.y) {\n"
        "    ivec2 src_size = textureSize(u_src_depth, 0);\n"
        "    vec2 scale = vec2(src_size) / vec2(dst_size);\n"
        "    ivec2 s0 = clamp(ivec2(floor(vec2(gid) * scale)), ivec2(0), src_size - ivec2(1));\n"
        "    ivec2 s1 = clamp(ivec2(ceil(vec2(gid + ivec2(1)) * scale)) - ivec2(1), s0, src_size - ivec2(1));\n"
        "    for (int y = s0.y; y <= s1.y; ++y) {\n"
        "      for (int x = s0.x; x <= s1.x; ++x) {\n"
        "        max_z = max(max_z, texelFetch(u_src_depth, ivec2(x, y), 0).r);\n"
        "      }\n"
        "    }\n"
        "    imageStore(u_mip0, gid, vec4(max_z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  s_z[ly][lx] = max_z;\n"
        "  barrier();\n"
        "  if ((lx & 1u) == 0u && (ly & 1u) == 0u) {\n"
        "    float z = max(max(s_z[ly][lx], s_z[ly][lx + 1u]),\n"
        "                  max(s_z[ly + 1u][lx], s_z[ly + 1u][lx + 1u]));\n"
        "    s_z[ly][lx] = z;\n"
        "    imageStore(u_mip1, gid >> 1, vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  barrier();\n"
        "  if ((lx & 3u) == 0u && (ly & 3u) == 0u) {\n"
        "    float z = max(max(s_z[ly][lx], s_z[ly][lx + 2u]),\n"
        "                  max(s_z[ly + 2u][lx], s_z[ly + 2u][lx + 2u]));\n"
        "    s_z[ly][lx] = z;\n"
        "    imageStore(u_mip2, gid >> 2, vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  barrier();\n"
        "  if ((lx & 7u) == 0u && (ly & 7u) == 0u) {\n"
        "    float z = max(max(s_z[ly][lx], s_z[ly][lx + 4u]),\n"
        "                  max(s_z[ly + 4u][lx], s_z[ly + 4u][lx + 4u]));\n"
        "    s_z[ly][lx] = z;\n"
        "    imageStore(u_mip3, gid >> 3, vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  barrier();\n"
        "  if (lx == 0u && ly == 0u) {\n"
        "    float z = max(max(s_z[0][0], s_z[0][8]),\n"
        "                  max(s_z[8][0], s_z[8][8]));\n"
        "    imageStore(u_mip4, ivec2(gl_WorkGroupID.xy), vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "}\n";

    static const char *const hiz_mip_src =
        "#version 430 core\n"
        "layout(local_size_x = 16, local_size_y = 8, local_size_z = 1) in;\n"
        "layout(r32f, binding = 0) readonly uniform image2D u_mip4;\n"
        "layout(r32f, binding = 1) writeonly uniform image2D u_mip5;\n"
        "layout(r32f, binding = 2) writeonly uniform image2D u_mip6;\n"
        "layout(r32f, binding = 3) writeonly uniform image2D u_mip7;\n"
        "layout(r32f, binding = 4) writeonly uniform image2D u_mip8;\n"
        "shared float s_z[8][16];\n"
        "void main() {\n"
        "  uint lx = gl_LocalInvocationID.x;\n"
        "  uint ly = gl_LocalInvocationID.y;\n"
        "  s_z[ly][lx] = imageLoad(u_mip4, ivec2(lx, ly)).r;\n"
        "  barrier();\n"
        "  if ((lx & 1u) == 0u && (ly & 1u) == 0u) {\n"
        "    float z = max(max(s_z[ly][lx], s_z[ly][lx + 1u]),\n"
        "                  max(s_z[ly + 1u][lx], s_z[ly + 1u][lx + 1u]));\n"
        "    s_z[ly][lx] = z;\n"
        "    imageStore(u_mip5, ivec2(lx >> 1u, ly >> 1u), vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  barrier();\n"
        "  if ((lx & 3u) == 0u && (ly & 3u) == 0u) {\n"
        "    float z = max(max(s_z[ly][lx], s_z[ly][lx + 2u]),\n"
        "                  max(s_z[ly + 2u][lx], s_z[ly + 2u][lx + 2u]));\n"
        "    s_z[ly][lx] = z;\n"
        "    imageStore(u_mip6, ivec2(lx >> 2u, ly >> 2u), vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  barrier();\n"
        "  if ((lx & 7u) == 0u && ly == 0u) {\n"
        "    float z = max(max(s_z[0][lx], s_z[0][lx + 4u]),\n"
        "                  max(s_z[4][lx], s_z[4][lx + 4u]));\n"
        "    s_z[0][lx] = z;\n"
        "    imageStore(u_mip7, ivec2(lx >> 3u, 0), vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "  barrier();\n"
        "  if (lx == 0u && ly == 0u) {\n"
        "    float z = max(s_z[0][0], s_z[0][8]);\n"
        "    imageStore(u_mip8, ivec2(0, 0), vec4(z, 0.0, 0.0, 1.0));\n"
        "  }\n"
        "}\n";

    gl_static.hiz_build_program = GL_CompileComputeSource(UINT64_C(0x48495A4255494C44), hiz_build_src, "Hi-Z build");
    if (gl_static.hiz_build_program) {
        qglUseProgram(gl_static.hiz_build_program);
        GLint loc = qglGetUniformLocation(gl_static.hiz_build_program, "u_src_depth");
        if (loc != -1)
            qglUniform1i(loc, 0);
    }
    gl_static.hiz_mip_program = GL_CompileComputeSource(UINT64_C(0x48495A4D49505331), hiz_mip_src, "Hi-Z mip");
    GL_RestoreShaderProgram();
}

typedef struct {
    GLuint64 *keys;
    uint32_t  mask;
} mdi_handle_set_t;

static GLuint64 GL_WorldMdi_MakeResident(GLuint texnum,
                                         GLuint64 **handles_arr,
                                         uint32_t *num_handles,
                                         uint32_t *cap_handles,
                                         mdi_handle_set_t *hset)
{
    if (!texnum)
        return 0;
    GLuint64 h = qglGetTextureHandleARB(texnum);
    if (!h)
        return 0;
    if (hset && hset->keys) {
        uint64_t hv = (h ^ (h >> 33)) * UINT64_C(0xff51afd7ed558ccd);
        uint32_t slot = (uint32_t)(hv ^ (hv >> 33)) & hset->mask;
        while (hset->keys[slot] != 0) {
            if (hset->keys[slot] == h)
                return h;
            slot = (slot + 1u) & hset->mask;
        }
        if ((*num_handles + 1u) * 2u >= (hset->mask + 1u)) {
            uint32_t new_size = (hset->mask + 1u) * 2u;
            uint32_t new_mask = new_size - 1u;
            GLuint64 *nk = R_Mallocz((size_t)new_size * sizeof(GLuint64));
            for (uint32_t k = 0; k <= hset->mask; k++) {
                GLuint64 eh = hset->keys[k];
                if (!eh)
                    continue;
                uint64_t ehv = (eh ^ (eh >> 33)) * UINT64_C(0xff51afd7ed558ccd);
                uint32_t ns = (uint32_t)(ehv ^ (ehv >> 33)) & new_mask;
                while (nk[ns] != 0)
                    ns = (ns + 1u) & new_mask;
                nk[ns] = eh;
            }
            Z_Free(hset->keys);
            hset->keys = nk;
            hset->mask = new_mask;
            slot = (uint32_t)(hv ^ (hv >> 33)) & hset->mask;
            while (hset->keys[slot] != 0)
                slot = (slot + 1u) & hset->mask;
        }
        hset->keys[slot] = h;
    } else {
        for (uint32_t i = 0; i < *num_handles; i++) {
            if ((*handles_arr)[i] == h)
                return h;
        }
    }
    if (*num_handles >= *cap_handles) {
        uint32_t new_cap = (*cap_handles) ? (*cap_handles * 2u) : 256u;
        GLuint64 *grown = R_Malloc((size_t)new_cap * sizeof(GLuint64));
        if (*handles_arr) {
            memcpy(grown, *handles_arr, (size_t)(*num_handles) * sizeof(GLuint64));
            Z_Free(*handles_arr);
        }
        *handles_arr = grown;
        *cap_handles = new_cap;
    }
    qglMakeTextureHandleResidentARB(h);
    (*handles_arr)[(*num_handles)++] = h;
    return h;
}

void GL_WorldMdi_Free(void)
{
    if (gl_static.world.mdi_resident_handles && qglMakeTextureHandleNonResidentARB) {
        for (uint32_t i = 0; i < gl_static.world.mdi_num_resident; i++) {
            if (gl_static.world.mdi_resident_handles[i])
                qglMakeTextureHandleNonResidentARB(gl_static.world.mdi_resident_handles[i]);
        }
    }
    Z_Free(gl_static.world.mdi_resident_handles);
    gl_static.world.mdi_resident_handles = NULL;
    gl_static.world.mdi_num_resident = 0;

    if (gl_static.world.mdi_mat_ssbo) {
        qglDeleteBuffers(1, &gl_static.world.mdi_mat_ssbo);
        gl_static.world.mdi_mat_ssbo = 0;
    }
    if (gl_static.world.mdi_surf_ssbo) {
        qglDeleteBuffers(1, &gl_static.world.mdi_surf_ssbo);
        gl_static.world.mdi_surf_ssbo = 0;
    }
    for (unsigned s = 0; s < GL_RING_FRAMES; s++) {
        if (gl_static.world.mdi_cmd_buf[s]) {
            qglDeleteBuffers(1, &gl_static.world.mdi_cmd_buf[s]);
            gl_static.world.mdi_cmd_buf[s] = 0;
        }
        if (gl_static.world.mdi_count_buf[s]) {
            qglDeleteBuffers(1, &gl_static.world.mdi_count_buf[s]);
            gl_static.world.mdi_count_buf[s] = 0;
        }
        if (gl_static.world.mdi_pvs_ssbo[s]) {
            qglDeleteBuffers(1, &gl_static.world.mdi_pvs_ssbo[s]);
            gl_static.world.mdi_pvs_ssbo[s] = 0;
        }
        if (gl_static.world.mdi_uniform_ssbo[s]) {
            qglDeleteBuffers(1, &gl_static.world.mdi_uniform_ssbo[s]);
            gl_static.world.mdi_uniform_ssbo[s] = 0;
        }
    }

    Z_Free(gl_static.world.mdi_face_map);
    Z_Free(gl_static.world.mdi_vis_ids);
    Z_Free(gl_static.world.mdi_cpu_cmds);
    Z_Free(gl_static.world.mdi_surf_mat_indices);
    Z_Free(gl_static.world.mdi_surf_first_indices);
    Z_Free(gl_static.world.mdi_surf_index_counts);
    gl_static.world.mdi_face_map = NULL;
    gl_static.world.mdi_vis_ids = NULL;
    gl_static.world.mdi_cpu_cmds = NULL;
    gl_static.world.mdi_surf_mat_indices = NULL;
    gl_static.world.mdi_surf_first_indices = NULL;
    gl_static.world.mdi_surf_index_counts = NULL;
    gl_static.world.mdi_num_surfs = 0;
    gl_static.world.mdi_num_mats = 0;
    gl_static.world.mdi_pvs_words = 0;
    gl_static.world.mdi_ready = false;
    gl_static.hiz_valid = false;
    memset(&gl_mdi_pass, 0, sizeof(gl_mdi_pass));
}

static void GL_WorldMdi_Build(void)
{
    GL_WorldMdi_Free();

    const bsp_t *bsp = gl_static.world.cache;
    if (!bsp || !bsp->models || bsp->nummodels < 1)
        return;

    /* Upload static world EBO whenever we have a static VBO + index array */
    if (!gl_static.world.index_buffer && !gl_static.world.vertices &&
        gl_static.world.indices && gl_static.world.num_indices > 0 && qglGenBuffers) {
        qglGenBuffers(1, &gl_static.world.index_buffer);
        GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_static.world.index_buffer);
        qglBufferData(GL_ELEMENT_ARRAY_BUFFER,
                      (GLsizeiptr)(gl_static.world.num_indices * sizeof(glIndex_t)),
                      gl_static.world.indices, GL_STATIC_DRAW);
        GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    }

    if (!GL_WorldMdi_WantEnabled())
        return;

    if (!GL_WorldMdi_HardwareSupported() || lm.nummaps <= 0 || no_lightmaps()) {
        Com_DPrintf("OpenGL MDI: unavailable (hw=%d lm=%d nolm=%d)\n",
                    (int)GL_WorldMdi_HardwareSupported(), lm.nummaps, (int)no_lightmaps());
        return;
    }

    GL_WorldMdi_EnsurePrograms();

    if (bsp->numfaces <= 0)
        return;

    byte *bmodel_mask = R_Mallocz((size_t)bsp->numfaces);
    for (int m = 1; m < bsp->nummodels; m++) {
        const mmodel_t *mod = &bsp->models[m];
        if (!mod->firstface || mod->numfaces <= 0)
            continue;
        ptrdiff_t first = mod->firstface - bsp->faces;
        if (first < 0 || first >= bsp->numfaces)
            continue;
        int end = (int)min((ptrdiff_t)bsp->numfaces, first + (ptrdiff_t)mod->numfaces);
        for (int f = (int)first; f < end; f++)
            bmodel_mask[f] = 1;
    }

    int32_t *face_map = R_Malloc((size_t)bsp->numfaces * sizeof(int32_t));
    for (int i = 0; i < bsp->numfaces; i++)
        face_map[i] = -1;

    uint32_t eligible = 0;
    for (int i = 0; i < bsp->numfaces; i++) {
        if (bmodel_mask[i])
            continue;
        const mface_t *surf = &bsp->faces[i];
        if (surf->drawflags & (SURF_SKY | SURF_NODRAW | SURF_TRANS_MASK | SURF_WARP))
            continue;
        if (surf->statebits & (GLS_SKY_MASK | GLS_ALPHATEST_ENABLE | GLS_SCROLL_ENABLE |
                               GLS_WARP_ENABLE | GLS_BLEND_MASK))
            continue;
        if (!(surf->statebits & GLS_TEXTURE_REPLACE))
            continue;
        if (!surf->light_m || !surf->texinfo || !surf->texinfo->image || surf->texinfo->next ||
            surf->texinfo->kmq2_script)
            continue;
        if (surf->numsurfedges < 3 || !surf->texinfo->image->texnum)
            continue;
        eligible++;
    }

    if (eligible == 0) {
        Z_Free(bmodel_mask);
        Z_Free(face_map);
        return;
    }

    r_gpu_cull_surface_t *surfs = R_Mallocz((size_t)eligible * sizeof(*surfs));
    uint32_t *surf_mats = R_Malloc((size_t)eligible * sizeof(uint32_t));
    uint32_t *surf_first = R_Malloc((size_t)eligible * sizeof(uint32_t));
    uint32_t *surf_count = R_Malloc((size_t)eligible * sizeof(uint32_t));

    typedef struct {
        GLuint tex;
        GLuint lm_tex;
        GLuint glow_tex;
        uint32_t flags;
    } mdi_mat_key_t;

    uint32_t mat_cap = 256u;
    uint32_t mat_count = 0;
    glWorldMdiMat_t *mats = R_Mallocz((size_t)mat_cap * sizeof(*mats));
    mdi_mat_key_t *mat_keys = R_Mallocz((size_t)mat_cap * sizeof(*mat_keys));

    uint32_t mat_ht_size = 512u;
    uint32_t mat_ht_mask = mat_ht_size - 1u;
    uint32_t *mat_ht = R_Malloc((size_t)mat_ht_size * sizeof(uint32_t));
    memset(mat_ht, 0xff, (size_t)mat_ht_size * sizeof(uint32_t));

    mdi_handle_set_t res_hset = {
        .keys = R_Mallocz(512u * sizeof(GLuint64)),
        .mask = 511u,
    };

    GLuint64 *res_handles = NULL;
    uint32_t res_count = 0;
    uint32_t res_cap = 0;

    uint32_t out_idx = 0;
    bool ok = true;

    for (int i = 0; i < bsp->numfaces; i++) {
        if (bmodel_mask[i])
            continue;
        const mface_t *surf = &bsp->faces[i];
        if (surf->drawflags & (SURF_SKY | SURF_NODRAW | SURF_TRANS_MASK | SURF_WARP))
            continue;
        if (surf->statebits & (GLS_SKY_MASK | GLS_ALPHATEST_ENABLE | GLS_SCROLL_ENABLE |
                               GLS_WARP_ENABLE | GLS_BLEND_MASK))
            continue;
        if (!(surf->statebits & GLS_TEXTURE_REPLACE))
            continue;
        if (!surf->light_m || !surf->texinfo || !surf->texinfo->image || surf->texinfo->next ||
            surf->texinfo->kmq2_script)
            continue;
        if (surf->numsurfedges < 3 || !surf->texinfo->image->texnum)
            continue;

        image_t *img = surf->texinfo->image;
        int lm_idx = (int)(surf->light_m - lm.lightmaps);
        if (lm_idx < 0 || lm_idx >= lm.nummaps || !lm.texnums[lm_idx])
            continue;

        uint32_t mflags = 0;
        if (img->texnum2)
            mflags |= 1u;
        if (surf->statebits & GLS_INTENSITY_ENABLE)
            mflags |= 2u;

        mdi_mat_key_t mk = { img->texnum, lm.texnums[lm_idx], img->texnum2, mflags };
        uint32_t kh = mk.tex * 2654435761u ^ mk.lm_tex * 2246822519u ^
                      mk.glow_tex * 3266489917u ^ mk.flags * 668265263u;
        uint32_t slot = kh & mat_ht_mask;
        uint32_t mat_idx = UINT32_MAX;
        while (mat_ht[slot] != UINT32_MAX) {
            uint32_t m = mat_ht[slot];
            if (mat_keys[m].tex == mk.tex && mat_keys[m].lm_tex == mk.lm_tex &&
                mat_keys[m].glow_tex == mk.glow_tex && mat_keys[m].flags == mk.flags) {
                mat_idx = m;
                break;
            }
            slot = (slot + 1u) & mat_ht_mask;
        }
        if (mat_idx == UINT32_MAX) {
            GLuint64 h_tex = GL_WorldMdi_MakeResident(mk.tex, &res_handles, &res_count, &res_cap, &res_hset);
            GLuint64 h_lm = GL_WorldMdi_MakeResident(mk.lm_tex, &res_handles, &res_count, &res_cap, &res_hset);
            GLuint64 h_glow = mk.glow_tex
                ? GL_WorldMdi_MakeResident(mk.glow_tex, &res_handles, &res_count, &res_cap, &res_hset) : 0;
            if (!h_tex || !h_lm) {
                ok = false;
                break;
            }
            img->bindless_locked = true;
            if (img >= &r_images[R_NUM_AUTO_IMG] && img < &r_images[MAX_RIMAGES]) {
                R_MipStream_UnregisterTexture((qhandle_t)(img - r_images));
            }
            lm.bindless_locked[lm_idx] = true;

            if (mat_count >= mat_cap) {
                uint32_t new_cap = mat_cap * 2u;
                glWorldMdiMat_t *gm = R_Mallocz((size_t)new_cap * sizeof(*gm));
                mdi_mat_key_t *gk = R_Mallocz((size_t)new_cap * sizeof(*gk));
                memcpy(gm, mats, (size_t)mat_count * sizeof(*gm));
                memcpy(gk, mat_keys, (size_t)mat_count * sizeof(*gk));
                Z_Free(mats);
                Z_Free(mat_keys);
                mats = gm;
                mat_keys = gk;
                mat_cap = new_cap;
            }
            mat_idx = mat_count++;
            mat_keys[mat_idx] = mk;
            mats[mat_idx].tex_handle = h_tex;
            mats[mat_idx].lm_handle = h_lm;
            mats[mat_idx].glow_handle = h_glow;
            mats[mat_idx].flags = mflags;
            mats[mat_idx].pad = 0;

            if (mat_count * 2u >= mat_ht_size) {
                mat_ht_size *= 2u;
                mat_ht_mask = mat_ht_size - 1u;
                Z_Free(mat_ht);
                mat_ht = R_Malloc((size_t)mat_ht_size * sizeof(uint32_t));
                memset(mat_ht, 0xff, (size_t)mat_ht_size * sizeof(uint32_t));
                for (uint32_t m = 0; m < mat_count; m++) {
                    const mdi_mat_key_t *k = &mat_keys[m];
                    uint32_t mh = k->tex * 2654435761u ^ k->lm_tex * 2246822519u ^
                                  k->glow_tex * 3266489917u ^ k->flags * 668265263u;
                    uint32_t ms = mh & mat_ht_mask;
                    while (mat_ht[ms] != UINT32_MAX)
                        ms = (ms + 1u) & mat_ht_mask;
                    mat_ht[ms] = m;
                }
            } else {
                mat_ht[slot] = mat_idx;
            }
        }

        vec3_t bmin, bmax;
        ClearBounds(bmin, bmax);
        const msurfedge_t *se = surf->firstsurfedge;
        for (int e = 0; e < surf->numsurfedges; e++, se++) {
            const medge_t *edge = bsp->edges + se->edge;
            const mvertex_t *vert = bsp->vertices + edge->v[se->vert];
            AddPointToBounds(vert->point, bmin, bmax);
        }

        uint32_t first_idx = surf->firstindex;
        uint32_t idx_cnt = (uint32_t)((surf->numsurfedges - 2) * 3);

        r_gpu_cull_surface_t *cs = &surfs[out_idx];
        cs->bounds_min[0] = bmin[0];
        cs->bounds_min[1] = bmin[1];
        cs->bounds_min[2] = bmin[2];
        memcpy(&cs->bounds_min[3], &first_idx, sizeof(uint32_t));
        cs->bounds_max[0] = bmax[0];
        cs->bounds_max[1] = bmax[1];
        cs->bounds_max[2] = bmax[2];
        memcpy(&cs->bounds_max[3], &idx_cnt, sizeof(uint32_t));
        if (surf->plane) {
            if (surf->drawflags & DSURF_PLANEBACK) {
                cs->plane[0] = -surf->plane->normal[0];
                cs->plane[1] = -surf->plane->normal[1];
                cs->plane[2] = -surf->plane->normal[2];
                cs->plane[3] = -surf->plane->dist;
            } else {
                cs->plane[0] = surf->plane->normal[0];
                cs->plane[1] = surf->plane->normal[1];
                cs->plane[2] = surf->plane->normal[2];
                cs->plane[3] = surf->plane->dist;
            }
            cs->draw_flags = R_GPU_CULL_FLAG_BACKFACE;
        } else {
            cs->draw_flags = 0;
        }
        cs->material_index = mat_idx;
        cs->vertex_offset = 0;
        cs->batch_id = (uint32_t)i;

        surf_mats[out_idx] = mat_idx;
        surf_first[out_idx] = first_idx;
        surf_count[out_idx] = idx_cnt;
        face_map[i] = (int32_t)out_idx;
        out_idx++;
    }

    Z_Free(bmodel_mask);
    Z_Free(mat_keys);
    Z_Free(mat_ht);
    Z_Free(res_hset.keys);

    if (!ok || out_idx == 0 || mat_count == 0) {
        Com_WPrintf("OpenGL MDI: build aborted (ok=%d surfs=%u mats=%u)\n",
                    (int)ok, out_idx, mat_count);
        if (res_handles && qglMakeTextureHandleNonResidentARB) {
            for (uint32_t r = 0; r < res_count; r++)
                qglMakeTextureHandleNonResidentARB(res_handles[r]);
        }
        Z_Free(res_handles);
        Z_Free(mats);
        Z_Free(surfs);
        Z_Free(surf_mats);
        Z_Free(surf_first);
        Z_Free(surf_count);
        Z_Free(face_map);
        return;
    }

    uint32_t pvs_words = (out_idx + 31u) >> 5u;

    qglGenBuffers(1, &gl_static.world.mdi_mat_ssbo);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.world.mdi_mat_ssbo);
    qglBufferData(GL_SHADER_STORAGE_BUFFER,
                  (GLsizeiptr)((size_t)mat_count * sizeof(glWorldMdiMat_t)),
                  mats, GL_STATIC_DRAW);

    qglGenBuffers(1, &gl_static.world.mdi_surf_ssbo);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.world.mdi_surf_ssbo);
    qglBufferData(GL_SHADER_STORAGE_BUFFER,
                  (GLsizeiptr)((size_t)out_idx * sizeof(r_gpu_cull_surface_t)),
                  surfs, GL_STATIC_DRAW);

    qglGenBuffers(GL_RING_FRAMES, gl_static.world.mdi_cmd_buf);
    qglGenBuffers(GL_RING_FRAMES, gl_static.world.mdi_count_buf);
    qglGenBuffers(GL_RING_FRAMES, gl_static.world.mdi_pvs_ssbo);
    qglGenBuffers(GL_RING_FRAMES, gl_static.world.mdi_uniform_ssbo);
    for (unsigned s = 0; s < GL_RING_FRAMES; s++) {
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.world.mdi_cmd_buf[s]);
        qglBufferData(GL_SHADER_STORAGE_BUFFER,
                      (GLsizeiptr)((size_t)out_idx * sizeof(r_draw_indexed_indirect_cmd_t)),
                      NULL, GL_DYNAMIC_DRAW);

        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.world.mdi_count_buf[s]);
        uint32_t zero_count = 0;
        qglBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(uint32_t),
                      &zero_count, GL_DYNAMIC_DRAW);

        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.world.mdi_pvs_ssbo[s]);
        qglBufferData(GL_SHADER_STORAGE_BUFFER,
                      (GLsizeiptr)((size_t)out_idx * sizeof(uint32_t)),
                      NULL, GL_STREAM_DRAW);

        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.world.mdi_uniform_ssbo[s]);
        qglBufferData(GL_SHADER_STORAGE_BUFFER, sizeof(r_gpu_cull_uniform_t),
                      NULL, GL_STREAM_DRAW);
    }
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    Z_Free(mats);
    Z_Free(surfs);

    gl_static.world.mdi_num_surfs = out_idx;
    gl_static.world.mdi_num_mats = mat_count;
    gl_static.world.mdi_pvs_words = pvs_words;
    gl_static.world.mdi_face_map = face_map;
    gl_static.world.mdi_vis_ids = R_Malloc((size_t)out_idx * sizeof(uint32_t));
    gl_static.world.mdi_cpu_cmds = R_Malloc((size_t)out_idx * sizeof(r_draw_indexed_indirect_cmd_t));
    gl_static.world.mdi_surf_mat_indices = surf_mats;
    gl_static.world.mdi_surf_first_indices = surf_first;
    gl_static.world.mdi_surf_index_counts = surf_count;
    gl_static.world.mdi_resident_handles = res_handles;
    gl_static.world.mdi_num_resident = res_count;
    gl_static.world.mdi_lightmap_nearest =
        r_lightmap_nearest && r_lightmap_nearest->integer != 0;
    gl_static.world.mdi_ready = true;

    Com_DPrintf("OpenGL MDI: %u opaque world surfaces, %u bindless materials (%u handles, indirect_count=%d)\n",
                out_idx, mat_count, res_count, qglMultiDrawElementsIndirectCount ? 1 : 0);
}

bool GL_WorldMdi_IsReady(void)
{
    if (!GL_WorldMdi_WantEnabled())
        return false;
    if (!gl_static.world.mdi_ready) {
        if (gl_static.world.cache && gl_static.world.index_buffer &&
            GL_WorldMdi_HardwareSupported() && lm.nummaps > 0 && !no_lightmaps()) {
            GL_WorldMdi_Build();
        }
        if (!gl_static.world.mdi_ready)
            return false;
    }
    if (gl_lightmap->integer || gl_fullbright->integer || gl_vertexlight->integer)
        return false;
    if (gl_static.world.mdi_lightmap_nearest !=
        (r_lightmap_nearest && r_lightmap_nearest->integer != 0))
        return false;
    if (R_Liquids_WantsForwardCaustics())
        return false;
    if (gl_showtris->integer & SHOWTRIS_WORLD)
        return false;
#if USE_DEBUG
    if (gl_nobind->integer)
        return false;
#endif
    return true;
}

int32_t GL_WorldMdi_FaceIndex(const mface_t *surf)
{
    const bsp_t *bsp = gl_static.world.cache;
    if (!bsp || !gl_static.world.mdi_face_map || !surf)
        return -1;
    ptrdiff_t idx = surf - bsp->faces;
    if (idx < 0 || idx >= bsp->numfaces)
        return -1;
    return gl_static.world.mdi_face_map[idx];
}

void GL_WorldMdi_BeginPass(void)
{
    memset(&gl_mdi_pass, 0, sizeof(gl_mdi_pass));
    gl_mdi_pass.active = true;
}

void GL_WorldMdi_AddFace(const mface_t *surf, int32_t mdi_idx)
{
    if (!gl_mdi_pass.active || mdi_idx < 0 || (uint32_t)mdi_idx >= gl_static.world.mdi_num_surfs)
        return;

    uint32_t uidx = (uint32_t)mdi_idx;
    uint32_t numtris = (uint32_t)(surf->numsurfedges - 2);
    gl_mdi_pass.face_count++;
    gl_mdi_pass.tri_count += numtris;

    if (surf->dlightframe == glr.active_dlightframe)
        gl_mdi_pass.dlight_bits |= surf->dlightbits;

    const bool use_gpu_cull = r_gpu_cull && r_gpu_cull->integer >= 1 &&
                              gl_static.mdi_cull_program != 0;
    if (use_gpu_cull) {
        if (gl_mdi_pass.vis_count < gl_static.world.mdi_num_surfs)
            gl_static.world.mdi_vis_ids[gl_mdi_pass.vis_count++] = uidx;
    } else if (gl_mdi_pass.cmd_count < gl_static.world.mdi_num_surfs) {
        r_draw_indexed_indirect_cmd_t *cmd = &gl_static.world.mdi_cpu_cmds[gl_mdi_pass.cmd_count++];
        cmd->index_count = gl_static.world.mdi_surf_index_counts[uidx];
        cmd->instance_count = 1u;
        cmd->first_index = gl_static.world.mdi_surf_first_indices[uidx];
        cmd->vertex_offset = 0;
        cmd->first_instance = gl_static.world.mdi_surf_mat_indices[uidx];
    }
}

void GL_WorldMdi_FlushPass(void)
{
    if (!gl_mdi_pass.active || gl_mdi_pass.face_count == 0) {
        gl_mdi_pass.active = false;
        return;
    }

    const unsigned ring = glr.drawframe % GL_RING_FRAMES;
    const GLuint cmd_buf = gl_static.world.mdi_cmd_buf[ring];
    const GLuint count_buf = gl_static.world.mdi_count_buf[ring];
    const GLuint pvs_ssbo = gl_static.world.mdi_pvs_ssbo[ring];
    const GLuint uniform_ssbo = gl_static.world.mdi_uniform_ssbo[ring];

    const bool use_gpu_cull = r_gpu_cull && r_gpu_cull->integer >= 1 &&
                              gl_static.mdi_cull_program != 0;
    const bool use_indirect_count = use_gpu_cull &&
                                    qglMultiDrawElementsIndirectCount != NULL &&
                                    count_buf != 0;
    GLsizei draw_count = 0;

    if (use_gpu_cull) {
        if (gl_mdi_pass.vis_count == 0) {
            gl_mdi_pass.active = false;
            return;
        }
        r_gpu_cull_uniform_t u;
        memset(&u, 0, sizeof(u));
        R_GpuCull_ExtractFrustumPlanes(gls.u_block.m_view_proj, u.frustum_planes);
        const bool use_hiz = (r_gpu_cull->integer >= 2) && gl_static.hiz_valid && gl_static.hiz_tex != 0;
        if (use_hiz) {
            memcpy(u.view_proj, gl_static.hiz_prev_view_proj, sizeof(u.view_proj));
            u.hiz_width = GL_HIZ_WIDTH;
            u.hiz_height = GL_HIZ_HEIGHT;
            u.hiz_mip_count = (uint32_t)GL_HIZ_MIPS;
        } else {
            memcpy(u.view_proj, gls.u_block.m_view_proj, sizeof(u.view_proj));
        }
        if (use_indirect_count)
            u.hiz_mip_count |= 0x80000000u;
        VectorCopy(glr.fd.vieworg, u.view_origin);
        u.view_origin[3] = use_hiz ? 2.0f : 1.0f;
        u.surface_count = gl_mdi_pass.vis_count;

        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, uniform_ssbo);
        qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(u), &u);

        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, pvs_ssbo);
        qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                         (GLsizeiptr)((size_t)gl_mdi_pass.vis_count * sizeof(uint32_t)),
                         gl_static.world.mdi_vis_ids);

        if (use_indirect_count) {
            uint32_t zero = 0;
            qglBindBuffer(GL_SHADER_STORAGE_BUFFER, count_buf);
            qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, sizeof(zero), &zero);
        }
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, uniform_ssbo);
        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, gl_static.world.mdi_surf_ssbo);
        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, pvs_ssbo);
        gls.shadow_pages_ssbo_bound = 0;
        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, cmd_buf);
        qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, count_buf);
        if (use_hiz) {
            GL_ForceTexture(TMU_TEXTURE, gl_static.hiz_tex);
            GL_BindSampler(TMU_TEXTURE, 0);
        }

        qglUseProgram(gl_static.mdi_cull_program);
        gls.current_program = gl_static.mdi_cull_program;
        qglDispatchCompute((gl_mdi_pass.vis_count + 63u) / 64u, 1u, 1u);
        qglMemoryBarrier(GL_COMMAND_BARRIER_BIT | GL_SHADER_STORAGE_BARRIER_BIT);
        draw_count = (GLsizei)gl_mdi_pass.vis_count;
    } else {
        if (gl_mdi_pass.cmd_count == 0) {
            gl_mdi_pass.active = false;
            return;
        }
        qglBindBuffer(GL_DRAW_INDIRECT_BUFFER, cmd_buf);
        qglBufferSubData(GL_DRAW_INDIRECT_BUFFER, 0,
                         (GLsizeiptr)((size_t)gl_mdi_pass.cmd_count * sizeof(r_draw_indexed_indirect_cmd_t)),
                         gl_static.world.mdi_cpu_cmds);
        draw_count = (GLsizei)gl_mdi_pass.cmd_count;
    }

    glStateBits_t state = GLS_TEXTURE_REPLACE | GLS_LIGHTMAP_ENABLE | glr.fog_bits;
    if (glr.framebuffer_bound && gl_bloom->integer && gl_static.postfx_bloom_mrt)
        state |= GLS_BLOOM_GENERATE;
    if ((gl_mdi_pass.dlight_bits || glr.clustered_lights_active || GL_Lighting_HasActivePass()) && glr.ppl_bits) {
        glr.ppl_dlight_bits = glr.clustered_lights_active ? UINT64_MAX : gl_mdi_pass.dlight_bits;
        glr.ppl_dlight_receiver_key = 0;
        state |= glr.ppl_bits;
    }

    GL_BindArrays(VA_3D);
    GL_ExtBits(GLSEXT_BINDLESS_WORLD);
    /* Force shader rebind if compute shader changed active GL program */
    gls.program_ext_bits = UINT64_MAX;
    GL_StateBits(state);
    GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_LMTC | GLA_NORMAL);
    GL_LoadUniforms();
    GL_LoadLights();
    /* Compute cull overwrote SSBO slots 0/1/4/5/7; restore shadow page SSBO even if GL_LoadLights cached out */
    GL_Shadow_BindPageSsbo();

    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_WORLD_BINDLESS, gl_static.world.mdi_mat_ssbo);
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, gl_static.world.index_buffer);
    qglBindBuffer(GL_DRAW_INDIRECT_BUFFER, cmd_buf);

    if (use_indirect_count) {
        qglBindBuffer(GL_PARAMETER_BUFFER, count_buf);
        qglMultiDrawElementsIndirectCount(GL_TRIANGLES, QGL_INDEX_TYPE, NULL, 0, draw_count, 0);
        qglBindBuffer(GL_PARAMETER_BUFFER, 0);
    } else {
        qglMultiDrawElementsIndirect(GL_TRIANGLES, QGL_INDEX_TYPE, NULL, draw_count, 0);
    }

    qglBindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0);
    GL_ExtBits(GLSEXT_NONE);

    c.facesDrawn += (int)gl_mdi_pass.face_count;
    c.facesTris += (int)gl_mdi_pass.tri_count;
    c.trisDrawn += (int)gl_mdi_pass.tri_count;
    c.batchesDrawn++;

    gl_mdi_pass.active = false;
}

void GL_WorldMdi_BuildHiZ(void)
{
    if (!gl_static.world.mdi_ready || !GL_WorldMdi_WantEnabled() ||
        !r_gpu_cull || r_gpu_cull->integer < 2 ||
        !glr.framebuffer_bound || !gl_static.postfx_dof ||
        !qglBindImageTexture) {
        gl_static.hiz_valid = false;
        return;
    }

    GL_WorldMdi_EnsureHiZPrograms();
    if (!gl_static.hiz_build_program || !gl_static.hiz_mip_program) {
        gl_static.hiz_valid = false;
        return;
    }

    if (!gl_static.hiz_tex) {
        qglGenTextures(1, &gl_static.hiz_tex);
        GL_ForceTexture(TMU_TEXTURE, gl_static.hiz_tex);
        int w = GL_HIZ_WIDTH, h = GL_HIZ_HEIGHT;
        for (int mip = 0; mip < GL_HIZ_MIPS; mip++) {
            qglTexImage2D(GL_TEXTURE_2D, mip, GL_R32F, w, h, 0, GL_RED, GL_FLOAT, NULL);
            w = max(w >> 1, 1);
            h = max(h >> 1, 1);
        }
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST_MIPMAP_NEAREST);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAX_LEVEL, GL_HIZ_MIPS - 1);
    }

    if (gl_static.postfx_msaa_samples > 0) {
        GL_ResolveSceneFramebuffer(false, false, true);
    }

    /* Unbind FBO_SCENE before sampling TEXNUM_PP_DEPTH so drivers resolve
     * hardware depth compression cleanly without an FBO attachment feedback hazard. */
    qglBindFramebuffer(GL_FRAMEBUFFER, 0);
    qglMemoryBarrier(GL_FRAMEBUFFER_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT);
    GL_ForceTexture(TMU_TEXTURE, TEXNUM_PP_DEPTH);
    GL_BindSampler(TMU_TEXTURE, 0);

    /* Pass 1: downsample scene depth to mip 0 (256x128) and reduce mips 1..4 in LDS */
    for (int mip = 0; mip <= 4; mip++) {
        qglBindImageTexture((GLuint)mip, gl_static.hiz_tex, mip, GL_FALSE, 0,
                            GL_WRITE_ONLY, GL_R32F);
    }
    qglUseProgram(gl_static.hiz_build_program);
    qglDispatchCompute((GL_HIZ_WIDTH + 15) / 16, (GL_HIZ_HEIGHT + 15) / 16, 1);
    qglMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    /* Pass 2: single 16x8 workgroup reduces mip 4 -> mips 5..8 in LDS */
    qglBindImageTexture(0, gl_static.hiz_tex, 4, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
    for (int mip = 5; mip < GL_HIZ_MIPS; mip++) {
        qglBindImageTexture((GLuint)(mip - 4), gl_static.hiz_tex, mip, GL_FALSE, 0,
                            GL_WRITE_ONLY, GL_R32F);
    }
    qglUseProgram(gl_static.hiz_mip_program);
    qglDispatchCompute(1, 1, 1);
    qglMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);

    GL_ForceTexture(TMU_TEXTURE, 0);
    for (GLuint u = 0; u < 5; u++) {
        qglBindImageTexture(u, 0, 0, GL_FALSE, 0, GL_READ_ONLY, GL_R32F);
    }
    qglBindFramebuffer(GL_FRAMEBUFFER, FBO_SCENE);

    memcpy(gl_static.hiz_prev_view_proj, gls.u_block.m_view_proj, sizeof(gl_static.hiz_prev_view_proj));
    gl_static.hiz_valid = true;

    GL_RestoreShaderProgram();
}

GLuint GL_CurrentInstanceSsbo(void)
{
    return gl_static.instance_ssbo[glr.drawframe % GL_RING_FRAMES];
}

bool GL_EnsureInstanceSsbo(size_t required_bytes)
{
    if (!(gl_config.caps & QGL_CAP_SHADER_STORAGE) || !qglGenBuffers || required_bytes == 0)
        return false;
    const unsigned ring = glr.drawframe % GL_RING_FRAMES;
    if (!gl_static.instance_ssbo[0])
        qglGenBuffers(GL_RING_FRAMES, gl_static.instance_ssbo);
    GLuint buf = gl_static.instance_ssbo[ring];
    if (!buf)
        return false;
    if (required_bytes > gl_static.instance_ssbo_size[ring]) {
        size_t alloc_bytes = (required_bytes + 65535u) & ~((size_t)65535u);
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
        qglBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)alloc_bytes, NULL, GL_STREAM_DRAW);
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
        gl_static.instance_ssbo_size[ring] = alloc_bytes;
    }
    return true;
}

bool GL_AllocInstanceSsbo(const void *data, size_t bytes, GLuint *out_buf, GLintptr *out_offset)
{
    if (!data || bytes == 0 || !out_buf || !out_offset ||
        !(gl_config.caps & QGL_CAP_SHADER_STORAGE) || !qglGenBuffers || !qglBindBufferRange)
        return false;

    const unsigned ring = glr.drawframe % GL_RING_FRAMES;
    if (!gl_static.instance_ssbo[0])
        qglGenBuffers(GL_RING_FRAMES, gl_static.instance_ssbo);
    GLuint buf = gl_static.instance_ssbo[ring];
    if (!buf)
        return false;

    if (gl_static.instance_ssbo_frame[ring] != glr.drawframe) {
        gl_static.instance_ssbo_frame[ring] = glr.drawframe;
        gl_static.instance_ssbo_offset[ring] = 0;
    }

    size_t align = (gl_config.ssbo_align > 0) ? (size_t)gl_config.ssbo_align : 256u;
    if (align < 16u)
        align = 16u;
    size_t offset = (gl_static.instance_ssbo_offset[ring] + (align - 1u)) & ~(align - 1u);

    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
    if (offset + bytes > gl_static.instance_ssbo_size[ring]) {
        /* Orphan and grow so previously queued draws in this frame keep their store intact. */
        size_t need = offset + bytes;
        size_t alloc_bytes = max(need, (size_t)262144u);
        alloc_bytes = (alloc_bytes + 65535u) & ~((size_t)65535u);
        qglBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)alloc_bytes, NULL, GL_STREAM_DRAW);
        gl_static.instance_ssbo_size[ring] = alloc_bytes;
        offset = 0;
    }

    qglBufferSubData(GL_SHADER_STORAGE_BUFFER, (GLintptr)offset, (GLsizeiptr)bytes, data);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

    gl_static.instance_ssbo_offset[ring] = offset + bytes;
    *out_buf = buf;
    *out_offset = (GLintptr)offset;
    return true;
}

void GL_ShutdownGpuDriven(void)
{
    GL_WorldMdi_Free();
    if (gl_static.mdi_cull_program) {
        qglDeleteProgram(gl_static.mdi_cull_program);
        gl_static.mdi_cull_program = 0;
    }
    if (gl_static.hiz_build_program) {
        qglDeleteProgram(gl_static.hiz_build_program);
        gl_static.hiz_build_program = 0;
    }
    if (gl_static.hiz_mip_program) {
        qglDeleteProgram(gl_static.hiz_mip_program);
        gl_static.hiz_mip_program = 0;
    }
    if (gl_static.hiz_tex) {
        GL_ForgetTexture(gl_static.hiz_tex);
        qglDeleteTextures(1, &gl_static.hiz_tex);
        gl_static.hiz_tex = 0;
    }
    if (gl_static.instance_ssbo[0]) {
        qglDeleteBuffers(GL_RING_FRAMES, gl_static.instance_ssbo);
        memset(gl_static.instance_ssbo, 0, sizeof(gl_static.instance_ssbo));
        memset(gl_static.instance_ssbo_size, 0, sizeof(gl_static.instance_ssbo_size));
        memset(gl_static.instance_ssbo_offset, 0, sizeof(gl_static.instance_ssbo_offset));
        memset(gl_static.instance_ssbo_frame, 0, sizeof(gl_static.instance_ssbo_frame));
    }
    gl_static.mdi_programs_attempted = false;
    gl_hiz_programs_attempted = false;
    gl_static.hiz_valid = false;
}

void GL_ShutdownGpuLightmaps(void)
{
    GL_GpuLm_FreeMapData();
    if (gl_gpu_lm.program_ldr) {
        qglDeleteProgram(gl_gpu_lm.program_ldr);
        gl_gpu_lm.program_ldr = 0;
    }
    if (gl_gpu_lm.program_hdr) {
        qglDeleteProgram(gl_gpu_lm.program_hdr);
        gl_gpu_lm.program_hdr = 0;
    }
    gl_gpu_lm.program_ldr_attempted = false;
    gl_gpu_lm.program_hdr_attempted = false;
}

static bool GL_GpuLm_BuildMapData(void)
{
    GL_GpuLm_FreeMapData();
    gl_gpu_lm.build_attempted = true;

    if (!r_gpu_lightstyles || !r_gpu_lightstyles->integer ||
        !GL_GpuLm_HardwareSupported() || !gl_static.world.cache || !lm.nummaps) {
        return false;
    }

    if (lm.is_hdr) {
        if (!gl_gpu_lm.program_hdr_attempted) {
            gl_gpu_lm.program_hdr_attempted = true;
            gl_gpu_lm.program_hdr = GL_GpuLm_CompileProgram(true);
            gl_gpu_lm.loc_tile_base_hdr = gl_gpu_lm.program_hdr
                ? qglGetUniformLocation(gl_gpu_lm.program_hdr, "u_tile_base") : -1;
        }
    } else {
        if (!gl_gpu_lm.program_ldr_attempted) {
            gl_gpu_lm.program_ldr_attempted = true;
            gl_gpu_lm.program_ldr = GL_GpuLm_CompileProgram(false);
            gl_gpu_lm.loc_tile_base_ldr = gl_gpu_lm.program_ldr
                ? qglGetUniformLocation(gl_gpu_lm.program_ldr, "u_tile_base") : -1;
        }
    }

    GLuint prog = lm.is_hdr ? gl_gpu_lm.program_hdr : gl_gpu_lm.program_ldr;
    if (!prog)
        return false;

    const bsp_t *bsp = gl_static.world.cache;
    // Faces with >4 styles/face (RLIT LMSTYLE/LMSTYLE16) compose on CPU so all styles apply.
    if (bsp->relight && bsp->relight->any_face_exceeds_4_styles)
        return false;
    uint32_t face_count = 0;
    uint32_t anim_count = 0;
    size_t total_luxels = 0;

    for (int i = 0; i < bsp->numfaces; i++) {
        const mface_t *surf = &bsp->faces[i];
        if (!surf->light_m || !surf->lightmap || !surf->numstyles)
            continue;
        size_t fl = (size_t)surf->lm_width * (size_t)surf->lm_height * (size_t)surf->numstyles;
        if (total_luxels + fl > (64u * 1024u * 1024u) / sizeof(uint32_t))
            return false;
        total_luxels += fl;
        face_count++;
        if (surf->numstyles > 1 || surf->styles[0] != 0)
            anim_count++;
    }

    if (face_count == 0 || total_luxels == 0)
        return false;

    gl_gpu_lm_face_t *faces = R_Malloc(face_count * sizeof(*faces));
    mface_t **face_ptrs = R_Malloc(face_count * sizeof(*face_ptrs));
    uint32_t *anim = anim_count ? R_Malloc(anim_count * sizeof(*anim)) : NULL;
    uint32_t *luxels = R_Malloc(total_luxels * sizeof(uint32_t));

    uint32_t fi = 0;
    uint32_t ai = 0;
    size_t loff = 0;
    for (int i = 0; i < bsp->numfaces; i++) {
        mface_t *surf = &bsp->faces[i];
        if (!surf->light_m || !surf->lightmap || !surf->numstyles)
            continue;

        const uint32_t w = (uint32_t)surf->lm_width;
        const uint32_t h = (uint32_t)surf->lm_height;
        const uint32_t ns = (uint32_t)min(surf->numstyles, MAX_LIGHTMAPS);
        const uint32_t *hdr_ptr = RLIT_FaceLightmapHDR(bsp, i);
        const byte *rgb_ptr = RLIT_FaceLightmapRGB(bsp, i);
        const bool hdr_src = lm.is_hdr && hdr_ptr != NULL;
        const size_t nlux = (size_t)w * (size_t)h * (size_t)ns;

        uint32_t packed = 0;
        for (uint32_t s = 0; s < ns; s++) {
            packed |= ((uint32_t)surf->styles[s]) << (s * 8u);
        }

        const float face_sky = R_MapLights_GetFaceSkyExposure(i);
        const uint32_t face_sky_u8 = (uint32_t)Q_clip((int)(face_sky * 255.0f + 0.5f), 0, 255);
        const bool per_luxel_sky = !hdr_src && R_MapLights_IsFaceSkyMixed(i);

        faces[fi] = (gl_gpu_lm_face_t) {
            .atlas_x = (uint32_t)surf->light_s,
            .atlas_y = (uint32_t)surf->light_t,
            .width = w,
            .height = h,
            .luxel_offset = (uint32_t)loff,
            .num_styles_flags = ns | (face_sky_u8 << 16u) |
                                (per_luxel_sky ? 0x40000000u : 0u) |
                                (hdr_src ? 0x80000000u : 0u),
            .packed_styles = packed,
            .page_index = (uint32_t)(surf->light_m - lm.lightmaps),
        };
        face_ptrs[fi] = surf;
        if (ns > 1 || surf->styles[0] != 0)
            anim[ai++] = fi;

        if (hdr_src) {
            memcpy(luxels + loff, hdr_ptr, nlux * sizeof(uint32_t));
        } else {
            const byte *src = rgb_ptr ? rgb_ptr : surf->lightmap;
            uint32_t *dst = luxels + loff;
            for (size_t k = 0; k < nlux; k++, src += 3) {
                dst[k] = (uint32_t)src[0] | ((uint32_t)src[1] << 8) | ((uint32_t)src[2] << 16);
            }
            if (per_luxel_sky && ns > 0) {
                const size_t plane_lux = (size_t)w * (size_t)h;
                uint8_t *sky_buf = R_Malloc(plane_lux);
                if (R_MapLights_BuildFaceLuxelSky(bsp, i, surf, sky_buf, (int)w, (int)h)) {
                    for (size_t k = 0; k < plane_lux; k++) {
                        dst[k] |= ((uint32_t)sky_buf[k]) << 24u;
                    }
                } else {
                    faces[fi].num_styles_flags &= ~0x40000000u;
                }
                Z_Free(sky_buf);
            }
        }
        loff += nlux;
        fi++;
    }

    GL_ClearErrors();
    qglGenBuffers(1, &gl_gpu_lm.face_ssbo);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_gpu_lm.face_ssbo);
    qglBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)(face_count * sizeof(*faces)),
                  faces, GL_STATIC_DRAW);

    qglGenBuffers(1, &gl_gpu_lm.luxel_ssbo);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_gpu_lm.luxel_ssbo);
    qglBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)(total_luxels * sizeof(uint32_t)),
                  luxels, GL_STATIC_DRAW);

    qglGenBuffers(GL_RING_FRAMES, gl_gpu_lm.params_ssbo);
    for (unsigned s = 0; s < GL_RING_FRAMES; s++) {
        qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_gpu_lm.params_ssbo[s]);
        qglBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)sizeof(gl_gpu_lm_params_t),
                      NULL, GL_DYNAMIC_DRAW);
    }

    qglGenBuffers(GL_RING_FRAMES, gl_gpu_lm.tile_ssbo);
    memset(gl_gpu_lm.tile_ssbo_cap, 0, sizeof(gl_gpu_lm.tile_ssbo_cap));
    gl_gpu_lm.ring_cursor = 0;
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    Z_Free(luxels);

    if (GL_ShowErrors("GL_GpuLm_BuildMapData")) {
        Z_Free(faces);
        Z_Free(face_ptrs);
        Z_Free(anim);
        GL_GpuLm_FreeMapData();
        gl_gpu_lm.build_attempted = true;
        return false;
    }

    gl_gpu_lm.faces = faces;
    gl_gpu_lm.face_ptrs = face_ptrs;
    gl_gpu_lm.num_faces = face_count;
    gl_gpu_lm.animated_indices = anim;
    gl_gpu_lm.num_animated = anim_count;
    gl_gpu_lm.is_hdr = lm.is_hdr;
    gl_gpu_lm.cached_styles_valid = false;
    gl_gpu_lm.active = true;

    // Free large CPU lightmap page buffers now that GPU compute owns updates (PERF-08).
    for (int p = 0; p < lm.nummaps; p++) {
        Z_Free(lm.lightmaps[p].buffer);
        lm.lightmaps[p].buffer = NULL;
    }

    Com_DPrintf("GL_GpuLm: active faces=%u animated=%u luxels=%zu (%s)\n",
                face_count, anim_count, total_luxels, lm.is_hdr ? "RGBA16F" : "RGBA8");
    return true;
}

static bool GL_GpuLm_EnsureTileScratch(size_t need_u32)
{
    if (need_u32 <= gl_gpu_lm.tile_scratch_cap)
        return true;
    size_t cap = max(need_u32, (size_t)2048u);
    uint32_t *nb = R_Malloc(cap * sizeof(uint32_t));
    if (gl_gpu_lm.tile_scratch && gl_gpu_lm.tile_scratch_cap)
        memcpy(nb, gl_gpu_lm.tile_scratch, gl_gpu_lm.tile_scratch_cap * sizeof(uint32_t));
    Z_Free(gl_gpu_lm.tile_scratch);
    gl_gpu_lm.tile_scratch = nb;
    gl_gpu_lm.tile_scratch_cap = cap;
    return true;
}

static void GL_GpuLm_DispatchUpdates(void)
{
    if (!gl_gpu_lm.active || !glr.fd.lightstyles || !lm.nummaps)
        return;

    gl_gpu_lm_params_t params;
    bool style_changed[MAX_LIGHTSTYLES];
    bool any_style_changed = false;
    for (int i = 0; i < MAX_LIGHTSTYLES; i++) {
        const lightstyle_t *st = LIGHT_STYLE(i);
        float w = st->white;
        params.weights[i] = w;
        bool diff = !gl_gpu_lm.cached_styles_valid || fabsf(w - gl_gpu_lm.cached_styles[i]) > 0.0001f;
        style_changed[i] = diff;
        if (diff)
            any_style_changed = true;
    }

    const bool gains_changed = !gl_gpu_lm.cached_styles_valid ||
                               gl_gpu_lm.cached_shift != gl_static.lightmap_shift ||
                               gl_gpu_lm.cached_cap != gl_static.map_overbright_cap ||
                               fabsf(gl_gpu_lm.cached_scale - lm.scale) > 0.0001f;

    if (!any_style_changed && !gains_changed)
        return;

    const bool rebuild_all = gains_changed || style_changed[0];
    const uint32_t scan_count = rebuild_all ? gl_gpu_lm.num_faces : gl_gpu_lm.num_animated;

    // Count tiles per lightmap page so we can batch into one compute dispatch per dirty page.
    uint32_t page_tile_counts[LM_MAX_LIGHTMAPS];
    memset(page_tile_counts, 0, sizeof(page_tile_counts));
    uint32_t total_tiles = 0;

    for (uint32_t idx = 0; idx < scan_count; idx++) {
        uint32_t fi = rebuild_all ? idx : gl_gpu_lm.animated_indices[idx];
        const gl_gpu_lm_face_t *f = &gl_gpu_lm.faces[fi];
        if (!rebuild_all) {
            uint32_t ns = f->num_styles_flags & 0xFFu;
            bool dirty = false;
            for (uint32_t s = 0; s < ns; s++) {
                uint32_t st = (f->packed_styles >> (s * 8u)) & 0xFFu;
                if (style_changed[st]) {
                    dirty = true;
                    break;
                }
            }
            if (!dirty)
                continue;
        }
        uint32_t tw = (f->width + 7u) >> 3;
        uint32_t th = (f->height + 7u) >> 3;
        uint32_t nt = tw * th;
        if (f->page_index < (uint32_t)lm.nummaps) {
            page_tile_counts[f->page_index] += nt;
            total_tiles += nt;
        }
    }

    for (int i = 0; i < MAX_LIGHTSTYLES; i++)
        gl_gpu_lm.cached_styles[i] = params.weights[i];
    gl_gpu_lm.cached_shift = gl_static.lightmap_shift;
    gl_gpu_lm.cached_cap = gl_static.map_overbright_cap;
    gl_gpu_lm.cached_scale = lm.scale;
    gl_gpu_lm.cached_styles_valid = true;

    if (total_tiles == 0)
        return;

    uint32_t page_offsets[LM_MAX_LIGHTMAPS];
    uint32_t page_write[LM_MAX_LIGHTMAPS];
    uint32_t running = 0;
    for (int p = 0; p < lm.nummaps; p++) {
        page_offsets[p] = running;
        page_write[p] = running;
        running += page_tile_counts[p];
    }

    GL_GpuLm_EnsureTileScratch((size_t)total_tiles * 2u);
    uint32_t *tiles = gl_gpu_lm.tile_scratch;

    for (uint32_t idx = 0; idx < scan_count; idx++) {
        uint32_t fi = rebuild_all ? idx : gl_gpu_lm.animated_indices[idx];
        const gl_gpu_lm_face_t *f = &gl_gpu_lm.faces[fi];
        if (f->page_index >= (uint32_t)lm.nummaps)
            continue;
        if (!rebuild_all) {
            uint32_t ns = f->num_styles_flags & 0xFFu;
            bool dirty = false;
            for (uint32_t s = 0; s < ns; s++) {
                uint32_t st = (f->packed_styles >> (s * 8u)) & 0xFFu;
                if (style_changed[st]) {
                    dirty = true;
                    break;
                }
            }
            if (!dirty)
                continue;
        }
        uint32_t tw = (f->width + 7u) >> 3;
        uint32_t th = (f->height + 7u) >> 3;
        uint32_t wpos = page_write[f->page_index];
        for (uint32_t ty = 0; ty < th; ty++) {
            for (uint32_t tx = 0; tx < tw; tx++) {
                tiles[wpos * 2u + 0u] = fi;
                tiles[wpos * 2u + 1u] = (tx << 16) | ty;
                wpos++;
            }
        }
        page_write[f->page_index] = wpos;
    }

    glCpuProfileGuard_t cpu = GL_ProfileCpuBegin(GL_CPU_PROFILE_UPLOAD_LIGHTMAPS);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("gpu lightmap compose");
    glGpuProfileGuard_t gpu = GL_ProfileGpuBegin(GL_GPU_PROFILE_LIGHTMAP_UPDATE);

    params.shift = gl_static.lightmap_shift;
    params.cap = gl_static.map_overbright_cap;
    params.scale = lm.scale;
    params.num_tiles = total_tiles;

    GLuint prog = gl_gpu_lm.is_hdr ? gl_gpu_lm.program_hdr : gl_gpu_lm.program_ldr;
    GLint loc_base = gl_gpu_lm.is_hdr ? gl_gpu_lm.loc_tile_base_hdr : gl_gpu_lm.loc_tile_base_ldr;
    GLenum img_fmt = gl_gpu_lm.is_hdr ? GL_RGBA16F : GL_RGBA8;

    /* Triple-buffered per-dispatch SSBOs avoid driver orphaning stalls on lightstyle ticks */
    const unsigned ring = (gl_gpu_lm.ring_cursor++) % GL_RING_FRAMES;
    const GLuint tile_buf = gl_gpu_lm.tile_ssbo[ring];
    const GLuint params_buf = gl_gpu_lm.params_ssbo[ring];

    size_t total_tile_bytes = (size_t)total_tiles * 2u * sizeof(uint32_t);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, tile_buf);
    if (total_tile_bytes > gl_gpu_lm.tile_ssbo_cap[ring]) {
        size_t new_cap = max(total_tile_bytes, (size_t)16384u);
        qglBufferData(GL_SHADER_STORAGE_BUFFER, (GLsizeiptr)new_cap, NULL, GL_DYNAMIC_DRAW);
        gl_gpu_lm.tile_ssbo_cap[ring] = new_cap;
    }
    qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)total_tile_bytes, tiles);

    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, params_buf);
    qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)sizeof(params), &params);

    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 4, gl_gpu_lm.face_ssbo);
    gls.shadow_pages_ssbo_bound = 0;
    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 5, gl_gpu_lm.luxel_ssbo);
    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 6, tile_buf);
    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, params_buf);
    qglUseProgram(prog);
    gls.current_program = prog;

    for (int p = 0; p < lm.nummaps; p++) {
        uint32_t nt = page_tile_counts[p];
        if (!nt)
            continue;
        if (loc_base != -1)
            qglUniform1i(loc_base, (GLint)page_offsets[p]);
        qglBindImageTexture(0, lm.texnums[p], 0, GL_FALSE, 0, GL_WRITE_ONLY, img_fmt);
        qglDispatchCompute(nt, 1, 1);
        c.lightTexels += (int)(nt * 64u);
    }

    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    qglMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT);
    GL_Shadow_BindPageSsbo();
    GL_RestoreShaderProgram();

    GL_ProfileGpuEnd(&gpu);
    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
}

/*
=============================================================================

LIGHTMAP COLOR ADJUSTING

=============================================================================
*/

static inline void
adjust_color_f(vec_t *out, const vec_t *in, float add, float modulate, float scale, bool clamp)
{
    float r, g, b, y, max;

    // add & modulate
    r = (in[0] + add) * modulate;
    g = (in[1] + add) * modulate;
    b = (in[2] + add) * modulate;

    // catch negative lights
    if (r < 0) r = 0;
    if (g < 0) g = 0;
    if (b < 0) b = 0;

    // determine the brightest of the three color components
    max = g;
    if (r > max)
        max = r;
    if (b > max)
        max = b;

    // rescale all the color components if the intensity of the greatest
    // channel exceeds 1.0
    if (clamp && max > 255) {
        y = 255.0f / max;
        r *= y;
        g *= y;
        b *= y;
    }

    // transform to grayscale by replacing color components with
    // overall pixel luminance computed from weighted color sum
    if (scale != 1) {
        y = LUMINANCE(r, g, b);
        r = y + (r - y) * scale;
        g = y + (g - y) * scale;
        b = y + (b - y) * scale;
    }

    out[0] = r;
    out[1] = g;
    out[2] = b;
}

void GL_AdjustColor(vec3_t color)
{
    adjust_color_f(color, color, lm.add, gl_static.entity_modulate, lm.scale, false);
    VectorScale(color, (1.0f / 255), color);
}

/*
=============================================================================

DYNAMIC BLOCKLIGHTS

=============================================================================
*/

#define MAX_LIGHTMAP_EXTENTS    513
#define MAX_BLOCKLIGHTS         (MAX_LIGHTMAP_EXTENTS * MAX_LIGHTMAP_EXTENTS)

#define LM_PIXELS(map, s, t)    ((map)->buffer + ((t) << lm.block_shift) + ((s) << lm.pixel_shift))

static float blocklights[MAX_BLOCKLIGHTS * 3];
static uint8_t blocklights_sky[MAX_BLOCKLIGHTS];

static void put_blocklights(const mface_t *surf)
{
    float add, modulate, scale = lm.scale;
    int i, j, smax, tmax, stride = 1 << lm.block_shift;
    const float *bl;
    byte *out;

    if (gl_static.use_shaders) {
        add = 0;
        modulate = 1;
    } else {
        add = lm.add;
        modulate = lm.modulate;
    }

    smax = surf->lm_width;
    tmax = surf->lm_height;

    const bsp_t *bsp = gl_static.world.cache;
    const int face_idx = (bsp && bsp->faces && surf >= bsp->faces &&
                          surf < bsp->faces + bsp->numfaces)
                             ? (int)(surf - bsp->faces) : -1;
    const float face_sky = R_MapLights_GetFaceSkyExposure(face_idx);
    const byte face_sky_u8 = (byte)Q_clip((int)(face_sky * 255.0f + 0.5f), 0, 255);
    bool per_luxel_sky = false;
    if (gl_static.use_shaders && face_idx >= 0 &&
        smax * tmax <= MAX_BLOCKLIGHTS &&
        R_MapLights_IsFaceSkyMixed(face_idx)) {
        per_luxel_sky = R_MapLights_BuildFaceLuxelSky(
            bsp, face_idx, surf, blocklights_sky, smax, tmax);
    }

    out = LM_PIXELS(surf->light_m, surf->light_s, surf->light_t);

    if (lm.is_hdr) {
        const uint16_t face_half_sky = R_FloatToHalf(face_sky);
        for (i = 0, bl = blocklights; i < tmax; i++, out += stride) {
            uint16_t *dst = (uint16_t *)out;
            for (j = 0; j < smax; j++, bl += 3, dst += 4) {
                vec3_t tmp;
                adjust_color_f(tmp, bl, add, modulate, scale, false);
                dst[0] = R_FloatToHalf(min(tmp[0] * (1.0f / 255.0f), 65000.0f));
                dst[1] = R_FloatToHalf(min(tmp[1] * (1.0f / 255.0f), 65000.0f));
                dst[2] = R_FloatToHalf(min(tmp[2] * (1.0f / 255.0f), 65000.0f));
                dst[3] = per_luxel_sky
                    ? R_FloatToHalf((float)blocklights_sky[i * smax + j] * (1.0f / 255.0f))
                    : face_half_sky;
            }
        }
        return;
    }

    for (i = 0, bl = blocklights; i < tmax; i++, out += stride) {
        byte *dst;
        for (j = 0, dst = out; j < smax; j++, bl += 3, dst += 4) {
            vec3_t tmp;
            adjust_color_f(tmp, bl, add, modulate, scale, true);
            dst[0] = (byte)tmp[0];
            dst[1] = (byte)tmp[1];
            dst[2] = (byte)tmp[2];
            dst[3] = per_luxel_sky ? blocklights_sky[i * smax + j] : face_sky_u8;
        }
    }
}

static void add_dynamic_lights(const mface_t *surf)
{
    const dlight_t  *light;
    vec3_t          point;
    vec2_t          local;
    vec_t           s_scale, t_scale, sd, td;
    vec_t           dist, rad, minlight, scale, frac;
    float           *bl;
    int             i, smax, tmax, s, t;

    smax = surf->lm_width;
    tmax = surf->lm_height;
    s_scale = surf->lm_scale[0];
    t_scale = surf->lm_scale[1];

    for (i = 0; i < glr.fd.num_dlights; i++) {
        if (!(surf->dlightbits & BIT_ULL(i)))
            continue;

        light = &glr.fd.dlights[i];
        dist = PlaneDiffFast(light->transformed, surf->plane);
        rad = light->radius - fabsf(dist);
        if (rad < DLIGHT_CUTOFF)
            continue;

        if (gl_dlight_falloff->integer) {
            minlight = rad - DLIGHT_CUTOFF * 0.8f;
            scale = rad / minlight; // fall off from rad to 0
        } else {
            minlight = rad - DLIGHT_CUTOFF;
            scale = 1;              // fall off from rad to minlight
        }

        scale *= light->intensity;

        VectorMA(light->transformed, -dist, surf->plane->normal, point);

        local[0] = DotProduct(point, surf->lm_axis[0]) + surf->lm_offset[0];
        local[1] = DotProduct(point, surf->lm_axis[1]) + surf->lm_offset[1];

        bl = blocklights;
        for (t = 0; t < tmax; t++) {
            td = fabsf(local[1] - t) * t_scale;
            for (s = 0; s < smax; s++) {
                sd = fabsf(local[0] - s) * s_scale;
                if (sd > td)
                    dist = sd + td * 0.5f;
                else
                    dist = td + sd * 0.5f;
                if (dist < minlight) {
                    frac = rad - dist * scale;
                    VectorMA(bl, frac, light->color, bl);
                }
                bl += 3;
            }
        }
    }
}

static void add_light_styles(mface_t *surf)
{
    const bsp_t *bsp = gl_static.world.cache;
    const int face_idx = (bsp && bsp->faces && surf >= bsp->faces && surf < bsp->faces + bsp->numfaces)
                       ? (int)(surf - bsp->faces) : -1;
    const int nstyles = (face_idx >= 0) ? RLIT_FaceStyleCount(bsp, face_idx) : (int)surf->numstyles;
    const lightstyle_t *style;
    const byte *src;
    float *bl;
    int i, j, size = surf->lm_width * surf->lm_height;
    int shift = gl_static.lightmap_shift;

    if (nstyles <= 0) {
        // should this ever happen?
        memset(blocklights, 0, sizeof(blocklights[0]) * size * 3);
        return;
    }

    const uint32_t *hdr_src_ptr = (face_idx >= 0) ? RLIT_FaceLightmapHDR(bsp, face_idx) : surf->lightmap_hdr;
    const byte *rgb_src_ptr = (face_idx >= 0) ? RLIT_FaceLightmapRGB(bsp, face_idx) : surf->lightmap;

    if (lm.is_hdr && hdr_src_ptr) {
        const float shift_scale = (shift > 0) ? (float)(1 << shift)
                                : (shift < 0) ? (1.0f / (float)(1 << -shift))
                                : 1.0f;
        const float base_scale = 255.0f * shift_scale;
        const uint32_t *hsrc = hdr_src_ptr;

        int st0 = (face_idx >= 0) ? RLIT_FaceStyleAt(bsp, face_idx, 0) : (int)surf->styles[0];
        style = LIGHT_STYLE((st0 >= 0 && st0 < MAX_LIGHTSTYLES) ? st0 : 0);
        bl = blocklights;
        {
            const float factor = style->white * base_scale;
            for (j = 0; j < size; j++, bl += 3, hsrc++) {
                float rgb[3];
                Q1_BSP_DecodeRGB9E5Float(*hsrc, rgb);
                VectorScale(rgb, factor, bl);
            }
        }
        surf->stylecache[0] = style->white;

        for (i = 1; i < nstyles; i++) {
            int sti = (face_idx >= 0) ? RLIT_FaceStyleAt(bsp, face_idx, i) : (int)surf->styles[i];
            style = LIGHT_STYLE((sti >= 0 && sti < MAX_LIGHTSTYLES) ? sti : 0);
            bl = blocklights;
            const float factor = style->white * base_scale;
            for (j = 0; j < size; j++, bl += 3, hsrc++) {
                float rgb[3];
                Q1_BSP_DecodeRGB9E5Float(*hsrc, rgb);
                VectorMA(bl, factor, rgb, bl);
            }
            if (i < MAX_LIGHTMAPS)
                surf->stylecache[i] = style->white;
        }
        return;
    }

    // init primary lightmap
    {
        int st0 = (face_idx >= 0) ? RLIT_FaceStyleAt(bsp, face_idx, 0) : (int)surf->styles[0];
        style = LIGHT_STYLE((st0 >= 0 && st0 < MAX_LIGHTSTYLES) ? st0 : 0);
    }

    src = rgb_src_ptr ? rgb_src_ptr : surf->lightmap;
    bl = blocklights;
    if (!shift) {
        if (style->white == 1) {
            for (j = 0; j < size; j++, bl += 3, src += 3)
                VectorCopy(src, bl);
        } else {
            for (j = 0; j < size; j++, bl += 3, src += 3)
                VectorScale(src, style->white, bl);
        }
    } else {
        for (j = 0; j < size; j++, bl += 3, src += 3) {
            vec3_t shifted;
            GL_ShiftLightmapBytes(src, shifted);
            if (style->white == 1)
                VectorCopy(shifted, bl);
            else
                VectorScale(shifted, style->white, bl);
        }
    }

    surf->stylecache[0] = style->white;

    // add remaining lightmaps (supports >4 styles/face via RLIT LMSTYLE/LMSTYLE16)
    for (i = 1; i < nstyles; i++) {
        int sti = (face_idx >= 0) ? RLIT_FaceStyleAt(bsp, face_idx, i) : (int)surf->styles[i];
        style = LIGHT_STYLE((sti >= 0 && sti < MAX_LIGHTSTYLES) ? sti : 0);

        bl = blocklights;
        if (!shift) {
            for (j = 0; j < size; j++, bl += 3, src += 3)
                VectorMA(bl, style->white, src, bl);
        } else {
            for (j = 0; j < size; j++, bl += 3, src += 3) {
                vec3_t shifted;
                GL_ShiftLightmapBytes(src, shifted);
                VectorMA(bl, style->white, shifted, bl);
            }
        }

        if (i < MAX_LIGHTMAPS)
            surf->stylecache[i] = style->white;
    }
}

static void update_dynamic_lightmap(mface_t *surf)
{
    int s0, t0, s1, t1;

    // add all the lightmaps
    add_light_styles(surf);

    // add all the dynamic lights
    if (!gl_backend->use_per_pixel_lighting()) {
        if (surf->dlightframe == glr.dlightframe)
            add_dynamic_lights(surf);
        else
            surf->dlightframe = 0;
    }

    // put into texture format
    put_blocklights(surf);

    // add to dirty region
    s0 = surf->light_s;
    t0 = surf->light_t;

    s1 = s0 + surf->lm_width;
    t1 = t0 + surf->lm_height;

    lightmap_t *m = surf->light_m;

    m->mins[0] = min(m->mins[0], s0);
    m->mins[1] = min(m->mins[1], t0);

    m->maxs[0] = max(m->maxs[0], s1);
    m->maxs[1] = max(m->maxs[1], t1);
}

static void LM_RebuildSurfaces(void);
static bool no_lightmaps(void);

// updates lightmaps in RAM (skipped when PERF-08 GPU compute lightstyles is active)
void GL_PushLights(mface_t *surf)
{
    const lightstyle_t *style;
    int i;

    if (!surf->light_m) {
        return;
    }

    if (gl_gpu_lm.active) {
        if (r_gpu_lightstyles && r_gpu_lightstyles->integer &&
            gl_backend->use_per_pixel_lighting()) {
            return;
        }
        // Live rollback to CPU path: restore CPU buffers and rebuild once.
        LM_RebuildSurfaces();
    }

    if (!surf->light_m->buffer) {
        return;
    }

    // dynamic this frame or dynamic previously
    if (surf->dlightframe && !gl_backend->use_per_pixel_lighting()) {
        update_dynamic_lightmap(surf);
        return;
    }

    // check for light style updates
    for (i = 0; i < surf->numstyles; i++) {
        style = LIGHT_STYLE(surf->styles[i]);
        if (style->white != surf->stylecache[i]) {
            update_dynamic_lightmap(surf);
            return;
        }
    }
    if (gl_static.world.cache && gl_static.world.cache->relight &&
        gl_static.world.cache->relight->any_face_exceeds_4_styles) {
        int face_idx = (int)(surf - gl_static.world.cache->faces);
        if (RLIT_FaceStyleCount(gl_static.world.cache, face_idx) > MAX_LIGHTMAPS) {
            update_dynamic_lightmap(surf);
            return;
        }
    }
}

static void clear_dirty_region(lightmap_t *m)
{
    m->mins[0] = lm.block_size;
    m->mins[1] = lm.block_size;
    m->maxs[0] = 0;
    m->maxs[1] = 0;
}

// uploads dirty lightmap regions to GL (or runs PERF-08 GPU compute lightstyles)
void GL_UploadLightmaps(void)
{
    lightmap_t *m;
    bool any_dirty = false;
    int i;

    const bool cur_indirect = RLIT_UseIndirectLightmaps();
    if (cur_indirect != gl_lm_cached_relight_indirect) {
        gl_lm_cached_relight_indirect = cur_indirect;
        if (gl_static.world.cache && gl_static.world.cache->relight &&
            gl_static.world.cache->relight->has_indirect_lightmaps) {
            GL_GpuLm_FreeMapData();
            LM_RebuildSurfaces();
        }
    }

    const uint32_t cur_sky_gen = R_MapLights_GetSkyDataGeneration();
    if (cur_sky_gen != gl_lm_cached_sky_gen) {
        gl_lm_cached_sky_gen = cur_sky_gen;
        if (gl_static.world.cache && lm.nummaps > 0 && !no_lightmaps()) {
            GL_GpuLm_FreeMapData();
            LM_RebuildSurfaces();
        }
    }

    const bool want_gpu = r_gpu_lightstyles && r_gpu_lightstyles->integer &&
                          GL_GpuLm_HardwareSupported() && lm.nummaps > 0 && !no_lightmaps();
    if (want_gpu && !gl_gpu_lm.active && !gl_gpu_lm.build_attempted) {
        GL_GpuLm_BuildMapData();
    } else if (!want_gpu) {
        gl_gpu_lm.build_attempted = false;
        if (gl_gpu_lm.active) {
            LM_RebuildSurfaces();
        }
    }

    if (gl_gpu_lm.active) {
        GL_GpuLm_DispatchUpdates();
        return;
    }

    for (i = 0, m = lm.lightmaps; i < lm.nummaps; i++, m++) {
        if (m->mins[0] < m->maxs[0] && m->mins[1] < m->maxs[1]) {
            any_dirty = true;
            break;
        }
    }
    if (!any_dirty)
        return;

    glCpuProfileGuard_t cpu =
        GL_ProfileCpuBegin(GL_CPU_PROFILE_UPLOAD_LIGHTMAPS);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("lightmap upload");
    glGpuProfileGuard_t gpu =
        GL_ProfileGpuBegin(GL_GPU_PROFILE_LIGHTMAP_UPDATE);
    bool set = false;

    for (i = 0, m = lm.lightmaps; i < lm.nummaps; i++, m++) {
        int x, y, w, h;

        if (m->mins[0] >= m->maxs[0] || m->mins[1] >= m->maxs[1])
            continue;

        x = m->mins[0];
        y = m->mins[1];
        w = m->maxs[0] - x;
        h = m->maxs[1] - y;

        if (!(gl_config.caps & QGL_CAP_UNPACK_SUBIMAGE)) {
            x = 0;
            w = lm.block_size;
        } else if (!set) {
            qglPixelStorei(GL_UNPACK_ROW_LENGTH, lm.block_size);
            set = true;
        }

        // upload lightmap subimage
        GL_ForceTexture(TMU_LIGHTMAP, lm.texnums[i]);
        qglTexSubImage2D(GL_TEXTURE_2D, 0, x, y, w, h,
                         GL_RGBA, lm.is_hdr ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE,
                         LM_PIXELS(m, x, y));
        clear_dirty_region(m);
        c.texUploads++;
        c.lightTexels += w * h;
        c.textureUploadBytes += (uint64_t)w * (uint64_t)h * (lm.is_hdr ? 8ULL : 4ULL);
    }

    if (set)
        qglPixelStorei(GL_UNPACK_ROW_LENGTH, 0);

    GL_ProfileGpuEnd(&gpu);
    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
}

/*
=============================================================================

LIGHTMAPS BUILDING

=============================================================================
*/

#define LM_AllocBlock(w, h, s, t) \
    GL_AllocBlock(lm.block_size, lm.block_size, lm.inuse, w, h, s, t)

static void LM_RecycleBindlessTexnums(void)
{
    GL_WorldMdi_Free();
    for (int i = 0; i < LM_MAX_LIGHTMAPS; i++) {
        if (!lm.bindless_locked[i])
            continue;
        if (lm.texnums[i]) {
            if (gls.texnums[TMU_LIGHTMAP] == lm.texnums[i])
                gls.texnums[TMU_LIGHTMAP] = 0;
            qglDeleteTextures(1, &lm.texnums[i]);
            qglGenTextures(1, &lm.texnums[i]);
        }
        lm.bindless_locked[i] = false;
    }
}

static byte *lm_deluxe_buf;

static void LM_FreeBuffers(void)
{
    GL_GpuLm_FreeMapData();
    LM_RecycleBindlessTexnums();
    for (int i = 0; i < LM_MAX_LIGHTMAPS; i++) {
        Z_Free(lm.lightmaps[i].buffer);
        lm.lightmaps[i].buffer = NULL;
    }
    Z_Freep(&lm_deluxe_buf);
    lm.has_deluxemap = false;
    lm.nummaps = 0;
    lm.maxmaps = 0;
    lm.dirty = false;
}

static bool LM_EnsureBuffer(int index)
{
    if (index < 0 || index >= lm.maxmaps)
        return false;
    if (!lm.lightmaps[index].buffer)
        lm.lightmaps[index].buffer = R_Mallocz(lm.block_bytes);
    return lm.lightmaps[index].buffer != NULL;
}

static void LM_InitBlock(void)
{
    memset(lm.inuse, 0, sizeof(lm.inuse));
    if (LM_EnsureBuffer(lm.nummaps))
        memset(lm.lightmaps[lm.nummaps].buffer, 0, lm.block_bytes);
    if (lm.has_deluxemap) {
        size_t db = (size_t)lm.block_size * (size_t)lm.block_size * 4u;
        if (!lm_deluxe_buf)
            lm_deluxe_buf = R_Malloc(db);
        for (size_t p = 0; p < db; p += 4u) {
            lm_deluxe_buf[p + 0] = 128;
            lm_deluxe_buf[p + 1] = 128;
            lm_deluxe_buf[p + 2] = 255;
            lm_deluxe_buf[p + 3] = 0;
        }
    }
}

static void LM_UploadBlock(void)
{
    if (!lm.dirty)
        return;

    Q_assert(lm.nummaps < lm.maxmaps);

    lightmap_t *m = &lm.lightmaps[lm.nummaps];
    clear_dirty_region(m);

    GL_ForceTexture(TMU_LIGHTMAP, lm.texnums[lm.nummaps]);
    GLint internal_fmt = lm.is_hdr ? GL_RGBA16F
        : (gl_static.use_shaders ? GL_RGBA8 : lm.comp);
    qglTexImage2D(GL_TEXTURE_2D, 0, internal_fmt,
                  lm.block_size, lm.block_size, 0,
                  GL_RGBA, lm.is_hdr ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE,
                  m->buffer);
    const GLint lm_filter = (r_lightmap_nearest && r_lightmap_nearest->integer)
        ? GL_NEAREST : GL_LINEAR;
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, lm_filter);
    qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, lm_filter);

    if (lm.has_deluxemap && lm_deluxe_buf && lm.deluxe_texnums[lm.nummaps]) {
        GL_ForceTexture(TMU_DELUXEMAP, lm.deluxe_texnums[lm.nummaps]);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8,
                      lm.block_size, lm.block_size, 0,
                      GL_RGBA, GL_UNSIGNED_BYTE, lm_deluxe_buf);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }

    lm.nummaps++;
    lm.dirty = false;
    c.textureUploadBytes += lm.block_bytes;
}

void GL_UpdateLightmapFilter(void)
{
    const bool nearest = r_lightmap_nearest && r_lightmap_nearest->integer != 0;
    const GLint filter = nearest ? GL_NEAREST : GL_LINEAR;
    bool any_bindless_locked = false;

    for (int i = 0; i < lm.nummaps; i++) {
        if (!lm.texnums[i])
            continue;
        if (lm.bindless_locked[i]) {
            any_bindless_locked = true;
            continue;
        }
        GL_ForceTexture(TMU_LIGHTMAP, lm.texnums[i]);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
    }

    if (qglBindSampler) {
        if (nearest && any_bindless_locked) {
            if (!gl_static.lm_nearest_sampler && qglGenSamplers && qglSamplerParameteri) {
                qglGenSamplers(1, &gl_static.lm_nearest_sampler);
                if (gl_static.lm_nearest_sampler) {
                    qglSamplerParameteri(gl_static.lm_nearest_sampler,
                                         GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    qglSamplerParameteri(gl_static.lm_nearest_sampler,
                                         GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                    qglSamplerParameteri(gl_static.lm_nearest_sampler,
                                         GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                    qglSamplerParameteri(gl_static.lm_nearest_sampler,
                                         GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                }
            }
            GL_BindSampler(TMU_LIGHTMAP, gl_static.lm_nearest_sampler);
        } else {
            GL_BindSampler(TMU_LIGHTMAP, 0);
        }
    }
}

static void build_style_map(int dynamic)
{
    int i;

    if (!dynamic) {
        // make all styles fullbright
        memset(gl_static.lightstylemap, 0, sizeof(gl_static.lightstylemap));
        return;
    }

    for (i = 0; i < MAX_LIGHTSTYLES; i++)
        gl_static.lightstylemap[i] = i;

    if (dynamic != 1) {
        // make dynamic styles fullbright
        for (i = 1; i < 32; i++)
            gl_static.lightstylemap[i] = 0;
    }
}

static bool no_lightmaps(void)
{
    return gl_fullbright->integer || gl_vertexlight->integer;
}

static void LM_BeginBuilding(void)
{
    const bsp_t *bsp = gl_static.world.cache;
    int size_shift, bits;

    // start up with fullbright styles
    build_style_map(0);

    // lightmap textures are not deleted from memory when changing maps,
    // they are merely reused; page CPU buffers are allocated on demand and
    // released between maps to avoid pinning 64 MiB of static BSS.
    LM_FreeBuffers();
    gl_lm_cached_sky_gen = R_MapLights_GetSkyDataGeneration();

    if (no_lightmaps())
        return;

    // use larger lightmaps for DECOUPLED_LM maps
    if (gl_lightmap_bits->integer)
        bits = Cvar_ClampInteger(gl_lightmap_bits, 7, 10);
    else
        bits = 8 + bsp->lm_decoupled * 2;

    // clamp to maximum texture size
    bits = min(bits, gl_config.max_texture_size_log2);

    lm.is_hdr = bsp && bsp->lightmap_hdr != NULL && gl_static.use_shaders &&
                (gl_config.ver_gl >= QGL_VER(3, 0) ||
                 gl_config.ver_es >= QGL_VER(3, 0));
    lm.pixel_shift = lm.is_hdr ? 3 : 2;
    lm.block_size = 1 << bits;
    lm.block_shift = bits + lm.pixel_shift;

    size_shift = bits * 2 + lm.pixel_shift;
    lm.block_bytes = 1 << size_shift;
    lm.maxmaps = min((int)(LM_MAX_TOTAL_BYTES >> size_shift), LM_MAX_LIGHTMAPS);
    lm.has_deluxemap = (bsp && bsp->deluxemap != NULL);

    Com_DPrintf("%s: %d lightmaps max, %d block size (%s%s)\n", __func__,
                lm.maxmaps, lm.block_size, lm.is_hdr ? "RGBA16F HDR" : "RGBA8",
                lm.has_deluxemap ? ", BSPX DELUXEMAP" : "");

    LM_InitBlock();
}

static void LM_EndBuilding(void)
{
    // vertex lighting implies fullbright styles
    if (no_lightmaps())
        return;

    // upload the last lightmap
    LM_UploadBlock();
    Z_Freep(&lm_deluxe_buf);

    // now build the real lightstyle map
    build_style_map(gl_dynamic->integer);

    // PERF-08: Hand off animated lightmap composition to GPU compute when supported
    GL_GpuLm_BuildMapData();

    Com_DPrintf("%s: %d lightmaps built\n", __func__, lm.nummaps);
}

static void build_primary_lightmap(mface_t *surf)
{
    // add all the lightmaps
    add_light_styles(surf);

    surf->dlightframe = 0;

    // put into texture format
    put_blocklights(surf);
}

static void LM_BuildSurface(mface_t *surf)
{
    int smax, tmax, s, t;

    if (lm.nummaps >= lm.maxmaps)
        return;     // can't have any more

    smax = surf->lm_width;
    tmax = surf->lm_height;

    if (!LM_AllocBlock(smax, tmax, &s, &t)) {
        const bool optional_liquid = (surf->drawflags & SURF_WARP) != 0;
        if (optional_liquid && lm.nummaps + 1 >= lm.maxmaps) {
            return;
        }
        LM_UploadBlock();
        if (lm.nummaps >= lm.maxmaps) {
            if (!optional_liquid)
                Com_EPrintf("%s: too many lightmaps\n", __func__);
            return;
        }
        LM_InitBlock();
        if (!LM_AllocBlock(smax, tmax, &s, &t)) {
            if (!optional_liquid)
                Com_EPrintf("%s: LM_AllocBlock(%d, %d) failed\n",
                            __func__, smax, tmax);
            return;
        }
    }

    lm.dirty = true;

    // store the surface lightmap parameters
    surf->light_s = s;
    surf->light_t = t;
    surf->light_m = &lm.lightmaps[lm.nummaps];

    // build the primary lightmap
    build_primary_lightmap(surf);

    if (lm.has_deluxemap && lm_deluxe_buf && surf->deluxemap) {
        const byte *src = surf->deluxemap;
        for (int ty = 0; ty < tmax; ty++) {
            byte *dst = lm_deluxe_buf + (((size_t)(t + ty) * (size_t)lm.block_size) + (size_t)s) * 4u;
            for (int tx = 0; tx < smax; tx++) {
                dst[0] = src[0];
                dst[1] = src[1];
                dst[2] = src[2];
                dst[3] = 255;
                src += 3;
                dst += 4;
            }
        }
    }
}

static void LM_RebuildSurfaces(void)
{
    const bsp_t *bsp = gl_static.world.cache;
    mface_t *surf;
    lightmap_t *m;
    int i;

    build_style_map(gl_dynamic->integer);

    if (!lm.nummaps)
        return;

    if (gl_gpu_lm.active) {
        if (r_gpu_lightstyles && r_gpu_lightstyles->integer &&
            GL_GpuLm_HardwareSupported()) {
            gl_gpu_lm.cached_styles_valid = false;
            return;
        }
        GL_GpuLm_FreeMapData();
    }

    for (i = 0; i < lm.nummaps; i++) {
        if (!LM_EnsureBuffer(i))
            return;
    }

    for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++)
        if (surf->light_m)
            build_primary_lightmap(surf);

    // upload all lightmaps
    LM_RecycleBindlessTexnums();
    GLint internal_fmt = lm.is_hdr ? GL_RGBA16F
        : (gl_static.use_shaders ? GL_RGBA8 : lm.comp);
    const GLint lm_filter = (r_lightmap_nearest && r_lightmap_nearest->integer)
                                ? GL_NEAREST : GL_LINEAR;
    for (i = 0, m = lm.lightmaps; i < lm.nummaps; i++, m++) {
        GL_ForceTexture(TMU_LIGHTMAP, lm.texnums[i]);
        qglTexImage2D(GL_TEXTURE_2D, 0, internal_fmt,
                      lm.block_size, lm.block_size, 0,
                      GL_RGBA, lm.is_hdr ? GL_HALF_FLOAT : GL_UNSIGNED_BYTE,
                      m->buffer);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, lm_filter);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, lm_filter);
        clear_dirty_region(m);
        c.texUploads++;
        c.textureUploadBytes += lm.block_bytes;
    }
    GL_WorldMdi_Build();
}

/*
=============================================================================

POLYGONS BUILDING

=============================================================================
*/

#define DotProductDouble(x,y) \
    ((double)(x)[0]*(y)[0]+\
     (double)(x)[1]*(y)[1]+\
     (double)(x)[2]*(y)[2])

static int32_t fullbright_modified;
static int32_t vertexlight_modified;
static int32_t lightmap_bits_modified;

static uint32_t color_for_surface(const mface_t *surf)
{
    const bsp_t *bsp = gl_static.world.cache;
    if (bsp && bsp->q1_data && (surf->drawflags & SURF_WARP) && (surf->drawflags & SURF_TRANS_MASK)) {
        const q1_bsp_data_t *q1 = bsp->q1_data;
        int ti = (int)(surf->texinfo - bsp->texinfo);
        int mt_idx = (ti >= 0 && ti < bsp->numtexinfo && q1->texinfo_miptex) ? q1->texinfo_miptex[ti] : -1;
        q1_liquid_type_t lt = (mt_idx >= 0 && mt_idx < q1->num_miptex)
                                  ? q1->miptex[mt_idx].liquid_type
                                  : Q1_LIQUID_WATER;
        float la = Q1_CL_LiquidAlpha(lt);
        byte a = (byte)Q_clipf(la * 255.0f + 0.5f, 1.0f, 255.0f);
        return COLOR_RGBA(255, 255, 255, a).u32;
    }

    const kmq2_skin_script_t *sc = (surf->texinfo && surf->texinfo->kmq2_script)
                                 ? (const kmq2_skin_script_t *)surf->texinfo->kmq2_script : NULL;
    if (sc && sc->alpha < 1.0f) {
        byte a = (byte)Q_clipf(sc->alpha * 255.0f + 0.5f, 1.0f, 255.0f);
        return COLOR_RGBA(255, 255, 255, a).u32;
    }

    if (surf->drawflags & SURF_TRANS33)
        return gl_static.inverse_intensity_33;

    if (surf->drawflags & SURF_TRANS66)
        return gl_static.inverse_intensity_66;

    if (surf->drawflags & SURF_WARP)
        return gl_static.inverse_intensity_100;

    return COLOR_WHITE.u32;
}

static bool enable_intensity_for_surface(const mface_t *surf)
{
    const kmq2_skin_script_t *sc = (surf->texinfo && surf->texinfo->kmq2_script)
                                 ? (const kmq2_skin_script_t *)surf->texinfo->kmq2_script : NULL;
    if (sc && sc->lightmap && surf->lightmap)
        return true;

    // enable for any surface with a lightmap in BSPX maps
    if (surf->lightmap && gl_static.world.cache->has_bspx)
        return true;

    // enable for non-transparent, non-warped surfaces
    if (!(surf->drawflags & SURF_COLOR_MASK))
        return true;

    // enable for non-transparent lava (hack)
    if (!(surf->drawflags & SURF_TRANS_MASK) && strstr(surf->texinfo->name, "lava"))
        return true;

    return false;
}

static glStateBits_t statebits_for_surface(const mface_t *surf)
{
    glStateBits_t statebits = GLS_DEFAULT;

    if (surf->drawflags & SURF_SKY) {
        if (surf->texinfo->image->flags & IF_CLASSIC_SKY)
            return GLS_TEXTURE_REPLACE | GLS_CLASSIC_SKY;
        else
            return GLS_TEXTURE_REPLACE | GLS_DEFAULT_SKY;
    }

    if (gl_static.use_shaders) {
        // no inverse intensity
        if (!(surf->drawflags & SURF_TRANS_MASK))
            statebits |= GLS_TEXTURE_REPLACE;
        if (enable_intensity_for_surface(surf))
            statebits |= GLS_INTENSITY_ENABLE;
    } else {
        if (!(surf->drawflags & SURF_COLOR_MASK))
            statebits |= GLS_TEXTURE_REPLACE;
    }

    if (surf->drawflags & SURF_WARP) {
        statebits |= GLS_WARP_ENABLE;
        if (gl_static.use_shaders)
            statebits |= GLS_REFRACT_ENABLE;
    }

    if (surf->drawflags & SURF_TRANS_MASK)
        statebits |= GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE;
    else if (surf->drawflags & SURF_ALPHATEST)
        statebits |= GLS_ALPHATEST_ENABLE;

    if (surf->drawflags & SURF_FLOWING) {
        statebits |= GLS_SCROLL_ENABLE;
        if (surf->drawflags & SURF_WARP)
            statebits |= GLS_SCROLL_SLOW;
    }

    if (surf->drawflags & SURF_N64_SCROLL_X)
        statebits |= GLS_SCROLL_ENABLE | GLS_SCROLL_X;

    if (surf->drawflags & SURF_N64_SCROLL_Y)
        statebits |= GLS_SCROLL_ENABLE | GLS_SCROLL_Y;

    if (surf->drawflags & SURF_N64_SCROLL_FLIP)
        statebits |= GLS_SCROLL_FLIP;

    const kmq2_skin_script_t *sc = (surf->texinfo && surf->texinfo->kmq2_script)
                                 ? (const kmq2_skin_script_t *)surf->texinfo->kmq2_script : NULL;
    if (sc) {
        if (sc->twosided)
            statebits |= GLS_CULL_DISABLE;
        if (sc->alphatest)
            statebits |= GLS_ALPHATEST_ENABLE;
        if (sc->blend_add)
            statebits = (statebits & ~GLS_BLEND_MASK) | GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE;
        else if (sc->blend_alpha || sc->alpha < 1.0f)
            statebits = (statebits & ~GLS_BLEND_MASK) | GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE;
    }

    return statebits;
}

static void build_surface_poly(mface_t *surf, vec_t *vbo, size_t normal_index)
{
    const bsp_t *bsp = gl_static.world.cache;
    const msurfedge_t *src_surfedge;
    const mvertex_t *src_vert;
    const medge_t *src_edge;
    const mtexinfo_t *texinfo = surf->texinfo;
    const uint32_t color = color_for_surface(surf);
    vec2_t scale;
    double tc[2], mins[2], maxs[2];
    int i, bmins[2], bmaxs[2];

    // convert surface flags to state bits
    surf->statebits = statebits_for_surface(surf);

    // normalize texture coordinates (preserve original Q1 miptex dimensions even for HD overrides)
    int base_w = texinfo->image->width;
    int base_h = texinfo->image->height;
    if (bsp->q1_data && bsp->q1_data->texinfo_miptex) {
        int ti = (int)(texinfo - bsp->texinfo);
        if (ti >= 0 && ti < bsp->numtexinfo) {
            int mt_idx = bsp->q1_data->texinfo_miptex[ti];
            if (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex) {
                if (bsp->q1_data->miptex[mt_idx].width > 0)  base_w = bsp->q1_data->miptex[mt_idx].width;
                if (bsp->q1_data->miptex[mt_idx].height > 0) base_h = bsp->q1_data->miptex[mt_idx].height;
            }
        }
    }
    scale[0] = 1.0f / (float)max(base_w, 1);
    scale[1] = 1.0f / (float)max(base_h, 1);

    if (surf->drawflags & SURF_N64_UV) {
        scale[0] *= 0.5f;
        scale[1] *= 0.5f;
    }

    const int face_verts = (surf->subdiv_num_verts > 0 && !gl_static.world.vertices &&
                            gl_static.world.liquid_meshes)
        ? (int)surf->subdiv_num_verts : (int)surf->numsurfedges;
    const r_liquid_subdiv_mesh_t *subdiv_mesh = NULL;
    if (surf->subdiv_num_verts > 0 && !gl_static.world.vertices && gl_static.world.liquid_meshes) {
        int face_idx = (int)(surf - bsp->faces);
        if (face_idx >= 0 && face_idx < gl_static.world.num_liquid_meshes) {
            subdiv_mesh = &((const r_liquid_subdiv_mesh_t *)gl_static.world.liquid_meshes)[face_idx];
        }
    }

    mins[0] = mins[1] = 99999.0;
    maxs[0] = maxs[1] = -99999.0;

    if (subdiv_mesh && subdiv_mesh->verts && (int)subdiv_mesh->num_verts == face_verts) {
        vec3_t base_normal;
        VectorCopy(surf->plane->normal, base_normal);
        if (surf->drawflags & DSURF_PLANEBACK)
            VectorInverse(base_normal);

        for (i = 0; i < face_verts; i++) {
            const r_liquid_subdiv_vert_t *sv = &subdiv_mesh->verts[i];
            VectorCopy(sv->pos, vbo);
            WN32(vbo + 3, color);

            tc[0] = DotProductDouble(vbo, texinfo->axis[0]) + (double)texinfo->offset[0];
            tc[1] = DotProductDouble(vbo, texinfo->axis[1]) + (double)texinfo->offset[1];
            vbo[4] = (float)(tc[0] * (double)scale[0]);
            vbo[5] = (float)(tc[1] * (double)scale[1]);

            if (bsp->lm_decoupled) {
                vbo[6] = DotProduct(vbo, surf->lm_axis[0]) + surf->lm_offset[0];
                vbo[7] = DotProduct(vbo, surf->lm_axis[1]) + surf->lm_offset[1];
            } else {
                if (mins[0] > tc[0]) mins[0] = tc[0];
                if (maxs[0] < tc[0]) maxs[0] = tc[0];
                if (mins[1] > tc[1]) mins[1] = tc[1];
                if (maxs[1] < tc[1]) maxs[1] = tc[1];
                vbo[6] = (float)(tc[0] / 16.0);
                vbo[7] = (float)(tc[1] / 16.0);
            }

            /* Encode shoreline-pinned 3D wave weight in normal length [1..2] */
            const float nlen = 1.0f + Q_clipf(sv->wave_weight, 0.0f, 1.0f);
            VectorScale(base_normal, nlen, vbo + 8);
            vbo += VERTEX_SIZE;
        }
    } else {
        src_surfedge = surf->firstsurfedge;
        for (i = 0; i < surf->numsurfedges; i++) {
            src_edge = bsp->edges + src_surfedge->edge;
            src_vert = bsp->vertices + src_edge->v[src_surfedge->vert];
            src_surfedge++;

            // vertex coordinates
            VectorCopy(src_vert->point, vbo);

            // vertex color
            WN32(vbo + 3, color);

            // texture0 coordinates (retain full double precision through extent calc)
            tc[0] = DotProductDouble(vbo, texinfo->axis[0]) + (double)texinfo->offset[0];
            tc[1] = DotProductDouble(vbo, texinfo->axis[1]) + (double)texinfo->offset[1];

            vbo[4] = (float)(tc[0] * (double)scale[0]);
            vbo[5] = (float)(tc[1] * (double)scale[1]);

            // texture1 coordinates
            if (bsp->lm_decoupled) {
                vbo[6] = DotProduct(vbo, surf->lm_axis[0]) + surf->lm_offset[0];
                vbo[7] = DotProduct(vbo, surf->lm_axis[1]) + surf->lm_offset[1];
            } else {
                if (mins[0] > tc[0]) mins[0] = tc[0];
                if (maxs[0] < tc[0]) maxs[0] = tc[0];

                if (mins[1] > tc[1]) mins[1] = tc[1];
                if (maxs[1] < tc[1]) maxs[1] = tc[1];

                vbo[6] = (float)(tc[0] / 16.0);
                vbo[7] = (float)(tc[1] / 16.0);
            }

            // normals
            if (bsp->normals.normals)
                VectorCopy(bsp->normals.normals[bsp->normals.normal_indices[normal_index]], vbo + 8);
            else {
                VectorCopy(surf->plane->normal, vbo + 8);

                if (surf->drawflags & DSURF_PLANEBACK)
                    VectorInverse(vbo + 8);
            }

            vbo += VERTEX_SIZE;

            normal_index++;
        }
    }

    if (bsp->lm_decoupled) {
        surf->lm_scale[0] = 1.0f / VectorLength(surf->lm_axis[0]);
        surf->lm_scale[1] = 1.0f / VectorLength(surf->lm_axis[1]);
        return;
    }

    // calculate surface extents
    bmins[0] = (int)floor(mins[0] / 16.0);
    bmins[1] = (int)floor(mins[1] / 16.0);
    bmaxs[0] = (int)ceil(maxs[0] / 16.0);
    bmaxs[1] = (int)ceil(maxs[1] / 16.0);

    VectorScale(texinfo->axis[0], 1.0f / 16, surf->lm_axis[0]);
    VectorScale(texinfo->axis[1], 1.0f / 16, surf->lm_axis[1]);
    surf->lm_offset[0] = (float)((double)texinfo->offset[0] / 16.0 - (double)bmins[0]);
    surf->lm_offset[1] = (float)((double)texinfo->offset[1] / 16.0 - (double)bmins[1]);
    surf->lm_width  = bmaxs[0] - bmins[0] + 1;
    surf->lm_height = bmaxs[1] - bmins[1] + 1;
    surf->lm_scale[0] = 16;
    surf->lm_scale[1] = 16;

    for (i = 0; i < face_verts; i++) {
        vbo -= VERTEX_SIZE;
        vbo[6] -= bmins[0];
        vbo[7] -= bmins[1];
    }
}

// vertex lighting approximation
static void sample_surface_verts(mface_t *surf, vec_t *vbo)
{
    int     i;
    vec3_t  color;
    byte    *dst;

    if (surf->drawflags & SURF_COLOR_MASK)
        return;

    glr.lightpoint.surf = surf;

    const int face_verts = (surf->subdiv_num_verts > 0 && !gl_static.world.vertices &&
                            gl_static.world.liquid_meshes)
        ? (int)surf->subdiv_num_verts : (int)surf->numsurfedges;
    for (i = 0; i < face_verts; i++) {
        glr.lightpoint.s = (int)vbo[6];
        glr.lightpoint.t = (int)vbo[7];

        GL_SampleLightPoint(color);
        adjust_color_f(color, color, lm.add, lm.modulate, lm.scale, true);

        dst = (byte *)(vbo + 3);
        dst[0] = (byte)color[0];
        dst[1] = (byte)color[1];
        dst[2] = (byte)color[2];
        dst[3] = 255;

        vbo += VERTEX_SIZE;
    }

    surf->statebits &= ~GLS_TEXTURE_REPLACE;
    surf->statebits |= GLS_SHADE_SMOOTH;
}

// normalizes and stores lightmap texture coordinates in vertices
static void normalize_surface_lmtc(const mface_t *surf, vec_t *vbo)
{
    float s, t, scale = 1.0f / lm.block_size;
    int i;

    s = surf->light_s + 0.5f;
    t = surf->light_t + 0.5f;

    const int face_verts = (surf->subdiv_num_verts > 0 && !gl_static.world.vertices &&
                            gl_static.world.liquid_meshes)
        ? (int)surf->subdiv_num_verts : (int)surf->numsurfedges;
    for (i = 0; i < face_verts; i++) {
        vbo[6] += s;
        vbo[7] += t;
        vbo[6] *= scale;
        vbo[7] *= scale;

        vbo += VERTEX_SIZE;
    }
}

// validates and processes surface lightmap
static void build_surface_light(mface_t *surf, vec_t *vbo)
{
    const bsp_t *bsp = gl_static.world.cache;
    int smax, tmax, size, ofs;

    if (gl_fullbright->integer)
        return;

    if (!surf->lightmap)
        return;

    const kmq2_skin_script_t *sc = (surf->texinfo && surf->texinfo->kmq2_script)
                                 ? (const kmq2_skin_script_t *)surf->texinfo->kmq2_script : NULL;
    if (sc && sc->fullbright)
        return;

    bool allow_script_lm = (sc && sc->lightmap &&
                            !(surf->drawflags & (SURF_SKY | SURF_NODRAW | SURF_WARP)));
    if (!allow_script_lm && (surf->drawflags & gl_static.nolm_mask))
        return;

    smax = surf->lm_width;
    tmax = surf->lm_height;

    // validate lightmap extents (liquids degrade silently to classic unlit)
    const bool optional_liquid = (surf->drawflags & SURF_WARP) != 0;
    if (smax < 1 || tmax < 1 || smax > MAX_LIGHTMAP_EXTENTS || tmax > MAX_LIGHTMAP_EXTENTS) {
        if (!optional_liquid)
            Com_WPrintf("Bad lightmap extents: %d x %d\n", smax, tmax);
        surf->lightmap = NULL;  // don't use this lightmap
        surf->lightmap_hdr = NULL;
        return;
    }

    // validate lightmap bounds
    size = smax * tmax;
    int face_idx = (int)(surf - bsp->faces);
    int nstyles = RLIT_FaceStyleCount(bsp, face_idx);
    ofs = surf->lightmap - bsp->lightmap;
    if (ofs < 0 || ofs > bsp->numlightmapbytes ||
        nstyles * size * 3 > bsp->numlightmapbytes - ofs) {
        if (!optional_liquid)
            Com_WPrintf("Bad surface lightmap\n");
        surf->lightmap = NULL;  // don't use this lightmap
        surf->lightmap_hdr = NULL;
        return;
    }
    if (surf->lightmap_hdr) {
        ptrdiff_t hdr_ofs = bsp->lightmap_hdr
            ? (surf->lightmap_hdr - bsp->lightmap_hdr) : -1;
        if (!bsp->lightmap_hdr || hdr_ofs < 0 ||
            hdr_ofs > bsp->numlightmap_hdr_luxels ||
            nstyles * size > bsp->numlightmap_hdr_luxels - hdr_ofs) {
            surf->lightmap_hdr = NULL;
        }
    }

    if (gl_vertexlight->integer) {
        sample_surface_verts(surf, vbo);
    } else {
        LM_BuildSurface(surf);
        normalize_surface_lmtc(surf, vbo);
    }
}

typedef struct {
    uint32_t image;
    uint32_t lightmap;
    uint64_t statebits;
} glSurfBucketKey_t;

static uint32_t surf_bucket_hash(const void *key)
{
    const byte *p = (const byte *)key;
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < sizeof(glSurfBucketKey_t); i++) {
        h ^= (uint64_t)p[i];
        h *= UINT64_C(1099511628211);
    }
    return (uint32_t)(h ^ (h >> 32));
}

static bool surf_bucket_cmp(const void *a, const void *b)
{
    return memcmp(a, b, sizeof(glSurfBucketKey_t)) == 0;
}

static void assign_surface_bucket(mface_t *surf, hash_map_t *bucket_map,
                                  uint32_t *num_buckets)
{
    const glSurfBucketKey_t key = {
        .image = (uint32_t)(surf->texinfo->image - r_images),
        .lightmap = surf->light_m ? (uint32_t)(surf->light_m - lm.lightmaps) : 0u,
        .statebits = surf->statebits,
    };

    uint32_t *existing = HashMap_Lookup(uint32_t, bucket_map, &key);
    if (existing) {
        surf->hash = *existing;
        return;
    }

    uint32_t id = (*num_buckets)++;
    HashMap_Insert(bucket_map, &key, &id);
    surf->hash = id;
}

static bool create_surface_vbo(size_t size)
{
    GLuint buf = 0;

    if (!qglGenBuffers)
        return false;

#if USE_GLES
    if (size > 65536 * VERTEX_SIZE * sizeof(vec_t))
        return false;
#endif

#if USE_DEBUG
    if (gl_novbo->integer)
        return false;
#endif

    GL_ClearErrors();

    qglGenBuffers(1, &buf);
    GL_BindBuffer(GL_ARRAY_BUFFER, buf);
    qglBufferData(GL_ARRAY_BUFFER, size, NULL, GL_STATIC_DRAW);

    if (GL_ShowErrors("Failed to create world model VBO")) {
        GL_BindBuffer(GL_ARRAY_BUFFER, 0);
        qglDeleteBuffers(1, &buf);
        return false;
    }

    gl_static.world.vertices = NULL;
    gl_static.world.buffer = buf;
    return true;
}

static void upload_surface_vbo(int lastvert)
{
    size_t offset = lastvert * VERTEX_SIZE * sizeof(vec_t);
    size_t size = tess.numverts * VERTEX_SIZE * sizeof(vec_t);

    Com_DDDPrintf("%s: %zu bytes at %zu\n", __func__, size, offset);

    qglBufferSubData(GL_ARRAY_BUFFER, offset, size, tess.vertices);
    tess.numverts = 0;
}

static void check_multitexture(void)
{
    if (gl_vertexlight->integer)
        return;
    if (qglActiveTexture && (qglClientActiveTexture || gl_static.use_shaders))
        return;
    Com_WPrintf("OpenGL doesn't support multitexturing, forcing vertex lighting.\n");
    Cvar_Set("gl_vertexlight", "1");
}

static void upload_world_surfaces(void)
{
    const bsp_t *bsp = gl_static.world.cache;
    size_t size = gl_static.world.buffer_size;
    vec_t *vbo;
    mface_t *surf;
    int i, currvert, lastvert;

    // force vertex lighting if multitexture is not supported
    check_multitexture();

    // begin building lightmaps
    LM_BeginBuilding();

    if (!gl_static.world.vertices)
        GL_BindBuffer(GL_ARRAY_BUFFER, gl_static.world.buffer);

    // pre-build static triangle index buffer for VBO path (eliminates per-frame CPU fan triangulation)
    Z_Free(gl_static.world.indices);
    gl_static.world.indices = NULL;
    gl_static.world.num_indices = 0;
    if (!gl_static.world.vertices) {
        size_t total_indices = 0;
        for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
            if (surf->drawflags & SURF_SKY && !gl_static.use_cubemaps)
                continue;
            if (surf->drawflags & SURF_NODRAW)
                continue;
            total_indices += surf->subdiv_num_indices
                ? (size_t)surf->subdiv_num_indices
                : (size_t)(surf->numsurfedges - 2) * 3u;
        }
        if (total_indices > 0) {
            gl_static.world.indices = R_Malloc(total_indices * sizeof(glIndex_t));
            gl_static.world.num_indices = total_indices;
        }
    }

    hash_map_t *bucket_map = HashMap_TagCreate(
        glSurfBucketKey_t, uint32_t, surf_bucket_hash, surf_bucket_cmp, TAG_RENDERER);
    uint32_t num_buckets = 0;
    uint32_t currindex = 0;

    currvert = 0;
    lastvert = 0;
    size_t normal_index = 0;
    const r_liquid_subdiv_mesh_t *liquid_meshes =
        (const r_liquid_subdiv_mesh_t *)gl_static.world.liquid_meshes;

    for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, normal_index += surf->numsurfedges, surf++) {
        if (surf->drawflags & SURF_SKY && !gl_static.use_cubemaps)
            continue;
        if (surf->drawflags & SURF_NODRAW)
            continue;

        const int face_verts = (!gl_static.world.vertices && surf->subdiv_num_verts > 0 &&
                                liquid_meshes && i < gl_static.world.num_liquid_meshes)
            ? (int)surf->subdiv_num_verts : (int)surf->numsurfedges;

        Q_assert(face_verts >= 3 && face_verts <= TESS_MAX_VERTICES);
        Q_assert(size >= (size_t)face_verts * VERTEX_SIZE * sizeof(vbo[0]));
        size -= (size_t)face_verts * VERTEX_SIZE * sizeof(vbo[0]);

        if (gl_static.world.vertices) {
            vbo = gl_static.world.vertices + currvert * VERTEX_SIZE;
        } else {
            // upload VBO chunk if needed
            if (tess.numverts + face_verts > TESS_MAX_VERTICES) {
                upload_surface_vbo(lastvert);
                lastvert = currvert;
            }

            vbo = tess.vertices + tess.numverts * VERTEX_SIZE;
            tess.numverts += face_verts;
        }

        surf->light_m = NULL;   // start with no lightmap
        surf->firstvert = currvert;
        surf->firstindex = currindex;
        build_surface_poly(surf, vbo, normal_index);
        build_surface_light(surf, vbo);

        assign_surface_bucket(surf, bucket_map, &num_buckets);

        if (gl_static.world.indices) {
            if (surf->subdiv_num_indices > 0 && liquid_meshes &&
                i < gl_static.world.num_liquid_meshes && liquid_meshes[i].indices) {
                const uint32_t ni = surf->subdiv_num_indices;
                glIndex_t *dst = gl_static.world.indices + currindex;
                for (uint32_t k = 0; k < ni; k++) {
                    dst[k] = (glIndex_t)(currvert + (int)liquid_meshes[i].indices[k]);
                }
                currindex += ni;
            } else {
                int numtris = surf->numsurfedges - 2;
                glIndex_t *dst = gl_static.world.indices + currindex;
                for (int t = 0; t < numtris; t++) {
                    dst[0] = (glIndex_t)currvert;
                    dst[1] = (glIndex_t)(currvert + t + 1);
                    dst[2] = (glIndex_t)(currvert + t + 2);
                    dst += 3;
                }
                currindex += (uint32_t)(numtris * 3);
            }
        }

        currvert += face_verts;
    }

    HashMap_Destroy(bucket_map);
    gl_static.world.num_buckets = num_buckets;
    GL_ResetFaceBuckets(num_buckets);

    // upload the last VBO chunk
    if (!gl_static.world.vertices)
        upload_surface_vbo(lastvert);

    // end building lightmaps
    LM_EndBuilding();

    // PERF-09: Upload static index buffer & build bindless world MDI structures
    GL_WorldMdi_Build();

    fullbright_modified = gl_fullbright->modified_count;
    vertexlight_modified = gl_vertexlight->modified_count;
    lightmap_bits_modified = gl_lightmap_bits->modified_count;
}

static void set_world_size(const mnode_t *node)
{
    vec_t size;
    int i;

    for (i = 0, size = 0; i < 3; i++)
        size = max(size, node->maxs[i] - node->mins[i]);

    if (size > 32768)
        gl_static.world.size = 65536;
    else if (size > 16384)
        gl_static.world.size = 32768;
    else if (size > 8192)
        gl_static.world.size = 16384;
    else if (size > 4096)
        gl_static.world.size = 8192;
    else if (size > 2048)
        gl_static.world.size = 4096;
    else
        gl_static.world.size = 2048;
}

// called from the main loop whenever lighting parameters change
void GL_RebuildLighting(void)
{
    if (!gl_static.world.cache)
        return;

    // rebuild all surfaces if toggling lightmaps off/on
    if (gl_fullbright->modified_count != fullbright_modified || gl_vertexlight->modified_count != vertexlight_modified) {
        upload_world_surfaces();
        return;
    }

    if (gl_fullbright->integer)
        return;

    // rebuild all surfaces if doing vertex lighting (and not fullbright)
    if (gl_vertexlight->integer || gl_lightmap_bits->modified_count != lightmap_bits_modified) {
        upload_world_surfaces();
        return;
    }

    // rebuild all lightmaps
    LM_RebuildSurfaces();
}

void GL_FreeWorld(void)
{
    GL_WorldMdi_Free();
    LM_FreeBuffers();

    if (!gl_static.world.cache)
        return;

    if (gl_static.world.liquid_meshes) {
        r_liquid_subdiv_mesh_t *lms = (r_liquid_subdiv_mesh_t *)gl_static.world.liquid_meshes;
        for (int i = 0; i < gl_static.world.num_liquid_meshes; i++)
            R_Liquids_FreeSubdivMesh(&lms[i]);
        free(lms);
        gl_static.world.liquid_meshes = NULL;
        gl_static.world.num_liquid_meshes = 0;
    }
    BSP_Free(gl_static.world.cache);
    Z_Free(gl_static.world.vertices);
    Z_Free(gl_static.world.indices);
    Z_Free(gl_static.world.mat_scripts);
    Z_Free(gl_static.world.reflect_faces);
    GL_ResetFaceBuckets(0);
    GL_DeleteBuffers(1, &gl_static.world.buffer);
    if (gl_static.world.index_buffer) {
        GL_DeleteBuffers(1, &gl_static.world.index_buffer);
        gl_static.world.index_buffer = 0;
    }

    if (gls.currentva == VA_3D)
        gls.currentva = VA_NONE;

    memset(&gl_static.world, 0, sizeof(gl_static.world));
}

static const mnode_t *find_face_node(const bsp_t *bsp, const mface_t *face)
{
    const mnode_t *node;
    int i, left, right;

    left = 0;
    right = bsp->numnodes - 1;
    while (left <= right) {
        i = (left + right) / 2;
        node = &bsp->nodes[i];
        if (node->firstface + node->numfaces <= face)
            left = i + 1;
        else if (node->firstface > face)
            right = i - 1;
        else
            return node;
    }

    return NULL;
}

static bool is_removable_sky(const mface_t *face)
{
    return face->drawflags & SURF_SKY &&
        face->texinfo->draw_flags & (SURF_LIGHT | SURF_NODRAW);
}

static void remove_fake_sky_faces(const bsp_t *bsp)
{
    const mleaf_t *leaf;
    const mnode_t *node;
    int i, j, k, count = 0;
    mface_t *face;

    // find CONTENTS_MIST leafs
    for (i = 1, leaf = bsp->leafs + i; i < bsp->numleafs; i++, leaf++) {
        if (!(leaf->contents[0] & CONTENTS_MIST))
            continue;

        // remove sky faces in this leaf
        for (j = 0; j < leaf->numleaffaces; j++) {
            face = leaf->firstleafface[j];
            if (!is_removable_sky(face))
                continue;

            face->drawflags = SURF_NODRAW;
            count++;

            // find node this face is on
            node = find_face_node(bsp, face);
            if (!node) {
                Com_DPrintf("Sky face node not found\n");
                continue;
            }

            // remove other sky faces on this node
            for (k = 0, face = node->firstface; k < node->numfaces; k++, face++) {
                if (is_removable_sky(face)) {
                    face->drawflags = SURF_NODRAW;
                    count++;
                }
            }
        }
    }

    if (count)
        Com_DPrintf("Removed %d fake sky faces\n", count);
}

static image_t *GL_LoadQ1ExternalClassicSky(const q1_miptex_t *mt, const char *key)
{
    if (!mt || !mt->is_sky || !Q1_BSP_AllowExternalTextures()) {
        return NULL;
    }

    int lw = 0, lh = 0;
    byte *packed = NULL;

    if (mt->ext_sky_solid_path[0]) {
        void *sraw = NULL;
        int slen = FS_LoadFile(mt->ext_sky_solid_path, &sraw);
        if (sraw && slen > 0) {
            byte *srgba = NULL;
            int sw = 0, sh = 0;
            const char *sext = COM_FileExtension(mt->ext_sky_solid_path);
            if (R_ImageCodec_DecodeMemoryMalloc(sraw, (size_t)slen, sext, &sw, &sh, &srgba, NULL)) {
                byte *argba = NULL;
                int aw = 0, ah = 0;
                if (mt->ext_sky_alpha_path[0]) {
                    void *araw = NULL;
                    int alen = FS_LoadFile(mt->ext_sky_alpha_path, &araw);
                    if (araw && alen > 0) {
                        const char *aext = COM_FileExtension(mt->ext_sky_alpha_path);
                        (void)R_ImageCodec_DecodeMemoryMalloc(araw, (size_t)alen, aext, &aw, &ah, &argba, NULL);
                        FS_FreeFile(araw);
                    }
                }
                Q1_BSP_PackSkyLayersRGBA(srgba, sw, sh, argba, aw, ah, &lw, &lh, &packed);
                free(argba);
                free(srgba);
            }
            FS_FreeFile(sraw);
        }
    }

    if (!packed && mt->ext_path[0]) {
        void *raw = NULL;
        int len = FS_LoadFile(mt->ext_path, &raw);
        if (raw && len > 0) {
            byte *rgba = NULL;
            int w = 0, h = 0;
            const char *ext = COM_FileExtension(mt->ext_path);
            if (R_ImageCodec_DecodeMemoryMalloc(raw, (size_t)len, ext, &w, &h, &rgba, NULL)) {
                Q1_BSP_PackSkySheetRGBA(rgba, w, h, &lw, &lh, &packed);
                free(rgba);
            }
            FS_FreeFile(raw);
        }
    }

    if (!packed || lw <= 0 || lh <= 0) {
        Z_Free(packed);
        return NULL;
    }

    qhandle_t h = GL_R_RegisterRawImage(key, lw, lh * 2, packed, IT_SKY, IF_REPEAT | IF_CLASSIC_SKY);
    Z_Free(packed);
    return h ? IMG_ForHandle(h) : NULL;
}

typedef struct {
    bsp_t                  *bsp;
    const int              *face_ids;
    r_liquid_subdiv_mesh_t *meshes;
    int                     world_face_end;
} gl_liquid_subdiv_ctx_t;

static void gl_liquid_subdiv_worker(void *userdata, uint32_t begin, uint32_t end,
                                    job_exec_ctx_t *jctx)
{
    (void)jctx;
    gl_liquid_subdiv_ctx_t *ctx = (gl_liquid_subdiv_ctx_t *)userdata;
    bsp_t *bsp = ctx->bsp;
    for (uint32_t k = begin; k < end; k++) {
        int fi = ctx->face_ids[k];
        mface_t *surf = &bsp->faces[fi];
        vec3_t face_normal;
        VectorCopy(surf->plane->normal, face_normal);
        if (surf->drawflags & DSURF_PLANEBACK)
            VectorInverse(face_normal);

        vec3_t poly_pts[64];
        const msurfedge_t *se = surf->firstsurfedge;
        for (int e = 0; e < surf->numsurfedges; e++, se++) {
            const medge_t *ed = bsp->edges + se->edge;
            VectorCopy(bsp->vertices[ed->v[se->vert]].point, poly_pts[e]);
        }
        const bool is_worldspawn = (fi < ctx->world_face_end);
        r_liquid_subdiv_mesh_t mesh;
        bool sheet = is_worldspawn && fabsf(face_normal[2]) <= .70f && R_Liquids_IsWaterfall(surf);
        if (sheet ? R_Liquids_SubdivideFall(poly_pts, surf->numsurfedges, face_normal, &mesh)
                  : R_Liquids_SubdividePoly(poly_pts, surf->numsurfedges, face_normal,
                                             bsp, is_worldspawn, &mesh)) {
            if (mesh.num_verts <= TESS_MAX_VERTICES && mesh.num_indices <= TESS_MAX_INDICES) {
                ctx->meshes[fi] = mesh;
                surf->subdiv_num_verts = mesh.num_verts;
                surf->subdiv_num_indices = mesh.num_indices;
            } else {
                R_Liquids_FreeSubdivMesh(&mesh);
            }
        }
    }
}

void GL_LoadWorld(const char *name)
{
    char buffer[MAX_QPATH];
    size_t size;
    bsp_t *bsp;
    mtexinfo_t *info;
    mface_t *surf;
    int i, n64surfs, ret;

    if (!name || !*name)
        return;

    if (gl_static.use_shaders)
        GL_Shader_WarmMapShaders();

    Q_concat(buffer, sizeof(buffer), "maps/", name, ".bsp");
    ret = BSP_Load(buffer, &bsp);
    if (!bsp)
        Com_Error(ERR_DROP, "%s: couldn't load %s: %s",
                  __func__, buffer, BSP_ErrorString(ret));

    // check if the required world model was already loaded
    if (gl_static.world.cache == bsp) {
        for (i = 0; i < bsp->numtexinfo; i++)
            bsp->texinfo[i].image->registration_sequence = r_registration_sequence;

        if (gl_static.world.mat_scripts) {
            for (i = 0; i < gl_static.world.num_mat_scripts; i++) {
                gl_world_mat_script_t *wms = &gl_static.world.mat_scripts[i];
                for (int f = 0; f < wms->anim_count; f++) {
                    if (wms->anim_images[f])
                        wms->anim_images[f]->registration_sequence = r_registration_sequence;
                }
                if (wms->glow_image)
                    wms->glow_image->registration_sequence = r_registration_sequence;
                if (wms->detail_image)
                    wms->detail_image->registration_sequence = r_registration_sequence;
                if (wms->env_image)
                    wms->env_image->registration_sequence = r_registration_sequence;
            }
        }

        for (i = 0; i < bsp->numnodes; i++)
            bsp->nodes[i].visframe = 0;

        for (i = 0; i < bsp->numleafs; i++)
            bsp->leafs[i].visframe = 0;

        Com_DPrintf("%s: reused old world model\n", __func__);
        bsp->refcount--;
        return;
    }

    // free previous model, if any
    GL_FreeWorld();

    // delete occlusion queries
    GL_DeleteQueries();
    GL_InitQueries();

    gl_static.world.cache = bsp;

    // Populate legacy non-decoupled BSP lightmap extents before
    // R_PresentationFX_ResetMap so hybrid lighting (AnalyzeBakedSun and
    // per-luxel sky visibility) sees valid lm_width/lm_height/lm_axis/lm_offset
    // on classic Q2/Q1/Hexen II maps.
    if (!bsp->lm_decoupled && bsp->faces && bsp->edges && bsp->vertices) {
        for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
            const mtexinfo_t *ti = surf->texinfo;
            if (!ti || !surf->firstsurfedge || surf->numsurfedges < 3 ||
                (!surf->lightmap && !surf->lightmap_hdr)) {
                continue;
            }
            double mins[2] = { 99999.0, 99999.0 };
            double maxs[2] = { -99999.0, -99999.0 };
            for (int e = 0; e < surf->numsurfedges; e++) {
                const msurfedge_t *se = &surf->firstsurfedge[e];
                if ((int)se->edge >= bsp->numedges) {
                    continue;
                }
                uint32_t vi = bsp->edges[se->edge].v[se->vert];
                if ((int)vi >= bsp->numvertices) {
                    continue;
                }
                const vec_t *pt = bsp->vertices[vi].point;
                for (int axis = 0; axis < 2; axis++) {
                    double tc = (double)pt[0] * ti->axis[axis][0] +
                                (double)pt[1] * ti->axis[axis][1] +
                                (double)pt[2] * ti->axis[axis][2] +
                                ti->offset[axis];
                    if (tc < mins[axis]) mins[axis] = tc;
                    if (tc > maxs[axis]) maxs[axis] = tc;
                }
            }
            int bmins0 = (int)floor(mins[0] / 16.0);
            int bmins1 = (int)floor(mins[1] / 16.0);
            int bmaxs0 = (int)ceil(maxs[0] / 16.0);
            int bmaxs1 = (int)ceil(maxs[1] / 16.0);
            if (bmaxs0 >= bmins0 && bmaxs1 >= bmins1) {
                VectorScale(ti->axis[0], 1.0f / 16.0f, surf->lm_axis[0]);
                VectorScale(ti->axis[1], 1.0f / 16.0f, surf->lm_axis[1]);
                surf->lm_offset[0] = (float)((double)ti->offset[0] / 16.0 - (double)bmins0);
                surf->lm_offset[1] = (float)((double)ti->offset[1] / 16.0 - (double)bmins1);
                surf->lm_width  = bmaxs0 - bmins0 + 1;
                surf->lm_height = bmaxs1 - bmins1 + 1;
                surf->lm_scale[0] = 16;
                surf->lm_scale[1] = 16;
            }
        }
    }

    R_Decals_SetWorld(bsp);
    R_PresentationFX_ResetMap(bsp, name);

    // calculate world size for far clip plane and sky box
    set_world_size(bsp->nodes);

    // register all texinfo
    if (bsp->q1_data) {
        Q1_BSP_RefreshExternalTextures(bsp);
        const q1_bsp_data_t *q1 = bsp->q1_data;
        const bool allow_ext = Q1_BSP_AllowExternalTextures();
        for (i = 0, info = bsp->texinfo; i < bsp->numtexinfo; i++, info++) {
            int mt_idx = q1->texinfo_miptex ? q1->texinfo_miptex[i] : -1;
            const q1_miptex_t *mt = (mt_idx >= 0 && mt_idx < q1->num_miptex)
                                        ? &q1->miptex[mt_idx] : NULL;
            if (!mt || !mt->rgba) {
                info->image = R_NOTEXTURE;
                continue;
            }
            Q_snprintf(buffer, sizeof(buffer), "*q1tex_%08x_%d_%s",
                       bsp->checksum, mt_idx, mt->name);
            if (mt->is_sky) {
                info->image = allow_ext ? GL_LoadQ1ExternalClassicSky(mt, buffer) : NULL;
                if (!info->image) {
                    int lw = (mt->sky_layer_w > 0) ? mt->sky_layer_w : 128;
                    int lh = (mt->sky_layer_h > 0) ? mt->sky_layer_h : 128;
                    qhandle_t h = GL_R_RegisterRawImage(buffer, lw, lh * 2, mt->rgba,
                                                        IT_SKY, IF_REPEAT | IF_CLASSIC_SKY);
                    info->image = h ? IMG_ForHandle(h) : R_SKYTEXTURE;
                }
            } else {
                imageflags_t flags = IF_REPEAT | (mt->is_warp ? IF_TURBULENT : IF_NONE);
                if (mt->is_fence) {
                    flags |= IF_TRANSPARENT;
                }
                if (allow_ext && mt->ext_path[0]) {
                    image_t *ext_img = IMG_Find(mt->ext_path, IT_WALL, flags | IF_KEEP_EXTENSION | IF_OPTIONAL);
                    info->image = (ext_img && ext_img != R_NOTEXTURE) ? ext_img : NULL;
                } else {
                    info->image = NULL;
                }
                if (!info->image) {
                    qhandle_t h = GL_R_RegisterRawImage(buffer, mt->width, mt->height, mt->rgba,
                                                        IT_WALL, flags);
                    info->image = h ? IMG_ForHandle(h) : R_NOTEXTURE;
                }
                if (info->image != R_NOTEXTURE) {
                    if (allow_ext && mt->ext_glow_path[0]) {
                        GL_R_AttachGlowmapFile(info->image, mt->ext_glow_path);
                    } else if (mt->glow_rgba) {
                        GL_R_AttachRawGlowmap(info->image, mt->width, mt->height, mt->glow_rgba);
                    }
                }
            }
        }
    } else {
        if (FS_ParallelIoEnabled() && Jobs_IsThreaded() && bsp->numtexinfo > 1 &&
            !bsp->is_sin_rbsp && !bsp->is_dk_bsp && !bsp->is_anox_bsp &&
            !bsp->is_sof_bsp && !Com_GameIsHeretic2() && !Com_GameIsKingpin() &&
            !Com_GameIsPaintball2()) {
            char (*pf_paths)[MAX_QPATH] = malloc((size_t)bsp->numtexinfo * sizeof(*pf_paths));
            const char **pf_ptrs = malloc((size_t)bsp->numtexinfo * sizeof(*pf_ptrs));
            imageflags_t *pf_flags = malloc((size_t)bsp->numtexinfo * sizeof(*pf_flags));
            if (pf_paths && pf_ptrs && pf_flags) {
                uint32_t pf_count = 0;
                for (i = 0, info = bsp->texinfo; i < bsp->numtexinfo; i++, info++) {
                    if ((info->draw_flags & SURF_SKY) ||
                        ((info->draw_flags & SURF_NODRAW) && bsp->has_bspx))
                        continue;
                    if (Q_concat(pf_paths[pf_count], sizeof(pf_paths[pf_count]),
                                 "textures/", info->name, ".wal") < sizeof(pf_paths[pf_count])) {
                        pf_ptrs[pf_count] = pf_paths[pf_count];
                        pf_flags[pf_count] = (info->draw_flags & SURF_WARP) ? IF_TURBULENT : IF_NONE;
                        pf_count++;
                    }
                }
                if (pf_count > 1u) {
                    IMG_PrefetchWalls(pf_ptrs, pf_flags, pf_count);
                }
            }
            free(pf_flags);
            free(pf_ptrs);
            free(pf_paths);
        }

        for (i = 0, info = bsp->texinfo; i < bsp->numtexinfo; i++, info++) {
            if (info->draw_flags & SURF_SKY) {
                if (!gl_static.use_cubemaps) {
                    info->image = R_NOTEXTURE;
                } else if (Q_stristr(info->name, "env/sky")) {
                    Q_concat(buffer, sizeof(buffer), "textures/", info->name, ".tga");
                    info->image = IMG_Find(buffer, IT_SKY, IF_REPEAT | IF_CLASSIC_SKY);
                } else if (Q_stricmpn(info->name, CONST_STR_LEN("sky/")) == 0) {
                    Q_concat(buffer, sizeof(buffer), info->name, ".tga");
                    info->image = IMG_Find(buffer, IT_SKY, IF_CUBEMAP);
                } else {
                    info->image = R_SKYTEXTURE;
                }
            } else if ((info->draw_flags & SURF_NODRAW) &&
                       (bsp->has_bspx || bsp->is_sin_rbsp || bsp->is_dk_bsp || bsp->is_anox_bsp ||
                        bsp->is_sof_bsp || Com_GameIsKingpin() || Com_GameIsHeretic2())) {
                info->image = R_NOTEXTURE;
            } else {
                imageflags_t flags = (info->draw_flags & SURF_WARP) ? IF_TURBULENT : IF_NONE;
                if (Com_GameIsHeretic2() && (info->c.flags & H2_SURF_ALPHA_TEXTURE))
                    flags |= IF_TRANSPARENT;
                const char *wal_ext = bsp->is_sin_rbsp ? ".swl"
                                      : bsp->is_sof_bsp ? ".m32"
                                      : Com_GameIsHeretic2() ? ".m8"
                                      : Com_GameIsKingpin() ? ".tga" : ".wal";
                Q_concat(buffer, sizeof(buffer), "textures/", info->name, wal_ext);
                info->image = IMG_Find(buffer, IT_WALL, flags);
                if (bsp->is_sin_rbsp && info->image &&
                    (info->image->flags & IF_TRANSPARENT) &&
                    !(info->draw_flags & (SURF_TRANS_MASK | SURF_WARP))) {
                    info->draw_flags |= SURF_ALPHATEST;
                }
            }
        }
    }

    gl_static.world.has_trans_warp = false;

    /* Load KMQuake2 world material .script shaders (scripts/<name>.script + textures/<name>.script) */
    Kmq2Script_LoadWorldScripts();
    bool any_world_script = false;
    for (i = 0, info = bsp->texinfo; i < bsp->numtexinfo; i++, info++) {
        const kmq2_skin_script_t *sc = Kmq2Script_FindWorldMaterial(info->name);
        info->kmq2_script = sc;
        if (sc) {
            any_world_script = true;
            if (sc->nodraw)
                info->draw_flags |= SURF_NODRAW;
            if (sc->alphatest)
                info->draw_flags |= SURF_ALPHATEST;
            if (sc->has_tcmod_turb)
                info->draw_flags |= SURF_WARP;
            if ((sc->blend_alpha || sc->blend_add || sc->alpha < 1.0f) &&
                !(info->draw_flags & SURF_TRANS_MASK)) {
                info->draw_flags |= SURF_TRANS66;
            }
        }
    }

    if (any_world_script && bsp->numtexinfo > 0) {
        gl_static.world.mat_scripts = R_Mallocz((size_t)bsp->numtexinfo * sizeof(gl_world_mat_script_t));
        gl_static.world.num_mat_scripts = bsp->numtexinfo;
        for (i = 0, info = bsp->texinfo; i < bsp->numtexinfo; i++, info++) {
            const kmq2_skin_script_t *sc = (const kmq2_skin_script_t *)info->kmq2_script;
            if (!sc)
                continue;
            gl_world_mat_script_t *wms = &gl_static.world.mat_scripts[i];
            wms->sc = sc;
            for (int f = 0; f < sc->anim_count && f < KMQ2_SCRIPT_MAX_ANIM_FRAMES; f++) {
                image_t *img = IMG_Find(sc->anim_images[f], IT_WALL, IF_REPEAT);
                if (img && img != R_NOTEXTURE)
                    wms->anim_images[wms->anim_count++] = img;
            }
            if (sc->glow_image[0]) {
                image_t *img = IMG_Find(sc->glow_image, IT_WALL, IF_REPEAT);
                if (img && img != R_NOTEXTURE)
                    wms->glow_image = img;
            }
            if (sc->detail_image[0]) {
                image_t *img = IMG_Find(sc->detail_image, IT_WALL, IF_REPEAT);
                if (img && img != R_NOTEXTURE)
                    wms->detail_image = img;
            }
            if (sc->envmap > 0.0f) {
                image_t *img = IMG_Find("gfx/envmap.tga", IT_SKIN, IF_TURBULENT);
                if (img && img != R_NOTEXTURE)
                    wms->env_image = img;
            }
        }
    }

    /* Precompute reflective/portal/camera flag once per texinfo rather than per face */
    uint8_t *texinfo_reflect = (bsp->numtexinfo > 0)
        ? calloc((size_t)bsp->numtexinfo, sizeof(uint8_t)) : NULL;
    if (texinfo_reflect) {
        for (i = 0, info = bsp->texinfo; i < bsp->numtexinfo; i++, info++) {
            const kmq2_skin_script_t *ti_sc = info->kmq2_script
                ? (const kmq2_skin_script_t *)info->kmq2_script : NULL;
            const r_material_t *ti_mat = (info->image &&
                                          info->image >= r_images &&
                                          info->image < &r_images[MAX_RIMAGES])
                ? R_Material_FindByHandle((qhandle_t)(info->image - r_images))
                : NULL;
            if (!ti_mat && info->name[0]) {
                ti_mat = R_Material_FindByName(info->name, IT_WALL);
                if (!ti_mat) {
                    r_mat_override_t mat_ovr;
                    char mat_probe[MAX_QPATH];
                    Q_snprintf(mat_probe, sizeof(mat_probe), "textures/%s.wal", info->name);
                    if (R_Material_LoadMatFile(mat_probe, &mat_ovr) &&
                        (mat_ovr.portal || mat_ovr.camera_target[0])) {
                        qhandle_t ih = (info->image && info->image >= r_images &&
                                        info->image < &r_images[MAX_RIMAGES])
                                     ? (qhandle_t)(info->image - r_images) : 0;
                        r_material_t *reg = R_Material_Register(mat_probe, IT_WALL, 0, -1, ih);
                        if (reg) {
                            R_Material_ApplyOverride(reg, &mat_ovr, R_MAT_SRC_MAT_FILE);
                            ti_mat = reg;
                        }
                    }
                }
            }
            if ((ti_sc && (ti_sc->mirror || ti_sc->portal || ti_sc->camera_target[0])) ||
                (ti_mat && (ti_mat->portal || ti_mat->camera_target[0])) ||
                Q_stristr(info->name, "mirror") ||
                Q_stristr(info->name, "reflect") ||
                Q_stristr(info->name, "portal") ||
                Q_stristr(info->name, "camera") ||
                Q_stristr(info->name, "monitor")) {
                texinfo_reflect[i] = 1;
            }
        }
    }

    // setup drawflags, etc
    for (i = n64surfs = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
        // hack surface flags into drawflags for faster access
        surf->drawflags &= ~(DSURF_UNDERWATER | DSURF_REFLECT);
        surf->drawflags |= surf->texinfo->draw_flags & ~(DSURF_PLANEBACK | DSURF_UNDERWATER | DSURF_REFLECT);

        if (texinfo_reflect && surf->texinfo) {
            ptrdiff_t ti_idx = surf->texinfo - bsp->texinfo;
            if (ti_idx >= 0 && ti_idx < bsp->numtexinfo && texinfo_reflect[ti_idx]) {
                surf->drawflags |= DSURF_REFLECT;
            }
        }

        // Tag submerged solid world faces for single-pass analytical caustics (REND-06).
        if (bsp->nodes && bsp->edges && bsp->vertices && surf->plane &&
            surf->numsurfedges >= 3 &&
            !(surf->drawflags & (SURF_SKY | SURF_NODRAW | SURF_WARP))) {
            vec3_t center = { 0.0f, 0.0f, 0.0f };
            int vcnt = 0;
            for (int k = 0; k < surf->numsurfedges; k++) {
                const msurfedge_t *se = &surf->firstsurfedge[k];
                if ((int)se->edge < bsp->numedges) {
                    uint32_t vidx = bsp->edges[se->edge].v[se->vert];
                    if ((int)vidx < bsp->numvertices) {
                        VectorAdd(center, bsp->vertices[vidx].point, center);
                        vcnt++;
                    }
                }
            }
            if (vcnt > 0) {
                VectorScale(center, 1.0f / (float)vcnt, center);
                vec3_t fn;
                if (surf->drawflags & DSURF_PLANEBACK)
                    VectorNegate(surf->plane->normal, fn);
                else
                    VectorCopy(surf->plane->normal, fn);
                vec3_t probe;
                VectorMA(center, 2.0f, fn, probe);
                const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, probe);
                if (leaf && (leaf->contents[0] & CONTENTS_WATER)) {
                    surf->drawflags |= DSURF_UNDERWATER;
                }
            }
        }

        // Daikatana WAL v3 textures with index-255 transparency render cutout
        // alpha-tested when not already translucent/sky/nodraw.
        if (bsp->is_dk_bsp && surf->texinfo->image &&
            (surf->texinfo->image->flags & IF_TRANSPARENT) &&
            !(surf->drawflags & (SURF_TRANS_MASK | SURF_SKY | SURF_NODRAW))) {
            surf->drawflags |= SURF_ALPHATEST;
        }

        // Apply per-map/cvar Quake 1 liquid translucency (continuous alpha applied in
        // color_for_surface & GL_DrawFace; SURF_TRANS66 marks translucent pass, #53).
        if (bsp->q1_data && (surf->drawflags & SURF_WARP) && !(surf->drawflags & SURF_TRANS_MASK)) {
            int ti = (int)(surf->texinfo - bsp->texinfo);
            int mt_idx = (ti >= 0 && ti < bsp->numtexinfo && bsp->q1_data->texinfo_miptex)
                             ? bsp->q1_data->texinfo_miptex[ti] : -1;
            if (mt_idx >= 0 && mt_idx < bsp->q1_data->num_miptex) {
                float la = Q1_CL_LiquidAlpha(bsp->q1_data->miptex[mt_idx].liquid_type);
                if (la < 0.99f) {
                    surf->drawflags |= SURF_TRANS66;
                }
            }
        }

        // clear statebits from previous load
        surf->statebits = GLS_DEFAULT;

        // don't count sky surfaces unless using cubemaps
        if (surf->drawflags & SURF_SKY) {
            if (!gl_static.use_cubemaps) {
                surf->drawflags |= SURF_NODRAW; // simplify other code
                continue;
            }
            surf->drawflags &= ~SURF_NODRAW;
        }

        // ignore NODRAW bit in vanilla Q2 maps for compatibility
        if (surf->drawflags & SURF_NODRAW) {
            if (bsp->has_bspx || bsp->is_sin_rbsp || bsp->is_dk_bsp || bsp->is_anox_bsp ||
                bsp->is_sof_bsp || Com_GameIsKingpin() || Com_GameIsHeretic2())
                continue;
            surf->drawflags &= ~SURF_NODRAW;
        }

        // Anachronox grates/fences encode alpha transparency in 32-bit TGA/PNG
        // without setting classic Q2 SURF_ALPHATEST in the BSP surface flags.
        if (bsp->is_anox_bsp && surf->texinfo->image &&
            (surf->texinfo->image->flags & IF_TRANSPARENT) &&
            !(surf->drawflags & (SURF_TRANS_MASK | SURF_SKY | SURF_NODRAW))) {
            surf->drawflags |= SURF_ALPHATEST;
        }

        if (surf->drawflags & (SURF_N64_UV | SURF_N64_SCROLL_X | SURF_N64_SCROLL_Y))
            n64surfs++;

        if (surf->drawflags & SURF_WARP)
            gl_static.world.has_trans_warp = true;

        surf->liquid_kind = (surf->drawflags & SURF_WARP)
            ? (uint8_t)R_Liquids_ClassifySurface(bsp, surf)
            : (uint8_t)R_LIQUID_TYPE_WATER;
    }

    {
        int reflect_count = 0;
        for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
            if (!(surf->drawflags & SURF_NODRAW) &&
                surf->plane && surf->numsurfedges >= 3 &&
                (surf->drawflags & (DSURF_REFLECT | SURF_WARP))) {
                reflect_count++;
            }
        }
        if (reflect_count > 0) {
            gl_static.world.reflect_faces = R_Malloc((size_t)reflect_count * sizeof(int));
            int out_idx = 0;
            for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
                if (!(surf->drawflags & SURF_NODRAW) &&
                    surf->plane && surf->numsurfedges >= 3 &&
                    (surf->drawflags & (DSURF_REFLECT | SURF_WARP))) {
                    gl_static.world.reflect_faces[out_idx++] = i;
                }
            }
            gl_static.world.num_reflect_faces = out_idx;
        }
    }

    free(texinfo_reflect);

    // remove fake sky faces in vanilla Q2 maps only (not Q1/SiN/Kingpin/Heretic II/Daikatana/Anachronox/SoF)
    if (!bsp->has_bspx && !bsp->q1_data && !bsp->is_sin_rbsp && !bsp->is_dk_bsp && !bsp->is_anox_bsp &&
        !bsp->is_sof_bsp && !Com_GameIsKingpin() && !Com_GameIsHeretic2() && gl_static.use_cubemaps)
        remove_fake_sky_faces(bsp);

    // Subdivide horizontal pools and recognized waterfall sheets for displacement.
    // Parallelize across worker threads when multiple horizontal warp faces exist.
    r_liquid_subdiv_mesh_t *liquid_meshes = NULL;
    if (gl_static.use_shaders && bsp->numfaces > 0) {
        liquid_meshes = calloc((size_t)bsp->numfaces, sizeof(*liquid_meshes));
    }
    const int world_face_end = (bsp->nummodels > 0 && bsp->models &&
                                bsp->models[0].firstface && bsp->models[0].numfaces > 0)
        ? (int)((bsp->models[0].firstface - bsp->faces) + bsp->models[0].numfaces)
        : bsp->numfaces;

    int *warp_face_ids = NULL;
    uint32_t warp_face_count = 0;
    if (liquid_meshes) {
        for (i = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
            surf->subdiv_num_verts = 0;
            surf->subdiv_num_indices = 0;
            if ((surf->drawflags & (SURF_NODRAW | SURF_SKY)) ||
                !(surf->drawflags & SURF_WARP) || !surf->plane ||
                surf->numsurfedges < 3 || surf->numsurfedges > 64) {
                continue;
            }
            if (fabsf(surf->plane->normal[2]) <= 0.70f && !R_Liquids_IsWaterfall(surf))
                continue;
            warp_face_count++;
        }
        if (warp_face_count > 0) {
            warp_face_ids = malloc((size_t)warp_face_count * sizeof(int));
            if (!warp_face_ids)
                warp_face_count = 0;
            uint32_t wi = 0;
            for (i = 0, surf = bsp->faces; i < bsp->numfaces && wi < warp_face_count; i++, surf++) {
                if ((surf->drawflags & (SURF_NODRAW | SURF_SKY)) ||
                    !(surf->drawflags & SURF_WARP) || !surf->plane ||
                    surf->numsurfedges < 3 || surf->numsurfedges > 64) {
                    continue;
                }
                if (fabsf(surf->plane->normal[2]) <= 0.70f && !R_Liquids_IsWaterfall(surf))
                    continue;
                warp_face_ids[wi++] = i;
            }
            warp_face_count = wi;
        }
    }

    if (warp_face_ids && warp_face_count > 0) {
        gl_liquid_subdiv_ctx_t lctx = {
            .bsp = bsp,
            .face_ids = warp_face_ids,
            .meshes = liquid_meshes,
            .world_face_end = world_face_end,
        };
        if (Jobs_IsThreaded() && warp_face_count >= 4u) {
            Jobs_ParallelFor("gl_liquid_subdiv", warp_face_count, 2u,
                             JOB_PRIORITY_HIGH, gl_liquid_subdiv_worker, &lctx, NULL);
        } else {
            gl_liquid_subdiv_worker(&lctx, 0u, warp_face_count, NULL);
        }
        free(warp_face_ids);
    }

    // calculate vertex buffer size in bytes
    for (i = size = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++) {
        if (!(surf->drawflags & SURF_NODRAW)) {
            uint32_t fverts = surf->subdiv_num_verts ? surf->subdiv_num_verts : surf->numsurfedges;
            size += (size_t)fverts * VERTEX_SIZE * sizeof(vec_t);
        }
    }

    // try VBO first, then allocate on heap
    if (create_surface_vbo(size)) {
        gl_static.world.liquid_meshes = liquid_meshes;
        gl_static.world.num_liquid_meshes = liquid_meshes ? bsp->numfaces : 0;
        Com_DPrintf("%s: %zu bytes of vertex data as VBO\n", __func__, size);
    } else {
        if (liquid_meshes) {
            for (i = 0; i < bsp->numfaces; i++) {
                R_Liquids_FreeSubdivMesh(&liquid_meshes[i]);
                bsp->faces[i].subdiv_num_verts = 0;
                bsp->faces[i].subdiv_num_indices = 0;
            }
            free(liquid_meshes);
            liquid_meshes = NULL;
        }
        for (i = size = 0, surf = bsp->faces; i < bsp->numfaces; i++, surf++)
            if (!(surf->drawflags & SURF_NODRAW))
                size += surf->numsurfedges * VERTEX_SIZE * sizeof(vec_t);
        gl_static.world.vertices = R_Malloc(size);
        Com_DPrintf("%s: %zu bytes of vertex data on heap\n", __func__, size);
    }
    gl_static.world.buffer_size = size;

    gl_static.nolm_mask = SURF_NOLM_MASK_DEFAULT;
    gl_static.use_bmodel_skies = gl_static.use_cubemaps && bsp->has_bspx;

    // only supported in BSPX, decoupled, N64, and relit maps because vanilla
    // Q2 maps have broken lightofs for liquids/alphas. legacy renderer doesn't
    // support lightmapped liquids too.
    if (R_Liquids_MapSupportsLightmaps(bsp, n64surfs) && gl_static.use_shaders)
        gl_static.nolm_mask = SURF_NOLM_MASK_REMASTER;

    glr.fd.lightstyles = &(lightstyle_t){ 1 };

    // post process all surfaces
    upload_world_surfaces();

    glr.fd.lightstyles = NULL;

    GL_ShowErrors(__func__);
}
