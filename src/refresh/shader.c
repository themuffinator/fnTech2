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

#include "gl.h"
#include "common/sizebuf.h"

#define MAX_SHADER_CHARS 65536

#define GLSL(x) SZ_Write(buf, CONST_STR_LEN(#x "\n"));
#define GLSF(x) SZ_Write(buf, CONST_STR_LEN(x))
#define GLSP(...) shader_printf(buf, __VA_ARGS__)

static cvar_t *gl_bloom_sigma;
static cvar_t *gl_shader_cache;
cvar_t *gl_per_pixel_lighting;

#define GL_SHADER_CACHE_MAGIC           0x32544E46u // "FNT2"
#define GL_SHADER_CACHE_VERSION         1u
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
  glStateBits_t bits;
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
  const char *dir = (fs_gamedir && *fs_gamedir) ? fs_gamedir : NULL;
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
      glStateBits_t, glShaderCacheEntry_t, HashInt64, NULL, TAG_RENDERER);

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
        HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &eh.bits);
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
      HashMap_Insert(gl_program_cache.entries, &eh.bits, &entry);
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

static void shader_cache_store(glStateBits_t bits, uint64_t source_hash,
                               GLuint program) {
  if (!shader_cache_supported() || !gl_program_cache.entries)
    return;

  GLint bin_len = 0;
  qglGetProgramiv(program, GL_PROGRAM_BINARY_LENGTH, &bin_len);
  if (bin_len <= 0 || (uint32_t)bin_len > GL_SHADER_CACHE_MAX_ENTRY_BYTES)
    return;

  glShaderCacheEntry_t *existing =
      HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &bits);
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
    HashMap_Insert(gl_program_cache.entries, &bits, &entry);
  }
  gl_program_cache.total_bytes += (uint32_t)written;
  gl_program_cache.dirty = true;
}

static void shader_cache_shutdown(void) {
  if (gl_program_cache.entries) {
    uint32_t count = HashMap_Size(gl_program_cache.entries);
    if (gl_program_cache.dirty && shader_cache_supported() && count > 0) {
      char path[MAX_OSPATH];
      if (shader_cache_build_path(path, sizeof(path))) {
        FS_CreatePath(path);
        FILE *fp = fopen(path, "wb");
        if (fp) {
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
          (void)fwrite(&hdr, sizeof(hdr), 1, fp);
          for (uint32_t i = 0; i < count; i++) {
            glStateBits_t *bits =
                HashMap_GetKey(glStateBits_t, gl_program_cache.entries, i);
            glShaderCacheEntry_t *e =
                HashMap_GetValue(glShaderCacheEntry_t, gl_program_cache.entries, i);
            if (!bits || !e || !e->data || !e->size)
              continue;
            glShaderCacheEntryHeader_t eh = {
                .bits = *bits,
                .source_hash = e->source_hash,
                .binary_format = e->format,
                .binary_size = e->size,
            };
            (void)fwrite(&eh, sizeof(eh), 1, fp);
            (void)fwrite(e->data, 1, e->size, fp);
          }
          fclose(fp);
          Com_DPrintf("GL shader cache: saved %u programs (%u bytes, %u hits, %u misses)\n",
                      valid_count, gl_program_cache.total_bytes,
                      gl_program_cache.hits, gl_program_cache.misses);
        }
      }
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

q_printf(2, 3) static void shader_printf(sizebuf_t *buf, const char *fmt, ...) {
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

static void write_header(sizebuf_t *buf, glStateBits_t bits) {
#if USE_MD5
  if (bits & GLS_MESH_MD5 && gl_config.caps & QGL_CAP_SHADER_STORAGE) {
    if (gl_config.ver_es)
      GLSF("#version 310 es\n");
    else
      GLSF("#version 430\n");
  } else
#endif
      if (gl_config.ver_es) {
    GLSF("#version 300 es\n");
  } else if (gl_config.ver_sl >= QGL_VER(1, 40)) {
    GLSF("#version 140\n");
  } else {
    GLSF("#version 130\n");
    GLSF("#extension GL_ARB_uniform_buffer_object : require\n");
  }

  if (gl_config.ver_es) {
    GLSL(precision mediump float;)
    if (bits & GLS_MESH_ANY)
      GLSL(precision mediump int;)
  }
}

static void write_block(sizebuf_t *buf, glStateBits_t bits) {
  GLSF("layout(std140) uniform Uniforms {\n");
  GLSL(mat4 m_model; mat4 m_view; mat4 m_proj;);

  if (bits & GLS_MESH_ANY) {
    GLSL(vec3 u_old_scale; vec3 u_new_scale; vec3 u_translate; vec3 u_shadedir;
         vec4 u_color; vec4 pad_0; float pad_1; float pad_2; float pad_3;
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
       vec4 u_postfx_bloom; vec4 u_postfx_bloom2; vec4 u_postfx_hdr;
       vec4 u_postfx_color; vec4 u_postfx_tint; vec4 u_postfx_auto;
       vec4 u_postfx_split_shadow; vec4 u_postfx_split_highlight;
       vec4 u_postfx_split_params; vec4 u_postfx_lut; vec4 u_viewdir;)
  GLSF("};\n");
}

static void write_dynamic_light_block(sizebuf_t *buf) {
  GLSL(struct dlight_t {
    vec3 position;
    float radius;
    vec4 color;
    vec4 cone;
    vec4 shadow_pages0;
    vec4 shadow_pages1;
  };)
  GLSF("#define DLIGHT_CUTOFF 64\n");
  GLSF("layout(std140) uniform DynamicLights {\n");
  GLSF("#define MAX_DLIGHTS " STRINGIFY(MAX_DLIGHTS) "\n");
  GLSL(int num_dlights; int receiver_flags; int dpad_2; int dpad_3;
       dlight_t dlights[MAX_DLIGHTS];)
  GLSF("};\n");
  GLSF("#define RECEIVER_NO_SHADOWS 1\n");
}

static void write_shadow_page_block(sizebuf_t *buf) {
  GLSL(struct shadow_page_t {
    mat4 matrix;
    vec4 params;
  };)
  GLSF("layout(std140) uniform ShadowPages {\n");
  GLSF("#define MAX_SHADOW_PAGES " STRINGIFY(GL_SHADOW_MAX_PAGES) "\n");
  GLSL(vec4 shadow_global;
       vec4 shadow_sun;
       shadow_page_t shadow_pages[MAX_SHADOW_PAGES];)
  GLSF("};\n");
  GLSL(uniform sampler2DArray u_shadowmap;
       uniform sampler2DArray u_shadowmoments;)
}

static void write_dynamic_lights(sizebuf_t *buf) {
  GLSL(float shadow_raw_depth(int page, vec2 uv) {
    return texture(u_shadowmap, vec3(uv, float(page))).r;
  })

  GLSF("#define SHADOW_VISIBILITY_EXPONENT "
       GL_SHADOW_VISIBILITY_EXPONENT_GLSL "\n");

  GLSL(float shadow_compare_depth(int page, vec2 uv, float depth) {
    return depth <= shadow_raw_depth(page, uv) ? 1.0 : 0.0;
  })

  GLSL(mat2 shadow_disk_rotation() {
    float angle = fract(52.9829189 *
                        fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715)))) *
                  6.28318530718;
    float s = sin(angle);
    float c = cos(angle);
    return mat2(c, -s, s, c);
  })

  GLSL(float shadow_pcf_depth(int page, vec3 tc, float bias, float radius_texels) {
    const vec2 poisson[12] = vec2[12](
        vec2(-0.326212, -0.405810), vec2(-0.840144, -0.073580),
        vec2(-0.695914,  0.457137), vec2(-0.203345,  0.620716),
        vec2( 0.962340, -0.194983), vec2( 0.473434, -0.480026),
        vec2( 0.519456,  0.767022), vec2( 0.185461, -0.893124),
        vec2( 0.507431,  0.064425), vec2( 0.896420,  0.412458),
        vec2(-0.321940, -0.932615), vec2(-0.791559, -0.597710));
    float depth = tc.z - bias;
    float scale = shadow_pages[page].params.y * radius_texels * 1.75;
    mat2 rot = shadow_disk_rotation();
    float result = 0.0;
    for (int i = 0; i < 12; i++) {
      vec2 ofs = (rot * poisson[i]) * scale;
      result += shadow_compare_depth(page, tc.xy + ofs, depth);
    }
    return result * (1.0 / 12.0);
  })

  GLSL(float shadow_pcss_depth(int page, vec3 tc, float bias) {
    const vec2 poisson[12] = vec2[12](
        vec2(-0.326212, -0.405810), vec2(-0.840144, -0.073580),
        vec2(-0.695914,  0.457137), vec2(-0.203345,  0.620716),
        vec2( 0.962340, -0.194983), vec2( 0.473434, -0.480026),
        vec2( 0.519456,  0.767022), vec2( 0.185461, -0.893124),
        vec2( 0.507431,  0.064425), vec2( 0.896420,  0.412458),
        vec2(-0.321940, -0.932615), vec2(-0.791559, -0.597710));
    float receiver = tc.z - bias;
    float search_scale = shadow_pages[page].params.y * 5.0;
    mat2 rot = shadow_disk_rotation();
    float blockers = 0.0;
    float blocker_depth = 0.0;
    for (int i = 0; i < 12; i++) {
      vec2 ofs = (rot * poisson[i]) * search_scale;
      float sample_depth = shadow_raw_depth(page, tc.xy + ofs);
      if (sample_depth + bias < receiver) {
        blocker_depth += sample_depth;
        blockers += 1.0;
      }
    }
    if (blockers <= 0.0)
      return 1.0;
    blocker_depth /= blockers;
    float penumbra = clamp((receiver - blocker_depth) /
                           max(blocker_depth, 0.01) * 16.0,
                           1.0, 8.0);
    penumbra = min(penumbra * max(shadow_global.z, 0.25), 16.0);
    return shadow_pcf_depth(page, tc, bias, penumbra);
  })

  GLSF("#define EVSM_EXPONENT " GL_SHADOW_EVSM_EXPONENT_GLSL "\n");
  GLSL(float shadow_moment_factor(int page, vec3 tc, float bias, float filter_mode) {
    float depth = clamp(tc.z - bias, 0.0, 1.0);
    float lod = clamp(log2(max(shadow_global.z, 1.0)), 0.0, 2.0);
    vec2 moments = textureLod(u_shadowmoments, vec3(tc.xy, float(page)), lod).xy;
    float min_var = 0.00002;
    if (filter_mode > 2.5) {
      const float evsm_exponent = EVSM_EXPONENT;
      depth = exp(min(evsm_exponent * depth, evsm_exponent));
      // Scale minimum variance with warped depth so FP16 quantization at large
      // exp(e * d) cannot collapse variance to zero on lit surfaces.
      float depth_scale = 0.001 * evsm_exponent * depth;
      min_var = max(min_var, depth_scale * depth_scale);
    }
    if (depth <= moments.x)
      return 1.0;
    float variance = max(moments.y - moments.x * moments.x, min_var);
    float d = depth - moments.x;
    float p = variance / (variance + d * d);
    return clamp((p - 0.18) / 0.82, 0.0, 1.0);
  })

  GLSL(float shadow_sample_page_covered(float page_value, vec3 world_pos,
                                        vec3 normal, out float covered) {
    covered = 0.0;
    if (page_value < 0.0)
      return 1.0;
    int page = int(page_value + 0.5);
    if (page >= int(shadow_global.x))
      return 1.0;

    vec3 sample_pos = world_pos + normal * shadow_pages[page].params.w;
    vec4 clip = shadow_pages[page].matrix * vec4(sample_pos, 1.0);
    if (clip.w <= 0.0)
      return 1.0;

    vec3 tc = (clip.xyz / clip.w) * 0.5 + vec3(0.5);
    if (any(lessThan(tc, vec3(0.0))) || any(greaterThan(tc, vec3(1.0))))
      return 1.0;

    covered = min(min(tc.x, 1.0 - tc.x), min(tc.y, 1.0 - tc.y));
    float bias = shadow_pages[page].params.z;
    float filter_mode = shadow_pages[page].params.x;
    float result;
    if (filter_mode < 0.5) {
      result = shadow_compare_depth(page, tc.xy, tc.z - bias);
    } else if (filter_mode < 1.5) {
      result = shadow_pcf_depth(page, tc, bias, max(shadow_global.z, 0.25));
    } else if (filter_mode < 3.5) {
      result = shadow_moment_factor(page, tc, bias, filter_mode);
    } else {
      result = shadow_pcss_depth(page, tc, bias);
    }
    result = pow(clamp(result, 0.0, 1.0), SHADOW_VISIBILITY_EXPONENT);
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

  GLSL(float shadow_factor_for_light(int index, vec3 world_pos, vec3 normal) {
    if ((receiver_flags & RECEIVER_NO_SHADOWS) != 0)
      return 1.0;
    dlight_t light = dlights[index];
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
    float factor = 1.0;
    int first_page = int(shadow_sun.x + 0.5);
    int page_count = int(shadow_sun.y + 0.5);
    for (int i = 0; i < 4; i++) {
      if (i >= page_count)
        break;
      float covered = 0.0;
      factor = shadow_sample_page_covered(float(first_page + i), world_pos,
                                          normal, covered);
      if (covered > 0.12 || i + 1 >= page_count)
        break;
      float next_covered = 0.0;
      float next_factor =
          shadow_sample_page_covered(float(first_page + i + 1), world_pos,
                                     normal, next_covered);
      if (next_covered > 0.0) {
        factor = mix(next_factor, factor, smoothstep(0.0, 0.12, covered));
        break;
      }
    }
    return factor;
  })

  GLSL(vec3 calc_dynamic_lights() {
    vec3 shade = vec3(0);
    vec3 normal = normalize(v_norm);

    for (int i = 0; i < num_dlights; i++) {
      vec3 light_dir = dlights[i].position - v_world_pos;
      float light_radius = dlights[i].radius;
      float dist2 = dot(light_dir, light_dir);
      if (dist2 >= light_radius * light_radius)
        continue;
      float dist = sqrt(dist2);
      float radius = light_radius + DLIGHT_CUTOFF;
      float len = max(light_radius - dist, 0.0) / radius;
      if (len <= 0.0)
        continue;

      vec3 dir = light_dir / max(dist, 1.0);
      float lambert;
      if (dlights[i].color.r < 0.0) {
        lambert = 1.0;
      } else {
        lambert = max(dot(normal, dir), 0.0);
        if (lambert <= 0.0)
          continue;
      }

      vec3 result = ((dlights[i].color.rgb * dlights[i].color.a) * len) * lambert;

      if (dlights[i].cone.w != 0.0) {
        float mag = -dot(dir, dlights[i].cone.xyz);
        float cone_cos = clamp(dlights[i].cone.w, -1.0, 0.9999);
        float spot = clamp((mag - cone_cos) / max(1.0 - cone_cos, 0.0001),
                           0.0, 1.0);
        if (spot <= 0.0)
          continue;
        result *= spot;
      }

      result *= shadow_factor_for_light(i, v_world_pos, normal);
      shade += result;
    }

    return shade;
  })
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

static void write_skel_shader(sizebuf_t *buf, glStateBits_t bits) {
  const bool shadow = false;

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
  }

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(out vec3 v_world_pos;)
  if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(out vec3 v_norm;)

  if (bits & GLS_MESH_SHADE)
    write_shadedot(buf);

  if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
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

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(v_world_pos = (m_model * vec4(out_pos, 1.0)).xyz;)
  if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(v_norm = transform_normal(out_norm);)
  GLSL(gl_Position = m_proj * m_view * m_model * vec4(out_pos, 1.0);)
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

static void write_mesh_shader(sizebuf_t *buf, glStateBits_t bits) {
  const bool shadow = false;

  GLSL(in ivec4 a_new_pos;)

  if (bits & GLS_MESH_LERP)
    GLSL(in ivec4 a_old_pos;)

  if (!shadow) {
    GLSL(in vec2 a_tc; out vec2 v_tc; out vec4 v_color;)
  }

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(out vec3 v_world_pos;)
  if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(out vec3 v_norm;)

  if (bits &
      (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    write_getnormal(buf);

  if (bits & GLS_MESH_SHADE)
    write_shadedot(buf);

  if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    write_normal_transform(buf);

  GLSF("void main() {\n");
  if (!shadow)
    GLSL(v_tc = a_tc;)

  if (bits & GLS_MESH_LERP) {
    if (bits &
        (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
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

    if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
      GLSL(v_norm = transform_normal(norm);)
  } else {
    if (bits &
        (GLS_MESH_SHELL | GLS_MESH_SHADE | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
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

    if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
      GLSL(v_norm = transform_normal(norm);)
  }

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(v_world_pos = (m_model * vec4(pos, 1.0)).xyz;)

  GLSL(gl_Position = m_proj * m_view * m_model * vec4(pos, 1.0);)
  GLSF("}\n");
}

static void write_vertex_shader(sizebuf_t *buf, glStateBits_t bits) {
  write_header(buf, bits);
  write_block(buf, bits);

#if USE_MD5
  if (bits & GLS_MESH_MD5) {
    write_skel_shader(buf, bits);
    return;
  }
#endif

  if (bits & GLS_MESH_MD2) {
    write_mesh_shader(buf, bits);
    return;
  }

  GLSL(in vec4 a_pos;)
  if (bits & GLS_SKY_MASK) {
    GLSL(out vec3 v_dir;)
  } else {
    GLSL(in vec2 a_tc;)
    GLSL(out vec2 v_tc;)
  }

  if (bits & GLS_LIGHTMAP_ENABLE) {
    GLSL(in vec2 a_lmtc;)
    GLSL(out vec2 v_lmtc;)
  }

  if (!(bits & GLS_TEXTURE_REPLACE)) {
    GLSL(in vec4 a_color;)
    GLSL(out vec4 v_color;)
  }

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS))
    GLSL(out vec3 v_world_pos;)
  if (bits & GLS_DYNAMIC_LIGHTS) {
    GLSL(in vec3 a_norm;)
    GLSL(out vec3 v_norm;)
    write_normal_transform(buf);
  }

  GLSF("void main() {\n");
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

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS))
    GLSL(v_world_pos = (m_model * a_pos).xyz;)
  if (bits & GLS_DYNAMIC_LIGHTS)
    GLSL(v_norm = transform_normal(a_norm);)
  GLSL(gl_Position = m_proj * m_view * m_model * a_pos;)
  GLSF("}\n");
}

#define MAX_SIGMA 25
#define MAX_RADIUS GL_BLUR_MAX_RADIUS

// https://lisyarus.github.io/blog/posts/blur-coefficients-generator.html
static void write_gaussian_blur(sizebuf_t *buf) {
  GLSF("layout(std140) uniform BlurKernel {\n");
  GLSF("#define BLUR_MAX_TAPS " STRINGIFY(GL_BLUR_MAX_TAPS) "\n");
  GLSL(vec4 u_blur_params; vec4 u_blur_taps[BLUR_MAX_TAPS];)
  GLSF("};\n");
  GLSL(vec4 blur(sampler2D src, vec2 tc, vec2 dir) {
    int count = int(u_blur_params.x + 0.5);
    if (count <= 0)
      return texture(src, tc);
    vec4 result = vec4(0.0);
    for (int i = 0; i < count; i++) {
      int pair = i / 2;
      vec4 tap_pair = u_blur_taps[pair];
      vec2 tap = (i == pair * 2) ? tap_pair.xy : tap_pair.zw;
      result += texture(src, tc + dir * tap.x) * tap.y;
    }
    return result;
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

// XXX: this is very broken. but that's how it is in re-release.
static void write_height_fog(sizebuf_t *buf, glStateBits_t bits) {
  GLSL({
    float dir_z = normalize(v_world_pos - u_vieworg.xyz).z;
    float s = sign(dir_z);
    dir_z += 0.00001 * (1.0 - s * s);
    float eye = u_vieworg.z - u_heightfog_start.w;
    float pos = v_world_pos.z - u_heightfog_start.w;
    float density =
        (exp(-u_heightfog_falloff * eye) - exp(-u_heightfog_falloff * pos)) /
        (u_heightfog_falloff * dir_z);
    float extinction = 1.0 - clamp(exp(-density), 0.0, 1.0);
    float fraction = clamp((pos - u_heightfog_start.w) /
                               (u_heightfog_end.w - u_heightfog_start.w),
                           0.0, 1.0);
    vec3 fog_color =
        mix(u_heightfog_start.rgb, u_heightfog_end.rgb, fraction) * extinction;
    float fog = (1.0 - exp(-(u_heightfog_density * frag_depth))) * extinction;
    diffuse.rgb = mix(diffuse.rgb, fog_color.rgb, fog);
    )

    if (bits & GLS_BLOOM_GENERATE)
        GLSL(bloom.rgb *= 1.0 - fog;)

    GLSL(
  })
}

static void write_fragment_shader(sizebuf_t *buf, glStateBits_t bits) {
  write_header(buf, bits);

  if (bits & GLS_UNIFORM_MASK)
    write_block(buf, bits);

  if (bits & GLS_DYNAMIC_LIGHTS) {
    write_dynamic_light_block(buf);
    write_shadow_page_block(buf);
  }

  if (bits & GLS_CLASSIC_SKY) {
    GLSL(uniform sampler2D u_texture1; uniform sampler2D u_texture2;)
  } else if (bits & GLS_DEFAULT_SKY) {
    GLSL(uniform samplerCube u_texture;)
  } else {
    GLSL(uniform sampler2D u_texture;)
    if (bits & (GLS_BLOOM_OUTPUT | GLS_BLOOM_PREFILTER))
      GLSL(uniform sampler2D u_bloom;)
    if (bits & GLS_REFRACT_ENABLE)
      GLSL(uniform sampler2D u_refract;)
  }

  if (bits & (GLS_DOF_DOWNSAMPLE | GLS_DOF))
    GLSL(uniform sampler2D u_dof_coc;)
  if (bits & GLS_DOF)
    GLSL(uniform sampler2D u_dof_blur;)

  if (bits & (GLS_POSTFX | GLS_EXPOSURE_UPDATE))
    GLSL(uniform sampler2D u_exposure;)

  if (bits & GLS_POSTFX)
    GLSL(uniform sampler2D u_lut;)

  if (bits & GLS_SKY_MASK)
    GLSL(in vec3 v_dir;)
  else
    GLSL(in vec2 v_tc;)

  if (bits & GLS_LIGHTMAP_ENABLE) {
    GLSL(uniform sampler2D u_lightmap;)
    GLSL(in vec2 v_lmtc;)
  }

  if (bits & GLS_GLOWMAP_ENABLE)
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

  if (bits & (GLS_FOG_HEIGHT | GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(in vec3 v_world_pos;)

  if (bits & (GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT))
    GLSL(in vec3 v_norm;)

  if (bits & GLS_DYNAMIC_LIGHTS)
    write_dynamic_lights(buf);

  if (bits & GLS_BLUR_GAUSS)
    write_gaussian_blur(buf);
  else if (bits & GLS_BLUR_BOX)
    write_box_blur(buf);

  if (bits & GLS_DOF_COC) {
    GLSL(float linearize_depth(float z_near, float z_far, float raw_depth) {
      float z = raw_depth * 2.0 - 1.0;
      return (2.0 * z_near) / max(z_far + z_near - z * (z_far - z_near), 1e-5);
    })
  }

  if (bits & GLS_CRT) {
    GLSL(
        float crt_to_linear_1(float c) {
          if (u_crt_params.w <= 0.0)
            return c;
          return (c <= 0.04045) ? (c / 12.92) : pow((c + 0.055) / 1.055, 2.4);
        } vec3 crt_to_linear(vec3 c) {
          return vec3(crt_to_linear_1(c.r), crt_to_linear_1(c.g),
                      crt_to_linear_1(c.b));
        } float crt_to_srgb_1(float c) {
          if (u_crt_params.w <= 0.0)
            return c;
          return (c < 0.0031308) ? (c * 12.92)
                                 : (1.055 * pow(c, 0.41666) - 0.055);
        } vec3 crt_to_srgb(vec3 c) {
          return vec3(crt_to_srgb_1(c.r), crt_to_srgb_1(c.g),
                      crt_to_srgb_1(c.b));
        } float crt_gauss(float x, float scale) {
          return exp2(scale * pow(abs(x), 2.0));
        } vec2 crt_dist(vec2 pos) {
          pos = pos * u_crt_texel.zw;
          return -((pos - floor(pos)) - vec2(0.5));
        } vec3 crt_fetch(vec2 pos, vec2 off) {
          vec2 p =
              (floor(pos * u_crt_texel.zw + off) + vec2(0.5)) * u_crt_texel.xy;
          vec3 c = texture(u_texture, p).rgb * u_crt_params.z;
          return crt_to_linear(c);
        } vec3 crt_horz3(vec2 pos, float off, float hard_pix) {
          vec3 b = crt_fetch(pos, vec2(-1.0, off));
          vec3 c = crt_fetch(pos, vec2(0.0, off));
          vec3 d = crt_fetch(pos, vec2(1.0, off));
          float dst = crt_dist(pos).x;
          float wb = crt_gauss(dst - 1.0, hard_pix);
          float wc = crt_gauss(dst + 0.0, hard_pix);
          float wd = crt_gauss(dst + 1.0, hard_pix);
          return (b * wb + c * wc + d * wd) / (wb + wc + wd);
        } vec3 crt_horz5(vec2 pos, float off, float hard_pix) {
          vec3 a = crt_fetch(pos, vec2(-2.0, off));
          vec3 b = crt_fetch(pos, vec2(-1.0, off));
          vec3 c = crt_fetch(pos, vec2(0.0, off));
          vec3 d = crt_fetch(pos, vec2(1.0, off));
          vec3 e = crt_fetch(pos, vec2(2.0, off));
          float dst = crt_dist(pos).x;
          float wa = crt_gauss(dst - 2.0, hard_pix);
          float wb = crt_gauss(dst - 1.0, hard_pix);
          float wc = crt_gauss(dst + 0.0, hard_pix);
          float wd = crt_gauss(dst + 1.0, hard_pix);
          float we = crt_gauss(dst + 2.0, hard_pix);
          return (a * wa + b * wb + c * wc + d * wd + e * we) /
                 (wa + wb + wc + wd + we);
        } float crt_scan(vec2 pos, float off, float hard_scan) {
          float dst = crt_dist(pos).y;
          return crt_gauss(dst + off, hard_scan);
        } vec3 crt_tri(vec2 pos, float hard_pix, float hard_scan) {
          vec3 a = crt_horz3(pos, -1.0, hard_pix);
          vec3 b = crt_horz5(pos, 0.0, hard_pix);
          vec3 c = crt_horz3(pos, 1.0, hard_pix);
          float wa = crt_scan(pos, -1.0, hard_scan);
          float wb = crt_scan(pos, 0.0, hard_scan);
          float wc = crt_scan(pos, 1.0, hard_scan);
          return a * wa + b * wb + c * wc;
        } vec3 crt_mask(vec2 pos) {
          float mask = u_crt_params2.z;
          if (mask < 0.5)
            return vec3(1.0);

          float mask_dark = u_crt_params2.x;
          float mask_light = u_crt_params2.y;
          vec3 out_mask = vec3(mask_dark);

          if (mask < 1.5) {
            float line = mask_light;
            float odd = 0.0;
            if (fract(pos.x * 0.16666666) < 0.5)
              odd = 1.0;
            if (fract((pos.y + odd) * 0.5) < 0.5)
              line = mask_dark;

            pos.x = fract(pos.x * 0.33333333);
            if (pos.x < 0.333)
              out_mask.r = mask_light;
            else if (pos.x < 0.666)
              out_mask.g = mask_light;
            else
              out_mask.b = mask_light;
            out_mask *= line;
          } else if (mask < 2.5) {
            pos.x = fract(pos.x * 0.33333333);
            if (pos.x < 0.333)
              out_mask.r = mask_light;
            else if (pos.x < 0.666)
              out_mask.g = mask_light;
            else
              out_mask.b = mask_light;
          } else if (mask < 3.5) {
            pos.x += pos.y * 3.0;
            pos.x = fract(pos.x * 0.16666666);
            if (pos.x < 0.333)
              out_mask.r = mask_light;
            else if (pos.x < 0.666)
              out_mask.g = mask_light;
            else
              out_mask.b = mask_light;
          } else {
            pos = floor(pos * vec2(1.0, 0.5));
            pos.x += pos.y * 3.0;
            pos.x = fract(pos.x * 0.16666666);
            if (pos.x < 0.333)
              out_mask.r = mask_light;
            else if (pos.x < 0.666)
              out_mask.g = mask_light;
            else
              out_mask.b = mask_light;
          }

          return out_mask;
        } float crt_scanline_mod(float hard_scan) {
          float scan_dark = exp2(hard_scan * 0.25);
          float scale = max(u_crt_params2.w, 1.0);
          float line = mod(floor(gl_FragCoord.y / scale), 2.0);
          return mix(scan_dark, 1.0, line);
        })
  }

  if (bits & (GLS_POSTFX | GLS_BLOOM_PREFILTER | GLS_EXPOSURE_UPDATE)) {
    GLSL(
        float postfx_luma(vec3 color) {
          return dot(color, vec3(0.2126, 0.7152, 0.0722));
        } vec3 postfx_saturate(vec3 color, float saturation) {
          float luma = postfx_luma(color);
          return mix(vec3(luma), color, saturation);
        })
  }

  if (bits & GLS_POSTFX) {
    GLSL(vec3 postfx_tonemap_aces(vec3 x) {
      const float a = 2.51;
      const float b = 0.03;
      const float c = 2.43;
      const float d = 0.59;
      const float e = 0.14;
      return clamp((x * (a * x + b)) / (x * (c * x + d) + e), 0.0, 1.0);
    })
  }

  if (bits & GLS_EXPOSURE_UPDATE) {
    GLSF("void main() {\n");
    GLSL(ivec2 tex_size = textureSize(u_texture, 0);
         float max_dim = float(max(tex_size.x, tex_size.y));
         float max_mip = max(floor(log2(max_dim)), 0.0);
         vec3 scene = textureLod(u_texture, vec2(0.5), max_mip).rgb;
         float luma = postfx_luma(scene);
         luma = clamp(luma, u_postfx_auto.y, u_postfx_auto.z);
         float target = u_postfx_hdr.x / max(luma, 1e-4);
         float prev = texture(u_exposure, vec2(0.5)).r;
         float alpha = clamp(u_postfx_auto.w, 0.0, 1.0);
         float exposure = mix(prev, target, alpha);
         o_color = vec4(exposure, exposure, exposure, 1.0);)
    GLSF("}\n");
    return;
  }

  GLSF("void main() {\n");
  if (bits & GLS_REFRACT_ENABLE)
    GLSL(vec2 warp_ofs = vec2(0.0);)
  if (bits & GLS_CLASSIC_SKY) {
    GLSL(float len = length(v_dir); vec2 dir = v_dir.xy * (3.0 / len);
         vec2 tc1 = dir + vec2(u_time * 0.0625);
         vec2 tc2 = dir + vec2(u_time * 0.1250);
         vec4 solid = texture(u_texture1, tc1);
         vec4 alpha = texture(u_texture2, tc2);
         vec4 diffuse = vec4((solid.rgb - alpha.rgb * 0.25) * 0.65, 1.0);)
  } else if (bits & GLS_DEFAULT_SKY) {
    GLSL(vec4 diffuse = texture(u_texture, v_dir);)
  } else {
    GLSL(vec2 tc = v_tc;)
    if (bits & GLS_REFRACT_ENABLE)
      GLSL(vec2 tc_base = tc;)

    if (bits & GLS_WARP_ENABLE) {
      if (bits & GLS_REFRACT_ENABLE) {
        GLSL(warp_ofs = w_amp * sin(tc.ts * w_phase + u_time);)
        GLSL(tc += warp_ofs;)
      } else {
        GLSL(tc += w_amp * sin(tc.ts * w_phase + u_time);)
      }
    }

    if (bits & GLS_CRT) {
      GLSL(float hard_pix = u_crt_params.x; float hard_scan = u_crt_params.y;
           vec3 color = crt_tri(tc, hard_pix, hard_scan);
           color *= crt_scanline_mod(hard_scan);

           if (u_crt_params2.z > 0.0) color *=
           crt_mask(gl_FragCoord.xy * 1.000001);

           color = min(color, vec3(1.0)); color = crt_to_srgb(color);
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
          vec2 texel = u_fog_color.xy; vec2 o = vec2(0.25) * texel;
          vec3 scene = vec3(0.0);
          scene += texture(u_texture, tc + vec2(-o.x, -o.y)).rgb;
          scene += texture(u_texture, tc + vec2(-o.x, o.y)).rgb;
          scene += texture(u_texture, tc + vec2(o.x, -o.y)).rgb;
          scene += texture(u_texture, tc + vec2(o.x, o.y)).rgb; scene *= 0.25;

          vec3 glow = vec3(0.0); if (u_postfx_bloom2.y > 0.5) {
            glow += texture(u_bloom, tc + vec2(-o.x, -o.y)).rgb;
            glow += texture(u_bloom, tc + vec2(-o.x, o.y)).rgb;
            glow += texture(u_bloom, tc + vec2(o.x, -o.y)).rgb;
            glow += texture(u_bloom, tc + vec2(o.x, o.y)).rgb;
            glow *= 0.25;
          }

                                 float luma = postfx_luma(scene);
          float firefly = u_postfx_bloom2.z;
          if (firefly > 0.0 && luma > firefly) {
            scene *= firefly / max(luma, 1e-5);
            luma = firefly;
          } float threshold = max(u_postfx_bloom.x, 0.0);
          float knee = threshold * u_postfx_bloom.y + 1e-5;
          float soft = clamp(luma - threshold + knee, 0.0, 2.0 * knee);
          soft = (soft * soft) / (4.0 * knee + 1e-5);
          float contribution = max(luma - threshold, 0.0) + soft;
          vec3 bright = scene * (contribution / max(luma, 1e-5));
          vec3 prefilter = bright + glow; vec4 diffuse = vec4(prefilter, 1.0);)
    } else if (bits & GLS_BLUR_MASK)
      GLSL(vec4 diffuse = blur(u_texture, tc, u_fog_color.xy);)
    else
      GLSL(vec4 diffuse = texture(u_texture, tc);)
  }

  if (bits & GLS_ALPHATEST_ENABLE)
    GLSL(if (diffuse.a <= 0.666) discard;)

  if (!(bits & GLS_TEXTURE_REPLACE))
    GLSL(vec4 color = v_color;)

  if (bits & GLS_BLOOM_GENERATE)
    GLSL(vec4 bloom = vec4(0.0);)

  if (bits & GLS_LIGHTMAP_ENABLE) {
    GLSL(vec4 lightmap = texture(u_lightmap, v_lmtc);)

    if (bits & GLS_GLOWMAP_ENABLE) {
      GLSL(vec4 glowmap = texture(u_glowmap, tc);)

      if (bits & GLS_INTENSITY_ENABLE)
        GLSL(glowmap.a *= u_intensity2;)

      GLSL(lightmap.rgb = mix(lightmap.rgb, vec3(1.0), glowmap.a);)

      if (bits & GLS_BLOOM_GENERATE) {
        GLSL(bloom.rgb = diffuse.rgb * glowmap.a;)
      }
    }

    if (bits & GLS_DYNAMIC_LIGHTS) {
      GLSL(lightmap.rgb *= shadow_sun_factor(v_world_pos, normalize(v_norm));)
      GLSL(lightmap.rgb += calc_dynamic_lights();)
    }

    GLSL(diffuse.rgb *= (lightmap.rgb + u_add) * u_modulate;)
  } else if ((bits & GLS_DYNAMIC_LIGHTS) && !(bits & GLS_TEXTURE_REPLACE)) {
    GLSL(color.rgb *= shadow_sun_factor(v_world_pos, normalize(v_norm));)
    GLSL(color.rgb += calc_dynamic_lights() * u_modulate;)
  }

  if (bits & GLS_INTENSITY_ENABLE)
    GLSL(diffuse.rgb *= u_intensity;)

  if (bits & GLS_DEFAULT_FLARE)
    GLSL(diffuse.rgb *= (diffuse.r + diffuse.g + diffuse.b) / 3.0;
         diffuse.rgb *= v_color.a;)

  if (bits & GLS_ITEM_COLORIZE) {
    GLSL(float lum = dot(diffuse.rgb, vec3(0.299, 0.587, 0.114));)
    GLSL(vec3 shaded = lum * v_color.rgb;)
    GLSL(diffuse = vec4(shaded, diffuse.a * v_color.a);)
  } else if (!(bits & GLS_TEXTURE_REPLACE)) {
    if (!(bits & GLS_ITEM_COLORIZE_BASE))
      GLSL(diffuse *= color;)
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
         float rim = 1.0 - max(dot(normalize(v_norm), view_dir), 0.0);
         rim = pow(rim, 2.0);
         diffuse = vec4(v_color.rgb * rim, v_color.a * rim);)
  }

  if (bits & GLS_BLOOM_GENERATE) {
    if (bits & GLS_BLOOM_SHELL)
      GLSL(bloom = diffuse;)
    else
      GLSL(bloom.a = diffuse.a;)
  }

  if (bits & (GLS_FOG_GLOBAL | GLS_FOG_HEIGHT))
    GLSL(float frag_depth = gl_FragCoord.z / gl_FragCoord.w;)

  if (bits & GLS_FOG_GLOBAL) {
    GLSL({
      float d = u_fog_color.a * frag_depth;
      float fog = 1.0 - exp(-(d * d));
      diffuse.rgb = mix(diffuse.rgb, u_fog_color.rgb, fog);
        )

        if (bits & GLS_BLOOM_GENERATE)
            GLSL(bloom.rgb *= 1.0 - fog;)

        GLSL(
    })
  }

  if (bits & GLS_FOG_HEIGHT)
    write_height_fog(buf, bits);

  if (bits & GLS_FOG_SKY)
    GLSL(diffuse.rgb = mix(diffuse.rgb, u_fog_color.rgb, u_fog_sky_factor);)
if (bits & GLS_REFRACT_ENABLE) {
  GLSL(if (u_refract_scale > 0.0) {
    vec2 base_tc = gl_FragCoord.xy * u_crt_texel.xy;
    vec2 refr_tc = base_tc;
    vec2 warp_tc = warp_ofs * u_refract_scale;

    vec2 dxtc = dFdx(tc_base);
    vec2 dytc = dFdy(tc_base);
    float det = dxtc.x * dytc.y - dxtc.y * dytc.x;
    if (abs(det) > 1e-6) {
      vec2 pix_ofs = vec2((dytc.y * warp_tc.x - dxtc.y * warp_tc.y),
                          (-dytc.x * warp_tc.x + dxtc.x * warp_tc.y)) /
                     det;
      refr_tc = base_tc + pix_ofs * u_crt_texel.xy;
    } else {
      refr_tc = base_tc + warp_tc;
    }

    vec3 base = texture(u_refract, base_tc).rgb;
    vec3 refr = texture(u_refract, refr_tc).rgb;
    float alpha = clamp(diffuse.a, 0.0, 1.0);
    vec3 desired = mix(refr, diffuse.rgb, alpha);
    if (alpha > 0.0001) {
      vec3 adjusted = (desired - base * (1.0 - alpha)) / alpha;
      diffuse.rgb = clamp(adjusted, 0.0, 1.0);
    } else {
      diffuse.rgb = desired;
    }
  })
}

if (bits & GLS_BLOOM_OUTPUT) {
  GLSL(vec3 bloom_sample = texture(u_bloom, tc).rgb;)
  GLSL(if (u_postfx_bloom2.w > 1.0) {
    vec3 accum = vec3(0.0);
    float weight = 1.0;
    float weight_sum = 0.0;
    for (int i = 0; i < 6; i++) {
      if (float(i) >= u_postfx_bloom2.w)
        break;
      accum += textureLod(u_bloom, tc, float(i)).rgb * weight;
      weight_sum += weight;
      weight *= 0.5;
    }
    bloom_sample = accum / max(weight_sum, 1e-5);
  })
  if (bits & GLS_POSTFX) {
    GLSL(diffuse.rgb = postfx_saturate(diffuse.rgb, u_postfx_bloom.w);
         bloom_sample = postfx_saturate(bloom_sample, u_postfx_bloom2.x);
         diffuse.rgb += bloom_sample * u_postfx_bloom.z;)
  } else {
    GLSL(diffuse.rgb += bloom_sample;)
  }
}

if (bits & GLS_POSTFX) {
  GLSL(vec3 postfx_color = diffuse.rgb;)
  if (!(bits & GLS_BLOOM_OUTPUT)) {
    GLSL(postfx_color = postfx_saturate(postfx_color, u_postfx_bloom.w);)
  }
  GLSL(
      if (u_postfx_hdr.w > 0.5) {
        if (u_postfx_hdr.z > 1.0)
          postfx_color =
              pow(max(postfx_color, vec3(0.0)), vec3(u_postfx_hdr.z));
        float exposure = u_postfx_hdr.x;
        if (u_postfx_auto.x > 0.5)
          exposure = texture(u_exposure, vec2(0.5)).r;
        postfx_color *= exposure;
        vec3 mapped = postfx_tonemap_aces(postfx_color);
        vec3 white = postfx_tonemap_aces(vec3(max(u_postfx_hdr.y, 1e-4)));
        postfx_color = mapped / max(white, vec3(1e-4));
        if (u_postfx_hdr.z > 1.0)
          postfx_color =
              pow(max(postfx_color, vec3(0.0)), vec3(1.0 / u_postfx_hdr.z));
      } if (u_postfx_color.w > 0.5) {
        postfx_color =
            (postfx_color - vec3(0.5)) * u_postfx_color.y + vec3(0.5);
        postfx_color += u_postfx_color.x;
        postfx_color = postfx_saturate(postfx_color, u_postfx_color.z);
        postfx_color *= u_postfx_tint.rgb;
      } if (u_postfx_split_params.x > 0.0) {
        float luma = postfx_luma(postfx_color);
        float balance = clamp(u_postfx_split_params.y, -1.0, 1.0);
        float pivot = 0.5 + balance * 0.5;
        float weight = smoothstep(pivot - 0.25, pivot + 0.25, luma);
        vec3 toned = mix(postfx_color * u_postfx_split_shadow.rgb,
                         postfx_color * u_postfx_split_highlight.rgb, weight);
        postfx_color = mix(postfx_color, toned, u_postfx_split_params.x);
      } if (u_postfx_lut.x > 0.0 && u_postfx_lut.y > 1.0) {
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
      } diffuse.rgb = clamp(postfx_color, 0.0, 1.0);)
}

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

static GLuint create_and_use_program(glStateBits_t bits) {
  sizebuf_t sb_v, sb_f;

  GLuint program = qglCreateProgram();
  if (!program) {
    Com_EPrintf("Couldn't create program\n");
    return 0;
  }

  SZ_Init(&sb_v, gl_shader_vs_buf, sizeof(gl_shader_vs_buf), "GLSL_VS");
  write_vertex_shader(&sb_v, bits);

  SZ_Init(&sb_f, gl_shader_fs_buf, sizeof(gl_shader_fs_buf), "GLSL_FS");
  write_fragment_shader(&sb_f, bits);

  uint64_t source_hash = UINT64_C(14695981039346656037);
  source_hash = shader_fnv1a_update(source_hash, &bits, sizeof(bits));
  source_hash = shader_fnv1a_update(source_hash, sb_v.data, sb_v.cursize);
  source_hash = shader_fnv1a_update(source_hash, sb_f.data, sb_f.cursize);

  GLint status = 0;
  bool loaded_from_cache = false;
  if (shader_cache_supported() && gl_program_cache.entries) {
    glShaderCacheEntry_t *entry =
        HashMap_Lookup(glShaderCacheEntry_t, gl_program_cache.entries, &bits);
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
    } else {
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
      shader_cache_store(bits, source_hash, program);
    }
  }

  if (!bind_uniform_block(program, "Uniforms", sizeof(gls.u_block),
                          UBO_UNIFORMS))
    goto fail;

  if (bits & GLS_BLUR_GAUSS) {
    if (!bind_uniform_block(program, "BlurKernel", sizeof(gls.u_blur),
                            UBO_BLUR))
      goto fail;
  }

#if USE_MD5
  if (bits & GLS_MESH_MD5)
    if (!bind_uniform_block(program, "Skeleton",
                            sizeof(glJoint_t) * MD5_MAX_JOINTS, UBO_SKELETON))
      goto fail;
#endif

  if (bits & GLS_DYNAMIC_LIGHTS) {
    if (!bind_uniform_block(program, "DynamicLights", sizeof(gls.u_dlights),
                            UBO_DLIGHTS))
      goto fail;
    if (!bind_uniform_block(program, "ShadowPages", sizeof(gls.u_shadows),
                            UBO_SHADOWS))
      goto fail;
  }

  qglUseProgram(program);

#if USE_MD5
  if (bits & GLS_MESH_MD5 && !(gl_config.caps & QGL_CAP_SHADER_STORAGE)) {
    bind_texture_unit(program, "u_weights", TMU_SKEL_WEIGHTS);
    bind_texture_unit(program, "u_jointnums", TMU_SKEL_JOINTNUMS);
  }
#endif

  if (bits & GLS_CLASSIC_SKY) {
    bind_texture_unit(program, "u_texture1", TMU_TEXTURE);
    bind_texture_unit(program, "u_texture2", TMU_LIGHTMAP);
  } else {
    bind_texture_unit(program, "u_texture", TMU_TEXTURE);
    if (bits & (GLS_BLOOM_OUTPUT | GLS_BLOOM_PREFILTER))
      bind_texture_unit(program, "u_bloom", TMU_LIGHTMAP);
  }

  if (bits & (GLS_DOF_DOWNSAMPLE | GLS_DOF))
    bind_texture_unit(program, "u_dof_coc", TMU_LIGHTMAP);
  if (bits & GLS_DOF)
    bind_texture_unit(program, "u_dof_blur", TMU_GLOWMAP);

  if (bits & GLS_LIGHTMAP_ENABLE)
    bind_texture_unit(program, "u_lightmap", TMU_LIGHTMAP);

  if (bits & GLS_GLOWMAP_ENABLE)
    bind_texture_unit(program, "u_glowmap", TMU_GLOWMAP);

  if (bits & GLS_REFRACT_ENABLE)
    bind_texture_unit(program, "u_refract", TMU_REFRACT);

  if (bits & (GLS_POSTFX | GLS_EXPOSURE_UPDATE))
    bind_texture_unit(program, "u_exposure", TMU_EXPOSURE);

  if (bits & GLS_POSTFX)
    bind_texture_unit(program, "u_lut", TMU_LUT);

  if (bits & GLS_DYNAMIC_LIGHTS) {
    bind_texture_unit(program, "u_shadowmap", TMU_SHADOW);
    bind_texture_unit(program, "u_shadowmoments", TMU_SHADOW_MOMENT);
  }

  return program;

fail:
  qglDeleteProgram(program);
  return 0;
}

static void shader_use_program(glStateBits_t key) {
  GLuint *prog = HashMap_Lookup(GLuint, gl_static.programs, &key);

  if (prog && *prog) {
    qglUseProgram(*prog);
  } else {
    GLuint val = create_and_use_program(key);
    if (prog)
      *prog = val;
    else
      HashMap_Insert(gl_static.programs, &key, &val);
  }
}

static void shader_state_bits(glStateBits_t bits) {
  glStateBits_t diff = bits ^ gls.state_bits;

  if (diff & GLS_COMMON_MASK)
    GL_CommonStateBits(bits);

  if (diff & GLS_SHADER_MASK)
    shader_use_program(bits & GLS_SHADER_MASK);

  if (bits & GLS_DYNAMIC_LIGHTS) {
    GLuint shadow_tex = GL_Shadow_DepthTexture();
    if (shadow_tex)
      GL_BindTexture(TMU_SHADOW, shadow_tex);
    GLuint moment_tex = GL_Shadow_MomentTexture();
    if (moment_tex)
      GL_BindTexture(TMU_SHADOW_MOMENT, moment_tex);
  }

  if (diff & GLS_SCROLL_MASK && bits & GLS_SCROLL_ENABLE) {
    GL_ScrollPos(gls.u_block.scroll, bits);
    gls.u_block_dirty = true;
  }

  if (diff & GLS_BLOOM_GENERATE && glr.framebuffer_bound &&
      !glr.shadow_pass_active) {
    int n = (bits & GLS_BLOOM_GENERATE) ? 2 : 1;
    qglDrawBuffers(
        n, (const GLenum[]){GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1});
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
  GL_RingUploadUniform(UBO_UNIFORMS, gl_static.uniform_buffer, &gls.u_block,
                       sizeof(gls.u_block), sizeof(gls.u_block));
  c.uniformUploads++;
}

static void shader_load_lights(void) {
  // dlight bits changed, set up the buffer.
  // if you didn't modify dlights just leave the bits
  // # alone or set to 0.
  memset(&gls.u_dlights, 0, sizeof(gls.u_dlights));
  const bool weapon_receiver =
      (glr.ppl_dlight_receiver_key & GL_DLIGHT_RECEIVER_WEAPON) != 0;
  const int receiver_owner =
      (int)(glr.ppl_dlight_receiver_key & GL_DLIGHT_RECEIVER_OWNER_MASK);
  // View weapons stay excluded from the caster list, but they are valid
  // receivers: the hidden first-person body caster should be able to shadow
  // the held weapon under normal shadowmapped lights.
  gls.u_dlights.pad[0] = 0;
  GLuint shadow_tex = GL_Shadow_DepthTexture();
  if (shadow_tex)
    GL_BindTexture(TMU_SHADOW, shadow_tex);
  GLuint moment_tex = GL_Shadow_MomentTexture();
  if (moment_tex)
    GL_BindTexture(TMU_SHADOW_MOMENT, moment_tex);

  int i = 0;
  int nl = min(q_countof(gls.u_dlights.lights), glr.fd.num_dlights);

  c.dlightsTotal += nl;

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

    i++;
  }

  gls.u_dlights.num_dlights = i;
  c.dlightsUsed += i;

  GL_RingUploadUniform(
      UBO_DLIGHTS, gl_static.dlight_buffer, &gls.u_dlights,
      sizeof(GLint[4]) +
          (sizeof(gls.u_dlights.lights[0]) * gls.u_dlights.num_dlights),
      sizeof(gls.u_dlights));
  c.uniformUploads++;
  c.dlightUploads++;
}

static void shader_load_matrix(GLenum mode, const GLfloat *matrix,
                               const GLfloat *view) {
  switch (mode) {
  case GL_MODELVIEW:
    memcpy(gls.u_block.m_model, matrix, sizeof(gls.u_block.m_model));
    memcpy(gls.u_block.m_view, view, sizeof(gls.u_block.m_view));
    break;
  case GL_PROJECTION:
    memcpy(gls.u_block.m_proj, matrix, sizeof(gls.u_block.m_proj));
    break;
  default:
    Q_assert(!"bad mode");
  }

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

  gls.u_block.w_amp[0] = 0.0025f;
  gls.u_block.w_amp[1] = 0.0025f;
  gls.u_block.w_phase[0] = M_PIf * 10;
  gls.u_block.w_phase[1] = M_PIf * 10;
}

static void shader_setup_fog(void) {
  if (!(glr.fog_bits | glr.fog_bits_sky))
    return;

  VectorCopy(glr.fd.fog.color, gls.u_block.fog_color);
  gls.u_block.fog_color[3] = glr.fd.fog.density / 64;
  gls.u_block.fog_sky_factor = glr.fd.fog.sky_factor;

  VectorCopy(glr.fd.heightfog.start.color, gls.u_block.heightfog_start);
  gls.u_block.heightfog_start[3] = glr.fd.heightfog.start.dist;

  VectorCopy(glr.fd.heightfog.end.color, gls.u_block.heightfog_end);
  gls.u_block.heightfog_end[3] = glr.fd.heightfog.end.dist;

  gls.u_block.heightfog_density = glr.fd.heightfog.density;
  gls.u_block.heightfog_falloff = glr.fd.heightfog.falloff;
}

static void shader_setup_3d(void) {
  float modulate = Cvar_ClampValue(gl_modulate, 0.0f, 1e6f);
  float world_modulate = Cvar_ClampValue(gl_modulate_world, 0.0f, 1e6f);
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
  shader_use_program(GLS_DEFAULT);
}

static void shader_update_blur(void) {
  float base_height =
      glr.render_height ? (float)glr.render_height : (float)glr.fd.height;
  int downscale =
      (gl_bloom && gl_bloom->integer && gl_bloom_downscale)
          ? Cvar_ClampInteger(gl_bloom_downscale, 1, 8)
          : 4;
  float sigma =
      Cvar_ClampValue(gl_bloom_sigma, 1, MAX_SIGMA) * base_height / 2160.0f;
  sigma *= 4.0f / (float)downscale;
  if (gl_static.bloom_sigma == sigma)
    return;

  gl_static.bloom_sigma = sigma;
  memset(&gls.u_blur, 0, sizeof(gls.u_blur));

  int radius = (int)min(sigma * 2.0f + 0.5f, (float)MAX_RADIUS);
  if (radius >= 1 && sigma > 0.0f) {
    int samples = radius + 1;
    int raw_samples = (radius * 2) + 1;
    float offsets[MAX_RADIUS + 1];
    float weights[(MAX_RADIUS * 2) + 1];

    float sum = 0.0f;
    for (int i = -radius, j = 0; i <= radius; i++, j++) {
      float w = expf(-(float)(i * i) / (sigma * sigma));
      weights[j] = w;
      sum += w;
    }

    if (sum > 0.0f) {
      for (int i = 0; i < raw_samples; i++)
        weights[i] /= sum;
    }

    for (int i = -radius, j = 0; i <= radius; i += 2, j++) {
      if (i == radius) {
        offsets[j] = (float)i;
        weights[j] = weights[i + radius];
      } else {
        float w0 = weights[i + radius + 0];
        float w1 = weights[i + radius + 1];
        float w = w0 + w1;

        offsets[j] = (w > 0.0f) ? ((float)i + w1 / w) : (float)i;
        weights[j] = w;
      }
    }

    gls.u_blur.params[0] = (float)samples;
    gls.u_blur.params[1] = sigma;
    for (int i = 0; i < samples; i++) {
      int pair = i >> 1;
      if ((i & 1) == 0) {
        gls.u_blur.taps[pair][0] = offsets[i];
        gls.u_blur.taps[pair][1] = weights[i];
      } else {
        gls.u_blur.taps[pair][2] = offsets[i];
        gls.u_blur.taps[pair][3] = weights[i];
      }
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

static void shader_init(void) {
  gl_bloom_sigma = Cvar_Get("gl_bloom_sigma", "8", 0);
  gl_bloom_sigma->changed = gl_bloom_sigma_changed;
  gl_shader_cache = Cvar_Get("gl_shader_cache", "1", CVAR_ARCHIVE);

  if ((gl_config.caps & QGL_CAP_PARALLEL_SHADER_COMPILE) &&
      qglMaxShaderCompilerThreadsKHR) {
    qglMaxShaderCompilerThreadsKHR(0xFFFFFFFFu);
  }

  shader_cache_init();

  gl_static.programs =
      HashMap_TagCreate(glStateBits_t, GLuint, HashInt64, NULL, TAG_RENDERER);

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

  qglGenBuffers(1, &gl_static.blur_buffer);
  GL_BindBuffer(GL_UNIFORM_BUFFER, gl_static.blur_buffer);
  GL_BindBufferBase(GL_UNIFORM_BUFFER, UBO_BLUR, gl_static.blur_buffer);
  memset(&gls.u_blur, 0, sizeof(gls.u_blur));
  qglBufferData(GL_UNIFORM_BUFFER, sizeof(gls.u_blur), &gls.u_blur,
                GL_DYNAMIC_DRAW);
  gl_static.bloom_sigma = -1.0f;
  shader_update_blur();

  // precache common shader permutations (hits disk binary cache on warm starts)
  static const glStateBits_t warmup_keys[] = {
      GLS_LIGHTMAP_ENABLE,
      GLS_LIGHTMAP_ENABLE | GLS_DYNAMIC_LIGHTS,
      GLS_LIGHTMAP_ENABLE | GLS_GLOWMAP_ENABLE | GLS_DYNAMIC_LIGHTS,
      GLS_MESH_MD2 | GLS_MESH_LERP | GLS_DYNAMIC_LIGHTS,
      GLS_TEXTURE_REPLACE | GLS_BLUR_GAUSS,
      GLS_TEXTURE_REPLACE | GLS_BLOOM_PREFILTER,
      GLS_TEXTURE_REPLACE | GLS_POSTFX,
  };
  for (size_t i = 0; i < q_countof(warmup_keys); i++) {
    shader_use_program(warmup_keys[i] & GLS_SHADER_MASK);
  }
#if USE_MD5
  if (gl_config.caps & QGL_CAP_SKELETON_MASK) {
    shader_use_program((GLS_MESH_MD5 | GLS_DYNAMIC_LIGHTS) & GLS_SHADER_MASK);
  }
#endif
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
  if (gl_static.blur_buffer) {
    qglDeleteBuffers(1, &gl_static.blur_buffer);
    gl_static.blur_buffer = 0;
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
