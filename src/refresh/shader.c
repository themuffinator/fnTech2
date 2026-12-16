/*
Copyright (C) 2018 Andrey Nazarov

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

#include "common/storage.h"
#include "gl.h"
#include "renderer/fog_params.h"
#include "renderer/light_cookies.h"
#include "renderer/liquids.h"
#include "renderer/material.h"
#include "renderer/render_scale.h"
#include "common/game_profile.h"
#include "q1/q1_client.h"
#include "common/sizebuf.h"

#define MAX_SHADER_CHARS 65536

#define GLSL(x) SZ_Write(buf, CONST_STR_LEN(#x "\n"));
#define GLSF(x) SZ_Write(buf, CONST_STR_LEN(x))
#define GLSP(...) shader_printf(buf, __VA_ARGS__)

cvar_t *gl_bloom_sigma;
static cvar_t *gl_shader_cache;
static cvar_t *gl_clustered_lights;
cvar_t *gl_per_pixel_lighting;

static glUniformDlights_t gl_clustered_dlights_cache;

#define GL_SHADER_CACHE_MAGIC           0x32544E46u // "FNT2"
#define GL_SHADER_CACHE_VERSION         14u
#define GL_SHADER_CACHE_MAX_ENTRIES     2048u
#define GL_SHADER_CACHE_MAX_ENTRY_BYTES (8u * 1024u * 1024u)
#define GL_SHADER_CACHE_MAX_TOTAL_BYTES (32u * 1024u * 1024u)

typedef struct {
  uint32_t magic;
  uint32_t version;
  uint64_t env_fingerprint;
  uint32_t entry_count;
  uint32_t reserved;
} glShaderCacheHeader_t;

typedef struct {
  glProgramKey_t key;
  uint64_t source_hash;
  GLenum binary_format;
  uint32_t binary_size;
} glShaderCacheEntryHeader_t;

typedef struct {
  uint64_t source_hash;
  GLenum format;
  uint32_t size;
  byte *data;
} glShaderCacheEntry_t;

static struct {
  hash_map_t *entries;
  GLint *supported_formats;
  GLint num_supported_formats;
  uint64_t env_fingerprint;
  uint32_t total_bytes;
  uint32_t loaded_count;
  uint32_t hits;
  uint32_t misses;
  bool dirty;
} gl_program_cache;

static char gl_shader_vs_buf[MAX_SHADER_CHARS];
static char gl_shader_fs_buf[MAX_SHADER_CHARS];

static uint64_t shader_fnv1a_update(uint64_t hash, const void *data, size_t len) {
  const byte *bytes = (const byte *)data;
  for (size_t i = 0; i < len; i++) {
    hash ^= (uint64_t)bytes[i];
    hash *= UINT64_C(1099511628211);
  }
  return hash;
}

static uint64_t shader_fnv1a_str(uint64_t hash, const char *s) {
  if (!s)
    return shader_fnv1a_update(hash, "", 1);
  return shader_fnv1a_update(hash, s, strlen(s) + 1);
}

static bool shader_cache_supported(void) {
  return gl_shader_cache && gl_shader_cache->integer &&
         (gl_config.caps & QGL_CAP_PROGRAM_BINARY) &&
         qglGetProgramBinary && qglProgramBinary && qglProgramParameteri &&
         gl_program_cache.num_supported_formats > 0;
}

static bool shader_cache_format_valid(GLenum fmt) {
  for (GLint i = 0; i < gl_program_cache.num_supported_formats; i++) {
    if ((GLenum)gl_program_cache.supported_formats[i] == fmt)
      return true;
  }
  return false;
}

static bool shader_cache_build_path(char *out, size_t out_size) {
  if (FS_Storage_BuildCacheFilePath("gl_program_cache.bin", out, out_size))
    return true;
  const char *dir = (*fs_gamedir) ? fs_gamedir : NULL;
  if (!dir) {
    cvar_t *homedir = Cvar_FindVar("homedir");
    if (homedir && homedir->string && *homedir->string)
      dir = homedir->string;
  }
  if (!dir || !*dir)
    return false;
  return Q_snprintf(out, out_size, "%s/gl_program_cache.bin", dir) < out_size;
}

static uint64_t shader_cache_env_fingerprint(void) {
  uint64_t h = UINT64_C(14695981039346656037);
  h = shader_fnv1a_str(h, (const char *)qglGetString(GL_VENDOR));
  h = shader_fnv1a_str(h, (const char *)qglGetString(GL_RENDERER));
  h = shader_fnv1a_str(h, (const char *)qglGetString(GL_VERSION));
  h = shader_fnv1a_str(h, (const char *)qglGetString(GL_SHADING_LANGUAGE_VERSION));
  uint32_t meta[] = {
      (uint32_t)sizeof(void *),
      (uint32_t)gl_config.ver_gl,
      (uint32_t)gl_config.ver_es,
      (uint32_t)gl_config.ver_sl,
      (uint32_t)gl_config.caps,
      (uint32_t)sizeof(gls.u_block),
      (uint32_t)sizeof(gls.u_dlights),
      (uint32_t)sizeof(gls.u_shadows),
      (uint32_t)sizeof(gls.u_blur),
  };
  h = shader_fnv1a_update(h, meta, sizeof(meta));
  return h;
}

static void shader_cache_init(void) {
  memset(&gl_program_cache, 0, sizeof(gl_program_cache));
  if (!(gl_config.caps & QGL_CAP_PROGRAM_BINARY) || !qglGetProgramBinary ||
      !qglProgramBinary || !qglProgramParameteri)
    return;

  GLint num_formats = 0;
  qglGetIntegerv(GL_NUM_PROGRAM_BINARY_FORMATS, &num_formats);
  if (num_formats <= 0 || num_formats > 256)
    return;

  gl_program_cache.supported_formats =
      R_Mallocz((size_t)num_formats * sizeof(GLint));
  qglGetIntegerv(GL_PROGRAM_BINARY_FORMATS, gl_program_cache.supported_formats);
  gl_program_cache.num_supported_formats = num_formats;
  gl_program_cache.env_fingerprint = shader_cache_env_fingerprint();
  gl_program_cache.entries = HashMap_TagCreate(
      glProgramKey_t, glShaderCacheEntry_t, GL_ProgramKey_Hash,
      GL_ProgramKey_Equal, TAG_RENDERER);

  if (!gl_shader_cache || !gl_shader_cache->integer)
    return;

  char path[MAX_OSPATH];
  if (!shader_cache_build_path(path, sizeof(path)))
    return;

  FILE *fp = fopen(path, "rb");
  if (!fp)
    return;

  glShaderCacheHeader_t hdr;
  if (fread(&hdr, sizeof(hdr), 1, fp) != 1 ||
      hdr.magic != GL_SHADER_CACHE_MAGIC ||
      hdr.version != GL_SHADER_CACHE_VERSION ||
      hdr.env_fingerprint != gl_program_cache.env_fingerprint ||
      hdr.entry_count > GL_SHADER_CACHE_MAX_ENTRIES) {
    fclose(fp);
    return;
  }

  for (uint32_t i = 0; i < hdr.entry_count; i++) {
    glShaderCacheEntryHeader_t eh;
    if (fread(&eh, sizeof(eh), 1, fp) != 1)
      break;
    if (eh.binary_size == 0 || eh.binary_size > GL_SHADER_CACHE_MAX_ENTRY_BYTES ||
        gl_program_cache.total_bytes + eh.binary_size >
            GL_SHADER_CACHE_MAX_TOTAL_BYTES) {
      break;
    }
    byte *data = R_Malloc(eh.binary_size);
    if (fread(data, 1, eh.binary_size, fp) != eh.binary_size) {
      Z_Free(data);
      break;
    }
    if (!shader_cache_format_valid(eh.binary_format)) {
      Z_Free(data);
      continue;
    }
    glShaderCacheEntry_t *existing =
        HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &eh.key);
    if (existing) {
      if (existing->data) {
        gl_program_cache.total_bytes -= existing->size;
        Z_Free(existing->data);
      }
      existing->source_hash = eh.source_hash;
      existing->format = eh.binary_format;
      existing->size = eh.binary_size;
      existing->data = data;
    } else {
      glShaderCacheEntry_t entry = {
          .source_hash = eh.source_hash,
          .format = eh.binary_format,
          .size = eh.binary_size,
          .data = data,
      };
      HashMap_Insert(gl_program_cache.entries, &eh.key, &entry);
      gl_program_cache.loaded_count++;
    }
    gl_program_cache.total_bytes += eh.binary_size;
  }

  fclose(fp);
  if (gl_program_cache.loaded_count > 0) {
    Com_DPrintf("GL shader cache: loaded %u programs (%u bytes)\n",
                gl_program_cache.loaded_count, gl_program_cache.total_bytes);
  }
}

static void shader_cache_store(glProgramKey_t key, uint64_t source_hash,
                               GLuint program) {
  if (!shader_cache_supported() || !gl_program_cache.entries)
    return;

  GLint bin_len = 0;
  qglGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &bin_len);
  if (bin_len <= 0 || (uint32_t)bin_len > GL_SHADER_CACHE_MAX_ENTRY_BYTES)
    return;

  glShaderCacheEntry_t *existing =
      HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &key);
  if (!existing &&
      HashMap_Size(gl_program_cache.entries) >= GL_SHADER_CACHE_MAX_ENTRIES)
    return;

  uint32_t old_size = existing ? existing->size : 0;
  if (gl_program_cache.total_bytes - old_size + (uint32_t)bin_len >
      GL_SHADER_CACHE_MAX_TOTAL_BYTES)
    return;

  byte *data = R_Malloc((size_t)bin_len);
  GLsizei written = 0;
  GLenum fmt = 0;
  qglGetProgramBinary(program, bin_len, &written, &fmt, data);
  if (written <= 0 || written > bin_len || !shader_cache_format_valid(fmt)) {
    Z_Free(data);
    return;
  }

  if (existing) {
    if (existing->data)
      Z_Free(existing->data);
    gl_program_cache.total_bytes -= old_size;
    existing->source_hash = source_hash;
    existing->format = fmt;
    existing->size = (uint32_t)written;
    existing->data = data;
  } else {
    glShaderCacheEntry_t entry = {
        .source_hash = source_hash,
        .format = fmt,
        .size = (uint32_t)written,
        .data = data,
    };
    HashMap_Insert(gl_program_cache.entries, &key, &entry);
  }
  gl_program_cache.total_bytes += (uint32_t)written;
  gl_program_cache.dirty = true;
}

static void shader_cache_save_file(void) {
  if (!gl_program_cache.entries || !gl_program_cache.dirty ||
      !shader_cache_supported())
    return;

  uint32_t count = HashMap_Size(gl_program_cache.entries);
  if (count == 0)
    return;

  char path[MAX_OSPATH];
  if (!shader_cache_build_path(path, sizeof(path)))
    return;

  char tmp_path[MAX_OSPATH];
  if (Q_snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", path) >= sizeof(tmp_path))
    return;

  FS_CreatePath(path);
  FILE *fp = fopen(tmp_path, "wb");
  if (!fp)
    return;

  uint32_t valid_count = 0;
  for (uint32_t i = 0; i < count; i++) {
    glShaderCacheEntry_t *e =
        HashMap_GetValue(glShaderCacheEntry_t, gl_program_cache.entries, i);
    if (e && e->data && e->size > 0)
      valid_count++;
  }
  glShaderCacheHeader_t hdr = {
      .magic = GL_SHADER_CACHE_MAGIC,
      .version = GL_SHADER_CACHE_VERSION,
      .env_fingerprint = gl_program_cache.env_fingerprint,
      .entry_count = valid_count,
      .reserved = 0,
  };
  bool write_ok = (fwrite(&hdr, sizeof(hdr), 1, fp) == 1);
  for (uint32_t i = 0; i < count && write_ok; i++) {
    glProgramKey_t *pkey =
        HashMap_GetKey(glProgramKey_t, gl_program_cache.entries, i);
    glShaderCacheEntry_t *e =
        HashMap_GetValue(glShaderCacheEntry_t, gl_program_cache.entries, i);
    if (!pkey || !e || !e->data || !e->size)
      continue;
    glShaderCacheEntryHeader_t eh = {
        .key = *pkey,
        .source_hash = e->source_hash,
        .binary_format = e->format,
        .binary_size = e->size,
    };
    if (fwrite(&eh, sizeof(eh), 1, fp) != 1 ||
        fwrite(e->data, 1, e->size, fp) != e->size) {
      write_ok = false;
    }
  }
  if (fclose(fp) != 0)
    write_ok = false;

  if (write_ok) {
#ifdef _WIN32
    remove(path);
#endif
    if (rename(tmp_path, path) == 0) {
      gl_program_cache.dirty = false;
      Com_DPrintf("GL shader cache: saved %u programs (%u bytes, %u hits, %u misses)\n",
                  valid_count, gl_program_cache.total_bytes,
                  gl_program_cache.hits, gl_program_cache.misses);
      return;
    }
  }
  remove(tmp_path);
}

void GL_Shader_FlushCacheIfDirty(void) {
  shader_cache_save_file();
}

static inline glProgramKey_t shader_make_aux_key(uint64_t aux_id) {
  glProgramKey_t k;
  k.core_bits = aux_id;
  k.ext_bits = 0;
  k.variant_flags = 0;
  k.key_version = 0x80000000u | GL_PROGRAM_KEY_VERSION;
  return k;
}

GLuint GL_Shader_CacheLoadAux(uint64_t aux_id, const char *src, size_t src_len,
                              uint64_t *out_source_hash) {
  glProgramKey_t key = shader_make_aux_key(aux_id);
  uint64_t h = UINT64_C(14695981039346656037);
  h = shader_fnv1a_update(h, &key, sizeof(key));
  if (src && src_len)
    h = shader_fnv1a_update(h, src, src_len);
  if (out_source_hash)
    *out_source_hash = h;

  if (!shader_cache_supported() || !gl_program_cache.entries)
    return 0;

  glShaderCacheEntry_t *entry =
      HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &key);
  if (!entry || !entry->data || entry->size == 0 ||
      entry->source_hash != h || !shader_cache_format_valid(entry->format))
    return 0;

  GLuint prog = qglCreateProgram();
  if (!prog)
    return 0;

  qglProgramBinary(prog, entry->format, entry->data, (GLsizei)entry->size);
  GLint status = 0;
  qglGetProgramiv(prog, GL_LINK_STATUS, &status);
  if (status) {
    gl_program_cache.hits++;
    return prog;
  }
  qglDeleteProgram(prog);
  return 0;
}

void GL_Shader_CacheStoreAux(uint64_t aux_id, uint64_t source_hash,
                             GLuint program) {
  if (!program || !shader_cache_supported() || !gl_program_cache.entries)
    return;
  gl_program_cache.misses++;
  shader_cache_store(shader_make_aux_key(aux_id), source_hash, program);
}

static void shader_cache_shutdown(void) {
  if (gl_program_cache.entries) {
    uint32_t count = HashMap_Size(gl_program_cache.entries);
    if (gl_program_cache.dirty && shader_cache_supported() && count > 0) {
      shader_cache_save_file();
    } else if (gl_program_cache.hits > 0 || gl_program_cache.misses > 0) {
      Com_DPrintf("GL shader cache: %u hits, %u misses (unchanged)\n",
                  gl_program_cache.hits, gl_program_cache.misses);
    }

    for (uint32_t i = 0; i < count; i++) {
      glShaderCacheEntry_t *e =
          HashMap_GetValue(glShaderCacheEntry_t, gl_program_cache.entries, i);
      if (e && e->data) {
        Z_Free(e->data);
        e->data = NULL;
      }
    }
    HashMap_Destroy(gl_program_cache.entries);
    gl_program_cache.entries = NULL;
  }

  if (gl_program_cache.supported_formats) {
    Z_Free(gl_program_cache.supported_formats);
    gl_program_cache.supported_formats = NULL;
  }
  gl_program_cache.num_supported_formats = 0;
  gl_program_cache.dirty = false;
}

q_unused q_printf(2, 3) static void shader_printf(sizebuf_t *buf, const char *fmt, ...) {
  va_list ap;
  size_t len;

  Q_assert(buf->cursize <= buf->maxsize);

  va_start(ap, fmt);
  len = Q_vsnprintf((char *)buf->data + buf->cursize,
                    buf->maxsize - buf->cursize, fmt, ap);
  va_end(ap);

  Q_assert(len <= buf->maxsize - buf->cursize);
  buf->cursize += len;
}

static void write_header(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  if (ext_bits & GLSEXT_BINDLESS_WORLD) {
    GLSF("#version 460\n");
    return;
  }
  const bool need_ssbo =
#if USE_MD5
      ((bits & GLS_MESH_MD5) && (gl_config.caps & QGL_CAP_SHADER_STORAGE)) ||
#endif
      ((bits & (GLS_CLUSTERED_LIGHTS | GLS_DYNAMIC_LIGHTS)) &&
       (gl_config.caps & QGL_CAP_SHADER_STORAGE)) ||
      ((ext_bits & (GLSEXT_INSTANCED_MESH | GLSEXT_INSTANCED_PARTICLE)) != 0) ||
      (((ext_bits & (GLSEXT_ENHANCED_FX | GLSEXT_FX_DISTORTION)) != 0) &&
       ((gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0));
  const bool need_float_bits =
      (ext_bits & (GLSEXT_ENHANCED_FX | GLSEXT_FX_DISTORTION | GLSEXT_BLOOD_DECALS)) != 0;
  if (need_ssbo) {
    if (gl_config.ver_es)
      GLSF("#version 310 es\n");
    else
      GLSF("#version 430\n");
  } else if (gl_config.ver_es) {
    GLSF("#version 300 es\n");
  } else if (need_float_bits && gl_config.ver_sl >= QGL_VER(3, 30)) {
    GLSF("#version 330\n");
  } else if (gl_config.ver_sl >= QGL_VER(1, 40)) {
    GLSF("#version 140\n");
  } else {
    GLSF("#version 130\n");
    GLSF("#extension GL_ARB_uniform_buffer_object : require\n");
  }

  if (gl_config.ver_es) {
    GLSL(precision highp float;)
    GLSL(precision highp int;)
    GLSL(precision highp sampler2D;)
    GLSL(precision highp sampler2DArray;)
    GLSL(precision highp sampler2DArrayShadow;)
    GLSL(precision highp sampler3D;)
    GLSL(precision highp samplerCube;)
    GLSL(precision highp sampler2DShadow;)
    GLSL(precision highp samplerCubeShadow;)
  }
}

static void write_block(sizebuf_t *buf, glStateBits_t bits) {
  GLSF("layout(std140) uniform Uniforms {\n");
  GLSL(mat4 m_model; mat4 m_view_proj; mat4 m_mvp;);

  if (bits & GLS_MESH_ANY) {
    GLSL(vec3 u_old_scale; vec3 u_new_scale; vec3 u_translate; vec3 u_shadedir;
         vec4 u_color; vec4 u_colorize; float pad_1; float pad_2; float pad_3;
         uint u_weight_ofs; uint u_jointnum_ofs; float u_shellscale;
         float u_backlerp; float u_frontlerp;)
  } else {
    GLSL(mat4 m_sky[2];)
  }

  GLSL(float u_time; float u_modulate; float u_add; float u_intensity;
       float u_intensity2; float u_fog_sky_factor; vec2 w_amp; vec2 w_phase;
       vec2 u_scroll; vec4 u_fog_color; vec4 u_heightfog_start;
       vec4 u_heightfog_end; float u_heightfog_density;
       float u_heightfog_falloff; float u_refract_scale; float u_refract_pad;
       vec4 u_dof_params; vec4 u_dof_screen; vec4 u_vieworg;
       vec4 u_crt_params; vec4 u_crt_params2; vec4 u_crt_texel;
       vec4 u_crt_signal; vec4 u_crt_display;
       vec4 u_postfx_bloom; vec4 u_postfx_bloom2; vec4 u_postfx_bloom_pass;
       vec4 u_postfx_hdr; vec4 u_postfx_hdr2;
       vec4 u_postfx_color; vec4 u_postfx_tint; vec4 u_postfx_auto;
       vec4 u_postfx_split_shadow; vec4 u_postfx_split_highlight;
       vec4 u_postfx_split_params; vec4 u_postfx_lut; vec4 u_viewdir;
       vec4 u_postfx_voodoo; vec4 u_postfx_voodoo2; vec4 u_retro_3d;
       vec4 u_fx_params; mat4 m_reflect_vp;
       vec4 u_hdr_out_params; vec4 u_hdr_out_params2;
       vec4 u_present_fx; vec4 u_present_fx2; vec4 u_present_fx3;
       vec4 u_ripple_pos[4]; vec4 u_ripple_params[4];
       vec4 u_r11_lighting; vec4 u_r11_sun_dir; vec4 u_r11_sun_color;
       vec4 u_r11_sky_ambient; vec4 u_r11_gi_mins; vec4 u_r11_gi_inv_size;
       vec4 u_r11_ssao;
       vec4 u_r12_vol; vec4 u_r12_vol2;
       vec4 u_r10_pbr; vec4 u_r10_pbr2; vec4 u_r10_mat;
       vec4 u_r16_pbr_ext; vec4 u_r16_mat_ext; vec4 u_r16_mat_sss;
       vec4 u_r18_params; vec4 u_r18_params2;
       vec4 u_r14_ssr; vec4 u_r14_contact; vec4 u_r14_contact_dir; vec4 u_r15_cookies;
       vec4 u_r19_taa; mat4 u_r19_reproj;
       vec4 u_liquid_wave; vec4 u_liquid_optics; vec4 u_liquid_surface;
       vec4 u_liquid_bounds; vec4 u_liquid_flags;
       vec4 u_liquid_view_right; vec4 u_liquid_view_up;
       mat4 m_inv_view_proj;
       vec4 u_liquid_vol_min[8]; vec4 u_liquid_vol_max[8];
       vec4 u_liquid_vol_info;
       vec4 u_liquid_haze_grid; vec4 u_liquid_haze_params;
       vec4 u_motion_blur;
       vec4 u_efx_params; vec4 u_efx_viewmodel; vec4 u_efx_screen;)
  GLSF("};\n");
}

static void write_dynamic_light_block(sizebuf_t *buf, glStateBits_t bits) {
  GLSL(struct dlight_t {
    vec3 position;
    float radius;
    vec4 color;
    vec4 cone;
    vec4 shadow_pages0;
    vec4 shadow_pages1;
  };)
  GLSF("#define DLIGHT_CUTOFF 64.0\n");
  GLSF("layout(std140) uniform DynamicLights {\n");
  GLSF("#define MAX_DLIGHTS " STRINGIFY(MAX_DLIGHTS) "\n");
  GLSL(int num_dlights; int receiver_flags; int dpad_2; int dpad_3;
       vec4 cluster_view_right;
       vec4 cluster_view_up;
       vec4 cluster_view_forward;
       vec4 cluster_view_origin;
       vec4 cluster_viewport;
       vec4 cluster_depth;
       dlight_t dlights[MAX_DLIGHTS];)
  GLSF("};\n");
  GLSF("#define RECEIVER_NO_SHADOWS 1\n");
  if ((bits & GLS_CLUSTERED_LIGHTS) &&
      (gl_config.caps & QGL_CAP_SHADER_STORAGE)) {
    GLSL(layout(std430, binding = 2) readonly buffer LightClusters {
      uvec4 b_light_clusters[];
    };
    layout(std430, binding = 3) readonly buffer LightRecords {
      dlight_t b_light_records[];
    };)
  }
}

static void write_shadow_page_block(sizebuf_t *buf, glStateBits_t bits) {
  const glStateBits_t filter_spec = bits & GLS_SHADOW_FILTER_MASK;
  const bool hw_cmp = GL_Shadow_HasHardwareCompare();
  const bool use_ssbo_pages = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
  GLSL(struct shadow_page_t {
    mat4 matrix;
    vec4 params;
    vec4 location;
  };)
  GLSF("layout(std140) uniform ShadowPages {\n");
  GLSF("#define MAX_SHADOW_PAGES_UBO " STRINGIFY(GL_SHADOW_MAX_PAGES_UBO) "\n");
  GLSL(vec4 shadow_global;
       vec4 shadow_sun;
       vec4 shadow_moment_tuning;
       shadow_page_t shadow_pages[MAX_SHADOW_PAGES_UBO];)
  GLSF("};\n");
  if (use_ssbo_pages) {
    GLSL(layout(std430, binding = 4) readonly buffer ShadowPageBuffer {
      shadow_page_t b_shadow_pages[];
    };
    shadow_page_t shadow_get_page(int page) {
      return b_shadow_pages[page];
    })
  } else {
    GLSL(shadow_page_t shadow_get_page(int page) {
      return shadow_pages[page];
    })
  }
  GLSL(uniform sampler3D u_gi_grid;)
  if (filter_spec == GLS_SHADOW_FILTER_MOMENT) {
    GLSL(uniform sampler2DArray u_shadowmoments;)
  } else if (filter_spec == GLS_SHADOW_FILTER_PCSS) {
    GLSL(uniform sampler2DArray u_shadowmap;)
    if (hw_cmp) {
      GLSL(uniform sampler2DArrayShadow u_shadowmap_cmp;)
    }
  } else {
    if (hw_cmp) {
      GLSL(uniform sampler2DArrayShadow u_shadowmap_cmp;)
    } else {
      GLSL(uniform sampler2DArray u_shadowmap;)
    }
  }
}

static void write_dynamic_lights(sizebuf_t *buf, glStateBits_t bits, bool pbr_mat) {
  const glStateBits_t filter_spec = bits & GLS_SHADOW_FILTER_MASK;
  const bool hw_cmp = GL_Shadow_HasHardwareCompare();
  const bool has_tex_gather = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;

  GLSL(vec4 r11_sample_gi_grid(vec3 world_pos) {
    if (u_r11_gi_mins.w < 0.5)
      return vec4(0.0, 0.0, 0.0, u_r11_gi_inv_size.w);
    vec3 uvw = clamp((world_pos - u_r11_gi_mins.xyz) * u_r11_gi_inv_size.xyz,
                     vec3(0.03125, 0.03125, 0.0625),
                     vec3(0.96875, 0.96875, 0.9375));
    return texture(u_gi_grid, uvw);
  })

  if (filter_spec == GLS_SHADOW_FILTER_PCSS ||
      (!hw_cmp && filter_spec != GLS_SHADOW_FILTER_MOMENT)) {
    GLSF("float shadow_raw_depth_split(float base_l, int dyn_l, vec2 uv) {\n"
         "  float d = texture(u_shadowmap, vec3(uv, base_l)).r;\n"
         "  if (dyn_l >= 0) {\n"
         "    d = min(d, texture(u_shadowmap, vec3(uv, float(dyn_l))).r);\n"
         "  }\n"
         "  return d;\n"
         "}\n"
         "float shadow_raw_depth(float layer, vec2 uv) {\n"
         "  int p = int(floor(layer + 0.5));\n"
         "  return shadow_raw_depth_split(float(p & 511), (p >> 9) - 1, uv);\n"
         "}\n");
  }

  if (filter_spec != GLS_SHADOW_FILTER_MOMENT) {
    if (hw_cmp) {
      GLSF("float shadow_compare_depth_split(float base_l, int dyn_l, vec2 uv, float depth) {\n"
           "  float v = texture(u_shadowmap_cmp, vec4(uv, base_l, depth));\n"
           "  if (dyn_l >= 0 && v > 0.001) {\n"
           "    v = min(v, texture(u_shadowmap_cmp, vec4(uv, float(dyn_l), depth)));\n"
           "  }\n"
           "  return v;\n"
           "}\n"
           "float shadow_compare_depth(float layer, vec2 uv, float depth) {\n"
           "  int p = int(floor(layer + 0.5));\n"
           "  return shadow_compare_depth_split(float(p & 511), (p >> 9) - 1, uv, depth);\n"
           "}\n");
    } else {
      GLSF("float shadow_compare_depth_split(float base_l, int dyn_l, vec2 uv, float depth) {\n"
           "  float d0 = texture(u_shadowmap, vec3(uv, base_l)).r;\n"
           "  if (depth > d0) return 0.0;\n"
           "  if (dyn_l >= 0) {\n"
           "    float d1 = texture(u_shadowmap, vec3(uv, float(dyn_l))).r;\n"
           "    if (depth > d1) return 0.0;\n"
           "  }\n"
           "  return 1.0;\n"
           "}\n"
           "float shadow_compare_depth(float layer, vec2 uv, float depth) {\n"
           "  int p = int(floor(layer + 0.5));\n"
           "  return shadow_compare_depth_split(float(p & 511), (p >> 9) - 1, uv, depth);\n"
           "}\n");
    }
  }

  if (filter_spec == GLS_SHADOW_FILTER_PCF ||
      filter_spec == GLS_SHADOW_FILTER_PCSS) {
    GLSL(const vec2 k_shadow_poisson[16] = vec2[16](
        vec2(-0.187,  0.104), vec2( 0.289, -0.237),
        vec2(-0.412, -0.356), vec2( 0.068,  0.491),
        vec2( 0.562,  0.198), vec2(-0.578,  0.264),
        vec2(-0.129, -0.648), vec2( 0.421, -0.589),
        vec2( 0.742, -0.258), vec2(-0.784, -0.142),
        vec2(-0.521,  0.662), vec2( 0.492,  0.678),
        vec2( 0.892,  0.341), vec2(-0.867,  0.419),
        vec2(-0.298, -0.918), vec2( 0.196,  0.942));)

    GLSL(mat2 shadow_disk_rotation() {
      float angle = fract(52.9829189 *
                          fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) *
                    6.28318530718;
      float s = sin(angle);
      float c = cos(angle);
      return mat2(c, -s, s, c);
    })

    GLSL(vec2 shadow_receiver_plane_bias(mat4 m, vec4 clip, vec3 normal) {
      vec3 ndc = clip.xyz / clip.w;
      vec3 r0 = vec3(m[0][0], m[1][0], m[2][0]);
      vec3 r1 = vec3(m[0][1], m[1][1], m[2][1]);
      vec3 r2 = vec3(m[0][2], m[1][2], m[2][2]);
      vec3 r3 = vec3(m[0][3], m[1][3], m[2][3]);
      vec3 gu = r0 - ndc.x * r3;
      vec3 gv = r1 - ndc.y * r3;
      vec3 gz = r2 - ndc.z * r3;
      vec3 tu = cross(gv, normal);
      vec3 tv = cross(normal, gu);
      float denom = dot(gu, tu);
      float scale = length(gu) * length(gv);
      if (abs(denom) <= max(scale * 1e-3, 1e-12))
        return vec2(0.0);
      return vec2(dot(gz, tu), dot(gz, tv)) / denom;
    })

    GLSF("float shadow_pcf_depth_rot(int page, vec2 uv, vec2 uv_min, vec2 uv_max,\n"
         "                           float uv_scale, float tc_z, float bias,\n"
         "                           float radius_texels, mat2 rot,\n"
         "                           vec2 rp_bias, int tap_count) {\n"
         "  shadow_page_t sp = shadow_get_page(page);\n"
         "  int lp = int(floor(sp.location.x + 0.5));\n"
         "  float base_l = float(lp & 511);\n"
         "  int dyn_l = (lp >> 9) - 1;\n"
         "  float depth = tc_z - bias;\n"
         "  float radius_uv = sp.params.y * radius_texels * 1.6;\n"
         "  float max_rp_shift = min(bias * 2.5, 0.0015);\n"
         "  if (u_r18_params.x > 0.5) {\n"
         "    int vtaps = clamp(int(u_r18_params.y + 0.5), 5, 9);\n"
         "    float bn = ");
    if (pbr_mat) {
      GLSF("texelFetch(u_brdf_lut, ivec2(gl_FragCoord.xy) & 63, 0).b;\n");
    } else {
      GLSF("fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n");
    }
    GLSF("    float angle0 = bn * 6.2831853 + u_r18_params.w;\n"
         "    float acc = 0.0;\n"
         "    for (int i = 0; i < 9; i++) {\n"
         "      if (i >= vtaps) break;\n"
         "      float rr = sqrt((float(i) + 0.5) / float(vtaps));\n"
         "      float th = float(i) * 2.3999632 + angle0;\n"
         "      vec2 off = vec2(cos(th), sin(th)) * (rr * radius_uv);\n"
         "      vec2 tap_uv = clamp(uv + off, uv_min, uv_max);\n"
         "      float tap_z = depth + clamp(dot(tap_uv - uv, rp_bias), -max_rp_shift, max_rp_shift * 0.5);\n"
         "      acc += shadow_compare_depth_split(base_l, dyn_l, tap_uv, tap_z);\n"
         "    }\n"
         "    return acc / float(vtaps);\n"
         "  }\n"
         "  mat2 scaled_rot = rot * radius_uv;\n"
         "  float result = 0.0;\n"
         "  for (int i = 0; i < tap_count; i++) {\n"
         "    vec2 tap_uv = clamp(uv + scaled_rot * k_shadow_poisson[i], uv_min, uv_max);\n"
         "    float tap_z = depth + clamp(dot(tap_uv - uv, rp_bias), -max_rp_shift, max_rp_shift * 0.5);\n"
         "    result += shadow_compare_depth_split(base_l, dyn_l, tap_uv, tap_z);\n"
         "  }\n"
         "  return result / float(tap_count);\n"
         "}\n");
  }

  if (filter_spec == GLS_SHADOW_FILTER_PCSS) {
    GLSL(float shadow_pcss_depth(int page, vec2 uv, vec2 uv_min, vec2 uv_max,
                                 float uv_scale, float tc_z, float bias,
                                 vec2 rp_bias) {
      shadow_page_t sp = shadow_get_page(page);
      float layer = sp.location.x;
      float texel_uv = sp.params.y;
      float receiver = tc_z - bias;
      mat2 rot = shadow_disk_rotation();
      float search_uv = texel_uv * 4.5;
      float max_rp_shift = min(bias * 3.5, 0.0020);
      mat2 search_rot = rot * search_uv;
      float blockers = 0.0;
      float blocker_depth = 0.0;
      float center_vis = 1.0;)
    if (has_tex_gather) {
      GLSF("  int p_g = int(floor(layer + 0.5));\n"
           "  float base_g = float(p_g & 511);\n"
           "  int dyn_g = (p_g >> 9) - 1;\n"
           "  vec4 g4 = textureGather(u_shadowmap, vec3(clamp(uv, uv_min, uv_max), base_g), 0);\n"
           "  if (dyn_g >= 0) {\n"
           "    g4 = min(g4, textureGather(u_shadowmap, vec3(clamp(uv, uv_min, uv_max), float(dyn_g)), 0));\n"
           "  }\n"
           "  vec4 blk = vec4(lessThan(g4, vec4(receiver)));\n"
           "  float g_cnt = dot(blk, vec4(1.0));\n"
           "  center_vis = 1.0 - g_cnt * 0.25;\n"
           "  if (g_cnt > 0.0) {\n"
           "    blocker_depth += dot(g4, blk) * 0.5;\n"
           "    blockers += g_cnt * 0.5;\n"
           "  }\n");
    } else {
      GLSL(float c_depth = shadow_raw_depth(layer, clamp(uv, uv_min, uv_max));
           if (c_depth < receiver) {
             blocker_depth += c_depth;
             blockers += 1.0;
             center_vis = 0.0;
           })
    }
    GLSL(
      for (int i = 0; i < 12; i++) {
        vec2 tap_uv = clamp(uv + search_rot * k_shadow_poisson[i], uv_min, uv_max);
        float sample_depth = shadow_raw_depth(layer, tap_uv);
        float rp_ofs = clamp(dot(tap_uv - uv, rp_bias), -max_rp_shift, max_rp_shift * 0.5);
        float tap_receiver = receiver + rp_ofs;
        if (sample_depth < tap_receiver) {
          blocker_depth += sample_depth - rp_ofs;
          blockers += 1.0;
        }
      }
      if (blockers <= 0.0)
        return center_vis;
      blocker_depth = min(blocker_depth / blockers, receiver);
      mat4 m = sp.matrix;
      vec3 w_row = vec3(m[0][3], m[1][3], m[2][3]);
      float penumbra_ratio;
      if (dot(w_row, w_row) > 0.25) {
        float proj_a = 0.5 * (1.0 + length(vec3(m[0][2], m[1][2], m[2][2])));
        penumbra_ratio = (receiver - blocker_depth) / max(proj_a - receiver, 0.0005) * 10.0;
      } else {
        float inv_ortho = 0.5 * length(vec3(m[0][0], m[1][0], m[2][0]));
        float inv_depth = max(0.5 * length(vec3(m[0][2], m[1][2], m[2][2])), 1e-6);
        float world_dist = (receiver - blocker_depth) / inv_depth;
        float view_res = uv_scale / max(texel_uv, 1e-6);
        float sun_tan_half = max(u_r11_sun_dir.w, 0.001);
        penumbra_ratio = world_dist * (sun_tan_half * 2.0) * inv_ortho * view_res;
      }
      float penumbra = clamp(penumbra_ratio, 0.45, 6.0);
      penumbra = min(penumbra * max(shadow_global.z, 0.25), 9.0);
      float pcf = shadow_pcf_depth_rot(page, uv, uv_min, uv_max, uv_scale, tc_z,
                                       bias, penumbra, rot, rp_bias, 15);
      return (pcf * 15.0 + center_vis) * (1.0 / 16.0);
    })
  }

  if (filter_spec == GLS_SHADOW_FILTER_MOMENT) {
    GLSL(float shadow_chebyshev(vec2 moments, float t, float min_var, float bleed) {
      if (t <= moments.x)
        return 1.0;
      float variance = max(moments.y - moments.x * moments.x, min_var);
      float d = t - moments.x;
      float p = variance / (variance + d * d);
      return clamp((p - bleed) / (1.0 - bleed), 0.0, 1.0);
    })

    GLSL(float shadow_moment_factor(int page, vec2 uv, float uv_scale,
                                    float tc_z, float clip_w, float bias,
                                    float filter_mode) {
      shadow_page_t sp = shadow_get_page(page);
      float layer = sp.location.x;
      float texel_uv = sp.params.y;
      float near_z = sp.location.z;
      float inv_range = sp.location.w;
      float depth;
      if (inv_range > 0.0) {
        float lin_bias = max(0.0004, inv_range * 0.25);
        depth = clamp((clip_w - near_z) * inv_range - lin_bias, 0.0, 1.0);
      } else {
        depth = clamp(tc_z - min(bias, 0.0012), 0.0, 1.0);
      }
      float softness = max(shadow_global.z, 0.25);
      float lod = clamp(log2(max(softness, 1.0)) * 0.5, 0.0, 1.5);
      float r = texel_uv * softness * 0.85;
      float pad = (uv_scale < 0.999) ? (2.0 * texel_uv) : (0.5 * texel_uv);
      vec2 m_min = vec2(min(pad, 0.5 * uv_scale));
      vec2 m_max = vec2(max(uv_scale - pad, m_min.x));
      vec2 o1 = vec2( r,  r * 0.5);
      vec2 o2 = vec2(-r * 0.5,  r);
      vec4 moments =
          textureLod(u_shadowmoments, vec3(clamp(uv,      m_min, m_max), layer), lod) * 0.28 +
          textureLod(u_shadowmoments, vec3(clamp(uv + o1, m_min, m_max), layer), lod) * 0.18 +
          textureLod(u_shadowmoments, vec3(clamp(uv - o1, m_min, m_max), layer), lod) * 0.18 +
          textureLod(u_shadowmoments, vec3(clamp(uv + o2, m_min, m_max), layer), lod) * 0.18 +
          textureLod(u_shadowmoments, vec3(clamp(uv - o2, m_min, m_max), layer), lod) * 0.18;

      float min_var_scale = max(shadow_moment_tuning.x, 1e-6);
      float fp_eps = max(shadow_moment_tuning.z, 1e-6);
      if (filter_mode > 2.5) {
        float e = max(shadow_moment_tuning.y, 1.0);
        float x = 2.0 * depth - 1.0;
        float pos = exp(clamp(e * x, -e, e));
        float neg = -exp(clamp(-e * x, -e, e));
        float pos_var = max(fp_eps * pos * pos, min_var_scale * e * e * pos * pos);
        float neg_var = max(fp_eps * neg * neg, min_var_scale * e * e * neg * neg);
        float p_pos = shadow_chebyshev(moments.xy, pos, pos_var, 0.22);
        float p_neg = shadow_chebyshev(moments.zw, neg, neg_var, 0.22);
        return min(p_pos, p_neg);
      }
      float vsm_min_var = max(min_var_scale, fp_eps * 0.12);
      return shadow_chebyshev(moments.xy, depth, vsm_min_var, 0.30);
    })
  }

  GLSL(float shadow_sample_page_covered(float page_value, vec3 world_pos,
                                        vec3 normal, out float covered) {
    covered = 0.0;
    if (page_value < 0.0)
      return 1.0;
    int page = int(page_value + 0.5);
    if (page >= int(shadow_global.x))
      return 1.0;

    shadow_page_t sp = shadow_get_page(page);
    float n_off = sp.params.w;
    if (sp.location.w <= 0.0 && n_off > 0.0) {
      float sc = clamp(dot(normal, -u_r11_sun_dir.xyz), 0.0, 1.0);
      float sin_theta = sqrt(max(1.0 - sc * sc, 0.0));
      n_off *= mix(0.25, 1.0, sin_theta);
    }
    vec3 sample_pos = world_pos + normal * n_off;
    vec4 clip = sp.matrix * vec4(sample_pos, 1.0);
    if (clip.w <= 0.0)
      return 1.0;

    float inv_w = 0.5 / clip.w;
    vec3 tc = clip.xyz * inv_w + vec3(0.5);
    if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0))))
      return 1.0;

    covered = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));
    float uv_scale = sp.location.y;
    if (uv_scale <= 0.0)
      uv_scale = 1.0;
    float texel_uv = sp.params.y;
    vec2 uv = tc.xy * uv_scale;
    vec2 uv_min = vec2(min(0.5 * texel_uv, 0.5 * uv_scale));
    vec2 uv_max = vec2(max(uv_scale - 0.5 * texel_uv, uv_min.x));
    float raw_bias = sp.params.z;
    float near_z = sp.location.z;
    float inv_range = sp.location.w;
    float bias;
    if (inv_range > 0.0 && raw_bias > 0.0) {
      float persp_scale = near_z / max(clip.w * clip.w, near_z * near_z);
      float seam_guard = mix(1.35, 1.0, smoothstep(0.0, 0.06, covered));
      bias = clamp(raw_bias * persp_scale * seam_guard, 0.000004, 0.004);
    } else {
      bias = raw_bias;
    })
  if (filter_spec == GLS_SHADOW_FILTER_HARD) {
    GLSL(float result = shadow_compare_depth(sp.location.x,
                                             clamp(uv, uv_min, uv_max),
                                             tc.z - bias);)
  } else if (filter_spec == GLS_SHADOW_FILTER_PCF) {
    GLSL(vec2 rp_bias = shadow_receiver_plane_bias(sp.matrix,
                                                   clip, normal) / uv_scale;
         if (inv_range > 0.0) {
           float slope_extra = clamp(length(rp_bias) * texel_uv * 0.35, 0.0, 0.0012);
           bias = min(bias + slope_extra, 0.004);
         }
         float result = shadow_pcf_depth_rot(page, uv, uv_min, uv_max, uv_scale,
                                             tc.z, bias,
                                             max(shadow_global.z, 0.25),
                                             shadow_disk_rotation(),
                                             rp_bias, 12);)
  } else if (filter_spec == GLS_SHADOW_FILTER_MOMENT) {
    GLSL(float result = shadow_moment_factor(page, uv, uv_scale, tc.z, clip.w,
                                             bias, sp.params.x);)
  } else {
    GLSL(float filter_mode = sp.params.x;
         vec2 rp_bias = shadow_receiver_plane_bias(sp.matrix,
                                                   clip, normal) / uv_scale;
         if (inv_range > 0.0) {
           float slope_extra = clamp(length(rp_bias) * texel_uv * 0.35, 0.0, 0.0012);
           bias = min(bias + slope_extra, 0.004);
         }
         float result = (filter_mode > 3.5)
             ? shadow_pcss_depth(page, uv, uv_min, uv_max, uv_scale, tc.z,
                                 bias, rp_bias)
             : shadow_pcf_depth_rot(page, uv, uv_min, uv_max, uv_scale, tc.z,
                                    bias, max(shadow_global.z, 0.25),
                                    shadow_disk_rotation(),
                                    rp_bias, 12);)
  }
  GLSL(result = clamp(result, 0.0, 1.0);
    return mix(1.0, result, clamp(shadow_global.y, 0.0, 1.0));
  })

  GLSL(float shadow_sample_page(float page_value, vec3 world_pos, vec3 normal) {
    float covered = 0.0;
    return shadow_sample_page_covered(page_value, world_pos, normal, covered);
  })

  GLSL(float shadow_point_page(dlight_t light, vec3 light_to_frag) {
    vec3 adir = abs(light_to_frag);
    int face;
    if (adir.x >= adir.y && adir.x >= adir.z) {
      face = light_to_frag.x >= 0.0 ? 0 : 1;
    } else if (adir.y >= adir.z) {
      face = light_to_frag.y >= 0.0 ? 2 : 3;
    } else {
      face = light_to_frag.z >= 0.0 ? 4 : 5;
    }
    return face < 4 ? light.shadow_pages0[face] : light.shadow_pages1[face - 4];
  })

  GLSL(float shadow_factor_for_light(dlight_t light, vec3 world_pos, vec3 normal) {
    if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0)
      return 1.0;
    float kind = light.shadow_pages1.z;
    if (kind < 0.5)
      return 1.0;
    float page = kind < 1.5
        ? shadow_point_page(light, world_pos - light.position)
        : light.shadow_pages0.x;
    return shadow_sample_page(page, world_pos, normal);
  })

  GLSL(float shadow_sun_factor(vec3 world_pos, vec3 normal) {
    if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0)
      return 1.0;
    if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0)
      return 1.0;
    float unclamped_view_z = dot(world_pos - u_vieworg.xyz, u_viewdir.xyz);
    if (unclamped_view_z < -128.0)
      return 1.0;
    int first_page = int(shadow_sun.x + 0.5);
    int page_count = int(shadow_sun.y + 0.5);
    bool has_far_map = (u_r11_sky_ambient.a > 0.5);
    for (int i = 0; i < 4; i++) {
      if (i >= page_count)
        break;
      float covered = 0.0;
      float factor = shadow_sample_page_covered(float(first_page + i), world_pos,
                                                normal, covered);
      if (covered <= 0.0)
        continue;
      float outer_fade = (has_far_map && (i + 1 == page_count)) ? 0.05 : 0.10;
      if (i + 1 >= page_count)
        return mix(1.0, factor, smoothstep(0.0, outer_fade, covered));
      float next_hold = (has_far_map && (i + 2 == page_count)) ? 0.05 : 0.12;
      if (covered > next_hold)
        return factor;
      float next_covered = 0.0;
      float next_factor =
          shadow_sample_page_covered(float(first_page + i + 1), world_pos,
                                     normal, next_covered);
      if (next_covered > 0.0)
        return mix(next_factor, factor, smoothstep(0.0, next_hold, covered));
      return mix(1.0, factor, smoothstep(0.0, outer_fade, covered));
    }
    return 1.0;
  })

  GLSF("uniform sampler2DArray u_light_cookies;\n"
       "vec3 eval_light_cookie(dlight_t light, vec3 light_to_pos) {\n"
       "  if (u_r15_cookies.x < 0.5)\n"
       "    return vec3(1.0);\n"
       "  int pkd = int(floor(light.shadow_pages1.w + 0.5));\n"
       "  int cidx = (pkd >> 1) & 31;\n"
       "  if (cidx <= 0 || float(cidx) >= u_r15_cookies.y)\n"
       "    return vec3(1.0);\n"
       "  float dist = length(light_to_pos);\n"
       "  if (dist <= 1e-4)\n"
       "    return vec3(1.0);\n"
       "  vec3 dir = light_to_pos / dist;\n"
       "  float rot_rad = float((pkd >> 6) & 63) * (6.28318530718 / 64.0);\n"
       "  if (cidx == 4)\n"
       "    rot_rad += u_r15_cookies.z * 1.8;\n"
       "  vec2 uv;\n"
       "  if (light.cone.w != 0.0 && cidx != 3 && cidx != 4 && cidx != 7) {\n"
       "    vec3 fwd = normalize(light.cone.xyz);\n"
       "    vec3 up_ref = (abs(fwd.z) < 0.92) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
       "    vec3 right = normalize(cross(fwd, up_ref));\n"
       "    vec3 up = cross(right, fwd);\n"
       "    float z = max(dot(dir, fwd), 0.05);\n"
       "    float tan_half = sqrt(max(1.0 - light.cone.w * light.cone.w, 0.01)) / max(light.cone.w, 0.08);\n"
       "    vec2 p = vec2(dot(dir, right), dot(dir, up)) / (z * tan_half);\n"
       "    float c = cos(rot_rad), s = sin(rot_rad);\n"
       "    p = vec2(p.x * c - p.y * s, p.x * s + p.y * c);\n"
       "    uv = clamp(p * 0.5 + vec2(0.5), vec2(0.01), vec2(0.99));\n"
       "  } else {\n"
       "    float c = cos(rot_rad), s = sin(rot_rad);\n"
       "    vec3 rdir = vec3(dir.x * c - dir.y * s, dir.x * s + dir.y * c, dir.z);\n"
       "    vec3 a = abs(rdir);\n"
       "    vec2 oct = rdir.xy / max(a.x + a.y + a.z, 1e-5);\n"
       "    if (rdir.z < 0.0) {\n"
       "      oct = (vec2(1.0) - abs(oct.yx)) * vec2(oct.x >= 0.0 ? 1.0 : -1.0,\n"
       "                                             oct.y >= 0.0 ? 1.0 : -1.0);\n"
       "    }\n"
       "    uv = clamp(oct * 0.5 + vec2(0.5), vec2(0.004), vec2(0.996));\n"
       "  }\n"
       "  return texture(u_light_cookies, vec3(uv, float(cidx))).rgb;\n"
       "}\n");

  GLSL(vec3 eval_dynamic_light(dlight_t light, vec3 normal) {
    vec3 light_dir = light.position - v_world_pos;
    float light_radius = light.radius;
    float dist2 = dot(light_dir, light_dir);
    if (dist2 >= light_radius * light_radius)
      return vec3(0.0);
    float dist = sqrt(dist2);
    float atten;
    if (u_r11_lighting.x > 1.5) {
      float norm_d = clamp(dist / max(light_radius, 1.0), 0.0, 1.0);
      float win = max(1.0 - norm_d * norm_d, 0.0);
      float soft = max(light_radius * 0.35, 48.0);
      atten = (win * win) * (soft * soft) / (dist2 + soft * soft) * 1.65;
    } else {
      float radius = light_radius + DLIGHT_CUTOFF;
      atten = max(light_radius - dist, 0.0) / radius;
    }
    if (atten <= 0.0)
      return vec3(0.0);

    vec3 dir = light_dir / max(dist, 1.0);
    float lambert;
    if (light.color.r < 0.0) {
      lambert = 1.0;
    } else {
      lambert = max(dot(normal, dir), 0.0);
      if (lambert <= 0.0)
        return vec3(0.0);
    }

    vec3 result = ((light.color.rgb * light.color.a) * atten) * lambert;

    if (light.cone.w != 0.0) {
      float mag = -dot(dir, light.cone.xyz);
      float cone_cos = clamp(light.cone.w, -1.0, 0.9999);
      float spot = clamp((mag - cone_cos) / max(1.0 - cone_cos, 0.0001),
                         0.0, 1.0);
      if (spot <= 0.0)
        return vec3(0.0);
      result *= spot;
    }

    if (dot(result, result) < 1e-6)
      return vec3(0.0);

    result *= eval_light_cookie(light, v_world_pos - light.position);
    return result * shadow_factor_for_light(light, v_world_pos, normal);
  })

  if ((bits & GLS_CLUSTERED_LIGHTS) &&
      (gl_config.caps & QGL_CAP_SHADER_STORAGE)) {
    GLSL(vec3 calc_dynamic_lights(vec3 normal) {
      if (num_dlights <= 0)
        return vec3(0.0);
      int tx = clamp(int((gl_FragCoord.x - cluster_viewport.x) *
                         cluster_viewport.z * 16.0), 0, 15);
      int ty = clamp(int((gl_FragCoord.y - cluster_viewport.y) *
                         cluster_viewport.w * 8.0), 0, 7);
      float depth = 1.0 / max(gl_FragCoord.w, 1e-6);
      int tz = clamp(int(floor(log2(max(depth, cluster_depth.x)) *
                               cluster_depth.z + cluster_depth.w)), 0, 23);
      int base = (tx + ty * 16 + tz * 128) * 2;
      uvec4 m0 = b_light_clusters[base];
      uvec4 m1 = b_light_clusters[base + 1];
      vec3 shade = vec3(0.0);
      while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u) {
        int idx;
        if (m0.x != 0u)      { idx =       findLSB(m0.x); m0.x &= m0.x - 1u; }
        else if (m0.y != 0u) { idx =  32 + findLSB(m0.y); m0.y &= m0.y - 1u; }
        else if (m0.z != 0u) { idx =  64 + findLSB(m0.z); m0.z &= m0.z - 1u; }
        else if (m0.w != 0u) { idx =  96 + findLSB(m0.w); m0.w &= m0.w - 1u; }
        else if (m1.x != 0u) { idx = 128 + findLSB(m1.x); m1.x &= m1.x - 1u; }
        else if (m1.y != 0u) { idx = 160 + findLSB(m1.y); m1.y &= m1.y - 1u; }
        else if (m1.z != 0u) { idx = 192 + findLSB(m1.z); m1.z &= m1.z - 1u; }
        else                 { idx = 224 + findLSB(m1.w); m1.w &= m1.w - 1u; }
        shade += eval_dynamic_light(b_light_records[idx], normal);
      }
      return shade;
    })
  } else {
    GLSL(vec3 calc_dynamic_lights(vec3 normal) {
      vec3 shade = vec3(0.0);
      int ubo_count = min(num_dlights, MAX_DLIGHTS);
      for (int i = 0; i < ubo_count; i++) {
        shade += eval_dynamic_light(dlights[i], normal);
      }
      return shade;
    })
  }
}

static void write_shadedot(sizebuf_t *buf) {
  GLSL(float shadedot(vec3 normal) {
    float d = dot(normal, u_shadedir);
    if (d < 0.0)
      d *= 0.3;
    return d + 1.0;
  })
}

#if USE_MD5
static void write_normal_transform(sizebuf_t *buf);

static void write_skel_shader(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  const bool shadow = false;
  const bool retro_3d = (ext_bits & GLSEXT_RETRO_3D) != 0;
  const bool gpu_item_colorize = (ext_bits & GLSEXT_GPU_ITEM_COLORIZE) != 0;
  const bool player_rim = (ext_bits & GLSEXT_PLAYER_RIMLIGHT) != 0;
  const bool player_outline = (ext_bits & GLSEXT_PLAYER_OUTLINE) != 0;

  GLSL(
      struct Joint {
        vec4 pos;
        mat3x3 axis;
      };
      layout(std140) uniform Skeleton { Joint u_joints[256]; };)

  if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
    GLSL(
        layout(std430, binding = 0)
            readonly buffer Weights { vec4 b_weights[]; };

        layout(std430, binding = 1)
            readonly buffer JointNums { uint b_jointnums[]; };)
  } else {
    GLSL(uniform samplerBuffer u_weights; uniform usamplerBuffer u_jointnums;)
  }

  GLSL(in vec3 a_norm; in uvec2 a_vert;)

  if (!shadow) {
    GLSL(in vec2 a_tc; out vec2 v_tc; out vec4 v_color;)
    if (retro_3d) {
      if (gl_config.ver_es)
        GLSL(out vec3 v_tc_affine;)
      else
        GLSL(noperspective out vec2 v_tc_affine;)
    }
  }

  if (gpu_item_colorize || player_rim || (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
    GLSL(out vec3 v_world_pos;)
  if (gpu_item_colorize || player_rim || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
    GLSL(out vec3 v_norm;)

  if (bits & GLS_MESH_SHADE)
    write_shadedot(buf);

  if (gpu_item_colorize || player_rim || player_outline || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
    write_normal_transform(buf);

  GLSF("void main() {\n");
  GLSL(vec3 out_pos = vec3(0.0); vec3 out_norm = vec3(0.0);

       uint start = a_vert[0]; uint count = a_vert[1];)

  GLSF("for (uint i = start; i < start + count; i++) {\n");
  if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
    GLSL(uint jointnum = b_jointnums[i / 4U]; jointnum >>= (i & 3U) * 8U;
         jointnum &= 255U;

         vec4 weight = b_weights[i];)
  } else {
    GLSL(uint jointnum = texelFetch(u_jointnums, int(u_jointnum_ofs + i)).r;
         vec4 weight = texelFetch(u_weights, int(u_weight_ofs + i));)
  }
  GLSL(Joint joint = u_joints[jointnum];

       vec3 wv = joint.pos.xyz + (weight.xyz * joint.axis) * joint.pos.w;
       out_pos += wv * weight.w;

       out_norm += a_norm * joint.axis * weight.w;)
  GLSF("}\n");

  if (!shadow)
    GLSL(v_tc = a_tc;)

  if (!shadow) {
    if (bits & GLS_MESH_SHADE)
      GLSL(v_color = vec4(u_color.rgb * shadedot(out_norm), u_color.a);)
    else
      GLSL(v_color = u_color;)
  }

  if (bits & GLS_MESH_SHELL)
    GLSL(out_pos += out_norm * u_shellscale;)

  if (gpu_item_colorize || player_rim || player_outline || (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE))) {
    GLSL(vec4 world_pos = m_model * vec4(out_pos, 1.0);)
    if (gpu_item_colorize || player_rim || (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
      GLSL(v_world_pos = world_pos.xyz;)
    if (gpu_item_colorize || player_rim || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
      GLSL(v_norm = transform_normal(out_norm);)
    GLSL(vec4 clip_pos = m_view_proj * world_pos;)
    if (player_outline) {
      GLSL(if (clip_pos.w > 0.01) {
             float on2 = dot(out_norm, out_norm);
             vec3 skel_n = (on2 > 1e-12) ? out_norm * inversesqrt(on2) : vec3(0.0, 0.0, 1.0);
             vec3 w_norm = transform_normal(skel_n);
             vec4 dclip = m_view_proj * vec4(w_norm, 0.0);
             vec2 clip_n = dclip.xy * clip_pos.w - clip_pos.xy * dclip.w;
             vec2 inv_vp2 = max(u_colorize.zw, vec2(1e-6));
             vec2 px_n = clip_n / inv_vp2;
             float len2 = dot(px_n, px_n);
             if (len2 > 1e-10) {
               vec2 dir_px = px_n * inversesqrt(len2);
               float w_px = u_colorize.x;
               if (u_colorize.y > 0.5) {
                 float cam_dist = length(world_pos.xyz - u_vieworg.xyz);
                 float fade = clamp((cam_dist - 320.0) * (1.0 / 1280.0), 0.0, 1.0);
                 w_px = mix(w_px, max(1.0, w_px * 0.45), fade);
               }
               clip_pos.xy += dir_px * (w_px * inv_vp2 * clip_pos.w);
             }
           })
    }
  } else {
    GLSL(vec4 clip_pos = m_mvp * vec4(out_pos, 1.0);)
  }
  if (retro_3d) {
    GLSL(if (u_retro_3d.x > 0.5 && clip_pos.w > 0.0001) {
           vec2 snap_grid = u_retro_3d.xy * 0.5;
           clip_pos.xy = floor((clip_pos.xy / clip_pos.w) * snap_grid + 0.5) /
                         snap_grid * clip_pos.w;
         })
    if (!shadow) {
      if (gl_config.ver_es)
        GLSL(v_tc_affine = vec3(v_tc * clip_pos.w, clip_pos.w);)
      else
        GLSL(v_tc_affine = v_tc;)
    }
  }
  GLSL(gl_Position = clip_pos;)
  GLSF("}\n");
}
#endif

static void write_getnormal(sizebuf_t *buf) {
  GLSL(vec3 get_normal(int norm) {
    const float pi = 3.14159265358979323846;
    const float scale = pi * (2.0 / 255.0);
    float lat = float(uint(norm) & 255U) * scale;
    float lng = float((uint(norm) >> 8) & 255U) * scale;
    return vec3(sin(lat) * cos(lng), sin(lat) * sin(lng), cos(lat));
  })
}

// Entity transforms can contain non-uniform or reflected scale. Multiplying a
// normal by mat3(m_model) is only correct for a rigid or uniform-scale matrix;
// use the inverse-transpose of the renderer's orthogonal scaled axes instead.
// This expanded form avoids a per-vertex general matrix inverse and remains
// defined when malformed content collapses one of the axes.
static void write_normal_transform(sizebuf_t *buf) {
  GLSL(vec3 transform_normal(vec3 normal) {
    vec3 axis_x = m_model[0].xyz;
    vec3 axis_y = m_model[1].xyz;
    vec3 axis_z = m_model[2].xyz;
    vec3 transformed =
        axis_x * (normal.x / max(dot(axis_x, axis_x), 1e-12)) +
        axis_y * (normal.y / max(dot(axis_y, axis_y), 1e-12)) +
        axis_z * (normal.z / max(dot(axis_z, axis_z), 1e-12));
    float len2 = dot(transformed, transformed);
    return len2 > 1e-12 ? transformed * inversesqrt(len2)
                        : vec3(0.0, 0.0, 1.0);
  })
}

static void write_mesh_shader(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  const bool shadow = false;
  const bool instanced = (ext_bits & GLSEXT_INSTANCED_MESH) != 0;
  const bool envmap = !instanced && ((ext_bits & GLSEXT_MESH_ENVMAP) != 0);
  const bool retro_3d = (ext_bits & GLSEXT_RETRO_3D) != 0;
  const bool gpu_item_colorize = !instanced && ((ext_bits & GLSEXT_GPU_ITEM_COLORIZE) != 0);
  const bool player_rim = !instanced && ((ext_bits & GLSEXT_PLAYER_RIMLIGHT) != 0);
  const bool player_outline = !instanced && ((ext_bits & GLSEXT_PLAYER_OUTLINE) != 0);

  if (instanced) {
    GLSL(struct MeshInstance {
      mat4 m_model;
      vec4 old_scale;
      vec4 new_scale;
      vec4 translate;
      vec4 shadedir;
      vec4 color;
    };
    layout(std430, binding = 7) readonly buffer MeshInstances {
      MeshInstance b_instances[];
    };)
  }

  GLSL(in ivec4 a_new_pos;)

  if (bits & GLS_MESH_LERP)
    GLSL(in ivec4 a_old_pos;)

  if (!shadow) {
    GLSL(in vec2 a_tc; out vec2 v_tc; out vec4 v_color;)
    if (retro_3d) {
      if (gl_config.ver_es)
        GLSL(out vec3 v_tc_affine;)
      else
        GLSL(noperspective out vec2 v_tc_affine;)
    }
  }

  if (gpu_item_colorize || player_rim || (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
    GLSL(out vec3 v_world_pos;)
  if (gpu_item_colorize || player_rim || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
    GLSL(out vec3 v_norm;)

  if (envmap || gpu_item_colorize || player_rim || player_outline ||
      (bits & (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)))
    write_getnormal(buf);

  if (bits & GLS_MESH_SHADE) {
    if (instanced) {
      GLSL(float shadedot_dir(vec3 normal, vec3 sdir) {
        float d = dot(normal, sdir);
        if (d < 0.0)
          d *= 0.3;
        return d + 1.0;
      })
    } else {
      write_shadedot(buf);
    }
  }

  if (envmap || gpu_item_colorize || player_rim || player_outline || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE))) {
    if (instanced) {
      GLSL(vec3 transform_normal_mat(vec3 normal, mat4 mat) {
        vec3 axis_x = mat[0].xyz;
        vec3 axis_y = mat[1].xyz;
        vec3 axis_z = mat[2].xyz;
        vec3 transformed =
            axis_x * (normal.x / max(dot(axis_x, axis_x), 1e-12)) +
            axis_y * (normal.y / max(dot(axis_y, axis_y), 1e-12)) +
            axis_z * (normal.z / max(dot(axis_z, axis_z), 1e-12));
        float len2 = dot(transformed, transformed);
        return len2 > 1e-12 ? transformed * inversesqrt(len2)
                            : vec3(0.0, 0.0, 1.0);
      })
    } else {
      write_normal_transform(buf);
    }
  }

  GLSF("void main() {\n");
  if (!shadow && !envmap) {
    if (bits & GLS_SCROLL_ENABLE)
      GLSL(v_tc = a_tc + u_scroll;)
    else
      GLSL(v_tc = a_tc;)
  }

  if (instanced) {
    GLSL(MeshInstance inst = b_instances[gl_InstanceID];
         vec3 i_old_scale = inst.old_scale.xyz;
         float i_backlerp = inst.old_scale.w;
         vec3 i_new_scale = inst.new_scale.xyz;
         float i_frontlerp = inst.new_scale.w;
         vec3 i_translate = inst.translate.xyz;
         float i_shellscale = inst.translate.w;
         vec3 i_shadedir = inst.shadedir.xyz;
         vec4 i_color = inst.color;)
    if (bits & GLS_MESH_LERP) {
      if (bits &
          (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
        GLSL(vec3 old_norm = get_normal(a_old_pos.w);
             vec3 new_norm = get_normal(a_new_pos.w);
             vec3 norm =
                 normalize(old_norm * i_backlerp + new_norm * i_frontlerp);)

      GLSL(vec3 pos = vec3(a_old_pos.xyz) * i_old_scale +
                      vec3(a_new_pos.xyz) * i_new_scale + i_translate;)

      if (bits & GLS_MESH_SHELL)
        GLSL(pos += norm * i_shellscale;)

      if (!shadow) {
        if (bits & GLS_MESH_SHADE)
          GLSL(v_color = vec4(i_color.rgb * (shadedot_dir(old_norm, i_shadedir) * i_backlerp +
                                             shadedot_dir(new_norm, i_shadedir) * i_frontlerp),
                              i_color.a);)
        else
          GLSL(v_color = i_color;)
      }

      if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
        GLSL(v_norm = transform_normal_mat(norm, inst.m_model);)
    } else {
      if (bits &
          (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
        GLSL(vec3 norm = get_normal(a_new_pos.w);)

      GLSL(vec3 pos = vec3(a_new_pos.xyz) * i_new_scale + i_translate;)

      if (bits & GLS_MESH_SHELL)
        GLSL(pos += norm * i_shellscale;)

      if (!shadow) {
        if (bits & GLS_MESH_SHADE)
          GLSL(v_color = vec4(i_color.rgb * shadedot_dir(norm, i_shadedir), i_color.a);)
        else
          GLSL(v_color = i_color;)
      }

      if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
        GLSL(v_norm = transform_normal_mat(norm, inst.m_model);)
    }

    GLSL(vec4 world_pos = inst.m_model * vec4(pos, 1.0);)
    if (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
      GLSL(v_world_pos = world_pos.xyz;)
    GLSL(vec4 clip_pos = m_view_proj * world_pos;)
    if (retro_3d) {
      GLSL(if (u_retro_3d.x > 0.5 && clip_pos.w > 0.0001) {
             vec2 snap_grid = u_retro_3d.xy * 0.5;
             clip_pos.xy = floor((clip_pos.xy / clip_pos.w) * snap_grid + 0.5) /
                           snap_grid * clip_pos.w;
           })
      if (!shadow) {
        if (gl_config.ver_es)
          GLSL(v_tc_affine = vec3(v_tc * clip_pos.w, clip_pos.w);)
        else
          GLSL(v_tc_affine = v_tc;)
      }
    }
    GLSL(gl_Position = clip_pos;)
    GLSF("}\n");
    return;
  }

  if (bits & GLS_MESH_LERP) {
    if (envmap || gpu_item_colorize || player_rim || player_outline ||
        (bits & (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT)))
      GLSL(vec3 old_norm = get_normal(a_old_pos.w);
           vec3 new_norm = get_normal(a_new_pos.w);
           vec3 norm =
               normalize(old_norm * u_backlerp + new_norm * u_frontlerp);)

    GLSL(vec3 pos = vec3(a_old_pos.xyz) * u_old_scale +
                    vec3(a_new_pos.xyz) * u_new_scale + u_translate;)

    if (bits & GLS_MESH_SHELL)
      GLSL(pos += norm * u_shellscale;)

    if (!shadow) {
      if (bits & GLS_MESH_SHADE)
        GLSL(v_color = vec4(u_color.rgb * (shadedot(old_norm) * u_backlerp +
                                           shadedot(new_norm) * u_frontlerp),
                            u_color.a);)
      else
        GLSL(v_color = u_color;)
    }

    if (gpu_item_colorize || player_rim || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT)))
      GLSL(v_norm = transform_normal(norm);)
  } else {
    if (envmap || gpu_item_colorize || player_rim || player_outline ||
        (bits & (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT)))
      GLSL(vec3 norm = get_normal(a_new_pos.w);)

    GLSL(vec3 pos = vec3(a_new_pos.xyz) * u_new_scale + u_translate;)

    if (bits & GLS_MESH_SHELL)
      GLSL(pos += norm * u_shellscale;)

    if (!shadow) {
      if (bits & GLS_MESH_SHADE)
        GLSL(v_color = vec4(u_color.rgb * shadedot(norm), u_color.a);)
      else
        GLSL(v_color = u_color;)
    }

    if (gpu_item_colorize || player_rim || (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT)))
      GLSL(v_norm = transform_normal(norm);)
  }

  if (envmap) {
    GLSL(vec4 env_world_pos = m_model * vec4(pos, 1.0);
         vec3 env_n = transform_normal(norm);
         vec3 env_u = normalize(env_world_pos.xyz - u_vieworg.xyz);
         vec3 env_r = reflect(env_u, env_n);
         vec3 cam_fwd = normalize(u_viewdir.xyz);
         vec3 cam_ref = (abs(cam_fwd.z) > 0.99) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);
         vec3 cam_right = normalize(cross(cam_fwd, cam_ref));
         vec3 cam_up = cross(cam_right, cam_fwd);
         float rx = dot(env_r, cam_right);
         float ry = dot(env_r, cam_up);
         float rz = -dot(env_r, cam_fwd);
         float m = 2.0 * sqrt(rx * rx + ry * ry + (rz + 1.0) * (rz + 1.0));
         v_tc = vec2(rx / max(m, 1e-4) + 0.5, 0.5 - ry / max(m, 1e-4));)
  }

  if (gpu_item_colorize || player_rim || player_outline || (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))) {
    GLSL(vec4 world_pos = m_model * vec4(pos, 1.0);)
    if (gpu_item_colorize || player_rim || (bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT)))
      GLSL(v_world_pos = world_pos.xyz;)
    GLSL(vec4 clip_pos = m_view_proj * world_pos;)
    if (player_outline) {
      GLSL(if (clip_pos.w > 0.01) {
             vec3 w_norm = transform_normal(norm);
             vec4 dclip = m_view_proj * vec4(w_norm, 0.0);
             vec2 clip_n = dclip.xy * clip_pos.w - clip_pos.xy * dclip.w;
             vec2 inv_vp2 = max(u_colorize.zw, vec2(1e-6));
             vec2 px_n = clip_n / inv_vp2;
             float len2 = dot(px_n, px_n);
             if (len2 > 1e-10) {
               vec2 dir_px = px_n * inversesqrt(len2);
               float w_px = u_colorize.x;
               if (u_colorize.y > 0.5) {
                 float cam_dist = length(world_pos.xyz - u_vieworg.xyz);
                 float fade = clamp((cam_dist - 320.0) * (1.0 / 1280.0), 0.0, 1.0);
                 w_px = mix(w_px, max(1.0, w_px * 0.45), fade);
               }
               clip_pos.xy += dir_px * (w_px * inv_vp2 * clip_pos.w);
             }
           })
    }
  } else {
    GLSL(vec4 clip_pos = m_mvp * vec4(pos, 1.0);)
  }
  if (retro_3d) {
    GLSL(if (u_retro_3d.x > 0.5 && clip_pos.w > 0.0001) {
           vec2 snap_grid = u_retro_3d.xy * 0.5;
           clip_pos.xy = floor((clip_pos.xy / clip_pos.w) * snap_grid + 0.5) /
                         snap_grid * clip_pos.w;
         })
    if (!shadow) {
      if (gl_config.ver_es)
        GLSL(v_tc_affine = vec3(v_tc * clip_pos.w, clip_pos.w);)
      else
        GLSL(v_tc_affine = v_tc;)
    }
  }
  GLSL(gl_Position = clip_pos;)
  GLSF("}\n");
}

static void write_instanced_particle_shader(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  const bool retro_3d = (ext_bits & GLSEXT_RETRO_3D) != 0;
  GLSL(struct ParticleInst {
    vec4 origin_scale;
    vec4 color;
  };
  layout(std430, binding = 7) readonly buffer ParticleBatch {
    vec4 u_part_right;
    vec4 u_part_up;
    vec4 u_part_forward;
    vec4 u_part_vieworg;
    ParticleInst b_particles[];
  };
  out vec2 v_tc;
  out vec4 v_color;)
  if (retro_3d) {
    if (gl_config.ver_es)
      GLSL(out vec3 v_tc_affine;)
    else
      GLSL(noperspective out vec2 v_tc_affine;)
  }
  if (bits & GLS_FOG_WORLDPOS)
    GLSL(out vec3 v_world_pos;)

  GLSF("void main() {\n");
  GLSL(ParticleInst p = b_particles[gl_InstanceID];
       vec3 origin = p.origin_scale.xyz;
       float dist = dot(origin - u_part_vieworg.xyz, u_part_forward.xyz);
       float sc = 1.0;
       if (dist > 20.0)
         sc += dist * 0.004;
       sc *= u_part_right.w * p.origin_scale.w;
       const float part_size = 1.7071067811865475;
       const float part_scale = 0.2928932188134525;
       float sc2 = sc * part_scale;
       vec3 base = origin + u_part_right.xyz * sc2 - u_part_up.xyz * sc2;
       vec3 pos = base;
       vec2 tc = vec2(0.0, 0.0);
       if (gl_VertexID == 1) {
         pos = base + u_part_up.xyz * sc;
         tc = vec2(0.0, part_size);
       } else if (gl_VertexID == 2) {
         pos = base - u_part_right.xyz * sc;
         tc = vec2(part_size, 0.0);
       }
       v_tc = tc;
       v_color = p.color;)
  if (bits & GLS_FOG_WORLDPOS)
    GLSL(v_world_pos = pos;)
  GLSL(vec4 clip_pos = m_view_proj * vec4(pos, 1.0);)
  if (retro_3d) {
    if (gl_config.ver_es)
      GLSL(v_tc_affine = vec3(v_tc * clip_pos.w, clip_pos.w);)
    else
      GLSL(v_tc_affine = v_tc;)
  }
  GLSL(gl_Position = clip_pos;)
  GLSF("}\n");
}

static void write_enhanced_fx_vs(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  (void)bits; (void)ext_bits;
  const bool use_ssbo = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
  GLSF("#define FX_MODE_BILLBOARD        0u\n"
       "#define FX_MODE_VELOCITY_STRETCH 1u\n"
       "#define FX_MODE_SURFACE_RING     2u\n"
       "#define FX_MODE_RIBBON_SEGMENT   3u\n"
       "#define FX_MODE_AXIS_CARD        4u\n"
       "#define FX_FLAG_NO_NEAR_FADE     (1u << 7u)\n"
       "#define FX_FLAG_PROCEDURAL_RING  (1u << 5u)\n"
       "#define FX_FLAG_VIEW_MODEL       (1u << 12u)\n");
  if (use_ssbo) {
    GLSF("struct EfxInst {\n"
         "  vec4 p0_s0; vec4 p1_s1; vec4 color0; vec4 emissive_fade; vec4 meta;\n"
         "};\n"
         "layout(std430, binding = 7) readonly buffer EfxBatch {\n"
         "  EfxInst b_efx[];\n"
         "};\n");
  } else {
    GLSF("in vec4 a_efx_0;\n"
         "in vec4 a_efx_1;\n"
         "in vec4 a_efx_2;\n"
         "in vec4 a_efx_3;\n"
         "in vec4 a_efx_4;\n");
  }
  GLSF("out vec3 v_world_pos;\n"
       "out float v_eye_depth;\n"
       "out vec4 v_uv_params;\n"
       "out vec4 v_base_color;\n"
       "out vec4 v_emissive;\n"
       "out vec4 v_roll_ribbon;\n"
       "flat out uint v_packed_meta;\n"
       "const vec2 k_fx_corners[6] = vec2[6](\n"
       "  vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2( 1.0,  1.0),\n"
       "  vec2(-1.0, -1.0), vec2( 1.0,  1.0), vec2(-1.0,  1.0)\n"
       ");\n"
       "vec3 efx_vs_srgb_to_lin(vec3 c) {\n"
       "  vec3 s = max(c, vec3(0.0));\n"
       "  bvec3 lo = lessThanEqual(s, vec3(0.04045));\n"
       "  return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);\n"
       "}\n"
       "void main() {\n");
  if (use_ssbo) {
    GLSF("  EfxInst inst = b_efx[gl_InstanceID];\n"
         "  vec4 p0_s0 = inst.p0_s0;\n"
         "  vec4 p1_s1 = inst.p1_s1;\n"
         "  vec4 color0 = inst.color0;\n"
         "  vec4 emissive_fade = inst.emissive_fade;\n"
         "  vec4 meta = inst.meta;\n"
         "  vec2 corner = k_fx_corners[gl_VertexID % 6];\n");
  } else {
    GLSF("  vec4 p0_s0 = a_efx_0;\n"
         "  vec4 p1_s1 = a_efx_1;\n"
         "  vec4 color0 = a_efx_2;\n"
         "  vec4 emissive_fade = a_efx_3;\n"
         "  vec4 meta = a_efx_4;\n"
         "  vec2 corner = k_fx_corners[gl_VertexID % 6];\n");
  }
  GLSF("  uint pkd = floatBitsToUint(meta.w);\n"
       "  uint mode = pkd & 0xFu;\n"
       "  uint flags = ((pkd >> 20u) & 0xFFFu) | (((pkd >> 18u) & 0x3u) << 12u);\n"
       "  bool is_vm = (flags & FX_FLAG_VIEW_MODEL) != 0u;\n"
       "  vec2 local_uv = corner * 0.5 + 0.5;\n"
       "  vec3 cam_right = normalize(u_liquid_view_right.xyz);\n"
       "  vec3 cam_up = normalize(u_liquid_view_up.xyz);\n"
       "  vec3 cam_fwd = normalize(u_viewdir.xyz);\n"
       "  float z_near = max(u_efx_screen.z, 0.5);\n"
       "  vec3 world_pos = p0_s0.xyz;\n"
       "  bool is_lin = (u_hdr_out_params.x > 0.5);\n"
       "  vec3 base_rgb = is_lin ? efx_vs_srgb_to_lin(color0.rgb) : color0.rgb;\n"
       "  float opacity = color0.a;\n"
       "  vec3 emissive_rgb = max(emissive_fade.rgb, vec3(0.0));\n"
       "  if (is_lin) {\n"
       "    float eg = max(max(emissive_rgb.r, emissive_rgb.g), max(emissive_rgb.b, 1.0));\n"
       "    emissive_rgb = efx_vs_srgb_to_lin(emissive_rgb / eg) * (eg * 1.25);\n"
       "  }\n"
       "  float flip_blend = emissive_fade.a;\n"
       "  float inv_soft = meta.y;\n"
       "  float cos_r = 1.0, sin_r = 0.0;\n"
       "  float ribbon_u = local_uv.x;\n"
       "  float sphere_r = 0.0;\n"
       "  bool valid = true;\n"
       "  if (mode == FX_MODE_BILLBOARD) {\n"
       "    float roll = meta.x;\n"
       "    cos_r = cos(roll); sin_r = sin(roll);\n"
       "    vec3 center = p0_s0.xyz;\n"
       "    float cdepth = dot(center - u_vieworg.xyz, cam_fwd);\n"
       "    if (cdepth <= z_near * 0.5) {\n"
       "      valid = false;\n"
       "    } else {\n"
       "      float max_r = max(cdepth * (is_vm ? 0.65 : 0.40), 2.0);\n"
       "      float hs = min(p0_s0.w, max_r);\n"
       "      sphere_r = hs;\n"
       "      vec3 ax = cam_right * cos_r + cam_up * sin_r;\n"
       "      vec3 ay = -cam_right * sin_r + cam_up * cos_r;\n"
       "      world_pos = center + ax * (corner.x * hs) + ay * (corner.y * hs);\n"
       "      if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {\n"
       "        float nf = clamp((cdepth - 8.0) / 20.0, 0.0, 1.0);\n"
       "        opacity *= nf; emissive_rgb *= nf;\n"
       "      }\n"
       "    }\n"
       "  } else if (mode == FX_MODE_VELOCITY_STRETCH) {\n"
       "    vec3 center = p0_s0.xyz;\n"
       "    vec3 to_cam = u_vieworg.xyz - center;\n"
       "    float tc_len = length(to_cam);\n"
       "    float want_hw = max(p0_s0.w, 0.25);\n"
       "    float hw = max(want_hw, tc_len * 0.0035);\n"
       "    float cov = clamp(want_hw / hw, 0.0, 1.0);\n"
       "    opacity *= cov; emissive_rgb *= cov;\n"
       "    vec3 vdir = tc_len > 1e-4 ? (to_cam / tc_len) : vec3(0.0, 0.0, 1.0);\n"
       "    vec3 vvec = p1_s1.xyz;\n"
       "    vec3 vproj = vvec - vdir * dot(vvec, vdir);\n"
       "    float vplen = length(vproj);\n"
       "    vec3 ax = vplen > 1e-4 ? (vproj / vplen) : cam_right;\n"
       "    float hlen = max(hw * max(p1_s1.w, 1.0), vplen);\n"
       "    vec3 ay = cross(vdir, ax);\n"
       "    float aylen = length(ay);\n"
       "    ay = aylen > 1e-4 ? (ay / aylen) : cam_up;\n"
       "    world_pos = center + ax * (corner.x * hlen) + ay * (corner.y * hw);\n"
       "    if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {\n"
       "      float cd = dot(center - u_vieworg.xyz, cam_fwd);\n"
       "      float nf = clamp((cd - 6.0) / 16.0, 0.0, 1.0);\n"
       "      opacity *= nf; emissive_rgb *= nf;\n"
       "    }\n"
       "  } else if (mode == FX_MODE_SURFACE_RING) {\n"
       "    vec3 center = p0_s0.xyz;\n"
       "    float rad = max(p0_s0.w, 0.5);\n"
       "    vec3 nrm = p1_s1.xyz;\n"
       "    float nlen = length(nrm);\n"
       "    nrm = nlen > 1e-4 ? (nrm / nlen) : vec3(0.0, 0.0, 1.0);\n"
       "    vec3 ref_a = abs(nrm.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
       "    vec3 tang = normalize(cross(ref_a, nrm));\n"
       "    vec3 bitang = cross(nrm, tang);\n"
       "    float roll = meta.x;\n"
       "    cos_r = cos(roll); sin_r = sin(roll);\n"
       "    vec3 ax = tang * cos_r + bitang * sin_r;\n"
       "    vec3 ay = -tang * sin_r + bitang * cos_r;\n"
       "    float lift = p1_s1.w * 2.2;\n"
       "    world_pos = center + nrm * lift + ax * (corner.x * rad) + ay * (corner.y * rad);\n"
       "    if (p1_s1.w > 0.5) {\n"
       "      inv_soft = 0.65;\n"
       "    } else {\n"
       "      vec3 to_cam = u_vieworg.xyz - center;\n"
       "      float tc_len = length(to_cam);\n"
       "      vec3 vdir = tc_len > 1e-4 ? (to_cam / tc_len) : vec3(0.0, 0.0, 1.0);\n"
       "      bool pring = (flags & FX_FLAG_PROCEDURAL_RING) != 0u;\n"
       "      float df = smoothstep(pring ? 0.04 : 0.10, pring ? 0.22 : 0.42, abs(dot(nrm, vdir)));\n"
       "      opacity *= df; emissive_rgb *= df; sphere_r = 2.2;\n"
       "    }\n"
       "  } else if (mode == FX_MODE_AXIS_CARD) {\n"
       "    vec3 bpos = p0_s0.xyz;\n"
       "    float clen = max(p0_s0.w, 0.25);\n"
       "    vec3 adir = p1_s1.xyz;\n"
       "    float alen = length(adir);\n"
       "    adir = alen > 1e-4 ? (adir / alen) : vec3(1.0, 0.0, 0.0);\n"
       "    float hw = max(p1_s1.w, 0.25);\n"
       "    vec3 ref_a = abs(adir.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
       "    vec3 ou = normalize(cross(ref_a, adir));\n"
       "    vec3 ov = cross(adir, ou);\n"
       "    float roll = meta.x;\n"
       "    cos_r = cos(roll); sin_r = sin(roll);\n"
       "    vec3 cside = ou * cos_r + ov * sin_r;\n"
       "    vec3 cnorm = -ou * sin_r + ov * cos_r;\n"
       "    vec3 mpos = bpos + adir * (clen * 0.5);\n"
       "    vec3 to_cam = u_vieworg.xyz - mpos;\n"
       "    float tc_len = length(to_cam);\n"
       "    vec3 vdir = tc_len > 1e-4 ? (to_cam / tc_len) : vec3(0.0, 0.0, 1.0);\n"
       "    float fac = is_vm ? smoothstep(0.01, 0.14, abs(dot(cnorm, vdir)))\n"
       "                      : smoothstep(0.06, 0.36, abs(dot(cnorm, vdir)));\n"
       "    opacity *= fac; emissive_rgb *= fac;\n"
       "    world_pos = bpos + adir * (local_uv.x * clen) + cside * (corner.y * hw);\n"
       "    if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {\n"
       "      float cd = dot(mpos - u_vieworg.xyz, cam_fwd);\n"
       "      float nf = clamp((cd - 6.0) / 16.0, 0.0, 1.0);\n"
       "      opacity *= nf; emissive_rgb *= nf;\n"
       "    }\n"
       "  } else {\n"
       "    vec3 p0 = p0_s0.xyz; vec3 p1 = p1_s1.xyz;\n"
       "    vec3 svec = p1 - p0;\n"
       "    float slen = length(svec);\n"
       "    if (slen < 1e-4) {\n"
       "      valid = false;\n"
       "    } else {\n"
       "      float t = local_uv.x;\n"
       "      vec3 anchor = mix(p0, p1, t);\n"
       "      vec3 mid = (p0 + p1) * 0.5;\n"
       "      vec3 tang = svec / slen;\n"
       "      vec3 mtc = u_vieworg.xyz - mid;\n"
       "      float mdist = length(mtc);\n"
       "      vec3 vdir = mdist > 1e-4 ? (mtc / mdist) : vec3(0.0, 0.0, 1.0);\n"
       "      float adist = max(length(u_vieworg.xyz - anchor), z_near);\n"
       "      float min_hw = max(0.20, adist * 0.0040);\n"
       "      float max_hw = max(adist * (is_vm ? 0.55 : 0.14), 0.6);\n"
       "      float want_hw = mix(p0_s0.w, p1_s1.w, t);\n"
       "      float hw = clamp(want_hw, min_hw, max_hw);\n"
       "      float cov = clamp(want_hw / max(hw, 1e-4), 0.0, 1.0);\n"
       "      vec3 side = cross(tang, vdir);\n"
       "      float sidelen = length(side);\n"
       "      side = sidelen > 1e-4 ? (side / sidelen) : cam_right;\n"
       "      float end_on = smoothstep(0.08, 0.30, sidelen);\n"
       "      world_pos = anchor + side * (corner.y * hw);\n"
       "      ribbon_u = mix(meta.x, meta.y, t);\n"
       "      float a0 = color0.a; float a1 = emissive_fade.a;\n"
       "      opacity = mix(a0, a1, t) * cov * end_on;\n"
       "      float es = a0 > 1e-4 ? clamp(a1 / a0, 0.0, 1.0) : 0.0;\n"
       "      emissive_rgb *= mix(1.0, es, t) * cov * end_on;\n"
       "      if ((flags & (FX_FLAG_NO_NEAR_FADE | FX_FLAG_VIEW_MODEL)) == 0u) {\n"
       "        float nf = clamp((adist - 16.0) / 26.0, 0.0, 1.0);\n"
       "        opacity *= nf; emissive_rgb *= nf;\n"
       "      }\n"
       "      flip_blend = 0.0; inv_soft = 0.25;\n"
       "    }\n"
       "  }\n"
       "  if (!valid) {\n"
       "    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
       "    v_world_pos = vec3(0.0); v_eye_depth = 0.0;\n"
       "    v_uv_params = vec4(0.0); v_base_color = vec4(0.0);\n"
       "    v_emissive = vec4(0.0); v_roll_ribbon = vec4(1.0, 0.0, 0.0, 0.0);\n"
       "    v_packed_meta = 0u;\n"
       "    return;\n"
       "  }\n"
       "  vec4 clip = m_view_proj * vec4(world_pos, 1.0);\n"
       "  if (is_vm && u_efx_viewmodel.x > 0.001) {\n"
       "    clip.x *= u_efx_viewmodel.x;\n"
       "    clip.y *= u_efx_viewmodel.y;\n"
       "  }\n"
       "  if (is_vm && u_liquid_flags.x < 0.5) {\n"
       "    clip.z = clip.z * 0.25 - clip.w * 0.75;\n"
       "  }\n"
       "  gl_Position = clip;\n"
       "  v_world_pos = world_pos;\n"
       "  v_eye_depth = max(dot(world_pos - u_vieworg.xyz, cam_fwd), z_near);\n"
       "  v_uv_params = vec4(local_uv, inv_soft, meta.z);\n"
       "  v_base_color = vec4(base_rgb, opacity);\n"
       "  v_emissive = vec4(emissive_rgb, flip_blend);\n"
       "  v_roll_ribbon = vec4(cos_r, sin_r, ribbon_u, sphere_r);\n"
       "  v_packed_meta = pkd;\n"
       "}\n");
}

static void write_fx_distortion_vs(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  (void)bits; (void)ext_bits;
  const bool use_ssbo = (gl_config.caps & QGL_CAP_SHADER_STORAGE) != 0;
  GLSF("#define FX_DISTORT_MODE_RIBBON         0u\n"
       "#define FX_DISTORT_MODE_RING_BILLBOARD 1u\n"
       "#define FX_DISTORT_MODE_SURFACE_RING   2u\n"
       "#define FX_DISTORT_FLAG_NO_NEAR_FADE   (1u << 2u)\n");
  if (use_ssbo) {
    GLSF("struct EfxDistInst {\n"
         "  vec4 p0_s0; vec4 p1_s1; vec4 params; vec4 tint_meta;\n"
         "};\n"
         "layout(std430, binding = 7) readonly buffer EfxDistBatch {\n"
         "  EfxDistInst b_dist[];\n"
         "};\n");
  } else {
    GLSF("in vec4 a_efx_0;\n"
         "in vec4 a_efx_1;\n"
         "in vec4 a_efx_2;\n"
         "in vec4 a_efx_3;\n");
  }
  GLSF("out vec3 v_world_pos;\n"
       "out float v_eye_depth;\n"
       "out vec4 v_uv_params;\n"
       "out vec4 v_distort_arg;\n"
       "out vec4 v_axis_basis;\n"
       "out vec3 v_sheen_tint;\n"
       "flat out uint v_packed_meta;\n"
       "const vec2 k_fx_corners[6] = vec2[6](\n"
       "  vec2(-1.0, -1.0), vec2( 1.0, -1.0), vec2( 1.0,  1.0),\n"
       "  vec2(-1.0, -1.0), vec2( 1.0,  1.0), vec2(-1.0,  1.0)\n"
       ");\n"
       "void main() {\n");
  if (use_ssbo) {
    GLSF("  EfxDistInst inst = b_dist[gl_InstanceID];\n"
         "  vec4 p0_s0 = inst.p0_s0; vec4 p1_s1 = inst.p1_s1;\n"
         "  vec4 params = inst.params; vec4 tint_meta = inst.tint_meta;\n");
  } else {
    GLSF("  vec4 p0_s0 = a_efx_0; vec4 p1_s1 = a_efx_1;\n"
         "  vec4 params = a_efx_2; vec4 tint_meta = a_efx_3;\n");
  }
  GLSF("  vec2 corner = k_fx_corners[gl_VertexID % 6];\n"
       "  vec2 local_uv = corner * 0.5 + 0.5;\n"
       "  uint pkd = floatBitsToUint(tint_meta.w);\n"
       "  uint mode = pkd & 0xFu;\n"
       "  float a0 = float((pkd >> 4u) & 0xFFu) * (1.0 / 255.0);\n"
       "  float a1 = float((pkd >> 12u) & 0xFFu) * (1.0 / 255.0);\n"
       "  uint flags = (pkd >> 20u) & 0xFFFu;\n"
       "  vec3 cam_right = normalize(u_liquid_view_right.xyz);\n"
       "  vec3 cam_up = normalize(u_liquid_view_up.xyz);\n"
       "  vec3 cam_fwd = normalize(u_viewdir.xyz);\n"
       "  float z_near = max(u_efx_screen.z, 0.5);\n"
       "  vec3 world_pos = p0_s0.xyz;\n"
       "  float strength = params.x;\n"
       "  float age = clamp(params.y, 0.0, 1.0);\n"
       "  float fade_a = a0;\n"
       "  float inv_soft = params.w;\n"
       "  float rib_roll = params.z;\n"
       "  vec4 basis = vec4(1.0, 0.0, 0.0, 1.0);\n"
       "  bool valid = true;\n"
       "  if (mode == FX_DISTORT_MODE_RIBBON) {\n"
       "    vec3 p0 = p0_s0.xyz; vec3 p1 = p1_s1.xyz;\n"
       "    vec3 sv = p1 - p0;\n"
       "    float sl = length(sv);\n"
       "    if (sl < 1e-4) { valid = false; } else {\n"
       "      float t = local_uv.x;\n"
       "      vec3 anc = mix(p0, p1, t);\n"
       "      vec3 mid = (p0 + p1) * 0.5;\n"
       "      vec3 tang = sv / sl;\n"
       "      vec3 mtc = u_vieworg.xyz - mid;\n"
       "      float md = length(mtc);\n"
       "      vec3 vdir = md > 1e-4 ? (mtc / md) : vec3(0.0, 0.0, 1.0);\n"
       "      float ad = max(length(u_vieworg.xyz - anc), z_near);\n"
       "      float hw = clamp(mix(p0_s0.w, p1_s1.w, t), 0.35, max(ad * 0.24, 1.0));\n"
       "      vec3 side = cross(tang, vdir);\n"
       "      float sidelen = length(side);\n"
       "      side = sidelen > 1e-4 ? (side / sidelen) : cam_right;\n"
       "      world_pos = anc + side * (corner.y * hw);\n"
       "      rib_roll = mix(params.z, params.w, t);\n"
       "      fade_a = mix(a0, a1, t);\n"
       "      if ((flags & FX_DISTORT_FLAG_NO_NEAR_FADE) == 0u)\n"
       "        fade_a *= clamp((ad - 12.0) / 24.0, 0.0, 1.0);\n"
       "      vec2 vs = vec2(dot(side, cam_right), dot(side, cam_up));\n"
       "      float vsl = length(vs);\n"
       "      vec2 sd = vsl > 1e-4 ? (vs / vsl) : vec2(0.0, 1.0);\n"
       "      basis = vec4(sd, -sd.y, sd.x);\n"
       "      inv_soft = 0.125;\n"
       "    }\n"
       "  } else if (mode == FX_DISTORT_MODE_RING_BILLBOARD) {\n"
       "    float cr = cos(params.z), sr = sin(params.z);\n"
       "    basis = vec4(cr, sr, -sr, cr);\n"
       "    vec3 center = p0_s0.xyz;\n"
       "    float cd = dot(center - u_vieworg.xyz, cam_fwd);\n"
       "    if (cd <= z_near * 0.5) { valid = false; } else {\n"
       "      float hs = min(max(p0_s0.w, 0.5), max(cd * 0.38, 2.0));\n"
       "      vec3 ax = cam_right * cr + cam_up * sr;\n"
       "      vec3 ay = -cam_right * sr + cam_up * cr;\n"
       "      world_pos = center + ax * (corner.x * hs) + ay * (corner.y * hs);\n"
       "      if ((flags & FX_DISTORT_FLAG_NO_NEAR_FADE) == 0u)\n"
       "        fade_a *= clamp((cd - 10.0) / 22.0, 0.0, 1.0);\n"
       "    }\n"
       "  } else {\n"
       "    vec3 center = p0_s0.xyz;\n"
       "    float rad = max(p0_s0.w, 0.5);\n"
       "    vec3 nrm = p1_s1.xyz;\n"
       "    float nl = length(nrm);\n"
       "    nrm = nl > 1e-4 ? (nrm / nl) : vec3(0.0, 0.0, 1.0);\n"
       "    vec3 ra = abs(nrm.z) < 0.99 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
       "    vec3 tang = normalize(cross(ra, nrm));\n"
       "    vec3 bitang = cross(nrm, tang);\n"
       "    float cr = cos(params.z), sr = sin(params.z);\n"
       "    vec3 ax = tang * cr + bitang * sr;\n"
       "    vec3 ay = -tang * sr + bitang * cr;\n"
       "    basis = vec4(dot(ax, cam_right), dot(ax, cam_up), dot(ay, cam_right), dot(ay, cam_up));\n"
       "    world_pos = center + nrm * 2.5 + ax * (corner.x * rad) + ay * (corner.y * rad);\n"
       "    inv_soft = 0.65;\n"
       "  }\n"
       "  if (!valid) {\n"
       "    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
       "    v_world_pos = vec3(0.0); v_eye_depth = 0.0; v_uv_params = vec4(0.0);\n"
       "    v_distort_arg = vec4(0.0); v_axis_basis = vec4(1.0, 0.0, 0.0, 1.0);\n"
       "    v_sheen_tint = vec3(0.0); v_packed_meta = 0u;\n"
       "    return;\n"
       "  }\n"
       "  gl_Position = m_view_proj * vec4(world_pos, 1.0);\n"
       "  v_world_pos = world_pos;\n"
       "  v_eye_depth = max(dot(world_pos - u_vieworg.xyz, cam_fwd), z_near);\n"
       "  v_uv_params = vec4(local_uv, inv_soft, age);\n"
       "  v_distort_arg = vec4(strength, fade_a, rib_roll, 0.0);\n"
       "  v_axis_basis = basis;\n"
       "  v_sheen_tint = tint_meta.rgb;\n"
       "  v_packed_meta = pkd;\n"
       "}\n");
}

static void write_blood_decals_vs(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  (void)bits; (void)ext_bits;
  GLSF("in vec4 a_efx_0;\n"
       "in vec4 a_efx_1;\n"
       "in vec4 a_efx_2;\n"
       "in vec4 a_efx_3;\n"
       "in vec4 a_efx_4;\n"
       "out vec3 v_world_pos;\n"
       "out float v_weight;\n"
       "out vec4 v_uv_local;\n"
       "out vec4 v_normal_age;\n"
       "out vec4 v_tangent_sign;\n"
       "out vec3 v_baked_light;\n"
       "flat out uint v_packed_meta;\n"
       "void main() {\n"
       "  gl_Position = m_view_proj * vec4(a_efx_0.xyz, 1.0);\n"
       "  v_world_pos = a_efx_0.xyz;\n"
       "  v_weight = a_efx_0.w;\n"
       "  uint pkd = floatBitsToUint(a_efx_4.w);\n"
       "  uint style = pkd & 0xFu;\n"
       "  float seed = float((pkd >> 8u) & 0xFFu) * (1.0 / 255.0);\n"
       "  float age = max(a_efx_2.w, 0.0);\n"
       "  float anim_t = 1.0;\n"
       "  float prog = 1.0;\n"
       "  if (style == 3u) {\n"
       "    anim_t = clamp(age / (1.35 + seed * 0.95), 0.0, 1.0);\n"
       "    prog = 0.16 + 0.86 * (1.0 - pow(1.0 - anim_t, 2.35));\n"
       "  } else if (style == 2u) {\n"
       "    anim_t = clamp(age / (1.95 + seed * 1.85), 0.0, 1.0);\n"
       "    prog = 0.15 + 0.87 * (1.0 - pow(1.0 - anim_t, 1.85));\n"
       "  } else {\n"
       "    float dur = (style == 1u || style == 5u) ? 0.11 : 0.065;\n"
       "    anim_t = clamp(age / dur, 0.0, 1.0);\n"
       "    prog = 0.22 + 0.82 * anim_t;\n"
       "  }\n"
       "  v_uv_local = vec4(a_efx_1.xy, prog, anim_t);\n"
       "  v_normal_age = a_efx_2;\n"
       "  v_tangent_sign = a_efx_3;\n"
       "  v_baked_light = a_efx_4.rgb;\n"
       "  v_packed_meta = pkd;\n"
       "}\n");
}

static void write_vertex_shader(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  const bool retro_3d = (ext_bits & GLSEXT_RETRO_3D) != 0;
  write_header(buf, bits, ext_bits);
  write_block(buf, bits);

  if (ext_bits & GLSEXT_ENHANCED_FX) {
    write_enhanced_fx_vs(buf, bits, ext_bits);
    return;
  }
  if (ext_bits & GLSEXT_FX_DISTORTION) {
    write_fx_distortion_vs(buf, bits, ext_bits);
    return;
  }
  if (ext_bits & GLSEXT_BLOOD_DECALS) {
    write_blood_decals_vs(buf, bits, ext_bits);
    return;
  }

#if USE_MD5
  if (bits & GLS_MESH_MD5) {
    write_skel_shader(buf, bits, ext_bits);
    return;
  }
#endif

  if (bits & GLS_MESH_MD2) {
    write_mesh_shader(buf, bits, ext_bits);
    return;
  }

  if (ext_bits & GLSEXT_INSTANCED_PARTICLE) {
    write_instanced_particle_shader(buf, bits, ext_bits);
    return;
  }

  if (ext_bits & (GLSEXT_DEFERRED_CAUSTICS | GLSEXT_LAVA_HEAT_HAZE | GLSEXT_VOLUMETRIC_OPAQUE)) {
    GLSL(out vec2 v_tc;)
    GLSF("void main() {\n"
         "  vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,\n"
         "                (gl_VertexID == 2) ? 3.0 : -1.0);\n"
         "  v_tc = p * 0.5 + 0.5;\n"
         "  gl_Position = vec4(p, 0.0, 1.0);\n"
         "}\n");
    return;
  }

  GLSL(in vec4 a_pos;)
  if (bits & GLS_SKY_MASK) {
    GLSL(out vec3 v_dir;)
  } else {
    GLSL(in vec2 a_tc;)
    GLSL(out vec2 v_tc;)
    if (retro_3d) {
      if (gl_config.ver_es)
        GLSL(out vec3 v_tc_affine;)
      else
        GLSL(noperspective out vec2 v_tc_affine;)
    }
  }

  if (bits & GLS_LIGHTMAP_ENABLE) {
    GLSL(in vec2 a_lmtc;)
    GLSL(out vec2 v_lmtc;)
  }

  if (!(bits & GLS_TEXTURE_REPLACE)) {
    GLSL(in vec4 a_color;)
    GLSL(out vec4 v_color;)
  }

  if (ext_bits & GLSEXT_BINDLESS_WORLD)
    GLSL(flat out uint v_mat_index;)

  const bool warp_world =
      ((bits & GLS_WARP_ENABLE) != 0) &&
      ((bits & (GLS_POSTFX | GLS_MESH_ANY | GLS_DOF_MASK | GLS_CRT | GLS_SKY_MASK)) == 0);
  if ((bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
      warp_world)
    GLSL(out vec3 v_world_pos;)
  if ((bits & (GLS_DYNAMIC_LIGHTS | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
      warp_world) {
    GLSL(in vec3 a_norm;)
    GLSL(out vec3 v_norm;)
    write_normal_transform(buf);
  }
  if (warp_world) {
    GLSL(uniform sampler2D u_liquid_ripple;)
    GLSF("float eval_liquid_wave_height(vec3 wp, float time_sec, float freq, float speed, float kind) {\n"
         "  float kscale = (kind > 1.5 && kind < 2.5) ? 0.72 : ((kind > 0.5 && kind < 1.5) ? 0.68 : 1.00);\n"
         "  float sscale = (kind > 1.5 && kind < 2.5) ? 0.42 : ((kind > 0.5 && kind < 1.5) ? 0.58 : 1.00);\n"
         "  vec2 p = wp.xy * (freq * 0.62 * kscale);\n"
         "  float t = time_sec * speed * sscale;\n"
         "  float w1 = sin(dot(p, vec2( 1.00,  0.37)) + t * 1.15);\n"
         "  float w2 = sin(dot(p, vec2(-0.43,  1.00)) + t * 1.73);\n"
         "  float w3 = sin(dot(p, vec2( 0.31, -1.00)) + t * 1.37);\n"
         "  float w4 = sin(dot(p, vec2( 0.89,  0.79)) + t * 2.11);\n"
         "  return (w1 + 0.55 * w2 + 0.45 * w3 + 0.25 * w4) * (1.0 / 2.25);\n"
         "}\n");
  }

  GLSF("void main() {\n");
  if (ext_bits & GLSEXT_BINDLESS_WORLD)
    GLSL(v_mat_index = uint(gl_BaseInstance);)
  if (bits & GLS_CLASSIC_SKY) {
    GLSL(v_dir = (m_sky[1] * a_pos).xyz;)
  } else if (bits & GLS_DEFAULT_SKY) {
    GLSL(v_dir = (m_sky[0] * a_pos).xyz;)
  } else if (bits & GLS_SCROLL_ENABLE) {
    GLSL(v_tc = a_tc + u_scroll;)
  } else {
    GLSL(v_tc = a_tc;)
  }

  if (bits & GLS_LIGHTMAP_ENABLE)
    GLSL(v_lmtc = a_lmtc;)

  if (!(bits & GLS_TEXTURE_REPLACE))
    GLSL(v_color = a_color;)

  if ((bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
      warp_world) {
    GLSL(vec4 world_pos = m_model * a_pos;)
    if (warp_world) {
      GLSL(float liq_wave_w = clamp(length(a_norm) - 1.0, 0.0, 1.0);
           if (liq_wave_w > 0.001 && u_liquid_view_right.w > 0.001) {
             float lk = u_liquid_flags.w;
             float lh_scale = (lk > 1.5 && lk < 2.5) ? 0.75 : ((lk > 0.5 && lk < 1.5) ? 0.60 : 1.0);
             float h_disp = eval_liquid_wave_height(world_pos.xyz, u_liquid_wave.x,
                                                    u_liquid_wave.z, u_liquid_wave.w, lk) *
                            u_liquid_view_right.w * lh_scale;
             if (u_ripple_pos[0].w > 0.001) {
               vec2 ruv = (world_pos.xy - u_ripple_pos[0].xy) * u_ripple_pos[0].z;
               if (ruv.x > 0.01 && ruv.x < 0.99 && ruv.y > 0.01 && ruv.y < 0.99) {
                 float rfade = smoothstep(0.0, 0.08, min(min(ruv.x, 1.0 - ruv.x), min(ruv.y, 1.0 - ruv.y)));
                 float rh = (textureLod(u_liquid_ripple, ruv, 0.0).b * 2.0 - 1.0) * 3.0 * u_ripple_pos[0].w * rfade;
                 h_disp += rh;
               }
             }
             world_pos.z += h_disp * liq_wave_w;
           })
    }
    GLSL(v_world_pos = world_pos.xyz;)
    if ((bits & (GLS_DYNAMIC_LIGHTS | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
        warp_world)
      GLSL(v_norm = transform_normal(a_norm);)
    GLSL(vec4 clip_pos = m_view_proj * world_pos;)
  } else {
    GLSL(vec4 clip_pos = m_mvp * a_pos;)
  }
  if (retro_3d && !(bits & GLS_SKY_MASK)) {
    GLSL(if (u_retro_3d.x > 0.5 && clip_pos.w > 0.0001) {
           vec2 snap_grid = u_retro_3d.xy * 0.5;
           clip_pos.xy = floor((clip_pos.xy / clip_pos.w) * snap_grid + 0.5) /
                         snap_grid * clip_pos.w;
         })
    if (gl_config.ver_es)
      GLSL(v_tc_affine = vec3(v_tc * clip_pos.w, clip_pos.w);)
    else
      GLSL(v_tc_affine = v_tc;)
  }
  GLSL(gl_Position = clip_pos;)
  GLSF("}\n");
}

#define MAX_SIGMA R_BLOOM_MAX_SIGMA
#define MAX_RADIUS GL_BLUR_MAX_RADIUS

static void write_gaussian_blur(sizebuf_t *buf) {
  GLSF("layout(std140) uniform BlurKernel {\n");
  GLSF("#define BLUR_MAX_TAPS " STRINGIFY(GL_BLUR_MAX_TAPS) "\n");
  GLSL(vec4 u_blur_params; vec4 u_blur_taps[BLUR_MAX_TAPS];)
  GLSF("};\n");
  GLSL(vec4 blur(sampler2D src, vec2 tc, vec2 dir) {
    int count = int(u_blur_params.x + 0.5);
    if (count <= 0)
      return texture(src, tc);
    vec3 result = texture(src, tc).rgb * u_blur_taps[0].y;
    for (int i = 1; i < count; i++) {
      int pair = i / 2;
      vec4 tap_pair = u_blur_taps[pair];
      vec2 tap = (i == pair * 2) ? tap_pair.xy : tap_pair.zw;
      vec2 ofs = dir * tap.x;
      result += (texture(src, tc + ofs).rgb + texture(src, tc - ofs).rgb) * tap.y;
    }
    return vec4(max(result, vec3(0.0)), 1.0);
  })
}

static void write_box_blur(sizebuf_t *buf) {
  GLSL(vec4 blur(sampler2D src, vec2 tc, vec2 dir) {
    vec4 result = vec4(0.0);
    const float o = 0.25;
    result += texture(src, tc + vec2(-o, -o) * dir) * 0.25;
    result += texture(src, tc + vec2(-o, o) * dir) * 0.25;
    result += texture(src, tc + vec2(o, -o) * dir) * 0.25;
    result += texture(src, tc + vec2(o, o) * dir) * 0.25;
    return result;
  })
}

/* Overflow-free, NaN-free, division-by-zero-free, horizon-seam-free height fog
 * matching the Q2RE/Q2REX single-start_dist height fraction and exponential
 * density integral across all blend modes, outlines, and enhanced liquids. */
static void write_height_fog(sizebuf_t *buf, glStateBits_t bits,
                             bool warp_world_fs, bool player_outline) {
  GLSL({
    vec3 hf_delta = v_world_pos - u_vieworg.xyz;
    float hf_dist = length(hf_delta);
    float eye = u_vieworg.z - u_heightfog_start.w;
    float pos = v_world_pos.z - u_heightfog_start.w;
    float hf_k = u_heightfog_falloff;
    float hf_m = clamp(-hf_k * min(eye, pos), -80.0, 40.0);
    float hf_u = hf_k * abs(hf_delta.z);
    float hf_ratio = (hf_u > 1e-3)
        ? ((1.0 - exp(-hf_u)) / hf_u)
        : (1.0 - hf_u * (0.5 - hf_u * (1.0 / 6.0)));
    float density = hf_dist * exp(hf_m) * hf_ratio;
    float extinction = 1.0 - exp(-max(density, 0.0));
    float hf_span = u_heightfog_end.w - u_heightfog_start.w;
    float fraction = (abs(hf_span) > 1e-4)
        ? clamp(pos / hf_span, 0.0, 1.0)
        : 0.0;
    vec3 fog_color =
        mix(u_heightfog_start.rgb, u_heightfog_end.rgb, fraction) * extinction;
    if (u_hdr_out_params.x > 0.5) {
      vec3 hf_c = max(fog_color, vec3(0.0));
      fog_color = mix(hf_c * (1.0 / 12.92),
                      pow((hf_c + vec3(0.055)) * (1.0 / 1.055), vec3(2.4)),
                      step(vec3(0.04045), hf_c));
    }
    float fog = (1.0 - exp(-(u_heightfog_density * frag_depth))) * extinction;
    )

    if (player_outline) {
      GLSL(diffuse.a *= 1.0 - fog;)
    } else if (bits & GLS_BLEND_ADD) {
      GLSL(diffuse.rgb *= 1.0 - fog;)
    } else if (bits & GLS_BLEND_PREMUL) {
      GLSL(diffuse.rgb = diffuse.rgb * (1.0 - fog) + fog_color * (fog * diffuse.a);)
    } else {
      GLSL(diffuse.rgb = mix(diffuse.rgb, fog_color, fog);)
    }

    if (warp_world_fs) {
      GLSL(liq_fog_inscatter = liq_fog_inscatter * (1.0 - fog) + fog_color * fog;
           liq_fog_atten *= (1.0 - fog);)
    }

    if (bits & GLS_BLOOM_GENERATE)
        GLSL(bloom.rgb *= 1.0 - fog;)

    GLSL(
  })
}

static void write_efx_srgb_helpers(sizebuf_t *buf) {
  GLSF("vec3 efx_srgb_to_lin(vec3 c) {\n"
       "  vec3 s = max(c, vec3(0.0));\n"
       "  bvec3 lo = lessThanEqual(s, vec3(0.04045));\n"
       "  return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);\n"
       "}\n"
       "float efx_lin_depth(float zn, float zf, float raw_d) {\n"
       "  float ndc = raw_d * 2.0 - 1.0;\n"
       "  return (2.0 * zn * zf) / max(zf + zn - ndc * (zf - zn), 1e-4);\n"
       "}\n");
}

static void write_efx_vol_fog_apply(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits,
                                    bool guard_viewmodel) {
  const bool has_vol = ((ext_bits & GLSEXT_VOLUMETRIC_FOG) != 0) && qglTexImage3D;
  const bool any_fog = ((bits & (GLS_FOG_GLOBAL | GLS_FOG_HEIGHT)) != 0) || has_vol;
  if (!any_fog)
    return;
  if (guard_viewmodel)
    GLSF("  if ((flags & FX_FLAG_VIEW_MODEL) == 0u) {\n");
  if (bits & (GLS_FOG_GLOBAL | GLS_FOG_HEIGHT)) {
    if (bits & GLS_FOG_RADIAL)
      GLSF("  float frag_depth = length(v_world_pos - u_vieworg.xyz);\n");
    else
      GLSF("  float frag_depth = gl_FragCoord.z / max(gl_FragCoord.w, 1e-6);\n");
  }
  if (bits & GLS_FOG_GLOBAL) {
    GLSF("  { float fd = u_fog_color.a * frag_depth;\n"
         "    float fg = 1.0 - exp(-(fd * fd));\n"
         "    out_col.rgb = out_col.rgb * (1.0 - fg) + u_fog_color.rgb * (fg * out_col.a);\n"
         "    bloom_emit *= (1.0 - fg); }\n");
  }
  if (bits & GLS_FOG_HEIGHT) {
    GLSF("  { vec3 hfd = v_world_pos - u_vieworg.xyz;\n"
         "    float hdist = length(hfd);\n"
         "    float heye = u_vieworg.z - u_heightfog_start.w;\n"
         "    float hpos = v_world_pos.z - u_heightfog_start.w;\n"
         "    float hk = u_heightfog_falloff;\n"
         "    float hm = clamp(-hk * min(heye, hpos), -80.0, 40.0);\n"
         "    float hu = hk * abs(hfd.z);\n"
         "    float hrat = (hu > 1e-3) ? ((1.0 - exp(-hu)) / hu) : (1.0 - hu * (0.5 - hu * (1.0 / 6.0)));\n"
         "    float hext = 1.0 - exp(-max(hdist * exp(hm) * hrat, 0.0));\n"
         "    float hspan = u_heightfog_end.w - u_heightfog_start.w;\n"
         "    float hfrac = (abs(hspan) > 1e-4) ? clamp(hpos / hspan, 0.0, 1.0) : 0.0;\n"
         "    vec3 hcol = mix(u_heightfog_start.rgb, u_heightfog_end.rgb, hfrac) * hext;\n"
         "    if (u_hdr_out_params.x > 0.5) hcol = efx_srgb_to_lin(hcol);\n"
         "    float hfog = (1.0 - exp(-(u_heightfog_density * frag_depth))) * hext;\n"
         "    out_col.rgb = out_col.rgb * (1.0 - hfog) + hcol * (hfog * out_col.a);\n"
         "    bloom_emit *= (1.0 - hfog); }\n");
  }
  if (has_vol) {
    GLSF("  if (u_r12_vol.x > 1.5 && u_r12_vol.y < 0.5) {\n"
         "    vec2 vuv = clamp(gl_FragCoord.xy * u_efx_screen.xy, vec2(0.001), vec2(0.999));\n"
         "    float vdepth = max(dot(v_world_pos - u_vieworg.xyz, u_viewdir.xyz), u_r12_vol.z);\n"
         "    float vsl = clamp(log2(max(vdepth, u_r12_vol.z)) * u_r12_vol2.x + u_r12_vol2.y, 0.0, 1.0);\n"
         "    vec4 vf = texture(u_volumetric_3d, vec3(vuv, vsl));\n"
         "    float vt = clamp(vf.a, 0.0, 1.0);\n"
         "    vec3 vs = max(vf.rgb, vec3(0.0));\n"
         "    if (u_r12_vol2.w < 0.0 && u_r12_vol2.z > 1e-6 && vdepth > u_r12_vol.w) {\n"
         "      float extra_t = exp(-u_r12_vol2.z * (vdepth - u_r12_vol.w));\n"
         "      vs += vt * (1.0 - extra_t) * u_fog_color.rgb;\n"
         "      vt *= extra_t;\n"
         "    }\n"
         "    out_col.rgb = out_col.rgb * vt + vs * out_col.a;\n"
         "    bloom_emit *= vt;\n"
         "  }\n");
  }
  if (guard_viewmodel)
    GLSF("  }\n");
}

static void write_enhanced_fx_fs(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  write_header(buf, bits, ext_bits);
  write_block(buf, bits);
  if (bits & GLS_DYNAMIC_LIGHTS) {
    write_dynamic_light_block(buf, bits);
    write_shadow_page_block(buf, bits);
  }
  GLSF("#define FX_MODE_BILLBOARD        0u\n"
       "#define FX_MODE_VELOCITY_STRETCH 1u\n"
       "#define FX_MODE_SURFACE_RING     2u\n"
       "#define FX_MODE_RIBBON_SEGMENT   3u\n"
       "#define FX_MODE_AXIS_CARD        4u\n"
       "#define FX_FLAG_LIT              (1u << 0u)\n"
       "#define FX_FLAG_FIRE_RAMP        (1u << 1u)\n"
       "#define FX_FLAG_DISSOLVE         (1u << 2u)\n"
       "#define FX_FLAG_SOFT_DEPTH       (1u << 3u)\n"
       "#define FX_FLAG_PROCEDURAL_SPARK (1u << 4u)\n"
       "#define FX_FLAG_PROCEDURAL_RING  (1u << 5u)\n"
       "#define FX_FLAG_RIBBON_SCROLL    (1u << 6u)\n"
       "#define FX_FLAG_DARK_VOID        (1u << 8u)\n"
       "#define FX_FLAG_FLIPBOOK         (1u << 9u)\n"
       "#define FX_FLAG_PROCEDURAL_BEAM  (1u << 10u)\n"
       "#define FX_FLAG_PLASMA_ORB       (1u << 11u)\n"
       "#define FX_FLAG_VIEW_MODEL       (1u << 12u)\n"
       "#define FX_FLAG_WET_BLOOD        (1u << 13u)\n");
  GLSL(uniform sampler2D u_fx_atlas;)
  GLSL(uniform sampler2D u_fx_normal;)
  GLSL(uniform sampler2D u_gore_atlas;)
  GLSL(uniform sampler2D u_gore_normal;)
  GLSL(uniform sampler2D u_scene_depth;)
  if ((ext_bits & GLSEXT_VOLUMETRIC_FOG) && qglTexImage3D)
    GLSL(uniform sampler3D u_volumetric_3d;)
  GLSF("in vec3 v_world_pos;\n"
       "in float v_eye_depth;\n"
       "in vec4 v_uv_params;\n"
       "in vec4 v_base_color;\n"
       "in vec4 v_emissive;\n"
       "in vec4 v_roll_ribbon;\n"
       "flat in uint v_packed_meta;\n");
  if (gl_config.ver_es)
    GLSL(layout(location = 0))
  GLSL(out vec4 o_color;)
  if (bits & GLS_BLOOM_GENERATE) {
    if (gl_config.ver_es)
      GLSL(layout(location = 1))
    GLSL(out vec4 o_bloom;)
  }
  if (bits & GLS_DYNAMIC_LIGHTS)
    write_dynamic_lights(buf, bits, false);
  write_efx_srgb_helpers(buf);
  GLSF("vec2 efx_tile_uv(uint ti, vec2 luv) {\n"
       "  uint col = ti & 7u; uint row = (ti >> 3u) & 7u;\n"
       "  vec2 ins = mix(vec2(0.005), vec2(0.995), luv);\n"
       "  return (vec2(float(col), float(row)) + ins) * 0.125;\n"
       "}\n"
       "vec2 efx_gore_uv(uint ti, vec2 luv) {\n"
       "  uint col = ti & 3u; uint row = (ti >> 2u) & 3u;\n"
       "  vec2 ins = mix(vec2(0.004), vec2(0.996), luv);\n"
       "  return (vec2(float(col), float(row)) + ins) * 0.25;\n"
       "}\n"
       "vec3 efx_blackbody(float temp) {\n"
       "  float t = clamp(temp, 0.0, 1.0);\n"
       "  vec3 c0 = vec3(0.06, 0.02, 0.01);\n"
       "  vec3 c1 = vec3(1.05, 0.12, 0.01);\n"
       "  vec3 c2 = vec3(1.88, 0.46, 0.04);\n"
       "  vec3 c3 = vec3(2.55, 1.26, 0.26);\n"
       "  vec3 c4 = vec3(3.15, 2.68, 1.92);\n"
       "  if (t < 0.25) return mix(c0, c1, t * 4.0);\n"
       "  if (t < 0.55) return mix(c1, c2, (t - 0.25) / 0.30);\n"
       "  if (t < 0.85) return mix(c2, c3, (t - 0.55) / 0.30);\n"
       "  return mix(c3, c4, (t - 0.85) / 0.15);\n"
       "}\n");
  if (bits & GLS_DYNAMIC_LIGHTS) {
    const bool clustered = (bits & GLS_CLUSTERED_LIGHTS) && (gl_config.caps & QGL_CAP_SHADER_STORAGE);
    const bool fast_1tap = ((bits & GLS_SHADOW_FILTER_MASK) != GLS_SHADOW_FILTER_MOMENT);
    if (fast_1tap) {
      GLSF("float efx_shadow_page_fast(float page_value, vec3 wp, vec3 N, out float covered) {\n"
           "  covered = 0.0;\n"
           "  if (page_value < 0.0) return 1.0;\n"
           "  int page = int(page_value + 0.5);\n"
           "  if (page >= int(shadow_global.x)) return 1.0;\n"
           "  shadow_page_t sp = shadow_get_page(page);\n"
           "  vec4 clip = sp.matrix * vec4(wp + N * sp.params.w, 1.0);\n"
           "  if (clip.w <= 0.0) return 1.0;\n"
           "  vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);\n"
           "  if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) return 1.0;\n"
           "  covered = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));\n"
           "  float uv_scale = sp.location.y > 0.0 ? sp.location.y : 1.0;\n"
           "  float texel_uv = sp.params.y;\n"
           "  vec2 uv_min = vec2(min(0.5 * texel_uv, 0.5 * uv_scale));\n"
           "  vec2 uv_max = vec2(max(uv_scale - 0.5 * texel_uv, uv_min.x));\n"
           "  float bias = sp.params.z;\n"
           "  if (sp.location.w > 0.0 && bias > 0.0) {\n"
           "    float nz = sp.location.z;\n"
           "    bias = clamp(bias * (nz / max(clip.w * clip.w, nz * nz)), 0.000004, 0.004);\n"
           "  }\n"
           "  float res = shadow_compare_depth(sp.location.x, clamp(tc.xy * uv_scale, uv_min, uv_max), tc.z - bias);\n"
           "  return mix(1.0, clamp(res, 0.0, 1.0), clamp(shadow_global.y, 0.0, 1.0));\n"
           "}\n"
           "float efx_shadow_light_fast(dlight_t dl, vec3 wp, vec3 N) {\n"
           "  if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0) return 1.0;\n"
           "  float kind = dl.shadow_pages1.z;\n"
           "  if (kind < 0.5) return 1.0;\n"
           "  float page = kind < 1.5 ? shadow_point_page(dl, wp - dl.position) : dl.shadow_pages0.x;\n"
           "  float cov = 0.0;\n"
           "  return efx_shadow_page_fast(page, wp, N, cov);\n"
           "}\n"
           "float efx_shadow_sun_fast(vec3 wp, vec3 N) {\n"
           "  if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0) return 1.0;\n"
           "  if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;\n"
           "  int first_page = int(shadow_sun.x + 0.5);\n"
           "  int page_count = int(shadow_sun.y + 0.5);\n"
           "  for (int i = 0; i < 4; i++) {\n"
           "    if (i >= page_count) break;\n"
           "    float cov = 0.0;\n"
           "    float v = efx_shadow_page_fast(float(first_page + i), wp, N, cov);\n"
           "    if (cov > 0.0) return mix(1.0, v, smoothstep(0.0, 0.08, cov));\n"
           "  }\n"
           "  return 1.0;\n"
           "}\n");
    } else {
      GLSF("float efx_shadow_light_fast(dlight_t dl, vec3 wp, vec3 N) { return shadow_factor_for_light(dl, wp, N); }\n"
           "float efx_shadow_sun_fast(vec3 wp, vec3 N) { return shadow_sun_factor(wp, N); }\n");
    }
    GLSF("void efx_eval_dlight_single(dlight_t dl, vec3 N, vec3 V, vec3 cam_fwd,\n"
         "                             float tier, bool wet, float thickness, float sss_mask,\n"
         "                             float spec_pow, float spec_gain, bool use_shad,\n"
         "                             inout vec3 diff_acc, inout vec3 spec_acc) {\n"
         "  vec3 to_l = dl.position - v_world_pos;\n"
         "  float r = max(dl.radius, 1.0);\n"
         "  float d2 = dot(to_l, to_l);\n"
         "  if (d2 >= r * r) return;\n"
         "  float inv_d = inversesqrt(max(d2, 1.0));\n"
         "  float atten = clamp(1.0 - (d2 * inv_d) / r, 0.0, 1.0);\n"
         "  atten *= atten;\n"
         "  if (atten <= 0.001) return;\n"
         "  vec3 L = to_l * inv_d;\n"
         "  float spot = 1.0;\n"
         "  if (dl.cone.w != 0.0) {\n"
         "    float mag = -dot(L, dl.cone.xyz);\n"
         "    float cc = clamp(dl.cone.w, -1.0, 0.9999);\n"
         "    spot = clamp((mag - cc) / max(1.0 - cc, 1e-4), 0.0, 1.0);\n"
         "    if (spot <= 0.0) return;\n"
         "  }\n"
         "  float vis = use_shad ? efx_shadow_light_fast(dl, v_world_pos, N) : 1.0;\n"
         "  vec3 lcol = max(dl.color.rgb, vec3(0.0)) * (max(dl.color.a, 0.0) * atten * spot * vis);\n"
         "  if (wet) {\n"
         "    float wrap = (tier >= 0.5) ? clamp(dot(N, L) * 0.58 + 0.42, 0.0, 1.0) : 0.72;\n"
         "    float bscat = (tier >= 1.5) ? (pow(clamp(dot(-V, L), 0.0, 1.0), 2.2) * sss_mask * 0.90) : (sss_mask * 0.22);\n"
         "    diff_acc += lcol * ((wrap * 1.35 + bscat) * 1.15);\n"
         "    if (tier >= 0.5) {\n"
         "      vec3 H = normalize(V + L);\n"
         "      spec_acc += lcol * (pow(clamp(dot(N, H), 0.0, 1.0), spec_pow) * spec_gain * 1.45);\n"
         "    }\n"
         "  } else {\n"
         "    float wrap = (tier >= 0.5) ? clamp(dot(N, L) * 0.55 + 0.45, 0.0, 1.0) : 0.75;\n"
         "    float rim = (tier >= 1.5) ? (clamp(dot(-cam_fwd, L) * 0.5 + 0.5, 0.0, 1.0) * (1.0 - thickness) * 0.45) : 0.0;\n"
         "    diff_acc += lcol * ((wrap + rim) * 1.45);\n"
         "  }\n"
         "}\n"
         "void efx_accum_dlights(vec3 N, vec3 V, vec3 cam_fwd, float tier, bool wet,\n"
         "                       float thickness, float sss_mask, float spec_pow, float spec_gain,\n"
         "                       out vec3 diff_acc, out vec3 spec_acc) {\n"
         "  diff_acc = vec3(0.0); spec_acc = vec3(0.0);\n"
         "  bool use_shad = (tier >= 2.5);\n"
         "  if (use_shad && shadow_sun.y > 0.5 && u_r11_sun_color.a > 0.001) {\n"
         "    vec3 sdir = normalize(-u_r11_sun_dir.xyz);\n"
         "    float svis = efx_shadow_sun_fast(v_world_pos, N);\n"
         "    float swrap = clamp(dot(N, sdir) * 0.55 + 0.45, 0.0, 1.0);\n"
         "    diff_acc += u_r11_sun_color.rgb * (u_r11_sun_color.a * swrap * svis * 0.55);\n"
         "  }\n"
         "  if (use_shad && u_r11_lighting.y > 0.5) {\n"
         "    vec4 gi = r11_sample_gi_grid(v_world_pos);\n"
         "    diff_acc += gi.rgb * (max(u_r11_lighting.z, 0.0) * 0.40);\n"
         "  }\n"
         "  if (num_dlights <= 0) return;\n");
    if (clustered) {
      GLSF("  int tx = clamp(int((gl_FragCoord.x - cluster_viewport.x) * cluster_viewport.z * 16.0), 0, 15);\n"
           "  int ty = clamp(int((gl_FragCoord.y - cluster_viewport.y) * cluster_viewport.w * 8.0), 0, 7);\n"
           "  int tz = clamp(int(floor(log2(max(v_eye_depth, cluster_depth.x)) * cluster_depth.z + cluster_depth.w)), 0, 23);\n"
           "  int base = (tx + ty * 16 + tz * 128) * 2;\n"
           "  uvec4 m0 = b_light_clusters[base];\n"
           "  uvec4 m1 = b_light_clusters[base + 1];\n"
           "  while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u) {\n"
           "    int idx;\n"
           "    if (m0.x != 0u)      { idx =       findLSB(m0.x); m0.x &= m0.x - 1u; }\n"
           "    else if (m0.y != 0u) { idx =  32 + findLSB(m0.y); m0.y &= m0.y - 1u; }\n"
           "    else if (m0.z != 0u) { idx =  64 + findLSB(m0.z); m0.z &= m0.z - 1u; }\n"
           "    else if (m0.w != 0u) { idx =  96 + findLSB(m0.w); m0.w &= m0.w - 1u; }\n"
           "    else if (m1.x != 0u) { idx = 128 + findLSB(m1.x); m1.x &= m1.x - 1u; }\n"
           "    else if (m1.y != 0u) { idx = 160 + findLSB(m1.y); m1.y &= m1.y - 1u; }\n"
           "    else if (m1.z != 0u) { idx = 192 + findLSB(m1.z); m1.z &= m1.z - 1u; }\n"
           "    else                 { idx = 224 + findLSB(m1.w); m1.w &= m1.w - 1u; }\n"
           "    if (idx < num_dlights) {\n"
           "      efx_eval_dlight_single(b_light_records[idx], N, V, cam_fwd, tier, wet,\n"
           "                             thickness, sss_mask, spec_pow, spec_gain, use_shad, diff_acc, spec_acc);\n"
           "    }\n"
           "  }\n"
           "}\n");
    } else {
      GLSF("  int nl = min(num_dlights, 16);\n"
           "  for (int i = 0; i < 16; i++) {\n"
           "    if (i >= nl) break;\n"
           "    efx_eval_dlight_single(dlights[i], N, V, cam_fwd, tier, wet,\n"
           "                           thickness, sss_mask, spec_pow, spec_gain, use_shad, diff_acc, spec_acc);\n"
           "  }\n"
           "}\n");
    }
  }
  GLSF("void main() {\n"
       "  uint pkd = v_packed_meta;\n"
       "  uint mode = pkd & 0xFu;\n"
       "  uint tile0 = (pkd >> 4u) & 0xFFu;\n"
       "  uint tile1 = (pkd >> 12u) & 0x3Fu;\n"
       "  uint flags = ((pkd >> 20u) & 0xFFFu) | (((pkd >> 18u) & 0x3u) << 12u);\n"
       "  vec2 luv = v_uv_params.xy;\n"
       "  if ((flags & FX_FLAG_PROCEDURAL_RING) != 0u) {\n"
       "    vec2 qp = luv * 2.0 - 1.0;\n"
       "    if (dot(qp, qp) >= 1.0) discard;\n"
       "  } else if ((flags & FX_FLAG_PROCEDURAL_BEAM) != 0u) {\n"
       "    float qy = luv.y * 2.0 - 1.0;\n"
       "    if (qy * qy >= 1.0) discard;\n"
       "  }\n"
       "  float age = clamp(v_uv_params.w, 0.0, 1.0);\n"
       "  bool is_lin = (u_hdr_out_params.x > 0.5);\n"
       "  float z_near = max(u_efx_screen.z, 0.5);\n"
       "  float z_far = max(u_efx_screen.w, z_near + 16.0);\n"
       "  float soft_fade = 1.0;\n"
       "  if (u_liquid_flags.x > 0.5) {\n"
       "    vec2 suv = clamp(gl_FragCoord.xy * u_efx_screen.xy, vec2(0.0005), vec2(0.9995));\n"
       "    float dev_d = texture(u_scene_depth, suv).r;\n"
       "    float scene_d;\n"
       "    if ((flags & FX_FLAG_VIEW_MODEL) != 0u) {\n"
       "      if (dev_d <= 0.2505) {\n"
       "        float gd = clamp(dev_d / 0.25, 0.0, 1.0);\n"
       "        scene_d = efx_lin_depth(z_near, z_far, gd);\n"
       "      } else { scene_d = z_far; }\n"
       "    } else {\n"
       "      scene_d = (dev_d <= 0.2505) ? (z_near * 0.5) : efx_lin_depth(z_near, z_far, dev_d);\n"
       "    }\n"
       "    float sbias = 0.0;\n"
       "    if (mode == FX_MODE_BILLBOARD && v_roll_ribbon.w > 0.0) {\n"
       "      vec2 q = luv * 2.0 - 1.0;\n"
       "      sbias = min(v_roll_ribbon.w * 0.5, 14.0) * sqrt(max(0.0, 1.0 - min(dot(q, q), 1.0)));\n"
       "    } else if ((flags & FX_FLAG_VIEW_MODEL) != 0u || mode == FX_MODE_AXIS_CARD) {\n"
       "      sbias = 2.5;\n"
       "    } else if (mode == FX_MODE_SURFACE_RING && v_roll_ribbon.w > 0.0) {\n"
       "      sbias = v_roll_ribbon.w;\n"
       "    }\n"
       "    float ddiff = scene_d - (v_eye_depth - sbias);\n"
       "    if (ddiff <= 0.0) discard;\n"
       "    if ((flags & FX_FLAG_SOFT_DEPTH) != 0u && v_uv_params.z > 0.0 && u_efx_params.x > 1e-4) {\n"
       "      soft_fade = clamp((ddiff * v_uv_params.z) / u_efx_params.x, 0.0, 1.0);\n"
       "      soft_fade = soft_fade * soft_fade * (3.0 - 2.0 * soft_fade);\n"
       "    }\n"
       "  }\n"
       "  vec3 base_rgb = v_base_color.rgb;\n"
       "  vec3 emis_rgb = v_emissive.rgb;\n"
       "  vec4 out_col = vec4(0.0);\n"
       "  vec3 bloom_emit = vec3(0.0);\n"
       "  if ((flags & FX_FLAG_PROCEDURAL_SPARK) != 0u) {\n"
       "    vec2 p = luv * 2.0 - 1.0;\n"
       "    float cd2 = p.x * p.x * 1.1025 + p.y * p.y * 2.1025;\n"
       "    float streak = exp(-cd2 * 5.2);\n"
       "    vec2 hp = vec2(p.x - 0.35, p.y * 1.8);\n"
       "    float hhead = exp(-dot(hp, hp) * 12.0);\n"
       "    float shp = clamp(streak + hhead * 0.9, 0.0, 1.0);\n"
       "    if (shp < 0.01) discard;\n"
       "    float a = clamp(v_base_color.a * shp * soft_fade, 0.0, 1.0);\n"
       "    vec3 em = emis_rgb * ((shp + hhead * 0.65) * soft_fade);\n"
       "    out_col = vec4(em + base_rgb * a, a * 0.35);\n"
       "    bloom_emit = em * 0.65;\n"
       "  } else if ((flags & FX_FLAG_PROCEDURAL_RING) != 0u) {\n"
       "    vec2 p = luv * 2.0 - 1.0;\n"
       "    float r = length(p);\n"
       "    float rc = mix(0.54, 0.84, sqrt(age));\n"
       "    float th = mix(0.22, 0.085, age);\n"
       "    float d1 = (r - rc) / max(th, 0.02);\n"
       "    float ring = exp(-d1 * d1 * 3.8);\n"
       "    float d2 = (r - rc * 0.68) / max(th * 0.85, 0.02);\n"
       "    float ring2 = exp(-d2 * d2 * 5.2) * 0.34 * (1.0 - age);\n"
       "    float ig = clamp(1.0 - r, 0.0, 1.0) * 0.16 * (1.0 - age);\n"
       "    float ang = atan(p.y, p.x);\n"
       "    float rip = 0.86 + 0.14 * sin(ang * 7.0 + u_time * 10.0);\n"
       "    float shp = clamp(((ring + ring2) * rip + ig) * (1.0 - r * r), 0.0, 1.0);\n"
       "    if (shp < 0.005) discard;\n"
       "    float a = clamp(v_base_color.a * shp * soft_fade, 0.0, 1.0);\n"
       "    vec3 em = emis_rgb * (shp * soft_fade);\n"
       "    out_col = vec4(em + base_rgb * a, a * 0.5);\n"
       "    bloom_emit = em * 0.55;\n"
       "  } else if ((flags & FX_FLAG_PROCEDURAL_BEAM) != 0u) {\n"
       "    float y = luv.y * 2.0 - 1.0; float y2 = y * y;\n"
       "    float halo = exp(-y2 * 4.0) * clamp(1.0 - y2, 0.0, 1.0);\n"
       "    float core = exp(-y2 * 30.0);\n"
       "    float rip = 0.90 + 0.10 * sin(v_roll_ribbon.z * 18.85 - u_time * 30.0);\n"
       "    float shp = clamp(halo * rip + core, 0.0, 1.0);\n"
       "    if (shp < 0.004) discard;\n"
       "    float lum = dot(emis_rgb, vec3(0.3333));\n"
       "    vec3 crgb = mix(emis_rgb, vec3(lum * 1.25), 0.8);\n"
       "    float a = clamp(v_base_color.a * halo * soft_fade, 0.0, 1.0);\n"
       "    vec3 em = (emis_rgb * halo * rip + crgb * core) * soft_fade;\n"
       "    out_col = vec4(em + base_rgb * a, a);\n"
       "    bloom_emit = em * 0.72;\n"
       "  } else {\n"
       "    bool is_wet = (flags & FX_FLAG_WET_BLOOD) != 0u;\n"
       "    vec2 tscale = is_wet ? vec2(0.25) : vec2(0.125);\n"
       "    vec2 suv = luv;\n"
       "    vec2 guv = luv * tscale;\n"
       "    if (mode == FX_MODE_RIBBON_SEGMENT) {\n"
       "      float spd = is_wet ? 3.2 : 2.4;\n"
       "      float scr = ((flags & FX_FLAG_RIBBON_SCROLL) != 0u) ? (u_time * spd) : 0.0;\n"
       "      float ru = v_roll_ribbon.z - scr;\n"
       "      suv.x = fract(ru);\n"
       "      guv = vec2(ru, luv.y) * tscale;\n"
       "    }\n"
       "    vec2 duvx = dFdx(guv); vec2 duvy = dFdy(guv);\n"
       "    bool do_flip = ((flags & FX_FLAG_FLIPBOOK) != 0u && tile1 != tile0);\n"
       "    float fb = do_flip ? clamp(v_emissive.a, 0.0, 1.0) : 0.0;\n"
       "    vec2 u0 = is_wet ? efx_gore_uv(tile0, suv) : efx_tile_uv(tile0, suv);\n"
       "    vec2 u1 = do_flip ? (is_wet ? efx_gore_uv(tile1, suv) : efx_tile_uv(tile1, suv)) : u0;\n"
       "    vec4 acol = is_wet ? textureGrad(u_gore_atlas, u0, duvx, duvy)\n"
       "                       : textureGrad(u_fx_atlas, u0, duvx, duvy);\n"
       "    if (do_flip) {\n"
       "      vec4 acol1 = is_wet ? textureGrad(u_gore_atlas, u1, duvx, duvy)\n"
       "                          : textureGrad(u_fx_atlas, u1, duvx, duvy);\n"
       "      acol = mix(acol, acol1, fb);\n"
       "    }\n"
       "    if (mode == FX_MODE_RIBBON_SEGMENT) {\n"
       "      float edge = 1.0 - abs(luv.y * 2.0 - 1.0);\n"
       "      acol.a *= smoothstep(0.0, is_wet ? 0.06 : 0.14, edge);\n"
       "      if ((flags & FX_FLAG_RIBBON_SCROLL) != 0u && !is_wet)\n"
       "        acol.rgb *= 0.90 + 0.15 * sin(v_roll_ribbon.z * 9.0 - u_time * 18.0);\n"
       "    }\n"
       "    if (acol.a * soft_fade < 0.004) discard;\n"
       "    bool need_nrm = is_wet ||\n"
       "        ((flags & (FX_FLAG_DISSOLVE | FX_FLAG_LIT | FX_FLAG_DARK_VOID |\n"
       "                   FX_FLAG_FIRE_RAMP | FX_FLAG_PLASMA_ORB)) != 0u);\n"
       "    vec4 anrm = vec4(0.5, 0.5, 0.5, 1.0);\n"
       "    if (need_nrm) {\n"
       "      anrm = is_wet ? textureGrad(u_gore_normal, u0, duvx, duvy)\n"
       "                    : textureGrad(u_fx_normal, u0, duvx, duvy);\n"
       "      if (do_flip) {\n"
       "        vec4 anrm1 = is_wet ? textureGrad(u_gore_normal, u1, duvx, duvy)\n"
       "                            : textureGrad(u_fx_normal, u1, duvx, duvy);\n"
       "        anrm = mix(anrm, anrm1, fb);\n"
       "      }\n"
       "    }\n"
       "    float dm = 1.0;\n"
       "    if ((flags & FX_FLAG_DISSOLVE) != 0u) {\n"
       "      bool fball = (flags & FX_FLAG_FIRE_RAMP) != 0u;\n"
       "      bool wbead = is_wet && tile0 >= 4u;\n"
       "      float erode = fball ? (age * age * age * 0.75) : (wbead ? (age * age * 0.88) : (age * age * 0.85));\n"
       "      float sband = wbead ? 0.16 : 0.28;\n"
       "      float rdis = smoothstep(erode, erode + sband, anrm.a * acol.a);\n"
       "      float onset = fball ? smoothstep(0.35, 0.75, age) : smoothstep(0.14, 0.48, age);\n"
       "      dm = mix(1.0, rdis, onset);\n"
       "    }\n"
       "    float sa = acol.a * dm * soft_fade;\n"
       "    if (sa < 0.004) discard;\n"
       "    float thickness = anrm.b;\n"
       "    float tier = u_efx_params.y;\n"
       "    vec3 cam_fwd = normalize(u_viewdir.xyz);\n"
       "    vec3 wn = -cam_fwd;\n"
       "    if (is_wet || ((flags & FX_FLAG_LIT) != 0u && u_efx_params.w > 0.5)) {\n"
       "      vec3 cam_right = normalize(u_liquid_view_right.xyz);\n"
       "      vec3 cam_up = normalize(u_liquid_view_up.xyz);\n"
       "      vec2 nxy = anrm.xy * 2.0 - 1.0;\n"
       "      vec2 rn = vec2(nxy.x * v_roll_ribbon.x - nxy.y * v_roll_ribbon.y,\n"
       "                     nxy.x * v_roll_ribbon.y + nxy.y * v_roll_ribbon.x);\n"
       "      float nz = sqrt(clamp(1.0 - dot(rn, rn), 0.0, 1.0));\n"
       "      wn = normalize(cam_right * rn.x + cam_up * rn.y - cam_fwd * nz);\n"
       "    }\n"
       "    if (is_wet) {\n"
       "      bool is_mist = tile0 <= 3u;\n"
       "      bool is_chunk = (tile0 >= 10u && tile0 <= 14u);\n"
       "      bool is_bone = (tile0 >= 13u && tile0 <= 14u);\n"
       "      vec3 to_eye = u_vieworg.xyz - v_world_pos;\n"
       "      float el2 = dot(to_eye, to_eye);\n"
       "      vec3 V = el2 > 1e-8 ? (to_eye * inversesqrt(el2)) : (-cam_fwd);\n"
       "      float ndv = max(dot(wn, V), 0.001);\n"
       "      vec3 al_tex = is_lin ? efx_srgb_to_lin(acol.rgb) : acol.rgb;\n"
       "      vec3 alb = base_rgb * al_tex;\n"
       "      if (!is_chunk) alb *= mix(is_mist ? 1.24 : 1.18, is_mist ? 0.56 : 0.34, smoothstep(0.14, 0.90, thickness));\n"
       "      else if (!is_bone) alb *= mix(1.08, 0.78, thickness);\n"
       "      vec3 kdir = normalize(vec3(0.24, 0.18, 0.95) + V * 0.20);\n"
       "      float kwrap = 0.68 + 0.32 * clamp(dot(wn, kdir) * 0.6 + 0.4, 0.0, 1.0);\n"
       "      vec3 dacc = alb * kwrap;\n"
       "      float sss_m = is_mist ? (1.0 - thickness * 0.50) : (is_bone ? 0.06 : (is_chunk ? 0.14 : (1.0 - thickness * 0.70)));\n"
       "      float spow = is_mist ? 44.0 : (is_chunk ? (is_bone ? 32.0 : 46.0) : 76.0);\n"
       "      float sgain = is_mist ? (0.26 * smoothstep(0.32, 0.85, thickness)) : (is_bone ? 0.34 : (is_chunk ? 0.62 : 0.96));\n"
       "      float kspec = pow(clamp(dot(wn, normalize(V + kdir)), 0.0, 1.0), spow) * sgain;\n"
       "      float fres = pow(clamp(1.0 - ndv, 0.0, 1.0), 3.6);\n"
       "      float rlum = max(dot(max(base_rgb, vec3(0.18)), vec3(0.299, 0.587, 0.114)), 0.14);\n"
       "      vec3 sacc = vec3(rlum, rlum * 0.94, rlum * 0.92) * (kspec * 0.65 + fres * (is_mist ? 0.04 : 0.24));\n");
  if (bits & GLS_DYNAMIC_LIGHTS) {
    GLSF("      if ((flags & FX_FLAG_LIT) != 0u && u_efx_params.w > 0.5) {\n"
         "        vec3 dl_d, dl_s;\n"
         "        efx_accum_dlights(wn, V, cam_fwd, tier, true, thickness, sss_m, spow, sgain, dl_d, dl_s);\n"
         "        dacc += alb * dl_d;\n"
         "        sacc += dl_s;\n"
         "      }\n");
  }
  GLSF("      float a = clamp(v_base_color.a * sa, 0.0, 1.0);\n"
       "      float smask = smoothstep(0.08, 0.40, a) * soft_fade;\n"
       "      vec3 em = emis_rgb * al_tex * sa;\n"
       "      out_col = vec4(dacc * a + sacc * smask + em, a);\n"
       "      bloom_emit = em * 0.45;\n"
       "    } else {\n"
       "      vec3 lit_col = base_rgb;\n"
       "      if ((flags & FX_FLAG_LIT) != 0u && u_efx_params.w > 0.5) {\n"
       "        float hemi = 0.78 + 0.22 * (wn.z * 0.5 + 0.5);\n"
       "        vec3 acc = base_rgb * hemi;\n");
  if (bits & GLS_DYNAMIC_LIGHTS) {
    GLSF("        vec3 dl_d, dl_s;\n"
         "        efx_accum_dlights(wn, -cam_fwd, cam_fwd, tier, false, thickness, 0.0, 16.0, 0.0, dl_d, dl_s);\n"
         "        acc += base_rgb * dl_d;\n");
  }
  GLSF("        lit_col = acc;\n"
       "      }\n"
       "      if ((flags & FX_FLAG_DARK_VOID) != 0u) {\n"
       "        float a = clamp(v_base_color.a * sa, 0.0, 1.0);\n"
       "        float rg = clamp((1.0 - thickness) * sa, 0.0, 1.0) * (1.0 - age);\n"
       "        vec3 em = emis_rgb * (rg * 0.45);\n"
       "        out_col = vec4(vec3(0.02, 0.01, 0.04) * a + em, a);\n"
       "        bloom_emit = em * 0.55;\n"
       "      } else if ((flags & FX_FLAG_FIRE_RAMP) != 0u) {\n"
       "        float heat = acol.r; float soot = acol.g; float embers = acol.b;\n"
       "        float cool = clamp(1.36 - age * 1.22, 0.0, 1.0);\n"
       "        float temp = clamp(heat * cool, 0.0, 1.0);\n"
       "        float fmask = smoothstep(0.06, 0.46, temp) * sa;\n"
       "        vec3 frgb = efx_blackbody(temp) * emis_rgb * (fmask * 1.48);\n"
       "        vec3 ergb = vec3(2.65, 1.20, 0.32) * emis_rgb * (embers * clamp(1.0 - age * 0.68, 0.0, 1.0) * sa);\n"
       "        float sbody = smoothstep(0.05, 0.52, soot);\n"
       "        float sramp = mix(0.85, 1.55, smoothstep(0.08, 0.42, age));\n"
       "        float sa_s = clamp(sbody * sa * v_base_color.a * sramp, 0.0, 1.0);\n"
       "        float iscat = (tier >= 0.5) ? (clamp(heat * 1.05 + (1.0 - thickness) * 0.38, 0.0, 1.0) *\n"
       "                      clamp(1.05 - age * 0.96, 0.0, 1.0) * ((tier >= 1.5) ? 0.72 : 0.40)) : 0.0;\n"
       "        vec3 wback = vec3(1.45, 0.28, 0.04) * emis_rgb * (iscat * sa_s);\n"
       "        out_col = vec4(lit_col * sa_s + wback + frgb + ergb, sa_s);\n"
       "        bloom_emit = (frgb + ergb) * 0.52;\n"
       "      } else if ((flags & FX_FLAG_PLASMA_ORB) != 0u) {\n"
       "        float energy = acol.r; float body = acol.g; float elec = acol.b;\n"
       "        vec2 pn = anrm.xy * 2.0 - 1.0;\n"
       "        float pnz = sqrt(clamp(1.0 - dot(pn, pn), 0.0, 1.0));\n"
       "        float fres = pow(clamp(1.0 - pnz, 0.0, 1.0), 2.4);\n"
       "        float ba = clamp(smoothstep(0.06, 0.65, body) * sa * v_base_color.a, 0.0, 1.0);\n"
       "        vec3 brgb = lit_col * ((0.42 + 0.58 * pnz) * ba);\n"
       "        float fis = smoothstep(0.14, 0.88, energy);\n"
       "        float hc = energy * energy * energy;\n"
       "        float pulse = 0.90 + 0.20 * age;\n"
       "        float elum = max(dot(emis_rgb, vec3(0.299, 0.587, 0.114)), 0.25);\n"
       "        vec3 dtint = emis_rgb * 0.85;\n"
       "        vec3 hwhite = mix(emis_rgb, vec3(elum * 1.45), 0.55);\n"
       "        vec3 prgb = (dtint * fis * (0.48 + 0.52 * thickness) + hwhite * hc * 0.65 +\n"
       "                     emis_rgb * fres * (0.40 + 0.60 * body) * 0.42) * (sa * pulse);\n"
       "        float emask = smoothstep(0.12, 0.86, elec);\n"
       "        float ecore = smoothstep(0.58, 0.96, elec);\n"
       "        vec3 ewhite = mix(emis_rgb, vec3(elum * 1.75), 0.72);\n"
       "        vec3 ergb = (emis_rgb * (emask * 0.65) + ewhite * (ecore * 0.85)) * sa;\n"
       "        out_col = vec4(brgb + prgb + ergb, ba);\n"
       "        bloom_emit = (prgb + ergb) * 0.65;\n"
       "      } else {\n"
       "        vec3 al_tex = is_lin ? efx_srgb_to_lin(acol.rgb) : acol.rgb;\n"
       "        float a = clamp(v_base_color.a * sa, 0.0, 1.0);\n"
       "        vec3 em = emis_rgb * al_tex * sa;\n"
       "        out_col = vec4(lit_col * al_tex * a + em, a);\n"
       "        bloom_emit = em * 0.55;\n"
       "      }\n"
       "    }\n"
       "  }\n");
  write_efx_vol_fog_apply(buf, bits, ext_bits, true);
  if (bits & GLS_BLOOM_GENERATE) {
    GLSF("  o_bloom = vec4(max(bloom_emit, vec3(0.0)), out_col.a);\n");
  }
  GLSF("  o_color = out_col;\n"
       "}\n");
}

static void write_fx_distortion_fs(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  write_header(buf, bits, ext_bits);
  write_block(buf, bits);
  GLSF("#define FX_DISTORT_MODE_RIBBON         0u\n"
       "#define FX_DISTORT_FLAG_SOFT_DEPTH     (1u << 0u)\n"
       "#define FX_DISTORT_FLAG_CHROMATIC      (1u << 1u)\n"
       "#define FX_DISTORT_FLAG_DOUBLE_RING    (1u << 3u)\n");
  GLSL(uniform sampler2D u_refract;)
  GLSL(uniform sampler2D u_liquid_depth;)
  GLSF("in vec3 v_world_pos;\n"
       "in float v_eye_depth;\n"
       "in vec4 v_uv_params;\n"
       "in vec4 v_distort_arg;\n"
       "in vec4 v_axis_basis;\n"
       "in vec3 v_sheen_tint;\n"
       "flat in uint v_packed_meta;\n");
  if (gl_config.ver_es)
    GLSL(layout(location = 0))
  GLSL(out vec4 o_color;)
  if (bits & GLS_BLOOM_GENERATE) {
    if (gl_config.ver_es)
      GLSL(layout(location = 1))
    GLSL(out vec4 o_bloom;)
  }
  write_efx_srgb_helpers(buf);
  GLSF("vec3 dist_sample_safe(vec2 base_uv, vec2 ofs, float min_raw_d) {\n"
       "  vec2 cuv = clamp(base_uv + ofs, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
       "  float rd = texture(u_liquid_depth, cuv).r;\n"
       "  if (rd <= 0.2505 || rd < min_raw_d) {\n"
       "    vec2 huv = clamp(base_uv + ofs * 0.4, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
       "    float hrd = texture(u_liquid_depth, huv).r;\n"
       "    cuv = (hrd <= 0.2505 || hrd < min_raw_d) ? base_uv : huv;\n"
       "  }\n"
       "  return textureLod(u_refract, cuv, 0.0).rgb;\n"
       "}\n"
       "void main() {\n"
       "  uint pkd = v_packed_meta;\n"
       "  uint mode = pkd & 0xFu;\n"
       "  uint flags = (pkd >> 20u) & 0xFFFu;\n"
       "  vec2 luv = v_uv_params.xy;\n"
       "  float age = clamp(v_uv_params.w, 0.0, 1.0);\n"
       "  float fade_a = clamp(v_distort_arg.y, 0.0, 1.0);\n"
       "  if (fade_a <= 0.003) discard;\n"
       "  if (mode == FX_DISTORT_MODE_RIBBON) {\n"
       "    float qy = luv.y * 2.0 - 1.0;\n"
       "    if (qy * qy >= 1.0) discard;\n"
       "  } else {\n"
       "    vec2 qp = luv * 2.0 - 1.0;\n"
       "    float r2 = dot(qp, qp);\n"
       "    if (r2 >= 1.0 || r2 < 1e-6) discard;\n"
       "  }\n"
       "  float zn = max(u_efx_screen.z, 0.5);\n"
       "  float zf = max(u_efx_screen.w, zn + 16.0);\n"
       "  vec2 base_uv = clamp(gl_FragCoord.xy * u_efx_screen.xy, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
       "  float raw_base_d = texture(u_liquid_depth, base_uv).r;\n"
       "  if (raw_base_d <= 0.2505) discard;\n"
       "  float scene_d = efx_lin_depth(zn, zf, raw_base_d);\n"
       "  float ddiff = scene_d - v_eye_depth;\n"
       "  if (ddiff <= 0.0) discard;\n"
       "  float soft_fade = 1.0;\n"
       "  if ((flags & FX_DISTORT_FLAG_SOFT_DEPTH) != 0u && v_uv_params.z > 0.0 && u_efx_params.x > 1e-4) {\n"
       "    soft_fade = clamp((ddiff * v_uv_params.z) / u_efx_params.x, 0.0, 1.0);\n"
       "    soft_fade = soft_fade * soft_fade * (3.0 - 2.0 * soft_fade);\n"
       "  }\n"
       "  vec2 dn = vec2(0.0); float mask = 0.0; float sheen = 0.0;\n"
       "  if (mode == FX_DISTORT_MODE_RIBBON) {\n"
       "    float y = luv.y * 2.0 - 1.0; float y2 = y * y;\n"
       "    float u = v_distort_arg.z;\n"
       "    vec2 sdir = v_axis_basis.xy;\n"
       "    vec2 adir = vec2(-sdir.y, sdir.x);\n"
       "    float cyl = sin(y * 3.14159265) * (1.0 - y2);\n"
       "    float w1 = sin(u * 8.5 - u_time * 14.0 + y * 3.2);\n"
       "    float w2 = sin(u * 16.5 + u_time * 18.5 - y * 5.2) * 0.55;\n"
       "    float w3 = cos(u * 6.0 - u_time * 10.5 + y * 4.0);\n"
       "    float sw = clamp(1.0 - age * 1.35, 0.0, 1.0);\n"
       "    float hw = 0.45 + 0.55 * smoothstep(0.06, 0.55, age);\n"
       "    dn = sdir * (cyl * (1.05 * sw + 0.36) + (w1 + w2) * 0.44 * hw) + adir * ((w3 - w2 * 0.65) * 0.28 * hw);\n"
       "    float renv = pow(clamp(1.0 - y2, 0.0, 1.0), 1.25);\n"
       "    mask = clamp(renv * fade_a * soft_fade, 0.0, 1.0);\n"
       "    sheen = abs(cyl) * sw * renv * 0.14;\n"
       "  } else {\n"
       "    vec2 p = luv * 2.0 - 1.0; float r = length(p);\n"
       "    vec2 sr = p.x * v_axis_basis.xy + p.y * v_axis_basis.zw;\n"
       "    float srl = length(sr);\n"
       "    vec2 rdir = srl > 1e-4 ? (sr / srl) : (p / r);\n"
       "    float rc = mix(0.22, 0.76, sqrt(age));\n"
       "    float rw = mix(0.22, 0.11, age);\n"
       "    float d1 = (r - rc) / max(rw, 0.03);\n"
       "    float e1 = exp(-d1 * d1 * 2.2);\n"
       "    float slope = -d1 * e1;\n"
       "    float renv = exp(-d1 * d1 * 1.35);\n"
       "    if ((flags & FX_DISTORT_FLAG_DOUBLE_RING) != 0u) {\n"
       "      float d2 = (r - rc * 0.62) / max(rw * 0.85, 0.03);\n"
       "      float e2 = exp(-d2 * d2 * 2.8) * (1.0 - age);\n"
       "      slope += -0.45 * d2 * e2; renv += 0.38 * e2;\n"
       "    }\n"
       "    float ang = atan(p.y, p.x);\n"
       "    float rm = 0.86 + 0.14 * sin(ang * 5.0 + v_distort_arg.z * 2.0 + u_time * 8.0);\n"
       "    float ef = smoothstep(1.0, 0.70, r) * smoothstep(0.0, 0.08, r);\n"
       "    dn = rdir * (slope * rm * ef);\n"
       "    mask = clamp(renv * ef * fade_a * soft_fade, 0.0, 1.0);\n"
       "    sheen = exp(-d1 * d1 * 4.5) * ef * (1.0 - age) * 0.16;\n"
       "  }\n"
       "  if (mask < 0.004) discard;\n"
       "  vec2 edge_d = min(base_uv - u_liquid_bounds.xy, u_liquid_bounds.zw - base_uv);\n"
       "  float efade = smoothstep(0.0, 0.025, min(edge_d.x, edge_d.y));\n"
       "  vec2 focal = u_liquid_surface.zw;\n"
       "  float edist = max(v_eye_depth, 36.0);\n"
       "  float max_uv = max(u_efx_viewmodel.w, 0.025);\n"
       "  vec2 ofs = clamp(dn * (v_distort_arg.x * mask * efade) * focal / edist, vec2(-max_uv), vec2(max_uv));\n"
       "  float min_d = max(v_eye_depth - 1.5, zn);\n"
       "  float min_raw_d = ((zn + zf) - (2.0 * zn * zf) / min_d) / max(zf - zn, 1e-4) * 0.5 + 0.5;\n"
       "  vec3 refr;\n"
       "  if ((flags & FX_DISTORT_FLAG_CHROMATIC) != 0u && u_efx_viewmodel.z > 0.001 && dot(ofs, ofs) > 1e-7) {\n"
       "    float chr = u_efx_viewmodel.z * clamp(1.0 - age * 0.65, 0.0, 1.0);\n"
       "    vec2 uv_r = clamp(base_uv + ofs * (1.0 + chr), u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
       "    float rd_r = texture(u_liquid_depth, uv_r).r;\n"
       "    if (rd_r <= 0.2505 || rd_r < min_raw_d) {\n"
       "      refr = dist_sample_safe(base_uv, ofs, min_raw_d);\n"
       "    } else {\n"
       "      refr.r = textureLod(u_refract, uv_r, 0.0).r;\n"
       "      refr.g = dist_sample_safe(base_uv, ofs, min_raw_d).g;\n"
       "      refr.b = dist_sample_safe(base_uv, ofs * (1.0 - chr), min_raw_d).b;\n"
       "    }\n"
       "  } else {\n"
       "    refr = dist_sample_safe(base_uv, ofs, min_raw_d);\n"
       "  }\n"
       "  float ba = smoothstep(0.0, 0.12, mask);\n"
       "  vec3 st = (u_hdr_out_params.x > 0.5) ? efx_srgb_to_lin(v_sheen_tint) : v_sheen_tint;\n"
       "  vec3 srgb = st * (sheen * soft_fade * fade_a);\n");
  if (bits & GLS_FOG_GLOBAL) {
    GLSF("  { float sfd = u_fog_color.a * length(v_world_pos - u_vieworg.xyz);\n"
         "    srgb *= exp(-(sfd * sfd)); }\n");
  }
  GLSF("  o_color = vec4(refr * ba + srgb, ba);\n");
  if (bits & GLS_BLOOM_GENERATE) {
    GLSF("  o_bloom = vec4(srgb * 0.45, 0.0);\n");
  }
  GLSF("}\n");
}

static void write_blood_decals_fs(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  write_header(buf, bits, ext_bits);
  write_block(buf, bits);
  if (bits & GLS_DYNAMIC_LIGHTS) {
    write_dynamic_light_block(buf, bits);
    write_shadow_page_block(buf, bits);
  }
  GLSF("#define BLOOD_STYLE_BURST   0u\n"
       "#define BLOOD_STYLE_STREAK  1u\n"
       "#define BLOOD_STYLE_DRIP    2u\n"
       "#define BLOOD_STYLE_POOL    3u\n"
       "#define BLOOD_STYLE_DROPLET 4u\n"
       "#define BLOOD_STYLE_SKID    5u\n"
       "#define BLOOD_FLAG_GREEN    (1u << 4u)\n"
       "#define BLOOD_FLAG_OUTDOOR  (1u << 5u)\n"
       "#define BLOOD_FLAG_PAINT    (1u << 6u)\n");
  GLSL(uniform sampler2D u_blood_atlas;)
  GLSL(uniform sampler2D u_blood_normal;)
  GLSL(uniform sampler2D u_ibl_env;)
  if ((ext_bits & GLSEXT_VOLUMETRIC_FOG) && qglTexImage3D)
    GLSL(uniform sampler3D u_volumetric_3d;)
  GLSF("struct PbrProbe {\n"
       "  vec4 mins_weight; vec4 maxs_pad; vec4 center_radius; vec4 faces[6];\n"
       "};\n"
       "layout(std140) uniform PbrProbes {\n"
       "  vec4 u_pbr_probe_hdr;\n"
       "  PbrProbe u_pbr_probes[32];\n"
       "};\n"
       "in vec3 v_world_pos;\n"
       "in float v_weight;\n"
       "in vec4 v_uv_local;\n"
       "in vec4 v_normal_age;\n"
       "in vec4 v_tangent_sign;\n"
       "in vec3 v_baked_light;\n"
       "flat in uint v_packed_meta;\n");
  if (gl_config.ver_es)
    GLSL(layout(location = 0))
  GLSL(out vec4 o_color;)
  if (bits & GLS_BLOOM_GENERATE) {
    if (gl_config.ver_es)
      GLSL(layout(location = 1))
    GLSL(out vec4 o_bloom;)
  }
  if (bits & GLS_DYNAMIC_LIGHTS)
    write_dynamic_lights(buf, bits, false);
  write_efx_srgb_helpers(buf);
  GLSF("float bld_ggx(float ndh, float rough) {\n"
       "  float a = rough * rough; float a2 = a * a;\n"
       "  float d = (ndh * ndh) * (a2 - 1.0) + 1.0;\n"
       "  return a2 / max(3.14159265 * d * d, 1e-4);\n"
       "}\n"
       "float bld_spec(vec3 N, vec3 V, vec3 L, float rough, float F0) {\n"
       "  float ndl = clamp(dot(N, L), 0.0, 1.0);\n"
       "  if (ndl <= 1e-4) return 0.0;\n"
       "  vec3 H = normalize(V + L);\n"
       "  float ndh = clamp(dot(N, H), 0.0, 1.0);\n"
       "  float vdh = clamp(dot(V, H), 0.0, 1.0);\n"
       "  float ndv = max(dot(N, V), 0.04);\n"
       "  float D = bld_ggx(ndh, rough);\n"
       "  float f1 = 1.0 - vdh; float f2 = f1 * f1;\n"
       "  float F = F0 + (1.0 - F0) * (f2 * f2 * f1);\n"
       "  float k = (rough + 1.0); k = (k * k) * 0.125;\n"
       "  float dv = ndv * (1.0 - k) + k;\n"
       "  float dl_k = ndl * (1.0 - k) + k;\n"
       "  return min((D * F * ndl) / max(4.0 * dv * dl_k, 0.001), 6.0);\n"
       "}\n"
       "vec3 bld_sample_env(vec3 wp, vec3 R, vec3 room_l, float rough, float tier) {\n"
       "  float up = clamp(R.z * 0.5 + 0.5, 0.0, 1.0);\n"
       "  vec3 grad = mix(room_l * 0.32, room_l * 0.95 + vec3(0.08), pow(up, 0.7));\n"
       "  if (tier < 1.5) return grad;\n"
       "  int cnt = int(u_pbr_probe_hdr.x + 0.5);\n"
       "  vec3 psum = vec3(0.0); float wsum = 0.0;\n"
       "  vec3 sq = R * R;\n"
       "  for (int i = 0; i < 32; ++i) {\n"
       "    if (i >= cnt) break;\n"
       "    vec3 c = u_pbr_probes[i].center_radius.xyz;\n"
       "    float rmax = max(u_pbr_probes[i].center_radius.w, 16.0) * 1.6;\n"
       "    vec3 dv = wp - c;\n"
       "    float d2 = dot(dv, dv);\n"
       "    if (d2 >= rmax * rmax) continue;\n"
       "    float w = clamp(1.0 - sqrt(d2) / rmax, 0.0, 1.0); w *= w;\n"
       "    vec3 col = sq.x * (R.x >= 0.0 ? u_pbr_probes[i].faces[0].rgb : u_pbr_probes[i].faces[1].rgb)\n"
       "             + sq.y * (R.y >= 0.0 ? u_pbr_probes[i].faces[2].rgb : u_pbr_probes[i].faces[3].rgb)\n"
       "             + sq.z * (R.z >= 0.0 ? u_pbr_probes[i].faces[4].rgb : u_pbr_probes[i].faces[5].rgb);\n"
       "    psum += col * w; wsum += w;\n"
       "  }\n"
       "  vec3 env;\n"
       "  if (wsum >= 0.999) {\n"
       "    env = psum / wsum;\n"
       "  } else {\n"
       "    vec3 d = normalize(R);\n"
       "    vec2 iuv = vec2(atan(d.y, d.x) * (0.5 / 3.14159265) + 0.5, acos(clamp(d.z, -1.0, 1.0)) / 3.14159265);\n"
       "    vec3 sky = textureLod(u_ibl_env, iuv, clamp(rough, 0.0, 1.0) * 4.0).rgb;\n"
       "    env = (wsum > 1e-4) ? mix(sky, psum / wsum, clamp(wsum, 0.0, 1.0)) : sky;\n"
       "  }\n"
       "  float rlum = clamp(max(room_l.r, max(room_l.g, room_l.b)) * 1.15, 0.0, 1.0);\n"
       "  return mix(grad, env * (0.35 + 0.65 * rlum), 0.52);\n"
       "}\n");
  if (bits & GLS_DYNAMIC_LIGHTS) {
    const bool clustered = (bits & GLS_CLUSTERED_LIGHTS) && (gl_config.caps & QGL_CAP_SHADER_STORAGE);
    const bool fast_1tap = ((bits & GLS_SHADOW_FILTER_MASK) != GLS_SHADOW_FILTER_MOMENT);
    if (fast_1tap) {
      GLSF("float bld_shadow_page_fast(float page_value, vec3 wp, vec3 N, out float covered) {\n"
           "  covered = 0.0;\n"
           "  if (page_value < 0.0) return 1.0;\n"
           "  int page = int(page_value + 0.5);\n"
           "  if (page >= int(shadow_global.x)) return 1.0;\n"
           "  shadow_page_t sp = shadow_get_page(page);\n"
           "  vec4 clip = sp.matrix * vec4(wp + N * sp.params.w, 1.0);\n"
           "  if (clip.w <= 0.0) return 1.0;\n"
           "  vec3 tc = clip.xyz * (0.5 / clip.w) + vec3(0.5);\n"
           "  if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0)))) return 1.0;\n"
           "  covered = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));\n"
           "  float uv_scale = sp.location.y > 0.0 ? sp.location.y : 1.0;\n"
           "  float texel_uv = sp.params.y;\n"
           "  vec2 uv_min = vec2(min(0.5 * texel_uv, 0.5 * uv_scale));\n"
           "  vec2 uv_max = vec2(max(uv_scale - 0.5 * texel_uv, uv_min.x));\n"
           "  float bias = sp.params.z;\n"
           "  if (sp.location.w > 0.0 && bias > 0.0) {\n"
           "    float nz = sp.location.z;\n"
           "    bias = clamp(bias * (nz / max(clip.w * clip.w, nz * nz)), 0.000004, 0.004);\n"
           "  }\n"
           "  float res = shadow_compare_depth(sp.location.x, clamp(tc.xy * uv_scale, uv_min, uv_max), tc.z - bias);\n"
           "  return mix(1.0, clamp(res, 0.0, 1.0), clamp(shadow_global.y, 0.0, 1.0));\n"
           "}\n"
           "float bld_shadow_light_fast(dlight_t dl, vec3 wp, vec3 N) {\n"
           "  if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0) return 1.0;\n"
           "  float kind = dl.shadow_pages1.z;\n"
           "  if (kind < 0.5) return 1.0;\n"
           "  float page = kind < 1.5 ? shadow_point_page(dl, wp - dl.position) : dl.shadow_pages0.x;\n"
           "  float cov = 0.0;\n"
           "  return bld_shadow_page_fast(page, wp, N, cov);\n"
           "}\n"
           "float bld_shadow_sun_fast(vec3 wp, vec3 N) {\n"
           "  if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0) return 1.0;\n"
           "  if (shadow_sun.x < 0.0 || shadow_sun.y <= 0.0) return 1.0;\n"
           "  int first_page = int(shadow_sun.x + 0.5);\n"
           "  int page_count = int(shadow_sun.y + 0.5);\n"
           "  for (int i = 0; i < 4; i++) {\n"
           "    if (i >= page_count) break;\n"
           "    float cov = 0.0;\n"
           "    float v = bld_shadow_page_fast(float(first_page + i), wp, N, cov);\n"
           "    if (cov > 0.0) return mix(1.0, v, smoothstep(0.0, 0.08, cov));\n"
           "  }\n"
           "  return 1.0;\n"
           "}\n");
    } else {
      GLSF("float bld_shadow_light_fast(dlight_t dl, vec3 wp, vec3 N) { return shadow_factor_for_light(dl, wp, N); }\n"
           "float bld_shadow_sun_fast(vec3 wp, vec3 N) { return shadow_sun_factor(wp, N); }\n");
    }
    GLSF("void bld_eval_dlight(dlight_t dl, vec3 N, vec3 V, float rough, float F0, float wet, bool use_shad,\n"
         "                     inout vec3 dacc, inout vec3 sacc) {\n"
         "  vec3 to_l = dl.position - v_world_pos;\n"
         "  float r = max(dl.radius, 1.0);\n"
         "  float d2 = dot(to_l, to_l);\n"
         "  if (d2 >= r * r) return;\n"
         "  float inv_d = inversesqrt(max(d2, 1.0));\n"
         "  float atten = clamp(1.0 - (d2 * inv_d) / r, 0.0, 1.0); atten *= atten;\n"
         "  if (atten <= 0.001) return;\n"
         "  vec3 L = to_l * inv_d;\n"
         "  float spot = 1.0;\n"
         "  if (dl.cone.w != 0.0) {\n"
         "    float mag = -dot(L, dl.cone.xyz);\n"
         "    float cc = clamp(dl.cone.w, -1.0, 0.9999);\n"
         "    spot = clamp((mag - cc) / max(1.0 - cc, 1e-4), 0.0, 1.0);\n"
         "    if (spot <= 0.0) return;\n"
         "  }\n"
         "  float vis = use_shad ? bld_shadow_light_fast(dl, v_world_pos, N) : 1.0;\n"
         "  vec3 lcol = max(dl.color.rgb, vec3(0.0)) * (max(dl.color.a, 0.0) * atten * spot * vis);\n"
         "  float ndl = clamp(dot(N, L) * 0.72 + 0.28, 0.0, 1.0);\n"
         "  dacc += lcol * (ndl * 1.35);\n"
         "  sacc += lcol * (bld_spec(N, V, L, rough, F0) * wet * 1.45);\n"
         "}\n"
         "void bld_accum_dlights(vec3 N, vec3 V, float rough, float F0, float wet, float tier,\n"
         "                       out vec3 dacc, out vec3 sacc) {\n"
         "  dacc = vec3(0.0); sacc = vec3(0.0);\n"
         "  bool use_shad = (tier >= 2.5);\n"
         "  if (use_shad && shadow_sun.y > 0.5 && u_r11_sun_color.a > 0.001) {\n"
         "    vec3 sdir = normalize(-u_r11_sun_dir.xyz);\n"
         "    float svis = bld_shadow_sun_fast(v_world_pos, N);\n"
         "    float sndl = clamp(dot(N, sdir) * 0.72 + 0.28, 0.0, 1.0);\n"
         "    vec3 scol = u_r11_sun_color.rgb * (u_r11_sun_color.a * svis * 0.65);\n"
         "    dacc += scol * sndl;\n"
         "    sacc += scol * (bld_spec(N, V, sdir, rough, F0) * wet * 1.15);\n"
         "  }\n"
         "  if (use_shad && u_r11_lighting.y > 0.5) {\n"
         "    dacc += r11_sample_gi_grid(v_world_pos).rgb * (max(u_r11_lighting.z, 0.0) * 0.35);\n"
         "  }\n"
         "  if (num_dlights <= 0) return;\n");
    if (clustered) {
      GLSF("  int tx = clamp(int((gl_FragCoord.x - cluster_viewport.x) * cluster_viewport.z * 16.0), 0, 15);\n"
           "  int ty = clamp(int((gl_FragCoord.y - cluster_viewport.y) * cluster_viewport.w * 8.0), 0, 7);\n"
           "  float dep = 1.0 / max(gl_FragCoord.w, 1e-6);\n"
           "  int tz = clamp(int(floor(log2(max(dep, cluster_depth.x)) * cluster_depth.z + cluster_depth.w)), 0, 23);\n"
           "  int base = (tx + ty * 16 + tz * 128) * 2;\n"
           "  uvec4 m0 = b_light_clusters[base];\n"
           "  uvec4 m1 = b_light_clusters[base + 1];\n"
           "  while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u) {\n"
           "    int idx;\n"
           "    if (m0.x != 0u)      { idx =       findLSB(m0.x); m0.x &= m0.x - 1u; }\n"
           "    else if (m0.y != 0u) { idx =  32 + findLSB(m0.y); m0.y &= m0.y - 1u; }\n"
           "    else if (m0.z != 0u) { idx =  64 + findLSB(m0.z); m0.z &= m0.z - 1u; }\n"
           "    else if (m0.w != 0u) { idx =  96 + findLSB(m0.w); m0.w &= m0.w - 1u; }\n"
           "    else if (m1.x != 0u) { idx = 128 + findLSB(m1.x); m1.x &= m1.x - 1u; }\n"
           "    else if (m1.y != 0u) { idx = 160 + findLSB(m1.y); m1.y &= m1.y - 1u; }\n"
           "    else if (m1.z != 0u) { idx = 192 + findLSB(m1.z); m1.z &= m1.z - 1u; }\n"
           "    else                 { idx = 224 + findLSB(m1.w); m1.w &= m1.w - 1u; }\n"
           "    if (idx < num_dlights) {\n"
           "      bld_eval_dlight(b_light_records[idx], N, V, rough, F0, wet, use_shad, dacc, sacc);\n"
           "    }\n"
           "  }\n"
           "}\n");
    } else {
      GLSF("  int nl = min(num_dlights, 16);\n"
           "  for (int i = 0; i < 16; i++) {\n"
           "    if (i >= nl) break;\n"
           "    bld_eval_dlight(dlights[i], N, V, rough, F0, wet, use_shad, dacc, sacc);\n"
           "  }\n"
           "}\n");
    }
  }
  GLSF("void main() {\n"
       "  uint pkd = v_packed_meta;\n"
       "  uint style = pkd & 0xFu;\n"
       "  bool is_green = (pkd & BLOOD_FLAG_GREEN) != 0u;\n"
       "  bool is_outdoor = (pkd & BLOOD_FLAG_OUTDOOR) != 0u;\n"
       "  bool is_paint = (pkd & BLOOD_FLAG_PAINT) != 0u;\n"
       "  float seed = float((pkd >> 8u) & 0xFFu) * (1.0 / 255.0);\n"
       "  float dalpha = float((pkd >> 16u) & 0xFFu) * (1.0 / 255.0);\n"
       "  float fweight = clamp(v_weight, 0.0, 1.0);\n"
       "  if (fweight <= 0.003 || dalpha <= 0.003) discard;\n"
       "  vec4 btex = texture(u_blood_atlas, v_uv_local.xy);\n"
       "  float thickness = btex.r; float mottle = btex.g; float arrival = btex.b; float ba = btex.a;\n"
       "  if (ba < 0.008) discard;\n"
       "  float age = max(v_normal_age.w, 0.0);\n"
       "  float prog = v_uv_local.z; float anim_t = v_uv_local.w;\n"
       "  float fmask = 1.0; float lbead = 0.0; float lslope = 0.0; float fbead = 0.0;\n"
       "  if (style == BLOOD_STYLE_POOL) {\n"
       "    fmask = smoothstep(prog + 0.04, prog - 0.05, arrival);\n"
       "    fbead = smoothstep(0.085, 0.0, abs(arrival - prog)) * (1.0 - anim_t) * step(0.15, arrival);\n"
       "    thickness *= mix(0.55, 1.0, smoothstep(prog + 0.04, prog - 0.22, arrival));\n"
       "  } else if (style == BLOOD_STYLE_DRIP) {\n"
       "    fmask = smoothstep(prog + 0.025, prog - 0.028, arrival);\n"
       "    float td = prog - arrival;\n"
       "    float mov = 1.0 - smoothstep(0.86, 1.0, anim_t);\n"
       "    float tofs = (td - 0.024) / 0.028;\n"
       "    lbead = exp(-tofs * tofs) * step(0.15, arrival) * mov;\n"
       "    lslope = clamp(-tofs, -1.0, 1.0) * lbead;\n"
       "  } else {\n"
       "    fmask = smoothstep(prog + 0.06, prog - 0.05, arrival);\n"
       "  }\n"
       "  float rain_w = (is_outdoor && u_efx_params.z >= 3.5) ? clamp(u_r16_pbr_ext.z, 0.0, 1.0) : 0.0;\n"
       "  float alpha = clamp(ba * fmask * fweight * dalpha * (1.0 - rain_w * 0.32), 0.0, 1.0);\n"
       "  if (alpha < 0.008) discard;\n"
       "  vec4 ntex = texture(u_blood_normal, v_uv_local.xy);\n"
       "  float dry_rate = mix(0.016, 0.082, ntex.a);\n"
       "  float dry = clamp(age * dry_rate, 0.0, 1.0) * smoothstep(0.25, 2.6, age) * (1.0 - rain_w * 0.85);\n"
       "  float odepth = clamp(thickness * (0.76 + 0.46 * mottle) + fbead * 0.26 + lbead * 0.36, 0.0, 1.0);\n"
       "  bool is_lin = (u_hdr_out_params.x > 0.5);\n"
       "  vec3 albedo; vec3 acid_em = vec3(0.0);\n"
       "  if (is_paint) {\n"
       "    albedo = max(v_baked_light, vec3(0.08));\n"
       "  } else if (is_green) {\n"
       "    vec3 fy = mix(vec3(0.95, 0.90, 0.04), vec3(0.68, 0.62, 0.015), smoothstep(0.12, 0.86, odepth));\n"
       "    albedo = mix(fy, vec3(0.46, 0.40, 0.025), dry * 0.74);\n"
       "    float bp = 0.82 + 0.18 * sin(u_time * 3.8 + seed * 12.0 + mottle * 9.0);\n"
       "    acid_em = vec3(0.58, 0.52, 0.015) * smoothstep(0.20, 0.84, odepth) * (1.0 - dry * 0.68) * bp;\n"
       "    if (is_lin) acid_em = efx_srgb_to_lin(acid_em) * 1.4;\n"
       "  } else {\n"
       "    float hs = (seed - 0.5) * 0.03;\n"
       "    vec3 fr = mix(vec3(0.42 + hs, 0.014, 0.010), vec3(0.22 + hs * 0.25, 0.0055, 0.0045), smoothstep(0.14, 0.84, odepth));\n"
       "    albedo = mix(fr, vec3(0.135, 0.015, 0.011), dry * 0.80);\n"
       "    albedo *= mix(1.0, 0.78 + 0.40 * mottle, 0.30 + 0.35 * dry);\n"
       "  }\n"
       "  if (is_lin) albedo = efx_srgb_to_lin(albedo);\n"
       "  vec3 gn = normalize(v_normal_age.xyz);\n"
       "  vec3 T = v_tangent_sign.xyz - gn * dot(v_tangent_sign.xyz, gn);\n"
       "  float tl2 = dot(T, T);\n"
       "  T = tl2 > 1e-8 ? (T * inversesqrt(tl2)) : normalize(cross(abs(gn.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0), gn));\n"
       "  vec3 B = cross(gn, T) * (v_tangent_sign.w >= 0.0 ? 1.0 : -1.0);\n"
       "  float imask = smoothstep(0.18, 0.58, thickness) * smoothstep(0.24, 0.72, alpha);\n"
       "  vec2 nxy = (ntex.rg * 2.0 - 1.0) * (mix(0.76, 0.32, dry) * imask);\n"
       "  nxy.y += lslope * 0.42 * smoothstep(0.18, 0.55, alpha);\n"
       "  if (style == BLOOD_STYLE_POOL) {\n"
       "    float pw = smoothstep(0.30, 0.78, thickness) * (1.0 - dry * 0.85);\n"
       "    nxy += vec2(sin(v_world_pos.x * 0.22 + mottle * 6.2831), cos(v_world_pos.y * 0.22 - mottle * 4.7123)) * (0.09 * pw);\n"
       "  }\n"
       "  float nl2 = dot(nxy, nxy); if (nl2 > 0.49) nxy *= inversesqrt(nl2) * 0.70;\n"
       "  vec3 N = normalize(T * nxy.x + B * nxy.y + gn * sqrt(clamp(1.0 - dot(nxy, nxy), 0.0, 1.0)));\n"
       "  vec3 to_eye = u_vieworg.xyz - v_world_pos;\n"
       "  float el2 = dot(to_eye, to_eye);\n"
       "  vec3 V = el2 > 1e-8 ? (to_eye * inversesqrt(el2)) : gn;\n"
       "  float fres_ndv = max(dot(normalize(mix(gn, N, 0.16)), V), 0.04);\n"
       "  float tier = u_efx_params.y;\n"
       "  float wet = clamp((1.0 - dry * 0.86) * (0.36 + 0.64 * ntex.b) + lbead * 0.38 + fbead * 0.26 + rain_w * 0.45, 0.0, 1.0);\n"
       "  float rough = mix(0.74, 0.09, wet);\n"
       "  const float F0 = 0.028;\n"
       "  vec3 room_l = is_paint ? (is_lin ? vec3(0.68) : vec3(0.85)) : max(is_lin ? efx_srgb_to_lin(v_baked_light) : v_baked_light, vec3(0.02));\n"
       "  float rlum = dot(room_l, vec3(0.299, 0.587, 0.114));\n"
       "  vec3 kdir = normalize(vec3(0.24, 0.18, 0.95) + V * 0.22);\n"
       "  vec3 diff_l = room_l * (0.78 + 0.22 * clamp(dot(N, kdir) * 0.6 + 0.4, 0.0, 1.0));\n"
       "  float smask = (alpha * alpha) * smoothstep(0.28, 0.72, thickness) * fweight;\n"
       "  vec3 sacc = room_l * (bld_spec(N, V, kdir, rough, F0) * wet * ((tier >= 1.5) ? 0.95 : 0.70));\n"
       "  if (tier >= 0.5) {\n"
       "    float ff1 = 1.0 - fres_ndv; float ff2 = ff1 * ff1;\n"
       "    float fres = F0 + (1.0 - F0) * (ff2 * ff2 * ff1);\n"
       "    vec3 env = bld_sample_env(v_world_pos, reflect(-V, N), room_l, rough, tier);\n"
       "    float eb = mix(0.03, 0.26, wet) * ((tier >= 1.5) ? 1.0 : 0.70);\n"
       "    sacc += env * (fres * eb * imask * (0.40 + 0.60 * clamp(rlum * 2.0, 0.0, 1.0)));\n"
       "  }\n");
  if (bits & GLS_DYNAMIC_LIGHTS) {
    GLSF("  if (u_efx_params.w > 0.5) {\n"
         "    vec3 dl_d, dl_s;\n"
         "    bld_accum_dlights(N, V, rough, F0, wet, tier, dl_d, dl_s);\n"
         "    diff_l += dl_d; sacc += dl_s;\n"
         "  }\n");
  }
  GLSF("  vec3 wtint = is_paint ? vec3(0.95) : (is_green ? vec3(1.0, 0.97, 0.56) : vec3(0.92, 0.76, 0.74));\n"
       "  float emask = alpha * smoothstep(0.14, 0.54, alpha);\n"
       "  vec3 bloom_emit = acid_em * (emask * 0.75);\n"
       "  vec4 out_col = vec4(albedo * diff_l * alpha + sacc * wtint * smask + acid_em * emask, alpha);\n");
  write_efx_vol_fog_apply(buf, bits, ext_bits, false);
  if (bits & GLS_BLOOM_GENERATE) {
    GLSF("  o_bloom = vec4(max(bloom_emit, vec3(0.0)), out_col.a);\n");
  }
  GLSF("  o_color = out_col;\n"
       "}\n");
}

static void write_fragment_shader(sizebuf_t *buf, glStateBits_t bits, uint64_t ext_bits) {
  if (ext_bits & GLSEXT_ENHANCED_FX) {
    write_enhanced_fx_fs(buf, bits, ext_bits);
    return;
  }
  if (ext_bits & GLSEXT_FX_DISTORTION) {
    write_fx_distortion_fs(buf, bits, ext_bits);
    return;
  }
  if (ext_bits & GLSEXT_BLOOD_DECALS) {
    write_blood_decals_fs(buf, bits, ext_bits);
    return;
  }
  glStateBits_t non_3d_tex_mask =
      GLS_SKY_MASK | GLS_CRT | GLS_DOF_MASK | GLS_BLOOM_PREFILTER |
      GLS_BLOOM_DOWNSAMPLE | GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW |
      GLS_BLUR_MASK | GLS_EXPOSURE_UPDATE | GLS_POSTFX;
#ifdef GLS_LUMA_DOWNSAMPLE
  non_3d_tex_mask |= GLS_LUMA_DOWNSAMPLE;
#endif
  const bool retro_3d_tex =
      ((ext_bits & GLSEXT_RETRO_3D) != 0) && ((bits & non_3d_tex_mask) == 0);
  const bool bindless_world = (ext_bits & GLSEXT_BINDLESS_WORLD) != 0;
  const bool player_outline =
      ((ext_bits & GLSEXT_PLAYER_OUTLINE) != 0) &&
      ((bits & GLS_MESH_ANY) != 0);

  if (ext_bits & GLSEXT_VOLUMETRIC_OPAQUE) {
    write_header(buf, bits, ext_bits);
    write_block(buf, bits);
    GLSL(uniform sampler2D u_liquid_depth;)
    if (qglTexImage3D)
      GLSL(uniform sampler3D u_volumetric_3d;)
    GLSL(in vec2 v_tc;)
    if (gl_config.ver_es)
      GLSL(layout(location = 0))
    GLSL(out vec4 o_color;)
    if (bits & GLS_BLOOM_GENERATE) {
      if (gl_config.ver_es)
        GLSL(layout(location = 1))
      GLSL(out vec4 o_bloom;)
    }
    GLSF("float vol_lin_depth(float zn, float zf, float raw_d) {\n"
         "  float ndc = raw_d * 2.0 - 1.0;\n"
         "  return (2.0 * zn * zf) / max(zf + zn - ndc * (zf - zn), 1e-5);\n"
         "}\n"
         "void main() {\n"
         "  if (u_r12_vol.x < 1.5 || u_r12_vol.y > 0.5) discard;\n"
         "  float raw_c = texture(u_liquid_depth, v_tc).r;\n"
         "  if (raw_c <= 0.305) discard;\n"
         "  bool is_sky = (raw_c >= 0.9998);\n"
         "  bool fog_replace = (u_r12_vol2.w < 0.0);\n"
         "  if (is_sky && fog_replace) discard;\n"
         "  float z_near = max(u_present_fx3.w, 0.5);\n"
         "  float z_far = max(u_dof_screen.w, z_near + 16.0);\n"
         "  float lin_c = is_sky ? u_r12_vol.w : vol_lin_depth(z_near, z_far, raw_c);\n"
         "  float sigma_z = max(lin_c * 0.14, 16.0);\n"
         "  vec2 px = max(u_crt_texel.xy, vec2(1.0 / 4096.0));\n"
         "  vec4 vol = vec4(0.0, 0.0, 0.0, 1.0);\n");
    if (qglTexImage3D) {
      GLSF("  float slice_c = clamp(log2(max(lin_c, u_r12_vol.z)) * u_r12_vol2.x + u_r12_vol2.y, 0.0, 1.0);\n"
           "  vec4 acc = texture(u_volumetric_3d, vec3(v_tc, slice_c));\n"
           "  float wsum = 1.0;\n"
           "  vec2 step_uv = px * 1.5;\n"
           "  vec2 offs[4] = vec2[4](vec2(step_uv.x, 0.0), vec2(-step_uv.x, 0.0),\n"
           "                         vec2(0.0, step_uv.y), vec2(0.0, -step_uv.y));\n"
           "  for (int ti = 0; ti < 4; ++ti) {\n"
           "    vec2 tuv = clamp(v_tc + offs[ti], vec2(0.001), vec2(0.999));\n"
           "    float raw_t = texture(u_liquid_depth, tuv).r;\n"
           "    if (raw_t <= 0.305) continue;\n"
           "    bool t_sky = (raw_t >= 0.9998);\n"
           "    if (t_sky != is_sky) continue;\n"
           "    float lin_t = t_sky ? u_r12_vol.w : vol_lin_depth(z_near, z_far, raw_t);\n"
           "    float st = clamp(log2(max(lin_t, u_r12_vol.z)) * u_r12_vol2.x + u_r12_vol2.y, 0.0, 1.0);\n"
           "    float wz = 0.5 * exp(-abs(lin_t - lin_c) / sigma_z);\n"
           "    acc += texture(u_volumetric_3d, vec3(tuv, st)) * wz;\n"
           "    wsum += wz;\n"
           "  }\n"
           "  vol = acc / max(wsum, 1e-4);\n"
           "  if (is_sky) {\n"
           "    vol.a = mix(1.0, vol.a, abs(u_r12_vol2.w));\n"
           "    vol.rgb *= 0.65;\n"
           "  } else if (fog_replace && u_r12_vol2.z > 1e-6 && lin_c > u_r12_vol.w) {\n"
           "    float extra_d = lin_c - u_r12_vol.w;\n"
           "    float extra_t = exp(-u_r12_vol2.z * extra_d);\n"
           "    vol.rgb += clamp(vol.a, 0.0, 1.0) * (1.0 - extra_t) * u_fog_color.rgb;\n"
           "    vol.a = clamp(vol.a, 0.0, 1.0) * extra_t;\n"
           "  }\n");
    }
    GLSF("  float inv_t = 1.0 - clamp(vol.a, 0.0, 1.0);\n"
         "  o_color = vec4(max(vol.rgb, vec3(0.0)), inv_t);\n");
    if (bits & GLS_BLOOM_GENERATE) {
      GLSF("  o_bloom = vec4(0.0, 0.0, 0.0, inv_t);\n");
    }
    GLSF("}\n");
    return;
  }

  if (ext_bits & GLSEXT_LAVA_HEAT_HAZE) {
    write_header(buf, bits, ext_bits);
    write_block(buf, bits);
    GLSL(uniform sampler2D u_refract;)
    GLSL(uniform sampler2D u_liquid_depth;)
    GLSL(uniform sampler2DArray u_liquid_atlas;)
    GLSL(uniform sampler2D u_liquid_haze;)
    GLSL(in vec2 v_tc;)
    if (gl_config.ver_es)
      GLSL(layout(location = 0))
    GLSL(out vec4 o_color;)
    GLSF("vec3 haze_reconstruct_world(vec2 tc, float raw_d) {\n"
         "  vec4 clip = vec4(tc * 2.0 - 1.0, raw_d * 2.0 - 1.0, 1.0);\n"
         "  vec4 w4 = m_inv_view_proj * clip;\n"
         "  return w4.xyz / max(abs(w4.w), 1e-6) * sign(w4.w >= 0.0 ? 1.0 : -1.0);\n"
         "}\n"
         "void main() {\n"
         "  float str = u_liquid_haze_params.w;\n"
         "  if (str <= 0.001 || u_liquid_haze_grid.z <= 0.0 || u_liquid_haze_grid.w <= 0.0) discard;\n"
         "  vec2 uv = clamp(v_tc, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
         "  float raw_d = texture(u_liquid_depth, uv).r;\n"
         "  vec3 cam_pos = u_vieworg.xyz;\n"
         "  vec3 wp = haze_reconstruct_world(v_tc, min(raw_d, 0.999));\n"
         "  vec3 to_p = wp - cam_pos;\n"
         "  float len_p = length(to_p);\n"
         "  if (len_p < 1e-4) discard;\n"
         "  vec3 ray_dir = to_p / len_p;\n"
         "  float t_scene = (raw_d >= 0.99995) ? 2048.0 : len_p;\n"
         "  vec3 bmin = vec3(u_liquid_haze_grid.xy, u_liquid_haze_params.x);\n"
         "  vec3 bmax = vec3(u_liquid_haze_grid.xy + 1.0 / u_liquid_haze_grid.zw,\n"
         "                   u_liquid_haze_params.x + u_liquid_haze_params.y + u_liquid_haze_params.z);\n"
         "  vec3 inv_d = 1.0 / mix(ray_dir, vec3(1e-6), lessThan(abs(ray_dir), vec3(1e-6)));\n"
         "  vec3 t_a = (bmin - cam_pos) * inv_d;\n"
         "  vec3 t_b = (bmax - cam_pos) * inv_d;\n"
         "  vec3 t_lo = min(t_a, t_b);\n"
         "  vec3 t_hi = max(t_a, t_b);\n"
         "  float t_enter = max(max(t_lo.x, t_lo.y), t_lo.z);\n"
         "  float t_exit  = min(min(t_hi.x, t_hi.y), t_hi.z);\n"
         "  float t0 = max(t_enter, 12.0);\n"
         "  float t1 = min(t_exit, t_scene);\n"
         "  if (t1 <= t0 + 0.5) discard;\n"
         "  float t_end = min(t1, t0 + 768.0);\n"
         "  int steps = (u_liquid_optics.w >= 2.5) ? 14 : 10;\n"
         "  float dt = (t_end - t0) / float(steps);\n"
         "  float jit = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));\n"
         "  vec2 accum_disp = vec2(0.0);\n"
         "  float accum_dens = 0.0;\n"
         "  float accum_glow = 0.0;\n"
         "  float t_first_hit = t_end;\n"
         "  float max_h = max(u_liquid_haze_params.z, 1.0);\n"
         "  float rise1 = u_time * 1.15;\n"
         "  float rise2 = u_time * 1.85;\n"
         "  for (int i = 0; i < 14; ++i) {\n"
         "    if (i >= steps) break;\n"
         "    float t = t0 + (float(i) + jit) * dt;\n"
         "    vec3 p = cam_pos + ray_dir * t;\n"
         "    vec2 guv = (p.xy - u_liquid_haze_grid.xy) * u_liquid_haze_grid.zw;\n"
         "    if (guv.x <= 0.0 || guv.x >= 1.0 || guv.y <= 0.0 || guv.y >= 1.0) continue;\n"
         "    vec4 hc = texture(u_liquid_haze, guv);\n"
         "    float plume_h = hc.g * max_h;\n"
         "    float base_z = u_liquid_haze_params.x + hc.r * u_liquid_haze_params.y;\n"
         "    float h = p.z - base_z;\n"
         "    if (plume_h > 2.0 && h >= 0.5 && h <= plume_h) {\n"
         "      float v_bot  = smoothstep(0.5, 9.0, h);\n"
         "      float v_alt  = pow(clamp(1.0 - h / max_h, 0.0, 1.0), 1.35);\n"
         "      float v_ceil = smoothstep(0.0, 12.0, plume_h - h);\n"
         "      float dist_a = 1.0 - smoothstep(560.0, 1180.0, t);\n"
         "      float local_d = hc.b * v_bot * v_alt * v_ceil * dist_a;\n"
         "      if (local_d > 0.002) {\n"
         "        t_first_hit = min(t_first_hit, t);\n"
         "        vec2 t_uv1 = vec2((p.x + p.y) * 0.0085 + sin(p.z * 0.032 - rise1) * 0.14,\n"
         "                          p.z * 0.0115 - rise1 * 0.34);\n"
         "        vec2 t_uv2 = vec2((p.x - p.y) * 0.0145 - cos(p.z * 0.048 - rise2) * 0.12,\n"
         "                          p.z * 0.0210 - rise2 * 0.48);\n"
         "        vec2 n1 = texture(u_liquid_atlas, vec3(t_uv1, 0.0)).rg * 2.0 - 1.0;\n"
         "        vec2 n2 = texture(u_liquid_atlas, vec3(t_uv2, 2.0)).ba * 2.0 - 1.0;\n"
         "        vec2 wave = n1 * 0.65 + n2 * 0.45;\n"
         "        float step_w = local_d * (dt / 108.0);\n"
         "        accum_disp += wave * (step_w * clamp(150.0 / max(t, 45.0), 0.38, 1.65));\n"
         "        accum_dens += step_w;\n"
         "        float low_heat = clamp(1.0 - h / 78.0, 0.0, 1.0);\n"
         "        accum_glow += step_w * low_heat * low_heat;\n"
         "      }\n"
         "    }\n"
         "  }\n"
         "  if (accum_dens <= 0.003) discard;\n"
         "  float behind_len = clamp((t_scene - t_first_hit) / 26.0, 0.0, 1.0);\n"
         "  vec2 disp_uv = accum_disp * (0.0145 * str * behind_len);\n"
         "  float dlen = length(disp_uv);\n"
         "  float max_disp = 0.0165 * str;\n"
         "  if (dlen > max_disp && dlen > 1e-6) disp_uv *= max_disp / dlen;\n"
         "  vec2 uv_s = clamp(uv + disp_uv, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
         "  float tap_d = texture(u_liquid_depth, uv_s).r;\n"
         "  if (tap_d < 0.99995) {\n"
         "    float t_tap = length(haze_reconstruct_world(uv_s, tap_d) - cam_pos);\n"
         "    if (t_tap < t_first_hit - 3.0) {\n"
         "      vec2 uv_h = clamp(uv + disp_uv * 0.38, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
         "      float tap_hd = texture(u_liquid_depth, uv_h).r;\n"
         "      float t_htap = (tap_hd >= 0.99995) ? 2048.0 : length(haze_reconstruct_world(uv_h, tap_hd) - cam_pos);\n"
         "      uv_s = (t_htap < t_first_hit - 3.0) ? uv : uv_h;\n"
         "    }\n"
         "  }\n"
         "  vec3 scene_col = textureLod(u_refract, uv_s, 0.0).rgb;\n"
         "  float haze_fog_t = 1.0;\n"
         "  if (u_fog_color.a > 1e-6) {\n"
         "    float fd = u_fog_color.a * t_first_hit;\n"
         "    haze_fog_t *= exp(-(fd * fd));\n"
         "  }\n"
         "  if (u_heightfog_density > 1e-6 && u_heightfog_falloff > 1e-6) {\n"
         "    vec3 p_hit = cam_pos + ray_dir * t_first_hit;\n"
         "    float h_eye = cam_pos.z - u_heightfog_start.w;\n"
         "    float h_pos = p_hit.z - u_heightfog_start.w;\n"
         "    float h_k = u_heightfog_falloff;\n"
         "    float h_m = clamp(-h_k * min(h_eye, h_pos), -80.0, 40.0);\n"
         "    float h_u = h_k * abs(p_hit.z - cam_pos.z);\n"
         "    float h_rat = (h_u > 1e-3) ? ((1.0 - exp(-h_u)) / h_u) : (1.0 - h_u * (0.5 - h_u * (1.0 / 6.0)));\n"
         "    float h_ext = 1.0 - exp(-max(t_first_hit * exp(h_m) * h_rat, 0.0));\n"
         "    haze_fog_t *= 1.0 - (1.0 - exp(-(u_heightfog_density * t_first_hit))) * h_ext;\n"
         "  }\n"
         "  bool is_lin = (u_hdr_out_params.x > 0.5);\n"
         "  float glow_amt = clamp(1.0 - exp(-accum_glow * 0.48 * str), 0.0, 0.20) * haze_fog_t;\n"
         "  vec3 heat_tint = is_lin ? vec3(0.48, 0.068, 0.006) : vec3(0.65, 0.20, 0.038);\n"
         "  vec3 out_rgb = scene_col + heat_tint * glow_amt;\n"
         "  float haze_a = clamp(smoothstep(0.003, 0.035, accum_dens), 0.0, 1.0) * mix(0.35, 1.0, haze_fog_t);\n"
         "  o_color = vec4(out_rgb, haze_a);\n"
         "}\n");
    return;
  }

  if (ext_bits & GLSEXT_DEFERRED_CAUSTICS) {
    write_header(buf, bits, ext_bits);
    write_block(buf, bits);
    GLSL(uniform sampler2D u_liquid_depth;)
    GLSL(uniform sampler2DArray u_liquid_atlas;)
    GLSL(in vec2 v_tc;)
    if (gl_config.ver_es)
      GLSL(layout(location = 0))
    GLSL(out vec4 o_color;)
    GLSF("vec3 sample_domain_caustics(vec3 wp, vec3 N, vec3 L, float t, float kind) {\n"
         "  vec3 ref_a = (abs(L.z) < 0.95) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);\n"
         "  vec3 cx = normalize(cross(ref_a, L));\n"
         "  vec3 cy = cross(L, cx);\n"
         "  vec2 uv = vec2(dot(wp, cx), dot(wp, cy)) * 0.0085;\n"
         "  vec2 dw1 = texture(u_liquid_atlas, vec3(uv * 0.65 + vec2(t * 0.032, -t * 0.024), 2.0)).ba * 2.0 - 1.0;\n"
         "  vec2 dw2 = texture(u_liquid_atlas, vec3(uv * 1.15 + vec2(-t * 0.028, t * 0.036), 2.0)).ba * 2.0 - 1.0;\n"
         "  vec2 u1 = uv + dw1 * 0.075 + vec2(t * 0.045, t * 0.026);\n"
         "  vec2 u2 = mat2(0.83147, 0.55557, -0.55557, 0.83147) * (uv * 1.38) + dw2 * 0.065 + vec2(-t * 0.038, t * 0.042);\n"
         "  float cr = texture(u_liquid_atlas, vec3(u1 + vec2(0.006, 0.0), 2.0)).r +\n"
         "             texture(u_liquid_atlas, vec3(u2 - vec2(0.005, 0.0), 2.0)).r;\n"
         "  float cg = texture(u_liquid_atlas, vec3(u1, 2.0)).r +\n"
         "             texture(u_liquid_atlas, vec3(u2, 2.0)).r;\n"
         "  float cb = texture(u_liquid_atlas, vec3(u1 - vec2(0.006, 0.0), 2.0)).r +\n"
         "             texture(u_liquid_atlas, vec3(u2 + vec2(0.005, 0.0), 2.0)).r;\n"
         "  vec3 c = pow(clamp(vec3(cr, cg, cb) * 0.62, 0.0, 1.5), vec3(1.45));\n"
         "  vec3 tint = (kind > 2.5) ? vec3(0.65, 0.14, 0.12)\n"
         "            : ((kind > 0.5) ? vec3(0.42, 1.0, 0.25) : vec3(0.76, 0.94, 1.0));\n"
         "  return c * tint;\n"
         "}\n"
         "void main() {\n"
         "  vec2 uv = clamp(v_tc, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
         "  float raw_d = texture(u_liquid_depth, uv).r;\n"
         "  if (raw_d >= 0.99995) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
         "  vec4 clip = vec4(v_tc * 2.0 - 1.0, raw_d * 2.0 - 1.0, 1.0);\n"
         "  vec4 w4 = m_inv_view_proj * clip;\n"
         "  if (abs(w4.w) < 1e-6) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
         "  vec3 wp = w4.xyz / w4.w;\n"
         "  vec3 dpx = dFdx(wp);\n"
         "  vec3 dpy = dFdy(wp);\n"
         "  vec3 cr = cross(dpx, dpy);\n"
         "  float cl2 = dot(cr, cr);\n"
         "  vec3 N = (cl2 > 1e-10) ? (cr * inversesqrt(cl2)) : vec3(0.0, 0.0, 1.0);\n"
         "  if (dot(N, u_vieworg.xyz - wp) < 0.0) N = -N;\n"
         "  int cnt = int(u_liquid_vol_info.x + 0.5);\n"
         "  float best_depth = -1.0;\n"
         "  float best_kind = 0.0;\n"
         "  for (int i = 0; i < 8; ++i) {\n"
         "    if (i >= cnt) break;\n"
         "    vec3 vmin = u_liquid_vol_min[i].xyz;\n"
         "    vec3 vmax = u_liquid_vol_max[i].xyz;\n"
         "    if (wp.x >= vmin.x - 1.0 && wp.x <= vmax.x + 1.0 &&\n"
         "        wp.y >= vmin.y - 1.0 && wp.y <= vmax.y + 1.0 &&\n"
         "        wp.z >= vmin.z && wp.z < vmax.z - 0.5) {\n"
         "      float db = vmax.z - wp.z;\n"
         "      if (best_depth < 0.0 || db < best_depth) {\n"
         "        best_depth = db;\n"
         "        best_kind = u_liquid_vol_max[i].w;\n"
         "      }\n"
         "    }\n"
         "  }\n"
         "  if (best_depth < 0.0) { o_color = vec4(0.0, 0.0, 0.0, 1.0); return; }\n"
         "  vec3 L = (u_r11_sun_color.a > 0.001) ? normalize(-u_r11_sun_dir.xyz) : normalize(vec3(0.22, 0.18, 0.96));\n"
         "  float ndl = pow(max(dot(N, L), 0.0), 0.85);\n"
         "  float surf_fade = smoothstep(0.0, 6.0, best_depth);\n"
         "  float deep_atten = exp(-best_depth * 0.0075);\n"
         "  float cam_d = length(u_vieworg.xyz - wp);\n"
         "  float dist_fade = 1.0 - smoothstep(420.0, 1180.0, cam_d);\n"
         "  float w = ndl * surf_fade * deep_atten * dist_fade * u_liquid_vol_info.y;\n"
         "  vec3 caus = (w > 0.002) ? sample_domain_caustics(wp, N, L, u_time, best_kind) * (w * 0.82) : vec3(0.0);\n"
         "  o_color = vec4(caus, 1.0);\n"
         "}\n");
    return;
  }

  write_header(buf, bits, ext_bits);
  if (bindless_world) {
    GLSF("#extension GL_ARB_bindless_texture : require\n");
  }

  const bool has_uniform_block =
      ((bits & GLS_UNIFORM_MASK) != 0) || retro_3d_tex ||
      ((ext_bits & (GLSEXT_DEPTH_FADE | GLSEXT_VOLUMETRIC_FOG)) != 0) ||
      ((bits & GLS_MESH_ANY) != 0);
  if (has_uniform_block)
    write_block(buf, bits);

  if (bits & GLS_DYNAMIC_LIGHTS) {
    write_dynamic_light_block(buf, bits);
    write_shadow_page_block(buf, bits);
  }

  if (bindless_world) {
    GLSL(struct WorldMdiMat {
      uvec2 tex_handle;
      uvec2 lm_handle;
      uvec2 glow_handle;
      uint flags;
      uint pad;
    };
    layout(std430, binding = 6) readonly buffer WorldBindlessMats {
      WorldMdiMat b_world_mats[];
    };
    flat in uint v_mat_index;)
  } else if (bits & GLS_CLASSIC_SKY) {
    GLSL(uniform sampler2D u_texture1; uniform sampler2D u_texture2;)
  } else if (bits & GLS_DEFAULT_SKY) {
    GLSL(uniform samplerCube u_texture;)
  } else if (!player_outline) {
    GLSL(uniform sampler2D u_texture;)
    if (bits & (GLS_BLOOM_OUTPUT | GLS_BLOOM_PREFILTER))
      GLSL(uniform sampler2D u_bloom;)
    if (bits & GLS_REFRACT_ENABLE) {
      GLSL(uniform sampler2D u_refract;)
      GLSL(uniform sampler2D u_liquid_depth;)
    } else if ((bits & GLS_CAUSTICS_ENABLE) && !(bits & GLS_WARP_ENABLE) && qglTexImage3D) {
      GLSL(uniform sampler2DArray u_caustic_atlas;)
    }
    if (bits & GLS_REFLECT_ENABLE)
      GLSL(uniform sampler2D u_reflect;)
    else if ((ext_bits & GLSEXT_DEPTH_FADE) || (bits & GLS_POSTFX))
      GLSL(uniform sampler2D u_scene_depth;)
  }

  if (bits & (GLS_DOF_DOWNSAMPLE | GLS_DOF))
    GLSL(uniform sampler2D u_dof_coc;)
  if (bits & GLS_DOF)
    GLSL(uniform sampler2D u_dof_blur;)

  if (bits & (GLS_POSTFX | GLS_EXPOSURE_UPDATE | GLS_BLOOM_SHOW))
    GLSL(uniform sampler2D u_exposure;)

  if (bits & GLS_POSTFX) {
    GLSL(uniform sampler2D u_lut;)
    GLSL(uniform sampler2D u_temporal_hist;)
    if (qglTexImage3D)
      GLSL(uniform sampler3D u_volumetric_3d;)
    GLSL(uniform sampler2D u_volumetric_2d;)
  } else if ((ext_bits & GLSEXT_VOLUMETRIC_FOG) && qglTexImage3D) {
    GLSL(uniform sampler3D u_volumetric_3d;)
  }
  if (bits & GLS_CRT)
    GLSL(uniform sampler2D u_crt_history;)

  if (bits & GLS_SKY_MASK) {
    GLSL(in vec3 v_dir;)
  } else {
    GLSL(in vec2 v_tc;)
    if (retro_3d_tex) {
      if (gl_config.ver_es)
        GLSL(in vec3 v_tc_affine;)
      else
        GLSL(noperspective in vec2 v_tc_affine;)
    }
  }

  if (bits & GLS_LIGHTMAP_ENABLE) {
    if (!bindless_world)
      GLSL(uniform sampler2D u_lightmap;)
    GLSL(in vec2 v_lmtc;)
  }

  if (!bindless_world && (bits & GLS_GLOWMAP_ENABLE))
    GLSL(uniform sampler2D u_glowmap;)

  if (!(bits & GLS_TEXTURE_REPLACE))
    GLSL(in vec4 v_color;)

  if (gl_config.ver_es)
    GLSL(layout(location = 0))
  GLSL(out vec4 o_color;)

  if (bits & GLS_BLOOM_GENERATE) {
    if (gl_config.ver_es)
      GLSL(layout(location = 1))
    GLSL(out vec4 o_bloom;)
  }

  const bool warp_world_fs =
      ((bits & GLS_WARP_ENABLE) != 0) &&
      ((bits & (GLS_POSTFX | GLS_MESH_ANY | GLS_DOF_MASK | GLS_CRT | GLS_SKY_MASK)) == 0);
  const bool gpu_item_colorize =
      ((ext_bits & GLSEXT_GPU_ITEM_COLORIZE) != 0) &&
      ((bits & GLS_MESH_ANY) != 0);
  const bool player_rim =
      ((ext_bits & GLSEXT_PLAYER_RIMLIGHT) != 0) &&
      ((bits & GLS_MESH_ANY) != 0);
  if ((bits & (GLS_FOG_WORLDPOS | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
      warp_world_fs || gpu_item_colorize || player_rim)
    GLSL(in vec3 v_world_pos;)

  if ((bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
      warp_world_fs || gpu_item_colorize || player_rim)
    GLSL(in vec3 v_norm;)

  const bool pbr_mat =
      ((ext_bits & GLSEXT_PBR_MATERIAL) != 0) &&
      ((bits & GLS_DYNAMIC_LIGHTS) != 0) &&
      ((bits & (GLS_LIGHTMAP_ENABLE | GLS_MESH_ANY)) != 0) &&
      ((bits & GLS_WARP_ENABLE) == 0) &&
      !bindless_world;
  const bool need_ibl_probes = pbr_mat || warp_world_fs;

  if (warp_world_fs) {
    if (qglTexImage3D)
      GLSL(uniform sampler2DArray u_liquid_atlas;)
    GLSL(uniform sampler2D u_liquid_ripple;)
  }

  if (need_ibl_probes) {
    GLSF("struct PbrProbe {\n"
         "  vec4 mins_weight;\n"
         "  vec4 maxs_pad;\n"
         "  vec4 center_radius;\n"
         "  vec4 faces[6];\n"
         "};\n"
         "layout(std140) uniform PbrProbes {\n"
         "  vec4 u_pbr_probe_hdr;\n"
         "  PbrProbe u_pbr_probes[32];\n"
         "};\n"
         "uniform sampler2D u_ibl_env;\n");
  }
  if (pbr_mat) {
    GLSF("uniform sampler2D u_normalmap;\n"
         "uniform sampler2D u_ormmap;\n"
         "uniform sampler2D u_brdf_lut;\n");
    if (bits & GLS_LIGHTMAP_ENABLE) {
      GLSF("uniform sampler2D u_deluxemap;\n");
    }
  }

  if (bits & GLS_DYNAMIC_LIGHTS)
    write_dynamic_lights(buf, bits, pbr_mat);

  if (need_ibl_probes && !pbr_mat) {
    GLSF("vec3 pbr_srgb_to_lin(vec3 c) {\n"
         "  vec3 s = max(c, vec3(0.0));\n"
         "  bvec3 lo = lessThanEqual(s, vec3(0.04045));\n"
         "  return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);\n"
         "}\n"
         "vec3 pbr_lin_to_srgb(vec3 c) {\n"
         "  vec3 s = max(c, vec3(0.0));\n"
         "  bvec3 lo = lessThanEqual(s, vec3(0.0031308));\n"
         "  return mix(1.055 * pow(s, vec3(1.0 / 2.4)) - vec3(0.055), s * 12.92, lo);\n"
         "}\n"
         "vec3 pbr_sample_sky_ibl(vec3 dir, float rough) {\n"
         "  vec3 d = normalize(dir);\n"
         "  float u = atan(d.y, d.x) * (0.5 / 3.14159265) + 0.5;\n"
         "  float v = acos(clamp(d.z, -1.0, 1.0)) / 3.14159265;\n"
         "  return textureLod(u_ibl_env, vec2(u, v), clamp(rough, 0.0, 1.0) * 4.0).rgb;\n"
         "}\n"
         "vec3 pbr_box_parallax_dir(vec3 pos, vec3 R, vec3 bmin, vec3 bmax, vec3 center) {\n"
         "  vec3 inv_r = vec3(\n"
         "    abs(R.x) > 1e-5 ? 1.0 / R.x : 1e5,\n"
         "    abs(R.y) > 1e-5 ? 1.0 / R.y : 1e5,\n"
         "    abs(R.z) > 1e-5 ? 1.0 / R.z : 1e5);\n"
         "  vec3 t1 = (bmax - pos) * inv_r;\n"
         "  vec3 t2 = (bmin - pos) * inv_r;\n"
         "  vec3 tmax = max(t1, t2);\n"
         "  float t = min(tmax.x, min(tmax.y, tmax.z));\n"
         "  if (t <= 0.0) return R;\n"
         "  vec3 hit = pos + R * t;\n"
         "  vec3 corr = hit - center;\n"
         "  float l2 = dot(corr, corr);\n"
         "  return (l2 > 1e-6) ? corr * inversesqrt(l2) : R;\n"
         "}\n"
         "vec3 pbr_eval_probes(vec3 pos, vec3 R, out float probe_weight) {\n"
         "  probe_weight = 0.0;\n"
         "  int cnt = int(u_pbr_probe_hdr.x + 0.5);\n"
         "  if (cnt <= 0) return vec3(0.0);\n"
         "  vec3 sum = vec3(0.0);\n"
         "  float wsum = 0.0;\n"
         "  for (int i = 0; i < 32; ++i) {\n"
         "    if (i >= cnt) break;\n"
         "    vec3 c = u_pbr_probes[i].center_radius.xyz;\n"
         "    float rad = max(u_pbr_probes[i].center_radius.w, 16.0);\n"
         "    float d = length(pos - c);\n"
         "    if (d >= rad * 1.6) continue;\n"
         "    float w = clamp(1.0 - d / (rad * 1.6), 0.0, 1.0);\n"
         "    w = w * w;\n"
         "    vec3 rp = pbr_box_parallax_dir(pos, R, u_pbr_probes[i].mins_weight.xyz,\n"
         "                                   u_pbr_probes[i].maxs_pad.xyz, c);\n"
         "    vec3 sq = rp * rp;\n"
         "    vec3 col = sq.x * (rp.x >= 0.0 ? u_pbr_probes[i].faces[0].rgb : u_pbr_probes[i].faces[1].rgb)\n"
         "             + sq.y * (rp.y >= 0.0 ? u_pbr_probes[i].faces[2].rgb : u_pbr_probes[i].faces[3].rgb)\n"
         "             + sq.z * (rp.z >= 0.0 ? u_pbr_probes[i].faces[4].rgb : u_pbr_probes[i].faces[5].rgb);\n"
         "    sum += col * w;\n"
         "    wsum += w;\n"
         "  }\n"
         "  probe_weight = clamp(wsum, 0.0, 1.0);\n"
         "  return (wsum > 1e-4) ? (sum / wsum) : vec3(0.0);\n"
         "}\n");
  }

  if (pbr_mat) {
    /* Shared clean-room REND-10 PBR + POM + Toksvig AA + Multi-Scatter GGX + IBL/Probes kernel */
    GLSF("vec3 pbr_srgb_to_lin(vec3 c) {\n"
         "  vec3 s = max(c, vec3(0.0));\n"
         "  bvec3 lo = lessThanEqual(s, vec3(0.04045));\n"
         "  return mix(pow((s + vec3(0.055)) / 1.055, vec3(2.4)), s / 12.92, lo);\n"
         "}\n"
         "vec3 pbr_lin_to_srgb(vec3 c) {\n"
         "  vec3 s = max(c, vec3(0.0));\n"
         "  bvec3 lo = lessThanEqual(s, vec3(0.0031308));\n"
         "  return mix(1.055 * pow(s, vec3(1.0 / 2.4)) - vec3(0.055), s * 12.92, lo);\n"
         "}\n"
         "mat3 pbr_cotangent_frame(vec3 N, vec3 p, vec2 uv) {\n"
         "  vec3 dp1 = dFdx(p);\n"
         "  vec3 dp2 = dFdy(p);\n"
         "  vec2 duv1 = dFdx(uv);\n"
         "  vec2 duv2 = dFdy(uv);\n"
         "  vec3 dp2perp = cross(dp2, N);\n"
         "  vec3 dp1perp = cross(N, dp1);\n"
         "  vec3 T = dp2perp * duv1.x + dp1perp * duv2.x;\n"
         "  vec3 B = dp2perp * duv1.y + dp1perp * duv2.y;\n"
         "  float invmax = max(dot(T, T), dot(B, B));\n"
         "  if (invmax < 1e-12) {\n"
         "    vec3 ref = (abs(N.z) > 0.99) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 0.0, 1.0);\n"
         "    vec3 t0 = normalize(cross(ref, N));\n"
         "    return mat3(t0, cross(N, t0), N);\n"
         "  }\n"
         "  float s = inversesqrt(invmax);\n"
         "  return mat3(T * s, B * s, N);\n"
         "}\n"
         "vec2 pbr_parallax_uv(vec2 uv, vec3 V_ts, float scale, int mode, out float self_shadow) {\n"
         "  self_shadow = 1.0;\n"
         "  if (mode <= 0 || scale <= 1e-4) return uv;\n"
         "  int steps = (mode >= 2) ? 12 : 6;\n"
         "  float layer_depth = 1.0 / float(steps);\n"
         "  vec2 delta_uv = (V_ts.xy / max(abs(V_ts.z) + 0.42, 0.42)) * (scale / float(steps));\n"
         "  vec2 cur_uv = uv;\n"
         "  float cur_layer = 0.0;\n"
         "  float cur_h = 1.0 - texture(u_normalmap, cur_uv).a;\n"
         "  float prev_h = cur_h;\n"
         "  vec2 prev_uv = cur_uv;\n"
         "  for (int i = 0; i < 12; ++i) {\n"
         "    if (i >= steps || cur_layer >= cur_h) break;\n"
         "    prev_uv = cur_uv;\n"
         "    prev_h = cur_h;\n"
         "    cur_uv -= delta_uv;\n"
         "    cur_h = 1.0 - texture(u_normalmap, cur_uv).a;\n"
         "    cur_layer += layer_depth;\n"
         "  }\n"
         "  float after_d = cur_h - cur_layer;\n"
         "  float before_d = prev_h - (cur_layer - layer_depth);\n"
         "  float denom = after_d - before_d;\n"
         "  float w = (abs(denom) > 1e-5) ? clamp(after_d / denom, 0.0, 1.0) : 0.0;\n"
         "  vec2 final_uv = mix(cur_uv, prev_uv, w);\n"
         "  if (mode >= 2) {\n"
         "    float h0 = texture(u_normalmap, final_uv).a;\n"
         "    float h1 = texture(u_normalmap, final_uv + delta_uv * 2.0).a;\n"
         "    float occ = clamp((h1 - h0) * 2.2, 0.0, 0.55);\n"
         "    self_shadow = 1.0 - occ;\n"
         "  }\n"
         "  return final_uv;\n"
         "}\n"
         "float pbr_d_ggx(float ndh, float a) {\n"
         "  float a2 = max(a * a, 1e-4);\n"
         "  float d = (ndh * ndh) * (a2 - 1.0) + 1.0;\n"
         "  return a2 / max(3.14159265 * d * d, 1e-6);\n"
         "}\n"
         "float pbr_v_smith(float ndv, float ndl, float a) {\n"
         "  float a2 = max(a * a, 1e-4);\n"
         "  float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);\n"
         "  float gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);\n"
         "  return 0.5 / max(gv + gl, 1e-5);\n"
         "}\n"
         "vec3 pbr_f_schlick(float vdh, vec3 f0) {\n"
         "  float f = pow(clamp(1.0 - vdh, 0.0, 1.0), 5.0);\n"
         "  return f0 + (vec3(1.0) - f0) * f;\n"
         "}\n"
         "vec3 pbr_multi_bounce_ao(float ao, vec3 albedo) {\n"
         "  vec3 a =  2.0404 * albedo - vec3(0.3324);\n"
         "  vec3 b = -4.7951 * albedo + vec3(0.6417);\n"
         "  vec3 c =  2.7552 * albedo + vec3(0.6903);\n"
         "  return max(vec3(ao), ((ao * a + b) * ao + c) * ao);\n"
         "}\n"
         "float pbr_specular_ao(float ndv, float ao, float rough) {\n"
         "  return clamp(pow(max(ndv + ao, 1e-4), exp2(-16.0 * rough - 1.0)) - 1.0 + ao, 0.0, 1.0);\n"
         "}\n"
         "vec3 pbr_eval_direct_spec(vec3 N, vec3 V, vec3 L, vec3 f0, float rough, vec3 k_ms) {\n"
         "  float ndl = max(dot(N, L), 0.0);\n"
         "  float ndv = max(dot(N, V), 1e-4);\n"
         "  if (ndl <= 0.0) return vec3(0.0);\n"
         "  vec3 H = normalize(V + L);\n"
         "  float ndh = max(dot(N, H), 0.0);\n"
         "  float vdh = max(dot(V, H), 0.0);\n"
         "  float a = max(rough * rough, 0.0025);\n"
         "  float D = pbr_d_ggx(ndh, a);\n"
         "  float Vis = pbr_v_smith(ndv, ndl, a);\n"
         "  vec3 F = pbr_f_schlick(vdh, f0);\n"
         "  return (D * Vis) * F * k_ms * ndl;\n"
         "}\n"
         "vec3 pbr_rain_ripple_normal(vec3 world_pos, vec3 N, vec3 ng, float wet_mask, float t) {\n"
         "  float up_mask = smoothstep(0.55, 0.90, ng.z) * wet_mask;\n"
         "  if (up_mask <= 0.01) return N;\n"
         "  vec2 p = world_pos.xy * 0.055;\n"
         "  vec2 cell = floor(p);\n"
         "  vec2 f = fract(p) - vec2(0.5);\n"
         "  float h1 = fract(sin(dot(cell, vec2(127.1, 311.7))) * 43758.5453);\n"
         "  float phase = fract(t * 0.85 + h1);\n"
         "  float d = length(f);\n"
         "  float ring = sin((d - phase * 0.65) * 28.0) * exp(-abs(d - phase * 0.65) * 9.0) * (1.0 - phase);\n"
         "  vec2 grad = (d > 1e-3 ? f / d : vec2(0.0)) * (ring * 0.14 * up_mask);\n"
         "  return normalize(N + vec3(grad.x, grad.y, 0.0));\n"
         "}\n"
         "vec3 pbr_eval_sss(vec3 N, vec3 V, vec3 L, vec3 albedo, float metal, float sss_str, vec3 sss_col) {\n"
         "  float s = clamp(sss_str, 0.0, 1.0) * (1.0 - metal);\n"
         "  if (s <= 0.001) return vec3(0.0);\n"
         "  float ndl = dot(N, L);\n"
         "  float wrap = 0.45 * s;\n"
         "  float ndl_w = max((ndl + wrap) / (1.0 + wrap), 0.0);\n"
         "  float wrap_extra = max(ndl_w / (1.0 + wrap) - max(ndl, 0.0), 0.0);\n"
         "  vec3 hb = normalize(-L + N * 0.35);\n"
         "  float back = pow(clamp(dot(V, hb), 0.0, 1.0), 3.0) * clamp(0.35 - ndl * 0.5, 0.0, 1.0);\n"
         "  return albedo * sss_col * (s * (wrap_extra + back * 0.45));\n"
         "}\n"
         "float pbr_eval_clearcoat_spec(vec3 N, vec3 V, vec3 L, float cc_str, float cc_rough, out float fc_out) {\n"
         "  fc_out = 0.0;\n"
         "  float ndl = max(dot(N, L), 0.0);\n"
         "  float ndv = max(dot(N, V), 1e-4);\n"
         "  if (cc_str <= 0.001 || ndl <= 0.0) return 0.0;\n"
         "  vec3 H = normalize(V + L);\n"
         "  float ndh = max(dot(N, H), 0.0);\n"
         "  float vdh = max(dot(V, H), 0.0);\n"
         "  float a = max(cc_rough * cc_rough, 0.0025);\n"
         "  float D = pbr_d_ggx(ndh, a);\n"
         "  float Vis = pbr_v_smith(ndv, ndl, a);\n"
         "  float schlick = pow(clamp(1.0 - vdh, 0.0, 1.0), 5.0);\n"
         "  float F = 0.04 + 0.96 * schlick;\n"
         "  fc_out = cc_str * F;\n"
         "  return cc_str * (D * Vis) * F * ndl;\n"
         "}\n"
         "vec3 pbr_sample_sky_ibl(vec3 dir, float rough) {\n"
         "  vec3 d = normalize(dir);\n"
         "  float u = atan(d.y, d.x) * (0.5 / 3.14159265) + 0.5;\n"
         "  float v = acos(clamp(d.z, -1.0, 1.0)) / 3.14159265;\n"
         "  return textureLod(u_ibl_env, vec2(u, v), clamp(rough, 0.0, 1.0) * 4.0).rgb;\n"
         "}\n"
         "vec3 pbr_box_parallax_dir(vec3 pos, vec3 R, vec3 bmin, vec3 bmax, vec3 center) {\n"
         "  vec3 inv_r = vec3(\n"
         "    abs(R.x) > 1e-5 ? 1.0 / R.x : 1e5,\n"
         "    abs(R.y) > 1e-5 ? 1.0 / R.y : 1e5,\n"
         "    abs(R.z) > 1e-5 ? 1.0 / R.z : 1e5);\n"
         "  vec3 t1 = (bmax - pos) * inv_r;\n"
         "  vec3 t2 = (bmin - pos) * inv_r;\n"
         "  vec3 tmax = max(t1, t2);\n"
         "  float t = min(tmax.x, min(tmax.y, tmax.z));\n"
         "  if (t <= 0.0) return R;\n"
         "  vec3 hit = pos + R * t;\n"
         "  vec3 corr = hit - center;\n"
         "  float l2 = dot(corr, corr);\n"
         "  return (l2 > 1e-6) ? corr * inversesqrt(l2) : R;\n"
         "}\n"
         "vec3 pbr_eval_probes(vec3 pos, vec3 R, out float probe_weight) {\n"
         "  probe_weight = 0.0;\n"
         "  int cnt = int(u_pbr_probe_hdr.x + 0.5);\n"
         "  if (cnt <= 0 || u_r10_pbr2.z < 0.5) return vec3(0.0);\n"
         "  vec3 sum = vec3(0.0);\n"
         "  float wsum = 0.0;\n"
         "  for (int i = 0; i < 32; ++i) {\n"
         "    if (i >= cnt) break;\n"
         "    vec3 c = u_pbr_probes[i].center_radius.xyz;\n"
         "    float rad = max(u_pbr_probes[i].center_radius.w, 16.0);\n"
         "    float d = length(pos - c);\n"
         "    if (d >= rad * 1.6) continue;\n"
         "    float w = clamp(1.0 - d / (rad * 1.6), 0.0, 1.0);\n"
         "    w = w * w;\n"
         "    vec3 rp = pbr_box_parallax_dir(pos, R, u_pbr_probes[i].mins_weight.xyz,\n"
         "                                   u_pbr_probes[i].maxs_pad.xyz, c);\n"
         "    vec3 sq = rp * rp;\n"
         "    vec3 col = sq.x * (rp.x >= 0.0 ? u_pbr_probes[i].faces[0].rgb : u_pbr_probes[i].faces[1].rgb)\n"
         "             + sq.y * (rp.y >= 0.0 ? u_pbr_probes[i].faces[2].rgb : u_pbr_probes[i].faces[3].rgb)\n"
         "             + sq.z * (rp.z >= 0.0 ? u_pbr_probes[i].faces[4].rgb : u_pbr_probes[i].faces[5].rgb);\n"
         "    sum += col * w;\n"
         "    wsum += w;\n"
         "  }\n"
         "  probe_weight = clamp(wsum, 0.0, 1.0);\n"
         "  return (wsum > 1e-4) ? (sum / wsum) : vec3(0.0);\n"
         "}\n"
         "vec3 pbr_eval_dlights_spec(vec3 N, vec3 V, vec3 f0, float rough, vec3 k_ms) {\n"
         "  if (num_dlights <= 0) return vec3(0.0);\n"
         "  vec3 spec = vec3(0.0);\n"
         "  int ubo_count = min(num_dlights, MAX_DLIGHTS);\n"
         "  for (int i = 0; i < ubo_count; ++i) {\n"
         "    dlight_t light = dlights[i];\n"
         "    vec3 ld = light.position - v_world_pos;\n"
         "    float lr = light.radius;\n"
         "    float d2 = dot(ld, ld);\n"
         "    if (d2 >= lr * lr || light.color.r < 0.0) continue;\n"
         "    float dist = sqrt(d2);\n"
         "    float atten;\n"
         "    if (u_r11_lighting.x > 1.5) {\n"
         "      float nd = clamp(dist / max(lr, 1.0), 0.0, 1.0);\n"
         "      float win = max(1.0 - nd * nd, 0.0);\n"
         "      float soft = max(lr * 0.35, 48.0);\n"
         "      atten = (win * win) * (soft * soft) / (d2 + soft * soft) * 1.65;\n"
         "    } else {\n"
         "      atten = max(lr - dist, 0.0) / (lr + DLIGHT_CUTOFF);\n"
         "    }\n"
         "    if (atten <= 0.0) continue;\n"
         "    vec3 L = ld / max(dist, 1.0);\n"
         "    float spot = 1.0;\n"
         "    if (light.cone.w != 0.0) {\n"
         "      float mag = -dot(L, light.cone.xyz);\n"
         "      float ccos = clamp(light.cone.w, -1.0, 0.9999);\n"
         "      spot = clamp((mag - ccos) / max(1.0 - ccos, 0.0001), 0.0, 1.0);\n"
         "      if (spot <= 0.0) continue;\n"
         "    }\n"
         "    float vis = shadow_factor_for_light(light, v_world_pos, N);\n"
         "    vec3 cookie_c = eval_light_cookie(light, v_world_pos - light.position);\n"
         "    vec3 rad = (light.color.rgb * light.color.a) * cookie_c * (atten * spot * vis);\n"
         "    spec += rad * pbr_eval_direct_spec(N, V, L, f0, rough, k_ms);\n"
         "  }\n"
         "  return spec;\n"
         "}\n");
  }

  if (bits & GLS_BLUR_GAUSS)
    write_gaussian_blur(buf);
  else if (bits & GLS_BLUR_BOX)
    write_box_blur(buf);

  if ((bits & (GLS_DOF_COC | GLS_POSTFX | GLS_REFRACT_ENABLE)) ||
      (ext_bits & (GLSEXT_DEPTH_FADE | GLSEXT_VOLUMETRIC_FOG))) {
    GLSL(float linearize_depth(float z_near, float z_far, float raw_depth) {
      float z = raw_depth * 2.0 - 1.0;
      return (2.0 * z_near) / max(z_far + z_near - z * (z_far - z_near), 1e-5);
    })
  }

  if (warp_world_fs) {
    GLSF("float liq_sg_fresnel(float f0, float ndv) {\n"
         "  return f0 + (1.0 - f0) * exp2((-5.55473 * ndv - 6.98316) * ndv);\n"
         "}\n"
         "float liq_env_fresnel(float f0, float rough, float ndv) {\n"
         "  float fmax = max(1.0 - rough, f0);\n"
         "  return f0 + (fmax - f0) * exp2((-5.55473 * ndv - 6.98316) * ndv);\n"
         "}\n"
         "float liq_ggx_spec(vec3 N, vec3 V, vec3 L, float rough, float f0) {\n"
         "  float ndl = max(dot(N, L), 0.0);\n"
         "  if (ndl <= 0.0001) return 0.0;\n"
         "  float ndv = max(dot(N, V), 0.001);\n"
         "  vec3 H = normalize(V + L);\n"
         "  float ndh = max(dot(N, H), 0.0);\n"
         "  float vdh = max(dot(V, H), 0.0);\n"
         "  float a = max(rough * rough, 0.0016);\n"
         "  float a2 = a * a;\n"
         "  float denom = (ndh * ndh) * (a2 - 1.0) + 1.0;\n"
         "  float D = a2 / max(3.14159265 * denom * denom, 1e-6);\n"
         "  float D4 = min(D * 0.25, 32.0);\n"
         "  float k = a * 0.5;\n"
         "  float gv = ndv * (1.0 - k) + k;\n"
         "  float gl = ndl * (1.0 - k) + k;\n"
         "  float V_vis = 1.0 / max(gv * gl, 1e-4);\n"
         "  float F = liq_sg_fresnel(f0, vdh);\n"
         "  return D4 * V_vis * F * ndl;\n"
         "}\n");
    if (qglTexImage3D) {
      GLSF("void liq_eval_wave_octaves(vec2 uv0, float t, float speed, float qual,\n"
           "                           int kind, out vec2 n_xy, out float h_val) {\n"
           "  const mat2 R33 = mat2(0.83147, 0.55557, -0.55557, 0.83147);\n"
           "  float kfreq = (kind == 2) ? 0.78 : ((kind == 1) ? 0.74 : 1.0);\n"
           "  float kspd  = (kind == 2) ? 0.35 : ((kind == 1) ? 0.52 : 1.0);\n"
           "  vec2 u = uv0 * kfreq;\n"
           "  float ts = t * speed * kspd;\n"
           "  vec4 s0 = texture(u_liquid_atlas, vec3(u * 1.00 + vec2( ts * 0.042,  ts * 0.028), 0.0));\n"
           "  vec2 n0 = s0.xy * 2.0 - 1.0;\n"
           "  vec2 u1 = R33 * u;\n"
           "  vec4 s1 = texture(u_liquid_atlas, vec3(u1 * 1.72 + vec2(-ts * 0.056,  ts * 0.044), 0.0));\n"
           "  vec2 n1 = transpose(R33) * (s1.xy * 2.0 - 1.0);\n"
           "  vec2 acc_n = n0 * 0.48 + n1 * 0.34;\n"
           "  float acc_h = s0.a * 0.55 + s1.a * 0.45;\n"
           "  if (qual >= 1.5) {\n"
           "    vec2 u2 = R33 * u1;\n"
           "    mat2 R67 = R33 * R33;\n"
           "    vec4 s2 = texture(u_liquid_atlas, vec3(u2 * 3.05 + vec2( ts * 0.078, -ts * 0.062), 0.0));\n"
           "    vec2 n2 = transpose(R67) * (s2.xy * 2.0 - 1.0);\n"
           "    vec2 u3 = R33 * u2;\n"
           "    mat2 R101 = R67 * R33;\n"
           "    vec4 s3 = texture(u_liquid_atlas, vec3(u3 * 5.40 + vec2(-ts * 0.095, -ts * 0.084), 0.0));\n"
           "    vec2 n3 = transpose(R101) * (s3.xy * 2.0 - 1.0);\n"
           "    acc_n = n0 * 0.40 + n1 * 0.28 + n2 * 0.20 + n3 * 0.12;\n"
           "    acc_h = s0.a * 0.42 + s1.a * 0.30 + s2.a * 0.18 + s3.a * 0.10;\n"
           "  }\n"
           "  n_xy = acc_n;\n"
           "  h_val = acc_h * 2.0 - 1.0;\n"
           "}\n"
           "vec4 liq_sample_foam(vec2 uv, float t, bool four_cell) {\n"
           "  vec4 f0 = texture(u_liquid_atlas, vec3(uv * 1.0 + vec2(t * 0.024, -t * 0.018), 1.0));\n"
           "  vec4 f1 = texture(u_liquid_atlas, vec3(uv * 1.65 + vec2(-t * 0.031, t * 0.022), 1.0));\n"
           "  if (!four_cell) {\n"
           "    return vec4(mix(f0.r, f1.r, 0.45), mix(f0.g, f1.g, 0.5), mix(f0.ba, f1.ba, 0.45));\n"
           "  }\n"
           "  float ph0 = fract(t * 0.24);\n"
           "  float ph1 = fract(t * 0.24 + 0.5);\n"
           "  float bw = abs(2.0 * ph0 - 1.0);\n"
           "  vec2 d0 = (f0.ba * 2.0 - 1.0) * (ph0 - 0.5) * 0.22;\n"
           "  vec2 d1 = (f1.ba * 2.0 - 1.0) * (ph1 - 0.5) * 0.22;\n"
           "  vec4 c0 = texture(u_liquid_atlas, vec3(uv * 1.15 + d0 + vec2(t * 0.018, 0.0), 1.0));\n"
           "  vec4 c1 = texture(u_liquid_atlas, vec3(uv * 1.15 + d1 + vec2(-t * 0.014, t * 0.016), 1.0));\n"
           "  vec4 c2 = texture(u_liquid_atlas, vec3(uv * 2.15 - d0, 1.0));\n"
           "  vec4 c3 = texture(u_liquid_atlas, vec3(uv * 2.15 - d1, 1.0));\n"
           "  vec4 a = mix(c0, c1, bw);\n"
           "  vec4 b = mix(c2, c3, bw);\n"
           "  return mix(a, b, 0.36);\n"
           "}\n");
    } else {
      GLSF("void liq_eval_wave_octaves(vec2 uv0, float t, float speed, float qual,\n"
           "                           int kind, out vec2 n_xy, out float h_val) {\n"
           "  float ts = t * speed;\n"
           "  n_xy = vec2(sin(uv0.x * 12.0 + ts), cos(uv0.y * 12.0 - ts)) * 0.35;\n"
           "  h_val = sin(uv0.x * 8.0 + uv0.y * 7.0 + ts) * 0.5;\n"
           "}\n"
           "vec4 liq_sample_foam(vec2 uv, float t, bool four_cell) {\n"
           "  return vec4(0.5, 0.5, 0.5, 0.5);\n"
           "}\n");
    }
    if (bits & GLS_REFRACT_ENABLE) {
      GLSF("vec2 liquid_valid_refract_uv(vec2 base_uv, vec2 ofs, float water_d, float base_thick,\n"
           "                             float z_near, float z_far, out float sample_thick) {\n"
           "  vec2 uv = clamp(base_uv + ofs, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
           "  sample_thick = base_thick;\n"
           "  if (u_liquid_flags.x > 0.5) {\n"
           "    vec2 px = u_ripple_params[1].xy * 1.5;\n"
           "    float d0 = linearize_depth(z_near, z_far, texture(u_liquid_depth, uv).r) * z_far;\n"
           "    float d1 = linearize_depth(z_near, z_far, texture(u_liquid_depth, clamp(uv + vec2( px.x,  px.y), u_liquid_bounds.xy, u_liquid_bounds.zw)).r) * z_far;\n"
           "    float d2 = linearize_depth(z_near, z_far, texture(u_liquid_depth, clamp(uv + vec2(-px.x,  px.y), u_liquid_bounds.xy, u_liquid_bounds.zw)).r) * z_far;\n"
           "    float d3 = linearize_depth(z_near, z_far, texture(u_liquid_depth, clamp(uv + vec2( px.x, -px.y), u_liquid_bounds.xy, u_liquid_bounds.zw)).r) * z_far;\n"
           "    float d4 = linearize_depth(z_near, z_far, texture(u_liquid_depth, clamp(uv + vec2(-px.x, -px.y), u_liquid_bounds.xy, u_liquid_bounds.zw)).r) * z_far;\n"
           "    float min_sd = min(d0, min(min(d1, d2), min(d3, d4)));\n"
           "    if (min_sd < water_d - 1.5) {\n"
           "      return base_uv;\n"
           "    }\n"
           "    float cand_thick = max(d0 - water_d, 0.0);\n"
           "    if (abs(cand_thick - base_thick) > 220.0 && base_thick < 160.0) {\n"
           "      return base_uv;\n"
           "    }\n"
           "    sample_thick = cand_thick;\n"
           "  }\n"
           "  return uv;\n"
           "}\n"
           "vec3 liq_eval_ssr(vec3 wp, vec3 R, float rough, float z_near, float z_far, out float ssr_conf) {\n"
           "  ssr_conf = 0.0;\n"
           "  float r_fade = clamp(-6.6667 * rough + 2.6667, 0.0, 1.0);\n"
           "  if (r_fade <= 0.01 || u_liquid_flags.x < 0.5) return vec3(0.0);\n"
           "  float step_len = 16.0;\n"
           "  float prev_t = 4.0;\n"
           "  for (int si = 1; si <= 16; ++si) {\n"
           "    float cur_t = prev_t + step_len;\n"
           "    vec3 sp = wp + R * cur_t;\n"
           "    vec4 sc = m_view_proj * vec4(sp, 1.0);\n"
           "    if (sc.w <= z_near) break;\n"
           "    vec2 suv = (sc.xy / sc.w) * 0.5 + 0.5;\n"
           "    if (suv.x < u_liquid_bounds.x || suv.x > u_liquid_bounds.z ||\n"
           "        suv.y < u_liquid_bounds.y || suv.y > u_liquid_bounds.w) break;\n"
           "    float ray_d = linearize_depth(z_near, z_far, clamp(sc.z / sc.w * 0.5 + 0.5, 0.0, 1.0)) * z_far;\n"
           "    float scene_d = linearize_depth(z_near, z_far, texture(u_liquid_depth, suv).r) * z_far;\n"
           "    float dz = ray_d - scene_d;\n"
           "    if (dz > 0.5 && dz < max(step_len * 2.4, 28.0)) {\n"
           "      float lo = prev_t, hi = cur_t;\n"
           "      vec2 hit_uv = suv;\n"
           "      for (int bi = 0; bi < 3; ++bi) {\n"
           "        float mid = 0.5 * (lo + hi);\n"
           "        vec4 mc = m_view_proj * vec4(wp + R * mid, 1.0);\n"
           "        vec2 muv = clamp((mc.xy / max(mc.w, 1e-4)) * 0.5 + 0.5, u_liquid_bounds.xy, u_liquid_bounds.zw);\n"
           "        float md = linearize_depth(z_near, z_far, clamp(mc.z / max(mc.w, 1e-4) * 0.5 + 0.5, 0.0, 1.0)) * z_far;\n"
           "        float ms = linearize_depth(z_near, z_far, texture(u_liquid_depth, muv).r) * z_far;\n"
           "        if (md > ms) { hi = mid; hit_uv = muv; } else { lo = mid; }\n"
           "      }\n"
           "      vec2 edge = min(hit_uv - u_liquid_bounds.xy, u_liquid_bounds.zw - hit_uv) /\n"
           "                  max(u_liquid_bounds.zw - u_liquid_bounds.xy, vec2(1e-4));\n"
           "      float ef = smoothstep(0.0, 0.12, min(edge.x, edge.y));\n"
           "      float dist_f = 1.0 - smoothstep(260.0, 560.0, hi);\n"
           "      float lod = clamp(rough * 3.5 + hi * 0.0018, 0.0, u_liquid_view_up.w);\n"
           "      ssr_conf = ef * dist_f * r_fade;\n"
           "      return textureLod(u_refract, hit_uv, lod).rgb;\n"
           "    }\n"
           "    prev_t = cur_t;\n"
           "    step_len *= 1.18;\n"
           "  }\n"
           "  return vec3(0.0);\n"
           "}\n");
    }
  }

  if (retro_3d_tex) {
    GLSL(vec4 sample_n64_3point(sampler2D tex, vec2 uv) {
      vec2 tex_size = vec2(textureSize(tex, 0));
      vec2 dx = dFdx(uv);
      vec2 dy = dFdy(uv);
      vec2 texel = uv * tex_size - vec2(0.5);
      vec2 base = floor(texel);
      vec2 f = texel - base;
      vec2 inv_size = vec2(1.0) / max(tex_size, vec2(1.0));
      vec2 uv00 = (base + vec2(0.5)) * inv_size;
      vec2 uv10 = (base + vec2(1.5, 0.5)) * inv_size;
      vec2 uv01 = (base + vec2(0.5, 1.5)) * inv_size;
      vec2 uv11 = (base + vec2(1.5, 1.5)) * inv_size;
      if (f.x + f.y > 1.0) {
        vec4 c11 = textureGrad(tex, uv11, dx, dy);
        vec4 c10 = textureGrad(tex, uv10, dx, dy);
        vec4 c01 = textureGrad(tex, uv01, dx, dy);
        return c11 + (1.0 - f.x) * (c01 - c11) + (1.0 - f.y) * (c10 - c11);
      }
      vec4 c00 = textureGrad(tex, uv00, dx, dy);
      vec4 c10 = textureGrad(tex, uv10, dx, dy);
      vec4 c01 = textureGrad(tex, uv01, dx, dy);
      return c00 + f.x * (c10 - c00) + f.y * (c01 - c00);
    })
  }

  if (bits & GLS_CRT) {
    // Adapted from fnTech3's final-pass CRT emulation (GPL-2.0-or-later),
    // extended with composable REND-13 NTSC/S-Video, 1998 TFT/LCD, and
    // Monochrome Amber/Green/White CRT phosphor stages.
    GLSL(
        vec2 crt_inv_tex_size() {
          return vec2(max(u_crt_params2.z, 0.000001),
                      max(u_crt_params2.w, 0.000001));
        } vec3 display_rgb_to_yiq(vec3 c) {
          return vec3(dot(c, vec3(0.299, 0.587, 0.114)),
                      dot(c, vec3(0.595716, -0.274453, -0.321263)),
                      dot(c, vec3(0.211456, -0.522591, 0.311135)));
        } vec3 display_yiq_to_rgb(vec3 yiq) {
          return vec3(yiq.x + 0.9563 * yiq.y + 0.6210 * yiq.z,
                      yiq.x - 0.2721 * yiq.y - 0.6474 * yiq.z,
                      yiq.x - 1.1070 * yiq.y + 1.7046 * yiq.z);
        } vec3 display_ntsc_sample(vec2 uv, vec2 pos) {
          float mode = u_crt_signal.x;
          float strength = clamp(u_crt_signal.y, 0.0, 1.0);
          vec3 base = texture(u_texture, clamp(uv, 0.0, 1.0)).rgb;
          if (mode < 0.5 || strength <= 0.001)
            return base;
          vec2 dx = vec2(crt_inv_tex_size().x, 0.0);
          vec3 yiq0 = display_rgb_to_yiq(base);
          vec3 yiq_m1 = display_rgb_to_yiq(texture(u_texture, clamp(uv - dx, 0.0, 1.0)).rgb);
          vec3 yiq_p1 = display_rgb_to_yiq(texture(u_texture, clamp(uv + dx, 0.0, 1.0)).rgb);
          vec3 yiq_m2 = display_rgb_to_yiq(texture(u_texture, clamp(uv - dx * 2.0, 0.0, 1.0)).rgb);
          vec3 yiq_p2 = display_rgb_to_yiq(texture(u_texture, clamp(uv + dx * 2.0, 0.0, 1.0)).rgb);
          vec3 yiq_m3 = display_rgb_to_yiq(texture(u_texture, clamp(uv - dx * 3.0, 0.0, 1.0)).rgb);
          vec3 yiq_p3 = display_rgb_to_yiq(texture(u_texture, clamp(uv + dx * 3.0, 0.0, 1.0)).rgb);
          float Y = yiq0.x * 0.70 + (yiq_m1.x + yiq_p1.x) * 0.15;
          float I = yiq0.y * 0.34 + (yiq_m1.y + yiq_p1.y) * 0.23 +
                    (yiq_m2.y + yiq_p2.y) * 0.10;
          float Q = yiq0.z * 0.24 + (yiq_m1.z + yiq_p1.z) * 0.19 +
                    (yiq_m2.z + yiq_p2.z) * 0.13 + (yiq_m3.z + yiq_p3.z) * 0.06;
          if (mode > 1.5) {
            float luma_edge = yiq_p1.x - yiq_m1.x;
            float chroma_edge = (yiq_p1.y - yiq_m1.y) + (yiq_p1.z - yiq_m1.z);
            float phase = pos.x * 1.5707963 + pos.y * 3.14159265 +
                          u_crt_display.w * 1.5707963;
            float cph = cos(phase);
            float sph = sin(phase);
            Y += chroma_edge * cph * 0.075;
            I += luma_edge * cph * 0.26;
            Q += luma_edge * sph * 0.22;
          }
          vec3 ntsc_rgb = clamp(display_yiq_to_rgb(vec3(Y, I, Q)), 0.0, 1.0);
          return mix(base, ntsc_rgb, strength);
        } float display_bayer4x4(vec2 p) {
          int x = int(mod(floor(p.x), 4.0));
          int y = int(mod(floor(p.y), 4.0));
          int idx = y * 4 + x;
          float m = 0.0;
          if (idx == 0) m = 0.0; else if (idx == 1) m = 8.0; else if (idx == 2) m = 2.0; else if (idx == 3) m = 10.0;
          else if (idx == 4) m = 12.0; else if (idx == 5) m = 4.0; else if (idx == 6) m = 14.0; else if (idx == 7) m = 6.0;
          else if (idx == 8) m = 3.0; else if (idx == 9) m = 11.0; else if (idx == 10) m = 1.0; else if (idx == 11) m = 9.0;
          else if (idx == 12) m = 15.0; else if (idx == 13) m = 7.0; else if (idx == 14) m = 13.0; else m = 5.0;
          return (m + 0.5) / 16.0;
        } vec2 crt_warp_uv(vec2 uv) {
          vec2 centered = uv * 2.0 - 1.0;
          vec2 squared = centered * centered;
          float curve = clamp(u_crt_params.w, 0.0, 0.25);
          centered *= 1.0 + squared.yx * (curve * 1.6);
          centered.x *= 1.0 + squared.y * (curve * 0.25);
          centered.y *= 1.0 + squared.x * (curve * 0.20);
          return centered * 0.5 + 0.5;
        } float crt_screen_mask(vec2 uv) {
          vec2 edge = min(uv, 1.0 - uv);
          float mask_x = smoothstep(0.0, 0.018, edge.x);
          float mask_y = smoothstep(0.0, 0.018, edge.y);
          return mask_x * mask_y;
        } vec3 crt_sample_horizontal_beam(vec2 uv) {
          vec2 texel = vec2(crt_inv_tex_size().x, 0.0);
          return texture(u_texture, clamp(uv - texel * 2.0, 0.0, 1.0)).rgb * 0.08 +
                 texture(u_texture, clamp(uv - texel, 0.0, 1.0)).rgb * 0.22 +
                 texture(u_texture, clamp(uv, 0.0, 1.0)).rgb * 0.40 +
                 texture(u_texture, clamp(uv + texel, 0.0, 1.0)).rgb * 0.22 +
                 texture(u_texture, clamp(uv + texel * 2.0, 0.0, 1.0)).rgb * 0.08;
        } vec3 crt_sample_color(vec2 uv, vec2 pos) {
          vec3 beam = (u_crt_signal.x > 0.5)
              ? display_ntsc_sample(uv, pos)
              : crt_sample_horizontal_beam(uv);
          vec2 radial = uv - 0.5;
          float spread = 1.0 + length(radial) * 2.25;
          float chroma = clamp(u_crt_params2.x, 0.0, 8.0);
          vec2 inv_size = crt_inv_tex_size();
          vec2 offset = vec2(chroma * inv_size.x * spread,
                             chroma * inv_size.y * 0.35 * spread);
          vec3 color = beam;
          color.r = texture(u_texture, clamp(uv + offset, 0.0, 1.0)).r;
          color.b = texture(u_texture, clamp(uv - offset, 0.0, 1.0)).b;
          return mix(beam, color, clamp(0.35 + chroma * 0.12, 0.0, 1.0));
        } float crt_scanline_factor(vec3 color, float pos_y) {
          float luma = clamp(dot(color, vec3(0.2126, 0.7152, 0.0722)), 0.0, 1.0);
          float phase = pos_y * 3.14159265 + sin(u_crt_params2.y * 7.0) * 0.35;
          float wave = 0.5 + 0.5 * cos(phase);
          wave *= wave;
          float dark_floor = 0.22 + luma * 0.35;
          float line_value = mix(dark_floor, 1.0, wave);
          return mix(1.0, line_value, clamp(u_crt_params.y, 0.0, 1.0));
        } vec3 crt_phosphor_mask(vec2 pos) {
          float strength = clamp(u_crt_params.z, 0.0, 1.0);
          float column = mod(floor(pos.x), 3.0);
          vec3 triad;
          if (column < 0.5)
            triad = vec3(1.18, 0.80, 0.80);
          else if (column < 1.5)
            triad = vec3(0.80, 1.18, 0.80);
          else
            triad = vec3(0.80, 0.80, 1.18);
          float slot = (mod(floor(pos.y), 2.0) < 0.5) ? 1.0 : 0.94;
          return mix(vec3(1.0), triad * slot, strength);
        } vec3 display_lcd_apply(vec3 c, vec2 uv, vec2 pos) {
          float frc = (display_bayer4x4(pos + vec2(u_crt_display.w * 2.0, u_crt_display.w)) - 0.5) / 63.0;
          vec3 q = floor(clamp(c + vec3(frc), 0.0, 1.0) * 63.0 + 0.5) / 63.0;
          q = clamp(vec3(0.022) + q * vec3(0.97, 0.96, 0.925), 0.0, 1.0);
          float col = mod(floor(pos.x), 3.0);
          vec3 sub;
          if (col < 0.5)
            sub = vec3(1.14, 0.86, 0.86);
          else if (col < 1.5)
            sub = vec3(0.86, 1.14, 0.86);
          else
            sub = vec3(0.86, 0.86, 1.14);
          float row_line = (mod(floor(pos.y), 2.0) < 0.5) ? 1.0 : 0.91;
          q *= mix(vec3(1.0), sub * row_line, clamp(u_crt_signal.w, 0.0, 1.0));
          float ghost = clamp(u_crt_display.x, 0.0, 0.95);
          if (ghost > 0.001) {
            vec3 prev = texture(u_crt_history, clamp(uv, 0.0, 1.0)).rgb;
            q = mix(q, prev, ghost * 0.72);
          }
          return clamp(q, 0.0, 1.0);
        } vec3 display_mono_apply(vec3 c, vec2 uv, float mode) {
          float luma = clamp(dot(c, vec3(0.299, 0.587, 0.114)), 0.0, 1.0);
          float p = clamp(luma * (1.14 - 0.14 * luma), 0.0, 1.0);
          vec3 tint;
          if (mode < 1.5)
            tint = mix(vec3(0.030, 0.012, 0.000), vec3(1.00, 0.69, 0.06), p) +
                   vec3(0.18, 0.16, 0.08) * (p * p * p);
          else if (mode < 2.5)
            tint = mix(vec3(0.000, 0.025, 0.005), vec3(0.18, 1.00, 0.36), p) +
                   vec3(0.16, 0.10, 0.16) * (p * p * p);
          else
            tint = mix(vec3(0.015, 0.018, 0.022), vec3(0.94, 0.97, 1.00), p);
          tint = clamp(tint, 0.0, 1.0);
          float persist = clamp(u_crt_display.z, 0.0, 0.95);
          if (persist > 0.001) {
            vec3 prev = texture(u_crt_history, clamp(uv, 0.0, 1.0)).rgb;
            tint = mix(tint, max(tint, prev * persist), 0.88);
          }
          return clamp(tint, 0.0, 1.0);
        } vec3 crt_apply(vec2 uv, vec2 pos) {
          float amount = clamp(u_crt_params.x, 0.0, 1.0);
          vec3 base = display_ntsc_sample(uv, pos);
          vec3 color = base;
          if (amount > 0.001) {
            vec2 warped = crt_warp_uv(uv);
            float screen = crt_screen_mask(warped);
            vec3 crt_color = crt_sample_color(warped, pos);
            crt_color *= crt_scanline_factor(crt_color, pos.y);
            if (u_crt_display.y < 0.5)
              crt_color *= crt_phosphor_mask(pos);
            float edge = dot(warped * 2.0 - 1.0, warped * 2.0 - 1.0);
            float vignette = clamp(1.0 - edge * 0.22, 0.0, 1.0);
            float shimmer = 0.985 + 0.015 * sin(pos.y * 0.35 + u_crt_params2.y * 11.0);
            crt_color *= mix(1.0, vignette * shimmer, 0.85);
            crt_color *= screen;
            color = clamp(max(mix(base, crt_color, amount), vec3(0.0)), 0.0, 1.0);
          }
          if (u_crt_signal.z > 0.5)
            color = display_lcd_apply(color, uv, pos);
          if (u_crt_display.y > 0.5)
            color = display_mono_apply(color, uv, u_crt_display.y);
          return clamp(color, 0.0, 1.0);
        })
  }

  if (bits & (GLS_POSTFX | GLS_BLOOM_PREFILTER | GLS_BLOOM_SHOW |
              GLS_EXPOSURE_UPDATE | GLS_LUMA_DOWNSAMPLE)) {
    GLSL(
        vec3 postfx_sanitize(vec3 c) {
          bvec3 bad = bvec3(isnan(c.r) || isinf(c.r),
                            isnan(c.g) || isinf(c.g),
                            isnan(c.b) || isinf(c.b));
          c = mix(c, vec3(0.0), bad);
          return clamp(c, vec3(0.0), vec3(65000.0));
        } float postfx_luma(vec3 color) {
          return dot(color, vec3(0.2126, 0.7152, 0.0722));
        } vec3 postfx_saturate(vec3 color, float saturation) {
          float luma = postfx_luma(color);
          return mix(vec3(luma), color, saturation);
        } vec3 postfx_srgb_to_linear_iec(vec3 s) {
          s = max(s, vec3(0.0));
          bvec3 lo = lessThanEqual(s, vec3(0.04045));
          vec3 lin_lo = s / 12.92;
          vec3 lin_hi = pow((s + vec3(0.055)) / 1.055, vec3(2.4));
          return mix(lin_hi, lin_lo, lo);
        } vec3 postfx_linear_to_srgb_iec(vec3 l) {
          l = max(l, vec3(0.0));
          bvec3 lo = lessThanEqual(l, vec3(0.0031308));
          vec3 srgb_lo = l * 12.92;
          vec3 srgb_hi = 1.055 * pow(max(l, vec3(1e-12)), vec3(1.0 / 2.4)) -
                         vec3(0.055);
          return mix(srgb_hi, srgb_lo, lo);
        } vec3 postfx_scene_to_linear(vec3 c, float hdr_gamma) {
          c = max(c, vec3(0.0));
          if (hdr_gamma <= 1.0001)
            return c;
          if (abs(hdr_gamma - 2.2) < 0.005)
            return min(postfx_srgb_to_linear_iec(c), vec3(65000.0));
          return min(mix(vec3(0.0),
                         pow(max(c, vec3(1e-12)), vec3(hdr_gamma)),
                         greaterThan(c, vec3(0.0))),
                     vec3(65000.0));
        } vec3 postfx_linear_to_display(vec3 c, float hdr_gamma,
                                        float inv_hdr_gamma) {
          c = clamp(c, 0.0, 1.0);
          if (hdr_gamma <= 1.0001)
            return c;
          if (abs(hdr_gamma - 2.2) < 0.005)
            return clamp(postfx_linear_to_srgb_iec(c), 0.0, 1.0);
          return mix(vec3(0.0),
                     pow(max(c, vec3(1e-12)), vec3(inv_hdr_gamma)),
                     greaterThan(c, vec3(0.0)));
        })
  }

  if (bits & GLS_BLOOM_PREFILTER) {
    GLSL(
        vec3 bloom_to_linear(vec3 c, float hdr_gamma) {
          c = postfx_sanitize(c);
          return postfx_scene_to_linear(c, hdr_gamma);
        } vec3 bloom_clamp_firefly(vec3 c, float firefly) {
          if (firefly > 0.0) {
            float br = max(c.r, max(c.g, c.b));
            if (br > firefly)
              c *= firefly / max(br, 1e-5);
          }
          return c;
        } vec3 bloom_prefilter_color(vec3 c, float threshold, float knee_param,
                                     float firefly) {
          c = bloom_clamp_firefly(postfx_sanitize(c), firefly);
          float br = max(c.r, max(c.g, c.b));
          float knee = threshold * knee_param;
          float rq = clamp(br - threshold + knee, 0.0, 2.0 * knee);
          float soft = (knee > 1e-5) ? (rq * rq) / (4.0 * knee) : 0.0;
          float contribution = max(br - threshold, soft);
          return c * (contribution / max(br, 1e-5));
        } float bloom_karis_weight(vec3 c) {
          return 1.0 / (1.0 + max(postfx_luma(c), 0.0));
        })
  }

  if (bits & (GLS_POSTFX | GLS_BLOOM_SHOW)) {
    GLSL(
        vec3 postfx_tonemap_aces(vec3 x, float inv_white) {
          x = max(x, vec3(0.0));
          const float a = 2.51;
          const float b = 0.03;
          const float c = 2.43;
          const float d = 0.59;
          const float e = 0.14;
          vec3 mapped = clamp((x * (a * x + b)) / (x * (c * x + d) + e),
                              0.0, 1.0);
          return clamp(mapped * inv_white, 0.0, 1.0);
        } vec3 postfx_tonemap_agx(vec3 x) {
          x = max(x, vec3(0.0));
          const mat3 agx_inset = mat3(
              vec3(0.842479062253094, 0.0423282422610123, 0.0423756549057051),
              vec3(0.0784335999999992, 0.878468636469772, 0.0784336),
              vec3(0.0792237451477643, 0.0791661274605434, 0.879142973793104));
          const mat3 agx_outset = mat3(
              vec3(1.19687900512017, -0.0528968517574562, -0.0529716355144438),
              vec3(-0.0980208811401368, 1.15190312990417, -0.0980434501171241),
              vec3(-0.0990297440797205, -0.0989611768448433, 1.15107367264116));
          vec3 v = agx_inset * x;
          v = clamp((log2(max(v, vec3(1e-10))) - (-12.47393)) /
                        (4.026069 - (-12.47393)),
                    0.0, 1.0);
          vec3 v2 = v * v;
          vec3 v4 = v2 * v2;
          v = 15.5 * v4 * v2 - 40.14 * v4 * v + 31.96 * v4 -
              6.868 * v2 * v + 0.4298 * v2 + 0.1191 * v - 0.00232;
          v = clamp(agx_outset * v, 0.0, 1.0);
          return postfx_srgb_to_linear_iec(v);
        } vec3 postfx_tonemap_pbr_neutral(vec3 color) {
          color = max(color, vec3(0.0));
          const float start_compression = 0.76;
          const float desaturation = 0.15;
          float x = min(color.r, min(color.g, color.b));
          float offset = x < 0.08 ? (x - 6.25 * x * x) : 0.04;
          color -= offset;
          float peak = max(color.r, max(color.g, color.b));
          if (peak >= start_compression) {
            const float d = 1.0 - start_compression;
            float new_peak = 1.0 - (d * d) / (peak + d - start_compression);
            color *= new_peak / max(peak, 1e-6);
            float g = 1.0 / (desaturation * (peak - new_peak) + 1.0);
            color = mix(vec3(new_peak), color, g);
          }
          return clamp(color, 0.0, 1.0);
        } vec3 postfx_tonemap_reinhard(vec3 x, float white_point) {
          x = max(x, vec3(0.0));
          float w = max(white_point, 0.1);
          float inv_w2 = 1.0 / max(w * w, 1e-4);
          return clamp((x * (1.0 + x * inv_w2)) / (1.0 + x), 0.0, 1.0);
        } vec3 postfx_tonemap_apply(vec3 x, float mode, float inv_white,
                                    float white_point) {
          if (mode > 2.5)
            return postfx_tonemap_reinhard(x, white_point);
          if (mode > 1.5)
            return postfx_tonemap_pbr_neutral(x);
          if (mode > 0.5)
            return postfx_tonemap_agx(x);
          return postfx_tonemap_aces(x, inv_white);
        } float postfx_exposure_value() {
          float exposure = u_postfx_hdr.x;
          if (u_postfx_auto.x > 0.5) {
            float auto_exp = texture(u_exposure, vec2(0.5)).r;
            if (!(isnan(auto_exp) || isinf(auto_exp)) && auto_exp > 0.0)
              exposure = clamp(auto_exp, 0.05, 16.0);
          }
          return exposure;
        } vec3 postfx_apply_display_gamma(vec3 color, float gamma_val) {
          vec3 clamped = clamp(color, 0.0, 1.0);
          if (abs(gamma_val - 1.0) > 0.0001) {
            clamped = mix(vec3(0.0),
                          pow(max(clamped, vec3(1e-12)), vec3(gamma_val)),
                          greaterThan(clamped, vec3(0.0)));
          }
          return clamped;
        })
  }

  if (bits & GLS_POSTFX) {
    GLSL(
        float voodoo_dither_threshold(vec2 px, float mode) {
          if (mode < 0.5)
            return 0.5;
          if (mode > 1.5) {
            vec2 p2 = floor(mod(px, 2.0));
            float v2 = (p2.y < 0.5) ? (p2.x * 2.0) : (3.0 - p2.x * 2.0);
            return (v2 + 0.5) * 0.25;
          }
          vec2 bp = floor(mod(px, 4.0));
          float b2 = mod(bp.x, 2.0) * 2.0 + mod(bp.y, 2.0);
          float b4 = floor(bp.x * 0.5) * 2.0 + floor(bp.y * 0.5);
          float bayer = mod(b2 * 3.0, 4.0) * 4.0 + mod(b4 * 3.0, 4.0);
          return (bayer + 0.5) * 0.0625;
        } vec3 voodoo_quantize_rgb565(vec3 c, vec2 px, float mode) {
          vec3 clamped = clamp(c, 0.0, 1.0);
          float t = voodoo_dither_threshold(px, mode);
          const vec3 levels = vec3(31.0, 63.0, 31.0);
          return min(floor(clamped * levels + vec3(t)), levels) / levels;
        } vec3 retro_quantize_rgb555(vec3 c, vec2 px, float mode) {
          vec3 clamped = clamp(c, 0.0, 1.0);
          float t = voodoo_dither_threshold(px, mode);
          return min(floor(clamped * 31.0 + vec3(t)), vec3(31.0)) / 31.0;
        } float n64_dither_threshold(vec2 px, float mode) {
          if (mode < 0.5)
            return 0.5;
          ivec2 p = ivec2(floor(mod(px, 4.0)));
          const float k_n64_magic[16] = float[16](
               0.0,  6.0,  9.0, 15.0,
               8.0, 14.0,  1.0,  7.0,
               7.0,  1.0, 14.0,  8.0,
              15.0,  9.0,  6.0,  0.0);
          return (k_n64_magic[p.y * 4 + p.x] + 0.5) * 0.0625;
        } vec3 n64_quantize_rgb555(vec3 c, vec2 px, float mode) {
          vec3 clamped = clamp(c, 0.0, 1.0);
          float t = n64_dither_threshold(px, mode);
          return min(floor(clamped * 31.0 + vec3(t)), vec3(31.0)) / 31.0;
        } vec3 retro_software_palette(vec3 c, vec2 px, float dither_mode,
                                      float use_palette) {
          vec3 clamped = clamp(c, 0.0, 1.0);
          if (use_palette < 0.5)
            return voodoo_quantize_rgb565(clamped, px, dither_mode);
          float t = voodoo_dither_threshold(px, dither_mode);
          float peak = max(clamped.r, max(clamped.g, clamped.b));
          float amp = 0.0625 * min(1.0, peak * 16.0);
          vec3 cd = clamp(clamped + vec3((t - 0.5) * amp), 0.0, 1.0);
          ivec3 qi = ivec3(clamp(floor(cd * 31.0 + 0.5), 0.0, 31.0));
          return texelFetch(u_lut, ivec2(qi.b * 32 + qi.r, qi.g), 0).rgb;
        } vec3 postfx_grade_color(vec3 base_rgb, vec2 sample_tc) {
          vec3 postfx_color = postfx_sanitize(base_rgb);)
    if (bits & GLS_BLOOM_OUTPUT) {
      GLSL(
          vec3 bloom_sample = postfx_sanitize(texture(u_bloom, sample_tc).rgb);
          bloom_sample =
              max(postfx_saturate(bloom_sample, u_postfx_bloom2.x), vec3(0.0));)
    }
    GLSL(
          if (u_postfx_hdr.w > 0.5) {
            if (u_hdr_out_params.x < 0.5) {
              postfx_color = postfx_scene_to_linear(postfx_color, u_postfx_hdr.z);
            })
    if (bits & GLS_BLOOM_OUTPUT) {
      GLSL(
            postfx_color =
                max(postfx_saturate(postfx_color, u_postfx_bloom.w), vec3(0.0));
            postfx_color += bloom_sample * u_postfx_bloom.z;)
    }
    GLSL(
            postfx_color = max(postfx_color * postfx_exposure_value(), vec3(0.0));
            if (u_r18_params2.z > 0.001) {
              float sc_str = clamp(u_r18_params2.z, 0.0, 1.0);
              float exp_v = max(postfx_exposure_value(), 0.05);
              float adapt_luma = clamp(0.18 / exp_v, 0.005, 4.0);
              float pix_luma = postfx_luma(postfx_color);
              float rod_luma = max(dot(postfx_color, vec3(0.058, 0.562, 0.380)), 0.0);
              float adapt_dark = 1.0 - clamp((adapt_luma - 0.02) / 0.24, 0.0, 1.0);
              float pix_dark = 1.0 - clamp((pix_luma - 0.01) / 0.16, 0.0, 1.0);
              float mix_w = clamp(sc_str * adapt_dark * pix_dark * 0.72, 0.0, 0.85);
              float bn_n = fract(52.9829189 * fract(dot(gl_FragCoord.xy + vec2(u_r18_params.w * 17.0), vec2(0.06711056, 0.00583715))));
              float grain = (bn_n - 0.5) * (0.018 * sc_str * adapt_dark);
              postfx_color = max(mix(postfx_color, vec3(rod_luma) * vec3(0.78, 0.90, 1.14), mix_w) + vec3(grain), vec3(0.0));
            }
            postfx_color = postfx_tonemap_apply(postfx_color, u_postfx_hdr2.x,
                                                u_postfx_hdr.y, u_postfx_hdr2.y);
            postfx_color = postfx_linear_to_display(postfx_color, u_postfx_hdr.z,
                                                    u_postfx_tint.w);
          } else {)
    if (bits & GLS_BLOOM_OUTPUT) {
      GLSL(
            postfx_color =
                max(postfx_saturate(postfx_color, u_postfx_bloom.w), vec3(0.0));
            postfx_color += bloom_sample * u_postfx_bloom.z;)
    }
    GLSL(
            if (u_r18_params2.z > 0.001) {
              float sc_str = clamp(u_r18_params2.z, 0.0, 1.0);
              vec3 lin_sc = (u_hdr_out_params.x > 0.5)
                  ? max(postfx_color, vec3(0.0))
                  : postfx_scene_to_linear(max(postfx_color, vec3(0.0)), u_postfx_hdr.z);
              float pix_luma = postfx_luma(lin_sc);
              float rod_luma = max(dot(lin_sc, vec3(0.058, 0.562, 0.380)), 0.0);
              float pix_dark = 1.0 - clamp((pix_luma - 0.01) / 0.16, 0.0, 1.0);
              float mix_w = clamp(sc_str * pix_dark * 0.72, 0.0, 0.85);
              float bn_n = fract(52.9829189 * fract(dot(gl_FragCoord.xy + vec2(u_r18_params.w * 17.0), vec2(0.06711056, 0.00583715))));
              float grain = (bn_n - 0.5) * (0.018 * sc_str);
              lin_sc = max(mix(lin_sc, vec3(rod_luma) * vec3(0.78, 0.90, 1.14), mix_w) + vec3(grain), vec3(0.0));
              postfx_color = (u_hdr_out_params.x > 0.5)
                  ? lin_sc
                  : postfx_linear_to_srgb_iec(clamp(lin_sc, 0.0, 1.0));
            }
            if (u_hdr_out_params.x > 0.5) {
              postfx_color = postfx_linear_to_srgb_iec(clamp(postfx_color, 0.0, 1.0));
            }
          })
    GLSL(
          if (u_postfx_color.w > 0.5) {
            postfx_color =
                (postfx_color - vec3(0.5)) * u_postfx_color.y + vec3(0.5);
            postfx_color += u_postfx_color.x;
            postfx_color = postfx_saturate(postfx_color, u_postfx_color.z);
            postfx_color *= u_postfx_tint.rgb;
          }
          if (u_postfx_split_params.x > 0.0) {
            float luma = postfx_luma(postfx_color);
            float balance = clamp(u_postfx_split_params.y, -1.0, 1.0);
            float pivot = 0.5 + balance * 0.5;
            float weight = smoothstep(pivot - 0.25, pivot + 0.25, luma);
            vec3 toned = mix(postfx_color * u_postfx_split_shadow.rgb,
                             postfx_color * u_postfx_split_highlight.rgb, weight);
            postfx_color = mix(postfx_color, toned, u_postfx_split_params.x);
          }
          if (u_postfx_lut.x > 0.0 && u_postfx_lut.y > 1.0) {
            vec3 lut_color = clamp(postfx_color, 0.0, 1.0);
            float size = u_postfx_lut.y;
            float slice = lut_color.b * (size - 1.0);
            float slice0 = floor(slice);
            float slice1 = min(slice0 + 1.0, size - 1.0);
            float t = slice - slice0;
            float u = lut_color.r * (size - 1.0) + 0.5;
            float v = lut_color.g * (size - 1.0) + 0.5;
            vec2 uv0;
            vec2 uv1;
            if (u_postfx_lut.z < u_postfx_lut.w) {
              uv0 = vec2((slice0 * size + u) * u_postfx_lut.z, v * u_postfx_lut.w);
              uv1 = vec2((slice1 * size + u) * u_postfx_lut.z, v * u_postfx_lut.w);
            } else {
              uv0 = vec2(u * u_postfx_lut.z, (slice0 * size + v) * u_postfx_lut.w);
              uv1 = vec2(u * u_postfx_lut.z, (slice1 * size + v) * u_postfx_lut.w);
            }
            vec3 graded = mix(texture(u_lut, uv0).rgb, texture(u_lut, uv1).rgb, t);
            postfx_color = mix(postfx_color, graded, u_postfx_lut.x);
          }
          return postfx_apply_display_gamma(postfx_color, u_postfx_hdr2.z);
        } vec3 postfx_grade_tap(vec2 base_tc) {
          vec2 sample_tc = base_tc;)
    if (bits & GLS_WARP_ENABLE) {
      GLSL(vec2 uw_inset = clamp(w_amp, vec2(0.0), vec2(0.045));
           sample_tc = sample_tc * (vec2(1.0) - 2.0 * uw_inset) + uw_inset;
           sample_tc += w_amp * sin(sample_tc.ts * w_phase + u_time);
           sample_tc = clamp(sample_tc, vec2(0.001), vec2(0.999));)
    }
    GLSL(
          return postfx_grade_color(texture(u_texture, sample_tc).rgb, sample_tc);
        } vec2 postfx_scene_texel() {
          vec2 ssz = max(vec2(textureSize(u_texture, 0)), vec2(1.0));
          return max(vec2(1.0) / ssz, vec2(1.0 / 4096.0));
        } vec3 postfx_ssao_view_pos(vec2 uv, float z_near, float z_far, float aspect, float tan_half_y) {
          float raw_d = texture(u_scene_depth, clamp(uv, vec2(0.001), vec2(0.999))).r;
          float lin_z = linearize_depth(z_near, z_far, raw_d) * z_far;
          vec2 ndc = uv * 2.0 - 1.0;
          return vec3(ndc.x * aspect * tan_half_y * lin_z, ndc.y * tan_half_y * lin_z, lin_z);
        } bool postfx_reconstruct_view(vec2 uv, vec2 px_step, out vec3 p_c, out vec3 nrm,
                                       out float z_near, out float z_far, out float aspect, out float tan_hy) {
          p_c = vec3(0.0);
          nrm = vec3(0.0, 0.0, 1.0);
          z_near = max(u_present_fx3.w, 0.5);
          z_far = max(u_dof_screen.w, z_near + 16.0);
          aspect = max(u_dof_screen.x, 1.0) / max(u_dof_screen.y, 1.0);
          tan_hy = max(u_r11_ssao.w, 0.25);
          float raw_c = texture(u_scene_depth, uv).r;
          if (raw_c <= 0.305 || raw_c >= 0.9998)
            return false;
          float lin_z = linearize_depth(z_near, z_far, raw_c) * z_far;
          vec2 ndc = uv * 2.0 - 1.0;
          p_c = vec3(ndc.x * aspect * tan_hy * lin_z, ndc.y * tan_hy * lin_z, lin_z);
          vec3 p_r = postfx_ssao_view_pos(uv + vec2(px_step.x, 0.0), z_near, z_far, aspect, tan_hy);
          vec3 p_l = postfx_ssao_view_pos(uv - vec2(px_step.x, 0.0), z_near, z_far, aspect, tan_hy);
          vec3 p_u = postfx_ssao_view_pos(uv + vec2(0.0, px_step.y), z_near, z_far, aspect, tan_hy);
          vec3 p_d = postfx_ssao_view_pos(uv - vec2(0.0, px_step.y), z_near, z_far, aspect, tan_hy);
          vec3 ddx = (abs(p_r.z - p_c.z) < abs(p_l.z - p_c.z)) ? (p_r - p_c) : (p_c - p_l);
          vec3 ddy = (abs(p_u.z - p_c.z) < abs(p_d.z - p_c.z)) ? (p_u - p_c) : (p_c - p_d);
          nrm = cross(ddx, ddy);
          float n2 = dot(nrm, nrm);
          if (n2 <= 1e-10)
            return false;
          nrm *= inversesqrt(n2);
          if (dot(nrm, p_c) > 0.0)
            nrm = -nrm;
          return true;
        } float postfx_eval_ssao(vec2 uv, vec3 p_c, vec3 nrm, vec2 px_step,
                                 float z_near, float z_far, float aspect, float tan_hy) {
          float mode = u_r11_ssao.x;
          float strength = clamp(u_r11_ssao.y, 0.0, 2.0);
          if (mode < 0.5 || strength <= 0.001)
            return 1.0;
          float world_rad = clamp(u_r11_ssao.z, 4.0, 64.0);
          float rad_uv = clamp(world_rad / max(p_c.z * tan_hy * 2.0, 1.0),
                               px_step.y * 2.0, 0.065);
          vec2 jitter_px = uv / px_step;
          float ang0 = fract(52.9829189 * fract(dot(jitter_px, vec2(0.06711056, 0.00583715)))) * 6.2831853;
          int steps = (mode > 1.5) ? 4 : 2;
          float occ = 0.0;
          float total_w = 0.0;
          for (int d = 0; d < 4; ++d) {
            float a = ang0 + float(d) * 1.5707963;
            vec2 dir_uv = vec2(cos(a) / aspect, sin(a));
            float max_h = 0.0;
            for (int s = 1; s <= steps; ++s) {
              float frac = (float(s) - 0.35) / float(steps);
              vec2 s_uv = uv + dir_uv * (rad_uv * frac);
              if (s_uv.x <= 0.001 || s_uv.x >= 0.999 || s_uv.y <= 0.001 || s_uv.y >= 0.999)
                continue;
              vec3 p_s = postfx_ssao_view_pos(s_uv, z_near, z_far, aspect, tan_hy);
              vec3 diff = p_s - p_c;
              float dist = length(diff);
              if (dist > 0.25 && dist < world_rad * 2.2) {
                float horiz = dot(diff / dist, nrm);
                float falloff = clamp(1.0 - dist / (world_rad * 2.2), 0.0, 1.0);
                max_h = max(max_h, clamp(horiz - 0.12, 0.0, 1.0) * falloff);
              }
            }
            occ += max_h;
            total_w += 1.0;
          }
          float ao = 1.0 - clamp((occ / max(total_w, 1.0)) * strength * 1.25, 0.0, 0.78);
          float dist_fade = smoothstep(2400.0, 600.0, p_c.z);
          return mix(1.0, ao, dist_fade);
        } float postfx_eval_contact_shadow(vec2 uv, vec3 p_c, vec3 nrm, vec2 px_step,
                                           float z_near, float z_far, float aspect, float tan_hy) {
          if (u_r14_contact.x < 0.5 || u_r14_ssr.w <= 0.001)
            return 1.0;
          float max_d = clamp(u_r14_contact.y, 4.0, 96.0);
          float dist_fade = smoothstep(1800.0, 480.0, p_c.z) * smoothstep(4.0, 20.0, p_c.z);
          if (dist_fade <= 0.01)
            return 1.0;
          vec3 ldir = u_r14_contact_dir.xyz;
          float l2 = dot(ldir, ldir);
          if (l2 < 1e-6) return 1.0;
          ldir *= inversesqrt(l2);
          float ndl = dot(nrm, ldir);
          if (ndl <= 0.04) return 1.0;
          float jitter = fract(52.9829189 * fract(dot(uv / px_step, vec2(0.06711056, 0.00583715))));
          float thick = clamp(2.5 + p_c.z * 0.018, 2.5, 16.0);
          float hit = 0.0;
          const int k_steps = 8;
          for (int s = 0; s < k_steps; ++s) {
            float t = (float(s) + 0.35 + jitter * 0.55) / float(k_steps);
            vec3 sp = p_c + ldir * (t * max_d);
            if (sp.z <= z_near + 0.5) break;
            vec2 suv = vec2(sp.x / (sp.z * aspect * tan_hy), sp.y / (sp.z * tan_hy)) * 0.5 + 0.5;
            if (suv.x <= 0.002 || suv.x >= 0.998 || suv.y <= 0.002 || suv.y >= 0.998) break;
            float sraw = texture(u_scene_depth, suv).r;
            if (sraw <= 0.305 || sraw >= 0.9998) continue;
            float sz = linearize_depth(z_near, z_far, sraw) * z_far;
            float dz = sp.z - sz;
            if (dz > 0.35 && dz < thick) {
              float edge_fade = 1.0 - smoothstep(thick * 0.55, thick, dz);
              hit = max(hit, edge_fade * (1.0 - t * 0.35));
            }
          }
          float gate = smoothstep(0.04, 0.24, ndl) * dist_fade * clamp(u_r14_ssr.w, 0.0, 1.0);
          return 1.0 - hit * gate * 0.68;
        } vec3 postfx_eval_cas(vec2 uv, vec3 center_rgb, float sharpness, vec2 tx) {
          if (sharpness <= 0.001) return center_rgb;
          vec3 a = texture(u_texture, clamp(uv + vec2(-tx.x,  0.0), vec2(0.001), vec2(0.999))).rgb;
          vec3 b = texture(u_texture, clamp(uv + vec2( tx.x,  0.0), vec2(0.001), vec2(0.999))).rgb;
          vec3 c = texture(u_texture, clamp(uv + vec2( 0.0, -tx.y), vec2(0.001), vec2(0.999))).rgb;
          vec3 d = texture(u_texture, clamp(uv + vec2( 0.0,  tx.y), vec2(0.001), vec2(0.999))).rgb;
          vec3 mn = min(center_rgb, min(min(a, b), min(c, d)));
          vec3 mx = max(center_rgb, max(max(a, b), max(c, d)));
          vec3 rcp_mx = vec3(1.0) / max(mx, vec3(1e-4));
          vec3 amp = clamp(min(mn, vec3(2.0) - mx) * rcp_mx, vec3(0.0), vec3(1.0));
          amp = sqrt(amp);
          float peak = -1.0 / mix(8.0, 5.0, clamp(sharpness, 0.0, 1.0));
          vec3 w = amp * peak;
          return clamp((center_rgb + (a + b + c + d) * w) / (vec3(1.0) + 4.0 * w), vec3(0.0), vec3(65000.0));
        })
    GLSF("vec3 postfx_rgb_to_ycocg(vec3 c) {\n"
         "  return vec3(0.25 * c.r + 0.5 * c.g + 0.25 * c.b,\n"
         "              0.5 * c.r - 0.5 * c.b,\n"
         "              -0.25 * c.r + 0.5 * c.g - 0.25 * c.b);\n"
         "}\n"
         "vec3 postfx_ycocg_to_rgb(vec3 y) {\n"
         "  float tmp = y.x - y.z;\n"
         "  return max(vec3(tmp + y.y, y.x + y.z, tmp - y.y), vec3(0.0));\n"
         "}\n"
         "vec3 postfx_eval_ssr(vec2 uv, vec3 base_rgb, float ssr_mat_w, vec3 p_c, vec3 nrm,\n"
         "                     vec2 px_step, float z_near, float z_far, float aspect, float tan_hy) {\n"
         "  if (u_r14_ssr.x < 0.5 || ssr_mat_w <= 0.005) return base_rgb;\n"
         "  vec3 vdir = normalize(-p_c);\n"
         "  vec3 rdir = normalize(reflect(-vdir, nrm));\n"
         "  if (rdir.z < -0.35) return base_rgb;\n"
         "  float thick = clamp(u_r14_ssr.z, 1.0, 64.0);\n"
         "  float max_ray = min(480.0, max(120.0, p_c.z * 1.25));\n"
         "  float jitter = fract(52.9829189 * fract(dot(uv / px_step + vec2(u_r18_params.w * 23.0), vec2(0.06711056, 0.00583715))));\n"
         "  bool hit = false;\n"
         "  vec2 hit_uv = uv;\n"
         "  float hit_t = 1.0;\n"
         "  float prev_t = 0.0;\n"
         "  for (int s = 1; s <= 18; ++s) {\n"
         "    float frac = (float(s) - 0.35 + jitter * 0.65) / 18.0;\n"
         "    float t = max_ray * (frac * frac);\n"
         "    vec3 sp = p_c + rdir * t;\n"
         "    if (sp.z <= z_near + 0.5) break;\n"
         "    vec2 suv = vec2(sp.x / (sp.z * aspect * tan_hy), sp.y / (sp.z * tan_hy)) * 0.5 + 0.5;\n"
         "    if (suv.x <= 0.002 || suv.x >= 0.998 || suv.y <= 0.002 || suv.y >= 0.998) break;\n"
         "    float sraw = texture(u_scene_depth, suv).r;\n"
         "    if (sraw <= 0.305 || sraw >= 0.9998) { prev_t = t; continue; }\n"
         "    float sz = linearize_depth(z_near, z_far, sraw) * z_far;\n"
         "    float dz = sp.z - sz;\n"
         "    if (dz > 0.35 && dz < thick + sp.z * 0.025) {\n"
         "      float lo = prev_t, hi = t;\n"
         "      for (int b = 0; b < 4; ++b) {\n"
         "        float mid = 0.5 * (lo + hi);\n"
         "        vec3 mp = p_c + rdir * mid;\n"
         "        vec2 muv = vec2(mp.x / (mp.z * aspect * tan_hy), mp.y / (mp.z * tan_hy)) * 0.5 + 0.5;\n"
         "        float mraw = texture(u_scene_depth, clamp(muv, vec2(0.002), vec2(0.998))).r;\n"
         "        float mz = linearize_depth(z_near, z_far, mraw) * z_far;\n"
         "        if (mp.z > mz) { hi = mid; hit_uv = muv; } else { lo = mid; }\n"
         "      }\n"
         "      hit = true;\n"
         "      hit_t = frac;\n"
         "      break;\n"
         "    }\n"
         "    prev_t = t;\n"
         "  }\n"
         "  if (!hit) return base_rgb;\n"
         "  vec2 edge = min(hit_uv, vec2(1.0) - hit_uv);\n"
         "  float edge_fade = smoothstep(0.0, 0.12, min(edge.x, edge.y));\n"
         "  float back_fade = smoothstep(-0.35, 0.25, rdir.z);\n"
         "  float ray_fade = smoothstep(1.0, 0.35, hit_t);\n"
         "  vec3 refl = postfx_sanitize(texture(u_texture, hit_uv).rgb);\n"
         "  if (u_r14_ssr.x > 1.5) {\n"
         "    vec2 cone = px_step * (1.0 + hit_t * 2.5);\n"
         "    refl = refl * 0.4 + 0.15 * (\n"
         "      postfx_sanitize(texture(u_texture, clamp(hit_uv + vec2(cone.x, 0.0), vec2(0.002), vec2(0.998))).rgb) +\n"
         "      postfx_sanitize(texture(u_texture, clamp(hit_uv - vec2(cone.x, 0.0), vec2(0.002), vec2(0.998))).rgb) +\n"
         "      postfx_sanitize(texture(u_texture, clamp(hit_uv + vec2(0.0, cone.y), vec2(0.002), vec2(0.998))).rgb) +\n"
         "      postfx_sanitize(texture(u_texture, clamp(hit_uv - vec2(0.0, cone.y), vec2(0.002), vec2(0.998))).rgb));\n"
         "    if (u_r19_taa.w > 0.5) {\n"
         "      vec3 hrefl = postfx_sanitize(texture(u_temporal_hist, hit_uv).rgb);\n"
         "      refl = mix(refl, hrefl, 0.25);\n"
         "    }\n"
         "  }\n"
         "  float w = clamp(edge_fade * back_fade * ray_fade * ssr_mat_w, 0.0, 0.78);\n"
         "  return mix(base_rgb, refl, w);\n"
         "}\n"
         "vec3 postfx_eval_taa(vec2 uv, vec3 cur_rgb, vec2 tx) {\n"
         "  if (u_r19_taa.x < 0.5 || u_r19_taa.y < 0.5) return cur_rgb;\n"
         "  float raw_c = texture(u_scene_depth, uv).r;\n"
         "  if (raw_c <= 0.305) return cur_rgb;\n"
         "  vec4 clip_c = vec4(uv * 2.0 - 1.0, raw_c * 2.0 - 1.0, 1.0);\n"
         "  vec4 clip_p = u_r19_reproj * clip_c;\n"
         "  if (abs(clip_p.w) < 1e-5) return cur_rgb;\n"
         "  vec3 pndc = clip_p.xyz / clip_p.w;\n"
         "  if (pndc.z < -1.0 || pndc.z > 1.0) return cur_rgb;\n"
         "  vec2 prev_uv = pndc.xy * 0.5 + 0.5;\n"
         "  if (prev_uv.x <= 0.001 || prev_uv.x >= 0.999 || prev_uv.y <= 0.001 || prev_uv.y >= 0.999) return cur_rgb;\n"
         "  vec3 m1 = vec3(0.0), m2 = vec3(0.0);\n"
         "  for (int dy = -1; dy <= 1; ++dy) {\n"
         "    for (int dx = -1; dx <= 1; ++dx) {\n"
         "      vec2 nuv = clamp(uv + vec2(float(dx), float(dy)) * tx, vec2(0.001), vec2(0.999));\n"
         "      vec3 nc = postfx_rgb_to_ycocg(postfx_sanitize(texture(u_texture, nuv).rgb));\n"
         "      m1 += nc;\n"
         "      m2 += nc * nc;\n"
         "    }\n"
         "  }\n"
         "  vec3 mu = m1 * (1.0 / 9.0);\n"
         "  vec3 sigma = sqrt(max(m2 * (1.0 / 9.0) - mu * mu, vec3(0.0)));\n"
         "  float vel = length(prev_uv - uv);\n"
         "  float vel_w = clamp(vel * 24.0, 0.0, 1.0);\n"
         "  float gamma = mix(1.25, 0.75, vel_w);\n"
         "  vec3 hist_y = postfx_rgb_to_ycocg(postfx_sanitize(texture(u_temporal_hist, prev_uv).rgb));\n"
         "  vec3 clamped_h = postfx_ycocg_to_rgb(clamp(hist_y, mu - sigma * gamma, mu + sigma * gamma));\n"
         "  float alpha = mix(0.86, 0.25, vel_w);\n"
         "  vec3 resolved = mix(cur_rgb, clamped_h, alpha);\n"
         "  if (u_r19_taa.z > 0.001) {\n"
         "    resolved = postfx_eval_cas(uv, resolved, u_r19_taa.z * 0.6, tx);\n"
         "  }\n"
         "  return resolved;\n"
         "}\n"
         "vec3 postfx_eval_motion_blur(vec2 uv, vec3 cur_rgb) {\n"
         "  float mb_scale = u_motion_blur.x;\n"
         "  float mb_max = u_motion_blur.y;\n"
         "  int mb_taps = int(u_motion_blur.z + 0.5);\n"
         "  bool mb_depth = (u_motion_blur.w > 0.5);\n"
         "  if (mb_taps <= 0 || mb_scale <= 1e-6 || mb_max <= 1e-6) return cur_rgb;\n"
         "  vec2 vel = vec2(0.0);\n"
         "  if (mb_depth) {\n"
         "    float raw_c = texture(u_scene_depth, uv).r;\n"
         "    if (raw_c <= 0.305) return cur_rgb;\n"
         "    vec4 clip_c = vec4(uv * 2.0 - 1.0, raw_c * 2.0 - 1.0, 1.0);\n"
         "    vec4 clip_p = u_r19_reproj * clip_c;\n"
         "    if (clip_p.w > 1e-4) {\n"
         "      vec2 pndc = clip_p.xy / clip_p.w;\n"
         "      vec2 prev_uv = pndc * 0.5 + 0.5;\n"
         "      vel = (uv - prev_uv) * mb_scale;\n"
         "    } else {\n"
         "      vel = u_present_fx.xy;\n"
         "    }\n"
         "  } else {\n"
         "    vel = u_present_fx.xy;\n"
         "  }\n"
         "  if (any(isnan(vel)) || any(isinf(vel))) return cur_rgb;\n"
         "  float vlen = length(vel);\n"
         "  if (vlen < 0.00025) return cur_rgb;\n"
         "  if (vlen > mb_max) vel *= (mb_max / vlen);\n"
         "  float ign = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) - 0.5;\n"
         "  float inv_n = 1.0 / float(mb_taps);\n"
         "  vec3 acc = postfx_sanitize(cur_rgb);\n"
         "  float wsum = 1.0;\n"
         "  for (int i = 0; i < 16; ++i) {\n"
         "    if (i >= mb_taps) break;\n"
         "    float t = ((float(i) + 0.5 + ign) * inv_n) * 2.0 - 1.0;\n"
         "    vec2 suv = clamp(uv + vel * t, vec2(0.001), vec2(0.999));\n"
         "    if (mb_depth) {\n"
         "      float sraw = texture(u_scene_depth, suv).r;\n"
         "      if (sraw <= 0.305) continue;\n"
         "    }\n"
         "    float w = 1.0 - 0.4 * abs(t);\n"
         "    acc += postfx_sanitize(texture(u_texture, suv).rgb) * w;\n"
         "    wsum += w;\n"
         "  }\n"
         "  return acc / max(wsum, 1e-4);\n"
         "}\n");
    GLSL(vec3 postfx_apply_volumetrics(vec3 src_rgb, vec2 uv, out bool vol_debug_override) {
          vol_debug_override = false;
          float vmode = u_r12_vol.x;
          if (vmode < 0.5)
            return src_rgb;
          float vdbg = u_r12_vol.y;
          float raw_c = texture(u_scene_depth, uv).r;
          if (raw_c <= 0.305) {
            if (vdbg > 0.5) {
              vol_debug_override = true;
              return vec3(0.0);
            }
            return src_rgb;
          }
          bool is_sky = (raw_c >= 0.9998);
          float z_near = max(u_present_fx3.w, 0.5);
          float z_far = max(u_dof_screen.w, z_near + 16.0);
          float lin_c = is_sky ? u_r12_vol.w : (linearize_depth(z_near, z_far, raw_c) * z_far);
          float sigma_z = max(lin_c * 0.14, 16.0);
          vec2 px = postfx_scene_texel();
          vec4 vol = vec4(0.0, 0.0, 0.0, 1.0);)
    if (qglTexImage3D) {
      GLSL(if (vmode > 1.5) {
            float slice_c = clamp(log2(max(lin_c, u_r12_vol.z)) * u_r12_vol2.x + u_r12_vol2.y, 0.0, 1.0);
            vec4 acc = texture(u_volumetric_3d, vec3(uv, slice_c));
            float wsum = 1.0;
            vec2 step_uv = px * 1.5;
            vec2 offs[4] = vec2[4](vec2(step_uv.x, 0.0), vec2(-step_uv.x, 0.0),
                                   vec2(0.0, step_uv.y), vec2(0.0, -step_uv.y));
            for (int ti = 0; ti < 4; ++ti) {
              vec2 tuv = clamp(uv + offs[ti], vec2(0.001), vec2(0.999));
              float raw_t = texture(u_scene_depth, tuv).r;
              if (raw_t <= 0.305) continue;
              bool t_sky = (raw_t >= 0.9998);
              if (t_sky != is_sky) continue;
              float lin_t = t_sky ? u_r12_vol.w : (linearize_depth(z_near, z_far, raw_t) * z_far);
              float st = clamp(log2(max(lin_t, u_r12_vol.z)) * u_r12_vol2.x + u_r12_vol2.y, 0.0, 1.0);
              float wz = 0.5 * exp(-abs(lin_t - lin_c) / sigma_z);
              acc += texture(u_volumetric_3d, vec3(tuv, st)) * wz;
              wsum += wz;
            }
            vol = acc / max(wsum, 1e-4);
            bool fog_replace = (u_r12_vol2.w < 0.0);
            if (is_sky && vdbg < 0.5) {
              if (fog_replace) {
                vol = vec4(0.0, 0.0, 0.0, 1.0);
              } else {
                vol.a = mix(1.0, vol.a, u_r12_vol2.w);
                vol.rgb *= 0.65;
              }
            } else if (fog_replace && vdbg < 0.5 && u_r12_vol2.z > 1e-6 && lin_c > u_r12_vol.w) {
              float extra_d = lin_c - u_r12_vol.w;
              float extra_t = exp(-u_r12_vol2.z * extra_d);
              vol.rgb += clamp(vol.a, 0.0, 1.0) * (1.0 - extra_t) * u_fog_color.rgb;
              vol.a = clamp(vol.a, 0.0, 1.0) * extra_t;
            }
          } else {)
    } else {
      GLSL({)
    }
    GLSL(
            vec4 acc = vec4(0.0);
            float wsum = 0.0;
            vec2 step_uv = px * 2.0;
            for (int dy = -1; dy <= 1; ++dy) {
              for (int dx = -1; dx <= 1; ++dx) {
                vec2 tuv = clamp(uv + vec2(float(dx), float(dy)) * step_uv, vec2(0.001), vec2(0.999));
                float raw_t = texture(u_scene_depth, tuv).r;
                if (raw_t <= 0.305) continue;
                bool t_sky = (raw_t >= 0.9998);
                if (t_sky != is_sky) continue;
                float lin_t = t_sky ? u_r12_vol.w : (linearize_depth(z_near, z_far, raw_t) * z_far);
                float ws = exp(-0.5 * float(dx * dx + dy * dy));
                float wz = exp(-abs(lin_t - lin_c) / sigma_z);
                float w = ws * wz;
                acc += texture(u_volumetric_2d, tuv) * w;
                wsum += w;
              }
            }
            vol = (wsum > 1e-4) ? (acc / wsum) : texture(u_volumetric_2d, uv);
          }
          if (vdbg > 0.5) {
            vol_debug_override = true;
            vec3 dbg_lin = clamp(max(vol.rgb, vec3(0.0)), 0.0, 1.0);
            return pow(dbg_lin, vec3(1.0 / 2.2));
          }
          return src_rgb * clamp(vol.a, 0.0, 1.0) + max(vol.rgb, vec3(0.0));
        })
  }

  if (bits & GLS_LUMA_DOWNSAMPLE) {
    GLSF("void main() {\n");
    GLSL(vec2 cell = floor(gl_FragCoord.xy) / 16.0;
         float luma_lo = max(u_postfx_auto.y * 0.25, 1e-4);
         float luma_hi = max(u_postfx_auto.z * 4.0, 1.0);
         float log_sum = 0.0;
         for (int sy = 0; sy < 4; ++sy) {
           for (int sx = 0; sx < 4; ++sx) {
             vec2 uv = cell + (vec2(float(sx), float(sy)) + vec2(0.5)) / 64.0;
             vec3 s = postfx_sanitize(textureLod(u_texture, uv, 0.0).rgb);
             if (u_hdr_out_params.x < 0.5) {
               s = postfx_scene_to_linear(s, u_postfx_hdr.z);
             }
             float l = clamp(postfx_luma(s), luma_lo, luma_hi);
             log_sum += log(l);
           }
         }
         float avg_log = log_sum * 0.0625 + 10.0;
         o_color = vec4(avg_log, avg_log, avg_log, 1.0);)
    GLSF("}\n");
    return;
  }

  if (bits & GLS_EXPOSURE_UPDATE) {
    GLSF("void main() {\n");
    GLSL(float log_sum = 0.0;
         for (int y = 0; y < 8; ++y) {
           for (int x = 0; x < 8; ++x) {
             vec2 uv = (vec2(float(x), float(y)) * 2.0 + vec2(1.0)) / 16.0;
             log_sum += textureLod(u_texture, uv, 0.0).r;
           }
         }
         float avg_log = (log_sum / 64.0) - 10.0;
         float luma = (isnan(avg_log) || isinf(avg_log))
                          ? u_postfx_auto.y
                          : exp(avg_log);
         luma = clamp(luma, u_postfx_auto.y, u_postfx_auto.z);
         float target =
             clamp((0.18 * u_postfx_hdr.x) / max(luma, 1e-4), 0.05, 16.0);
         float prev = texture(u_exposure, vec2(0.5)).r;
         float alpha = clamp(u_postfx_auto.w, 0.0, 1.0);
         float exposure = target;
         if (!(isnan(prev) || isinf(prev)) && prev > 0.0 && alpha < 0.9999) {
           float alpha_eff = (target < prev)
                                 ? (1.0 - pow(max(1.0 - alpha, 0.0), 1.5))
                                 : alpha;
           exposure = mix(prev, target, clamp(alpha_eff, 0.0, 1.0));
         }
         exposure = clamp(exposure, 0.05, 16.0);
         o_color = vec4(exposure, exposure, exposure, 1.0);)
    GLSF("}\n");
    return;
  }

  GLSF("void main() {\n");
  if (bits & GLS_REFRACT_ENABLE)
    GLSL(vec2 warp_ofs = vec2(0.0);)
  if (bits & GLS_CLASSIC_SKY) {
    if (Com_GameUsesQ1Runtime()) {
      GLSL(vec3 sdir = vec3(v_dir.x, v_dir.y, v_dir.z * 3.0);
           float len = length(sdir);
           vec2 dir = sdir.xy * (6.0 / max(len, 0.0001));
           vec2 tc1 = dir + vec2(u_time * 0.0625);
           vec2 tc2 = dir + vec2(u_time * 0.1250);
           vec4 solid = texture(u_texture1, tc1);
           vec4 alpha = texture(u_texture2, tc2);
           vec4 diffuse = vec4(mix(solid.rgb, alpha.rgb, alpha.a), 1.0);)
    } else {
      GLSL(float len = length(v_dir); vec2 dir = v_dir.xy * (3.0 / len);
           vec2 tc1 = dir + vec2(u_time * 0.0625);
           vec2 tc2 = dir + vec2(u_time * 0.1250);
           vec4 solid = texture(u_texture1, tc1);
           vec4 alpha = texture(u_texture2, tc2);
           vec4 diffuse = vec4((solid.rgb - alpha.rgb * 0.25) * 0.65, 1.0);)
    }
  } else if (bits & GLS_DEFAULT_SKY) {
    GLSL(vec4 diffuse = texture(u_texture, v_dir);)
  } else {
    GLSL(vec2 tc = v_tc;)
    if (retro_3d_tex) {
      if (gl_config.ver_es) {
        GLSL(if (u_retro_3d.z > 0.001 && v_tc_affine.z > 0.0001) {
               vec2 aff_uv = v_tc_affine.xy / v_tc_affine.z;
               tc += clamp(aff_uv - tc, vec2(-0.5), vec2(0.5)) * u_retro_3d.z;
             })
      } else {
        GLSL(if (u_retro_3d.z > 0.001) {
               tc += clamp(v_tc_affine - tc, vec2(-0.5), vec2(0.5)) *
                     u_retro_3d.z;
             })
      }
    }
    if ((bits & GLS_REFRACT_ENABLE) || warp_world_fs)
      GLSL(vec2 tc_base = tc;)

    if (pbr_mat) {
      GLSL(float pbr_pom_shadow = 1.0;
           int pbr_mat_mask = int(u_r10_mat.z + 0.5);
           bool pbr_on = (u_r10_pbr.x > 0.5) && ((pbr_mat_mask & 8) != 0);
           vec3 pbr_ng = (dot(v_norm, v_norm) > 1e-6) ? normalize(v_norm) : vec3(0.0, 0.0, 1.0);
           vec3 pbr_v = normalize(u_vieworg.xyz - v_world_pos);
           mat3 pbr_tbn = mat3(1.0);
           if (pbr_on) {
             pbr_tbn = pbr_cotangent_frame(pbr_ng, v_world_pos, tc);
             if (u_r10_pbr.w > 0.5 && (pbr_mat_mask & 4) != 0) {
               float pbr_cam_d = length(u_vieworg.xyz - v_world_pos);
               float pbr_fade = 1.0 - smoothstep(96.0, 320.0, pbr_cam_d);
               if (pbr_fade > 0.01) {
                 vec3 v_ts = transpose(pbr_tbn) * pbr_v;
                 tc = pbr_parallax_uv(tc, v_ts, u_r10_pbr2.x * pbr_fade,
                                      int(u_r10_pbr.w + 0.5), pbr_pom_shadow);
               }
             }
           })
    }

    if (bits & GLS_WARP_ENABLE) {
      if (bits & GLS_REFRACT_ENABLE) {
        GLSL(warp_ofs = w_amp * sin(tc.ts * w_phase + u_time);)
        GLSL(tc += warp_ofs;)
      } else {
        GLSL(tc += w_amp * sin(tc.ts * w_phase + u_time);)
      }
      if (warp_world_fs) {
        GLSL(vec3 liq_ng = (dot(v_norm, v_norm) > 1e-6) ? normalize(v_norm) : vec3(0.0, 0.0, 1.0);
             int liq_kind = int(u_liquid_flags.w + 0.5);
             float liq_qual = u_liquid_optics.w;
             vec3 liq_wp = v_world_pos;
             vec3 liq_flow_dir = (abs(liq_ng.z) < 0.5) ? vec3(0.0, 0.0, -1.0) : vec3(1.0, 0.0, 0.0);
             bool liq_is_flowing = false;)
        if (bits & GLS_SCROLL_ENABLE) {
          GLSF("if (u_liquid_surface.y > 0.001) {\n"
               "  vec3 dPdx = dFdx(v_world_pos);\n"
               "  vec3 dPdy = dFdy(v_world_pos);\n"
               "  vec2 dTdx = dFdx(tc_base);\n"
               "  vec2 dTdy = dFdy(tc_base);\n"
               "  float fdet = dTdx.x * dTdy.y - dTdx.y * dTdy.x;\n"
               "  float fsign = (fdet >= 0.0) ? 1.0 : -1.0;\n");
          if (bits & GLS_SCROLL_Y) {
            GLSF("  vec3 fdir = (dPdy * dTdx.x - dPdx * dTdy.x) * fsign;\n");
          } else {
            GLSF("  vec3 fdir = (dPdx * dTdy.y - dPdy * dTdx.y) * fsign;\n");
          }
          GLSF("  float flen2 = dot(fdir, fdir);\n"
               "  liq_flow_dir = (flen2 > 1e-8) ? (fdir * inversesqrt(flen2)) : liq_flow_dir;\n");
          if (bits & GLS_SCROLL_FLIP) {
            GLSF("  liq_flow_dir = -liq_flow_dir;\n");
          }
          GLSF("  liq_wp -= liq_flow_dir * (30.0 * u_liquid_surface.y * u_liquid_wave.x);\n"
               "  liq_is_flowing = true;\n"
               "}\n");
        }
        GLSL(vec3 liq_T = (abs(liq_ng.z) > 0.70) ? vec3(1.0, 0.0, 0.0) : normalize(cross(vec3(0.0, 0.0, 1.0), liq_ng));
             vec3 liq_B = normalize(cross(liq_ng, liq_T));
             vec2 liq_uv_world = (abs(liq_ng.z) > 0.70) ? liq_wp.xy : vec2(dot(liq_wp, liq_T), dot(liq_wp, liq_B));
             vec2 liq_uv = liq_uv_world * (u_liquid_wave.z * 0.145);
             vec2 liq_n_xy = vec2(0.0);
             float liq_wave_h = 0.0;
             vec2 liq_rip_xy = vec2(0.0);
             float liq_rip_h = 0.0;
             if (liq_qual > 0.5) {
               liq_eval_wave_octaves(liq_uv, u_liquid_wave.x, u_liquid_wave.w, liq_qual,
                                     liq_kind, liq_n_xy, liq_wave_h);
               if (u_ripple_pos[0].w > 0.001) {
                 vec2 ruv = (v_world_pos.xy - u_ripple_pos[0].xy) * u_ripple_pos[0].z;
                 if (ruv.x > 0.01 && ruv.x < 0.99 && ruv.y > 0.01 && ruv.y < 0.99) {
                   float rfade = smoothstep(0.0, 0.08, min(min(ruv.x, 1.0 - ruv.x), min(ruv.y, 1.0 - ruv.y)));
                   vec4 rd = texture(u_liquid_ripple, ruv);
                   liq_rip_xy = (rd.rg * 2.0 - 1.0) * (1.85 * u_ripple_pos[0].w * rfade);
                   liq_rip_h = (rd.b * 2.0 - 1.0) * u_ripple_pos[0].w * rfade;
                   liq_n_xy += liq_rip_xy;
                 }
               }
             }
             vec3 liq_V_pre = normalize(u_vieworg.xyz - v_world_pos);
             float liq_cam_dist = length(u_vieworg.xyz - v_world_pos);
             float liq_dist_fade = mix(1.0, 0.22, smoothstep(140.0, 900.0, liq_cam_dist));
             float liq_graze_lift = mix(1.0, 1.38, pow(1.0 - clamp(abs(dot(liq_ng, liq_V_pre)), 0.0, 1.0), 2.0));
             float liq_namp = ((liq_kind == 2) ? 0.46 : ((liq_kind == 1) ? 0.42 : 0.58)) * liq_dist_fade * liq_graze_lift;
             vec3 liq_wave_grad = (liq_T * liq_n_xy.x + liq_B * liq_n_xy.y);
             vec3 liq_N = (liq_qual > 0.5) ? normalize(liq_ng + liq_wave_grad * liq_namp) : liq_ng;
             if (liq_qual > 0.5) {
               tc += liq_rip_xy * 0.025;
             })
      }
    }

    if (bits & GLS_CRT) {
      GLSL(vec2 crt_pos = v_tc * u_crt_texel.zw;
           vec3 color = crt_apply(tc, crt_pos);
           vec4 diffuse = vec4(color, 1.0);)
    } else if (bits & GLS_DOF_COC) {
      GLSL(float uBlurRange = u_dof_params.x;
           float uFocusDistance = u_dof_params.y;
           float uFocusRange = u_dof_params.z;
           float zNear = u_dof_screen.z;
           float zFar = u_dof_screen.w;
           float rawDepth = texture(u_texture, tc).r;
           float depth = linearize_depth(zNear, zFar, rawDepth) * zFar;
           float coc = clamp((depth - uFocusDistance) / uFocusRange, -1.0, 1.0);
           coc = smoothstep(0.1, 1.0, abs(coc)) * sign(coc);
           vec4 diffuse = vec4(coc * uBlurRange, 0.0, 0.0, 1.0);)
    } else if (bits & GLS_DOF_DOWNSAMPLE) {
      GLSL(vec2 halfTexel = vec2(0.5) / max(u_dof_screen.xy, vec2(1.0));
           float c0 = texture(u_dof_coc, tc + vec2(-halfTexel.x, -halfTexel.y)).r;
           float c1 = texture(u_dof_coc, tc + vec2( halfTexel.x, -halfTexel.y)).r;
           float c2 = texture(u_dof_coc, tc + vec2(-halfTexel.x,  halfTexel.y)).r;
           float c3 = texture(u_dof_coc, tc + vec2( halfTexel.x,  halfTexel.y)).r;
           float cocMin = min(min(c0, c1), min(c2, c3));
           float cocMax = max(max(c0, c1), max(c2, c3));
           float cocAvg = (cocMax >= -cocMin) ? cocMax : cocMin;
           vec3 sceneColor = texture(u_texture, tc).rgb;
           vec4 diffuse = vec4(sceneColor, cocAvg);)
    } else if (bits & GLS_DOF_BOKEH) {
      GLSL(const vec2 kernel[22] = vec2[22](
               vec2( 0.000000,  0.000000),
               vec2( 0.533333,  0.000000),
               vec2( 0.332528,  0.416977),
               vec2(-0.118678,  0.519962),
               vec2(-0.480517,  0.231405),
               vec2(-0.480517, -0.231405),
               vec2(-0.118678, -0.519962),
               vec2( 0.332528, -0.416977),
               vec2( 1.000000,  0.000000),
               vec2( 0.900969,  0.433884),
               vec2( 0.623490,  0.781831),
               vec2( 0.222521,  0.974928),
               vec2(-0.222521,  0.974928),
               vec2(-0.623490,  0.781831),
               vec2(-0.900969,  0.433884),
               vec2(-1.000000,  0.000000),
               vec2(-0.900969, -0.433884),
               vec2(-0.623490, -0.781831),
               vec2(-0.222521, -0.974928),
               vec2( 0.222521, -0.974928),
               vec2( 0.623490, -0.781831),
               vec2( 0.900969, -0.433884));
           float uBlurRange = u_dof_params.x;
           float uLumaStrength = u_dof_params.w;
           vec2 invScreen = vec2(1.0) / max(u_dof_screen.xy, vec2(1.0));
           float centerCoC = texture(u_texture, tc).a;
           vec3 bgColor = vec3(0.0);
           vec3 fgColor = vec3(0.0);
           float bgWeight = 0.0;
           float fgWeight = 0.0;
           for (int k = 0; k < 22; k++) {
             vec2 o = kernel[k] * uBlurRange;
             float r = length(o);
             vec4 s = texture(u_texture, tc + o * invScreen);
             vec3 rgb = max(s.rgb, vec3(0.0));
             float lum = dot(rgb, vec3(0.2126, 0.7152, 0.0722)) * uLumaStrength;
             vec3 t = rgb * (1.0 + 0.2 * lum * lum * lum);
             vec3 boosted = min(rgb + t * t, vec3(32.0));
             float bgCoC = max(0.0, min(s.a, centerCoC));
             float bgW = clamp((bgCoC - r + 2.0) * 0.5, 0.0, 1.0);
             bgColor += boosted * bgW;
             bgWeight += bgW;
             float fgCoC = -s.a;
             float fgW = clamp((fgCoC - r + 2.0) * 0.5, 0.0, 1.0) *
                         smoothstep(0.0, 0.1, fgCoC);
             fgColor += boosted * fgW;
             fgWeight += fgW;
           }
           bgColor *= 1.0 / max(bgWeight, 1.0);
           fgColor *= 1.0 / max(fgWeight, 1.0);
           float total = min(1.0, fgWeight * 3.14159265 / 22.0);
           vec3 color = mix(bgColor, fgColor, total);
           vec4 diffuse = vec4(color, total);)
    } else if (bits & GLS_DOF_TENT) {
      GLSL(vec2 halfTexel = vec2(0.5) / max(u_dof_screen.xy, vec2(1.0));
           vec4 sum = texture(u_texture, tc + vec2(-halfTexel.x, -halfTexel.y));
           sum += texture(u_texture, tc + vec2( halfTexel.x, -halfTexel.y));
           sum += texture(u_texture, tc + vec2(-halfTexel.x,  halfTexel.y));
           sum += texture(u_texture, tc + vec2( halfTexel.x,  halfTexel.y));
           vec4 diffuse = sum * 0.25;)
    } else if (bits & GLS_DOF) {
      GLSL(vec4 src = texture(u_texture, tc);
           float coc = texture(u_dof_coc, tc).r;
           vec4 dof = texture(u_dof_blur, tc);
           float s = smoothstep(0.1, 1.0, abs(coc));
           float blend = clamp(s + dof.a - s * dof.a, 0.0, 1.0);
           vec4 diffuse = vec4(mix(src.rgb, dof.rgb, blend), src.a);)
    } else if (bits & GLS_BLOOM_PREFILTER) {
      GLSL(
          float threshold = max(u_postfx_bloom.x, 0.0);
          float knee_param = clamp(u_postfx_bloom.y, 0.0, 1.0);
          float firefly = u_postfx_bloom2.z;
          float step_scale = u_postfx_bloom_pass.z;
          float hdr_gamma =
              (u_hdr_out_params.x > 0.5)
                  ? 1.0
                  : ((u_postfx_hdr.w > 0.5 && u_postfx_hdr.z > 1.0)
                         ? u_postfx_hdr.z
                         : 1.0);
          vec3 bright = vec3(0.0);
          vec3 glow = vec3(0.0);
          if (step_scale <= 0.0) {
            bright = bloom_prefilter_color(
                bloom_to_linear(texture(u_texture, tc).rgb, hdr_gamma),
                threshold, knee_param, firefly);
            if (u_postfx_bloom2.y > 0.5) {
              glow = bloom_clamp_firefly(
                  bloom_to_linear(texture(u_bloom, tc).rgb, hdr_gamma),
                  firefly);
            }
          } else {
            vec2 d = u_postfx_bloom_pass.xy * step_scale;
            vec3 a = bloom_to_linear(texture(u_texture, tc + vec2(-2.0, -2.0) * d).rgb, hdr_gamma);
            vec3 b = bloom_to_linear(texture(u_texture, tc + vec2( 0.0, -2.0) * d).rgb, hdr_gamma);
            vec3 c = bloom_to_linear(texture(u_texture, tc + vec2( 2.0, -2.0) * d).rgb, hdr_gamma);
            vec3 d0 = bloom_to_linear(texture(u_texture, tc + vec2(-2.0,  0.0) * d).rgb, hdr_gamma);
            vec3 e = bloom_to_linear(texture(u_texture, tc).rgb, hdr_gamma);
            vec3 f = bloom_to_linear(texture(u_texture, tc + vec2( 2.0,  0.0) * d).rgb, hdr_gamma);
            vec3 g = bloom_to_linear(texture(u_texture, tc + vec2(-2.0,  2.0) * d).rgb, hdr_gamma);
            vec3 h = bloom_to_linear(texture(u_texture, tc + vec2( 0.0,  2.0) * d).rgb, hdr_gamma);
            vec3 i = bloom_to_linear(texture(u_texture, tc + vec2( 2.0,  2.0) * d).rgb, hdr_gamma);
            vec3 j = bloom_to_linear(texture(u_texture, tc + vec2(-1.0, -1.0) * d).rgb, hdr_gamma);
            vec3 k = bloom_to_linear(texture(u_texture, tc + vec2( 1.0, -1.0) * d).rgb, hdr_gamma);
            vec3 l = bloom_to_linear(texture(u_texture, tc + vec2(-1.0,  1.0) * d).rgb, hdr_gamma);
            vec3 m = bloom_to_linear(texture(u_texture, tc + vec2( 1.0,  1.0) * d).rgb, hdr_gamma);

            vec3 g0 = bloom_prefilter_color((j + k + l + m) * 0.25, threshold, knee_param, firefly);
            vec3 g1 = bloom_prefilter_color((a + b + d0 + e) * 0.25, threshold, knee_param, firefly);
            vec3 g2 = bloom_prefilter_color((b + c + e + f) * 0.25, threshold, knee_param, firefly);
            vec3 g3 = bloom_prefilter_color((d0 + e + g + h) * 0.25, threshold, knee_param, firefly);
            vec3 g4 = bloom_prefilter_color((e + f + h + i) * 0.25, threshold, knee_param, firefly);

            float w0 = 0.5 * bloom_karis_weight(g0);
            float w1 = 0.125 * bloom_karis_weight(g1);
            float w2 = 0.125 * bloom_karis_weight(g2);
            float w3 = 0.125 * bloom_karis_weight(g3);
            float w4 = 0.125 * bloom_karis_weight(g4);
            float wsum = max(w0 + w1 + w2 + w3 + w4, 1e-5);
            bright = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / wsum;

            if (u_postfx_bloom2.y > 0.5) {
              vec3 em = bloom_to_linear(texture(u_bloom, tc).rgb, hdr_gamma) * 0.5;
              em += bloom_to_linear(texture(u_bloom, tc + vec2(-1.0, -1.0) * d).rgb, hdr_gamma) * 0.125;
              em += bloom_to_linear(texture(u_bloom, tc + vec2( 1.0, -1.0) * d).rgb, hdr_gamma) * 0.125;
              em += bloom_to_linear(texture(u_bloom, tc + vec2(-1.0,  1.0) * d).rgb, hdr_gamma) * 0.125;
              em += bloom_to_linear(texture(u_bloom, tc + vec2( 1.0,  1.0) * d).rgb, hdr_gamma) * 0.125;
              glow = bloom_clamp_firefly(em, firefly);
            }
          }
          vec3 prefilter = bloom_clamp_firefly(bright + glow, firefly);
          vec4 diffuse = vec4(prefilter, 1.0);)
    } else if (bits & GLS_BLOOM_DOWNSAMPLE) {
      GLSL(
          vec2 d = u_postfx_bloom_pass.xy;
          vec3 a = texture(u_texture, tc + vec2(-2.0, -2.0) * d).rgb;
          vec3 b = texture(u_texture, tc + vec2( 0.0, -2.0) * d).rgb;
          vec3 c = texture(u_texture, tc + vec2( 2.0, -2.0) * d).rgb;
          vec3 d0 = texture(u_texture, tc + vec2(-2.0,  0.0) * d).rgb;
          vec3 e = texture(u_texture, tc).rgb;
          vec3 f = texture(u_texture, tc + vec2( 2.0,  0.0) * d).rgb;
          vec3 g = texture(u_texture, tc + vec2(-2.0,  2.0) * d).rgb;
          vec3 h = texture(u_texture, tc + vec2( 0.0,  2.0) * d).rgb;
          vec3 i = texture(u_texture, tc + vec2( 2.0,  2.0) * d).rgb;
          vec3 j = texture(u_texture, tc + vec2(-1.0, -1.0) * d).rgb;
          vec3 k = texture(u_texture, tc + vec2( 1.0, -1.0) * d).rgb;
          vec3 l = texture(u_texture, tc + vec2(-1.0,  1.0) * d).rgb;
          vec3 m = texture(u_texture, tc + vec2( 1.0,  1.0) * d).rgb;
          vec3 sum = e * 0.125;
          sum += (a + c + g + i) * 0.03125;
          sum += (b + d0 + f + h) * 0.0625;
          sum += (j + k + l + m) * 0.125;
          vec4 diffuse = vec4(max(sum, vec3(0.0)), 1.0);)
    } else if (bits & GLS_BLOOM_UPSAMPLE) {
      GLSL(
          vec2 d = u_postfx_bloom_pass.xy * u_postfx_bloom_pass.z;
          vec3 sum = texture(u_texture, tc).rgb * 4.0;
          sum += (texture(u_texture, tc + vec2(-d.x,  0.0)).rgb +
                  texture(u_texture, tc + vec2( d.x,  0.0)).rgb +
                  texture(u_texture, tc + vec2( 0.0, -d.y)).rgb +
                  texture(u_texture, tc + vec2( 0.0,  d.y)).rgb) * 2.0;
          sum += texture(u_texture, tc + vec2(-d.x, -d.y)).rgb +
                 texture(u_texture, tc + vec2( d.x, -d.y)).rgb +
                 texture(u_texture, tc + vec2(-d.x,  d.y)).rgb +
                 texture(u_texture, tc + vec2( d.x,  d.y)).rgb;
          vec4 diffuse = vec4(max(sum * 0.0625, vec3(0.0)), u_postfx_bloom_pass.w);)
    } else if (bits & GLS_BLOOM_SHOW) {
      GLSL(
          vec3 bloom_vis = postfx_sanitize(texture(u_texture, tc).rgb);
          bloom_vis = max(postfx_saturate(bloom_vis, u_postfx_bloom2.x), vec3(0.0));
          bloom_vis *= u_postfx_bloom.z;
          if (u_postfx_hdr.w > 0.5) {
            bloom_vis = max(bloom_vis * postfx_exposure_value(), vec3(0.0));
            bloom_vis = postfx_tonemap_apply(bloom_vis, u_postfx_hdr2.x,
                                             u_postfx_hdr.y, u_postfx_hdr2.y);
            bloom_vis = postfx_linear_to_display(bloom_vis, u_postfx_hdr.z,
                                                 u_postfx_tint.w);
          }
          bloom_vis = postfx_apply_display_gamma(bloom_vis, u_postfx_hdr2.z);
          vec4 diffuse = vec4(bloom_vis, 1.0);)
    } else if (bits & GLS_BLUR_MASK)
      GLSL(vec4 diffuse = blur(u_texture, tc, u_postfx_bloom_pass.xy);)
    else if (bindless_world) {
      if (retro_3d_tex) {
        GLSL(WorldMdiMat mdi_mat = b_world_mats[v_mat_index];
             sampler2D mdi_tex = sampler2D(mdi_mat.tex_handle);
             vec4 diffuse = (u_retro_3d.w > 0.5) ? sample_n64_3point(mdi_tex, tc)
                                                 : texture(mdi_tex, tc);)
      } else {
        GLSL(WorldMdiMat mdi_mat = b_world_mats[v_mat_index];
             vec4 diffuse = texture(sampler2D(mdi_mat.tex_handle), tc);)
      }
    } else if (player_outline)
      GLSL(vec4 diffuse = vec4(1.0);)
    else if (retro_3d_tex)
      GLSL(vec4 diffuse = (u_retro_3d.w > 0.5) ? sample_n64_3point(u_texture, tc)
                                               : texture(u_texture, tc);)
    else
      GLSL(vec4 diffuse = texture(u_texture, tc);)
  }

  if (bits & GLS_ALPHATEST_ENABLE)
    GLSL(if (diffuse.a <= 0.666) discard;)

  const bool gl_opaque_3d_ssr =
      has_uniform_block && !player_outline &&
      ((bits & (GLS_LIGHTMAP_ENABLE | GLS_DYNAMIC_LIGHTS | GLS_MESH_ANY |
                GLS_FOG_GLOBAL | GLS_FOG_HEIGHT | GLS_REFLECT_ENABLE)) != 0 ||
       bindless_world || pbr_mat) &&
      !(bits & (GLS_BLEND_MASK | GLS_DEPTHTEST_DISABLE | GLS_POSTFX | GLS_CRT |
                GLS_SKY_MASK | GLS_DEFAULT_FLARE | GLS_BLUR_MASK | GLS_DOF_MASK |
                GLS_BLOOM_OUTPUT | GLS_BLOOM_PREFILTER | GLS_BLOOM_DOWNSAMPLE |
                GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW | GLS_EXPOSURE_UPDATE |
                GLS_LUMA_DOWNSAMPLE));
  if (gl_opaque_3d_ssr)
    GLSL(float ssr_mat_weight = 0.0;)

  if (!(bits & GLS_TEXTURE_REPLACE))
    GLSL(vec4 color = v_color;)

  if (bits & GLS_BLOOM_GENERATE)
    GLSL(vec4 bloom = vec4(0.0);)

  if ((bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE)) ||
      warp_world_fs || gpu_item_colorize || player_rim)
    GLSL(float nlen2 = dot(v_norm, v_norm);
         vec3 frag_normal = (nlen2 > 1e-6) ? v_norm * inversesqrt(nlen2) : vec3(0.0, 0.0, 1.0);)

  if (pbr_mat) {
    GLSL(vec3 pbr_albedo_raw = diffuse.rgb;
         vec3 pbr_N = frag_normal;
         float pbr_ao = 1.0;
         float pbr_rough = clamp(u_r10_mat.x, 0.05, 1.0);
         float pbr_metal = clamp(u_r10_mat.y, 0.0, 1.0);
         float pbr_f0_dielectric = clamp(u_r10_mat.w, 0.02, 0.25);
         if (pbr_on) {
           if ((pbr_mat_mask & 1) != 0) {
             vec3 ts_n = texture(u_normalmap, tc).xyz * 2.0 - 1.0;
             float raw_len = length(ts_n);
             ts_n.xy *= u_r10_pbr.y;
             ts_n.z = sqrt(max(1.0 - dot(ts_n.xy, ts_n.xy), 0.01));
             pbr_N = normalize(pbr_tbn * ts_n);
             if (u_r10_pbr2.y > 0.5 && raw_len < 0.995) {
               float tok = clamp((1.0 - raw_len) / max(raw_len, 0.1), 0.0, 0.35);
               pbr_rough = sqrt(clamp(pbr_rough * pbr_rough + tok, 0.0025, 1.0));
             }
           }
           if ((pbr_mat_mask & 2) != 0) {
             vec3 orm = texture(u_ormmap, tc).rgb;
             pbr_ao = clamp(orm.r, 0.0, 1.0);
             pbr_rough = clamp(orm.g * u_r10_mat.x, 0.05, 1.0);
             pbr_metal = clamp(orm.b * u_r10_mat.y, 0.0, 1.0);
           }
           if (u_r10_pbr2.y > 0.5) {
             vec3 dndu = dFdx(pbr_N);
             vec3 dndv = dFdy(pbr_N);
             float geom_var = min(2.0 * max(dot(dndu, dndu), dot(dndv, dndv)), 0.18);
             pbr_rough = sqrt(clamp(pbr_rough * pbr_rough + geom_var, 0.0025, 1.0));
           }
           frag_normal = pbr_N;
         })
  }

  if (bits & GLS_LIGHTMAP_ENABLE) {
    GLSL(float r11_glow_mask = 0.0;)
    if (bindless_world) {
      GLSL(vec4 lightmap = texture(sampler2D(mdi_mat.lm_handle), v_lmtc);
           if ((mdi_mat.flags & 1u) != 0u) {
             vec4 glowmap = texture(sampler2D(mdi_mat.glow_handle), tc);
             if ((mdi_mat.flags & 2u) != 0u)
               glowmap.a *= u_intensity2;
             r11_glow_mask = clamp(glowmap.a, 0.0, 1.0);
             lightmap.rgb = mix(lightmap.rgb, vec3(1.0), glowmap.a);)
      if (bits & GLS_BLOOM_GENERATE) {
        GLSL(bloom.rgb = diffuse.rgb * glowmap.a;)
      }
      GLSL(})
    } else {
      GLSL(vec4 lightmap = texture(u_lightmap, v_lmtc);)

      if (bits & GLS_GLOWMAP_ENABLE) {
        GLSL(vec4 glowmap = texture(u_glowmap, tc);)

        if (bits & GLS_INTENSITY_ENABLE)
          GLSL(glowmap.a *= u_intensity2;)

        GLSL(r11_glow_mask = clamp(glowmap.a, 0.0, 1.0);
             lightmap.rgb = mix(lightmap.rgb, vec3(1.0), glowmap.a);)

        if (bits & GLS_BLOOM_GENERATE) {
          GLSL(bloom.rgb = diffuse.rgb * glowmap.a;)
        }
      }
    }

    if (bits & GLS_DYNAMIC_LIGHTS) {
      GLSL(if (u_r11_lighting.x < 0.5) {
             if (shadow_sun.y > 0.5) {
               float sky_exp = clamp(lightmap.a, 0.0, 1.0);
               float sun_ndotl = max(dot(frag_normal, -u_r11_sun_dir.xyz), 0.0);
               if (sky_exp > 0.02 && sun_ndotl > 0.01) {
                 float sun_vis = shadow_sun_factor(v_world_pos, frag_normal);
                 float shadow_floor = (shadow_sun.z > 0.05) ? clamp(shadow_sun.z, 0.24, 0.75) : 0.42;
                 float sun_ref = (shadow_sun.w > 0.05) ? clamp(shadow_sun.w, 0.25, 1.50) : 0.72;
                 float lm_luma = dot(lightmap.rgb, vec3(0.2126, 0.7152, 0.0722));
                 float hemi_scale = mix(0.68, 1.0, clamp(frag_normal.z * 0.5 + 0.5, 0.0, 1.0));
                 float amb_luma = sun_ref * shadow_floor * hemi_scale;
                 float excess = clamp((lm_luma - amb_luma * 0.85) / max(lm_luma, 0.001), 0.0, 1.0 - shadow_floor);
                 float sun_share = smoothstep(0.02, 0.40, sky_exp) * smoothstep(0.01, 0.28, sun_ndotl) * excess;
                 vec3 shadowed_lm = lightmap.rgb * (1.0 - sun_share);
                 lightmap.rgb = mix(shadowed_lm, lightmap.rgb, sun_vis);
               }
             }
             lightmap.rgb += calc_dynamic_lights(frag_normal);
           } else {
             float sky_exp = clamp(lightmap.a, 0.0, 1.0);
             float direct_scale = max(u_r11_lighting.w, 0.05);
             float gi_strength = max(u_r11_lighting.z, 0.0);
             float sun_int = u_r11_sun_color.a;
             float shadow_floor = (shadow_sun.z > 0.05) ? clamp(shadow_sun.z, 0.24, 0.75) : 0.42;
             float sun_ref = (shadow_sun.w > 0.05) ? clamp(shadow_sun.w, 0.25, 1.50) : 0.72;
             vec3 local_direct = calc_dynamic_lights(frag_normal) * direct_scale;
             vec4 gi_sample = (u_r11_lighting.y > 0.5) ? r11_sample_gi_grid(v_world_pos) : vec4(0.0);
             float hemi = 0.5 + 0.5 * frag_normal.z;
             if (u_r11_lighting.x < 1.5) {
               vec3 lm_base = lightmap.rgb;
               if (sun_int > 0.001 && sky_exp > 0.02) {
                 float sun_ndotl = max(dot(frag_normal, -u_r11_sun_dir.xyz), 0.0);
                 float sky_mask = smoothstep(0.02, 0.45, sky_exp);
                 float sun_facing = smoothstep(0.01, 0.28, sun_ndotl);
                 float lm_luma = dot(lm_base, vec3(0.2126, 0.7152, 0.0722));
                 float hemi_scale = mix(0.68, 1.0, clamp(frag_normal.z * 0.5 + 0.5, 0.0, 1.0));
                 float amb_luma = sun_ref * shadow_floor * hemi_scale;
                 float excess = clamp((lm_luma - amb_luma * 0.85) / max(lm_luma, 0.001), 0.0, 1.0 - shadow_floor);
                 float sun_share = sky_mask * sun_facing * excess;
                 float sun_vis = (sun_ndotl > 0.001) ? shadow_sun_factor(v_world_pos, frag_normal) : 0.0;
                 vec3 lm_ambient = lm_base * (1.0 - sun_share);
                 vec3 baked_sun = lm_base * sun_share;
                 vec3 analytic_sun = u_r11_sun_color.rgb *
                                     (sun_ref * (1.0 - shadow_floor) * sun_int * direct_scale * sky_mask * sun_ndotl);
                 vec3 sun_direct = mix(baked_sun, analytic_sun, 0.35) * sun_vis;
                 vec3 gi_fill = (u_r11_lighting.y > 0.5)
                     ? (gi_sample.rgb * (0.06 * sky_mask * gi_strength))
                     : vec3(0.0);
                 lm_base = lm_ambient + sun_direct + gi_fill;
               }
               lightmap.rgb = lm_base + local_direct;
             } else {
               vec3 sun_direct = vec3(0.0);
               if (sky_exp > 0.004 && sun_int > 0.001) {
                 float sun_ndotl = max(dot(frag_normal, -u_r11_sun_dir.xyz), 0.0);
                 if (sun_ndotl > 0.001) {
                   float sun_vis = shadow_sun_factor(v_world_pos, frag_normal);
                   float rt_gain = clamp(sun_ref * 1.25, 0.75, 1.35);
                   sun_direct = u_r11_sun_color.rgb *
                                (sun_int * rt_gain * direct_scale * sky_exp * sun_ndotl * sun_vis);
                 }
               }
               vec3 base_indirect = (u_r11_lighting.y > 0.5)
                   ? (lightmap.rgb * mix(0.24, 0.14, sky_exp))
                   : (lightmap.rgb * 0.12);
               vec3 sky_fill = u_r11_sky_ambient.rgb *
                               (0.28 * max(sky_exp, gi_sample.a * 0.45) * mix(0.45, 1.0, hemi));
               vec3 gi_indirect = (u_r11_lighting.y > 0.5)
                   ? ((gi_sample.rgb * 0.34 + sky_fill) * gi_strength)
                   : vec3(0.0);
               lightmap.rgb = base_indirect + gi_indirect + sun_direct + local_direct;
             }
             if (r11_glow_mask > 0.001) {
               lightmap.rgb = max(lightmap.rgb, vec3(r11_glow_mask));
             }
           })
    }

    GLSL(if (u_hdr_out_params.x > 0.5 && u_hdr_out_params.w < 0.5) {
      vec3 lm_s = max(lightmap.rgb, vec3(0.0));
      bvec3 lm_lo = lessThanEqual(lm_s, vec3(0.04045));
      lightmap.rgb = mix(pow((lm_s + vec3(0.055)) / 1.055, vec3(2.4)),
                         lm_s / 12.92, lm_lo);
    })

    if (pbr_mat) {
      GLSL(if (pbr_on) {
        bool scene_lin = (u_hdr_out_params.x > 0.5);
        vec3 albedo_lin = scene_lin ? max(diffuse.rgb, vec3(0.0)) : pbr_srgb_to_lin(diffuse.rgb);
        vec3 lm_lin = max((lightmap.rgb + u_add) * u_modulate, vec3(0.0));
        if (!scene_lin) lm_lin = pbr_srgb_to_lin(lm_lin);
        float pbr_sss_s = (u_r16_pbr_ext.x > 0.5) ? clamp(u_r16_mat_ext.x, 0.0, 1.0) : 0.0;
        vec3  pbr_sss_c = clamp(u_r16_mat_sss.rgb, vec3(0.0), vec3(1.0));
        float pbr_cc_s  = (u_r16_pbr_ext.y > 0.5) ? clamp(u_r16_mat_ext.y, 0.0, 1.0) : 0.0;
        float pbr_cc_r  = clamp(u_r16_mat_ext.z, 0.04, 1.0);
        float pbr_wet = 0.0;
        if (u_r16_pbr_ext.z > 0.001 && lightmap.a > 0.02 && u_r16_mat_ext.w > 0.001) {
          float sky_t = smoothstep(0.02, 0.40, lightmap.a);
          pbr_wet = clamp(sky_t * u_r16_pbr_ext.z * u_r16_mat_ext.w, 0.0, 1.0);
          albedo_lin *= mix(1.0, mix(0.58, 0.85, pbr_metal), pbr_wet);
          pbr_rough = mix(pbr_rough, min(pbr_rough, 0.14), pbr_wet);
          pbr_cc_s = max(pbr_cc_s, pbr_wet * 0.72 * (1.0 - pbr_metal * 0.5));
          pbr_cc_r = mix(pbr_cc_r, 0.06, pbr_wet);
          pbr_N = pbr_rain_ripple_normal(v_world_pos, pbr_N, pbr_ng, pbr_wet, u_r16_pbr_ext.w);
        }
        float ndv = clamp(dot(pbr_N, pbr_v), 1e-4, 1.0);
        vec3 f0 = mix(vec3(pbr_f0_dielectric), albedo_lin, pbr_metal);
        vec3 diff_col = albedo_lin * (1.0 - pbr_metal);
        vec2 dfg = texture(u_brdf_lut, vec2(ndv, pbr_rough)).rg;
        float e_ss = max(dfg.x + dfg.y, 0.05);
        float e_ms = max(1.0 - e_ss, 0.0);
        vec3 f_avg = f0 + (vec3(1.0) - f0) * (1.0 / 21.0);
        vec3 f_ms = e_ss * f_avg / max(vec3(1.0) - f_avg * e_ms, vec3(1e-4));
        vec3 k_ms = vec3(1.0) + f0 * (1.0 / e_ss - 1.0);
        vec3 ao_mb = pbr_multi_bounce_ao(pbr_ao, albedo_lin);
        float spec_ao = pbr_specular_ao(ndv, pbr_ao, pbr_rough);
        vec3 R = reflect(-pbr_v, pbr_N);
        float horiz = clamp(1.0 + dot(R, pbr_ng), 0.0, 1.0);
        horiz *= horiz;
        vec4 dlx = texture(u_deluxemap, v_lmtc);
        vec3 dom_L;
        if (dlx.a > 0.5) {
          dom_L = normalize(dlx.rgb * 2.0 - 1.0);
        } else if (u_r11_lighting.x > 0.5 && u_r11_sun_color.a > 0.001 && lightmap.a > 0.05) {
          dom_L = normalize(-u_r11_sun_dir.xyz);
        } else {
          dom_L = normalize(pbr_ng * 0.65 + vec3(0.25, 0.15, 0.70));
        }
        float ng_l = max(dot(pbr_ng, dom_L), 0.25);
        float n_l = max(dot(pbr_N, dom_L), 0.0);
        float relief = mix(1.0, clamp(n_l / ng_l, 0.35, 1.55), 0.65);
        vec3 indirect_diff = diff_col * lm_lin * ao_mb * relief * pbr_pom_shadow;
        vec3 dom_spec = lm_lin * pbr_eval_direct_spec(pbr_N, pbr_v, dom_L, f0, pbr_rough, k_ms) *
                        (1.15 * spec_ao * pbr_pom_shadow);
        vec3 direct_spec = pbr_eval_dlights_spec(pbr_N, pbr_v, f0, pbr_rough, k_ms) *
                           (u_modulate * spec_ao * pbr_pom_shadow);
        if (u_r11_lighting.x > 0.5 && u_r11_sun_color.a > 0.001 && lightmap.a > 0.004) {
          vec3 sL = normalize(-u_r11_sun_dir.xyz);
          float svis = shadow_sun_factor(v_world_pos, pbr_N);
          direct_spec += u_r11_sun_color.rgb * (u_r11_sun_color.a * lightmap.a * svis * u_modulate) *
                         pbr_eval_direct_spec(pbr_N, pbr_v, sL, f0, pbr_rough, k_ms) * spec_ao;
        }
        vec3 sky_env = pbr_sample_sky_ibl(R, pbr_rough);
        float pw = 0.0;
        vec3 probe_env = pbr_eval_probes(v_world_pos, R, pw);
        float lm_luma = max(dot(lm_lin, vec3(0.2126, 0.7152, 0.0722)), 0.02);
        vec3 env_spec = mix(sky_env * clamp(lm_luma * 1.15, 0.08, 2.0), probe_env, pw * 0.75);
        vec3 ibl_spec = env_spec * (f0 * dfg.x + vec3(dfg.y) + f_ms * e_ms) *
                        (u_r10_pbr.z * spec_ao * horiz);
        vec3 sss_add = (pbr_sss_s > 0.001)
                           ? (lm_lin * pbr_eval_sss(pbr_N, pbr_v, dom_L, albedo_lin, pbr_metal, pbr_sss_s, pbr_sss_c) * ao_mb)
                           : vec3(0.0);
        vec3 lit_lin = indirect_diff + sss_add + dom_spec + direct_spec + ibl_spec;
        if (pbr_cc_s > 0.001) {
          float fc_dom = 0.0;
          float cc_dom = pbr_eval_clearcoat_spec(pbr_N, pbr_v, dom_L, pbr_cc_s, pbr_cc_r, fc_dom);
          vec2 dfg_cc = texture(u_brdf_lut, vec2(ndv, pbr_cc_r)).rg;
          float fc_ibl = pbr_cc_s * (0.04 + 0.96 * pow(1.0 - ndv, 5.0));
          vec3 cc_env = mix(pbr_sample_sky_ibl(R, pbr_cc_r) * clamp(lm_luma * 1.15, 0.08, 2.0), probe_env, pw * 0.65);
          vec3 cc_ibl = cc_env * (0.04 * dfg_cc.x + dfg_cc.y) * (pbr_cc_s * u_r10_pbr.z * spec_ao * horiz);
          lit_lin = lit_lin * (1.0 - max(fc_dom, fc_ibl)) + lm_lin * (cc_dom * spec_ao) + cc_ibl;
        })
        if (gl_opaque_3d_ssr) {
          GLSL(if (u_r14_ssr.x > 0.5) {
            float ssr_max_r = clamp(u_r14_ssr.y, 0.05, 0.95);
            float ssr_base_w = 1.0 - smoothstep(ssr_max_r * 0.55, ssr_max_r, pbr_rough);
            float ssr_f0 = max(dot(f0, vec3(0.3333)), 0.04);
            float ssr_fres = ssr_f0 + (1.0 - ssr_f0) * pow(1.0 - ndv, 5.0);
            float ssr_cc_w = (pbr_cc_s > 0.001)
                ? (pbr_cc_s * (1.0 - smoothstep(ssr_max_r * 0.55, ssr_max_r, pbr_cc_r)) *
                   (0.04 + 0.96 * pow(1.0 - ndv, 5.0)))
                : 0.0;
            ssr_mat_weight = clamp(max(ssr_base_w * ssr_fres * (0.45 + 0.55 * pbr_metal), ssr_cc_w) * spec_ao, 0.0, 0.85);
          })
        }
        GLSL(int dbg = int(u_r10_pbr2.w + 0.5);
        if (dbg == 1)      lit_lin = albedo_lin;
        else if (dbg == 2) lit_lin = pbr_N * 0.5 + 0.5;
        else if (dbg == 3) lit_lin = vec3(pbr_rough);
        else if (dbg == 4) lit_lin = vec3(pbr_metal);
        else if (dbg == 5) lit_lin = vec3(pbr_ao);
        else if (dbg == 6) lit_lin = ibl_spec;
        diffuse.rgb = (scene_lin || dbg == 2 || dbg == 3 || dbg == 4 || dbg == 5)
                          ? lit_lin : pbr_lin_to_srgb(lit_lin);
      } else {
        diffuse.rgb *= (lightmap.rgb + u_add) * u_modulate;
      })
    } else {
      GLSL(diffuse.rgb *= (lightmap.rgb + u_add) * u_modulate;)
    }
  } else if ((bits & GLS_DYNAMIC_LIGHTS) && !(bits & GLS_TEXTURE_REPLACE)) {
    GLSL(if (u_r11_lighting.x < 0.5) {
           if (shadow_sun.y > 0.5) {
             vec4 gi_sample = r11_sample_gi_grid(v_world_pos);
             float ent_sky = clamp(gi_sample.a, 0.0, 1.0);
             float sun_ndotl = max(dot(frag_normal, -u_r11_sun_dir.xyz), 0.0);
             if (ent_sky > 0.02 && sun_ndotl > 0.01) {
               float sun_vis = shadow_sun_factor(v_world_pos, frag_normal);
               float shadow_floor = (shadow_sun.z > 0.05) ? clamp(shadow_sun.z, 0.24, 0.75) : 0.42;
               float sun_weight = smoothstep(0.02, 0.40, ent_sky) * smoothstep(0.01, 0.28, sun_ndotl) * (1.0 - shadow_floor) * 0.85;
               color.rgb *= mix(1.0 - sun_weight, 1.0, sun_vis);
             }
           }
           color.rgb += calc_dynamic_lights(frag_normal) * u_modulate;
         } else {
           vec4 gi_sample = r11_sample_gi_grid(v_world_pos);
           float ent_sky = clamp(gi_sample.a, 0.0, 1.0);
           float direct_scale = max(u_r11_lighting.w, 0.05);
           float gi_strength = max(u_r11_lighting.z, 0.0);
           float sun_int = u_r11_sun_color.a;
           float shadow_floor = (shadow_sun.z > 0.05) ? clamp(shadow_sun.z, 0.24, 0.75) : 0.42;
           float sun_ref = (shadow_sun.w > 0.05) ? clamp(shadow_sun.w, 0.25, 1.50) : 0.72;
           vec3 local_direct = calc_dynamic_lights(frag_normal) * (u_modulate * direct_scale);
           if (u_r11_lighting.x < 1.5) {
             if (sun_int > 0.001 && ent_sky > 0.02) {
               float sun_ndotl = max(dot(frag_normal, -u_r11_sun_dir.xyz), 0.0);
               float sky_mask = smoothstep(0.02, 0.45, ent_sky);
               float sun_facing = smoothstep(0.01, 0.28, sun_ndotl);
               float sun_vis = (sun_ndotl > 0.001) ? shadow_sun_factor(v_world_pos, frag_normal) : 0.0;
               float sun_share = sky_mask * sun_facing * (1.0 - shadow_floor) * 0.75;
               vec3 ent_amb = color.rgb * (1.0 - sun_share);
               vec3 analytic_sun = u_r11_sun_color.rgb *
                                   (sun_ref * (1.0 - shadow_floor) * sun_int * direct_scale * sky_mask * sun_ndotl) * u_modulate;
               vec3 ent_sun = mix(color.rgb * sun_share, analytic_sun, 0.35) * sun_vis;
               color.rgb = ent_amb + ent_sun;
             }
             color.rgb += local_direct;
           } else {
             vec3 sun_direct = vec3(0.0);
             if (ent_sky > 0.004 && sun_int > 0.001) {
               float sun_ndotl = max(dot(frag_normal, -u_r11_sun_dir.xyz), 0.0);
               if (sun_ndotl > 0.001) {
                 float sun_vis = shadow_sun_factor(v_world_pos, frag_normal);
                 float rt_gain = clamp(sun_ref * 1.05, 0.65, 1.15);
                 sun_direct = u_r11_sun_color.rgb *
                              (sun_int * rt_gain * direct_scale * ent_sky * sun_ndotl * sun_vis);
               }
             }
             vec3 gi_fill = (u_r11_lighting.y > 0.5)
                 ? ((gi_sample.rgb * 0.34 + u_r11_sky_ambient.rgb * (0.24 * ent_sky)) * gi_strength * u_modulate)
                 : vec3(0.0);
             color.rgb = color.rgb * 0.38 + gi_fill + sun_direct * u_modulate + local_direct;
           }
         })
  }

  if (bindless_world) {
    GLSL(if ((mdi_mat.flags & 2u) != 0u)
           diffuse.rgb *= u_intensity;)
  } else if (bits & GLS_INTENSITY_ENABLE)
    GLSL(diffuse.rgb *= u_intensity;)

  if (bits & GLS_DEFAULT_FLARE)
    GLSL(diffuse.rgb *= (diffuse.r + diffuse.g + diffuse.b) / 3.0;
         diffuse.rgb *= v_color.a;)

  if (bits & GLS_ITEM_COLORIZE) {
    GLSL(bool pv_lin = (u_hdr_out_params.x > 0.5);
         vec3 pv_base_srgb = pv_lin ? pow(max(diffuse.rgb, vec3(0.0)), vec3(1.0 / 2.2)) : clamp(diffuse.rgb, vec3(0.0), vec3(1.0));
         float pv_lum = dot(pv_base_srgb, vec3(0.2126, 0.7152, 0.0722));
         float pv_tone = smoothstep(0.06, 0.94, sqrt(clamp(pv_lum, 0.0, 1.0)));
         float pv_detail = mix(0.36, 1.32, pv_tone);
         float pv_spec = clamp((pv_detail - 1.06) * 0.25, 0.0, 1.0);
         vec3 pv_srgb = clamp(v_color.rgb * pv_detail + vec3(pv_spec * 0.10), vec3(0.0), vec3(1.0));
         vec3 pv_col = pv_lin ? pow(max(pv_srgb, vec3(0.0)), vec3(2.2)) : pv_srgb;
         diffuse = vec4(pv_col, diffuse.a * v_color.a);)
  } else if (gpu_item_colorize) {
    GLSL(bool pv_lin = (u_hdr_out_params.x > 0.5);
         vec3 pv_base_srgb = pv_lin ? pow(max(diffuse.rgb, vec3(0.0)), vec3(1.0 / 2.2)) : clamp(diffuse.rgb, vec3(0.0), vec3(1.0));
         float pv_lum = dot(pv_base_srgb, vec3(0.2126, 0.7152, 0.0722));
         float pv_tone = smoothstep(0.06, 0.94, sqrt(clamp(pv_lum, 0.0, 1.0)));
         float pv_detail = mix(0.36, 1.32, pv_tone);
         vec3 pv_vdir = u_vieworg.xyz - v_world_pos;
         float pv_vlen = length(pv_vdir);
         pv_vdir = (pv_vlen > 1e-5) ? (pv_vdir / pv_vlen) : vec3(0.0, 0.0, 1.0);
         vec3 pv_up_ref = (abs(pv_vdir.z) < 0.99) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
         vec3 pv_right = normalize(cross(pv_up_ref, pv_vdir));
         vec3 pv_up = cross(pv_vdir, pv_right);
         vec3 pv_key = normalize(pv_right * 0.28 + pv_up * 0.62 + pv_vdir * 0.73);
         float pv_form = mix(0.84, 1.12, 0.5 + 0.5 * dot(frag_normal, pv_key));
         float pv_shade = pv_detail * pv_form;
         float pv_spec = clamp((pv_shade - 1.06) * 0.25, 0.0, 1.0);
         vec3 pv_tinted = clamp(u_colorize.rgb * pv_shade + vec3(pv_spec * 0.10), vec3(0.0), vec3(1.0));
         float pv_w = clamp(u_colorize.a * diffuse.a, 0.0, 1.0);
         vec3 pv_albedo_srgb = mix(pv_base_srgb, pv_tinted, pv_w);
         vec3 pv_albedo = pv_lin ? pow(max(pv_albedo_srgb, vec3(0.0)), vec3(2.2)) : pv_albedo_srgb;
         vec3 pv_raw_l = max(color.rgb, vec3(0.0));
         float pv_luma = dot(pv_raw_l, vec3(0.2126, 0.7152, 0.0722));
         vec3 pv_neut_l = mix(pv_raw_l, vec3(pv_luma), 0.65 * pv_w);
         float pv_floor = pv_lin ? 0.172 : 0.45;
         vec3 pv_eff_l = mix(pv_raw_l, max(pv_neut_l, vec3(pv_floor)), pv_w);
         pv_eff_l = mix(pv_eff_l, pv_eff_l / (vec3(1.0) + max(pv_eff_l - vec3(1.25), vec3(0.0)) * 0.45), pv_w);
         diffuse.rgb = pv_albedo * pv_eff_l;
         diffuse.a *= color.a;)
  } else if (!(bits & GLS_TEXTURE_REPLACE)) {
    if (!(bits & GLS_ITEM_COLORIZE_BASE)) {
      if (pbr_mat && (bits & GLS_MESH_ANY)) {
        GLSL(if (pbr_on) {
          bool scene_lin = (u_hdr_out_params.x > 0.5);
          vec3 albedo_lin = scene_lin ? max(diffuse.rgb, vec3(0.0)) : pbr_srgb_to_lin(diffuse.rgb);
          vec3 irr_lin = scene_lin ? max(color.rgb, vec3(0.0)) : pbr_srgb_to_lin(max(color.rgb, vec3(0.0)));
          float pbr_sss_s = (u_r16_pbr_ext.x > 0.5) ? clamp(u_r16_mat_ext.x, 0.0, 1.0) : 0.0;
          vec3  pbr_sss_c = clamp(u_r16_mat_sss.rgb, vec3(0.0), vec3(1.0));
          float pbr_cc_s  = (u_r16_pbr_ext.y > 0.5) ? clamp(u_r16_mat_ext.y, 0.0, 1.0) : 0.0;
          float pbr_cc_r  = clamp(u_r16_mat_ext.z, 0.04, 1.0);
          if (u_r16_pbr_ext.z > 0.001 && u_r16_mat_ext.w > 0.001) {
            float ent_sky_w = clamp(r11_sample_gi_grid(v_world_pos).a, 0.0, 1.0);
            if (ent_sky_w > 0.02) {
              float pw_e = clamp(smoothstep(0.02, 0.40, ent_sky_w) * u_r16_pbr_ext.z * u_r16_mat_ext.w, 0.0, 1.0);
              albedo_lin *= mix(1.0, mix(0.62, 0.88, pbr_metal), pw_e);
              pbr_rough = mix(pbr_rough, min(pbr_rough, 0.16), pw_e);
              pbr_cc_s = max(pbr_cc_s, pw_e * 0.65 * (1.0 - pbr_metal * 0.5));
              pbr_cc_r = mix(pbr_cc_r, 0.07, pw_e);
            }
          }
          float ndv = clamp(dot(pbr_N, pbr_v), 1e-4, 1.0);
          vec3 f0 = mix(vec3(pbr_f0_dielectric), albedo_lin, pbr_metal);
          vec3 diff_col = albedo_lin * (1.0 - pbr_metal);
          vec2 dfg = texture(u_brdf_lut, vec2(ndv, pbr_rough)).rg;
          float e_ss = max(dfg.x + dfg.y, 0.05);
          float e_ms = max(1.0 - e_ss, 0.0);
          vec3 f_avg = f0 + (vec3(1.0) - f0) * (1.0 / 21.0);
          vec3 f_ms = e_ss * f_avg / max(vec3(1.0) - f_avg * e_ms, vec3(1e-4));
          vec3 k_ms = vec3(1.0) + f0 * (1.0 / e_ss - 1.0);
          vec3 ao_mb = pbr_multi_bounce_ao(pbr_ao, albedo_lin);
          float spec_ao = pbr_specular_ao(ndv, pbr_ao, pbr_rough);
          vec3 R = reflect(-pbr_v, pbr_N);
          float horiz = clamp(1.0 + dot(R, pbr_ng), 0.0, 1.0);
          horiz *= horiz;
          vec3 key_L = (u_r11_lighting.x > 0.5 && u_r11_sun_color.a > 0.001)
                           ? normalize(-u_r11_sun_dir.xyz)
                           : normalize(vec3(0.35, 0.25, 0.90));
          float relief = mix(1.0, clamp(max(dot(pbr_N, key_L), 0.0) / max(dot(pbr_ng, key_L), 0.25), 0.45, 1.5), 0.55);
          vec3 direct_spec = pbr_eval_dlights_spec(pbr_N, pbr_v, f0, pbr_rough, k_ms) * (u_modulate * spec_ao)
                           + irr_lin * pbr_eval_direct_spec(pbr_N, pbr_v, key_L, f0, pbr_rough, k_ms) * (0.95 * spec_ao);
          vec3 sky_env = pbr_sample_sky_ibl(R, pbr_rough);
          float pw = 0.0;
          vec3 probe_env = pbr_eval_probes(v_world_pos, R, pw);
          float irr_luma = max(dot(irr_lin, vec3(0.2126, 0.7152, 0.0722)), 0.05);
          vec3 env_spec = mix(sky_env * clamp(irr_luma * 1.1, 0.1, 2.0), probe_env, pw * 0.70);
          vec3 ibl_spec = env_spec * (f0 * dfg.x + vec3(dfg.y) + f_ms * e_ms) *
                          (u_r10_pbr.z * spec_ao * horiz);
          vec3 sss_add = (pbr_sss_s > 0.001)
                             ? (irr_lin * pbr_eval_sss(pbr_N, pbr_v, key_L, albedo_lin, pbr_metal, pbr_sss_s, pbr_sss_c) * ao_mb)
                             : vec3(0.0);
          vec3 lit_lin = diff_col * irr_lin * ao_mb * relief + sss_add + direct_spec + ibl_spec;
          if (pbr_cc_s > 0.001) {
            float fc_k = 0.0;
            float cc_k = pbr_eval_clearcoat_spec(pbr_N, pbr_v, key_L, pbr_cc_s, pbr_cc_r, fc_k);
            vec2 dfg_cc = texture(u_brdf_lut, vec2(ndv, pbr_cc_r)).rg;
            float fc_ibl = pbr_cc_s * (0.04 + 0.96 * pow(1.0 - ndv, 5.0));
            vec3 cc_env = mix(pbr_sample_sky_ibl(R, pbr_cc_r) * clamp(irr_luma * 1.1, 0.1, 2.0), probe_env, pw * 0.65);
            vec3 cc_ibl = cc_env * (0.04 * dfg_cc.x + dfg_cc.y) * (pbr_cc_s * u_r10_pbr.z * spec_ao * horiz);
            lit_lin = lit_lin * (1.0 - max(fc_k, fc_ibl)) + irr_lin * (cc_k * spec_ao) + cc_ibl;
          })
          if (gl_opaque_3d_ssr) {
            GLSL(if (u_r14_ssr.x > 0.5) {
              float ssr_max_r = clamp(u_r14_ssr.y, 0.05, 0.95);
              float ssr_base_w = 1.0 - smoothstep(ssr_max_r * 0.55, ssr_max_r, pbr_rough);
              float ssr_f0 = max(dot(f0, vec3(0.3333)), 0.04);
              float ssr_fres = ssr_f0 + (1.0 - ssr_f0) * pow(1.0 - ndv, 5.0);
              float ssr_cc_w = (pbr_cc_s > 0.001)
                  ? (pbr_cc_s * (1.0 - smoothstep(ssr_max_r * 0.55, ssr_max_r, pbr_cc_r)) *
                     (0.04 + 0.96 * pow(1.0 - ndv, 5.0)))
                  : 0.0;
              ssr_mat_weight = clamp(max(ssr_base_w * ssr_fres * (0.45 + 0.55 * pbr_metal), ssr_cc_w) * spec_ao, 0.0, 0.85);
            })
          }
          GLSL(int dbg = int(u_r10_pbr2.w + 0.5);
          if (dbg == 1)      lit_lin = albedo_lin;
          else if (dbg == 2) lit_lin = pbr_N * 0.5 + 0.5;
          else if (dbg == 3) lit_lin = vec3(pbr_rough);
          else if (dbg == 4) lit_lin = vec3(pbr_metal);
          else if (dbg == 5) lit_lin = vec3(pbr_ao);
          else if (dbg == 6) lit_lin = ibl_spec;
          diffuse.rgb = (scene_lin || dbg == 2 || dbg == 3 || dbg == 4 || dbg == 5)
                            ? lit_lin : pbr_lin_to_srgb(lit_lin);
          diffuse.a *= color.a;
        } else {
          diffuse *= color;
        })
      } else {
        GLSL(diffuse *= color;)
      }
    }
  }

  if (bits & GLS_MESH_ANY) {
    GLSL(if (u_hdr_out_params2.w >= 1.5) {
      float cel_steps = clamp(u_hdr_out_params2.w, 2.0, 8.0);
      float cel_luma = max(dot(diffuse.rgb, vec3(0.2126, 0.7152, 0.0722)), 1e-4);
      float cel_q = (floor(cel_luma * cel_steps + 0.35) + 0.15) / cel_steps;
      diffuse.rgb *= clamp(cel_q / cel_luma, 0.25, 2.0);
    })
  }

  if (warp_world_fs) {
    GLSL(vec3 liq_surf_col = max(diffuse.rgb, vec3(0.004));
         float liq_luma = max(dot(liq_surf_col, vec3(0.2126, 0.7152, 0.0722)), 0.015);
         vec3 liq_V = normalize(u_vieworg.xyz - v_world_pos);
         vec3 liq_Nf = (dot(liq_N, liq_V) >= 0.0) ? liq_N : -liq_N;
         float liq_ndv = clamp(dot(liq_Nf, liq_V), 0.001, 1.0);
         bool liq_exit_to_air = (u_fx_params.z > 0.5) || (liq_ng.z < -0.25 && liq_V.z < 0.0);
         bool liq_is_lin = (u_hdr_out_params.x > 0.5);
         vec3 liq_surf_add = vec3(0.0);
         vec3 liq_env_col = vec3(0.0);
         float liq_planar_w = 0.0;
         vec3 liq_planar_col = vec3(0.0);
         vec3 liq_bloom_emit = vec3(0.0);
         float liq_rough = (liq_kind == 1) ? 0.16 : ((liq_kind == 3) ? 0.06 : ((liq_kind == 4) ? 0.04 : 0.055));
         float liq_f0 = (liq_kind == 1) ? 0.032 : ((liq_kind == 3) ? 0.026 : ((liq_kind == 2) ? 0.04 : 0.02));
         float liq_fresnel = (liq_qual > 0.5) ? liq_env_fresnel(liq_f0, liq_rough, liq_ndv) : 0.0;
         float liq_lava_crust = 0.0;
         vec3 liq_lava_color = diffuse.rgb;
         if (liq_qual > 0.5) {
           /* 1. Real Environment IBL: box-parallax reflection probes + skybox GGX IBL */
           vec3 liq_R = reflect(-liq_V, liq_Nf);
           if (!liq_exit_to_air && liq_R.z < 0.02 && abs(liq_ng.z) > 0.70) {
             liq_R = normalize(vec3(liq_R.xy, max(liq_R.z, 0.02)));
           }
           float liq_pw = 0.0;
           vec3 probe_env = pbr_eval_probes(v_world_pos, liq_R, liq_pw);
           vec3 sky_env = pbr_sample_sky_ibl(liq_R, liq_rough);
           float sky_lum = dot(sky_env, vec3(0.2126, 0.7152, 0.0722));
           float probe_lum = dot(probe_env, vec3(0.2126, 0.7152, 0.0722));
           /* Scale sky IBL by local lighting in indoor rooms so dark canals stay dark & glassy */
           float indoor_scale = clamp(liq_luma * 0.85, 0.05, 0.65);
           vec3 scaled_sky = sky_env * indoor_scale;
           if (!liq_is_lin) {
             scaled_sky = pbr_lin_to_srgb(max(scaled_sky, vec3(0.0)));
             probe_env = pbr_lin_to_srgb(max(probe_env, vec3(0.0)));
           }
           liq_env_col = mix(scaled_sky, probe_env, liq_pw * ((probe_lum > 0.005) ? 0.78 : 0.0));
           if (sky_lum < 0.001 && liq_pw < 0.01) {
             liq_env_col = liq_surf_col * 0.25;
           }

           /* 2. Lava dual-phase Vlachos flow mapping + volcanic basalt crust PBR vs molten fissures */
           if (liq_kind == 2) {
             vec2 luv = liq_uv_world * (1.0 / 96.0);
             vec2 fdir2 = vec2(dot(liq_flow_dir, liq_T), dot(liq_flow_dir, liq_B));
             if (!liq_is_flowing) fdir2 = vec2(0.35, 0.20);
             float flow_t = u_liquid_wave.x * 0.20 * max(u_liquid_wave.w, 0.25);
             vec4 lava_c;
             vec3 base_lava = diffuse.rgb;
             if (liq_qual >= 1.5) {
               float p0 = fract(flow_t);
               float p1 = fract(flow_t + 0.5);
               float bw = abs(2.0 * p0 - 1.0);)
    if (qglTexImage3D) {
      GLSL(    vec4 c_flow = texture(u_liquid_atlas, vec3(luv * 0.5 + vec2(flow_t * 0.05, -flow_t * 0.04), 3.0));
               vec2 curl_f = (c_flow.rg * 2.0 - 1.0) * 0.45 + fdir2 * 0.55;
               vec2 uv_a = tc_base - curl_f * ((p0 - 0.5) * 0.24);
               vec2 uv_b = tc_base - curl_f * ((p1 - 0.5) * 0.24);
               base_lava = mix(texture(u_texture, uv_a).rgb, texture(u_texture, uv_b).rgb, bw);
               vec4 ca = texture(u_liquid_atlas, vec3(luv - curl_f * ((p0 - 0.5) * 0.32), 3.0));
               vec4 cb = texture(u_liquid_atlas, vec3(luv - curl_f * ((p1 - 0.5) * 0.32), 3.0));
               lava_c = mix(ca, cb, bw);)
    } else {
      GLSL(    lava_c = vec4(0.5, 0.5, 0.55, 0.5);)
    }
    GLSL(    } else {)
    if (qglTexImage3D) {
      GLSL(    lava_c = texture(u_liquid_atlas, vec3(luv + fdir2 * (flow_t * 0.25), 3.0));)
    } else {
      GLSL(    lava_c = vec4(0.5, 0.5, 0.55, 0.5);)
    }
    GLSL(    }
             vec2 crust_nxy = (lava_c.rg * 2.0 - 1.0) * 0.62;
             liq_N = normalize(liq_ng + (liq_T * crust_nxy.x + liq_B * crust_nxy.y) + liq_wave_grad * 0.16);
             liq_Nf = (dot(liq_N, liq_V) >= 0.0) ? liq_N : -liq_N;
             liq_ndv = clamp(dot(liq_Nf, liq_V), 0.001, 1.0);
             vec3 base_srgb = liq_is_lin ? pbr_lin_to_srgb(max(base_lava, vec3(0.0))) : clamp(base_lava, vec3(0.0), vec3(1.0));
             float tex_heat = clamp(dot(base_srgb, vec3(0.64, 0.28, 0.08)) * 1.20, 0.0, 1.0);
             float plate_mask = lava_c.b;
             float heat_noise = lava_c.a;
             float pulse = 0.5 + 0.5 * sin(u_liquid_wave.x * 1.15 + heat_noise * 6.2831853 + liq_wave_h * 2.0);
             float fissure = clamp(tex_heat * 1.04 + (1.0 - plate_mask) * 0.28 + (pulse - 0.5) * 0.16 + liq_wave_h * 0.08 - 0.22, 0.0, 1.0);
             float molten = smoothstep(0.10, 0.82, fissure);
             float hot_vein = smoothstep(0.60, 0.96, fissure) * (0.50 + 0.50 * (1.0 - plate_mask));
             liq_lava_crust = 1.0 - molten;
             vec3 warm_env = liq_env_col * vec3(1.0, 0.45, 0.20);
             vec3 basalt_albedo = base_lava * (liq_is_lin ? vec3(0.14, 0.042, 0.014) : vec3(0.20, 0.085, 0.042))
                                + (liq_is_lin ? vec3(0.010, 0.0018, 0.0005) : vec3(0.055, 0.014, 0.006));
             float crust_fres = liq_env_fresnel(0.035, 0.78, liq_ndv);
             vec3 crust_col = basalt_albedo * (0.55 + 0.45 * max(liq_Nf.z, 0.0)) + warm_env * (crust_fres * 0.10);
             vec3 deep_magma = liq_is_lin ? vec3(0.76, 0.052, 0.003) : vec3(0.86, 0.18, 0.024);
             vec3 bright_magma = liq_is_lin ? vec3(1.70, 0.28, 0.015) : vec3(1.20, 0.46, 0.068);
             vec3 vein_core = liq_is_lin ? vec3(2.20, 0.50, 0.038) : vec3(1.40, 0.65, 0.13);
             vec3 base_tint = mix(vec3(1.0), clamp(base_lava * (liq_is_lin ? 1.90 : 1.38), vec3(0.42, 0.10, 0.025), vec3(1.48, 1.15, 0.88)), 0.62);
             vec3 molten_col = mix(deep_magma, bright_magma, pow(molten, 1.30)) * base_tint + vein_core * (hot_vein * 0.45);
             liq_lava_color = mix(crust_col, molten_col, molten);
             liq_bloom_emit = molten_col * (smoothstep(0.48, 0.95, molten) * 0.50 + hot_vein * 0.34);
             liq_rough = mix(0.32, 0.82, liq_lava_crust);
           }

           /* 3. Direct GGX microfacet specular (Medium+): sun (shadowed via CSM) + dynamic lights */
           if (liq_qual >= 1.5) {
             float ggx_rough = (liq_kind == 2) ? mix(0.28, 0.55, liq_lava_crust) : max(liq_rough, 0.04);
             if (u_r11_sun_color.a > 0.001) {
               vec3 sun_L = normalize(-u_r11_sun_dir.xyz);
               float sun_vis = 1.0;)
    if (bits & GLS_DYNAMIC_LIGHTS) {
      GLSL(    if (shadow_sun.y > 0.5) {
                 sun_vis = shadow_sun_factor(v_world_pos, liq_Nf);
               })
    }
    GLSL(      float sun_sp = liq_ggx_spec(liq_Nf, liq_V, sun_L, ggx_rough, liq_f0);
               vec3 sun_rad = u_r11_sun_color.rgb * clamp(u_r11_sun_color.a, 0.25, 3.0);
               liq_surf_add += sun_rad * (sun_sp * sun_vis);
             } else if (!liq_exit_to_air && liq_kind != 2) {
               vec3 key_L = normalize(vec3(0.18, 0.14, 0.97));
               float key_sp = liq_ggx_spec(liq_Nf, liq_V, key_L, max(liq_rough, 0.065), liq_f0);
               liq_surf_add += (liq_surf_col * 0.85 + liq_env_col * 0.35) * (key_sp * 0.42);
             }
           })
    if (bits & GLS_DYNAMIC_LIGHTS) {
      GLSL(if (liq_qual >= 1.5 && num_dlights > 0) {
             float dl_rough = (liq_kind == 2) ? mix(0.30, 0.58, liq_lava_crust) : max(liq_rough, 0.05);)
      if ((bits & GLS_CLUSTERED_LIGHTS) && (gl_config.caps & QGL_CAP_SHADER_STORAGE)) {
        GLSL(int tx = clamp(int((gl_FragCoord.x - cluster_viewport.x) * cluster_viewport.z * 16.0), 0, 15);
             int ty = clamp(int((gl_FragCoord.y - cluster_viewport.y) * cluster_viewport.w * 8.0), 0, 7);
             float c_depth = 1.0 / max(gl_FragCoord.w, 1e-6);
             int tz = clamp(int(floor(log2(max(c_depth, cluster_depth.x)) * cluster_depth.z + cluster_depth.w)), 0, 23);
             int base = (tx + ty * 16 + tz * 128) * 2;
             uvec4 m0 = b_light_clusters[base];
             uvec4 m1 = b_light_clusters[base + 1];
             int dl_iters = 0;
             while ((m0.x | m0.y | m0.z | m0.w | m1.x | m1.y | m1.z | m1.w) != 0u && dl_iters < 16) {
               int idx;
               if (m0.x != 0u)      { idx =       findLSB(m0.x); m0.x &= m0.x - 1u; }
               else if (m0.y != 0u) { idx =  32 + findLSB(m0.y); m0.y &= m0.y - 1u; }
               else if (m0.z != 0u) { idx =  64 + findLSB(m0.z); m0.z &= m0.z - 1u; }
               else if (m0.w != 0u) { idx =  96 + findLSB(m0.w); m0.w &= m0.w - 1u; }
               else if (m1.x != 0u) { idx = 128 + findLSB(m1.x); m1.x &= m1.x - 1u; }
               else if (m1.y != 0u) { idx = 160 + findLSB(m1.y); m1.y &= m1.y - 1u; }
               else if (m1.z != 0u) { idx = 192 + findLSB(m1.z); m1.z &= m1.z - 1u; }
               else                 { idx = 224 + findLSB(m1.w); m1.w &= m1.w - 1u; }
               dl_iters++;
               dlight_t dl = b_light_records[idx];
               vec3 ld = dl.position - v_world_pos;
               float lr = max(dl.radius, 1.0);
               float d2 = dot(ld, ld);
               if (d2 >= lr * lr || dl.color.r < 0.0) continue;
               float dist = sqrt(d2);
               float att = pow(max(1.0 - dist / lr, 0.0), 1.85);
               vec3 L = ld / max(dist, 1e-4);
               float sp = liq_ggx_spec(liq_Nf, liq_V, L, dl_rough, liq_f0);
               float vis = shadow_factor_for_light(dl, v_world_pos, liq_Nf);
               liq_surf_add += (dl.color.rgb * dl.color.a) * (sp * att * vis * 1.15);
             })
      } else {
        GLSL(int dl_n = min(num_dlights, 16);
             for (int di = 0; di < dl_n; ++di) {
               dlight_t dl = dlights[di];
               vec3 ld = dl.position - v_world_pos;
               float lr = max(dl.radius, 1.0);
               float d2 = dot(ld, ld);
               if (d2 >= lr * lr || dl.color.r < 0.0) continue;
               float dist = sqrt(d2);
               float att = pow(max(1.0 - dist / lr, 0.0), 1.85);
               vec3 L = ld / max(dist, 1e-4);
               float sp = liq_ggx_spec(liq_Nf, liq_V, L, dl_rough, liq_f0);
               float vis = shadow_factor_for_light(dl, v_world_pos, liq_Nf);
               liq_surf_add += (dl.color.rgb * dl.color.a) * (sp * att * vis * 1.15);
             })
      }
      GLSL(})
    }
    GLSL(})
  }

  if (ext_bits & GLSEXT_DEPTH_FADE) {
    GLSL(if (u_present_fx.w > 0.0001) {
      vec2 df_uv = gl_FragCoord.xy * u_crt_texel.xy;
      float z_near = max(u_present_fx3.w, 0.5);
      float z_far = max(u_dof_screen.w, z_near + 16.0);
      float scene_d = linearize_depth(z_near, z_far, texture(u_scene_depth, df_uv).r) * z_far;
      float part_d = linearize_depth(z_near, z_far, gl_FragCoord.z) * z_far;
      float fade = clamp((scene_d - part_d) * u_present_fx.w, 0.0, 1.0);
      diffuse.a *= fade;)
    if (bits & GLS_BLEND_ADD)
      GLSL(diffuse.rgb *= fade;)
    GLSL(})
  }

  if (!(bits & GLS_LIGHTMAP_ENABLE) && (bits & GLS_GLOWMAP_ENABLE)) {
    GLSL(vec4 glowmap = texture(u_glowmap, tc);)
    if (bits & GLS_INTENSITY_ENABLE)
      GLSL(diffuse.rgb += glowmap.rgb * u_intensity2;)
    else
      GLSL(diffuse.rgb += glowmap.rgb;)

    if (bits & GLS_BLOOM_GENERATE) {
      GLSL(bloom.rgb = glowmap.rgb;)
      if (bits & GLS_INTENSITY_ENABLE)
        GLSL(bloom.rgb *= u_intensity2;)
    }
  }

  if (bits & GLS_RIMLIGHT) {
    GLSL(vec3 view_dir = normalize(u_vieworg.xyz - v_world_pos);
         float rim = 1.0 - max(dot(frag_normal, view_dir), 0.0);
         rim *= rim;
         diffuse = vec4(v_color.rgb * rim, v_color.a * rim);)
  }

  if (player_outline) {
    GLSL(vec3 ol_col = v_color.rgb;
         if (u_hdr_out_params.x > 0.5) {
           vec3 ol_s = max(ol_col, vec3(0.0));
           bvec3 ol_lo = lessThanEqual(ol_s, vec3(0.04045));
           ol_col = mix(pow((ol_s + vec3(0.055)) / 1.055, vec3(2.4)), ol_s / 12.92, ol_lo);
         }
         diffuse = vec4(ol_col, v_color.a);)
  } else if (player_rim) {
    GLSL(if (u_colorize.a > 0.001) {
           vec3 rim_v = normalize(u_vieworg.xyz - v_world_pos);
           float rim_ndv = clamp(abs(dot(frag_normal, rim_v)), 0.0, 1.0);
           float rim_pow = max(pad_1, 0.25);
           float rim_flr = clamp(pad_2, 0.0, 1.0);
           float rim_fres = mix(rim_flr, 1.0, pow(1.0 - rim_ndv, rim_pow));
           float rim_w = clamp(rim_fres * u_colorize.a, 0.0, 1.0);
           vec3 rim_col = u_colorize.rgb;
           if (u_hdr_out_params.x > 0.5) {
             vec3 rim_s = max(rim_col, vec3(0.0));
             bvec3 rim_lo = lessThanEqual(rim_s, vec3(0.04045));
             rim_col = mix(pow((rim_s + vec3(0.055)) / 1.055, vec3(2.4)), rim_s / 12.92, rim_lo);
           }
           diffuse.rgb = mix(diffuse.rgb, rim_col, 0.72 * rim_w) + rim_col * (0.45 * rim_w);)
    if (bits & GLS_BLOOM_GENERATE) {
      GLSL(bloom.rgb += rim_col * (0.30 * rim_w);)
    }
    GLSL(})
  }

  if (bits & GLS_CAUSTICS_ENABLE) {
    if (!(bits & GLS_WARP_ENABLE) && qglTexImage3D) {
      GLSL(if (u_fx_params.x > 0.001) {
        vec3 c_L = (u_r11_sun_color.a > 0.001) ? normalize(-u_r11_sun_dir.xyz) : normalize(vec3(0.22, 0.18, 0.96));
        float c_ndl = pow(max(dot(frag_normal, c_L), 0.0), 0.85);
        float c_dist = length(u_vieworg.xyz - v_world_pos);
        float c_fade = 1.0 - smoothstep(420.0, 1180.0, c_dist);
        if (c_ndl * c_fade > 0.002) {
          vec3 c_ref = (abs(c_L.z) < 0.95) ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
          vec3 c_x = normalize(cross(c_ref, c_L));
          vec3 c_y = cross(c_L, c_x);
          vec2 cuv = vec2(dot(v_world_pos, c_x), dot(v_world_pos, c_y)) * 0.0085;
          vec2 dw1 = texture(u_caustic_atlas, vec3(cuv * 0.65 + vec2(u_time * 0.032, -u_time * 0.024), 2.0)).ba * 2.0 - 1.0;
          vec2 dw2 = texture(u_caustic_atlas, vec3(cuv * 1.15 + vec2(-u_time * 0.028, u_time * 0.036), 2.0)).ba * 2.0 - 1.0;
          vec2 u1 = cuv + dw1 * 0.075 + vec2(u_time * 0.045, u_time * 0.026);
          vec2 u2 = mat2(0.83147, 0.55557, -0.55557, 0.83147) * (cuv * 1.38) + dw2 * 0.065 + vec2(-u_time * 0.038, u_time * 0.042);
          float cr = texture(u_caustic_atlas, vec3(u1 + vec2(0.006, 0.0), 2.0)).r +
                     texture(u_caustic_atlas, vec3(u2 - vec2(0.005, 0.0), 2.0)).r;
          float cg = texture(u_caustic_atlas, vec3(u1, 2.0)).r +
                     texture(u_caustic_atlas, vec3(u2, 2.0)).r;
          float cb = texture(u_caustic_atlas, vec3(u1 - vec2(0.006, 0.0), 2.0)).r +
                     texture(u_caustic_atlas, vec3(u2 + vec2(0.005, 0.0), 2.0)).r;
          vec3 cpat = pow(clamp(vec3(cr, cg, cb) * 0.62, 0.0, 1.5), vec3(1.45));
          diffuse.rgb += diffuse.rgb * cpat * vec3(0.76, 0.94, 1.0) * (u_fx_params.x * 0.82 * c_ndl * c_fade);
        }
      })
    } else {
      GLSL(if (u_fx_params.x > 0.001) {
        vec2 cp = v_world_pos.xy * 0.036 + vec2(v_world_pos.z * 0.014, -v_world_pos.z * 0.011);
        float ct = u_time * 1.25;
        float a1 = sin(cp.x * 2.1 + ct + sin(cp.y * 1.7 - ct * 0.72));
        float b1 = cos(cp.y * 2.3 - ct * 0.81 + cos(cp.x * 1.9 + ct * 0.63));
        float cval = pow(clamp(1.0 - abs(a1 * 0.62 + b1 * 0.38), 0.0, 1.0), 4.0);
        float up_w = mix(0.40, 1.0, smoothstep(-0.25, 0.85, frag_normal.z));
        float dist_fade = clamp(1.0 - length(u_vieworg.xyz - v_world_pos) * (1.0 / 1200.0), 0.18, 1.0);
        diffuse.rgb += diffuse.rgb * vec3(cval) * vec3(0.76, 0.94, 1.0) * (u_fx_params.x * 0.85 * up_w * dist_fade);
      })
    }
  }

  if (bits & GLS_REFLECT_ENABLE) {
    GLSL(if (abs(u_fx_params.y) > 0.001) {
      vec4 rclip = m_reflect_vp * vec4(v_world_pos, 1.0);
      if (rclip.w > 0.001) {
        vec2 ruv = (rclip.xy / rclip.w) * 0.5 + 0.5;
        if (u_fx_params.y > 0.0) {
          vec2 ripple = vec2(sin(v_world_pos.y * 0.045 + u_time * 2.2),
                             cos(v_world_pos.x * 0.045 - u_time * 1.9)) * 0.012;
          vec3 vdir = normalize(u_vieworg.xyz - v_world_pos);
          float ndv = clamp(abs(dot(frag_normal, vdir)), 0.0, 1.0);)
        if (warp_world_fs) {
          GLSL(if (!liq_exit_to_air && liq_kind != 2 && liq_ng.z > 0.75 &&
                   abs(v_world_pos.z - u_fx_params.w) < 8.0) {
                 ripple = vec2(dot(liq_wave_grad, u_liquid_view_right.xyz),
                               dot(liq_wave_grad, u_liquid_view_up.xyz)) * (0.028 * liq_dist_fade);
                 ruv = clamp(ruv + ripple, vec2(0.004), vec2(0.996));
                 vec2 edge_p = min(ruv, vec2(1.0) - ruv);
                 liq_planar_col = texture(u_reflect, ruv).rgb;
                 liq_planar_w = smoothstep(0.004, 0.05, min(edge_p.x, edge_p.y)) * clamp(u_fx_params.y, 0.0, 1.0) * ((liq_kind == 1) ? 0.28 : 1.0);
               })
        } else {
          GLSL(ruv = clamp(ruv + ripple, vec2(0.004), vec2(0.996));
               vec3 refl = texture(u_reflect, ruv).rgb;
               float fresnel = mix(0.14, 0.82, pow(1.0 - ndv, 3.5)) * clamp(u_fx_params.y, 0.0, 1.0);
               diffuse.rgb = mix(diffuse.rgb, refl, fresnel);)
        }
        GLSL(} else {
          ruv = clamp(ruv, vec2(0.002), vec2(0.998));
          vec3 refl = texture(u_reflect, ruv).rgb;
          diffuse.rgb = mix(diffuse.rgb, refl, clamp(-u_fx_params.y, 0.0, 1.0));
        }
      }
    })
  }

  if (bits & GLS_BLOOM_GENERATE) {
    if (bits & GLS_BLOOM_SHELL)
      GLSL(bloom = diffuse;)
    else
      GLSL(bloom.a = diffuse.a;)
  }

  if (bits & (GLS_FOG_GLOBAL | GLS_FOG_HEIGHT)) {
    // Q2RE (GLS_FOG_RADIAL) attenuates by Euclidean eye distance; the
    // classic q2repro path keeps planar view depth.
    if (bits & GLS_FOG_RADIAL)
      GLSL(float frag_depth = length(v_world_pos - u_vieworg.xyz);)
    else
      GLSL(float frag_depth = gl_FragCoord.z / gl_FragCoord.w;)
  }

  if (warp_world_fs) {
    GLSL(float liq_fog_atten = 1.0;
         vec3 liq_fog_inscatter = vec3(0.0);)
  }

  if (bits & GLS_FOG_GLOBAL) {
    GLSL({
      float d = u_fog_color.a * frag_depth;
      float fog = 1.0 - exp(-(d * d));)
    if (player_outline) {
      GLSL(diffuse.a *= 1.0 - fog;)
    } else if (bits & GLS_BLEND_ADD) {
      GLSL(diffuse.rgb *= 1.0 - fog;)
    } else if (bits & GLS_BLEND_PREMUL) {
      GLSL(diffuse.rgb = diffuse.rgb * (1.0 - fog) + u_fog_color.rgb * (fog * diffuse.a);)
    } else {
      GLSL(diffuse.rgb = mix(diffuse.rgb, u_fog_color.rgb, fog);)
    }

    if (warp_world_fs) {
      GLSL(liq_fog_inscatter = liq_fog_inscatter * (1.0 - fog) + u_fog_color.rgb * fog;
           liq_fog_atten *= (1.0 - fog);)
    }

    if (bits & GLS_BLOOM_GENERATE)
      GLSL(bloom.rgb *= 1.0 - fog;)

    GLSL(
    })
  }

  if (bits & GLS_FOG_HEIGHT)
    write_height_fog(buf, bits, warp_world_fs, player_outline);

  if (bits & GLS_FOG_SKY)
    GLSL(diffuse.rgb = mix(diffuse.rgb, u_fog_color.rgb, u_fog_sky_factor);)

  if ((ext_bits & GLSEXT_VOLUMETRIC_FOG) && qglTexImage3D) {
    GLSL(if (u_r12_vol.x > 1.5 && u_r12_vol.y < 0.5) {
      vec2 v_uv = clamp(gl_FragCoord.xy * u_crt_texel.xy, vec2(0.001), vec2(0.999));
      float v_zn = max(u_present_fx3.w, 0.5);
      float v_zf = max(u_dof_screen.w, v_zn + 16.0);
      float v_lin = linearize_depth(v_zn, v_zf, gl_FragCoord.z) * v_zf;
      float v_slice = clamp(log2(max(v_lin, u_r12_vol.z)) * u_r12_vol2.x + u_r12_vol2.y, 0.0, 1.0);
      vec4 vol = texture(u_volumetric_3d, vec3(v_uv, v_slice));
      float vol_t = clamp(vol.a, 0.0, 1.0);
      vec3 vol_s = max(vol.rgb, vec3(0.0));
      if (u_r12_vol2.w < 0.0 && u_r12_vol2.z > 1e-6 && v_lin > u_r12_vol.w) {
        float extra_t = exp(-u_r12_vol2.z * (v_lin - u_r12_vol.w));
        vol_s += vol_t * (1.0 - extra_t) * u_fog_color.rgb;
        vol_t *= extra_t;
      })
    if (player_outline) {
      GLSL(diffuse.a *= vol_t;)
    } else if (bits & GLS_BLEND_ADD) {
      /* Additive effects scale by transmittance only so they never brighten in fog */
      GLSL(diffuse.rgb *= vol_t;)
    } else if (bits & GLS_BLEND_PREMUL) {
      GLSL(diffuse.rgb = diffuse.rgb * vol_t + vol_s * diffuse.a;)
    } else {
      GLSL(diffuse.rgb = diffuse.rgb * vol_t + vol_s;)
    }
    if (warp_world_fs) {
      GLSL(liq_fog_inscatter = liq_fog_inscatter * vol_t + vol_s;
           liq_fog_atten *= vol_t;)
    }
    if (bits & GLS_BLOOM_GENERATE) {
      GLSL(bloom.rgb *= vol_t;)
    }
    GLSL(})
  }
if ((bits & GLS_REFRACT_ENABLE) && warp_world_fs) {
  GLSL(if (u_liquid_wave.y > 0.0 && liq_qual > 0.5) {
    vec2 base_tc = clamp(gl_FragCoord.xy * u_crt_texel.xy,
                         u_liquid_bounds.xy, u_liquid_bounds.zw);
    float z_near = max(u_ripple_params[0].x, 0.5);
    float z_far = max(u_liquid_flags.z, z_near + 16.0);
    float water_d = linearize_depth(z_near, z_far, gl_FragCoord.z) * z_far;
    float base_thick = 64.0;
    float soft_z = 1.0;
    if (u_liquid_flags.x > 0.5) {
      float base_sd = linearize_depth(z_near, z_far, texture(u_liquid_depth, base_tc).r) * z_far;
      base_thick = max(base_sd - water_d, 0.0);
      soft_z = smoothstep(0.0, 4.5, base_thick);
    }

    if (liq_kind == 2) {
      /* Volcanic Lava: basalt crust vs molten fissures + QC depth-based fiery stonework shoreline glow */
      vec3 desired = liq_lava_color + liq_surf_add;
      if (u_liquid_flags.x > 0.5 && base_thick < 16.0) {
        float shore_e = 1.0 - clamp(base_thick / 12.0, 0.0, 1.0);
        float shore_glow = shore_e * shore_e;
        vec3 edge_col = liq_is_lin ? vec3(1.35, 0.18, 0.012) : vec3(0.95, 0.28, 0.035);
        desired += edge_col * (shore_glow * 0.65);
        liq_bloom_emit += edge_col * (shore_glow * 0.48);
      }
      desired = desired * liq_fog_atten + liq_fog_inscatter;
      diffuse = vec4(desired, 1.0);)
  if (bits & GLS_BLOOM_GENERATE) {
    GLSL(bloom.rgb = max(liq_bloom_emit, vec3(0.0)) * liq_fog_atten;
         bloom.a = 1.0;)
  }
  GLSL(} else {
      /* Water / Slime / Blood / Teleporter: QC optical pipeline */
      float shallow_damp = (u_liquid_flags.x > 0.5) ? pow(clamp(base_thick / 42.0, 0.0, 1.0), 0.65) : 1.0;
      vec3 t_right = u_liquid_view_right.xyz - liq_ng * dot(u_liquid_view_right.xyz, liq_ng);
      vec3 t_up    = u_liquid_view_up.xyz    - liq_ng * dot(u_liquid_view_up.xyz,    liq_ng);
      float tr_len = length(t_right);
      float tu_len = length(t_up);
      t_right = (tr_len > 1e-4) ? (t_right / tr_len) : u_liquid_view_right.xyz;
      t_up    = (tu_len > 1e-4) ? (t_up    / tu_len) : u_liquid_view_up.xyz;
      vec2 disp_view = vec2(dot(-liq_wave_grad, t_right),
                            dot(-liq_wave_grad, t_up));
      float clip_w = max(dot(v_world_pos - u_vieworg.xyz, u_viewdir.xyz), 1.0);
      vec2 offset = disp_view * (u_liquid_wave.y * shallow_damp) * u_liquid_surface.zw / clip_w;
      float ofs_len = length(offset);
      if (ofs_len > u_liquid_optics.x && ofs_len > 1e-6) {
        offset *= u_liquid_optics.x / ofs_len;
      }

      float refr_thick = base_thick;
      vec2 uv_g = liquid_valid_refract_uv(base_tc, offset,
                                          water_d, base_thick, z_near, z_far, refr_thick);
      float blur_rate = (liq_kind == 1) ? 0.018 : ((liq_kind == 3) ? 0.022 : 0.0075);
      float refr_lod = liq_exit_to_air
          ? min(u_liquid_view_up.w, 0.30)
          : ((u_liquid_flags.x > 0.5)
              ? (clamp(refr_thick * blur_rate, 0.0, 1.0) * u_liquid_view_up.w)
              : 0.0);
      vec3 refr_rgb = textureLod(u_refract, uv_g, refr_lod).rgb;
      float disp_amt = (liq_kind == 0 || liq_kind == 4) ? u_liquid_optics.y : 0.0;
      if (disp_amt > 0.001 && liq_qual >= 1.5) {
        float t_unused;
        vec2 uv_r = liquid_valid_refract_uv(base_tc, offset * (1.0 - disp_amt),
                                            water_d, base_thick, z_near, z_far, t_unused);
        vec2 uv_b = liquid_valid_refract_uv(base_tc, offset * (1.0 + disp_amt),
                                            water_d, base_thick, z_near, z_far, t_unused);
        refr_rgb.r = textureLod(u_refract, uv_r, refr_lod).r;
        refr_rgb.b = textureLod(u_refract, uv_b, refr_lod).b;
      }

      float orig_alpha = clamp(diffuse.a, 0.0, 1.0);
      vec3 under = refr_rgb;
      if (!liq_exit_to_air) {
        if (u_liquid_optics.z > 0.001 && u_liquid_flags.x > 0.5 && refr_thick < z_far * 0.85) {
          float abs_thick = min(refr_thick, 512.0);
          vec3 sigma = (liq_kind == 1) ? vec3(0.026, 0.0075, 0.036)
                     : ((liq_kind == 3) ? vec3(0.007, 0.048, 0.056)
                     : ((liq_kind == 4) ? vec3(0.003, 0.002, 0.0015)
                                        : vec3(0.0115, 0.0044, 0.0029)));
          vec3 vol_fog = (liq_kind == 1) ? vec3(0.05, 0.30, 0.035)
                       : ((liq_kind == 3) ? vec3(0.095, 0.008, 0.008)
                       : ((liq_kind == 4) ? vec3(0.08, 0.05, 0.16)
                                          : vec3(0.016, 0.062, 0.088)));
          if (liq_is_lin) {
            vol_fog = pow(vol_fog, vec3(2.2));
          }
          float fog_lit = (liq_kind == 1 || liq_kind == 4) ? 1.0 : clamp(liq_luma * 1.10, 0.08, 1.25);
          float fog_dens = (liq_kind == 1) ? 0.0155 : ((liq_kind == 3) ? 0.0185 : 0.0058);
          /* Step 1: Beer-Lambert spectral absorption */
          vec3 trans = exp(-abs_thick * sigma * u_liquid_optics.z);
          under = under * trans;
          /* Step 2: Volume fog scaled by local room lighting (emissive for Slime/Acid) + surface atmospheric fog */
          float fog_t = exp(-abs_thick * fog_dens * u_liquid_optics.z);
          vec3 vol_fog_fogged = (vol_fog * fog_lit) * liq_fog_atten + liq_fog_inscatter;
          under = mix(vol_fog_fogged, under, fog_t);

          /* Slime/Acid subsurface glowing parallax caustic mud (1 layer Medium/High, 2 layers Ultra) */
          if (liq_kind == 1 && liq_qual >= 1.5) {)
  if (qglTexImage3D) {
    GLSL(     vec2 v_ts = vec2(dot(liq_V, liq_T), dot(liq_V, liq_B));
              float vz = max(abs(dot(liq_V, liq_ng)) + 0.38, 0.38);
              vec2 p_shift = (v_ts / vz);
              vec2 muv1 = (liq_uv_world - p_shift * 14.0) * 0.0095 + vec2(u_liquid_wave.x * 0.018, -u_liquid_wave.x * 0.013);
              vec2 mdw = texture(u_liquid_atlas, vec3(muv1 * 0.8, 2.0)).ba * 2.0 - 1.0;
              float mud1 = texture(u_liquid_atlas, vec3(muv1 + mdw * 0.08, 2.0)).r;
              float mud_val = mud1;
              if (liq_qual >= 3.5) {
                vec2 muv2 = (liq_uv_world - p_shift * 34.0) * 0.0145 + vec2(-u_liquid_wave.x * 0.015, u_liquid_wave.x * 0.021);
                float mud2 = texture(u_liquid_atlas, vec3(muv2 - mdw * 0.06, 2.0)).r;
                mud_val = mud1 * 0.62 + mud2 * 0.55;
              }
              float mud_mask = smoothstep(2.0, 22.0, abs_thick) * (0.45 + 0.55 * (1.0 - fog_t));
              vec3 acid_glow = (liq_is_lin ? vec3(0.14, 0.95, 0.08) : vec3(0.32, 0.98, 0.20)) * (pow(clamp(mud_val, 0.0, 1.4), 1.35) * mud_mask);
              under += acid_glow * (0.72 * liq_fog_atten);
              liq_bloom_emit += acid_glow * 0.42;)
  }
  GLSL(     }
        }
        /* Blend subtle base liquid tint (energy-conserving, never milky) */
        float tint_a = (liq_kind == 1) ? clamp(orig_alpha * 0.48, 0.14, 0.52)
                     : ((liq_kind == 3) ? clamp(orig_alpha * 0.55, 0.18, 0.58)
                     : ((liq_kind == 4) ? clamp(orig_alpha * 0.35, 0.08, 0.40)
                                        : clamp(orig_alpha * 0.28, 0.06, 0.30)));
        under = mix(under, diffuse.rgb, tint_a * soft_z);
      } else {
        /* Underwater looking up into air: physical Snell's window TIR (critical angle ~48.6 deg) */
        float tir = smoothstep(0.68, 0.44, liq_ndv) * 0.84;
        vec3 uw_tir = (liq_kind == 1) ? vec3(0.05, 0.24, 0.04)
                    : ((liq_kind == 3) ? vec3(0.08, 0.01, 0.01)
                                       : vec3(0.02, 0.10, 0.14));
        if (liq_is_lin) uw_tir = pow(uw_tir, vec3(2.2));
        vec3 uw_tir_fogged = (uw_tir * max(liq_luma, 0.22)) * liq_fog_atten + liq_fog_inscatter;
        under = mix(under, uw_tir_fogged, tir);
      }

      /* Hybrid reflection hierarchy: Planar (primary plane) -> Forward+ Liquid SSR -> Box-Parallax Probes + Sky IBL */
      vec3 refl_final = liq_env_col;
      if (!liq_exit_to_air && liq_qual >= 2.5 && u_ripple_params[0].z > 0.5 && liq_planar_w < 0.98) {
        float ssr_c = 0.0;
        vec3 ssr_rgb = liq_eval_ssr(v_world_pos, reflect(-liq_V, liq_Nf), liq_rough, z_near, z_far, ssr_c);
        refl_final = mix(refl_final, ssr_rgb, ssr_c * 0.92);
      }
      if (liq_planar_w > 0.001) {
        refl_final = mix(refl_final, liq_planar_col, liq_planar_w);
      }
      vec3 refl_fogged = refl_final * liq_fog_atten + liq_fog_inscatter;

      /* Energy-conserving Fresnel reflection + GGX direct glints (softZ feathered at waterline) */
      float eff_fres = liq_exit_to_air ? 0.0 : clamp(liq_fresnel * soft_z, 0.0, 0.96);
      vec3 desired = under * (1.0 - eff_fres) + refl_fogged * eff_fres;
      desired += liq_surf_add * (soft_z * liq_fog_atten);

      /* Cellular textured animated shoreline & steep wave-crest foam (Medium+, 4-cell + normals High+) */
      if (!liq_exit_to_air && liq_qual >= 1.5 && liq_kind != 4 && u_liquid_surface.x > 0.001) {
        float shore_band = 0.0;
        if (u_liquid_flags.x > 0.5) {
          float vert_depth = base_thick * max(abs(liq_V.z), 0.30);
          if (vert_depth < 18.0) {
            shore_band = smoothstep(0.0, 3.8, vert_depth) * (1.0 - smoothstep(3.2, 16.0, vert_depth));
          }
        }
        float crest_band = smoothstep(0.68, 0.96, liq_wave_h + abs(liq_rip_h) * 0.9) * soft_z * 0.32;
        float foam_env = clamp(shore_band + crest_band, 0.0, 1.0);
        if (foam_env > 0.005) {
          vec4 fm = liq_sample_foam(liq_uv * 2.45, u_liquid_wave.x, u_ripple_params[1].w > 0.5);
          float lacy = smoothstep(0.34, 0.78, fm.r * 0.80 + fm.g * 0.30);
          float foam_w = clamp(foam_env * lacy * soft_z * u_liquid_surface.x * 0.72, 0.0, 0.75);
          vec3 foam_base = (liq_kind == 1) ? vec3(0.46, 0.94, 0.28)
                         : ((liq_kind == 3) ? vec3(0.42, 0.09, 0.08)
                                            : vec3(0.86, 0.92, 0.95));
          if (liq_is_lin) foam_base = pow(foam_base, vec3(2.2));
          vec3 foam_illum = (liq_kind == 1)
              ? vec3(0.95)
              : clamp(liq_surf_col * 1.15 + liq_env_col * 0.22,
                      vec3(liq_is_lin ? 0.008 : 0.05), vec3(1.15));
          if (u_ripple_params[1].w > 0.5) {
            vec2 fn2 = (fm.ba * 2.0 - 1.0) * 0.45;
            vec3 fN = normalize(liq_Nf + liq_T * fn2.x + liq_B * fn2.y);
            vec3 fL = (u_r11_sun_color.a > 0.001) ? normalize(-u_r11_sun_dir.xyz) : vec3(0.0, 0.0, 1.0);
            foam_illum *= (0.78 + 0.32 * max(dot(fN, fL), 0.0));
          }
          vec3 foam_fogged = (foam_base * foam_illum) * liq_fog_atten + liq_fog_inscatter;
          desired = mix(desired, foam_fogged, foam_w);
          if (liq_kind == 1) {
            liq_bloom_emit += foam_base * (foam_w * 0.35);
          }
        }
      }

      /* Exact zero-ghost HDR-preserving overwrite on attachment 0 */
      diffuse = vec4(desired, 1.0);)
  if (bits & GLS_BLOOM_GENERATE) {
    GLSL(if (dot(liq_bloom_emit, vec3(1.0)) > 0.001) {
           bloom.rgb = liq_bloom_emit * liq_fog_atten;
           bloom.a = clamp(max(liq_bloom_emit.r, max(liq_bloom_emit.g, liq_bloom_emit.b)), 0.0, 1.0);
         } else {
           bloom = vec4(0.0);
         })
  }
  GLSL(}
  } else if (liq_qual > 0.5) {
    if (liq_kind == 2) {
      diffuse.rgb = (liq_lava_color + liq_surf_add) * liq_fog_atten + liq_fog_inscatter;
    } else {
      float eff_fres = liq_exit_to_air ? 0.0 : clamp(liq_fresnel, 0.0, 0.92);
      vec3 refl_c = ((liq_planar_w > 0.001) ? mix(liq_env_col, liq_planar_col, liq_planar_w) : liq_env_col)
                    * liq_fog_atten + liq_fog_inscatter;
      diffuse.rgb = diffuse.rgb * (1.0 - eff_fres) + refl_c * eff_fres + liq_surf_add * liq_fog_atten;
    })
  if (bits & GLS_BLOOM_GENERATE) {
    GLSL(if (dot(liq_bloom_emit, vec3(1.0)) > 0.001) {
           bloom.rgb = liq_bloom_emit * liq_fog_atten;
           bloom.a = 1.0;
         })
  }
  GLSL(})
} else if (warp_world_fs) {
  GLSL(if (liq_qual > 0.5) {
    if (liq_kind == 2) {
      diffuse.rgb = liq_lava_color + liq_surf_add * liq_fog_atten;
    } else {
      float eff_fres = liq_exit_to_air ? 0.0 : clamp(liq_fresnel * liq_fog_atten, 0.0, 0.92);
      vec3 refl_c = (liq_planar_w > 0.001) ? mix(liq_env_col, liq_planar_col, liq_planar_w) : liq_env_col;
      diffuse.rgb = diffuse.rgb * (1.0 - eff_fres) + refl_c * eff_fres + liq_surf_add * liq_fog_atten;
    })
  if (bits & GLS_BLOOM_GENERATE) {
    GLSL(if (dot(liq_bloom_emit, vec3(1.0)) > 0.001) {
           bloom.rgb = liq_bloom_emit * liq_fog_atten;
           bloom.a = 1.0;
         })
  }
  GLSL(})
}

if ((bits & GLS_BLOOM_OUTPUT) && !(bits & GLS_POSTFX)) {
  GLSL(vec3 bloom_sample = max(texture(u_bloom, tc).rgb, vec3(0.0));
       diffuse.rgb += bloom_sample;)
}

if (bits & GLS_POSTFX) {
  GLSL(vec3 postfx_color;
       if (u_postfx_voodoo.x > 0.5) {
         float retro_mode = u_postfx_voodoo.x;
         vec2 v_virt = max(u_postfx_voodoo2.xy, vec2(1.0));
         vec2 v_inv = u_postfx_voodoo2.zw;
         vec2 v_px = floor(vec2(v_tc.x, 1.0 - v_tc.y) * v_virt);
         float v_y = 1.0 - (v_px.y + 0.5) * v_inv.y;
         float v_min_x = 0.5 * v_inv.x;
         float v_max_x = 1.0 - v_min_x;
         float v_min_y = 0.5 * v_inv.y;
         float v_max_y = 1.0 - v_min_y;
         float v_dither = u_postfx_voodoo.y;
         float v_param = u_postfx_voodoo.z;
         vec2 uv0 = vec2(clamp((v_px.x + 0.5) * v_inv.x, v_min_x, v_max_x),
                         clamp(v_y, v_min_y, v_max_y));
         vec3 retro_col;
         if (retro_mode < 1.5) {
           vec3 q0 = voodoo_quantize_rgb565(postfx_grade_tap(uv0), v_px, v_dither);
           retro_col = q0;
           if (v_param > 0.001) {
             vec2 uvm2 = vec2(clamp((v_px.x - 1.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uvm1 = vec2(clamp((v_px.x - 0.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uvp1 = vec2(clamp((v_px.x + 1.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uvp2 = vec2(clamp((v_px.x + 2.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec3 qm2 = voodoo_quantize_rgb565(postfx_grade_tap(uvm2), v_px + vec2(-2.0, 0.0), v_dither);
             vec3 qm1 = voodoo_quantize_rgb565(postfx_grade_tap(uvm1), v_px + vec2(-1.0, 0.0), v_dither);
             vec3 qp1 = voodoo_quantize_rgb565(postfx_grade_tap(uvp1), v_px + vec2( 1.0, 0.0), v_dither);
             vec3 qp2 = voodoo_quantize_rgb565(postfx_grade_tap(uvp2), v_px + vec2( 2.0, 0.0), v_dither);
             vec3 filtered = (qm2 + qp2) * 0.125 + (qm1 + q0 + qp1) * 0.25;
             retro_col = mix(q0, filtered, v_param);
           }
         } else if (retro_mode < 2.5) {
           retro_col = retro_software_palette(postfx_grade_tap(uv0), v_px,
                                              v_dither, v_param);
         } else if (retro_mode < 3.5) {
           retro_col = retro_quantize_rgb555(postfx_grade_tap(uv0), v_px,
                                             v_dither);
         } else {
           vec3 q0 = n64_quantize_rgb555(postfx_grade_tap(uv0), v_px, v_dither);
           retro_col = q0;
           if (v_param > 0.001) {
             vec2 uvm2 = vec2(clamp((v_px.x - 1.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uvm1 = vec2(clamp((v_px.x - 0.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uvp1 = vec2(clamp((v_px.x + 1.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uvp2 = vec2(clamp((v_px.x + 2.5) * v_inv.x, v_min_x, v_max_x), uv0.y);
             vec2 uv_up = vec2(uv0.x, clamp(1.0 - (v_px.y - 0.5) * v_inv.y, v_min_y, v_max_y));
             vec2 uv_dn = vec2(uv0.x, clamp(1.0 - (v_px.y + 1.5) * v_inv.y, v_min_y, v_max_y));
             vec3 qm2 = n64_quantize_rgb555(postfx_grade_tap(uvm2), v_px + vec2(-2.0, 0.0), v_dither);
             vec3 qm1 = n64_quantize_rgb555(postfx_grade_tap(uvm1), v_px + vec2(-1.0, 0.0), v_dither);
             vec3 qp1 = n64_quantize_rgb555(postfx_grade_tap(uvp1), v_px + vec2( 1.0, 0.0), v_dither);
             vec3 qp2 = n64_quantize_rgb555(postfx_grade_tap(uvp2), v_px + vec2( 2.0, 0.0), v_dither);
             vec3 qup = n64_quantize_rgb555(postfx_grade_tap(uv_up), v_px + vec2(0.0, -1.0), v_dither);
             vec3 qdn = n64_quantize_rgb555(postfx_grade_tap(uv_dn), v_px + vec2(0.0,  1.0), v_dither);
             vec3 h_filt = (qm2 + qp2) * 0.125 + (qm1 + q0 + qp1) * 0.25;
             vec3 vi_col = h_filt * 0.75 + (qup + qdn) * 0.125;
             retro_col = mix(q0, vi_col, v_param);
           }
         }
         if (abs(u_postfx_voodoo.w - 1.0) > 0.0001) {
           retro_col = mix(vec3(0.0),
                           pow(max(retro_col, vec3(1e-12)), vec3(u_postfx_voodoo.w)),
                           greaterThan(retro_col, vec3(0.0)));
         }
         postfx_color = retro_col;
       } else {
         vec3 src_rgb = diffuse.rgb;
         if (u_motion_blur.z > 0.5 && u_motion_blur.x > 1e-6) {
           src_rgb = postfx_eval_motion_blur(tc, src_rgb);
         }
         if (u_present_fx2.a > 0.001) {
           float uw_b = clamp(u_present_fx2.a, 0.0, 1.0);
           vec2 uw_dir = (tc - vec2(0.5)) * (u_present_fx3.x * uw_b);
           float uw_r = texture(u_texture, clamp(tc + uw_dir, vec2(0.001), vec2(0.999))).r;
           float uw_bch = texture(u_texture, clamp(tc - uw_dir, vec2(0.001), vec2(0.999))).b;
           src_rgb = vec3(mix(src_rgb.r, uw_r, 0.75 * uw_b),
                          src_rgb.g,
                          mix(src_rgb.b, uw_bch, 0.75 * uw_b));
           src_rgb *= mix(vec3(1.0), u_present_fx2.rgb, uw_b);
         }
         vec2 scene_tx = postfx_scene_texel();
         if (u_r19_taa.x > 0.5) {
           src_rgb = postfx_eval_taa(tc, src_rgb, scene_tx);
         } else if (u_r18_params2.w > 0.001) {
           src_rgb = postfx_eval_cas(tc, src_rgb, u_r18_params2.w, scene_tx);
         }
         bool need_ss_geom = (u_r14_ssr.x > 0.5 && clamp(diffuse.a, 0.0, 1.0) > 0.005) ||
                             (u_r11_ssao.x > 0.5 && u_r11_ssao.y > 0.001) ||
                             (u_r14_contact.x > 0.5 && u_r14_ssr.w > 0.001);
         if (need_ss_geom) {
           vec3 ss_p_c;
           vec3 ss_nrm;
           float ss_zn;
           float ss_zf;
           float ss_asp;
           float ss_thy;
           if (postfx_reconstruct_view(tc, scene_tx, ss_p_c, ss_nrm, ss_zn, ss_zf, ss_asp, ss_thy)) {
             if (u_r14_ssr.x > 0.5) {
               src_rgb = postfx_eval_ssr(tc, src_rgb, clamp(diffuse.a, 0.0, 1.0),
                                         ss_p_c, ss_nrm, scene_tx, ss_zn, ss_zf, ss_asp, ss_thy);
             }
             if (u_r11_ssao.x > 0.5) {
               src_rgb *= postfx_eval_ssao(tc, ss_p_c, ss_nrm, scene_tx, ss_zn, ss_zf, ss_asp, ss_thy);
             }
             if (u_r14_contact.x > 0.5) {
               src_rgb *= postfx_eval_contact_shadow(tc, ss_p_c, ss_nrm, scene_tx, ss_zn, ss_zf, ss_asp, ss_thy);
             }
           }
         }
         bool vol_debug_override = false;
         if (u_r12_vol.x > 0.5) {
           src_rgb = postfx_apply_volumetrics(src_rgb, tc, vol_debug_override);
         }
         if (vol_debug_override) {
           postfx_color = src_rgb;
         } else {
         postfx_color = postfx_grade_color(src_rgb, tc);
         if (u_present_fx2.a > 0.001 && u_present_fx3.y > 0.001) {
           vec2 vp = (v_tc - vec2(0.5)) * 2.0;
           float vig = clamp(1.0 - dot(vp, vp) * (0.38 * u_present_fx3.y * u_present_fx2.a), 0.35, 1.0);
           postfx_color *= vig;
         }
         if (u_present_fx.z > 0.001) {
           vec2 tx = u_crt_texel.xy;
           float z_near = max(u_present_fx3.w, 0.5);
           float z_far = max(u_dof_screen.w, z_near + 16.0);
           float dc = linearize_depth(z_near, z_far, texture(u_scene_depth, tc).r);
           float dl = linearize_depth(z_near, z_far, texture(u_scene_depth, clamp(tc + vec2(-tx.x, 0.0), vec2(0.0), vec2(1.0))).r);
           float dr = linearize_depth(z_near, z_far, texture(u_scene_depth, clamp(tc + vec2( tx.x, 0.0), vec2(0.0), vec2(1.0))).r);
           float du = linearize_depth(z_near, z_far, texture(u_scene_depth, clamp(tc + vec2(0.0, -tx.y), vec2(0.0), vec2(1.0))).r);
           float dd = linearize_depth(z_near, z_far, texture(u_scene_depth, clamp(tc + vec2(0.0,  tx.y), vec2(0.0), vec2(1.0))).r);
           float edge = (abs(dl - dr) + abs(du - dd)) / max(dc, 0.002);
           float ink = smoothstep(0.045, 0.16, edge) * clamp(u_present_fx.z, 0.0, 1.0);
           postfx_color *= (1.0 - 0.85 * ink);
         }
         if (u_postfx_split_params.z > 0.5) {
           vec2 bp = floor(mod(v_tc * u_crt_texel.zw, 4.0));
           float b2 = mod(bp.x, 2.0) * 2.0 + mod(bp.y, 2.0);
           float b4 = floor(bp.x * 0.5) * 2.0 + floor(bp.y * 0.5);
           float d = (mod(b2 * 3.0, 4.0) * 4.0 + mod(b4 * 3.0, 4.0) + 0.5) / 16.0 - 0.5;
           postfx_color = floor(clamp(postfx_color, 0.0, 1.0) * 31.0 + d + 0.5) / 31.0;
         }
         if (u_hdr_out_params.z > 0.5) {
           vec2 uv = vec2(v_tc.x, 1.0 - v_tc.y);
           if (u_hdr_out_params.z < 1.5) {
             float peak_norm = clamp(u_hdr_out_params2.y / 1000.0, 0.25, 4.0);
             float pw_norm = clamp(u_hdr_out_params2.x / 400.0, 0.2, 1.0);
             vec3 cal = vec3(0.08);
             if (uv.x < 0.5) {
               float step_idx = floor(uv.y * 8.0);
               cal = vec3(step_idx / 28.0);
             } else {
               float bg = clamp(0.75 + 0.15 * peak_norm, 0.75, 0.96);
               float patch_v = clamp(bg + 0.06, 0.82, 1.0);
               bool in_patch = (uv.x > 0.62 && uv.x < 0.88 && uv.y > 0.25 && uv.y < 0.75);
               cal = vec3(in_patch ? patch_v : bg);
               if (uv.y < 0.12)
                 cal = vec3(pw_norm);
             }
             postfx_color = cal;
           } else {
             float ramp = uv.x;
             if (uv.y < 0.33)
               postfx_color = vec3(postfx_linear_to_srgb_iec(vec3(ramp)).r);
             else if (uv.y < 0.66)
               postfx_color = vec3(ramp);
             else
               postfx_color = vec3(floor(ramp * 16.0) / 15.0);
           }
         }
         if (u_hdr_out_params.y > 0.5) {
           vec2 dpx = gl_FragCoord.xy;
           float ign1 = fract(52.9829189 * fract(dot(dpx, vec2(0.06711056, 0.00583715))));
           float ign2 = fract(52.9829189 * fract(dot(dpx + vec2(17.0, 31.0), vec2(0.06711056, 0.00583715))));
           postfx_color += ((ign1 + ign2) - 1.0) * (1.0 / 255.0);
         }
         }
       }
       diffuse.rgb = clamp(postfx_sanitize(postfx_color), 0.0, 1.0);
       if (u_r14_ssr.x > 0.5) diffuse.a = 1.0;)
}

if (gl_opaque_3d_ssr)
  GLSL(if (u_r14_ssr.x > 0.5) diffuse.a = ssr_mat_weight;)

if (bits & GLS_BLOOM_GENERATE)
  GLSL(o_bloom = bloom;)

GLSL(o_color = diffuse;)
GLSF("}\n");
}

static GLuint create_shader(GLenum type, const sizebuf_t *buf) {
  const GLchar *data = (const GLchar *)buf->data;
  GLint size = buf->cursize;

  GLuint shader = qglCreateShader(type);
  if (!shader) {
    Com_EPrintf("Couldn't create shader\n");
    return 0;
  }

  Com_DDDPrintf("Compiling %s shader (%d bytes):\n%.*s\n",
                type == GL_VERTEX_SHADER ? "vertex" : "fragment", size, size,
                data);

  qglShaderSource(shader, 1, &data, &size);
  qglCompileShader(shader);
  GLint status = 0;
  qglGetShaderiv(shader, GL_COMPILE_STATUS, &status);
  if (!status) {
    char buffer[MAX_STRING_CHARS];

    buffer[0] = 0;
    qglGetShaderInfoLog(shader, sizeof(buffer), NULL, buffer);
    qglDeleteShader(shader);

    if (buffer[0])
      Com_Printf("%s", buffer);

    Com_EPrintf("Error compiling %s shader\n",
                type == GL_VERTEX_SHADER ? "vertex" : "fragment");
    return 0;
  }

  return shader;
}

static bool bind_uniform_block(GLuint program, const char *name,
                               size_t cpu_size, GLuint binding) {
  GLuint index = qglGetUniformBlockIndex(program, name);
  if (index == GL_INVALID_INDEX) {
    Com_EPrintf("%s block not found\n", name);
    return false;
  }

  GLint gpu_size = 0;
  qglGetActiveUniformBlockiv(program, index, GL_UNIFORM_BLOCK_DATA_SIZE,
                             &gpu_size);
  if (gpu_size != cpu_size) {
    Com_EPrintf("%s block size mismatch: %d != %zu\n", name, gpu_size,
                cpu_size);
    return false;
  }

  qglUniformBlockBinding(program, index, binding);
  return true;
}

static void bind_texture_unit(GLuint program, const char *name, GLuint tmu) {
  GLint loc = qglGetUniformLocation(program, name);
  if (loc == -1) {
    Com_EPrintf("Texture %s not found\n", name);
    return;
  }
  qglUniform1i(loc, tmu);
}

static void bind_texture_unit_opt(GLuint program, const char *name, GLuint tmu) {
  GLint loc = qglGetUniformLocation(program, name);
  if (loc != -1)
    qglUniform1i(loc, tmu);
}

static void shader_bind_attrib_locations(GLuint program, glStateBits_t bits,
                                         uint64_t ext_bits) {
#if USE_MD5
  if (bits & GLS_MESH_MD5) {
    qglBindAttribLocation(program, VERT_ATTR_MESH_TC, "a_tc");
    qglBindAttribLocation(program, VERT_ATTR_MESH_NORM, "a_norm");
    qglBindAttribLocation(program, VERT_ATTR_MESH_VERT, "a_vert");
  } else
#endif
      if (bits & GLS_MESH_MD2) {
    qglBindAttribLocation(program, VERT_ATTR_MESH_TC, "a_tc");
    if (bits & GLS_MESH_LERP)
      qglBindAttribLocation(program, VERT_ATTR_MESH_OLD_POS, "a_old_pos");
    qglBindAttribLocation(program, VERT_ATTR_MESH_NEW_POS, "a_new_pos");
  } else if (ext_bits & (GLSEXT_ENHANCED_FX | GLSEXT_FX_DISTORTION | GLSEXT_BLOOD_DECALS)) {
    const bool uses_vbo_attrs =
        ((ext_bits & GLSEXT_BLOOD_DECALS) != 0) ||
        !(gl_config.caps & QGL_CAP_SHADER_STORAGE);
    if (uses_vbo_attrs) {
      qglBindAttribLocation(program, 0, "a_efx_0");
      qglBindAttribLocation(program, 1, "a_efx_1");
      qglBindAttribLocation(program, 2, "a_efx_2");
      qglBindAttribLocation(program, 3, "a_efx_3");
      if (!(ext_bits & GLSEXT_FX_DISTORTION))
        qglBindAttribLocation(program, 4, "a_efx_4");
    }
  } else if (!(ext_bits & GLSEXT_INSTANCED_PARTICLE)) {
    qglBindAttribLocation(program, VERT_ATTR_POS, "a_pos");
    if (!(bits & GLS_SKY_MASK))
      qglBindAttribLocation(program, VERT_ATTR_TC, "a_tc");
    if (bits & GLS_LIGHTMAP_ENABLE)
      qglBindAttribLocation(program, VERT_ATTR_LMTC, "a_lmtc");
    if (!(bits & GLS_TEXTURE_REPLACE))
      qglBindAttribLocation(program, VERT_ATTR_COLOR, "a_color");
    if (bits & GLS_DYNAMIC_LIGHTS)
      qglBindAttribLocation(program, VERT_ATTR_NORMAL, "a_norm");
  }

  if (bits & GLS_BLOOM_GENERATE && !gl_config.ver_es) {
    qglBindFragDataLocation(program, 0, "o_color");
    qglBindFragDataLocation(program, 1, "o_bloom");
  }
}

static bool shader_bind_program_resources(GLuint program, glProgramKey_t pkey) {
  const glStateBits_t bits = pkey.core_bits;
  const uint64_t ext_bits = pkey.ext_bits;
  const bool bindless_world = (ext_bits & GLSEXT_BINDLESS_WORLD) != 0;
  const bool player_outline =
      ((ext_bits & GLSEXT_PLAYER_OUTLINE) != 0) &&
      ((bits & GLS_MESH_ANY) != 0);

  if (!bind_uniform_block(program, "Uniforms", sizeof(gls.u_block),
                          UBO_UNIFORMS))
    return false;

  if (ext_bits & GLSEXT_DEFERRED_CAUSTICS) {
    qglUseProgram(program);
    bind_texture_unit(program, "u_liquid_depth", TMU_LIQUID_DEPTH);
    bind_texture_unit(program, "u_liquid_atlas", TMU_LIQUID_ATLAS);
    return true;
  }

  if (ext_bits & GLSEXT_LAVA_HEAT_HAZE) {
    qglUseProgram(program);
    bind_texture_unit(program, "u_refract", TMU_REFRACT);
    bind_texture_unit(program, "u_liquid_depth", TMU_LIQUID_DEPTH);
    bind_texture_unit(program, "u_liquid_atlas", TMU_LIQUID_ATLAS);
    bind_texture_unit(program, "u_liquid_haze", TMU_LIQUID_HAZE);
    return true;
  }

  if (ext_bits & GLSEXT_VOLUMETRIC_OPAQUE) {
    qglUseProgram(program);
    bind_texture_unit(program, "u_liquid_depth", TMU_LIQUID_DEPTH);
    if (qglTexImage3D)
      bind_texture_unit(program, "u_volumetric_3d", TMU_VOLUMETRIC_3D);
    return true;
  }

  if (ext_bits & GLSEXT_FX_DISTORTION) {
    qglUseProgram(program);
    bind_texture_unit(program, "u_refract", TMU_REFRACT);
    bind_texture_unit(program, "u_liquid_depth", TMU_LIQUID_DEPTH);
    return true;
  }

  if (ext_bits & (GLSEXT_ENHANCED_FX | GLSEXT_BLOOD_DECALS)) {
    if (bits & GLS_DYNAMIC_LIGHTS) {
      if (!bind_uniform_block(program, "DynamicLights", sizeof(gls.u_dlights),
                              UBO_DLIGHTS))
        return false;
      if (!bind_uniform_block(program, "ShadowPages", sizeof(gls.u_shadows),
                              UBO_SHADOWS))
        return false;
    }
    if (ext_bits & GLSEXT_BLOOD_DECALS) {
      const size_t pbr_probes_ubo_size =
          sizeof(vec4_t) + sizeof(r_pbr_probe_gpu_t) * R_PBR_MAX_PROBES;
      if (!bind_uniform_block(program, "PbrProbes", pbr_probes_ubo_size,
                              UBO_PBR_PROBES))
        return false;
    }
    qglUseProgram(program);
    if (ext_bits & GLSEXT_ENHANCED_FX) {
      bind_texture_unit(program, "u_fx_atlas", TMU_FX_ATLAS);
      bind_texture_unit(program, "u_fx_normal", TMU_FX_NORMAL);
      bind_texture_unit(program, "u_gore_atlas", TMU_GORE_ATLAS);
      bind_texture_unit(program, "u_gore_normal", TMU_GORE_NORMAL);
      bind_texture_unit(program, "u_scene_depth", TMU_FX_DEPTH);
    } else {
      bind_texture_unit(program, "u_blood_atlas", TMU_BLOOD_ATLAS);
      bind_texture_unit(program, "u_blood_normal", TMU_BLOOD_NORMAL);
      bind_texture_unit(program, "u_ibl_env", TMU_IBL_ENV);
    }
    if ((ext_bits & GLSEXT_VOLUMETRIC_FOG) && qglTexImage3D)
      bind_texture_unit(program, "u_volumetric_3d", TMU_VOLUMETRIC_3D);
    if (bits & GLS_DYNAMIC_LIGHTS) {
      const glStateBits_t filter_spec = bits & GLS_SHADOW_FILTER_MASK;
      const bool hw_cmp = GL_Shadow_HasHardwareCompare();
      bind_texture_unit_opt(program, "u_gi_grid", TMU_GI_GRID);
      bind_texture_unit_opt(program, "u_light_cookies", TMU_LIGHT_COOKIES);
      if (filter_spec == GLS_SHADOW_FILTER_MOMENT) {
        bind_texture_unit_opt(program, "u_shadowmoments", TMU_SHADOW_MOMENT);
      } else if (filter_spec == GLS_SHADOW_FILTER_PCSS) {
        bind_texture_unit_opt(program, "u_shadowmap", TMU_SHADOW);
        if (hw_cmp)
          bind_texture_unit_opt(program, "u_shadowmap_cmp", TMU_SHADOW_CMP);
      } else {
        if (hw_cmp)
          bind_texture_unit_opt(program, "u_shadowmap_cmp", TMU_SHADOW_CMP);
        else
          bind_texture_unit_opt(program, "u_shadowmap", TMU_SHADOW);
      }
    }
    return true;
  }

  if (bits & GLS_BLUR_GAUSS) {
    if (!bind_uniform_block(program, "BlurKernel", sizeof(gls.u_blur),
                            UBO_BLUR))
      return false;
  }

#if USE_MD5
  if (bits & GLS_MESH_MD5)
    if (!bind_uniform_block(program, "Skeleton",
                            sizeof(glJoint_t) * MD5_MAX_JOINTS, UBO_SKELETON))
      return false;
#endif

  if (bits & GLS_DYNAMIC_LIGHTS) {
    if (!bind_uniform_block(program, "DynamicLights", sizeof(gls.u_dlights),
                            UBO_DLIGHTS))
      return false;
    if (!bind_uniform_block(program, "ShadowPages", sizeof(gls.u_shadows),
                            UBO_SHADOWS))
      return false;
  }

  const bool warp_world_prog =
      ((bits & GLS_WARP_ENABLE) != 0) &&
      ((bits & (GLS_POSTFX | GLS_MESH_ANY | GLS_DOF_MASK | GLS_CRT | GLS_SKY_MASK)) == 0);
  const bool pbr_mat =
      ((ext_bits & GLSEXT_PBR_MATERIAL) != 0) &&
      ((bits & GLS_DYNAMIC_LIGHTS) != 0) &&
      ((bits & (GLS_LIGHTMAP_ENABLE | GLS_MESH_ANY)) != 0) &&
      ((bits & GLS_WARP_ENABLE) == 0) &&
      !bindless_world;
  if (pbr_mat || warp_world_prog) {
    const size_t pbr_probes_ubo_size =
        sizeof(vec4_t) + sizeof(r_pbr_probe_gpu_t) * R_PBR_MAX_PROBES;
    if (!bind_uniform_block(program, "PbrProbes", pbr_probes_ubo_size,
                            UBO_PBR_PROBES))
      return false;
  }

  qglUseProgram(program);

#if USE_MD5
  if (bits & GLS_MESH_MD5 && !(gl_config.caps & QGL_CAP_SHADER_STORAGE)) {
    bind_texture_unit(program, "u_weights", TMU_SKEL_WEIGHTS);
    bind_texture_unit(program, "u_jointnums", TMU_SKEL_JOINTNUMS);
  }
#endif

  if (!bindless_world && !player_outline) {
    if (bits & GLS_CLASSIC_SKY) {
      bind_texture_unit(program, "u_texture1", TMU_TEXTURE);
      bind_texture_unit(program, "u_texture2", TMU_LIGHTMAP);
    } else {
      bind_texture_unit(program, "u_texture", TMU_TEXTURE);
      if (bits & (GLS_BLOOM_OUTPUT | GLS_BLOOM_PREFILTER))
        bind_texture_unit(program, "u_bloom", TMU_LIGHTMAP);
    }
  }

  if (bits & (GLS_DOF_DOWNSAMPLE | GLS_DOF))
    bind_texture_unit(program, "u_dof_coc", TMU_LIGHTMAP);
  if (bits & GLS_DOF)
    bind_texture_unit(program, "u_dof_blur", TMU_GLOWMAP);

  if (!bindless_world && (bits & GLS_LIGHTMAP_ENABLE))
    bind_texture_unit(program, "u_lightmap", TMU_LIGHTMAP);

  if (!bindless_world && (bits & GLS_GLOWMAP_ENABLE))
    bind_texture_unit(program, "u_glowmap", TMU_GLOWMAP);

  if (bits & GLS_REFRACT_ENABLE) {
    bind_texture_unit(program, "u_refract", TMU_REFRACT);
    bind_texture_unit(program, "u_liquid_depth", TMU_LIQUID_DEPTH);
  } else if ((bits & GLS_CAUSTICS_ENABLE) && !(bits & GLS_WARP_ENABLE) && qglTexImage3D) {
    bind_texture_unit(program, "u_caustic_atlas", TMU_CAUSTIC_TILE);
  }
  if (warp_world_prog) {
    if (qglTexImage3D)
      bind_texture_unit(program, "u_liquid_atlas", TMU_LIQUID_ATLAS);
    bind_texture_unit(program, "u_liquid_ripple", TMU_LIQUID_RIPPLE);
    bind_texture_unit(program, "u_ibl_env", TMU_IBL_ENV);
  }
  if (bits & GLS_REFLECT_ENABLE)
    bind_texture_unit(program, "u_reflect", TMU_REFLECT);
  else if ((pkey.ext_bits & GLSEXT_DEPTH_FADE) || (bits & GLS_POSTFX))
    bind_texture_unit(program, "u_scene_depth", TMU_REFLECT);

  if (bits & (GLS_POSTFX | GLS_EXPOSURE_UPDATE | GLS_BLOOM_SHOW))
    bind_texture_unit(program, "u_exposure", TMU_EXPOSURE);

  if (bits & GLS_POSTFX) {
    bind_texture_unit(program, "u_lut", TMU_LUT);
    bind_texture_unit(program, "u_temporal_hist", TMU_REFRACT);
    if (qglTexImage3D)
      bind_texture_unit(program, "u_volumetric_3d", TMU_VOLUMETRIC_3D);
    bind_texture_unit(program, "u_volumetric_2d", TMU_VOLUMETRIC_2D);
  } else if ((pkey.ext_bits & GLSEXT_VOLUMETRIC_FOG) && qglTexImage3D) {
    bind_texture_unit(program, "u_volumetric_3d", TMU_VOLUMETRIC_3D);
  }

  if (bits & GLS_CRT)
    bind_texture_unit(program, "u_crt_history", TMU_LIGHTMAP);

  if (bits & GLS_DYNAMIC_LIGHTS) {
    const glStateBits_t filter_spec = bits & GLS_SHADOW_FILTER_MASK;
    const bool hw_cmp = GL_Shadow_HasHardwareCompare();
    bind_texture_unit(program, "u_gi_grid", TMU_GI_GRID);
    bind_texture_unit(program, "u_light_cookies", TMU_LIGHT_COOKIES);
    if (filter_spec == GLS_SHADOW_FILTER_MOMENT) {
      bind_texture_unit(program, "u_shadowmoments", TMU_SHADOW_MOMENT);
    } else if (filter_spec == GLS_SHADOW_FILTER_PCSS) {
      bind_texture_unit(program, "u_shadowmap", TMU_SHADOW);
      if (hw_cmp)
        bind_texture_unit(program, "u_shadowmap_cmp", TMU_SHADOW_CMP);
    } else {
      if (hw_cmp)
        bind_texture_unit(program, "u_shadowmap_cmp", TMU_SHADOW_CMP);
      else
        bind_texture_unit(program, "u_shadowmap", TMU_SHADOW);
    }
  }

  if (pbr_mat) {
    bind_texture_unit(program, "u_normalmap", TMU_NORMALMAP);
    bind_texture_unit(program, "u_ormmap", TMU_ORMMAP);
    bind_texture_unit(program, "u_brdf_lut", TMU_BRDF_LUT);
    bind_texture_unit(program, "u_ibl_env", TMU_IBL_ENV);
    if (bits & GLS_LIGHTMAP_ENABLE)
      bind_texture_unit(program, "u_deluxemap", TMU_DELUXEMAP);
  }

  return true;
}

static GLuint create_and_use_program(glProgramKey_t pkey) {
  const glStateBits_t bits = pkey.core_bits;
  const uint64_t ext_bits = pkey.ext_bits;
  sizebuf_t sb_v, sb_f;

  GLuint program = qglCreateProgram();
  if (!program) {
    Com_EPrintf("Couldn't create program\n");
    return 0;
  }

  SZ_Init(&sb_v, gl_shader_vs_buf, sizeof(gl_shader_vs_buf), "GLSL_VS");
  write_vertex_shader(&sb_v, bits, ext_bits);

  SZ_Init(&sb_f, gl_shader_fs_buf, sizeof(gl_shader_fs_buf), "GLSL_FS");
  write_fragment_shader(&sb_f, bits, ext_bits);

  uint64_t source_hash = UINT64_C(14695981039346656037);
  source_hash = shader_fnv1a_update(source_hash, &pkey, sizeof(pkey));
  source_hash = shader_fnv1a_update(source_hash, sb_v.data, sb_v.cursize);
  source_hash = shader_fnv1a_update(source_hash, sb_f.data, sb_f.cursize);

  GLint status = 0;
  bool loaded_from_cache = false;
  if (shader_cache_supported() && gl_program_cache.entries) {
    glShaderCacheEntry_t *entry =
        HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &pkey);
    if (entry && entry->data && entry->size > 0 &&
        entry->source_hash == source_hash &&
        shader_cache_format_valid(entry->format)) {
      qglProgramBinary(program, entry->format, entry->data,
                       (GLsizei)entry->size);
      qglGetProgramiv(program, GL_LINK_STATUS, &status);
      if (status) {
        loaded_from_cache = true;
        gl_program_cache.hits++;
      } else {
        // Driver rejected cached binary; recreate clean program and recompile.
        qglDeleteProgram(program);
        program = qglCreateProgram();
        if (!program) {
          Com_EPrintf("Couldn't create program\n");
          return 0;
        }
      }
    }
  }

  if (!loaded_from_cache) {
    GLuint shader_v = create_shader(GL_VERTEX_SHADER, &sb_v);
    if (!shader_v)
      goto fail;

    GLuint shader_f = create_shader(GL_FRAGMENT_SHADER, &sb_f);
    if (!shader_f) {
      qglDeleteShader(shader_v);
      goto fail;
    }

    qglAttachShader(program, shader_v);
    qglAttachShader(program, shader_f);

    shader_bind_attrib_locations(program, bits, ext_bits);

    if (shader_cache_supported()) {
      qglProgramParameteri(program, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    }

    qglLinkProgram(program);

    qglDeleteShader(shader_v);
    qglDeleteShader(shader_f);

    status = 0;
    qglGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) {
      char log_buf[MAX_STRING_CHARS];

      log_buf[0] = 0;
      qglGetProgramInfoLog(program, sizeof(log_buf), NULL, log_buf);

      if (log_buf[0])
        Com_Printf("%s", log_buf);

      Com_EPrintf("Error linking program\n");
      goto fail;
    }

    if (shader_cache_supported()) {
      gl_program_cache.misses++;
      shader_cache_store(pkey, source_hash, program);
    }
  }

  if (!shader_bind_program_resources(program, pkey))
    goto fail;

  return program;

fail:
  qglDeleteProgram(program);
  return 0;
}

static glStateBits_t shader_normalize_bits(glStateBits_t key) {
  if ((key & GLS_DYNAMIC_LIGHTS) &&
      (((key & (GLS_SKY_MASK | GLS_POSTFX | GLS_EXPOSURE_UPDATE |
                GLS_LUMA_DOWNSAMPLE |
                GLS_DOF_MASK | GLS_BLUR_MASK | GLS_BLOOM_OUTPUT |
                GLS_BLOOM_PREFILTER | GLS_BLOOM_DOWNSAMPLE |
                GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW | GLS_CRT)) != 0) ||
       (!(key & (GLS_LIGHTMAP_ENABLE | GLS_WARP_ENABLE)) &&
        (key & (GLS_TEXTURE_REPLACE | GLS_ITEM_COLORIZE |
                GLS_ITEM_COLORIZE_BASE)) != 0))) {
    key &= ~GLS_DYNAMIC_LIGHT_MASK;
  }
  return key;
}

static void shader_use_program_key(glProgramKey_t pkey) {
  pkey.core_bits = shader_normalize_bits(pkey.core_bits);
  if (pkey.ext_bits & (GLSEXT_PLAYER_RIMLIGHT | GLSEXT_PLAYER_OUTLINE)) {
    if (!(pkey.core_bits & GLS_MESH_ANY)) {
      pkey.ext_bits &= ~(GLSEXT_PLAYER_RIMLIGHT | GLSEXT_PLAYER_OUTLINE);
    } else if (pkey.ext_bits & GLSEXT_PLAYER_OUTLINE) {
      pkey.core_bits &= ~GLS_DYNAMIC_LIGHT_MASK;
      pkey.ext_bits &= ~(GLSEXT_PLAYER_RIMLIGHT | GLSEXT_PBR_MATERIAL);
    }
  }
  if (pkey.ext_bits & GLSEXT_DEFERRED_CAUSTICS) {
    pkey.core_bits = GLS_DEFAULT;
    pkey.ext_bits = GLSEXT_DEFERRED_CAUSTICS;
  } else if (pkey.ext_bits & GLSEXT_LAVA_HEAT_HAZE) {
    pkey.core_bits = GLS_DEFAULT;
    pkey.ext_bits = GLSEXT_LAVA_HEAT_HAZE;
  } else if (pkey.ext_bits & GLSEXT_VOLUMETRIC_OPAQUE) {
    pkey.core_bits &= GLS_BLOOM_GENERATE;
    pkey.ext_bits = GLSEXT_VOLUMETRIC_OPAQUE;
  } else if (pkey.ext_bits & GLSEXT_FX_DISTORTION) {
    pkey.core_bits &= (GLS_BLOOM_GENERATE | GLS_FOG_GLOBAL);
    pkey.ext_bits = GLSEXT_FX_DISTORTION;
  } else if (pkey.ext_bits & GLSEXT_ENHANCED_FX) {
    pkey.core_bits &= (GLS_BLOOM_GENERATE | GLS_DYNAMIC_LIGHT_MASK | GLS_FOG_MASK);
    pkey.ext_bits &= (GLSEXT_ENHANCED_FX | GLSEXT_VOLUMETRIC_FOG);
  } else if (pkey.ext_bits & GLSEXT_BLOOD_DECALS) {
    pkey.core_bits &= (GLS_BLOOM_GENERATE | GLS_DYNAMIC_LIGHT_MASK | GLS_FOG_MASK);
    pkey.ext_bits = GLSEXT_BLOOD_DECALS;
  }
  if (pkey.ext_bits & (GLSEXT_RETRO_3D | GLSEXT_VOLUMETRIC_FOG | GLSEXT_PBR_MATERIAL)) {
    glStateBits_t non_3d_mask =
        GLS_SKY_MASK | GLS_CRT | GLS_DOF_MASK | GLS_BLOOM_PREFILTER |
        GLS_BLOOM_DOWNSAMPLE | GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW |
        GLS_BLUR_MASK | GLS_EXPOSURE_UPDATE | GLS_POSTFX;
#ifdef GLS_LUMA_DOWNSAMPLE
    non_3d_mask |= GLS_LUMA_DOWNSAMPLE;
#endif
    if (pkey.core_bits & non_3d_mask) {
      pkey.ext_bits &= ~(GLSEXT_RETRO_3D | GLSEXT_VOLUMETRIC_FOG | GLSEXT_PBR_MATERIAL);
    }
    if ((pkey.ext_bits & GLSEXT_VOLUMETRIC_FOG) &&
        ((!(pkey.core_bits & GLS_BLEND_MASK) && !(pkey.ext_bits & GLSEXT_ENHANCED_FX)) ||
         !qglTexImage3D)) {
      pkey.ext_bits &= ~GLSEXT_VOLUMETRIC_FOG;
    }
    if (pkey.ext_bits & GLSEXT_PBR_MATERIAL) {
      if (!(pkey.core_bits & GLS_DYNAMIC_LIGHTS) ||
          !(pkey.core_bits & (GLS_LIGHTMAP_ENABLE | GLS_MESH_ANY)) ||
          (pkey.core_bits & (GLS_MESH_SHELL | GLS_RIMLIGHT)) ||
          (pkey.ext_bits & (GLSEXT_BINDLESS_WORLD | GLSEXT_INSTANCED_PARTICLE |
                            GLSEXT_GPU_ITEM_COLORIZE | GLSEXT_PLAYER_OUTLINE))) {
        pkey.ext_bits &= ~GLSEXT_PBR_MATERIAL;
      }
    }
  }
  /* Canonicalize GLS_BLEND_MASK in the shader key so translucent surfaces
   * never trigger opaque-only SSR alpha writes, while avoiding redundant
   * shader permutations for 2D/PostFX and equivalent blend modes. */
  if (pkey.core_bits & GLS_BLEND_MASK) {
    const glStateBits_t blend = pkey.core_bits & GLS_BLEND_MASK;
    pkey.core_bits &= ~GLS_BLEND_MASK;
    if (pkey.ext_bits & GLSEXT_VOLUMETRIC_FOG) {
      if (blend & GLS_BLEND_ADD)
        pkey.core_bits |= GLS_BLEND_ADD;
      else if (blend & GLS_BLEND_PREMUL)
        pkey.core_bits |= GLS_BLEND_PREMUL;
      else
        pkey.core_bits |= GLS_BLEND_BLEND;
    } else if (pkey.ext_bits & GLSEXT_DEPTH_FADE) {
      pkey.core_bits |= (blend & GLS_BLEND_ADD) ? GLS_BLEND_ADD : GLS_BLEND_BLEND;
    } else {
      const bool non_ssr_pass =
          (pkey.core_bits & (GLS_POSTFX | GLS_CRT | GLS_SKY_MASK | GLS_DEFAULT_FLARE |
                             GLS_BLUR_MASK | GLS_DOF_MASK | GLS_BLOOM_OUTPUT |
                             GLS_BLOOM_PREFILTER | GLS_BLOOM_DOWNSAMPLE |
                             GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW |
                             GLS_EXPOSURE_UPDATE | GLS_LUMA_DOWNSAMPLE)) != 0 ||
          (pkey.ext_bits & GLSEXT_PLAYER_OUTLINE) != 0;
      const bool needs_blend_flag = !non_ssr_pass &&
          ((pkey.core_bits & (GLS_LIGHTMAP_ENABLE | GLS_DYNAMIC_LIGHTS | GLS_MESH_ANY |
                              GLS_FOG_GLOBAL | GLS_FOG_HEIGHT | GLS_REFLECT_ENABLE)) != 0 ||
           (pkey.ext_bits & (GLSEXT_BINDLESS_WORLD | GLSEXT_PBR_MATERIAL)) != 0);
      if (needs_blend_flag) {
        pkey.core_bits |= GLS_BLEND_BLEND;
      }
    }
  }
  pkey.key_version = GL_PROGRAM_KEY_VERSION;
  GLuint *prog = HashMap_Lookup(GLuint, gl_static.programs, &pkey);

  if (prog && *prog) {
    qglUseProgram(*prog);
  } else {
    GLuint val = create_and_use_program(pkey);
    if (prog)
      *prog = val;
    else
      HashMap_Insert(gl_static.programs, &pkey, &val);
  }
}

static void shader_use_program(glStateBits_t key) {
  shader_use_program_key(GL_MakeProgramKey(key, GL_EffectiveExtBits(), 0u));
}

static void shader_state_bits(glStateBits_t bits) {
  glStateBits_t diff = bits ^ gls.state_bits;

  if (diff & GLS_COMMON_MASK)
    GL_CommonStateBits(bits);

  if (diff & GLS_BLOOM_GENERATE && glr.framebuffer_bound &&
      !glr.shadow_pass_active && !glr.in_reflection_pass) {
    int n = (bits & GLS_BLOOM_GENERATE) ? 2 : 1;
    qglDrawBuffers(
        n, (const GLenum[]){GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1});
  }

  if (bits & GLS_DYNAMIC_LIGHTS) {
    GLuint shadow_tex = GL_Shadow_DepthTexture();
    if (shadow_tex) {
      GL_BindTexture(TMU_SHADOW, shadow_tex);
      GL_BindTexture(TMU_SHADOW_CMP, shadow_tex);
      GL_BindSampler(TMU_SHADOW, GL_Shadow_RawSampler());
      GL_BindSampler(TMU_SHADOW_CMP, GL_Shadow_CompareSampler());
    }
    GLuint moment_tex = GL_Shadow_MomentTexture();
    if (moment_tex)
      GL_BindTexture(TMU_SHADOW_MOMENT, moment_tex);
    GLuint gi_tex = GL_GiGrid_Texture();
    if (gi_tex)
      GL_BindTexture(TMU_GI_GRID, gi_tex);
    GL_LightCookies_Bind();
    GL_Shadow_BindPageSsbo();
  }

  const uint64_t effective_ext = GL_EffectiveExtBits();
  const bool ext_changed = (gls.program_ext_bits != effective_ext);
  if ((diff & GLS_SHADER_MASK) || ext_changed) {
    shader_use_program(bits & GLS_SHADER_MASK);
    gls.program_ext_bits = effective_ext;
  }

  if (diff & GLS_SCROLL_MASK && bits & GLS_SCROLL_ENABLE) {
    GL_ScrollPos(gls.u_block.scroll, bits);
    gls.u_block_dirty = true;
  }
}

static void shader_array_bits(glArrayBits_t bits) {
  glArrayBits_t diff = bits ^ gls.array_bits;

  for (int i = 0; i < VERT_ATTR_COUNT; i++) {
    if (!(diff & BIT(i)))
      continue;
    if (bits & BIT(i))
      qglEnableVertexAttribArray(i);
    else
      qglDisableVertexAttribArray(i);
  }
}

static void shader_array_pointers(const glVaDesc_t *desc, const GLfloat *ptr) {
  uintptr_t base = (uintptr_t)ptr;

  for (int i = 0; i < VERT_ATTR_COUNT; i++) {
    const glVaDesc_t *d = &desc[i];
    if (d->size) {
      const GLenum type = d->type ? GL_UNSIGNED_BYTE : GL_FLOAT;
      qglVertexAttribPointer(i, d->size, type, d->type, d->stride,
                             (void *)(base + d->offset));
    }
  }
}

static void shader_tex_coord_pointer(const GLfloat *ptr) {
  qglVertexAttribPointer(VERT_ATTR_TC, 2, GL_FLOAT, GL_FALSE, 0, ptr);
}

static void shader_color(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
  qglVertexAttrib4f(VERT_ATTR_COLOR, r, g, b, a);
}

static void shader_load_uniforms(void) {
  GL_MultMatrix(gls.u_block.m_mvp, gls.u_block.m_view_proj,
                gls.u_block.m_model);
  GL_RingUploadUniform(UBO_UNIFORMS, gl_static.uniform_buffer, &gls.u_block,
                       sizeof(gls.u_block), sizeof(gls.u_block));
  c.uniformUploads++;
}

static void shader_load_lights(void) {
  GLuint shadow_tex = GL_Shadow_DepthTexture();
  if (shadow_tex) {
    GL_BindTexture(TMU_SHADOW, shadow_tex);
    GL_BindTexture(TMU_SHADOW_CMP, shadow_tex);
    GL_BindSampler(TMU_SHADOW, GL_Shadow_RawSampler());
    GL_BindSampler(TMU_SHADOW_CMP, GL_Shadow_CompareSampler());
  }
  GLuint moment_tex = GL_Shadow_MomentTexture();
  if (moment_tex)
    GL_BindTexture(TMU_SHADOW_MOMENT, moment_tex);
  GLuint gi_tex = GL_GiGrid_Texture();
  if (gi_tex)
    GL_BindTexture(TMU_GI_GRID, gi_tex);
  GL_LightCookies_Bind();
  GL_Shadow_BindPageSsbo();

  const bool weapon_receiver =
      (glr.ppl_dlight_receiver_key & GL_DLIGHT_RECEIVER_WEAPON) != 0;
  if (glr.clustered_lights_active && !weapon_receiver) {
    /* Clustered fragment shaders read lights from SSBO_LIGHT_RECORDS, so only
     * the 144-byte header (num_dlights + cluster metadata) needs uploading. */
    memcpy(&gls.u_dlights, &gl_clustered_dlights_cache,
           offsetof(glUniformDlights_t, lights));
    GL_RingUploadUniform(UBO_DLIGHTS, gl_static.dlight_buffer, &gls.u_dlights,
                         offsetof(glUniformDlights_t, lights),
                         sizeof(gls.u_dlights));
    c.uniformUploads++;
    c.dlightUploads++;
    return;
  }

  // dlight bits changed, set up the buffer.
  // if you didn't modify dlights just leave the bits
  // # alone or set to 0.
  memset(&gls.u_dlights, 0, sizeof(gls.u_dlights));
  const int receiver_owner =
      (int)(glr.ppl_dlight_receiver_key & GL_DLIGHT_RECEIVER_OWNER_MASK);
  // View weapons stay excluded from the caster list, but they are valid
  // receivers: the hidden first-person body caster should be able to shadow
  // the held weapon under normal shadowmapped lights.
  gls.u_dlights.pad[0] = 0;

  int i = 0;
  int nl = min(q_countof(gls.u_dlights.lights), glr.fd.num_dlights);

  c.dlightsTotal += nl;

  r_light_cookies_params_t rcp;
  R_LightCookies_GetParams(&rcp);

  for (int n = 0; n < nl && glr.ppl_dlight_bits; n++) {
    if (!(glr.ppl_dlight_bits & BIT_ULL(n))) {
      c.dlightsNotUsed++;
      continue;
    }

    const dlight_t *dl = &glr.fd.dlights[n];

    vec3_t cull_origin;
    float cull_radius = GL_DlightCullRadius(dl, cull_origin);
    if (cull_radius <= 0.0f) {
      c.dlightsCulled++;
      continue;
    }

    VectorCopy(dl->origin, gls.u_dlights.lights[i].position);
    gls.u_dlights.lights[i].radius = dl->radius;
    VectorCopy(dl->color, gls.u_dlights.lights[i].color);
    gls.u_dlights.lights[i].color[3] = dl->intensity;
    const bool owner_weapon_spot =
        weapon_receiver && receiver_owner > 0 &&
        dl->light_type == DLIGHT_SPOT &&
        dl->shadow_owner_entity == receiver_owner;
    if (dl->light_type == DLIGHT_SPOT) {
      VectorCopy(dl->cone, gls.u_dlights.lights[i].cone);
      float cone_cos = dl->conecos;
      if (!owner_weapon_spot && fabsf(cone_cos) < 1e-4f) {
        cone_cos = 1e-4f;
      }
      gls.u_dlights.lights[i].cone[3] = owner_weapon_spot ? 0.0f : cone_cos;
    } else {
      gls.u_dlights.lights[i].cone[3] = 0.0f;
    }
    GL_Shadow_FillDlight(n, &gls.u_dlights.lights[i]);
    {
      int cidx = R_LightCookies_AssignDefaultCookie(dl, rcp.cookies_enabled, rcp.ies_enabled);
      gls.u_dlights.lights[i].shadow_pages1[3] =
          R_LightCookies_PackPages1W(owner_weapon_spot, cidx, dl->cookie_rotation);
    }

    i++;
  }

  gls.u_dlights.num_dlights = i;
  c.dlightsUsed += i;

  GL_RingUploadUniform(
      UBO_DLIGHTS, gl_static.dlight_buffer, &gls.u_dlights,
      offsetof(glUniformDlights_t, lights) +
          (sizeof(gls.u_dlights.lights[0]) * (size_t)gls.u_dlights.num_dlights),
      sizeof(gls.u_dlights));
  c.uniformUploads++;
  c.dlightUploads++;
}

static void shader_cluster_init(void) {
  gl_static.cluster_program = 0;
  memset(gl_static.cluster_buffer, 0, sizeof(gl_static.cluster_buffer));
  memset(gl_static.dlight_records_buffer, 0, sizeof(gl_static.dlight_records_buffer));
  if (!(gl_config.caps & QGL_CAP_COMPUTE_SHADER) ||
      !(gl_config.caps & QGL_CAP_SHADER_STORAGE) ||
      !qglDispatchCompute || !qglMemoryBarrier) {
    return;
  }

  sizebuf_t sb;
  SZ_Init(&sb, gl_shader_vs_buf, sizeof(gl_shader_vs_buf), "GLSL_CLUSTER");
  if (gl_config.ver_es) {
    SZ_Write(&sb, CONST_STR_LEN("#version 310 es\n"));
  } else {
    SZ_Write(&sb, CONST_STR_LEN("#version 430\n"));
  }
  SZ_Write(&sb, CONST_STR_LEN(
      "layout(local_size_x = 8, local_size_y = 4, local_size_z = 2) in;\n"
      "struct dlight_t {\n"
      "  vec3 position; float radius;\n"
      "  vec4 color; vec4 cone;\n"
      "  vec4 shadow_pages0; vec4 shadow_pages1;\n"
      "};\n"
      "layout(std140) uniform DynamicLights {\n"
      "  int num_dlights; int receiver_flags; int dpad_2; int dpad_3;\n"
      "  vec4 cluster_view_right;\n"
      "  vec4 cluster_view_up;\n"
      "  vec4 cluster_view_forward;\n"
      "  vec4 cluster_view_origin;\n"
      "  vec4 cluster_viewport;\n"
      "  vec4 cluster_depth;\n"
      "  dlight_t dlights[" STRINGIFY(MAX_DLIGHTS) "];\n"
      "};\n"
      "layout(std430, binding = 2) writeonly buffer LightClusters {\n"
      "  uvec4 b_light_clusters[];\n"
      "};\n"
      "layout(std430, binding = 3) readonly buffer LightRecords {\n"
      "  dlight_t b_light_records[];\n"
      "};\n"
      "shared vec4 s_light_view[256];\n"
      "shared vec4 s_light_cone[256];\n"
      "shared float s_light_cone_sin[256];\n"
      "void main() {\n"
      "  int count = clamp(num_dlights, 0, 256);\n"
      "  uint lid = gl_LocalInvocationIndex;\n"
      "  for (uint idx = lid; int(idx) < count; idx += 64u) {\n"
      "    dlight_t dl = b_light_records[idx];\n"
      "    vec4 lc = dl.color;\n"
      "    float r = (lc.a != 0.0 && dot(lc.rgb, lc.rgb) > 0.0) ? dl.radius : 0.0;\n"
      "    vec3 delta = dl.position - cluster_view_origin.xyz;\n"
      "    s_light_view[idx] = vec4(\n"
      "      dot(cluster_view_right.xyz, delta),\n"
      "      dot(cluster_view_up.xyz, delta),\n"
      "      dot(cluster_view_forward.xyz, delta),\n"
      "      r);\n"
      "    vec4 cn = dl.cone;\n"
      "    if (cn.w > 0.0) {\n"
      "      vec3 dir_v = vec3(\n"
      "        dot(cluster_view_right.xyz, cn.xyz),\n"
      "        dot(cluster_view_up.xyz, cn.xyz),\n"
      "        dot(cluster_view_forward.xyz, cn.xyz));\n"
      "      float len = length(dir_v);\n"
      "      float cc = clamp(cn.w, 0.0, 0.9999);\n"
      "      s_light_cone[idx] = (len > 1e-4)\n"
      "        ? vec4(dir_v / len, cc)\n"
      "        : vec4(0.0, 0.0, 1.0, 0.0);\n"
      "      s_light_cone_sin[idx] = (len > 1e-4) ? sqrt(max(0.0, 1.0 - cc * cc)) : 0.0;\n"
      "    } else {\n"
      "      s_light_cone[idx] = vec4(0.0);\n"
      "      s_light_cone_sin[idx] = 0.0;\n"
      "    }\n"
      "  }\n"
      "  barrier();\n"
      "  uvec3 gid = gl_GlobalInvocationID;\n"
      "  if (gid.x >= 16u || gid.y >= 8u || gid.z >= 24u) return;\n"
      "  uint cluster_idx = gid.x + gid.y * 16u + gid.z * 128u;\n"
      "  if (count <= 0) {\n"
      "    b_light_clusters[cluster_idx * 2u] = uvec4(0u);\n"
      "    b_light_clusters[cluster_idx * 2u + 1u] = uvec4(0u);\n"
      "    return;\n"
      "  }\n"
      "  float z_near = cluster_depth.x;\n"
      "  float z_far = cluster_depth.y;\n"
      "  float log2_ratio = log2(z_far / max(z_near, 1e-4)) * (1.0 / 24.0);\n"
      "  float d_min = (gid.z == 0u) ? 0.0 : z_near * exp2(log2_ratio * float(gid.z));\n"
      "  float d_max = (gid.z == 23u) ? max(z_far * 4.0, 65536.0) : z_near * exp2(log2_ratio * float(gid.z + 1u));\n"
      "  float ndc_x0 = (float(gid.x) / 16.0) * 2.0 - 1.0;\n"
      "  float ndc_x1 = (float(gid.x + 1u) / 16.0) * 2.0 - 1.0;\n"
      "  float ndc_y0 = (float(gid.y) / 8.0) * 2.0 - 1.0;\n"
      "  float ndc_y1 = (float(gid.y + 1u) / 8.0) * 2.0 - 1.0;\n"
      "  float tan_x = cluster_view_right.w;\n"
      "  float tan_y = cluster_view_up.w;\n"
      "  float x0_n = ndc_x0 * tan_x * d_min; float x0_f = ndc_x0 * tan_x * d_max;\n"
      "  float x1_n = ndc_x1 * tan_x * d_min; float x1_f = ndc_x1 * tan_x * d_max;\n"
      "  float y0_n = ndc_y0 * tan_y * d_min; float y0_f = ndc_y0 * tan_y * d_max;\n"
      "  float y1_n = ndc_y1 * tan_y * d_min; float y1_f = ndc_y1 * tan_y * d_max;\n"
      "  vec3 bmin = vec3(min(x0_n, x0_f), min(y0_n, y0_f), d_min) - vec3(1.0);\n"
      "  vec3 bmax = vec3(max(x1_n, x1_f), max(y1_n, y1_f), d_max) + vec3(1.0);\n"
      "  vec3 bcenter = 0.5 * (bmin + bmax);\n"
      "  float bradius = length(0.5 * (bmax - bmin));\n"
      "  float bradius2 = bradius * bradius;\n"
      "  uint words[8];\n"
      "  for (int w = 0; w < 8; w++) words[w] = 0u;\n"
      "  for (int i = 0; i < count; i++) {\n"
      "    vec4 lv = s_light_view[i];\n"
      "    float r = lv.w;\n"
      "    if (r <= 0.0) continue;\n"
      "    vec3 q = clamp(lv.xyz, bmin, bmax);\n"
      "    vec3 d = lv.xyz - q;\n"
      "    if (dot(d, d) <= r * r) {\n"
      "      vec4 cn = s_light_cone[i];\n"
      "      if (cn.w > 0.0) {\n"
      "        vec3 v = bcenter - lv.xyz;\n"
      "        float v2 = dot(v, v);\n"
      "        if (v2 > bradius2) {\n"
      "          float d_len = sqrt(v2);\n"
      "          float sin_a = bradius / d_len;\n"
      "          float cos_a = sqrt(max(0.0, 1.0 - sin_a * sin_a));\n"
      "          float sin_t = s_light_cone_sin[i];\n"
      "          if (dot(v, cn.xyz) < d_len * (cn.w * cos_a - sin_t * sin_a)) continue;\n"
      "        }\n"
      "      }\n"
      "      words[uint(i) >> 5u] |= (1u << (uint(i) & 31u));\n"
      "    }\n"
      "  }\n"
      "  b_light_clusters[cluster_idx * 2u] = uvec4(words[0], words[1], words[2], words[3]);\n"
      "  b_light_clusters[cluster_idx * 2u + 1u] = uvec4(words[4], words[5], words[6], words[7]);\n"
      "}\n"));

  uint64_t aux_hash = 0;
  GLuint prog = GL_Shader_CacheLoadAux(UINT64_C(0x434C555354455231),
                                       (const char *)sb.data, sb.cursize,
                                       &aux_hash);
  if (!prog) {
    GLuint shader = create_shader(GL_COMPUTE_SHADER, &sb);
    if (!shader) {
      Com_WPrintf("OpenGL: clustered dynamic light compute shader unavailable; using UBO loop\n");
      return;
    }

    prog = qglCreateProgram();
    qglAttachShader(prog, shader);
    if (shader_cache_supported())
      qglProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    qglLinkProgram(prog);
    qglDeleteShader(shader);

    GLint status = 0;
    qglGetProgramiv(prog, GL_LINK_STATUS, &status);
    if (!status) {
      char buffer[MAX_STRING_CHARS];
      qglGetProgramInfoLog(prog, sizeof(buffer), NULL, buffer);
      Com_WPrintf("OpenGL: clustered dynamic light compute link failed: %s\n", buffer);
      qglDeleteProgram(prog);
      return;
    }
    GL_Shader_CacheStoreAux(UINT64_C(0x434C555354455231), aux_hash, prog);
  }

  if (!bind_uniform_block(prog, "DynamicLights", sizeof(gls.u_dlights),
                          UBO_DLIGHTS)) {
    qglDeleteProgram(prog);
    return;
  }

  qglGenBuffers(GL_RING_FRAMES, gl_static.cluster_buffer);
  qglGenBuffers(GL_RING_FRAMES, gl_static.dlight_records_buffer);
  for (unsigned s = 0; s < GL_RING_FRAMES; s++) {
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.cluster_buffer[s]);
    qglBufferData(GL_SHADER_STORAGE_BUFFER, R_LIGHT_CLUSTER_BUFFER_BYTES_SSBO, NULL,
                  GL_DYNAMIC_DRAW);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.dlight_records_buffer[s]);
    qglBufferData(GL_SHADER_STORAGE_BUFFER,
                  sizeof(glDlight_t) * R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO, NULL,
                  GL_DYNAMIC_DRAW);
  }
  qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_LIGHT_CLUSTERS,
                    gl_static.cluster_buffer[0]);
  qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_LIGHT_RECORDS,
                    gl_static.dlight_records_buffer[0]);
  qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

  gl_static.cluster_program = prog;
}

bool GL_ClusteredLights_Active(void) {
  return glr.clustered_lights_active;
}

void GL_RestoreShaderProgram(void) {
  if (gl_static.use_shaders && gl_static.programs) {
    shader_use_program(gls.state_bits & GLS_SHADER_MASK);
    gls.program_ext_bits = GL_EffectiveExtBits();
  } else if (qglUseProgram) {
    qglUseProgram(0);
  }
}

void GL_ClusteredLights_BeginFrame(int orig_dlights) {
  glr.clustered_lights_active = false;
  glr.ppl_bits &= ~GLS_CLUSTERED_LIGHTS;

  const unsigned ring = glr.drawframe % GL_RING_FRAMES;
  const GLuint cluster_buf = gl_static.cluster_buffer[ring];
  const GLuint records_buf = gl_static.dlight_records_buffer[ring];

  if (!gl_static.use_shaders || !gl_static.cluster_program ||
      !cluster_buf || !records_buf ||
      gl_config.hw_caps.effective_tier < R_TIER_MODERN ||
      !gl_clustered_lights || !gl_clustered_lights->integer ||
      !(glr.ppl_bits & GLS_DYNAMIC_LIGHTS) ||
      (glr.fd.rdflags & RDF_NOWORLDMODEL) ||
      !glr.fd.dlights || glr.fd.num_dlights <= 0) {
    return;
  }

  memset(&gls.u_dlights, 0, sizeof(gls.u_dlights));
  static glDlight_t ssbo_lights[R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO];
  const int max_lights = (int)min(gl_config.hw_caps.max_lights
                                      ? gl_config.hw_caps.max_lights
                                      : R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO,
                                  R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO);
  const int nl = min(max_lights, glr.fd.num_dlights);
  int count = 0;
  for (int n = 0; n < nl; n++) {
    const dlight_t *dl = &glr.fd.dlights[n];
    vec3_t cull_origin;
    if (GL_DlightCullRadius(dl, cull_origin) <= 0.0f) {
      c.dlightsCulled++;
      continue;
    }

    glDlight_t *dst = &ssbo_lights[count];
    memset(dst, 0, sizeof(*dst));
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
    GL_Shadow_FillDlight(n < orig_dlights ? n : -1, dst);
    {
      const bool owner_weapon_spot = (dst->shadow_pages1[3] > 0.5f);
      r_light_cookies_params_t rcp;
      R_LightCookies_GetParams(&rcp);
      int cidx = R_LightCookies_AssignDefaultCookie(dl, rcp.cookies_enabled, rcp.ies_enabled);
      dst->shadow_pages1[3] =
          R_LightCookies_PackPages1W(owner_weapon_spot, cidx, dl->cookie_rotation);
    }
    if (count < MAX_DLIGHTS) {
      gls.u_dlights.lights[count] = *dst;
    }
    count++;
  }

  if (count <= 0) {
    return;
  }

  gls.u_dlights.num_dlights = count;
  c.dlightsTotal += nl;
  c.dlightsUsed += count;

  float vp_x, vp_y, vp_w, vp_h;
  if (glr.framebuffer_bound) {
    vp_x = 0.0f;
    vp_y = 0.0f;
    vp_w = (float)max(glr.render_width, 1);
    vp_h = (float)max(glr.render_height, 1);
  } else {
    vp_x = (float)glr.fd.x;
    vp_y = (float)(r_config.height - (glr.fd.y + glr.fd.height));
    vp_w = (float)max(glr.fd.width, 1);
    vp_h = (float)max(glr.fd.height, 1);
  }
  const float znear = R_ClampZNear(gl_znear ? gl_znear->value : R_ZNEAR_DEFAULT);
  const float zfar = max(gl_static.world.size * 2.0f, 4096.0f);
  R_BuildLightClusterUniform(&glr.fd, znear, zfar, vp_x, vp_y, vp_w, vp_h,
                             1.0f, false, true, &gls.u_dlights.cluster);

  gl_clustered_dlights_cache = gls.u_dlights;

  const size_t upload_bytes = offsetof(glUniformDlights_t, lights);
  GL_RingUploadUniform(UBO_DLIGHTS, gl_static.dlight_buffer, &gls.u_dlights,
                       upload_bytes, sizeof(gls.u_dlights));
  c.uniformUploads++;
  c.dlightUploads++;

  qglBindBuffer(GL_SHADER_STORAGE_BUFFER, records_buf);
  qglBufferSubData(GL_SHADER_STORAGE_BUFFER, 0,
                   (GLsizeiptr)((size_t)count * sizeof(glDlight_t)),
                   ssbo_lights);
  qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);

  qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_LIGHT_CLUSTERS,
                    cluster_buf);
  qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_LIGHT_RECORDS,
                    records_buf);
  qglUseProgram(gl_static.cluster_program);
  qglDispatchCompute(R_LIGHT_CLUSTER_DISPATCH_X,
                     R_LIGHT_CLUSTER_DISPATCH_Y,
                     R_LIGHT_CLUSTER_DISPATCH_Z);
  qglMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
  shader_use_program(gls.state_bits & GLS_SHADER_MASK);

  GLuint shadow_tex = GL_Shadow_DepthTexture();
  if (shadow_tex) {
    GL_BindTexture(TMU_SHADOW, shadow_tex);
    GL_BindTexture(TMU_SHADOW_CMP, shadow_tex);
    GL_BindSampler(TMU_SHADOW, GL_Shadow_RawSampler());
    GL_BindSampler(TMU_SHADOW_CMP, GL_Shadow_CompareSampler());
  }
  GLuint moment_tex = GL_Shadow_MomentTexture();
  if (moment_tex)
    GL_BindTexture(TMU_SHADOW_MOMENT, moment_tex);
  GLuint gi_tex = GL_GiGrid_Texture();
  if (gi_tex)
    GL_BindTexture(TMU_GI_GRID, gi_tex);
  GL_LightCookies_Bind();
  GL_Shadow_BindPageSsbo();

  glr.clustered_lights_active = true;
  glr.ppl_bits |= GLS_CLUSTERED_LIGHTS;
  gls.dlight_bits = UINT64_MAX;
  gls.dlight_receiver_key = 0;
}

static void shader_load_matrix(GLenum mode, const GLfloat *matrix,
                               const GLfloat *view) {
  switch (mode) {
  case GL_MODELVIEW:
    memcpy(gls.u_block.m_model, matrix, sizeof(gls.u_block.m_model));
    memcpy(gls.view_matrix, view, sizeof(gls.view_matrix));
    break;
  case GL_PROJECTION:
    memcpy(gls.proj_matrix, matrix, sizeof(gls.proj_matrix));
    break;
  default:
    Q_assert(!"bad mode");
  }

  GL_MultMatrix(gls.u_block.m_view_proj, gls.proj_matrix, gls.view_matrix);
  gls.u_block_dirty = true;
}

static void shader_setup_2d(void) {
  gls.u_block.time = glr.fd.time;
  gls.u_block.modulate = 1.0f;
  gls.u_block.add = 0.0f;
  gls.u_block.intensity = 1.0f;
  gls.u_block.intensity2 = 1.0f;
  gls.u_block.refract_scale = 0.0f;
  gls.u_block.refract_pad = 0.0f;

  r_liquid_uw_warp_t uw_warp;
  R_Liquids_GetUnderwaterWarp(gl_waterwarp && gl_waterwarp->integer != 0,
                              glr.render_width > 0 ? glr.render_width : r_config.width,
                              glr.render_height > 0 ? glr.render_height : r_config.height,
                              &uw_warp);
  if (uw_warp.enabled) {
    gls.u_block.time = glr.fd.time * uw_warp.speed_rad;
    gls.u_block.w_amp[0] = uw_warp.amp_x;
    gls.u_block.w_amp[1] = uw_warp.amp_y;
    gls.u_block.w_phase[0] = uw_warp.phase_x;
    gls.u_block.w_phase[1] = uw_warp.phase_y;
  } else {
    gls.u_block.w_amp[0] = 0.0025f;
    gls.u_block.w_amp[1] = 0.0025f;
    gls.u_block.w_phase[0] = M_PIf * 10;
    gls.u_block.w_phase[1] = M_PIf * 10;
  }
}

static void shader_setup_fog(void) {
  const bool linear_pipe = GL_IsLinearPipeline();
  const bool fog_enabled = gl_fog && gl_fog->integer > 0;
  const bool vol_replace_fog = fog_enabled && R_Volumetrics_ReplacesMapFog() &&
                               !(glr.fd.rdflags & RDF_NOWORLDMODEL);
  if (!(glr.fog_bits | glr.fog_bits_sky) && !vol_replace_fog) {
    Vector4Clear(gls.u_block.fog_color);
    gls.u_block.fog_sky_factor = 0.0f;
    gls.u_block.heightfog_density = 0.0f;
    gls.u_block.heightfog_falloff = 0.0f;
    return;
  }

  R_Fog_ColorToPipeline(glr.fd.fog.color, linear_pipe, gls.u_block.fog_color);
  gls.u_block.fog_color[3] = (glr.fog_bits & GLS_FOG_GLOBAL) ? (glr.fd.fog.density / 64.0f) : 0.0f;
  gls.u_block.fog_sky_factor = (glr.fog_bits_sky & GLS_FOG_SKY) ? glr.fd.fog.sky_factor : 0.0f;

  /* Keep heightfog gradient endpoints in authored sRGB so the height gradient
   * and extinction multiply preserve exact retail Q2RE hues before linearizing
   * in write_height_fog() when the linear HDR pipeline is active. */
  R_Fog_ColorToPipeline(glr.fd.heightfog.start.color, false, gls.u_block.heightfog_start);
  gls.u_block.heightfog_start[3] = glr.fd.heightfog.start.dist;

  R_Fog_ColorToPipeline(glr.fd.heightfog.end.color, false, gls.u_block.heightfog_end);
  gls.u_block.heightfog_end[3] = glr.fd.heightfog.end.dist;

  gls.u_block.heightfog_density = (glr.fog_bits & GLS_FOG_HEIGHT) ? glr.fd.heightfog.density : 0.0f;
  gls.u_block.heightfog_falloff = (glr.fog_bits & GLS_FOG_HEIGHT) ? glr.fd.heightfog.falloff : 0.0f;
}

static void shader_setup_3d(void) {
  float modulate = Cvar_ClampValue(gl_modulate, 0.0f, 1e6f);
  float world_modulate = Cvar_ClampValue(gl_modulate_world, 0.0f, 1e6f);
  if (Com_GameUsesQ1Runtime() && !Q1_CL_OverbrightEnabled()) {
    world_modulate *= 0.5f;
  }
  float intensity = Cvar_ClampValue(gl_intensity, 1.0f, 5.0f);
  float glow_intensity =
      Cvar_ClampValue(gl_glowmap_intensity, 0.0f, 10.0f);

  gls.u_block.time = glr.fd.time;
  gls.u_block.modulate =
      modulate * world_modulate * gl_static.identity_light;
  gls.u_block.add = Cvar_ClampValue(
      r_lightmap_brightness ? r_lightmap_brightness : gl_brightness, -1.0f,
      1.0f);
  gls.u_block.intensity = intensity;
  gls.u_block.intensity2 = intensity * glow_intensity;
  gls.u_block.refract_scale = Cvar_ClampValue(gl_warp_refraction, 0.0f, 2.0f);
  gls.u_block.refract_pad = 0.0f;

  gls.u_block.w_amp[0] = 0.0625f;
  gls.u_block.w_amp[1] = 0.0625f;
  gls.u_block.w_phase[0] = 4;
  gls.u_block.w_phase[1] = 4;

  gls.dlight_bits = 0;

  int refract_w = glr.framebuffer_bound ? glr.render_width : r_config.width;
  int refract_h = glr.framebuffer_bound ? glr.render_height : r_config.height;
  gls.u_block.crt_texel[0] = refract_w > 0 ? (1.0f / (float)refract_w) : 0.0f;
  gls.u_block.crt_texel[1] = refract_h > 0 ? (1.0f / (float)refract_h) : 0.0f;
  gls.u_block.crt_texel[2] = (float)refract_w;
  gls.u_block.crt_texel[3] = (float)refract_h;

  shader_setup_fog();

  R_RotateForSky();

  // setup default matrices for world
  memcpy(gls.u_block.m_sky, glr.skymatrix, sizeof(gls.u_block.m_sky));
  memcpy(gls.u_block.m_model, gl_identity, sizeof(gls.u_block.m_model));

  VectorCopy(glr.fd.vieworg, gls.u_block.vieworg);
  {
    vec3_t viewaxis[3];
    AnglesToAxis(glr.fd.viewangles, viewaxis);
    VectorCopy(viewaxis[0], gls.u_block.viewdir);
    gls.u_block.viewdir[3] = 0.0f;
  }

  gls.u_block_dirty = true;
}

static void shader_disable_state(void) {
  qglActiveTexture(GL_TEXTURE0 + TMU_LUT);
  qglBindTexture(GL_TEXTURE_2D, 0);

  qglActiveTexture(GL_TEXTURE0 + TMU_EXPOSURE);
  qglBindTexture(GL_TEXTURE_2D, 0);

  qglActiveTexture(GL_TEXTURE2);
  qglBindTexture(GL_TEXTURE_2D, 0);

  qglActiveTexture(GL_TEXTURE1);
  qglBindTexture(GL_TEXTURE_2D, 0);

  qglActiveTexture(GL_TEXTURE0);
  qglBindTexture(GL_TEXTURE_2D, 0);

  qglBindTexture(GL_TEXTURE_CUBE_MAP, 0);

  for (int i = 0; i < VERT_ATTR_COUNT; i++)
    qglDisableVertexAttribArray(i);
}

static void shader_clear_state(void) {
  shader_disable_state();
  gls.ext_bits = GLSEXT_NONE;
  gls.program_ext_bits = GLSEXT_NONE;
  shader_use_program(GLS_DEFAULT);
}

static void shader_update_blur(void) {
  uint32_t base_height =
      (uint32_t)(glr.render_height ? glr.render_height
                                   : (glr.fd.height ? glr.fd.height : 1));
  int downscale =
      (gl_bloom && gl_bloom->integer && gl_bloom_downscale)
          ? R_Bloom_ClampDownscale(gl_bloom_downscale->integer)
          : R_BLOOM_DEFAULT_DOWNSCALE;
  int levels = gl_bloom_levels
                   ? R_Bloom_ClampLevels(gl_bloom_levels->integer)
                   : R_BLOOM_DEFAULT_LEVELS;
  /* In single-level mode (levels == 1), sigma drives the full separable
   * Gaussian width; in multi-level pyramid mode (levels >= 2), extra
   * iterations (> 1) apply a compact 5-tap (sigma = 1.0) refinement blur. */
  float sigma = (levels > 1)
                    ? 1.0f
                    : R_Bloom_CalcEffectiveSigma(gl_bloom_sigma->value,
                                                 base_height, downscale);
  if (gl_static.bloom_sigma == sigma)
    return;

  gl_static.bloom_sigma = sigma;
  memset(&gls.u_blur, 0, sizeof(gls.u_blur));

  r_bloom_gaussian_kernel_t kernel;
  R_Bloom_BuildSymmetricGaussian(sigma, MAX_RADIUS, &kernel);
  gls.u_blur.params[0] = (float)kernel.tap_count;
  gls.u_blur.params[1] = kernel.sigma;
  for (int i = 0; i < kernel.tap_count; i++) {
    int pair = i >> 1;
    if ((i & 1) == 0) {
      gls.u_blur.taps[pair][0] = kernel.offsets[i];
      gls.u_blur.taps[pair][1] = kernel.weights[i];
    } else {
      gls.u_blur.taps[pair][2] = kernel.offsets[i];
      gls.u_blur.taps[pair][3] = kernel.weights[i];
    }
  }

  if (gl_static.blur_buffer) {
    GL_BindBuffer(GL_UNIFORM_BUFFER, gl_static.blur_buffer);
    GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_BLUR, gl_static.blur_buffer);
    qglBufferSubData(GL_UNIFORM_BUFFER, 0, sizeof(gls.u_blur), &gls.u_blur);
  }
}

static void gl_bloom_sigma_changed(cvar_t *self) {
  (void)self;
  if (gl_static.blur_buffer)
    shader_update_blur();
}

typedef struct {
  glProgramKey_t pkey;
  uint64_t       source_hash;
  GLuint         program;
  GLuint         shader_v;
  GLuint         shader_f;
} gl_warmup_pending_t;

static glProgramKey_t shader_canonicalize_key(glProgramKey_t pkey) {
  pkey.core_bits = shader_normalize_bits(pkey.core_bits);
  if (pkey.ext_bits & (GLSEXT_PLAYER_RIMLIGHT | GLSEXT_PLAYER_OUTLINE)) {
    if (!(pkey.core_bits & GLS_MESH_ANY)) {
      pkey.ext_bits &= ~(GLSEXT_PLAYER_RIMLIGHT | GLSEXT_PLAYER_OUTLINE);
    } else if (pkey.ext_bits & GLSEXT_PLAYER_OUTLINE) {
      pkey.core_bits &= ~GLS_DYNAMIC_LIGHT_MASK;
      pkey.ext_bits &= ~(GLSEXT_PLAYER_RIMLIGHT | GLSEXT_PBR_MATERIAL);
    }
  }
  if (pkey.ext_bits & GLSEXT_DEFERRED_CAUSTICS) {
    pkey.core_bits = GLS_DEFAULT;
    pkey.ext_bits = GLSEXT_DEFERRED_CAUSTICS;
  } else if (pkey.ext_bits & GLSEXT_LAVA_HEAT_HAZE) {
    pkey.core_bits = GLS_DEFAULT;
    pkey.ext_bits = GLSEXT_LAVA_HEAT_HAZE;
  } else if (pkey.ext_bits & GLSEXT_VOLUMETRIC_OPAQUE) {
    pkey.core_bits &= GLS_BLOOM_GENERATE;
    pkey.ext_bits = GLSEXT_VOLUMETRIC_OPAQUE;
  } else if (pkey.ext_bits & GLSEXT_FX_DISTORTION) {
    pkey.core_bits &= (GLS_BLOOM_GENERATE | GLS_FOG_GLOBAL);
    pkey.ext_bits = GLSEXT_FX_DISTORTION;
  } else if (pkey.ext_bits & GLSEXT_ENHANCED_FX) {
    pkey.core_bits &= (GLS_BLOOM_GENERATE | GLS_DYNAMIC_LIGHT_MASK | GLS_FOG_MASK);
    pkey.ext_bits &= (GLSEXT_ENHANCED_FX | GLSEXT_VOLUMETRIC_FOG);
  } else if (pkey.ext_bits & GLSEXT_BLOOD_DECALS) {
    pkey.core_bits &= (GLS_BLOOM_GENERATE | GLS_DYNAMIC_LIGHT_MASK | GLS_FOG_MASK);
    pkey.ext_bits = GLSEXT_BLOOD_DECALS;
  }
  pkey.key_version = GL_PROGRAM_KEY_VERSION;
  return pkey;
}

/* Submit all cache-miss warmup shaders/programs back-to-back before querying
 * GL_COMPILE_STATUS / GL_LINK_STATUS so GL_KHR_parallel_shader_compile can
 * compile and link them concurrently across driver threads. */
static void shader_prewarm_batch(const glStateBits_t *keys, size_t count) {
  if (!keys || !count || count > 16)
    return;

  gl_warmup_pending_t pending[16];
  size_t num_pending = 0;
  const uint64_t ext_bits = GL_EffectiveExtBits();
  sizebuf_t sb_v, sb_f;

  for (size_t i = 0; i < count; i++) {
    glProgramKey_t pkey = shader_canonicalize_key(
        GL_MakeProgramKey(keys[i] & GLS_SHADER_MASK, ext_bits, 0u));
    GLuint *existing = HashMap_Lookup(GLuint, gl_static.programs, &pkey);
    if (existing && *existing)
      continue;

    SZ_Init(&sb_v, gl_shader_vs_buf, sizeof(gl_shader_vs_buf), "GLSL_VS");
    write_vertex_shader(&sb_v, pkey.core_bits, pkey.ext_bits);
    SZ_Init(&sb_f, gl_shader_fs_buf, sizeof(gl_shader_fs_buf), "GLSL_FS");
    write_fragment_shader(&sb_f, pkey.core_bits, pkey.ext_bits);

    uint64_t source_hash = UINT64_C(14695981039346656037);
    source_hash = shader_fnv1a_update(source_hash, &pkey, sizeof(pkey));
    source_hash = shader_fnv1a_update(source_hash, sb_v.data, sb_v.cursize);
    source_hash = shader_fnv1a_update(source_hash, sb_f.data, sb_f.cursize);

    /* Fast path: load directly from program binary cache without compiling */
    if (shader_cache_supported() && gl_program_cache.entries) {
      glShaderCacheEntry_t *entry =
          HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &pkey);
      if (entry && entry->data && entry->size > 0 &&
          entry->source_hash == source_hash &&
          shader_cache_format_valid(entry->format)) {
        GLuint prog = qglCreateProgram();
        if (prog) {
          qglProgramBinary(prog, entry->format, entry->data, (GLsizei)entry->size);
          GLint status = 0;
          qglGetProgramiv(prog, GL_LINK_STATUS, &status);
          if (status && shader_bind_program_resources(prog, pkey)) {
            gl_program_cache.hits++;
            if (existing)
              *existing = prog;
            else
              HashMap_Insert(gl_static.programs, &pkey, &prog);
            continue;
          }
          qglDeleteProgram(prog);
        }
      }
    }

    GLuint prog = qglCreateProgram();
    GLuint sv = qglCreateShader(GL_VERTEX_SHADER);
    GLuint sf = qglCreateShader(GL_FRAGMENT_SHADER);
    if (!prog || !sv || !sf) {
      if (sv) qglDeleteShader(sv);
      if (sf) qglDeleteShader(sf);
      if (prog) qglDeleteProgram(prog);
      continue;
    }

    const GLchar *vd = (const GLchar *)sb_v.data;
    GLint vs = sb_v.cursize;
    qglShaderSource(sv, 1, &vd, &vs);
    qglCompileShader(sv);

    const GLchar *fd = (const GLchar *)sb_f.data;
    GLint fs = sb_f.cursize;
    qglShaderSource(sf, 1, &fd, &fs);
    qglCompileShader(sf);

    qglAttachShader(prog, sv);
    qglAttachShader(prog, sf);
    shader_bind_attrib_locations(prog, pkey.core_bits, pkey.ext_bits);
    if (shader_cache_supported())
      qglProgramParameteri(prog, GL_PROGRAM_BINARY_RETRIEVABLE_HINT, GL_TRUE);
    qglLinkProgram(prog);

    pending[num_pending++] = (gl_warmup_pending_t){
        .pkey = pkey,
        .source_hash = source_hash,
        .program = prog,
        .shader_v = sv,
        .shader_f = sf,
    };
  }

  /* Collect all concurrently linked programs */
  for (size_t i = 0; i < num_pending; i++) {
    gl_warmup_pending_t *p = &pending[i];
    qglDeleteShader(p->shader_v);
    qglDeleteShader(p->shader_f);

    GLint status = 0;
    qglGetProgramiv(p->program, GL_LINK_STATUS, &status);
    if (!status) {
      qglDeleteProgram(p->program);
      continue;
    }
    if (shader_cache_supported()) {
      gl_program_cache.misses++;
      shader_cache_store(p->pkey, p->source_hash, p->program);
    }
    if (!shader_bind_program_resources(p->program, p->pkey)) {
      qglDeleteProgram(p->program);
      continue;
    }
    GLuint *existing = HashMap_Lookup(GLuint, gl_static.programs, &p->pkey);
    if (existing)
      *existing = p->program;
    else
      HashMap_Insert(gl_static.programs, &p->pkey, &p->program);
  }
}

static void shader_init(void) {
  gl_bloom_sigma = Cvar_Get("gl_bloom_sigma", "8.0", CVAR_ARCHIVE);
  gl_bloom_sigma->changed = gl_bloom_sigma_changed;
  gl_shader_cache = Cvar_Get("gl_shader_cache", "1", CVAR_ARCHIVE);
  gl_clustered_lights = Cvar_Get("r_clustered_lights", "1", CVAR_ARCHIVE);

  if ((gl_config.caps & QGL_CAP_PARALLEL_SHADER_COMPILE) &&
      qglMaxShaderCompilerThreadsKHR) {
    qglMaxShaderCompilerThreadsKHR(0xFFFFFFFFu);
  }

  shader_cache_init();

  gl_static.programs =
      HashMap_TagCreate(glProgramKey_t, GLuint, GL_ProgramKey_Hash,
                        GL_ProgramKey_Equal, TAG_RENDERER);

  qglGenBuffers(1, &gl_static.uniform_buffer);
  GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_UNIFORMS, gl_static.uniform_buffer);
  qglBufferData(GL_UNIFORM_BUFFER, sizeof(gls.u_block), NULL, GL_DYNAMIC_DRAW);

#if USE_MD5
  if (gl_config.caps & QGL_CAP_SKELETON_MASK) {
    qglGenBuffers(1, &gl_static.skeleton_buffer);
    GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_SKELETON,
                      gl_static.skeleton_buffer);

    if ((gl_config.caps & QGL_CAP_SKELETON_MASK) == QGL_CAP_BUFFER_TEXTURE)
      qglGenTextures(2, gl_static.skeleton_tex);
  }
#endif

  if (gl_config.ver_gl >= QGL_VER(3, 2))
    qglEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

  qglGenBuffers(1, &gl_static.dlight_buffer);
  GL_BindBuffer(GL_UNIFORM_BUFFER, gl_static.dlight_buffer);
  GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_DLIGHTS, gl_static.dlight_buffer);
  qglBufferData(GL_UNIFORM_BUFFER, sizeof(gls.u_dlights), NULL,
                GL_DYNAMIC_DRAW);

  qglGenBuffers(1, &gl_static.shadow_buffer);
  GL_BindBuffer(GL_UNIFORM_BUFFER, gl_static.shadow_buffer);
  GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_SHADOWS, gl_static.shadow_buffer);
  qglBufferData(GL_UNIFORM_BUFFER, sizeof(gls.u_shadows), NULL,
                GL_DYNAMIC_DRAW);

  if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
    qglGenBuffers(GL_RING_FRAMES, gl_static.shadow_pages_ssbo);
    for (unsigned s = 0; s < GL_RING_FRAMES; s++) {
      qglBindBuffer(GL_SHADER_STORAGE_BUFFER, gl_static.shadow_pages_ssbo[s]);
      qglBufferData(GL_SHADER_STORAGE_BUFFER,
                    sizeof(glShadowPage_t) * GL_SHADOW_MAX_PAGES, NULL,
                    GL_DYNAMIC_DRAW);
    }
    qglBindBufferBase(GL_SHADER_STORAGE_BUFFER, SSBO_SHADOW_PAGES,
                      gl_static.shadow_pages_ssbo[0]);
    qglBindBuffer(GL_SHADER_STORAGE_BUFFER, 0);
  }

  qglGenBuffers(1, &gl_static.blur_buffer);
  GL_BindBuffer(GL_UNIFORM_BUFFER, gl_static.blur_buffer);
  GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_BLUR, gl_static.blur_buffer);
  memset(&gls.u_blur, 0, sizeof(gls.u_blur));
  qglBufferData(GL_UNIFORM_BUFFER, sizeof(gls.u_blur), &gls.u_blur,
                GL_DYNAMIC_DRAW);
  gl_static.bloom_sigma = -1.0f;
  shader_update_blur();
  shader_cluster_init();

  // precache common shader permutations (hits disk binary cache on warm starts).
  // Skip eager warmup on software/virtualized or D3D12-layered Mesa drivers
  // where synchronously linking all heavy uber-shader permutations at startup
  // can stall for tens of seconds; programs still compile lazily on first use.
  const bool skip_prewarm =
      gl_config.hw_caps.info.gpu_class == R_GPU_CLASS_SOFTWARE ||
      gl_config.hw_caps.info.gpu_class == R_GPU_CLASS_VIRTUAL ||
      Q_stristr(gl_config.renderer, "d3d12") != NULL ||
      Q_stristr(gl_config.renderer, "llvmpipe") != NULL ||
      Q_stristr(gl_config.renderer, "softpipe") != NULL ||
      Q_stristr(gl_config.renderer, "swrast") != NULL;
  if (!skip_prewarm) {
    glStateBits_t warmup_keys[12];
    size_t num_warmup = 0;
    warmup_keys[num_warmup++] = GLS_DEFAULT;
    warmup_keys[num_warmup++] = GLS_LIGHTMAP_ENABLE;
    warmup_keys[num_warmup++] = GLS_LIGHTMAP_ENABLE | GLS_DYNAMIC_LIGHTS | GLS_SHADOW_FILTER_PCF;
    warmup_keys[num_warmup++] = GLS_LIGHTMAP_ENABLE | GLS_GLOWMAP_ENABLE | GLS_DYNAMIC_LIGHTS | GLS_SHADOW_FILTER_PCF;
    warmup_keys[num_warmup++] = GLS_MESH_MD2 | GLS_MESH_LERP | GLS_DYNAMIC_LIGHTS | GLS_SHADOW_FILTER_PCF;
    if (gl_bloom && gl_bloom->integer) {
      warmup_keys[num_warmup++] = GLS_TEXTURE_REPLACE | GLS_BLUR_GAUSS;
      warmup_keys[num_warmup++] = GLS_TEXTURE_REPLACE | GLS_BLOOM_PREFILTER;
      warmup_keys[num_warmup++] = GLS_TEXTURE_REPLACE | GLS_BLOOM_DOWNSAMPLE;
      warmup_keys[num_warmup++] = GLS_TEXTURE_REPLACE | GLS_BLOOM_UPSAMPLE;
      warmup_keys[num_warmup++] = GLS_TEXTURE_REPLACE | GLS_POSTFX | GLS_BLOOM_OUTPUT;
    }
    if ((gl_bloom && gl_bloom->integer) || (gl_hdr && gl_hdr->integer)) {
      warmup_keys[num_warmup++] = GLS_TEXTURE_REPLACE | GLS_POSTFX;
    }
#if USE_MD5
    if ((gl_config.caps & QGL_CAP_SKELETON_MASK) && (!gl_md5_load || gl_md5_load->integer)) {
      warmup_keys[num_warmup++] = GLS_MESH_MD5 | GLS_DYNAMIC_LIGHTS | GLS_SHADOW_FILTER_PCF;
    }
#endif
    shader_prewarm_batch(warmup_keys, num_warmup);
  }
  shader_use_program(GLS_DEFAULT);

  gl_per_pixel_lighting = Cvar_Get("gl_per_pixel_lighting", "1", 0);
}

static void shader_shutdown(void) {
  shader_disable_state();
  qglUseProgram(0);

  gl_bloom_sigma->changed = NULL;

  shader_cache_shutdown();

  if (gl_static.programs) {
    uint32_t map_size = HashMap_Size(gl_static.programs);
    for (int i = 0; i < map_size; i++) {
      GLuint *prog = HashMap_GetValue(GLuint, gl_static.programs, i);
      qglDeleteProgram(*prog);
    }
    HashMap_Destroy(gl_static.programs);
    gl_static.programs = NULL;
  }

  if (gl_static.uniform_buffer) {
    qglDeleteBuffers(1, &gl_static.uniform_buffer);
    gl_static.uniform_buffer = 0;
  }
  if (gl_static.dlight_buffer) {
    qglDeleteBuffers(1, &gl_static.dlight_buffer);
    gl_static.dlight_buffer = 0;
  }
  if (gl_static.shadow_buffer) {
    qglDeleteBuffers(1, &gl_static.shadow_buffer);
    gl_static.shadow_buffer = 0;
  }
  if (gl_static.shadow_pages_ssbo[0]) {
    qglDeleteBuffers(GL_RING_FRAMES, gl_static.shadow_pages_ssbo);
    memset(gl_static.shadow_pages_ssbo, 0, sizeof(gl_static.shadow_pages_ssbo));
  }
  GL_GiGrid_Shutdown();
  if (gl_static.blur_buffer) {
    qglDeleteBuffers(1, &gl_static.blur_buffer);
    gl_static.blur_buffer = 0;
  }
  if (gl_static.cluster_program) {
    qglDeleteProgram(gl_static.cluster_program);
    gl_static.cluster_program = 0;
  }
  if (gl_static.cluster_buffer[0]) {
    qglDeleteBuffers(GL_RING_FRAMES, gl_static.cluster_buffer);
    memset(gl_static.cluster_buffer, 0, sizeof(gl_static.cluster_buffer));
  }
  if (gl_static.dlight_records_buffer[0]) {
    qglDeleteBuffers(GL_RING_FRAMES, gl_static.dlight_records_buffer);
    memset(gl_static.dlight_records_buffer, 0, sizeof(gl_static.dlight_records_buffer));
  }

#if USE_MD5
  if (gl_static.skeleton_buffer) {
    qglDeleteBuffers(1, &gl_static.skeleton_buffer);
    gl_static.skeleton_buffer = 0;
  }
  if (gl_static.skeleton_tex[0] || gl_static.skeleton_tex[1]) {
    qglDeleteTextures(2, gl_static.skeleton_tex);
    gl_static.skeleton_tex[0] = gl_static.skeleton_tex[1] = 0;
  }
#endif

  if (gl_config.ver_gl >= QGL_VER(3, 2))
    qglDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
}

static bool shader_use_per_pixel_lighting(void) {
  return gl_per_pixel_lighting->integer != 0 ||
         (glr.ppl_bits & GLS_DYNAMIC_LIGHTS) != 0;
}

const glbackend_t backend_shader = {
    .name = "GLSL",

    .init = shader_init,
    .shutdown = shader_shutdown,
    .clear_state = shader_clear_state,
    .setup_2d = shader_setup_2d,
    .setup_3d = shader_setup_3d,

    .load_matrix = shader_load_matrix,
    .load_uniforms = shader_load_uniforms,
    .update_blur = shader_update_blur,

    .state_bits = shader_state_bits,
    .array_bits = shader_array_bits,

    .array_pointers = shader_array_pointers,
    .tex_coord_pointer = shader_tex_coord_pointer,

    .color = shader_color,
    .use_per_pixel_lighting = shader_use_per_pixel_lighting,
    .load_lights = shader_load_lights};
