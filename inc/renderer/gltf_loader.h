/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-20: Clean-room GPL-2.0-or-later glTF 2.0 (.gltf / .glb) static &
 * skeletal replacement model loader with rigorous malformed-input bounds
 * validation, top-4 GPU skinning, explicit R/S/T animation blending, and
 * native REND-10 PBR material bindings across all twenty engine profiles.
 */

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define R_GLTF_MAGIC         0x46546C67u /* "glTF" */
#define R_GLTF_VERSION       2u
#define R_GLTF_CHUNK_JSON    0x4E4F534Au /* "JSON" */
#define R_GLTF_CHUNK_BIN     0x004E4942u /* "BIN\0" */
#define R_GLTF_MAX_JOINTS    256u
#define R_GLTF_MAX_NODES     512
#define R_GLTF_MAX_PRIMS     256u
#define R_GLTF_MAX_MESHES    128u
#define R_GLTF_MAX_MATERIALS 128u
#define R_GLTF_MAX_ANIMS     64u
#define R_GLTF_MAX_LIGHTS    64u
#define R_GLTF_MAX_INSTANCES 4096u
#define R_GLTF_MAX_SKY_EXTRAS_BYTES (64u * 1024u)

typedef struct {
    vec3_t   pos;
    vec3_t   normal;
    vec4_t   tangent;    /* xyz + handedness w */
    float    uv[2];
    uint16_t joints[4];
    float    weights[4];
} r_gltf_vertex_t;

typedef struct {
    char  name[MAX_QPATH];
    float base_color_factor[4];
    float metallic_factor;
    float roughness_factor;
    float emissive_factor[3];
    float emissive_strength;       /* KHR_materials_emissive_strength (default 1.0) */
    float normal_scale;
    float alpha_cutoff;
    bool  double_sided;
    bool  alpha_mask;
    bool  alpha_blend;             /* alphaMode == "BLEND" */
    bool  unlit;                   /* KHR_materials_unlit */
    bool  has_uv_transform;        /* KHR_texture_transform on baseColorTexture */
    float uv_offset[2];
    float uv_scale[2];
    float uv_rotation;
    char  base_color_uri[MAX_QPATH];
    char  normal_uri[MAX_QPATH];
    char  mr_uri[MAX_QPATH];       /* glTF metallicRoughness (G=rough, B=metal) */
    char  occlusion_uri[MAX_QPATH];
    char  emissive_uri[MAX_QPATH];
    int   base_color_img_idx;      /* index into model->embedded_images, or -1 */
    int   normal_img_idx;
    int   mr_img_idx;
    int   occlusion_img_idx;
    int   emissive_img_idx;
} r_gltf_material_t;

typedef struct {
    byte  *data;
    size_t size;
    char   mime_type[32];
} r_gltf_embedded_image_t;

typedef struct {
    r_gltf_vertex_t *vertices;
    uint32_t         num_vertices;
    uint32_t        *indices;
    uint32_t         num_indices;
    int              mesh_index;
    int              material_index;
    bool             has_skinning;
    bool             has_tangents;
} r_gltf_primitive_t;

typedef enum {
    R_GLTF_LIGHT_DIRECTIONAL = 0,
    R_GLTF_LIGHT_POINT       = 1,
    R_GLTF_LIGHT_SPOT        = 2
} r_gltf_light_kind_t;

typedef struct {
    char                name[64];
    r_gltf_light_kind_t kind;
    vec3_t              color;
    float               intensity;
    float               range;
    float               inner_cone_cos;
    float               outer_cone_cos;
} r_gltf_light_t;

typedef struct {
    vec3_t translation;
    vec4_t rotation; /* xyzw quaternion */
    vec3_t scale;
} r_gltf_instance_t;

typedef struct {
    char               name[64];
    int                parent;       /* -1 for root */
    int                mesh_index;   /* -1 if none */
    int                camera_index; /* -1 if none */
    int                light_index;  /* -1 if none */
    vec3_t             translation;
    vec4_t             rotation;     /* xyzw quaternion */
    vec3_t             scale;
    r_gltf_instance_t *instances;    /* EXT_mesh_gpu_instancing */
    uint32_t           num_instances;
} r_gltf_scene_node_t;

typedef struct {
    char  name[64];
    int   parent;          /* -1 for root */
    vec3_t translation;
    vec4_t rotation;       /* xyzw quaternion */
    vec3_t scale;
    float  inv_bind_mat[16]; /* column-major 4x4 */
} r_gltf_joint_t;

typedef enum {
    R_GLTF_INTERP_LINEAR = 0,
    R_GLTF_INTERP_STEP = 1,
    R_GLTF_INTERP_CUBICSPLINE = 2
} r_gltf_interp_t;

typedef struct {
    int      joint_index;   /* index into model->joints, or -1 if non-joint scene node */
    int      node_index;    /* index into model->scene_nodes, or -1 */
    uint32_t key_count;
    uint8_t  interpolation; /* r_gltf_interp_t */
    float   *times;
    vec3_t  *translations;
    vec3_t  *translations_in;
    vec3_t  *translations_out;
    vec4_t  *rotations;
    vec4_t  *rotations_in;
    vec4_t  *rotations_out;
    vec3_t  *scales;
    vec3_t  *scales_in;
    vec3_t  *scales_out;
} r_gltf_anim_channel_t;

typedef struct {
    char                   name[64];
    float                  duration;
    r_gltf_anim_channel_t *channels;
    uint32_t               num_channels;
} r_gltf_animation_t;

typedef struct {
    char                source_path[MAX_QPATH];
    r_gltf_primitive_t *primitives;
    uint32_t            num_primitives;
    r_gltf_material_t  *materials;
    uint32_t            num_materials;
    r_gltf_joint_t     *joints;
    uint32_t            num_joints;
    r_gltf_animation_t      *animations;
    uint32_t                 num_animations;
    r_gltf_embedded_image_t *embedded_images;
    uint32_t                 num_embedded_images;
    r_gltf_scene_node_t     *scene_nodes;
    uint32_t                 num_scene_nodes;
    r_gltf_light_t          *lights;
    uint32_t                 num_lights;
    uint32_t                 num_meshes;
    char                    *extras_sky_json; /* root extras.fntech2_sky JSON object if present */
    vec3_t                   mins;
    vec3_t                   maxs;
    float                    radius;
} r_gltf_model_t;

/*
 * Parse a glTF 2.0 .glb binary buffer or .gltf UTF-8 JSON buffer in memory.
 * `opt_bin` / `opt_bin_size` may supply an external .bin payload for .gltf.
 * Strict bounds validation rejects malformed headers, truncated chunks,
 * out-of-range accessors/indices, NaN/Inf vertices, and invalid joint indices.
 */
bool R_Gltf_LoadFromMemory(const byte *data, size_t size,
                           const byte *opt_bin, size_t opt_bin_size,
                           const char *source_name,
                           r_gltf_model_t *out_model);

/* Resolve a glTF relative URI (flat, subdirectory, ./, ../) relative to gltf_path's
 * directory with strict VFS containment (rejects data:, schemes, absolute paths, traversal). */
bool R_Gltf_ResolveUriPath(const char *gltf_path, const char *uri,
                           char *out_path, size_t out_size);

/* VFS loader: resolves .glb or .gltf + companion .bin via FS_LoadFile */
bool R_Gltf_LoadFromVfs(const char *path, r_gltf_model_t *out_model);

/* Probe for a drop-in <stem>.glb or <stem>.gltf replacement alongside legacy models */
bool R_Gltf_FindReplacementPath(const char *legacy_model_path,
                                char *out_path, size_t out_size);

/* Evaluate skeletal animation at time_sec (with slerp rotation & lerp T/S) into
 * column-major skinning matrices out_joint_mats[num_joints * 16]. */
void R_Gltf_EvaluatePose(const r_gltf_model_t *model,
                         uint32_t anim_index,
                         float time_sec,
                         float *out_joint_mats);

/* Evaluate hierarchical world transforms for every scene node at time_sec into
 * column-major matrices out_node_mats[num_scene_nodes * 16]. */
void R_Gltf_EvaluateNodes(const r_gltf_model_t *model,
                          uint32_t anim_index,
                          float time_sec,
                          float *out_node_mats);

/* Find first scene node matching name (case-insensitive), or -1 if not found. */
int R_Gltf_FindSceneNode(const r_gltf_model_t *model, const char *name);

void R_Gltf_Free(r_gltf_model_t *model);

#ifdef __cplusplus
}
#endif
