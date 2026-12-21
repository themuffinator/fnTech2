/*
 * Copyright (C) 2026 fnTech2 contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * Presentation only. Keep the BSP water surface, not a union of bounding
 * boxes: a canal around a column has a dry middle, and two pools may stack.
 */
#include "renderer/liquids.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    vec3_t mins, maxs, center;
    float floor_z;
    int first, count, parent;
    r_liquid_type_t type;
    float activity;
    vec2_t current;
} pool_face_t;

typedef struct {
    vec2_t p;
    int face;
    bool shared;
} pool_vertex_t;

typedef struct {
    uint32_t edge;
    int vertex;
} edge_ref_t;

typedef struct {
    vec3_t start, end;
    int pool;
    vec2_t normal;
    float rate, top;
    int lip_pool[R_LIQUID_FILM_DIM];
    float lip_z[R_LIQUID_FILM_DIM];
    float film[R_LIQUID_FILM_DIM][R_LIQUID_FILM_DIM];
    double accumulator;
    uint32_t tick;
    bool running;
} fall_t;

typedef struct {
    vec3_t pos;
    float time, strength;
    uint32_t returned;
    vec2_t drift;
    int pool;
} splash_t;

typedef struct {
    int id;
    vec3_t pos;
    float time;
    float bottom;
} actor_t;

typedef struct {
    int pool;
    vec2_t center, half, axis;
    float immersion;
    bool box;
} body_t;

typedef struct {
    vec3_t pos;
    bool valid;
} mote_t;

#define MAX_SPRAY 192
static struct {
    bool built;
    pool_face_t *faces;
    pool_vertex_t *vertices;
    int count, used;
    fall_t *falls;
    int num_falls;
    splash_t splash[32];
    unsigned cursor;
    actor_t actors[128];
    int body_count;
    body_t bodies[32];
    mote_t motes[84];
    float last_time;
    int limit, emitted;
    vec3_t eye;
    particle_t spray[MAX_SPRAY];
    particle_t *combined;
    int capacity;
    r_liquid_banks_t banks;
} scene;

void R_Liquids_ClearScene(void)
{
    free(scene.faces);
    free(scene.combined);
    free(scene.falls);
    free(scene.vertices);
    memset(&scene, 0, sizeof(scene));
}

static int root_face(int index)
{
    while (scene.faces[index].parent != index) {
        scene.faces[index].parent = scene.faces[scene.faces[index].parent].parent;
        index = scene.faces[index].parent;
    }
    return index;
}

static int compare_edge(const void *a, const void *b)
{
    const edge_ref_t *x = a, *y = b;
    return (x->edge > y->edge) - (x->edge < y->edge);
}

static surfflags_t liquid_flags(const mface_t *f)
{
    // GL augments drawflags during registration. Vulkan keeps material
    // flags on texinfo and only plane orientation on the face.
    return f->drawflags | (f->texinfo ? f->texinfo->draw_flags : 0);
}

bool R_Liquids_IsWaterfall(const mface_t *f)
{
    if (!f || !f->plane || !f->texinfo || !(liquid_flags(f) & SURF_WARP) ||
        fabsf(f->plane->normal[2]) > 0.88f)
        return false;
    // Many animated vertical brushes are barriers, windows or portals.
    const char *name = f->texinfo->name;
    if (R_Liquids_ClassifyTextureName(name) != R_LIQUID_TYPE_WATER)
        return false;
    return Q_stristr(name, "waterfall") || Q_stristr(name, "wfall") ||
           Q_stristr(name, "cascade") || ((liquid_flags(f) & SURF_FLOWING) &&
           (Q_stristr(name, "water") || Q_stristr(name, "wter") || Q_stristr(name, "falls")));
}

static bool pool_face(const mface_t *f)
{
    if (!(liquid_flags(f) & SURF_WARP) || !f->firstsurfedge || !f->plane ||
        !f->texinfo || f->numsurfedges < 3)
        return false;
    float nz = f->plane->normal[2];
    return ((f->drawflags & DSURF_PLANEBACK) ? -nz : nz) > 0.99f;
}

static void collect_falls(const bsp_t *bsp, const mface_t *faces, int count);

static void collect_pools(const bsp_t *bsp)
{
    scene.built = true;
    if (!bsp || !bsp->faces || !bsp->vertices || !bsp->edges ||
        bsp->numedges < 1 || bsp->numvertices < 1)
        return;

    // Inline models are movable. Never leave their shores stamped on the world.
    const bool world = bsp->models && bsp->nummodels > 0 && bsp->models[0].firstface;
    const mface_t *faces = world ? bsp->models[0].firstface : bsp->faces;
    const int count = world ? bsp->models[0].numfaces : bsp->numfaces;
    int nf = 0, nv = 0;
    for (int i = 0; i < count; i++) {
        if (!pool_face(&faces[i]))
            continue;
        if (nv > 1048576 - faces[i].numsurfedges)
            return; // bound auxiliary memory even for duplicated input ranges
        nv += faces[i].numsurfedges;
        nf++;
    }
    if (!nf)
        return;
    scene.faces = calloc(nf, sizeof(*scene.faces));
    scene.vertices = calloc(nv, sizeof(*scene.vertices));
    edge_ref_t *refs = calloc(nv, sizeof(*refs));
    if (!scene.faces || !scene.vertices || !refs) {
        free(refs);
        R_Liquids_ClearScene();
        scene.built = true;
        return;
    }

    for (int i = 0; i < count; i++) {
        const mface_t *f = &faces[i];
        if (!pool_face(f))
            continue;
        r_liquid_type_t type = R_Liquids_ClassifySurface(bsp, f);
        if (type == R_LIQUID_TYPE_TELEPORTER)
            continue;
        pool_face_t *pf = &scene.faces[scene.count];
        ClearBounds(pf->mins, pf->maxs);
        pf->first = scene.used;
        pf->parent = scene.count;
        pf->count = f->numsurfedges;
        pf->type = type;
        pf->activity = (liquid_flags(f) & SURF_FLOWING) ? 1.0f : 0.0f;
        for (int j = 0; j < pf->count; j++) {
            const msurfedge_t *se = &f->firstsurfedge[j];
            if (se->edge >= (uint32_t)bsp->numedges)
                break;
            uint32_t vi = bsp->edges[se->edge].v[se->vert];
            if (vi >= (uint32_t)bsp->numvertices)
                break;
            const float *p = bsp->vertices[vi].point;
            if (!isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2]))
                break;
            AddPointToBounds(p, pf->mins, pf->maxs);
            pool_vertex_t *pv = &scene.vertices[scene.used];
            pv->p[0] = p[0];
            pv->p[1] = p[1];
            pv->face = scene.count;
            refs[scene.used] = (edge_ref_t){ se->edge, scene.used };
            scene.used++;
        }
        if (scene.used != pf->first + pf->count || pf->maxs[2] - pf->mins[2] > 1.0f) {
            scene.used = pf->first;
            continue;
        }
        // A convex combination stays in the polygon even for triangular
        // channels. Cache this once for thermal particles and flow events.
        for (int j = 0; j < pf->count; ++j) {
            const float *v = scene.vertices[pf->first + j].p;
            pf->center[0] += v[0] / pf->count;
            pf->center[1] += v[1] / pf->count;
        }
        pf->center[2] = pf->maxs[2];
        /* Probe exact pool bed depth once at map load so deferred caustics
         * stay strictly inside the submerged volume and never leak into dry
         * rooms underneath a pool. */
        pf->floor_z = pf->maxs[2] - 192.0f;
#ifndef FNTECH2_JOBS_TEST_ONLY
        if (bsp->nodes && type != R_LIQUID_TYPE_LAVA) {
            float deepest = pf->maxs[2] - 8.0f;
            bool found_water = false;
            const int probe_count = 1 + min(pf->count, 4);
            for (int pi = 0; pi < probe_count; ++pi) {
                vec3_t pr;
                if (pi == 0) {
                    VectorCopy(pf->center, pr);
                } else {
                    const int vi = ((pi - 1) * pf->count) / min(pf->count, 4);
                    const float *v = scene.vertices[pf->first + vi].p;
                    pr[0] = pf->center[0] * 0.45f + v[0] * 0.55f;
                    pr[1] = pf->center[1] * 0.45f + v[1] * 0.55f;
                    pr[2] = pf->maxs[2];
                }
                pr[2] = pf->maxs[2] - 2.0f;
                const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, pr);
                if (!leaf || !(leaf->contents[0] & MASK_WATER))
                    continue;
                found_water = true;
                float z_ok = pr[2];
                for (float dz = 16.0f; dz <= 512.0f; dz += 16.0f) {
                    pr[2] = pf->maxs[2] - dz;
                    leaf = BSP_PointLeaf(bsp->nodes, pr);
                    if (!leaf || !(leaf->contents[0] & MASK_WATER)) {
                        /* Binary-refine the floor boundary to within 4 units */
                        float hi = z_ok, lo = pr[2];
                        for (int step = 0; step < 2; ++step) {
                            float mid = 0.5f * (hi + lo);
                            pr[2] = mid;
                            leaf = BSP_PointLeaf(bsp->nodes, pr);
                            if (leaf && (leaf->contents[0] & MASK_WATER))
                                hi = mid;
                            else
                                lo = mid;
                        }
                        z_ok = hi;
                        break;
                    }
                    z_ok = pr[2];
                }
                if (z_ok < deepest)
                    deepest = z_ok;
            }
            if (found_water)
                pf->floor_z = Q_clipf(deepest, pf->maxs[2] - 512.0f, pf->maxs[2] - 8.0f);
        }
#endif
        if (pf->activity && type != R_LIQUID_TYPE_LAVA) {
            // Follow the authored scroll axis, including rotated channels.
            surfflags_t flags = liquid_flags(f);
            const float *axis = f->texinfo->axis[(flags & SURF_N64_SCROLL_Y) != 0];
            float length = sqrtf(axis[0]*axis[0] + axis[1]*axis[1]);
            float speed = (flags & SURF_N64_SCROLL_FLIP) ? -17.0f : 17.0f;
            if (isfinite(length) && length > .001f) {
                pf->current[0] = speed * axis[0]/length;
                pf->current[1] = speed * axis[1]/length;
            }
#ifndef FNTECH2_JOBS_TEST_ONLY
            // Animated barriers can carry WARP | FLOWING as well.
            if (bsp->nodes) {
                vec3_t below = {pf->center[0], pf->center[1], pf->center[2] - 2.0f};
                const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, below);
                if (!leaf || !(leaf->contents[0] & MASK_WATER))
                    pf->current[0] = pf->current[1] = 0;
            }
#endif
        }
        scene.count++;
    }
    // Join only along actual BSP edges. Contact at a single corner or an
    // intersection of projected bounds does not connect the water.
    qsort(refs, scene.used, sizeof(*refs), compare_edge);
    for (int i = 1; i < scene.used; ++i) {
        if (refs[i - 1].edge != refs[i].edge)
            continue;
        pool_vertex_t *a = &scene.vertices[refs[i - 1].vertex];
        pool_vertex_t *b = &scene.vertices[refs[i].vertex];
        if (scene.faces[a->face].type == scene.faces[b->face].type && a->face != b->face) {
            a->shared = b->shared = true;
            int x = root_face(a->face), y = root_face(b->face);
            scene.faces[max(x, y)].parent = min(x, y);
        }
    }
    free(refs);
    for (int i = 0; i < scene.count; ++i)
        scene.faces[i].parent = root_face(i);
    collect_falls(bsp, faces, count);
}

bool R_Liquids_HasStaticPools(void)
{
    return scene.count > 0;
}

static const float *pool_point(const pool_face_t *f, int i)
{
    return scene.vertices[f->first + i % f->count].p;
}

// BSP polygons are convex. Reject dry corners of an irregular pool and
// select the closest overlapping elevation within the event's reach.
static int find_pool(const vec3_t p, float tolerance, float *surface_z, r_liquid_type_t *type, bool above)
{
    if (!p || !isfinite(p[0]) || !isfinite(p[1]) || !isfinite(p[2]) ||
        !isfinite(tolerance) || tolerance < 0.0f)
        return -1;
    int result = -1;
    for (int i = 0; i < scene.count; ++i) {
        const pool_face_t *f = &scene.faces[i];
        float dz = fabsf(f->maxs[2] - p[2]);
        if ((above && f->maxs[2] < p[2]) || dz > tolerance || p[0] < f->mins[0] || p[0] > f->maxs[0] ||
            p[1] < f->mins[1] || p[1] > f->maxs[1])
            continue;
        bool left = false, right = false;
        for (int j = 0; j < f->count && !(left && right); ++j) {
            const float *a = pool_point(f, j), *b = pool_point(f, j + 1);
            float d = (p[0] - a[0]) * (b[1] - a[1]) - (p[1] - a[1]) * (b[0] - a[0]);
            left |= d < -0.01f;
            right |= d > 0.01f;
        }
        if (left && right)
            continue;
        result = f->parent;
        tolerance = dz;
        if (surface_z) *surface_z = f->maxs[2];
        if (type) *type = f->type;
    }
    return result;
}

int R_Liquids_FindPool(const vec3_t p, float tolerance, float *surface_z, r_liquid_type_t *type)
{
    return find_pool(p, tolerance, surface_z, type, false);
}

int R_Liquids_PoolAbove(const vec3_t p, float reach, float *z, r_liquid_type_t *type)
{
    return find_pool(p, reach, z, type, true);
}

float R_Liquids_FindPoolFloorZ(const vec3_t mins, const vec3_t maxs, r_liquid_type_t type)
{
    if (!mins || !maxs)
        return -192.0f;
    const float z_plane = maxs[2];
    if (scene.count <= 0)
        return z_plane - 192.0f;
    float best_floor = z_plane;
    bool matched = false;
    for (int i = 0; i < scene.count; ++i) {
        const pool_face_t *f = &scene.faces[i];
        if (f->type != type || fabsf(f->maxs[2] - z_plane) > 6.0f)
            continue;
        if (f->maxs[0] < mins[0] - 2.0f || f->mins[0] > maxs[0] + 2.0f ||
            f->maxs[1] < mins[1] - 2.0f || f->mins[1] > maxs[1] + 2.0f)
            continue;
        if (!matched || f->floor_z < best_floor) {
            best_floor = f->floor_z;
            matched = true;
        }
    }
    return matched ? best_floor : (z_plane - 192.0f);
}

static void collect_falls(const bsp_t *bsp, const mface_t *faces, int count)
{
    int capacity = 0;
    for (int i = 0; i < count && capacity < 256; ++i)
        if (R_Liquids_IsWaterfall(&faces[i]))
            ++capacity;
    if (!capacity || !(scene.falls = calloc(capacity, sizeof(*scene.falls))))
        return;
    for (int i = 0; i < count && scene.num_falls < capacity; ++i) {
        const mface_t *f = &faces[i];
        if (!R_Liquids_IsWaterfall(f) || !f->firstsurfedge || f->numsurfedges < 3)
            continue;
        vec3_t lo, hi;
        ClearBounds(lo, hi);
        int j;
        for (j = 0; j < f->numsurfedges; ++j) {
            const msurfedge_t *se = &f->firstsurfedge[j];
            if (se->edge >= (uint32_t)bsp->numedges) break;
            uint32_t vi = bsp->edges[se->edge].v[se->vert];
            if (vi >= (uint32_t)bsp->numvertices) break;
            AddPointToBounds(bsp->vertices[vi].point, lo, hi);
        }
        if (j < f->numsurfedges || hi[2] - lo[2] < 8.0f)
            continue;
        vec3_t mid;
        VectorAvg(lo, hi, mid);
        mid[2] = lo[2];
        const float sign = (f->drawflags & DSURF_PLANEBACK) ? -1.0f : 1.0f;
        VectorMA(mid, sign * 6.0f, f->plane->normal, mid);
        float z;
        r_liquid_type_t kind;
        int pool = R_Liquids_FindPool(mid, 18.0f, &z, &kind);
        if (pool < 0 || kind != R_LIQUID_TYPE_WATER)
            continue;
        fall_t *fall = &scene.falls[scene.num_falls];
        mid[2] = z;
        vec3_t tangent = { -f->plane->normal[1], f->plane->normal[0], 0.0f };
        VectorNormalize(tangent);
        vec3_t size;
        VectorSubtract(hi, lo, size);
        float half = 0.46f * (fabsf(tangent[0]) * size[0] + fabsf(tangent[1]) * size[1]);
        if (half < 8.0f)
            continue;
        scene.num_falls++;
        fall->pool = pool;
        fall->top = hi[2];
        fall->normal[0] = f->plane->normal[0] * sign;
        fall->normal[1] = f->plane->normal[1] * sign;
        fall->rate = Q_clipf(.95f * sqrtf(size[2]), 4.0f, 11.0f);
        VectorMA(mid, -half, tangent, fall->start);
        VectorMA(mid,  half, tangent, fall->end);
        /* Pre-resolve static waterfall lip inlet pools once at map load. */
        for (int lx = 0; lx < R_LIQUID_FILM_DIM; ++lx) {
            vec3_t lp;
            LerpVector(fall->start, fall->end, lx / (float)(R_LIQUID_FILM_DIM - 1), lp);
            lp[0] -= 12.0f * fall->normal[0];
            lp[1] -= 12.0f * fall->normal[1];
            lp[2] = fall->top;
            float lz = fall->top;
            int lpool = R_Liquids_FindPool(lp, 6.0f, &lz, NULL);
            if (lpool >= 0 && lpool != fall->pool) {
                fall->lip_pool[lx] = lpool;
                fall->lip_z[lx] = lz;
            } else {
                fall->lip_pool[lx] = -1;
                fall->lip_z[lx] = fall->top;
            }
        }
    }
}

// Scan-convert connected convex polygons at cell centres. Rebuild only
// when a tile is assigned or scrolled, never on the per-tick solver path.
void R_Liquids_MaskPool(int pool, r_liquid_ripple_sim_t *sim)
{
    if (!sim || !sim->obstacle || sim->dim <= 0 || !(sim->cell_size > 0.0f))
        return;
    int n = sim->dim;
    float cell = sim->cell_size;
    float x0 = (sim->origin_ix + 0.5f) * cell, y0 = (sim->origin_iy + 0.5f) * cell;
    free(sim->drive);
    sim->drive = NULL;
    memset(sim->obstacle, 1, (size_t)n * n);
    for (int i = 0; i < scene.count; ++i) {
        const pool_face_t *f = &scene.faces[i];
        if (f->parent != pool || f->maxs[0] < x0 || f->mins[0] > x0 + sim->world_size)
            continue;
        int first = (int)Q_clipf(ceilf((f->mins[1] - y0) / cell), 0, n);
        int last = (int)Q_clipf(ceilf((f->maxs[1] - y0) / cell), 0, n);
        for (int y = first; y < last; ++y) {
            float wy = y0 + y * cell;
            float lo = (float)n, hi = 0;
            for (int j = 0; j < f->count; ++j) {
                const float *a = pool_point(f, j), *b = pool_point(f, j + 1);
                if ((a[1] > wy) == (b[1] > wy)) continue;
                float x = a[0] + (b[0] - a[0]) * ((wy - a[1]) / (b[1] - a[1]));
                float gx = (x - x0) / cell;
                lo = min(lo, gx);
                hi = max(hi, gx);
            }
            int left = (int)Q_clipf(ceilf(lo), 0, n);
            int right = (int)Q_clipf(ceilf(hi), 0, n);
            if (right <= left)
                continue;
            memset(&sim->obstacle[y * n + left], 0, right - left);
            if (f->current[0] || f->current[1])
                for (int x = left; x < right; x++)
                    R_Liquids_RippleSim_SetDrive(sim, x, y, f->current[0], f->current[1], 0);
        }
    }

    // Stamp the receiving strip, tapering discharge away from the sheet.
    // The mask rejects solid banks, holes and any unrelated pool below.
    for (int i = 0; i < scene.num_falls; i++) {
        const fall_t *f = &scene.falls[i];
        if (f->pool != pool)
            continue;
        float dx = f->end[0]-f->start[0], dy = f->end[1]-f->start[1];
        float length2 = dx*dx + dy*dy;
        int left = (int)Q_clipf((min(f->start[0], f->end[0])-20-x0)/cell, 1, n-2);
        int right = (int)Q_clipf((max(f->start[0], f->end[0])+20-x0)/cell, 1, n-2);
        int first = (int)Q_clipf((min(f->start[1], f->end[1])-20-y0)/cell, 1, n-2);
        int last = (int)Q_clipf((max(f->start[1], f->end[1])+20-y0)/cell, 1, n-2);
        for (int y = first; y <= last; y++) {
            for (int x = left; x <= right; x++) {
                float sx = x0 + cell*x - f->start[0], sy = y0 + cell*y - f->start[1];
                float along = Q_clipf((sx*dx + sy*dy)/length2, 0, 1);
                sx -= along*dx;
                sy -= along*dy;
                float weight = 1.0f - (sx*sx + sy*sy) / (16*16);
                if (weight <= 0)
                    continue;
                // A broad sheet lands in separate fingers. Adjacent
                // transverse jets roll up into counter-rotating eddies.
                float across = along * sqrtf(length2);
                float turn = .42f * sinf(across*.23f);
                float jet = 14.0f*weight;
                float rate = weight*f->rate*(.78f + .22f*cosf(across*.23f));
                R_Liquids_RippleSim_SetDrive(sim, x, y,
                    jet*(f->normal[0] - turn*f->normal[1]),
                    jet*(f->normal[1] + turn*f->normal[0]), rate);
                if (sim->drive && !sim->obstacle[y*n+x]) {
                    sim->drive[y*n+x].sheet = (uint16_t)(i+1);
                    sim->drive[y*n+x].across = along;
                }
            }
        }
    }
}

static void select_banks(const refdef_t *fd)
{
    float score[R_LIQUID_BANKS];
    int count = 0;
    vec3_t view_fwd = { 1.0f, 0.0f, 0.0f };
    if (fd) {
        AngleVectors(fd->viewangles, view_fwd, NULL, NULL);
    }
    for (int i = 0; i < scene.count; ++i) {
        const pool_face_t *f = &scene.faces[i];
        const float dz = fd->vieworg[2] - f->maxs[2];
        if (fabsf(dz) > 960.0f)
            continue;
        for (int j = 0; j < f->count; ++j) {
            if (scene.vertices[f->first + j].shared)
                continue;
            const float *a = pool_point(f, j), *b = pool_point(f, j + 1);
            float dx = b[0] - a[0], dy = b[1] - a[1], len2 = dx * dx + dy * dy;
            if (len2 < 1.0f || !isfinite(len2))
                continue;
            float x = fd->vieworg[0] - a[0], y = fd->vieworg[1] - a[1];
            float t = Q_clipf((x * dx + y * dy) / len2, 0.0f, 1.0f);
            float cx = a[0] + dx * t, cy = a[1] + dy * t;
            float ox = cx - fd->vieworg[0], oy = cy - fd->vieworg[1], oz = f->maxs[2] - fd->vieworg[2];
            float d2 = ox * ox + oy * oy + oz * oz;
            if (d2 > 960.0f * 960.0f)
                continue;
            /* Prioritize banks in front of the viewer so behind-camera pools
             * never steal shoreline foam, wetness, or lava glow slots from
             * visible pools (while keeping very close peripheral banks <= 48u). */
            float s = d2;
            if (d2 > 48.0f * 48.0f) {
                float fwd_dot = ox * view_fwd[0] + oy * view_fwd[1] + oz * view_fwd[2];
                if (fwd_dot < 0.0f) {
                    float cos_a = fwd_dot / sqrtf(d2);
                    if (cos_a < -0.15f)
                        s *= 9.0f;
                    else
                        s *= 2.5f;
                }
            }
            if (count == R_LIQUID_BANKS && s >= score[count - 1])
                continue;
            int k = min(count, R_LIQUID_BANKS - 1);
            vec4_t *v = scene.banks.segment;
            while (k && s < score[k - 1]) {
                score[k] = score[k - 1];
                Vector4Copy(v[k * 2 - 2], v[k * 2]);
                Vector4Copy(v[k * 2 - 1], v[k * 2 + 1]);
                --k;
            }
            score[k] = s;
            Vector4Set(v[k * 2], a[0], a[1], b[0], b[1]);
            Vector4Set(v[k * 2 + 1], f->maxs[2], R_Liquids_KindToShaderFloat(f->type),
                       f->activity, 1.0f / len2);
            count = min(count + 1, R_LIQUID_BANKS);
        }
    }
    scene.banks.info[0] = (float)count;
}

const r_liquid_banks_t *R_Liquids_Banks(void)
{
    return &scene.banks;
}

bool R_Liquids_UseFlatFall(const mface_t *face)
{
    // No active film, including Classic. Draw the original BSP fan.
    return scene.banks.sheets[1][1] <= scene.banks.sheets[1][0] && face && face->plane &&
           fabsf(face->plane->normal[2]) <= .70f && R_Liquids_IsWaterfall(face);
}

bool R_Liquids_WantsMediumPass(void)
{
    return R_Liquids_WantsDeferredCaustics() || scene.banks.info[0] > 0.0f ||
           scene.banks.info[3] > 0.0f;
}

// Compute trajectories from age. No frame-rate-dependent spawning or use
// of the gameplay random stream. All effects share a bounded draw budget.
static float spray_random(unsigned index)
{
    index ^= index >> 16;
    index *= 0x7feb352du;
    index ^= index >> 15;
    index *= 0x846ca68bu;
    return (float)(index >> 8) * (1.0f / 16777216.0f);
}

static void spray(const vec3_t pos, float size, float opacity, color_t color, bool additive)
{
    // Soften billboards before they fill the near plane.
    float dist2 = DistanceSquared(pos, scene.eye);
    float near_dist = Q_clipf(size * 19.0f, 10.0f, 60.0f);
    opacity *= Q_clipf((dist2 - near_dist * near_dist) / (3.0f * near_dist * near_dist), 0.0f, 1.0f);
    if (scene.emitted >= scene.limit || opacity < 0.005f)
        return;
    particle_t *p = &scene.spray[scene.emitted++];
    *p = (particle_t){ .color = -1, .rgba = color, .alpha = opacity, .scale = size,
                       .brightness = 1.0f, .flags = PART_FLAG_WORLD_SCALE };
    if (additive)
        p->flags |= PART_FLAG_ADDITIVE;
    VectorCopy(pos, p->origin);
}

void R_Liquids_Splash(const vec3_t pos, float strength, float time)
{
    if (!scene.limit || !isfinite(strength) || !isfinite(time) || strength < 0.55f)
        return;
    float z;
    r_liquid_type_t type;
    int pool = R_Liquids_FindPool(pos, 36.0f, &z, &type);
    if (pool < 0 || type == R_LIQUID_TYPE_LAVA)
        return;
    splash_t *event = &scene.splash[scene.cursor++ % q_countof(scene.splash)];
    VectorCopy(pos, event->pos);
    event->pos[2] = z;
    event->time = time;
    event->strength = min(strength, 1.75f);
    event->returned = 0;
    event->pool = pool;
    vec3_t flow = {0};
    R_Liquids_WaterVelocity(pool, event->pos, flow);
    event->drift[0] = flow[0];
    event->drift[1] = flow[1];
}

static void draw_splashes(const refdef_t *fd)
{
    for (int i = 0; i < q_countof(scene.splash); ++i) {
        splash_t *event = &scene.splash[i];
        float age = fd->time - event->time;
        if (!event->strength || age < 0.0f || age > 0.85f ||
            DistanceSquared(fd->vieworg, event->pos) > 768.0f * 768.0f)
            continue;
        r_liquid_type_t type;
        if (R_Liquids_FindPool(event->pos, 1.0f, NULL, &type) < 0)
            continue;
        bool sticky = type == R_LIQUID_TYPE_SLIME || type == R_LIQUID_TYPE_BLOOD;
        color_t color = type == R_LIQUID_TYPE_SLIME ? COLOR_RGBA(160, 209, 64, 255)
                      : type == R_LIQUID_TYPE_BLOOD ? COLOR_RGBA(138, 42, 33, 255)
                      : COLOR_RGBA(182, 218, 226, 255);
        float speed = event->strength * (sticky ? 0.66f : 1.0f);
        int drops = (int)(18.0f * event->strength);
        for (int j = 0; j < drops; ++j) {
            unsigned seed = i * 89 + j * 5;
            float a = spray_random(seed + 1) * 6.2831853f;
            float vz = speed * (54.0f + spray_random(seed + 2) * 66.0f);
            float air = vz / 260.0f;
            float flight = min(age, air);
            float r = (28.0f + 31.0f * spray_random(seed + 3)) * flight * speed;
            vec3_t p = { event->pos[0] + cosf(a)*r + event->drift[0]*flight,
                         event->pos[1] + sinf(a)*r + event->drift[1]*flight,
                         event->pos[2] + age * (vz - 260.0f * age) };
            if (age < air) {
                float size = 0.22f + 0.55f * spray_random(seed + 4);
                float opacity = (0.26f + 0.42f * spray_random(seed + 5)) *
                                min(1.0f, (air - age) * 22.0f);
                spray(p, sticky ? size * 1.45f : size, opacity, color, false);
            } else if (!(event->returned & BIT(j))) {
                // Each ballistic arc lands once, even if the next draw
                // skips over its impact time. Never wet a different pool.
                event->returned |= BIT(j);
                p[2] = event->pos[2];
                if (R_Liquids_FindPool(p, 1.0f, NULL, NULL) == event->pool)
                    R_Liquids_InjectRippleImpulse(p, 8.0f, .0009f*vz);
            }
        }
    }
}

// Transport strip discharge down the falling sheet. Integrating gravity
// gives a higher propagation speed near the foot. Each lower row reads
// the previous tick of the row above, with weak cross-stream mixing.
static void advance_sheet(fall_t *f, float dt, float scale)
{
    enum { D = R_LIQUID_FILM_DIM };
    if (!f->running) {
        for (int y = 0; y < D; ++y)
            for (int x = 0; x < D; ++x)
                f->film[y][x] = 1;
        f->running = true;
        f->tick = 0;
        f->accumulator = 0;
    }
    float dz = max(1.0f, (f->top - f->start[2])/(D-1));
    f->accumulator += dt;
    while (f->accumulator + 1e-9 >= 1.0/60.0) {
        f->accumulator -= 1.0/60.0;
        for (int y = D-1; y > 0; y--) {
            float speed = sqrtf(64*64 + 2*520*dz*y);
            float w = min(1.0f, speed*scale/(60*dz));
            const float *src = f->film[y-1];
            for (int x = 0; x < D; x++) {
                float flux = .9f*src[x] + .05f*(src[max(x-1,0)] + src[min(x+1,D-1)]);
                f->film[y][x] += w*(flux - f->film[y][x]);
            }
        }
        float t = ++f->tick * (1.0f/60);
        for (int x = 0; x < D; x++) {
            // A pool at the lip can feed the sheet. Otherwise use the
            // mapped rate with varying inlet momentum along the width.
            float head = 0;
            int pool = f->lip_pool[x];
            if (pool >= 0) {
                vec3_t p, flow;
                LerpVector(f->start, f->end, x / (float)(D - 1), p);
                p[0] -= 12.0f * f->normal[0];
                p[1] -= 12.0f * f->normal[1];
                p[2] = f->lip_z[x];
                if (R_Liquids_WaterVelocity(pool, p, flow))
                    head = .03f * (flow[0] * f->normal[0] + flow[1] * f->normal[1]);
            }
            float inlet = 1 + .45f*sinf(6*t + x*1.45f) + .30f*cosf(12*t - x*.87f);
            f->film[0][x] = Q_clipf(inlet + head, .12f, 2);
        }
    }
}

float R_Liquids_Discharge(const r_liquid_drive_t *d)
{
    if (!d->sheet || d->sheet > scene.num_falls)
        return 1;
    const fall_t *fall = &scene.falls[d->sheet-1];
    if (!fall->running)
        return 1;
    const float *row = fall->film[R_LIQUID_FILM_DIM-1];
    float x = d->across*(R_LIQUID_FILM_DIM-1);
    int i = min((int)x, R_LIQUID_FILM_DIM-2);
    return row[i] + (row[i+1]-row[i])*(x-i);
}

static void update_sheets(const refdef_t *fd, float scale)
{
    int nearest[R_LIQUID_SHEETS], count = 0;
    float distance[R_LIQUID_SHEETS];
    float dt = isfinite(fd->frametime) ? Q_clipf(fd->frametime, 0, 4.0f/60) : 0;
    for (int i = 0; i < scene.num_falls; i++) {
        fall_t *f = &scene.falls[i];
        vec3_t mid;
        VectorAvg(f->start, f->end, mid);
        float d = DistanceSquared(mid, fd->vieworg);
        if (scale <= 0 || d > 720*720 || f->top <= f->start[2]) {
            f->running = false;
            continue;
        }
        advance_sheet(f, dt, scale);
        if (count == R_LIQUID_SHEETS && d >= distance[count-1])
            continue;
        int k = min(count, R_LIQUID_SHEETS-1);
        while (k && d < distance[k-1]) {
            nearest[k] = nearest[k-1];
            distance[k] = distance[k-1];
            k--;
        }
        nearest[k] = i;
        distance[k] = d;
        count = min(count+1, R_LIQUID_SHEETS);
    }
    for (int i = 0; i < count; i++) {
        const fall_t *f = &scene.falls[nearest[i]];
        vec4_t *s = &scene.banks.sheets[2*i];
        Vector4Set(s[0], f->start[0], f->start[1], f->end[0], f->end[1]);
        Vector4Set(s[1], f->start[2], f->top, f->normal[0], f->normal[1]);
        memcpy(&scene.banks.thickness[i*R_LIQUID_FILM_DIM*R_LIQUID_FILM_DIM/4],
               f->film, sizeof(f->film));
    }
}

static void flow_spray(const refdef_t *fd, bool detailed)
{
    for (int i = 0; i < scene.num_falls && scene.emitted < scene.limit; ++i) {
        const fall_t *f = &scene.falls[i];
        vec3_t mid;
        VectorAvg(f->start, f->end, mid);
        if (DistanceSquared(mid, fd->vieworg) > 720.0f * 720.0f)
            continue;
        float spread = .65f + f->rate*.05f;
        for (int j = 0; j < (detailed ? 60 : 45); ++j) {
            unsigned seed = i * 311 + j * 5;
            float u = spray_random(seed + 1);
            float t = fd->time * (1.2f + spray_random(seed + 2)) + spray_random(seed + 3);
            t -= floorf(t);
            bool mist = j < 30;
            float discharge = f->running ? f->film[R_LIQUID_FILM_DIM-1][(int)(u*(R_LIQUID_FILM_DIM-1))] : 1;
            vec3_t foot, flow;
            LerpVector(f->start, f->end, u, foot);
            if (!R_Liquids_WaterVelocity(f->pool, foot, flow))
                VectorClear(flow);
            vec3_t p;
            for (int k = 0; k < 2; ++k)
                p[k] = f->start[k] + (f->end[k] - f->start[k]) * u +
                       ((spray_random(seed + 4 + k) - 0.5f) * 30 + 8*f->normal[k] + flow[k]*.55f) *
                       spread * t * sqrtf(discharge);
            p[2] = f->start[2] + (mist ? 24.0f * t : 52.0f * t * (1.0f - t)) * sqrtf(discharge);
            spray(p, mist ? 6.0f + 17.0f * t : 0.82f, (mist ? 0.023f : 0.43f) * (1.0f - t),
                  COLOR_RGBA(165, 205, 221, 255), mist);
        }
    }
}

// Keep one nearby anchor per connected pool. Earlier events (the camera,
// actors and impacts) retain priority when the simulation budget is full.
static void activate_drives(const refdef_t *fd)
{
    struct { vec3_t point; int pool; float distance; } anchors[R_LIQUID_TILES];
    int count = 0;
    for (int i = -scene.num_falls; i < scene.count; i++) {
        vec3_t point;
        int pool;
        if (i < 0) {
            const fall_t *f = &scene.falls[-1-i];
            VectorAvg(f->start, f->end, point);
            pool = f->pool;
        } else {
            const pool_face_t *f = &scene.faces[i];
            if (!f->current[0] && !f->current[1])
                continue;
            VectorCopy(f->center, point);
            pool = f->parent;
        }
        float distance = DistanceSquared(point, fd->vieworg);
        if (distance > 720.0f*720.0f)
            continue;
        int k = 0;
        while (k < count && anchors[k].pool != pool)
            k++;
        if (k < count && anchors[k].distance <= distance)
            continue;
        if (k == count && k == R_LIQUID_TILES && anchors[k-1].distance <= distance)
            continue;
        if (k == count && count < R_LIQUID_TILES)
            count++;
        k = min(k, count-1);
        while (k > 0 && anchors[k-1].distance > distance) {
            anchors[k] = anchors[k-1];
            k--;
        }
        anchors[k].pool = pool;
        anchors[k].distance = distance;
        VectorCopy(point, anchors[k].point);
    }
    for (int i = 0; i < count; ++i)
        R_Liquids_ActivateFlow(anchors[i].point);
}

static void thermal_spray(const refdef_t *fd)
{
    for (int i = 0; i < scene.count && scene.emitted < scene.limit; ++i) {
        const pool_face_t *f = &scene.faces[i];
        bool hot = f->type == R_LIQUID_TYPE_LAVA;
        if (!hot && f->type != R_LIQUID_TYPE_SLIME)
            continue;
        const float *center = f->center;
        if (DistanceSquared(center, fd->vieworg) > 620.0f * 620.0f || fd->vieworg[2] < center[2])
            continue;
        float area = (f->maxs[0] - f->mins[0]) * (f->maxs[1] - f->mins[1]);
        int n = min(16, (int)min(area / 2600.0f + spray_random(i + 7), 16.0f));
        for (int j = 0; j < n; ++j) {
            unsigned seed = i * 131 + j * 13;
            float clock = fd->time * (0.32f + 0.21f * spray_random(seed + 1)) + spray_random(seed + 2);
            float age = clock - floorf(clock);
            seed += (unsigned)max(floorf(clock), 0.0f) * 97u;
            const float *a = pool_point(f, (int)(spray_random(seed + 3) * f->count));
            const float *b = pool_point(f, (int)(spray_random(seed + 4) * f->count));
            float u = spray_random(seed + 5), r = 0.16f + 0.8f * spray_random(seed + 6);
            vec3_t p;
            for (int k = 0; k < 2; ++k)
                p[k] = center[k] + (a[k] + (b[k] - a[k]) * u - center[k]) * r;
            p[0] += sinf(age * 6.0f + i) * age * 10.0f;
            p[2] = center[2] + age * (hot ? 69.0f : 23.0f);
            float opacity = 4.0f * age * (1.0f - age);
            if (hot) {
                spray(p, 0.52f + r * 0.55f, opacity, COLOR_RGBA(255, 113, 19, 255), true);
                if (u > 0.82f && age < 0.24f) {
                    p[2] = center[2] + age * (0.24f - age) * 1200.0f;
                    spray(p, 2.3f - 6.0f * age, 0.89f, COLOR_RGBA(255, 157, 49, 255), true);
                }
            } else {
                spray(p, 15.0f + 18.0f * age, opacity * 0.042f, COLOR_RGBA(135, 192, 66, 255), true);
            }
        }
    }
}

// The renderer resolves local animation/brush bounds without exposing a
// game module's entity layout. Project pitch and roll into yaw-aligned axes.
static bool body_bounds(const bsp_t *bsp, const entity_t *e, r_liquid_bounds_fn bounds,
                        body_t *body, vec3_t center, float *height)
{
    vec3_t lo, hi;
    if (!bounds || !bounds(NULL, e, bsp, lo, hi))
        return false;
    vec3_t axes[3], size;
    AngleVectors(e->angles, axes[0], axes[1], axes[2]);
    VectorInverse(axes[1]);
    VectorCopy(e->origin, center);
    for (int i = 0; i < 3; i++) {
        float scale = e->scale[i] ? e->scale[i] : 1;
        size[i] = .5f*(hi[i]-lo[i])*fabsf(scale);
        if (!isfinite(size[i]) || size[i] < 0 || size[i] > 1024)
            return false;
        VectorMA(center, .5f*(lo[i]+hi[i])*scale, axes[i], center);
    }
    float yaw = DEG2RAD(e->angles[1]);
    body->axis[0] = cosf(yaw);
    body->axis[1] = sinf(yaw);
    body->box = (e->model & BIT(31)) != 0;
    *height = 0;
    for (int i = 0; i < 3; i++) {
        float x = axes[i][0], y = axes[i][1];
        body->half[0] += size[i]*fabsf(x*body->axis[0] + y*body->axis[1]);
        body->half[1] += size[i]*fabsf(y*body->axis[0] - x*body->axis[1]);
        *height += size[i]*fabsf(axes[i][2]);
    }
    return isfinite(*height) && *height >= 1 && body->half[0] >= 1 && body->half[1] >= 1;
}

// Stamp the instantaneous waterline separately from the static wet mask.
// A stopped mover still diverts a stream, and a departed one leaves no dam.
void R_Liquids_ApplyBodies(r_liquid_ripple_sim_t *sim, int pool)
{
    if (!sim->columns)
        return;
    int n = sim->dim;
    if (sim->covered) {
        for (int i = 0; i < n*n; i++)
            sim->columns[i].cover = 0;
        sim->covered = false;
    }
    for (int b = 0; b < scene.body_count; b++) {
        const body_t *body = &scene.bodies[b];
        if (body->pool != pool)
            continue;
        float dx = sim->cell_size;
        float cx = body->center[0]/dx - sim->origin_ix;
        float cy = body->center[1]/dx - sim->origin_iy;
        float range = (body->half[0]+body->half[1])/dx + 1;
        int x0 = (int)Q_clipf(cx-range, 1, n-2), x1 = (int)Q_clipf(cx+range, 1, n-2);
        int y0 = (int)Q_clipf(cy-range, 1, n-2), y1 = (int)Q_clipf(cy+range, 1, n-2);
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                int i = y*n+x;
                if (sim->obstacle[i])
                    continue;
                float u = (x+.5f-cx)*dx, v = (y+.5f-cy)*dx;
                float a = fabsf(u*body->axis[0]+v*body->axis[1])/body->half[0];
                float d = fabsf(v*body->axis[0]-u*body->axis[1])/body->half[1];
                float r = body->box ? max(a,d) : sqrtf(a*a+d*d);
                float edge = (1-r)*min(body->half[0], body->half[1])/dx;
                byte cover = (byte)(255*body->immersion*Q_clipf(.5f+edge, 0, 1));
                sim->columns[i].cover = max(sim->columns[i].cover, cover);
                sim->covered |= cover != 0;
            }
        }
    }
}

static void actor_wakes(const bsp_t *bsp, const refdef_t *fd, r_liquid_bounds_fn bounds)
{
    if (!fd->entities || !scene.count)
        return;
    for (int i = 0; i < fd->num_entities; ++i) {
        const entity_t *e = &fd->entities[i];
        if (e->id <= 0 || !e->model || (e->flags & (RF_VIEWERMODEL | RF_WEAPONMODEL | RF_BEAM)) ||
            (!(e->model & BIT(31)) && DistanceSquared(e->origin, fd->vieworg) > 600.0f*600.0f))
            continue;
        body_t body = {0};
        vec3_t center;
        float height;
        bool resolved = body_bounds(bsp, e, bounds, &body, center, &height);
        if (!resolved) {
            VectorCopy(e->origin, center);
            height = 24;
        }
        if (DistanceSquared(center, fd->vieworg) > 720.0f*720.0f)
            continue;
        float z;
        r_liquid_type_t type;
        int pool = R_Liquids_FindPool(center, height, &z, &type);
        actor_t *a = &scene.actors[e->id % q_countof(scene.actors)];
        float dt = fd->time - a->time;
        float bottom = center[2]-height;
        if (pool >= 0 && type != R_LIQUID_TYPE_LAVA) {
            float immersion = Q_clipf((z-bottom)/min(height, 12.0f), 0, 1);
            if (resolved && scene.body_count < q_countof(scene.bodies)) {
                body.pool = pool;
                body.center[0] = center[0];
                body.center[1] = center[1];
                body.immersion = immersion;
                scene.bodies[scene.body_count++] = body;
            }
            if (a->id == e->id && dt > 0 && dt < .24f) {
                float travel = Distance(center, a->pos);
                if (travel > dt*12 && travel <= 96) {
                    vec3_t p = {center[0], center[1], z};
                    if (a->bottom > z && bottom <= z) {
                        R_Liquids_InjectRippleImpulse(p, 30, .98f);
                        R_Liquids_Splash(p, .84f, fd->time);
                    } else if (fabsf(bottom-a->bottom) > .5f) {
                        R_Liquids_InjectRippleImpulse(p, 20, (a->bottom-bottom)*.08f);
                    }
                    float radius = resolved ? sqrtf(body.half[0]*body.half[1]) : 11.5f;
                    R_Liquids_DisplaceBody(a->pos, p, Q_clipf(radius, 4, 42), 1.2f*immersion);
                }
            }
        } else if (pool < 0 && bsp->nodes && a->id == e->id && dt > 0 && dt < .24f &&
                   DistanceSquared(center, a->pos) > dt*dt*144) {
            const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, center);
            if (leaf && (leaf->contents[0] & MASK_WATER))
                R_Liquids_Swim(a->pos, center, resolved ? Q_clipf(height, 12, 42) : 24);
        }
        a->id = e->id;
        a->time = fd->time;
        a->bottom = bottom;
        VectorCopy(center, a->pos);
    }
}

static void append_spray(refdef_t *fd)
{
    if (!scene.emitted || fd->num_particles < 0 || fd->num_particles >= MAX_PARTICLES ||
        (fd->num_particles && (!fd->particles || fd->particles == scene.combined)))
        return;
    int count = min(fd->num_particles + scene.emitted, MAX_PARTICLES);
    if (scene.capacity < count) {
        int capacity = min(count + 128, MAX_PARTICLES);
        particle_t *p = realloc(scene.combined, sizeof(*p) * capacity);
        if (!p) return;
        scene.combined = p;
        scene.capacity = capacity;
    }
    if (fd->num_particles)
        memcpy(scene.combined, fd->particles, sizeof(particle_t) * fd->num_particles);
    memcpy(scene.combined + fd->num_particles, scene.spray, sizeof(particle_t) * (count - fd->num_particles));
    fd->particles = scene.combined;
    fd->num_particles = count;
}

r_liquid_type_t R_Liquids_CameraMedium(const bsp_t *bsp, const refdef_t *fd)
{
    if (!fd || (fd->rdflags & RDF_NOWORLDMODEL))
        return R_LIQUID_TYPE_NONE;
    int contents = 0;
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (bsp && bsp->nodes) {
        const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, fd->vieworg);
        if (leaf)
            contents = leaf->contents[0];
    }
#else
    (void)bsp;
#endif
    if (!(fd->rdflags & RDF_UNDERWATER) && !(contents & MASK_WATER))
        return R_LIQUID_TYPE_NONE;
    if (contents & CONTENTS_LAVA) return R_LIQUID_TYPE_LAVA;
    if (contents & CONTENTS_SLIME) return R_LIQUID_TYPE_SLIME;
    return R_LIQUID_TYPE_WATER;
}

static void underwater_column(const bsp_t *bsp, const refdef_t *fd, r_liquid_type_t type)
{
    // Stop at the first exit, including a solid overhead platform. A pool
    // directly above this one must not increase the traversed water column.
    float depth = 96.0f;
    r_liquid_type_t surface_type;
    float z;
    if (R_Liquids_FindPool(fd->vieworg, 512.0f, &z, &surface_type) >= 0 && z >= fd->vieworg[2]) {
        depth = z - fd->vieworg[2];
        if (type == R_LIQUID_TYPE_WATER && surface_type == R_LIQUID_TYPE_BLOOD)
            type = surface_type;
    }
#ifndef FNTECH2_JOBS_TEST_ONLY
    if (bsp && bsp->nodes) {
        for (float dz = 2.0f; dz <= depth; dz += 8.0f) {
            vec3_t p = { fd->vieworg[0], fd->vieworg[1], fd->vieworg[2] + dz };
            const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, p);
            if (!leaf || !(leaf->contents[0] & MASK_WATER)) {
                depth = dz;
                break;
            }
        }
    }
#else
    (void)bsp;
#endif
    scene.banks.info[2] = max(depth, 0.25f);
    scene.banks.info[3] = R_Liquids_KindToShaderFloat(type) + 1.0f;
}

static void suspended_motes(const bsp_t *bsp, const refdef_t *fd)
{
    if (!bsp->nodes || scene.banks.info[3] <= 0.0f || scene.banks.info[3] == 3.0f) {
        memset(scene.motes, 0, sizeof(scene.motes));
        return;
    }
    vec3_t surface = {fd->vieworg[0], fd->vieworg[1], fd->vieworg[2] + scene.banks.info[2]};
    int pool = R_Liquids_FindPool(surface, 10, NULL, NULL);
    float dt = isfinite(fd->frametime) ? Q_clipf(fd->frametime, 0, 4.0f/60) : 0;
    for (int i = 0; i < q_countof(scene.motes); i++) {
        mote_t *m = &scene.motes[i];
        bool bubble = i % 7 == 0;
        if (!m->valid) {
            for (int k = 0; k < 3; k++) {
                float p = spray_random(i*11u + k+1)*218;
                m->pos[k] = p - 218*floorf((p - fd->vieworg[k])/218 + .5f);
            }
        }
        vec3_t flow = {0};
        bool moving = m->valid && pool >= 0 && R_Liquids_WaterVelocity(pool, m->pos, flow);
        if (moving)
            VectorMA(m->pos, dt, flow, m->pos);
        m->pos[2] += dt * (bubble ? 18.0f : 1.6f);
        float d = DistanceSquared(m->pos, fd->vieworg);
        const mleaf_t *leaf = BSP_PointLeaf(bsp->nodes, m->pos);
        m->valid = d < 11236 && leaf && (leaf->contents[0] & MASK_WATER);
        if (!m->valid) {
            if (moving && bubble && leaf && !(leaf->contents[0] & CONTENTS_SOLID) &&
                !(leaf->contents[0] & MASK_WATER) && R_Liquids_FindPool(m->pos, 3, NULL, NULL) == pool)
                R_Liquids_InjectRippleImpulse(m->pos, 8, .025f);
            continue;
        }
        if (d < 64)
            continue;
        float fade = min((d - 64.0f) / 336.0f, 1.0f) * (1.0f - d / 11236.0f);
        spray(m->pos, bubble ? .58f : .28f, fade * (bubble ? .39f : .21f),
              COLOR_RGBA(175, 223, 224, 255), true);
    }
}

void R_Liquids_PrepareScene(const bsp_t *bsp, refdef_t *fd, const r_liquid_config_t *cfg,
                            r_liquid_bounds_fn bounds)
{
    scene.limit = 0;
    scene.body_count = 0;
    memset(&scene.banks, 0, sizeof(scene.banks));
    if (!bsp || !fd || !cfg || cfg->quality == R_LIQUID_QUALITY_CLASSIC || (fd->rdflags & RDF_NOWORLDMODEL))
        return;
    const int quality = cfg->quality;
    if (quality < R_LIQUID_QUALITY_HIGH && !cfg->ripples_enabled)
        return;
    if (!scene.built)
        collect_pools(bsp);
    if (quality >= R_LIQUID_QUALITY_HIGH)
        select_banks(fd);
    if (!isfinite(fd->time) || fabsf(fd->time) > 1e7f)
        return;
    if (quality >= R_LIQUID_QUALITY_HIGH)
        scene.limit = quality == R_LIQUID_QUALITY_ULTRA ? MAX_SPRAY : MAX_SPRAY / 2;
    scene.emitted = 0;
    VectorCopy(fd->vieworg, scene.eye);
    r_liquid_type_t medium = R_Liquids_CameraMedium(bsp, fd);
    if (scene.limit && medium != R_LIQUID_TYPE_NONE && cfg->underwater_fx)
        underwater_column(bsp, fd, medium);
    if (fd->time < scene.last_time || fd->time - scene.last_time > .5f) {
        memset(scene.motes, 0, sizeof(scene.motes));
        for (int i = 0; i < scene.num_falls; i++)
            scene.falls[i].running = false;
    }
    scene.last_time = fd->time;
    update_sheets(fd, cfg->ripples_enabled && scene.limit ? cfg->flow_advection : 0);
    if (cfg->ripples_enabled) {
        R_Liquids_UpdateCameraRipples(bsp, fd->vieworg, medium != R_LIQUID_TYPE_NONE, fd->time);
        actor_wakes(bsp, fd, bounds);
        if (cfg->flow_advection > 0)
            activate_drives(fd);
    }
    if (scene.limit) {
        draw_splashes(fd);
        flow_spray(fd, cfg->ambient_flow_splashes);
        if (quality >= R_LIQUID_QUALITY_ULTRA)
            suspended_motes(bsp, fd);
        thermal_spray(fd);
        append_spray(fd);
    }
    R_Liquids_UpdateRippleSim(bsp, fd, cfg, &scene.banks);
}
