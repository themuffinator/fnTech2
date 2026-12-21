/*
 * Copyright (C) 2026 fnTech2 contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Local, depth-averaged shallow water for presentation. On a staggered
 * grid the normal velocity belongs to exactly one face. Two wet cells
 * always exchange the same volume, even at a one-cell-wide bend.
 */
#include "renderer/liquids.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define FLOW_SPEED 24.0f
#define FLOW_DEPTH 10.0f
#define FLOW_HEIGHT 2.4f

static inline float speed(float v)
{
    return Q_clipf(v, -FLOW_SPEED, FLOW_SPEED);
}

void R_Liquids_RippleSim_SetDrive(r_liquid_ripple_sim_t *sim, int x, int y,
                                  float u, float v, float supply)
{
    if (!sim || !sim->motion || x < 1 || y < 1 || x >= sim->dim - 1 || y >= sim->dim - 1 ||
        !isfinite(u) || !isfinite(v) || !isfinite(supply) || supply < 0)
        return;
    int i = y * sim->dim + x;
    if (sim->obstacle[i])
        return;
    if (!sim->drive && !u && !v && !supply)
        return;
    if (!sim->drive) {
        sim->drive = calloc((size_t)sim->dim * sim->dim, sizeof(*sim->drive));
        if (!sim->drive)
            return;
    }
    sim->drive[i] = (r_liquid_drive_t){.u = speed(u), .v = speed(v), .supply = min(supply, 12.0f)};
    sim->active = true;
}

static inline float footprint(float x, float y)
{
    float w = 1.0f - x*x - y*y;
    return w > 0.0f ? w*w : 0.0f;
}

// Translate a submerged footprint. Remove exactly the volume pushed into
// the bow from the stern, even when a bank clips one end of the path.
// Drag entrains a core, with opposite transverse impulses on its shoulders.
static void move_body(r_liquid_ripple_sim_t *sim, float ax, float ay, float bx, float by,
                      float r, float draft)
{
    int n = sim->dim;
    int x0 = max(1, (int)(min(ax,bx) - r)), x1 = min(n-2, (int)(max(ax,bx) + r));
    int y0 = max(1, (int)(min(ay,by) - r)), y1 = min(n-2, (int)(max(ay,by) + r));
    float a = 0, b = 0;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            if (sim->obstacle[y*n + x])
                continue;
            a += footprint((x+.5f-ax)/r, (y+.5f-ay)/r);
            b += footprint((x+.5f-bx)/r, (y+.5f-by)/r);
        }
    }
    if (a < .01f || b < .01f)
        return;
    float dx = bx-ax, dy = by-ay, length = sqrtf(dx*dx + dy*dy);
    float drag = min(1.0f, length/r) * draft;
    dx /= length;
    dy /= length;
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            int i = y*n + x;
            if (sim->obstacle[i])
                continue;
            float sx = (x+.5f-bx)/r, sy = (y+.5f-by)/r;
            float old = footprint((x+.5f-ax)/r, (y+.5f-ay)/r);
            float now = footprint(sx, sy);
            if (old + now <= 0)
                continue;
            float push = draft * min(a,b) * (now/b - old/a);
            sim->h_curr[i] = Q_clipf(sim->h_curr[i] + push, -FLOW_HEIGHT, FLOW_HEIGHT);
            float side = (sy*dx - sx*dy) * now;
            float forward = .5f * (old + now);
            r_liquid_motion_t *m = &sim->motion[i];
            if (x < n-2 && !sim->obstacle[i+1])
                m->u = speed(m->u + drag * (12*forward*dx - 42*side*dy));
            if (y < n-2 && !sim->obstacle[i+n])
                m->v = speed(m->v + drag * (12*forward*dy + 42*side*dx));
            m->foam = min(1.0f, m->foam + drag * (1.04f*fabsf(side) + .075f*old));
        }
    }
    sim->active = sim->dirty = true;
}

void R_Liquids_RippleSim_Displace(r_liquid_ripple_sim_t *sim, const vec3_t from,
                                  const vec3_t to, float radius, float draft)
{
    if (!sim || !sim->motion || !from || !to || !isfinite(radius) || radius <= 0 ||
        !isfinite(draft) || draft <= 0)
        return;

    float dx = to[0]-from[0], dy = to[1]-from[1];
    float length = sqrtf(dx*dx + dy*dy);
    float x = from[0]/sim->cell_size - sim->origin_ix;
    float y = from[1]/sim->cell_size - sim->origin_iy;
    if (!isfinite(length) || length < .01f || length > 96.0f ||
        fabsf(x) > 2*sim->dim || fabsf(y) > 2*sim->dim)
        return;

    float r = Q_clipf(radius/sim->cell_size, 2.0f, sim->dim*.125f);
    int segments = min(32, (int)ceilf(2*length/(r*sim->cell_size)));
    dx /= segments * sim->cell_size;
    dy /= segments * sim->cell_size;
    for (int i = 0; i < segments; i++) {
        move_body(sim, x, y, x+dx, y+dy, r, min(1.5f, draft));
        x += dx;
        y += dy;
    }
}

static inline float upwind(float velocity, float left, float center, float right)
{
    return velocity * (velocity > 0 ? center-left : right-center);
}

// Compress physical depth into the active wave layer. Use the shallower
// side on a shared face and the same depth for its base discharge. A
// level surface above a stepped bed then remains exactly at rest.
static inline float face_depth(const r_liquid_column_t *bed, int i, int j)
{
    if (!bed)
        return FLOW_DEPTH;
    return 3.0f + min(9.0f, min(bed[i].depth, bed[j].depth) * .15f);
}

static inline float openness(const r_liquid_column_t *bed, int i, int j)
{
    return bed ? 1 - max(bed[i].cover, bed[j].cover) / 255.0f : 1;
}

void R_Liquids_FlowStep(r_liquid_ripple_sim_t *sim, float dt)
{
    if (!sim || !sim->active || !sim->motion || !isfinite(dt) || dt <= 0)
        return;
    int n = sim->dim;
    float *h = sim->h_curr;
    r_liquid_motion_t *m = sim->motion;
    r_liquid_predictor_t *p = sim->next;
    const uint8_t *dry = sim->obstacle;
    // Limit the gravity-wave and transport Courant numbers together.
    // Both production grids advance at the full fixed 60 Hz timestep.
    dt = min(dt, sim->cell_size/150.0f);
    const r_liquid_column_t *bed = sim->columns;
    float subsurface = R_Liquids_VolumeStep(sim, dt);
    float k = dt / sim->cell_size;
    float gravity = sim->viscous ? 220.0f : 360.0f;
    float drag = expf(-dt * (sim->viscous ? 3.6f : .86f));
    float decay = expf(-dt * (sim->viscous ? 1.35f : .56f));
    float flow = isfinite(sim->flow_scale) ? Q_clipf(sim->flow_scale, 0.0f, 2.0f) : 0;
    float surge = 1 + .19f*sinf(sim->tick*.102f) + .09f*sinf(sim->tick*.27f);
    float deflect = .38f * sinf(sim->tick*.135f);
    float ramp = min(1.0f, (sim->tick+1)*.05f);

    // Restrict simulation passes to the tight wet bounding box (+1 halo cell
    // for zero-flux/zero-curl boundary conditions). Sparse corridor pools skip
    // up to 75% of dry obstacle cells with bit-identical results.
    int wy0 = n - 1, wy1 = 0, wx0 = n - 1, wx1 = 0;
    for (int y = 1; y < n - 1; y++) {
        const uint8_t *row = dry + y * n;
        for (int x = 1; x < n - 1; x++) {
            if (!row[x]) {
                if (y < wy0) wy0 = y;
                if (y > wy1) wy1 = y;
                if (x < wx0) wx0 = x;
                if (x > wx1) wx1 = x;
            }
        }
    }
    if (wy0 > wy1 || wx0 > wx1) {
        sim->tick++;
        sim->dirty = true;
        if (subsurface < .025f && (!sim->drive || flow == 0)) {
            sim->active = false;
            memset(h, 0, (size_t)n * n * sizeof(*h));
            memset(m, 0, (size_t)n * n * sizeof(*m));
        }
        return;
    }
    const int y_lo = max(1, wy0 - 1), y_hi = min(n - 2, wy1 + 1);
    const int x_lo = max(1, wx0 - 1), x_hi = min(n - 2, wx1 + 1);

    // Signed circulation around each corner. The gradient of its magnitude
    // points towards an eddy's centre. Confinement counters numerical mixing.
    for (int y = y_lo; y <= y_hi; y++) {
        const int base = y * n;
        for (int x = x_lo; x <= x_hi; x++) {
            int i = base + x;
            p[i].curl = dry[i] ? 0 : m[i+1].v - m[i].v - m[i+n].u + m[i].u;
        }
    }
    for (int y = y_lo; y <= y_hi; y++) {
        for (int x = x_lo; x <= x_hi; x++) {
            int i = y*n + x;
            if (dry[i]) {
                p[i].u = p[i].v = 0;
                continue;
            }
            float u = m[i].u, v = m[i].v;
            float across = (v + m[i-n].v + m[i+1].v + m[i+1-n].v)*.25f;
            float along = (u + m[i-1].u + m[i+n].u + m[i+n-1].u)*.25f;
            float a = upwind(u, m[i-1].u, u, m[i+1].u) +
                      upwind(across, m[i-n].u, u, m[i+n].u);
            float b = upwind(v, m[i-n].v, v, m[i+n].v) +
                      upwind(along, m[i-1].v, v, m[i+1].v);
            u = drag * (u - k*(a + gravity*(h[i+1]-h[i])));
            v = drag * (v - k*(b + gravity*(h[i+n]-h[i])));
            if (fabsf(p[i].curl) > .04f) {
                float gx = fabsf(p[i+1].curl) - fabsf(p[i-1].curl);
                float gy = fabsf(p[i+n].curl) - fabsf(p[i-n].curl);
                float f = .82f*dt*p[i].curl / sqrtf(.01f + gx*gx + gy*gy);
                u += gy*f;
                v -= gx*f;
            }
            if (sim->drive) {
                const r_liquid_drive_t *d = &sim->drive[i];
                if (d->supply > 0) {
                    // A falling sheet entrains pool water and sheds eddies
                    // as its discharge and sideways momentum vary.
                    float film = R_Liquids_Discharge(d);
                    float mix = dt * min(16.0f, 2*d->supply*film) * min(flow, 1.0f);
                    u += mix * (flow*(surge*d->u - deflect*d->v) - u);
                    v += mix * (flow*(surge*d->v + deflect*d->u) - v);
                } else if (d->u || d->v) {
                    float mix = dt * 9 * min(flow, 1.0f);
                    u += mix * (speed(ramp*flow*d->u) - u);
                    v += mix * (speed(ramp*flow*d->v) - v);
                }
            }
            p[i].u = x == n-2 || dry[i+1] ? 0 : speed(u) * openness(bed, i, i+1);
            p[i].v = y == n-2 || dry[i+n] ? 0 : speed(v) * openness(bed, i, i+n);
        }
    }

    // Upwind fluxes of total depth and surface foam. Carry the two outgoing
    // fluxes to their neighbours before overwriting the donor. This permits
    // in-place transport with only a row of scratch storage.
    vec2_t north[R_LIQUID_RIPPLE_MAX_DIM] = {0};
    float peak = 0;
    for (int y = wy0; y <= wy1; y++) {
        float west = 0, foam_west = 0;
        for (int x = wx0; x <= wx1; x++) {
            int i = y*n+x;
            if (dry[i]) {
                west = foam_west = north[x][0] = north[x][1] = 0;
                continue;
            }
            float u = p[i].u, v = p[i].v;
            int ix = u > 0 ? i : i+1, iy = v > 0 ? i : i+n;
            float hx = face_depth(bed, i, i+1), hy = face_depth(bed, i, i+n);
            float east = u * (hx + h[ix]), up = v * (hy + h[iy]);
            float fx = u*m[ix].foam, fy = v*m[iy].foam;
            float flood = 0, froth = 0;
            if (sim->drive) {
                const r_liquid_drive_t *d = &sim->drive[i];
                if (d->supply > 0) {
                    flood = flow * surge * d->supply * R_Liquids_Discharge(d);
                    froth = flood*.36f;
                } else if (d->u || d->v) {
                    // A mapped stream represents an open reach. Balance the
                    // base discharge at its two ends while transporting all
                    // perturbations and foam at the actual face velocity.
                    if (x < n-2 && !dry[i+1]) east -= hx*speed(flow*ramp*d->u);
                    if (y < n-2 && !dry[i+n]) up -= hy*speed(flow*ramp*d->v);
                }
            }
            float dh = k*(west + north[x][0] - east - up);
            float df = k*(foam_west + north[x][1] - fx - fy);
            west = east;
            foam_west = fx;
            north[x][0] = up;
            north[x][1] = fy;
            // An open reach relaxes locally to its BSP waterline. A
            // tile-wide outlet would couple basins across solid barriers.
            // Closed pools exchange water only through their wet faces.
            float outlet = sim->drive ? h[i] : 0;
            h[i] = Q_clipf(h[i] + dh + dt*(flood - outlet), -FLOW_HEIGHT, FLOW_HEIGHT);
            float breaking = max(0.0f, dh - .070f) * .13f;
            // One-sided differences at a bank measure the jump into
            // a solid, not turbulent water. Keep whitecaps off that seam.
            float shear = 0;
            if (x < n-2 && y < n-2 && !dry[i+1] && !dry[i+n])
                shear = max(0.0f, fabsf(p[i].curl) - 2.5f) * .078f;
            float foam = decay*(m[i].foam + df) + breaking + dt*(froth + shear);
            m[i] = (r_liquid_motion_t){u, v, Q_clipf(foam, 0.0f, 1.0f)};
            // In a closed pool a stationary, uniform residual head can
            // result from a clipped impact. It needn't keep the tile awake.
            float energy = fabsf(outlet) + .04f*(fabsf(u)+fabsf(v)) + m[i].foam;
            peak = max(peak, energy);
        }
    }
    sim->tick++;
    sim->dirty = true;
    if (peak < .001f && subsurface < .025f && (!sim->drive || flow == 0)) {
        sim->active = false;
        memset(h, 0, (size_t)n*n*sizeof(*h));
        memset(m, 0, (size_t)n*n*sizeof(*m));
    }
}
