/*
Copyright (C) 2026

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "renderer/view_setup.h"
#include "renderer/taa.h"

#include <math.h>

void R_BuildViewPushEx(const refdef_t *fd,
                       float fov_x, float fov_y, float reflect_x,
                       float znear, float zfar,
                       renderer_view_push_t *out_push)
{
    if (!fd || !out_push) {
        return;
    }

    if (!isfinite(fov_x))
        fov_x = 90.0f;
    if (!isfinite(fov_y))
        fov_y = 60.0f;
    fov_x = Q_clipf(fov_x, 1.0f, 179.0f);
    fov_y = Q_clipf(fov_y, 1.0f, 179.0f);
    if (!isfinite(znear) || znear < 0.01f)
        znear = 0.01f;
    if (!isfinite(zfar) || zfar < znear + 1e-4f)
        zfar = znear + 1e-4f;

    vec3_t view_axis[3];
    AnglesToAxis(fd->viewangles, view_axis);

    float xmax = znear * tanf(fov_x * (M_PIf / 360.0f));
    float xmin = -xmax;
    float ymax = znear * tanf(fov_y * (M_PIf / 360.0f));
    float ymin = -ymax;
    float width = max(xmax - xmin, 1e-6f);
    float height = max(ymax - ymin, 1e-6f);
    float depth = max(zfar - znear, 1e-4f);

    out_push->proj[0] = reflect_x * 2.0f * znear / width;
    out_push->proj[4] = 0.0f;
    out_push->proj[8] = (xmax + xmin) / width;
    out_push->proj[12] = 0.0f;

    out_push->proj[1] = 0.0f;
    out_push->proj[5] = 2.0f * znear / height;
    out_push->proj[9] = (ymax + ymin) / height;
    out_push->proj[13] = 0.0f;

    out_push->proj[2] = 0.0f;
    out_push->proj[6] = 0.0f;
    out_push->proj[10] = -(zfar + znear) / depth;
    out_push->proj[14] = -2.0f * zfar * znear / depth;

    out_push->proj[3] = 0.0f;
    out_push->proj[7] = 0.0f;
    out_push->proj[11] = -1.0f;
    out_push->proj[15] = 0.0f;

    /* REND-19: Opt-in 3D-only Halton sub-pixel jitter (never applied to 2D/HUD or reflections). */
    if (!(fd->rdflags & RDF_NOWORLDMODEL) && reflect_x > 0.0f) {
        float jx = 0.0f, jy = 0.0f;
        R_TAA_GetActiveJitter(&jx, &jy);
        if (jx != 0.0f || jy != 0.0f) {
            R_TAA_ApplyProjectionJitter(out_push->proj, jx, jy);
        }
    }

    out_push->view[0] = -view_axis[1][0];
    out_push->view[4] = -view_axis[1][1];
    out_push->view[8] = -view_axis[1][2];
    out_push->view[12] = DotProduct(view_axis[1], fd->vieworg);

    out_push->view[1] = view_axis[2][0];
    out_push->view[5] = view_axis[2][1];
    out_push->view[9] = view_axis[2][2];
    out_push->view[13] = -DotProduct(view_axis[2], fd->vieworg);

    out_push->view[2] = -view_axis[0][0];
    out_push->view[6] = -view_axis[0][1];
    out_push->view[10] = -view_axis[0][2];
    out_push->view[14] = DotProduct(view_axis[0], fd->vieworg);

    out_push->view[3] = 0.0f;
    out_push->view[7] = 0.0f;
    out_push->view[11] = 0.0f;
    out_push->view[15] = 1.0f;
}

void R_Mat4Mul(mat4_t out, const mat4_t a, const mat4_t b)
{
    mat4_t tmp;
    for (int col = 0; col < 4; ++col) {
        const float b0 = b[col * 4 + 0];
        const float b1 = b[col * 4 + 1];
        const float b2 = b[col * 4 + 2];
        const float b3 = b[col * 4 + 3];
        for (int row = 0; row < 4; ++row) {
            tmp[col * 4 + row] =
                a[0 * 4 + row] * b0 +
                a[1 * 4 + row] * b1 +
                a[2 * 4 + row] * b2 +
                a[3 * 4 + row] * b3;
        }
    }
    memcpy(out, tmp, sizeof(mat4_t));
}

void R_BuildViewPush(const refdef_t *fd, float znear, float zfar,
                     renderer_view_push_t *out_push)
{
    if (!fd || !out_push) {
        return;
    }

    R_BuildViewPushEx(fd, fd->fov_x, fd->fov_y, 1.0f, znear, zfar, out_push);
}

void R_BuildViewProjPush(const renderer_view_push_t *vp,
                         renderer_view_proj_push_t *out_push)
{
    if (!vp || !out_push) {
        return;
    }
    R_Mat4Mul(out_push->view_proj, vp->proj, vp->view);
}

void R_BuildWorldPush(const renderer_view_push_t *vp,
                      renderer_world_push_t *out_push)
{
    if (!vp || !out_push) {
        return;
    }
    R_Mat4Mul(out_push->view_proj, vp->proj, vp->view);
    mat4_t view_rot;
    memcpy(view_rot, vp->view, sizeof(view_rot));
    view_rot[12] = 0.0f;
    view_rot[13] = 0.0f;
    view_rot[14] = 0.0f;
    view_rot[15] = 1.0f;
    R_Mat4Mul(out_push->sky_view_proj, vp->proj, view_rot);
}

void R_BuildParticlePush(const renderer_view_push_t *vp,
                         renderer_particle_push_t *out_push)
{
    if (!vp || !out_push) {
        return;
    }
    R_Mat4Mul(out_push->view_proj, vp->proj, vp->view);
    out_push->right[0] = -vp->view[0];
    out_push->right[1] = -vp->view[4];
    out_push->right[2] = -vp->view[8];
    out_push->right[3] = 0.0f;
    out_push->up[0] = vp->view[1];
    out_push->up[1] = vp->view[5];
    out_push->up[2] = vp->view[9];
    out_push->up[3] = 0.0f;
}
