/*
Copyright (C) 2026 WORR / fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#pragma once

#include "shared/shared.h"
#include "refresh/refresh.h"

typedef struct {
    mat4_t proj;
    mat4_t view;
} renderer_view_push_t;

typedef struct {
    mat4_t view_proj;
} renderer_view_proj_push_t;

typedef struct {
    mat4_t view_proj;
    mat4_t sky_view_proj;
} renderer_world_push_t;

typedef struct {
    mat4_t view_proj;
    vec4_t right;
    vec4_t up;
} renderer_particle_push_t;

void R_Mat4Mul(mat4_t out, const mat4_t a, const mat4_t b);

void R_BuildViewPushEx(const refdef_t *fd,
                       float fov_x, float fov_y, float reflect_x,
                       float znear, float zfar,
                       renderer_view_push_t *out_push);

void R_BuildViewPush(const refdef_t *fd, float znear, float zfar,
                     renderer_view_push_t *out_push);

void R_BuildViewProjPush(const renderer_view_push_t *vp,
                         renderer_view_proj_push_t *out_push);

void R_BuildWorldPush(const renderer_view_push_t *vp,
                      renderer_world_push_t *out_push);

void R_BuildParticlePush(const renderer_view_push_t *vp,
                         renderer_particle_push_t *out_push);
