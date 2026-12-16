/*
 * Copyright (C) 2026 fnTech2 contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Subsurface circulation for local liquid tiles. All three components are
 * stored on faces. Z increases downwards internally. With cubic voxels the
 * common spacing cancels out of the pressure projection.
 */
#include "renderer/liquids.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { SIDE = 32, LAYERS = 6, ROW = SIDE+2, SLAB = ROW*ROW, CELLS = (LAYERS+2)*SLAB };

typedef struct {
    vec3_t v, next;
    float pressure, divergence;
    bool wet;
} voxel_t;

struct r_liquid_volume_grid_s {
    voxel_t cells[CELLS];
    int active[SIDE*SIDE*LAYERS], count;
    float size;
    int stride;
};

static const int offset[3] = {1, ROW, SLAB};

static int column_depth(const bsp_t *bsp, float x, float y, float z, int limit)
{
    if (!bsp || !bsp->nodes)
        return limit;

    // Probe at tile construction only. Stop on leaving this medium, even
    // when a second pool lies below a platform or an air gap.
    vec3_t p = {x, y, z - .5f};
    const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, p);
    if (!leaf)
        return limit;
    int medium = leaf->contents[0] & MASK_WATER;
    if (!medium)
        return (leaf->contents[0] & CONTENTS_SOLID) ? 0 : limit;
    for (int d = 2; d <= limit; d += d < 16 ? 2 : 4) {
        p[2] = z - d;
        leaf = BSP_PointLeaf(bsp->nodes, p);
        if (!leaf || !(leaf->contents[0] & medium) || (leaf->contents[0] & CONTENTS_SOLID))
            return d;
    }
    return limit;
}

void R_Liquids_BuildVolume(r_liquid_ripple_sim_t *sim, const bsp_t *bsp)
{
    if (!sim || !sim->motion || sim->dim < SIDE || sim->dim % SIDE || !(sim->cell_size > 0 && sim->cell_size <= 32))
        return;
    int n = sim->dim;
    if (!sim->columns)
        sim->columns = calloc((size_t)n*n, sizeof(*sim->columns));
    if (!sim->columns)
        return;
    int stride = n / SIDE;
    float size = sim->cell_size * stride;
    int limit = (int)Q_clipf(ceilf(size * LAYERS), 1, 255);
    // Four depth samples per voxel footprint bound BSP work independently
    // of the fine surface resolution. Retain its exact polygon boundaries.
    int step = max(stride / 2, 1);
    for (int y = 0; y < n; y += step) {
        for (int x = 0; x < n; x += step) {
            int depth = -1;
            for (int j = y; j < min(y+step,n); j++) {
                for (int i = x; i < min(x+step,n); i++) {
                    int k = j*n+i;
                    if (sim->obstacle[k]) {
                        sim->columns[k].depth = 0;
                        continue;
                    }
                    if (depth < 0)
                        depth = column_depth(bsp, (sim->origin_ix+i+.5f)*sim->cell_size,
                                             (sim->origin_iy+j+.5f)*sim->cell_size, sim->water_z, limit);
                    sim->columns[k].depth = (byte)depth;
                    if (!depth)
                        R_Liquids_RippleSim_SetObstacle(sim, i, j, true);
                }
            }
        }
    }

    if (!sim->volume)
        sim->volume = malloc(sizeof(*sim->volume));
    r_liquid_volume_grid_t *grid = sim->volume;
    if (!grid)
        return;
    memset(grid, 0, sizeof(*grid));
    grid->size = size;
    grid->stride = stride;
    for (int y = 0; y < SIDE; y++) {
        for (int x = 0; x < SIDE; x++) {
            int depth = limit;
            int base = (y*n+x)*stride;
            for (int j = 0; j < stride; j++)
                for (int i = 0; i < stride; i++)
                    depth = min(depth, sim->columns[base+j*n+i].depth);
            // Don't bridge narrow islands or a wall thinner than a voxel.
            for (int z = 0; z < LAYERS && (z+.5f)*size <= depth; z++) {
                int k = (z+1)*SLAB+(y+1)*ROW+x+1;
                grid->cells[k].wet = true;
                grid->active[grid->count++] = k;
            }
        }
    }
}

static void exchange(r_liquid_ripple_sim_t *sim, voxel_t *c, int cell, float dt)
{
    int n = sim->dim, stride = sim->volume->stride;
    int base = (((cell % SLAB)/ROW-1)*n + cell%ROW-1)*stride;
    float u = 0, v = 0, feed = 0, cover = 0;
    for (int y = 0; y < stride; y++) {
        for (int x = 0; x < stride; x++) {
            int i = base + y*n+x;
            u += sim->motion[i].u;
            v += sim->motion[i].v;
            cover += sim->columns[i].cover / 255.0f;
            if (sim->drive && sim->drive[i].supply)
                feed += sim->drive[i].supply * R_Liquids_Discharge(&sim->drive[i]);
        }
    }
    float inv = 1.0f / (stride*stride);
    u *= inv;
    v *= inv;
    float coupling = min(dt*4.5f, .5f);
    float du = coupling*(u-c->v[0]), dv = coupling*(v-c->v[1]);
    float drag = 1 - dt*6*cover*inv;
    c->next[0] = (c->next[0]+du)*drag;
    c->next[1] = (c->next[1]+dv)*drag;
    // Plunging jets drive a downflow. Projection forces a return current
    // around its flanks. Exchange horizontal momentum with the fine grid.
    float flow = isfinite(sim->flow_scale) ? Q_clipf(sim->flow_scale, 0, 2) : 0;
    c->next[2] += dt*feed*inv*flow*23.0f;
    for (int y = 0; y < stride; y++) {
        for (int x = 0; x < stride; x++) {
            int i = base+y*n+x;
            int col = i % n;
            if (!col || col == n-1 || i < n || i >= n*(n-1))
                continue;
            if (col < n-2 && !sim->obstacle[i+1])
                sim->motion[i].u -= .22f * du;
            if (i < n*(n-2) && !sim->obstacle[i+n])
                sim->motion[i].v -= .22f * dv;
        }
    }
}

// Deposit a swimmer's travel on the open voxel faces surrounding the
// immersed body. Projection redistributes this impulse on the next tick.
void R_Liquids_SubmergedWake(r_liquid_ripple_sim_t *sim, const vec3_t from, const vec3_t to, float radius)
{
    r_liquid_volume_grid_t *grid = sim ? sim->volume : NULL;
    if (!grid || !from || !to || !(radius > 0 && radius <= 64))
        return;
    vec3_t delta;
    VectorSubtract(to, from, delta);
    delta[2] = -delta[2];
    float d = DotProduct(delta, delta);
    if (!(d > 0 && d <= 96*96))
        return;
    vec3_t p = { (to[0]/sim->cell_size - sim->origin_ix)/grid->stride,
                 (to[1]/sim->cell_size - sim->origin_iy)/grid->stride,
                 (sim->water_z - to[2])/grid->size };
    if (!(p[0] >= 0 && p[0] < SIDE && p[1] >= 0 && p[1] < SIDE && p[2] >= 0 && p[2] < LAYERS))
        return;
    int mid = ((int)p[2]+1)*SLAB + ((int)p[1]+1)*ROW + (int)p[0]+1;
    if (!grid->cells[mid].wet)
        return;
    float r = Q_clipf(radius/grid->size, 1.6f, 4);
    int span = (int)ceilf(r);
    for (int z = max((int)p[2]-span, 0); z <= min((int)p[2]+span, LAYERS-1); z++) {
        for (int y = max((int)p[1]-span, 0); y <= min((int)p[1]+span, SIDE-1); y++) {
            for (int x = max((int)p[0]-span, 0); x <= min((int)p[0]+span, SIDE-1); x++) {
                voxel_t *c = &grid->cells[(z+1)*SLAB+(y+1)*ROW+x+1];
                if (!c->wet)
                    continue;
                vec3_t q = {x+.5f, y+.5f, z+.5f};
                for (int a = 0; a < 3; a++) {
                    if (!c[offset[a]].wet)
                        continue;
                    q[a] += .5f;
                    float w = 1 - DistanceSquared(p, q)/(r*r);
                    q[a] -= .5f;
                    if (w > 0)
                        c->v[a] = Q_clipf(c->v[a]+1.3f*w*w*delta[a], -36, 36);
                }
            }
        }
    }
    sim->active = true;
}

float R_Liquids_VolumeStep(r_liquid_ripple_sim_t *sim, float dt)
{
    r_liquid_volume_grid_t *grid = sim ? sim->volume : NULL;
    if (!grid || !(dt > 0 && dt <= .1f))
        return 0;
    float peak = 0;
    const float k = dt/grid->size;
    const float drag = expf(-dt * (sim->viscous ? 2.3f : .65f));

    for (int j = 0; j < grid->count; j++) {
        int i = grid->active[j];
        voxel_t *c = &grid->cells[i];
        for (int a = 0; a < 3; a++) {
            int f = offset[a];
            float advect = 0;
            for (int b = 0; b < 3; b++) {
                int d = offset[b];
                float w = a == b ? c->v[a] :
                    .25f*(c->v[b]+c[-d].v[b]+c[f].v[b]+c[f-d].v[b]);
                advect += fabsf(w)*(c->v[a]-c[w > 0 ? -d : d].v[a]);
            }
            c->next[a] = drag*(c->v[a] - k*advect);
        }
        if (i < SLAB*2)
            exchange(sim, c, i, dt);
        for (int a = 0; a < 3; a++)
            c->next[a] = c[offset[a]].wet ? Q_clipf(c->next[a], -36, 36) : 0;
    }

    // Warm-start the discrete Poisson solve. Omitting solid neighbours
    // enforces a zero normal pressure gradient at banks and the bed.
    for (int j = 0; j < grid->count; j++) {
        voxel_t *c = &grid->cells[grid->active[j]];
        c->divergence = c->next[0]-c[-1].next[0] + c->next[1]-c[-ROW].next[1]
                      + c->next[2]-c[-SLAB].next[2];
    }
    for (int pass = 0; pass < 6; pass++) {
        for (int j = 0; j < grid->count; j++) {
            voxel_t *c = &grid->cells[grid->active[j]];
            float sum = -c->divergence;
            int count = 0;
            for (int a = 0; a < 3; a++) {
                int d = offset[a];
                sum += c[d].pressure + c[-d].pressure;
                count += c[d].wet + c[-d].wet;
            }
            c->pressure = count ? sum/count : 0;
        }
    }
    for (int j = 0; j < grid->count; j++) {
        voxel_t *c = &grid->cells[grid->active[j]];
        for (int a = 0; a < 3; a++) {
            voxel_t *other = c+offset[a];
            float v = c->next[a] - (other->pressure - c->pressure);
            c->v[a] = other->wet ? Q_clipf(v, -36, 36) : 0;
            peak = max(peak, fabsf(c->v[a]));
        }
    }
    return peak;
}

bool R_Liquids_SampleVelocity(const r_liquid_ripple_sim_t *sim, const vec3_t pos, vec3_t out)
{
    if (!sim || !sim->motion || !pos || !out)
        return false;
    float x = pos[0]/sim->cell_size - sim->origin_ix;
    float y = pos[1]/sim->cell_size - sim->origin_iy;
    float depth = sim->water_z-pos[2];
    if (!(x >= 1 && y >= 1 && x < sim->dim-1 && y < sim->dim-1 && depth >= -3))
        return false;
    int i = (int)y*sim->dim+(int)x;
    if (sim->obstacle[i] || (sim->columns && depth > sim->columns[i].depth))
        return false;
    const r_liquid_motion_t *m = sim->motion+i;
    out[0] = .5f*(m->u + m[-1].u);
    out[1] = .5f*(m->v + m[-sim->dim].v);
    out[2] = 0;
    const r_liquid_volume_grid_t *grid = sim->volume;
    if (!grid)
        return depth <= 4;
    // Column depths are rounded up to whole map units. A fractional
    // voxel size can end above that bound. Keep both interpolation taps
    // within the grid and its one-cell shell.
    if (depth > LAYERS * grid->size)
        return false;
    int z = (int)Q_clipf(depth/grid->size, 0, LAYERS-1);
    int idx = (z+1)*SLAB+((int)y/grid->stride+1)*ROW+(int)x/grid->stride+1;
    const voxel_t *c = &grid->cells[idx];
    if (!c->wet)
        return depth <= grid->size;
    // Interpolate face velocities to wet cell centres, then to the
    // particle. Never blend velocity out of a solid voxel.
    vec3_t q = { x/grid->stride + .5f, y/grid->stride + .5f, max(depth,0)/grid->size + .5f };
    vec3_t sum = {0};
    float weight = 0;
    for (int j = 0; j < 8; ++j) {
        float w = 1;
        int cell = 0;
        for (int a = 0; a < 3; ++a) {
            int lo = (int)q[a], hi = !!(j & BIT(a));
            cell += (lo+hi)*offset[a];
            float f = q[a]-lo;
            w *= hi ? f : 1-f;
        }
        const voxel_t *v = &grid->cells[cell];
        if (!v->wet)
            continue;
        weight += w;
        for (int a = 0; a < 3; a++)
            sum[a] += .5f*w*(v->v[a]+v[-offset[a]].v[a]);
    }
    if (weight > 0) {
        float w = Q_clipf(depth/grid->size, 0, 1);
        for (int a = 0; a < 3; a++)
            out[a] += w*((a == 2 ? -sum[a] : sum[a])/weight-out[a]);
    }
    return true;
}
