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

#include "gl.h"
#include "common/aspect.h"
#include "common/game_profile.h"
#include "common/relight.h"
#include "renderer/asset_residency.h"
#include "renderer/blendo_lighting.h"
#include "renderer/player_visibility.h"

typedef enum {
    SHADOW_NO,
    SHADOW_YES,
    SHADOW_ONLY
} drawshadow_t;

static unsigned oldframenum;
static unsigned newframenum;
static float    frontlerp;
static float    backlerp;
static vec3_t   origin;
static vec3_t   oldscale;
static vec3_t   newscale;
static vec3_t   translate;
static vec_t    shellscale;
static vec4_t   color;
static glStateBits_t    meshbits;
static GLuint   buffer;

static vec3_t   shadedir;
static bool     dotshading;

static float    celscale;
static float    shadowalpha;

static drawshadow_t drawshadow;
static mat4_t       m_shadow_model;     // fog hack

static const model_t            *m_model;
static const kmq2_skin_script_t *m_script;
static const image_t            *m_script_glow;
static const image_t            *m_script_detail;
static image_t *const           *m_script_anim;
static int                       m_script_anim_count;

#define OUTLINE_SCALE 1.02f
#define OUTLINE_SCALE_MAX 3.0f

static inline bool is_integrated_rimlight(const entity_t *ent)
{
    return gl_static.use_gpu_lerp && gl_static.use_shaders &&
           ent && (ent->flags & RF_RIMLIGHT) &&
           !(ent->flags & (RF_TRANSLUCENT | RF_ITEM_COLORIZE)) &&
           ent->rim_strength > 0 && ent->highlight_rgba.u32 != 0;
}

#if USE_MD5
static md5_joint_t  temp_skeleton[MD5_MAX_JOINTS];
#endif

static void setup_dotshading(void)
{
    float cp, cy, sp, sy;
    vec_t yaw;

    dotshading = false;

    if (!gl_dotshading->integer ||
        (gl_static.use_shaders && gl_per_pixel_lighting->integer && !Com_GameIsBlendo()))
        return;

    if ((glr.ent->flags & (RF_SHELL_MASK | RF_TRACKER | RF_BRIGHTSKIN | RF_ITEM_COLORIZE)) ||
        ((glr.ent->flags & RF_RIMLIGHT) && !is_integrated_rimlight(glr.ent)))
        return;

    if (drawshadow == SHADOW_ONLY)
        return;

    dotshading = true;

    // Prefer directional 6-axis RLIT LIGHTGRIDS/LIGHTGRIDS_HDR dominant vector when present
    if (gl_static.world.cache && gl_static.world.cache->relight &&
        gl_static.world.cache->relight->lightgrid.is_directional &&
        r_lightgrid && r_lightgrid->integer) {
        vec3_t amb, world_dir;
        if (RLIT_SampleLightgrid(gl_static.world.cache->relight, glr.ent->origin,
                                 NULL, 0, amb, world_dir, NULL)) {
            vec3_t axis[3];
            AnglesToAxis(glr.ent->angles, axis);
            RotatePoint(world_dir, axis);
            VectorCopy(world_dir, shadedir);
            return;
        }
    }

    // matches the anormtab.h precalculations
    yaw = -DEG2RAD(glr.ent->angles[YAW]);
    cy = cosf(yaw);
    sy = sinf(yaw);
    cp = cosf(-M_PIf / 4);
    sp = sinf(-M_PIf / 4);
    shadedir[0] = cp * cy;
    shadedir[1] = cp * sy;
    shadedir[2] = -sp;
    // KMQ2 model shading 2 scales the signed normal contribution by 1.5.
    if (Com_GameIsBlendo())
        VectorScale(shadedir, R_BLENDO_SHADE_GAIN, shadedir);
}

static inline vec_t shadedot(const vec3_t normal)
{
    vec_t d = DotProduct(normal, shadedir);

    // matches the anormtab.h precalculations
    if (d < 0)
        d *= 0.3f;

    return d + 1;
}

static inline vec_t *get_static_normal(vec3_t normal, const maliasvert_t *vert)
{
    unsigned lat = vert->norm[0];
    unsigned lng = vert->norm[1];

    normal[0] = TAB_SIN(lat) * TAB_COS(lng);
    normal[1] = TAB_SIN(lat) * TAB_SIN(lng);
    normal[2] = TAB_COS(lat);

    return normal;
}

static void tess_static_shell(const maliasmesh_t *mesh)
{
    const maliasvert_t *src_vert = &mesh->verts[newframenum * mesh->numverts];
    vec_t *dst_vert = tess.vertices;
    int count = mesh->numverts;
    vec3_t normal;

    while (count--) {
        get_static_normal(normal, src_vert);

        dst_vert[0] = normal[0] * shellscale +
                      src_vert->pos[0] * newscale[0] + translate[0];
        dst_vert[1] = normal[1] * shellscale +
                      src_vert->pos[1] * newscale[1] + translate[1];
        dst_vert[2] = normal[2] * shellscale +
                      src_vert->pos[2] * newscale[2] + translate[2];
        VectorCopy(normal, dst_vert + 3);
        dst_vert += MESH_FLAT_VERTEX_SIZE;

        src_vert++;
    }
}

static void tess_static_shade(const maliasmesh_t *mesh)
{
    const maliasvert_t *src_vert = &mesh->verts[newframenum * mesh->numverts];
    vec_t *dst_vert = tess.vertices;
    int count = mesh->numverts;
    vec3_t normal;

    while (count--) {
        vec_t d = shadedot(get_static_normal(normal, src_vert));

        dst_vert[0] = src_vert->pos[0] * newscale[0] + translate[0];
        dst_vert[1] = src_vert->pos[1] * newscale[1] + translate[1];
        dst_vert[2] = src_vert->pos[2] * newscale[2] + translate[2];
        dst_vert[3] = color[0] * d;
        dst_vert[4] = color[1] * d;
        dst_vert[5] = color[2] * d;
        dst_vert[6] = color[3];
        dst_vert += MESH_SHADE_VERTEX_SIZE;

        src_vert++;
    }
}

static void tess_static_plain(const maliasmesh_t *mesh)
{
    const maliasvert_t *src_vert = &mesh->verts[newframenum * mesh->numverts];
    vec_t *dst_vert = tess.vertices;
    int count = mesh->numverts;

    while (count--) {
        dst_vert[0] = src_vert->pos[0] * newscale[0] + translate[0];
        dst_vert[1] = src_vert->pos[1] * newscale[1] + translate[1];
        dst_vert[2] = src_vert->pos[2] * newscale[2] + translate[2];
        get_static_normal(dst_vert + 3, src_vert);
        dst_vert += MESH_FLAT_VERTEX_SIZE;

        src_vert++;
    }
}

static inline vec_t *get_lerped_normal(vec3_t normal,
                                       const maliasvert_t *oldvert,
                                       const maliasvert_t *newvert)
{
    vec3_t oldnorm, newnorm, tmp;
    vec_t scale;

    get_static_normal(oldnorm, oldvert);
    get_static_normal(newnorm, newvert);

    LerpVector2(oldnorm, newnorm, backlerp, frontlerp, tmp);

    // normalize result
    scale = 1.0f / VectorLength(tmp);
    VectorScale(tmp, scale, normal);

    return normal;
}

static void tess_lerped_shell(const maliasmesh_t *mesh)
{
    const maliasvert_t *src_oldvert = &mesh->verts[oldframenum * mesh->numverts];
    const maliasvert_t *src_newvert = &mesh->verts[newframenum * mesh->numverts];
    vec_t *dst_vert = tess.vertices;
    int count = mesh->numverts;
    vec3_t normal;

    while (count--) {
        get_lerped_normal(normal, src_oldvert, src_newvert);

        dst_vert[0] = normal[0] * shellscale +
                      src_oldvert->pos[0] * oldscale[0] +
                      src_newvert->pos[0] * newscale[0] + translate[0];
        dst_vert[1] = normal[1] * shellscale +
                      src_oldvert->pos[1] * oldscale[1] +
                      src_newvert->pos[1] * newscale[1] + translate[1];
        dst_vert[2] = normal[2] * shellscale +
                      src_oldvert->pos[2] * oldscale[2] +
                      src_newvert->pos[2] * newscale[2] + translate[2];
        VectorCopy(normal, dst_vert + 3);
        dst_vert += MESH_FLAT_VERTEX_SIZE;

        src_oldvert++;
        src_newvert++;
    }
}

static void tess_lerped_shade(const maliasmesh_t *mesh)
{
    const maliasvert_t *src_oldvert = &mesh->verts[oldframenum * mesh->numverts];
    const maliasvert_t *src_newvert = &mesh->verts[newframenum * mesh->numverts];
    vec_t *dst_vert = tess.vertices;
    int count = mesh->numverts;
    vec3_t normal;

    while (count--) {
        vec_t oldd = shadedot(get_static_normal(normal, src_oldvert));
        vec_t newd = shadedot(get_static_normal(normal, src_newvert));
        vec_t d = oldd * backlerp + newd * frontlerp;

        dst_vert[0] =
            src_oldvert->pos[0] * oldscale[0] +
            src_newvert->pos[0] * newscale[0] + translate[0];
        dst_vert[1] =
            src_oldvert->pos[1] * oldscale[1] +
            src_newvert->pos[1] * newscale[1] + translate[1];
        dst_vert[2] =
            src_oldvert->pos[2] * oldscale[2] +
            src_newvert->pos[2] * newscale[2] + translate[2];
        dst_vert[3] = color[0] * d;
        dst_vert[4] = color[1] * d;
        dst_vert[5] = color[2] * d;
        dst_vert[6] = color[3];
        dst_vert += MESH_SHADE_VERTEX_SIZE;

        src_oldvert++;
        src_newvert++;
    }
}

static void tess_lerped_plain(const maliasmesh_t *mesh)
{
    const maliasvert_t *src_oldvert = &mesh->verts[oldframenum * mesh->numverts];
    const maliasvert_t *src_newvert = &mesh->verts[newframenum * mesh->numverts];
    vec_t *dst_vert = tess.vertices;
    int count = mesh->numverts;

    while (count--) {
        dst_vert[0] =
            src_oldvert->pos[0] * oldscale[0] +
            src_newvert->pos[0] * newscale[0] + translate[0];
        dst_vert[1] =
            src_oldvert->pos[1] * oldscale[1] +
            src_newvert->pos[1] * newscale[1] + translate[1];
        dst_vert[2] =
            src_oldvert->pos[2] * oldscale[2] +
            src_newvert->pos[2] * newscale[2] + translate[2];
        get_lerped_normal(dst_vert + 3, src_oldvert, src_newvert);
        dst_vert += MESH_FLAT_VERTEX_SIZE;

        src_oldvert++;
        src_newvert++;
    }
}

static glCullResult_t cull_static_model(const model_t *model)
{
    const maliasframe_t *newframe = &model->frames[newframenum];
    vec3_t bounds[2];
    glCullResult_t cull;

    if (glr.ent->flags & RF_WEAPONMODEL) {
        cull = CULL_IN;
    } else if (glr.entrotated) {
        cull = GL_CullSphere(origin, newframe->radius);
        if (cull == CULL_OUT) {
            c.spheresCulled++;
            return cull;
        }
        if (cull == CULL_CLIP) {
            cull = GL_CullLocalBox(origin, newframe->bounds);
            if (cull == CULL_OUT) {
                c.rotatedBoxesCulled++;
                return cull;
            }
        }
    } else {
        VectorAdd(newframe->bounds[0], origin, bounds[0]);
        VectorAdd(newframe->bounds[1], origin, bounds[1]);
        cull = GL_CullBox(bounds);
        if (cull == CULL_OUT) {
            c.boxesCulled++;
            return cull;
        }
    }

    return cull;
}

static glCullResult_t cull_lerped_model(const model_t *model)
{
    const maliasframe_t *newframe = &model->frames[newframenum];
    const maliasframe_t *oldframe = &model->frames[oldframenum];
    vec3_t bounds[2];
    glCullResult_t cull;

    if (glr.ent->flags & RF_WEAPONMODEL) {
        cull = CULL_IN;
    } else if (glr.entrotated) {
        cull = GL_CullSphere(origin, max(newframe->radius, oldframe->radius));
        if (cull == CULL_OUT) {
            c.spheresCulled++;
            return cull;
        }
        UnionBounds(newframe->bounds, oldframe->bounds, bounds);
        if (cull == CULL_CLIP) {
            cull = GL_CullLocalBox(origin, bounds);
            if (cull == CULL_OUT) {
                c.rotatedBoxesCulled++;
                return cull;
            }
        }
    } else {
        UnionBounds(newframe->bounds, oldframe->bounds, bounds);
        VectorAdd(bounds[0], origin, bounds[0]);
        VectorAdd(bounds[1], origin, bounds[1]);
        cull = GL_CullBox(bounds);
        if (cull == CULL_OUT) {
            c.boxesCulled++;
            return cull;
        }
    }

    return cull;
}

static void setup_frame_scale(const model_t *model)
{
    const maliasframe_t *newframe = &model->frames[newframenum];
    const maliasframe_t *oldframe = &model->frames[oldframenum];

    if (oldframenum == newframenum) {
        VectorCopy(newframe->scale, newscale);
        VectorCopy(newframe->translate, translate);
    } else {
        VectorScale(oldframe->scale, backlerp, oldscale);
        VectorScale(newframe->scale, frontlerp, newscale);

        LerpVector2(oldframe->translate, newframe->translate,
                    backlerp, frontlerp, translate);
    }
}

static void setup_color(bool need_ground_point)
{
    uint64_t flags = glr.ent->flags;
    float f, m;
    int i;

    memset(&glr.lightpoint, 0, sizeof(glr.lightpoint));

    if ((flags & RF_RIMLIGHT) && !is_integrated_rimlight(glr.ent)) {
        color_t rim = glr.ent->rgba.u32 ? glr.ent->rgba : COLOR_RED;
        color[0] = rim.r * (1.0f / 255.0f);
        color[1] = rim.g * (1.0f / 255.0f);
        color[2] = rim.b * (1.0f / 255.0f);
    } else if (flags & RF_SHELL_MASK) {
        VectorClear(color);
        if (flags & RF_SHELL_LITE_GREEN)
            VectorSet(color, 0.56f, 0.93f, 0.56f);
        if (flags & RF_SHELL_HALF_DAM)
            VectorSet(color, 0.56f, 0.59f, 0.45f);
        if (flags & RF_SHELL_DOUBLE) {
            color[0] = 0.25f;
            color[1] = 0.88f;
            color[2] = 0.82f;
        }
        if (flags & RF_SHELL_RED)
            color[0] = 1;
        if (flags & RF_SHELL_GREEN)
            color[1] = 1;
        if (flags & RF_SHELL_BLUE)
            color[2] = 1;
    } else if (flags & RF_BRIGHTSKIN) {
        color[0] = glr.ent->rgba.r * (1.0f / 255.0f);
        color[1] = glr.ent->rgba.g * (1.0f / 255.0f);
        color[2] = glr.ent->rgba.b * (1.0f / 255.0f);
    } else if (flags & RF_FULLBRIGHT) {
        VectorSet(color, 1, 1, 1);
    } else if ((flags & RF_IR_VISIBLE) && (glr.fd.rdflags & RDF_IRGOGGLES)) {
        VectorSet(color, 1, 0, 0);
    } else if (flags & RF_TRACKER) {
        VectorClear(color);
    } else {
        const bool need_shadow_ground = need_ground_point &&
            gl_shadows->integer > 0 &&
            !(flags & (RF_TRANSLUCENT | RF_WEAPONMODEL | RF_NOSHADOW));
        GL_LightPointEx(origin, color, need_shadow_ground);

        if ((flags & RF_MINLIGHT) && Com_GameIsBlendo()) {
            float minimum = 0.1f * gl_static.entity_modulate;
            if (max(color[0], max(color[1], color[2])) <= minimum)
                VectorSet(color, minimum, minimum, minimum);
        } else if (flags & RF_MINLIGHT) {
            f = VectorLength(color);
            if (!f)
                VectorSet(color, 0.1f, 0.1f, 0.1f);
            else if (f < 0.1f)
                VectorScale(color, 0.1f / f, color);
        }

        if (flags & RF_GLOW) {
            f = 0.1f * sinf(glr.fd.time * 7);
            for (i = 0; i < 3; i++) {
                m = color[i] * 0.8f;
                color[i] += f;
                if (color[i] < m)
                    color[i] = m;
            }
        }
    }

    if (flags & RF_TRANSLUCENT)
        color[3] = glr.ent->alpha;
    else
        color[3] = 1;
}

static void setup_celshading(void)
{
    float value = Cvar_ClampValue(gl_celshading, 0, 10);

    if (value == 0 || (glr.ent->flags & (RF_TRANSLUCENT | RF_SHELL_MASK | RF_TRACKER)) || !qglPolygonMode || !qglLineWidth)
        celscale = 0;
    else {
        celscale = 1.0f - Distance(origin, glr.fd.vieworg) / 700.0f;
        if ((glr.ent->flags & RF_WEAPONMODEL) && r_celShadingWeaponScale) {
            celscale *= Q_clipf(r_celShadingWeaponScale->value, 0.0f, 4.0f);
        }
    }
}

static void uniform_mesh_color(float r, float g, float b, float a)
{
    if (gls.currentva) {
        GL_Color(r, g, b, a);
    } else {
        Vector4Set(gls.u_block.mesh.color, r, g, b, a);
        gls.u_block_dirty = true;
    }
}

static void build_outline_matrix(mat4_t matrix, float scale)
{
    vec3_t axis[3];

    VectorScale(glr.entaxis[0], scale, axis[0]);
    VectorScale(glr.entaxis[1], scale, axis[1]);
    VectorScale(glr.entaxis[2], scale, axis[2]);

    matrix[ 0] = axis[0][0];
    matrix[ 4] = axis[1][0];
    matrix[ 8] = axis[2][0];
    matrix[12] = glr.ent->origin[0];

    matrix[ 1] = axis[0][1];
    matrix[ 5] = axis[1][1];
    matrix[ 9] = axis[2][1];
    matrix[13] = glr.ent->origin[1];

    matrix[ 2] = axis[0][2];
    matrix[ 6] = axis[1][2];
    matrix[10] = axis[2][2];
    matrix[14] = glr.ent->origin[2];

    matrix[ 3] = 0;
    matrix[ 7] = 0;
    matrix[11] = 0;
    matrix[15] = 1;
}

static float outline_scale_for_width(float width_px)
{
    float scale = OUTLINE_SCALE;

    if (width_px <= 0.0f || !m_model || m_model->numframes <= 0)
        return scale;

    float radius = (m_model->frames[newframenum].radius * frontlerp +
                    m_model->frames[oldframenum].radius * backlerp) * glr.entscale;
    if (radius <= 0.0f)
        return scale;

    float dist = Distance(glr.fd.vieworg, glr.ent->origin);
    if (dist <= 0.0f || glr.fd.fov_y <= 0.0f || glr.fd.height <= 0)
        return scale;

    float half_fov = DEG2RAD(glr.fd.fov_y * 0.5f);
    float denom = 2.0f * tanf(half_fov) * dist;
    if (denom <= 0.0f)
        return scale;

    float radius_px = radius * ((float)glr.fd.height / denom);
    if (radius_px <= 0.0f)
        return scale;

    float desired = 1.0f + (width_px / radius_px);
    if (desired > scale)
        scale = desired;
    if (scale > OUTLINE_SCALE_MAX)
        scale = OUTLINE_SCALE_MAX;

    return scale;
}

static void draw_celshading(const uint16_t *indices, int num_indices)
{
    if (celscale < 0.01f)
        return;

    GL_BindTexture(TMU_TEXTURE, TEXNUM_BLACK);
    GL_StateBits(GLS_BLEND_BLEND | (meshbits & ~GLS_MESH_SHADE) | glr.fog_bits);
    if (gls.currentva)
        GL_ArrayBits(GLA_VERTEX);

    uniform_mesh_color(0, 0, 0, color[3] * celscale);
    GL_LoadUniforms();

    qglLineWidth(gl_celshading->value * celscale);
    qglPolygonMode(GL_FRONT_AND_BACK, GL_LINE);
    qglCullFace(GL_FRONT);
    qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
    qglCullFace(GL_BACK);
    qglPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    qglLineWidth(1);
}

static drawshadow_t cull_shadow(const model_t *model, bool *out_color_ready)
{
    const cplane_t *plane;
    float radius, w;

    if (!gl_shadows->integer)
        return SHADOW_NO;

    if (glr.ent->flags & (RF_WEAPONMODEL | RF_NOSHADOW))
        return SHADOW_NO;

    if (model->nummeshes > 0 && model->meshes) {
        const kmq2_skin_script_t *sc = Kmq2Script_ForSkin(&model->meshes[0].script, glr.ent->skinnum);
        if (sc && (sc->noshadow || sc->nodraw))
            return SHADOW_NO;
    }

    setup_color(true);
    if (out_color_ready)
        *out_color_ready = true;

    if (!glr.lightpoint.surf)
        return SHADOW_NO;

    // check steepness
    plane = &glr.lightpoint.plane;
    w = plane->normal[2];
    if (glr.lightpoint.surf->drawflags & DSURF_PLANEBACK)
       w = -w;
    if (w < 0.5f)
        return SHADOW_NO;   // too steep

    radius = (model->frames[newframenum].radius * frontlerp + model->frames[oldframenum].radius * backlerp) * glr.entscale;

    shadowalpha = Com_GameIsBlendo() ? R_BLENDO_SHADOW_ALPHA : 0.5f;

    // check if faded out
    if (gl_shadows->integer >= 2 && glr.ent->bottom_z) {
        float dist = glr.ent->bottom_z - glr.lightpoint.pos[2];
        dist /= radius * 4.0f;
        if (dist > 1.0f)
            return SHADOW_NO;
        if (dist > 0)
            shadowalpha *= 1.0f - dist;
    }

    if (gl_cull_models->integer) {
        float min_d = -radius / w;
        for (int i = 0; i < 4; i++) {
            if (PlaneDiff(glr.lightpoint.pos, &glr.frustumPlanes[i]) < min_d) {
                c.shadowsCulled++;
                return SHADOW_NO;   // culled out
            }
        }
    }

    return SHADOW_YES;
}

static void proj_matrix(mat4_t matrix, const cplane_t *plane, const vec3_t dir)
{
    matrix[ 0] =  plane->normal[1] * dir[1] + plane->normal[2] * dir[2];
    matrix[ 4] = -plane->normal[1] * dir[0];
    matrix[ 8] = -plane->normal[2] * dir[0];
    matrix[12] =  plane->dist * dir[0];

    matrix[ 1] = -plane->normal[0] * dir[1];
    matrix[ 5] =  plane->normal[0] * dir[0] + plane->normal[2] * dir[2];
    matrix[ 9] = -plane->normal[2] * dir[1];
    matrix[13] =  plane->dist * dir[1];

    matrix[ 2] = -plane->normal[0] * dir[2];
    matrix[ 6] = -plane->normal[1] * dir[2];
    matrix[10] =  plane->normal[0] * dir[0] + plane->normal[1] * dir[1];
    matrix[14] =  plane->dist * dir[2];

    matrix[ 3] = 0;
    matrix[ 7] = 0;
    matrix[11] = 0;
    matrix[15] = DotProduct(plane->normal, dir);
}

static void setup_shadow(void)
{
    mat4_t m_proj, m_rot;
    vec3_t dir;

    if (!drawshadow)
        return;

    // Orient projection according to the receiver winding.
    if (glr.lightpoint.surf->drawflags & DSURF_PLANEBACK)
        VectorSet(dir, 0, 0, -1);
    else
        VectorSet(dir, 0, 0, 1);

    dir[0] = dir[2] * R_PlanarShadowSlope(Com_GameIsBlendo(), glr.lightpoint.plane.normal);

    // project shadow on ground plane
    proj_matrix(m_proj, &glr.lightpoint.plane, dir);

    // rotate for entity
    GL_RotationMatrix(m_rot);

    GL_MultMatrix(m_shadow_model, m_proj, m_rot);
}

static void draw_shadow(const uint16_t *indices, int num_indices)
{
    if (!drawshadow)
        return;

    float alpha = color[3] * shadowalpha;

    // load shadow projection matrix
    GL_LoadMatrix(m_shadow_model, glr.viewmatrix);

    // eliminate z-fighting by utilizing stencil buffer, if available
    if (gl_config.stencilbits) {
        qglEnable(GL_STENCIL_TEST);
        qglStencilFunc(GL_EQUAL, 0, 0xff);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_INCR);
    }

    GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);
    GL_StateBits(GLS_BLEND_BLEND | (meshbits & ~GLS_MESH_SHADE) | glr.fog_bits);
    if (gls.currentva)
        GL_ArrayBits(GLA_VERTEX);

    uniform_mesh_color(0, 0, 0, alpha);
    GL_LoadUniforms();

    qglEnable(GL_POLYGON_OFFSET_FILL);
    qglPolygonOffset(-1.0f, -2.0f);
    qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
    qglDisable(GL_POLYGON_OFFSET_FILL);

    // once we have drawn something to stencil buffer, continue to clear it for
    // the lifetime of OpenGL context. leaving stencil buffer "dirty" and
    // clearing just depth is slower (verified for Nvidia and ATI drivers).
    if (gl_config.stencilbits) {
        qglDisable(GL_STENCIL_TEST);
        gl_static.stencil_buffer_bit |= GL_STENCIL_BUFFER_BIT;
    }

    // fog hack
    if (glr.fog_bits)
        GL_RotationMatrix(gls.u_block.m_model);
}

static const image_t *skin_for_mesh(image_t **skins, int num_skins, int mesh_index)
{
    const entity_t *ent = glr.ent;

    if (ent->flags & RF_SHELL_MASK)
        return R_SHELLTEXTURE;

    if (mesh_index >= 0 && mesh_index < ENTITY_MAX_SUBOBJ_SKINS &&
        ent->subobj_skins[mesh_index])
        return IMG_ForHandle(ent->subobj_skins[mesh_index]);

    if (ent->skin)
        return IMG_ForHandle(ent->skin);

    if (!num_skins)
        return R_NOTEXTURE;

    if (ent->skinnum < 0 || ent->skinnum >= num_skins) {
        Com_DPrintf("GL_DrawAliasModel: no such skin: %d\n", ent->skinnum);
        return skins[0];
    }

    if (skins[ent->skinnum] == R_NOTEXTURE)
        return skins[0];

    return skins[ent->skinnum];
}

static void bind_alias_arrays(const maliasmesh_t *mesh)
{
    uintptr_t base = (uintptr_t)mesh->verts;
    uintptr_t old_ofs = base + oldframenum * mesh->numverts * sizeof(mesh->verts[0]);
    uintptr_t new_ofs = base + newframenum * mesh->numverts * sizeof(mesh->verts[0]);

    qglVertexAttribPointer(VERT_ATTR_MESH_TC, 2, GL_FLOAT, GL_FALSE, 0, mesh->tcoords);
    qglVertexAttribIPointer(VERT_ATTR_MESH_NEW_POS, 4, GL_SHORT, 0, VBO_OFS(new_ofs));

    if (oldframenum == newframenum) {
        GL_ArrayBits(GLA_MESH_STATIC);
    } else {
        qglVertexAttribIPointer(VERT_ATTR_MESH_OLD_POS, 4, GL_SHORT, 0, VBO_OFS(old_ofs));
        GL_ArrayBits(GLA_MESH_LERP);
    }
}

static void draw_alias_mesh(const uint16_t *indices, int num_indices,
                            const maliastc_t *tcoords, int num_verts,
                            image_t **skins, int num_skins, int mesh_index)
{
    glStateBits_t state;
    const image_t *skin;
    const bool integrated_rim = is_integrated_rimlight(glr.ent);
    const bool standalone_rim = (glr.ent->flags & RF_RIMLIGHT) && !integrated_rim;

    c.trisDrawn += num_indices / 3;

    // if the model was culled, just draw the shadow
    if (drawshadow == SHADOW_ONLY) {
        GL_LockArrays(num_verts);
        draw_shadow(indices, num_indices);
        GL_UnlockArrays();
        return;
    }

    if (m_script && m_script->nodraw)
        return;

    // fall back to entity matrix
    GL_LoadMatrix(glr.entmatrix, glr.viewmatrix);

    vec4_t draw_color;
    Vector4Copy(color, draw_color);
    if (m_script) {
        if (m_script->fullbright) {
            draw_color[0] = 1.0f;
            draw_color[1] = 1.0f;
            draw_color[2] = 1.0f;
        }
        if (m_script->alpha < 1.0f)
            draw_color[3] *= m_script->alpha;
    }

    uniform_mesh_color(draw_color[0], draw_color[1], draw_color[2], draw_color[3]);
    GL_LoadLights();

    // avoid drawing hidden faces by pre-filling depth buffer, but not for
    // explosions, muzzleflashes, or scripted transparent/two-sided materials
    if ((glr.ent->flags & (RF_FULLBRIGHT | RF_TRANSLUCENT)) == RF_TRANSLUCENT &&
        !(glr.ent->flags & RF_TRANS_ADDITIVE) &&
        !(m_script && (m_script->blend_add || m_script->blend_alpha || m_script->twosided))) {
        GL_LoadUniforms();
        if (gls.currentva) {
            GL_StateBits(GLS_DEFAULT);
            GL_ArrayBits(GLA_VERTEX);
        } else {
            GL_StateBits(meshbits & ~GLS_MESH_SHADE);
        }
        GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);
        qglColorMask(0, 0, 0, 0);

        GL_LockArrays(num_verts);
        qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
        GL_UnlockArrays();

        qglColorMask(1, 1, 1, 1);
    }

    state = GLS_INTENSITY_ENABLE | glr.fog_bits;
    if (!gls.currentva)
        state |= meshbits;
    else if (dotshading)
        state |= GLS_SHADE_SMOOTH;

    if ((glr.ent->flags & RF_TRANS_ADDITIVE) || (m_script && m_script->blend_add)) {
        state |= GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE;
    } else if ((glr.ent->flags & RF_TRANSLUCENT) || (m_script && m_script->alpha < 1.0f)) {
        if (standalone_rim || (glr.ent->flags & RF_BRIGHTSKIN))
            state |= GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE;
        else
            state |= GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE;
    } else if (m_script && m_script->blend_alpha) {
        /* KMQuake2 / Gravity Bone scripted 'blendfunc blend' on opaque
         * entities enables alpha blending while keeping depth writes enabled
         * (matching retail R_SetBlendModeOn / R_DrawAliasMesh), so solid parts
         * of two-sided mixed-alpha models like Gravity Bone's waiter do not
         * overdraw inside-out. */
        if (standalone_rim || (glr.ent->flags & RF_BRIGHTSKIN))
            state |= GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE;
        else
            state |= GLS_BLEND_BLEND;
    }

    if (m_script) {
        if (m_script->twosided)
            state |= GLS_CULL_DISABLE;
        if (m_script->alphatest)
            state |= GLS_ALPHATEST_ENABLE;
        if (m_script->has_tcmod_scroll)
            state |= GLS_SCROLL_ENABLE;
        if (m_script->has_tcmod_turb)
            state |= GLS_WARP_ENABLE;
    }

    skin = skin_for_mesh(skins, num_skins, mesh_index);
    if ((Com_GameIsAnachronox() || Com_GameUsesQ1Runtime()) && skin && (skin->flags & IF_TRANSPARENT) &&
        !(state & (GLS_BLEND_ADD | GLS_BLEND_BLEND))) {
        state |= GLS_ALPHATEST_ENABLE;
        if (Com_GameIsAnachronox())
            state |= GLS_CULL_DISABLE;
    }
    const bool use_script_glow_pass = m_script && m_script_glow && m_script->glow_wave.type != KMQ2_WAVE_NONE;
    GLuint glow_texnum = use_script_glow_pass ? 0 : skin->texnum2;
    if (!glow_texnum && m_script_glow && !use_script_glow_pass)
        glow_texnum = m_script_glow->texnum;
    if (glow_texnum)
        state |= GLS_GLOWMAP_ENABLE;

    if (glr.framebuffer_bound && !glr.in_reflection_pass && gl_bloom->integer && gl_static.postfx_bloom_mrt) {
        state |= GLS_BLOOM_GENERATE;
        if ((glr.ent->flags & RF_SHELL_MASK) || standalone_rim)
            state |= GLS_BLOOM_SHELL;
    }

    bool single_pass_colorize = false;
    bool single_pass_player_rim = false;
    if (glr.ent->flags & RF_ITEM_COLORIZE) {
        const float strength = glr.ent->rgba.a * (1.0f / 255.0f);
        const float overlay_a = strength * color[3];
        if (gl_static.use_gpu_lerp && gl_static.use_shaders && (state & GLS_MESH_ANY)) {
            single_pass_colorize = true;
            if (overlay_a > 0.0f) {
                gls.u_block.mesh.pad_0[0] = glr.ent->rgba.r * (1.0f / 255.0f);
                gls.u_block.mesh.pad_0[1] = glr.ent->rgba.g * (1.0f / 255.0f);
                gls.u_block.mesh.pad_0[2] = glr.ent->rgba.b * (1.0f / 255.0f);
                gls.u_block.mesh.pad_0[3] = overlay_a;
                gls.u_block_dirty = true;
                GL_ExtBits(GLSEXT_GPU_ITEM_COLORIZE);
            } else {
                state |= GLS_ITEM_COLORIZE_BASE;
            }
        } else {
            state |= GLS_ITEM_COLORIZE_BASE;
        }
    } else if (integrated_rim && gl_static.use_gpu_lerp && gl_static.use_shaders &&
               (state & GLS_MESH_ANY)) {
        single_pass_player_rim = true;
        color_t rc = glr.ent->highlight_rgba;
        gls.u_block.mesh.pad_0[0] = rc.r * (1.0f / 255.0f);
        gls.u_block.mesh.pad_0[1] = rc.g * (1.0f / 255.0f);
        gls.u_block.mesh.pad_0[2] = rc.b * (1.0f / 255.0f);
        gls.u_block.mesh.pad_0[3] = glr.ent->rim_strength * (1.0f / 255.0f);
        gls.u_block.mesh.pad_1 = (glr.ent->rim_power > 0.0f) ? glr.ent->rim_power
                                                             : R_PLAYERVIS_RIMLIGHT_POWER_DEFAULT;
        gls.u_block.mesh.pad_2 = glr.ent->rim_floor * (1.0f / 255.0f);
        gls.u_block_dirty = true;
        GL_ExtBits(GLSEXT_PLAYER_RIMLIGHT);
    }

    if (!(state & (GLS_MESH_SHELL | GLS_RIMLIGHT)) &&
        !(glr.ent->flags & RF_BRIGHTSKIN) &&
        (glr.ppl_dlight_bits || GL_Lighting_HasActivePass() || gls.pbr_active)) {
        state |= glr.ppl_bits;
        if (glr.ent->flags & (RF_WEAPONMODEL | RF_DEPTHHACK))
            state &= ~GLS_CLUSTERED_LIGHTS;
    }

    GL_StateBits(state);
    if (gls.pbr_active &&
        !(state & (GLS_MESH_SHELL | GLS_RIMLIGHT)) &&
        !(glr.ent->flags & RF_BRIGHTSKIN)) {
        GL_PBR_BindMaterial((image_t *)skin, 0, 0, 0, m_script);
    }

    if (m_script && m_script->has_tcmod_scroll) {
        gls.u_block.scroll[0] = fmodf(glr.fd.time * m_script->tcmod_scroll[0], 1.0f);
        gls.u_block.scroll[1] = fmodf(glr.fd.time * m_script->tcmod_scroll[1], 1.0f);
        gls.u_block_dirty = true;
    }

    /* Single consolidated UBO upload after color, rimlight, PBR, and scroll updates */
    GL_LoadUniforms();

    const image_t *draw_skin = skin;
    if (m_script && m_script_anim && m_script_anim_count > 0) {
        int aframe = (int)(glr.fd.time * m_script->anim_freq);
        if (aframe < 0)
            aframe = 0;
        draw_skin = m_script_anim[aframe % m_script_anim_count];
    }

    GL_BindTexture(TMU_TEXTURE, draw_skin->texnum);
    if (R_MipStream_IsEnabled() && draw_skin >= &r_images[R_NUM_AUTO_IMG] &&
        draw_skin < &r_images[MAX_RIMAGES] && draw_skin->mip_touch_frame != glr.drawframe) {
        ((image_t *)draw_skin)->mip_touch_frame = glr.drawframe;
        float dist = (glr.ent && (glr.ent->flags & RF_WEAPONMODEL))
                         ? 16.0f
                         : (glr.ent ? Distance(glr.fd.vieworg, glr.ent->origin) : 128.0f);
        R_MipStream_Touch((qhandle_t)(draw_skin - r_images), dist, glr.drawframe);
    }

    if (glow_texnum)
        GL_BindTexture(TMU_GLOWMAP, glow_texnum);

    if (gls.currentva) {
        if (dotshading)
            GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);
        else
            GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_NORMAL);
        gl_backend->tex_coord_pointer((const GLfloat *)tcoords);
    }

    GL_LockArrays(num_verts);

    if (!(m_script && m_script->nodiffuse))
        qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);

    if (single_pass_colorize || single_pass_player_rim)
        GL_ExtBits(GLSEXT_NONE);

    /* KMQuake2 .script detail texture overlay pass on models */
    if (m_script && m_script_detail) {
        glStateBits_t det_bits = (state & ~(GLS_BLEND_MASK | GLS_GLOWMAP_ENABLE |
                                            GLS_DYNAMIC_LIGHT_MASK | GLS_MESH_SHADE |
                                            GLS_BLOOM_MASK)) |
                                 GLS_BLEND_MOD2X | GLS_DEPTHMASK_FALSE;
        GL_StateBits(det_bits);
        GL_BindTexture(TMU_TEXTURE, m_script_detail->texnum);
        uniform_mesh_color(1.0f, 1.0f, 1.0f, draw_color[3]);
        GL_LoadUniforms();
        qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
        uniform_mesh_color(draw_color[0], draw_color[1], draw_color[2], draw_color[3]);
        GL_LoadUniforms();
    }

    /* KMQuake2 / Blendo animated .script glow pass */
    if (use_script_glow_pass && m_script_glow) {
        float wave = Kmq2Script_EvalWave(&m_script->glow_wave, glr.fd.time);
        if (wave > 0.005f) {
            glStateBits_t glow_bits = (state & ~(GLS_BLEND_MASK | GLS_GLOWMAP_ENABLE | GLS_DYNAMIC_LIGHT_MASK | GLS_MESH_SHADE)) |
                                      GLS_BLEND_ADD | GLS_DEPTHMASK_FALSE |
                                      ((state & GLS_BLOOM_GENERATE) ? GLS_BLOOM_SHELL : 0);
            GL_StateBits(glow_bits);
            GL_BindTexture(TMU_TEXTURE, m_script_glow->texnum);
            uniform_mesh_color(wave, wave, wave, draw_color[3]);
            GL_LoadUniforms();
            qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
            uniform_mesh_color(draw_color[0], draw_color[1], draw_color[2], draw_color[3]);
            GL_LoadUniforms();
        }
    }

    /* KMQuake2 / Blendo .script spherical envmap pass */
    if ((m_script && m_script->envmap > 0.0f) || (glr.ent->flags & RF_ENVMAP)) {
        if (gl_static.envmap_seq != r_registration_sequence || !gl_static.envmap_image ||
            (gl_static.envmap_image != R_NOTEXTURE &&
             (!gl_static.envmap_image->name[0] || !gl_static.envmap_image->texnum ||
              gl_static.envmap_image->registration_sequence != r_registration_sequence))) {
            gl_static.envmap_image = IMG_Find("gfx/envmap.tga", IT_SKIN, IF_TURBULENT);
            gl_static.envmap_seq = r_registration_sequence;
        }
        image_t *env_img = gl_static.envmap_image;
        if (env_img && env_img != R_NOTEXTURE) {
            float env_a = (m_script && m_script->envmap > 0.0f) ? m_script->envmap : 0.35f;
            float env_alpha = Q_clipf(env_a * draw_color[3], 0.0f, 1.0f);
            glStateBits_t env_bits = (state & ~(GLS_BLEND_MASK | GLS_GLOWMAP_ENABLE |
                                                GLS_DYNAMIC_LIGHT_MASK | GLS_SCROLL_MASK |
                                                GLS_WARP_ENABLE | GLS_MESH_SHADE)) |
                                     GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE;
            bool use_shader_envmap = gl_static.use_gpu_lerp && gl_static.use_shaders &&
                                     (env_bits & GLS_MESH_MD2);
            if (use_shader_envmap)
                GL_ExtBits(GLSEXT_MESH_ENVMAP);
            GL_StateBits(env_bits);
            GL_BindTexture(TMU_TEXTURE, env_img->texnum);
            uniform_mesh_color(1.0f, 1.0f, 1.0f, env_alpha);
            GL_LoadUniforms();
            qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
            if (use_shader_envmap)
                GL_ExtBits(GLSEXT_NONE);
            uniform_mesh_color(draw_color[0], draw_color[1], draw_color[2], draw_color[3]);
            GL_LoadUniforms();
        }
    }

    if (!single_pass_colorize && (glr.ent->flags & RF_ITEM_COLORIZE)) {
        const float strength = glr.ent->rgba.a * (1.0f / 255.0f);
        if (strength > 0.0f) {
            const float tint_r = glr.ent->rgba.r * (1.0f / 255.0f);
            const float tint_g = glr.ent->rgba.g * (1.0f / 255.0f);
            const float tint_b = glr.ent->rgba.b * (1.0f / 255.0f);
            const float overlay_r = tint_r;
            const float overlay_g = tint_g;
            const float overlay_b = tint_b;
            const float overlay_a = strength * color[3];

            if (overlay_a > 0.0f) {
                glStateBits_t overlay_bits = state;
                overlay_bits &= ~(GLS_BLEND_MASK | GLS_BLOOM_MASK | GLS_DYNAMIC_LIGHT_MASK);
                overlay_bits |= GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE | GLS_ITEM_COLORIZE;

                GL_StateBits(overlay_bits);
                const image_t *draw_skin = skin;
    if (m_script && m_script_anim && m_script_anim_count > 0) {
        int aframe = (int)(glr.fd.time * m_script->anim_freq);
        if (aframe < 0)
            aframe = 0;
        draw_skin = m_script_anim[aframe % m_script_anim_count];
    }

    GL_BindTexture(TMU_TEXTURE, draw_skin->texnum);
    if (R_MipStream_IsEnabled() && draw_skin >= &r_images[R_NUM_AUTO_IMG] &&
        draw_skin < &r_images[MAX_RIMAGES] && draw_skin->mip_touch_frame != glr.drawframe) {
        ((image_t *)draw_skin)->mip_touch_frame = glr.drawframe;
        float dist = (glr.ent && (glr.ent->flags & RF_WEAPONMODEL))
                         ? 16.0f
                         : (glr.ent ? Distance(glr.fd.vieworg, glr.ent->origin) : 128.0f);
        R_MipStream_Touch((qhandle_t)(draw_skin - r_images), dist, glr.drawframe);
    }
                if (overlay_bits & GLS_GLOWMAP_ENABLE)
                    GL_BindTexture(TMU_GLOWMAP, skin->texnum2);

                if (gls.currentva) {
                    if (dotshading)
                        GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_COLOR);
                    else
                        GL_ArrayBits(GLA_VERTEX | GLA_TC | GLA_NORMAL);
                    gl_backend->tex_coord_pointer((const GLfloat *)tcoords);
                }

                uniform_mesh_color(overlay_r, overlay_g, overlay_b, overlay_a);
                GL_LoadUniforms();

                qglDrawElements(GL_TRIANGLES, num_indices, GL_UNSIGNED_SHORT, indices);
            }
        }
    }

    draw_celshading(indices, num_indices);

    if (gl_showtris->integer & SHOWTRIS_MESH)
        GL_DrawOutlines(num_indices, GL_UNSIGNED_SHORT, indices);

    // FIXME: unlock arrays before changing matrix?
    draw_shadow(indices, num_indices);

    GL_UnlockArrays();
}

#if USE_MD5

#if (defined __OPTIMIZE__) && (defined __GNUC__) && !(defined __clang__)
#pragma GCC optimize("O3")
#endif

// for the given vertex, set of weights & skeleton, calculate
// the output vertex (and optionally normal).
static q_forceinline void calc_skel_vert(const md5_vertex_t *vert,
                                         const md5_mesh_t *mesh,
                                         const md5_joint_t *skeleton,
                                         float *restrict out_position,
                                         float *restrict out_normal)
{
    VectorClear(out_position);

    if (out_normal)
        VectorClear(out_normal);

    for (int i = 0; i < vert->count; i++) {
        const md5_weight_t *weight = &mesh->weights[vert->start + i];
        const md5_joint_t *joint = &skeleton[mesh->jointnums[vert->start + i]];

        vec3_t wv;
        VectorRotate(weight->pos, joint->axis, wv);

        VectorMA(joint->pos, joint->scale, wv, wv);
        VectorMA(out_position, weight->bias, wv, out_position);

        if (out_normal) {
            VectorRotate(vert->normal, joint->axis, wv);
            VectorMA(out_normal, weight->bias, wv, out_normal);
        }
    }
}

static void tess_plain_skel(const md5_mesh_t *mesh, const md5_joint_t *skeleton)
{
    for (int i = 0; i < mesh->num_verts; i++)
        calc_skel_vert(&mesh->vertices[i], mesh, skeleton,
                       &tess.vertices[i * MESH_FLAT_VERTEX_SIZE],
                       &tess.vertices[(i * MESH_FLAT_VERTEX_SIZE) + 3]);
}

static void tess_shade_skel(const md5_mesh_t *mesh, const md5_joint_t *skeleton)
{
    vec_t *dst_vert = tess.vertices;

    for (int i = 0; i < mesh->num_verts; i++) {
        vec3_t normal;
        calc_skel_vert(&mesh->vertices[i], mesh, skeleton, dst_vert, normal);

        vec_t d = shadedot(normal);
        dst_vert[3] = color[0] * d;
        dst_vert[4] = color[1] * d;
        dst_vert[5] = color[2] * d;
        dst_vert[6] = color[3];

        dst_vert += MESH_SHADE_VERTEX_SIZE;
    }
}

static void tess_shell_skel(const md5_mesh_t *mesh, const md5_joint_t *skeleton)
{
    for (int i = 0; i < mesh->num_verts; i++) {
        vec3_t position, normal;
        calc_skel_vert(&mesh->vertices[i], mesh, skeleton, position, normal);
        
        VectorMA(position, shellscale, normal,
                 &tess.vertices[i * MESH_FLAT_VERTEX_SIZE]);
        VectorCopy(normal, &tess.vertices[(i * MESH_FLAT_VERTEX_SIZE) + 3]);
    }
}

static void lerp_alias_skeleton(const md5_model_t *model)
{
    unsigned frame_a = oldframenum % model->num_frames;
    unsigned frame_b = newframenum % model->num_frames;
    const md5_joint_t *skel_a = &model->skeleton_frames[frame_a * model->num_joints];
    const md5_joint_t *skel_b = &model->skeleton_frames[frame_b * model->num_joints];
    md5_joint_t *out = temp_skeleton;

    for (int i = 0; i < model->num_joints; i++, skel_a++, skel_b++, out++) {
        out->scale = skel_b->scale;
        LerpVector2(skel_a->pos, skel_b->pos, backlerp, frontlerp, out->pos);
        Quat_SLerp(skel_a->orient, skel_b->orient, backlerp, frontlerp, out->orient);
        Quat_ToAxis(out->orient, out->axis);
    }
}

#if (defined __OPTIMIZE__) && (defined __GNUC__) && !(defined __clang__)
#pragma GCC reset_options
#endif

static void bind_skel_arrays(const md5_mesh_t *mesh)
{
    if (gl_config.caps & QGL_CAP_SHADER_STORAGE) {
        qglBindBufferRange(GL_SHADER_STORAGE_BUFFER, SSBO_WEIGHTS, buffer,
                           (uintptr_t)mesh->weights, mesh->num_weights * sizeof(mesh->weights[0]));
        qglBindBufferRange(GL_SHADER_STORAGE_BUFFER, SSBO_JOINTNUMS, buffer,
                           (uintptr_t)mesh->jointnums, Q_ALIGN(mesh->num_weights, sizeof(uint32_t)));
    } else {
        Q_assert(gl_config.caps & QGL_CAP_BUFFER_TEXTURE);

        gls.u_block.mesh.weight_ofs   = (uintptr_t)mesh->weights / sizeof(mesh->weights[0]);
        gls.u_block.mesh.jointnum_ofs = (uintptr_t)mesh->jointnums;
        gls.u_block_dirty = true;

        GL_ActiveTexture(TMU_SKEL_WEIGHTS);
        qglBindTexture(GL_TEXTURE_BUFFER, gl_static.skeleton_tex[0]);
        qglTexBuffer(GL_TEXTURE_BUFFER, GL_RGBA32F, buffer);

        GL_ActiveTexture(TMU_SKEL_JOINTNUMS);
        qglBindTexture(GL_TEXTURE_BUFFER, gl_static.skeleton_tex[1]);
        qglTexBuffer(GL_TEXTURE_BUFFER, GL_R8UI, buffer);
    }

    uintptr_t base = (uintptr_t)mesh->vertices;
    qglVertexAttribPointer (VERT_ATTR_MESH_TC,   2, GL_FLOAT, GL_FALSE, 0, mesh->tcoords);
    qglVertexAttribPointer (VERT_ATTR_MESH_NORM, 3, GL_FLOAT, GL_FALSE, sizeof(mesh->vertices[0]), VBO_OFS(base));
    qglVertexAttribIPointer(VERT_ATTR_MESH_VERT, 2, GL_UNSIGNED_SHORT,  sizeof(mesh->vertices[0]), VBO_OFS(base + sizeof(vec3_t)));

    GL_ArrayBits(GLA_MESH_LERP | GLA_NORMAL);
}

static void draw_skeleton_mesh(const md5_model_t *model, const md5_mesh_t *mesh, const md5_joint_t *skel, int mesh_index)
{
    if (buffer)
        bind_skel_arrays(mesh);
    else if (glr.ent->flags & RF_SHELL_MASK)
        tess_shell_skel(mesh, skel);
    else if (dotshading)
        tess_shade_skel(mesh, skel);
    else
        tess_plain_skel(mesh, skel);

    draw_alias_mesh(mesh->indices, mesh->num_indices,
                    mesh->tcoords, mesh->num_verts,
                    model->skins, model->num_skins, mesh_index);
}

static void draw_alias_skeleton(const md5_model_t *model)
{
    const md5_joint_t *skel = temp_skeleton;

    if (newframenum == oldframenum)
        skel = &model->skeleton_frames[newframenum % model->num_frames * model->num_joints];
    else
        lerp_alias_skeleton(model);

    if (buffer) {
        static glJoint_t joints[MD5_MAX_JOINTS];

        for (int i = 0; i < model->num_joints; i++) {
            const md5_joint_t *in = &skel[i];
            glJoint_t *out = &joints[i];
            VectorCopy(in->pos, out->pos);
            out->pos[3] = in->scale;
            VectorCopy(in->axis[0], out->axis[0]);
            VectorCopy(in->axis[1], out->axis[1]);
            VectorCopy(in->axis[2], out->axis[2]);
        }

        GL_RingUploadUniform(UBO_SKELETON, gl_static.skeleton_buffer, joints,
                             sizeof(joints[0]) * model->num_joints,
                             sizeof(joints));

        meshbits &= ~GLS_MESH_MD2;
        meshbits |=  GLS_MESH_MD5 | GLS_MESH_LERP;
    }

    for (int i = 0; i < model->num_meshes; i++) {
        if ((i < ENTITY_MAX_SUBOBJ_SKINS && (glr.ent->subobj_hide_mask & BIT(i))) ||
            (i < 16 && (glr.ent->hidden_mesh_mask & (1u << i))))
            continue;
        draw_skeleton_mesh(model, &model->meshes[i], skel, i);
    }
}

#endif  // USE_MD5

// extra ugly. this needs to be done on the client, but to avoid complexity of
// rendering gun model in its own refdef, and to preserve compatibility with
// existing RF_WEAPONMODEL flag, we do it here.
static void setup_weaponmodel(void)
{
    extern cvar_t   *info_hand;
    extern cvar_t   *cl_gunfov;
    extern cvar_t   *cl_adjustfov;
    extern cvar_t   *cl_gun;

    float fov_x = glr.fd.fov_x;
    float fov_y = glr.fd.fov_y;
    float reflect_x = 1.0f;

    if (cl_gunfov && cl_gunfov->value > 0) {
        float gun_fov = Cvar_ClampValue(cl_gunfov, 30, 160);
        Aspect_CalcViewportFov(gun_fov,
                               (float)glr.fd.width,
                               (float)glr.fd.height,
                               cl_adjustfov ? cl_adjustfov->integer : 1,
                               &fov_x, &fov_y);
    }

    if (cl_gun && info_hand &&
        ((info_hand->integer == 1 && cl_gun->integer == 1) || cl_gun->integer == 3)) {
        reflect_x = -1.0f;
        qglFrontFace(GL_CCW);
    }

    GL_Frustum(fov_x, fov_y, reflect_x);
}

static bool test_sphere_sphere(const vec4_t a, const vec4_t b)
{
    const float sd = DistanceSquared(a, b);

    const float r = (a[3] + b[3]) * (a[3] + b[3]);

    return sd <= r;
}

// figure out which lights are going to affect
// the current mesh.
static void setup_lights(void)
{
    glr.ppl_dlight_bits = 0;
    glr.ppl_dlight_receiver_key = 0;

    const bool is_weapon = (glr.ent->flags & (RF_WEAPONMODEL | RF_DEPTHHACK)) != 0;
    if (glr.clustered_lights_active && !is_weapon) {
        glr.ppl_dlight_bits = UINT64_MAX;
        return;
    }

    const bool weapon_receiver =
        (glr.ent->flags & RF_WEAPONMODEL) && glr.ent->owner_entity > 0;
    if (is_weapon) {
        glr.ppl_dlight_receiver_key = GL_DLIGHT_RECEIVER_WEAPON |
            ((uint64_t)(glr.ent->owner_entity > 0 ? glr.ent->owner_entity : 0) &
             GL_DLIGHT_RECEIVER_OWNER_MASK);
    }

    const vec4_t ent_sphere = { glr.ent->origin[0], glr.ent->origin[1], glr.ent->origin[2], m_model->frames[newframenum].radius };
    const int nl = min(glr.fd.num_dlights, (int)MAX_DLIGHTS);

    for (int i = 0; i < nl; i++) {
        const dlight_t *dl = &glr.fd.dlights[i];
        vec3_t center;
        float radius = GL_DlightCullRadius(dl, center);
        if (radius <= 0.0f) {
            c.dlightsEntCulled++;
            continue;
        }

        vec4_t light_sphere = { center[0], center[1], center[2], radius };
        const bool owner_weapon_spot =
            weapon_receiver && dl->light_type == DLIGHT_SPOT &&
            dl->shadow_owner_entity == glr.ent->owner_entity;
        if (!owner_weapon_spot && !test_sphere_sphere(light_sphere, ent_sphere)) {
            c.dlightsEntCulled++;
            continue;
        }

        glr.ppl_dlight_bits |= BIT_ULL(i);
    }
}

void GL_DrawAliasModel(const model_t *model)
{
    glCpuProfileGuard_t cpu =
        GL_ProfileCpuBegin(GL_CPU_PROFILE_ALIAS_MODELS);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("alias model");
    m_model = model;

    const entity_t *ent = glr.ent;
    glCullResult_t cull;
    void (*tessfunc)(const maliasmesh_t *);

    if (glr.fd.extended) {
        newframenum = ent->frame % model->numframes;
        oldframenum = ent->oldframe % model->numframes;
    } else {
        newframenum = ent->frame;
        if (newframenum >= model->numframes) {
            Com_DPrintf("%s: no such frame: %u\n", __func__, newframenum);
            newframenum = 0;
        }

        oldframenum = ent->oldframe;
        if (oldframenum >= model->numframes) {
            Com_DPrintf("%s: no such oldframe: %u\n", __func__, oldframenum);
            oldframenum = 0;
        }
    }

    backlerp = ent->backlerp;
    if (r_lerpmodels && r_lerpmodels->integer == 0)
        backlerp = 0.0f;
    frontlerp = 1.0f - backlerp;

    // optimized case
    if (backlerp == 0)
        oldframenum = newframenum;

    VectorCopy(ent->origin, origin);

    const float ent_radius =
        (model->frames[newframenum].radius * frontlerp +
         model->frames[oldframenum].radius * backlerp) * glr.entscale;
    const bool planar_suppressed = GL_Shadow_SuppressPlanar(origin, ent_radius);

    // Frustum-cull the model BEFORE any GL_LightPointEx / planar-shadow work.
    if (newframenum == oldframenum)
        cull = cull_static_model(model);
    else
        cull = cull_lerped_model(model);

    bool color_ready = false;
    drawshadow = SHADOW_NO;
    if (cull == CULL_OUT) {
        if (planar_suppressed || !gl_shadows->integer ||
            (ent->flags & (RF_WEAPONMODEL | RF_NOSHADOW))) {
            GL_DebugGroupEnd(&debug_group);
            GL_ProfileCpuEnd(&cpu);
            return;
        }
        if (gl_cull_models->integer) {
            float col_margin = max(ent_radius * 4.0f, 128.0f);
            for (int i = 0; i < 4; i++) {
                if (PlaneDiff(origin, &glr.frustumPlanes[i]) < -col_margin) {
                    c.shadowsCulled++;
                    GL_DebugGroupEnd(&debug_group);
                    GL_ProfileCpuEnd(&cpu);
                    return;
                }
            }
        }
        drawshadow = cull_shadow(model, &color_ready);
        if (!drawshadow) {
            GL_DebugGroupEnd(&debug_group);
            GL_ProfileCpuEnd(&cpu);
            return;
        }
        drawshadow = SHADOW_ONLY;   // still need to draw the shadow
    } else if (!planar_suppressed) {
        drawshadow = cull_shadow(model, &color_ready);
    }

    // setup parameters common for all meshes (never double-trace setup_color)
    if (!color_ready)
        setup_color(!planar_suppressed);
    setup_celshading();
    setup_dotshading();
    setup_shadow();

    // setup scale and translate vectors
    setup_frame_scale(model);

    if (ent->flags & RF_SHELL_MASK)
        shellscale = (ent->flags & RF_WEAPONMODEL) ? WEAPONSHELL_SCALE : POWERSUIT_SCALE;

#if USE_MD5
    const bool use_md5_draw = model->skeleton && gl_md5_use->integer &&
        (ent->flags & RF_NO_LOD || gl_md5_distance->value <= 0 ||
         Distance(origin, glr.fd.vieworg) <= gl_md5_distance->value);
#else
    const bool use_md5_draw = false;
#endif
    if (!use_md5_draw && model->md2_deferred)
        MOD_EnsureMD2Loaded((model_t *)model);

    GLuint vb = (!use_md5_draw && model->md2_buffers[0]) ? model->md2_buffers[0] : model->buffers[0];
    GLuint ib = (!use_md5_draw && model->md2_buffers[1]) ? model->md2_buffers[1] : model->buffers[1];
    buffer = vb;
    GL_BindBuffer(GL_ARRAY_BUFFER, vb);
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ib);

    if (gl_static.use_gpu_lerp) {
        Q_assert(buffer);

        GL_BindArrays(VA_NONE);
        tessfunc = bind_alias_arrays;

        meshbits = GLS_MESH_MD2;
        if (oldframenum != newframenum)
            meshbits |= GLS_MESH_LERP;
        if (glr.ent->flags & RF_SHELL_MASK)
            meshbits |= GLS_MESH_SHELL;
        else if (dotshading)
            meshbits |= GLS_MESH_SHADE;
        if ((ent->flags & RF_RIMLIGHT) && !is_integrated_rimlight(ent))
            meshbits |= GLS_RIMLIGHT;

        VectorCopy(oldscale, gls.u_block.mesh.oldscale);
        VectorCopy(newscale, gls.u_block.mesh.newscale);
        VectorCopy(translate, gls.u_block.mesh.translate);
        VectorCopy(shadedir, gls.u_block.mesh.shadedir);
        Vector4Copy(color, gls.u_block.mesh.color);
        gls.u_block.mesh.shellscale = shellscale;
        gls.u_block.mesh.backlerp = backlerp;
        gls.u_block.mesh.frontlerp = frontlerp;
        gls.u_block_dirty = true;
    } else {
        Q_assert(!buffer);

        GL_BindArrays(dotshading ? VA_MESH_SHADE : VA_MESH_FLAT);
        meshbits = 0;

        // select proper tessfunc
        if (ent->flags & RF_SHELL_MASK) {
            tessfunc = newframenum == oldframenum ?
                tess_static_shell : tess_lerped_shell;
        } else if (dotshading) {
            tessfunc = newframenum == oldframenum ?
                tess_static_shade : tess_lerped_shade;
        } else {
            tessfunc = newframenum == oldframenum ?
                tess_static_plain : tess_lerped_plain;
        }
    }

    GL_RotateForEntity();

    if (ent->flags & RF_WEAPONMODEL)
        setup_weaponmodel();
    else if (ent->flags & RF_MIRRORMODEL)
        qglFrontFace((glr.in_reflection_pass && glr.in_reflection_flip_cull) ? GL_CW : GL_CCW);

    if (ent->flags & RF_DEPTHHACK)
        GL_DepthRange(0, 0.25f);

    // set up lights
    if (drawshadow != SHADOW_ONLY)
        setup_lights();

    // draw all the meshes
#if USE_MD5
    if (use_md5_draw)
        draw_alias_skeleton(model->skeleton);
    else
#endif
    for (int i = 0; i < model->nummeshes; i++) {
        if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
            (i < 16 && (ent->hidden_mesh_mask & (1u << i))))
            continue;
        const maliasmesh_t *mesh = &model->meshes[i];
        if (mesh->numindices < 3 || mesh->numverts <= 0)
            continue;
        m_script = Kmq2Script_ForSkin(&mesh->script, ent->skinnum);
        m_script_glow = (m_script && ent->skinnum >= 0 && ent->skinnum < KMQ2_MAX_SCRIPT_SKINS)
            ? mesh->glow_skins[ent->skinnum] : NULL;
        m_script_detail = (m_script && ent->skinnum >= 0 && ent->skinnum < KMQ2_MAX_SCRIPT_SKINS)
            ? mesh->detail_skins[ent->skinnum] : NULL;
        m_script_anim = (m_script && ent->skinnum >= 0 && ent->skinnum < KMQ2_MAX_SCRIPT_SKINS &&
                         mesh->anim_counts[ent->skinnum] > 0)
            ? mesh->anim_skins[ent->skinnum] : NULL;
        m_script_anim_count = m_script_anim ? mesh->anim_counts[ent->skinnum] : 0;
        if (!m_script || !m_script->nodraw) {
            tessfunc(mesh);
            draw_alias_mesh(mesh->indices, mesh->numindices,
                            mesh->tcoords, mesh->numverts,
                            mesh->skins, mesh->numskins, i);
        }
        m_script = NULL;
        m_script_glow = NULL;
        m_script_detail = NULL;
        m_script_anim = NULL;
        m_script_anim_count = 0;
    }

    if (ent->flags & RF_DEPTHHACK)
        GL_DepthRange(0, 1);

    if (ent->flags & RF_WEAPONMODEL) {
        GL_Frustum(glr.fd.fov_x, glr.fd.fov_y, 1.0f);
        qglFrontFace(GL_CW);
    } else if (ent->flags & RF_MIRRORMODEL) {
        qglFrontFace((glr.in_reflection_pass && glr.in_reflection_flip_cull) ? GL_CCW : GL_CW);
    }
    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
}

/*
 * PERF-09: GPU-instanced opaque MD2/MD3 alias batching (r_gl_instancing 1, rollback 0).
 * Consumes a contiguous run of sorted opaque entities sharing model, skin,
 * animation frame pair, and pipeline state, submitting each submesh in one
 * glDrawElementsInstanced() call backed by SSBO_INSTANCE_DATA.
 * Returns the first entity after the consumed run, or NULL if not batchable.
 */
static void resolve_alias_frames(const entity_t *ent, const model_t *model,
                                 unsigned *out_new, unsigned *out_old)
{
    unsigned nf, of;
    if (glr.fd.extended) {
        nf = ent->frame % model->numframes;
        of = ent->oldframe % model->numframes;
    } else {
        nf = (ent->frame < model->numframes) ? ent->frame : 0;
        of = (ent->oldframe < model->numframes) ? ent->oldframe : 0;
    }
    if (ent->backlerp == 0.0f || (r_lerpmodels && r_lerpmodels->integer == 0))
        of = nf;
    *out_new = nf;
    *out_old = of;
}

static bool entity_instancing_eligible(const entity_t *ent, const model_t *model)
{
    if (!ent || !model || model->type != MOD_ALIAS || !model->buffers[0] || !model->buffers[1])
        return false;
    if (model->numframes <= 0 || model->nummeshes <= 0)
        return false;
    if (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL | RF_DEPTHHACK |
                      RF_OUTLINE | RF_OUTLINE_NODEPTH | RF_TRANSLUCENT |
                      RF_TRANS_ADDITIVE | RF_SHELL_MASK | RF_RIMLIGHT |
                      RF_BRIGHTSKIN | RF_ITEM_COLORIZE | RF_ENVMAP |
                      RF_MIRRORMODEL))
        return false;
    if (ent->hidden_mesh_mask || ent->subobj_hide_mask)
        return false;
    for (int k = 0; k < ENTITY_MAX_SUBOBJ_SKINS; k++) {
        if (ent->subobj_skins[k])
            return false;
    }
#if USE_MD5
    if (model->skeleton && gl_md5_use->integer &&
        (ent->flags & RF_NO_LOD || gl_md5_distance->value <= 0 ||
         Distance(ent->origin, glr.fd.vieworg) <= gl_md5_distance->value))
        return false;
#endif
    if (model->md2_deferred)
        return false;
    for (int i = 0; i < model->nummeshes; i++) {
        if (Kmq2Script_ForSkin(&model->meshes[i].script, ent->skinnum))
            return false;
    }
    if (gl_shadows->integer > 0 && !(ent->flags & RF_NOSHADOW)) {
        unsigned nf, of;
        resolve_alias_frames(ent, model, &nf, &of);
        float bl = (r_lerpmodels && r_lerpmodels->integer == 0) ? 0.0f : ent->backlerp;
        float fl = 1.0f - bl;
        float scale = 1.0f;
        for (int k = 0; k < 3; k++) {
            float sc = isfinite(ent->scale[k]) && ent->scale[k] != 0.0f ? fabsf(ent->scale[k]) : 1.0f;
            if (sc > scale)
                scale = sc;
        }
        float rad = (model->frames[nf].radius * fl + model->frames[of].radius * bl) * scale;
        if (!GL_Shadow_SuppressPlanar(ent->origin, rad))
            return false;
    }
    return true;
}

bool GL_TryDrawInstancedAliasRun(entity_t *start_ent, entity_t **out_next)
{
    if (!start_ent || !out_next || !r_gl_instancing || !r_gl_instancing->integer ||
        !gl_static.use_gpu_lerp || !gl_static.use_shaders ||
        !qglDrawElementsInstanced || !qglBindBufferRange ||
        (gl_config.caps & (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED)) !=
            (QGL_CAP_SHADER_STORAGE | QGL_CAP_DRAW_INSTANCED))
        return false;

    if ((gl_showtris->integer & SHOWTRIS_MESH) ||
        gl_celshading->value != 0.0f)
        return false;

    if (start_ent->model <= 0 || (start_ent->model & BIT(31)))
        return false;

    const model_t *model = MOD_ForHandle(start_ent->model);
    if (!entity_instancing_eligible(start_ent, model))
        return false;

    unsigned start_new = 0, start_old = 0;
    resolve_alias_frames(start_ent, model, &start_new, &start_old);
    const bool start_lerp = (start_old != start_new);

    uint32_t run_count = 1;
    entity_t *end_ent = start_ent->next;
    while (end_ent && run_count < 256u) {
        if (end_ent->model != start_ent->model ||
            end_ent->skin != start_ent->skin ||
            end_ent->skinnum != start_ent->skinnum)
            break;
        if (!entity_instancing_eligible(end_ent, model))
            break;
        unsigned nf = 0, of = 0;
        resolve_alias_frames(end_ent, model, &nf, &of);
        if (nf != start_new || of != start_old)
            break;
        run_count++;
        end_ent = end_ent->next;
    }

    if (run_count < 2u)
        return false;

    glCpuProfileGuard_t cpu = GL_ProfileCpuBegin(GL_CPU_PROFILE_ALIAS_MODELS);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("instanced alias models");

    m_model = model;
    newframenum = start_new;
    oldframenum = start_old;
    drawshadow = SHADOW_NO;

    static glMeshInstance_t instances[256];
    uint32_t vis_count = 0;
    uint64_t union_dlight_bits = 0;
    bool any_dotshading = false;

    for (entity_t *ent = start_ent; ent != end_ent; ent = ent->next) {
        glr.ent = ent;
        GL_SetEntityAxis();
        backlerp = (r_lerpmodels && r_lerpmodels->integer == 0) ? 0.0f : ent->backlerp;
        frontlerp = 1.0f - backlerp;
        VectorCopy(ent->origin, origin);

        glCullResult_t cull = start_lerp ? cull_lerped_model(model) : cull_static_model(model);
        if (cull == CULL_OUT)
            continue;

        setup_color(false);
        setup_dotshading();
        setup_frame_scale(model);
        setup_lights();
        union_dlight_bits |= glr.ppl_dlight_bits;
        any_dotshading |= dotshading;

        glMeshInstance_t *inst = &instances[vis_count++];
        GL_RotationMatrix(inst->m_model);
        VectorCopy(oldscale, inst->old_scale);
        inst->old_scale[3] = backlerp;
        VectorCopy(newscale, inst->new_scale);
        inst->new_scale[3] = frontlerp;
        VectorCopy(translate, inst->translate);
        inst->translate[3] = 0.0f;
        VectorCopy(shadedir, inst->shadedir);
        inst->shadedir[3] = 0.0f;
        Vector4Copy(color, inst->color);
    }

    if (vis_count == 0) {
        GL_DebugGroupEnd(&debug_group);
        GL_ProfileCpuEnd(&cpu);
        *out_next = end_ent;
        return true;
    }

    const size_t bytes = (size_t)vis_count * sizeof(glMeshInstance_t);
    GLuint inst_ssbo = 0;
    GLintptr inst_offset = 0;
    if (!GL_AllocInstanceSsbo(instances, bytes, &inst_ssbo, &inst_offset)) {
        GL_DebugGroupEnd(&debug_group);
        GL_ProfileCpuEnd(&cpu);
        return false;
    }
    qglBindBufferRange(GL_SHADER_STORAGE_BUFFER, SSBO_INSTANCE_DATA, inst_ssbo,
                       inst_offset, (GLsizeiptr)bytes);

    glr.ent = start_ent;
    glr.ppl_dlight_bits = union_dlight_bits;
    glr.ppl_dlight_receiver_key = 0;

    GLuint inst_vb = model->md2_buffers[0] ? model->md2_buffers[0] : model->buffers[0];
    GLuint inst_ib = model->md2_buffers[1] ? model->md2_buffers[1] : model->buffers[1];
    buffer = inst_vb;
    GL_BindBuffer(GL_ARRAY_BUFFER, inst_vb);
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, inst_ib);
    GL_BindArrays(VA_NONE);
    GL_LoadMatrix(gl_identity, glr.viewmatrix);
    GL_LoadUniforms();
    GL_LoadLights();

    meshbits = GLS_MESH_MD2;
    if (start_lerp)
        meshbits |= GLS_MESH_LERP;
    if (any_dotshading)
        meshbits |= GLS_MESH_SHADE;

    GL_ExtBits(GLSEXT_INSTANCED_MESH);
    for (int i = 0; i < model->nummeshes; i++) {
        const maliasmesh_t *mesh = &model->meshes[i];
        const image_t *skin = skin_for_mesh(mesh->skins, mesh->numskins, i);
        glStateBits_t state = GLS_INTENSITY_ENABLE | glr.fog_bits | meshbits;
        if ((Com_GameIsAnachronox() || Com_GameUsesQ1Runtime()) && skin && (skin->flags & IF_TRANSPARENT) &&
            !(state & (GLS_BLEND_ADD | GLS_BLEND_BLEND))) {
            state |= GLS_ALPHATEST_ENABLE;
            if (Com_GameIsAnachronox())
                state |= GLS_CULL_DISABLE;
        }
        if (skin->texnum2)
            state |= GLS_GLOWMAP_ENABLE;
        if (glr.framebuffer_bound && !glr.in_reflection_pass && gl_bloom->integer && gl_static.postfx_bloom_mrt)
            state |= GLS_BLOOM_GENERATE;
        if (union_dlight_bits || GL_Lighting_HasActivePass() || gls.pbr_active)
            state |= glr.ppl_bits;

        bind_alias_arrays(mesh);
        GL_StateBits(state);
        const image_t *draw_skin = skin;

        GL_BindTexture(TMU_TEXTURE, draw_skin->texnum);
        if (R_MipStream_IsEnabled() && draw_skin >= &r_images[R_NUM_AUTO_IMG] &&
            draw_skin < &r_images[MAX_RIMAGES] && draw_skin->mip_touch_frame != glr.drawframe) {
            ((image_t *)draw_skin)->mip_touch_frame = glr.drawframe;
            float dist = (glr.ent && (glr.ent->flags & RF_WEAPONMODEL))
                             ? 16.0f
                             : (glr.ent ? Distance(glr.fd.vieworg, glr.ent->origin) : 128.0f);
            R_MipStream_Touch((qhandle_t)(draw_skin - r_images), dist, glr.drawframe);
        }
        if (skin->texnum2)
            GL_BindTexture(TMU_GLOWMAP, skin->texnum2);
        if (gls.pbr_active) {
            GL_PBR_BindMaterial((image_t *)skin, 0, 0, 0, NULL);
            if (gls.u_block_dirty)
                GL_LoadUniforms();
        }

        qglDrawElementsInstanced(GL_TRIANGLES, mesh->numindices,
                                 GL_UNSIGNED_SHORT, mesh->indices,
                                 (GLsizei)vis_count);
        c.trisDrawn += (mesh->numindices / 3) * (int)vis_count;
        c.batchesDrawn++;
    }
    GL_ExtBits(GLSEXT_NONE);

    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
    *out_next = end_ent;
    return true;
}

#if USE_MD5
typedef struct {
    const md5_model_t *skel_model;
    int                newframenum;
    int                oldframenum;
    float              backlerp;
    bool               valid;
} gl_outline_skel_cache_t;
#endif

static void draw_outline_entity_pass(const entity_t *ent, bool is_shell,
                                     float alpha_scale,
                                     float inv_vp2_x, float inv_vp2_y,
                                     glStateBits_t base_state
#if USE_MD5
                                     , gl_outline_skel_cache_t *skel_cache
#endif
                                     )
{
    if (!ent || ent->model <= 0 || (ent->model & BIT(31)))
        return;

    const model_t *model = MOD_ForHandle(ent->model);
    if (!model || model->type != MOD_ALIAS || model->numframes <= 0)
        return;

    glr.ent = (entity_t *)ent;
    GL_SetEntityAxis();

    if (glr.fd.extended) {
        newframenum = ent->frame % model->numframes;
        oldframenum = ent->oldframe % model->numframes;
    } else {
        newframenum = (ent->frame < model->numframes) ? ent->frame : 0;
        oldframenum = (ent->oldframe < model->numframes) ? ent->oldframe : 0;
    }

    backlerp = ent->backlerp;
    if (r_lerpmodels && r_lerpmodels->integer == 0)
        backlerp = 0.0f;
    frontlerp = 1.0f - backlerp;
    if (backlerp == 0.0f)
        oldframenum = newframenum;

    VectorCopy(ent->origin, origin);

    glCullResult_t cull = (newframenum == oldframenum)
        ? cull_static_model(model)
        : cull_lerped_model(model);
    if (cull == CULL_OUT)
        return;

    color_t oc = ent->highlight_rgba.u32 ? ent->highlight_rgba
               : (ent->rgba.u32 ? ent->rgba : COLOR_RED);
    const float ol_r = oc.r * (1.0f / 255.0f);
    const float ol_g = oc.g * (1.0f / 255.0f);
    const float ol_b = oc.b * (1.0f / 255.0f);
    const float ol_a = Q_clipf((oc.a * (1.0f / 255.0f)) * alpha_scale, 0.0f, 1.0f);
    if (is_shell && ol_a <= 0.001f)
        return;

    float width_px = (ent->outline_width > 0.0f) ? ent->outline_width : R_PLAYERVIS_OUTLINE_WIDTH_DEFAULT;
    width_px = Q_clipf(width_px, R_PLAYERVIS_OUTLINE_WIDTH_MIN, R_PLAYERVIS_OUTLINE_WIDTH_MAX);
    const float dist_fade = (ent->outline_flags & R_ENTITY_OUTLINE_FLAG_DIST_FADE) ? 1.0f : 0.0f;

    m_model = model;
    setup_frame_scale(model);
    GL_RotateForEntity();

    if (ent->flags & RF_DEPTHHACK)
        GL_DepthRange(0, 0.25f);

#if USE_MD5
    const bool use_md5 = model->skeleton && gl_md5_use->integer &&
        (ent->flags & RF_NO_LOD || gl_md5_distance->value <= 0 ||
         Distance(origin, glr.fd.vieworg) <= gl_md5_distance->value);
#else
    const bool use_md5 = false;
#endif
    if (!use_md5 && model->md2_deferred)
        MOD_EnsureMD2Loaded((model_t *)model);

    GLuint ol_vb = (!use_md5 && model->md2_buffers[0]) ? model->md2_buffers[0] : model->buffers[0];
    GLuint ol_ib = (!use_md5 && model->md2_buffers[1]) ? model->md2_buffers[1] : model->buffers[1];
    buffer = ol_vb;
    GL_BindBuffer(GL_ARRAY_BUFFER, ol_vb);
    GL_BindBuffer(GL_ELEMENT_ARRAY_BUFFER, ol_ib);
    GL_BindTexture(TMU_TEXTURE, TEXNUM_WHITE);

    const bool use_gpu = gl_static.use_gpu_lerp && gl_static.use_shaders && buffer;

    if (use_gpu) {
        GL_BindArrays(VA_NONE);
        VectorCopy(oldscale, gls.u_block.mesh.oldscale);
        VectorCopy(newscale, gls.u_block.mesh.newscale);
        VectorCopy(translate, gls.u_block.mesh.translate);
        gls.u_block.mesh.shellscale = 0.0f;
        gls.u_block.mesh.backlerp = backlerp;
        gls.u_block.mesh.frontlerp = frontlerp;
        if (is_shell) {
            Vector4Set(gls.u_block.mesh.color, ol_r, ol_g, ol_b, ol_a);
            gls.u_block.mesh.pad_0[0] = width_px;
            gls.u_block.mesh.pad_0[1] = dist_fade;
            gls.u_block.mesh.pad_0[2] = inv_vp2_x;
            gls.u_block.mesh.pad_0[3] = inv_vp2_y;
        } else {
            Vector4Set(gls.u_block.mesh.color, 0.0f, 0.0f, 0.0f, 0.0f);
        }
        gls.u_block_dirty = true;
        GL_LoadMatrix(glr.entmatrix, glr.viewmatrix);

#if USE_MD5
        if (use_md5) {
            const md5_model_t *skel_model = model->skeleton;
            const bool cache_hit = skel_cache && skel_cache->valid &&
                                   skel_cache->skel_model == skel_model &&
                                   skel_cache->newframenum == newframenum &&
                                   skel_cache->oldframenum == oldframenum &&
                                   skel_cache->backlerp == backlerp;
            if (!cache_hit) {
                const md5_joint_t *skel = temp_skeleton;
                if (newframenum == oldframenum)
                    skel = &skel_model->skeleton_frames[(newframenum % skel_model->num_frames) * skel_model->num_joints];
                else
                    lerp_alias_skeleton(skel_model);

                static glJoint_t joints[MD5_MAX_JOINTS];
                for (int j = 0; j < skel_model->num_joints; j++) {
                    const md5_joint_t *in = &skel[j];
                    glJoint_t *out = &joints[j];
                    VectorCopy(in->pos, out->pos);
                    out->pos[3] = in->scale;
                    VectorCopy(in->axis[0], out->axis[0]);
                    out->axis[0][3] = 0.0f;
                    VectorCopy(in->axis[1], out->axis[1]);
                    out->axis[1][3] = 0.0f;
                    VectorCopy(in->axis[2], out->axis[2]);
                    out->axis[2][3] = 0.0f;
                }
                GL_RingUploadUniform(UBO_SKELETON, gl_static.skeleton_buffer, joints,
                                     sizeof(joints[0]) * skel_model->num_joints,
                                     sizeof(joints));
                if (skel_cache) {
                    skel_cache->skel_model = skel_model;
                    skel_cache->newframenum = newframenum;
                    skel_cache->oldframenum = oldframenum;
                    skel_cache->backlerp = backlerp;
                    skel_cache->valid = true;
                }
            }

            GL_ExtBits(is_shell ? GLSEXT_PLAYER_OUTLINE : GLSEXT_NONE);
            GL_StateBits(base_state | GLS_MESH_MD5 | GLS_MESH_LERP);
            for (int i = 0; i < skel_model->num_meshes; i++) {
                if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
                    (i < 16 && (ent->hidden_mesh_mask & (1u << i))))
                    continue;
                const md5_mesh_t *mesh = &skel_model->meshes[i];
                if (mesh->num_indices < 3 || mesh->num_verts <= 0)
                    continue;
                bind_skel_arrays(mesh);
                GL_LoadUniforms();
                qglDrawElements(GL_TRIANGLES, mesh->num_indices, GL_UNSIGNED_SHORT, mesh->indices);
                c.trisDrawn += mesh->num_indices / 3;
            }
            GL_ExtBits(GLSEXT_NONE);
        } else
#endif
        {
            glStateBits_t m_bits = GLS_MESH_MD2;
            if (oldframenum != newframenum)
                m_bits |= GLS_MESH_LERP;
            GL_ExtBits(is_shell ? GLSEXT_PLAYER_OUTLINE : GLSEXT_NONE);
            GL_StateBits(base_state | m_bits);
            GL_LoadUniforms();
            for (int i = 0; i < model->nummeshes; i++) {
                if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
                    (i < 16 && (ent->hidden_mesh_mask & (1u << i))))
                    continue;
                const maliasmesh_t *mesh = &model->meshes[i];
                if (mesh->numindices < 3 || mesh->numverts <= 0)
                    continue;
                const kmq2_skin_script_t *sc = Kmq2Script_ForSkin(&mesh->script, ent->skinnum);
                if (sc && sc->nodraw)
                    continue;
                bind_alias_arrays(mesh);
                qglDrawElements(GL_TRIANGLES, mesh->numindices, GL_UNSIGNED_SHORT, mesh->indices);
                c.trisDrawn += mesh->numindices / 3;
            }
            GL_ExtBits(GLSEXT_NONE);
        }
    } else {
        /* Legacy CPU tessellation fallback for non-VBO / fixed-function paths. */
        GL_BindArrays(VA_MESH_FLAT);
        if (is_shell) {
            mat4_t om;
            build_outline_matrix(om, outline_scale_for_width(width_px));
            GL_LoadMatrix(om, glr.viewmatrix);
            uniform_mesh_color(ol_r, ol_g, ol_b, ol_a);
        } else {
            GL_LoadMatrix(glr.entmatrix, glr.viewmatrix);
            uniform_mesh_color(0.0f, 0.0f, 0.0f, 0.0f);
        }
        GL_StateBits(base_state);
        GL_LoadUniforms();
        GL_ArrayBits(GLA_VERTEX | GLA_TC);

#if USE_MD5
        if (use_md5) {
            const md5_model_t *skel_model = model->skeleton;
            const md5_joint_t *skel = temp_skeleton;
            if (newframenum == oldframenum)
                skel = &skel_model->skeleton_frames[(newframenum % skel_model->num_frames) * skel_model->num_joints];
            else
                lerp_alias_skeleton(skel_model);
            for (int i = 0; i < skel_model->num_meshes; i++) {
                if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
                    (i < 16 && (ent->hidden_mesh_mask & (1u << i))))
                    continue;
                const md5_mesh_t *mesh = &skel_model->meshes[i];
                if (mesh->num_indices < 3 || mesh->num_verts <= 0)
                    continue;
                tess_plain_skel(mesh, skel);
                gl_backend->tex_coord_pointer((const GLfloat *)mesh->tcoords);
                GL_LockArrays(mesh->num_verts);
                qglDrawElements(GL_TRIANGLES, mesh->num_indices, GL_UNSIGNED_SHORT, mesh->indices);
                GL_UnlockArrays();
                c.trisDrawn += mesh->num_indices / 3;
            }
        } else
#endif
        {
            for (int i = 0; i < model->nummeshes; i++) {
                if ((i < ENTITY_MAX_SUBOBJ_SKINS && (ent->subobj_hide_mask & BIT(i))) ||
                    (i < 16 && (ent->hidden_mesh_mask & (1u << i))))
                    continue;
                const maliasmesh_t *mesh = &model->meshes[i];
                if (mesh->numindices < 3 || mesh->numverts <= 0)
                    continue;
                const kmq2_skin_script_t *sc = Kmq2Script_ForSkin(&mesh->script, ent->skinnum);
                if (sc && sc->nodraw)
                    continue;
                if (newframenum == oldframenum)
                    tess_static_plain(mesh);
                else
                    tess_lerped_plain(mesh);
                gl_backend->tex_coord_pointer((const GLfloat *)mesh->tcoords);
                GL_LockArrays(mesh->numverts);
                qglDrawElements(GL_TRIANGLES, mesh->numindices, GL_UNSIGNED_SHORT, mesh->indices);
                GL_UnlockArrays();
                c.trisDrawn += mesh->numindices / 3;
            }
        }
    }

    if (ent->flags & RF_DEPTHHACK)
        GL_DepthRange(0, 1);
}

void GL_DrawPlayerOutlines(void)
{
    if (!gl_config.stencilbits || glr.in_reflection_pass || !glr.ents.opaque)
        return;

    bool has_los = false;
    bool has_xray = false;
    bool has_xray_occ = false;
    for (entity_t *ent = glr.ents.opaque; ent; ent = ent->next) {
        if (!(ent->flags & RF_OUTLINE) || (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL)))
            continue;
        if (ent->model <= 0 || (ent->model & BIT(31)))
            continue;
        if (ent->flags & RF_OUTLINE_NODEPTH) {
            has_xray = true;
            if (ent->outline_occluded_alpha > 0)
                has_xray_occ = true;
        } else {
            has_los = true;
        }
    }

    if (!has_los && !has_xray)
        return;

    glCpuProfileGuard_t cpu = GL_ProfileCpuBegin(GL_CPU_PROFILE_ALIAS_MODELS);
    glDebugGroup_t debug_group = GL_DebugGroupBegin("player outlines");

    /* Guarantee clean stencil on the very first frame before GL_Setup3D has
     * started including GL_STENCIL_BUFFER_BIT in its per-frame clear. */
    if (!(gl_static.stencil_buffer_bit & GL_STENCIL_BUFFER_BIT)) {
        qglStencilMask(0xff);
        qglClearStencil(0);
        qglClear(GL_STENCIL_BUFFER_BIT);
        gl_static.stencil_buffer_bit |= GL_STENCIL_BUFFER_BIT;
    }

    entity_t *saved_ent = glr.ent;
    const model_t *saved_model = m_model;
    const float vp_w = (float)max(glr.framebuffer_bound ? glr.render_width : glr.fd.width, 1);
    const float vp_h = (float)max(glr.framebuffer_bound ? glr.render_height : glr.fd.height, 1);
    const float inv_vp2_x = 2.0f / vp_w;
    const float inv_vp2_y = 2.0f / vp_h;
    const GLuint los_bit = R_PLAYERVIS_STENCIL_LOS_BIT;
    const GLuint xray_bit = R_PLAYERVIS_STENCIL_XRAY_BIT;
    const GLuint both_bits = los_bit | xray_bit;
#if USE_MD5
    gl_outline_skel_cache_t skel_cache = { 0 };
#define OUTLINE_SKEL_ARG , &skel_cache
#else
#define OUTLINE_SKEL_ARG
#endif

    qglEnable(GL_STENCIL_TEST);

    /* Stage 1: LOS silhouette mask for all outlined players & linked attachments.
     * Writes both LOS and XRAY bits at LEQUAL depth so bodies never self-outline
     * and visible enemies always win over behind-wall teammate x-ray. */
    qglColorMask(0, 0, 0, 0);
    qglDepthFunc(GL_LEQUAL);
    qglStencilMask(both_bits);
    qglStencilFunc(GL_ALWAYS, (GLint)both_bits, 0xff);
    qglStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
    for (entity_t *ent = glr.ents.opaque; ent; ent = ent->next) {
        if (!(ent->flags & RF_OUTLINE) || (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL)))
            continue;
        draw_outline_entity_pass(ent, false, 1.0f, inv_vp2_x, inv_vp2_y,
                                 GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE OUTLINE_SKEL_ARG);
    }

    /* Stage 2: Line-of-sight outline shell (enemies / non-xray targets).
     * Tests LOS bit == 0 and replaces both LOS & XRAY bits so overlapping shell
     * triangles never double-blend and visible enemy outlines win over x-ray. */
    if (has_los) {
        qglColorMask(1, 1, 1, 1);
        qglDepthFunc(GL_LEQUAL);
        qglStencilMask(both_bits);
        qglStencilFunc(GL_NOTEQUAL, (GLint)both_bits, los_bit);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        for (entity_t *ent = glr.ents.opaque; ent; ent = ent->next) {
            if (!(ent->flags & RF_OUTLINE) || (ent->flags & (RF_OUTLINE_NODEPTH | RF_VIEWERMODEL | RF_WEAPONMODEL)))
                continue;
            draw_outline_entity_pass(ent, true, 1.0f, inv_vp2_x, inv_vp2_y,
                                     GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE |
                                     GLS_CULL_DISABLE | glr.fog_bits OUTLINE_SKEL_ARG);
        }
    }

    if (has_xray) {
        /* Stage 3: Unconditional through-wall silhouette mask for x-ray players. */
        qglColorMask(0, 0, 0, 0);
        qglStencilMask(xray_bit);
        qglStencilFunc(GL_ALWAYS, (GLint)xray_bit, 0xff);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        for (entity_t *ent = glr.ents.opaque; ent; ent = ent->next) {
            if ((ent->flags & (RF_OUTLINE | RF_OUTLINE_NODEPTH)) != (RF_OUTLINE | RF_OUTLINE_NODEPTH) ||
                (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL)))
                continue;
            draw_outline_entity_pass(ent, false, 1.0f, inv_vp2_x, inv_vp2_y,
                                     GLS_DEPTHMASK_FALSE | GLS_DEPTHTEST_DISABLE | GLS_CULL_DISABLE OUTLINE_SKEL_ARG);
        }

        /* Stage 4: X-ray visible segments (LEQUAL) at full configured alpha. */
        qglColorMask(1, 1, 1, 1);
        qglDepthFunc(GL_LEQUAL);
        qglStencilMask(xray_bit);
        qglStencilFunc(GL_NOTEQUAL, (GLint)xray_bit, xray_bit);
        qglStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
        for (entity_t *ent = glr.ents.opaque; ent; ent = ent->next) {
            if ((ent->flags & (RF_OUTLINE | RF_OUTLINE_NODEPTH)) != (RF_OUTLINE | RF_OUTLINE_NODEPTH) ||
                (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL)))
                continue;
            draw_outline_entity_pass(ent, true, 1.0f, inv_vp2_x, inv_vp2_y,
                                     GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE OUTLINE_SKEL_ARG);
        }

        /* Stage 5: X-ray occluded segments behind geometry (GREATER) at dimmed alpha. */
        if (has_xray_occ) {
            qglDepthFunc(GL_GREATER);
            qglStencilMask(xray_bit);
            qglStencilFunc(GL_NOTEQUAL, (GLint)xray_bit, xray_bit);
            qglStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE);
            for (entity_t *ent = glr.ents.opaque; ent; ent = ent->next) {
                if ((ent->flags & (RF_OUTLINE | RF_OUTLINE_NODEPTH)) != (RF_OUTLINE | RF_OUTLINE_NODEPTH) ||
                    (ent->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL)) ||
                    ent->outline_occluded_alpha == 0)
                    continue;
                draw_outline_entity_pass(ent, true,
                                         ent->outline_occluded_alpha * (1.0f / 255.0f),
                                         inv_vp2_x, inv_vp2_y,
                                         GLS_BLEND_BLEND | GLS_DEPTHMASK_FALSE | GLS_CULL_DISABLE OUTLINE_SKEL_ARG);
            }
        }
    }
#undef OUTLINE_SKEL_ARG

    qglDepthFunc(GL_LEQUAL);
    qglColorMask(1, 1, 1, 1);
    qglStencilMask(0xff);
    qglDisable(GL_STENCIL_TEST);
    GL_ExtBits(GLSEXT_NONE);
    GL_StateBits(GLS_DEFAULT);

    glr.ent = saved_ent;
    m_model = saved_model;
    GL_DebugGroupEnd(&debug_group);
    GL_ProfileCpuEnd(&cpu);
}
