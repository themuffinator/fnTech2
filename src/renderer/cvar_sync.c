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

#define R_CVAR_SYNC_MAX_LINKS 256
#define R_CVAR_SYNC_MAX_NODES 256

typedef struct {
    cvar_t     *primary;
    cvar_t     *alias;
    xchanged_t  on_change;
} r_cvar_sync_link_t;

typedef struct {
    cvar_t     *var;
    xchanged_t  orig_changed;
} r_cvar_sync_node_t;

static r_cvar_sync_link_t r_sync_links[R_CVAR_SYNC_MAX_LINKS];
static int r_sync_count;
static r_cvar_sync_node_t r_sync_nodes[R_CVAR_SYNC_MAX_NODES];
static int r_sync_node_count;
static bool r_sync_active;

static void R_CvarSync_Changed(cvar_t *self);

static void R_CvarSync_TrackNode(cvar_t *var)
{
    if (!var) {
        return;
    }

    for (int i = 0; i < r_sync_node_count; i++) {
        if (r_sync_nodes[i].var == var) {
            if (var->changed && var->changed != R_CvarSync_Changed) {
                r_sync_nodes[i].orig_changed = var->changed;
            }
            var->changed = R_CvarSync_Changed;
            return;
        }
    }

    if (r_sync_node_count < R_CVAR_SYNC_MAX_NODES) {
        r_sync_nodes[r_sync_node_count++] = (r_cvar_sync_node_t){
            .var = var,
            .orig_changed = (var->changed != R_CvarSync_Changed) ? var->changed : NULL,
        };
    }

    var->changed = R_CvarSync_Changed;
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
    cvar_t *visited[R_CVAR_SYNC_MAX_NODES];
    int visited_count = 0;
    visited[visited_count++] = self;

    const char *target_value = self->string ? self->string : "";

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
            if (visited_count < R_CVAR_SYNC_MAX_NODES) {
                visited[visited_count++] = peer;
            }
            if (!peer->string || strcmp(peer->string, target_value) != 0) {
                Cvar_SetByVar(peer, target_value, FROM_CODE);
            }
        }
    }

    // Invoke preserved per-cvar callbacks for every node in this component.
    for (int i = 0; i < r_sync_node_count; i++) {
        if (r_sync_nodes[i].orig_changed &&
            R_CvarSync_Contains(visited, visited_count, r_sync_nodes[i].var)) {
            r_sync_nodes[i].orig_changed(r_sync_nodes[i].var);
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
        }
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

    if (r_sync_count >= R_CVAR_SYNC_MAX_LINKS) {
        Com_WPrintf("R_CvarSync_Register: sync table full\n");
        return;
    }

    r_sync_links[r_sync_count++] = (r_cvar_sync_link_t){
        .primary = primary,
        .alias = alias,
        .on_change = on_change,
    };

    R_CvarSync_TrackNode(primary);
    R_CvarSync_TrackNode(alias);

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

    // If an alias value pulled into primary on startup, notify primary's original callback.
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

void R_CvarSync_ClearAll(void)
{
    for (int i = 0; i < r_sync_node_count; i++) {
        cvar_t *var = r_sync_nodes[i].var;
        if (var && var->changed == R_CvarSync_Changed) {
            var->changed = r_sync_nodes[i].orig_changed;
        }
    }
    memset(r_sync_nodes, 0, sizeof(r_sync_nodes));
    r_sync_node_count = 0;
    memset(r_sync_links, 0, sizeof(r_sync_links));
    r_sync_count = 0;
    r_sync_active = false;
}
