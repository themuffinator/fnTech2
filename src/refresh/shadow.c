/*
Copyright (C) 2026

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

#include "gl.h"
#include "common/game_profile.h"
#include "format/heretic2.h"
#include "renderer/asset_residency.h"
#include "renderer/blue_noise.h"
#include "renderer/map_lights.h"

#include <float.h>
#include <math.h>

#ifndef GL_DEPTH_CLAMP
#define GL_DEPTH_CLAMP 0x864F
#endif

#define GL_SHADOW_DEFAULT_STRENGTH 1.0f
#define GL_SHADOW_DEFAULT_RECEIVER_BIAS 0.0008f
#define GL_SHADOW_DEFAULT_MIN_BIAS 0.00005f
#define GL_SHADOW_POINT_WORLD_BIAS 0.45f
#define GL_SHADOW_CONE_WORLD_BIAS 0.30f
#define GL_SHADOW_CONE_NORMAL_OFFSET 0.05f
#define GL_SHADOW_CONE_DEPTH_BIAS 0.25f
#define GL_SHADOW_MAX_MOMENT_MIPS 3
#define GL_SHADOW_SHRINK_DELAY_FRAMES 120
#define GL_SHADOW_INDEX_DRAW_CHUNK 131072
#define GL_SHADOW_FACE_SKIP BIT(0)
#define GL_SHADOW_FACE_ALPHA BIT(1)
#define GL_SHADOW_FACE_PLANEBACK BIT(2)
#define GL_SHADOW_FACE_SKY BIT(3)

typedef struct {
  int pages[SHADOW_FRONTEND_POINT_FACES];
  int page_count;
  shadow_view_type_t view_type;
} glShadowLightPages_t;

typedef struct {
  GLuint texnum;
  const mface_t *face;
} glShadowAlphaFace_t;

typedef struct {
  uint32_t generation;
  uint32_t layer;
  int dyn_layer;
  int view_res;
  uint64_t last_used_frame;
  bool valid;
} glShadowPageMapping_t;

#if USE_MD5
typedef struct {
  uint32_t stamp;
  uint32_t joint_offset;
  int num_joints;
  const md5_model_t *skel_model;
} glShadowMd5Cache_t;
#endif

typedef struct {
  GLuint fbo;
  GLuint mip_src_fbo;
  GLuint mip_dst_fbo;
  GLuint depth_array;
  GLuint dummy_depth_array;
  GLuint dummy_moment_array;
  GLuint moment_array;
  GLuint raw_sampler;
  GLuint compare_sampler;
  GLuint static_fbo;
  GLuint static_depth_array;
  GLuint static_moment_array;
  bool static_layer_valid[GL_SHADOW_MAX_PAGES];
  bool dual_static_valid[GL_SHADOW_MAX_PAGES];
  int layer_res[GL_SHADOW_MAX_PAGES];
  uint64_t dirty_moment_layers_mask[2];
  glShadowPageMapping_t page_mappings[GL_SHADOW_MAX_PAGES];
  glShadowPage_t pages_all[GL_SHADOW_MAX_PAGES];
  GLuint program;
  GLuint moment_program;
  GLuint alpha_program;
  GLuint alpha_moment_program;
  GLuint md2_program;
  GLuint md2_moment_program;
#if USE_MD5
  GLuint md5_program;
  GLuint md5_moment_program;
  GLint md5_moment_filter_loc;
  GLint md5_moment_params_loc;
#endif
  GLint moment_filter_loc;
  GLint moment_params_loc;
  GLint alpha_diffuse_loc;
  GLint alpha_moment_diffuse_loc;
  GLint alpha_cutout_loc;
  GLint alpha_moment_cutout_loc;
  GLint alpha_moment_filter_loc;
  GLint alpha_moment_params_loc;
  GLint md2_moment_filter_loc;
  GLint md2_moment_params_loc;
  int resolution;
  int mip_levels;
  int page_capacity;
  uint32_t pending_required_pages;
  int max_active_page;
  int frame_max_resolution;
  uint32_t frame_max_page_needed;
  uint32_t frame_active_views;
  uint64_t frame_counted_mask[2];
  uint64_t frame_counter;
  int shrink_idle_frames;
  bool pending_shrink;
  bool moment_rg16f;
  bool moment_fp32;
  bool moment_is_evsm;
  GLint moment_internal_fmt;
  GLenum moment_upload_fmt;
  GLenum moment_upload_type;
  const char *moment_format_name;
  bool resources_ok;
  bool frame_active;
  bool sun_active;
  bool far_cascade_active;
  uint32_t sun_cascade_mask;
  bool reallocated_this_frame;
  bool moment_rendered;
  bool pass_entered;
  bool pass_moment;
  int pass_viewport_res;
  bool pass_polygon_offset_set;
  float pass_slope_bias;
  float pass_const_bias;
  GLuint active_program;
  bool matrix_is_identity;
  const shadow_view_desc_t *current_view;
  mat4_t current_view_matrix;
  shadow_storage_family_t storage_family;
  int world_faces_considered;
  int world_faces_submitted;
  vec3_t *caster_verts;
  int caster_verts_capacity;
  glIndex_t *opaque_indices;
  size_t opaque_indices_count;
  size_t opaque_indices_capacity;
  glIndex_t *alpha_indices;
  size_t alpha_indices_capacity;
  glShadowAlphaFace_t *alpha_faces;
  size_t alpha_faces_count;
  size_t alpha_faces_capacity;
#if USE_MD5
  glJoint_t *md5_joints;
  size_t md5_joints_count;
  size_t md5_joints_capacity;
  glShadowMd5Cache_t *md5_cache;
  size_t md5_cache_capacity;
  uint32_t md5_cache_stamp;
#endif
  shadow_frontend_policy_t policy;
  glShadowLightPages_t lights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
  vec4_t active_light_spheres[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
  int active_light_sphere_count;
} glShadowState_t;

static glShadowState_t gl_shadow;
static cvar_t *gl_shadowmaps_skip_planar;
static cvar_t *gl_shadow_cull;
static cvar_t *gl_shadow_gpu_casters;

typedef struct {
  vec3_t mins;
  vec3_t maxs;
  uint8_t flags;
} glShadowFaceBounds_t;

// World face bounds are immutable per map; caching them avoids walking every
// face's surfedges again for every shadow view every frame.
typedef struct {
  const bsp_t *bsp;
  uint32_t checksum;
  int numfaces;
  glShadowFaceBounds_t *bounds;
  uint32_t *face_marks;
  uint32_t face_mark_stamp;
} glShadowWorldCache_t;

static glShadowWorldCache_t gl_shadow_world_cache;

static void GL_Shadow_FreeWorldCache(void) {
  Z_Free(gl_shadow_world_cache.bounds);
  Z_Free(gl_shadow_world_cache.face_marks);
  memset(&gl_shadow_world_cache, 0, sizeof(gl_shadow_world_cache));
}

static vec3_t *GL_Shadow_EnsureCasterVerts(int count) {
  if (count <= 0) {
    return NULL;
  }
  if (count <= gl_shadow.caster_verts_capacity && gl_shadow.caster_verts) {
    return gl_shadow.caster_verts;
  }
  int new_cap = max(gl_shadow.caster_verts_capacity, 256);
  while (new_cap < count) {
    if (new_cap > INT_MAX / 2) {
      new_cap = count;
      break;
    }
    new_cap <<= 1;
  }
  vec3_t *grown = Z_ReallocArray(gl_shadow.caster_verts, (size_t)new_cap,
                                 sizeof(*grown), TAG_RENDERER);
  if (!grown) {
    return NULL;
  }
  gl_shadow.caster_verts = grown;
  gl_shadow.caster_verts_capacity = new_cap;
  return gl_shadow.caster_verts;
}

static bool GL_Shadow_EnsureIndexBuffer(glIndex_t **buf, size_t *cap,
                                        size_t needed) {
  if (needed <= *cap && *buf) {
    return true;
  }
  size_t new_cap = *cap ? *cap : 4096u;
  while (new_cap < needed) {
    if (new_cap > SIZE_MAX / 2u) {
      new_cap = needed;
      break;
    }
    new_cap <<= 1;
  }
  glIndex_t *grown = Z_ReallocArray(*buf, new_cap, sizeof(*grown), TAG_RENDERER);
  if (!grown) {
    return false;
  }
  *buf = grown;
  *cap = new_cap;
  return true;
}

static bool GL_Shadow_EnsureAlphaFaces(size_t needed) {
  if (needed <= gl_shadow.alpha_faces_capacity && gl_shadow.alpha_faces) {
    return true;
  }
  size_t new_cap = gl_shadow.alpha_faces_capacity
      ? gl_shadow.alpha_faces_capacity
      : 128u;
  while (new_cap < needed) {
    if (new_cap > SIZE_MAX / 2u) {
      new_cap = needed;
      break;
    }
    new_cap <<= 1;
  }
  glShadowAlphaFace_t *grown = Z_ReallocArray(
      gl_shadow.alpha_faces, new_cap, sizeof(*grown), TAG_RENDERER);
  if (!grown) {
    return false;
  }
  gl_shadow.alpha_faces = grown;
  gl_shadow.alpha_faces_capacity = new_cap;
  return true;
}

static int GL_Shadow_ClampResolution(int requested);

static int GL_Shadow_ViewResolution(const shadow_view_desc_t *view) {
  if (!gl_shadow.resources_ok || gl_shadow.resolution <= 0) {
    return 64;
  }
  if (!view || !qglBlitFramebuffer) {
    return gl_shadow.resolution;
  }
  return min(GL_Shadow_ClampResolution(view->resolution), gl_shadow.resolution);
}

static float GL_Shadow_ViewReceiverBias(const shadow_view_desc_t *view) {
  float bias_scale = max(gl_shadow.policy.bias_scale, 0.0f);
  if (bias_scale <= 0.0f) {
    return 0.0f;
  }

  if (view && view->view_type != SHADOW_VIEW_SUN_CASCADE) {
    // Perspective shadow maps (point faces and spotlights) convert this
    // world-space depth bias into non-linear depth via dz/dd ~= near_z / w^2
    // inside the receiver shader, eliminating both close-range acne and
    // far-range Peter Panning.
    float world_base = (view->view_type == SHADOW_VIEW_CONE)
        ? GL_SHADOW_CONE_WORLD_BIAS
        : GL_SHADOW_POINT_WORLD_BIAS;
    return bias_scale * world_base;
  }

  if (view && view->view_type == SHADOW_VIEW_SUN_CASCADE) {
    // Convert world-space sun receiver bias (~0.55 texel, capped tightly) into
    // orthographic [0, 1] depth so thin walls & ledges never bleed sunlight.
    int view_res = GL_Shadow_ViewResolution(view);
    float texel_world = (view->ortho_size > 0.0f && view_res > 0)
        ? (view->ortho_size / (float)view_res) : 1.5f;
    float depth_range = max(view->far_z - view->near_z, 256.0f);
    float world_bias = Q_clipf(texel_world * 0.55f, 0.35f, 2.0f) * bias_scale;
    return Q_clipf(world_bias / depth_range, 0.00008f, 0.0012f);
  }

  return max(GL_SHADOW_DEFAULT_MIN_BIAS,
             bias_scale * GL_SHADOW_DEFAULT_RECEIVER_BIAS);
}

static float GL_Shadow_ViewNormalOffset(const shadow_view_desc_t *view) {
  float normal_offset = max(gl_shadow.policy.normal_offset, 0.0f);
  if (!view) {
    return normal_offset;
  }
  if (view->view_type == SHADOW_VIEW_CONE) {
    normal_offset = min(normal_offset, GL_SHADOW_CONE_NORMAL_OFFSET);
  } else if (view->view_type == SHADOW_VIEW_SUN_CASCADE &&
             view->ortho_size > 0.0f && gl_shadow.resolution > 0) {
    // Scale sun cascade normal offset proportionally to world-space texel size
    // with a tight cap so thin Quake brush ledges never leak light.
    int view_res = GL_Shadow_ViewResolution(view);
    float texel_world = view->ortho_size / (float)max(view_res, 1);
    normal_offset = Q_clipf(
        normal_offset * Q_clipf(texel_world * 0.70f, 0.65f, 2.0f),
        0.25f, 2.2f);
  }
  return normal_offset;
}

static float GL_Shadow_ViewSlopeBias(const shadow_view_desc_t *view) {
  float slope_bias = max(gl_shadow.policy.slope_bias, 0.0f);
  if (view && view->view_type == SHADOW_VIEW_CONE) {
    slope_bias = min(slope_bias, GL_SHADOW_CONE_DEPTH_BIAS);
  }
  return slope_bias;
}

static float GL_Shadow_ViewConstantBias(const shadow_view_desc_t *view) {
  float constant_bias = max(gl_shadow.policy.bias_scale, 0.0f);
  if (view && view->view_type == SHADOW_VIEW_CONE) {
    constant_bias = min(constant_bias, GL_SHADOW_CONE_DEPTH_BIAS);
  }
  return constant_bias;
}

static void GL_Shadow_InvalidateTextureBindings(void) {
  gls.texnums[TMU_SHADOW] = 0;
  gls.texnums[TMU_SHADOW_CMP] = 0;
  gls.texnums[TMU_SHADOW_MOMENT] = 0;
}

static void GL_Shadow_InvalidateState(void) {
  for (int i = 0; i < VERT_ATTR_COUNT; i++) {
    qglDisableVertexAttribArray((GLuint)i);
  }
  gls.state_bits = ~(glStateBits_t)0;
  gls.array_bits = GLA_NONE;
  gls.currentva = VA_NONE;
  gls.currentmodelmatrix = NULL;
  gls.currentviewmatrix = NULL;
  memset(gls.texnums, 0, sizeof(gls.texnums));
  gl_shadow.active_program = 0;
  gl_shadow.matrix_is_identity = false;
}

static bool GL_Shadow_ViewAllowBackfaceCull(const shadow_view_desc_t *view) {
  const int cull_mode = gl_shadow_cull ? gl_shadow_cull->integer : 1;
  if (cull_mode == 0) {
    return false;
  }
  // Quake II BSP maps strip void-facing exterior brush faces, so indoor
  // ceilings under the sky only have inward-facing polygons. Keep sun
  // cascades two-sided by default (r_shadow_cull 1) while culling point and
  // spot lights; r_shadow_cull 2 opts into sun culling as well.
  if (view && view->view_type == SHADOW_VIEW_SUN_CASCADE && cull_mode < 2) {
    return false;
  }
  return true;
}

static void GL_Shadow_SetCullState(bool allow_cull,
                                   const shadow_view_desc_t *view,
                                   bool reflected) {
  bool enable_cull = allow_cull && GL_Shadow_ViewAllowBackfaceCull(view);
  if (enable_cull) {
    qglEnable(GL_CULL_FACE);
    qglFrontFace(reflected ? GL_CCW : GL_CW);
    qglCullFace(GL_BACK);
  } else {
    qglDisable(GL_CULL_FACE);
  }
}

static void GL_Shadow_Ortho(GLfloat xmin, GLfloat xmax, GLfloat ymin,
                            GLfloat ymax, GLfloat znear, GLfloat zfar,
                            mat4_t matrix) {
  GLfloat width = xmax - xmin;
  GLfloat height = ymax - ymin;
  GLfloat depth = zfar - znear;

  matrix[0] = 2 / width;
  matrix[4] = 0;
  matrix[8] = 0;
  matrix[12] = -(xmax + xmin) / width;

  matrix[1] = 0;
  matrix[5] = 2 / height;
  matrix[9] = 0;
  matrix[13] = -(ymax + ymin) / height;

  matrix[2] = 0;
  matrix[6] = 0;
  matrix[10] = -2 / depth;
  matrix[14] = -(zfar + znear) / depth;

  matrix[3] = 0;
  matrix[7] = 0;
  matrix[11] = 0;
  matrix[15] = 1;
}

static void GL_Shadow_MultiplyMatrix(const mat4_t a, const mat4_t b,
                                     mat4_t out) {
  mat4_t tmp;
  for (int col = 0; col < 4; col++) {
    for (int row = 0; row < 4; row++) {
      tmp[col * 4 + row] =
          b[col * 4 + 0] * a[0 * 4 + row] +
          b[col * 4 + 1] * a[1 * 4 + row] +
          b[col * 4 + 2] * a[2 * 4 + row] +
          b[col * 4 + 3] * a[3 * 4 + row];
    }
  }
  memcpy(out, tmp, sizeof(tmp));
}

static bool GL_Shadow_BindUniformBlock(GLuint program, const char *name,
                                       GLuint binding) {
  GLuint index = qglGetUniformBlockIndex(program, name);
  if (index == (GLuint)-1) {
    Com_EPrintf("OpenGL shadow shader missing uniform block %s\n", name);
    return false;
  }
  qglUniformBlockBinding(program, index, binding);
  return true;
}

static GLuint GL_Shadow_CompileShader(GLenum type, const char *source) {
  GLuint shader = qglCreateShader(type);
  const GLchar *sources[] = {source};
  qglShaderSource(shader, 1, sources, NULL);
  qglCompileShader(shader);

  GLint status = 0;
  qglGetShaderiv(shader, GL_COMPILE_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];
    buffer[0] = 0;
    qglGetShaderInfoLog(shader, sizeof(buffer), NULL, buffer);
    if (buffer[0]) {
      Com_Printf("%s", buffer);
    }
    qglDeleteShader(shader);
    return 0;
  }
  return shader;
}

static const char *GL_Shadow_Header(bool fragment) {
  if (gl_config.ver_es) {
    if (fragment) {
      return "#version 300 es\n"
             "#ifdef GL_FRAGMENT_PRECISION_HIGH\n"
             "precision highp float;\n"
             "#else\n"
             "precision mediump float;\n"
             "#endif\n";
    }
    return "#version 300 es\nprecision highp float;\n";
  }
  if (gl_config.ver_sl >= QGL_VER(1, 40)) {
    return "#version 140\n";
  }
  return "#version 130\n#extension GL_ARB_uniform_buffer_object : require\n";
}

static const char *GL_Shadow_MeshHeader(bool ssbo) {
  if (ssbo) {
    if (gl_config.ver_es) {
      return "#version 310 es\nprecision highp float;\nprecision highp int;\n";
    }
    return "#version 430\n";
  }
  if (gl_config.ver_es) {
    return "#version 300 es\nprecision highp float;\nprecision highp int;\n";
  }
  if (gl_config.ver_sl >= QGL_VER(1, 40)) {
    return "#version 140\n";
  }
  return "#version 130\n#extension GL_ARB_uniform_buffer_object : require\n";
}

static float GL_Shadow_EvsmExponent(void) {
  return gl_shadow.moment_fp32 ? GL_SHADOW_EVSM_EXPONENT_FP32
                               : GL_SHADOW_EVSM_EXPONENT_FP16;
}

static void GL_Shadow_ViewLinearDepthParams(const shadow_view_desc_t *view,
                                            float *out_near,
                                            float *out_inv_range) {
  if (!view || view->view_type == SHADOW_VIEW_SUN_CASCADE) {
    if (out_near) {
      *out_near = 0.0f;
    }
    if (out_inv_range) {
      *out_inv_range = 0.0f;
    }
    return;
  }
  float near_z = max(view->near_z, 1.0f);
  float far_z = max(view->far_z, near_z + 1.0f);
  if (out_near) {
    *out_near = near_z;
  }
  if (out_inv_range) {
    *out_inv_range = 1.0f / (far_z - near_z);
  }
}

static void GL_Shadow_BuildMomentFragmentSource(char *out, size_t out_size,
                                                const char *header) {
  Q_snprintf(
      out, out_size,
      "%s"
      "uniform int u_shadow_filter;\n"
      "uniform vec4 u_shadow_moment_params;\n"
      "out vec4 o_moment;\n"
      "void main() {\n"
      "  float d = (u_shadow_moment_params.z > 0.0)\n"
      "      ? clamp((1.0 / max(gl_FragCoord.w, 1e-6) - u_shadow_moment_params.y) *\n"
      "              u_shadow_moment_params.z, 0.0, 1.0)\n"
      "      : clamp(gl_FragCoord.z, 0.0, 1.0);\n"
      "  float dx = dFdx(d);\n"
      "  float dy = dFdy(d);\n"
      "  float dslope2 = dx * dx + dy * dy;\n"
      "  if (u_shadow_filter == %d) {\n"
      "    float e = u_shadow_moment_params.x;\n"
      "    float x = 2.0 * d - 1.0;\n"
      "    float pos = exp(clamp(e * x, -e, e));\n"
      "    float neg = -exp(clamp(-e * x, -e, e));\n"
      "    float var_factor = min(e * e * dslope2, 0.25);\n"
      "    o_moment = vec4(pos, pos * pos * (1.0 + var_factor),\n"
      "                    neg, neg * neg * (1.0 + var_factor));\n"
      "  } else {\n"
      "    float var_d = min(0.25 * dslope2, 0.01);\n"
      "    o_moment = vec4(d, d * d + var_d, 0.0, 1.0);\n"
      "  }\n"
      "}\n",
      header, SHADOW_FILTER_EVSM);
}

static bool GL_Shadow_CreateProgram(void) {
  if (gl_shadow.program) {
    return true;
  }

  char vertex_source[2048];
  Q_snprintf(vertex_source, sizeof(vertex_source),
             "%s"
             "layout(std140) uniform Uniforms {\n"
             "mat4 m_model; mat4 m_view_proj; mat4 m_mvp;\n"
             "};\n"
             "in vec3 a_pos;\n"
             "void main() {\n"
             "  gl_Position = m_mvp * vec4(a_pos, 1.0);\n"
             "}\n",
             GL_Shadow_Header(false));

  char fragment_source[512];
  Q_snprintf(fragment_source, sizeof(fragment_source),
             "%s"
             "void main() { }\n",
             GL_Shadow_Header(true));

  GLuint vertex_shader = GL_Shadow_CompileShader(GL_VERTEX_SHADER, vertex_source);
  if (!vertex_shader) {
    return false;
  }
  GLuint fragment_shader = GL_Shadow_CompileShader(GL_FRAGMENT_SHADER,
                                                   fragment_source);
  if (!fragment_shader) {
    qglDeleteShader(vertex_shader);
    return false;
  }

  GLuint program = qglCreateProgram();
  qglAttachShader(program, vertex_shader);
  qglAttachShader(program, fragment_shader);
  qglBindAttribLocation(program, VERT_ATTR_POS, "a_pos");
  qglLinkProgram(program);
  qglDeleteShader(vertex_shader);
  qglDeleteShader(fragment_shader);

  GLint status = 0;
  qglGetProgramiv(program, GL_LINK_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];
    buffer[0] = 0;
    qglGetProgramInfoLog(program, sizeof(buffer), NULL, buffer);
    if (buffer[0]) {
      Com_Printf("%s", buffer);
    }
    qglDeleteProgram(program);
    return false;
  }

  if (!GL_Shadow_BindUniformBlock(program, "Uniforms", UBO_UNIFORMS)) {
    qglDeleteProgram(program);
    return false;
  }

  gl_shadow.program = program;
  return true;
}

static bool GL_Shadow_CreateMomentProgram(void) {
  if (gl_shadow.moment_program) {
    return true;
  }

  char vertex_source[2048];
  Q_snprintf(vertex_source, sizeof(vertex_source),
             "%s"
             "layout(std140) uniform Uniforms {\n"
             "mat4 m_model; mat4 m_view_proj; mat4 m_mvp;\n"
             "};\n"
             "in vec3 a_pos;\n"
             "void main() {\n"
             "  gl_Position = m_mvp * vec4(a_pos, 1.0);\n"
             "}\n",
             GL_Shadow_Header(false));

  char fragment_source[1024];
  GL_Shadow_BuildMomentFragmentSource(fragment_source, sizeof(fragment_source),
                                      GL_Shadow_Header(true));

  GLuint vertex_shader = GL_Shadow_CompileShader(GL_VERTEX_SHADER, vertex_source);
  if (!vertex_shader) {
    return false;
  }
  GLuint fragment_shader = GL_Shadow_CompileShader(GL_FRAGMENT_SHADER,
                                                   fragment_source);
  if (!fragment_shader) {
    qglDeleteShader(vertex_shader);
    return false;
  }

  GLuint program = qglCreateProgram();
  qglAttachShader(program, vertex_shader);
  qglAttachShader(program, fragment_shader);
  qglBindAttribLocation(program, VERT_ATTR_POS, "a_pos");
  if (!gl_config.ver_es) {
    qglBindFragDataLocation(program, 0, "o_moment");
  }
  qglLinkProgram(program);
  qglDeleteShader(vertex_shader);
  qglDeleteShader(fragment_shader);

  GLint status = 0;
  qglGetProgramiv(program, GL_LINK_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];
    buffer[0] = 0;
    qglGetProgramInfoLog(program, sizeof(buffer), NULL, buffer);
    if (buffer[0]) {
      Com_Printf("%s", buffer);
    }
    qglDeleteProgram(program);
    return false;
  }

  if (!GL_Shadow_BindUniformBlock(program, "Uniforms", UBO_UNIFORMS)) {
    qglDeleteProgram(program);
    return false;
  }

  gl_shadow.moment_program = program;
  gl_shadow.moment_filter_loc = qglGetUniformLocation(program, "u_shadow_filter");
  gl_shadow.moment_params_loc =
      qglGetUniformLocation(program, "u_shadow_moment_params");
  return true;
}

static bool GL_Shadow_CreateAlphaProgram(bool moment) {
  GLuint *output = moment ? &gl_shadow.alpha_moment_program
                          : &gl_shadow.alpha_program;
  if (*output) {
    return true;
  }

  char vertex_source[2048];
  Q_snprintf(vertex_source, sizeof(vertex_source),
             "%s"
             "layout(std140) uniform Uniforms {\n"
             "mat4 m_model; mat4 m_view_proj; mat4 m_mvp;\n"
             "};\n"
             "in vec3 a_pos;\n"
             "in vec2 a_tc;\n"
             "out vec2 v_tc;\n"
             "void main() {\n"
             "  gl_Position = m_mvp * vec4(a_pos, 1.0);\n"
             "  v_tc = a_tc;\n"
             "}\n",
             GL_Shadow_Header(false));

  char fragment_source[1536];
  if (moment) {
    Q_snprintf(
        fragment_source, sizeof(fragment_source),
        "%s"
        "uniform sampler2D u_diffuse;\n"
        "uniform int u_shadow_filter;\n"
        "uniform vec4 u_shadow_moment_params;\n"
        "uniform vec4 u_cutout_density;\n"
        "in vec2 v_tc;\n"
        "out vec4 o_moment;\n"
        "void main() {\n"
        "  float d = (u_shadow_moment_params.z > 0.0)\n"
        "      ? clamp((1.0 / max(gl_FragCoord.w, 1e-6) - u_shadow_moment_params.y) *\n"
        "              u_shadow_moment_params.z, 0.0, 1.0)\n"
        "      : clamp(gl_FragCoord.z, 0.0, 1.0);\n"
        "  float dx = dFdx(d);\n"
        "  float dy = dFdy(d);\n"
        "  float sa = texture(u_diffuse, v_tc).a;\n"
        "  float thresh = 0.666;\n"
        "  if (u_cutout_density.x > 0.001) {\n"
        "    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
        "    thresh = mix(0.666, 0.12 + ign * 0.82, clamp(u_cutout_density.x, 0.0, 1.0));\n"
        "  }\n"
        "  if (sa <= thresh) discard;\n"
        "  float dslope2 = dx * dx + dy * dy;\n"
        "  if (u_shadow_filter == %d) {\n"
        "    float e = u_shadow_moment_params.x;\n"
        "    float x = 2.0 * d - 1.0;\n"
        "    float pos = exp(clamp(e * x, -e, e));\n"
        "    float neg = -exp(clamp(-e * x, -e, e));\n"
        "    float var_factor = min(e * e * dslope2, 0.25);\n"
        "    o_moment = vec4(pos, pos * pos * (1.0 + var_factor),\n"
        "                    neg, neg * neg * (1.0 + var_factor));\n"
        "  } else {\n"
        "    float var_d = min(0.25 * dslope2, 0.01);\n"
        "    o_moment = vec4(d, d * d + var_d, 0.0, 1.0);\n"
        "  }\n"
        "}\n",
        GL_Shadow_Header(true), SHADOW_FILTER_EVSM);
  } else {
    Q_snprintf(fragment_source, sizeof(fragment_source),
               "%s"
               "uniform sampler2D u_diffuse;\n"
               "uniform vec4 u_cutout_density;\n"
               "in vec2 v_tc;\n"
               "void main() {\n"
               "  float sa = texture(u_diffuse, v_tc).a;\n"
               "  float thresh = 0.666;\n"
               "  if (u_cutout_density.x > 0.001) {\n"
               "    float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
               "    thresh = mix(0.666, 0.12 + ign * 0.82, clamp(u_cutout_density.x, 0.0, 1.0));\n"
               "  }\n"
               "  if (sa <= thresh) discard;\n"
               "}\n",
               GL_Shadow_Header(true));
  }

  GLuint vertex_shader = GL_Shadow_CompileShader(GL_VERTEX_SHADER, vertex_source);
  if (!vertex_shader) {
    return false;
  }
  GLuint fragment_shader = GL_Shadow_CompileShader(GL_FRAGMENT_SHADER,
                                                   fragment_source);
  if (!fragment_shader) {
    qglDeleteShader(vertex_shader);
    return false;
  }

  GLuint program = qglCreateProgram();
  qglAttachShader(program, vertex_shader);
  qglAttachShader(program, fragment_shader);
  qglBindAttribLocation(program, VERT_ATTR_POS, "a_pos");
  qglBindAttribLocation(program, VERT_ATTR_TC, "a_tc");
  if (moment && !gl_config.ver_es) {
    qglBindFragDataLocation(program, 0, "o_moment");
  }
  qglLinkProgram(program);
  qglDeleteShader(vertex_shader);
  qglDeleteShader(fragment_shader);

  GLint status = 0;
  qglGetProgramiv(program, GL_LINK_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];
    buffer[0] = 0;
    qglGetProgramInfoLog(program, sizeof(buffer), NULL, buffer);
    if (buffer[0]) {
      Com_Printf("%s", buffer);
    }
    qglDeleteProgram(program);
    return false;
  }

  if (!GL_Shadow_BindUniformBlock(program, "Uniforms", UBO_UNIFORMS)) {
    qglDeleteProgram(program);
    return false;
  }

  *output = program;
  if (moment) {
    gl_shadow.alpha_moment_diffuse_loc =
        qglGetUniformLocation(program, "u_diffuse");
    gl_shadow.alpha_moment_filter_loc =
        qglGetUniformLocation(program, "u_shadow_filter");
    gl_shadow.alpha_moment_params_loc =
        qglGetUniformLocation(program, "u_shadow_moment_params");
    gl_shadow.alpha_moment_cutout_loc =
        qglGetUniformLocation(program, "u_cutout_density");
  } else {
    gl_shadow.alpha_diffuse_loc = qglGetUniformLocation(program, "u_diffuse");
    gl_shadow.alpha_cutout_loc =
        qglGetUniformLocation(program, "u_cutout_density");
  }
  return true;
}

static bool GL_Shadow_CreateMd2Program(bool moment) {
  GLuint *output = moment ? &gl_shadow.md2_moment_program
                          : &gl_shadow.md2_program;
  if (*output) {
    return true;
  }

  char vertex_source[2048];
  Q_snprintf(vertex_source, sizeof(vertex_source),
             "%s"
             "layout(std140) uniform Uniforms {\n"
             "mat4 m_model; mat4 m_view_proj; mat4 m_mvp;\n"
             "vec3 u_old_scale; vec3 u_new_scale; vec3 u_translate;\n"
             "};\n"
             "in ivec4 a_new_pos;\n"
             "in ivec4 a_old_pos;\n"
             "void main() {\n"
             "  vec3 pos = vec3(a_old_pos.xyz) * u_old_scale +\n"
             "             vec3(a_new_pos.xyz) * u_new_scale + u_translate;\n"
             "  gl_Position = m_mvp * vec4(pos, 1.0);\n"
             "}\n",
             GL_Shadow_MeshHeader(false));

  char fragment_source[1024];
  if (moment) {
    GL_Shadow_BuildMomentFragmentSource(fragment_source, sizeof(fragment_source),
                                        GL_Shadow_Header(true));
  } else {
    Q_snprintf(fragment_source, sizeof(fragment_source),
               "%svoid main() { }\n", GL_Shadow_Header(true));
  }

  GLuint vertex_shader = GL_Shadow_CompileShader(GL_VERTEX_SHADER, vertex_source);
  if (!vertex_shader) {
    return false;
  }
  GLuint fragment_shader = GL_Shadow_CompileShader(GL_FRAGMENT_SHADER,
                                                   fragment_source);
  if (!fragment_shader) {
    qglDeleteShader(vertex_shader);
    return false;
  }

  GLuint program = qglCreateProgram();
  qglAttachShader(program, vertex_shader);
  qglAttachShader(program, fragment_shader);
  qglBindAttribLocation(program, VERT_ATTR_MESH_NEW_POS, "a_new_pos");
  qglBindAttribLocation(program, VERT_ATTR_MESH_OLD_POS, "a_old_pos");
  if (moment && !gl_config.ver_es) {
    qglBindFragDataLocation(program, 0, "o_moment");
  }
  qglLinkProgram(program);
  qglDeleteShader(vertex_shader);
  qglDeleteShader(fragment_shader);

  GLint status = 0;
  qglGetProgramiv(program, GL_LINK_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];
    buffer[0] = 0;
    qglGetProgramInfoLog(program, sizeof(buffer), NULL, buffer);
    if (buffer[0]) {
      Com_Printf("%s", buffer);
    }
    qglDeleteProgram(program);
    return false;
  }

  if (!GL_Shadow_BindUniformBlock(program, "Uniforms", UBO_UNIFORMS)) {
    qglDeleteProgram(program);
    return false;
  }

  *output = program;
  if (moment) {
    gl_shadow.md2_moment_filter_loc =
        qglGetUniformLocation(program, "u_shadow_filter");
    gl_shadow.md2_moment_params_loc =
        qglGetUniformLocation(program, "u_shadow_moment_params");
  }
  return true;
}

#if USE_MD5
static bool GL_Shadow_CreateMd5Program(bool moment) {
  GLuint *output = moment ? &gl_shadow.md5_moment_program
                          : &gl_shadow.md5_program;
  if (*output) {
    return true;
  }
  if (!(gl_config.caps & QGL_CAP_SKELETON_MASK)) {
    return false;
  }

  const bool use_ssbo = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
  const char *header = GL_Shadow_MeshHeader(use_ssbo);

  char vertex_source[3072];
  if (use_ssbo) {
    Q_snprintf(vertex_source, sizeof(vertex_source),
               "%s"
               "layout(std140) uniform Uniforms {\n"
               "mat4 m_model; mat4 m_view_proj; mat4 m_mvp;\n"
               "};\n"
               "struct Joint { vec4 pos; mat3x3 axis; };\n"
               "layout(std140) uniform Skeleton { Joint u_joints[256]; };\n"
               "layout(std430, binding = 0) readonly buffer Weights { vec4 b_weights[]; };\n"
               "layout(std430, binding = 1) readonly buffer JointNums { uint b_jointnums[]; };\n"
               "in uvec2 a_vert;\n"
               "void main() {\n"
               "  vec3 out_pos = vec3(0.0);\n"
               "  uint start = a_vert[0];\n"
               "  uint count = a_vert[1];\n"
               "  for (uint i = start; i < start + count; i++) {\n"
               "    uint jointnum = (b_jointnums[i / 4U] >> ((i & 3U) * 8U)) & 255U;\n"
               "    vec4 weight = b_weights[i];\n"
               "    Joint joint = u_joints[jointnum];\n"
               "    vec3 wv = joint.pos.xyz + (weight.xyz * joint.axis) * joint.pos.w;\n"
               "    out_pos += wv * weight.w;\n"
               "  }\n"
               "  gl_Position = m_mvp * vec4(out_pos, 1.0);\n"
               "}\n",
               header);
  } else {
    Q_snprintf(vertex_source, sizeof(vertex_source),
               "%s"
               "layout(std140) uniform Uniforms {\n"
               "mat4 m_model; mat4 m_view_proj; mat4 m_mvp;\n"
               "vec3 u_old_scale; vec3 u_new_scale; vec3 u_translate; vec3 u_shadedir;\n"
               "vec4 u_color; vec4 pad_0; float pad_1; float pad_2; float pad_3;\n"
               "uint u_weight_ofs; uint u_jointnum_ofs;\n"
               "};\n"
               "struct Joint { vec4 pos; mat3x3 axis; };\n"
               "layout(std140) uniform Skeleton { Joint u_joints[256]; };\n"
               "uniform samplerBuffer u_weights;\n"
               "uniform usamplerBuffer u_jointnums;\n"
               "in uvec2 a_vert;\n"
               "void main() {\n"
               "  vec3 out_pos = vec3(0.0);\n"
               "  uint start = a_vert[0];\n"
               "  uint count = a_vert[1];\n"
               "  for (uint i = start; i < start + count; i++) {\n"
               "    uint jointnum = texelFetch(u_jointnums, int(u_jointnum_ofs + i)).r;\n"
               "    vec4 weight = texelFetch(u_weights, int(u_weight_ofs + i));\n"
               "    Joint joint = u_joints[jointnum];\n"
               "    vec3 wv = joint.pos.xyz + (weight.xyz * joint.axis) * joint.pos.w;\n"
               "    out_pos += wv * weight.w;\n"
               "  }\n"
               "  gl_Position = m_mvp * vec4(out_pos, 1.0);\n"
               "}\n",
               header);
  }

  char fragment_source[1024];
  if (moment) {
    GL_Shadow_BuildMomentFragmentSource(fragment_source, sizeof(fragment_source),
                                        GL_Shadow_Header(true));
  } else {
    Q_snprintf(fragment_source, sizeof(fragment_source),
               "%svoid main() { }\n", GL_Shadow_Header(true));
  }

  GLuint vertex_shader = GL_Shadow_CompileShader(GL_VERTEX_SHADER, vertex_source);
  if (!vertex_shader) {
    return false;
  }
  GLuint fragment_shader = GL_Shadow_CompileShader(GL_FRAGMENT_SHADER,
                                                   fragment_source);
  if (!fragment_shader) {
    qglDeleteShader(vertex_shader);
    return false;
  }

  GLuint program = qglCreateProgram();
  qglAttachShader(program, vertex_shader);
  qglAttachShader(program, fragment_shader);
  qglBindAttribLocation(program, VERT_ATTR_MESH_VERT, "a_vert");
  if (moment && !gl_config.ver_es) {
    qglBindFragDataLocation(program, 0, "o_moment");
  }
  qglLinkProgram(program);
  qglDeleteShader(vertex_shader);
  qglDeleteShader(fragment_shader);

  GLint status = 0;
  qglGetProgramiv(program, GL_LINK_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];
    buffer[0] = 0;
    qglGetProgramInfoLog(program, sizeof(buffer), NULL, buffer);
    if (buffer[0]) {
      Com_Printf("%s", buffer);
    }
    qglDeleteProgram(program);
    return false;
  }

  if (!GL_Shadow_BindUniformBlock(program, "Uniforms", UBO_UNIFORMS) ||
      !GL_Shadow_BindUniformBlock(program, "Skeleton", UBO_SKELETON)) {
    qglDeleteProgram(program);
    return false;
  }

  if (!use_ssbo) {
    qglUseProgram(program);
    GLint loc_w = qglGetUniformLocation(program, "u_weights");
    GLint loc_j = qglGetUniformLocation(program, "u_jointnums");
    if (loc_w >= 0) {
      qglUniform1i(loc_w, TMU_SKEL_WEIGHTS);
    }
    if (loc_j >= 0) {
      qglUniform1i(loc_j, TMU_SKEL_JOINTNUMS);
    }
    qglUseProgram(0);
    gls.current_program = 0;
  }

  *output = program;
  if (moment) {
    gl_shadow.md5_moment_filter_loc =
        qglGetUniformLocation(program, "u_shadow_filter");
    gl_shadow.md5_moment_params_loc =
        qglGetUniformLocation(program, "u_shadow_moment_params");
  }
  return true;
}
#endif

static int GL_Shadow_ClampResolution(int requested) {
  requested = Q_clip(requested, 64, GL_SHADOW_MAX_RESOLUTION);
  int resolution = 64;
  while (resolution < requested) {
    resolution <<= 1;
  }
  return min(resolution, GL_SHADOW_MAX_RESOLUTION);
}

static int GL_Shadow_CapacityBucket(uint32_t required) {
  uint32_t clamped = min(max(required, 1u), (uint32_t)GL_SHADOW_MAX_PAGES);
  int capacity = 1;
  while (capacity < (int)clamped && capacity < GL_SHADOW_MAX_PAGES) {
    capacity <<= 1;
  }
  return min(capacity, GL_SHADOW_MAX_PAGES);
}

static void GL_Shadow_DestroyStaticCache(void) {
  if (gl_shadow.static_moment_array) {
    qglDeleteTextures(1, &gl_shadow.static_moment_array);
    gl_shadow.static_moment_array = 0;
  }
  if (gl_shadow.static_depth_array) {
    qglDeleteTextures(1, &gl_shadow.static_depth_array);
    gl_shadow.static_depth_array = 0;
  }
  if (gl_shadow.static_fbo) {
    qglDeleteFramebuffers(1, &gl_shadow.static_fbo);
    gl_shadow.static_fbo = 0;
  }
  memset(gl_shadow.static_layer_valid, 0, sizeof(gl_shadow.static_layer_valid));
  memset(gl_shadow.dual_static_valid, 0, sizeof(gl_shadow.dual_static_valid));
  GL_Shadow_InvalidateTextureBindings();
}

static void GL_Shadow_ExitPass(void);

static void GL_Shadow_DestroyResources(bool reset_mappings) {
  GL_Shadow_ExitPass();
  GL_Shadow_DestroyStaticCache();
  if (gl_shadow.mip_src_fbo) {
    qglDeleteFramebuffers(1, &gl_shadow.mip_src_fbo);
    gl_shadow.mip_src_fbo = 0;
  }
  if (gl_shadow.mip_dst_fbo) {
    qglDeleteFramebuffers(1, &gl_shadow.mip_dst_fbo);
    gl_shadow.mip_dst_fbo = 0;
  }
  if (gl_shadow.moment_array) {
    qglDeleteTextures(1, &gl_shadow.moment_array);
    gl_shadow.moment_array = 0;
  }
  if (gl_shadow.depth_array) {
    qglDeleteTextures(1, &gl_shadow.depth_array);
    gl_shadow.depth_array = 0;
  }
  if (gl_shadow.fbo) {
    qglDeleteFramebuffers(1, &gl_shadow.fbo);
    gl_shadow.fbo = 0;
  }
  gl_shadow.resolution = 0;
  gl_shadow.mip_levels = 1;
  gl_shadow.page_capacity = 0;
  gl_shadow.moment_rg16f = false;
  gl_shadow.moment_fp32 = false;
  gl_shadow.moment_is_evsm = false;
  gl_shadow.moment_internal_fmt = 0;
  gl_shadow.moment_upload_fmt = 0;
  gl_shadow.moment_upload_type = 0;
  gl_shadow.moment_format_name = NULL;
  gl_shadow.resources_ok = false;
  gl_shadow.dirty_moment_layers_mask[0] = 0;
  gl_shadow.dirty_moment_layers_mask[1] = 0;
  memset(gl_shadow.layer_res, 0, sizeof(gl_shadow.layer_res));
  if (reset_mappings) {
    memset(gl_shadow.page_mappings, 0, sizeof(gl_shadow.page_mappings));
    for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
      gl_shadow.page_mappings[i].dyn_layer = -1;
    }
  }
  R_AssetResidency_SetCategory(R_ASSET_CAT_SHADOWS, 0, 0, 0, 0, 0);
  GL_Shadow_InvalidateTextureBindings();
}

static int GL_Shadow_AcquireDualDynLayer(glShadowPageMapping_t *mapping) {
  if (!mapping || gl_shadow.page_capacity <= 1) {
    return -1;
  }
  const int cap = min(gl_shadow.page_capacity, GL_SHADOW_MAX_PAGES);
  if (mapping->dyn_layer >= 0 && mapping->dyn_layer < cap) {
    bool clash = false;
    for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
      const glShadowPageMapping_t *c = &gl_shadow.page_mappings[i];
      if (!c->valid) {
        continue;
      }
      if ((int)c->layer == mapping->dyn_layer ||
          (c != mapping && c->dyn_layer == mapping->dyn_layer)) {
        clash = true;
        break;
      }
    }
    if (!clash) {
      return mapping->dyn_layer;
    }
  }
  mapping->dyn_layer = -1;
  bool used[GL_SHADOW_MAX_PAGES] = { false };
  for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
    const glShadowPageMapping_t *c = &gl_shadow.page_mappings[i];
    if (!c->valid) {
      continue;
    }
    if (c->layer < (uint32_t)cap) {
      used[c->layer] = true;
    }
    if (c->dyn_layer >= 0 && c->dyn_layer < cap) {
      used[c->dyn_layer] = true;
    }
  }
  for (int l = cap - 1; l >= 0; --l) {
    if (!used[l]) {
      mapping->dyn_layer = l;
      return l;
    }
  }
  return -1;
}

static bool GL_Shadow_EnsurePageMapping(const shadow_view_desc_t *view,
                                        uint32_t *out_layer,
                                        bool *allocated) {
  if (allocated) {
    *allocated = false;
  }
  if (!view || !out_layer || view->page.index >= GL_SHADOW_MAX_PAGES) {
    return false;
  }

  const int view_res = GL_Shadow_ClampResolution(view->resolution);
  glShadowPageMapping_t *mapping = &gl_shadow.page_mappings[view->page.index];
  if (mapping->valid && mapping->generation == view->page.generation) {
    mapping->last_used_frame = gl_shadow.frame_counter;
    if (mapping->view_res != view_res) {
      mapping->view_res = view_res;
      mapping->dyn_layer = -1;
      if (mapping->layer < GL_SHADOW_MAX_PAGES) {
        gl_shadow.static_layer_valid[mapping->layer] = false;
        gl_shadow.dual_static_valid[mapping->layer] = false;
      }
    }
    *out_layer = mapping->layer;
    return true;
  }

  mapping->valid = false;
  mapping->dyn_layer = -1;
  bool used[GL_SHADOW_MAX_PAGES] = { false };
  for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
    const glShadowPageMapping_t *candidate = &gl_shadow.page_mappings[i];
    if (candidate->valid && candidate->layer < GL_SHADOW_MAX_PAGES) {
      used[candidate->layer] = true;
      if (candidate->dyn_layer >= 0 && candidate->dyn_layer < GL_SHADOW_MAX_PAGES) {
        used[candidate->dyn_layer] = true;
      }
    }
  }
  for (uint32_t layer = 0; layer < GL_SHADOW_MAX_PAGES; layer++) {
    if (used[layer]) {
      continue;
    }
    mapping->generation = view->page.generation;
    mapping->layer = layer;
    mapping->dyn_layer = -1;
    mapping->view_res = view_res;
    mapping->last_used_frame = gl_shadow.frame_counter;
    mapping->valid = true;
    gl_shadow.static_layer_valid[layer] = false;
    gl_shadow.dual_static_valid[layer] = false;
    *out_layer = layer;
    if (allocated) {
      *allocated = true;
    }
    return true;
  }
  /* If all slots are occupied only by dual-cube dynamic layers, reclaim one */
  for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
    glShadowPageMapping_t *candidate = &gl_shadow.page_mappings[i];
    if (candidate->valid && candidate->dyn_layer >= 0 &&
        candidate->dyn_layer < GL_SHADOW_MAX_PAGES) {
      uint32_t layer = (uint32_t)candidate->dyn_layer;
      candidate->dyn_layer = -1;
      if (candidate->layer < GL_SHADOW_MAX_PAGES) {
        gl_shadow.static_layer_valid[candidate->layer] = false;
      }
      mapping->generation = view->page.generation;
      mapping->layer = layer;
      mapping->dyn_layer = -1;
      mapping->view_res = view_res;
      mapping->last_used_frame = gl_shadow.frame_counter;
      mapping->valid = true;
      gl_shadow.static_layer_valid[layer] = false;
      gl_shadow.dual_static_valid[layer] = false;
      *out_layer = layer;
      if (allocated) {
        *allocated = true;
      }
      return true;
    }
  }
  return false;
}

static int GL_Shadow_MipLevels(int resolution) {
  if (!qglGenerateMipmap || !(gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL)) {
    return 1;
  }
  int levels = 1;
  while (resolution > 1 && levels < GL_SHADOW_MAX_MOMENT_MIPS) {
    resolution >>= 1;
    levels++;
  }
  return levels;
}

static void GL_Shadow_EnsureStaticCache(void) {
  if (!gl_shadow.resources_ok || !qglBlitFramebuffer ||
      gl_shadow.policy.cache_mode != SHADOW_CACHE_STATIC_REUSE) {
    return;
  }
  if (gl_shadow.static_fbo && gl_shadow.static_depth_array &&
      (gl_shadow.storage_family != SHADOW_STORAGE_MOMENT ||
       gl_shadow.static_moment_array)) {
    return;
  }

  GL_Shadow_DestroyStaticCache();
  const int res = gl_shadow.resolution;
  const int cap = gl_shadow.page_capacity;
  const bool moment = gl_shadow.storage_family == SHADOW_STORAGE_MOMENT;

  GL_ActiveTexture(TMU_SHADOW);
  gls.texnums[TMU_SHADOW] = 0;
  qglGenTextures(1, &gl_shadow.static_depth_array);
  qglBindTexture(GL_TEXTURE_2D_ARRAY, gl_shadow.static_depth_array);
  qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, res, res, cap, 0,
                GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

  if (moment) {
    const GLint internal_fmt =
        gl_shadow.moment_internal_fmt ? gl_shadow.moment_internal_fmt : GL_RGBA16F;
    const GLenum upload_fmt =
        gl_shadow.moment_upload_fmt ? gl_shadow.moment_upload_fmt : GL_RGBA;
    const GLenum upload_type =
        gl_shadow.moment_upload_type ? gl_shadow.moment_upload_type : GL_HALF_FLOAT;
    GL_ActiveTexture(TMU_SHADOW_MOMENT);
    GL_Shadow_InvalidateTextureBindings();
    qglGenTextures(1, &gl_shadow.static_moment_array);
    qglBindTexture(GL_TEXTURE_2D_ARRAY, gl_shadow.static_moment_array);
    qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, internal_fmt, res, res, cap, 0,
                  upload_fmt, upload_type, NULL);
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL) {
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL, 0);
    }
  }

  qglGenFramebuffers(1, &gl_shadow.static_fbo);
  qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.static_fbo);
  GLenum draw_buffer = moment ? GL_COLOR_ATTACHMENT0 : GL_NONE;
  qglDrawBuffers(1, &draw_buffer);
  if (qglReadBuffer) {
    qglReadBuffer(moment ? GL_COLOR_ATTACHMENT0 : GL_NONE);
  }
  qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                             gl_shadow.static_depth_array, 0, 0);
  if (moment) {
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               gl_shadow.static_moment_array, 0, 0);
  }

  GLenum status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
  qglBindFramebuffer(GL_FRAMEBUFFER, glr.framebuffer_bound ? FBO_SCENE : 0);
  GL_Shadow_InvalidateTextureBindings();
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    GL_Shadow_DestroyStaticCache();
  }
}

typedef struct {
  GLint internal_fmt;
  GLenum upload_fmt;
  GLenum upload_type;
  bool is_fp32;
  bool is_rg16f;
  const char *name;
} glShadowMomentFmtCandidate_t;

static bool GL_Shadow_EnsureResources(int resolution,
                                      shadow_storage_family_t storage,
                                      bool moment_evsm,
                                      uint32_t required_pages,
                                      bool *allocated) {
  if (allocated) {
    *allocated = false;
  }

  if (!gl_static.use_shaders || !qglTexImage3D || !qglFramebufferTextureLayer ||
      !qglDrawBuffers || !qglGenFramebuffers) {
    return false;
  }
  if (!GL_Shadow_CreateProgram()) {
    return false;
  }
  if (!GL_Shadow_CreateAlphaProgram(false)) {
    return false;
  }
  if (storage == SHADOW_STORAGE_MOMENT &&
      (!GL_Shadow_CreateMomentProgram() ||
       !GL_Shadow_CreateAlphaProgram(true))) {
    return false;
  }

  resolution = GL_Shadow_ClampResolution(resolution);
  const bool evsm_mode = (storage == SHADOW_STORAGE_MOMENT) && moment_evsm;
  const bool mode_changed =
      !gl_shadow.resources_ok || gl_shadow.storage_family != storage ||
      (storage == SHADOW_STORAGE_MOMENT &&
       gl_shadow.moment_is_evsm != evsm_mode);
  int needed_capacity = GL_Shadow_CapacityBucket(
      max(required_pages, gl_shadow.pending_required_pages));
  if (!mode_changed && gl_shadow.resolution >= resolution &&
      gl_shadow.page_capacity >= needed_capacity) {
    GL_Shadow_EnsureStaticCache();
    return true;
  }

  int target_resolution =
      !mode_changed ? max(gl_shadow.resolution, resolution) : resolution;
  int target_capacity =
      !mode_changed ? max(gl_shadow.page_capacity, needed_capacity)
                    : needed_capacity;

  GL_Shadow_DestroyResources(mode_changed);
  gl_shadow.storage_family = storage;
  gl_shadow.moment_is_evsm = evsm_mode;

  GL_ActiveTexture(TMU_SHADOW);
  GL_Shadow_InvalidateTextureBindings();
  qglGenTextures(1, &gl_shadow.depth_array);
  qglBindTexture(GL_TEXTURE_2D_ARRAY, gl_shadow.depth_array);
  qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, target_resolution,
                target_resolution, target_capacity, 0, GL_DEPTH_COMPONENT,
                GL_UNSIGNED_INT, NULL);
  // Receiver shaders fetch raw depth for PCSS blocker search and fallback
  // comparisons via TMU_SHADOW (nearest, GL_NONE), while TMU_SHADOW_CMP binds
  // compare_sampler (linear, GL_COMPARE_REF_TO_TEXTURE).
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_NONE);

  qglGenFramebuffers(1, &gl_shadow.fbo);
  qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.fbo);
  GLenum draw_buffer = storage == SHADOW_STORAGE_MOMENT
      ? GL_COLOR_ATTACHMENT0
      : GL_NONE;
  qglDrawBuffers(1, &draw_buffer);
  if (qglReadBuffer) {
    qglReadBuffer(storage == SHADOW_STORAGE_MOMENT
                      ? GL_COLOR_ATTACHMENT0
                      : GL_NONE);
  }
  qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                             gl_shadow.depth_array, 0, 0);

  GLenum status = GL_FRAMEBUFFER_COMPLETE;
  if (storage == SHADOW_STORAGE_MOMENT) {
    gl_shadow.mip_levels = GL_Shadow_MipLevels(target_resolution);
    GL_ActiveTexture(TMU_SHADOW_MOMENT);
    GL_Shadow_InvalidateTextureBindings();
    qglGenTextures(1, &gl_shadow.moment_array);
    qglBindTexture(GL_TEXTURE_2D_ARRAY, gl_shadow.moment_array);

    // EVSM4 encodes dual-sided positive+negative warps into 4 channels; prefer
    // RGBA32F on desktop GL (high precision exponent 15.0) and fall back to
    // RGBA16F (exponent 5.0) on GLES or drivers without FP32 FBO support.
    // VSM only uses 2 channels: prefer RG32F on desktop GL, falling back to
    // RG16F (50% VRAM vs RGBA16F) and finally RGBA16F.
    glShadowMomentFmtCandidate_t candidates[3];
    int candidate_count = 0;
    if (evsm_mode) {
      if (!gl_config.ver_es) {
        candidates[candidate_count++] = (glShadowMomentFmtCandidate_t){
            GL_RGBA32F, GL_RGBA, GL_FLOAT, true, false, "RGBA32F"};
      }
      candidates[candidate_count++] = (glShadowMomentFmtCandidate_t){
          GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, false, false, "RGBA16F"};
    } else {
      if (!gl_config.ver_es) {
        candidates[candidate_count++] = (glShadowMomentFmtCandidate_t){
            GL_RG32F, GL_RG, GL_FLOAT, true, false, "RG32F"};
      }
      candidates[candidate_count++] = (glShadowMomentFmtCandidate_t){
          GL_RG16F, GL_RG, GL_HALF_FLOAT, false, true, "RG16F"};
      candidates[candidate_count++] = (glShadowMomentFmtCandidate_t){
          GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, false, false, "RGBA16F"};
    }

    bool created_moment = false;
    for (int attempt = 0; attempt < candidate_count && !created_moment; attempt++) {
      const glShadowMomentFmtCandidate_t *cand = &candidates[attempt];
      int level_resolution = target_resolution;
      for (int level = 0; level < gl_shadow.mip_levels; level++) {
        qglTexImage3D(GL_TEXTURE_2D_ARRAY, level, cand->internal_fmt,
                      level_resolution, level_resolution, target_capacity,
                      0, cand->upload_fmt, cand->upload_type, NULL);
        level_resolution = max(level_resolution >> 1, 1);
      }
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER,
                       gl_shadow.mip_levels > 1 ? GL_LINEAR_MIPMAP_LINEAR
                                                : GL_LINEAR);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      if (gl_config.caps & QGL_CAP_TEXTURE_MAX_LEVEL) {
        qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAX_LEVEL,
                         gl_shadow.mip_levels - 1);
      }
      qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                 gl_shadow.moment_array, 0, 0);
      status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
      if (status == GL_FRAMEBUFFER_COMPLETE) {
        gl_shadow.moment_rg16f = cand->is_rg16f;
        gl_shadow.moment_fp32 = cand->is_fp32;
        gl_shadow.moment_internal_fmt = cand->internal_fmt;
        gl_shadow.moment_upload_fmt = cand->upload_fmt;
        gl_shadow.moment_upload_type = cand->upload_type;
        gl_shadow.moment_format_name = cand->name;
        created_moment = true;
      }
    }
  } else {
    status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
  }

  glr.shadow_pass_active = false;
  gl_shadow.current_view = NULL;
  qglBindFramebuffer(GL_FRAMEBUFFER, glr.framebuffer_bound ? FBO_SCENE : 0);
  if (status != GL_FRAMEBUFFER_COMPLETE) {
    Com_EPrintf("OpenGL shadow framebuffer incomplete: 0x%x\n", status);
    GL_Shadow_DestroyResources(true);
    GL_Shadow_InvalidateState();
    return false;
  }

  gl_shadow.resolution = target_resolution;
  gl_shadow.page_capacity = target_capacity;
  gl_shadow.resources_ok = true;
  gl_shadow.reallocated_this_frame = true;
  gl_shadow.shrink_idle_frames = 0;

  if (storage == SHADOW_STORAGE_MOMENT && gl_shadow.mip_levels > 1 &&
      qglBlitFramebuffer) {
    GLenum color_buf = GL_COLOR_ATTACHMENT0;
    qglGenFramebuffers(1, &gl_shadow.mip_src_fbo);
    qglGenFramebuffers(1, &gl_shadow.mip_dst_fbo);
    qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.mip_src_fbo);
    qglDrawBuffers(1, &color_buf);
    if (qglReadBuffer) {
      qglReadBuffer(GL_COLOR_ATTACHMENT0);
    }
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               gl_shadow.moment_array, 0, 0);
    GLenum src_status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);

    qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.mip_dst_fbo);
    qglDrawBuffers(1, &color_buf);
    if (qglReadBuffer) {
      qglReadBuffer(GL_COLOR_ATTACHMENT0);
    }
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               gl_shadow.moment_array, 1, 0);
    GLenum dst_status = qglCheckFramebufferStatus(GL_FRAMEBUFFER);
    qglBindFramebuffer(GL_FRAMEBUFFER, glr.framebuffer_bound ? FBO_SCENE : 0);

    if (src_status != GL_FRAMEBUFFER_COMPLETE ||
        dst_status != GL_FRAMEBUFFER_COMPLETE) {
      qglDeleteFramebuffers(1, &gl_shadow.mip_src_fbo);
      qglDeleteFramebuffers(1, &gl_shadow.mip_dst_fbo);
      gl_shadow.mip_src_fbo = 0;
      gl_shadow.mip_dst_fbo = 0;
    }
  }

  GL_Shadow_EnsureStaticCache();
  if (allocated) {
    *allocated = true;
  }
  GL_Shadow_InvalidateState();
  return true;
}

static void GL_Shadow_RecordLightPage(const shadow_view_desc_t *view) {
  if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
    if (view->cascade >= 0 && view->cascade < SHADOW_FRONTEND_MAX_SUN_CASCADES) {
      gl_shadow.sun_cascade_mask |= BIT(view->cascade);
    }
    if (gls.u_shadows.sun[0] < 0.0f ||
        (float)view->page.index < gls.u_shadows.sun[0]) {
      gls.u_shadows.sun[0] = (float)view->page.index;
    }
    int cascade_count = 0;
    for (int i = 0; i < SHADOW_FRONTEND_MAX_SUN_CASCADES; i++) {
      if (gl_shadow.sun_cascade_mask & BIT(i)) {
        cascade_count++;
      }
    }
    gls.u_shadows.sun[1] = (float)cascade_count;
    const r_map_lighting_info_t *ml = R_MapLights_GetLastInfo();
    gls.u_shadows.sun[2] = (ml && ml->sun_shadow_floor > 0.05f)
        ? Q_clipf(ml->sun_shadow_floor, 0.24f, 0.75f) : 0.42f;
    gls.u_shadows.sun[3] = (ml && ml->sun_ref_luma > 0.05f)
        ? Q_clipf(ml->sun_ref_luma, 0.25f, 1.50f) : 0.72f;
    if (view->is_far_cascade) {
      gl_shadow.far_cascade_active = true;
    }
    return;
  }

  if (view->light_index >= R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO) {
    return;
  }

  glShadowLightPages_t *light = &gl_shadow.lights[view->light_index];
  const bool first_page = (light->page_count == 0);
  light->view_type = view->view_type;
  if (view->view_type == SHADOW_VIEW_POINT_FACE &&
      view->face >= 0 && view->face < SHADOW_FRONTEND_POINT_FACES) {
    light->pages[view->face] = (int)view->page.index;
  } else {
    light->pages[0] = (int)view->page.index;
  }

  int count = 0;
  for (int i = 0; i < SHADOW_FRONTEND_POINT_FACES; i++) {
    if (light->pages[i] >= 0) {
      count++;
    }
  }
  light->page_count = count;
  if (first_page && count > 0 &&
      gl_shadow.active_light_sphere_count < R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO) {
    vec4_t *sphere =
        &gl_shadow.active_light_spheres[gl_shadow.active_light_sphere_count++];
    VectorCopy(view->origin, *sphere);
    (*sphere)[3] = max(view->far_z, 0.0f);
  }
}

static void GL_Shadow_RegisterView(const shadow_view_desc_t *view,
                                   uint32_t physical_layer) {
  if (!view || view->page.index >= GL_SHADOW_MAX_PAGES ||
      !gl_shadow.resources_ok) {
    return;
  }

  mat4_t view_matrix;
  mat4_t proj_matrix;
  Matrix_FromOriginAxis(view->origin, view->axis, view_matrix);

  if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
    float half = max(view->ortho_size * 0.5f, 64.0f);
    float near_z = max(view->near_z, 0.0f);
    float far_z = max(view->far_z, near_z + 1.0f);
    GL_Shadow_Ortho(-half, half, -half, half, -far_z, -near_z,
                    proj_matrix);
  } else {
    float near_z = max(view->near_z, 1.0f);
    float far_z = max(view->far_z, near_z + 1.0f);
    Matrix_Frustum(view->fov_x, view->fov_y, 1.0f, near_z, far_z,
                   proj_matrix);
  }

  float linear_near = 0.0f;
  float linear_inv_range = 0.0f;
  GL_Shadow_ViewLinearDepthParams(view, &linear_near, &linear_inv_range);

  const int view_res = GL_Shadow_ViewResolution(view);
  glShadowPage_t *page = &gl_shadow.pages_all[view->page.index];
  GL_Shadow_MultiplyMatrix(proj_matrix, view_matrix, page->matrix);
  page->params[0] = (float)view->filter_family;
  page->params[1] = 1.0f / (float)gl_shadow.resolution;
  page->params[2] = GL_Shadow_ViewReceiverBias(view);
  page->params[3] = GL_Shadow_ViewNormalOffset(view);
  page->location[0] = (float)physical_layer;
  page->location[1] = (float)view_res / (float)max(gl_shadow.resolution, 1);
  page->location[2] = linear_near;
  page->location[3] = linear_inv_range;
  if (view->page.index < GL_SHADOW_MAX_PAGES_UBO) {
    gls.u_shadows.pages[view->page.index] = *page;
  }

  gl_shadow.max_active_page = max(gl_shadow.max_active_page,
                                  (int)view->page.index);
  GL_Shadow_RecordLightPage(view);
}

static inline const mvertex_t *GL_Shadow_SurfEdgeVertex(const bsp_t *bsp,
                                                        const msurfedge_t *edge) {
  if (!bsp || !edge || edge->edge >= (uint32_t)bsp->numedges) {
    return NULL;
  }
  const medge_t *src_edge = &bsp->edges[edge->edge];
  uint32_t vertex = src_edge->v[edge->vert ? 1 : 0];
  if (vertex >= (uint32_t)bsp->numvertices) {
    return NULL;
  }
  return &bsp->vertices[vertex];
}

static void GL_Shadow_AddPointToBounds(const vec3_t point,
                                       vec3_t mins,
                                       vec3_t maxs) {
  for (int i = 0; i < 3; i++) {
    if (point[i] < mins[i]) {
      mins[i] = point[i];
    }
    if (point[i] > maxs[i]) {
      maxs[i] = point[i];
    }
  }
}

static void GL_Shadow_UseOpaqueProgram(const shadow_view_desc_t *view);

static void GL_Shadow_FlushPositions(void) {
  if (!tess.numverts) {
    return;
  }

  if (gl_shadow.current_view) {
    GL_Shadow_UseOpaqueProgram(gl_shadow.current_view);
    GL_Shadow_SetCullState(true, gl_shadow.current_view, false);
  }
  if (!gl_shadow.matrix_is_identity) {
    GL_ForceMatrix(gl_identity, gl_shadow.current_view_matrix);
    gl_shadow.matrix_is_identity = true;
  }

  GL_BindArrays(VA_OCCLUDE);
  GL_ArrayBits(GLA_VERTEX);
  GL_LoadUniforms();
  GL_LockArrays(tess.numverts);
  qglDrawArrays(GL_TRIANGLES, 0, tess.numverts);
  GL_UnlockArrays();
  c.trisDrawn += tess.numverts / 3;
  c.batchesDrawn++;
  tess.numverts = 0;
}

static void GL_Shadow_AddPosition(const vec3_t pos) {
  if (tess.numverts >= TESS_MAX_VERTICES) {
    GL_Shadow_FlushPositions();
  }
  VectorCopy(pos, tess.vertices + tess.numverts * 3);
  tess.numverts++;
}

static void GL_Shadow_AddTriangle(const vec3_t a, const vec3_t b,
                                  const vec3_t cpos) {
  if (tess.numverts + 3 > TESS_MAX_VERTICES) {
    GL_Shadow_FlushPositions();
  }
  GL_Shadow_AddPosition(a);
  GL_Shadow_AddPosition(b);
  GL_Shadow_AddPosition(cpos);
}

static void GL_Shadow_SetMomentUniforms(GLint filter_loc, GLint params_loc,
                                        const shadow_view_desc_t *view) {
  if (!view || view->storage_family != SHADOW_STORAGE_MOMENT) {
    return;
  }
  if (filter_loc >= 0) {
    qglUniform1i(filter_loc, (GLint)view->filter_family);
  }
  if (params_loc >= 0) {
    float near_z = 0.0f;
    float inv_range = 0.0f;
    GL_Shadow_ViewLinearDepthParams(view, &near_z, &inv_range);
    qglUniform4f(params_loc, GL_Shadow_EvsmExponent(), near_z, inv_range, 0.0f);
  }
}

static void GL_Shadow_UseOpaqueProgram(const shadow_view_desc_t *view) {
  bool moment = view->storage_family == SHADOW_STORAGE_MOMENT;
  GLuint program = moment ? gl_shadow.moment_program : gl_shadow.program;
  if (gl_shadow.active_program != program) {
    qglUseProgram(program);
    gls.current_program = 0;
    gl_shadow.active_program = program;
    if (moment) {
      GL_Shadow_SetMomentUniforms(gl_shadow.moment_filter_loc,
                                  gl_shadow.moment_params_loc, view);
    }
  }
}

static bool GL_Shadow_UseAlphaProgram(const shadow_view_desc_t *view) {
  bool moment = view->storage_family == SHADOW_STORAGE_MOMENT;
  GLuint program = moment ? gl_shadow.alpha_moment_program
                          : gl_shadow.alpha_program;
  if (!program) {
    return false;
  }
  if (gl_shadow.active_program != program) {
    qglUseProgram(program);
    gls.current_program = 0;
    gl_shadow.active_program = program;
    if (moment) {
      GL_Shadow_SetMomentUniforms(gl_shadow.alpha_moment_filter_loc,
                                  gl_shadow.alpha_moment_params_loc, view);
    }
    GLint diffuse_loc = moment ? gl_shadow.alpha_moment_diffuse_loc
                               : gl_shadow.alpha_diffuse_loc;
    if (diffuse_loc >= 0) {
      qglUniform1i(diffuse_loc, TMU_TEXTURE);
    }
    GLint cutout_loc = moment ? gl_shadow.alpha_moment_cutout_loc
                              : gl_shadow.alpha_cutout_loc;
    if (cutout_loc >= 0) {
      r_rend18_params_t r18;
      R_BlueNoise_GetParams(&r18);
      qglUniform4f(cutout_loc, r18.cutout_density, 0.0f, 0.0f, 0.0f);
    }
  }
  return true;
}

static void GL_Shadow_FlushAlpha(void) {
  if (!tess.numverts) {
    return;
  }

  GL_BindArrays(VA_SHADOW_ALPHA);
  GL_ArrayBits(GLA_VERTEX | GLA_TC);
  GL_LoadUniforms();
  GL_LockArrays(tess.numverts);
  qglDrawArrays(GL_TRIANGLES, 0, tess.numverts);
  GL_UnlockArrays();
  c.trisDrawn += tess.numverts / 3;
  c.batchesDrawn++;
  tess.numverts = 0;
}

static void GL_Shadow_AddAlphaPosition(const vec3_t pos, const vec2_t tc) {
  if (tess.numverts >= TESS_MAX_VERTICES) {
    GL_Shadow_FlushAlpha();
  }
  GLfloat *vertex = tess.vertices + tess.numverts * 5;
  VectorCopy(pos, vertex);
  vertex[3] = tc[0];
  vertex[4] = tc[1];
  tess.numverts++;
}

static void GL_Shadow_AddAlphaTriangle(const vec3_t a, const vec3_t b,
                                       const vec3_t cpos, const mface_t *face,
                                       const vec3_t texture_points[3]) {
  if (!face || !face->texinfo || !face->texinfo->image || !texture_points) {
    return;
  }

  const image_t *image = face->texinfo->image;
  if (image->width < 1 || image->height < 1) {
    return;
  }
  const int surf_flags = face->drawflags | face->texinfo->draw_flags;
  const float n64_scale = (surf_flags & SURF_N64_UV) ? 0.5f : 1.0f;
  const float inv_w = n64_scale / (float)image->width;
  const float inv_h = n64_scale / (float)image->height;
  const vec_t *positions[3] = { a, b, cpos };
  for (int i = 0; i < 3; i++) {
    vec2_t tc;
    tc[0] = (DotProduct(texture_points[i], face->texinfo->axis[0]) +
             face->texinfo->offset[0]) * inv_w;
    tc[1] = (DotProduct(texture_points[i], face->texinfo->axis[1]) +
             face->texinfo->offset[1]) * inv_h;
    GL_Shadow_AddAlphaPosition(positions[i], tc);
  }
}

static bool GL_Shadow_BeginAlphaFace(const mface_t *face,
                                     const shadow_view_desc_t *view) {
  if (!face || !face->texinfo || !face->texinfo->image ||
      !face->texinfo->image->texnum) {
    return false;
  }

  GL_Shadow_FlushPositions();
  if (!gl_shadow.matrix_is_identity) {
    GL_ForceMatrix(gl_identity, gl_shadow.current_view_matrix);
    gl_shadow.matrix_is_identity = true;
  }
  if (!GL_Shadow_UseAlphaProgram(view)) {
    return false;
  }
  GL_Shadow_SetCullState(false, view, false);
  GL_BindTexture(TMU_TEXTURE, face->texinfo->image->texnum);
  tess.numverts = 0;
  return true;
}

static void GL_Shadow_EndAlphaFace(const shadow_view_desc_t *view) {
  GL_Shadow_FlushAlpha();
  GL_Shadow_UseOpaqueProgram(view);
  GL_Shadow_SetCullState(true, view, false);
}

typedef struct {
  vec3_t origin;
  vec3_t axis[3];
  bool reflected;
} glShadowCasterTransform_t;

static void GL_Shadow_BuildCasterTransform(const entity_t *ent,
                                           glShadowCasterTransform_t *out) {
  memset(out, 0, sizeof(*out));
  VectorCopy(ent->origin, out->origin);
  if (VectorEmpty(ent->angles)) {
    VectorSet(out->axis[0], 1.0f, 0.0f, 0.0f);
    VectorSet(out->axis[1], 0.0f, 1.0f, 0.0f);
    VectorSet(out->axis[2], 0.0f, 0.0f, 1.0f);
  } else {
    AnglesToAxis(ent->angles, out->axis);
  }

  float scale_prod = 1.0f;
  for (int i = 0; i < 3; i++) {
    float scale = (isfinite(ent->scale[i]) && ent->scale[i] != 0.0f)
                      ? ent->scale[i]
                      : 1.0f;
    if (i == 1 && (ent->flags & RF_MIRRORMODEL)) {
      scale = -scale;
    }
    VectorScale(out->axis[i], scale, out->axis[i]);
    scale_prod *= scale;
  }
  out->reflected = scale_prod < 0.0f;
}

static void GL_Shadow_TransformToMatrix(const glShadowCasterTransform_t *t,
                                        mat4_t out) {
  out[0] = t->axis[0][0];
  out[4] = t->axis[1][0];
  out[8] = t->axis[2][0];
  out[12] = t->origin[0];

  out[1] = t->axis[0][1];
  out[5] = t->axis[1][1];
  out[9] = t->axis[2][1];
  out[13] = t->origin[1];

  out[2] = t->axis[0][2];
  out[6] = t->axis[1][2];
  out[10] = t->axis[2][2];
  out[14] = t->origin[2];

  out[3] = 0.0f;
  out[7] = 0.0f;
  out[11] = 0.0f;
  out[15] = 1.0f;
}

static void GL_Shadow_TransformCasterPoint(const glShadowCasterTransform_t *transform,
                                           const vec3_t local,
                                           vec3_t out) {
  VectorCopy(transform->origin, out);
  VectorMA(out, local[0], transform->axis[0], out);
  VectorMA(out, local[1], transform->axis[1], out);
  VectorMA(out, local[2], transform->axis[2], out);
}

static bool GL_Shadow_ResolveAliasFrames(const entity_t *ent,
                                         int numframes,
                                         unsigned *frame,
                                         unsigned *oldframe,
                                         float *backlerp,
                                         float *frontlerp) {
  if (!ent || numframes <= 0 || !frame || !oldframe || !backlerp ||
      !frontlerp) {
    return false;
  }

  unsigned new_frame = ent->frame;
  unsigned old_frame = ent->oldframe;
  if (glr.fd.extended) {
    new_frame %= (unsigned)numframes;
    old_frame %= (unsigned)numframes;
  } else {
    if (new_frame >= (unsigned)numframes) {
      new_frame = 0;
    }
    if (old_frame >= (unsigned)numframes) {
      old_frame = 0;
    }
  }

  float back = Q_clipf(ent->backlerp, 0.0f, 1.0f);
  if (back == 0.0f) {
    old_frame = new_frame;
  }

  *frame = new_frame;
  *oldframe = old_frame;
  *backlerp = back;
  *frontlerp = 1.0f - back;
  return true;
}

static void GL_Shadow_AliasVertexLocal(const model_t *model,
                                       const maliasvert_t *verts,
                                       int numverts,
                                       int vertex_index,
                                       unsigned frame,
                                       unsigned oldframe,
                                       float backlerp,
                                       float frontlerp,
                                       vec3_t out) {
  if (frame == oldframe) {
    const maliasframe_t *new_frame = &model->frames[frame];
    const maliasvert_t *vert = &verts[frame * numverts + vertex_index];
    out[0] = vert->pos[0] * new_frame->scale[0] + new_frame->translate[0];
    out[1] = vert->pos[1] * new_frame->scale[1] + new_frame->translate[1];
    out[2] = vert->pos[2] * new_frame->scale[2] + new_frame->translate[2];
    return;
  }

  const maliasframe_t *new_frame = &model->frames[frame];
  const maliasframe_t *old_frame = &model->frames[oldframe];
  const maliasvert_t *new_vert = &verts[frame * numverts + vertex_index];
  const maliasvert_t *old_vert = &verts[oldframe * numverts + vertex_index];
  out[0] = (old_vert->pos[0] * old_frame->scale[0] + old_frame->translate[0]) * backlerp +
           (new_vert->pos[0] * new_frame->scale[0] + new_frame->translate[0]) * frontlerp;
  out[1] = (old_vert->pos[1] * old_frame->scale[1] + old_frame->translate[1]) * backlerp +
           (new_vert->pos[1] * new_frame->scale[1] + new_frame->translate[1]) * frontlerp;
  out[2] = (old_vert->pos[2] * old_frame->scale[2] + old_frame->translate[2]) * backlerp +
           (new_vert->pos[2] * new_frame->scale[2] + new_frame->translate[2]) * frontlerp;
}

#if USE_MD5
static void GL_Shadow_MD5VertexLocal(const md5_vertex_t *vert,
                                     const md5_weight_t *weights,
                                     const uint8_t *jointnums,
                                     const md5_joint_t *skeleton,
                                     vec3_t out) {
  VectorClear(out);
  for (int i = 0; i < vert->count; i++) {
    const md5_weight_t *weight = &weights[vert->start + i];
    const md5_joint_t *joint = &skeleton[jointnums[vert->start + i]];
    vec3_t rotated;
    vec3_t weighted;
    VectorRotate(weight->pos, joint->axis, rotated);
    VectorMA(joint->pos, joint->scale, rotated, weighted);
    VectorMA(out, weight->bias, weighted, out);
  }
}

static const md5_joint_t *GL_Shadow_LerpSkeleton(const md5_model_t *model,
                                                 unsigned oldframe,
                                                 unsigned frame,
                                                 float backlerp,
                                                 float frontlerp,
                                                 md5_joint_t *scratch) {
  if (!model || !scratch || !model->skeleton_frames ||
      model->num_joints <= 0 || model->num_frames <= 0) {
    return NULL;
  }

  unsigned old_skel_frame = oldframe % (unsigned)model->num_frames;
  unsigned new_skel_frame = frame % (unsigned)model->num_frames;
  if (old_skel_frame == new_skel_frame) {
    return &model->skeleton_frames[new_skel_frame * model->num_joints];
  }

  const md5_joint_t *old_skel =
      &model->skeleton_frames[old_skel_frame * model->num_joints];
  const md5_joint_t *new_skel =
      &model->skeleton_frames[new_skel_frame * model->num_joints];
  for (int i = 0; i < model->num_joints; i++) {
    scratch[i].scale = new_skel[i].scale;
    LerpVector2(old_skel[i].pos, new_skel[i].pos, backlerp, frontlerp,
                scratch[i].pos);
    Quat_SLerp(old_skel[i].orient, new_skel[i].orient, backlerp, frontlerp,
               scratch[i].orient);
    Quat_ToAxis(scratch[i].orient, scratch[i].axis);
  }
  return scratch;
}

static const glJoint_t *GL_Shadow_ResolveCachedMd5Joints(
    int caster_index,
    const md5_model_t *skel_model,
    unsigned oldframe,
    unsigned frame,
    float backlerp,
    float frontlerp,
    glJoint_t *fallback_joints) {
  const int num_joints = skel_model->num_joints;
  if (caster_index >= 0 &&
      (size_t)caster_index < gl_shadow.md5_cache_capacity &&
      gl_shadow.md5_cache && gl_shadow.md5_joints) {
    const glShadowMd5Cache_t *entry = &gl_shadow.md5_cache[caster_index];
    if (entry->stamp == gl_shadow.md5_cache_stamp &&
        entry->skel_model == skel_model &&
        entry->num_joints == num_joints &&
        (size_t)entry->joint_offset + (size_t)num_joints <=
            gl_shadow.md5_joints_count) {
      return &gl_shadow.md5_joints[entry->joint_offset];
    }
  }

  static md5_joint_t scratch[MD5_MAX_JOINTS];
  const md5_joint_t *skeleton = GL_Shadow_LerpSkeleton(
      skel_model, oldframe, frame, backlerp, frontlerp, scratch);
  if (!skeleton) {
    return NULL;
  }

  glJoint_t *dst = fallback_joints;
  if (caster_index >= 0) {
    size_t needed_cache = (size_t)caster_index + 1u;
    if (needed_cache > gl_shadow.md5_cache_capacity) {
      size_t new_cap = gl_shadow.md5_cache_capacity
          ? gl_shadow.md5_cache_capacity
          : 64u;
      while (new_cap < needed_cache) {
        if (new_cap > SIZE_MAX / 2u) {
          new_cap = needed_cache;
          break;
        }
        new_cap <<= 1;
      }
      glShadowMd5Cache_t *grown = Z_ReallocArray(
          gl_shadow.md5_cache, new_cap, sizeof(*grown), TAG_RENDERER);
      if (grown) {
        memset(grown + gl_shadow.md5_cache_capacity, 0,
               (new_cap - gl_shadow.md5_cache_capacity) * sizeof(*grown));
        gl_shadow.md5_cache = grown;
        gl_shadow.md5_cache_capacity = new_cap;
      }
    }

    size_t needed_joints = gl_shadow.md5_joints_count + (size_t)num_joints;
    if (needed_joints > gl_shadow.md5_joints_capacity) {
      size_t new_cap = gl_shadow.md5_joints_capacity
          ? gl_shadow.md5_joints_capacity
          : 512u;
      while (new_cap < needed_joints) {
        if (new_cap > SIZE_MAX / 2u) {
          new_cap = needed_joints;
          break;
        }
        new_cap <<= 1;
      }
      glJoint_t *grown = Z_ReallocArray(
          gl_shadow.md5_joints, new_cap, sizeof(*grown), TAG_RENDERER);
      if (grown) {
        gl_shadow.md5_joints = grown;
        gl_shadow.md5_joints_capacity = new_cap;
      }
    }

    if (gl_shadow.md5_cache &&
        (size_t)caster_index < gl_shadow.md5_cache_capacity &&
        gl_shadow.md5_joints &&
        needed_joints <= gl_shadow.md5_joints_capacity &&
        gl_shadow.md5_joints_count <= UINT32_MAX) {
      uint32_t offset = (uint32_t)gl_shadow.md5_joints_count;
      dst = &gl_shadow.md5_joints[offset];
      gl_shadow.md5_joints_count = needed_joints;
      gl_shadow.md5_cache[caster_index] = (glShadowMd5Cache_t){
          .stamp = gl_shadow.md5_cache_stamp,
          .joint_offset = offset,
          .num_joints = num_joints,
          .skel_model = skel_model,
      };
    }
  }

  for (int i = 0; i < num_joints; i++) {
    const md5_joint_t *in = &skeleton[i];
    glJoint_t *out = &dst[i];
    VectorCopy(in->pos, out->pos);
    out->pos[3] = in->scale;
    VectorCopy(in->axis[0], out->axis[0]);
    out->axis[0][3] = 0.0f;
    VectorCopy(in->axis[1], out->axis[1]);
    out->axis[1][3] = 0.0f;
    VectorCopy(in->axis[2], out->axis[2]);
    out->axis[2][3] = 0.0f;
  }
  return dst;
}

static bool GL_Shadow_DrawSkeletalCasterGpu(int caster_index,
                                            const entity_t *ent,
                                            const model_t *alias_model,
                                            const glShadowCasterTransform_t *transform,
                                            const shadow_view_desc_t *view,
                                            const mat4_t view_matrix,
                                            unsigned frame,
                                            unsigned oldframe,
                                            float backlerp,
                                            float frontlerp) {
  const md5_model_t *skel_model = alias_model->skeleton;
  if (!skel_model || !skel_model->meshes || skel_model->num_joints <= 0 ||
      skel_model->num_joints > MD5_MAX_JOINTS || skel_model->num_frames <= 0 ||
      !alias_model->buffers[0] || !alias_model->buffers[1]) {
    return false;
  }
  if (!gl_md5_use || !gl_md5_use->integer) {
    return false;
  }
  if (!(ent->flags & RF_NO_LOD) && gl_md5_distance &&
      gl_md5_distance->value > 0.0f &&
      Distance(ent->origin, glr.fd.vieworg) > gl_md5_distance->value) {
    return false;
  }

  const bool moment = view->storage_family == SHADOW_STORAGE_MOMENT;
  if (!GL_Shadow_CreateMd5Program(moment)) {
    return false;
  }
  GLuint prog = moment ? gl_shadow.md5_moment_program : gl_shadow.md5_program;
  if (!prog) {
    return false;
  }

  static glJoint_t fallback_joints[MD5_MAX_JOINTS];
  const glJoint_t *joints = GL_Shadow_ResolveCachedMd5Joints(
      caster_index, skel_model, oldframe, frame, backlerp, frontlerp,
      fallback_joints);
  if (!joints) {
    return false;
  }

  GL_Shadow_FlushPositions();

  GL_RingUploadUniform(UBO_SKELETON, gl_static.skeleton_buffer, joints,
                       (GLsizeiptr)(sizeof(glJoint_t) * skel_model->num_joints),
                       (GLsizeiptr)(sizeof(glJoint_t) * MD5_MAX_JOINTS));

  mat4_t model_mat;
  GL_Shadow_TransformToMatrix(transform, model_mat);
  GL_ForceMatrix(model_mat, view_matrix);
  gl_shadow.matrix_is_identity = false;
  GL_LoadUniforms();

  GL_BindArrays(VA_NONE);
  GL_BindBuffer(GL_ARRAY_BUFFER, alias_model->buffers[0]);
  GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, alias_model->buffers[1]);
  GL_ArrayBits(BIT(VERT_ATTR_MESH_VERT));

  if (gl_shadow.active_program != prog) {
    qglUseProgram(prog);
    gls.current_program = 0;
    gl_shadow.active_program = prog;
    if (moment) {
      GL_Shadow_SetMomentUniforms(gl_shadow.md5_moment_filter_loc,
                                  gl_shadow.md5_moment_params_loc, view);
    }
  }
  GL_Shadow_SetCullState(true, view, transform->reflected);

  const bool use_ssbo = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
  if (!use_ssbo) {
    GL_ActiveTexture(TMU_SKEL_WEIGHTS);
    qglBindTexture(GL_TEXTURE_BUFFER, gl_static.skeleton_tex[0]);
    qglTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, alias_model->buffers[0]);

    GL_ActiveTexture(TMU_SKEL_JOINTNUMS);
    qglBindTexture(GL_TEXTURE_BUFFER, gl_static.skeleton_tex[1]);
    qglTexBuffer(GL_TEXTURE_BUFFER, GL_R8UI, alias_model->buffers[0]);
  }
  for (int mesh_index = 0; mesh_index < skel_model->num_meshes; mesh_index++) {
    if ((mesh_index < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(mesh_index))) ||
        (mesh_index < 16 && (ent->hidden_mesh_mask & (1u << mesh_index)))) {
      continue;
    }
    const md5_mesh_t *mesh = &skel_model->meshes[mesh_index];
    if (mesh->num_indices < 3 || mesh->num_verts <= 0) {
      continue;
    }
    if (use_ssbo) {
      qglBindBufferRange(GL_SHADER_STORAGE_BUFFER, SSBO_WEIGHTS,
                         alias_model->buffers[0], (uintptr_t)mesh->weights,
                         mesh->num_weights * sizeof(mesh->weights[0]));
      qglBindBufferRange(GL_SHADER_STORAGE_BUFFER, SSBO_JOINTNUMS,
                         alias_model->buffers[0], (uintptr_t)mesh->jointnums,
                         Q_ALIGN(mesh->num_weights, sizeof(uint32_t)));
    } else {
      gls.u_block.mesh.weight_ofs =
          (GLuint)((uintptr_t)mesh->weights / sizeof(mesh->weights[0]));
      gls.u_block.mesh.jointnum_ofs = (GLuint)(uintptr_t)mesh->jointnums;
      gls.u_block_dirty = true;
      GL_LoadUniforms();
    }

    uintptr_t base = (uintptr_t)mesh->vertices;
    qglVertexAttribIPointer(VERT_ATTR_MESH_VERT, 2, GL_UNSIGNED_SHORT,
                            sizeof(mesh->vertices[0]),
                            VBO_OFS(base + sizeof(vec3_t)));
    qglDrawElements(GL_TRIANGLES, mesh->num_indices, GL_UNSIGNED_SHORT,
                    mesh->indices);
    c.trisDrawn += mesh->num_indices / 3;
    c.batchesDrawn++;
  }

  return true;
}

static bool GL_Shadow_DrawSkeletalCasterCpu(const entity_t *ent,
                                            const model_t *alias_model,
                                            const glShadowCasterTransform_t *transform,
                                            unsigned frame,
                                            unsigned oldframe,
                                            float backlerp,
                                            float frontlerp) {
  const md5_model_t *skel_model = alias_model->skeleton;
  if (!skel_model || !skel_model->meshes || skel_model->num_joints <= 0 ||
      skel_model->num_joints > MD5_MAX_JOINTS || skel_model->num_frames <= 0) {
    return false;
  }
  if (!gl_md5_use || !gl_md5_use->integer) {
    return false;
  }
  if (!(ent->flags & RF_NO_LOD) && gl_md5_distance &&
      gl_md5_distance->value > 0.0f &&
      Distance(ent->origin, glr.fd.vieworg) > gl_md5_distance->value) {
    return false;
  }

  static md5_joint_t scratch[MD5_MAX_JOINTS];
  const md5_joint_t *skeleton =
      GL_Shadow_LerpSkeleton(skel_model, oldframe, frame, backlerp, frontlerp,
                             scratch);
  if (!skeleton) {
    return false;
  }

  for (int mesh_index = 0; mesh_index < skel_model->num_meshes; mesh_index++) {
    if ((mesh_index < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(mesh_index))) ||
        (mesh_index < 16 && (ent->hidden_mesh_mask & (1u << mesh_index)))) {
      continue;
    }
    const md5_mesh_t *mesh = &skel_model->meshes[mesh_index];
    if (!mesh->vertices || !mesh->indices || !mesh->weights ||
        !mesh->jointnums || mesh->num_indices < 3) {
      continue;
    }
    const md5_vertex_t *vertices = mesh->vertices;
    const md5_weight_t *weights = mesh->weights;
    const uint8_t *jointnums = mesh->jointnums;
    const uint16_t *indices = mesh->indices;
    vec3_t *skinned = GL_Shadow_EnsureCasterVerts(mesh->num_verts);
    if (skinned) {
      for (int v = 0; v < mesh->num_verts; v++) {
        vec3_t local;
        GL_Shadow_MD5VertexLocal(&vertices[v], weights, jointnums, skeleton,
                                 local);
        GL_Shadow_TransformCasterPoint(transform, local, skinned[v]);
      }
      for (int tri = 0; tri + 2 < mesh->num_indices; tri += 3) {
        int i0 = indices[tri + 0];
        int i1 = indices[tri + 1];
        int i2 = indices[tri + 2];
        if (i0 < 0 || i0 >= mesh->num_verts || i1 < 0 ||
            i1 >= mesh->num_verts || i2 < 0 || i2 >= mesh->num_verts) {
          continue;
        }
        if (transform->reflected) {
          GL_Shadow_AddTriangle(skinned[i0], skinned[i2], skinned[i1]);
        } else {
          GL_Shadow_AddTriangle(skinned[i0], skinned[i1], skinned[i2]);
        }
      }
    } else {
      for (int tri = 0; tri + 2 < mesh->num_indices; tri += 3) {
        vec3_t world[3];
        bool valid = true;
        for (int corner = 0; corner < 3; corner++) {
          int vertex_index = indices[tri + corner];
          if (vertex_index < 0 || vertex_index >= mesh->num_verts) {
            valid = false;
            break;
          }
          vec3_t local;
          GL_Shadow_MD5VertexLocal(&vertices[vertex_index], weights, jointnums,
                                   skeleton, local);
          GL_Shadow_TransformCasterPoint(transform, local, world[corner]);
        }
        if (valid) {
          if (transform->reflected) {
            GL_Shadow_AddTriangle(world[0], world[2], world[1]);
          } else {
            GL_Shadow_AddTriangle(world[0], world[1], world[2]);
          }
        }
      }
    }
  }
  return true;
}
#endif

static bool GL_Shadow_DrawAliasCasterGpu(const model_t *model,
                                         const glShadowCasterTransform_t *transform,
                                         const shadow_view_desc_t *view,
                                         const mat4_t view_matrix,
                                         unsigned frame,
                                         unsigned oldframe,
                                         float backlerp,
                                         float frontlerp,
                                         uint16_t hidden_mesh_mask) {
  if (model->md2_deferred) {
    MOD_EnsureMD2Loaded((model_t *)model);
  }
  GLuint vb = model->md2_buffers[0] ? model->md2_buffers[0] : model->buffers[0];
  GLuint ib = model->md2_buffers[1] ? model->md2_buffers[1] : model->buffers[1];
  if (!vb || !ib) {
    return false;
  }

  const bool moment = view->storage_family == SHADOW_STORAGE_MOMENT;
  if (!GL_Shadow_CreateMd2Program(moment)) {
    return false;
  }
  GLuint prog = moment ? gl_shadow.md2_moment_program : gl_shadow.md2_program;
  if (!prog) {
    return false;
  }

  GL_Shadow_FlushPositions();

  const maliasframe_t *new_frame = &model->frames[frame];
  const maliasframe_t *old_frame = &model->frames[oldframe];
  if (frame == oldframe) {
    VectorClear(gls.u_block.mesh.oldscale);
    VectorCopy(new_frame->scale, gls.u_block.mesh.newscale);
    VectorCopy(new_frame->translate, gls.u_block.mesh.translate);
  } else {
    VectorScale(old_frame->scale, backlerp, gls.u_block.mesh.oldscale);
    VectorScale(new_frame->scale, frontlerp, gls.u_block.mesh.newscale);
    LerpVector2(old_frame->translate, new_frame->translate, backlerp, frontlerp,
                gls.u_block.mesh.translate);
  }
  gls.u_block_dirty = true;

  mat4_t model_mat;
  GL_Shadow_TransformToMatrix(transform, model_mat);
  GL_ForceMatrix(model_mat, view_matrix);
  gl_shadow.matrix_is_identity = false;
  GL_LoadUniforms();

  GL_BindArrays(VA_NONE);
  GL_BindBuffer(GL_ARRAY_BUFFER, vb);
  GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib);
  GL_ArrayBits(BIT(VERT_ATTR_MESH_NEW_POS) | BIT(VERT_ATTR_MESH_OLD_POS));

  if (gl_shadow.active_program != prog) {
    qglUseProgram(prog);
    gls.current_program = 0;
    gl_shadow.active_program = prog;
    if (moment) {
      GL_Shadow_SetMomentUniforms(gl_shadow.md2_moment_filter_loc,
                                  gl_shadow.md2_moment_params_loc, view);
    }
  }
  GL_Shadow_SetCullState(true, view, transform->reflected);

  if (model->md2_deferred) {
    MOD_EnsureMD2Loaded((model_t *)model);
  }
  for (int mesh_index = 0; mesh_index < model->nummeshes; mesh_index++) {
    if (mesh_index < 16 && (hidden_mesh_mask & (1u << mesh_index))) {
      continue;
    }
    const maliasmesh_t *mesh = &model->meshes[mesh_index];
    if (mesh->numindices < 3 || mesh->numverts <= 0) {
      continue;
    }
    uintptr_t base = (uintptr_t)mesh->verts;
    uintptr_t new_ofs = base + (uintptr_t)frame * (uintptr_t)mesh->numverts *
                                   sizeof(mesh->verts[0]);
    uintptr_t old_ofs =
        (frame == oldframe)
            ? new_ofs
            : (base + (uintptr_t)oldframe * (uintptr_t)mesh->numverts *
                          sizeof(mesh->verts[0]));
    qglVertexAttribIPointer(VERT_ATTR_MESH_NEW_POS, 4, GL_SHORT, 0,
                            VBO_OFS(new_ofs));
    qglVertexAttribIPointer(VERT_ATTR_MESH_OLD_POS, 4, GL_SHORT, 0,
                            VBO_OFS(old_ofs));
    qglDrawElements(GL_TRIANGLES, mesh->numindices, GL_UNSIGNED_SHORT,
                    mesh->indices);
    c.trisDrawn += mesh->numindices / 3;
    c.batchesDrawn++;
  }

  return true;
}

static bool GL_Shadow_DrawAliasCaster(int caster_index,
                                      const shadow_caster_t *caster,
                                      const shadow_view_desc_t *view,
                                      const mat4_t view_matrix) {
  const entity_t *ent = &caster->entity;
  const model_t *model = MOD_ForHandle(caster->model);
  if (!model || model->type != MOD_ALIAS || !model->frames ||
      model->numframes <= 0) {
    return false;
  }

  unsigned frame = 0;
  unsigned oldframe = 0;
  float backlerp = 0.0f;
  float frontlerp = 1.0f;
  if (!GL_Shadow_ResolveAliasFrames(ent, model->numframes, &frame, &oldframe,
                                    &backlerp, &frontlerp)) {
    return false;
  }

  glShadowCasterTransform_t transform;
  GL_Shadow_BuildCasterTransform(ent, &transform);

  if (model->buffers[0] && model->buffers[1]) {
#if USE_MD5
    if (model->skeleton &&
        GL_Shadow_DrawSkeletalCasterGpu(caster_index, ent, model, &transform,
                                        view, view_matrix, frame, oldframe,
                                        backlerp, frontlerp)) {
      return true;
    }
#else
    (void)caster_index;
#endif
    return GL_Shadow_DrawAliasCasterGpu(model, &transform, view, view_matrix,
                                        frame, oldframe, backlerp, frontlerp,
                                        (uint16_t)(ent->hidden_mesh_mask | ent->subobj_hide_mask));
  }

  // Non-VBO client-VA path (gl_static.use_gpu_lerp == false): mesh->verts and
  // mesh->indices reside directly in CPU RAM.
#if USE_MD5
  if (model->skeleton &&
      GL_Shadow_DrawSkeletalCasterCpu(ent, model, &transform, frame, oldframe,
                                      backlerp, frontlerp)) {
    return true;
  }
#endif

  if (model->md2_deferred) {
    MOD_EnsureMD2Loaded((model_t *)model);
  }
  for (int mesh_index = 0; mesh_index < model->nummeshes; mesh_index++) {
    if ((mesh_index < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(mesh_index))) ||
        (mesh_index < 16 && (ent->hidden_mesh_mask & (1u << mesh_index)))) {
      continue;
    }
    const maliasmesh_t *mesh = &model->meshes[mesh_index];
    if (!mesh->verts || !mesh->indices || mesh->numindices < 3 ||
        mesh->numverts <= 0) {
      continue;
    }
    const maliasvert_t *verts = mesh->verts;
    const uint16_t *indices = mesh->indices;
    vec3_t *transformed = GL_Shadow_EnsureCasterVerts(mesh->numverts);
    if (transformed) {
      for (int v = 0; v < mesh->numverts; v++) {
        vec3_t local;
        GL_Shadow_AliasVertexLocal(model, verts, mesh->numverts, v, frame,
                                   oldframe, backlerp, frontlerp, local);
        GL_Shadow_TransformCasterPoint(&transform, local, transformed[v]);
      }
      for (int tri = 0; tri + 2 < mesh->numindices; tri += 3) {
        int i0 = indices[tri + 0];
        int i1 = indices[tri + 1];
        int i2 = indices[tri + 2];
        if (i0 < 0 || i0 >= mesh->numverts || i1 < 0 || i1 >= mesh->numverts ||
            i2 < 0 || i2 >= mesh->numverts) {
          continue;
        }
        if (transform.reflected) {
          GL_Shadow_AddTriangle(transformed[i0], transformed[i2], transformed[i1]);
        } else {
          GL_Shadow_AddTriangle(transformed[i0], transformed[i1], transformed[i2]);
        }
      }
    } else {
      for (int tri = 0; tri + 2 < mesh->numindices; tri += 3) {
        vec3_t world[3];
        bool valid = true;
        for (int corner = 0; corner < 3; corner++) {
          int vertex_index = indices[tri + corner];
          if (vertex_index < 0 || vertex_index >= mesh->numverts) {
            valid = false;
            break;
          }
          vec3_t local;
          GL_Shadow_AliasVertexLocal(model, verts, mesh->numverts, vertex_index,
                                     frame, oldframe, backlerp, frontlerp,
                                     local);
          GL_Shadow_TransformCasterPoint(&transform, local, world[corner]);
        }
        if (valid) {
          if (transform.reflected) {
            GL_Shadow_AddTriangle(world[0], world[2], world[1]);
          } else {
            GL_Shadow_AddTriangle(world[0], world[1], world[2]);
          }
        }
      }
    }
  }
  return true;
}

static void GL_Shadow_FlushWorldGpuBatches(const shadow_view_desc_t *view,
                                          bool reflected) {
  if (gl_shadow.opaque_indices_count > 0) {
    GL_BindArrays(VA_3D);
    GL_ArrayBits(GLA_VERTEX);
    GL_LoadUniforms();
    GL_Shadow_UseOpaqueProgram(view);
    GL_Shadow_SetCullState(true, view, reflected);

    size_t offset = 0;
    while (offset < gl_shadow.opaque_indices_count) {
      size_t chunk = min(gl_shadow.opaque_indices_count - offset,
                         (size_t)GL_SHADOW_INDEX_DRAW_CHUNK);
      GL_DrawWorldIndexSlice(gl_shadow.opaque_indices + offset, (GLsizei)chunk);
      offset += chunk;
    }
    gl_shadow.opaque_indices_count = 0;
  }

  if (gl_shadow.alpha_faces_count > 0) {
    // Insertion sort cutout faces by texnum so each unique cutout texture
    // issues a single indexed batch with zero redundant shader switches.
    for (size_t i = 1; i < gl_shadow.alpha_faces_count; i++) {
      glShadowAlphaFace_t key = gl_shadow.alpha_faces[i];
      size_t j = i;
      while (j > 0 && gl_shadow.alpha_faces[j - 1].texnum > key.texnum) {
        gl_shadow.alpha_faces[j] = gl_shadow.alpha_faces[j - 1];
        j--;
      }
      gl_shadow.alpha_faces[j] = key;
    }

    if (GL_Shadow_UseAlphaProgram(view)) {
      GL_BindArrays(VA_3D);
      GL_ArrayBits(GLA_VERTEX | GLA_TC);
      GL_LoadUniforms();
      GL_Shadow_SetCullState(false, view, false);

      size_t i = 0;
      while (i < gl_shadow.alpha_faces_count) {
        GLuint texnum = gl_shadow.alpha_faces[i].texnum;
        size_t total_indices = 0;
        size_t run_end = i;
        while (run_end < gl_shadow.alpha_faces_count &&
               gl_shadow.alpha_faces[run_end].texnum == texnum) {
          const mface_t *face = gl_shadow.alpha_faces[run_end].face;
          total_indices += (size_t)(face->numsurfedges - 2) * 3u;
          run_end++;
        }

        if (total_indices > 0 &&
            GL_Shadow_EnsureIndexBuffer(&gl_shadow.alpha_indices,
                                        &gl_shadow.alpha_indices_capacity,
                                        total_indices)) {
          size_t dst_ofs = 0;
          for (size_t k = i; k < run_end; k++) {
            const mface_t *face = gl_shadow.alpha_faces[k].face;
            size_t count = (size_t)(face->numsurfedges - 2) * 3u;
            if ((size_t)face->firstindex + count <= gl_static.world.num_indices) {
              memcpy(gl_shadow.alpha_indices + dst_ofs,
                     gl_static.world.indices + face->firstindex,
                     count * sizeof(glIndex_t));
              dst_ofs += count;
            }
          }
          if (dst_ofs > 0) {
            GL_BindTexture(TMU_TEXTURE, texnum);
            size_t offset = 0;
            while (offset < dst_ofs) {
              size_t chunk = min(dst_ofs - offset,
                                 (size_t)GL_SHADOW_INDEX_DRAW_CHUNK);
              GL_DrawWorldIndexSlice(gl_shadow.alpha_indices + offset,
                                     (GLsizei)chunk);
              offset += chunk;
            }
          }
        }
        i = run_end;
      }

      GL_Shadow_UseOpaqueProgram(view);
      GL_Shadow_SetCullState(true, view, false);
    }
    gl_shadow.alpha_faces_count = 0;
  }
}

static bool GL_Shadow_CanUseWorldGpu(void) {
  return (!gl_shadow_gpu_casters || gl_shadow_gpu_casters->integer != 0) &&
         !gl_static.world.vertices && gl_static.world.buffer &&
         gl_static.world.indices && gl_static.world.num_indices > 0;
}

static void GL_Shadow_QueueWorldFaceGpu(const mface_t *face) {
  if (!face || face->numsurfedges < 3) {
    return;
  }
  const size_t num_indices = (size_t)(face->numsurfedges - 2) * 3u;
  if ((size_t)face->firstindex + num_indices > gl_static.world.num_indices) {
    return;
  }
  if (face->texinfo &&
      ((face->drawflags | face->texinfo->draw_flags) & SURF_ALPHATEST) &&
      face->texinfo->image && face->texinfo->image->texnum) {
    if (GL_Shadow_EnsureAlphaFaces(gl_shadow.alpha_faces_count + 1u)) {
      glShadowAlphaFace_t *entry =
          &gl_shadow.alpha_faces[gl_shadow.alpha_faces_count++];
      entry->texnum = face->texinfo->image->texnum;
      entry->face = face;
      return;
    }
  }
  if (GL_Shadow_EnsureIndexBuffer(&gl_shadow.opaque_indices,
                                  &gl_shadow.opaque_indices_capacity,
                                  gl_shadow.opaque_indices_count + num_indices)) {
    memcpy(gl_shadow.opaque_indices + gl_shadow.opaque_indices_count,
           gl_static.world.indices + face->firstindex,
           num_indices * sizeof(glIndex_t));
    gl_shadow.opaque_indices_count += num_indices;
  }
}

static bool GL_Shadow_DrawBspCaster(const shadow_caster_t *caster,
                                    const shadow_view_desc_t *view,
                                    const mat4_t view_matrix) {
  const entity_t *ent = &caster->entity;
  const bsp_t *bsp = gl_static.world.cache;
  if (!bsp || !bsp->models || !bsp->faces || !bsp->vertices ||
      !bsp->edges || !(ent->model & BIT(31))) {
    return false;
  }

  int model_index = ~ent->model;
  if (model_index < 1 || model_index >= bsp->nummodels) {
    return false;
  }

  const mmodel_t *model = &bsp->models[model_index];
  if (!model->firstface || model->numfaces <= 0) {
    return true;
  }

  glShadowCasterTransform_t transform;
  GL_Shadow_BuildCasterTransform(ent, &transform);

  const bool skip_sky = (view && view->view_type == SHADOW_VIEW_SUN_CASCADE);

  if (GL_Shadow_CanUseWorldGpu()) {
    GL_Shadow_FlushPositions();
    gl_shadow.opaque_indices_count = 0;
    gl_shadow.alpha_faces_count = 0;
    bool has_cpu_sky = false;

    for (int i = 0; i < model->numfaces; i++) {
      const mface_t *face = &model->firstface[i];
      int flags = face->drawflags | (face->texinfo ? face->texinfo->draw_flags : 0);
      const kmq2_skin_script_t *sc = (face->texinfo && face->texinfo->kmq2_script)
                                   ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
      if (!face->firstsurfedge || face->numsurfedges < 3 ||
          (sc && sc->noshadow) ||
          (flags & (SURF_NODRAW | SURF_TRANS_MASK)) ||
          (skip_sky && (flags & SURF_SKY))) {
        continue;
      }
      if ((flags & SURF_SKY) && !gl_static.use_cubemaps) {
        has_cpu_sky = true;
        continue;
      }
      GL_Shadow_QueueWorldFaceGpu(face);
    }

    if (gl_shadow.opaque_indices_count > 0 || gl_shadow.alpha_faces_count > 0) {
      mat4_t model_mat;
      GL_Shadow_TransformToMatrix(&transform, model_mat);
      GL_ForceMatrix(model_mat, view_matrix);
      gl_shadow.matrix_is_identity = false;
      GL_Shadow_FlushWorldGpuBatches(view, transform.reflected);
    }
    if (!has_cpu_sky) {
      return true;
    }
    for (int i = 0; i < model->numfaces; i++) {
      const mface_t *face = &model->firstface[i];
      int flags = face->drawflags | (face->texinfo ? face->texinfo->c.flags : 0);
      if (!face->firstsurfedge || face->numsurfedges < 3 ||
          !(flags & SURF_SKY) || (flags & (SURF_NODRAW | SURF_TRANS_MASK))) {
        continue;
      }
      const mvertex_t *v0 = GL_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[0]);
      if (!v0) {
        continue;
      }
      for (int j = 1; j < face->numsurfedges - 1; j++) {
        const mvertex_t *v1 = GL_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[j]);
        const mvertex_t *v2 = GL_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[j + 1]);
        if (!v1 || !v2) {
          continue;
        }
        vec3_t p0, p1, p2;
        GL_Shadow_TransformCasterPoint(&transform, v0->point, p0);
        GL_Shadow_TransformCasterPoint(&transform, v1->point, p1);
        GL_Shadow_TransformCasterPoint(&transform, v2->point, p2);
        GL_Shadow_AddTriangle(p0, p1, p2);
      }
    }
    return true;
  }

  for (int i = 0; i < model->numfaces; i++) {
    const mface_t *face = &model->firstface[i];
    int flags = face->drawflags | (face->texinfo ? face->texinfo->draw_flags : 0);
    const kmq2_skin_script_t *sc = (face->texinfo && face->texinfo->kmq2_script)
                                 ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
    if (!face->firstsurfedge || face->numsurfedges < 3 ||
        (sc && sc->noshadow) ||
        (flags & (SURF_NODRAW | SURF_TRANS_MASK)) ||
        (skip_sky && (flags & SURF_SKY))) {
      continue;
    }

    const mvertex_t *v0 = GL_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[0]);
    if (!v0) {
      continue;
    }
    const bool alpha_test = (flags & SURF_ALPHATEST) != 0;
    if (alpha_test && GL_Shadow_BeginAlphaFace(face, view)) {
      for (int j = 1; j < face->numsurfedges - 1; j++) {
        const mvertex_t *v1 = GL_Shadow_SurfEdgeVertex(bsp,
                                                       &face->firstsurfedge[j]);
        const mvertex_t *v2 = GL_Shadow_SurfEdgeVertex(bsp,
                                                       &face->firstsurfedge[j + 1]);
        if (!v1 || !v2) {
          continue;
        }
        vec3_t p0, p1, p2;
        GL_Shadow_TransformCasterPoint(&transform, v0->point, p0);
        GL_Shadow_TransformCasterPoint(&transform, v1->point, p1);
        GL_Shadow_TransformCasterPoint(&transform, v2->point, p2);
        vec3_t texture_points[3];
        VectorCopy(v0->point, texture_points[0]);
        VectorCopy(v1->point, texture_points[1]);
        VectorCopy(v2->point, texture_points[2]);
        GL_Shadow_AddAlphaTriangle(p0, p1, p2, face, texture_points);
      }
      GL_Shadow_EndAlphaFace(view);
      continue;
    }
    for (int j = 1; j < face->numsurfedges - 1; j++) {
      const mvertex_t *v1 = GL_Shadow_SurfEdgeVertex(bsp,
                                                     &face->firstsurfedge[j]);
      const mvertex_t *v2 = GL_Shadow_SurfEdgeVertex(bsp,
                                                     &face->firstsurfedge[j + 1]);
      if (!v1 || !v2) {
        continue;
      }
      vec3_t p0, p1, p2;
      GL_Shadow_TransformCasterPoint(&transform, v0->point, p0);
      GL_Shadow_TransformCasterPoint(&transform, v1->point, p1);
      GL_Shadow_TransformCasterPoint(&transform, v2->point, p2);
      if (transform.reflected) {
        GL_Shadow_AddTriangle(p0, p2, p1);
      } else {
        GL_Shadow_AddTriangle(p0, p1, p2);
      }
    }
  }
  return true;
}

static bool GL_Shadow_DrawBoundsCaster(const shadow_caster_t *caster) {
  if (!caster || !(caster->flags & RF_CASTSHADOW)) {
    return false;
  }

  const vec_t *mins = caster->bounds[0];
  const vec_t *maxs = caster->bounds[1];
  if (maxs[0] <= mins[0] || maxs[1] <= mins[1] || maxs[2] <= mins[2]) {
    return false;
  }

  vec3_t corners[8];
  for (int i = 0; i < 8; i++) {
    VectorSet(corners[i],
              (i & 1) ? maxs[0] : mins[0],
              (i & 2) ? maxs[1] : mins[1],
              (i & 4) ? maxs[2] : mins[2]);
  }

  // CW outward-facing winding matching Quake II's default GL_CW front face.
  static const int tris[12][3] = {
      {0, 3, 2}, {0, 1, 3},
      {4, 7, 5}, {4, 6, 7},
      {0, 5, 1}, {0, 4, 5},
      {2, 7, 6}, {2, 3, 7},
      {0, 6, 4}, {0, 2, 6},
      {1, 7, 3}, {1, 5, 7},
  };
  for (int i = 0; i < 12; i++) {
    GL_Shadow_AddTriangle(corners[tris[i][0]],
                          corners[tris[i][1]],
                          corners[tris[i][2]]);
  }
  return true;
}

static bool GL_Shadow_DrawCasterGeometry(int caster_index,
                                         const shadow_caster_t *caster,
                                         const shadow_view_desc_t *view,
                                         const mat4_t view_matrix) {
  if (!caster) {
    return false;
  }
  if (!caster->model) {
    return GL_Shadow_DrawBoundsCaster(caster);
  }
  bool submitted = false;
  if (caster->model & BIT(31)) {
    submitted = GL_Shadow_DrawBspCaster(caster, view, view_matrix);
  } else {
    submitted = GL_Shadow_DrawAliasCaster(caster_index, caster, view,
                                          view_matrix);
  }
  return submitted || GL_Shadow_DrawBoundsCaster(caster);
}

static const glShadowFaceBounds_t *GL_Shadow_WorldFaceBounds(const bsp_t *bsp) {
  if (gl_shadow_world_cache.bounds && gl_shadow_world_cache.face_marks &&
      gl_shadow_world_cache.bsp == bsp &&
      gl_shadow_world_cache.checksum == bsp->checksum &&
      gl_shadow_world_cache.numfaces == bsp->numfaces) {
    return gl_shadow_world_cache.bounds;
  }

  GL_Shadow_FreeWorldCache();
  if (!bsp || bsp->numfaces <= 0) {
    return NULL;
  }

  glShadowFaceBounds_t *bounds =
      R_Malloc(sizeof(*bounds) * bsp->numfaces);
  uint32_t *face_marks =
      R_Mallocz(sizeof(*face_marks) * bsp->numfaces);
  for (int i = 0; i < bsp->numfaces; i++) {
    const mface_t *face = &bsp->faces[i];
    ClearBounds(bounds[i].mins, bounds[i].maxs);
    int surf_flags =
        face->drawflags | (face->texinfo ? face->texinfo->draw_flags : 0);
    const kmq2_skin_script_t *sc = (face->texinfo && face->texinfo->kmq2_script)
                                 ? (const kmq2_skin_script_t *)face->texinfo->kmq2_script : NULL;
    if (!face->firstsurfedge || face->numsurfedges < 3 ||
        (sc && sc->noshadow) ||
        (surf_flags & (SURF_NODRAW | SURF_TRANS_MASK))) {
      bounds[i].flags = GL_SHADOW_FACE_SKIP;
      continue;
    }
    uint8_t face_flags = 0;
    if (surf_flags & SURF_SKY) {
      face_flags |= GL_SHADOW_FACE_SKY;
    }
    if (surf_flags & SURF_ALPHATEST) {
      face_flags |= GL_SHADOW_FACE_ALPHA;
    }
    if (face->drawflags & DSURF_PLANEBACK) {
      face_flags |= GL_SHADOW_FACE_PLANEBACK;
    }
    bounds[i].flags = face_flags;
    for (int j = 0; j < face->numsurfedges; j++) {
      const mvertex_t *v = GL_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[j]);
      if (v) {
        GL_Shadow_AddPointToBounds(v->point, bounds[i].mins, bounds[i].maxs);
      }
    }
  }

  gl_shadow_world_cache.bsp = bsp;
  gl_shadow_world_cache.checksum = bsp->checksum;
  gl_shadow_world_cache.numfaces = bsp->numfaces;
  gl_shadow_world_cache.bounds = bounds;
  gl_shadow_world_cache.face_marks = face_marks;
  gl_shadow_world_cache.face_mark_stamp = 0;
  return bounds;
}

static void GL_Shadow_EmitWorldFace(const bsp_t *bsp,
                                    const mface_t *face,
                                    int face_index,
                                    const glShadowFaceBounds_t *bounds,
                                    const shadow_view_desc_t *view,
                                    const shadow_view_cull_t *cull,
                                    bool use_gpu,
                                    bool allow_cull) {
  const glShadowFaceBounds_t *fb = &bounds[face_index];
  if (!face || (fb->flags & GL_SHADOW_FACE_SKIP)) {
    return;
  }
  if ((fb->flags & GL_SHADOW_FACE_SKY) && view &&
      view->view_type == SHADOW_VIEW_SUN_CASCADE) {
    return;
  }

  gl_shadow.world_faces_considered++;
  if (allow_cull && view && !(fb->flags & GL_SHADOW_FACE_ALPHA) &&
      face->plane) {
    const bool planeback = (fb->flags & GL_SHADOW_FACE_PLANEBACK) != 0;
    if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
      float dot = DotProduct(view->axis[0], face->plane->normal);
      if (planeback ? (dot < -0.01f) : (dot > 0.01f)) {
        return;
      }
    } else {
      float dot = PlaneDiffFast(view->origin, face->plane);
      if (planeback ? (dot > 0.1f) : (dot < -0.1f)) {
        return;
      }
    }
  }
  if (cull && !ShadowFrontend_ViewCullTouchesBounds(cull, fb->mins, fb->maxs)) {
    return;
  }
  gl_shadow.world_faces_submitted++;

  if (use_gpu && (!(fb->flags & GL_SHADOW_FACE_SKY) || gl_static.use_cubemaps)) {
    GL_Shadow_QueueWorldFaceGpu(face);
    return;
  }

  const mvertex_t *v0 = GL_Shadow_SurfEdgeVertex(bsp, &face->firstsurfedge[0]);
  if (!v0) {
    return;
  }
  const bool alpha_test = (fb->flags & GL_SHADOW_FACE_ALPHA) != 0;
  if (alpha_test && GL_Shadow_BeginAlphaFace(face, view)) {
    for (int j = 1; j < face->numsurfedges - 1; j++) {
      const mvertex_t *v1 = GL_Shadow_SurfEdgeVertex(bsp,
                                                     &face->firstsurfedge[j]);
      const mvertex_t *v2 = GL_Shadow_SurfEdgeVertex(bsp,
                                                     &face->firstsurfedge[j + 1]);
      if (!v1 || !v2) {
        continue;
      }
      vec3_t texture_points[3];
      VectorCopy(v0->point, texture_points[0]);
      VectorCopy(v1->point, texture_points[1]);
      VectorCopy(v2->point, texture_points[2]);
      GL_Shadow_AddAlphaTriangle(v0->point, v1->point, v2->point, face,
                                 texture_points);
    }
    GL_Shadow_EndAlphaFace(view);
    return;
  }
  for (int j = 1; j < face->numsurfedges - 1; j++) {
    const mvertex_t *v1 = GL_Shadow_SurfEdgeVertex(bsp,
                                                   &face->firstsurfedge[j]);
    const mvertex_t *v2 = GL_Shadow_SurfEdgeVertex(bsp,
                                                   &face->firstsurfedge[j + 1]);
    if (!v1 || !v2) {
      continue;
    }
    GL_Shadow_AddTriangle(v0->point, v1->point, v2->point);
  }
}

static void GL_Shadow_DrawWorldDepth(const shadow_view_desc_t *view,
                                     const shadow_view_cull_t *cull) {
  const bsp_t *bsp = gl_static.world.cache;
  if (!bsp || !bsp->faces || !bsp->edges || !bsp->vertices) {
    return;
  }

  const glShadowFaceBounds_t *bounds = GL_Shadow_WorldFaceBounds(bsp);
  if (!bounds) {
    return;
  }

  const bool use_gpu = GL_Shadow_CanUseWorldGpu();
  const bool allow_cull = GL_Shadow_ViewAllowBackfaceCull(view);
  if (use_gpu) {
    gl_shadow.opaque_indices_count = 0;
    gl_shadow.alpha_faces_count = 0;
  }

  const mnode_t *headnode = NULL;
  if (bsp->models && bsp->nummodels > 0 && bsp->models[0].headnode) {
    headnode = bsp->models[0].headnode;
  } else if (bsp->nodes && bsp->numnodes > 0) {
    headnode = bsp->nodes;
  }

  if (headnode && gl_shadow_world_cache.face_marks) {
    const byte *light_pvs_bits = NULL;
    int light_pvs_bytes = 0;
    visrow_t light_pvs_fallback;
    if (view && view->view_type != SHADOW_VIEW_SUN_CASCADE) {
      if (view->light_pvs && view->light_pvs_bytes > 0) {
        light_pvs_bits = view->light_pvs;
        light_pvs_bytes = view->light_pvs_bytes;
      } else if (bsp->vis) {
        const mleaf_t *light_leaf = BSP_PointLeaf(headnode, view->origin);
        if (light_leaf && light_leaf->cluster >= 0) {
          BSP_ClusterVis(bsp, &light_pvs_fallback, light_leaf->cluster, DVIS_PVS);
          light_pvs_bits = light_pvs_fallback.b;
          light_pvs_bytes = (int)sizeof(light_pvs_fallback.b);
        }
      }
    }

    uint32_t stamp = ++gl_shadow_world_cache.face_mark_stamp;
    if (stamp == 0) {
      memset(gl_shadow_world_cache.face_marks, 0,
             sizeof(*gl_shadow_world_cache.face_marks) * (size_t)bsp->numfaces);
      stamp = ++gl_shadow_world_cache.face_mark_stamp;
    }

    typedef struct {
      const mnode_t *node;
      bool inside;
    } glShadowBspStackEntry_t;
    glShadowBspStackEntry_t stack[512];
    int sp = 0;
    bool stack_overflow = false;
    stack[sp++] = (glShadowBspStackEntry_t){ headnode, cull == NULL };
    while (sp > 0) {
      const glShadowBspStackEntry_t entry = stack[--sp];
      const mnode_t *node = entry.node;
      bool inside = entry.inside;
      if (!node) {
        continue;
      }
      if (!inside && cull) {
        shadow_cull_result_t res =
            ShadowFrontend_ViewCullClassifyBounds(cull, node->mins, node->maxs);
        if (res == SHADOW_CULL_OUTSIDE) {
          continue;
        }
        if (res == SHADOW_CULL_INSIDE) {
          inside = true;
        }
      }
      if (!node->plane) {
        const mleaf_t *leaf = (const mleaf_t *)node;
        if (leaf->contents[0] == CONTENTS_SOLID) {
          continue;
        }
        if (light_pvs_bits && leaf->cluster >= 0 &&
            (leaf->cluster >> 3) < light_pvs_bytes &&
            !Q_IsBitSet(light_pvs_bits, leaf->cluster)) {
          continue;
        }
        const shadow_view_cull_t *face_cull = inside ? NULL : cull;
        for (int k = 0; k < leaf->numleaffaces; k++) {
          const mface_t *face = leaf->firstleafface[k];
          if (!face) {
            continue;
          }
          ptrdiff_t face_idx = face - bsp->faces;
          if (face_idx < 0 || face_idx >= bsp->numfaces) {
            continue;
          }
          if (gl_shadow_world_cache.face_marks[face_idx] == stamp) {
            continue;
          }
          gl_shadow_world_cache.face_marks[face_idx] = stamp;
          GL_Shadow_EmitWorldFace(bsp, face, (int)face_idx, bounds, view,
                                  face_cull, use_gpu, allow_cull);
        }
        continue;
      }
      if (sp + 2 > (int)q_countof(stack)) {
        stack_overflow = true;
        break;
      }
      stack[sp++] = (glShadowBspStackEntry_t){ node->children[0], inside };
      stack[sp++] = (glShadowBspStackEntry_t){ node->children[1], inside };
    }

    if (!stack_overflow) {
      if (use_gpu) {
        GL_Shadow_FlushWorldGpuBatches(view, false);
      }
      return;
    }
    if (use_gpu) {
      gl_shadow.opaque_indices_count = 0;
      gl_shadow.alpha_faces_count = 0;
    }
  }

  int face_count = (bsp->models && bsp->nummodels > 0 &&
                    bsp->models[0].firstface == bsp->faces &&
                    bsp->models[0].numfaces > 0 &&
                    bsp->models[0].numfaces <= bsp->numfaces)
      ? bsp->models[0].numfaces
      : bsp->numfaces;
  for (int i = 0; i < face_count; i++) {
    GL_Shadow_EmitWorldFace(bsp, &bsp->faces[i], i, bounds, view, cull, use_gpu,
                            allow_cull);
  }
  if (use_gpu) {
    GL_Shadow_FlushWorldGpuBatches(view, false);
  }
}

static void GL_Shadow_SetupViewMatrices(const shadow_view_desc_t *view,
                                        mat4_t view_matrix,
                                        mat4_t proj_matrix) {
  Matrix_FromOriginAxis(view->origin, view->axis, view_matrix);

  if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
    float half = max(view->ortho_size * 0.5f, 64.0f);
    float near_z = max(view->near_z, 0.0f);
    float far_z = max(view->far_z, near_z + 1.0f);
    GL_Shadow_Ortho(-half, half, -half, half, -far_z, -near_z,
                    proj_matrix);
  } else {
    float near_z = max(view->near_z, 1.0f);
    float far_z = max(view->far_z, near_z + 1.0f);
    Matrix_Frustum(view->fov_x, view->fov_y, 1.0f, near_z, far_z,
                   proj_matrix);
  }
}

static void GL_Shadow_BlitStaticLayer(GLuint src_fbo, GLuint dst_fbo,
                                      int page_index, int view_res,
                                      bool moment) {
  const int res = Q_clip(view_res, 1, gl_shadow.resolution);
  qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.static_fbo);
  qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                             gl_shadow.static_depth_array, 0, page_index);
  if (moment) {
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               gl_shadow.static_moment_array, 0, page_index);
    GLenum color_buf = GL_COLOR_ATTACHMENT0;
    qglDrawBuffers(1, &color_buf);
    if (qglReadBuffer) {
      qglReadBuffer(GL_COLOR_ATTACHMENT0);
    }
  } else {
    GLenum none_buf = GL_NONE;
    qglDrawBuffers(1, &none_buf);
    if (qglReadBuffer) {
      qglReadBuffer(GL_NONE);
    }
  }

  qglBindFramebuffer(GL_READ_FRAMEBUFFER, src_fbo);
  qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, dst_fbo);
  GLbitfield mask = GL_DEPTH_BUFFER_BIT | (moment ? GL_COLOR_BUFFER_BIT : 0);
  qglBlitFramebuffer(0, 0, res, res, 0, 0, res, res, mask, GL_NEAREST);
  qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.fbo);
}

static void GL_Shadow_EnterPass(bool moment) {
  if (gl_shadow.pass_entered) {
    if (gl_shadow.pass_moment != moment) {
      GLenum draw_buffer = moment ? GL_COLOR_ATTACHMENT0 : GL_NONE;
      qglDrawBuffers(1, &draw_buffer);
      if (qglReadBuffer) {
        qglReadBuffer(moment ? GL_COLOR_ATTACHMENT0 : GL_NONE);
      }
      if (moment) {
        qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
      } else {
        qglColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
      }
      gl_shadow.pass_moment = moment;
      gl_shadow.active_program = 0;
    }
    return;
  }

  qglBindFramebuffer(GL_FRAMEBUFFER, gl_shadow.fbo);
  GLenum draw_buffer = moment ? GL_COLOR_ATTACHMENT0 : GL_NONE;
  qglDrawBuffers(1, &draw_buffer);
  if (qglReadBuffer) {
    qglReadBuffer(moment ? GL_COLOR_ATTACHMENT0 : GL_NONE);
  }
  if (moment) {
    qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  } else {
    qglColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  }
  GL_ClearDepth(1.0f);
  GL_DepthRange(0.0f, 1.0f);
  qglDepthMask(GL_TRUE);
  qglEnable(GL_DEPTH_TEST);
  qglDepthFunc(GL_LEQUAL);
  qglDisable(GL_STENCIL_TEST);
  qglDisable(GL_BLEND);
  qglEnable(GL_POLYGON_OFFSET_FILL);
  glr.shadow_pass_active = true;
  gl_shadow.active_program = 0;
  gl_shadow.pass_entered = true;
  gl_shadow.pass_moment = moment;
  gl_shadow.pass_viewport_res = 0;
  gl_shadow.pass_polygon_offset_set = false;
}

static void GL_Shadow_ExitPass(void) {
  if (!gl_shadow.pass_entered) {
    return;
  }
  qglDisable(GL_POLYGON_OFFSET_FILL);
  if (gl_config.ver_gl >= QGL_VER(3, 2)) {
    qglDisable(GL_DEPTH_CLAMP);
  }
  qglFrontFace(GL_CW);
  qglCullFace(GL_BACK);
  qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  if (draw.scissor) {
    qglEnable(GL_SCISSOR_TEST);
  } else {
    qglDisable(GL_SCISSOR_TEST);
  }
  glr.shadow_pass_active = false;
  gl_shadow.current_view = NULL;
  gl_shadow.pass_entered = false;
  gl_shadow.pass_viewport_res = 0;
  gl_shadow.pass_polygon_offset_set = false;
  qglBindFramebuffer(GL_FRAMEBUFFER, glr.framebuffer_bound ? FBO_SCENE : 0);
  GL_Shadow_InvalidateState();
}

static void GL_Shadow_GenerateDirtyMomentMips(void) {
  if (gl_shadow.storage_family != SHADOW_STORAGE_MOMENT ||
      !gl_shadow.moment_array || !gl_shadow.moment_rendered ||
      gl_shadow.mip_levels <= 1) {
    return;
  }

  if (gl_shadow.mip_src_fbo && gl_shadow.mip_dst_fbo && qglBlitFramebuffer &&
      (gl_shadow.dirty_moment_layers_mask[0] != 0 ||
       gl_shadow.dirty_moment_layers_mask[1] != 0)) {
    qglDisable(GL_SCISSOR_TEST);
    qglColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    uint64_t masks[2] = {
      gl_shadow.dirty_moment_layers_mask[0],
      gl_shadow.dirty_moment_layers_mask[1]
    };
    for (int layer = 0; layer < gl_shadow.page_capacity && (masks[0] || masks[1]); layer++) {
      const int word = layer >> 6;
      const uint64_t bit = BIT_ULL(layer & 63);
      if (!(masks[word] & bit)) {
        continue;
      }
      masks[word] &= ~bit;
      int src_size = gl_shadow.layer_res[layer];
      if (src_size <= 0 || src_size > gl_shadow.resolution) {
        src_size = gl_shadow.resolution;
      }
      for (int level = 1; level < gl_shadow.mip_levels; level++) {
        int dst_size = max(src_size >> 1, 1);
        qglBindFramebuffer(GL_READ_FRAMEBUFFER, gl_shadow.mip_src_fbo);
        qglFramebufferTextureLayer(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   gl_shadow.moment_array, level - 1, layer);
        qglBindFramebuffer(GL_DRAW_FRAMEBUFFER, gl_shadow.mip_dst_fbo);
        qglFramebufferTextureLayer(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                   gl_shadow.moment_array, level, layer);
        qglBlitFramebuffer(0, 0, src_size, src_size, 0, 0, dst_size, dst_size,
                           GL_COLOR_BUFFER_BIT, GL_LINEAR);
        src_size = dst_size;
      }
    }
    qglBindFramebuffer(GL_FRAMEBUFFER,
                       gl_shadow.pass_entered
                           ? gl_shadow.fbo
                           : (glr.framebuffer_bound ? FBO_SCENE : 0));
    return;
  }

  if (qglGenerateMipmap) {
    GL_Shadow_ExitPass();
    GL_ForceTexture(TMU_SHADOW_MOMENT, gl_shadow.moment_array);
    qglGenerateMipmap(GL_TEXTURE_2D_ARRAY);
  }
}

static uint8_t GL_Shadow_ClassifyCasterBucket(const shadow_caster_t *caster) {
  if (!caster || !caster->model) {
    return 3u;
  }
  if (caster->model & BIT(31)) {
    return 0u;
  }
  const model_t *model = MOD_ForHandle(caster->model);
  if (!model || model->type != MOD_ALIAS) {
    return 3u;
  }
#if USE_MD5
  if (model->skeleton && model->buffers[0] && model->buffers[1]) {
    return 2u;
  }
#endif
  if (model->buffers[0] && model->buffers[1]) {
    return 1u;
  }
  return 3u;
}

static void GL_Shadow_DrawCasterRange(const shadow_caster_t *casters,
                                      const int *caster_indices,
                                      int start, int end,
                                      const shadow_view_desc_t *view,
                                      const mat4_t view_matrix) {
  if (!casters || !caster_indices || end <= start) {
    return;
  }
  const int count = end - start;
  if (count <= 2) {
    for (int i = start; i < end; i++) {
      int caster_index = caster_indices[i];
      if (caster_index >= 0) {
        GL_Shadow_DrawCasterGeometry(caster_index, &casters[caster_index], view,
                                     view_matrix);
      }
    }
    return;
  }

  // Bucket casters by shader/VAO pipeline (bmodel -> MD2 -> MD5 -> CPU) in
  // fixed-size chunks so each view minimizes GL program and buffer switches
  // without heap allocations.
  for (int chunk = start; chunk < end; chunk += 256) {
    int chunk_end = min(chunk + 256, end);
    uint8_t kinds[256];
    uint8_t present_mask = 0;
    for (int i = chunk; i < chunk_end; i++) {
      int caster_index = caster_indices[i];
      uint8_t bucket = caster_index >= 0
          ? GL_Shadow_ClassifyCasterBucket(&casters[caster_index])
          : 4u;
      kinds[i - chunk] = bucket;
      if (bucket < 4u) {
        present_mask |= (uint8_t)(1u << bucket);
      }
    }
    for (uint8_t bucket = 0; bucket < 4u; bucket++) {
      if (!(present_mask & (1u << bucket))) {
        continue;
      }
      for (int i = chunk; i < chunk_end; i++) {
        if (kinds[i - chunk] != bucket) {
          continue;
        }
        int caster_index = caster_indices[i];
        if (caster_index >= 0) {
          GL_Shadow_DrawCasterGeometry(caster_index, &casters[caster_index],
                                       view, view_matrix);
        }
      }
    }
  }
}

void GL_Shadow_Init(void) {
  memset(&gl_shadow, 0, sizeof(gl_shadow));
  for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
    gl_shadow.page_mappings[i].dyn_layer = -1;
  }
  gl_shadow.moment_filter_loc = -1;
  gl_shadow.moment_params_loc = -1;
  gl_shadow.alpha_diffuse_loc = -1;
  gl_shadow.alpha_moment_diffuse_loc = -1;
  gl_shadow.alpha_moment_filter_loc = -1;
  gl_shadow.alpha_moment_params_loc = -1;
  gl_shadow.md2_moment_filter_loc = -1;
  gl_shadow.md2_moment_params_loc = -1;
#if USE_MD5
  gl_shadow.md5_moment_filter_loc = -1;
  gl_shadow.md5_moment_params_loc = -1;
#endif
  gl_shadowmaps_skip_planar =
      Cvar_Get("r_shadowmaps_skip_planar", "1", CVAR_ARCHIVE);
  gl_shadow_cull = Cvar_Get("r_shadow_cull", "1", CVAR_ARCHIVE);
  gl_shadow_gpu_casters = Cvar_Get("r_shadow_gpu_casters", "1", CVAR_ARCHIVE);
}

void GL_Shadow_Shutdown(void) {
  GL_Shadow_FreeWorldCache();
  Z_Free(gl_shadow.caster_verts);
  Z_Free(gl_shadow.opaque_indices);
  Z_Free(gl_shadow.alpha_indices);
  Z_Free(gl_shadow.alpha_faces);
#if USE_MD5
  Z_Free(gl_shadow.md5_joints);
  Z_Free(gl_shadow.md5_cache);
#endif
  GL_Shadow_DestroyResources(true);
  if (gl_shadow.raw_sampler) {
    GL_BindSampler(TMU_SHADOW, 0);
    if (qglDeleteSamplers) {
      qglDeleteSamplers(1, &gl_shadow.raw_sampler);
    }
    gl_shadow.raw_sampler = 0;
  }
  if (gl_shadow.compare_sampler) {
    GL_BindSampler(TMU_SHADOW_CMP, 0);
    if (qglDeleteSamplers) {
      qglDeleteSamplers(1, &gl_shadow.compare_sampler);
    }
    gl_shadow.compare_sampler = 0;
  }
  if (gl_shadow.dummy_depth_array) {
    qglDeleteTextures(1, &gl_shadow.dummy_depth_array);
    gl_shadow.dummy_depth_array = 0;
  }
  if (gl_shadow.dummy_moment_array) {
    qglDeleteTextures(1, &gl_shadow.dummy_moment_array);
    gl_shadow.dummy_moment_array = 0;
  }
  if (gl_shadow.program) {
    qglDeleteProgram(gl_shadow.program);
    gl_shadow.program = 0;
  }
  if (gl_shadow.moment_program) {
    qglDeleteProgram(gl_shadow.moment_program);
    gl_shadow.moment_program = 0;
  }
  if (gl_shadow.alpha_program) {
    qglDeleteProgram(gl_shadow.alpha_program);
    gl_shadow.alpha_program = 0;
  }
  if (gl_shadow.alpha_moment_program) {
    qglDeleteProgram(gl_shadow.alpha_moment_program);
    gl_shadow.alpha_moment_program = 0;
  }
  if (gl_shadow.md2_program) {
    qglDeleteProgram(gl_shadow.md2_program);
    gl_shadow.md2_program = 0;
  }
  if (gl_shadow.md2_moment_program) {
    qglDeleteProgram(gl_shadow.md2_moment_program);
    gl_shadow.md2_moment_program = 0;
  }
#if USE_MD5
  if (gl_shadow.md5_program) {
    qglDeleteProgram(gl_shadow.md5_program);
    gl_shadow.md5_program = 0;
  }
  if (gl_shadow.md5_moment_program) {
    qglDeleteProgram(gl_shadow.md5_moment_program);
    gl_shadow.md5_moment_program = 0;
  }
#endif
  memset(&gl_shadow, 0, sizeof(gl_shadow));
  for (uint32_t i = 0; i < GL_SHADOW_MAX_PAGES; i++) {
    gl_shadow.page_mappings[i].dyn_layer = -1;
  }
  gl_shadow.moment_filter_loc = -1;
  gl_shadow.moment_params_loc = -1;
  gl_shadow.alpha_diffuse_loc = -1;
  gl_shadow.alpha_moment_diffuse_loc = -1;
  gl_shadow.alpha_moment_filter_loc = -1;
  gl_shadow.alpha_moment_params_loc = -1;
  gl_shadow.md2_moment_filter_loc = -1;
  gl_shadow.md2_moment_params_loc = -1;
#if USE_MD5
  gl_shadow.md5_moment_filter_loc = -1;
  gl_shadow.md5_moment_params_loc = -1;
#endif
}

void GL_Shadow_BeginFrame(void *userdata,
                          const shadow_frontend_policy_t *policy,
                          uint32_t required_page_count) {
  (void)userdata;
  gl_shadow.frame_counter++;
  gl_shadow.frame_active = policy && policy->enabled;
  gl_shadow.policy = policy ? *policy : (shadow_frontend_policy_t){0};
  gl_shadow.pending_required_pages = min(required_page_count,
                                         (uint32_t)GL_SHADOW_MAX_PAGES);
  gl_shadow.max_active_page = -1;
  gl_shadow.frame_max_resolution = 0;
  gl_shadow.frame_max_page_needed = 0;
  gl_shadow.frame_active_views = 0;
  gl_shadow.frame_counted_mask[0] = 0;
  gl_shadow.frame_counted_mask[1] = 0;
  gl_shadow.sun_active = false;
  gl_shadow.far_cascade_active = false;
  gl_shadow.sun_cascade_mask = 0;
  gl_shadow.active_light_sphere_count = 0;
  gl_shadow.reallocated_this_frame = false;
  gl_shadow.moment_rendered = false;
  gl_shadow.dirty_moment_layers_mask[0] = 0;
  gl_shadow.dirty_moment_layers_mask[1] = 0;
  gl_shadow.world_faces_considered = 0;
  gl_shadow.world_faces_submitted = 0;
#if USE_MD5
  gl_shadow.md5_joints_count = 0;
  gl_shadow.md5_cache_stamp++;
  if (gl_shadow.md5_cache_stamp == 0) {
    if (gl_shadow.md5_cache && gl_shadow.md5_cache_capacity > 0) {
      memset(gl_shadow.md5_cache, 0,
             gl_shadow.md5_cache_capacity * sizeof(*gl_shadow.md5_cache));
    }
    gl_shadow.md5_cache_stamp = 1;
  }
#endif

  if (gl_shadow.pending_shrink) {
    gl_shadow.pending_shrink = false;
    gl_shadow.shrink_idle_frames = 0;
    if (gl_shadow.resources_ok) {
      GL_Shadow_DestroyResources(true);
      gl_shadow.reallocated_this_frame = true;
    }
  }

  memset(&gls.u_shadows, 0, sizeof(gls.u_shadows));
  memset(gl_shadow.pages_all, 0, sizeof(gl_shadow.pages_all));
  gls.u_shadows.params[1] = GL_SHADOW_DEFAULT_STRENGTH;
  gls.u_shadows.sun[0] = -1.0f;

  for (int i = 0; i < R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO; i++) {
    for (int j = 0; j < SHADOW_FRONTEND_POINT_FACES; j++) {
      gl_shadow.lights[i].pages[j] = -1;
    }
    gl_shadow.lights[i].page_count = 0;
    gl_shadow.lights[i].view_type = SHADOW_VIEW_POINT_FACE;
  }
}

bool GL_Shadow_EnsurePage(void *userdata, const shadow_view_desc_t *view) {
  (void)userdata;
  if (!gl_shadow.frame_active || !view ||
      view->page.index >= GL_SHADOW_MAX_PAGES) {
    return false;
  }

  const bool evsm_mode =
      view->storage_family == SHADOW_STORAGE_MOMENT &&
      gl_shadow.policy.filter_family == SHADOW_FILTER_EVSM;
  gl_shadow.frame_max_resolution =
      max(gl_shadow.frame_max_resolution, view->resolution);

  // If storage or moment mode changed (or resources do not exist yet), rebuild
  // first (resetting physical layer mappings) before assigning dense layers.
  bool resources_allocated = false;
  if (!gl_shadow.resources_ok ||
      gl_shadow.storage_family != view->storage_family ||
      (view->storage_family == SHADOW_STORAGE_MOMENT &&
       gl_shadow.moment_is_evsm != evsm_mode)) {
    if (!GL_Shadow_EnsureResources(view->resolution, view->storage_family,
                                   evsm_mode, 1u, &resources_allocated)) {
      return false;
    }
  }

  uint32_t physical_layer = 0;
  bool mapping_allocated = false;
  if (!GL_Shadow_EnsurePageMapping(view, &physical_layer, &mapping_allocated)) {
    return false;
  }

  gl_shadow.frame_max_page_needed =
      max(gl_shadow.frame_max_page_needed, physical_layer + 1u);
  {
    const uint32_t w = view->page.index >> 6u;
    const uint64_t b = BIT_ULL(view->page.index & 63u);
    if (w < 2u && !(gl_shadow.frame_counted_mask[w] & b)) {
      gl_shadow.frame_counted_mask[w] |= b;
      if (gl_shadow.frame_active_views < GL_SHADOW_MAX_PAGES) {
        gl_shadow.frame_active_views++;
      }
    }
  }

  bool grew_allocated = false;
  if (!GL_Shadow_EnsureResources(view->resolution, view->storage_family,
                                 evsm_mode, physical_layer + 1u,
                                 &grew_allocated)) {
    return false;
  }
  if (physical_layer >= (uint32_t)gl_shadow.page_capacity) {
    return false;
  }

  GL_Shadow_RegisterView(view, physical_layer);
  return resources_allocated || mapping_allocated || grew_allocated ||
         gl_shadow.reallocated_this_frame;
}

bool GL_Shadow_RenderView(void *userdata, const shadow_view_desc_t *view,
                          const shadow_caster_t *casters,
                          const int *caster_indices, int caster_count) {
  (void)userdata;
  if (!gl_shadow.frame_active || !gl_shadow.resources_ok || !view ||
      view->page.index >= GL_SHADOW_MAX_PAGES) {
    return false;
  }

  glShadowPageMapping_t *mapping =
      &gl_shadow.page_mappings[view->page.index];
  if (!mapping->valid || mapping->generation != view->page.generation ||
      mapping->layer >= (uint32_t)gl_shadow.page_capacity) {
    return false;
  }

  mat4_t view_matrix;
  mat4_t proj_matrix;
  GL_Shadow_SetupViewMatrices(view, view_matrix, proj_matrix);

  const bool moment = view->storage_family == SHADOW_STORAGE_MOMENT;
  const int physical_layer = (int)mapping->layer;
  const int view_res = GL_Shadow_ViewResolution(view);
  const int split = Q_clip(view->static_caster_count, 0, caster_count);
  const bool has_dyn_casters = (split < caster_count);

  /* PERF-13: copy-free dual-cube static/dynamic point-shadow split */
  int dual_dyn_layer = -1;
  bool use_dual_cube = false;
  if (view->dual_cube_split && !moment) {
    if (!has_dyn_casters) {
      use_dual_cube = true;
      mapping->dyn_layer = -1;
    } else {
      dual_dyn_layer = GL_Shadow_AcquireDualDynLayer(mapping);
      if (dual_dyn_layer >= 0) {
        use_dual_cube = true;
      }
    }
  } else {
    mapping->dyn_layer = -1;
  }

  const bool has_static_cache =
      !use_dual_cube &&
      gl_shadow.policy.cache_mode == SHADOW_CACHE_STATIC_REUSE &&
      gl_shadow.static_fbo && gl_shadow.static_depth_array &&
      (!moment || gl_shadow.static_moment_array) && qglBlitFramebuffer != NULL;
  const bool dual_static_valid =
      use_dual_cube && view->dynamic_only &&
      !gl_shadow.reallocated_this_frame &&
      gl_shadow.dual_static_valid[physical_layer] &&
      gl_shadow.layer_res[physical_layer] == view_res;
  const bool can_reuse_static =
      has_static_cache && view->dynamic_only &&
      !gl_shadow.reallocated_this_frame &&
      gl_shadow.static_layer_valid[physical_layer] &&
      gl_shadow.layer_res[physical_layer] == view_res;

  if (dual_static_valid && !has_dyn_casters) {
    /* Mover left this face: static layer is already clean, zero draws & zero copies */
    return true;
  }

  GL_Shadow_EnterPass(moment);
  if (dual_static_valid && dual_dyn_layer >= 0) {
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                               gl_shadow.depth_array, 0, dual_dyn_layer);
  } else {
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                               gl_shadow.depth_array, 0, physical_layer);
  }
  if (moment) {
    qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               gl_shadow.moment_array, 0, physical_layer);
  }
  if (gl_shadow.pass_viewport_res != view_res) {
    qglViewport(0, 0, view_res, view_res);
    if (view_res < gl_shadow.resolution) {
      qglEnable(GL_SCISSOR_TEST);
      qglScissor(0, 0, view_res, view_res);
    } else {
      qglDisable(GL_SCISSOR_TEST);
    }
    gl_shadow.pass_viewport_res = view_res;
  }
  gl_shadow.current_view = view;
  memcpy(gl_shadow.current_view_matrix, view_matrix, sizeof(mat4_t));
  gl_shadow.matrix_is_identity = true;

  if (can_reuse_static) {
    GL_Shadow_BlitStaticLayer(gl_shadow.static_fbo, gl_shadow.fbo,
                              physical_layer, view_res, moment);
  } else {
    if (moment) {
      GLfloat clear_color[4] = {1.0f, 1.0f, 0.0f, 1.0f};
      if (view->filter_family == SHADOW_FILTER_EVSM) {
        // Empty texels represent far-plane linear depth d = 1.0 (x = +1.0).
        // Clear both positive (+exp(+e)) and negative (-exp(-e)) EVSM4 warps.
        const float e = GL_Shadow_EvsmExponent();
        const float pos_far = expf(e);
        const float neg_far = -expf(-e);
        clear_color[0] = pos_far;
        clear_color[1] = pos_far * pos_far;
        clear_color[2] = neg_far;
        clear_color[3] = neg_far * neg_far;
      }
      if (qglClearBufferfv) {
        qglClearBufferfv(GL_COLOR, 0, clear_color);
        qglClear(GL_DEPTH_BUFFER_BIT);
      } else {
        qglClearColor(clear_color[0], clear_color[1], clear_color[2],
                      clear_color[3]);
        qglClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      }
    } else {
      qglClear(GL_DEPTH_BUFFER_BIT);
    }
  }

  GL_Shadow_SetCullState(true, view, false);
  if (gl_config.ver_gl >= QGL_VER(3, 2)) {
    if (view->view_type == SHADOW_VIEW_SUN_CASCADE) {
      qglEnable(GL_DEPTH_CLAMP);
    } else {
      qglDisable(GL_DEPTH_CLAMP);
    }
  }
  const float slope_bias = GL_Shadow_ViewSlopeBias(view);
  const float const_bias = GL_Shadow_ViewConstantBias(view);
  if (!gl_shadow.pass_polygon_offset_set ||
      gl_shadow.pass_slope_bias != slope_bias ||
      gl_shadow.pass_const_bias != const_bias) {
    qglPolygonOffset(slope_bias, const_bias);
    gl_shadow.pass_slope_bias = slope_bias;
    gl_shadow.pass_const_bias = const_bias;
    gl_shadow.pass_polygon_offset_set = true;
  }
  // Reset active_program on moment views so per-view linear-depth uniforms
  // (near_z, inv_range) are always refreshed for the new view.
  if (moment) {
    gl_shadow.active_program = 0;
  }
  GL_Shadow_UseOpaqueProgram(view);

  GL_ForceMatrix(gl_identity, view_matrix);
  gl_backend->load_matrix(GL_PROJECTION, proj_matrix, gl_identity);
  GL_LoadUniforms();

  tess.numverts = 0;
  tess.numindices = 0;
  tess.flags = 0;
  tess.dlight_bits = 0;
  memset(tess.texnum, 0, sizeof(tess.texnum));

  if (!can_reuse_static && !dual_static_valid) {
    shadow_view_cull_t view_cull;
    ShadowFrontend_InitViewCull(view, &view_cull);
    GL_Shadow_DrawWorldDepth(view, &view_cull);

    GL_Shadow_DrawCasterRange(casters, caster_indices, 0, split, view,
                              view_matrix);
    GL_Shadow_FlushPositions();

    if (use_dual_cube) {
      /* Static depth lives permanently in depth_array[physical_layer]: zero copy! */
      gl_shadow.dual_static_valid[physical_layer] = true;
      gl_shadow.layer_res[physical_layer] = view_res;
      if (has_dyn_casters && dual_dyn_layer >= 0) {
        qglFramebufferTextureLayer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                                   gl_shadow.depth_array, 0, dual_dyn_layer);
        qglClear(GL_DEPTH_BUFFER_BIT);
      }
    } else if (has_static_cache) {
      if (!view->skip_static_save) {
        GL_Shadow_BlitStaticLayer(gl_shadow.fbo, gl_shadow.static_fbo,
                                  physical_layer, view_res, moment);
        gl_shadow.static_layer_valid[physical_layer] = true;
      } else {
        gl_shadow.static_layer_valid[physical_layer] = false;
      }
    }
  }

  if (has_dyn_casters) {
    if (!use_dual_cube) {
      /* Dynamic casters drawn directly into depth_array[physical_layer] dirty any dual-cube static cache */
      gl_shadow.dual_static_valid[physical_layer] = false;
    }
    GL_Shadow_DrawCasterRange(casters, caster_indices, split, caster_count, view,
                              view_matrix);
    GL_Shadow_FlushPositions();
  }

  gl_shadow.current_view = NULL;
  gl_shadow.layer_res[physical_layer] = view_res;
  if (moment) {
    gl_shadow.moment_rendered = true;
    const uint32_t w = (uint32_t)physical_layer >> 6u;
    if (w < 2u) {
      gl_shadow.dirty_moment_layers_mask[w] |= BIT_ULL(physical_layer & 63);
    }
  }
  return true;
}

void GL_Shadow_EndFrame(void *userdata,
                        const shadow_frontend_stats_t *stats) {
  (void)userdata;
  (void)stats;

  if (gl_shadow.max_active_page >= 0 && gl_shadow.resources_ok) {
    /* PERF-13: pack optional copy-free dual-cube dynamic layer into location.x */
    const int page_lim = min(gl_shadow.max_active_page + 1, GL_SHADOW_MAX_PAGES);
    uint32_t active_dyn_layers = 0;
    for (int p = 0; p < page_lim; ++p) {
      const glShadowPageMapping_t *m = &gl_shadow.page_mappings[p];
      if (!m->valid) {
        continue;
      }
      const bool has_dyn = (m->dyn_layer >= 0 && gl_shadow.policy.dual_cube);
      if (has_dyn) {
        active_dyn_layers++;
      }
      const int packed = has_dyn
          ? ((int)m->layer + ((m->dyn_layer + 1) << 9))
          : (int)m->layer;
      gl_shadow.pages_all[p].location[0] = (float)packed;
      if (p < GL_SHADOW_MAX_PAGES_UBO) {
        gls.u_shadows.pages[p].location[0] = (float)packed;
      }
    }
    gls.u_shadows.params[0] = (float)(gl_shadow.max_active_page + 1);
    gls.u_shadows.params[1] = GL_SHADOW_DEFAULT_STRENGTH;
    gls.u_shadows.params[2] = Q_clipf(gl_shadow.policy.softness, 0.25f, 4.0f);
    gls.u_shadows.params[3] = (float)gl_shadow.policy.filter_family;
    gls.u_shadows.moment_tuning[0] = gl_shadow.moment_fp32 ? 0.000004f : 0.00004f;
    gls.u_shadows.moment_tuning[1] = GL_Shadow_EvsmExponent();
    gls.u_shadows.moment_tuning[2] = gl_shadow.moment_fp32 ? 0.000002f : 0.0015f;
    gls.u_shadows.moment_tuning[3] = 0.0f;

    int desired_res = GL_Shadow_ClampResolution(gl_shadow.frame_max_resolution);
    uint32_t compact_need =
        max(gl_shadow.frame_active_views + active_dyn_layers, 1u);
    int desired_cap = GL_Shadow_CapacityBucket(
        min(max(gl_shadow.frame_max_page_needed, compact_need),
            (uint32_t)GL_SHADOW_MAX_PAGES));
    int policy_max_res = GL_Shadow_ClampResolution(gl_shadow.policy.max_resolution);
    if (policy_max_res < gl_shadow.resolution) {
      gl_shadow.pending_shrink = true;
    } else if (desired_res < gl_shadow.resolution ||
               desired_cap < gl_shadow.page_capacity) {
      gl_shadow.shrink_idle_frames++;
      if (gl_shadow.shrink_idle_frames >= GL_SHADOW_SHRINK_DELAY_FRAMES) {
        gl_shadow.pending_shrink = true;
      }
    } else {
      gl_shadow.shrink_idle_frames = 0;
    }
  } else {
    gls.u_shadows.params[0] = 0.0f;
    gls.u_shadows.params[2] = 0.0f;
    gls.u_shadows.params[3] = 0.0f;
    gls.u_shadows.sun[0] = -1.0f;
    gls.u_shadows.moment_tuning[0] = 0.00004f;
    gls.u_shadows.moment_tuning[1] = GL_SHADOW_EVSM_EXPONENT_FP16;
    gls.u_shadows.moment_tuning[2] = 0.0015f;
    gls.u_shadows.moment_tuning[3] = 0.0f;
    if (gl_shadow.resources_ok) {
      gl_shadow.shrink_idle_frames++;
      if (gl_shadow.shrink_idle_frames >= GL_SHADOW_SHRINK_DELAY_FRAMES) {
        gl_shadow.pending_shrink = true;
      }
    }
  }

  GL_Shadow_GenerateDirtyMomentMips();
  GL_Shadow_ExitPass();

  gl_shadow.sun_active =
      gls.u_shadows.params[0] > 0.0f && gls.u_shadows.sun[0] >= 0.0f &&
      gls.u_shadows.sun[1] > 0.0f;
  gls.u_block.r11_sky_ambient[3] = gl_shadow.far_cascade_active ? 1.0f : 0.0f;
  gls.u_block_dirty = true;

  if (gl_static.shadow_buffer) {
    GL_RingUploadUniform(UBO_SHADOWS, gl_static.shadow_buffer, &gls.u_shadows,
                         sizeof(gls.u_shadows), sizeof(gls.u_shadows));
    c.uniformUploads++;
  }
  if ((gl_config.caps & QGL_CAP_SHADER_STORAGE) && gl_static.shadow_pages_ssbo[0]) {
    const unsigned ring = glr.drawframe % GL_RING_FRAMES;
    const GLuint buf = gl_static.shadow_pages_ssbo[ring];
    const int upload_pages = max(gl_shadow.max_active_page + 1, 1);
    const size_t copy_bytes =
        (size_t)min(upload_pages, GL_SHADOW_MAX_PAGES) * sizeof(glShadowPage_t);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, buf);
    qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, (GLsizeiptr)copy_bytes,
                     gl_shadow.pages_all);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_SHADOW_PAGES, buf);
    gls.shadow_pages_ssbo_bound = buf;
  }

  /* PERF-13: report live shadow pool VRAM to unified AssetResidency */
  {
    uint64_t sh_vram = 0;
    if (gl_shadow.resources_ok && gl_shadow.resolution > 0 && gl_shadow.page_capacity > 0) {
      const uint64_t layer_px =
          (uint64_t)gl_shadow.resolution * (uint64_t)gl_shadow.resolution;
      sh_vram += layer_px * 4ULL * (uint64_t)gl_shadow.page_capacity;
      if (gl_shadow.static_depth_array) {
        sh_vram += layer_px * 4ULL * (uint64_t)gl_shadow.page_capacity;
      }
      if (gl_shadow.moment_array) {
        const uint64_t bpp = gl_shadow.moment_fp32 ? 16ULL : (gl_shadow.moment_rg16f ? 4ULL : 8ULL);
        sh_vram += (layer_px * bpp * 4ULL / 3ULL) * (uint64_t)gl_shadow.page_capacity;
        if (gl_shadow.static_moment_array) {
          sh_vram += layer_px * bpp * (uint64_t)gl_shadow.page_capacity;
        }
      }
    }
    R_AssetResidency_SetCategory(
        R_ASSET_CAT_SHADOWS, 0, sh_vram,
        gl_shadow.resources_ok ? (uint32_t)gl_shadow.page_capacity : 0u,
        stats ? (uint32_t)stats->evictions : 0u,
        (uint64_t)gl_shadow.policy.atlas_budget_texels * 4ULL);
  }
}

void GL_Shadow_BindPageSsbo(void) {
  if ((gl_config.caps & QGL_CAP_SHADER_STORAGE) && gl_static.shadow_pages_ssbo[0]) {
    const unsigned ring = glr.drawframe % GL_RING_FRAMES;
    const GLuint buf = gl_static.shadow_pages_ssbo[ring];
    if (gls.shadow_pages_ssbo_bound != buf) {
      qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_SHADOW_PAGES, buf);
      gls.shadow_pages_ssbo_bound = buf;
    }
  }
}

void GL_Shadow_ReleaseIdleResources(void) {
  if (gl_shadow.resources_ok) {
    GL_Shadow_DestroyResources(true);
  }
}

const char *GL_Shadow_DescribeMaterialization(void *userdata) {
  (void)userdata;
  return gl_shadow.resources_ok
      ? va("%s 2d-array %s pages=%u capacity=%d size=%d mips=%d hw-pcf=%d clustered=%d world=%d/%d",
           gl_shadow.storage_family == SHADOW_STORAGE_MOMENT
               ? "moment"
               : "depth-compare",
           gl_shadow.storage_family == SHADOW_STORAGE_MOMENT
               ? (gl_shadow.moment_format_name ? gl_shadow.moment_format_name
                                               : "RGBA16F")
               : "D24",
           gl_shadow.frame_active_views, gl_shadow.page_capacity,
           gl_shadow.resolution,
           gl_shadow.storage_family == SHADOW_STORAGE_MOMENT
               ? gl_shadow.mip_levels
               : 1,
           GL_Shadow_HasHardwareCompare() ? 1 : 0,
           GL_ClusteredLights_Active() ? 1 : 0,
           gl_shadow.world_faces_submitted,
           gl_shadow.world_faces_considered)
      : "unallocated";
}

void GL_Shadow_FillDlight(int source_index, glDlight_t *out) {
  if (!out) {
    return;
  }

  Vector4Set(out->shadow_pages0, -1.0f, -1.0f, -1.0f, -1.0f);
  Vector4Set(out->shadow_pages1, -1.0f, -1.0f, 0.0f, 0.0f);
  if (source_index < 0 || source_index >= R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO) {
    return;
  }

  const glShadowLightPages_t *light = &gl_shadow.lights[source_index];
  if (light->page_count <= 0) {
    return;
  }

  for (int i = 0; i < 4; i++) {
    out->shadow_pages0[i] = (float)light->pages[i];
  }
  out->shadow_pages1[0] = (float)light->pages[4];
  out->shadow_pages1[1] = (float)light->pages[5];
  out->shadow_pages1[2] =
      light->view_type == SHADOW_VIEW_POINT_FACE ? 1.0f : 2.0f;
  out->shadow_pages1[3] = (float)light->page_count;
}

GLuint GL_Shadow_DepthTexture(void) {
  if (gl_shadow.resources_ok && gl_shadow.depth_array) {
    return gl_shadow.depth_array;
  }
  if (!gl_shadow.dummy_depth_array && gl_static.use_shaders && qglTexImage3D) {
    static const GLuint one_depth = 0xffffffffu;
    qglGenTextures(1, &gl_shadow.dummy_depth_array);
    if (gl_shadow.dummy_depth_array) {
      GL_ForceTexture(TMU_SHADOW, gl_shadow.dummy_depth_array);
      qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_DEPTH_COMPONENT24, 1, 1, 1, 0,
                    GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, &one_depth);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_COMPARE_MODE, GL_NONE);
    }
  }
  return gl_shadow.dummy_depth_array;
}

GLuint GL_Shadow_MomentTexture(void) {
  if (gl_shadow.resources_ok && gl_shadow.moment_array) {
    return gl_shadow.moment_array;
  }
  if (!gl_shadow.dummy_moment_array && gl_static.use_shaders && qglTexImage3D) {
    static const GLubyte one_moment[4] = { 255, 255, 0, 255 };
    qglGenTextures(1, &gl_shadow.dummy_moment_array);
    if (gl_shadow.dummy_moment_array) {
      GL_ForceTexture(TMU_SHADOW_MOMENT, gl_shadow.dummy_moment_array);
      qglTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, 1, 1, 1, 0,
                    GL_RGBA, GL_UNSIGNED_BYTE, one_moment);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      qglTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
  }
  return gl_shadow.dummy_moment_array;
}

bool GL_Shadow_HasHardwareCompare(void) {
  return (gl_config.caps & QGL_CAP_SAMPLER_OBJECTS) != 0 &&
         qglGenSamplers && qglDeleteSamplers &&
         qglBindSampler && qglSamplerParameteri;
}

GLuint GL_Shadow_RawSampler(void) {
  if (!GL_Shadow_HasHardwareCompare()) {
    return 0;
  }
  if (!gl_shadow.raw_sampler) {
    qglGenSamplers(1, &gl_shadow.raw_sampler);
    if (gl_shadow.raw_sampler) {
      qglSamplerParameteri(gl_shadow.raw_sampler, GL_TEXTURE_MIN_FILTER,
                           GL_NEAREST);
      qglSamplerParameteri(gl_shadow.raw_sampler, GL_TEXTURE_MAG_FILTER,
                           GL_NEAREST);
      qglSamplerParameteri(gl_shadow.raw_sampler, GL_TEXTURE_WRAP_S,
                           GL_CLAMP_TO_EDGE);
      qglSamplerParameteri(gl_shadow.raw_sampler, GL_TEXTURE_WRAP_T,
                           GL_CLAMP_TO_EDGE);
      qglSamplerParameteri(gl_shadow.raw_sampler, GL_TEXTURE_COMPARE_MODE,
                           GL_NONE);
    }
  }
  return gl_shadow.raw_sampler;
}

GLuint GL_Shadow_CompareSampler(void) {
  if (!GL_Shadow_HasHardwareCompare()) {
    return 0;
  }
  if (!gl_shadow.compare_sampler) {
    qglGenSamplers(1, &gl_shadow.compare_sampler);
    if (gl_shadow.compare_sampler) {
      qglSamplerParameteri(gl_shadow.compare_sampler, GL_TEXTURE_MIN_FILTER,
                           GL_LINEAR);
      qglSamplerParameteri(gl_shadow.compare_sampler, GL_TEXTURE_MAG_FILTER,
                           GL_LINEAR);
      qglSamplerParameteri(gl_shadow.compare_sampler, GL_TEXTURE_WRAP_S,
                           GL_CLAMP_TO_EDGE);
      qglSamplerParameteri(gl_shadow.compare_sampler, GL_TEXTURE_WRAP_T,
                           GL_CLAMP_TO_EDGE);
      qglSamplerParameteri(gl_shadow.compare_sampler, GL_TEXTURE_COMPARE_MODE,
                           GL_COMPARE_REF_TO_TEXTURE);
      qglSamplerParameteri(gl_shadow.compare_sampler, GL_TEXTURE_COMPARE_FUNC,
                           GL_LEQUAL);
    }
  }
  return gl_shadow.compare_sampler;
}

glStateBits_t GL_Shadow_FilterStateBitsForPolicy(
    const shadow_frontend_policy_t *policy) {
  if (!policy || !policy->enabled) {
    return GLS_SHADOW_FILTER_HARD;
  }
  switch (policy->filter_family) {
  case SHADOW_FILTER_HARD:
    return GLS_SHADOW_FILTER_HARD;
  case SHADOW_FILTER_VSM:
  case SHADOW_FILTER_EVSM:
    return GLS_SHADOW_FILTER_MOMENT;
  case SHADOW_FILTER_PCSS:
    return GLS_SHADOW_FILTER_PCSS;
  case SHADOW_FILTER_PCF:
  default:
    return GLS_SHADOW_FILTER_PCF;
  }
}

bool GL_Shadow_SunActive(void) {
  return gl_shadow.sun_active && gl_static.use_shaders;
}

bool GL_Lighting_HasActivePass(void) {
  if (!gl_static.use_shaders) {
    return false;
  }
  if (gl_shadow.sun_active) {
    return true;
  }
  return !(glr.fd.rdflags & RDF_NOWORLDMODEL) &&
         R_MapLights_GetMode() != R_LIGHTING_CLASSIC;
}

GLuint GL_GiGrid_Texture(void) {
  if (!gl_static.gi_grid_tex && gl_static.use_shaders && qglTexImage3D) {
    static const float zero_voxel[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    qglGenTextures(1, &gl_static.gi_grid_tex);
    if (gl_static.gi_grid_tex) {
      GL_ForceTexture(TMU_GI_GRID, gl_static.gi_grid_tex);
      qglTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F, 1, 1, 1, 0,
                    GL_RGBA, GL_FLOAT, zero_voxel);
      qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
      qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
      qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
      qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
      qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    }
  }
  return gl_static.gi_grid_tex;
}

void GL_GiGrid_Update(void) {
  if (!gl_static.use_shaders || !qglTexImage3D) {
    return;
  }
  const r_gi_grid_t *grid = R_MapLights_GetGiGrid();
  if (!grid || !grid->valid) {
    return;
  }
  if (gl_static.gi_grid_tex && gl_static.gi_grid_gen == grid->generation) {
    return;
  }
  if (!gl_static.gi_grid_tex) {
    qglGenTextures(1, &gl_static.gi_grid_tex);
  }
  if (!gl_static.gi_grid_tex) {
    return;
  }
  GL_ForceTexture(TMU_GI_GRID, gl_static.gi_grid_tex);
  if (gl_static.gi_grid_gen != 0 && qglTexSubImage3D) {
    qglTexSubImage3D(GL_TEXTURE_3D, 0, 0, 0, 0,
                     (GLsizei)R_GI_GRID_X, (GLsizei)R_GI_GRID_Y, (GLsizei)R_GI_GRID_Z,
                     GL_RGBA, GL_FLOAT, grid->dynamic_cells);
  } else {
    qglTexImage3D(GL_TEXTURE_3D, 0, GL_RGBA16F,
                  (GLsizei)R_GI_GRID_X, (GLsizei)R_GI_GRID_Y, (GLsizei)R_GI_GRID_Z,
                  0, GL_RGBA, GL_FLOAT, grid->dynamic_cells);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    qglTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
  }
  gl_static.gi_grid_gen = grid->generation;
}

void GL_GiGrid_Shutdown(void) {
  if (gl_static.gi_grid_tex) {
    if (gls.texnums[TMU_GI_GRID] == gl_static.gi_grid_tex) {
      gls.texnums[TMU_GI_GRID] = 0;
    }
    qglDeleteTextures(1, &gl_static.gi_grid_tex);
    gl_static.gi_grid_tex = 0;
  }
  gl_static.gi_grid_gen = 0;
}

bool GL_Shadow_SuppressPlanar(const vec3_t origin, float radius) {
  if (!gl_shadowmaps_skip_planar || gl_shadowmaps_skip_planar->integer == 0) {
    return false;
  }
  if (!gl_shadow.frame_active || !gl_shadow.policy.enabled ||
      !gl_static.use_shaders) {
    return false;
  }
  if (gl_shadowmaps_skip_planar->integer >= 2) {
    return true;
  }
  if (gl_shadow.sun_active) {
    return true;
  }
  if (!origin) {
    return false;
  }
  float ent_r = max(radius, 0.0f);
  for (int i = 0; i < gl_shadow.active_light_sphere_count; i++) {
    const float *s = gl_shadow.active_light_spheres[i];
    float reach = s[3] + ent_r;
    if (DistanceSquared(origin, s) <= reach * reach) {
      return true;
    }
  }
  return false;
}
