/*
Copyright (C) 1997-2001 Id Software, Inc.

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
// nav.c -- Kex navigation node support

#include "server.h"
#include "server/nav.h"
#include "common/error.h"
#if USE_REF
#include "refresh/refresh.h"
// ugly but necessary to hook into nav system without
// exposing this into a mess of spaghetti
#include "../refresh/gl.h"

static cvar_t *nav_debug;
static cvar_t *nav_debug_range;
#endif

static struct {
    bool	loaded;
    char	filename[MAX_QPATH];

    int32_t     num_nodes;
    int32_t     num_links;
    int32_t     num_traversals;
    int32_t     num_edicts;
    float       heuristic;

    // for quick node lookups
    int32_t     node_link_bitmap_size;
    byte        *node_link_bitmap;
    
    nav_node_t      *nodes;
    nav_link_t      *links;
    nav_traversal_t *traversals;
    nav_edict_t     *edicts;

    int32_t     num_conditional_nodes;
    nav_node_t  **conditional_nodes;

    // built-in context
    nav_ctx_t   *ctx;

    // entity stuff; TODO efficiently
    const edict_t     *registered_edicts[MAX_EDICTS];
    size_t            num_registered_edicts;

    bool              setup_entities;
    int32_t           nav_frame;
} nav_data;

// invalid value used for most of the system
const int32_t INVALID_ID = -1;

// magic file header
const int32_t NAV_MAGIC = MakeLittleLong('N', 'A', 'V', '3');

// last nav version we support
// changes from 5: yellow and green teams were removed;
// all versions prior to 6 should strip bitflags 2 and 3
// from link flags.
// binary comaptible with v5.
const int32_t NAV_VERSION_6 = 6;

// changes from 4: soft limit change for max nodes.
// binary compatible with v4.
const int32_t NAV_VERSION_5 = 5;

// changes from 3: ladder move plane was added to traversal.
const int32_t NAV_VERSION_4 = 4;

/**
meta:
  id: nav_v6_v5_v4
  file-extension: nav
  endian: le
seq:
  - id: header
    type: nav_header
  - id: data_header
    type: nav_data_header
  - id: nodes
    type: nav_node
    repeat: expr
    repeat-expr: data_header.num_nodes
  - id: node_positions
    type: vec3
    repeat: expr
    repeat-expr: data_header.num_nodes
  - id: links
    type: nav_link
    repeat: expr
    repeat-expr: data_header.num_links
  - id: traversals
    type: nav_traversal
    repeat: expr
    repeat-expr: data_header.num_traversals
  - id: num_edicts
    type: s4
  - id: edicts
    type: nav_edict
    repeat: expr
    repeat-expr: num_edicts
types:
  nav_header:
    seq:
      - id: magic
        contents: "NAV3"
      - id: version
        type: u4
  nav_data_header:
    seq:
      - id: num_nodes
        type: s4
      - id: num_links
        type: s4
      - id: num_traversals
        type: s4
      - id: heuristic
        type: f4
  nav_node:
    seq:
      - id: flags
        type: u2
      - id: num_links
        type: s2
      - id: first_link
        type: s2
      - id: radius
        type: s2
  nav_link:
    seq:
      - id: target
        type: s2
      - id: type
        type: u1
      - id: flags
        type: u1
      - id: traversal
        type: s2
  nav_traversal:
    seq:
      - id: funnel
        type: vec3
      - id: start
        type: vec3
      - id: end
        type: vec3
      - id: ladder_plane
        type: vec3
  nav_edict:
    seq:
      - id: link
        type: s2
      - id: model
        type: s4
      - id: mins
        type: vec3
      - id: maxs
        type: vec3
  vec3:
    seq:
      - id: x
        type: f4
      - id: y
        type: f4
      - id: z
        type: f4
*/

// changes from 2: link team flags become general link flags;
// all prior versions should use NavLinkFlag_AllTeams for linkFlags
// binary compatible with v2
const int32_t NAV_VERSION_3 = 3;

// changes from 1: edict now contains model index.
const int32_t NAV_VERSION_2 = 2;

/**
meta:
  id: nav_v3_v2
  file-extension: nav
  endian: le
seq:
  - id: header
    type: nav_header
  - id: data_header
    type: nav_data_header
  - id: nodes
    type: nav_node
    repeat: expr
    repeat-expr: data_header.num_nodes
  - id: node_positions
    type: vec3
    repeat: expr
    repeat-expr: data_header.num_nodes
  - id: links
    type: nav_link
    repeat: expr
    repeat-expr: data_header.num_links
  - id: traversals
    type: nav_traversal
    repeat: expr
    repeat-expr: data_header.num_traversals
  - id: num_edicts
    type: s4
  - id: edicts
    type: nav_edict
    repeat: expr
    repeat-expr: num_edicts
types:
  nav_header:
    seq:
      - id: magic
        contents: "NAV3"
      - id: version
        type: u4
  nav_data_header:
    seq:
      - id: num_nodes
        type: s4
      - id: num_links
        type: s4
      - id: num_traversals
        type: s4
      - id: heuristic
        type: f4
  nav_node:
    seq:
      - id: flags
        type: u2
      - id: num_links
        type: s2
      - id: first_link
        type: s2
      - id: radius
        type: s2
  nav_link:
    seq:
      - id: target
        type: s2
      - id: type
        type: u1
      - id: flags
        type: u1
      - id: traversal
        type: s2
  nav_traversal:
    seq:
      - id: funnel
        type: vec3
      - id: start
        type: vec3
      - id: end
        type: vec3
  nav_edict:
    seq:
      - id: link
        type: s2
      - id: model
        type: s4
      - id: mins
        type: vec3
      - id: maxs
        type: vec3
  vec3:
    seq:
      - id: x
        type: f4
      - id: y
        type: f4
      - id: z
        type: f4
*/

const int32_t NAV_VERSION_1 = 1;

/**
meta:
  id: nav_v1
  file-extension: nav
  endian: le
seq:
  - id: header
    type: nav_header
  - id: data_header
    type: nav_data_header
  - id: nodes
    type: nav_node
    repeat: expr
    repeat-expr: data_header.num_nodes
  - id: node_positions
    type: vec3
    repeat: expr
    repeat-expr: data_header.num_nodes
  - id: links
    type: nav_link
    repeat: expr
    repeat-expr: data_header.num_links
  - id: traversals
    type: nav_traversal
    repeat: expr
    repeat-expr: data_header.num_traversals
  - id: num_edicts
    type: s4
  - id: edicts
    type: nav_edict
    repeat: expr
    repeat-expr: num_edicts
types:
  nav_header:
    seq:
      - id: magic
        contents: "NAV3"
      - id: version
        type: u4
  nav_data_header:
    seq:
      - id: num_nodes
        type: s4
      - id: num_links
        type: s4
      - id: num_traversals
        type: s4
      - id: heuristic
        type: f4
  nav_node:
    seq:
      - id: flags
        type: u2
      - id: num_links
        type: s2
      - id: first_link
        type: s2
      - id: radius
        type: s2
  nav_link:
    seq:
      - id: target
        type: s2
      - id: type
        type: u1
      - id: flags
        type: u1
      - id: traversal
        type: s2
  nav_traversal:
    seq:
      - id: funnel
        type: vec3
      - id: start
        type: vec3
      - id: end
        type: vec3
  nav_edict:
    seq:
      - id: link
        type: s2
      - id: mins
        type: vec3
      - id: maxs
        type: vec3
  vec3:
    seq:
      - id: x
        type: f4
      - id: y
        type: f4
      - id: z
        type: f4
*/

#define NAV_VERSION_LATEST NAV_VERSION_6

#define NAV_VERIFY(condition, error) \
    if (!(condition)) { Com_SetLastError(error); goto fail; }

static inline bool nav_buf_read(void *dst, size_t n, const byte *raw, size_t len, size_t *pos)
{
    if (*pos > len || n > len - *pos) {
        return false;
    }
    memcpy(dst, raw + *pos, n);
    *pos += n;
    return true;
}

#define NAV_VERIFY_READ(v) \
    NAV_VERIFY(nav_buf_read(&(v), sizeof(v), nav_raw, nav_raw_len, &nav_raw_pos), "bad data")

typedef struct nav_ctx_s {
    int32_t        *heap_pos;      // node_id -> index in heap[], or -1 if not in heap
    float          *f_score;       // node_id -> f_score (valid while in heap)
    float          *g_score;       // node_id -> g_score (valid when visited_stamp[id] == search_stamp)
    uint32_t       *visited_stamp; // generational stamp to avoid O(V) reset per A* query
    int16_t        *heap;          // binary min-heap of node IDs ordered by f_score
    int16_t        *came_from;
    int16_t        *went_to;
    int32_t         heap_size;
    int32_t         num_nodes;
    uint32_t        search_stamp;
} nav_ctx_t;

#define NAV_ALLOC(n) \
    Z_TagMalloc(n, TAG_NAV)
#define NAV_ALLOCZ(n) \
    Z_TagMallocz(n, TAG_NAV)

nav_ctx_t *Nav_AllocCtx(void)
{
    size_t n = (size_t)nav_data.num_nodes;
    /* Lay out 4-byte-aligned arrays before 2-byte arrays for natural alignment. */
    size_t size = sizeof(nav_ctx_t) +
        (sizeof(int32_t) * n) +
        (sizeof(float) * n) +
        (sizeof(float) * n) +
        (sizeof(uint32_t) * n) +
        (sizeof(int16_t) * n) +
        (sizeof(int16_t) * n) +
        (sizeof(int16_t) * n);
    nav_ctx_t *ctx = Z_TagMallocz(size, TAG_NAV);
    if (!ctx)
        return NULL;
    ctx->heap_pos = (int32_t *) (ctx + 1);
    ctx->f_score = (float *) (ctx->heap_pos + n);
    ctx->g_score = (float *) (ctx->f_score + n);
    ctx->visited_stamp = (uint32_t *) (ctx->g_score + n);
    ctx->heap = (int16_t *) (ctx->visited_stamp + n);
    ctx->came_from = (int16_t *) (ctx->heap + n);
    ctx->went_to = (int16_t *) (ctx->came_from + n);
    ctx->num_nodes = (int32_t)n;

    return ctx;
}

void Nav_FreeCtx(nav_ctx_t *ctx)
{
    Z_Free(ctx);
}

// built-in path functions
static float Nav_Heuristic(const nav_path_t *path, const nav_node_t *node)
{
    return VectorDistance(path->goal->origin, node->origin);
}

static float Nav_Weight(const nav_path_t *path, const nav_node_t *node, const nav_link_t *link)
{
    if (link->type == NavLinkType_Teleport)
        return 1.0f;

    return VectorDistance(node->origin, link->target->origin) * nav_data.heuristic;
}

static bool Nav_NodeAccessible(const nav_path_t *path, const nav_node_t *node)
{
    if (node->flags & NodeFlag_Disabled) {
        return false;
    }

    if (path->request->nodeSearch.ignoreNodeFlags) {
        if (node->flags & NodeFlag_NoPOI) {
            return false;
        }
    } else {
        if (node->flags & (NodeFlag_NoMonsters | NodeFlag_Crouch | NodeFlag_Ladder | NodeFlag_Pusher | NodeFlag_Teleporter)) {
            return false;
        } else if ((node->flags & NodeFlag_UnderWater) && (path->request->pathFlags & (PathFlags_Walk | PathFlags_Water)) == PathFlags_Walk) {
            return false;
        } else if (!(node->flags & NodeFlag_UnderWater) && (path->request->pathFlags & (PathFlags_Walk | PathFlags_Water)) == PathFlags_Water) {
            return false;
        } else if (!(path->request->pathFlags & PathFlags_Elevator) && (node->flags & NodeFlag_Elevator)) {
            return false;
        }
    }

    return true;
}

static bool Nav_LinkAccessible(const nav_path_t *path, const nav_node_t *node, const nav_link_t *link)
{
    if (!path->request->nodeSearch.ignoreNodeFlags) {
        bool entity_traversal = false;

        // can only path to walk in water
        if (path->request->pathFlags == PathFlags_Water) {
            if (link->type != NavLinkType_Walk)
                return false;
        } else if (link->type == NavLinkType_Elevator) {
            // only use elevators if we asked for it
            if (!(path->request->pathFlags & PathFlags_Elevator))
                return false;

            entity_traversal = true;
        } else if (link->type == NavLinkType_WalkOffLedge) {
            // did we ask for it
            if (!(path->request->pathFlags & PathFlags_WalkOffLedge))
                return false;

            // check drop height
            if (path->request->traversals.dropHeight > 0.0f &&
                link->target->origin[2] < node->origin[2] - path->request->traversals.dropHeight)
                return false;
        } else if (link->type == NavLinkType_LongJump) {
            // did we ask for it
            if (!(path->request->pathFlags & PathFlags_LongJump))
                return false;
        } else if (link->type == NavLinkType_BarrierJump) {
            // did we ask for it
            if (!(path->request->pathFlags & PathFlags_BarrierJump))
                return false;

            // check drop height
            if (path->request->traversals.jumpHeight > 0.0f &&
                link->target->origin[2] > node->origin[2] + path->request->traversals.jumpHeight)
                return false;
        }

        if (link->edict && !entity_traversal)
            return false;
    }

    return Nav_NodeAccessible(path, link->target);
}

#define Nav_ParamSupplied(x, def) \
    x > 0.0f ? x : def

static nav_node_t *Nav_ClosestNodeTo(const vec3_t p, const PathRequest *request)
{
    float w_sq = INFINITY;
    nav_node_t *c = NULL;
    float minHeight = Nav_ParamSupplied(request->nodeSearch.minHeight, 64.0f);
    float maxHeight = Nav_ParamSupplied(request->nodeSearch.maxHeight, 64.0f);
    float radius = Nav_ParamSupplied(request->nodeSearch.radius, 512.0f);
    if (radius < 0.0f)
        return NULL;
    float radius_sq = radius * radius;
    bool waterOnly = request->pathFlags == PathFlags_Water;

    float bz = p[2] - minHeight;
    float tz = p[2] + maxHeight;

    for (int i = 0; i < nav_data.num_nodes; i++) {
        nav_node_t *node = &nav_data.nodes[i];

        if (!request->nodeSearch.ignoreNodeFlags) {
            // these nodes should never be considered for
            // closest walkable nodes, they're transitional
            // or not for monsters
            if (node->flags & (NodeFlag_Disabled | NodeFlag_Pusher | NodeFlag_Teleporter | NodeFlag_Ladder | NodeFlag_Crouch | NodeFlag_NoMonsters))
                continue;

            // swimmies?
            if (waterOnly && !(node->flags & NodeFlag_UnderWater))
                continue;
        }

        // check Z distance
        if (node->origin[2] < bz || node->origin[2] > tz)
            continue;

        // check XY squared distance (avoids per-node sqrtf)
        vec2_t d;
        Vector2Subtract(p, node->origin, d);

        float l_sq = d[0] * d[0] + d[1] * d[1];

        if (l_sq > radius_sq)
            continue;

        if (l_sq > w_sq)
            continue;

        // check visibility
        vec3_t end = { 0.f, 0.f, 32.f };
        VectorAdd(end, node->origin, end);
        trace_t tr = SV_Trace(p, vec3_origin, vec3_origin, end, NULL, MASK_SOLID | CONTENTS_PLAYERCLIP | CONTENTS_MONSTERCLIP);

        if (tr.fraction < 1.0f)
            continue;

        w_sq = l_sq;
        c = node;
    }

    return c;
}

const float PATH_POINT_TOO_CLOSE = 64.f;

static const nav_link_t *Nav_GetLink(const nav_node_t *a, const nav_node_t *b)
{
    for (const nav_link_t *link = a->links; link != a->links + a->num_links; link++)
        if (link->target == b)
            return link;

    Q_assert(false);
    return NULL;
}

static bool Nav_TouchingNode(const vec3_t pos, float move_dist, const nav_node_t *node)
{
    return VectorDistance(pos, node->origin) <= move_dist;
}

static bool Nav_NodeReached(const vec3_t pos, const nav_node_t *node)
{
    vec3_t d;
    VectorSubtract(node->origin, pos, d);

    if (Vector2Length(d) > node->radius)
        return false;
    else if (fabsf(d[2]) > 64.f)
        return false;

    return true;
}

static inline void Nav_HeapSiftUp(nav_ctx_t *ctx, int32_t pos)
{
    int16_t id = ctx->heap[pos];
    float f = ctx->f_score[id];

    while (pos > 0) {
        int32_t parent = (pos - 1) >> 1;
        int16_t parent_id = ctx->heap[parent];
        if (ctx->f_score[parent_id] <= f)
            break;
        ctx->heap[pos] = parent_id;
        ctx->heap_pos[parent_id] = pos;
        pos = parent;
    }

    ctx->heap[pos] = id;
    ctx->heap_pos[id] = pos;
}

static inline void Nav_HeapSiftDown(nav_ctx_t *ctx, int32_t pos)
{
    int16_t id = ctx->heap[pos];
    float f = ctx->f_score[id];
    int32_t size = ctx->heap_size;

    while (true) {
        int32_t left = (pos << 1) + 1;
        if (left >= size)
            break;
        int32_t smallest = left;
        float smallest_f = ctx->f_score[ctx->heap[left]];
        int32_t right = left + 1;
        if (right < size) {
            float right_f = ctx->f_score[ctx->heap[right]];
            if (right_f < smallest_f) {
                smallest = right;
                smallest_f = right_f;
            }
        }
        if (f <= smallest_f)
            break;
        int16_t child_id = ctx->heap[smallest];
        ctx->heap[pos] = child_id;
        ctx->heap_pos[child_id] = pos;
        pos = smallest;
    }

    ctx->heap[pos] = id;
    ctx->heap_pos[id] = pos;
}

static inline void Nav_PushOpenSet(nav_ctx_t *ctx, const nav_node_t *node, float f)
{
    int16_t id = node->id;
    int32_t pos = ctx->heap_pos[id];
    if (pos >= 0) {
        float old_f = ctx->f_score[id];
        ctx->f_score[id] = f;
        if (f < old_f)
            Nav_HeapSiftUp(ctx, pos);
        else if (f > old_f)
            Nav_HeapSiftDown(ctx, pos);
        return;
    }

    if (ctx->heap_size >= ctx->num_nodes)
        return;

    pos = ctx->heap_size++;
    ctx->heap[pos] = id;
    ctx->heap_pos[id] = pos;
    ctx->f_score[id] = f;
    Nav_HeapSiftUp(ctx, pos);
}

static inline int16_t Nav_PopOpenSet(nav_ctx_t *ctx)
{
    int16_t top = ctx->heap[0];
    ctx->heap_pos[top] = -1;
    ctx->heap_size--;
    if (ctx->heap_size > 0) {
        int16_t last = ctx->heap[ctx->heap_size];
        ctx->heap[0] = last;
        ctx->heap_pos[last] = 0;
        Nav_HeapSiftDown(ctx, 0);
    }
    return top;
}

static inline void Nav_PushPathPoint(PathInfo *info, const PathRequest *request, const vec3_t p)
{
    if (info->numPathPoints < request->pathPoints.count)
        VectorCopy(p, request->pathPoints.posArray[info->numPathPoints]);
    info->numPathPoints++;
}

static inline void Nav_ReachedGoal(nav_path_t *path, PathInfo *info, const PathRequest *request, nav_ctx_t *ctx, int current)
{
    int64_t num_points = 0;

    // reverse the order of came_from into went_to
    // to make stuff below a bit easier to work with
    int16_t n = current;
    while (ctx->came_from[n] != -1) {
        num_points++;
        n = ctx->came_from[n];
    }

    n = current;
    int64_t p = 0;
    while (ctx->came_from[n] != -1) {
        n = ctx->went_to[num_points - p - 1] = ctx->came_from[n];
        p++;
    }

    // num_points now contains points between start
    // and current; it will be at least 1, since start can't
    // be the same as end, but may be less once we start clipping.
    Q_assert(num_points >= 1);
    Q_assert(ctx->went_to[0] != -1);

    int64_t first_point = 0;
    const nav_link_t *link = NULL;
            
    if (num_points > 1) {
        link = Nav_GetLink(&nav_data.nodes[ctx->went_to[0]], &nav_data.nodes[ctx->went_to[1]]);

        if (!path->request->nodeSearch.ignoreNodeFlags) {
            // if the node isn't a traversal, we may want
            // to skip the first node if we're either past it
            // or touching it
            if (link->type == NavLinkType_Walk || link->type == NavLinkType_Crouch) {
                if (Nav_NodeReached(request->start, &nav_data.nodes[ctx->went_to[0]])) {
                    first_point++;
                } else {
                    // check if we're in line for the node
                    vec3_t d = { 0.f, 0.f, 0.f };
                    Vector2Subtract(nav_data.nodes[ctx->went_to[1]].origin, nav_data.nodes[ctx->went_to[0]].origin, d);
                    Vector2Normalize(d);

                    vec3_t origin;
                    VectorMA(nav_data.nodes[ctx->went_to[0]].origin, nav_data.nodes[ctx->went_to[0]].radius, d, origin);

                    vec3_t path = { 0.f, 0.f, 0.f };
                    Vector2Subtract(nav_data.nodes[ctx->went_to[1]].origin, origin, path);

                    if (DotProduct(d, path) > 0.f)
                        first_point++;
                }
            }
        }
    }

    // store resulting path for compass, etc
    if (request->pathPoints.count) {
        // if we're too far from the first node, add in our current position.
        float dist = VectorDistance(request->start, nav_data.nodes[ctx->went_to[first_point]].origin);

        if (dist > PATH_POINT_TOO_CLOSE)
            Nav_PushPathPoint(info, request, request->start);

        // crawl forwards and add nodes
        for (p = first_point; p < num_points; p++)
            Nav_PushPathPoint(info, request, nav_data.nodes[ctx->went_to[p]].origin);

        // add the end point if we have room
        dist = VectorDistance(request->goal, nav_data.nodes[ctx->went_to[num_points - 1]].origin);

        if (dist > PATH_POINT_TOO_CLOSE)
            Nav_PushPathPoint(info, request, request->goal);
    }

    // we don't care about traversals
    if (path->request->nodeSearch.ignoreNodeFlags) {
        info->returnCode = PathReturnCode_RawPathFound;
        return;
    }

    // store move point info; check if we have
    // a traversal pending first
    if (link && link->traversal != NULL) {
        VectorCopy(link->traversal->start, info->firstMovePoint);
        VectorCopy(link->traversal->end, info->secondMovePoint);
        info->returnCode = PathReturnCode_TraversalPending;
        return;
    }

    VectorCopy(nav_data.nodes[ctx->went_to[first_point]].origin, info->firstMovePoint);
    if (first_point + 1 < num_points)
        VectorCopy(nav_data.nodes[ctx->went_to[first_point + 1]].origin, info->secondMovePoint);
    else
        VectorCopy(path->request->goal, info->secondMovePoint);
    info->returnCode = PathReturnCode_InProgress;
}

static PathInfo Nav_Path_(nav_path_t *path)
{
    PathInfo info = { 0 };

    if (!nav_data.loaded) {
        info.returnCode = PathReturnCode_NoNavAvailable;
        return info;
    }

    if ((path->request->pathFlags & (PathFlags_Walk | PathFlags_Water)) == 0) {
        info.returnCode = PathReturnCode_MissingWalkOrSwimFlag;
        return info;
    }

    const PathRequest *request = path->request;

    path->start = Nav_ClosestNodeTo(request->start, path->request);

    if (!path->start) {
        info.returnCode = PathReturnCode_NoStartNode;
        return info;
    }

    path->goal = Nav_ClosestNodeTo(request->goal, path->request);

    if (!path->goal) {
        info.returnCode = PathReturnCode_NoGoalNode;
        return info;
    }

    if (path->start == path->goal ||
        Nav_TouchingNode(request->start, request->moveDist, path->goal)) {
        info.returnCode = PathReturnCode_ReachedGoal;
        return info;
    }

    if (!path->request->nodeSearch.ignoreNodeFlags) {
        if (SV_PointContents(path->request->start) & MASK_SOLID) {
            info.returnCode = PathReturnCode_InvalidStart;
            return info;
        }
        if (SV_PointContents(path->request->goal) & MASK_SOLID) {
            info.returnCode = PathReturnCode_InvalidGoal;
            return info;
        }
    }

    int16_t start_id = path->start->id;
    int16_t goal_id = path->goal->id;
    
    nav_weight_func_t weight_func = path->weight ? path->weight : Nav_Weight;
    nav_heuristic_func_t heuristic_func = path->heuristic ? path->heuristic : Nav_Heuristic;
    nav_link_accessible_func_t link_accessible_func = path->link_accessible ? path->link_accessible : Nav_LinkAccessible;

    nav_ctx_t *ctx = path->context ? path->context : nav_data.ctx;

    ctx->search_stamp++;
    if (ctx->search_stamp == 0) {
        memset(ctx->visited_stamp, 0, sizeof(uint32_t) * (size_t)ctx->num_nodes);
        ctx->search_stamp = 1;
    }
    const uint32_t stamp = ctx->search_stamp;
    ctx->heap_size = 0;

    ctx->visited_stamp[start_id] = stamp;
    ctx->heap_pos[start_id] = -1;
    ctx->came_from[start_id] = -1;
    ctx->g_score[start_id] = 0;
    Nav_PushOpenSet(ctx, path->start, heuristic_func(path, path->start));

    info.returnCode = PathReturnCode_NoPathFound;

    while (ctx->heap_size > 0) {
        int16_t current = Nav_PopOpenSet(ctx);

        if (current == goal_id) {
            Nav_ReachedGoal(path, &info, request, ctx, current);
            break;
        }

        const nav_node_t *current_node = &nav_data.nodes[current];

        for (const nav_link_t *link = current_node->links; link != current_node->links + current_node->num_links; link++) {
            if (!link_accessible_func(path, current_node, link))
                continue;

            int16_t target_id = link->target->id;

            float temp_g_score = ctx->g_score[current] + weight_func(path, current_node, link);

            if (ctx->visited_stamp[target_id] == stamp) {
                if (temp_g_score >= ctx->g_score[target_id])
                    continue;
            } else {
                ctx->visited_stamp[target_id] = stamp;
                ctx->heap_pos[target_id] = -1;
            }

            ctx->came_from[target_id] = current;
            ctx->g_score[target_id] = temp_g_score;

            Nav_PushOpenSet(ctx, link->target, temp_g_score + heuristic_func(path, link->target));
        }
    }

    return info;
}

#if USE_REF
static void Nav_DebugPath(const PathInfo *path, const PathRequest *request)
{
    R_ClearDebugLines();

    int time = (request->debugging.drawTime * 1000) + 6000;
    
    color_t path_color = COLOR_SETA_U8(COLOR_RED, 64);
    color_t arrow_color = COLOR_SETA_U8(COLOR_YELLOW, 64);

    R_AddDebugSphere(request->start, 8.0f, path_color, time, false);
    R_AddDebugSphere(request->goal, 8.0f, path_color, time, false);

    int64_t draw_points = min(path->numPathPoints, request->pathPoints.count);
    if (request->pathPoints.posArray && draw_points > 0) {
        R_AddDebugArrow(request->start, request->pathPoints.posArray[0], 8.0f, arrow_color, arrow_color, time, false);

        for (int64_t i = 0; i < draw_points - 1; i++)
            R_AddDebugArrow(request->pathPoints.posArray[i], request->pathPoints.posArray[i + 1], 8.0f, arrow_color, arrow_color, time, false);

        R_AddDebugArrow(request->pathPoints.posArray[draw_points - 1], request->goal, 8.0f, arrow_color, arrow_color, time, false);
    } else {
        R_AddDebugArrow(request->start, request->goal, 8.0f, arrow_color, arrow_color, time, false);
    }

    R_AddDebugSphere(path->firstMovePoint, 16.0f, path_color, time, false);
    R_AddDebugArrow(path->firstMovePoint, path->secondMovePoint, 16.0f, path_color, path_color, time, false);
}
#endif

PathInfo Nav_Path(nav_path_t *path)
{
    PathInfo result = Nav_Path_(path);
    
#if USE_REF
    if (path->request->debugging.drawTime)
        Nav_DebugPath(&result, path->request);
#endif

    return result;
}

static bool Nav_NodeIsConditional(const nav_node_t *node)
{
    return node->flags & (NodeFlag_CheckDoorLinks | NodeFlag_CheckForHazard | NodeFlag_CheckHasFloor | NodeFlag_CheckInLiquid | NodeFlag_CheckInSolid);
}

void Nav_Load(const char *map_name)
{
    Q_assert(!nav_data.loaded);

    Q_snprintf(nav_data.filename, sizeof(nav_data.filename), "bots/navigation/%s.nav", map_name);

    byte *nav_raw = NULL;
    int nav_len = FS_LoadFile(nav_data.filename, (void **)&nav_raw);
    if (nav_len <= 0 || !nav_raw) {
        if (nav_raw)
            FS_FreeFile(nav_raw);
        return;
    }
    const size_t nav_raw_len = (size_t)nav_len;
    size_t nav_raw_pos = 0;

    nav_data.loaded = true;

    int v;

    NAV_VERIFY_READ(v);
    NAV_VERIFY(v == NAV_MAGIC, "bad magic");

    NAV_VERIFY_READ(v);
    NAV_VERIFY((v >= NAV_VERSION_1 && v <= NAV_VERSION_LATEST), va("bad version %i\n", v));

    NAV_VERIFY_READ(nav_data.num_nodes);
    NAV_VERIFY_READ(nav_data.num_links);
    NAV_VERIFY_READ(nav_data.num_traversals);
    NAV_VERIFY_READ(nav_data.heuristic);

    NAV_VERIFY(nav_data.num_nodes > 0 && nav_data.num_nodes <= INT16_MAX, "bad node count");
    NAV_VERIFY(nav_data.num_links >= 0 && nav_data.num_links <= (1 << 20), "bad link count");
    NAV_VERIFY(nav_data.num_traversals >= 0 && nav_data.num_traversals <= INT16_MAX, "bad traversal count");
    NAV_VERIFY(isfinite(nav_data.heuristic) && nav_data.heuristic >= 0.0f, "bad heuristic");

    NAV_VERIFY(nav_data.nodes = NAV_ALLOCZ(sizeof(nav_node_t) * (size_t)nav_data.num_nodes), "out of memory");
    if (nav_data.num_links)
        NAV_VERIFY(nav_data.links = NAV_ALLOCZ(sizeof(nav_link_t) * (size_t)nav_data.num_links), "out of memory");
    if (nav_data.num_traversals)
        NAV_VERIFY(nav_data.traversals = NAV_ALLOCZ(sizeof(nav_traversal_t) * (size_t)nav_data.num_traversals), "out of memory");

    nav_data.num_conditional_nodes = 0;

    for (int i = 0; i < nav_data.num_nodes; i++) {
        nav_node_t *node = nav_data.nodes + i;
        
        node->id = (int16_t)i;
        NAV_VERIFY_READ(node->flags);
        NAV_VERIFY_READ(node->num_links);
        int16_t first_link;
        NAV_VERIFY_READ(first_link);
        NAV_VERIFY(node->num_links >= 0 && first_link >= 0 &&
                   first_link <= nav_data.num_links &&
                   node->num_links <= nav_data.num_links - first_link, "bad node link extents");
        node->links = node->num_links ? &nav_data.links[first_link] : NULL;
        NAV_VERIFY_READ(node->radius);

        if (Nav_NodeIsConditional(node))
            nav_data.num_conditional_nodes++;
    }

    if (nav_data.num_conditional_nodes)
        NAV_VERIFY(nav_data.conditional_nodes = NAV_ALLOCZ(sizeof(nav_node_t *) * (size_t)nav_data.num_conditional_nodes), "out of memory");

    for (int i = 0, c = 0; i < nav_data.num_nodes; i++) {
        nav_node_t *node = nav_data.nodes + i;

        NAV_VERIFY_READ(node->origin);

        if (Nav_NodeIsConditional(node))
            nav_data.conditional_nodes[c++] = node;
    }

    for (int i = 0; i < nav_data.num_links; i++) {
        nav_link_t *link = nav_data.links + i;
        
        int16_t target;
        NAV_VERIFY_READ(target);
        NAV_VERIFY(target >= 0 && target < nav_data.num_nodes, "bad link target");
        link->target = &nav_data.nodes[target];
        NAV_VERIFY_READ(link->type);
        NAV_VERIFY_READ(link->flags);

        if (v < NAV_VERSION_3)
            link->flags = NavLinkFlag_AllTeams;
        // strip old green/yellow team flags
        else if (v < NAV_VERSION_6)
            link->flags &= ~(BIT(2) | BIT(3));

        int16_t traversal;
        NAV_VERIFY_READ(traversal);
        link->traversal = NULL;
        link->edict = NULL;

        if (traversal != -1) {
            NAV_VERIFY(traversal >= 0 && traversal < nav_data.num_traversals, "bad link traversal");
            link->traversal = &nav_data.traversals[traversal];
        }
    }

    for (int i = 0; i < nav_data.num_traversals; i++) {
        nav_traversal_t *traversal = nav_data.traversals + i;
        
        NAV_VERIFY_READ(traversal->funnel);
        NAV_VERIFY_READ(traversal->start);
        NAV_VERIFY_READ(traversal->end);

        if (v >= NAV_VERSION_4)
            NAV_VERIFY_READ(traversal->ladder_plane);
    }
    
    NAV_VERIFY_READ(nav_data.num_edicts);
    NAV_VERIFY(nav_data.num_edicts >= 0 && nav_data.num_edicts <= (1 << 20), "bad edict count");

    if (nav_data.num_edicts) {
        NAV_VERIFY(nav_data.edicts = NAV_ALLOCZ(sizeof(nav_edict_t) * (size_t)nav_data.num_edicts), "out of memory");

        for (int i = 0; i < nav_data.num_edicts; i++) {
            nav_edict_t *edict = nav_data.edicts + i;
        
            int16_t link;
            NAV_VERIFY_READ(link);
            NAV_VERIFY(link >= 0 && link < nav_data.num_links, "bad edict link");
            edict->link = &nav_data.links[link];
            edict->link->edict = edict;
            edict->game_edict = NULL;
            if (v >= NAV_VERSION_2)
                NAV_VERIFY_READ(edict->model);
            NAV_VERIFY_READ(edict->mins);
            NAV_VERIFY_READ(edict->maxs);
        }
    }

    nav_data.node_link_bitmap_size = (nav_data.num_nodes + CHAR_BIT - 1) / CHAR_BIT;
    NAV_VERIFY(nav_data.node_link_bitmap = NAV_ALLOCZ((size_t)nav_data.node_link_bitmap_size * (size_t)nav_data.num_nodes), "out of memory");

    for (int i = 0; i < nav_data.num_nodes; i++) {
        nav_node_t *node = nav_data.nodes + i;
        byte *bits = nav_data.node_link_bitmap + ((size_t)nav_data.node_link_bitmap_size * (size_t)i);

        for (nav_link_t *link = node->links; link != node->links + node->num_links; link++) {
            Q_SetBit(bits, link->target->id);
        }
    }

    Com_DPrintf("Bot navigation file (%s) loaded:\n %i nodes\n %i links\n %i traversals\n %i edicts\n",
        nav_data.filename, nav_data.num_nodes, nav_data.num_links, nav_data.num_traversals, nav_data.num_edicts);

    NAV_VERIFY(nav_data.ctx = Nav_AllocCtx(), "out of memory");

    goto cleanup;

fail:
    Com_EPrintf("Couldn't load bot navigation file (%s): %s\n", nav_data.filename, Com_GetLastError());
    Nav_Unload();
cleanup:
    FS_FreeFile(nav_raw);
}

void Nav_Unload(void)
{
    if (!nav_data.loaded)
        return;

    Z_FreeTags(TAG_NAV);

    memset(&nav_data, 0, sizeof(nav_data));
}

static void Nav_GetNodeBounds(const nav_node_t *node, vec3_t mins, vec3_t maxs)
{
    VectorSet(mins, -16, -16, -24);
    VectorSet(maxs, 16, 16, 32);

    if (node->flags & NodeFlag_Crouch) {
        maxs[2] = 4.0f;
    }
}

static void Nav_GetNodeTraceOrigin(const nav_node_t *node, vec3_t origin)
{
    VectorCopy(node->origin, origin);
    origin[2] += 24.0f;
}

const float NavFloorDistance = 96.0f;

#if USE_REF
static struct {
    nav_node_flags_t    flag;
    const char          *text;
} flags_to_text[] = {
    { NodeFlag_Disabled, "DISABLED\n\n" },
    { NodeFlag_Teleporter, "TELEPORTER\n" },
    { NodeFlag_Pusher, "PUSHER\n" },
    { NodeFlag_Elevator, "ELEVATOR\n" },
    { NodeFlag_Ladder, "LADDER\n" },
    { NodeFlag_UnderWater, "UNDERWATER\n" },
    { NodeFlag_CheckForHazard, "CHECK HAZARD\n" },
    { NodeFlag_CheckHasFloor, "CHECK FLOOR\n" },
    { NodeFlag_CheckInSolid, "CHECK SOLID\n" },
    { NodeFlag_NoMonsters, "NO MOBS\n" },
    { NodeFlag_Crouch, "CROUCH\n" },
    { NodeFlag_NoPOI, "NO POI\n" },
    { NodeFlag_CheckInLiquid, "CHECK LIQUID\n" },
    { NodeFlag_CheckDoorLinks, "CHECK DOORS\n" },
};

static const char *Nav_NodeFlagsToString(nav_node_flags_t flags)
{
    // although it's very unlikely that a node will have
    // all flags, 256 covers all of the strings in the list.
    static char node_text_buffer[256];
    *node_text_buffer = 0;

    for (size_t i = 0; i < q_countof(flags_to_text); i++)
        if (flags & flags_to_text[i].flag)
            Q_strlcat(node_text_buffer, flags_to_text[i].text, sizeof(node_text_buffer));

    return node_text_buffer;
}

static inline void Nav_GetCurveControlPoint(const vec3_t a, const vec3_t b, vec3_t c)
{
    if (a[2] > b[2]) {
        VectorCopy(b, c);
        c[2] = a[2];
    } else {
        VectorCopy(a, c);
        c[2] = b[2];
    }
}

// just to reduce verbosity at call sites
static inline void Nav_AddDebugLine(const vec3_t s, const vec3_t e, const color_t c)
{
    R_AddDebugLine(s, e, c, SV_FRAMETIME, true);
}
static inline void Nav_AddDebugArrow(const vec3_t s, const vec3_t e, const color_t lc, const color_t ac)
{
    R_AddDebugArrow(s, e, 8.0f, lc, ac, SV_FRAMETIME, true);
}
static inline void Nav_AddDebugCurveArrow(const vec3_t s, const vec3_t c, const vec3_t e, const color_t lc, const color_t ac)
{
    R_AddDebugCurveArrow(s, c, e, 8.0f, lc, ac, SV_FRAMETIME, true);
}
static inline void Nav_AddDebugCircle(const vec3_t o, const float r, const color_t c)
{
    R_AddDebugCircle(o, r, c, SV_FRAMETIME, true);
}
static inline void Nav_AddDebugBounds(const vec3_t min, const vec3_t max, const color_t c)
{
    R_AddDebugBounds(min, max, c, SV_FRAMETIME, true);
}
static inline void Nav_AddDebugText(const vec3_t o, const vec3_t a, const char *t, float s, color_t c)
{
    R_AddDebugText(o, a, t, s, c, SV_FRAMETIME, true);
}

static void Nav_RenderLinkEdict(const vec3_t start, const vec3_t end, const nav_edict_t *edict)
{
    // draw entity link a bit above the line
    static const vec3_t u = { 0.f, 0.f, 1.f };
    vec3_t e;
    LerpVector(start, end, 0.5f, e);
    VectorMA(e, 24.f, u, e);
    
    R_AddDebugLine(start, e, COLOR_BLUE, SV_FRAMETIME, true);
    R_AddDebugLine(end, e, COLOR_BLUE, SV_FRAMETIME, true);
    R_AddDebugSphere(e, 8.0f, COLOR_RED, SV_FRAMETIME, true);

    vec3_t d;
    VectorSubtract(glr.fd.vieworg, e, d);
    VectorNormalize(d);

    if (DotProduct(d, glr.viewaxis[0]) < -0.99f) {
        
        vec3_t org;

        for (int i = 0; i < 3; i++)
            org[i] = (e[i] < edict->game_edict->absmin[i]) ? edict->game_edict->absmin[i] :
                     (e[i] > edict->game_edict->absmax[i]) ? edict->game_edict->absmax[i] :
                      e[i];

        R_AddDebugLine(org, e, COLOR_GREEN, SV_FRAMETIME, false);
        R_AddDebugBounds(edict->game_edict->absmin, edict->game_edict->absmax, COLOR_GREEN, SV_FRAMETIME, false);
    }
    
    e[2] += 16.f;
    R_AddDebugText(e, NULL, va("entity %i\nmodel %i\nclassname %s", 
        edict->game_edict->s.number, edict->game_edict->s.modelindex, edict->game_edict->sv.classname ? edict->game_edict->sv.classname : "!noclass!"),
        0.25f, COLOR_YELLOW, SV_FRAMETIME, false);
}

static void Nav_RenderLink(const nav_node_t *node, int node_id, const vec3_t node_origin, const nav_link_t *link, uint8_t alpha)
{
    const vec3_t e = { link->target->origin[0], link->target->origin[1], link->target->origin[2] + 24.f };

    if (link->edict && link->edict->game_edict)
        Nav_RenderLinkEdict(node_origin, e, link->edict);
            
    const byte *target_bits = nav_data.node_link_bitmap + (nav_data.node_link_bitmap_size * link->target->id);
    bool link_disabled = ((node->flags | link->target->flags) & NodeFlag_Disabled);
    uint8_t link_alpha = link_disabled ? (alpha * 0.5f) : alpha;
            
    color_t line_color = COLOR_SETA_U8(link_disabled ? COLOR_RED : COLOR_WHITE, link_alpha);
    color_t traversal_color = COLOR_SETA_U8(link_disabled ? COLOR_RED : COLOR_BLUE, link_alpha);
    color_t arrow_color = COLOR_SETA_U8(COLOR_RED, link_alpha);
    color_t one_way_line_color = COLOR_SETA_U8(link_disabled ? COLOR_RED : COLOR_CYAN, link_alpha);
    
    vec3_t ctrl;

    if (link->traversal)
        Nav_GetCurveControlPoint(node_origin, e, ctrl);

    if (Q_IsBitSet(target_bits, node_id)) {
        // two-way link
        if (node_id < link->target->id)
            return;

        const nav_link_t *other_link = Nav_GetLink(link->target, node);

        Q_assert(other_link);
                
        // simple link
        if (!link->traversal && !other_link->traversal) {
            Nav_AddDebugLine(node_origin, e, line_color);
            return;
        }

        // one or both are traversals
        // render a->b
        if (!link->traversal) {
            Nav_AddDebugArrow(node_origin, e, line_color, arrow_color);
        } else {
            Nav_AddDebugCurveArrow(node_origin, ctrl, e, traversal_color, arrow_color);
        }

        // render b->a
        if (other_link->traversal) {
            if (!link->traversal)
                Nav_GetCurveControlPoint(node_origin, e, ctrl);

            // raise the other side's points slightly
            ctrl[2] += 32.f;

            Nav_AddDebugCurveArrow((const vec3_t) {
                e[0], e[1], e[2] + 32.f
            }, ctrl, (const vec3_t) {
                node_origin[0], node_origin[1], node_origin[2] + 32.f
            }, traversal_color, arrow_color);

            return;
        }

        Nav_AddDebugArrow(e, node_origin, line_color, arrow_color);
        return;
    }

    // one-way link
    if (link->traversal) {
        Nav_AddDebugCurveArrow(node_origin, ctrl, e, traversal_color, arrow_color);
        return;
    }

    Nav_AddDebugArrow(node_origin, e, one_way_line_color, arrow_color);
}

static void Nav_Debug(void)
{
    if (!nav_debug->integer)
        return;

    for (int i = 0; i < nav_data.num_nodes; i++) {
        const nav_node_t *node = &nav_data.nodes[i];
        const float len = VectorDistance(node->origin, glr.fd.vieworg);

        if (len > nav_debug_range->value)
            continue;

        const uint8_t alpha = Q_clipf((1.0f - ((len - 32.f) / (nav_debug_range->value - 32.f))), 0.0f, 1.0f) * 255.f;

        Nav_AddDebugCircle(node->origin, node->radius, COLOR_SETA_U8(COLOR_CYAN, alpha));

        vec3_t mins, maxs, origin;
        Nav_GetNodeBounds(node, mins, maxs);
        Nav_GetNodeTraceOrigin(node, origin);
        
        VectorAdd(mins, origin, mins);
        VectorAdd(maxs, origin, maxs);

        Nav_AddDebugBounds(mins, maxs, COLOR_SETA_U8((node->flags & NodeFlag_Disabled) ? COLOR_RED : COLOR_YELLOW, alpha));

        if (node->flags & NodeFlag_CheckHasFloor) {
            vec3_t floormins, floormaxs;
            VectorCopy(mins, floormins);
            VectorCopy(maxs, floormaxs);

            const float mins_z = floormins[2];
            floormins[2] = origin[2] - NavFloorDistance;
            floormaxs[2] = mins_z;

            Nav_AddDebugBounds(floormins, floormaxs, COLOR_SETA_U8(COLOR_RED, alpha * 0.5f));
        }

        const vec3_t s = { node->origin[0], node->origin[1], node->origin[2] + 24.f };

        Nav_AddDebugLine(node->origin, s, COLOR_SETA_U8(COLOR_CYAN, alpha));

        vec3_t t = { node->origin[0], node->origin[1], node->origin[2] + 64.f };

        Nav_AddDebugText(t, NULL, va("%td", node - nav_data.nodes), 0.25f, COLOR_SETA_U8(COLOR_CYAN, alpha));

        t[2] -= 18;

        R_AddDebugText(t, NULL, Nav_NodeFlagsToString(node->flags), 0.1f, COLOR_SETA_U8(COLOR_GREEN, alpha), SV_FRAMETIME, false);
        
        for (const nav_link_t *link = node->links; link != node->links + node->num_links; link++)
            Nav_RenderLink(node, i, s, link, alpha);
    }

}
#endif

static void Nav_UpdateConditionalNode(nav_node_t *node)
{
    node->flags &= ~NodeFlag_Disabled;

    //NodeFlag_CheckDoorLinks | NodeFlag_CheckForHazard | NodeFlag_CheckHasFloor | NodeFlag_CheckInLiquid | NodeFlag_CheckInSolid

    vec3_t mins, maxs, origin;
    Nav_GetNodeBounds(node, mins, maxs);
    Nav_GetNodeTraceOrigin(node, origin);

    if (node->flags & NodeFlag_CheckInSolid) {
        trace_t tr = SV_Trace(origin, mins, maxs, origin, NULL, MASK_SOLID);

        if (tr.startsolid || tr.allsolid) {
            node->flags |= NodeFlag_Disabled;
            return;
        }
    }

    if (node->flags & NodeFlag_CheckInLiquid) {
        trace_t tr = SV_Trace(origin, mins, maxs, origin, NULL, MASK_WATER);

        if (!(tr.startsolid || tr.allsolid)) {
            node->flags |= NodeFlag_Disabled;
            return;
        }
    }

    if (node->flags & NodeFlag_CheckForHazard) {
        trace_t tr = SV_Trace(origin, mins, maxs, origin, NULL, CONTENTS_SLIME | CONTENTS_LAVA);

        if (tr.startsolid || tr.allsolid) {
            node->flags |= NodeFlag_Disabled;
        } else {
            vec3_t absmin, absmax;
            VectorAdd(origin, mins, absmin);
            VectorAdd(origin, maxs, absmax);

            for (size_t i = 0; i < nav_data.num_registered_edicts; i++) {
                const edict_t *e = nav_data.registered_edicts[i];

                if (!e)
                    continue;

                if (!(e->sv.ent_flags & SVFL_TRAP_DANGER))
                    continue;

                if (e->s.renderfx & RF_BEAM) {
                    if (e->svflags & SVF_NOCLIENT)
                        continue;

                    if (IntersectBoundLine(absmin, absmax, e->s.origin, e->s.old_origin)) {
                        node->flags |= NodeFlag_Disabled;
                        return;
                    }
                } else if (e->solid == SOLID_TRIGGER) {
                    if (IntersectBounds(e->absmin, e->absmax, absmin, absmax)) {
                        node->flags |= NodeFlag_Disabled;
                        return;
                    }
                }
            }
        }
    }

    if (node->flags & NodeFlag_CheckHasFloor) {
        vec3_t flat_mins = { 0 }, flat_maxs = { 0 };
        Vector2Copy(mins, flat_mins);
        Vector2Copy(maxs, flat_maxs);

        vec3_t floor_end;
        VectorCopy(origin, floor_end);
        floor_end[2] -= NavFloorDistance;

        trace_t tr = SV_Trace(origin, flat_mins, flat_maxs, floor_end, NULL, MASK_SOLID);

        if (tr.fraction == 1.0f) {
            node->flags |= NodeFlag_Disabled;
            return;
        }
    }

    if (node->flags & NodeFlag_CheckDoorLinks) {
        for (nav_link_t *link = node->links; link != node->links + node->num_links; link++) {
            if (!link->edict)
                continue;
            else if (!link->edict->game_edict)
                continue;
            
            const edict_t *game_edict = link->edict->game_edict;

            if (!game_edict->inuse)
                continue;

            if (game_edict->sv.ent_flags & SVFL_IS_LOCKED_DOOR) {
                node->flags |= NodeFlag_Disabled;
                return;
            }
        }
    }
}

static void Nav_SetupEntities(void)
{
    nav_data.setup_entities = true;
    if (nav_data.num_edicts <= 0)
        return;

    /* Index first in-use map-spawned edict per modelindex in one O(E) pass. */
    int max_model = 0;
    for (int i = 0; i < nav_data.num_edicts; i++) {
        if (nav_data.edicts[i].model > max_model)
            max_model = nav_data.edicts[i].model;
    }

    edict_t **by_model = NULL;
    if (max_model >= 0 && max_model < 16384) {
        by_model = Z_Mallocz((size_t)(max_model + 1) * sizeof(*by_model));
        for (int n = 0; n < ge->num_edicts; n++) {
            edict_t *game_e = EDICT_NUM(n);
            if (!game_e->inuse || !game_e->sv.classname || !*game_e->sv.classname)
                continue;
            int mi = game_e->s.modelindex;
            if (mi >= 0 && mi <= max_model && !by_model[mi])
                by_model[mi] = game_e;
        }
    }

    for (int i = 0; i < nav_data.num_edicts; i++) {
        nav_edict_t *e = &nav_data.edicts[i];
        edict_t *game_e = (by_model && e->model >= 0 && e->model <= max_model)
            ? by_model[e->model] : NULL;
        if (!game_e && !by_model) {
            for (int n = 0; n < ge->num_edicts; n++) {
                edict_t *cand = EDICT_NUM(n);
                if (!cand->inuse || cand->s.modelindex != e->model ||
                    !cand->sv.classname || !*cand->sv.classname)
                    continue;
                game_e = cand;
                break;
            }
        }
        if (game_e) {
            if (Q_strncasecmp(game_e->sv.classname, "func_", 5) &&
                Q_strncasecmp(game_e->sv.classname, "trigger_", 8))
                Com_WPrintf("Nav entity %i (of type %s) might not be safe as an entity\n", i, game_e->sv.classname);
            e->game_edict = game_e;
        } else {
            Com_WPrintf("Nav entity %i appears to be missing (needs entity with model %i)\n", i, e->model);
        }
    }

    Z_Free(by_model);
}

void Nav_Frame(void)
{
    nav_data.nav_frame++;

    if (nav_data.nav_frame > sv_fps->integer)
        if (!nav_data.setup_entities)
            Nav_SetupEntities();

    for (int i = 0; i < nav_data.num_conditional_nodes; i++)
        Nav_UpdateConditionalNode(nav_data.conditional_nodes[i]);

#if USE_REF
    Nav_Debug();
#endif
}

void Nav_Init(void)
{
#if USE_REF
    nav_debug = Cvar_Get("nav_debug", "0", 0);
    nav_debug_range = Cvar_Get("nav_debug_range", "512", 0);
#endif
}

void Nav_Shutdown(void)
{
    Z_LeakTest(TAG_NAV);
}

void Nav_RegisterEdict(const edict_t *edict)
{
    size_t free_slot = nav_data.num_registered_edicts;

    for (size_t i = 0; i < nav_data.num_registered_edicts; i++) {
        if (nav_data.registered_edicts[i] == edict) {
            return;
        } else if (nav_data.registered_edicts[i] == NULL) {
            free_slot = i;
        }
    }

    if (free_slot >= MAX_EDICTS) {
        return;
    }

    nav_data.registered_edicts[free_slot] = edict;

    if (free_slot == nav_data.num_registered_edicts) {
        nav_data.num_registered_edicts++;
    }
}

void Nav_UnRegisterEdict(const edict_t *edict)
{
    for (int i = 0; i < nav_data.num_edicts; i++) {
        if (nav_data.edicts[i].game_edict == edict) {
            nav_data.edicts[i].game_edict = NULL;
            break;
        }
    }

    for (size_t i = 0; i < nav_data.num_registered_edicts; i++) {
        if (nav_data.registered_edicts[i] == edict) {
            nav_data.registered_edicts[i] = NULL;

            while (nav_data.num_registered_edicts > 0 &&
                   nav_data.registered_edicts[nav_data.num_registered_edicts - 1] == NULL) {
                nav_data.num_registered_edicts--;
            }
            return;
        }
    }
}
