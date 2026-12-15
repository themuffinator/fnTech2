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

/*
 * OpenGL dual-tier volumetric lighting & volumetric fog backend (REND-12):
 *  - Mode 0: Off (zero GPU allocations, byte-identical rollback)
 *  - Mode 1: Tier 1 compatibility analytical raymarch (GL 3.2/3.3 / GLES 3.0;
 *            half-res LRU-pooled RGBA16F 2D scatter target, 0 per-frame
 *            reallocations under mirrors/dynamic res, 8-16 IGN jittered steps)
 *  - Mode 2: Tier 2/3 compute 3D froxel volume (Low..Ultra quality ladder,
 *            density -> shadowed scatter w/ temporal reprojection -> analytical
 *            Beer-Lambert integration, bilateral opaque composite + direct 3D
 *            sampling on transparents/particles)
 */

#include "gl.h"
#include "renderer/light_cookies.h"
#include "renderer/volumetrics.h"

#include <math.h>
#include <string.h>

typedef struct {
    GLuint fbo;
    GLuint tex;
    uint32_t width;
    uint32_t height;
} gl_vol_lru_target_t;

typedef struct {
    bool initialized;
    GLuint ubo;

    /* Shared zero-overhead 1x1(x1) dummy fallback textures (scatter=0, trans=1) */
    GLuint dummy_3d_tex;
    GLuint dummy_2d_tex;

    /* Tier 2/3 Compute 3D Froxel resources (lazily allocated only when mode == 2) */
    bool compute_attempted;
    bool compute_available;
    GLuint prog_density;
    GLuint prog_scatter;
    GLuint prog_integrate;
    GLuint density_tex;
    GLuint scatter_tex[2];
    GLuint integrated_tex;
    uint32_t grid_w;
    uint32_t grid_h;
    uint32_t grid_d;
    int scatter_ping;
    bool history_primed;

    /* Tier 1 Analytical Raymarch resources (lazily allocated only when mode == 1) */
    bool raymarch_attempted;
    bool raymarch_available;
    GLuint prog_raymarch;
    GLuint dummy_vao;
    r_vol_lru_pool_t lru_pool;
    gl_vol_lru_target_t lru_targets[R_VOL_LRU_POOL_CAPACITY];
    int active_lru_slot;

    /* Per-frame state */
    r_volumetric_ubo_t frame_ubo;
    r_vol_mode_t effective_mode;
    bool frame_active;
    bool froxels_ready;
    bool raymarch_ready;
    uint64_t vram_bytes;
} gl_volumetrics_state_t;

static gl_volumetrics_state_t gl_vol;

static bool GL_Vol_HasComputeSupport(void)
{
    return gl_static.use_shaders &&
           !gl_config.ver_es &&
           (gl_config.caps & (QGL_CAP_COMPUTE_SHADER | QGL_CAP_IMAGE_LOAD_STORE |
                              QGL_CAP_SHADER_STORAGE)) ==
               (QGL_CAP_COMPUTE_SHADER | QGL_CAP_IMAGE_LOAD_STORE |
                QGL_CAP_SHADER_STORAGE) &&
           qglDispatchCompute && qglMemoryBarrier && qglBindImageTexture &&
           qglTexImage3D && qglBindBufferBase;
}

static GLuint GL_Vol_CompileShader(GLenum type, const char *src, const char *label)
{
    GLuint sh = qglCreateShader(type);
    if (!sh) {
        return 0;
    }
    qglShaderSource(sh, 1, &src, NULL);
    qglCompileShader(sh);
    GLint ok = 0;
    qglGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log_buf[1024];
        log_buf[0] = '\0';
        qglGetShaderInfoLog(sh, sizeof(log_buf), NULL, log_buf);
        Com_WPrintf("GL_Volumetrics: %s compile failed:\n%s\n", label, log_buf);
        qglDeleteShader(sh);
        return 0;
    }
    return sh;
}

static GLuint GL_Vol_LinkCompute(const char *src, const char *label)
{
    GLuint cs = GL_Vol_CompileShader(GL_COMPUTE_SHADER, src, label);
    if (!cs) {
        return 0;
    }
    GLuint prog = qglCreateProgram();
    if (!prog) {
        qglDeleteShader(cs);
        return 0;
    }
    qglAttachShader(prog, cs);
    qglLinkProgram(prog);
    qglDeleteShader(cs);
    GLint ok = 0;
    qglGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log_buf[1024];
        log_buf[0] = '\0';
        qglGetProgramInfoLog(prog, sizeof(log_buf), NULL, log_buf);
        Com_WPrintf("GL_Volumetrics: %s link failed:\n%s\n", label, log_buf);
        qglDeleteProgram(prog);
        return 0;
    }
    return prog;
}

/* Shared GLSL header block for Volumetrics UBO (binding = 5, std140) */
#define GL_VOL_UBO_DECL \
    "struct VolLocalVolume {\n" \
    "  vec4 center_radius;\n" \
    "  vec4 half_extents_pad;\n" \
    "  vec4 axis_x_density;\n" \
    "  vec4 axis_y_flags;\n" \
    "  vec4 axis_z_aniso;\n" \
    "  vec4 color_scatter;\n" \
    "};\n" \
    "layout(std140) uniform VolumetricsBlock {\n" \
    "  vec4 v_grid_dims;\n" \
    "  vec4 v_depth_params;\n" \
    "  vec4 v_view_origin;\n" \
    "  vec4 v_view_forward;\n" \
    "  vec4 v_view_right;\n" \
    "  vec4 v_view_up;\n" \
    "  vec4 v_prev_origin;\n" \
    "  vec4 v_prev_forward;\n" \
    "  vec4 v_prev_right;\n" \
    "  vec4 v_prev_up;\n" \
    "  vec4 v_jitter_params;\n" \
    "  vec4 v_media_global;\n" \
    "  vec4 v_media_height;\n" \
    "  vec4 v_media_height2;\n" \
    "  vec4 v_media_height_end;\n" \
    "  vec4 v_map_fog_params;\n" \
    "  vec4 v_media_underwater;\n" \
    "  vec4 v_media_underwater2;\n" \
    "  vec4 v_sun_dir_int;\n" \
    "  vec4 v_sun_color_active;\n" \
    "  vec4 v_sky_ambient_pad;\n" \
    "  vec4 v_limits_debug;\n" \
    "  vec4 v_counts_params;\n" \
    "  vec4 v_viewport_depth;\n" \
    "  VolLocalVolume v_volumes[16];\n" \
    "};\n"

#define GL_VOL_NOISE_AND_MEDIA_FUNC \
    "float vol_hash31(vec3 p) {\n" \
    "  p = fract(p * 0.1031);\n" \
    "  p += dot(p, p.yzx + 33.33);\n" \
    "  return fract((p.x + p.y) * p.z);\n" \
    "}\n" \
    "float vol_noise3(vec3 p) {\n" \
    "  vec3 i = floor(p);\n" \
    "  vec3 f = fract(p);\n" \
    "  f = f * f * (3.0 - 2.0 * f);\n" \
    "  float n000 = vol_hash31(i + vec3(0.0, 0.0, 0.0));\n" \
    "  float n100 = vol_hash31(i + vec3(1.0, 0.0, 0.0));\n" \
    "  float n010 = vol_hash31(i + vec3(0.0, 1.0, 0.0));\n" \
    "  float n110 = vol_hash31(i + vec3(1.0, 1.0, 0.0));\n" \
    "  float n001 = vol_hash31(i + vec3(0.0, 0.0, 1.0));\n" \
    "  float n101 = vol_hash31(i + vec3(1.0, 0.0, 1.0));\n" \
    "  float n011 = vol_hash31(i + vec3(0.0, 1.0, 1.0));\n" \
    "  float n111 = vol_hash31(i + vec3(1.0, 1.0, 1.0));\n" \
    "  float nx00 = mix(n000, n100, f.x);\n" \
    "  float nx10 = mix(n010, n110, f.x);\n" \
    "  float nx01 = mix(n001, n101, f.x);\n" \
    "  float nx11 = mix(n011, n111, f.x);\n" \
    "  return mix(mix(nx00, nx10, f.y), mix(nx01, nx11, f.y), f.z);\n" \
    "}\n" \
    "vec4 vol_eval_media(vec3 world_pos) {\n" \
    "  float time_s = v_view_origin.w;\n" \
    "  float noise_str = v_media_height2.z;\n" \
    "  float noise_mod = 1.0;\n" \
    "  if (noise_str > 0.001) {\n" \
    "    vec3 np = world_pos * v_media_height2.w + vec3(time_s * 0.10, time_s * 0.06, -time_s * 0.05);\n" \
    "    float n = vol_noise3(np) * 0.65 + vol_noise3(np * 2.07 + vec3(7.3, 1.9, 4.1)) * 0.35;\n" \
    "    noise_mod = mix(1.0, 0.50 + 1.00 * n, noise_str);\n" \
    "  }\n" \
    "  bool fog_replace = (v_map_fog_params.x > 0.5);\n" \
    "  float map_noise = fog_replace ? mix(1.0, noise_mod, 0.45) : noise_mod;\n" \
    "  float sigma_t = v_media_global.w * map_noise;\n" \
    "  vec3 scatter_coeff = v_media_global.rgb * sigma_t;\n" \
    "  if (v_media_height.w > 0.00001 && v_media_height2.y > 0.00001) {\n" \
    "    float dz = max(world_pos.z - v_media_height2.x, 0.0);\n" \
    "    float h_dens = v_media_height.w * exp(-min(v_media_height2.y * dz, 80.0)) * map_noise;\n" \
    "    float h_span = v_media_height_end.w - v_media_height2.x;\n" \
    "    float h_frac = (abs(h_span) > 1e-4)\n" \
    "        ? clamp((world_pos.z - v_media_height2.x) / h_span, 0.0, 1.0)\n" \
    "        : 0.0;\n" \
    "    vec3 h_col = mix(v_media_height.rgb, v_media_height_end.rgb, h_frac);\n" \
    "    if (v_map_fog_params.w > 1.5) {\n" \
    "      vec3 hc = max(h_col, vec3(0.0));\n" \
    "      h_col = mix(hc * (1.0 / 12.92), pow((hc + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)), step(vec3(0.04045), hc));\n" \
    "    }\n" \
    "    sigma_t += h_dens;\n" \
    "    scatter_coeff += h_col * h_dens;\n" \
    "  }\n" \
    "  if (v_media_underwater.w > 0.004) {\n" \
    "    float uw_d = v_media_underwater2.x * v_media_underwater.w * mix(1.0, noise_mod, 0.55);\n" \
    "    sigma_t += uw_d;\n" \
    "    scatter_coeff += v_media_underwater.rgb * uw_d;\n" \
    "  }\n" \
    "  int vol_cnt = int(v_counts_params.y + 0.5);\n" \
    "  for (int i = 0; i < 16; ++i) {\n" \
    "    if (i >= vol_cnt) break;\n" \
    "    vec3 d = world_pos - v_volumes[i].center_radius.xyz;\n" \
    "    float r = v_volumes[i].center_radius.w;\n" \
    "    if (dot(d, d) > r * r) continue;\n" \
    "    vec3 lp = vec3(dot(d, v_volumes[i].axis_x_density.xyz),\n" \
    "                   dot(d, v_volumes[i].axis_y_flags.xyz),\n" \
    "                   dot(d, v_volumes[i].axis_z_aniso.xyz));\n" \
    "    vec3 he = max(v_volumes[i].half_extents_pad.xyz, vec3(1.0));\n" \
    "    vec3 q = abs(lp) / he;\n" \
    "    float m = max(q.x, max(q.y, q.z));\n" \
    "    if (m >= 1.0) continue;\n" \
    "    float feather = clamp(v_volumes[i].half_extents_pad.w, 0.05, 1.0);\n" \
    "    float edge_w = smoothstep(1.0, max(1.0 - feather, 0.0), m);\n" \
    "    float ld = v_volumes[i].axis_x_density.w * edge_w * noise_mod;\n" \
    "    sigma_t += ld;\n" \
    "    scatter_coeff += v_volumes[i].color_scatter.rgb * (ld * v_volumes[i].color_scatter.w);\n" \
    "  }\n" \
    "  return vec4(max(scatter_coeff, vec3(0.0)), max(sigma_t, 0.0));\n" \
    "}\n"

#define GL_VOL_RADIOMETRY_FUNCS \
    "float vol_slice_depth(float s) {\n" \
    "  return v_depth_params.x * pow(v_depth_params.y / max(v_depth_params.x, 0.5), clamp(s, 0.0, 1.0));\n" \
    "}\n" \
    "vec3 vol_world_from_uv_z(vec2 uv, float lin_z) {\n" \
    "  vec2 ndc = uv * 2.0 - 1.0;\n" \
    "  vec3 ray = v_view_forward.xyz\n" \
    "           + v_view_right.xyz * (ndc.x * v_view_right.w)\n" \
    "           + v_view_up.xyz * (ndc.y * v_prev_origin.w * v_view_up.w);\n" \
    "  return v_view_origin.xyz + ray * lin_z;\n" \
    "}\n" \
    "float vol_hg_phase(float cos_theta, float g) {\n" \
    "  float g2 = g * g;\n" \
    "  float d = max(1.0 + g2 - 2.0 * g * cos_theta, 1e-4);\n" \
    "  return (1.0 - g2) / (12.56637061 * d * sqrt(d));\n" \
    "}\n" \
    "vec3 vol_soft_ceiling(vec3 x, float lim) {\n" \
    "  float L = max(lim, 1e-4);\n" \
    "  return vec3(L) * (vec3(1.0) - exp(-max(x, vec3(0.0)) / L));\n" \
    "}\n" \
    "float vol_near_ramp(float dist) {\n" \
    "  return smoothstep(0.0, max(v_view_forward.w, 1.0), dist);\n" \
    "}\n" \
    "float vol_multi_transmittance(float tau) {\n" \
    "  return 0.65 * exp(-tau) + 0.35 * exp(-0.25 * tau);\n" \
    "}\n"

/* Pass 1: 3D froxel density + scattering albedo injection */
static const char k_gl_vol_density_comp[] =
    "#version 430\n"
    "layout(local_size_x = 8, local_size_y = 8, local_size_z = 4) in;\n"
    GL_VOL_UBO_DECL
    "layout(rgba16f, binding = 0) writeonly uniform image3D u_density_img;\n"
    GL_VOL_NOISE_AND_MEDIA_FUNC
    GL_VOL_RADIOMETRY_FUNCS
    "void main() {\n"
    "  ivec3 id = ivec3(gl_GlobalInvocationID);\n"
    "  ivec3 dims = ivec3(v_grid_dims.xyz + 0.5);\n"
    "  if (id.x >= dims.x || id.y >= dims.y || id.z >= dims.z) return;\n"
    "  vec3 cell = (vec3(id) + vec3(0.5) + v_jitter_params.xyz) / vec3(dims);\n"
    "  cell = clamp(cell, vec3(0.0001), vec3(0.9999));\n"
    "  float lin_z = vol_slice_depth(cell.z);\n"
    "  vec3 wpos = vol_world_from_uv_z(cell.xy, lin_z);\n"
    "  vec4 media = vol_eval_media(wpos);\n"
    "  imageStore(u_density_img, id, media);\n"
    "}\n";

/* Pass 2: 3D froxel shadowed scattering + temporal jittered reprojection */
static const char k_gl_vol_scatter_comp[] =
    "#version 430\n"
    "layout(local_size_x = 8, local_size_y = 8, local_size_z = 4) in;\n"
    GL_VOL_UBO_DECL
    "struct dlight_t {\n"
    "  vec3 position;\n"
    "  float radius;\n"
    "  vec4 color;\n"
    "  vec4 cone;\n"
    "  vec4 shadow_pages0;\n"
    "  vec4 shadow_pages1;\n"
    "};\n"
    "struct shadow_page_t {\n"
    "  mat4 matrix;\n"
    "  vec4 params;\n"
    "  vec4 location;\n"
    "};\n"
    "layout(std140) uniform DynamicLights {\n"
    "  int num_dlights; int receiver_flags; int dpad_2; int dpad_3;\n"
    "  vec4 cluster_view_right;\n"
    "  vec4 cluster_view_up;\n"
    "  vec4 cluster_view_forward;\n"
    "  vec4 cluster_view_origin;\n"
    "  vec4 cluster_viewport;\n"
    "  vec4 cluster_depth;\n"
    "  dlight_t ubo_dlights[" STRINGIFY(MAX_DLIGHTS) "];\n"
    "};\n"
    "layout(std140) uniform ShadowPages {\n"
    "  vec4 shadow_global;\n"
    "  vec4 shadow_sun;\n"
    "  vec4 shadow_moment_tuning;\n"
    "  shadow_page_t ubo_shadow_pages[" STRINGIFY(GL_SHADOW_MAX_PAGES_UBO) "];\n"
    "};\n"
    "#ifdef VOL_USE_SHADOW_SSBO\n"
    "layout(std430, binding = 4) readonly buffer ShadowPageBuffer {\n"
    "  shadow_page_t b_shadow_pages[];\n"
    "};\n"
    "#define VOL_SHADOW_PAGE(i) b_shadow_pages[(i)]\n"
    "#define VOL_SHADOW_PAGE_LIMIT " STRINGIFY(GL_SHADOW_MAX_PAGES) "\n"
    "#else\n"
    "#define VOL_SHADOW_PAGE(i) ubo_shadow_pages[(i)]\n"
    "#define VOL_SHADOW_PAGE_LIMIT " STRINGIFY(GL_SHADOW_MAX_PAGES_UBO) "\n"
    "#endif\n"
    "layout(std430, binding = 2) readonly buffer LightClusters { uvec4 b_light_clusters[]; };\n"
    "layout(std430, binding = 3) readonly buffer LightRecords  { dlight_t b_light_records[]; };\n"
    "layout(std430, binding = 4) readonly buffer ShadowPageBuffer { shadow_page_t b_shadow_pages[]; };\n"
    "layout(rgba16f, binding = 0) readonly  uniform image3D u_density_img;\n"
    "layout(rgba16f, binding = 1) writeonly uniform image3D u_scatter_out;\n"
    "uniform sampler2DArray u_shadowmap;\n"
    "uniform sampler2DArray u_light_cookies;\n"
    "uniform sampler3D      u_scatter_prev;\n"
    "vec3 vol_eval_cookie(dlight_t lt, vec3 light_to_pos) {\n"
    "  int pkd = int(floor(lt.shadow_pages1.w + 0.5));\n"
    "  int cidx = (pkd >> 1) & 31;\n"
    "  if (cidx <= 0) return vec3(1.0);\n"
    "  float d = length(light_to_pos);\n"
    "  if (d <= 1e-4) return vec3(1.0);\n"
    "  vec3 dir = light_to_pos / d;\n"
    "  float rot = float((pkd >> 6) & 63) * (6.28318530718 / 64.0);\n"
    "  vec2 uv;\n"
    "  if (lt.cone.w != 0.0 && cidx != 3 && cidx != 4 && cidx != 7) {\n"
    "    vec3 fwd = normalize(lt.cone.xyz);\n"
    "    vec3 up_ref = (abs(fwd.z) < 0.92) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
    "    vec3 right = normalize(cross(fwd, up_ref));\n"
    "    vec3 up = cross(right, fwd);\n"
    "    float z = max(dot(dir, fwd), 0.05);\n"
    "    float tan_h = sqrt(max(1.0 - lt.cone.w * lt.cone.w, 0.01)) / max(lt.cone.w, 0.08);\n"
    "    vec2 p = vec2(dot(dir, right), dot(dir, up)) / (z * tan_h);\n"
    "    float c = cos(rot), s = sin(rot);\n"
    "    p = vec2(p.x * c - p.y * s, p.x * s + p.y * c);\n"
    "    uv = clamp(p * 0.5 + vec2(0.5), vec2(0.01), vec2(0.99));\n"
    "  } else {\n"
    "    float c = cos(rot), s = sin(rot);\n"
    "    vec3 rdir = vec3(dir.x * c - dir.y * s, dir.x * s + dir.y * c, dir.z);\n"
    "    vec3 a = abs(rdir);\n"
    "    vec2 oct = rdir.xy / max(a.x + a.y + a.z, 1e-5);\n"
    "    if (rdir.z < 0.0) oct = (vec2(1.0) - abs(oct.yx)) * vec2(oct.x >= 0.0 ? 1.0 : -1.0, oct.y >= 0.0 ? 1.0 : -1.0);\n"
    "    uv = clamp(oct * 0.5 + vec2(0.5), vec2(0.004), vec2(0.996));\n"
    "  }\n"
    "  return textureLod(u_light_cookies, vec3(uv, float(cidx)), 0.0).rgb;\n"
    "}\n"
    GL_VOL_RADIOMETRY_FUNCS
    "float vol_page_bias(shadow_page_t sp, float clip_w) {\n"
    "  float raw_bias = sp.params.z;\n"
    "  float near_z = sp.location.z;\n"
    "  float inv_range = sp.location.w;\n"
    "  if (inv_range > 0.0 && raw_bias > 0.0) {\n"
    "    float persp_scale = near_z / max(clip_w * clip_w, near_z * near_z);\n"
    "    return clamp(raw_bias * persp_scale * 2.5, 0.00001, 0.004);\n"
    "  }\n"
    "  return clamp(max(raw_bias * 2.5, 0.0006), 0.0006, 0.008);\n"
    "}\n"
    "float vol_sample_shadow_page(int page, vec3 wpos) {\n"
    "  if (page < 0 || page >= int(shadow_global.x + 0.5)) return 1.0;\n"
    "  shadow_page_t sp = b_shadow_pages[page];\n"
    "  vec4 clip = sp.matrix * vec4(wpos, 1.0);\n"
    "  if (clip.w <= 0.0001) return 1.0;\n"
    "  vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);\n"
    "  if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) return 1.0;\n"
    "  float uv_scale = (sp.location.y > 0.0) ? sp.location.y : 1.0;\n"
    "  vec2 uv = clamp(tc.xy * uv_scale, vec2(0.0005), vec2(uv_scale - 0.0005));\n"
    "  int p_l = int(floor(sp.location.x + 0.5));\n"
    "  float d_map = textureLod(u_shadowmap, vec3(uv, float(p_l & 511)), 0.0).r;\n"
    "  int d_l = (p_l >> 9) - 1;\n"
    "  if (d_l >= 0) d_map = min(d_map, textureLod(u_shadowmap, vec3(uv, float(d_l)), 0.0).r);\n"
    "  float bias = vol_page_bias(sp, clip.w);\n"
    "  return (tc.z - bias <= d_map) ? 1.0 : 0.0;\n"
    "}\n"
    "float vol_sun_shadow(vec3 wpos) {\n"
    "  if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;\n"
    "  int first_p = int(shadow_sun.x + 0.5);\n"
    "  int cnt = int(shadow_sun.y + 0.5);\n"
    "  for (int i = 0; i < 4; ++i) {\n"
    "    if (i >= cnt) break;\n"
    "    int p = first_p + i;\n"
    "    if (p < 0 || p >= int(shadow_global.x + 0.5)) continue;\n"
    "    shadow_page_t sp = b_shadow_pages[p];\n"
    "    vec4 clip = sp.matrix * vec4(wpos, 1.0);\n"
    "    if (clip.w <= 0.0001) continue;\n"
    "    vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);\n"
    "    if (any(lessThan(tc, vec3(0.01))) || any(greaterThan(tc, vec3(0.99)))) continue;\n"
    "    float uv_scale = (sp.location.y > 0.0) ? sp.location.y : 1.0;\n"
    "    vec2 uv = clamp(tc.xy * uv_scale, vec2(0.0005), vec2(uv_scale - 0.0005));\n"
    "    int p_l = int(floor(sp.location.x + 0.5));\n"
    "    float d_map = textureLod(u_shadowmap, vec3(uv, float(p_l & 511)), 0.0).r;\n"
    "    float bias = vol_page_bias(sp, clip.w);\n"
    "    return (tc.z - bias <= d_map) ? 1.0 : 0.0;\n"
    "  }\n"
    "  return 1.0;\n"
    "}\n"
    "float vol_light_shadow(dlight_t lt, vec3 wpos) {\n"
    "  float kind = lt.shadow_pages1.z;\n"
    "  if (kind < 0.5) return 1.0;\n"
    "  float page_f;\n"
    "  if (kind < 1.5) {\n"
    "    vec3 d = wpos - lt.position;\n"
    "    vec3 ad = abs(d);\n"
    "    int face = (ad.x >= ad.y && ad.x >= ad.z) ? (d.x >= 0.0 ? 0 : 1)\n"
    "             : (ad.y >= ad.z) ? (d.y >= 0.0 ? 2 : 3) : (d.z >= 0.0 ? 4 : 5);\n"
    "    page_f = (face < 4) ? lt.shadow_pages0[face] : lt.shadow_pages1[face - 4];\n"
    "  } else {\n"
    "    page_f = lt.shadow_pages0.x;\n"
    "  }\n"
    "  if (page_f < 0.0) return 1.0;\n"
    "  return vol_sample_shadow_page(int(page_f + 0.5), wpos);\n"
    "}\n"
    "void main() {\n"
    "  ivec3 id = ivec3(gl_GlobalInvocationID);\n"
    "  ivec3 dims = ivec3(v_grid_dims.xyz + 0.5);\n"
    "  if (id.x >= dims.x || id.y >= dims.y || id.z >= dims.z) return;\n"
    "  vec4 media = imageLoad(u_density_img, id);\n"
    "  vec3 sigma_s = media.rgb;\n"
    "  float sigma_t = media.a;\n"
    "  vec3 cell = (vec3(id) + vec3(0.5) + v_jitter_params.xyz) / vec3(dims);\n"
    "  cell = clamp(cell, vec3(0.0001), vec3(0.9999));\n"
    "  float lin_z = vol_slice_depth(cell.z);\n"
    "  vec3 wpos = vol_world_from_uv_z(cell.xy, lin_z);\n"
    "  vec3 to_p = wpos - v_view_origin.xyz;\n"
    "  float dist = length(to_p);\n"
    "  vec3 vdir = to_p / max(dist, 1e-4);\n"
    "  float ramp = vol_near_ramp(dist);\n"
    "  float g = v_media_underwater2.w;\n"
    "  float intensity = v_media_underwater2.z;\n"
    "  int debug_mode = int(v_limits_debug.w + 0.5);\n"
    "  bool ignore_shadows = (debug_mode == 2);\n"
    "  vec3 hero_sum = vec3(0.0);\n"
    "  vec3 fill_sum = vec3(0.0);\n"
    "  if (dot(sigma_s, sigma_s) > 1e-12) {\n"
    "    if (v_sun_color_active.w > 0.5 && v_sun_dir_int.w > 0.001) {\n"
    "      float sun_vis = ignore_shadows ? 1.0 : vol_sun_shadow(wpos);\n"
    "      float phase = vol_hg_phase(dot(vdir, -v_sun_dir_int.xyz), g) * 4.0;\n"
    "      hero_sum += v_sun_color_active.rgb * (v_sun_dir_int.w * phase * sun_vis);\n"
    "    }\n"
    "    fill_sum += v_sky_ambient_pad.rgb * v_sky_ambient_pad.w;\n"
    "    int max_l = min(int(v_counts_params.x + 0.5), num_dlights);\n"
    "    if (max_l > 0) {\n"
    "      if (cluster_view_origin.w > 0.5) {\n"
    "        int tx = clamp(int(cell.x * 16.0), 0, 15);\n"
    "        int ty = clamp(int(cell.y * 8.0), 0, 7);\n"
    "        int tz = clamp(int(floor(log2(max(lin_z, cluster_depth.x)) * cluster_depth.z + cluster_depth.w)), 0, 23);\n"
    "        int base = (tx + ty * 16 + tz * 128) * 2;\n"
    "        uvec4 m0 = b_light_clusters[base];\n"
    "        uvec4 m1 = b_light_clusters[base + 1];\n"
    "        int eval_n = 0;\n"
    "        while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u && eval_n < max_l) {\n"
    "          int idx;\n"
    "          if (m0.x != 0u)      { idx =       findLSB(m0.x); m0.x &= m0.x - 1u; }\n"
    "          else if (m0.y != 0u) { idx =  32 + findLSB(m0.y); m0.y &= m0.y - 1u; }\n"
    "          else if (m0.z != 0u) { idx =  64 + findLSB(m0.z); m0.z &= m0.z - 1u; }\n"
    "          else if (m0.w != 0u) { idx =  96 + findLSB(m0.w); m0.w &= m0.w - 1u; }\n"
    "          else if (m1.x != 0u) { idx = 128 + findLSB(m1.x); m1.x &= m1.x - 1u; }\n"
    "          else if (m1.y != 0u) { idx = 160 + findLSB(m1.y); m1.y &= m1.y - 1u; }\n"
    "          else if (m1.z != 0u) { idx = 192 + findLSB(m1.z); m1.z &= m1.z - 1u; }\n"
    "          else                 { idx = 224 + findLSB(m1.w); m1.w &= m1.w - 1u; }\n"
    "          dlight_t lt = b_light_records[idx];\n"
    "          vec3 to_l = lt.position - wpos;\n"
    "          float d2 = dot(to_l, to_l);\n"
    "          float rad = max(lt.radius, 1.0);\n"
    "          if (d2 >= rad * rad) continue;\n"
    "          eval_n++;\n"
    "          float dl = sqrt(d2);\n"
    "          float nd = dl / rad;\n"
    "          float win = max(1.0 - nd * nd, 0.0);\n"
    "          float soft = max(rad * 0.28, 32.0);\n"
    "          float atten = (win * win) * (soft * soft) / (d2 + soft * soft) * 1.4;\n"
    "          vec3 ldir = to_l / max(dl, 1e-4);\n"
    "          if (lt.cone.w != 0.0) {\n"
    "            float mag = -dot(ldir, lt.cone.xyz);\n"
    "            float spot = clamp((mag - clamp(lt.cone.w, -1.0, 0.9999)) / max(1.0 - lt.cone.w, 0.0001), 0.0, 1.0);\n"
    "            if (spot <= 0.0) continue;\n"
    "            atten *= spot;\n"
    "          }\n"
    "          float phase = vol_hg_phase(dot(vdir, ldir), g) * 4.0;\n"
    "          bool is_shadowed = (lt.shadow_pages1.z > 0.5);\n"
    "          float vis = (is_shadowed && !ignore_shadows) ? vol_light_shadow(lt, wpos) : 1.0;\n"
    "          vec3 cookie_c = vol_eval_cookie(lt, wpos - lt.position);\n"
    "          vec3 contrib = max(lt.color.rgb, vec3(0.0)) * cookie_c * (max(lt.color.a, 0.0) * atten * phase * vis);\n"
    "          if (is_shadowed) hero_sum += contrib;\n"
    "          else             fill_sum += contrib * 0.45;\n"
    "        }\n"
    "      } else {\n"
    "        int ubo_max = min(max_l, " STRINGIFY(MAX_DLIGHTS) ");\n"
    "        for (int idx = 0; idx < " STRINGIFY(MAX_DLIGHTS) "; ++idx) {\n"
    "          if (idx >= ubo_max) break;\n"
    "          dlight_t lt = ubo_dlights[idx];\n"
    "          vec3 to_l = lt.position - wpos;\n"
    "          float d2 = dot(to_l, to_l);\n"
    "          float rad = max(lt.radius, 1.0);\n"
    "          if (d2 >= rad * rad) continue;\n"
    "          float dl = sqrt(d2);\n"
    "          float nd = dl / rad;\n"
    "          float win = max(1.0 - nd * nd, 0.0);\n"
    "          float soft = max(rad * 0.28, 32.0);\n"
    "          float atten = (win * win) * (soft * soft) / (d2 + soft * soft) * 1.4;\n"
    "          vec3 ldir = to_l / max(dl, 1e-4);\n"
    "          if (lt.cone.w != 0.0) {\n"
    "            float mag = -dot(ldir, lt.cone.xyz);\n"
    "            float spot = clamp((mag - clamp(lt.cone.w, -1.0, 0.9999)) / max(1.0 - lt.cone.w, 0.0001), 0.0, 1.0);\n"
    "            if (spot <= 0.0) continue;\n"
    "            atten *= spot;\n"
    "          }\n"
    "          float phase = vol_hg_phase(dot(vdir, ldir), g) * 4.0;\n"
    "          bool is_shadowed = (lt.shadow_pages1.z > 0.5);\n"
    "          float vis = (is_shadowed && !ignore_shadows) ? vol_light_shadow(lt, wpos) : 1.0;\n"
    "          vec3 cookie_c = vol_eval_cookie(lt, wpos - lt.position);\n"
    "          vec3 contrib = max(lt.color.rgb, vec3(0.0)) * cookie_c * (max(lt.color.a, 0.0) * atten * phase * vis);\n"
    "          if (is_shadowed) hero_sum += contrib;\n"
    "          else             fill_sum += contrib * 0.45;\n"
    "        }\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  vec3 lit = vol_soft_ceiling(hero_sum * intensity, v_limits_debug.x)\n"
    "           + vol_soft_ceiling(fill_sum * intensity, v_limits_debug.y);\n"
    "  bool fog_replace = (v_map_fog_params.x > 0.5) && (debug_mode == 0);\n"
    "  vec4 cur = fog_replace\n"
    "      ? vec4(sigma_s * (vec3(1.0) + lit * ramp), sigma_t)\n"
    "      : vec4(sigma_s * lit * ramp, sigma_t * ramp);\n"
    "  if (v_prev_forward.w > 0.01 && v_jitter_params.w > 0.5) {\n"
    "    vec3 unjit_cell = (vec3(id) + vec3(0.5)) / vec3(dims);\n"
    "    vec3 uwpos = vol_world_from_uv_z(unjit_cell.xy, vol_slice_depth(unjit_cell.z));\n"
    "    vec3 rel = uwpos - v_prev_origin.xyz;\n"
    "    float pz = dot(rel, v_prev_forward.xyz);\n"
    "    if (pz > v_depth_params.x && pz < v_depth_params.y) {\n"
    "      float px = dot(rel, v_prev_right.xyz) / max(pz * v_prev_right.w, 1e-5);\n"
    "      float py = dot(rel, v_prev_up.xyz) / max(pz * v_prev_up.w, 1e-5);\n"
    "      vec2 puv = vec2(px * 0.5 + 0.5, (py * v_prev_origin.w) * 0.5 + 0.5);\n"
    "      float ps = log2(max(pz, v_depth_params.x)) * v_depth_params.z + v_depth_params.w;\n"
    "      if (all(greaterThanEqual(puv, vec2(0.0))) && all(lessThanEqual(puv, vec2(1.0))) && ps >= 0.0 && ps <= 1.0) {\n"
    "        vec4 prev = textureLod(u_scatter_prev, vec3(puv, ps), 0.0);\n"
    "        float diff = length(cur.rgb - prev.rgb) / max(length(cur.rgb) + length(prev.rgb) + 0.01, 0.01);\n"
    "        float w = v_prev_forward.w * clamp(1.0 - diff * 1.4, 0.0, 1.0);\n"
    "        cur = mix(cur, prev, w);\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  imageStore(u_scatter_out, id, max(cur, vec4(0.0)));\n"
    "}\n";

/* Pass 3: Front-to-back analytical Beer-Lambert segment integration */
static const char k_gl_vol_integrate_comp[] =
    "#version 430\n"
    "layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;\n"
    GL_VOL_UBO_DECL
    "layout(rgba16f, binding = 0) readonly  uniform image3D u_scatter_in;\n"
    "layout(rgba16f, binding = 1) writeonly uniform image3D u_integrated_out;\n"
    GL_VOL_RADIOMETRY_FUNCS
    "void main() {\n"
    "  ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "  ivec3 dims = ivec3(v_grid_dims.xyz + 0.5);\n"
    "  if (xy.x >= dims.x || xy.y >= dims.y) return;\n"
    "  vec2 uv = (vec2(xy) + vec2(0.5)) / vec2(dims.xy);\n"
    "  vec2 ndc = uv * 2.0 - 1.0;\n"
    "  vec3 ray = v_view_forward.xyz\n"
    "           + v_view_right.xyz * (ndc.x * v_view_right.w)\n"
    "           + v_view_up.xyz * (ndc.y * v_prev_origin.w * v_view_up.w);\n"
    "  float ray_len = length(ray);\n"
    "  bool fog_replace = (v_map_fog_params.x > 0.5) && (v_limits_debug.w < 0.5);\n"
    "  vec3 accum_scatter = vec3(0.0);\n"
    "  float accum_tau = 0.0;\n"
    "  float prev_z = v_depth_params.x;\n"
    "  float total_lim = fog_replace ? max(v_limits_debug.z, 3.0) : v_limits_debug.z;\n"
    "  for (int z = 0; z < dims.z; ++z) {\n"
    "    float next_z = vol_slice_depth(float(z + 1) / float(dims.z));\n"
    "    float ds = max((next_z - prev_z) * ray_len, 0.01);\n"
    "    prev_z = next_z;\n"
    "    vec4 sc = imageLoad(u_scatter_in, ivec3(xy, z));\n"
    "    float sigma_t = max(sc.a, 0.0);\n"
    "    float seg_tau = sigma_t * ds;\n"
    "    float seg_trans = exp(-seg_tau);\n"
    "    float integ_w = (sigma_t > 1e-5) ? ((1.0 - seg_trans) / sigma_t) : ds;\n"
    "    float trans_before = fog_replace ? exp(-accum_tau) : vol_multi_transmittance(accum_tau);\n"
    "    accum_scatter += trans_before * sc.rgb * integ_w;\n"
    "    accum_tau += seg_tau;\n"
    "    float trans_after = fog_replace ? exp(-accum_tau) : vol_multi_transmittance(accum_tau);\n"
    "    vec3 capped = vol_soft_ceiling(accum_scatter, total_lim);\n"
    "    imageStore(u_integrated_out, ivec3(xy, z), vec4(capped, clamp(trans_after, 0.0, 1.0)));\n"
    "  }\n"
    "}\n";

/* Tier 1 Compatibility Analytical Raymarch (GL 3.2/3.3 / GLES 3.0 — zero compute/3D) */
static const char k_gl_vol_raymarch_vert_body[] =
    "out vec2 v_tc;\n"
    "void main() {\n"
    "  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0, (gl_VertexID == 2) ? 3.0 : -1.0);\n"
    "  v_tc = p * 0.5 + 0.5;\n"
    "  gl_Position = vec4(p, 0.0, 1.0);\n"
    "}\n";

static const char k_gl_vol_raymarch_frag_body[] =
    "in vec2 v_tc;\n"
    "out vec4 o_color;\n"
    GL_VOL_UBO_DECL
    "struct dlight_t {\n"
    "  vec3 position;\n"
    "  float radius;\n"
    "  vec4 color;\n"
    "  vec4 cone;\n"
    "  vec4 shadow_pages0;\n"
    "  vec4 shadow_pages1;\n"
    "};\n"
    "struct shadow_page_t {\n"
    "  mat4 matrix;\n"
    "  vec4 params;\n"
    "  vec4 location;\n"
    "};\n"
    "layout(std140) uniform DynamicLights {\n"
    "  int num_dlights; int receiver_flags; int dpad_2; int dpad_3;\n"
    "  vec4 cluster_view_right;\n"
    "  vec4 cluster_view_up;\n"
    "  vec4 cluster_view_forward;\n"
    "  vec4 cluster_view_origin;\n"
    "  vec4 cluster_viewport;\n"
    "  vec4 cluster_depth;\n"
    "  dlight_t ubo_dlights[" STRINGIFY(MAX_DLIGHTS) "];\n"
    "};\n"
    "layout(std140) uniform ShadowPages {\n"
    "  vec4 shadow_global;\n"
    "  vec4 shadow_sun;\n"
    "  vec4 shadow_moment_tuning;\n"
    "  shadow_page_t ubo_shadow_pages[" STRINGIFY(GL_SHADOW_MAX_PAGES_UBO) "];\n"
    "};\n"
    "#ifdef VOL_USE_SHADOW_SSBO\n"
    "layout(std430, binding = 4) readonly buffer ShadowPageBuffer {\n"
    "  shadow_page_t b_shadow_pages[];\n"
    "};\n"
    "#define VOL_SHADOW_PAGE(i) b_shadow_pages[(i)]\n"
    "#define VOL_SHADOW_PAGE_LIMIT " STRINGIFY(GL_SHADOW_MAX_PAGES) "\n"
    "#else\n"
    "#define VOL_SHADOW_PAGE(i) ubo_shadow_pages[(i)]\n"
    "#define VOL_SHADOW_PAGE_LIMIT " STRINGIFY(GL_SHADOW_MAX_PAGES_UBO) "\n"
    "#endif\n"
    "uniform sampler2D      u_scene_depth;\n"
    "uniform sampler2DArray u_shadowmap;\n"
    "uniform sampler2DArray u_light_cookies;\n"
    "vec3 vol_eval_cookie(dlight_t lt, vec3 light_to_pos) {\n"
    "  int pkd = int(floor(lt.shadow_pages1.w + 0.5));\n"
    "  int cidx = (pkd >> 1) & 31;\n"
    "  if (cidx <= 0) return vec3(1.0);\n"
    "  float d = length(light_to_pos);\n"
    "  if (d <= 1e-4) return vec3(1.0);\n"
    "  vec3 dir = light_to_pos / d;\n"
    "  float rot = float((pkd >> 6) & 63) * (6.28318530718 / 64.0);\n"
    "  vec2 uv;\n"
    "  if (lt.cone.w != 0.0 && cidx != 3 && cidx != 4 && cidx != 7) {\n"
    "    vec3 fwd = normalize(lt.cone.xyz);\n"
    "    vec3 up_ref = (abs(fwd.z) < 0.92) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
    "    vec3 right = normalize(cross(fwd, up_ref));\n"
    "    vec3 up = cross(right, fwd);\n"
    "    float z = max(dot(dir, fwd), 0.05);\n"
    "    float tan_h = sqrt(max(1.0 - lt.cone.w * lt.cone.w, 0.01)) / max(lt.cone.w, 0.08);\n"
    "    vec2 p = vec2(dot(dir, right), dot(dir, up)) / (z * tan_h);\n"
    "    float c = cos(rot), s = sin(rot);\n"
    "    p = vec2(p.x * c - p.y * s, p.x * s + p.y * c);\n"
    "    uv = clamp(p * 0.5 + vec2(0.5), vec2(0.01), vec2(0.99));\n"
    "  } else {\n"
    "    float c = cos(rot), s = sin(rot);\n"
    "    vec3 rdir = vec3(dir.x * c - dir.y * s, dir.x * s + dir.y * c, dir.z);\n"
    "    vec3 a = abs(rdir);\n"
    "    vec2 oct = rdir.xy / max(a.x + a.y + a.z, 1e-5);\n"
    "    if (rdir.z < 0.0) oct = (vec2(1.0) - abs(oct.yx)) * vec2(oct.x >= 0.0 ? 1.0 : -1.0, oct.y >= 0.0 ? 1.0 : -1.0);\n"
    "    uv = clamp(oct * 0.5 + vec2(0.5), vec2(0.004), vec2(0.996));\n"
    "  }\n"
    "  return textureLod(u_light_cookies, vec3(uv, float(cidx)), 0.0).rgb;\n"
    "}\n"
    GL_VOL_NOISE_AND_MEDIA_FUNC
    GL_VOL_RADIOMETRY_FUNCS
    "float vol_lin_depth(float raw_d) {\n"
    "  float zn = v_viewport_depth.z;\n"
    "  float zf = v_viewport_depth.w;\n"
    "  float z = raw_d * 2.0 - 1.0;\n"
    "  return (2.0 * zn * zf) / max(zf + zn - z * (zf - zn), 1e-5);\n"
    "}\n"
    "float vol_page_bias(shadow_page_t sp, float clip_w) {\n"
    "  float raw_bias = sp.params.z;\n"
    "  float near_z = sp.location.z;\n"
    "  float inv_range = sp.location.w;\n"
    "  if (inv_range > 0.0 && raw_bias > 0.0) {\n"
    "    float persp_scale = near_z / max(clip_w * clip_w, near_z * near_z);\n"
    "    return clamp(raw_bias * persp_scale * 2.5, 0.00001, 0.004);\n"
    "  }\n"
    "  return clamp(max(raw_bias * 2.5, 0.0006), 0.0006, 0.008);\n"
    "}\n"
    "float vol_sample_shadow_page(int page, vec3 wpos) {\n"
    "  if (page < 0 || page >= int(shadow_global.x + 0.5) || page >= VOL_SHADOW_PAGE_LIMIT) return 1.0;\n"
    "  shadow_page_t sp = VOL_SHADOW_PAGE(page);\n"
    "  vec4 clip = sp.matrix * vec4(wpos, 1.0);\n"
    "  if (clip.w <= 0.0001) return 1.0;\n"
    "  vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);\n"
    "  if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) return 1.0;\n"
    "  float uv_scale = (sp.location.y > 0.0) ? sp.location.y : 1.0;\n"
    "  vec2 uv = clamp(tc.xy * uv_scale, vec2(0.0005), vec2(uv_scale - 0.0005));\n"
    "  int p_l = int(floor(sp.location.x + 0.5));\n"
    "  float d_map = textureLod(u_shadowmap, vec3(uv, float(p_l & 511)), 0.0).r;\n"
    "  int d_l = (p_l >> 9) - 1;\n"
    "  if (d_l >= 0) d_map = min(d_map, textureLod(u_shadowmap, vec3(uv, float(d_l)), 0.0).r);\n"
    "  float bias = vol_page_bias(sp, clip.w);\n"
    "  return (tc.z - bias <= d_map) ? 1.0 : 0.0;\n"
    "}\n"
    "float vol_sun_shadow(vec3 wpos) {\n"
    "  if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;\n"
    "  int first_p = int(shadow_sun.x + 0.5);\n"
    "  int cnt = int(shadow_sun.y + 0.5);\n"
    "  for (int i = 0; i < 4; ++i) {\n"
    "    if (i >= cnt) break;\n"
    "    int p = first_p + i;\n"
    "    if (p < 0 || p >= int(shadow_global.x + 0.5) || p >= VOL_SHADOW_PAGE_LIMIT) continue;\n"
    "    shadow_page_t sp = VOL_SHADOW_PAGE(p);\n"
    "    vec4 clip = sp.matrix * vec4(wpos, 1.0);\n"
    "    if (clip.w <= 0.0001) continue;\n"
    "    vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);\n"
    "    if (any(lessThan(tc, vec3(0.01))) || any(greaterThan(tc, vec3(0.99)))) continue;\n"
    "    float uv_scale = (sp.location.y > 0.0) ? sp.location.y : 1.0;\n"
    "    vec2 uv = clamp(tc.xy * uv_scale, vec2(0.0005), vec2(uv_scale - 0.0005));\n"
    "    int p_l = int(floor(sp.location.x + 0.5));\n"
    "    float d_map = textureLod(u_shadowmap, vec3(uv, float(p_l & 511)), 0.0).r;\n"
    "    float bias = vol_page_bias(sp, clip.w);\n"
    "    return (tc.z - bias <= d_map) ? 1.0 : 0.0;\n"
    "  }\n"
    "  return 1.0;\n"
    "}\n"
    "float vol_light_shadow(dlight_t lt, vec3 wpos) {\n"
    "  float kind = lt.shadow_pages1.z;\n"
    "  if (kind < 0.5) return 1.0;\n"
    "  float page_f;\n"
    "  if (kind < 1.5) {\n"
    "    vec3 d = wpos - lt.position;\n"
    "    vec3 ad = abs(d);\n"
    "    int face = (ad.x >= ad.y && ad.x >= ad.z) ? (d.x >= 0.0 ? 0 : 1)\n"
    "             : (ad.y >= ad.z) ? (d.y >= 0.0 ? 2 : 3) : (d.z >= 0.0 ? 4 : 5);\n"
    "    page_f = (face < 4) ? lt.shadow_pages0[face] : lt.shadow_pages1[face - 4];\n"
    "  } else {\n"
    "    page_f = lt.shadow_pages0.x;\n"
    "  }\n"
    "  if (page_f < 0.0) return 1.0;\n"
    "  return vol_sample_shadow_page(int(page_f + 0.5), wpos);\n"
    "}\n"
    "void main() {\n"
    "  float raw_d = texture(u_scene_depth, v_tc).r;\n"
    "  if (raw_d <= 0.305) {\n"
    "    o_color = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "    return;\n"
    "  }\n"
    "  bool is_sky = (raw_d >= 0.9998);\n"
    "  float scene_z_raw = is_sky ? v_depth_params.y : vol_lin_depth(raw_d);\n"
    "  float scene_z = min(scene_z_raw, v_depth_params.y);\n"
    "  float t_start = v_depth_params.x;\n"
    "  float t_end = max(scene_z, t_start + 1.0);\n"
    "  vec2 ndc = v_tc * 2.0 - 1.0;\n"
    "  vec3 ray_vec = v_view_forward.xyz\n"
    "               + v_view_right.xyz * (ndc.x * v_view_right.w)\n"
    "               + v_view_up.xyz * (ndc.y * v_prev_origin.w * v_view_up.w);\n"
    "  float ray_len = length(ray_vec);\n"
    "  vec3 vdir = ray_vec / max(ray_len, 1e-4);\n"
    "  int steps = clamp(int(v_counts_params.z + 0.5), 8, 16);\n"
    "  int debug_mode = int(v_limits_debug.w + 0.5);\n"
    "  bool ignore_shadows = (debug_mode == 2);\n"
    "  bool fog_replace = (v_map_fog_params.x > 0.5) && (debug_mode == 0);\n"
    "  if (is_sky && fog_replace) {\n"
    "    o_color = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "    return;\n"
    "  }\n"
    "  float ign = (debug_mode > 0)\n"
    "      ? 0.5\n"
    "      : fract(52.9829189 * fract(dot(gl_FragCoord.xy + vec2(v_grid_dims.w * 5.588238), vec2(0.06711056, 0.00583715))));\n"
    "  float g = v_media_underwater2.w;\n"
    "  float intensity = v_media_underwater2.z;\n"
    "  int max_l = min(int(v_counts_params.x + 0.5), min(num_dlights, " STRINGIFY(MAX_DLIGHTS) "));\n"
    "  vec3 accum_scatter = vec3(0.0);\n"
    "  float accum_tau = 0.0;\n"
    "  float dt = (t_end - t_start) / float(steps);\n"
    "  float ds = dt * ray_len;\n"
    "  for (int s = 0; s < 16; ++s) {\n"
    "    if (s >= steps) break;\n"
    "    float tz = t_start + (float(s) + ign) * dt;\n"
    "    vec3 wpos = v_view_origin.xyz + ray_vec * tz;\n"
    "    float dist = tz * ray_len;\n"
    "    float ramp = vol_near_ramp(dist);\n"
    "    vec4 media = vol_eval_media(wpos);\n"
    "    vec3 sigma_s = fog_replace ? media.rgb : (media.rgb * ramp);\n"
    "    float sigma_t = fog_replace ? media.a : (media.a * ramp);\n"
    "    vec3 hero_sum = vec3(0.0);\n"
    "    vec3 fill_sum = vec3(0.0);\n"
    "    if (dot(sigma_s, sigma_s) > 1e-12) {\n"
    "      if (v_sun_color_active.w > 0.5 && v_sun_dir_int.w > 0.001) {\n"
    "        float sun_vis = ignore_shadows ? 1.0 : vol_sun_shadow(wpos);\n"
    "        float phase = vol_hg_phase(dot(vdir, -v_sun_dir_int.xyz), g) * 4.0;\n"
    "        hero_sum += v_sun_color_active.rgb * (v_sun_dir_int.w * phase * sun_vis);\n"
    "      }\n"
    "      fill_sum += v_sky_ambient_pad.rgb * v_sky_ambient_pad.w;\n"
    "      for (int i = 0; i < 64; ++i) {\n"
    "        if (i >= max_l) break;\n"
    "        dlight_t lt = ubo_dlights[i];\n"
    "        vec3 to_l = lt.position - wpos;\n"
    "        float d2 = dot(to_l, to_l);\n"
    "        float rad = max(lt.radius, 1.0);\n"
    "        if (d2 >= rad * rad) continue;\n"
    "        float dl = sqrt(d2);\n"
    "        float nd = dl / rad;\n"
    "        float win = max(1.0 - nd * nd, 0.0);\n"
    "        float soft = max(rad * 0.28, 32.0);\n"
    "        float atten = (win * win) * (soft * soft) / (d2 + soft * soft) * 1.4;\n"
    "        vec3 ldir = to_l / max(dl, 1e-4);\n"
    "        if (lt.cone.w != 0.0) {\n"
    "          float mag = -dot(ldir, lt.cone.xyz);\n"
    "          float spot = clamp((mag - clamp(lt.cone.w, -1.0, 0.9999)) / max(1.0 - lt.cone.w, 0.0001), 0.0, 1.0);\n"
    "          if (spot <= 0.0) continue;\n"
    "          atten *= spot;\n"
    "        }\n"
    "        float phase = vol_hg_phase(dot(vdir, ldir), g) * 4.0;\n"
    "        bool is_shadowed = (lt.shadow_pages1.z > 0.5);\n"
    "        float vis = (is_shadowed && !ignore_shadows) ? vol_light_shadow(lt, wpos) : 1.0;\n"
    "        vec3 cookie_c = vol_eval_cookie(lt, wpos - lt.position);\n"
    "        vec3 contrib = max(lt.color.rgb, vec3(0.0)) * cookie_c * (max(lt.color.a, 0.0) * atten * phase * vis);\n"
    "        if (is_shadowed) hero_sum += contrib;\n"
    "        else             fill_sum += contrib * 0.45;\n"
    "      }\n"
    "    }\n"
    "    vec3 lit = vol_soft_ceiling(hero_sum * intensity, v_limits_debug.x)\n"
    "             + vol_soft_ceiling(fill_sum * intensity, v_limits_debug.y);\n"
    "    float seg_tau = sigma_t * ds;\n"
    "    float seg_trans = exp(-seg_tau);\n"
    "    float integ_w = (sigma_t > 1e-5) ? ((1.0 - seg_trans) / sigma_t) : ds;\n"
    "    float trans_before = fog_replace ? exp(-accum_tau) : vol_multi_transmittance(accum_tau);\n"
    "    vec3 seg_src = fog_replace ? (sigma_s * (vec3(1.0) + lit * ramp)) : (sigma_s * lit);\n"
    "    accum_scatter += trans_before * seg_src * integ_w;\n"
    "    accum_tau += seg_tau;\n"
    "  }\n"
    "  float total_lim = fog_replace ? max(v_limits_debug.z, 3.0) : v_limits_debug.z;\n"
    "  vec3 capped = vol_soft_ceiling(accum_scatter, total_lim);\n"
    "  float trans = clamp(fog_replace ? exp(-accum_tau) : vol_multi_transmittance(accum_tau), 0.0, 1.0);\n"
    "  if (fog_replace && !is_sky && v_map_fog_params.y > 1e-6 && scene_z_raw > v_depth_params.y) {\n"
    "    float extra_d = (scene_z_raw - v_depth_params.y) * ray_len;\n"
    "    float extra_t = exp(-v_map_fog_params.y * extra_d);\n"
    "    capped += trans * (1.0 - extra_t) * v_media_global.rgb;\n"
    "    trans *= extra_t;\n"
    "  }\n"
    "  if (is_sky && debug_mode == 0 && !fog_replace) {\n"
    "    trans = mix(1.0, trans, 0.35);\n"
    "    capped *= 0.65;\n"
    "  }\n"
    "  o_color = vec4(capped, trans);\n"
    "}\n";

static void GL_Vol_DestroyFroxelTextures(void)
{
    GLuint texs[4] = {
        gl_vol.density_tex,
        gl_vol.scatter_tex[0],
        gl_vol.scatter_tex[1],
        gl_vol.integrated_tex,
    };
    for (int i = 0; i < 4; ++i) {
        if (texs[i]) {
            if (gls.texnums[TMU_VOLUMETRIC_3D] == texs[i]) {
                gls.texnums[TMU_VOLUMETRIC_3D] = 0;
            }
            qglDeleteTextures(1, &texs[i]);
        }
    }
    gl_vol.density_tex = 0;
    gl_vol.scatter_tex[0] = 0;
    gl_vol.scatter_tex[1] = 0;
    gl_vol.integrated_tex = 0;
    gl_vol.grid_w = gl_vol.grid_h = gl_vol.grid_d = 0;
    gl_vol.history_primed = false;
}

static void GL_Vol_DestroyLruTargets(void)
{
    for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
        if (gl_vol.lru_targets[i].fbo) {
            qglDeleteFramebuffers(1, &gl_vol.lru_targets[i].fbo);
            gl_vol.lru_targets[i].fbo = 0;
        }
        if (gl_vol.lru_targets[i].tex) {
            if (gls.texnums[TMU_VOLUMETRIC_2D] == gl_vol.lru_targets[i].tex) {
                gls.texnums[TMU_VOLUMETRIC_2D] = 0;
            }
            qglDeleteTextures(1, &gl_vol.lru_targets[i].tex);
            gl_vol.lru_targets[i].tex = 0;
        }
        gl_vol.lru_targets[i].width = 0;
        gl_vol.lru_targets[i].height = 0;
    }
    R_Vol_LruPool_Reset(&gl_vol.lru_pool);
    gl_vol.active_lru_slot = -1;
}

static void GL_Vol_UpdateVramStats(void)
{
    uint64_t bytes = 0;
    if (gl_vol.density_tex && gl_vol.grid_w && gl_vol.grid_h && gl_vol.grid_d) {
        /* 4 RGBA16F 3D volumes (8 bytes/voxel): density, scatter[2], integrated */
        bytes += (uint64_t)gl_vol.grid_w * gl_vol.grid_h * gl_vol.grid_d * 8ULL * 4ULL;
    }
    for (int i = 0; i < R_VOL_LRU_POOL_CAPACITY; ++i) {
        if (gl_vol.lru_targets[i].tex) {
            bytes += (uint64_t)gl_vol.lru_targets[i].width *
                     gl_vol.lru_targets[i].height * 8ULL;
        }
    }
    gl_vol.vram_bytes = bytes;
    R_Volumetrics_UpdateBackendStats(
        gl_vol.effective_mode == R_VOL_MODE_RAYMARCH ? &gl_vol.lru_pool : NULL,
        bytes);
}

static GLuint GL_Vol_Create3DTexture(uint32_t w, uint32_t h, uint32_t d)
{
    GLuint tex = 0;
    qglGenTextures(1, &tex);
    if (!tex) {
        return 0;
    }
    GL_ForceTexture(TMU_VOLUMETRIC_3D, tex);
    qglTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F,
                  (GLsizei)w, (GLsizei)h, (GLsizei)d, 0,
                  GL_RGBA, GL_HALF_FLOAT, NULL);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    return tex;
}

static bool GL_Vol_EnsureComputePrograms(void)
{
    if (gl_vol.compute_attempted) {
        return gl_vol.compute_available;
    }
    gl_vol.compute_attempted = true;
    gl_vol.compute_available = false;
    if (!GL_Vol_HasComputeSupport()) {
        return false;
    }

    gl_vol.prog_density = GL_Vol_LinkCompute(k_gl_vol_density_comp, "vol_density.comp");
    gl_vol.prog_scatter = GL_Vol_LinkCompute(k_gl_vol_scatter_comp, "vol_scatter.comp");
    gl_vol.prog_integrate = GL_Vol_LinkCompute(k_gl_vol_integrate_comp, "vol_integrate.comp");
    if (!gl_vol.prog_density || !gl_vol.prog_scatter || !gl_vol.prog_integrate) {
        if (gl_vol.prog_density) qglDeleteProgram(gl_vol.prog_density);
        if (gl_vol.prog_scatter) qglDeleteProgram(gl_vol.prog_scatter);
        if (gl_vol.prog_integrate) qglDeleteProgram(gl_vol.prog_integrate);
        gl_vol.prog_density = gl_vol.prog_scatter = gl_vol.prog_integrate = 0;
        return false;
    }

    /* Bind UBO & texture units once on each program */
    GLuint idx;
    idx = qglGetUniformBlockIndex(gl_vol.prog_density, "VolumetricsBlock");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(gl_vol.prog_density, idx, UBO_VOLUMETRICS);

    idx = qglGetUniformBlockIndex(gl_vol.prog_scatter, "VolumetricsBlock");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(gl_vol.prog_scatter, idx, UBO_VOLUMETRICS);
    idx = qglGetUniformBlockIndex(gl_vol.prog_scatter, "DynamicLights");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(gl_vol.prog_scatter, idx, UBO_DLIGHTS);
    idx = qglGetUniformBlockIndex(gl_vol.prog_scatter, "ShadowPages");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(gl_vol.prog_scatter, idx, UBO_SHADOWS);

    qglUseProgram(gl_vol.prog_scatter);
    GLint loc = qglGetUniformLocation(gl_vol.prog_scatter, "u_shadowmap");
    if (loc != -1) qglUniform1i(loc, TMU_SHADOW);
    loc = qglGetUniformLocation(gl_vol.prog_scatter, "u_light_cookies");
    if (loc != -1) qglUniform1i(loc, TMU_LIGHT_COOKIES);
    loc = qglGetUniformLocation(gl_vol.prog_scatter, "u_scatter_prev");
    if (loc != -1) qglUniform1i(loc, TMU_VOLUMETRIC_3D);

    idx = qglGetUniformBlockIndex(gl_vol.prog_integrate, "VolumetricsBlock");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(gl_vol.prog_integrate, idx, UBO_VOLUMETRICS);
    GL_RestoreShaderProgram();

    gl_vol.compute_available = true;
    return true;
}

static bool GL_Vol_EnsureFroxelTargets(uint32_t w, uint32_t h, uint32_t d)
{
    if (gl_vol.density_tex && gl_vol.grid_w == w && gl_vol.grid_h == h && gl_vol.grid_d == d) {
        return true;
    }
    GL_Vol_DestroyFroxelTextures();
    gl_vol.density_tex = GL_Vol_Create3DTexture(w, h, d);
    gl_vol.scatter_tex[0] = GL_Vol_Create3DTexture(w, h, d);
    gl_vol.scatter_tex[1] = GL_Vol_Create3DTexture(w, h, d);
    gl_vol.integrated_tex = GL_Vol_Create3DTexture(w, h, d);
    if (!gl_vol.density_tex || !gl_vol.scatter_tex[0] ||
        !gl_vol.scatter_tex[1] || !gl_vol.integrated_tex) {
        GL_Vol_DestroyFroxelTextures();
        return false;
    }
    gl_vol.grid_w = w;
    gl_vol.grid_h = h;
    gl_vol.grid_d = d;
    gl_vol.scatter_ping = 0;
    gl_vol.history_primed = false;
    R_Volumetrics_ResetHistory();
    GL_Vol_UpdateVramStats();
    return true;
}

static bool GL_Vol_EnsureRaymarchProgram(void)
{
    if (gl_vol.raymarch_attempted) {
        return gl_vol.raymarch_available;
    }
    gl_vol.raymarch_attempted = true;
    gl_vol.raymarch_available = false;
    if (!gl_static.use_shaders || !qglBindBufferBase) {
        return false;
    }

    const bool use_ssbo_pages = !gl_config.ver_es &&
                                (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
    const char *v_hdr = gl_config.ver_es
        ? "#version 300 es\nprecision highp float;\n"
        : "#version 140\n";
    const char *f_hdr = gl_config.ver_es
        ? "#version 300 es\nprecision highp float;\nprecision highp int;\nprecision highp sampler2D;\nprecision highp sampler2DArray;\n"
        : (use_ssbo_pages
            ? "#version 430\n#define VOL_USE_SHADOW_SSBO 1\n"
            : "#version 140\n");
    const char *v_srcs[2] = { v_hdr, k_gl_vol_raymarch_vert_body };
    const char *f_srcs[2] = { f_hdr, k_gl_vol_raymarch_frag_body };

    GLuint vs = qglCreateShader(GL_VERTEX_SHADER);
    GLuint fs = qglCreateShader(GL_FRAGMENT_SHADER);
    if (!vs || !fs) {
        if (vs) qglDeleteShader(vs);
        if (fs) qglDeleteShader(fs);
        return false;
    }
    qglShaderSource(vs, 2, v_srcs, NULL);
    qglCompileShader(vs);
    GLint ok_v = 0;
    qglGetShaderiv(vs, GL_COMPILE_STATUS, &ok_v);
    qglShaderSource(fs, 2, f_srcs, NULL);
    qglCompileShader(fs);
    GLint ok_f = 0;
    qglGetShaderiv(fs, GL_COMPILE_STATUS, &ok_f);
    if (!ok_v || !ok_f) {
        char log_buf[1024];
        if (!ok_v) {
            log_buf[0] = '\0';
            qglGetShaderInfoLog(vs, sizeof(log_buf), NULL, log_buf);
            Com_WPrintf("GL_Volumetrics: vol_raymarch.vert failed:\n%s\n", log_buf);
        }
        if (!ok_f) {
            log_buf[0] = '\0';
            qglGetShaderInfoLog(fs, sizeof(log_buf), NULL, log_buf);
            Com_WPrintf("GL_Volumetrics: vol_raymarch.frag failed:\n%s\n", log_buf);
        }
        qglDeleteShader(vs);
        qglDeleteShader(fs);
        return false;
    }
    GLuint prog = qglCreateProgram();
    if (!prog) {
        qglDeleteShader(vs);
        qglDeleteShader(fs);
        return false;
    }
    qglAttachShader(prog, vs);
    qglAttachShader(prog, fs);
    qglLinkProgram(prog);
    qglDeleteShader(vs);
    qglDeleteShader(fs);
    GLint ok = 0;
    qglGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log_buf[1024];
        log_buf[0] = '\0';
        qglGetProgramInfoLog(prog, sizeof(log_buf), NULL, log_buf);
        Com_WPrintf("GL_Volumetrics: vol_raymarch link failed:\n%s\n", log_buf);
        qglDeleteProgram(prog);
        return false;
    }

    GLuint idx = qglGetUniformBlockIndex(prog, "VolumetricsBlock");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(prog, idx, UBO_VOLUMETRICS);
    idx = qglGetUniformBlockIndex(prog, "DynamicLights");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(prog, idx, UBO_DLIGHTS);
    idx = qglGetUniformBlockIndex(prog, "ShadowPages");
    if (idx != GL_INVALID_INDEX) qglUniformBlockBinding(prog, idx, UBO_SHADOWS);

    qglUseProgram(prog);
    GLint loc = qglGetUniformLocation(prog, "u_scene_depth");
    if (loc != -1) qglUniform1i(loc, TMU_REFLECT);
    loc = qglGetUniformLocation(prog, "u_shadowmap");
    if (loc != -1) qglUniform1i(loc, TMU_SHADOW);
    loc = qglGetUniformLocation(prog, "u_light_cookies");
    if (loc != -1) qglUniform1i(loc, TMU_LIGHT_COOKIES);
    GL_RestoreShaderProgram();

    if (qglGenVertexArrays && !gl_vol.dummy_vao) {
        qglGenVertexArrays(1, &gl_vol.dummy_vao);
    }

    gl_vol.prog_raymarch = prog;
    gl_vol.raymarch_available = true;
    return true;
}

static bool GL_Vol_EnsureUbo(void)
{
    if (gl_vol.ubo) {
        return true;
    }
    if (!qglGenBuffers || !qglBindBufferBase) {
        return false;
    }
    qglGenBuffers(1, &gl_vol.ubo);
    if (!gl_vol.ubo) {
        return false;
    }
    qglBindBuffer(GL_UNIFORM_BUFFER, gl_vol.ubo);
    qglBufferData(GL_UNIFORM_BUFFER, sizeof(r_volumetric_ubo_t), NULL, GL_DYNAMIC_DRAW);
    qglBindBuffer(GL_UNIFORM_BUFFER, 0);
    return true;
}

GLuint GL_Volumetrics_Dummy3DTexture(void)
{
    if (!gl_vol.dummy_3d_tex && gl_static.use_shaders && qglTexImage3D) {
        static const float clear_vox[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
        qglGenTextures(1, &gl_vol.dummy_3d_tex);
        if (gl_vol.dummy_3d_tex) {
            GL_ForceTexture(TMU_VOLUMETRIC_3D, gl_vol.dummy_3d_tex);
            qglTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, 1, 1, 1, 0,
                          GL_RGBA, GL_FLOAT, clear_vox);
            qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
        }
    }
    return gl_vol.dummy_3d_tex;
}

GLuint GL_Volumetrics_Dummy2DTexture(void)
{
    if (!gl_vol.dummy_2d_tex && gl_static.use_shaders) {
        static const uint8_t clear_px[4] = { 0, 0, 0, 255 };
        qglGenTextures(1, &gl_vol.dummy_2d_tex);
        if (gl_vol.dummy_2d_tex) {
            GL_ForceTexture(TMU_VOLUMETRIC_2D, gl_vol.dummy_2d_tex);
            qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0,
                          GL_RGBA, GL_UNSIGNED_BYTE, clear_px);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        }
    }
    return gl_vol.dummy_2d_tex;
}

void GL_Volumetrics_Init(void)
{
    memset(&gl_vol, 0, sizeof(gl_vol));
    gl_vol.active_lru_slot = -1;
    gl_vol.initialized = true;
}

void GL_Volumetrics_Shutdown(void)
{
    GL_Vol_DestroyFroxelTextures();
    GL_Vol_DestroyLruTargets();
    if (gl_vol.prog_density) qglDeleteProgram(gl_vol.prog_density);
    if (gl_vol.prog_scatter) qglDeleteProgram(gl_vol.prog_scatter);
    if (gl_vol.prog_integrate) qglDeleteProgram(gl_vol.prog_integrate);
    if (gl_vol.prog_raymarch) qglDeleteProgram(gl_vol.prog_raymarch);
    if (gl_vol.dummy_vao && qglDeleteVertexArrays) {
        qglDeleteVertexArrays(1, &gl_vol.dummy_vao);
    }
    if (gl_vol.ubo && qglDeleteBuffers) {
        qglDeleteBuffers(1, &gl_vol.ubo);
    }
    if (gl_vol.dummy_3d_tex) {
        if (gls.texnums[TMU_VOLUMETRIC_3D] == gl_vol.dummy_3d_tex) {
            gls.texnums[TMU_VOLUMETRIC_3D] = 0;
        }
        qglDeleteTextures(1, &gl_vol.dummy_3d_tex);
    }
    if (gl_vol.dummy_2d_tex) {
        if (gls.texnums[TMU_VOLUMETRIC_2D] == gl_vol.dummy_2d_tex) {
            gls.texnums[TMU_VOLUMETRIC_2D] = 0;
        }
        qglDeleteTextures(1, &gl_vol.dummy_2d_tex);
    }
    memset(&gl_vol, 0, sizeof(gl_vol));
    gl_vol.active_lru_slot = -1;
    R_Volumetrics_UpdateBackendStats(NULL, 0);
}

bool GL_Volumetrics_IsActive(void)
{
    return gl_vol.frame_active && gl_vol.effective_mode != R_VOL_MODE_OFF;
}

r_vol_mode_t GL_Volumetrics_EffectiveMode(void)
{
    return gl_vol.frame_active ? gl_vol.effective_mode : R_VOL_MODE_OFF;
}

void GL_Volumetrics_PrepareFrame(const refdef_t *fd,
                                 const r_map_lighting_info_t *ml_info,
                                 const r_underwater_state_t *uw_state,
                                 uint32_t scene_w, uint32_t scene_h,
                                 float z_near, float z_far)
{
    gl_vol.frame_active = false;
    gl_vol.froxels_ready = false;
    gl_vol.raymarch_ready = false;
    gl_vol.effective_mode = R_VOL_MODE_OFF;

    if (!gl_vol.initialized || !gl_static.use_shaders) {
        return;
    }

    const r_vol_mode_t req = R_Volumetrics_GetRequestedMode();
    if (req == R_VOL_MODE_OFF) {
        /* Release lazily allocated volumetric VRAM cleanly on rollback to 0 */
        if (gl_vol.density_tex) {
            GL_Vol_DestroyFroxelTextures();
        }
        if (gl_vol.lru_pool.allocations > 0) {
            GL_Vol_DestroyLruTargets();
        }
        R_Volumetrics_BuildFrameUniforms(fd, ml_info, uw_state,
                                         scene_w, scene_h, z_near, z_far,
                                         1.0f, GL_Vol_HasComputeSupport(),
                                         &gl_vol.frame_ubo);
        GL_Vol_UpdateVramStats();
        return;
    }

    bool compute_ok = GL_Vol_HasComputeSupport() &&
                      (req != R_VOL_MODE_FROXELS || GL_Vol_EnsureComputePrograms());
    if (!R_Volumetrics_BuildFrameUniforms(fd, ml_info, uw_state,
                                          scene_w, scene_h, z_near, z_far,
                                          1.0f, compute_ok, &gl_vol.frame_ubo)) {
        return;
    }

    gl_vol.effective_mode = (r_vol_mode_t)(int)(gl_vol.frame_ubo.counts_params[3] + 0.5f);
    if (gl_vol.effective_mode == R_VOL_MODE_OFF) {
        return;
    }

    if (!GL_Vol_EnsureUbo()) {
        gl_vol.effective_mode = R_VOL_MODE_OFF;
        return;
    }

    if (gl_vol.effective_mode == R_VOL_MODE_FROXELS) {
        if (gl_vol.lru_pool.allocations > 0) {
            GL_Vol_DestroyLruTargets();
        }
        uint32_t gw = (uint32_t)(gl_vol.frame_ubo.grid_dims[0] + 0.5f);
        uint32_t gh = (uint32_t)(gl_vol.frame_ubo.grid_dims[1] + 0.5f);
        uint32_t gd = (uint32_t)(gl_vol.frame_ubo.grid_dims[2] + 0.5f);
        if (!GL_Vol_EnsureFroxelTargets(gw, gh, gd)) {
            /* Fall back gracefully to Tier 1 raymarch on 3D allocation failure */
            gl_vol.effective_mode = R_VOL_MODE_RAYMARCH;
            gl_vol.frame_ubo.counts_params[3] = (float)R_VOL_MODE_RAYMARCH;
        }
    } else if (gl_vol.density_tex) {
        GL_Vol_DestroyFroxelTextures();
    }

    if (gl_vol.effective_mode == R_VOL_MODE_RAYMARCH && !GL_Vol_EnsureRaymarchProgram()) {
        gl_vol.effective_mode = R_VOL_MODE_OFF;
        return;
    }

    if (gl_vol.effective_mode == R_VOL_MODE_FROXELS && !gl_vol.history_primed) {
        gl_vol.frame_ubo.prev_forward[3] = 0.0f;
        gl_vol.frame_ubo.jitter_params[3] = 0.0f;
    }

    GL_BindBuffer(GL_UNIFORM_BUFFER, gl_vol.ubo);
    qglBufferData(GL_UNIFORM_BUFFER, sizeof(gl_vol.frame_ubo), NULL, GL_STREAM_DRAW);
    qglBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(gl_vol.frame_ubo), &gl_vol.frame_ubo);
    GL_BindBuffer(GL_UNIFORM_BUFFER, 0);
    GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_VOLUMETRICS, gl_vol.ubo);

    gl_vol.frame_active = true;
    GL_Vol_UpdateVramStats();
}

static void GL_Vol_UploadFallbackDlights(void)
{
    if (!gl_static.dlight_buffer) {
        return;
    }
    memset(&gls.u_dlights, 0, sizeof(gls.u_dlights));
    if (!(glr.fd.rdflags & RDF_NOWORLDMODEL) && glr.fd.dlights && glr.fd.num_dlights > 0) {
        const int ubo_cnt = min(glr.fd.num_dlights, MAX_DLIGHTS);
        gls.u_dlights.num_dlights = ubo_cnt;
        r_light_cookies_params_t rcp;
        R_LightCookies_GetParams(&rcp);
        for (int i = 0; i < ubo_cnt; ++i) {
            const dlight_t *dl = &glr.fd.dlights[i];
            glDlight_t *dst = &gls.u_dlights.lights[i];
            VectorCopy(dl->origin, dst->position);
            dst->radius = dl->radius;
            VectorCopy(dl->color, dst->color);
            dst->color[3] = dl->intensity;
            if (dl->light_type == DLIGHT_SPOT) {
                VectorCopy(dl->cone, dst->cone);
                float cone_cos = dl->conecos;
                if (fabsf(cone_cos) < 1e-4f) {
                    cone_cos = 1e-4f;
                }
                dst->cone[3] = cone_cos;
            } else {
                dst->cone[3] = 0.0f;
            }
            GL_Shadow_FillDlight(i, dst);
            {
                int cidx = R_LightCookies_AssignDefaultCookie(dl, rcp.cookies_enabled, rcp.ies_enabled);
                dst->shadow_pages1[3] =
                    R_LightCookies_PackPages1W(false, cidx, dl->cookie_rotation);
            }
        }
    }
    GL_RingUploadUniform(UBO_DLIGHTS, gl_static.dlight_buffer,
                         &gls.u_dlights, sizeof(gls.u_dlights),
                         sizeof(gls.u_dlights));
    gls.dlight_bits = ~gls.dlight_bits;
}

void GL_Volumetrics_DispatchCompute(void)
{
    if (!gl_vol.frame_active || gl_vol.effective_mode != R_VOL_MODE_FROXELS ||
        !gl_vol.compute_available || !gl_vol.density_tex) {
        return;
    }

    if (!glr.clustered_lights_active) {
        GL_Vol_UploadFallbackDlights();
    }

    glGpuProfileGuard_t gpu_guard = GL_ProfileGpuBegin(GL_GPU_PROFILE_VOLUMETRICS);
    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-12 Volumetrics Compute");

    const GLuint gw = gl_vol.grid_w;
    const GLuint gh = gl_vol.grid_h;
    const GLuint gd = gl_vol.grid_d;
    const GLuint gx = (gw + 7u) / 8u;
    const GLuint gy = (gh + 7u) / 8u;
    const GLuint gz = (gd + 3u) / 4u;

    GL_Shadow_BindPageSsbo();
    GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_VOLUMETRICS, gl_vol.ubo);

    /* Pass 1: Density & media injection */
    qglUseProgram(gl_vol.prog_density);
    qglBindImageTexture(0, gl_vol.density_tex, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    qglDispatchCompute(gx, gy, gz);
    qglMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    /* Pass 2: Shadowed scattering + temporal jittered reprojection */
    const int cur_slot = gl_vol.scatter_ping & 1;
    const int prev_slot = cur_slot ^ 1;
    GLuint shadow_tex = GL_Shadow_DepthTexture();
    GL_BindTexture(TMU_SHADOW, shadow_tex);
    GL_BindSampler(TMU_SHADOW, GL_Shadow_RawSampler());
    GL_LightCookies_Bind();
    GL_BindTexture(TMU_VOLUMETRIC_3D,
                   gl_vol.history_primed ? gl_vol.scatter_tex[prev_slot]
                                         : GL_Volumetrics_Dummy3DTexture());
    GL_BindSampler(TMU_VOLUMETRIC_3D, 0);

    qglUseProgram(gl_vol.prog_scatter);
    qglBindImageTexture(0, gl_vol.density_tex, 0, GL_TRUE, 0, GL_READ_ONLY, GL_RGBA16F);
    qglBindImageTexture(1, gl_vol.scatter_tex[cur_slot], 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    qglDispatchCompute(gx, gy, gz);
    qglMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    /* Pass 3: Front-to-back Beer-Lambert integration */
    qglUseProgram(gl_vol.prog_integrate);
    qglBindImageTexture(0, gl_vol.scatter_tex[cur_slot], 0, GL_TRUE, 0, GL_READ_ONLY, GL_RGBA16F);
    qglBindImageTexture(1, gl_vol.integrated_tex, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    qglDispatchCompute(gx, gy, 1u);
    qglMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);

    /* Unbind image units cleanly and restore active graphics program */
    qglBindImageTexture(0, 0, 0, GL_TRUE, 0, GL_READ_ONLY, GL_RGBA16F);
    qglBindImageTexture(1, 0, 0, GL_TRUE, 0, GL_WRITE_ONLY, GL_RGBA16F);
    GL_RestoreShaderProgram();

    gl_vol.scatter_ping ^= 1;
    gl_vol.history_primed = true;
    gl_vol.froxels_ready = true;

    GL_DebugGroupEnd(&dbg);
    GL_ProfileGpuEnd(&gpu_guard);
}

void GL_Volumetrics_RenderRaymarch(uint32_t scene_w, uint32_t scene_h)
{
    if (!gl_vol.frame_active || gl_vol.effective_mode != R_VOL_MODE_RAYMARCH ||
        !gl_vol.raymarch_available || !gl_static.postfx_dof) {
        return;
    }

    const uint32_t half_w = max(scene_w / 2u, 1u);
    const uint32_t half_h = max(scene_h / 2u, 1u);
    bool newly_alloc = false;
    int slot = R_Vol_LruPool_Acquire(&gl_vol.lru_pool, half_w, half_h, &newly_alloc);
    if (slot < 0) {
        return;
    }

    gl_vol_lru_target_t *t = &gl_vol.lru_targets[slot];
    if (newly_alloc || !t->fbo || !t->tex || t->width != half_w || t->height != half_h) {
        if (!t->tex) {
            qglGenTextures(1, &t->tex);
        }
        if (!t->fbo) {
            qglGenFramebuffers(1, &t->fbo);
        }
        if (!t->tex || !t->fbo) {
            return;
        }
        GL_ForceTexture(TMU_VOLUMETRIC_2D, t->tex);
        qglTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA16F,
                      (GLsizei)half_w, (GLsizei)half_h, 0,
                      GL_RGBA, GL_HALF_FLOAT, NULL);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        qglTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

        qglBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
        qglFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                GL_TEXTURE_2D, t->tex, 0);
        if (qglCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            qglBindFramebuffer(GL_FRAMEBUFFER, 0);
            return;
        }
        t->width = half_w;
        t->height = half_h;
        GL_Vol_UpdateVramStats();
    }

    glGpuProfileGuard_t gpu_guard = GL_ProfileGpuBegin(GL_GPU_PROFILE_VOLUMETRICS);
    glDebugGroup_t dbg = GL_DebugGroupBegin("REND-12 Volumetrics Raymarch");

    /* Ensure UBO_DLIGHTS holds full light records even when clustered mode only uploaded header */
    GL_Vol_UploadFallbackDlights();

    const bool scissor_was_enabled = draw.scissor;
    const GLuint restore_fbo = glr.framebuffer_bound ? FBO_SCENE : 0;

    GL_StateBits(GLS_DEPTHTEST_DISABLE | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE);
    qglBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    qglViewport(0, 0, (GLsizei)half_w, (GLsizei)half_h);
    if (scissor_was_enabled) {
        qglDisable(GL_SCISSOR_TEST);
    }

    GL_Shadow_BindPageSsbo();
    GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_VOLUMETRICS, gl_vol.ubo);
    GL_BindTexture(TMU_REFLECT, TEXNUM_PP_DEPTH);
    GL_BindSampler(TMU_REFLECT, 0);
    GL_BindTexture(TMU_SHADOW, GL_Shadow_DepthTexture());
    GL_BindSampler(TMU_SHADOW, GL_Shadow_RawSampler());
    GL_LightCookies_Bind();

    qglUseProgram(gl_vol.prog_raymarch);
    if (gl_vol.dummy_vao && qglBindVertexArray) {
        qglBindVertexArray(gl_vol.dummy_vao);
    }
    qglDrawArrays(GL_TRIANGLES, 0, 3);
    if (qglBindVertexArray) {
        qglBindVertexArray(gls.currentva ? gl_static.array_object : 0);
    }
    qglBindFramebuffer(GL_FRAMEBUFFER, restore_fbo);
    if (glr.framebuffer_bound) {
        qglViewport(0, 0, glr.render_width, glr.render_height);
    }
    if (scissor_was_enabled) {
        qglEnable(GL_SCISSOR_TEST);
    }
    GL_RestoreShaderProgram();
    gl_vol.active_lru_slot = slot;
    gl_vol.raymarch_ready = true;
    GL_Vol_UpdateVramStats();

    GL_DebugGroupEnd(&dbg);
    GL_ProfileGpuEnd(&gpu_guard);
}

void GL_Volumetrics_BindForScene(void)
{
    if (!gl_static.use_shaders) {
        return;
    }
    if (gl_vol.froxels_ready && gl_vol.integrated_tex) {
        GL_BindTexture(TMU_VOLUMETRIC_3D, gl_vol.integrated_tex);
        GL_BindSampler(TMU_VOLUMETRIC_3D, 0);
    } else if (qglTexImage3D) {
        GL_BindTexture(TMU_VOLUMETRIC_3D, GL_Volumetrics_Dummy3DTexture());
        GL_BindSampler(TMU_VOLUMETRIC_3D, 0);
    }
}

void GL_Volumetrics_BindForPostFx(void)
{
    if (!gl_static.use_shaders) {
        return;
    }
    GL_Volumetrics_BindForScene();
    if (gl_vol.raymarch_ready && gl_vol.active_lru_slot >= 0 &&
        gl_vol.active_lru_slot < R_VOL_LRU_POOL_CAPACITY &&
        gl_vol.lru_targets[gl_vol.active_lru_slot].tex) {
        GL_BindTexture(TMU_VOLUMETRIC_2D,
                       gl_vol.lru_targets[gl_vol.active_lru_slot].tex);
        GL_BindSampler(TMU_VOLUMETRIC_2D, 0);
    } else {
        GL_BindTexture(TMU_VOLUMETRIC_2D, GL_Volumetrics_Dummy2DTexture());
        GL_BindSampler(TMU_VOLUMETRIC_2D, 0);
    }
}

void GL_Volumetrics_FillUniforms(vec4_t out_vol, vec4_t out_vol2)
{
    if (!gl_vol.frame_active ||
        (gl_vol.effective_mode == R_VOL_MODE_FROXELS && !gl_vol.froxels_ready) ||
        (gl_vol.effective_mode == R_VOL_MODE_RAYMARCH && !gl_vol.raymarch_ready)) {
        Vector4Clear(out_vol);
        Vector4Clear(out_vol2);
        return;
    }
    out_vol[0] = (float)gl_vol.effective_mode;
    out_vol[1] = gl_vol.frame_ubo.limits_debug[3];
    out_vol[2] = gl_vol.frame_ubo.depth_params[0];
    out_vol[3] = gl_vol.frame_ubo.depth_params[1];

    out_vol2[0] = gl_vol.frame_ubo.depth_params[2];
    out_vol2[1] = gl_vol.frame_ubo.depth_params[3];
    const bool replace_active = gl_vol.frame_ubo.map_fog_params[0] > 0.5f;
    out_vol2[2] = replace_active ? gl_vol.frame_ubo.map_fog_params[1] : gl_vol.frame_ubo.limits_debug[2];
    /* Negative w signals volumetric map-fog replacement mode (sky handled by GLS_FOG_SKY) */
    out_vol2[3] = replace_active ? -0.35f : 0.35f;
}

void GL_Volumetrics_Report_f(void)
{
    R_Volumetrics_PrintReport("opengl");
}
