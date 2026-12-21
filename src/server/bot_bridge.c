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

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

/*
 * bot_bridge.c -- C11 server facade connecting fnTech2's server loop, frozen
 * game_import_t/game_export_t & game3_proxy boundaries, and the C++17 bot core.
 */

#include "server.h"
#include "server/bot.h"
#include "server/nav.h"
#include "common/game_profile.h"
#include "common/storage.h"
#include "q1/q1_server.h"

#if USE_REF
#include "refresh/refresh.h"
#endif

#ifdef _WIN32
#include <windows.h>
#else
#include <time.h>
#endif

static bot_core_t *bot_core;
static bool bot_initialized;

/* Console variables */
static cvar_t *bot_enable;
static cvar_t *bot_nav_backend;
static cvar_t *bot_nav_lazy;
static cvar_t *bot_nav_debug;
static cvar_t *bot_nav_debug_range;
static cvar_t *bot_debug;
static cvar_t *bot_skill;
static cvar_t *bot_skillVariance;
static cvar_t *bot_minClients;
static cvar_t *bot_startCount;
static cvar_t *bot_chat;
static cvar_t *bot_chatDelayScale;
static cvar_t *bot_thinkBudgetUs;
static cvar_t *bot_losBudget;
static cvar_t *bot_searchBudget;

/* Forward declarations of bridge callbacks */
static void bot_sync_config(void);
static void bridge_emit_client_cmd(void *ud, int32_t client_num, const char *cmd_text);
static void bridge_get_gamemode(void *ud, bot_gamemode_info_t *out);

static uint64_t bridge_microseconds(void *ud)
{
    (void)ud;
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER now;
    if (!freq.QuadPart) {
        QueryPerformanceFrequency(&freq);
    }
    QueryPerformanceCounter(&now);
    const uint64_t q = (uint64_t)now.QuadPart;
    const uint64_t f = (uint64_t)freq.QuadPart;
    if (f == 0)
        return 0;
    return (q / f) * 1000000ULL + ((q % f) * 1000000ULL) / f;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)(ts.tv_nsec / 1000ULL);
#endif
}

static bot_trace_t bridge_trace(void *ud, const float start[3], const float mins[3],
                                const float maxs[3], const float end[3],
                                int32_t pass_entnum, uint32_t content_mask)
{
    (void)ud;
    bot_trace_t out;
    memset(&out, 0, sizeof(out));
    out.fraction = 1.0f;
    out.entnum = -1;

    if (!ge || !sv.cm.cache) {
        VectorCopy(end, out.endpos);
        return out;
    }

    edict_t *pass = NULL;
    if (pass_entnum >= 0 && pass_entnum < (int32_t)ge->num_edicts) {
        pass = EDICT_NUM(pass_entnum);
    }

    trace_t tr = SV_Trace(start, mins, maxs, end, pass, (contents_t)content_mask);
    out.allsolid = tr.allsolid;
    out.startsolid = tr.startsolid;
    out.fraction = tr.fraction;
    VectorCopy(tr.endpos, out.endpos);
    VectorCopy(tr.plane.normal, out.plane_normal);
    out.plane_dist = tr.plane.dist;
    out.surface_flags = tr.surface ? (uint32_t)tr.surface->flags : 0u;
    out.contents = (uint32_t)tr.contents;
    out.entnum = tr.ent ? NUM_FOR_EDICT(tr.ent) : -1;
    return out;
}

static uint32_t bridge_point_contents(void *ud, const float point[3])
{
    (void)ud;
    if (!sv.cm.cache)
        return 0u;
    return (uint32_t)SV_PointContents(point);
}

static bool bridge_in_vis(const float p1[3], const float p2[3], bool phs, bool portals)
{
    if (!sv.cm.cache)
        return false;

    const mleaf_t *leaf1 = CM_PointLeaf(&sv.cm, p1);
    const mleaf_t *leaf2 = CM_PointLeaf(&sv.cm, p2);
    if (!leaf1 || !leaf2 || leaf2->cluster < 0)
        return false;

    visrow_t mask;
    BSP_ClusterVis(sv.cm.cache, &mask, leaf1->cluster, phs ? DVIS_PHS : DVIS_PVS);
    if (!Q_IsBitSet(mask.b, leaf2->cluster))
        return false;

    if (portals && !CM_AreasConnected(&sv.cm, leaf1->area, leaf2->area))
        return false;

    return true;
}

static bool bridge_in_pvs(void *ud, const float p1[3], const float p2[3], bool portals)
{
    (void)ud;
    return bridge_in_vis(p1, p2, false, portals);
}

static bool bridge_in_phs(void *ud, const float p1[3], const float p2[3], bool portals)
{
    (void)ud;
    return bridge_in_vis(p1, p2, true, portals);
}

static int32_t bridge_cluster_for_point(void *ud, const float point[3], int32_t *out_area)
{
    (void)ud;
    if (!sv.cm.cache) {
        if (out_area)
            *out_area = 0;
        return -1;
    }
    const mleaf_t *leaf = CM_PointLeaf(&sv.cm, point);
    if (!leaf) {
        if (out_area)
            *out_area = 0;
        return -1;
    }
    if (out_area)
        *out_area = leaf->area;
    return leaf->cluster;
}

static bool bridge_cluster_vis_row(void *ud, int32_t cluster, bool phs,
                                   uint8_t *out_row, size_t row_cap, size_t *out_bytes)
{
    (void)ud;
    if (!sv.cm.cache || !out_row || row_cap == 0)
        return false;

    const bsp_t *bsp = sv.cm.cache;
    size_t row_bytes = (bsp->vis && bsp->visrowsize > 0) ? (size_t)bsp->visrowsize : 0;
    if (row_bytes == 0 || row_bytes > row_cap || row_bytes > sizeof(visrow_t))
        return false;

    visrow_t mask;
    BSP_ClusterVis(bsp, &mask, cluster, phs ? DVIS_PHS : DVIS_PVS);
    memcpy(out_row, mask.b, row_bytes);
    if (out_bytes)
        *out_bytes = row_bytes;
    return true;
}

static bool bridge_areas_connected(void *ud, int32_t area1, int32_t area2)
{
    (void)ud;
    if (!sv.cm.cache)
        return true;
    return CM_AreasConnected(&sv.cm, area1, area2);
}

/* Mark brush ownership by traversing each BSP submodel's node/leaf subtree */
static void tag_model_brushes_r(const bsp_t *bsp, const mnode_t *node,
                                int32_t model_idx, int32_t *brush_owner)
{
    if (!node)
        return;

    if (!node->plane) {
        const mleaf_t *leaf = (const mleaf_t *)node;
        for (int i = 0; i < leaf->numleafbrushes; i++) {
            const mbrush_t *b = leaf->firstleafbrush[i];
            if (!b)
                continue;
            ptrdiff_t idx = b - bsp->brushes;
            if (idx >= 0 && idx < bsp->numbrushes) {
                if (brush_owner[idx] < 0)
                    brush_owner[idx] = model_idx;
            }
        }
        return;
    }

    tag_model_brushes_r(bsp, node->children[0], model_idx, brush_owner);
    tag_model_brushes_r(bsp, node->children[1], model_idx, brush_owner);
}

static bool bridge_get_bsp_world(void *ud, bot_bsp_world_view_t *out_view)
{
    (void)ud;
    if (!out_view || !sv.cm.cache)
        return false;

    memset(out_view, 0, sizeof(*out_view));
    const bsp_t *bsp = sv.cm.cache;

    if (bsp->numbrushes <= 0 || bsp->numbrushsides <= 0 || bsp->nummodels <= 0)
        return false;

    int32_t *brush_owner = Z_TagMalloc((size_t)bsp->numbrushes * sizeof(int32_t), TAG_BOT);
    for (int i = 0; i < bsp->numbrushes; i++)
        brush_owner[i] = -1;

    /* Tag submodels first (or model 0 first): tag model 0 first so worldspawn
     * brushes always remain 0, then inline submodels *1..*N. */
    for (int m = 0; m < bsp->nummodels; m++) {
        tag_model_brushes_r(bsp, bsp->models[m].headnode, m, brush_owner);
    }

    bot_bsp_brush_t *brushes = Z_TagMalloc((size_t)bsp->numbrushes * sizeof(bot_bsp_brush_t), TAG_BOT);
    bot_bsp_brushside_t *sides = Z_TagMalloc((size_t)bsp->numbrushsides * sizeof(bot_bsp_brushside_t), TAG_BOT);
    bot_bsp_submodel_t *submodels = Z_TagMalloc((size_t)bsp->nummodels * sizeof(bot_bsp_submodel_t), TAG_BOT);

    for (int i = 0; i < bsp->numbrushsides; i++) {
        const mbrushside_t *s = &bsp->brushsides[i];
        if (s->plane) {
            VectorCopy(s->plane->normal, sides[i].normal);
            sides[i].dist = s->plane->dist;
        } else {
            VectorClear(sides[i].normal);
            sides[i].dist = 0.0f;
        }
        sides[i].surf_flags = s->texinfo ? (uint32_t)s->texinfo->c.flags : 0u;
    }

    for (int i = 0; i < bsp->numbrushes; i++) {
        const mbrush_t *b = &bsp->brushes[i];
        brushes[i].contents = (uint32_t)b->contents;
        brushes[i].first_side = b->firstbrushside ? (uint32_t)(b->firstbrushside - bsp->brushsides) : 0u;
        brushes[i].num_sides = (uint32_t)(b->numsides > 0 ? b->numsides : 0);
        brushes[i].model_index = (brush_owner[i] >= 0) ? brush_owner[i] : 0;
    }

    for (int m = 0; m < bsp->nummodels; m++) {
        VectorCopy(bsp->models[m].mins, submodels[m].mins);
        VectorCopy(bsp->models[m].maxs, submodels[m].maxs);
        VectorCopy(bsp->models[m].origin, submodels[m].origin);
    }

    Z_Free(brush_owner);

    out_view->map_name = sv.name;
    out_view->checksum = bsp->checksum;
    out_view->entity_string = sv.cm.entitystring ? sv.cm.entitystring : bsp->entitystring;
    out_view->num_brushes = (uint32_t)bsp->numbrushes;
    out_view->brushes = brushes;
    out_view->num_sides = (uint32_t)bsp->numbrushsides;
    out_view->sides = sides;
    out_view->num_submodels = (uint32_t)bsp->nummodels;
    out_view->submodels = submodels;
    VectorCopy(bsp->models[0].mins, out_view->world_mins);
    VectorCopy(bsp->models[0].maxs, out_view->world_maxs);
    out_view->num_clusters = bsp->vis ? (int32_t)bsp->vis->numclusters : 0;
    out_view->vis_row_bytes = bsp->visrowsize;
    return true;
}

static void bridge_release_bsp_world(void *ud, bot_bsp_world_view_t *view)
{
    (void)ud;
    if (!view)
        return;
    Z_Free((void *)view->brushes);
    Z_Free((void *)view->sides);
    Z_Free((void *)view->submodels);
    memset(view, 0, sizeof(*view));
}

static int32_t bridge_get_num_edicts(void *ud)
{
    (void)ud;
    return ge ? (int32_t)ge->num_edicts : 0;
}

static int32_t bridge_get_max_edicts(void *ud)
{
    (void)ud;
    return ge ? (int32_t)ge->max_edicts : 0;
}

static const char *classic_weapon_use_name(int32_t weapon_id)
{
    switch (weapon_id) {
    case 1:  return "Blaster";
    case 2:  return "Shotgun";
    case 3:  return "Super Shotgun";
    case 4:  return "Machinegun";
    case 5:  return "Chaingun";
    case 6:  return "Grenades";
    case 7:  return "Grenade Launcher";
    case 8:  return "Rocket Launcher";
    case 9:  return "HyperBlaster";
    case 10: return "Railgun";
    case 11: return "BFG10K";
    case 12: return "Chainfist";
    case 13: return "Ionripper";
    case 14: return "Phalanx";
    case 15: return "ETF Rifle";
    case 16: return "Prox Launcher";
    case 17: return "Plasma Beam";
    case 18: return "Disruptor";
    default: return NULL;
    }
}

static int32_t classic_weapon_from_model(const char *model)
{
    if (!model || !*model)
        return 0;
    if (strstr(model, "v_blast") || strstr(model, "g_blast")) return 1;
    if (strstr(model, "v_shotg2") || strstr(model, "g_shotg2")) return 3;
    if (strstr(model, "v_shotg") || strstr(model, "g_shotg")) return 2;
    if (strstr(model, "v_machn") || strstr(model, "g_machn")) return 4;
    if (strstr(model, "v_chainf") || strstr(model, "g_chainf")) return 12;
    if (strstr(model, "v_chain") || strstr(model, "g_chain")) return 5;
    if (strstr(model, "v_handgr")) return 6;
    if (strstr(model, "v_plaunch") || strstr(model, "g_plaunch")) return 16;
    if (strstr(model, "v_launch") || strstr(model, "g_launch")) return 7;
    if (strstr(model, "v_rocket") || strstr(model, "g_rocket")) return 8;
    if (strstr(model, "v_hyperb") || strstr(model, "g_hyperb")) return 9;
    if (strstr(model, "v_rail") || strstr(model, "g_rail")) return 10;
    if (strstr(model, "v_bfg") || strstr(model, "g_bfg")) return 11;
    if (strstr(model, "v_boomer") || strstr(model, "g_boom")) return 13;
    if (strstr(model, "v_shotx") || strstr(model, "g_shotx") ||
        strstr(model, "v_mag") || strstr(model, "g_mag")) return 14;
    if (strstr(model, "v_etf") || strstr(model, "g_etf")) return 15;
    if (strstr(model, "v_beamer") || strstr(model, "g_beamer") ||
        strstr(model, "v_plasb") || strstr(model, "g_plasb")) return 17;
    if (strstr(model, "v_dist") || strstr(model, "g_dist") ||
        strstr(model, "v_disint") || strstr(model, "g_disint")) return 18;
    return 0;
}

static const char *classic_classname_from_model(const char *model, uint32_t *out_extra_cat, int32_t *out_item_id)
{
    if (!model || !*model)
        return NULL;

    int32_t wid = classic_weapon_from_model(model);
    if (wid > 0 && strstr(model, "/g_")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_WEAPON;
        *out_item_id = wid;
        static const char *const wnames[19] = {
            "", "weapon_blaster", "weapon_shotgun", "weapon_supershotgun",
            "weapon_machinegun", "weapon_chaingun", "ammo_grenades",
            "weapon_grenadelauncher", "weapon_rocketlauncher", "weapon_hyperblaster",
            "weapon_railgun", "weapon_bfg", "weapon_chainfist", "weapon_ionripper",
            "weapon_phalanx", "weapon_etf_rifle", "weapon_proxlauncher",
            "weapon_plasmabeam", "weapon_disintegrator"
        };
        return wnames[wid];
    }

    if (strstr(model, "items/healing/stimpack")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_HEALTH;
        return "item_health_small";
    }
    if (strstr(model, "items/healing/medium")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_HEALTH;
        return "item_health";
    }
    if (strstr(model, "items/healing/large")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_HEALTH;
        return "item_health_large";
    }
    if (strstr(model, "items/mega_h")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_HEALTH | BOT_ENTCAT_POWERUP;
        return "item_health_mega";
    }
    if (strstr(model, "items/armor/shard")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR;
        return "item_armor_shard";
    }
    if (strstr(model, "items/armor/jacket")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR;
        return "item_armor_jacket";
    }
    if (strstr(model, "items/armor/combat")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR;
        return "item_armor_combat";
    }
    if (strstr(model, "items/armor/body")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR;
        return "item_armor_body";
    }
    if (strstr(model, "items/armor/screen")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR | BOT_ENTCAT_POWERUP;
        return "item_power_screen";
    }
    if (strstr(model, "items/armor/shield")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR | BOT_ENTCAT_POWERUP;
        return "item_power_shield";
    }
    if (strstr(model, "items/quaddama")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
        return "item_quad";
    }
    if (strstr(model, "items/quadfire")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
        return "item_quadfire";
    }
    if (strstr(model, "items/ddamage")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
        return "item_double";
    }
    if (strstr(model, "items/invulner")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
        return "item_invulnerability";
    }
    if (strstr(model, "items/adrenal")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP | BOT_ENTCAT_HEALTH;
        return "item_adrenaline";
    }
    if (strstr(model, "items/defender") || strstr(model, "items/hunter") ||
        strstr(model, "items/vengnce") || strstr(model, "items/dopple")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
        return "item_sphere";
    }
    if (strstr(model, "ctf/resistance") || strstr(model, "ctf/strength") ||
        strstr(model, "ctf/haste") || strstr(model, "ctf/regeneration")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
        return "item_tech";
    }
    if (strstr(model, "items/ammo/shells")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_shells";
    }
    if (strstr(model, "items/ammo/bullets")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_bullets";
    }
    if (strstr(model, "items/ammo/cells")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_cells";
    }
    if (strstr(model, "items/ammo/rockets")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_rockets";
    }
    if (strstr(model, "items/ammo/slugs")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_slugs";
    }
    if (strstr(model, "items/ammo/grenades")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_grenades";
    }
    if (strstr(model, "objects/ammo")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_magslug";
    }
    if (strstr(model, "ammo/am_flechette")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_flechettes";
    }
    if (strstr(model, "ammo/am_prox")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_prox";
    }
    if (strstr(model, "ammo/am_tesl")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_tesla";
    }
    if (strstr(model, "ammo/am_disr")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
        return "ammo_disruptor";
    }
    if (strstr(model, "objects/rocket")) {
        *out_extra_cat |= BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
        return "rocket";
    }
    if (strstr(model, "objects/grenade")) {
        *out_extra_cat |= BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
        return "grenade";
    }
    if (strstr(model, "objects/plas1") || strstr(model, "proj/disintegrator")) {
        *out_extra_cat |= BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
        return "plasma";
    }
    if (strstr(model, "objects/laser") || strstr(model, "objects/blaser") ||
        strstr(model, "objects/boomrang") || strstr(model, "proj/flechette")) {
        *out_extra_cat |= BOT_ENTCAT_PROJECTILE;
        return "bolt";
    }
    if (strstr(model, "weapons/g_prox") || strstr(model, "weapons/g_tesla") ||
        strstr(model, "weapons/g_nuke") || strstr(model, "weapons/z_trap")) {
        *out_extra_cat |= BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
        return "prox";
    }
    if (strstr(model, "ctf/flag1") || strstr(model, "flag1")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_OBJECTIVE;
        return "item_flag_team1";
    }
    if (strstr(model, "ctf/flag2") || strstr(model, "flag2")) {
        *out_extra_cat |= BOT_ENTCAT_ITEM | BOT_ENTCAT_OBJECTIVE;
        return "item_flag_team2";
    }
    return NULL;
}

typedef struct {
    char        model[MAX_QPATH];
    const char  *classname;
    uint32_t    extra_cat;
    int32_t     item_id;
    bool        valid;
} classic_model_cache_entry_t;

typedef struct {
    char        model[MAX_QPATH];
    int32_t     weapon_id;
    bool        valid;
} classic_gun_cache_entry_t;

typedef struct {
    const char  *ptr;
    uint32_t    cat;
} q2re_cls_cache_entry_t;

#define Q2RE_CLS_CACHE_SIZE 128u

static classic_model_cache_entry_t s_classic_model_cache[MAX_MODELS];
static classic_gun_cache_entry_t   s_classic_gun_cache[MAX_MODELS];
static q2re_cls_cache_entry_t      s_q2re_cls_cache[Q2RE_CLS_CACHE_SIZE];

/* Cached gamemode cvars & per-frame gamemode snapshot */
static struct {
    cvar_t *deathmatch;
    cvar_t *coop;
    cvar_t *ctf;
    cvar_t *teamplay;
    cvar_t *freezetag;
    cvar_t *horde;
    cvar_t *gametype;
    cvar_t *factory;
    cvar_t *ft_thaw;
    cvar_t *horde_wave;
    cvar_t *dmflags;
    cvar_t *nofall;
    cvar_t *wstay;
    cvar_t *gravity;
    cvar_t *fraglimit;
    cvar_t *timelimit;
    bool    resolved;
} s_gm_cvars;

static bot_gamemode_info_t s_cached_mode;
static bool                s_cached_worr_teams;
static uint32_t            s_cached_mode_frame = UINT32_MAX;
static int                 s_cached_mode_spawncount = -1;

static void bot_invalidate_frame_caches(void)
{
    s_cached_mode_frame = UINT32_MAX;
    s_cached_mode_spawncount = -1;
}

static void bot_reset_map_caches(void)
{
    memset(s_classic_model_cache, 0, sizeof(s_classic_model_cache));
    memset(s_classic_gun_cache, 0, sizeof(s_classic_gun_cache));
    memset(s_q2re_cls_cache, 0, sizeof(s_q2re_cls_cache));
    memset(&s_gm_cvars, 0, sizeof(s_gm_cvars));
    bot_invalidate_frame_caches();
}

static void bot_resolve_gm_cvars(void)
{
    if (!s_gm_cvars.resolved) {
        s_gm_cvars.deathmatch = Cvar_FindVar("deathmatch");
        s_gm_cvars.coop       = Cvar_FindVar("coop");
        s_gm_cvars.ctf        = Cvar_FindVar("ctf");
        s_gm_cvars.teamplay   = Cvar_FindVar("teamplay");
        s_gm_cvars.freezetag  = Cvar_FindVar("freezetag");
        s_gm_cvars.horde      = Cvar_FindVar("horde");
        s_gm_cvars.gametype   = Cvar_FindVar("g_gametype");
        s_gm_cvars.factory    = Cvar_FindVar("g_factory");
        s_gm_cvars.ft_thaw    = Cvar_FindVar("g_freezetag_thaw_time");
        s_gm_cvars.horde_wave = Cvar_FindVar("g_horde_starting_wave");
        s_gm_cvars.dmflags    = Cvar_FindVar("dmflags");
        s_gm_cvars.nofall     = Cvar_FindVar("g_dm_no_fall_damage");
        s_gm_cvars.wstay      = Cvar_FindVar("g_dm_weapons_stay");
        s_gm_cvars.gravity    = Cvar_FindVar("sv_gravity");
        s_gm_cvars.fraglimit  = Cvar_FindVar("fraglimit");
        s_gm_cvars.timelimit  = Cvar_FindVar("timelimit");
        s_gm_cvars.resolved   = true;
    }
}

static int32_t classic_weapon_from_gunindex_cached(int gunindex, const char *model)
{
    if (!model || !*model)
        return 0;
    if (gunindex >= 0 && gunindex < MAX_MODELS) {
        classic_gun_cache_entry_t *c = &s_classic_gun_cache[gunindex];
        if (c->valid && strcmp(c->model, model) == 0)
            return c->weapon_id;
        int32_t wid = classic_weapon_from_model(model);
        Q_strlcpy(c->model, model, sizeof(c->model));
        c->weapon_id = wid;
        c->valid = true;
        return wid;
    }
    return classic_weapon_from_model(model);
}

static uint32_t classify_q2re_classname_cached(const char *cls)
{
    if (!cls || !*cls)
        return BOT_ENTCAT_NONE;
    uintptr_t h = (uintptr_t)cls;
    size_t slot = (size_t)((h ^ (h >> 6) ^ (h >> 13)) & (Q2RE_CLS_CACHE_SIZE - 1u));
    if (s_q2re_cls_cache[slot].ptr == cls)
        return s_q2re_cls_cache[slot].cat;

    uint32_t cat = BOT_ENTCAT_NONE;
    if (!Q_strncasecmp(cls, "weapon_", 7))
        cat = BOT_ENTCAT_ITEM | BOT_ENTCAT_WEAPON;
    else if (!Q_strncasecmp(cls, "item_health", 11))
        cat = BOT_ENTCAT_ITEM | BOT_ENTCAT_HEALTH;
    else if (!Q_strncasecmp(cls, "item_armor", 10) || !Q_stricmp(cls, "item_power_screen") || !Q_stricmp(cls, "item_power_shield"))
        cat = BOT_ENTCAT_ITEM | BOT_ENTCAT_ARMOR;
    else if (!Q_strncasecmp(cls, "ammo_", 5))
        cat = BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
    else if (!Q_strncasecmp(cls, "item_quad", 9) || !Q_strncasecmp(cls, "item_invul", 10) ||
             !Q_strncasecmp(cls, "item_invis", 10) || !Q_strncasecmp(cls, "item_double", 11) ||
             !Q_strncasecmp(cls, "item_adrenaline", 15) || !Q_strncasecmp(cls, "item_megahealth", 15) ||
             !Q_strncasecmp(cls, "item_tech", 9) || !Q_strncasecmp(cls, "item_sphere", 11))
        cat = BOT_ENTCAT_ITEM | BOT_ENTCAT_POWERUP;
    else if (!Q_strncasecmp(cls, "item_flag_", 10) || !Q_strncasecmp(cls, "team_CTF_", 9))
        cat = BOT_ENTCAT_ITEM | BOT_ENTCAT_OBJECTIVE;
    else if (!Q_strncasecmp(cls, "func_door", 9))
        cat = BOT_ENTCAT_DOOR;
    else if (!Q_strncasecmp(cls, "func_plat", 9) || !Q_strncasecmp(cls, "func_train", 10))
        cat = BOT_ENTCAT_PLAT;
    else if (!Q_strncasecmp(cls, "func_button", 11))
        cat = BOT_ENTCAT_BUTTON;
    else if (!Q_strncasecmp(cls, "trigger_teleport", 16) || !Q_strncasecmp(cls, "misc_teleporter", 15))
        cat = BOT_ENTCAT_TELEPORT;
    else if (!Q_strncasecmp(cls, "trigger_push", 12))
        cat = BOT_ENTCAT_PUSHER;
    else if (!Q_strncasecmp(cls, "trigger_hurt", 12) || !Q_strncasecmp(cls, "target_laser", 12))
        cat = BOT_ENTCAT_HAZARD;
    else if (!Q_stricmp(cls, "rocket") || !Q_stricmp(cls, "grenade") || !Q_stricmp(cls, "hgrenade") ||
             !Q_stricmp(cls, "bfg blast") || !Q_stricmp(cls, "prox") || !Q_stricmp(cls, "plasma"))
        cat = BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
    else if (!Q_stricmp(cls, "bolt") || !Q_stricmp(cls, "ionripper") || !Q_stricmp(cls, "flechette"))
        cat = BOT_ENTCAT_PROJECTILE;

    s_q2re_cls_cache[slot].ptr = cls;
    s_q2re_cls_cache[slot].cat = cat;
    return cat;
}

static const char *classic_classname_from_model_cached(int modelindex, const char *model,
                                                       uint32_t *out_extra_cat, int32_t *out_item_id)
{
    if (!model || !*model)
        return NULL;
    if (modelindex >= 0 && modelindex < MAX_MODELS) {
        classic_model_cache_entry_t *c = &s_classic_model_cache[modelindex];
        if (c->valid && strcmp(c->model, model) == 0) {
            *out_extra_cat |= c->extra_cat;
            if (c->item_id > 0)
                *out_item_id = c->item_id;
            return c->classname;
        }
        uint32_t extra = 0;
        int32_t iid = 0;
        const char *cls = classic_classname_from_model(model, &extra, &iid);
        Q_strlcpy(c->model, model, sizeof(c->model));
        c->classname = cls;
        c->extra_cat = extra;
        c->item_id = iid;
        c->valid = true;
        *out_extra_cat |= extra;
        if (iid > 0)
            *out_item_id = iid;
        return cls;
    }
    return classic_classname_from_model(model, out_extra_cat, out_item_id);
}

static uint32_t classify_entity(const edict_t *ent, bool is_rerelease, int32_t entnum,
                                const char **out_classic_cls, int32_t *out_classic_item)
{
    uint32_t cat = BOT_ENTCAT_NONE;
    const char *cls = is_rerelease ? ent->sv.classname : NULL;

    if (entnum >= 1 && entnum <= svs.maxclients) {
        cat |= BOT_ENTCAT_PLAYER;
        if (svs.client_pool && svs.client_pool[entnum - 1].is_bot)
            cat |= BOT_ENTCAT_BOT;
    }

    if (ent->svflags & SVF_BOT)
        cat |= BOT_ENTCAT_BOT;
    if (ent->svflags & SVF_MONSTER)
        cat |= BOT_ENTCAT_MONSTER;
    if (ent->svflags & SVF_PROJECTILE)
        cat |= BOT_ENTCAT_PROJECTILE;
    if (ent->svflags & SVF_DOOR)
        cat |= BOT_ENTCAT_DOOR;

    if (is_rerelease) {
        if (ent->sv.ent_flags & SVFL_IS_ITEM)
            cat |= BOT_ENTCAT_ITEM;
        if (ent->sv.ent_flags & SVFL_IS_OBJECTIVE)
            cat |= BOT_ENTCAT_OBJECTIVE;
        if (ent->sv.ent_flags & SVFL_TRAP_DANGER)
            cat |= BOT_ENTCAT_HAZARD;
    }

    if (cls && *cls) {
        cat |= classify_q2re_classname_cached(cls);
    } else if (!is_rerelease) {
        /* Classic Q2 inference from entity_state_t flags & model configstrings */
        if (ent->s.effects & (EF_ROTATE | EF_FLAG1 | EF_FLAG2))
            cat |= BOT_ENTCAT_ITEM;
        if (ent->s.effects & (EF_FLAG1 | EF_FLAG2))
            cat |= BOT_ENTCAT_OBJECTIVE;
        if (ent->s.effects & (EF_ROCKET | EF_GRENADE | EF_BFG))
            cat |= BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE;
        else if (ent->s.effects & (EF_BLASTER | EF_HYPERBLASTER))
            cat |= BOT_ENTCAT_PROJECTILE;

        if (ent->s.modelindex > 1 && ent->s.modelindex < svs.csr.max_models) {
            const char *mname = sv.configstrings[svs.csr.models + ent->s.modelindex];
            uint32_t extra = 0;
            int32_t iid = 0;
            const char *inferred = classic_classname_from_model_cached(ent->s.modelindex, mname, &extra, &iid);
            /* Rotating ground pickups (e.g. Rogue prox/tesla/trap pickups) are items, not live explosives */
            if ((ent->s.effects & EF_ROTATE) && (extra & BOT_ENTCAT_PROJECTILE)) {
                extra &= ~(BOT_ENTCAT_PROJECTILE | BOT_ENTCAT_EXPLOSIVE);
                extra |= BOT_ENTCAT_ITEM | BOT_ENTCAT_AMMO;
            }
            cat |= extra;
            if (out_classic_cls && inferred)
                *out_classic_cls = inferred;
            if (out_classic_item && iid > 0)
                *out_classic_item = iid;
        }
    }

    return cat;
}

static bool bridge_uses_worr_team_enum(void)
{
    /* Pure WORR q2re game DLLs (g_gametype without MMREX g_factory) use:
     * Team::None=0, Spectator=1, Free=2, Red=3, Blue=4.
     * Stock q2re, MMREX (g_factory), and classic Q2 CTF use: 0=None, 1=Red, 2=Blue. */
    bot_resolve_gm_cvars();
    return (svs.game_api == Q2PROTO_GAME_RERELEASE) &&
           (s_gm_cvars.gametype != NULL) &&
           (s_gm_cvars.factory == NULL);
}

static int32_t bridge_normalize_team_id(int32_t raw_team, bool worr_enum)
{
    if (raw_team == 3) return 1; /* Team::Red -> canonical 1 */
    if (raw_team == 4) return 2; /* Team::Blue -> canonical 2 */
    if (worr_enum) {
        return 0;                /* None / Spectator / Free */
    }
    if (raw_team == 1 || raw_team == 2)
        return raw_team;
    return 0;
}

static int32_t bridge_classic_client_team(int32_t client_num, bool is_ctf, uint32_t dmflags)
{
    if (client_num < 0 || client_num >= svs.maxclients)
        return 0;

    const char *pskin = NULL;
    if (svs.csr.playerskins + client_num < svs.csr.end) {
        pskin = sv.configstrings[svs.csr.playerskins + client_num];
    }

    if (is_ctf) {
        /* Classic Threewave CTF assigns /ctf_r or /ctf_b in CS_PLAYERSKINS only after
         * the client actually joins a team via 'team red'/'team blue'. Do not fall back
         * to userinfo ctf_team here, otherwise bridge_alloc_bot_slot skips the team cmd. */
        if (pskin && *pskin) {
            if (strstr(pskin, "/ctf_r") || strstr(pskin, "\\ctf_r"))
                return 1;
            if (strstr(pskin, "/ctf_b") || strstr(pskin, "\\ctf_b"))
                return 2;
        }
        return 0;
    }

    if ((dmflags & (DF_MODELTEAMS | DF_SKINTEAMS)) && pskin && *pskin) {
        const char *bs = strchr(pskin, '\\');
        const char *ms = bs ? (bs + 1) : pskin;
        const char *slash = strchr(ms, '/');
        const char *key = (dmflags & DF_SKINTEAMS) ? (slash ? slash + 1 : ms) : ms;
        size_t len = (dmflags & DF_MODELTEAMS) && slash ? (size_t)(slash - ms) : strlen(key);
        if (len > 0) {
            uint32_t h = 2166136261u;
            for (size_t i = 0; i < len; i++) {
                h ^= (uint8_t)Q_tolower(key[i]);
                h *= 16777619u;
            }
            return (int32_t)((h % 16u) + 1u);
        }
    }
    return 0;
}

static bool bridge_read_entity(void *ud, int32_t entnum, bot_entity_snapshot_t *out)
{
    (void)ud;
    if (!out || !ge || entnum < 0 || entnum >= (int32_t)ge->num_edicts)
        return false;

    const edict_t *ent = EDICT_NUM(entnum);
    if (!ent->inuse) {
        out->inuse = false;
        return false;
    }

    memset(out, 0, sizeof(*out));
    out->entnum = entnum;
    out->client_num = -1;
    out->owner_num = -1;
    out->enemy_num = -1;
    out->ground_num = -1;

    const bool is_rerelease = (svs.game_api == Q2PROTO_GAME_RERELEASE);
    bot_gamemode_info_t mode_info;
    if (ent->client) {
        memset(&mode_info, 0, sizeof(mode_info));
        bridge_get_gamemode(ud, &mode_info);
    }

    out->inuse = true;
    out->solid = (uint32_t)ent->solid;
    out->svflags = (uint32_t)ent->svflags;
    out->effects = (uint64_t)ent->s.effects;
    out->renderfx = (uint32_t)ent->s.renderfx;
    out->modelindex = ent->s.modelindex;
    VectorCopy(ent->s.origin, out->origin);
    VectorCopy(ent->s.old_origin, out->old_origin);
    VectorCopy(ent->mins, out->mins);
    VectorCopy(ent->maxs, out->maxs);
    VectorCopy(ent->absmin, out->absmin);
    VectorCopy(ent->absmax, out->absmax);
    VectorCopy(ent->s.angles, out->angles);

    if (ent->owner) {
        int owner_idx = NUM_FOR_EDICT(ent->owner);
        if (owner_idx >= 0 && owner_idx < (int)ge->max_edicts)
            out->owner_num = owner_idx;
    }

    if (entnum >= 1 && entnum <= svs.maxclients && svs.client_pool) {
        const client_t *cl = &svs.client_pool[entnum - 1];
        out->client_num = entnum - 1;
        out->is_bot = cl->is_bot;
        out->netname = cl->name;
    }

    if (ent->client) {
        const player_state_t *ps = &ent->client->ps;
        out->pm_type = (bot_pmtype_t)ps->pmove.pm_type;
        out->pm_flags = ps->pmove.pm_flags;
        out->pm_time = ps->pmove.pm_time;
        out->gravity = ps->pmove.gravity;
        VectorCopy(ps->pmove.origin, out->origin);
        VectorCopy(ps->pmove.velocity, out->velocity);
        VectorCopy(ps->pmove.delta_angles, out->delta_angles);
        VectorCopy(ps->viewangles, out->viewangles);
        out->health = ps->stats[STAT_HEALTH];
        out->armor_value = ps->stats[STAT_ARMOR];
        out->ammo_current = ps->stats[STAT_AMMO];
        out->frags = ps->stats[STAT_FRAGS];
        out->is_intermission = (ps->stats[STAT_LAYOUTS] & LAYOUTS_INTERMISSION) != 0;
        out->is_dead = (ps->pmove.pm_type == PM_DEAD || ps->pmove.pm_type == PM_GIB || out->health <= 0);
        if (is_rerelease) {
            /* Rely on authoritative spectator signals (STAT_SPECTATOR, PM_SPECTATOR, and
             * SVFL_IS_SPECTATOR below). Never treat ps->team_id == 1 as spectator because
             * Q2RE/MMREX wire player_state team_id uses 1=Red, 2=Blue. */
            out->is_spectator = (ps->stats[STAT_SPECTATOR] != 0) ||
                                (ps->pmove.pm_type == PM_SPECTATOR);
            if (ps->team_id == 1 || ps->team_id == 3)
                out->team = 1;
            else if (ps->team_id == 2 || ps->team_id == 4)
                out->team = 2;
            else
                out->team = 0;
        } else {
            /* Classic Threewave CTF reuses stat index 17 (STAT_SPECTATOR) for STAT_CTF_TEAM1_PIC,
             * so detect classic spectators from PM_SPECTATOR / non-solid hidden body instead. */
            out->is_spectator = (ps->pmove.pm_type == PM_SPECTATOR) ||
                                (!out->is_dead && ent->solid == SOLID_NOT && ent->s.modelindex == 0) ||
                                (!mode_info.ctf && ps->stats[STAT_SPECTATOR] != 0 && ent->solid == SOLID_NOT);
            out->team = bridge_classic_client_team(out->client_num, mode_info.ctf, mode_info.dmflags);
            int pstr = ps->stats[STAT_PICKUP_STRING];
            if (pstr > 0 && pstr < svs.csr.end && sv.configstrings[pstr][0]) {
                out->pickup_item_name = sv.configstrings[pstr];
            }
        }
        out->on_ground = (ps->pmove.pm_flags & PMF_ON_GROUND) != 0;
        out->on_ladder = (ps->pmove.pm_flags & PMF_ON_LADDER) != 0;
        out->is_crouching = (ps->pmove.pm_flags & PMF_DUCKED) != 0;
        out->viewheight = ps->pmove.viewheight ? (int32_t)ps->pmove.viewheight
                                               : (int32_t)ps->viewoffset[2];
        out->is_frozen = (out->pm_type == BOT_PM_FREEZE);
    }

    if (is_rerelease) {
        out->ent_flags = ent->sv.ent_flags;
        out->spawnflags = ent->sv.spawnflags;
        out->item_id = ent->sv.item_id;
        out->armor_type = ent->sv.armor_type;
        if (!ent->client || ent->sv.init) {
            out->armor_value = ent->sv.armor_value;
            out->health = ent->sv.health;
        }
        out->max_health = ent->sv.max_health;
        out->weapon = ent->sv.weapon;
        if (ent->sv.team != 0) {
            const bool worr_teams = (s_cached_mode_frame == (uint32_t)sv.framenum &&
                                     s_cached_mode_spawncount == sv.spawncount)
                                        ? s_cached_worr_teams
                                        : bridge_uses_worr_team_enum();
            int32_t norm = bridge_normalize_team_id(ent->sv.team, worr_teams);
            if (norm != 0 || !ent->client)
                out->team = norm;
        }
        out->respawntime = ent->sv.respawntime;
        out->last_attackertime = ent->sv.last_attackertime;
        if (ent->sv.viewheight != 0)
            out->viewheight = ent->sv.viewheight;
        out->waterlevel = ent->sv.waterlevel;
        if (!ent->client) {
            VectorCopy(ent->sv.viewangles, out->viewangles);
            VectorCopy(ent->sv.velocity, out->velocity);
        }
        VectorCopy(ent->sv.viewforward, out->viewforward);
        VectorCopy(ent->sv.start_origin, out->start_origin);
        VectorCopy(ent->sv.end_origin, out->end_origin);
        out->classname = ent->sv.classname;
        out->targetname = ent->sv.targetname;
        if (ent->sv.netname[0])
            out->netname = ent->sv.netname;
        out->inventory = ent->sv.inventory;

        if (ent->sv.enemy) {
            int idx = NUM_FOR_EDICT(ent->sv.enemy);
            if (idx >= 0 && idx < (int)ge->max_edicts)
                out->enemy_num = idx;
        }
        if (ent->sv.ground_entity) {
            int idx = NUM_FOR_EDICT(ent->sv.ground_entity);
            if (idx >= 0 && idx < (int)ge->max_edicts)
                out->ground_num = idx;
        }

        out->on_ground = out->on_ground || ((ent->sv.ent_flags & SVFL_ONGROUND) != 0);
        out->on_ladder = out->on_ladder || ((ent->sv.ent_flags & SVFL_ON_LADDER) != 0);
        out->in_water = (ent->sv.ent_flags & SVFL_IN_WATER) != 0 || (ent->sv.waterlevel > 0);
        out->is_crouching = out->is_crouching || ((ent->sv.ent_flags & SVFL_IS_CROUCHING) != 0);
        out->is_hidden = (ent->sv.ent_flags & SVFL_IS_HIDDEN) != 0;
        out->takes_damage = (ent->sv.ent_flags & SVFL_TAKES_DAMAGE) != 0;
        out->is_locked_door = (ent->sv.ent_flags & SVFL_IS_LOCKED_DOOR) != 0;
        out->has_quad = (ent->sv.ent_flags & SVFL_HAS_DMG_BOOST) != 0;
        out->has_protection = (ent->sv.ent_flags & SVFL_HAS_PROTECTION) != 0;
        out->has_invisibility = (ent->sv.ent_flags & SVFL_HAS_INVISIBILITY) != 0;
        if (ent->sv.ent_flags & SVFL_IS_SPECTATOR)
            out->is_spectator = true;
        if (ent->client) {
            if (mode_info.freeze_tag && !(ent->sv.ent_flags & SVFL_IS_SPECTATOR) &&
                ent->solid != SOLID_NOT &&
                (out->pm_type == BOT_PM_FREEZE ||
                 (out->pm_type == BOT_PM_SPECTATOR && (ent->sv.ent_flags & SVFL_NO_TARGET)) ||
                 ((ent->s.effects & EF_COLOR_SHELL) &&
                  (ent->s.renderfx & (RF_SHELL_BLUE | RF_SHELL_GREEN)) &&
                  (out->pm_type == BOT_PM_DEAD || out->health <= 1)))) {
                out->is_frozen = true;
                out->is_spectator = false;
            }
            out->is_dead = !out->is_frozen &&
                           (out->pm_type == BOT_PM_DEAD || out->pm_type == BOT_PM_GIB ||
                            out->health <= 0 ||
                            (!out->is_spectator && ent->solid == SOLID_NOT && ent->sv.init));
        }
    } else {
        out->has_quad = (ent->s.effects & EF_QUAD) != 0;
        out->has_protection = (ent->s.effects & EF_PENT) != 0;
        out->takes_damage = ((ent->svflags & (SVF_MONSTER | SVF_PLAYER)) != 0 ||
                             (entnum >= 1 && entnum <= svs.maxclients && !out->is_dead)) &&
                            ((ent->svflags & SVF_DEADMONSTER) == 0);
        out->is_hidden = (ent->svflags & SVF_NOCLIENT) != 0;
        if (!ent->client && (ent->svflags & SVF_MONSTER) &&
            !(ent->svflags & SVF_DEADMONSTER) && ent->solid != SOLID_NOT) {
            /* Classic game3_proxy does not expose monster health; mark live monsters healthy */
            out->health = 100;
            out->max_health = 100;
            out->takes_damage = true;
        }
        if (ent->client) {
            int gidx = ent->client->ps.gunindex;
            if (gidx > 0 && gidx < svs.csr.max_models) {
                out->weapon = classic_weapon_from_gunindex_cached(gidx, sv.configstrings[svs.csr.models + gidx]);
            }
            if (out->weapon <= 0)
                out->weapon = 1; /* Blaster fallback */
            out->max_health = 100;
            uint32_t pc = bridge_point_contents(ud, out->origin);
            out->in_water = (pc & BOT_MASK_WATER) != 0;
            out->waterlevel = out->in_water ? 2 : 0;
        }
    }

    const char *classic_cls = NULL;
    int32_t classic_item = 0;
    out->categories = classify_entity(ent, is_rerelease, entnum, &classic_cls, &classic_item);
    if (!is_rerelease) {
        if (!out->classname && classic_cls)
            out->classname = classic_cls;
        if (out->item_id == 0 && classic_item > 0)
            out->item_id = classic_item;
    }
    return true;
}

static const char *bridge_get_configstring(void *ud, int32_t index)
{
    (void)ud;
    if (index < 0 || index >= svs.csr.end)
        return "";
    return sv.configstrings[index];
}

static bool factory_matches_token(const char *factory, const char *token)
{
    if (!factory || !*factory || !token || !*token)
        return false;
    if (!Q_stricmp(factory, token))
        return true;
    size_t tlen = strlen(token);
    if (!Q_strncasecmp(factory, token, tlen) && factory[tlen] == '_')
        return true;
    size_t flen = strlen(factory);
    if (flen > tlen && !Q_stricmp(factory + flen - tlen, token))
        return true;
    return false;
}

static void bridge_get_gamemode(void *ud, bot_gamemode_info_t *out)
{
    (void)ud;
    if (!out)
        return;

    const uint32_t cur_frame = (uint32_t)sv.framenum;
    if (s_cached_mode_frame == cur_frame && s_cached_mode_spawncount == sv.spawncount) {
        *out = s_cached_mode;
        return;
    }

    bot_resolve_gm_cvars();
    cvar_t *cv_deathmatch = s_gm_cvars.deathmatch;
    cvar_t *cv_coop       = s_gm_cvars.coop;
    cvar_t *cv_ctf        = s_gm_cvars.ctf;
    cvar_t *cv_teamplay   = s_gm_cvars.teamplay;
    cvar_t *cv_freezetag  = s_gm_cvars.freezetag;
    cvar_t *cv_horde      = s_gm_cvars.horde;
    cvar_t *cv_gametype   = s_gm_cvars.gametype;
    cvar_t *cv_factory    = s_gm_cvars.factory;
    cvar_t *cv_ft_thaw    = s_gm_cvars.ft_thaw;
    cvar_t *cv_horde_wave = s_gm_cvars.horde_wave;
    cvar_t *cv_dmflags    = s_gm_cvars.dmflags;
    cvar_t *cv_nofall     = s_gm_cvars.nofall;
    cvar_t *cv_wstay      = s_gm_cvars.wstay;
    cvar_t *cv_gravity    = s_gm_cvars.gravity;
    cvar_t *cv_fraglimit  = s_gm_cvars.fraglimit;
    cvar_t *cv_timelimit  = s_gm_cvars.timelimit;

    memset(out, 0, sizeof(*out));
    out->is_rerelease = (svs.game_api == Q2PROTO_GAME_RERELEASE);
    out->deathmatch = cv_deathmatch && cv_deathmatch->integer != 0;
    out->coop = cv_coop && cv_coop->integer != 0;
    out->ctf = cv_ctf && cv_ctf->integer != 0;
    out->teamplay = out->ctf || (cv_teamplay && cv_teamplay->integer != 0);
    out->freeze_tag = cv_freezetag && cv_freezetag->integer != 0;
    out->horde = cv_horde && cv_horde->integer != 0;

    /* Detect extended q2re gametypes (MMREX factories / WORR g_gametype) */
    if (cv_factory && cv_factory->string[0]) {
        const char *fac = cv_factory->string;
        if (factory_matches_token(fac, "horde")) {
            out->horde = true;
            out->ctf = false;
            out->teamplay = false;
        } else if (factory_matches_token(fac, "ft") || Q_stristr(fac, "freeze")) {
            out->freeze_tag = true;
            out->teamplay = true;
        } else if (factory_matches_token(fac, "ctf") || factory_matches_token(fac, "strike")) {
            out->ctf = true;
            out->teamplay = true;
        } else if (factory_matches_token(fac, "tdm") || factory_matches_token(fac, "ca") ||
                   factory_matches_token(fac, "rr")) {
            out->teamplay = true;
        }
    } else if (cv_gametype) {
        const char *gs = cv_gametype->string;
        int gi = cv_gametype->integer;
        if (Q_stristr(gs, "horde")) {
            out->horde = true;
        } else if (Q_stristr(gs, "freeze") || !Q_stricmp(gs, "ft")) {
            out->freeze_tag = true;
            out->teamplay = true;
        } else if (Q_stristr(gs, "ctf")) {
            out->ctf = true;
            out->teamplay = true;
        } else if (cv_factory != NULL) {
            /* MMREX g_gametype numbering: 3=tdm, 4=ctf, 5=ca, 6=ft, 7=strike, 8=rr, 10=horde */
            if (gi == 10) out->horde = true;
            else if (gi == 6) { out->freeze_tag = true; out->teamplay = true; }
            else if (gi == 4 || gi == 7) { out->ctf = true; out->teamplay = true; }
            else if (gi == 3 || gi == 5 || gi == 8) { out->teamplay = true; }
        } else if (cv_ft_thaw != NULL || cv_horde_wave != NULL) {
            /* WORR g_gametype numbering: 3=tdm, 4=dom, 5=ctf, 6=ca, 7=1f, 8=har, 9=ovld, 10=ft, 11=strike, 12=rr, 14=lts, 15=horde */
            if (gi == 15) out->horde = true;
            else if (gi == 10) { out->freeze_tag = true; out->teamplay = true; }
            else if (gi == 5 || gi == 7 || gi == 8 || gi == 9 || gi == 11) { out->ctf = true; out->teamplay = true; }
            else if (gi == 3 || gi == 4 || gi == 6 || gi == 12 || gi == 14 || gi == 17) { out->teamplay = true; }
        }
    }

    out->dmflags = cv_dmflags ? (uint32_t)cv_dmflags->integer : 0u;
    if (cv_nofall && cv_nofall->integer != 0)
        out->dmflags |= BOT_DMFLAG_NO_FALLING;
    if (cv_wstay && cv_wstay->integer != 0)
        out->dmflags |= BOT_DMFLAG_WEAPONS_STAY;
    if (!out->is_rerelease && (out->dmflags & (DF_MODELTEAMS | DF_SKINTEAMS)))
        out->teamplay = true;
    if (out->freeze_tag)
        out->teamplay = true;

    out->maxclients = svs.maxclients;
    out->server_frame = cur_frame;
    out->frame_time_ms = (uint32_t)SV_FRAMETIME;
    /* Use map-relative simulation clock (matches ent->sv.respawntime and preserves float precision) */
    out->server_time_ms = (uint64_t)sv.framenum * (uint64_t)SV_FRAMETIME;
    float grav = cv_gravity ? cv_gravity->value : 0.0f;
    out->gravity = (grav > 0.0f) ? grav : 800.0f;
    out->air_accelerate = sv_airaccelerate ? sv_airaccelerate->value : 0.0f;
    out->fraglimit = cv_fraglimit ? cv_fraglimit->integer : 0;
    out->timelimit = cv_timelimit ? cv_timelimit->integer : 0;

    int humans = 0;
    int bots = 0;
    client_t *cl;
    FOR_EACH_CLIENT(cl) {
        if (cl->state <= cs_zombie)
            continue;
        if (cl->is_bot)
            bots++;
        else
            humans++;
    }
    out->human_clients = humans;
    out->bot_clients = bots;

    s_cached_mode = *out;
    s_cached_worr_teams = (svs.game_api == Q2PROTO_GAME_RERELEASE) &&
                          (cv_gametype != NULL) && (cv_factory == NULL);
    s_cached_mode_frame = cur_frame;
    s_cached_mode_spawncount = sv.spawncount;
}

static int32_t bridge_alloc_bot_slot(void *ud, const char *name, const char *skin,
                                     const char *userinfo_extra, int32_t preferred_team)
{
    (void)ud;
    if (!svs.initialized || !ge || !svs.client_pool || sv.state != ss_game)
        return -1;

    char userinfo[MAX_INFO_STRING * 2];
    memset(userinfo, 0, sizeof(userinfo));

    const char *safe_name = (name && *name) ? name : "Bot";
    const char *safe_skin = (skin && *skin) ? skin : "male/grunt";

    Q_snprintf(userinfo, MAX_INFO_STRING,
               "\\name\\%s\\skin\\%s\\hand\\0\\fov\\90\\spectator\\0\\msg\\1\\rate\\25000\\gender\\none",
               safe_name, safe_skin);

    if (preferred_team == 1) {
        Info_SetValueForKey(userinfo, "ctf_team", "red");
    } else if (preferred_team == 2) {
        Info_SetValueForKey(userinfo, "ctf_team", "blue");
    }

    if (userinfo_extra && *userinfo_extra) {
        size_t len = strlen(userinfo);
        if (len + strlen(userinfo_extra) + 2 < MAX_INFO_STRING) {
            Q_strlcat(userinfo, userinfo_extra, MAX_INFO_STRING);
        }
    }

    if (!Info_Validate(userinfo)) {
        Q_snprintf(userinfo, MAX_INFO_STRING,
                   "\\name\\Bot\\skin\\male/grunt\\hand\\0\\fov\\90\\spectator\\0\\msg\\1\\rate\\25000");
    }

    /* Extra userinfo terminator expected by GMF_EXTRA_USERINFO-aware game DLLs */
    userinfo[strlen(userinfo) + 1] = 0;

    client_t *newcl = NULL;
    int slot = -1;

    /* Prefer ge->ClientChooseSlot(..., isBot = true) when available */
    if (ge->ClientChooseSlot) {
        edict_t *ignore[MAX_CLIENTS];
        size_t num_ignore = 0;
        for (int i = 0; i < svs.maxclients && i < MAX_CLIENTS; i++) {
            if (svs.client_pool[i].state != cs_free && svs.client_pool[i].edict) {
                ignore[num_ignore++] = svs.client_pool[i].edict;
            }
        }
        bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
        edict_t *chosen = ge->ClientChooseSlot(userinfo, "", true, ignore, num_ignore, false);
        SV_Q2RE_PopBasedirCwd(pushed_cwd);
        if (chosen) {
            int ent_idx = NUM_FOR_EDICT(chosen);
            if (ent_idx >= 1 && ent_idx <= svs.maxclients) {
                client_t *cand = &svs.client_pool[ent_idx - 1];
                if (cand->state == cs_free) {
                    newcl = cand;
                    slot = ent_idx - 1;
                }
            }
        }
    }

    /* Fallback to first free slot */
    if (!newcl) {
        for (int i = 0; i < svs.maxclients; i++) {
            if (svs.client_pool[i].state == cs_free) {
                newcl = &svs.client_pool[i];
                slot = i;
                break;
            }
        }
    }

    if (!newcl || slot < 0)
        return -1;

    memset(newcl, 0, sizeof(*newcl));
    newcl->is_bot = true;
    newcl->number = newcl->infonum = slot;
    newcl->protocol = (svs.game_api == Q2PROTO_GAME_RERELEASE) ? PROTOCOL_VERSION_RERELEASE : PROTOCOL_VERSION_DEFAULT;
    newcl->edict = EDICT_NUM(slot + 1);
    newcl->gamedir = FS_ServerGameDir();
    newcl->mapname = sv.name;
    newcl->configstrings = sv.configstrings;
    newcl->csr = &svs.csr;
    newcl->ge = ge;
    newcl->cm = &sv.cm;
    newcl->sventities = sv.entities;
    newcl->spawncount = sv.spawncount;
    newcl->maxclients = svs.maxclients;
    newcl->pmp = svs.pmp;
    newcl->pmp.airaccelerate = sv_airaccelerate ? sv_airaccelerate->integer : 0;
#if USE_FPS
    newcl->framediv = 1;
    newcl->settings[CLS_FPS] = sv.framerate;
#endif
    newcl->netchan.remote_address.type = NA_UNSPECIFIED;

    client_t *prev_client = sv_client;
    edict_t *prev_player = sv_player;
    sv_client = newcl;
    sv_player = newcl->edict;
    bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
    bool allow = ge->ClientConnect(newcl->edict, userinfo, "", true);
    SV_Q2RE_PopBasedirCwd(pushed_cwd);
    sv_client = prev_client;
    sv_player = prev_player;

    if (!allow) {
        memset(newcl, 0, sizeof(*newcl));
        return -1;
    }

    Q_strlcpy(newcl->userinfo, userinfo, sizeof(newcl->userinfo));
    SV_UserinfoChanged(newcl);
    SV_RateInit(&newcl->ratelimit_namechange, "0");

    List_SeqAdd(&sv_clientlist, &newcl->entry);

    newcl->state = cs_spawned;
    newcl->framenum = 1;
    newcl->lastframe = -1;
    newcl->lastmessage = svs.realtime;
    newcl->lastactivity = svs.realtime;
    newcl->connect_time = time(NULL);
    newcl->command_msec = 1800;
    newcl->min_ping = 0;

    sv_client = newcl;
    sv_player = newcl->edict;
    {
        bool pushed_begin_cwd = SV_Q2RE_PushBasedirCwd();
        ge->ClientBegin(newcl->edict);
        SV_Q2RE_PopBasedirCwd(pushed_begin_cwd);
    }
    sv_client = prev_client;
    sv_player = prev_player;

    /* Ensure explicit CTF/teamplay/Freeze Tag team join if requested */
    bot_invalidate_frame_caches();
    bot_gamemode_info_t mode_info;
    bridge_get_gamemode(ud, &mode_info);
    if ((preferred_team == 1 || preferred_team == 2) &&
        (mode_info.ctf || mode_info.teamplay || mode_info.freeze_tag)) {
        bot_entity_snapshot_t snap;
        int32_t cur_team = 0;
        if (bridge_read_entity(ud, slot + 1, &snap))
            cur_team = snap.team;
        if (cur_team != preferred_team) {
            bridge_emit_client_cmd(ud, slot, preferred_team == 1 ? "team red" : "team blue");
        }
    }

    return slot;
}

static void bridge_free_bot_slot(void *ud, int32_t client_num, const char *reason)
{
    (void)ud;
    if (!svs.initialized || !svs.client_pool || client_num < 0 || client_num >= svs.maxclients)
        return;

    client_t *cl = &svs.client_pool[client_num];
    if (!cl->is_bot || cl->state == cs_free)
        return;

    SV_DropClient(cl, reason ? reason : "disconnected");
    SV_RemoveClient(cl);
    cl->is_bot = false;
    bot_invalidate_frame_caches();
}

static bool bridge_is_active_bot_client(int32_t client_num)
{
    if (!svs.client_pool || client_num < 0 || client_num >= svs.maxclients)
        return false;
    const client_t *cl = &svs.client_pool[client_num];
    return cl->is_bot && cl->state == cs_spawned && cl->edict != NULL;
}

static void bridge_emit_usercmd(void *ud, int32_t client_num, const bot_usercmd_t *cmd)
{
    (void)ud;
    if (!ge || !cmd || !bridge_is_active_bot_client(client_num))
        return;

    client_t *cl = &svs.client_pool[client_num];

    usercmd_t ucmd;
    memset(&ucmd, 0, sizeof(ucmd));
    ucmd.msec = cmd->msec;
    ucmd.buttons = (button_t)cmd->buttons;
    VectorCopy(cmd->angles, ucmd.angles);
    ucmd.forwardmove = cmd->forwardmove;
    ucmd.sidemove = cmd->sidemove;
    ucmd.server_frame = cmd->server_frame ? cmd->server_frame : (uint32_t)sv.framenum;

    client_t *prev_client = sv_client;
    edict_t *prev_player = sv_player;
    sv_client = cl;
    sv_player = cl->edict;
    cl->lastcmd = ucmd;
    {
        bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
        ge->ClientThink(cl->edict, &ucmd);
        SV_Q2RE_PopBasedirCwd(pushed_cwd);
    }
    sv_client = prev_client;
    sv_player = prev_player;
}

static void bridge_emit_client_cmd(void *ud, int32_t client_num, const char *cmd_text)
{
    (void)ud;
    if (!ge || !cmd_text || !*cmd_text || !bridge_is_active_bot_client(client_num))
        return;

    client_t *cl = &svs.client_pool[client_num];

    client_t *prev_client = sv_client;
    edict_t *prev_player = sv_player;
    sv_client = cl;
    sv_player = cl->edict;
    Cmd_TokenizeString(cmd_text, false);
    {
        bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
        ge->ClientCommand(cl->edict);
        SV_Q2RE_PopBasedirCwd(pushed_cwd);
    }
    sv_client = prev_client;
    sv_player = prev_player;
}

static void bridge_set_weapon(void *ud, int32_t entnum, int32_t weapon_id, bool instant)
{
    if (!ge || entnum < 1 || entnum >= (int32_t)ge->num_edicts)
        return;
    if (entnum <= svs.maxclients && !bridge_is_active_bot_client(entnum - 1))
        return;

    if (svs.game_api == Q2PROTO_GAME_RERELEASE && ge->Bot_SetWeapon) {
        ge->Bot_SetWeapon(EDICT_NUM(entnum), weapon_id, instant);
        return;
    }

    /* Classic Q2 fallback: issue standard 'use <weapon>' ClientCommand */
    const char *wname = classic_weapon_use_name(weapon_id);
    if (wname && entnum <= svs.maxclients) {
        bridge_emit_client_cmd(ud, entnum - 1, va("use %s", wname));
    }
}

static void bridge_use_item(void *ud, int32_t entnum, int32_t item_id)
{
    (void)ud;
    if (!ge || !ge->Bot_UseItem || entnum < 1 || entnum >= (int32_t)ge->num_edicts)
        return;
    if (entnum <= svs.maxclients && !bridge_is_active_bot_client(entnum - 1))
        return;
    ge->Bot_UseItem(EDICT_NUM(entnum), item_id);
}

static void bridge_trigger_edict(void *ud, int32_t bot_entnum, int32_t target_entnum)
{
    (void)ud;
    if (!ge || !ge->Bot_TriggerEdict)
        return;
    if (bot_entnum < 1 || bot_entnum >= (int32_t)ge->num_edicts)
        return;
    if (bot_entnum <= svs.maxclients && !bridge_is_active_bot_client(bot_entnum - 1))
        return;
    if (target_entnum < 1 || target_entnum >= (int32_t)ge->num_edicts)
        return;
    ge->Bot_TriggerEdict(EDICT_NUM(bot_entnum), EDICT_NUM(target_entnum));
}

static int32_t bridge_get_item_id(void *ud, const char *classname)
{
    (void)ud;
    if (!ge || !ge->Bot_GetItemID || !classname || !*classname)
        return 0;
    return ge->Bot_GetItemID(classname);
}

static bool bridge_picked_up_item(void *ud, int32_t bot_entnum, int32_t item_entnum)
{
    (void)ud;
    if (!ge || !ge->Bot_PickedUpItem)
        return false;
    if (bot_entnum < 1 || bot_entnum >= (int32_t)ge->num_edicts)
        return false;
    if (item_entnum < 1 || item_entnum >= (int32_t)ge->num_edicts)
        return false;
    return ge->Bot_PickedUpItem(EDICT_NUM(bot_entnum), EDICT_NUM(item_entnum));
}

static void bridge_send_chat(void *ud, int32_t client_num, bool team_only, const char *text)
{
    (void)ud;
    if (!text || !*text || !bridge_is_active_bot_client(client_num))
        return;

    client_t *cl = &svs.client_pool[client_num];

    if (svs.game_api == Q2PROTO_GAME_RERELEASE) {
        if (team_only) {
            int my_team = cl->edict->sv.team;
            client_t *other;
            FOR_EACH_CLIENT(other) {
                if (other->state != cs_spawned || other->is_bot || !other->edict)
                    continue;
                if (my_team != 0 && other->edict->sv.team != my_team)
                    continue;
                SV_ClientPrintf(other, PRINT_CHAT, "(%s): %s\n", cl->name, text);
            }
        } else {
            PF_Broadcast_Print(PRINT_CHAT, va("%s: %s\n", cl->name, text));
        }
    } else {
        bridge_emit_client_cmd(ud, client_num, va("%s %s", team_only ? "say_team" : "say", text));
    }
}

static void *bridge_read_fs_file(void *ud, const char *vpath, size_t *out_size)
{
    (void)ud;
    if (out_size)
        *out_size = 0;
    if (!vpath || !*vpath)
        return NULL;
    void *buf = NULL;
    int len = FS_LoadFileEx(vpath, &buf, 0, TAG_BOT);
    if (len <= 0 || !buf) {
        if (buf)
            Z_Free(buf);
        return NULL;
    }
    if (out_size)
        *out_size = (size_t)len;
    return buf;
}

static void bridge_free_fs_file(void *ud, void *buffer)
{
    (void)ud;
    Z_Free(buffer);
}

static void *bridge_read_cache_file(void *ud, const char *rel_path, size_t *out_size)
{
    if (out_size)
        *out_size = 0;
    if (rel_path && *rel_path) {
        char cache_path[MAX_OSPATH];
        if (FS_Storage_BuildCacheFilePath(rel_path, cache_path, sizeof(cache_path))) {
            FILE *fp = fopen(cache_path, "rb");
            if (fp) {
                if (fseek(fp, 0, SEEK_END) == 0) {
                    long fsize = ftell(fp);
                    if (fsize > 0 && fsize <= 64L * 1024L * 1024L && fseek(fp, 0, SEEK_SET) == 0) {
                        void *buf = Z_TagMalloc((size_t)fsize, TAG_BOT);
                        if (fread(buf, 1, (size_t)fsize, fp) == (size_t)fsize) {
                            fclose(fp);
                            if (out_size)
                                *out_size = (size_t)fsize;
                            return buf;
                        }
                        Z_Free(buf);
                    }
                }
                fclose(fp);
            }
        }
    }
    /* Fallback to legacy VFS navcache location */
    return bridge_read_fs_file(ud, rel_path, out_size);
}

static bool bridge_write_cache_file(void *ud, const char *rel_path, const void *data, size_t size)
{
    (void)ud;
    if (!rel_path || !*rel_path || !data || size == 0)
        return false;
    char cache_path[MAX_OSPATH];
    if (FS_Storage_BuildCacheFilePath(rel_path, cache_path, sizeof(cache_path))) {
        FILE *fp = fopen(cache_path, "wb");
        if (fp) {
            bool ok = fwrite(data, 1, size, fp) == size;
            fclose(fp);
            if (ok)
                return true;
        }
    }
    return FS_WriteFile(rel_path, data, size) >= 0;
}

static void bridge_log_print(void *ud, int32_t level, const char *msg)
{
    (void)ud;
    if (!msg)
        return;
    switch (level) {
    case 1:
        Com_DPrintf("%s", msg);
        break;
    case 2:
        Com_WPrintf("%s", msg);
        break;
    case 3:
        Com_EPrintf("%s", msg);
        break;
    default:
        Com_Printf("%s", msg);
        break;
    }
}

static void bridge_debug_line(void *ud, const float a[3], const float b[3],
                              uint32_t rgba, float life_s, bool depth_test)
{
    (void)ud;
#if USE_REF
    R_AddDebugLine(a, b, COLOR_U32(rgba), (uint32_t)(life_s * 1000.0f), depth_test);
#else
    (void)a; (void)b; (void)rgba; (void)life_s; (void)depth_test;
#endif
}

static void bridge_debug_sphere(void *ud, const float center[3], float radius,
                                uint32_t rgba, float life_s, bool depth_test)
{
    (void)ud;
#if USE_REF
    R_AddDebugSphere(center, radius, COLOR_U32(rgba), (uint32_t)(life_s * 1000.0f), depth_test);
#else
    (void)center; (void)radius; (void)rgba; (void)life_s; (void)depth_test;
#endif
}

static void bridge_debug_bounds(void *ud, const float mins[3], const float maxs[3],
                                uint32_t rgba, float life_s, bool depth_test)
{
    (void)ud;
#if USE_REF
    R_AddDebugBounds(mins, maxs, COLOR_U32(rgba), (uint32_t)(life_s * 1000.0f), depth_test);
#else
    (void)mins; (void)maxs; (void)rgba; (void)life_s; (void)depth_test;
#endif
}

static void bridge_debug_arrow(void *ud, const float a[3], const float b[3],
                               float size, uint32_t rgba, float life_s, bool depth_test)
{
    (void)ud;
#if USE_REF
    color_t c = COLOR_U32(rgba);
    R_AddDebugArrow(a, b, size, c, c, (uint32_t)(life_s * 1000.0f), depth_test);
#else
    (void)a; (void)b; (void)size; (void)rgba; (void)life_s; (void)depth_test;
#endif
}

static void bridge_debug_text(void *ud, const float pos[3], const char *text,
                              float size, uint32_t rgba, float life_s, bool depth_test)
{
    (void)ud;
#if USE_REF
    R_AddDebugText(pos, NULL, text, size, COLOR_U32(rgba), (uint32_t)(life_s * 1000.0f), depth_test);
#else
    (void)pos; (void)text; (void)size; (void)rgba; (void)life_s; (void)depth_test;
#endif
}

static const bot_world_bridge_t sv_bot_bridge = {
    .user_data = NULL,
    .trace = bridge_trace,
    .point_contents = bridge_point_contents,
    .in_pvs = bridge_in_pvs,
    .in_phs = bridge_in_phs,
    .cluster_for_point = bridge_cluster_for_point,
    .cluster_vis_row = bridge_cluster_vis_row,
    .areas_connected = bridge_areas_connected,
    .get_bsp_world = bridge_get_bsp_world,
    .release_bsp_world = bridge_release_bsp_world,
    .get_num_edicts = bridge_get_num_edicts,
    .get_max_edicts = bridge_get_max_edicts,
    .read_entity = bridge_read_entity,
    .get_configstring = bridge_get_configstring,
    .get_gamemode = bridge_get_gamemode,
    .alloc_bot_slot = bridge_alloc_bot_slot,
    .free_bot_slot = bridge_free_bot_slot,
    .emit_usercmd = bridge_emit_usercmd,
    .emit_client_cmd = bridge_emit_client_cmd,
    .set_weapon = bridge_set_weapon,
    .use_item = bridge_use_item,
    .trigger_edict = bridge_trigger_edict,
    .get_item_id = bridge_get_item_id,
    .picked_up_item = bridge_picked_up_item,
    .send_chat = bridge_send_chat,
    .read_fs_file = bridge_read_fs_file,
    .free_fs_file = bridge_free_fs_file,
    .read_cache_file = bridge_read_cache_file,
    .write_cache_file = bridge_write_cache_file,
    .log_print = bridge_log_print,
    .debug_line = bridge_debug_line,
    .debug_sphere = bridge_debug_sphere,
    .debug_bounds = bridge_debug_bounds,
    .debug_arrow = bridge_debug_arrow,
    .debug_text = bridge_debug_text,
    .microseconds = bridge_microseconds,
};

static void bot_sync_config(void)
{
    if (!bot_core)
        return;

    bot_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.enable = bot_enable ? (bot_enable->integer != 0) : true;
    cfg.nav_lazy = bot_nav_lazy ? (bot_nav_lazy->integer != 0) : true;
    cfg.nav_debug = bot_nav_debug ? bot_nav_debug->integer : 0;
    cfg.nav_debug_range = bot_nav_debug_range ? bot_nav_debug_range->value : 768.0f;
    cfg.bot_debug = bot_debug ? bot_debug->integer : 0;
    cfg.skill = bot_skill ? bot_skill->value : 3.0f;
    cfg.skill_variance = bot_skillVariance ? bot_skillVariance->value : 0.35f;
    cfg.min_clients = bot_minClients ? bot_minClients->integer : 0;
    cfg.chat_enable = bot_chat ? (bot_chat->integer != 0) : true;
    cfg.chat_delay_scale = bot_chatDelayScale ? bot_chatDelayScale->value : 1.0f;
    cfg.think_budget_us = bot_thinkBudgetUs ? bot_thinkBudgetUs->integer : 2000;
    cfg.los_budget_per_frame = bot_losBudget ? bot_losBudget->integer : 24;
    cfg.search_budget_per_frame = bot_searchBudget ? bot_searchBudget->integer : 4;
    BotCore_UpdateConfig(bot_core, &cfg);
}

static void bot_cvar_changed(cvar_t *self)
{
    (void)self;
    bot_sync_config();
}

/* Console commands */
static void SV_BotProfile_f(void)
{
    if (!bot_core) {
        Com_Printf("Bot subsystem is not initialized.\n");
        return;
    }

    if (Cmd_Argc() > 1 && !Q_stricmp(Cmd_Argv(1), "reset")) {
        BotCore_ResetProfileStats(bot_core);
        Com_Printf("Bot profiler stats reset.\n");
        return;
    }

    bot_profile_stats_t st;
    BotCore_GetProfileStats(bot_core, &st);
    Com_Printf(
        "Bot Profiler (%llu samples, %u bots, %u registered edicts):\n"
        "  Think ms: avg=%.3f  p50=%.3f  p95=%.3f  p99=%.3f  max=%.3f\n"
        "  Nav:      ready=%s cache=%s build=%.2fms polys=%u portals=%u vol=%u wcc=%u scc=%u\n"
        "  Searches: path=%llu quick_reject=%llu expanded=%llu fields=%llu ticks=%llu\n"
        "  Vision:   los_traces=%llu pvs_hits=%llu pvs_misses=%llu\n",
        (unsigned long long)st.sample_count,
        st.active_bots,
        st.registered_edicts,
        st.avg_ms, st.p50_ms, st.p95_ms, st.p99_ms, st.max_ms,
        st.nav.nav_ready ? "yes" : "no",
        st.nav.nav_cache_hit ? "hit" : "build",
        st.nav.nav_build_ms,
        st.nav.nav_ground_polys,
        st.nav.nav_portals,
        st.nav.nav_volume_cells,
        st.nav.nav_wcc_count,
        st.nav.nav_scc_count,
        (unsigned long long)st.nav.path_searches,
        (unsigned long long)st.nav.quick_rejects,
        (unsigned long long)st.nav.nodes_expanded,
        (unsigned long long)st.nav.field_searches,
        (unsigned long long)st.nav.search_ticks,
        (unsigned long long)st.nav.los_traces,
        (unsigned long long)st.nav.pvs_cache_hits,
        (unsigned long long)st.nav.pvs_cache_misses);
}

static void SV_BotStatus_f(void)
{
    if (Com_GameUsesQ1Runtime()) {
        Q1_SV_PrintBotStatus();
        return;
    }
    if (!bot_core) {
        Com_Printf("Bot subsystem is not initialized.\n");
        return;
    }
    char buf[2048];
    BotCore_FormatStatus(bot_core, buf, sizeof(buf));
    Com_Printf("%s", buf);

    if (Cmd_Argc() > 1 && !Q_stricmp(Cmd_Argv(1), "verbose") && svs.client_pool && ge) {
        for (int i = 0; i < svs.maxclients; i++) {
            const client_t *cl = &svs.client_pool[i];
            if (!cl->is_bot || cl->state <= cs_zombie || !cl->edict)
                continue;
            const edict_t *e = cl->edict;
            bot_entity_snapshot_t snap;
            memset(&snap, 0, sizeof(snap));
            bridge_read_entity(NULL, i + 1, &snap);
            Com_Printf("  diag slot=%2d pm=%d solid=%d spec=%d dead=%d frz=%d sv_init=%d sv_team=%d ps_team=%d svfl=0x%llx\n",
                       i, (int)snap.pm_type, (int)e->solid, (int)snap.is_spectator,
                       (int)snap.is_dead, (int)snap.is_frozen, (int)e->sv.init,
                       (int)e->sv.team,
                       e->client ? (int)e->client->ps.team_id : -1,
                       (unsigned long long)e->sv.ent_flags);
        }
    }
}

static void SV_NavInfo_f(void)
{
    if (!bot_core) {
        Com_Printf("Bot subsystem is not initialized.\n");
        return;
    }
    char buf[1024];
    BotCore_FormatNavInfo(bot_core, buf, sizeof(buf));
    Com_Printf("%s", buf);
}

static void SV_NavBuild_f(void)
{
    if (!bot_core) {
        Com_Printf("Bot subsystem is not initialized.\n");
        return;
    }
    bool force = Cmd_Argc() > 1 && !Q_stricmp(Cmd_Argv(1), "force");
    if (BotCore_BuildNav(bot_core, force)) {
        SV_NavInfo_f();
    } else {
        Com_Printf("Nav build did not produce a navigable mesh.\n");
    }
}

static void SV_AddBot_f(void)
{
    if (Com_GameUsesQ1Runtime()) {
        const char *name = Cmd_Argc() > 1 ? Cmd_Argv(1) : "";
        float skill = Cmd_Argc() > 2 ? Q_atof(Cmd_Argv(2)) : -1.0f;
        Q1_SV_AddBot(name, skill);
        return;
    }
    if (!bot_core || !svs.initialized) {
        Com_Printf("No server running.\n");
        return;
    }
    if (!bot_enable || !bot_enable->integer) {
        Com_Printf("Bots are disabled (set bot_enable 1 to enable).\n");
        return;
    }
    const char *name = Cmd_Argc() > 1 ? Cmd_Argv(1) : "";
    float skill = Cmd_Argc() > 2 ? Q_atof(Cmd_Argv(2)) : -1.0f;
    int32_t team = Cmd_Argc() > 3 ? Q_atoi(Cmd_Argv(3)) : -1;
    const char *style = Cmd_Argc() > 4 ? Cmd_Argv(4) : "";

    int32_t slot = BotCore_AddBot(bot_core, name, skill, team, style);
    if (slot < 0) {
        Com_Printf("Failed to add bot.\n");
    }
}

static void SV_AddBots_f(void)
{
    if (Com_GameUsesQ1Runtime()) {
        int count = Cmd_Argc() > 1 ? Q_clip(Q_atoi(Cmd_Argv(1)), 0, 16) : 1;
        float skill = Cmd_Argc() > 2 ? Q_atof(Cmd_Argv(2)) : -1.0f;
        int added = 0;
        for (int i = 0; i < count; i++) {
            if (Q1_SV_AddBot("", skill) >= 0) added++;
            else break;
        }
        Com_Printf("Added %d Quake 1 bot%s.\n", added, added == 1 ? "" : "s");
        return;
    }
    if (!bot_core || !svs.initialized) {
        Com_Printf("No server running.\n");
        return;
    }
    if (!bot_enable || !bot_enable->integer) {
        Com_Printf("Bots are disabled (set bot_enable 1 to enable).\n");
        return;
    }
    int count = Cmd_Argc() > 1 ? Q_atoi(Cmd_Argv(1)) : 1;
    float skill = Cmd_Argc() > 2 ? Q_atof(Cmd_Argv(2)) : -1.0f;
    count = Q_clip(count, 0, 32);

    int added = 0;
    for (int i = 0; i < count; i++) {
        if (BotCore_AddBot(bot_core, "", skill, -1, "") >= 0) {
            added++;
        } else {
            break;
        }
    }
    Com_Printf("Added %d bot%s.\n", added, added == 1 ? "" : "s");
}

static void SV_BotStartMatch_f(void)
{
    const char *map_name = Cvar_VariableString("_ui_nextserver");
    if (!map_name || !*map_name)
        map_name = "q2dm1";

    const char *rules = Cvar_VariableString("_ui_start_rules");
    if (!rules || !*rules) {
        rules = Cvar_VariableInteger("coop") ? "coop" : "dm";
    }

    int start_bots = bot_startCount ? Q_clip(bot_startCount->integer, 0, 32) : 0;
    int min_clients = bot_minClients ? Q_clip(bot_minClients->integer, 0, 32) : 0;

    if (!Q_stricmp(rules, "coop")) {
        Cvar_Set("coop", "1");
        Cvar_Set("deathmatch", "0");
        Cvar_Set("ctf", "0");
        Cvar_Set("teamplay", "0");
    } else if (!Q_stricmp(rules, "ctf")) {
        Cvar_Set("coop", "0");
        Cvar_Set("deathmatch", "1");
        Cvar_Set("ctf", "1");
        Cvar_Set("teamplay", "0");
    } else if (!Q_stricmp(rules, "tdm")) {
        Cvar_Set("coop", "0");
        Cvar_Set("deathmatch", "1");
        Cvar_Set("ctf", "0");
        Cvar_Set("teamplay", "1");
    } else {
        Cvar_Set("coop", "0");
        Cvar_Set("deathmatch", "1");
        Cvar_Set("ctf", "0");
        Cvar_Set("teamplay", "0");
    }

    int cur_max = Cvar_VariableInteger("maxclients");
    int needed = max(cur_max, max(start_bots + 1, min_clients));
    if (needed < 2)
        needed = 8;
    if (needed > MAX_CLIENTS)
        needed = MAX_CLIENTS;
    Cvar_SetInteger(Cvar_Get("maxclients", "8", 0), needed, FROM_CONSOLE);

    if (start_bots > 0 || min_clients > 0) {
        if (bot_enable)
            Cvar_SetInteger(bot_enable, 1, FROM_CONSOLE);
        bot_sync_config();
    }

    if (start_bots > 0) {
        int immediate = (min_clients > 0) ? min(start_bots, max(0, min_clients - 1)) : start_bots;
        if (immediate > 0) {
            Cbuf_InsertText(&cmd_buffer, va("map \"%s\" force\naddbots %d", map_name, immediate));
            return;
        }
    }
    Cbuf_InsertText(&cmd_buffer, va("map \"%s\" force", map_name));
}

static void SV_RemoveBot_f(void)
{
    if (Com_GameUsesQ1Runtime()) {
        const char *target = Cmd_Argc() > 1 ? Cmd_Argv(1) : "";
        if (!Q1_SV_RemoveBot(target)) {
            Com_Printf("No matching Quake 1 bot found.\n");
        }
        return;
    }
    if (!bot_core || !svs.initialized) {
        Com_Printf("No server running.\n");
        return;
    }
    const char *target = Cmd_Argc() > 1 ? Cmd_Argv(1) : "";
    if (!BotCore_RemoveBot(bot_core, target)) {
        Com_Printf("No matching bot found.\n");
    }
}

static void SV_KickBots_f(void)
{
    if (Com_GameUsesQ1Runtime()) {
        int removed = Q1_SV_KickBots();
        Com_Printf("Removed %d Quake 1 bot%s.\n", removed, removed == 1 ? "" : "s");
        return;
    }
    if (!bot_core || !svs.initialized) {
        Com_Printf("No server running.\n");
        return;
    }
    int32_t removed = BotCore_KickAllBots(bot_core);
    Com_Printf("Removed %d bot%s.\n", removed, removed == 1 ? "" : "s");
}

static const cmdreg_t c_bot[] = {
    { "bot_profile",    SV_BotProfile_f },
    { "bot_status",     SV_BotStatus_f },
    { "nav_info",       SV_NavInfo_f },
    { "nav_build",      SV_NavBuild_f },
    { "addbot",         SV_AddBot_f },
    { "addbots",        SV_AddBots_f },
    { "bot_startmatch", SV_BotStartMatch_f },
    { "removebot",      SV_RemoveBot_f },
    { "kickbots",       SV_KickBots_f },
    { NULL }
};

bool SV_Bot_UseLegacyNav(void)
{
    return bot_nav_backend && !Q_stricmp(bot_nav_backend->string, "legacy");
}

int SV_Bot_CountHumanClients(void)
{
    int count = 0;
    client_t *cl;
    FOR_EACH_CLIENT(cl) {
        if (cl->state > cs_zombie && !cl->is_bot)
            count++;
    }
    return count;
}

void SV_Bot_Init(void)
{
    if (bot_initialized)
        return;

    bot_enable          = Cvar_Get("bot_enable", "1", CVAR_ARCHIVE);
    bot_nav_backend     = Cvar_Get("bot_nav_backend", "runtime", CVAR_ARCHIVE);
    bot_nav_lazy        = Cvar_Get("bot_nav_lazy", "1", CVAR_ARCHIVE);
    bot_nav_debug       = Cvar_Get("bot_nav_debug", "0", 0);
    bot_nav_debug_range = Cvar_Get("bot_nav_debug_range", "768", 0);
    bot_debug           = Cvar_Get("bot_debug", "0", 0);
    bot_skill           = Cvar_Get("bot_skill", "3", CVAR_ARCHIVE);
    bot_skillVariance   = Cvar_Get("bot_skillVariance", "0.35", CVAR_ARCHIVE);
    bot_minClients      = Cvar_Get("bot_minClients", "0", 0);
    bot_startCount      = Cvar_Get("bot_startCount", "0", CVAR_ARCHIVE);
    Cvar_Get("_ui_start_rules", "dm", 0);
    bot_chat            = Cvar_Get("bot_chat", "1", CVAR_ARCHIVE);
    bot_chatDelayScale  = Cvar_Get("bot_chatDelayScale", "1.0", CVAR_ARCHIVE);
    bot_thinkBudgetUs   = Cvar_Get("bot_thinkBudgetUs", "2000", 0);
    bot_losBudget       = Cvar_Get("bot_losBudget", "24", 0);
    bot_searchBudget    = Cvar_Get("bot_searchBudget", "4", 0);

    bot_enable->changed          = bot_cvar_changed;
    bot_nav_lazy->changed        = bot_cvar_changed;
    bot_nav_debug->changed       = bot_cvar_changed;
    bot_nav_debug_range->changed = bot_cvar_changed;
    bot_debug->changed           = bot_cvar_changed;
    bot_skill->changed           = bot_cvar_changed;
    bot_skillVariance->changed   = bot_cvar_changed;
    bot_minClients->changed      = bot_cvar_changed;
    bot_chat->changed            = bot_cvar_changed;
    bot_chatDelayScale->changed  = bot_cvar_changed;
    bot_thinkBudgetUs->changed   = bot_cvar_changed;
    bot_losBudget->changed       = bot_cvar_changed;
    bot_searchBudget->changed    = bot_cvar_changed;

    Cmd_Register(c_bot);

    if (!Com_GameUsesQ1Runtime()) {
        bot_core = BotCore_Create(&sv_bot_bridge);
        bot_sync_config();
    }
    bot_initialized = true;
}

void SV_Bot_Shutdown(void)
{
    if (!bot_initialized)
        return;

    if (bot_core) {
        BotCore_Destroy(bot_core);
        bot_core = NULL;
    }
    bot_initialized = false;
    Z_LeakTest(TAG_BOT);
}

void SV_Bot_LoadMap(const char *map_name)
{
    bot_reset_map_caches();
    if (!bot_core)
        return;
    bot_sync_config();
    BotCore_OnMapLoad(bot_core, map_name);
}

void SV_Bot_UnloadMap(void)
{
    bot_reset_map_caches();
    if (!bot_core)
        return;
    BotCore_OnMapUnload(bot_core);
}

void SV_Bot_PreFrame(void)
{
    if (!bot_core || !bot_enable || !bot_enable->integer)
        return;
    BotCore_PreFrame(bot_core);
}

void SV_Bot_PostFrame(void)
{
    if (!bot_core || !bot_enable || !bot_enable->integer)
        return;
    BotCore_PostFrame(bot_core);
}

void SV_Bot_OnSound(const vec3_t origin, const edict_t *ent,
                    soundchan_t channel, int soundindex,
                    float volume, float attenuation)
{
    if (!bot_core || !origin || !bot_enable || !bot_enable->integer)
        return;

    bot_sound_event_t ev;
    VectorCopy(origin, ev.origin);
    ev.entnum = (ent && ge) ? NUM_FOR_EDICT(ent) : -1;
    ev.channel = (uint8_t)channel;
    ev.soundindex = soundindex;
    ev.volume = volume;
    ev.attenuation = attenuation;
    ev.sound_name = (soundindex > 0 && soundindex < svs.csr.max_sounds)
                        ? sv.configstrings[svs.csr.sounds + soundindex]
                        : "";
    BotCore_OnSound(bot_core, &ev);
}

void SV_Bot_OnChat(int sender_client, bool team_only, const char *text)
{
    if (!bot_core || !text || !bot_enable || !bot_enable->integer)
        return;
    BotCore_OnChatHeard(bot_core, sender_client, team_only, text);
}

void SV_Bot_OnClientDisconnect(int client_num)
{
    bot_invalidate_frame_caches();
    if (!bot_core)
        return;
    BotCore_OnClientDisconnect(bot_core, client_num);
}

void SV_Bot_OnMapChanged(void)
{
    if (!svs.initialized || !ge || sv.state != ss_game || !bot_enable || !bot_enable->integer)
        return;

    client_t *cl;
    FOR_EACH_CLIENT(cl) {
        if (!cl->is_bot || cl->state <= cs_zombie)
            continue;

        cl->edict = EDICT_NUM(cl->number + 1);
        cl->mapname = sv.name;
        cl->configstrings = sv.configstrings;
        cl->cm = &sv.cm;
        cl->sventities = sv.entities;
        cl->spawncount = sv.spawncount;
        cl->state = cs_spawned;
        cl->framenum = 1;
        cl->lastframe = -1;
        cl->command_msec = 1800;
        memset(&cl->lastcmd, 0, sizeof(cl->lastcmd));

        client_t *prev_client = sv_client;
        edict_t *prev_player = sv_player;
        sv_client = cl;
        sv_player = cl->edict;
        bool pushed_cwd = SV_Q2RE_PushBasedirCwd();
        ge->ClientUserinfoChanged(cl->edict, cl->userinfo);
        ge->ClientBegin(cl->edict);
        SV_Q2RE_PopBasedirCwd(pushed_cwd);
        sv_client = prev_client;
        sv_player = prev_player;
    }
}

void SV_Bot_RegisterEdict(const edict_t *edict)
{
    if (!edict || !ge)
        return;
    if (bot_core)
        BotCore_RegisterEdict(bot_core, NUM_FOR_EDICT(edict));
    if (SV_Bot_UseLegacyNav())
        Nav_RegisterEdict(edict);
}

void SV_Bot_UnRegisterEdict(const edict_t *edict)
{
    if (!edict || !ge)
        return;
    if (bot_core)
        BotCore_UnRegisterEdict(bot_core, NUM_FOR_EDICT(edict));
    if (SV_Bot_UseLegacyNav())
        Nav_UnRegisterEdict(edict);
}

GoalReturnCode SV_Bot_MoveToPoint(const edict_t *bot, const vec3_t point, float move_tolerance)
{
    if (!bot_core || !bot || !point || !ge)
        return GoalReturnCode_Error;
    return (GoalReturnCode)BotCore_MoveToPoint(bot_core, NUM_FOR_EDICT(bot), point, move_tolerance);
}

GoalReturnCode SV_Bot_FollowActor(const edict_t *bot, const edict_t *actor)
{
    if (!bot_core || !bot || !actor || !ge)
        return GoalReturnCode_Error;
    return (GoalReturnCode)BotCore_FollowActor(bot_core, NUM_FOR_EDICT(bot), NUM_FOR_EDICT(actor));
}

bool SV_Bot_GetPathToGoal(const PathRequest *request, PathInfo *info)
{
    if (!request)
        return false;

    if (SV_Bot_UseLegacyNav()) {
        nav_path_t path = { 0 };
        path.request = request;
        PathInfo result = Nav_Path(&path);
        if (info)
            *info = result;
        return result.returnCode < PathReturnCode_StartPathErrors;
    }

    if (!bot_core) {
        if (info) {
            memset(info, 0, sizeof(*info));
            info->returnCode = PathReturnCode_NoNavAvailable;
        }
        return false;
    }

    bot_path_request_t breq;
    memset(&breq, 0, sizeof(breq));
    VectorCopy(request->start, breq.start);
    VectorCopy(request->goal, breq.goal);
    breq.path_flags = (uint32_t)request->pathFlags;
    breq.move_dist = request->moveDist;
    breq.debug_draw_time = request->debugging.drawTime;
    breq.ignore_node_flags = request->nodeSearch.ignoreNodeFlags;
    breq.min_height = request->nodeSearch.minHeight;
    breq.max_height = request->nodeSearch.maxHeight;
    breq.radius = request->nodeSearch.radius;
    breq.drop_height = request->traversals.dropHeight;
    breq.jump_height = request->traversals.jumpHeight;
    breq.pos_array = request->pathPoints.posArray;
    breq.pos_capacity = request->pathPoints.count;

    bot_path_info_t binfo;
    bool ok = BotCore_GetPathToGoal(bot_core, &breq, &binfo);

    if (info) {
        info->numPathPoints = binfo.num_path_points;
        info->pathDistSqr = binfo.path_dist_sqr;
        VectorCopy(binfo.first_move_point, info->firstMovePoint);
        VectorCopy(binfo.second_move_point, info->secondMovePoint);
        info->pathLinkType = (PathLinkType)binfo.path_link_type;
        info->returnCode = (PathReturnCode)binfo.return_code;
    }
    return ok;
}
