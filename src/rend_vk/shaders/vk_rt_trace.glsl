// Copyright (C) 2026 fnTech2 contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// Unified ray traversal for both Hardware Ray Tracing (VK_KHR_ray_query)
// and Compute-Shader Binned-SAH BVH fallback (Win32 x86 & non-HW-RT GPUs).
// Requires vk_rt_common.glsl to be included beforehand.

#ifndef VK_RT_TRACE_GLSL
#define VK_RT_TRACE_GLSL

bool rt_accept_candidate(uint instance_id, uint tri_idx, vec2 bary,
                         bool primary_ray, bool shadow_ray, bool is_sun_ray) {
    // Read mat_id and flags first (8 bytes) — avoid fetching 3 vertices (144 bytes)
    // unless this triangle is actually alpha-tested.
    uvec4 tdata = (instance_id == 0u)
        ? u_world_tris.tris[tri_idx].data
        : u_dyn_tris.tris[tri_idx].data;
    uint mat_id = min(tdata.w, max(u_frame.counts.w, 1u) - 1u);
    RtMaterial mat = u_materials.mats[mat_id];
    uint mf = mat.flags_pad.x;

    // First-person player body is invisible to primary camera rays but casts
    // shadows and appears in reflections.
    if (primary_ray && (mf & RT_MAT_VIEWERBODY) != 0u) {
        return false;
    }

    // When Hybrid RT defers enhanced raster liquids to the post-opaque pass,
    // opaque primary-ray matching must pass through RT_MAT_LIQUID triangles so
    // shallow shoreline underwater floors are never intercepted as liquid hits.
    if (primary_ray && (u_frame.flags.x & RT_FLAG_RASTER_LIQUIDS) != 0u &&
        (mf & RT_MAT_LIQUID) != 0u) {
        return false;
    }

    if (shadow_ray) {
        if ((mf & RT_MAT_NOSHADOW) != 0u) {
            return false;
        }
        // Water lets sunlight and local lights pass through; lava/opaque blocks.
        if ((mf & RT_MAT_WATER) != 0u || (mf & RT_MAT_TRANS) != 0u) {
            return false;
        }
        // For local point/spot/emissive lights, sky brushes and emissive light
        // fixtures themselves should not self-occlude nearby lights; for Sun rays
        // we DO accept sky brushes as closest hits so rooms behind sky brushes
        // never falsely occlude outdoor sunlight!
        if (!is_sun_ray && (mf & (RT_MAT_SKY | RT_MAT_EMISSIVE)) != 0u) {
            return false;
        }
    }

    if ((mf & RT_MAT_ALPHATEST) != 0u) {
        RtVertex v0, v1, v2;
        if (instance_id == 0u) {
            v0 = u_world_verts.verts[tdata.x];
            v1 = u_world_verts.verts[tdata.y];
            v2 = u_world_verts.verts[tdata.z];
        } else {
            v0 = u_dyn_verts.verts[tdata.x];
            v1 = u_dyn_verts.verts[tdata.y];
            v2 = u_dyn_verts.verts[tdata.z];
        }
        float b1 = bary.x;
        float b2 = bary.y;
        float b0 = max(0.0, 1.0 - b1 - b2);
        vec2 uv = vec2(v0.pos_u.w, v0.norm_v.w) * b0 +
                  vec2(v1.pos_u.w, v1.norm_v.w) * b1 +
                  vec2(v2.pos_u.w, v2.norm_v.w) * b2;
        float alpha = rt_sample_tex_raw(mat.tex_ids.x, uv).a;
        if (alpha <= 0.5) {
            return false;
        }
    }
    return true;
}

#ifdef VK_RT_HARDWARE

layout(set = 1, binding = 0) uniform accelerationStructureEXT u_tlas;

uint rt_hw_map_tri_idx(uint inst, uint geom_idx, uint prim_idx) {
    if (geom_idx == 0u) {
        return prim_idx;
    }
    return prim_idx + ((inst == 0u) ? rt_world_opaque_tris() : rt_dyn_opaque_tris());
}

RtHit rt_trace_closest(vec3 origin, vec3 dir, float t_min, float t_max, bool primary_ray) {
    RtHit h;
    h.hit = false;
    h.t = t_max;
    h.instance_id = 0u;
    h.tri_idx = 0u;
    h.bary = vec2(0.0);
    h.front_face = true;

    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, u_tlas, gl_RayFlagsNoneEXT, 0xFFu, origin, t_min, dir, t_max);
    // Geometry 0 (95%+ opaque tris) commits directly in fixed-function RT cores;
    // only Geometry 1 (special/cutout/sky/liquid) enters this loop.
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(rq, false));
            uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
            uint tidx = rt_hw_map_tri_idx(inst, geom, prim);
            vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
            if (rt_accept_candidate(inst, tidx, bary, primary_ray, false, false)) {
                rayQueryConfirmIntersectionEXT(rq);
            }
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        h.hit = true;
        h.t = rayQueryGetIntersectionTEXT(rq, true);
        h.instance_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
        uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(rq, true));
        uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
        h.tri_idx = rt_hw_map_tri_idx(h.instance_id, geom, prim);
        h.bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
        h.front_face = rayQueryGetIntersectionFrontFaceEXT(rq, true);
    }
    return h;
}

RtHit rt_trace_liquid_primary(vec3 origin, vec3 dir, float t_min, float t_max) {
    RtHit h;
    h.hit = false;
    h.t = t_max;
    h.instance_id = 0u;
    h.tri_idx = 0u;
    h.bary = vec2(0.0);
    h.front_face = true;

    rayQueryEXT rq;
    // Skip Geometry 0 (opaque triangles) in fixed-function RT cores; liquids live in Geometry 1.
    rayQueryInitializeEXT(rq, u_tlas, gl_RayFlagsCullOpaqueEXT, 0xFFu, origin, t_min, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(rq, false));
            uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
            uint tidx = rt_hw_map_tri_idx(inst, geom, prim);
            uvec4 tdata = (inst == 0u)
                ? u_world_tris.tris[tidx].data
                : u_dyn_tris.tris[tidx].data;
            uint mat_id = min(tdata.w, max(u_frame.counts.w, 1u) - 1u);
            if ((u_materials.mats[mat_id].flags_pad.x & RT_MAT_LIQUID) != 0u) {
                rayQueryConfirmIntersectionEXT(rq);
            }
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) != gl_RayQueryCommittedIntersectionNoneEXT) {
        h.hit = true;
        h.t = rayQueryGetIntersectionTEXT(rq, true);
        h.instance_id = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
        uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(rq, true));
        uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
        h.tri_idx = rt_hw_map_tri_idx(h.instance_id, geom, prim);
        h.bary = rayQueryGetIntersectionBarycentricsEXT(rq, true);
        h.front_face = rayQueryGetIntersectionFrontFaceEXT(rq, true);
    }
    return h;
}

float rt_trace_shadow(vec3 origin, vec3 dir, float t_min, float t_max, bool is_sun_ray) {
    if (t_max <= t_min) {
        return 1.0;
    }
    uint rflags = is_sun_ray ? gl_RayFlagsNoneEXT : gl_RayFlagsTerminateOnFirstHitEXT;
    rayQueryEXT rq;
    rayQueryInitializeEXT(rq, u_tlas, rflags, 0xFFu, origin, t_min, dir, t_max);
    while (rayQueryProceedEXT(rq)) {
        if (rayQueryGetIntersectionTypeEXT(rq, false) == gl_RayQueryCandidateIntersectionTriangleEXT) {
            uint inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, false);
            uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(rq, false));
            uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, false));
            uint tidx = rt_hw_map_tri_idx(inst, geom, prim);
            vec2 bary = rayQueryGetIntersectionBarycentricsEXT(rq, false);
            if (rt_accept_candidate(inst, tidx, bary, false, true, is_sun_ray)) {
                rayQueryConfirmIntersectionEXT(rq);
            }
        }
    }
    if (rayQueryGetIntersectionTypeEXT(rq, true) == gl_RayQueryCommittedIntersectionNoneEXT) {
        return 1.0;
    }
    if (is_sun_ray) {
        uint geom = uint(rayQueryGetIntersectionGeometryIndexEXT(rq, true));
        if (geom == 0u) {
            return 0.0; // Geometry 0 is guaranteed opaque (never sky)
        }
        uint inst = rayQueryGetIntersectionInstanceCustomIndexEXT(rq, true);
        uint prim = uint(rayQueryGetIntersectionPrimitiveIndexEXT(rq, true));
        uint tidx = rt_hw_map_tri_idx(inst, geom, prim);
        uint mat_id = (inst == 0u) ? u_world_tris.tris[tidx].data.w : u_dyn_tris.tris[tidx].data.w;
        mat_id = min(mat_id, max(u_frame.counts.w, 1u) - 1u);
        if ((u_materials.mats[mat_id].flags_pad.x & RT_MAT_SKY) != 0u) {
            return 1.0;
        }
    }
    return 0.0;
}

#else // Compute-Shader Binned-SAH BVH Traversal

struct RtBvhNode {
    vec4 bmin_first; // xyz = bmin, w = floatBits(first_child_or_tri)
    vec4 bmax_count; // xyz = bmax, w = floatBits(tri_count)
};

struct RtBvhTri {
    vec4 p0_idx;  // xyz = p0, w = floatBits(tri_index)
    vec4 e1_flg;  // xyz = e1, w = floatBits(flags)
    vec4 e2_mat;  // xyz = e2, w = floatBits(mat_id)
};

layout(std430, set = 1, binding = 0) readonly buffer WorldBvhNodes { RtBvhNode nodes[]; } u_world_bvh_nodes;
layout(std430, set = 1, binding = 1) readonly buffer WorldBvhTris  { RtBvhTri  tris[];  } u_world_bvh_tris;
layout(std430, set = 1, binding = 2) readonly buffer DynBvhNodes   { RtBvhNode nodes[]; } u_dyn_bvh_nodes;
layout(std430, set = 1, binding = 3) readonly buffer DynBvhTris    { RtBvhTri  tris[];  } u_dyn_bvh_tris;

const uint RT_BVH_STACK_CAP = 48u;
const float RT_BVH_EDGE_EPS = 1e-6;

float rt_sw_box(vec3 orig, vec3 inv_dir, vec3 bmin, vec3 bmax, float t_min, float t_max) {
    vec3 t0 = (bmin - orig) * inv_dir;
    vec3 t1 = (bmax - orig) * inv_dir;
    vec3 lo = min(t0, t1);
    vec3 hi = max(t0, t1);
    float enter = max(max(lo.x, lo.y), max(lo.z, t_min));
    float leave = min(min(hi.x, hi.y), min(hi.z, t_max));
    return enter <= leave ? enter : -1.0;
}

bool rt_sw_tri(vec3 orig, vec3 dir, vec3 p0, vec3 e1, vec3 e2,
               float t_min, float t_max,
               out float t, out vec2 bary, out bool front) {
    vec3 p = cross(dir, e2);
    float det = dot(e1, p);
    t = 0.0;
    bary = vec2(0.0);
    front = false;
    if (abs(det) < 1e-12) {
        return false;
    }
    float inv_det = 1.0 / det;
    vec3 s = orig - p0;
    float u = dot(s, p) * inv_det;
    if (u < -RT_BVH_EDGE_EPS || u > 1.0 + RT_BVH_EDGE_EPS) {
        return false;
    }
    vec3 q = cross(s, e1);
    float v = dot(dir, q) * inv_det;
    if (v < -RT_BVH_EDGE_EPS || u + v > 1.0 + RT_BVH_EDGE_EPS) {
        return false;
    }
    t = dot(e2, q) * inv_det;
    if (!(t > t_min && t < t_max)) {
        return false;
    }
    bary = clamp(vec2(u, v), vec2(0.0), vec2(1.0));
    front = det < 0.0;
    return true;
}

void rt_sw_traverse_instance(uint inst, uint node_count,
                             vec3 orig, vec3 dir, vec3 inv_dir,
                             float t_min, bool any_hit,
                             bool primary_ray, bool shadow_ray, bool is_sun_ray,
                             inout RtHit best_hit) {
    if (node_count == 0u) {
        return;
    }
    RtBvhNode root = (inst == 0u) ? u_world_bvh_nodes.nodes[0] : u_dyn_bvh_nodes.nodes[0];
    if (rt_sw_box(orig, inv_dir, root.bmin_first.xyz, root.bmax_count.xyz, t_min, best_hit.t) < 0.0) {
        return;
    }

    uint stack_node[RT_BVH_STACK_CAP];
    float stack_dist[RT_BVH_STACK_CAP];
    uint sp = 0u;
    uint cur = 0u;

    for (;;) {
        RtBvhNode node = (inst == 0u) ? u_world_bvh_nodes.nodes[cur] : u_dyn_bvh_nodes.nodes[cur];
        uint first = floatBitsToUint(node.bmin_first.w);
        uint count = floatBitsToUint(node.bmax_count.w);

        if (count == 0u) {
            RtBvhNode nl = (inst == 0u) ? u_world_bvh_nodes.nodes[first]      : u_dyn_bvh_nodes.nodes[first];
            RtBvhNode nr = (inst == 0u) ? u_world_bvh_nodes.nodes[first + 1u] : u_dyn_bvh_nodes.nodes[first + 1u];
            float tl = rt_sw_box(orig, inv_dir, nl.bmin_first.xyz, nl.bmax_count.xyz, t_min, best_hit.t);
            float tr = rt_sw_box(orig, inv_dir, nr.bmin_first.xyz, nr.bmax_count.xyz, t_min, best_hit.t);
            if (tl >= 0.0 && tr >= 0.0) {
                bool l_near = tl <= tr;
                if (sp < RT_BVH_STACK_CAP) {
                    stack_node[sp] = l_near ? (first + 1u) : first;
                    stack_dist[sp] = l_near ? tr : tl;
                    sp++;
                }
                cur = l_near ? first : (first + 1u);
                continue;
            }
            if (tl >= 0.0) { cur = first; continue; }
            if (tr >= 0.0) { cur = first + 1u; continue; }
        } else {
            uint end = first + count;
            for (uint ti = first; ti < end; ++ti) {
                RtBvhTri tri = (inst == 0u) ? u_world_bvh_tris.tris[ti] : u_dyn_bvh_tris.tris[ti];
                float ht;
                vec2 hb;
                bool hf;
                if (rt_sw_tri(orig, dir, tri.p0_idx.xyz, tri.e1_flg.xyz, tri.e2_mat.xyz,
                              t_min, best_hit.t, ht, hb, hf)) {
                    uint src_tri = floatBitsToUint(tri.p0_idx.w);
                    uint tri_flags = floatBitsToUint(tri.e1_flg.w);
                    // Inline fast-accept for 95%+ pure opaque triangles (zero extra SSBO reads!)
                    bool accepted = ((tri_flags & RT_MAT_SPECIAL_MASK) == 0u) ||
                                    rt_accept_candidate(inst, src_tri, hb, primary_ray, shadow_ray, is_sun_ray);
                    if (accepted) {
                        best_hit.hit = true;
                        best_hit.t = ht;
                        best_hit.instance_id = inst;
                        best_hit.tri_idx = src_tri;
                        best_hit.bary = hb;
                        best_hit.front_face = hf;
                        if (any_hit) {
                            return;
                        }
                    }
                }
            }
        }

        bool popped = false;
        while (sp > 0u) {
            sp--;
            if (stack_dist[sp] <= best_hit.t) {
                cur = stack_node[sp];
                popped = true;
                break;
            }
        }
        if (!popped) {
            break;
        }
    }
}

RtHit rt_trace_closest(vec3 origin, vec3 dir, float t_min, float t_max, bool primary_ray) {
    RtHit h;
    h.hit = false;
    h.t = t_max;
    h.instance_id = 0u;
    h.tri_idx = 0u;
    h.bary = vec2(0.0);
    h.front_face = true;

    vec3 sdir = vec3(
        abs(dir.x) > 1e-12 ? dir.x : (dir.x < 0.0 ? -1e-12 : 1e-12),
        abs(dir.y) > 1e-12 ? dir.y : (dir.y < 0.0 ? -1e-12 : 1e-12),
        abs(dir.z) > 1e-12 ? dir.z : (dir.z < 0.0 ? -1e-12 : 1e-12));
    vec3 inv_dir = 1.0 / sdir;

    rt_sw_traverse_instance(0u, u_frame.bvh_counts.x, origin, dir, inv_dir,
                            t_min, false, primary_ray, false, false, h);
    if ((u_frame.flags.x & RT_FLAG_HAS_DYN) != 0u && u_frame.bvh_counts.y > 0u) {
        rt_sw_traverse_instance(1u, u_frame.bvh_counts.y, origin, dir, inv_dir,
                                t_min, false, primary_ray, false, false, h);
    }
    return h;
}

void rt_sw_traverse_liquid_instance(uint inst, uint node_count,
                                    vec3 orig, vec3 dir, vec3 inv_dir,
                                    float t_min, inout RtHit best_hit) {
    if (node_count == 0u) {
        return;
    }
    RtBvhNode root = (inst == 0u) ? u_world_bvh_nodes.nodes[0] : u_dyn_bvh_nodes.nodes[0];
    if (rt_sw_box(orig, inv_dir, root.bmin_first.xyz, root.bmax_count.xyz, t_min, best_hit.t) < 0.0) {
        return;
    }

    uint stack_node[RT_BVH_STACK_CAP];
    float stack_dist[RT_BVH_STACK_CAP];
    uint sp = 0u;
    uint cur = 0u;

    for (;;) {
        RtBvhNode node = (inst == 0u) ? u_world_bvh_nodes.nodes[cur] : u_dyn_bvh_nodes.nodes[cur];
        uint first = floatBitsToUint(node.bmin_first.w);
        uint count = floatBitsToUint(node.bmax_count.w);

        if (count == 0u) {
            RtBvhNode nl = (inst == 0u) ? u_world_bvh_nodes.nodes[first]      : u_dyn_bvh_nodes.nodes[first];
            RtBvhNode nr = (inst == 0u) ? u_world_bvh_nodes.nodes[first + 1u] : u_dyn_bvh_nodes.nodes[first + 1u];
            float tl = rt_sw_box(orig, inv_dir, nl.bmin_first.xyz, nl.bmax_count.xyz, t_min, best_hit.t);
            float tr = rt_sw_box(orig, inv_dir, nr.bmin_first.xyz, nr.bmax_count.xyz, t_min, best_hit.t);
            if (tl >= 0.0 && tr >= 0.0) {
                bool l_near = tl <= tr;
                if (sp < RT_BVH_STACK_CAP) {
                    stack_node[sp] = l_near ? (first + 1u) : first;
                    stack_dist[sp] = l_near ? tr : tl;
                    sp++;
                }
                cur = l_near ? first : (first + 1u);
                continue;
            }
            if (tl >= 0.0) { cur = first; continue; }
            if (tr >= 0.0) { cur = first + 1u; continue; }
        } else {
            uint end = first + count;
            for (uint ti = first; ti < end; ++ti) {
                RtBvhTri tri = (inst == 0u) ? u_world_bvh_tris.tris[ti] : u_dyn_bvh_tris.tris[ti];
                if ((floatBitsToUint(tri.e1_flg.w) & RT_MAT_LIQUID) == 0u) {
                    continue;
                }
                float ht;
                vec2 hb;
                bool hf;
                if (rt_sw_tri(orig, dir, tri.p0_idx.xyz, tri.e1_flg.xyz, tri.e2_mat.xyz,
                              t_min, best_hit.t, ht, hb, hf)) {
                    best_hit.hit = true;
                    best_hit.t = ht;
                    best_hit.instance_id = inst;
                    best_hit.tri_idx = floatBitsToUint(tri.p0_idx.w);
                    best_hit.bary = hb;
                    best_hit.front_face = hf;
                }
            }
        }

        bool popped = false;
        while (sp > 0u) {
            sp--;
            if (stack_dist[sp] <= best_hit.t) {
                cur = stack_node[sp];
                popped = true;
                break;
            }
        }
        if (!popped) {
            break;
        }
    }
}

RtHit rt_trace_liquid_primary(vec3 origin, vec3 dir, float t_min, float t_max) {
    RtHit h;
    h.hit = false;
    h.t = t_max;
    h.instance_id = 0u;
    h.tri_idx = 0u;
    h.bary = vec2(0.0);
    h.front_face = true;

    vec3 sdir = vec3(
        abs(dir.x) > 1e-12 ? dir.x : (dir.x < 0.0 ? -1e-12 : 1e-12),
        abs(dir.y) > 1e-12 ? dir.y : (dir.y < 0.0 ? -1e-12 : 1e-12),
        abs(dir.z) > 1e-12 ? dir.z : (dir.z < 0.0 ? -1e-12 : 1e-12));
    vec3 inv_dir = 1.0 / sdir;

    rt_sw_traverse_liquid_instance(0u, u_frame.bvh_counts.x, origin, dir, inv_dir, t_min, h);
    if ((u_frame.flags.x & RT_FLAG_HAS_DYN) != 0u && u_frame.bvh_counts.y > 0u) {
        rt_sw_traverse_liquid_instance(1u, u_frame.bvh_counts.y, origin, dir, inv_dir, t_min, h);
    }
    return h;
}

float rt_trace_shadow(vec3 origin, vec3 dir, float t_min, float t_max, bool is_sun_ray) {
    if (t_max <= t_min) {
        return 1.0;
    }
    RtHit h;
    h.hit = false;
    h.t = t_max;
    h.instance_id = 0u;
    h.tri_idx = 0u;
    h.bary = vec2(0.0);
    h.front_face = true;

    vec3 sdir = vec3(
        abs(dir.x) > 1e-12 ? dir.x : (dir.x < 0.0 ? -1e-12 : 1e-12),
        abs(dir.y) > 1e-12 ? dir.y : (dir.y < 0.0 ? -1e-12 : 1e-12),
        abs(dir.z) > 1e-12 ? dir.z : (dir.z < 0.0 ? -1e-12 : 1e-12));
    vec3 inv_dir = 1.0 / sdir;

    bool any_hit = !is_sun_ray;
    rt_sw_traverse_instance(0u, u_frame.bvh_counts.x, origin, dir, inv_dir,
                            t_min, any_hit, false, true, is_sun_ray, h);
    if (any_hit && h.hit) {
        return 0.0;
    }
    if ((u_frame.flags.x & RT_FLAG_HAS_DYN) != 0u && u_frame.bvh_counts.y > 0u) {
        rt_sw_traverse_instance(1u, u_frame.bvh_counts.y, origin, dir, inv_dir,
                                t_min, any_hit, false, true, is_sun_ray, h);
    }
    if (!h.hit) {
        return 1.0;
    }
    if (is_sun_ray) {
        uint mat_id = (h.instance_id == 0u) ? u_world_tris.tris[h.tri_idx].data.w
                                            : u_dyn_tris.tris[h.tri_idx].data.w;
        mat_id = min(mat_id, max(u_frame.counts.w, 1u) - 1u);
        if ((u_materials.mats[mat_id].flags_pad.x & RT_MAT_SKY) != 0u) {
            return 1.0;
        }
    }
    return 0.0;
}

#endif // VK_RT_HARDWARE

// ============================================================================
// Direct Lighting Evaluation (Soft Sun + RIS Local/Dynamic/Emissive Lights)
// ============================================================================

void rt_eval_direct_lighting_ex(vec3 pos, vec3 geo_n, vec3 N, vec3 V,
                                vec3 f0, float roughness,
                                uvec2 px, uint frame_idx, inout uint rng,
                                uint max_ris_m, bool eval_live_dlights,
                                out vec3 out_diff, out vec3 out_spec,
                                out float out_sun_vis) {
    out_diff = vec3(0.0);
    out_spec = vec3(0.0);
    out_sun_vis = 1.0;

    vec3 ray_orig = rt_offset_ray(pos, geo_n);
    float direct_scale = max(u_frame.rt_params0.w, 0.05);

    // 1. Directional Sun with physically soft area-disk raytraced shadow
    if ((u_frame.flags.x & RT_FLAG_SUN_ACTIVE) != 0u && u_frame.sun_color_int.w > 0.001) {
        vec3 sun_L = u_frame.sun_dir_radius.xyz;
        if (dot(N, sun_L) > 0.001) {
            vec2 u_sun = rt_blue_noise2(px, frame_idx, 1u);
            vec3 jit_L = rt_sample_cone(sun_L, u_frame.sun_dir_radius.w, u_sun);
            if (dot(geo_n, jit_L) > 0.0) {
                float vis = rt_trace_shadow(ray_orig, jit_L, 0.02, 16384.0, true);
                out_sun_vis = vis;
                if (vis > 0.0) {
                    float dw;
                    vec3 sw;
                    rt_eval_direct_brdf(N, V, sun_L, f0, roughness, dw, sw);
                    vec3 srad = u_frame.sun_color_int.rgb * (u_frame.sun_color_int.w * direct_scale * vis * 7.5);
                    out_diff += srad * dw;
                    out_spec += srad * sw;
                }
            } else {
                out_sun_vis = 0.0;
            }
        } else {
            out_sun_vis = 0.0;
        }
    }

    uint nlights = u_frame.counts.z;
    if (nlights == 0u) {
        return;
    }

    // 2a. Guaranteed direct evaluation for the strongest reaching live dynamic light
    // (muzzle flashes, blaster bolts, rockets, explosions) on primary hits so fast
    // combat lighting never flickers or gets dropped by RIS stratification.
    uint ris_start = 0u;
    uint live_n = min(rt_live_dlight_count(), nlights);
    if (eval_live_dlights && live_n > 0u) {
        uint scan_dl = min(live_n, 8u);
        ris_start = scan_dl;
        uint best_dl = 0u;
        float best_dl_w = 0.0;
        vec3 best_dl_irr = vec3(0.0);
        vec3 best_dl_L = vec3(0.0, 0.0, 1.0);
        float best_dl_dist = 1.0;
        float dl_w_sum = 0.0;
        for (uint di = 0u; di < scan_dl; ++di) {
            RtLight dl = u_lights.lights[di];
            vec3 dL;
            float ddist;
            vec3 dirr = rt_eval_light_irradiance(dl, pos, N, dL, ddist);
            float dphat = rt_luma(dirr) * max(dot(N, dL), 0.0);
            if (dphat > 1e-6) {
                dl_w_sum += dphat;
                if (rt_rand(rng) * dl_w_sum < dphat) {
                    best_dl = di;
                    best_dl_w = dphat;
                    best_dl_irr = dirr;
                    best_dl_L = dL;
                    best_dl_dist = ddist;
                }
            }
        }
        if (dl_w_sum > 1e-6 && best_dl_w > 1e-6) {
            RtLight dl = u_lights.lights[best_dl];
            float src_r = min(clamp(dl.params.x, 1.0, 12.0), best_dl_dist * 0.20);
            float t_end = max(best_dl_dist - max(src_r * 1.25, 8.0), 0.05);
            float dvis = (dot(geo_n, best_dl_L) > 0.0)
                ? rt_trace_shadow(ray_orig, best_dl_L, 0.02, t_end, false)
                : 0.0;
            if (dvis > 0.0) {
                float dweight = min(dl_w_sum / best_dl_w, float(scan_dl));
                float dw;
                vec3 sw;
                rt_eval_direct_brdf(N, V, best_dl_L, f0, roughness, dw, sw);
                vec3 dlrad = best_dl_irr * (dweight * direct_scale * dvis * 1.65);
                out_diff += dlrad * dw;
                out_spec += dlrad * sw;
            }
        }
    }

    // 2b. Stratified RIS (Resampled Importance Sampling) over static map & emissive lights
    uint rem_lights = (nlights > ris_start) ? (nlights - ris_start) : 0u;
    if (rem_lights == 0u || max_ris_m == 0u) {
        return;
    }

    uint M = min(rem_lights, max_ris_m);
    float w_sum = 0.0;
    uint chosen_idx = ris_start;
    vec3 chosen_irr = vec3(0.0);
    vec3 chosen_L = vec3(0.0, 0.0, 1.0);
    float chosen_dist = 1.0;
    float chosen_phat = 0.0;

    for (uint c = 0u; c < M; ++c) {
        uint bin_lo = (c * rem_lights) / M;
        uint bin_hi = ((c + 1u) * rem_lights) / M;
        uint bin_w  = max(1u, bin_hi - bin_lo);
        uint idx    = ris_start + bin_lo + (rt_pcg_next(rng) % bin_w);
        RtLight lt = u_lights.lights[idx];
        vec3 L;
        float dist;
        vec3 irr = rt_eval_light_irradiance(lt, pos, N, L, dist);
        float phat = rt_luma(irr) * max(dot(N, L), 0.0);
        if (phat > 1e-6) {
            float w = phat * float(bin_w);
            w_sum += w;
            if (rt_rand(rng) * w_sum < w) {
                chosen_idx = idx;
                chosen_irr = irr;
                chosen_L = L;
                chosen_dist = dist;
                chosen_phat = phat;
            }
        }
    }

    if (w_sum > 1e-6 && chosen_phat > 1e-6) {
        RtLight lt = u_lights.lights[chosen_idx];
        float src_r = min(clamp(lt.params.x, 1.0, 18.0), chosen_dist * 0.22);
        vec2 u_lt = rt_blue_noise2(px, frame_idx, 2u);
        vec3 lt_t, lt_b;
        rt_build_onb(chosen_L, lt_t, lt_b);
        float phi = RT_TWO_PI * u_lt.x;
        float r = sqrt(u_lt.y) * src_r;
        vec3 target_p = lt.pos_radius.xyz + (lt_t * cos(phi) + lt_b * sin(phi)) * r;
        vec3 to_target = target_p - ray_orig;
        float t_dist = length(to_target);
        vec3 sdir = to_target / max(t_dist, 1e-4);
        float t_end = max(t_dist - max(src_r * 1.25, 10.0), 0.05);
        float vis = (dot(geo_n, sdir) > 0.0)
            ? rt_trace_shadow(ray_orig, sdir, 0.02, t_end, false)
            : 0.0;
        if (vis > 0.0) {
            float ris_weight = min(w_sum / chosen_phat, float(rem_lights) * 0.85 + 2.0);
            float dw;
            vec3 sw;
            rt_eval_direct_brdf(N, V, chosen_L, f0, roughness, dw, sw);
            vec3 lrad = chosen_irr * (ris_weight * direct_scale * vis * 1.65);
            out_diff += lrad * dw;
            out_spec += lrad * sw;
        }
    }
}

void rt_eval_direct_lighting(vec3 pos, vec3 geo_n, vec3 N, vec3 V,
                             vec3 f0, float roughness,
                             uvec2 px, uint frame_idx, inout uint rng,
                             out vec3 out_diff, out vec3 out_spec,
                             out float out_sun_vis) {
    uint q = rt_quality();
    uint prim_m = (q == 0u) ? 8u : ((q == 1u) ? 12u : 16u);
    rt_eval_direct_lighting_ex(pos, geo_n, N, V, f0, roughness, px, frame_idx, rng,
                               prim_m, true, out_diff, out_spec, out_sun_vis);
}

#endif // VK_RT_TRACE_GLSL
