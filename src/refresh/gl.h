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

#pragma once

#include "shared/shared.h"
#include "common/bsp.h"
#include "common/cmd.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/hash_map.h"
#include "common/intreadwrite.h"
#include "common/math.h"
#include "common/kmq2_script.h"
#include "client/video.h"
#include "client/client.h"
#include "refresh/refresh.h"
#include "refresh/debug.h"
#include "renderer/bloom_params.h"
#include "renderer/crt_params.h"
#include "renderer/hdr_params.h"
#include "renderer/hdr_output.h"
#include "renderer/enhanced_fx.h"
#include "renderer/liquids.h"
#include "renderer/presentation_fx.h"
#include "renderer/gpu_driven.h"
#include "renderer/hw_caps.h"
#include "renderer/program_key.h"
#include "renderer/render_graph.h"
#include "renderer/retro_params.h"
#include "renderer/light_cluster.h"
#include "renderer/renderer_backend.h"
#include "renderer/shadow_frontend.h"
#include "renderer/volumetrics.h"
#include "system/hunk.h"
#include "images.h"
#include "qgl.h"

/*
 * gl_main.c
 *
 */

#define R_Malloc(size)  Z_TagMalloc(size, TAG_RENDERER)
#define R_Mallocz(size) Z_TagMallocz(size, TAG_RENDERER)

#if USE_GLES
#define QGL_INDEX_TYPE  GL_UNSIGNED_SHORT
typedef GLushort glIndex_t;
#else
#define QGL_INDEX_TYPE  GL_UNSIGNED_INT
typedef GLuint glIndex_t;
#endif

typedef uint64_t glStateBits_t;

#define TAB_SIN(x)  gl_static.sintab[(x) & 255]
#define TAB_COS(x)  gl_static.sintab[((x) + 64) & 255]

// auto textures
#define NUM_AUTO_TEXTURES       51
#define AUTO_TEX(n)             gl_static.texnums[n]

#define TEXNUM_DEFAULT          AUTO_TEX(0)
#define TEXNUM_SCRAP            AUTO_TEX(1)
#define TEXNUM_PARTICLE         AUTO_TEX(2)
#define TEXNUM_BEAM             AUTO_TEX(3)
#define TEXNUM_WHITE            AUTO_TEX(4)
#define TEXNUM_BLACK            AUTO_TEX(5)
#define TEXNUM_RAW              AUTO_TEX(6)
#define TEXNUM_CUBEMAP_DEFAULT  AUTO_TEX(7)
#define TEXNUM_CUBEMAP_BLACK    AUTO_TEX(8)
#define TEXNUM_PP_SCENE         AUTO_TEX(9)
#define TEXNUM_PP_BLOOM         AUTO_TEX(10)
#define TEXNUM_PP_BLUR_0        AUTO_TEX(11)
#define TEXNUM_PP_BLUR_1        AUTO_TEX(12)
#define TEXNUM_PP_DEPTH         AUTO_TEX(13)
#define TEXNUM_PP_CRT           AUTO_TEX(14)
#define TEXNUM_PP_REFRACT       AUTO_TEX(15)
#define TEXNUM_PP_POST          AUTO_TEX(16)
#define TEXNUM_PP_BLOOM_MIP1    AUTO_TEX(17)
#define TEXNUM_PP_EXPOSURE_0    AUTO_TEX(18)
#define TEXNUM_PP_EXPOSURE_1    AUTO_TEX(19)
#define TEXNUM_PP_DOF_COC       AUTO_TEX(20)
#define TEXNUM_PP_DOF_0         AUTO_TEX(21)
#define TEXNUM_PP_DOF_1         AUTO_TEX(22)
#define TEXNUM_PP_BLOOM_MIP2    AUTO_TEX(23)
#define TEXNUM_PP_BLOOM_MIP3    AUTO_TEX(24)
#define TEXNUM_PP_BLOOM_MIP4    AUTO_TEX(25)
#define TEXNUM_PP_BLOOM_MIP5    AUTO_TEX(26)
#define TEXNUM_PP_LUMA          AUTO_TEX(27)
#define TEXNUM_DECAL_ATLAS      AUTO_TEX(28)
#define TEXNUM_PARTICLE_ATLAS   AUTO_TEX(29)
#define TEXNUM_PP_REFLECT       AUTO_TEX(30)
#define TEXNUM_PP_DEPTH_COPY    AUTO_TEX(31)
#define TEXNUM_PP_CRT_HIST      AUTO_TEX(32)
#define TEXNUM_PBR_FLAT_NORMAL  AUTO_TEX(33)
#define TEXNUM_PBR_DEFAULT_ORM  AUTO_TEX(34)
#define TEXNUM_PBR_BRDF_LUT     AUTO_TEX(35)
#define TEXNUM_PBR_IBL_ENV      AUTO_TEX(36)
#define TEXNUM_PBR_DELUXE_DEFAULT AUTO_TEX(37)
#define TEXNUM_LIQUID_ATLAS     AUTO_TEX(38)
#define TEXNUM_LIQUID_RIPPLE    AUTO_TEX(39)
#define TEXNUM_LIQUID_HAZE      AUTO_TEX(40)
#define TEXNUM_FX_ATLAS_COLOR   AUTO_TEX(41)
#define TEXNUM_FX_ATLAS_NORMAL  AUTO_TEX(42)
#define TEXNUM_GORE_ATLAS_COLOR AUTO_TEX(43)
#define TEXNUM_GORE_ATLAS_NORMAL AUTO_TEX(44)
#define TEXNUM_BLOOD_ATLAS_COLOR AUTO_TEX(45)
#define TEXNUM_BLOOD_ATLAS_NORMAL AUTO_TEX(46)
#define TEXNUM_IMPACT_DECAL_ATLAS AUTO_TEX(47)
#define TEXNUM_PP_MENU_BLUR_HALF  AUTO_TEX(48)
#define TEXNUM_PP_MENU_BLUR_0     AUTO_TEX(49)
#define TEXNUM_PP_MENU_BLUR_1     AUTO_TEX(50)

// framebuffers
#define FBO_COUNT       23
#define FBO_SCENE       gl_static.framebuffers[0]
#define FBO_BLUR_0      gl_static.framebuffers[1]
#define FBO_BLUR_1      gl_static.framebuffers[2]
#define FBO_CRT         gl_static.framebuffers[3]
#define FBO_POST        gl_static.framebuffers[4]
#define FBO_EXPOSURE_0  gl_static.framebuffers[5]
#define FBO_EXPOSURE_1  gl_static.framebuffers[6]
#define FBO_DOF_COC     gl_static.framebuffers[7]
#define FBO_DOF_0       gl_static.framebuffers[8]
#define FBO_DOF_1       gl_static.framebuffers[9]
#define FBO_BLOOM_MIP1  gl_static.framebuffers[10]
#define FBO_BLOOM_MIP2  gl_static.framebuffers[11]
#define FBO_BLOOM_MIP3  gl_static.framebuffers[12]
#define FBO_BLOOM_MIP4  gl_static.framebuffers[13]
#define FBO_BLOOM_MIP5  gl_static.framebuffers[14]
#define FBO_LUMA        gl_static.framebuffers[15]
#define FBO_SCENE_RESOLVE gl_static.framebuffers[16]
#define FBO_REFLECT     gl_static.framebuffers[17]
#define FBO_DEPTH_COPY  gl_static.framebuffers[18]
#define FBO_CRT_HIST    gl_static.framebuffers[19]
#define FBO_MENU_BLUR_HALF gl_static.framebuffers[20]
#define FBO_MENU_BLUR_0 gl_static.framebuffers[21]
#define FBO_MENU_BLUR_1 gl_static.framebuffers[22]

typedef struct {
    GLuint query;
    float frac;
    unsigned timestamp;
    bool pending;
    bool visible;
} glquery_t;

#define GL_RING_FRAMES 3

typedef struct {
    GLuint          buffer;
    GLenum          target;
    byte            *mapped;
    GLsizeiptr      slot_size;
    GLsizeiptr      total_size;
    GLsizeiptr      offset;
    unsigned        slot;
    GLsync          fences[GL_RING_FRAMES];
    bool            persistent;
    bool            active;
} glStreamRing_t;

typedef struct {
    bool            registering;
    bool            use_shaders;
    bool            use_cubemaps;
    bool            use_bmodel_skies;
    bool            use_gpu_lerp;
    struct {
        bsp_t       *cache;
        vec_t       *vertices;
        glIndex_t   *indices;
        size_t      num_indices;
        uint32_t    num_buckets;
        GLuint      buffer;
        GLuint      index_buffer;
        size_t      buffer_size;
        vec_t       size;
        bool        has_trans_warp;

        /* PERF-09: Bindless Multi-Draw Indirect + GPU compute culling */
        GLuint      mdi_mat_ssbo;
        GLuint      mdi_surf_ssbo;
        GLuint      mdi_cmd_buf[GL_RING_FRAMES];
        GLuint      mdi_count_buf[GL_RING_FRAMES];
        GLuint      mdi_pvs_ssbo[GL_RING_FRAMES];
        GLuint      mdi_uniform_ssbo[GL_RING_FRAMES];
        uint32_t    mdi_num_surfs;
        uint32_t    mdi_num_mats;
        uint32_t    mdi_pvs_words;
        int32_t     *mdi_face_map;
        uint32_t    *mdi_vis_ids;
        r_draw_indexed_indirect_cmd_t *mdi_cpu_cmds;
        uint32_t    *mdi_surf_mat_indices;
        uint32_t    *mdi_surf_first_indices;
        uint32_t    *mdi_surf_index_counts;
        GLuint64    *mdi_resident_handles;
        uint32_t    mdi_num_resident;
        bool        mdi_ready;
        bool        mdi_lightmap_nearest;
        struct gl_world_mat_script_s *mat_scripts;
        int         num_mat_scripts;
        void        *liquid_meshes;
        int         num_liquid_meshes;
        int         *reflect_faces;
        int         num_reflect_faces;
    } world;
    GLuint          lm_nearest_sampler;
    GLuint          reflect_depth_rbo;
    int             reflect_width;
    int             reflect_height;
    bool            reflect_hdr;
    bool            decal_atlas_uploaded;
    bool            particle_atlas_uploaded;
    bool            liquid_atlas_uploaded;
    int             liquid_ripple_dim;
    uint32_t        liquid_ripple_gen;
    int             liquid_haze_dim;
    uint32_t        liquid_haze_gen;
    bool            refract_has_mips;
    uint32_t        efx_atlas_gen[R_FX_ATLAS_COUNT];
    uint64_t        efx_atlas_vram_bytes;
    GLuint          efx_vbo[GL_RING_FRAMES];
    size_t          efx_vbo_size[GL_RING_FRAMES];
    GLuint          efx_distort_vbo[GL_RING_FRAMES];
    size_t          efx_distort_vbo_size[GL_RING_FRAMES];
    GLuint          efx_blood_vbo[GL_RING_FRAMES];
    size_t          efx_blood_vbo_size[GL_RING_FRAMES];
    uint32_t        efx_blood_vbo_rev[GL_RING_FRAMES];
    GLuint          efx_blood_ibo[GL_RING_FRAMES];
    size_t          efx_blood_ibo_size[GL_RING_FRAMES];
    GLuint          efx_fx_ssbo[GL_RING_FRAMES];
    size_t          efx_fx_ssbo_size[GL_RING_FRAMES];
    GLuint          efx_distort_ssbo[GL_RING_FRAMES];
    size_t          efx_distort_ssbo_size[GL_RING_FRAMES];
    GLuint          mdi_cull_program;
    GLuint          hiz_build_program;
    GLuint          hiz_mip_program;
    GLuint          hiz_tex;
    bool            mdi_programs_attempted;
    bool            hiz_valid;
    mat4_t          hiz_prev_view_proj;
    GLuint          instance_ssbo[GL_RING_FRAMES];
    size_t          instance_ssbo_size[GL_RING_FRAMES];
    size_t          instance_ssbo_offset[GL_RING_FRAMES];
    unsigned        instance_ssbo_frame[GL_RING_FRAMES];
    GLuint          renderbuffer;
    GLuint          framebuffers[FBO_COUNT];
    GLuint          uniform_buffer;
    GLuint          dlight_buffer;
    GLuint          shadow_buffer;
    GLuint          blur_buffer;
    GLuint          cluster_buffer[GL_RING_FRAMES];
    GLuint          dlight_records_buffer[GL_RING_FRAMES];
    GLuint          shadow_pages_ssbo[GL_RING_FRAMES];
    GLuint          cluster_program;
    GLuint          gi_grid_tex;
    uint32_t        gi_grid_gen;
#if USE_MD5
    GLuint          skeleton_buffer;
    GLuint          skeleton_tex[2];
#endif
    GLuint          array_object;
    GLuint          index_buffer;
    GLuint          vertex_buffer;
    glStreamRing_t  vertex_ring;
    glStreamRing_t  index_ring;
    glStreamRing_t  uniform_ring;
    int             raw_pic_width;
    int             raw_pic_height;
    image_t         *envmap_image;
    int             envmap_seq;
    GLuint          warp_program;
    GLuint          texnums[NUM_AUTO_TEXTURES];
    GLenum          samples_passed;
    GLbitfield      stencil_buffer_bit;
    GLsync          sync;
    float           entity_modulate;
    float           bloom_sigma;
    uint32_t        inverse_intensity_33;
    uint32_t        inverse_intensity_66;
    uint32_t        inverse_intensity_100;
    int             overbright_bits;
    int             map_overbright_bits;
    int             map_overbright_cap;
    int             lightmap_shift;
    float           identity_light;
    int             nolm_mask;
    int             hunk_align;
    float           sintab[256];
    byte            latlngtab[NUMVERTEXNORMALS][2];
    byte            lightstylemap[MAX_LIGHTSTYLES];
    vec4_t          clearcolor;
    hash_map_t      *queries;
    hash_map_t      *programs;
    bool            hdr_active;
    bool            postfx_bloom_mrt;
    bool            postfx_dof;
    bool            postfx_dof_allocated;
    bool            q1_custom_skybox;
    r_bloom_mip_chain_t bloom_chain;
    bool            bloom_scratch_allocated;
    r_rg_t          frame_rg;
    r_rg_pool_t     rg_pool;
    uint64_t        rg_frame_counter;
    uint64_t        last_idle_check_ms;
    GLuint          msaa_color_rbo;
    GLuint          msaa_bloom_rbo;
    GLuint          msaa_depth_rbo;
    GLuint          msaa_stencil_rbo;
    int             postfx_msaa_samples;
    bool            postfx_msaa_depth_stencil;
    bool            depth_copy_allocated;
    int             depth_copy_width;
    int             depth_copy_height;
    GLenum          depth_copy_format;
    unsigned        depth_copy_frame;
    bool            depth_copy_msaa;
    GLenum          scene_depth_internal_format;
    GLenum          scene_depth_format;
    GLenum          scene_depth_type;
    bool            hdr_output_supported;
    r_hdr_output_mode_t hdr_output_mode;
    bool            linear_pipeline;
    bool            linear_pipeline_valid;
    int32_t         linear_pipeline_mod;
} glStatic_t;

typedef struct {
    refdef_t        fd;
    vec3_t          viewaxis[3];
    mat4_t          viewmatrix;
    unsigned        visframe;
    unsigned        drawframe;
    unsigned        dlightframe;
    unsigned        world_dlightframe;
    unsigned        active_dlightframe;
    int             viewcluster1;
    int             viewcluster2;
    int             nodes_visible;
    cplane_t        frustumPlanes[4];
    entity_t        *ent;
    bool            entrotated;
    float           entscale;
    vec3_t          entaxis[3];
    mat4_t          entmatrix;
    mat4_t          skymatrix[2];
    lightpoint_t    lightpoint;
    struct {
        unsigned drawframe;
        const lightstyle_t *styles;
        float weights[MAX_LIGHTSTYLES];
    } relight;
    struct {
        entity_t    *opaque;
        entity_t    *sprites;
        entity_t    *beams;
        entity_t    *flares;
        entity_t    *bmodels;
        entity_t    *alpha_back;
        entity_t    *alpha_front;
    } ents;
    glStateBits_t   fog_bits, fog_bits_sky, fog_bits_sky_brush;
    glStateBits_t   ppl_bits;
    uint64_t        ppl_dlight_bits;
    uint64_t        ppl_dlight_receiver_key;
    int             render_width;
    int             render_height;
    float           render_scale_w;
    float           render_scale_h;
    bool            in_reflection_pass;
    bool            in_reflection_flip_cull;
    bool            use_reflect_pvs_org;
    vec3_t          reflect_pvs_org;
    bool            reflect_valid;
    bool            reflect_is_mirror;
    bool            reflect_is_portal_or_camera;
    float           reflect_plane_z;
    vec3_t          reflect_plane_normal;
    float           reflect_plane_dist;
    mat4_t          reflect_vp;
    int             framebuffer_width;
    int             framebuffer_height;
    bool            framebuffer_ok;
    bool            refract_depth_valid;
    bool            framebuffer_bound;
    bool            shadow_pass_active;
    bool            clustered_lights_active;
} glRefdef_t;

typedef enum {
    QGL_CAP_LEGACY                      = BIT(0),
    QGL_CAP_SHADER                      = BIT(1),
    QGL_CAP_TEXTURE_BITS                = BIT(2),
    QGL_CAP_TEXTURE_CLAMP_TO_EDGE       = BIT(3),
    QGL_CAP_TEXTURE_MAX_LEVEL           = BIT(4),
    QGL_CAP_TEXTURE_LOD_BIAS            = BIT(5),
    QGL_CAP_TEXTURE_NON_POWER_OF_TWO    = BIT(6),
    QGL_CAP_TEXTURE_ANISOTROPY          = BIT(7),
    QGL_CAP_UNPACK_SUBIMAGE             = BIT(8),
    QGL_CAP_ELEMENT_INDEX_UINT          = BIT(9),
    QGL_CAP_QUERY_RESULT_NO_WAIT        = BIT(10),
    QGL_CAP_CLIENT_VA                   = BIT(11),
    QGL_CAP_LINE_SMOOTH                 = BIT(12),
    QGL_CAP_BUFFER_TEXTURE              = BIT(13),
    QGL_CAP_SHADER_STORAGE              = BIT(14),
    QGL_CAP_TIMER_QUERY                 = BIT(15),
    QGL_CAP_DEBUG_GROUPS                = BIT(16),
    QGL_CAP_MAP_BUFFER_RANGE            = BIT(17),
    QGL_CAP_BUFFER_STORAGE              = BIT(18),
    QGL_CAP_PROGRAM_BINARY              = BIT(19),
    QGL_CAP_PARALLEL_SHADER_COMPILE     = BIT(20),
    QGL_CAP_SAMPLER_OBJECTS             = BIT(21),
    QGL_CAP_COMPUTE_SHADER              = BIT(22),
    QGL_CAP_BINDLESS_TEXTURE            = BIT(23),
    QGL_CAP_MULTI_DRAW_INDIRECT         = BIT(24),
    QGL_CAP_DRAW_INSTANCED              = BIT(25),
    QGL_CAP_IMAGE_LOAD_STORE            = BIT(26),
    QGL_CAP_COMPRESSED_S3TC             = BIT(27),
    QGL_CAP_COMPRESSED_RGTC             = BIT(28),
    QGL_CAP_COMPRESSED_BPTC             = BIT(29),
    QGL_CAP_SKELETON_MASK               = QGL_CAP_BUFFER_TEXTURE | QGL_CAP_SHADER_STORAGE,
} glcap_t;

#define QGL_VER(major, minor)   ((major) * 100 + (minor))
#define QGL_UNPACK_VER(ver)     (ver) / 100, (ver) % 100

typedef struct {
    int     ver_gl;
    int     ver_es;
    int     ver_sl;
    glcap_t caps;
    int     colorbits;
    int     depthbits;
    int     stencilbits;
    int     max_texture_size_log2;
    int     max_texture_size;
    int     max_renderbuffer_size;
    int     max_samples;
    int     ssbo_align;
    int     ubo_align;
    int     max_ubo_bytes;
    int     max_ssbo_bytes;
    float   max_anisotropy;
    uint32_t dedicated_vram_mib;
    r_hw_caps_t hw_caps;
    char    vendor[128];
    char    renderer[128];
    bool    webgl;
} glConfig_t;

extern glStatic_t gl_static;
extern glConfig_t gl_config;
extern glRefdef_t glr;

static inline GLuint GL_BloomMipTex(uint32_t level)
{
    switch (level) {
    case 0: return TEXNUM_PP_BLUR_0;
    case 1: return TEXNUM_PP_BLOOM_MIP1;
    case 2: return TEXNUM_PP_BLOOM_MIP2;
    case 3: return TEXNUM_PP_BLOOM_MIP3;
    case 4: return TEXNUM_PP_BLOOM_MIP4;
    case 5: return TEXNUM_PP_BLOOM_MIP5;
    default: return TEXNUM_PP_BLUR_0;
    }
}

static inline GLuint GL_BloomMipFbo(uint32_t level)
{
    switch (level) {
    case 0: return FBO_BLUR_0;
    case 1: return FBO_BLOOM_MIP1;
    case 2: return FBO_BLOOM_MIP2;
    case 3: return FBO_BLOOM_MIP3;
    case 4: return FBO_BLOOM_MIP4;
    case 5: return FBO_BLOOM_MIP5;
    default: return FBO_BLUR_0;
    }
}

extern entity_t gl_world;

extern unsigned r_registration_sequence;

typedef struct {
    int nodesDrawn;
    int leavesDrawn;
    int facesMarked;
    int facesDrawn;
    int facesTris;
    int texSwitches;
    int texUploads;
    int lightTexels;
    int trisDrawn;
    int batchesDrawn;
    int nodesCulled;
    int facesCulled;
    int boxesCulled;
    int spheresCulled;
    int rotatedBoxesCulled;
    int shadowsCulled;
    int batchesDrawn2D;
    int uniformUploads;
    int vertexArrayBinds;
    int occlusionQueries;
    int dlightsTotal;
    int dlightUploads;
    int dlightsCulled;
    int dlightsNotUsed;
    int dlightsUsed;
    int dlightsEntCulled;
    uint64_t streamedVertexBytes;
    uint64_t streamedIndexBytes;
    uint64_t textureUploadBytes;
} statCounters_t;

extern statCounters_t c;

typedef enum {
    GL_CPU_PROFILE_FRAME,
    GL_CPU_PROFILE_MARK_LEAVES,
    GL_CPU_PROFILE_MARK_LIGHTS,
    GL_CPU_PROFILE_SHADOWS,
    GL_CPU_PROFILE_WORLD_NODE,
    GL_CPU_PROFILE_DRAW_SOLID_FACES,
    GL_CPU_PROFILE_PUSH_LIGHTS,
    GL_CPU_PROFILE_UPLOAD_LIGHTMAPS,
    GL_CPU_PROFILE_PARTICLES,
    GL_CPU_PROFILE_BEAMS,
    GL_CPU_PROFILE_ALIAS_MODELS,
    GL_CPU_PROFILE_POSTFX,
    GL_CPU_PROFILE_UI,
    GL_CPU_PROFILE_COUNT
} glCpuProfileScope_t;

typedef struct {
    glCpuProfileScope_t scope;
    uint64_t start_us;
    bool active;
} glCpuProfileGuard_t;

typedef enum {
    GL_GPU_PROFILE_WORLD_OPAQUE,
    GL_GPU_PROFILE_SHADOWS,
    GL_GPU_PROFILE_VOLUMETRICS,
    GL_GPU_PROFILE_ENTITIES,
    GL_GPU_PROFILE_LIGHTMAP_UPDATE,
    GL_GPU_PROFILE_EFFECTS,
    GL_GPU_PROFILE_TRANSPARENT,
    GL_GPU_PROFILE_POSTFX,
    GL_GPU_PROFILE_UI,
    GL_GPU_PROFILE_COUNT
} glGpuProfileScope_t;

typedef struct {
    glGpuProfileScope_t scope;
    int slot;
    bool active;
} glGpuProfileGuard_t;

typedef struct {
    bool active;
} glDebugGroup_t;

typedef struct {
    statCounters_t counters;
    unsigned frame_number;
    int nodes_visible;
    int total_entities;
    int total_dlights;
    int total_particles;
    bool shaders_used;
    bool gpu_lerp_used;
    bool world_static_vbo_used;
    bool ppl_used;
    uint64_t cpu_us[GL_CPU_PROFILE_COUNT];
    uint64_t gpu_ns[GL_GPU_PROFILE_COUNT];
    uint64_t gpu_frame_ns;
    uint32_t gpu_available_mask;
    bool gpu_frame_valid;
    int gpu_pending;
    int gpu_missed;
} glFrameTelemetry_t;

extern glFrameTelemetry_t gl_telemetry;

void GL_ProfileInit(void);
void GL_ProfileShutdown(void);
void GL_ProfileBeginFrame(void);
void GL_ProfileEndFrame(void);
void GL_ProfileGpuFrameBegin(void);
void GL_ProfileGpuFrameEnd(void);
void GL_PrintStats(void);
glCpuProfileGuard_t GL_ProfileCpuBegin(glCpuProfileScope_t scope);
void GL_ProfileCpuEnd(glCpuProfileGuard_t *guard);
glGpuProfileGuard_t GL_ProfileGpuBegin(glGpuProfileScope_t scope);
void GL_ProfileGpuEnd(glGpuProfileGuard_t *guard);
glDebugGroup_t GL_DebugGroupBegin(const char *name);
void GL_DebugGroupEnd(glDebugGroup_t *group);
float GL_ProfileCpuMilliseconds(glCpuProfileScope_t scope);
float GL_ProfileGpuMilliseconds(glGpuProfileScope_t scope);
float GL_ProfileGpuFrameMilliseconds(void);
bool GL_ProfileGpuTimingSupported(void);
bool GL_ProfileGetLastGpuFrameTime(float *out_ms, uint64_t *out_sample_id);

// regular variables
extern cvar_t *gl_partscale;
extern cvar_t *gl_partstyle;
extern cvar_t *gl_beamstyle;
extern cvar_t *gl_celshading;
extern cvar_t *gl_dotshading;
extern cvar_t *gl_shadows;
extern cvar_t *gl_modulate;
extern cvar_t *gl_modulate_world;
extern cvar_t *gl_coloredlightmaps;
extern cvar_t *gl_lightmap_bits;
extern cvar_t *r_overBrightBits;
extern cvar_t *r_mapOverBrightBits;
extern cvar_t *r_mapOverBrightCap;
extern cvar_t *gl_brightness;
extern cvar_t *r_lightmap_brightness;
extern cvar_t *gl_dynamic;
extern cvar_t *r_gpu_lightstyles;
extern cvar_t *r_entity_sort;
extern cvar_t *r_gl_instancing;
extern cvar_t *r_gl_mdi;
extern cvar_t *r_gpu_cull;
extern cvar_t *gl_dlight_falloff;
extern cvar_t *gl_modulate_entities;
extern cvar_t *gl_glowmap_intensity;
extern cvar_t *gl_fog;
extern cvar_t *gl_flarespeed;
extern cvar_t *gl_fontshadow;
extern cvar_t *gl_shaders;

static inline float GL_DlightInfluenceRadius(const dlight_t *dl);

static inline float GL_DlightCullRadius(const dlight_t *dl, vec3_t out_center)
{
    float radius = GL_DlightInfluenceRadius(dl);

    VectorCopy(dl->origin, out_center);
    if (dl->light_type == DLIGHT_SPOT && dl->sphere[3] > 0.0f) {
        VectorCopy(dl->sphere, out_center);
        radius = min(radius, dl->sphere[3] + DLIGHT_CUTOFF);
    }

    return radius;
}
#if USE_MD5
extern cvar_t *gl_md5_load;
extern cvar_t *gl_md5_use;
extern cvar_t *gl_md5_distance;
#endif
extern cvar_t *gl_damageblend_frac;
extern cvar_t *gl_waterwarp;
extern cvar_t *gl_warp_refraction;
extern cvar_t *gl_bloom;
extern cvar_t *gl_bloom_iterations;
extern cvar_t *gl_bloom_levels;
extern cvar_t *gl_bloom_downscale;
extern cvar_t *gl_bloom_sigma;
extern cvar_t *gl_hdr;
extern cvar_t *gl_hdr_auto;
extern cvar_t *r_dof_allow_stencil;

/* REND-09: Linear HDR & Display Color Management */
extern cvar_t *r_colorPipeline;
extern cvar_t *r_outputBackend;
extern cvar_t *r_hdrDisplay;
extern cvar_t *r_hdrOutputPaperWhite;
extern cvar_t *r_hdrOutputMaxNits;
extern cvar_t *r_hdrOutputCalibration;
extern cvar_t *r_outputDither;
extern cvar_t *r_gamma_ui;

/* REND-08: Modern Presentation & Visibility Suite */
extern cvar_t *r_depthFade;
extern cvar_t *r_depthFadeScale;
extern cvar_t *r_ext_alpha_to_coverage;
extern cvar_t *r_liquid;
extern cvar_t *r_liquidRipples;
extern cvar_t *r_underwater;
extern cvar_t *r_motionBlur;
extern cvar_t *r_motionBlurStrength;
extern cvar_t *r_motionBlurMax;
extern cvar_t *r_celShadingSteps;
extern cvar_t *r_celShadingWeaponScale;
extern cvar_t *r_celShadingWorld;
extern cvar_t *r_surfaceLightProxies;

static inline bool GL_IsLinearPipeline(void)
{
    if (!gl_static.use_shaders || !r_colorPipeline) {
        return false;
    }
    if (!gl_static.linear_pipeline_valid ||
        gl_static.linear_pipeline_mod != r_colorPipeline->modified_count) {
        gl_static.linear_pipeline =
            (R_ColorPipeline_Parse(r_colorPipeline->string) == R_COLOR_PIPELINE_LINEAR);
        gl_static.linear_pipeline_mod = r_colorPipeline->modified_count;
        gl_static.linear_pipeline_valid = true;
    }
    return gl_static.linear_pipeline;
}

// development variables
extern cvar_t *gl_znear;
extern cvar_t *gl_zfix;
extern cvar_t *r_lightmap_nearest;
extern cvar_t *r_particles_style;
extern cvar_t *r_caustics;
extern cvar_t *r_reflectivewater;
extern cvar_t *r_reflectivewater_scale;
extern cvar_t *gl_drawsky;
extern cvar_t *r_fastsky;
extern cvar_t *gl_showtris;
#if USE_DEBUG
extern cvar_t *gl_nobind;
extern cvar_t *gl_novbo;
extern cvar_t *gl_test;
#endif
extern cvar_t *gl_cull_nodes;
extern cvar_t *gl_cull_models;
extern cvar_t *gl_showcull;
extern cvar_t *gl_clear;
extern cvar_t *gl_novis;
extern cvar_t *gl_lockpvs;
extern cvar_t *gl_lightmap;
extern cvar_t *r_lightmap;
extern cvar_t *gl_fullbright;
extern cvar_t *gl_vertexlight;
extern cvar_t *gl_lightgrid;
extern cvar_t *r_lightgrid;
extern cvar_t *gl_showerrors;
extern cvar_t *gl_per_pixel_lighting; // use_shaders only

extern int32_t gl_shaders_modified;

void GL_UpdateOverbright(void);
void GL_UpdateLightmapFilter(void);
void GL_UpdateParticleTexture(void);
void GL_EnsureDecalAtlas(void);
void GL_EnsureParticleAtlas(void);
void GL_EnsureLiquidAtlas(void);
void GL_EnsureLiquidRippleTexture(void);
void GL_EnsureLiquidHazeTexture(void);
void GL_EnsureEnhancedFXAtlases(bool need_main, bool need_gore,
                                bool need_blood, bool need_impact_decal);
void GL_ReleaseEnhancedFXAtlases(void);
void GL_EnhancedFX_BeginFrame(void);
void GL_DrawBloodDecals(void);
void GL_DrawFXDistortion(void);
void GL_DrawEnhancedFX(void);
void GL_EnhancedFX_Shutdown(void);
bool GL_EnsureReflectTarget(int w, int h);
void GL_DrawDecals(void);
void GL_RebuildGammaTables(void);
float GL_GetDisplayGamma(void);

typedef enum {
    CULL_OUT,
    CULL_IN,
    CULL_CLIP
} glCullResult_t;

glCullResult_t GL_CullBox(const vec3_t bounds[2]);
glCullResult_t GL_CullSphere(const vec3_t origin, float radius);
glCullResult_t GL_CullLocalBox(const vec3_t origin, const vec3_t bounds[2]);

bool GL_AllocBlock(int width, int height, uint16_t *inuse,
                   int w, int h, int *s, int *t);

static inline void GL_ShiftLightmapBytes(const byte in[3], float out[3])
{
    int shift = gl_static.lightmap_shift;
    int cap = gl_static.map_overbright_cap;
    int r = in[0];
    int g = in[1];
    int b = in[2];

    if (shift > 0) {
        r = in[0] << shift;
        g = in[1] << shift;
        b = in[2] << shift;

        if ((r | g | b) > 255) {
            int max = r > g ? r : g;
            if (b > max)
                max = b;
            r = r * 255 / max;
            g = g * 255 / max;
            b = b * 255 / max;
        }
    } else if (shift < 0) {
        r = in[0] >> -shift;
        g = in[1] >> -shift;
        b = in[2] >> -shift;
    }

    if (cap < 255) {
        if (r > cap)
            r = cap;
        if (g > cap)
            g = cap;
        if (b > cap)
            b = cap;
    }

    out[0] = r;
    out[1] = g;
    out[2] = b;
}

#ifdef __cplusplus
#ifndef restrict
#define restrict __restrict
#define Q_RESTRICT_UNDEF_GL
#endif
#endif

void GL_MultMatrix(GLfloat *restrict out, const GLfloat *restrict a, const GLfloat *restrict b);
void GL_SetEntityAxis(void);
void GL_RotationMatrix(GLfloat *matrix);
void GL_RotateForEntity(void);

void GL_ClearErrors(void);
bool GL_ShowErrors(const char *func);

void GL_InitQueries(void);
void GL_DeleteQueries(void);

static inline void GL_AdvanceValue(float *restrict val, float target, float speed)
{
    if (speed <= 0) {
        *val = target;
    } else if (*val < target) {
        *val += speed * glr.fd.frametime;
        if (*val > target)
            *val = target;
    } else if (*val > target) {
        *val -= speed * glr.fd.frametime;
        if (*val < target)
            *val = target;
    }
}

#ifdef __cplusplus
#ifdef Q_RESTRICT_UNDEF_GL
#undef restrict
#undef Q_RESTRICT_UNDEF_GL
#endif
#endif

/*
 * gl_model.c
 *
 */

#define MOD_MAXSIZE_GPU     0x1000000

#if (defined _WIN32) && !(defined _WIN64)
#define MOD_MAXSIZE_CPU     0x400000
#else
#define MOD_MAXSIZE_CPU     0x800000
#endif

typedef struct {
    float   st[2];
} maliastc_t;

typedef struct {
    int16_t     pos[3];
    uint8_t     norm[2]; // lat, lng
} maliasvert_t;

typedef struct {
    vec3_t  scale;
    vec3_t  translate;
    vec3_t  bounds[2];
    vec_t   radius;
} maliasframe_t;

typedef char maliasskinname_t[MAX_QPATH];

typedef struct {
    int             numverts;
    int             numtris;
    int             numindices;
    int             numskins;
    uint16_t        *indices;
    maliasvert_t    *verts;
    maliastc_t      *tcoords;
#if USE_MD5
    maliasskinname_t *skinnames;
#endif
    image_t             **skins;
    kmq2_model_script_t script;
    image_t             *glow_skins[KMQ2_MAX_SCRIPT_SKINS];
    image_t             *detail_skins[KMQ2_MAX_SCRIPT_SKINS];
    image_t             *anim_skins[KMQ2_MAX_SCRIPT_SKINS][KMQ2_SCRIPT_MAX_ANIM_FRAMES];
    int                 anim_counts[KMQ2_MAX_SCRIPT_SKINS];
} maliasmesh_t;

typedef struct gl_world_mat_script_s {
    const kmq2_skin_script_t *sc;
    image_t                  *anim_images[KMQ2_SCRIPT_MAX_ANIM_FRAMES];
    int                       anim_count;
    image_t                  *glow_image;
    image_t                  *detail_image;
    image_t                  *env_image;
} gl_world_mat_script_t;

typedef struct {
    int             width;
    int             height;
    int             origin_x;
    int             origin_y;
    image_t         *image;
} mspriteframe_t;

#if USE_MD5

// the total amount of joints the renderer will bother handling
#define MD5_MAX_JOINTS      256
#define MD5_MAX_JOINTNAME   48
#define MD5_MAX_MESHES      32
#define MD5_MAX_WEIGHTS     8192
#define MD5_MAX_FRAMES      1024

/* Joint */
typedef struct {
    vec4_t pos;
    vec4_t axis[3];
} glJoint_t;

typedef struct {
    vec3_t pos;
    float scale;
    quat_t orient;
    vec3_t axis[3];
} md5_joint_t;

/* Vertex */
typedef struct {
    vec3_t normal;

    uint16_t start; /* start weight */
    uint16_t count; /* weight count */
} md5_vertex_t;

/* Weight */
typedef struct {
    vec3_t pos;
    float bias;
} md5_weight_t;

/* Mesh */
typedef struct {
    int num_verts;
    int num_indices;
    int num_weights;

    md5_vertex_t *vertices;
    maliastc_t *tcoords;
    uint16_t *indices;
    md5_weight_t *weights;
    uint8_t *jointnums;
} md5_mesh_t;

/* MD5 model + animation structure */
typedef struct {
    int num_meshes;
    int num_joints;
    int num_frames; // may not match model_t::numframes, but not fatal
    int num_skins;

    md5_mesh_t *meshes;
    md5_joint_t *skeleton_frames; // [num_joints][num_frames]
    image_t **skins;
} md5_model_t;

#endif

typedef struct {
    enum {
        MOD_FREE,
        MOD_ALIAS,
        MOD_SPRITE,
        MOD_EMPTY
    } type;

    char name[MAX_QPATH];
    unsigned registration_sequence;
    uint64_t fs_generation;
    memhunk_t hunk;

    int nummeshes;
    int numframes;

    maliasmesh_t *meshes; // MD2 / MD3
#if USE_MD5
    md5_model_t *skeleton; // MD5
#endif
    union {
        maliasframe_t *frames;
        mspriteframe_t *spriteframes;
    };

    GLuint buffers[2];
    GLuint md2_buffers[2];
    memhunk_t md2_hunk;
    bool md2_deferred;
} model_t;

// 2d:         xy[2]  | st[2]    | color[1]
// world:      xyz[3] | color[1] | st[2]    | lmst[2] | normal[3]
// mesh_shade: xyz[3] | color[4]
// mesh_flat:  xyz[3] | normal[3]
#define VERTEX_SIZE             11
#define MESH_SHADE_VERTEX_SIZE  7
#define MESH_FLAT_VERTEX_SIZE   6

void MOD_FreeUnused(void);
void MOD_FreeAll(void);
void MOD_EvictUnusedReferencingImage(const image_t *img);
void MOD_Init(void);
void MOD_Shutdown(void);

model_t *MOD_ForHandle(qhandle_t h);
qhandle_t GL_R_RegisterModel(const char *name);
void MOD_EnsureMD2Loaded(model_t *model);

/*
 * gl_surf.c
 *
 */
#define LIGHT_STYLE(i) \
    &glr.fd.lightstyles[gl_static.lightstylemap[(i)]]

#define LM_MAX_LIGHTMAPS    128
#define LM_MAX_BLOCK_WIDTH  (1 << 10)

typedef struct lightmap_s {
    uint16_t    mins[2];
    uint16_t    maxs[2];
    byte        *buffer;
} lightmap_t;

typedef struct {
    bool        dirty;
    bool        is_hdr;
    int         comp, block_size, block_shift, pixel_shift;
    float       add, modulate, scale;
    int         nummaps, maxmaps, block_bytes;
    uint16_t    inuse[LM_MAX_BLOCK_WIDTH];
    GLuint      texnums[LM_MAX_LIGHTMAPS];
    GLuint      deluxe_texnums[LM_MAX_LIGHTMAPS];
    bool        has_deluxemap;
    bool        bindless_locked[LM_MAX_LIGHTMAPS];
    lightmap_t  lightmaps[LM_MAX_LIGHTMAPS];
} lightmap_builder_t;

extern lightmap_builder_t lm;

void GL_AdjustColor(vec3_t color);
void GL_PushLights(mface_t *surf);
void GL_UploadLightmaps(void);
void GL_ShutdownGpuLightmaps(void);
void GL_RestoreShaderProgram(void);

/* PERF-09: Bindless world MDI, compute culling, Hi-Z, and GPU instancing */
void GL_WorldMdi_Free(void);
bool GL_WorldMdi_IsReady(void);
int32_t GL_WorldMdi_FaceIndex(const mface_t *surf);
void GL_WorldMdi_BeginPass(void);
void GL_WorldMdi_AddFace(const mface_t *surf, int32_t mdi_idx);
void GL_WorldMdi_FlushPass(void);
void GL_WorldMdi_BuildHiZ(void);
bool GL_EnsureInstanceSsbo(size_t required_bytes);
GLuint GL_CurrentInstanceSsbo(void);
bool GL_AllocInstanceSsbo(const void *data, size_t bytes, GLuint *out_buf, GLintptr *out_offset);
void GL_ShutdownGpuDriven(void);
bool GL_TryDrawInstancedAliasRun(entity_t *start_ent, entity_t **out_next);

void GL_RebuildLighting(void);
void GL_FreeWorld(void);
void GL_LoadWorld(const char *name);

static inline float GL_DlightInfluenceRadius(const dlight_t *dl)
{
    float radius = dl->radius + DLIGHT_CUTOFF;
    return radius > 0.0f ? radius : 0.0f;
}

/*
 * gl_state.c
 *
 */
#define GLS_DEFAULT             0ULL

#define GLS_DEPTHMASK_FALSE     BIT_ULL(0)
#define GLS_DEPTHTEST_DISABLE   BIT_ULL(1)
#define GLS_CULL_DISABLE        BIT_ULL(2)
#define GLS_BLEND_BLEND         BIT_ULL(3)
#define GLS_BLEND_ADD           BIT_ULL(4)
#define GLS_BLEND_MODULATE      BIT_ULL(5)

#define GLS_ALPHATEST_ENABLE    BIT_ULL(6)
#define GLS_TEXTURE_REPLACE     BIT_ULL(7)
#define GLS_SCROLL_ENABLE       BIT_ULL(8)
#define GLS_LIGHTMAP_ENABLE     BIT_ULL(9)
#define GLS_WARP_ENABLE         BIT_ULL(10)
#define GLS_INTENSITY_ENABLE    BIT_ULL(11)
#define GLS_GLOWMAP_ENABLE      BIT_ULL(12)
#define GLS_CLASSIC_SKY         BIT_ULL(13)
#define GLS_DEFAULT_SKY         BIT_ULL(14)
#define GLS_DEFAULT_FLARE       BIT_ULL(15)

#define GLS_MESH_MD2            BIT_ULL(16)
#define GLS_MESH_MD5            BIT_ULL(17)
#define GLS_MESH_LERP           BIT_ULL(18)
#define GLS_MESH_SHELL          BIT_ULL(19)
#define GLS_MESH_SHADE          BIT_ULL(20)

#define GLS_SHADE_SMOOTH        BIT_ULL(21)
#define GLS_SCROLL_X            BIT_ULL(22)
#define GLS_SCROLL_Y            BIT_ULL(23)
#define GLS_SCROLL_FLIP         BIT_ULL(24)
#define GLS_SCROLL_SLOW         BIT_ULL(25)

#define GLS_FOG_GLOBAL          BIT_ULL(26)
#define GLS_FOG_HEIGHT          BIT_ULL(27)
#define GLS_FOG_SKY             BIT_ULL(28)
// Q2RE fog model: global/height fog attenuate by Euclidean eye distance
// (length(world_pos - vieworg)) instead of planar view depth. Selected per
// frame from refdef_t::fog_radial (see GL_SetupFrame fog bits in main.c).
#define GLS_FOG_RADIAL          BIT_ULL(58)

#define GLS_BLOOM_GENERATE      BIT_ULL(29)
#define GLS_BLOOM_OUTPUT        BIT_ULL(30)
#define GLS_BLOOM_SHELL         BIT_ULL(31)

#define GLS_BLUR_GAUSS          BIT_ULL(32)
#define GLS_BLUR_BOX            BIT_ULL(33)

#define GLS_DYNAMIC_LIGHTS      BIT_ULL(34)
#define GLS_RIMLIGHT            BIT_ULL(35)
#define GLS_DOF                 BIT_ULL(36)
#define GLS_CRT                 BIT_ULL(37)
#define GLS_REFRACT_ENABLE      BIT_ULL(38)
#define GLS_POSTFX              BIT_ULL(39)
#define GLS_BLOOM_PREFILTER     BIT_ULL(40)
#define GLS_EXPOSURE_UPDATE     BIT_ULL(41)
#define GLS_ITEM_COLORIZE       BIT_ULL(42)
#define GLS_ITEM_COLORIZE_BASE  BIT_ULL(43)
#define GLS_DOF_COC             BIT_ULL(44)
#define GLS_DOF_DOWNSAMPLE      BIT_ULL(45)
#define GLS_DOF_BOKEH           BIT_ULL(46)
#define GLS_DOF_TENT            BIT_ULL(47)
#define GLS_SHADOW_FILTER_BIT0  BIT_ULL(48)
#define GLS_SHADOW_FILTER_BIT1  BIT_ULL(49)
#define GLS_CLUSTERED_LIGHTS    BIT_ULL(50)
#define GLS_BLEND_PREMUL        BIT_ULL(51)
#define GLS_BLOOM_DOWNSAMPLE    BIT_ULL(52)
#define GLS_BLOOM_UPSAMPLE      BIT_ULL(53)
#define GLS_BLOOM_SHOW          BIT_ULL(54)
#define GLS_LUMA_DOWNSAMPLE     BIT_ULL(55)
#define GLS_CAUSTICS_ENABLE     BIT_ULL(56)
#define GLS_REFLECT_ENABLE      BIT_ULL(57)
#define GLS_BLEND_MOD2X         BIT_ULL(59)
#define GLS_MENU_BLUR           BIT_ULL(60)

#define GLS_SHADOW_FILTER_HARD   0ULL
#define GLS_SHADOW_FILTER_PCF    GLS_SHADOW_FILTER_BIT0
#define GLS_SHADOW_FILTER_MOMENT GLS_SHADOW_FILTER_BIT1
#define GLS_SHADOW_FILTER_PCSS   (GLS_SHADOW_FILTER_BIT0 | GLS_SHADOW_FILTER_BIT1)
#define GLS_SHADOW_FILTER_MASK   (GLS_SHADOW_FILTER_BIT0 | GLS_SHADOW_FILTER_BIT1)
#define GLS_DYNAMIC_LIGHT_MASK   (GLS_DYNAMIC_LIGHTS | GLS_SHADOW_FILTER_MASK | GLS_CLUSTERED_LIGHTS)

#define GL_DLIGHT_RECEIVER_WEAPON       BIT_ULL(63)
#define GL_DLIGHT_RECEIVER_OWNER_MASK   0x7fffffffULL

#define GLS_BLEND_MASK          (GLS_BLEND_BLEND | GLS_BLEND_ADD | GLS_BLEND_MODULATE | GLS_BLEND_PREMUL | GLS_BLEND_MOD2X)
#define GLS_COMMON_MASK         (GLS_DEPTHMASK_FALSE | GLS_DEPTHTEST_DISABLE | GLS_CULL_DISABLE | GLS_BLEND_MASK)
#define GLS_SKY_MASK            (GLS_CLASSIC_SKY | GLS_DEFAULT_SKY)
#define GLS_FOG_MASK            (GLS_FOG_GLOBAL | GLS_FOG_HEIGHT | GLS_FOG_SKY | GLS_FOG_RADIAL)
// Fog bits that require the per-fragment world position varying.
#define GLS_FOG_WORLDPOS        (GLS_FOG_HEIGHT | GLS_FOG_RADIAL)
#define GLS_MESH_ANY            (GLS_MESH_MD2 | GLS_MESH_MD5)
#define GLS_MESH_MASK           (GLS_MESH_ANY | GLS_MESH_LERP | GLS_MESH_SHELL | GLS_MESH_SHADE)
#define GLS_BLOOM_MASK          (GLS_BLOOM_GENERATE | GLS_BLOOM_OUTPUT | GLS_BLOOM_SHELL)
#define GLS_BLUR_MASK           (GLS_BLUR_GAUSS | GLS_BLUR_BOX)
#define GLS_DOF_MASK            (GLS_DOF | GLS_DOF_COC | GLS_DOF_DOWNSAMPLE | GLS_DOF_BOKEH | GLS_DOF_TENT)
#define GLS_SHADER_MASK         (GLS_ALPHATEST_ENABLE | GLS_TEXTURE_REPLACE | GLS_SCROLL_ENABLE | \
                                 GLS_LIGHTMAP_ENABLE | GLS_WARP_ENABLE | GLS_REFRACT_ENABLE | GLS_INTENSITY_ENABLE | \
                                 GLS_GLOWMAP_ENABLE | GLS_SKY_MASK | GLS_DEFAULT_FLARE | GLS_MESH_MASK | \
                                 GLS_FOG_MASK | GLS_BLOOM_MASK | GLS_BLUR_MASK | GLS_DYNAMIC_LIGHT_MASK | \
                                 GLS_RIMLIGHT | GLS_DOF_MASK | GLS_CRT | GLS_POSTFX | GLS_BLOOM_PREFILTER | \
                                 GLS_BLOOM_DOWNSAMPLE | GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW | \
                                 GLS_EXPOSURE_UPDATE | GLS_LUMA_DOWNSAMPLE | \
                                 GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE | \
                                 GLS_ITEM_COLORIZE | GLS_ITEM_COLORIZE_BASE | GLS_BLEND_MASK | \
                                 GLS_MENU_BLUR)
#define GLS_UNIFORM_MASK        (GLS_WARP_ENABLE | GLS_REFRACT_ENABLE | GLS_LIGHTMAP_ENABLE | GLS_INTENSITY_ENABLE | \
                                 GLS_SKY_MASK | GLS_FOG_MASK | GLS_BLOOM_OUTPUT | GLS_BLOOM_PREFILTER | \
                                 GLS_BLOOM_DOWNSAMPLE | GLS_BLOOM_UPSAMPLE | GLS_BLOOM_SHOW | GLS_BLUR_MASK | \
                                 GLS_DYNAMIC_LIGHTS | GLS_RIMLIGHT | GLS_DOF_MASK | GLS_CRT | GLS_POSTFX | \
                                 GLS_EXPOSURE_UPDATE | GLS_LUMA_DOWNSAMPLE | \
                                 GLS_CAUSTICS_ENABLE | GLS_REFLECT_ENABLE | GLS_MENU_BLUR)
#define GLS_SCROLL_MASK         (GLS_SCROLL_ENABLE | GLS_SCROLL_X | GLS_SCROLL_Y | GLS_SCROLL_FLIP | GLS_SCROLL_SLOW)

typedef enum {
    VERT_ATTR_POS,
    VERT_ATTR_TC,
    VERT_ATTR_LMTC,
    VERT_ATTR_COLOR,
    VERT_ATTR_NORMAL,
    VERT_ATTR_COUNT,

    // MD2
    VERT_ATTR_MESH_TC = 0,
    VERT_ATTR_MESH_NEW_POS = 1,
    VERT_ATTR_MESH_OLD_POS = 2,

    // MD5
    VERT_ATTR_MESH_NORM = VERT_ATTR_NORMAL,
    VERT_ATTR_MESH_VERT = 1,
} glVertexAttr_t;

typedef enum {
    GLA_NONE        = 0,
    GLA_VERTEX      = BIT(VERT_ATTR_POS),
    GLA_TC          = BIT(VERT_ATTR_TC),
    GLA_LMTC        = BIT(VERT_ATTR_LMTC),
    GLA_COLOR       = BIT(VERT_ATTR_COLOR),
    GLA_NORMAL      = BIT(VERT_ATTR_NORMAL),
    GLA_MESH_STATIC = MASK(2),
    GLA_MESH_LERP   = MASK(3),
} glArrayBits_t;

typedef enum {
    VA_NONE,

    VA_SPRITE,
    VA_EFFECT,
    VA_NULLMODEL,
    VA_OCCLUDE,
    VA_SHADOW_ALPHA,
    VA_POSTPROCESS,
    VA_MESH_SHADE,
    VA_MESH_FLAT,  // also used for per-pixel lighting
    VA_2D,
    VA_3D,
    VA_DECAL,

    VA_TOTAL,

    VA_DEBUG = VA_OCCLUDE // VA_OCCLUDE happens to have the layout needed to debug lines
} glVertexArray_t;

// VA_2D
typedef struct {
    vec2_t      xy;
    vec2_t      st;
    uint32_t    c;
} glVertexDesc2D_t;

typedef enum {
    TMU_TEXTURE,
    TMU_LIGHTMAP,
    TMU_GLOWMAP,
    TMU_REFRACT,
    TMU_REFLECT,
    TMU_EXPOSURE,
    TMU_LUT,
    TMU_SHADOW,
    TMU_SHADOW_MOMENT,
    TMU_SHADOW_CMP,
    TMU_GI_GRID,
    TMU_VOLUMETRIC_3D,
    TMU_VOLUMETRIC_2D,
    TMU_NORMALMAP,
    TMU_ORMMAP,
    TMU_DELUXEMAP,
    MAX_TMUS,

    // REND-10 IBL aliases (postfx-only TMU_EXPOSURE/TMU_LUT never overlap world/entity)
    TMU_BRDF_LUT      = TMU_EXPOSURE,
    TMU_IBL_ENV       = TMU_LUT,
    // REND-15 single-TMU cookie/gobo/IES alias (TMU_VOLUMETRIC_2D is postfx-only; keeps <= 16 TMUs)
    TMU_LIGHT_COOKIES = TMU_VOLUMETRIC_2D,
    // Enhanced liquids aliases (pbr_mat excludes GLS_WARP_ENABLE; never overlaps)
    TMU_LIQUID_DEPTH  = TMU_NORMALMAP,
    TMU_LIQUID_ATLAS  = TMU_ORMMAP,
    TMU_LIQUID_RIPPLE = TMU_DELUXEMAP,
    TMU_LIQUID_HAZE   = TMU_DELUXEMAP,
    // Opaque forward caustics alias (non-warp faces never sample u_refract)
    TMU_CAUSTIC_TILE  = TMU_REFRACT,

    // MD5 (buffer textures; MD5 never uses lightmaps or refraction, avoiding PBR TMU_ORMMAP/TMU_DELUXEMAP collision)
    TMU_SKEL_WEIGHTS  = TMU_LIGHTMAP,
    TMU_SKEL_JOINTNUMS = TMU_REFRACT,

    // REND-22 Enhanced Effects & PBR Blood Decal aliases (strictly <= 16 TMUs)
    TMU_FX_ATLAS      = TMU_TEXTURE,
    TMU_FX_NORMAL     = TMU_LIGHTMAP,
    TMU_GORE_ATLAS    = TMU_GLOWMAP,
    TMU_GORE_NORMAL   = TMU_REFRACT,
    TMU_FX_DEPTH      = TMU_REFLECT,
    TMU_BLOOD_ATLAS   = TMU_TEXTURE,
    TMU_BLOOD_NORMAL  = TMU_NORMALMAP,
} glTmu_t;

typedef enum {
    GLB_VBO,
    GLB_EBO,
    GLB_UBO,

    GLB_COUNT
} glBufferBinding_t;

enum { UBO_UNIFORMS, UBO_SKELETON, UBO_DLIGHTS, UBO_SHADOWS, UBO_BLUR, UBO_VOLUMETRICS, UBO_PBR_PROBES };
enum {
    SSBO_WEIGHTS,
    SSBO_JOINTNUMS,
    SSBO_LIGHT_CLUSTERS,
    SSBO_LIGHT_RECORDS,
    SSBO_SHADOW_PAGES,
    SSBO_LIGHTMAP_STYLES,
    SSBO_WORLD_BINDLESS,
    SSBO_INSTANCE_DATA
};

#define GL_SHADOW_MAX_PAGES 128
#define GL_SHADOW_MAX_PAGES_UBO 64
#define GL_SHADOW_MAX_RESOLUTION 4096

// GL receiver opacity curve for filtered visibility. Values above 1 darken
// partial PCF/PCSS/VSM/EVSM coverage without changing fully lit or fully
// blocked samples, bringing filtered local shadows closer to Q2 Rerelease.
#define GL_SHADOW_VISIBILITY_EXPONENT_GLSL "2.0"

// EVSM4 warp exponents shared by the moment writer (shadow.c) and receiver
// (shader.c). Depth is remapped linearly to x in [-1, 1] and encoded into
// (exp(+c*x), exp(+2*c*x), -exp(-c*x), exp(-2*c*x)).
// FP32 RGBA32F uses c = 15.0 (max exp(30) ~ 1.07e13 << 3.4e38);
// FP16 RGBA16F fallback caps c = 5.0 (max exp(10) ~ 22026 < 65504).
#define GL_SHADOW_EVSM_EXPONENT_FP32 15.0f
#define GL_SHADOW_EVSM_EXPONENT_FP16 5.0f
#define GL_SHADOW_EVSM_EXPONENT 5.0
#define GL_SHADOW_EVSM_EXPONENT_GLSL STRINGIFY(GL_SHADOW_EVSM_EXPONENT)

typedef struct {
    vec3_t    position;
    float     radius;
    vec4_t    color; // a = intensity
    vec4_t    cone; // a = angle
    vec4_t    shadow_pages0;
    vec4_t    shadow_pages1;
} glDlight_t;

typedef struct {
    vec4_t      oldscale;
    vec4_t      newscale;
    vec4_t      translate;
    vec4_t      shadedir;
    vec4_t      color;
    vec4_t      pad_0;
    GLfloat     pad_1;
    GLfloat     pad_2;
    GLfloat     pad_3;
    GLuint      weight_ofs;
    GLuint      jointnum_ofs;
    GLfloat     shellscale;
    GLfloat     backlerp;
    GLfloat     frontlerp;
} glMeshBlock_t;

/* PERF-09: GPU-instanced MD2/MD3 alias mesh record (SSBO_INSTANCE_DATA, std430, 144 bytes) */
typedef struct {
    mat4_t      m_model;
    vec4_t      old_scale; /* xyz = oldscale, w = backlerp */
    vec4_t      new_scale; /* xyz = newscale, w = frontlerp */
    vec4_t      translate; /* xyz = translate, w = shellscale */
    vec4_t      shadedir;  /* xyz = shadedir, w = 0 */
    vec4_t      color;     /* rgba */
} glMeshInstance_t;

/* PERF-09: GPU-instanced particle batch header + instance record (SSBO_INSTANCE_DATA, std430) */
typedef struct {
    vec4_t      view_right;   /* xyz = viewaxis[1], w = partscale */
    vec4_t      view_up;      /* xyz = viewaxis[2], w = 0 */
    vec4_t      view_forward; /* xyz = viewaxis[0], w = 0 */
    vec4_t      view_origin;  /* xyz = vieworg,     w = 0 */
} glParticleHeader_t;

typedef struct {
    vec4_t      origin_scale; /* xyz = origin, w = particle scale */
    vec4_t      color;        /* rgba */
} glParticleInstance_t;

/* PERF-09: Bindless world material descriptor (SSBO_WORLD_BINDLESS, std430, 32 bytes) */
typedef struct {
    uint64_t    tex_handle;
    uint64_t    lm_handle;
    uint64_t    glow_handle;
    uint32_t    flags;        /* BIT(0)=has_glowmap, BIT(1)=intensity_enable */
    uint32_t    pad;
} glWorldMdiMat_t;

typedef struct {
    mat4_t     m_model;
    mat4_t     m_view_proj;
    mat4_t     m_mvp;
    union {
        mat4_t          m_sky[2];
        glMeshBlock_t   mesh;
    };
    GLfloat     time;
    GLfloat     modulate;
    GLfloat     add;
    GLfloat     intensity;
    GLfloat     intensity2;
    GLfloat     fog_sky_factor;
    vec2_t      w_amp;
    vec2_t      w_phase;
    vec2_t      scroll;
    vec4_t      fog_color;
    vec4_t      heightfog_start;
    vec4_t      heightfog_end;
    GLfloat     heightfog_density;
    GLfloat     heightfog_falloff;
    GLfloat     refract_scale;
    GLfloat     refract_pad;
    vec4_t      dof_params; // x = uBlurRange, y = uFocusDistance, z = uFocusRange, w = uLumaStrength
    vec4_t      dof_screen; // x = uScreenWidth, y = uScreenHeight, z = zNear, w = zFar
    vec4_t      vieworg; // w = pad
    vec4_t      crt_params; // x = amount, y = scanline strength, z = mask strength, w = curvature
    vec4_t      crt_params2; // x = chromatic, y = time seconds, z = inv width, w = inv height
    vec4_t      crt_texel; // x = inv width, y = inv height, z = width, w = height
    vec4_t      crt_signal; // x = ntsc mode (0..2), y = ntsc strength, z = lcd enable, w = lcd grid
    vec4_t      crt_display; // x = lcd ghosting, y = mono mode (0..3), z = mono persist, w = frame_mod4
    vec4_t      postfx_bloom; // x = threshold, y = knee, z = intensity, w = scene saturation
    vec4_t      postfx_bloom2; // x = bloom saturation, y = glow enable, z = firefly clamp, w = bloom levels
    vec4_t      postfx_bloom_pass; // x = src inv width, y = src inv height, z = sample step / tent radius, w = scatter alpha
    vec4_t      postfx_hdr; // x = exposure, y = inv_white_mapped, z = gamma, w = enabled
    vec4_t      postfx_hdr2; // x = tonemap mode, y = white point, z = display gamma, w = pad
    vec4_t      postfx_color; // x = brightness, y = contrast, z = saturation, w = enabled
    vec4_t      postfx_tint; // rgb = tint, w = pad
    vec4_t      postfx_auto; // x = enabled, y = min luma, z = max luma, w = adapt alpha
    vec4_t      postfx_split_shadow; // rgb = shadow tint, w = pad
    vec4_t      postfx_split_highlight; // rgb = highlight tint, w = pad
    vec4_t      postfx_split_params; // x = strength, y = balance, zw = pad
    vec4_t      postfx_lut; // x = intensity, y = size, z = inv width, w = inv height
    vec4_t      viewdir; // xyz = view forward, w = pad
    vec4_t      postfx_voodoo; // x = retro mode (0..4), y = dither mode, z = filter/palette param, w = 1/gamma
    vec4_t      postfx_voodoo2; // x = virt width, y = virt height, z = inv virt width, w = inv virt height
    vec4_t      retro_3d; // x = PSX snap width, y = PSX snap height, z = PSX affine strength, w = N64 3-point enable
    vec4_t      fx_params; // x = caustics strength, y = reflect strength (>0 water, <0 mirror), z = cam underwater, w = pad
    mat4_t      m_reflect_vp;
    vec4_t      hdr_out_params; // x = linear_pipeline (0/1), y = output_dither (0/1), z = calibration (0..2), w = lm_is_hdr (0/1)
    vec4_t      hdr_out_params2; // x = paper_white_nits, y = max_nits, z = gamma_ui (0/1), w = cel_steps (0 or 2..8)
    vec4_t      present_fx; // xy = motion_blur_vel, z = cel_world (0..1), w = depth_fade_inv_dist (0 = off)
    vec4_t      present_fx2; // rgb = underwater absorption, a = underwater blend (0..1)
    vec4_t      present_fx3; // x = uw_dispersion, y = uw_vignette, z = liquid_enable (0/1), w = depth_fade_znear
    vec4_t      ripple_pos[R_LIQUID_SHADER_RIPPLES]; // xyz = world pos, w = age (sec)
    vec4_t      ripple_params[R_LIQUID_SHADER_RIPPLES]; // x = radius, y = strength, z = inv_dur, w = active
    /* REND-11: Realtime lighting, Sun CSM, GI grid, and opt-in SSAO/GTAO */
    vec4_t      r11_lighting;    // x = mode (0=classic,1=hybrid,2=realtime), y = gi_mode (0..2), z = gi_strength, w = direct_scale
    vec4_t      r11_sun_dir;     // xyz = sun_dir (toward ground), w = tan(sun_angle * 0.5)
    vec4_t      r11_sun_color;   // rgb = sun_color, a = sun_intensity (0 when inactive)
    vec4_t      r11_sky_ambient; // rgb = sky_ambient, a = far_cascade_active (0/1)
    vec4_t      r11_gi_mins;     // xyz = gi_grid.mins, w = gi_grid.valid (0/1)
    vec4_t      r11_gi_inv_size; // xyz = gi_grid.inv_size, w = ent_sky_exposure
    vec4_t      r11_ssao;        // x = ssao_mode (0..2), y = strength, z = radius, w = tan_half_fov_y
    /* REND-12: Volumetric lighting & volumetric fog composite/transparent controls */
    vec4_t      r12_vol;         // x = eff_mode (0/1/2), y = debug_mode (0..2), z = vol_near, w = vol_far
    vec4_t      r12_vol2;        // x = log_scale, y = log_bias, z = total_limit, w = sky_preserve
    /* REND-10: Unified PBR material + IBL + Parallax controls */
    vec4_t      r10_pbr;         // x = pbr_mode (0/1/2), y = normal_scale, z = ibl_strength, w = parallax_mode
    vec4_t      r10_pbr2;        // x = parallax_scale, y = spec_aa, z = probes_enabled, w = debug_mode
    vec4_t      r10_mat;         // x = mat_roughness, y = mat_metallic, z = mat_mask, w = mat_f0
    /* REND-16: Extended PBR (SSS, Clearcoat, Dynamic Outdoor Weather Wetness) */
    vec4_t      r16_pbr_ext;     // x = sss_on, y = clearcoat_on, z = wetness_eff, w = time_sec
    vec4_t      r16_mat_ext;     // x = sss_strength, y = cc_strength, z = cc_roughness, w = wetness_scale
    vec4_t      r16_mat_sss;     // xyz = sss_color, w = decal_kind_override
    /* REND-18: Blue-noise Vogel PCF, cutout dithering, lit smoke, reactive decals, scotopic & CAS */
    vec4_t      r18_params;      // x = vogel_pcf, y = vogel_taps, z = cutout_density, w = frame_phase
    vec4_t      r18_params2;     // x = smoke_lighting, y = reactive_decals, z = scotopic, w = cas_sharpness
    /* REND-14 / REND-15 / REND-19: SSR, Contact Shadows, Cookies & TAA */
    vec4_t      r14_ssr;         // x = ssr_mode, y = max_rough, z = thickness, w = contact_strength
    vec4_t      r14_contact;     // x = contact_on, y = contact_dist, z = taa_on, w = taa_sharpness
    vec4_t      r14_contact_dir; // xyz = view-space primary light dir, w = contact_on
    vec4_t      r15_cookies;     // x = cookies_on, y = ies_on, z = cookie_layers, w = time_sec
    vec4_t      r19_taa;         // x = taa_active, y = hist_valid, z = taa_sharpness, w = ssr_hist_valid
    mat4_t      r19_reproj;      // prev_vp * inv(cur_vp)
    /* Enhanced liquids & Quake Champions-grade optical pipeline */
    vec4_t      liquid_wave;       // x = time, y = world_amp, z = freq, w = speed
    vec4_t      liquid_optics;     // x = max_screen_ofs, y = dispersion, z = absorption, w = quality (0..4)
    vec4_t      liquid_surface;    // x = foam, y = flow_advect, z = half_focal_x, w = half_focal_y
    vec4_t      liquid_bounds;     // x = min_u, y = min_v, z = max_u, w = max_v
    vec4_t      liquid_flags;      // x = depth_valid, y = liquid_lightmaps, z = z_far, w = liquid_kind
    vec4_t      liquid_view_right; // xyz = world right, w = 3D wave height
    vec4_t      liquid_view_up;    // xyz = world up, w = refract_max_mip
    mat4_t      m_inv_view_proj;   // inverse 3D view-projection (deferred screen-space caustics)
    vec4_t      liquid_vol_min[R_LIQUID_MAX_VOLUMES]; // xyz = AABB min, w = pad
    vec4_t      liquid_vol_max[R_LIQUID_MAX_VOLUMES]; // xyz = AABB max (z = surface plane), w = kind
    vec4_t      liquid_vol_info;   // x = vol_count, y = z_near, z = z_far, w = strength
    vec4_t      liquid_haze_grid;  // xy = grid_min_xy, zw = inv_world_size_xy
    vec4_t      liquid_haze_params;// x = z_min, y = z_span, z = max_height, w = strength
    /* Depth-reprojected camera motion blur controls */
    vec4_t      motion_blur;       // x = shutter_scale, y = max_radius, z = sample_count, w = depth_reproj (0/1)
    r_liquid_banks_t banks;
    vec4_t      uw_inscatter;
    /* REND-22: Enhanced Effects, FX Distortion, and PBR Wet-Blood Decals */
    vec4_t      efx_params;        // x = softness_scale, y = lighting_tier (0..3), z = quality (0..4), w = lighting_enabled (0/1)
    vec4_t      efx_viewmodel;     // x = vm_proj_00 (0 = inactive), y = vm_proj_11, z = chromatic_strength, w = distort_max_uv
    vec4_t      efx_screen;        // x = inv_w, y = inv_h, z = z_near, w = z_far
    /* Q2MP-03: Competitive r_drawflat wall/floor overrides (.w = enabled 0/1) */
    vec4_t      comp_drawflat_wall;
    vec4_t      comp_drawflat_floor;
} glUniformBlock_t;

typedef struct {
    GLint          num_dlights;
    GLint          pad[3];
    renderer_light_cluster_uniform_t cluster;
    glDlight_t     lights[MAX_DLIGHTS];
} glUniformDlights_t;

typedef struct {
    mat4_t      matrix;
    vec4_t      params; // x = filter mode, y = inv resolution, z = bias, w = normal offset
    vec4_t      location; // x = physical array layer, y = pad, z = linear near_z, w = linear inv_range (0 = ortho)
} glShadowPage_t;

typedef struct {
    vec4_t          params; // x = active pages, y = strength, z = filter softness, w = filter family
    vec4_t          sun; // x = first page, y = count, z = bias, w = strength
    vec4_t          moment_tuning; // x = min_var_scale, y = evsm_exponent, z = fp_eps, w = pad
    glShadowPage_t  pages[GL_SHADOW_MAX_PAGES_UBO];
} glUniformShadowPages_t;

#define GL_BLUR_MAX_RADIUS  R_BLOOM_GAUSS_MAX_RADIUS
#define GL_BLUR_MAX_TAPS    ((R_BLOOM_GAUSS_MAX_TAPS + 1) / 2)

typedef struct {
    vec4_t          params; // x = symmetric tap count, y = sigma, z/w = pad
    vec4_t          taps[GL_BLUR_MAX_TAPS]; // xy = tap 2k (offset, weight), zw = tap 2k+1
} glUniformBlur_t;

typedef struct {
    glTmu_t             client_tmu;
    glTmu_t             server_tmu;
    GLuint              texnums[MAX_TMUS];
    GLuint              samplers[MAX_TMUS];
    GLuint              texnumcube;
    GLuint              texnum_light_cookies;
    GLuint              current_program;
    GLuint              shadow_pages_ssbo_bound;
    glStateBits_t       state_bits;
    glArrayBits_t       array_bits;
    GLuint              currentbuffer[GLB_COUNT];
    glVertexArray_t     currentva;
    const GLfloat      *currentmodelmatrix;
    const GLfloat      *currentviewmatrix;
    mat4_t              view_matrix;
    mat4_t              proj_matrix;
    glUniformBlock_t    u_block;
    bool                u_block_dirty;
    glUniformDlights_t  u_dlights;
    glUniformShadowPages_t u_shadows;
    glUniformBlur_t     u_blur;
    uint64_t            dlight_bits;
    uint64_t            dlight_receiver_key;
    uint64_t            ext_bits;
    uint64_t            program_ext_bits;
    bool                retro_3d_active;
    bool                volumetric_fog_active;
    bool                pbr_active;
} glState_t;

extern glState_t gls;

#define VBO_OFS(n)  ((void *)(n))

typedef struct {
    uint8_t size;
    bool type;
    uint8_t stride;
    uint8_t offset;
} glVaDesc_t;

typedef struct {
    const char *name;

    void (*init)(void);
    void (*shutdown)(void);
    void (*clear_state)(void);
    void (*setup_2d)(void);
    void (*setup_3d)(void);

    void (*load_matrix)(GLenum mode, const GLfloat *matrix, const GLfloat *view);
    void (*load_uniforms)(void);
    void (*update_blur)(void);

    void (*state_bits)(glStateBits_t bits);
    void (*array_bits)(glArrayBits_t bits);

    void (*array_pointers)(const glVaDesc_t *desc, const GLfloat *ptr);
    void (*tex_coord_pointer)(const GLfloat *ptr);

    void (*color)(GLfloat r, GLfloat g, GLfloat b, GLfloat a);

    bool (*use_per_pixel_lighting)(void);
    void (*load_lights)(void);
} glbackend_t;

extern const glbackend_t *gl_backend;

extern const mat4_t gl_identity;

static inline void GL_ActiveTexture(glTmu_t tmu)
{
    if (gls.server_tmu != tmu) {
        qglActiveTexture(GL_TEXTURE0 + tmu);
        gls.server_tmu = tmu;
    }
}

static inline void GL_ClientActiveTexture(glTmu_t tmu)
{
    if (gls.client_tmu != tmu) {
        qglClientActiveTexture(GL_TEXTURE0 + tmu);
        gls.client_tmu = tmu;
    }
}

static inline void GL_BindSampler(glTmu_t tmu, GLuint sampler)
{
    if (qglBindSampler && gls.samplers[tmu] != sampler) {
        qglBindSampler(tmu, sampler);
        gls.samplers[tmu] = sampler;
    }
}

static inline uint64_t GL_EffectiveExtBits(void)
{
    return gls.ext_bits |
           (gls.retro_3d_active ? GLSEXT_RETRO_3D : 0ULL) |
           (gls.volumetric_fog_active ? GLSEXT_VOLUMETRIC_FOG : 0ULL) |
           (gls.pbr_active ? GLSEXT_PBR_MATERIAL : 0ULL);
}

static inline void GL_ExtBits(uint64_t ext)
{
    gls.ext_bits = ext;
}

static inline void GL_StateBits(glStateBits_t bits)
{
    if (gls.state_bits != bits || gls.program_ext_bits != GL_EffectiveExtBits()) {
        gl_backend->state_bits(bits);
        gls.state_bits = bits;
    }
}

static inline void GL_ArrayBits(glArrayBits_t bits)
{
    if (gls.array_bits != bits) {
        gl_backend->array_bits(bits);
        gls.array_bits = bits;
    }
}

static inline void GL_ForceMatrix(const GLfloat *model, const GLfloat *view)
{
    gl_backend->load_matrix(GL_MODELVIEW, model, view);
    gls.currentmodelmatrix = model;
    gls.currentviewmatrix = view;
}

static inline void GL_LoadMatrix(const GLfloat *model, const GLfloat *view)
{
    if (gls.currentmodelmatrix != model ||
        gls.currentviewmatrix != view) {
        gl_backend->load_matrix(GL_MODELVIEW, model, view);
        gls.currentmodelmatrix = model;
        gls.currentviewmatrix = view;
    }
}

static inline void GL_LoadUniforms(void)
{
    if (gls.u_block_dirty && gl_backend->load_uniforms) {
        gl_backend->load_uniforms();
        gls.u_block_dirty = false;
    }
}

static inline void GL_LoadLights(void)
{
    if (glr.clustered_lights_active &&
        !(glr.ppl_dlight_receiver_key & GL_DLIGHT_RECEIVER_WEAPON)) {
        if (gls.dlight_bits != UINT64_MAX || gls.dlight_receiver_key != 0) {
            if (gl_backend->load_lights) {
                gl_backend->load_lights();
            }
            gls.dlight_bits = UINT64_MAX;
            gls.dlight_receiver_key = 0;
        }
        return;
    }

    if ((gls.dlight_bits != glr.ppl_dlight_bits ||
         gls.dlight_receiver_key != glr.ppl_dlight_receiver_key) &&
        gl_backend->load_lights) {
        gl_backend->load_lights();
        gls.dlight_bits = glr.ppl_dlight_bits;
        gls.dlight_receiver_key = glr.ppl_dlight_receiver_key;
    }
}

static inline glBufferBinding_t GL_BindingForTarget(GLenum target)
{
    switch (target) {
    case GL_ARRAY_BUFFER:
        return GLB_VBO;
    case GL_ELEMENT_ARRAY_BUFFER:
        return GLB_EBO;
    case GL_UNIFORM_BUFFER:
        return GLB_UBO;
    default:
        q_unreachable();
    }
}

static inline void GL_BindBuffer(GLenum target, GLuint buffer)
{
    glBufferBinding_t i = GL_BindingForTarget(target);
    if (gls.currentbuffer[i] != buffer) {
        qglBindBuffer(target, buffer);
        gls.currentbuffer[i] = buffer;
    }
}

static inline void GL_BindBufferBase(GLenum target, GLuint index, GLuint buffer)
{
    glBufferBinding_t i = GL_BindingForTarget(target);
    qglBindBufferBase(target, index, buffer);
    gls.currentbuffer[i] = buffer;
}

static inline void GL_BindBufferRange(GLenum target, GLuint index, GLuint buffer,
                                      GLintptr offset, GLsizeiptr size)
{
    glBufferBinding_t i = GL_BindingForTarget(target);
    qglBindBufferRange(target, index, buffer, offset, size);
    gls.currentbuffer[i] = buffer;
}

static inline void GL_ClearDepth(GLfloat d)
{
    if (qglClearDepthf)
        qglClearDepthf(d);
    else
        qglClearDepth(d);
}

static inline void GL_DepthRange(GLfloat n, GLfloat f)
{
    if (qglDepthRangef)
        qglDepthRangef(n, f);
    else
        qglDepthRange(n, f);
}

#define GL_Color(r, g, b, a) gl_backend->color(r, g, b, a)

typedef enum {
    SHOWTRIS_NONE   = 0,
    SHOWTRIS_WORLD  = BIT(0),
    SHOWTRIS_MESH   = BIT(1),
    SHOWTRIS_PIC    = BIT(2),
    SHOWTRIS_FX     = BIT(3),
} showtris_t;

void GL_ForceTexture(glTmu_t tmu, GLuint texnum);
void GL_BindTexture(glTmu_t tmu, GLuint texnum);
void GL_ForgetTexture(GLuint texnum);
void GL_ForceCubemap(GLuint texnum);
void GL_BindCubemap(GLuint texnum);
void GL_DeleteBuffers(GLsizei n, const GLuint *buffers);
void GL_CommonStateBits(glStateBits_t bits);
void GL_ScrollPos(vec2_t scroll, glStateBits_t bits);
void GL_DrawOutlines(GLsizei count, GLenum type, const void *indices);
void GL_Ortho(GLfloat xmin, GLfloat xmax, GLfloat ymin, GLfloat ymax, GLfloat znear, GLfloat zfar);
void GL_Frustum(GLfloat fov_x, GLfloat fov_y, GLfloat reflect_x);
void GL_Setup2D(void);
void GL_Setup3D(void);
void GL_UpdateRetro3DUniforms(bool enable_3d);
extern cvar_t *r_lerpmodels;
void GL_ClearState(void);
void GL_InitState(void);
void GL_ShutdownState(void);
void GL_Shader_FlushCacheIfDirty(void);
void GL_Shader_WarmMapShaders(void);
GLuint GL_Shader_CacheLoadAux(uint64_t aux_id, const char *src, size_t src_len,
                              uint64_t *out_source_hash);
void GL_Shader_CacheStoreAux(uint64_t aux_id, uint64_t source_hash,
                             GLuint program);

/*
 * gl_draw.c
 *
 */
typedef struct {
    bool        scissor;
    GLint       scissor_box[4];
    float       scale;
    float       base_scale;
    float       virtual_width;
    float       virtual_height;
} drawStatic_t;

extern drawStatic_t draw;

extern qhandle_t r_charset;

#if USE_DEBUG
void Draw_Lightmaps(void);
void Draw_Scrap(void);
#endif

void GL_Blend(void);


/*
 * gl_images.c
 *
 */

void Scrap_Upload(void);

void GL_InitImages(void);
void GL_ShutdownImages(void);

bool GL_InitFramebuffers(bool dof_active, bool crt_active, bool refract_active,
                         bool postfx_active, bool hdr_requested);
void GL_ResolveSceneFramebuffer(bool resolve_color, bool resolve_bloom,
                                bool resolve_depth);
bool GL_CopySceneDepthForFX(void);
void GL_EnsureRefractionTexture(int w, int h);
bool GL_EnsureCrtFramebuffer(int w, int h);
bool GL_EnsureCrtHistoryFramebuffer(int w, int h, bool *out_fresh);
bool GL_EnsureMenuBlurFramebuffers(int half_w, int half_h, int level_w, int level_h);

extern cvar_t *r_resolutionscale;
extern cvar_t *r_resolutionscale_filter;
extern cvar_t *gl_resolution_scale;
int GL_GetRequestedMsaaSamples(void);

extern cvar_t *gl_intensity;

/*
 * gl_shadow.c
 *
 */
void GL_Shadow_Init(void);
void GL_Shadow_Shutdown(void);
void GL_Shadow_BeginFrame(void *userdata,
                          const shadow_frontend_policy_t *policy,
                          uint32_t required_page_count);
bool GL_Shadow_EnsurePage(void *userdata, const shadow_view_desc_t *view);
bool GL_Shadow_RenderView(void *userdata, const shadow_view_desc_t *view,
                          const shadow_caster_t *casters,
                          const int *caster_indices, int caster_count);
void GL_Shadow_EndFrame(void *userdata,
                        const shadow_frontend_stats_t *stats);
const char *GL_Shadow_DescribeMaterialization(void *userdata);
void GL_Shadow_FillDlight(int source_index, glDlight_t *out);
GLuint GL_Shadow_DepthTexture(void);
GLuint GL_Shadow_MomentTexture(void);
GLuint GL_Shadow_RawSampler(void);
GLuint GL_Shadow_CompareSampler(void);
bool GL_Shadow_HasHardwareCompare(void);
glStateBits_t GL_Shadow_FilterStateBitsForPolicy(const shadow_frontend_policy_t *policy);
void GL_ClusteredLights_BeginFrame(int orig_dlights);
bool GL_ClusteredLights_Active(void);
bool GL_Shadow_SunActive(void);
bool GL_Lighting_HasActivePass(void);
bool GL_Shadow_SuppressPlanar(const vec3_t origin, float radius);
void GL_Shadow_ReleaseIdleResources(void);
void GL_Shadow_BindPageSsbo(void);
GLuint GL_GiGrid_Texture(void);
void GL_GiGrid_Update(void);
void GL_GiGrid_Shutdown(void);

/*
 * volumetrics.c (REND-12)
 *
 */
void GL_Volumetrics_Init(void);
void GL_Volumetrics_Shutdown(void);
/* REND-10: OpenGL PBR material, IBL, and box-parallax probe helpers (pbr.c) */
void GL_PBR_Init(void);
void GL_PBR_Shutdown(void);
void GL_PBR_ReleaseAllResources(void);
void GL_PBR_ReleaseImageTextures(image_t *image);
void GL_PBR_OnSkyChanged(const char *sky_name);
void GL_PBR_EnsureImage(image_t *image, const byte *opt_diffuse_rgba,
                        int opt_w, int opt_h,
                        surfflags_t surf_flags, int step_id);
void GL_PBR_ApplyAuthoredMaterial(image_t *image, float roughness, float metallic,
                                  const char *normal_path, const char *mr_path);
void GL_PBR_ApplyAuthoredMaterialEx(image_t *image, float roughness, float metallic,
                                    float normal_scale,
                                    const char *normal_path,
                                    const byte *normal_bytes, size_t normal_size, const char *normal_ext,
                                    const char *mr_path,
                                    const byte *mr_bytes, size_t mr_size, const char *mr_ext);
void GL_PBR_BeginFrame(void);
void GL_PBR_BindLiquidIBL(void);
void GL_LightCookies_BeginFrame(void);
void GL_LightCookies_Bind(void);
void GL_LightCookies_Shutdown(void);
void GL_PBR_BindMaterial(image_t *image, GLuint deluxe_tex,
                         surfflags_t surf_flags, int step_id,
                         const kmq2_skin_script_t *script);
bool GL_Volumetrics_IsActive(void);
r_vol_mode_t GL_Volumetrics_EffectiveMode(void);
void GL_Volumetrics_PrepareFrame(const refdef_t *fd,
                                 const r_map_lighting_info_t *ml_info,
                                 const r_underwater_state_t *uw_state,
                                 uint32_t scene_w, uint32_t scene_h,
                                 float z_near, float z_far);
void GL_Volumetrics_DispatchCompute(void);
void GL_Volumetrics_RenderRaymarch(uint32_t scene_w, uint32_t scene_h);
void GL_Volumetrics_BindForScene(void);
void GL_Volumetrics_BindForPostFx(void);
void GL_Volumetrics_FillUniforms(vec4_t out_vol, vec4_t out_vol2);
GLuint GL_Volumetrics_Dummy3DTexture(void);
GLuint GL_Volumetrics_Dummy2DTexture(void);
void GL_Volumetrics_Report_f(void);

/*
 * gl_tess.c
 *
 */
#define TESS_MAX_VERTICES   6144
#define TESS_MAX_INDICES    (3 * TESS_MAX_VERTICES)

typedef struct {
    GLfloat         vertices[VERTEX_SIZE * TESS_MAX_VERTICES];
    glIndex_t       indices[TESS_MAX_INDICES];
    GLuint          texnum[MAX_TMUS];
    int             numverts;
    int             numindices;
    glStateBits_t   flags;
    uint64_t        dlight_bits;
} tesselator_t;

extern tesselator_t tess;

void GL_Flush2D(void);
void GL_DrawParticles(void);
void GL_DrawCoronas(void);
void GL_DrawBeams(void);
void GL_DrawFlares(void);

void GL_BindArrays(glVertexArray_t va_type);
void GL_LockArrays(GLsizei count);
void GL_UnlockArrays(void);
void GL_RingBeginFrame(void);
void GL_RingEndFrame(void);
void GL_RingUploadUniform(GLuint binding_slot, GLuint fallback_buffer,
                          const void *data, GLsizeiptr copy_size,
                          GLsizeiptr block_size);
extern cvar_t *gl_persistent_buffers;
void GL_DrawIndexed(showtris_t showtris);
void GL_DrawWorldIndexSlice(const glIndex_t *indices, GLsizei num_indices);
void GL_InitArrays(void);
void GL_ShutdownArrays(void);

void GL_Flush3D(void);

void GL_AddAlphaFace(mface_t *face);
void GL_AddSolidFace(mface_t *face);
void GL_DrawAlphaFaces(void);
void GL_DrawDeferredCaustics(void);
bool GL_Volumetrics_CompositeOpaque(void);
void GL_DrawLavaHeatHaze(void);
void GL_DrawSolidFaces(void);
void GL_ResetFaceBuckets(uint32_t num_buckets);
void GL_ClearSolidFaces(void);

/*
 * gl_world.c
 *
 */
void GL_DrawBspModel(mmodel_t *model);
void GL_DrawWorld(void);
void GL_UpdateViewPVS(void);
void GL_SampleLightPoint(vec3_t color);
void GL_LightPointEx(const vec3_t origin, vec3_t color, bool need_ground_point);
void GL_LightPoint(const vec3_t origin, vec3_t color);

/*
 * gl_sky.c
 *
 */
void R_AddSkySurface(const mface_t *surf);
void R_ClearSkyBox(void);
void R_DrawSkyBox(void);
void R_RotateForSky(void);
void R_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis);
void GL_R_SetSky(const char *name, float rotate, bool autorotate, const vec3_t axis);
bool GL_UploadSoFSkyFace(int com_face_index, const byte *rgba, int width, int height);

/*
 * gl_mesh.c
 *
 */
void GL_DrawAliasModel(const model_t *model);
void GL_DrawPlayerOutlines(void);

/*
 * hq2x.c
 *
 */
void HQ2x_Render(uint32_t *output, const uint32_t *input, int width, int height);
void HQ4x_Render(uint32_t *output, const uint32_t *input, int width, int height);
void HQ2x_Init(void);

/*
 * debug.c
 *
 */
void GL_InitDebugDraw(void);
void GL_ShutdownDebugDraw(void);
void GL_DrawDebugObjects(void);
void GL_R_ExpireDebugObjects(void);
void GL_R_AddDebugText(const vec3_t origin, const vec3_t angles, const char *text,
                       float size, color_t color, uint32_t time, bool depth_test);

/*
 * GL refexport entrypoints
 *
 */
bool GL_R_Init(bool total);
void GL_R_Shutdown(bool total);
void GL_R_BeginRegistration(const char *map);
void GL_R_PrefetchModels(const char *const *names, int count);
void GL_R_PrefetchImages(const char *const *names, const imagetype_t *types,
                         const imageflags_t *flags, int count);
qhandle_t GL_R_RegisterImage(const char *name, imagetype_t type, imageflags_t flags);
qhandle_t GL_R_RegisterRawImage(const char *name, int width, int height, byte *pic,
                                imagetype_t type, imageflags_t flags);
void GL_R_UnregisterImage(qhandle_t handle);
void GL_R_EndRegistration(void);
void GL_R_RenderFrame(const refdef_t *fd);
void GL_R_LightPoint(const vec3_t origin, vec3_t color);
void GL_R_SetClipRect(const clipRect_t *clip);
float GL_R_ClampScale(cvar_t *var);
void GL_R_SetScale(float scale);
void GL_R_DrawChar(int x, int y, int flags, int c, color_t color, qhandle_t font);
void GL_R_DrawStretchChar(int x, int y, int w, int h, int flags, int c, color_t color, qhandle_t font);
int GL_R_DrawStringStretch(int x, int y, int scale, int flags, size_t maxlen,
                           const char *s, color_t color, qhandle_t font);
int GL_R_DrawKFontChar(int x, int y, int scale, int flags, uint32_t codepoint,
                       color_t color, const kfont_t *kfont);
bool GL_R_GetPicSize(int *w, int *h, qhandle_t pic);
void GL_R_DrawPic(int x, int y, color_t color, qhandle_t pic);
void GL_R_DrawStretchPic(int x, int y, int w, int h, color_t color, qhandle_t pic);
void GL_R_DrawStretchSubPic(int x, int y, int w, int h,
                            float s1, float t1, float s2, float t2,
                            color_t color, qhandle_t pic);
void GL_R_DrawStretchRotatePic(int x, int y, int w, int h, color_t color, float angle,
                               int pivot_x, int pivot_y, qhandle_t pic);
void GL_R_DrawKeepAspectPic(int x, int y, int w, int h, color_t color, qhandle_t pic);
void GL_R_DrawStretchRaw(int x, int y, int w, int h);
void GL_R_UpdateRawPic(int pic_w, int pic_h, const uint32_t *pic);
bool GL_R_UpdateImageRGBA(qhandle_t handle, int width, int height, const byte *pic);
bool GL_R_UpdateImageRGBASubRect(qhandle_t handle, int x, int y, int width, int height, const byte *pic);
r_ui_geom_t GL_R_UI_CompileGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                                    const uint32_t *indices, uint32_t num_indices);
void GL_R_UI_RenderGeometry(r_ui_geom_t geom, float tx, float ty,
                            const float *transform_4x4, qhandle_t texture,
                            r_ui_blend_t blend, const clipRect_t *scissor_px);
void GL_R_UI_ReleaseGeometry(r_ui_geom_t geom);
void GL_R_UI_DrawGeometry(const r_ui_vertex_t *verts, uint32_t num_verts,
                          const uint32_t *indices, uint32_t num_indices,
                          float tx, float ty, const float *transform_4x4,
                          qhandle_t texture, r_ui_blend_t blend,
                          const clipRect_t *scissor_px);
void GL_R_UI_DrawRoundedRectSDF(const r_ui_sdf_panel_t *panel,
                                const clipRect_t *scissor_px);
uint32_t GL_R_UI_PushLayer(const clipRect_t *scissor_px);
void GL_R_UI_CompositeLayer(uint32_t src_layer, uint32_t dst_layer,
                            r_ui_blend_t blend, float opacity,
                            const clipRect_t *scissor_px);
void GL_R_UI_PopLayer(void);
void GL_UI_ShutdownGeometry(void);
void GL_R_Mesh3D_BeginView(const r_mesh3d_view_t *view);
r_mesh3d_geom_t GL_R_Mesh3D_Compile(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                                    const uint32_t *indices, uint32_t num_indices);
void GL_R_Mesh3D_DrawCompiled(r_mesh3d_geom_t geom, const float *model_mat4,
                              qhandle_t texture, qhandle_t lightmap,
                              uint32_t flags, const float color[4]);
void GL_R_Mesh3D_Release(r_mesh3d_geom_t geom);
void GL_R_Mesh3D_DrawImmediate(const r_mesh3d_vertex_t *verts, uint32_t num_verts,
                               const uint32_t *indices, uint32_t num_indices,
                               const float *model_mat4, qhandle_t texture,
                               qhandle_t lightmap, uint32_t flags,
                               const float color[4]);
void GL_R_Mesh3D_EndView(void);
void GL_Mesh3D_Shutdown(void);
void GL_R_TileClear(int x, int y, int w, int h, qhandle_t pic);
void GL_R_DrawFill8(int x, int y, int w, int h, int c);
void GL_R_DrawFill32(int x, int y, int w, int h, color_t color);
void GL_R_BeginFrame(void);
void GL_R_EndFrame(void);
void GL_R_ModeChanged(int width, int height, int flags);
bool GL_R_VideoSync(void);
bool GL_R_SupportsPerPixelLighting(void);
r_opengl_config_t GL_R_GetGLConfig(void);
