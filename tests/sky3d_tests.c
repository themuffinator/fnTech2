/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

/*
 * REND-23: Unit tests for fntech2.sky3d semantic versioning, JSON descriptor
 * validation & inheritance, glTF 2.0 scene-graph/extensions loading, basis
 * conversion, synchronized sky camera (GL/VK), and instanced/sorted draw lists.
 */

#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/files.h"
#include "common/math.h"
#include "renderer/gltf_loader.h"
#include "renderer/sky3d.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
            return 1;                                                           \
        }                                                                       \
    } while (0)

#define CHECK_NEAR(actual, expected, tol)                                       \
    do {                                                                        \
        double _a = (double)(actual);                                           \
        double _e = (double)(expected);                                         \
        if (!isfinite(_a) || fabs(_a - _e) > (tol)) {                           \
            fprintf(stderr, "FAIL %s:%d: %s = %.6f, expected %.6f (tol %.6f)\n",\
                    __FILE__, __LINE__, #actual, _a, _e, (double)(tol));        \
            return 1;                                                           \
        }                                                                       \
    } while (0)

/* =========================================================================
 * Minimal Engine Stubs (Standalone Test Binary)
 * ========================================================================= */

static cvar_t stub_cvars[32];
static int stub_cvar_count = 0;

void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type; (void)fmt;
}

q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code; (void)fmt;
    abort();
}

void R_Tangent_ComputeMesh(const float *positions, size_t pos_stride_floats,
                           const float *normals, size_t norm_stride_floats,
                           const float *uvs, size_t uv_stride_floats,
                           uint32_t num_verts,
                           const uint32_t *indices, uint32_t num_indices,
                           vec4_t *out_tangents)
{
    (void)positions; (void)pos_stride_floats; (void)normals; (void)norm_stride_floats;
    (void)uvs; (void)uv_stride_floats; (void)indices; (void)num_indices;
    if (!out_tangents) return;
    for (uint32_t i = 0; i < num_verts; ++i) {
        out_tangents[i][0] = 1.0f;
        out_tangents[i][1] = 0.0f;
        out_tangents[i][2] = 0.0f;
        out_tangents[i][3] = 1.0f;
    }
}

cvar_t *Cvar_Get(const char *var_name, const char *var_value, int flags)
{
    for (int i = 0; i < stub_cvar_count; ++i) {
        if (stub_cvars[i].name && !Q_stricmp(stub_cvars[i].name, var_name)) {
            return &stub_cvars[i];
        }
    }
    if (stub_cvar_count >= (int)q_countof(stub_cvars)) return &stub_cvars[0];
    cvar_t *c = &stub_cvars[stub_cvar_count++];
    memset(c, 0, sizeof(*c));
    c->name = strdup(var_name);
    c->string = strdup(var_value ? var_value : "");
    c->default_string = strdup(c->string);
    c->integer = atoi(c->string);
    c->value = (float)atof(c->string);
    c->flags = flags;
    return c;
}

cvar_t *Cvar_FindVar(const char *var_name)
{
    for (int i = 0; i < stub_cvar_count; ++i) {
        if (stub_cvars[i].name && !Q_stricmp(stub_cvars[i].name, var_name)) {
            return &stub_cvars[i];
        }
    }
    return NULL;
}

void Cmd_AddCommand(const char *cmd_name, xcommand_t function)
{
    (void)cmd_name; (void)function;
}

void Cmd_RemoveCommand(const char *cmd_name)
{
    (void)cmd_name;
}

const char *Com_GameProfileKey(void) { return "q2re"; }

/* =========================================================================
 * Helper: Build a Valid In-Memory GLB v2 with Full Scene-Graph Extensions
 * ========================================================================= */

static void append_u32_le(byte *dst, uint32_t v)
{
    dst[0] = (byte)(v & 0xFFu);
    dst[1] = (byte)((v >> 8) & 0xFFu);
    dst[2] = (byte)((v >> 16) & 0xFFu);
    dst[3] = (byte)((v >> 24) & 0xFFu);
}

static byte *build_test_sky_glb(size_t *out_len)
{
    /* Binary buffer layout (all 4-byte aligned):
     *   [0..35]    3 positions (vec3 * 3 = 36 B)
     *   [36..71]   3 normals   (vec3 * 3 = 36 B)
     *   [72..95]   3 uvs       (vec2 * 3 = 24 B)
     *   [96..107]  3 indices   (uint16 * 3 = 6 B + 2 pad -> 8 B; aligned to 108)
     *   [108..115] 2 anim times [0.0, 1.0] (float * 2 = 8 B)
     *   [116..139] 2 anim translations [(0,0,0), (0,20,0)] (vec3 * 2 = 24 B)
     *   [140..175] 3 instance translations [(10,0,0), (20,0,0), (30,0,0)] (vec3 * 3 = 36 B)
     * Total BIN = 176 bytes */
    byte bin[176];
    memset(bin, 0, sizeof(bin));

    const float pos[9] = { 0.0f, 0.0f, 0.0f,  1.0f, 0.0f, 0.0f,  0.0f, 1.0f, 0.0f };
    const float nrm[9] = { 0.0f, 0.0f, 1.0f,  0.0f, 0.0f, 1.0f,  0.0f, 0.0f, 1.0f };
    const float uvs[6] = { 0.0f, 0.0f,  1.0f, 0.0f,  0.0f, 1.0f };
    const uint16_t idx[3] = { 0, 1, 2 };
    const float atime[2] = { 0.0f, 1.0f };
    const float atrans[6] = { 0.0f, 0.0f, 0.0f,  0.0f, 20.0f, 0.0f };
    const float itrans[9] = { 10.0f, 0.0f, 0.0f,  20.0f, 0.0f, 0.0f,  30.0f, 0.0f, 0.0f };

    memcpy(bin + 0,   pos,    sizeof(pos));
    memcpy(bin + 36,  nrm,    sizeof(nrm));
    memcpy(bin + 72,  uvs,    sizeof(uvs));
    memcpy(bin + 96,  idx,    sizeof(idx));
    memcpy(bin + 108, atime,  sizeof(atime));
    memcpy(bin + 116, atrans, sizeof(atrans));
    memcpy(bin + 140, itrans, sizeof(itrans));

    const char *json =
        "{"
        "\"asset\":{\"version\":\"2.0\"},"
        "\"extras\":{\"fntech2_sky\":{"
            "\"schema\":\"fntech2.sky3d\","
            "\"format_version\":\"1.0\","
            "\"required_features\":[\"parallax_camera\",\"animated_nodes\",\"instancing\"],"
            "\"camera\":{\"anchor_node\":\"SkyAnchor\",\"parallax_scale\":[0.05,0.05,0.02]},"
            "\"backdrop\":{\"type\":\"atmosphere\",\"stars_intensity\":0.5}"
        "}},"
        "\"extensions\":{\"KHR_lights_punctual\":{\"lights\":["
            "{\"type\":\"directional\",\"color\":[1.0,0.9,0.7],\"intensity\":4.0},"
            "{\"type\":\"point\",\"color\":[0.2,0.8,1.0],\"intensity\":12.0,\"range\":500.0}"
        "]}},"
        "\"scene\":0,"
        "\"scenes\":[{\"nodes\":[0,1,3,4,5]}],"
        "\"nodes\":["
            "{\"name\":\"SkyAnchor\",\"translation\":[0,10,0]},"
            "{\"name\":\"InstancedGroup\",\"mesh\":0,\"extensions\":{\"EXT_mesh_gpu_instancing\":{\"attributes\":{\"TRANSLATION\":6}}},\"children\":[2]},"
            "{\"name\":\"AnimatedChild\",\"mesh\":1,\"translation\":[0,0,0]},"
            "{\"name\":\"SunNode\",\"extensions\":{\"KHR_lights_punctual\":{\"light\":0}}},"
            "{\"name\":\"BeaconLight\",\"translation\":[5,15,-25],\"extensions\":{\"KHR_lights_punctual\":{\"light\":1}}},"
            "{\"name\":\"FarBlend\",\"mesh\":1,\"translation\":[0,0,-100]}"
        "],"
        "\"meshes\":["
            "{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2},\"indices\":3,\"material\":0}]},"
            "{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2},\"indices\":3,\"material\":1}]}"
        "],"
        "\"materials\":["
            "{\"name\":\"PbrTower\",\"pbrMetallicRoughness\":{"
                "\"baseColorFactor\":[0.8,0.6,0.5,1.0],\"metallicFactor\":0.7,\"roughnessFactor\":0.3,"
                "\"baseColorTexture\":{\"index\":0,\"extensions\":{\"KHR_texture_transform\":{\"offset\":[0.25,0.5],\"scale\":[2.0,3.0],\"rotation\":0.5}}}"
            "},\"emissiveFactor\":[1.0,0.4,0.1],\"extensions\":{\"KHR_materials_emissive_strength\":{\"emissiveStrength\":6.0}}},"
            "{\"name\":\"GlowGlass\",\"alphaMode\":\"BLEND\",\"doubleSided\":true,"
                "\"pbrMetallicRoughness\":{\"baseColorFactor\":[0.2,0.9,1.0,0.5]},"
                "\"extensions\":{\"KHR_materials_unlit\":{}}}"
        "],"
        "\"textures\":[{\"source\":0}],"
        "\"images\":[{\"uri\":\"tower_albedo.png\"}],"
        "\"animations\":[{\"name\":\"Bob\",\"samplers\":[{\"input\":4,\"output\":5,\"interpolation\":\"LINEAR\"}],"
            "\"channels\":[{\"sampler\":0,\"target\":{\"node\":2,\"path\":\"translation\"}}]}],"
        "\"buffers\":[{\"byteLength\":176}],"
        "\"bufferViews\":["
            "{\"buffer\":0,\"byteOffset\":0,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":36,\"byteLength\":36},"
            "{\"buffer\":0,\"byteOffset\":72,\"byteLength\":24},"
            "{\"buffer\":0,\"byteOffset\":96,\"byteLength\":6},"
            "{\"buffer\":0,\"byteOffset\":108,\"byteLength\":8},"
            "{\"buffer\":0,\"byteOffset\":116,\"byteLength\":24},"
            "{\"buffer\":0,\"byteOffset\":140,\"byteLength\":36}"
        "],"
        "\"accessors\":["
            "{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":1,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"},"
            "{\"bufferView\":2,\"componentType\":5126,\"count\":3,\"type\":\"VEC2\"},"
            "{\"bufferView\":3,\"componentType\":5123,\"count\":3,\"type\":\"SCALAR\"},"
            "{\"bufferView\":4,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
            "{\"bufferView\":5,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"},"
            "{\"bufferView\":6,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}"
        "]"
        "}";

    size_t jlen = strlen(json);
    size_t jpad = (jlen + 3u) & ~3u;
    size_t blen = sizeof(bin);
    size_t total = 12u + 8u + jpad + 8u + blen;

    byte *glb = (byte *)malloc(total);
    if (!glb) return NULL;
    memset(glb, 0, total);

    /* GLB header */
    append_u32_le(glb + 0, 0x46546C67u); /* "glTF" */
    append_u32_le(glb + 4, 2u);
    append_u32_le(glb + 8, (uint32_t)total);

    /* JSON chunk */
    append_u32_le(glb + 12, (uint32_t)jpad);
    append_u32_le(glb + 16, 0x4E4F534Au); /* "JSON" */
    memcpy(glb + 20, json, jlen);
    for (size_t i = jlen; i < jpad; ++i) glb[20 + i] = ' ';

    /* BIN chunk */
    size_t boff = 20u + jpad;
    append_u32_le(glb + boff + 0, (uint32_t)blen);
    append_u32_le(glb + boff + 4, 0x004E4942u); /* "BIN\0" */
    memcpy(glb + boff + 8, bin, blen);

    *out_len = total;
    return glb;
}

/* =========================================================================
 * Test 1: Semantic Version String Parsing
 * ========================================================================= */

static int test_version_parsing(void)
{
    uint16_t maj = 99, min = 99;
    CHECK(R_Sky3D_ParseVersionString("1.0", &maj, &min) && maj == 1 && min == 0);
    CHECK(R_Sky3D_ParseVersionString("1.4", &maj, &min) && maj == 1 && min == 4);
    CHECK(R_Sky3D_ParseVersionString("12.345", &maj, &min) && maj == 12 && min == 345);
    CHECK(R_Sky3D_ParseVersionString("0.1", &maj, &min) && maj == 0 && min == 1);

    CHECK(!R_Sky3D_ParseVersionString(NULL, &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("1", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("1.", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString(".1", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("1.0.0", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("-1.0", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("1.a", &maj, &min));
    CHECK(!R_Sky3D_ParseVersionString("70000.0", &maj, &min));
    return 0;
}

/* =========================================================================
 * Test 2: Descriptor JSON Validation & Strict Versioning Enforcement
 * ========================================================================= */

static int test_descriptor_versioning(void)
{
    r_sky3d_desc_t d;
    char err[256];

    /* 2a. Valid v1.0 full descriptor */
    const char *full_v1 =
        "{"
        "\"schema\":\"fntech2.sky3d\","
        "\"format_version\":\"1.0\","
        "\"min_reader_version\":\"1.0\","
        "\"required_features\":[\"parallax_camera\",\"atmosphere\",\"pbr_materials\",\"sun_sync\"],"
        "\"optional_features\":[\"cloud_dome\",\"hdr_emissive\"],"
        "\"scene\":\"skies/env/unit1_.glb\","
        "\"fallback_cubemap\":\"unit1_\","
        "\"up_axis\":\"y\","
        "\"unit_scale\":16.0,"
        "\"camera\":{"
            "\"anchor_node\":\"SkyAnchor\","
            "\"anchor_offset\":[1,2,3],"
            "\"world_reference\":[100,-200,50],"
            "\"parallax_scale\":[0.05,0.05,0.02],"
            "\"clamp_mins\":[-500,-500,-100],"
            "\"clamp_maxs\":[500,500,200],"
            "\"yaw_offset_deg\":45.0,"
            "\"inherit_skyrotate\":false,"
            "\"near\":2.0,\"far\":32768.0"
        "},"
        "\"backdrop\":{"
            "\"type\":\"atmosphere\","
            "\"zenith_color\":[0.1,0.2,0.5],"
            "\"horizon_color\":[0.9,0.5,0.2],"
            "\"nadir_color\":[0.05,0.05,0.06],"
            "\"turbidity\":4.0,\"mie_strength\":1.5,\"mie_g\":0.8,"
            "\"exposure\":1.2,\"sun_disk_size\":0.03,\"sun_disk_intensity\":15.0,"
            "\"stars_intensity\":0.4,"
            "\"clouds\":{\"mode\":\"volumetric\",\"coverage\":0.55,\"density\":0.9,"
                "\"altitude\":1800,\"thickness\":400,\"scale\":1.2,\"wind\":[0.02,-0.01],"
                "\"color_lit\":[1,0.8,0.6],\"color_shadow\":[0.2,0.1,0.1],\"silver_lining_g\":0.75}"
        "},"
        "\"lighting\":{"
            "\"sun_sync\":\"sky_overrides_map\","
            "\"sun_dir\":[0.0,0.0,1.0],"
            "\"sun_color\":[1.0,0.9,0.8],\"sun_intensity\":3.5,"
            "\"ambient_sky\":[0.2,0.25,0.3],\"ambient_ground\":[0.05,0.04,0.03],"
            "\"sky_fog\":{\"enabled\":true,\"color\":[0.5,0.3,0.2],\"start\":300.0,\"density\":0.0004},"
            "\"world_fog_influence\":0.75,\"ibl\":{\"resolution\":128,\"exposure_scale\":1.1}"
        "}"
        "}";
    CHECK(R_Sky3D_ParseDescriptorJson(full_v1, strlen(full_v1), &d, err, sizeof(err)) == R_SKY3D_OK);
    CHECK(d.version.format_major == 1 && d.version.format_minor == 0);
    CHECK(d.version.min_reader_major == 1 && d.version.min_reader_minor == 0);
    CHECK((d.version.required_features & R_SKY3D_FEAT_PARALLAX_CAMERA) != 0);
    CHECK((d.version.required_features & R_SKY3D_FEAT_SUN_SYNC) != 0);
    CHECK(d.version.unknown_optional_count == 0);
    CHECK(strcmp(d.scene_path, "skies/env/unit1_.glb") == 0);
    CHECK(strcmp(d.camera.anchor_node, "SkyAnchor") == 0);
    CHECK(!d.camera.use_map_center_ref);
    CHECK_NEAR(d.camera.parallax_scale[0], 0.05, 1e-6);
    CHECK_NEAR(d.camera.parallax_scale[2], 0.02, 1e-6);
    CHECK_NEAR(d.camera.yaw_offset_deg, 45.0, 1e-6);
    CHECK(!d.camera.inherit_skyrotate);
    CHECK(d.backdrop.type == R_SKY3D_BACKDROP_ATMOSPHERE);
    CHECK(d.backdrop.clouds.mode == R_SKY3D_CLOUDS_VOLUMETRIC);
    CHECK(d.lighting.sun_sync == R_SKY3D_SUN_SYNC_SKY_OVERRIDE);
    CHECK(d.lighting.ibl_resolution == 128);

    /* 2b. Valid shorthand schema alias "fntech2.sky3d.v1" */
    const char *v1_alias = "{\"schema\":\"fntech2.sky3d.v1\",\"backdrop\":{\"type\":\"gradient\"}}";
    CHECK(R_Sky3D_ParseDescriptorJson(v1_alias, strlen(v1_alias), &d, err, sizeof(err)) == R_SKY3D_OK);
    CHECK(d.version.format_major == 1 && d.version.format_minor == 0);
    CHECK(d.backdrop.type == R_SKY3D_BACKDROP_GRADIENT);

    /* 2c. Forward-compatible minor version (1.5) + unknown optional feature + unknown future JSON key */
    const char *fwd_minor =
        "{"
        "\"schema\":\"fntech2.sky3d\","
        "\"format_version\":\"1.5\","
        "\"min_reader_version\":\"1.0\","
        "\"required_features\":[\"atmosphere\"],"
        "\"optional_features\":[\"cloud_dome\",\"future_aurora_v2\",\"future_lightning\"],"
        "\"future_section\":{\"foo\":123,\"bar\":[1,2,3]}"
        "}";
    CHECK(R_Sky3D_ParseDescriptorJson(fwd_minor, strlen(fwd_minor), &d, err, sizeof(err)) == R_SKY3D_OK);
    CHECK(d.version.format_major == 1 && d.version.format_minor == 5);
    CHECK(d.version.unknown_optional_count == 2);

    /* 2d. Reject major == 0 and major == 2 */
    const char *maj0 = "{\"schema\":\"fntech2.sky3d\",\"format_version\":\"0.9\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(maj0, strlen(maj0), &d, err, sizeof(err)) == R_SKY3D_ERR_UNSUPPORTED_MAJOR);
    const char *maj2 = "{\"schema\":\"fntech2.sky3d\",\"format_version\":\"2.0\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(maj2, strlen(maj2), &d, err, sizeof(err)) == R_SKY3D_ERR_UNSUPPORTED_MAJOR);

    /* 2e. Reject min_reader_version > 1.0 */
    const char *too_old = "{\"schema\":\"fntech2.sky3d\",\"format_version\":\"1.2\",\"min_reader_version\":\"1.1\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(too_old, strlen(too_old), &d, err, sizeof(err)) == R_SKY3D_ERR_READER_TOO_OLD);

    /* 2f. Reject unknown required_features token */
    const char *bad_feat = "{\"schema\":\"fntech2.sky3d\",\"format_version\":\"1.0\",\"required_features\":[\"atmosphere\",\"quantum_clouds\"]}";
    CHECK(R_Sky3D_ParseDescriptorJson(bad_feat, strlen(bad_feat), &d, err, sizeof(err)) == R_SKY3D_ERR_UNSUPPORTED_FEATURE);

    /* 2g. Reject bad/missing schema */
    const char *bad_schema = "{\"schema\":\"quake.sky\",\"format_version\":\"1.0\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(bad_schema, strlen(bad_schema), &d, err, sizeof(err)) == R_SKY3D_ERR_BAD_SCHEMA);
    const char *no_schema = "{\"format_version\":\"1.0\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(no_schema, strlen(no_schema), &d, err, sizeof(err)) == R_SKY3D_ERR_BAD_SCHEMA);

    /* 2h. Reject malformed JSON */
    const char *bad_json1 = "{not json";
    CHECK(R_Sky3D_ParseDescriptorJson(bad_json1, strlen(bad_json1), &d, err, sizeof(err)) == R_SKY3D_ERR_MALFORMED_JSON);
    const char *bad_json2 = "{\"schema\":\"fntech2.sky3d.v1\"} trailing";
    CHECK(R_Sky3D_ParseDescriptorJson(bad_json2, strlen(bad_json2), &d, err, sizeof(err)) == R_SKY3D_ERR_MALFORMED_JSON);

    /* 2i. Reject path traversal & out-of-range values */
    const char *trav_scene = "{\"schema\":\"fntech2.sky3d.v1\",\"scene\":\"../secret.glb\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(trav_scene, strlen(trav_scene), &d, err, sizeof(err)) == R_SKY3D_ERR_INVALID_VALUE);
    const char *trav_ext = "{\"schema\":\"fntech2.sky3d.v1\",\"extends\":\"C:\\\\evil.sky.json\"}";
    CHECK(R_Sky3D_ParseDescriptorJson(trav_ext, strlen(trav_ext), &d, err, sizeof(err)) == R_SKY3D_ERR_INVALID_VALUE);
    const char *inv_clamp = "{\"schema\":\"fntech2.sky3d.v1\",\"camera\":{\"clamp_mins\":[10,0,0],\"clamp_maxs\":[-10,0,0]}}";
    CHECK(R_Sky3D_ParseDescriptorJson(inv_clamp, strlen(inv_clamp), &d, err, sizeof(err)) == R_SKY3D_ERR_INVALID_VALUE);
    const char *bad_clip = "{\"schema\":\"fntech2.sky3d.v1\",\"camera\":{\"near\":100.0,\"far\":50.0}}";
    CHECK(R_Sky3D_ParseDescriptorJson(bad_clip, strlen(bad_clip), &d, err, sizeof(err)) == R_SKY3D_ERR_INVALID_VALUE);
    const char *zero_sun = "{\"schema\":\"fntech2.sky3d.v1\",\"lighting\":{\"sun_dir\":[0,0,0]}}";
    CHECK(R_Sky3D_ParseDescriptorJson(zero_sun, strlen(zero_sun), &d, err, sizeof(err)) == R_SKY3D_ERR_INVALID_VALUE);

    return 0;
}

/* =========================================================================
 * Test 3: Descriptor "extends" Inheritance Merging
 * ========================================================================= */

static int test_descriptor_merge(void)
{
    r_sky3d_desc_t parent, child, merged;
    char err[256];

    const char *pjson =
        "{"
        "\"schema\":\"fntech2.sky3d\",\"format_version\":\"1.0\","
        "\"required_features\":[\"atmosphere\"],"
        "\"scene\":\"skies/env/stroggos.glb\","
        "\"camera\":{\"parallax_scale\":0.05,\"yaw_offset_deg\":15.0},"
        "\"backdrop\":{\"zenith_color\":[0.2,0.1,0.1],\"horizon_color\":[0.9,0.4,0.2],\"nadir_color\":[0.05,0.02,0.02]},"
        "\"lighting\":{\"sun_intensity\":4.0,\"sky_fog\":{\"enabled\":true,\"density\":0.0005}}"
        "}";
    const char *cjson =
        "{"
        "\"schema\":\"fntech2.sky3d\",\"format_version\":\"1.2\","
        "\"required_features\":[\"parallax_camera\"],"
        "\"camera\":{\"yaw_offset_deg\":90.0},"
        "\"lighting\":{\"sun_intensity\":2.5}"
        "}";

    CHECK(R_Sky3D_ParseDescriptorJson(pjson, strlen(pjson), &parent, err, sizeof(err)) == R_SKY3D_OK);
    CHECK(R_Sky3D_ParseDescriptorJson(cjson, strlen(cjson), &child, err, sizeof(err)) == R_SKY3D_OK);

    R_Sky3D_MergeDescriptor(&parent, &child, &merged);
    /* Inherited from parent */
    CHECK(strcmp(merged.scene_path, "skies/env/stroggos.glb") == 0);
    CHECK_NEAR(merged.camera.parallax_scale[0], 0.05, 1e-6);
    CHECK_NEAR(merged.backdrop.horizon_color[0], 0.9, 1e-6);
    CHECK(merged.lighting.sky_fog_enabled);
    /* Overridden by child */
    CHECK_NEAR(merged.camera.yaw_offset_deg, 90.0, 1e-6);
    CHECK_NEAR(merged.lighting.sun_intensity, 2.5, 1e-6);
    /* Combined required features */
    CHECK((merged.version.required_features & R_SKY3D_FEAT_ATMOSPHERE) != 0);
    CHECK((merged.version.required_features & R_SKY3D_FEAT_PARALLAX_CAMERA) != 0);
    return 0;
}

/* =========================================================================
 * Test 4: SO(3) Basis Matrix & Synchronized Sky Camera (GL & VK)
 * ========================================================================= */

static int test_basis_and_camera(void)
{
    /* Map transitions and missing axes must not inherit the previous sky. */
    const vec3_t x_axis = { 2.0f, 0.0f, 0.0f };
    float rotate;
    bool autorotate;
    vec3_t axis;
    R_Sky3D_OnSkyChanged("rotating", 5, true, x_axis);
    R_Sky3D_GetWorldSkyRotation(&rotate, &autorotate, axis);
    CHECK(rotate == 5 && autorotate && axis[0] == 1);
    R_Sky3D_OnMapLoaded("next", 0, NULL, NULL);
    R_Sky3D_GetWorldSkyRotation(&rotate, &autorotate, axis);
    CHECK(!rotate && !autorotate && axis[2] == 1);
    R_Sky3D_OnSkyChanged("rotating", 5, true, x_axis);
    R_Sky3D_OnSkyChanged("static", NAN, false, NULL);
    R_Sky3D_GetWorldSkyRotation(&rotate, &autorotate, axis);
    CHECK(!rotate && !autorotate && axis[2] == 1);

    /* 4a. glTF Y-up -> Quake Z-up SO(3) rotation (det == +1, zero winding flip) */
    float m[16];
    R_Sky3D_BuildBasisMatrix(R_SKY3D_UP_Y, 1.0f, m);
    float det = m[0] * (m[5] * m[10] - m[9] * m[6])
              - m[4] * (m[1] * m[10] - m[9] * m[2])
              + m[8] * (m[1] * m[6]  - m[5] * m[2]);
    CHECK_NEAR(det, 1.0, 1e-6);
    /* glTF +Y (0,1,0) -> Quake +Z (0,0,1): column 1 is (m[4], m[5], m[6]) */
    CHECK_NEAR(m[4], 0.0, 1e-6); CHECK_NEAR(m[5], 0.0, 1e-6); CHECK_NEAR(m[6], 1.0, 1e-6);
    /* glTF -Z (0,0,-1) -> Quake +X (1,0,0): -column 2 is (-m[8], -m[9], -m[10]) */
    CHECK_NEAR(-m[8], 1.0, 1e-6); CHECK_NEAR(-m[9], 0.0, 1e-6); CHECK_NEAR(-m[10], 0.0, 1e-6);

    R_Sky3D_BuildBasisMatrix(R_SKY3D_UP_Z, 32.0f, m);
    CHECK_NEAR(m[0], 32.0, 1e-6); CHECK_NEAR(m[5], 32.0, 1e-6); CHECK_NEAR(m[10], 32.0, 1e-6);

    /* 4b. Synchronized camera: parallax, clamp, GL vs VK depth */
    r_sky3d_scene_t sc;
    memset(&sc, 0, sizeof(sc));
    R_Sky3D_InitDefaultDesc(&sc.desc);
    VectorSet(sc.resolved_anchor, 10.0f, 20.0f, 30.0f);
    VectorSet(sc.desc.camera.world_reference, 0.0f, 0.0f, 0.0f);
    VectorSet(sc.desc.camera.parallax_scale, 0.1f, 0.1f, 0.05f);
    VectorSet(sc.desc.camera.clamp_mins, -50.0f, -50.0f, -20.0f);
    VectorSet(sc.desc.camera.clamp_maxs,  50.0f,  50.0f,  20.0f);
    sc.desc.camera.near_clip = 2.0f;
    sc.desc.camera.far_clip = 1000.0f;

    const vec3_t w_org = { 200.0f, -1000.0f, 100.0f };
    const vec3_t w_ang = { 0.0f, 0.0f, 0.0f };
    r_sky3d_camera_t cam_gl, cam_vk;
    R_Sky3D_ComputeCamera(&sc, w_org, w_ang, 90.0f, 90.0f, 0.0f, 0.0f, 1.0f,
                          0.0f, false, NULL, 0.0f, false, &cam_gl);
    R_Sky3D_ComputeCamera(&sc, w_org, w_ang, 90.0f, 90.0f, 0.0f, 0.0f, 1.0f,
                          0.0f, false, NULL, 0.0f, true, &cam_vk);

    /* x: 10 + 200*0.1 = 30; y: 20 + clamp(-100, -50, 50) = -30; z: 30 + 100*0.05 = 35 */
    CHECK_NEAR(cam_gl.origin[0],  30.0, 1e-4);
    CHECK_NEAR(cam_gl.origin[1], -30.0, 1e-4);
    CHECK_NEAR(cam_gl.origin[2],  35.0, 1e-4);

    /* Project near point (origin + forward * 2.0) -> GL z = -1, VK z = 0 */
    vec3_t p_near;
    VectorMA(cam_gl.origin, 2.0f, cam_gl.forward, p_near);
    float gl_z = cam_gl.view_proj[2]*p_near[0] + cam_gl.view_proj[6]*p_near[1] + cam_gl.view_proj[10]*p_near[2] + cam_gl.view_proj[14];
    float gl_w = cam_gl.view_proj[3]*p_near[0] + cam_gl.view_proj[7]*p_near[1] + cam_gl.view_proj[11]*p_near[2] + cam_gl.view_proj[15];
    float vk_z = cam_vk.view_proj[2]*p_near[0] + cam_vk.view_proj[6]*p_near[1] + cam_vk.view_proj[10]*p_near[2] + cam_vk.view_proj[14];
    float vk_w = cam_vk.view_proj[3]*p_near[0] + cam_vk.view_proj[7]*p_near[1] + cam_vk.view_proj[11]*p_near[2] + cam_vk.view_proj[15];
    CHECK_NEAR(gl_z / gl_w, -1.0, 1e-4);
    CHECK_NEAR(vk_z / vk_w,  0.0, 1e-4);

    /* Project far point (origin + forward * 1000.0) -> GL z = +1, VK z = +1 */
    vec3_t p_far;
    VectorMA(cam_gl.origin, 1000.0f, cam_gl.forward, p_far);
    gl_z = cam_gl.view_proj[2]*p_far[0] + cam_gl.view_proj[6]*p_far[1] + cam_gl.view_proj[10]*p_far[2] + cam_gl.view_proj[14];
    gl_w = cam_gl.view_proj[3]*p_far[0] + cam_gl.view_proj[7]*p_far[1] + cam_gl.view_proj[11]*p_far[2] + cam_gl.view_proj[15];
    vk_z = cam_vk.view_proj[2]*p_far[0] + cam_vk.view_proj[6]*p_far[1] + cam_vk.view_proj[10]*p_far[2] + cam_vk.view_proj[14];
    vk_w = cam_vk.view_proj[3]*p_far[0] + cam_vk.view_proj[7]*p_far[1] + cam_vk.view_proj[11]*p_far[2] + cam_vk.view_proj[15];
    CHECK_NEAR(gl_z / gl_w, 1.0, 1e-4);
    CHECK_NEAR(vk_z / vk_w, 1.0, 1e-4);

    /* 45 degrees/second for two seconds rotates the camera by -90 degrees. */
    const vec3_t z_axis = { 0, 0, 1 };
    R_Sky3D_ComputeCamera(&sc, w_org, w_ang, 90, 90, 0, 0, 1,
                          45, true, z_axis, 2, false, &cam_gl);
    CHECK_NEAR(cam_gl.forward[0], 0, 1e-5);
    CHECK_NEAR(cam_gl.forward[1], -1, 1e-5);

    /* 4c. Cubemap face cameras: all 6 orthonormal */
    for (int f = 0; f < 6; ++f) {
        r_sky3d_camera_t fc;
        R_Sky3D_ComputeCubemapFaceCamera(&sc, f, true, &fc);
        CHECK_NEAR(VectorLength(fc.forward), 1.0, 1e-5);
        CHECK_NEAR(VectorLength(fc.right),   1.0, 1e-5);
        CHECK_NEAR(VectorLength(fc.up),      1.0, 1e-5);
        CHECK_NEAR(DotProduct(fc.forward, fc.right), 0.0, 1e-5);
        CHECK_NEAR(DotProduct(fc.forward, fc.up),    0.0, 1e-5);
        CHECK_NEAR(DotProduct(fc.right,   fc.up),    0.0, 1e-5);
    }
    return 0;
}

/* =========================================================================
 * Test 5: Upgraded glTF 2.0 Scene-Graph + Extensions + Animated Draw List
 * ========================================================================= */

static int test_gltf_scene_and_draw_list(void)
{
    size_t glb_len = 0;
    byte *glb = build_test_sky_glb(&glb_len);
    CHECK(glb != NULL && glb_len > 32);

    r_sky3d_scene_t sc;
    memset(&sc, 0, sizeof(sc));
    R_Sky3D_InitDefaultDesc(&sc.desc);

    CHECK(R_Gltf_LoadFromMemory(glb, glb_len, NULL, 0, "skies/env/test.glb", &sc.model));
    free(glb);

    /* Check scene graph & extensions parsed cleanly */
    CHECK(sc.model.num_primitives == 2);
    CHECK(sc.model.num_meshes == 2);
    CHECK(sc.model.num_materials == 2);
    CHECK(sc.model.num_scene_nodes == 6);
    CHECK(sc.model.num_lights == 2);
    CHECK(sc.model.num_animations == 1);
    CHECK(sc.model.extras_sky_json != NULL);

    /* Material 0: PBR + KHR_texture_transform + KHR_materials_emissive_strength */
    CHECK(!sc.model.materials[0].unlit);
    CHECK_NEAR(sc.model.materials[0].emissive_strength, 6.0, 1e-5);
    CHECK_NEAR(sc.model.materials[0].uv_offset[0], 0.25, 1e-5);
    CHECK_NEAR(sc.model.materials[0].uv_scale[1],  3.0,  1e-5);
    CHECK_NEAR(sc.model.materials[0].uv_rotation,  0.5,  1e-5);

    /* Material 1: ALPHA_BLEND + doubleSided + KHR_materials_unlit */
    CHECK(sc.model.materials[1].unlit);
    CHECK(sc.model.materials[1].alpha_blend);
    CHECK(sc.model.materials[1].double_sided);

    /* Node 1: EXT_mesh_gpu_instancing (3 instances) + parent of node 2 */
    CHECK(sc.model.scene_nodes[1].num_instances == 3);
    CHECK(sc.model.scene_nodes[2].parent == 1);
    CHECK(R_Gltf_FindSceneNode(&sc.model, "SkyAnchor") == 0);

    /* Embedded extras.fntech2_sky parses strictly with our versioned parser */
    char err[256];
    CHECK(R_Sky3D_ParseDescriptorJson(sc.model.extras_sky_json,
                                      strlen(sc.model.extras_sky_json),
                                      &sc.desc, err, sizeof(err)) == R_SKY3D_OK);
    CHECK(strcmp(sc.desc.camera.anchor_node, "SkyAnchor") == 0);

    sc.active = true;
    sc.has_gltf_scene = true;
    sc.has_animations = true;

    /* Evaluate draw list at t = 0.0 and t = 0.5 */
    r_sky3d_draw_item_t items0[32], items5[32];
    const vec3_t cam_org = { 0.0f, 0.0f, 0.0f };
    uint32_t n0 = R_Sky3D_BuildDrawList(&sc, cam_org, 0.0f, true, items0, 32);
    uint32_t n5 = R_Sky3D_BuildDrawList(&sc, cam_org, 0.5f, true, items5, 32);

    /* Expected: 3 instanced opaque draws (node 1) + 2 alpha_blend draws (node 2 & node 5) = 5 */
    CHECK(n0 == 5);
    CHECK(n5 == 5);
    CHECK(R_Sky3D_CountDraws(&sc) == n0);

    /* First 3 items must be opaque, last 2 must be alpha_blend sorted back-to-front */
    CHECK(!items0[0].alpha_blend && !items0[1].alpha_blend && !items0[2].alpha_blend);
    CHECK(items0[3].alpha_blend && items0[4].alpha_blend);
    CHECK(items0[3].sort_dist_sq >= items0[4].sort_dist_sq);

    /* Verify AnimatedChild (node 2, closer blend item index 4) moved in Quake +Z:
     * +10 m at t=0.5 * default 32.0 units/m for glTF Y-up = +320.0 Quake units. */
    CHECK_NEAR(sc.desc.unit_scale, 32.0, 1e-5);
    CHECK_NEAR(items0[4].model_mat[14],   0.0, 1e-4);
    CHECK_NEAR(items5[4].model_mat[14], 320.0, 1e-4);

    /* Bakes and frozen views reuse the initial transforms. Animated views
     * still sample the current time without overwriting the cached pose. */
    float initial[6 * 16];
    R_Gltf_EvaluateNodes(&sc.model, 0, 0.0f, initial);
    sc.initial_node_mats = initial;
    CHECK(R_Sky3D_BuildDrawList(&sc, cam_org, 0.5f, true, items5, 32) == n5);
    CHECK_NEAR(items5[4].model_mat[14], 320.0, 1e-4);
    CHECK(R_Sky3D_BuildDrawList(&sc, cam_org, 0.5f, false, items5, 32) == n0);
    CHECK_NEAR(items5[4].model_mat[14], 0.0, 1e-4);

    R_Gltf_Free(&sc.model);
    return 0;
}

static bool load_nodes(const char *nodes, r_gltf_model_t *model)
{
    static const float positions[] = { 0,0,0, 1,0,0, 0,1,0 };
    char json[8192];
    int len = snprintf(json, sizeof(json),
        "{\"asset\":{\"version\":\"2.0\"},\"nodes\":[%s],"
        "\"buffers\":[{\"byteLength\":36}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteLength\":36}],"
        "\"accessors\":[{\"bufferView\":0,\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0}}]}]}", nodes);
    return len > 0 && (size_t)len < sizeof(json) &&
        R_Gltf_LoadFromMemory((const byte *)json, (size_t)len, (const byte *)positions,
                               sizeof(positions), "nodes.gltf", model);
}

static int test_node_hierarchy(void)
{
    r_gltf_model_t model;
    static const char *const invalid[] = {
        "{\"children\":[1]},{} ,{\"children\":[1]}",
        "{\"children\":[1,1]},{},{}",
        "{\"children\":[1]},{\"children\":[0]}",
        "{\"children\":[0]},{}",
        "{\"children\":[2]},{}",
        "{\"children\":[-1]},{}",
        "{\"mesh\":1}"
    };
    for (size_t i = 0; i < q_countof(invalid); ++i) {
        CHECK(!load_nodes(invalid[i], &model));
        CHECK(!model.scene_nodes && !model.num_scene_nodes);
        R_Gltf_Free(&model);
    }

    /* Keep all children and their inherited transforms, even beyond 64. */
    char nodes[4096] = "{\"translation\":[1,2,3],\"children\":[";
    for (int i = 1; i < R_GLTF_MAX_NODES; ++i) {
        char child[16];
        snprintf(child, sizeof(child), "%s%d", i == 1 ? "" : ",", i);
        CHECK(Q_strlcat(nodes, child, sizeof(nodes)) < sizeof(nodes));
    }
    CHECK(Q_strlcat(nodes, "]}", sizeof(nodes)) < sizeof(nodes));
    for (int i = 1; i < R_GLTF_MAX_NODES - 1; ++i)
        CHECK(Q_strlcat(nodes, ",{}", sizeof(nodes)) < sizeof(nodes));
    CHECK(Q_strlcat(nodes, ",{\"mesh\":0}", sizeof(nodes)) < sizeof(nodes));
    CHECK(load_nodes(nodes, &model));
    CHECK(model.num_scene_nodes == R_GLTF_MAX_NODES);
    CHECK(model.scene_nodes[R_GLTF_MAX_NODES - 1].parent == 0);
    float *mats = (float *)malloc(model.num_scene_nodes * 16u * sizeof(float));
    CHECK(mats);
    R_Gltf_EvaluateNodes(&model, 0, 0.0f, mats);
    CHECK_NEAR(mats[(R_GLTF_MAX_NODES - 1) * 16 + 14], 3, 1e-5);
    free(mats);
    R_Gltf_Free(&model);
    CHECK(Q_strlcat(nodes, ",{}", sizeof(nodes)) < sizeof(nodes));
    CHECK(!load_nodes(nodes, &model));
    return 0;
}

static int test_draw_limits(void)
{
    r_sky3d_scene_t sc = { 0 };
    sc.active = sc.has_gltf_scene = true;
    sc.desc.up_axis = R_SKY3D_UP_Z;
    sc.desc.unit_scale = 1.0f;
    r_gltf_scene_node_t nodes[2] = { 0 };
    r_gltf_primitive_t prims[3] = { 0 };
    sc.model.scene_nodes = nodes;
    sc.model.num_scene_nodes = 2;
    sc.model.primitives = prims;
    sc.model.num_primitives = 3;
    sc.model.num_meshes = 3;
    prims[0].mesh_index = prims[2].mesh_index = 1;
    prims[1].mesh_index = 0;
    nodes[0].mesh_index = 2; /* Empty mesh */
    nodes[1].mesh_index = 0;
    for (int i = 0; i < 2; ++i) {
        nodes[i].parent = -1;
        nodes[i].rotation[3] = 1;
        VectorSet(nodes[i].scale, 1, 1, 1);
    }
    const uint32_t cap = R_SKY3D_MAX_DRAW_INSTANCES;
    r_gltf_instance_t *instances = (r_gltf_instance_t *)calloc(cap, sizeof(*instances));
    r_sky3d_draw_item_t *items = (r_sky3d_draw_item_t *)calloc(cap + 1, sizeof(*items));
    CHECK(instances && items);
    for (uint32_t i = 0; i < cap; ++i) {
        instances[i].translation[0] = (float)i;
        instances[i].rotation[3] = 1;
        VectorSet(instances[i].scale, 1, 1, 1);
    }
    nodes[1].instances = instances;
    nodes[1].num_instances = cap;
    CHECK(R_Sky3D_CountDraws(&sc) == cap);
    CHECK(R_Sky3D_BuildDrawList(&sc, NULL, 0, false, items, cap) == cap);
    for (uint32_t i = 0; i < cap; ++i)
        CHECK(items[i].primitive_index == 1);

    /* Two interleaved primitives on mesh 1, bounded by the backend or caller. */
    nodes[1].mesh_index = 1;
    items[cap].primitive_index = UINT32_MAX;
    CHECK(R_Sky3D_CountDraws(&sc) == cap);
    CHECK(R_Sky3D_BuildDrawList(&sc, NULL, 0, false, items, cap + 1) == cap);
    CHECK(items[cap].primitive_index == UINT32_MAX);
    CHECK(items[cap / 2 - 1].primitive_index == 0 && items[cap / 2].primitive_index == 2);
    items[3].primitive_index = UINT32_MAX;
    CHECK(R_Sky3D_BuildDrawList(&sc, NULL, 0, false, items, 3) == 3);
    CHECK(items[0].primitive_index == 0 && items[1].primitive_index == 0 &&
          items[2].primitive_index == 2 && items[3].primitive_index == UINT32_MAX);
    sc.model.num_scene_nodes = 0;
    CHECK(R_Sky3D_CountDraws(&sc) == 3);
    CHECK(R_Sky3D_BuildDrawList(&sc, NULL, 0, false, items, cap) == 3);
    sc.model.num_scene_nodes = R_GLTF_MAX_NODES + 1;
    CHECK(!R_Sky3D_CountDraws(&sc));
    CHECK(!R_Sky3D_BuildDrawList(&sc, NULL, 0, false, items, cap));
    free(items);
    free(instances);
    return 0;
}

int main(void)
{
    if (test_version_parsing())       return 1;
    if (test_descriptor_versioning()) return 1;
    if (test_descriptor_merge())      return 1;
    if (test_basis_and_camera())      return 1;
    if (test_gltf_scene_and_draw_list()) return 1;
    if (test_node_hierarchy()) return 1;
    if (test_draw_limits()) return 1;

    printf("sky3d_tests: all 7 test suites passed\n");
    return 0;
}
