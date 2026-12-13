/*
Copyright (C) 2026 fnTech2 contributors

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.
*/

#include "renderer/cvar_sync.h"
#include "common/common.h"

#include <stdlib.h>

#define R_CVAR_SYNC_INITIAL_CAP 64

typedef struct {
    cvar_t     *primary;
    cvar_t     *alias;
    xchanged_t  on_change;
} r_cvar_sync_link_t;

typedef struct {
    cvar_t     *var;
    xchanged_t  orig_changed;
} r_cvar_sync_node_t;

static r_cvar_sync_link_t *r_sync_links;
static int r_sync_count;
static int r_sync_capacity;

static r_cvar_sync_node_t *r_sync_nodes;
static int r_sync_node_count;
static int r_sync_node_capacity;

static bool r_sync_active;

static void R_CvarSync_Changed(cvar_t *self);

static bool R_CvarSync_EnsureLinks(int needed)
{
    if (needed <= r_sync_capacity) {
        return true;
    }

    int new_cap = r_sync_capacity ? r_sync_capacity * 2 : R_CVAR_SYNC_INITIAL_CAP;
    while (new_cap < needed) {
        if (new_cap > INT_MAX / 2) {
            return false;
        }
        new_cap *= 2;
    }

    r_cvar_sync_link_t *grown =
        realloc(r_sync_links, (size_t)new_cap * sizeof(*grown));
    if (!grown) {
        Com_WPrintf("R_CvarSync: out of memory growing link table to %d\n", new_cap);
        return false;
    }

    r_sync_links = grown;
    r_sync_capacity = new_cap;
    return true;
}

static bool R_CvarSync_EnsureNodes(int needed)
{
    if (needed <= r_sync_node_capacity) {
        return true;
    }

    int new_cap = r_sync_node_capacity ? r_sync_node_capacity * 2 : R_CVAR_SYNC_INITIAL_CAP;
    while (new_cap < needed) {
        if (new_cap > INT_MAX / 2) {
            return false;
        }
        new_cap *= 2;
    }

    r_cvar_sync_node_t *grown =
        realloc(r_sync_nodes, (size_t)new_cap * sizeof(*grown));
    if (!grown) {
        Com_WPrintf("R_CvarSync: out of memory growing node table to %d\n", new_cap);
        return false;
    }

    r_sync_nodes = grown;
    r_sync_node_capacity = new_cap;
    return true;
}

static bool R_CvarSync_TrackNode(cvar_t *var)
{
    if (!var) {
        return false;
    }

    for (int i = 0; i < r_sync_node_count; i++) {
        if (r_sync_nodes[i].var == var) {
            if (var->changed && var->changed != R_CvarSync_Changed) {
                r_sync_nodes[i].orig_changed = var->changed;
            }
            var->changed = R_CvarSync_Changed;
            return true;
        }
    }

    if (!R_CvarSync_EnsureNodes(r_sync_node_count + 1)) {
        return false;
    }

    r_sync_nodes[r_sync_node_count++] = (r_cvar_sync_node_t){
        .var = var,
        .orig_changed = (var->changed != R_CvarSync_Changed) ? var->changed : NULL,
    };
    var->changed = R_CvarSync_Changed;
    return true;
}

static bool R_CvarSync_VarStillLinked(const cvar_t *var)
{
    for (int i = 0; i < r_sync_count; i++) {
        if (r_sync_links[i].primary == var || r_sync_links[i].alias == var) {
            return true;
        }
    }
    return false;
}

static void R_CvarSync_UntrackNodeIfUnused(cvar_t *var)
{
    if (!var || R_CvarSync_VarStillLinked(var)) {
        return;
    }

    for (int i = 0; i < r_sync_node_count; i++) {
        if (r_sync_nodes[i].var == var) {
            if (var->changed == R_CvarSync_Changed) {
                var->changed = r_sync_nodes[i].orig_changed;
            }
            r_sync_nodes[i] = r_sync_nodes[--r_sync_node_count];
            return;
        }
    }
}

static bool R_CvarSync_Contains(cvar_t *const *list, int count, const cvar_t *var)
{
    for (int i = 0; i < count; i++) {
        if (list[i] == var) {
            return true;
        }
    }
    return false;
}

static void R_CvarSync_PropagateValue(cvar_t *const *visited, int visited_count,
                                      const char *value)
{
    const char *target = value ? value : "";
    for (int i = 0; i < visited_count; i++) {
        cvar_t *node = visited[i];
        if (node && (!node->string || strcmp(node->string, target) != 0)) {
            Cvar_SetByVar(node, target, FROM_CODE);
        }
    }
}

static void R_CvarSync_Changed(cvar_t *self)
{
    if (!self || r_sync_active) {
        return;
    }

    r_sync_active = true;

    // Collect the exact connected component containing `self` via BFS so
    // unrelated cvar groups that happen to share the same string value never
    // cross-talk, while transitive chains (e.g. gl_foo <-> r_foo <-> vk_foo)
    // propagate cleanly in one pass.
    cvar_t *stack_visited[64];
    cvar_t **visited = stack_visited;
    int visited_cap = (int)q_countof(stack_visited);
    if (r_sync_node_count + 1 > visited_cap) {
        visited_cap = r_sync_node_count + 1;
        visited = malloc((size_t)visited_cap * sizeof(*visited));
        if (!visited) {
            visited = stack_visited;
            visited_cap = (int)q_countof(stack_visited);
        }
    }

    int visited_count = 0;
    visited[visited_count++] = self;

    const char *initial_value = self->string ? self->string : "";

    for (int head = 0; head < visited_count; head++) {
        cvar_t *cur = visited[head];
        for (int i = 0; i < r_sync_count; i++) {
            r_cvar_sync_link_t *link = &r_sync_links[i];
            cvar_t *peer = NULL;
            if (link->primary == cur) {
                peer = link->alias;
            } else if (link->alias == cur) {
                peer = link->primary;
            }
            if (!peer || R_CvarSync_Contains(visited, visited_count, peer)) {
                continue;
            }
            if (visited_count < visited_cap) {
                visited[visited_count++] = peer;
            }
            if (!peer->string || strcmp(peer->string, initial_value) != 0) {
                Cvar_SetByVar(peer, initial_value, FROM_CODE);
            }
        }
    }

    // Snapshot the settled value before callbacks run so we can detect if any
    // callback clamps or resets a cvar (e.g. invalid texture mode or out-of-
    // range multisamples) and mirror the clamped value to all peers.
    char settled_buf[MAX_STRING_CHARS];
    Q_strlcpy(settled_buf, initial_value, sizeof(settled_buf));
    const char *normalized_value = NULL;

    // Invoke preserved per-cvar callbacks for every node in this component.
    for (int i = 0; i < r_sync_node_count; i++) {
        if (r_sync_nodes[i].orig_changed &&
            R_CvarSync_Contains(visited, visited_count, r_sync_nodes[i].var)) {
            cvar_t *node = r_sync_nodes[i].var;
            r_sync_nodes[i].orig_changed(node);
            if (node->string && strcmp(node->string, settled_buf) != 0) {
                Q_strlcpy(settled_buf, node->string, sizeof(settled_buf));
                normalized_value = settled_buf;
            }
        }
    }

    // Invoke explicit link callbacks once after all synced values settle.
    for (int i = 0; i < r_sync_count; i++) {
        r_cvar_sync_link_t *link = &r_sync_links[i];
        if (!link->on_change || !link->primary) {
            continue;
        }
        if (R_CvarSync_Contains(visited, visited_count, link->primary) ||
            R_CvarSync_Contains(visited, visited_count, link->alias)) {
            link->on_change(link->primary);
            if (link->primary->string &&
                strcmp(link->primary->string, settled_buf) != 0) {
                Q_strlcpy(settled_buf, link->primary->string, sizeof(settled_buf));
                normalized_value = settled_buf;
            }
        }
    }

    if (normalized_value) {
        R_CvarSync_PropagateValue(visited, visited_count, normalized_value);
    }

    if (visited != stack_visited) {
        free(visited);
    }

    r_sync_active = false;
}

void R_CvarSync_Register(cvar_t *primary, cvar_t *alias, xchanged_t on_change)
{
    if (!primary || !alias || primary == alias) {
        return;
    }

    for (int i = 0; i < r_sync_count; i++) {
        if ((r_sync_links[i].primary == primary && r_sync_links[i].alias == alias) ||
            (r_sync_links[i].primary == alias && r_sync_links[i].alias == primary)) {
            if (on_change) {
                r_sync_links[i].on_change = on_change;
            }
            return;
        }
    }

    if (!R_CvarSync_EnsureLinks(r_sync_count + 1)) {
        return;
    }

    if (!R_CvarSync_TrackNode(primary) || !R_CvarSync_TrackNode(alias)) {
        R_CvarSync_UntrackNodeIfUnused(primary);
        R_CvarSync_UntrackNodeIfUnused(alias);
        return;
    }

    r_sync_links[r_sync_count++] = (r_cvar_sync_link_t){
        .primary = primary,
        .alias = alias,
        .on_change = on_change,
    };

    r_sync_active = true;
    bool primary_updated = false;
    bool alias_updated = false;
    if (!(primary->flags & CVAR_MODIFIED) && (alias->flags & CVAR_MODIFIED)) {
        if (!primary->string || strcmp(primary->string, alias->string) != 0) {
            Cvar_SetByVar(primary, alias->string, FROM_CODE);
            primary_updated = true;
        }
    } else if (!alias->string || strcmp(alias->string, primary->string) != 0) {
        Cvar_SetByVar(alias, primary->string, FROM_CODE);
        alias_updated = true;
    }

    // If an alias value pulled into primary on startup, notify primary's callback
    // and propagate any normalization back to alias.
    if (primary_updated) {
        for (int i = 0; i < r_sync_node_count; i++) {
            if (r_sync_nodes[i].var == primary && r_sync_nodes[i].orig_changed) {
                r_sync_nodes[i].orig_changed(primary);
                break;
            }
        }
        if (on_change) {
            on_change(primary);
        }
        if (primary->string && (!alias->string || strcmp(alias->string, primary->string) != 0)) {
            Cvar_SetByVar(alias, primary->string, FROM_CODE);
        }
    } else if (alias_updated) {
        for (int i = 0; i < r_sync_node_count; i++) {
            if (r_sync_nodes[i].var == alias && r_sync_nodes[i].orig_changed) {
                r_sync_nodes[i].orig_changed(alias);
                break;
            }
        }
    }
    r_sync_active = false;
}

void R_CvarSync_Unregister(cvar_t *primary, cvar_t *alias)
{
    if (!primary || !alias) {
        return;
    }

    bool removed = false;
    for (int i = 0; i < r_sync_count; ) {
        if ((r_sync_links[i].primary == primary && r_sync_links[i].alias == alias) ||
            (r_sync_links[i].primary == alias && r_sync_links[i].alias == primary)) {
            r_sync_links[i] = r_sync_links[--r_sync_count];
            removed = true;
        } else {
            i++;
        }
    }

    if (removed) {
        R_CvarSync_UntrackNodeIfUnused(primary);
        R_CvarSync_UntrackNodeIfUnused(alias);
    }
}

void R_CvarSync_ClearAll(void)
{
    for (int i = 0; i < r_sync_node_count; i++) {
        cvar_t *var = r_sync_nodes[i].var;
        if (var && var->changed == R_CvarSync_Changed) {
            var->changed = r_sync_nodes[i].orig_changed;
        }
    }
    free(r_sync_nodes);
    r_sync_nodes = NULL;
    r_sync_node_count = 0;
    r_sync_node_capacity = 0;

    free(r_sync_links);
    r_sync_links = NULL;
    r_sync_count = 0;
    r_sync_capacity = 0;

    r_sync_active = false;
}
