/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "renderer/light_cluster.h"

#include <math.h>
#include <string.h>

void R_BuildLightClusterUniform(const refdef_t *fd,
                                float znear, float zfar,
                                float vp_x, float vp_y,
                                float vp_w, float vp_h,
                                float reflect_x,
                                bool y_flip_vulkan,
                                bool enabled,
                                renderer_light_cluster_uniform_t *out)
{
    if (!out) {
        return;
    }

    memset(out, 0, sizeof(*out));
    if (!fd) {
        return;
    }

    vec3_t view_axis[3];
    AnglesToAxis(fd->viewangles, view_axis);

    const float fov_x = Q_clipf(fd->fov_x, 1.0f, 179.0f);
    const float fov_y = Q_clipf(fd->fov_y, 1.0f, 179.0f);
    const float tan_x = tanf(fov_x * (M_PIf / 360.0f));
    const float tan_y = tanf(fov_y * (M_PIf / 360.0f));
    const float rsign = reflect_x < 0.0f ? 1.0f : -1.0f;

    out->view_right[0] = rsign * view_axis[1][0];
    out->view_right[1] = rsign * view_axis[1][1];
    out->view_right[2] = rsign * view_axis[1][2];
    out->view_right[3] = tan_x;

    out->view_up[0] = view_axis[2][0];
    out->view_up[1] = view_axis[2][1];
    out->view_up[2] = view_axis[2][2];
    out->view_up[3] = tan_y;

    out->view_forward[0] = view_axis[0][0];
    out->view_forward[1] = view_axis[0][1];
    out->view_forward[2] = view_axis[0][2];
    out->view_forward[3] = y_flip_vulkan ? 1.0f : 0.0f;

    out->view_origin[0] = fd->vieworg[0];
    out->view_origin[1] = fd->vieworg[1];
    out->view_origin[2] = fd->vieworg[2];
    out->view_origin[3] = enabled ? 1.0f : 0.0f;

    const float safe_w = vp_w > 1.0f ? vp_w : 1.0f;
    const float safe_h = vp_h > 1.0f ? vp_h : 1.0f;
    out->viewport[0] = vp_x;
    out->viewport[1] = vp_y;
    out->viewport[2] = 1.0f / safe_w;
    out->viewport[3] = 1.0f / safe_h;

    const float safe_near = znear > 1.0f ? znear : 1.0f;
    float safe_far = zfar > 4096.0f ? zfar : 4096.0f;
    if (safe_far < safe_near * 2.0f) {
        safe_far = safe_near * 2.0f;
    }
    const float log_ratio = log2f(safe_far / safe_near);
    const float log_scale = (float)R_LIGHT_CLUSTER_Z / max(log_ratio, 1e-4f);
    const float log_bias = -log2f(safe_near) * log_scale;

    out->depth_params[0] = safe_near;
    out->depth_params[1] = safe_far;
    out->depth_params[2] = log_scale;
    out->depth_params[3] = log_bias;
}

int R_BuildStressDlights(const refdef_t *fd, int stress_target,
                         dlight_t *out_dlights, int max_dlights)
{
    if (!fd || !out_dlights || max_dlights <= 0) {
        return 0;
    }

    int count = 0;
    if (fd->dlights && fd->num_dlights > 0) {
        count = min(fd->num_dlights, max_dlights);
        memcpy(out_dlights, fd->dlights, (size_t)count * sizeof(*out_dlights));
    }

    const int target = Q_clip(stress_target, 0, max_dlights);
    if (target <= count) {
        return count;
    }

    static const float palette[6][3] = {
        { 1.00f, 0.55f, 0.25f },
        { 0.35f, 0.75f, 1.00f },
        { 0.95f, 0.85f, 0.35f },
        { 0.45f, 1.00f, 0.55f },
        { 1.00f, 0.40f, 0.65f },
        { 0.65f, 0.55f, 1.00f },
    };

    vec3_t view_axis[3];
    AnglesToAxis(fd->viewangles, view_axis);
    vec3_t right_axis;
    VectorNegate(view_axis[1], right_axis);

    for (int i = count; i < target; i++) {
        dlight_t *dl = &out_dlights[i];
        memset(dl, 0, sizeof(*dl));

        const int ring = i % 8;
        const int depth_band = i / 8;
        const float forward_dist = 96.0f + (float)depth_band * 80.0f +
                                   (float)(ring & 1) * 32.0f;
        const float lateral_frac = ((float)ring / 7.0f - 0.5f) * 1.5f;
        const float vertical_frac =
            ((float)((i * 5 + 3) % 7) / 6.0f - 0.5f) * 1.0f;
        const float right_off = lateral_frac * forward_dist;
        const float up_off = vertical_frac * forward_dist * 0.6f;

        VectorMA(fd->vieworg, forward_dist, view_axis[0], dl->origin);
        VectorMA(dl->origin, right_off, right_axis, dl->origin);
        VectorMA(dl->origin, up_off, view_axis[2], dl->origin);

        const float *col = palette[i % 6];
        VectorCopy(col, dl->color);
        dl->radius = 96.0f + (float)(i % 4) * 24.0f;
        dl->intensity = 0.85f;
        dl->light_type = DLIGHT_SPHERE;
    }

    return target;
}

typedef struct {
    float z_min[R_LIGHT_CLUSTER_Z];
    float z_max[R_LIGHT_CLUSTER_Z];
    float y_min[R_LIGHT_CLUSTER_Z][R_LIGHT_CLUSTER_Y];
    float y_max[R_LIGHT_CLUSTER_Z][R_LIGHT_CLUSTER_Y];
    float x_min[R_LIGHT_CLUSTER_Z][R_LIGHT_CLUSTER_X];
    float x_max[R_LIGHT_CLUSTER_Z][R_LIGHT_CLUSTER_X];
} r_cluster_bounds_t;

static void r_light_cluster_build_bounds(const renderer_light_cluster_uniform_t *u,
                                         r_cluster_bounds_t *b)
{
    const float z_near = u->depth_params[0];
    const float z_far = u->depth_params[1];
    const float ratio = z_far / max(z_near, 1e-4f);
    const float tan_x = u->view_right[3];
    const float tan_y = u->view_up[3];
    const bool y_flip = u->view_forward[3] > 0.5f;

    float z_planes[R_LIGHT_CLUSTER_Z + 1];
    z_planes[0] = 0.0f;
    for (uint32_t tz = 1u; tz < R_LIGHT_CLUSTER_Z; tz++) {
        z_planes[tz] = z_near * powf(ratio, (float)tz / (float)R_LIGHT_CLUSTER_Z);
    }
    z_planes[R_LIGHT_CLUSTER_Z] = max(z_far * 4.0f, 65536.0f);

    float ndc_y0[R_LIGHT_CLUSTER_Y], ndc_y1[R_LIGHT_CLUSTER_Y];
    for (uint32_t ty = 0; ty < R_LIGHT_CLUSTER_Y; ty++) {
        if (y_flip) {
            ndc_y0[ty] = (1.0f - ((float)(ty + 1u) / (float)R_LIGHT_CLUSTER_Y) * 2.0f) * tan_y;
            ndc_y1[ty] = (1.0f - ((float)ty / (float)R_LIGHT_CLUSTER_Y) * 2.0f) * tan_y;
        } else {
            ndc_y0[ty] = (((float)ty / (float)R_LIGHT_CLUSTER_Y) * 2.0f - 1.0f) * tan_y;
            ndc_y1[ty] = (((float)(ty + 1u) / (float)R_LIGHT_CLUSTER_Y) * 2.0f - 1.0f) * tan_y;
        }
    }

    float ndc_x0[R_LIGHT_CLUSTER_X], ndc_x1[R_LIGHT_CLUSTER_X];
    for (uint32_t tx = 0; tx < R_LIGHT_CLUSTER_X; tx++) {
        ndc_x0[tx] = (((float)tx / (float)R_LIGHT_CLUSTER_X) * 2.0f - 1.0f) * tan_x;
        ndc_x1[tx] = (((float)(tx + 1u) / (float)R_LIGHT_CLUSTER_X) * 2.0f - 1.0f) * tan_x;
    }

    for (uint32_t tz = 0; tz < R_LIGHT_CLUSTER_Z; tz++) {
        const float d_min = z_planes[tz];
        const float d_max = z_planes[tz + 1u];
        b->z_min[tz] = d_min - 1.0f;
        b->z_max[tz] = d_max + 1.0f;
        for (uint32_t ty = 0; ty < R_LIGHT_CLUSTER_Y; ty++) {
            const float y0_near = ndc_y0[ty] * d_min;
            const float y0_far = ndc_y0[ty] * d_max;
            const float y1_near = ndc_y1[ty] * d_min;
            const float y1_far = ndc_y1[ty] * d_max;
            b->y_min[tz][ty] = min(y0_near, y0_far) - 1.0f;
            b->y_max[tz][ty] = max(y1_near, y1_far) + 1.0f;
        }
        for (uint32_t tx = 0; tx < R_LIGHT_CLUSTER_X; tx++) {
            const float x0_near = ndc_x0[tx] * d_min;
            const float x0_far = ndc_x0[tx] * d_max;
            const float x1_near = ndc_x1[tx] * d_min;
            const float x1_far = ndc_x1[tx] * d_max;
            b->x_min[tz][tx] = min(x0_near, x0_far) - 1.0f;
            b->x_max[tz][tx] = max(x1_near, x1_far) + 1.0f;
        }
    }
}

void R_LightClusterComputeCpu(const renderer_light_cluster_uniform_t *u,
                              const float (*light_pos_radius)[4],
                              int num_lights,
                              uint32_t out_masks[R_LIGHT_CLUSTER_COUNT][2])
{
    if (!u || !out_masks) {
        return;
    }

    memset(out_masks, 0, R_LIGHT_CLUSTER_BUFFER_BYTES);
    const int count = Q_clip(num_lights, 0, MAX_DLIGHTS);
    if (count <= 0 || !light_pos_radius) {
        return;
    }

    r_cluster_bounds_t bounds;
    r_light_cluster_build_bounds(u, &bounds);

    for (int i = 0; i < count; i++) {
        const float r = light_pos_radius[i][3];
        if (!isfinite(r) || r <= 0.0f) {
            continue;
        }
        vec3_t delta;
        VectorSubtract(light_pos_radius[i], u->view_origin, delta);
        const float cx = DotProduct(u->view_right, delta);
        const float cy = DotProduct(u->view_up, delta);
        const float cz = DotProduct(u->view_forward, delta);
        const float r2 = r * r;
        const uint32_t word_idx = (uint32_t)i >> 5;
        const uint32_t bit = 1u << ((uint32_t)i & 31u);

        for (uint32_t tz = 0; tz < R_LIGHT_CLUSTER_Z; tz++) {
            const float qz = Q_clipf(cz, bounds.z_min[tz], bounds.z_max[tz]);
            const float dz = cz - qz;
            const float dz2 = dz * dz;
            if (dz2 > r2) {
                continue;
            }
            const float rem_z = r2 - dz2;
            const uint32_t z_base = tz * (R_LIGHT_CLUSTER_X * R_LIGHT_CLUSTER_Y);

            for (uint32_t ty = 0; ty < R_LIGHT_CLUSTER_Y; ty++) {
                const float qy = Q_clipf(cy, bounds.y_min[tz][ty], bounds.y_max[tz][ty]);
                const float dy = cy - qy;
                const float dy2 = dy * dy;
                if (dy2 > rem_z) {
                    continue;
                }
                const float rem_yz = rem_z - dy2;
                const uint32_t yz_base = z_base + ty * R_LIGHT_CLUSTER_X;

                for (uint32_t tx = 0; tx < R_LIGHT_CLUSTER_X; tx++) {
                    const float qx = Q_clipf(cx, bounds.x_min[tz][tx], bounds.x_max[tz][tx]);
                    const float dx = cx - qx;
                    if (dx * dx <= rem_yz) {
                        out_masks[yz_base + tx][word_idx] |= bit;
                    }
                }
            }
        }
    }
}

void R_LightClusterComputeCpu256(
    const renderer_light_cluster_uniform_t *u,
    const float (*light_pos_radius)[4],
    int num_lights,
    uint32_t out_masks[R_LIGHT_CLUSTER_COUNT][R_LIGHT_CLUSTER_MASK_WORDS_SSBO])
{
    if (!u || !out_masks) {
        return;
    }

    memset(out_masks, 0, R_LIGHT_CLUSTER_BUFFER_BYTES_SSBO);
    const int count = Q_clip(num_lights, 0, (int)R_LIGHT_CLUSTER_MAX_LIGHTS_SSBO);
    if (count <= 0 || !light_pos_radius) {
        return;
    }

    r_cluster_bounds_t bounds;
    r_light_cluster_build_bounds(u, &bounds);

    for (int i = 0; i < count; i++) {
        const float r = light_pos_radius[i][3];
        if (!isfinite(r) || r <= 0.0f) {
            continue;
        }
        vec3_t delta;
        VectorSubtract(light_pos_radius[i], u->view_origin, delta);
        const float cx = DotProduct(u->view_right, delta);
        const float cy = DotProduct(u->view_up, delta);
        const float cz = DotProduct(u->view_forward, delta);
        const float r2 = r * r;
        const uint32_t word_idx = (uint32_t)i >> 5;
        const uint32_t bit = 1u << ((uint32_t)i & 31u);

        for (uint32_t tz = 0; tz < R_LIGHT_CLUSTER_Z; tz++) {
            const float qz = Q_clipf(cz, bounds.z_min[tz], bounds.z_max[tz]);
            const float dz = cz - qz;
            const float dz2 = dz * dz;
            if (dz2 > r2) {
                continue;
            }
            const float rem_z = r2 - dz2;
            const uint32_t z_base = tz * (R_LIGHT_CLUSTER_X * R_LIGHT_CLUSTER_Y);

            for (uint32_t ty = 0; ty < R_LIGHT_CLUSTER_Y; ty++) {
                const float qy = Q_clipf(cy, bounds.y_min[tz][ty], bounds.y_max[tz][ty]);
                const float dy = cy - qy;
                const float dy2 = dy * dy;
                if (dy2 > rem_z) {
                    continue;
                }
                const float rem_yz = rem_z - dy2;
                const uint32_t yz_base = z_base + ty * R_LIGHT_CLUSTER_X;

                for (uint32_t tx = 0; tx < R_LIGHT_CLUSTER_X; tx++) {
                    const float qx = Q_clipf(cx, bounds.x_min[tz][tx], bounds.x_max[tz][tx]);
                    const float dx = cx - qx;
                    if (dx * dx <= rem_yz) {
                        out_masks[yz_base + tx][word_idx] |= bit;
                    }
                }
            }
        }
    }
}
