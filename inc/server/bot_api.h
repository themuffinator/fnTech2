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
 * bot_api.h -- Narrow, profile-independent C/C++ boundary between the C11
 * server (src/server/bot_bridge.c) and the C++17 bot & navigation core
 * (src/bot/). Keeps engine-internal bot types completely isolated from frozen
 * game_import_t/game_export_t and game3_proxy POD layouts.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOT_MAX_EDICTS              8192
#define BOT_MAX_CLIENTS             256
#define BOT_MAX_ITEMS               256
#define BOT_HISTOGRAM_BUCKETS       257  /* 0..255 = 0.25ms steps up to 63.75ms, 256 = >=64.0ms */
#define BOT_VIS_MAX_BYTES           (65536 / 8)

/* Content flags mirrored for collision queries without pulling shared.h */
#define BOT_CONTENTS_SOLID          (1u << 0)
#define BOT_CONTENTS_WINDOW         (1u << 1)
#define BOT_CONTENTS_AUX            (1u << 2)
#define BOT_CONTENTS_LAVA           (1u << 3)
#define BOT_CONTENTS_SLIME          (1u << 4)
#define BOT_CONTENTS_WATER          (1u << 5)
#define BOT_CONTENTS_MIST           (1u << 6)
#define BOT_CONTENTS_PROJECTILECLIP (1u << 14)
#define BOT_CONTENTS_AREAPORTAL     (1u << 15)
#define BOT_CONTENTS_PLAYERCLIP     (1u << 16)
#define BOT_CONTENTS_MONSTERCLIP    (1u << 17)
#define BOT_CONTENTS_MONSTER        (1u << 25)
#define BOT_CONTENTS_DEADMONSTER    (1u << 26)
#define BOT_CONTENTS_DETAIL         (1u << 27)
#define BOT_CONTENTS_TRANSLUCENT    (1u << 28)
#define BOT_CONTENTS_LADDER         (1u << 29)
#define BOT_CONTENTS_PLAYER         (1u << 30)
#define BOT_CONTENTS_PROJECTILE     (1u << 31)

#define BOT_MASK_SOLID              (BOT_CONTENTS_SOLID | BOT_CONTENTS_WINDOW)
#define BOT_MASK_PLAYERSOLID        (BOT_CONTENTS_SOLID | BOT_CONTENTS_PLAYERCLIP | BOT_CONTENTS_WINDOW | BOT_CONTENTS_MONSTER)
#define BOT_MASK_DEADSOLID          (BOT_CONTENTS_SOLID | BOT_CONTENTS_PLAYERCLIP | BOT_CONTENTS_WINDOW)
#define BOT_MASK_MONSTERSOLID       (BOT_CONTENTS_SOLID | BOT_CONTENTS_MONSTERCLIP | BOT_CONTENTS_WINDOW | BOT_CONTENTS_MONSTER)
#define BOT_MASK_WATER              (BOT_CONTENTS_WATER | BOT_CONTENTS_LAVA | BOT_CONTENTS_SLIME)
#define BOT_MASK_HAZARD             (BOT_CONTENTS_LAVA | BOT_CONTENTS_SLIME)
#define BOT_MASK_OPAQUE             (BOT_CONTENTS_SOLID | BOT_CONTENTS_SLIME | BOT_CONTENTS_LAVA)
#define BOT_MASK_SHOT               (BOT_CONTENTS_SOLID | BOT_CONTENTS_MONSTER | BOT_CONTENTS_WINDOW | BOT_CONTENTS_DEADMONSTER)

#define BOT_SURF_SLICK              (1u << 1)
#define BOT_SURF_SKY                (1u << 2)
#define BOT_SURF_NODRAW             (1u << 7)

#define BOT_BUTTON_ATTACK           (1u << 0)
#define BOT_BUTTON_USE              (1u << 1)
#define BOT_BUTTON_HOLSTER          (1u << 2)
#define BOT_BUTTON_JUMP             (1u << 3)
#define BOT_BUTTON_CROUCH           (1u << 4)
#define BOT_BUTTON_ANY              (1u << 7)

#define BOT_PMF_DUCKED              (1u << 0)
#define BOT_PMF_JUMP_HELD           (1u << 1)
#define BOT_PMF_ON_GROUND           (1u << 2)
#define BOT_PMF_TIME_WATERJUMP      (1u << 3)
#define BOT_PMF_TIME_LAND           (1u << 4)
#define BOT_PMF_TIME_TELEPORT       (1u << 5)
#define BOT_PMF_ON_LADDER           (1u << 7)
#define BOT_PMF_TIME_TRICK          (1u << 10)

#define BOT_DMFLAG_NO_HEALTH        (1u << 0)
#define BOT_DMFLAG_NO_ITEMS         (1u << 1)
#define BOT_DMFLAG_WEAPONS_STAY     (1u << 2)
#define BOT_DMFLAG_NO_FALLING       (1u << 3)
#define BOT_DMFLAG_INSTANT_ITEMS    (1u << 4)
#define BOT_DMFLAG_NO_FRIENDLY_FIRE (1u << 8)
#define BOT_DMFLAG_NO_ARMOR         (1u << 11)
#define BOT_DMFLAG_INFINITE_AMMO    (1u << 13)

/* Entity categories computed once on snapshot/registration for O(1) filtering */
typedef enum {
    BOT_ENTCAT_NONE         = 0,
    BOT_ENTCAT_PLAYER       = (1u << 0),
    BOT_ENTCAT_BOT          = (1u << 1),
    BOT_ENTCAT_MONSTER      = (1u << 2),
    BOT_ENTCAT_ITEM         = (1u << 3),
    BOT_ENTCAT_WEAPON       = (1u << 4),
    BOT_ENTCAT_HEALTH       = (1u << 5),
    BOT_ENTCAT_ARMOR        = (1u << 6),
    BOT_ENTCAT_POWERUP      = (1u << 7),
    BOT_ENTCAT_AMMO         = (1u << 8),
    BOT_ENTCAT_PROJECTILE   = (1u << 9),
    BOT_ENTCAT_EXPLOSIVE    = (1u << 10),
    BOT_ENTCAT_DOOR         = (1u << 11),
    BOT_ENTCAT_PLAT         = (1u << 12),
    BOT_ENTCAT_TELEPORT     = (1u << 13),
    BOT_ENTCAT_PUSHER       = (1u << 14),
    BOT_ENTCAT_LADDER       = (1u << 15),
    BOT_ENTCAT_HAZARD       = (1u << 16),
    BOT_ENTCAT_OBJECTIVE    = (1u << 17),
    BOT_ENTCAT_BUTTON       = (1u << 18)
} bot_entcat_t;

typedef enum {
    BOT_GOAL_ERROR = 0,
    BOT_GOAL_STARTED,
    BOT_GOAL_IN_PROGRESS,
    BOT_GOAL_FINISHED
} bot_goal_return_t;

typedef enum {
    BOT_PATH_REACHED_GOAL = 0,
    BOT_PATH_REACHED_PATH_END,
    BOT_PATH_TRAVERSAL_PENDING,
    BOT_PATH_RAW_PATH_FOUND,
    BOT_PATH_IN_PROGRESS,
    BOT_PATH_START_ERRORS,
    BOT_PATH_INVALID_START,
    BOT_PATH_INVALID_GOAL,
    BOT_PATH_NO_NAV_AVAILABLE,
    BOT_PATH_NO_START_NODE,
    BOT_PATH_NO_GOAL_NODE,
    BOT_PATH_NO_PATH_FOUND,
    BOT_PATH_MISSING_WALK_OR_SWIM_FLAG
} bot_path_return_t;

typedef enum {
    BOT_LINK_WALK = 0,
    BOT_LINK_WALK_OFF_LEDGE,
    BOT_LINK_LONG_JUMP,
    BOT_LINK_BARRIER_JUMP,
    BOT_LINK_ELEVATOR
} bot_path_link_t;

typedef enum {
    BOT_PFLAG_WATER         = (1u << 0),
    BOT_PFLAG_WALK          = (1u << 1),
    BOT_PFLAG_WALK_OFF_LEDGE= (1u << 2),
    BOT_PFLAG_LONG_JUMP     = (1u << 3),
    BOT_PFLAG_BARRIER_JUMP  = (1u << 4),
    BOT_PFLAG_ELEVATOR      = (1u << 5)
} bot_path_flags_t;

typedef enum {
    BOT_NAV_BACKEND_RUNTIME = 0,
    BOT_NAV_BACKEND_LEGACY  = 1
} bot_nav_backend_t;

typedef enum {
    BOT_PM_NORMAL = 0,
    BOT_PM_GRAPPLE,
    BOT_PM_NOCLIP,
    BOT_PM_SPECTATOR,
    BOT_PM_DEAD,
    BOT_PM_GIB,
    BOT_PM_FREEZE
} bot_pmtype_t;

typedef struct {
    bool        allsolid;
    bool        startsolid;
    float       fraction;
    float       endpos[3];
    float       plane_normal[3];
    float       plane_dist;
    uint32_t    surface_flags;
    uint32_t    contents;
    int32_t     entnum; /* -1 if none, 0 for world, >0 for entity */
} bot_trace_t;

typedef struct {
    float       start[3];
    float       goal[3];
    uint32_t    path_flags;
    float       move_dist;
    float       debug_draw_time;
    bool        ignore_node_flags;
    float       min_height;
    float       max_height;
    float       radius;
    float       drop_height;
    float       jump_height;
    float       hull_radius; /* <= 0 uses player hull (16u) */
    float       hull_height; /* <= 0 uses player height (56u) */
    float       (*pos_array)[3];
    int64_t     pos_capacity;
} bot_path_request_t;

typedef struct {
    int32_t         num_path_points;
    float           path_dist_sqr;
    float           first_move_point[3];
    float           second_move_point[3];
    bot_path_link_t path_link_type;
    bot_path_return_t return_code;
} bot_path_info_t;

typedef struct {
    uint8_t     msec;
    uint8_t     buttons;
    float       angles[3];
    float       forwardmove;
    float       sidemove;
    uint32_t    server_frame;
} bot_usercmd_t;

typedef struct {
    float       normal[3];
    float       dist;
    uint32_t    surf_flags;
} bot_bsp_brushside_t;

typedef struct {
    uint32_t    contents;
    uint32_t    first_side;
    uint32_t    num_sides;
    int32_t     model_index; /* 0 = worldspawn, >0 = inline bmodel */
} bot_bsp_brush_t;

typedef struct {
    float       mins[3];
    float       maxs[3];
    float       origin[3];
} bot_bsp_submodel_t;

typedef struct {
    const char                 *map_name;
    uint32_t                    checksum;
    const char                 *entity_string;
    uint32_t                    num_brushes;
    const bot_bsp_brush_t      *brushes;
    uint32_t                    num_sides;
    const bot_bsp_brushside_t  *sides;
    uint32_t                    num_submodels;
    const bot_bsp_submodel_t   *submodels;
    float                       world_mins[3];
    float                       world_maxs[3];
    int32_t                     num_clusters;
    int32_t                     vis_row_bytes;
} bot_bsp_world_view_t;

typedef struct {
    bool        inuse;
    int32_t     entnum;
    int32_t     client_num;  /* -1 if not a client */
    int32_t     owner_num;   /* -1 if none */
    int32_t     enemy_num;   /* -1 if none */
    int32_t     ground_num;  /* -1 if none */
    uint32_t    solid;       /* 0=NOT, 1=TRIGGER, 2=BBOX, 3=BSP */
    uint32_t    svflags;
    uint64_t    ent_flags;
    uint64_t    effects;
    uint32_t    renderfx;
    uint32_t    spawnflags;
    uint32_t    categories;  /* bitmask of bot_entcat_t */
    int32_t     modelindex;
    int32_t     item_id;
    int32_t     weapon;
    int32_t     health;
    int32_t     max_health;
    int32_t     armor_type;
    int32_t     armor_value;
    int32_t     ammo_current;
    int32_t     team;
    int32_t     frags;
    int32_t     respawntime;
    int32_t     last_attackertime;
    int32_t     viewheight;
    uint8_t     waterlevel;
    bool        is_bot;
    bool        is_dead;
    bool        is_frozen;
    bool        is_spectator;
    bool        is_intermission;
    bool        is_locked_door;
    bool        has_quad;
    bool        has_protection;
    bool        has_invisibility;
    bool        on_ground;
    bool        on_ladder;
    bool        in_water;
    bool        is_crouching;
    bool        is_hidden;
    bool        takes_damage;
    bot_pmtype_t pm_type;
    uint16_t    pm_flags;
    uint16_t    pm_time;
    int16_t     gravity;
    uint32_t    classic_weapon_mask; /* per-life inferred owned weapons on classic Q2 */
    float       origin[3];
    float       old_origin[3];
    float       mins[3];
    float       maxs[3];
    float       absmin[3];
    float       absmax[3];
    float       angles[3];
    float       viewangles[3];
    float       delta_angles[3];
    float       viewforward[3];
    float       velocity[3];
    float       start_origin[3];
    float       end_origin[3];
    const char *classname;
    const char *targetname;
    const char *netname;
    const char *pickup_item_name; /* optional classic STAT_PICKUP_STRING text */
    const int32_t *inventory; /* optional array[BOT_MAX_ITEMS], NULL on classic */
} bot_entity_snapshot_t;

typedef struct {
    bool        is_rerelease;
    bool        deathmatch;
    bool        coop;
    bool        ctf;
    bool        teamplay;
    bool        freeze_tag;
    bool        horde;
    uint32_t    dmflags;
    int32_t     maxclients;
    int32_t     human_clients;
    int32_t     bot_clients;
    uint32_t    server_frame;
    uint32_t    frame_time_ms;
    uint32_t    server_time_ms;
    float       gravity;
    float       air_accelerate;
    int32_t     fraglimit;
    int32_t     timelimit;
} bot_gamemode_info_t;

typedef struct {
    float       origin[3];
    int32_t     entnum;
    uint8_t     channel;
    int32_t     soundindex;
    float       volume;
    float       attenuation;
    const char *sound_name;
} bot_sound_event_t;

typedef struct {
    uint64_t    path_searches;
    uint64_t    quick_rejects;
    uint64_t    nodes_expanded;
    uint64_t    field_searches;
    uint64_t    search_ticks;
    uint64_t    los_traces;
    uint64_t    pvs_cache_hits;
    uint64_t    pvs_cache_misses;
    uint32_t    nav_ground_polys;
    uint32_t    nav_portals;
    uint32_t    nav_volume_cells;
    uint32_t    nav_wcc_count;
    uint32_t    nav_scc_count;
    bool        nav_ready;
    bool        nav_cache_hit;
    float       nav_build_ms;
} bot_nav_stats_t;

typedef struct {
    uint32_t        histogram[BOT_HISTOGRAM_BUCKETS];
    uint64_t        sample_count;
    uint64_t        total_us;
    uint32_t        min_us;
    uint32_t        max_us;
    float           p50_ms;
    float           p95_ms;
    float           p99_ms;
    float           max_ms;
    float           avg_ms;
    uint32_t        active_bots;
    uint32_t        registered_edicts;
    bot_nav_stats_t nav;
} bot_profile_stats_t;

typedef struct {
    bool        enable;
    bool        nav_lazy;
    int32_t     nav_debug;
    float       nav_debug_range;
    int32_t     bot_debug;
    float       skill;
    float       skill_variance;
    int32_t     min_clients;
    bool        chat_enable;
    float       chat_delay_scale;
    int32_t     think_budget_us;
    int32_t     los_budget_per_frame;
    int32_t     search_budget_per_frame;
} bot_config_t;

typedef struct bot_world_bridge_s {
    void *user_data;

    /* Collision & visibility */
    bot_trace_t (*trace)(void *ud, const float start[3], const float mins[3],
                         const float maxs[3], const float end[3],
                         int32_t pass_entnum, uint32_t content_mask);
    uint32_t    (*point_contents)(void *ud, const float point[3]);
    bool        (*in_pvs)(void *ud, const float p1[3], const float p2[3], bool portals);
    bool        (*in_phs)(void *ud, const float p1[3], const float p2[3], bool portals);
    int32_t     (*cluster_for_point)(void *ud, const float point[3], int32_t *out_area);
    bool        (*cluster_vis_row)(void *ud, int32_t cluster, bool phs,
                                   uint8_t *out_row, size_t row_cap, size_t *out_bytes);
    bool        (*areas_connected)(void *ud, int32_t area1, int32_t area2);

    /* World & entity state */
    bool        (*get_bsp_world)(void *ud, bot_bsp_world_view_t *out_view);
    void        (*release_bsp_world)(void *ud, bot_bsp_world_view_t *view);
    int32_t     (*get_num_edicts)(void *ud);
    int32_t     (*get_max_edicts)(void *ud);
    bool        (*read_entity)(void *ud, int32_t entnum, bot_entity_snapshot_t *out_snap);
    const char *(*get_configstring)(void *ud, int32_t index);
    void        (*get_gamemode)(void *ud, bot_gamemode_info_t *out_info);

    /* Client slot & bot actuation */
    int32_t     (*alloc_bot_slot)(void *ud, const char *name, const char *skin,
                                  const char *userinfo_extra, int32_t preferred_team);
    void        (*free_bot_slot)(void *ud, int32_t client_num, const char *reason);
    void        (*emit_usercmd)(void *ud, int32_t client_num, const bot_usercmd_t *cmd);
    void        (*emit_client_cmd)(void *ud, int32_t client_num, const char *cmd_text);
    void        (*set_weapon)(void *ud, int32_t entnum, int32_t weapon_id, bool instant);
    void        (*use_item)(void *ud, int32_t entnum, int32_t item_id);
    void        (*trigger_edict)(void *ud, int32_t bot_entnum, int32_t target_entnum);
    int32_t     (*get_item_id)(void *ud, const char *classname);
    bool        (*picked_up_item)(void *ud, int32_t bot_entnum, int32_t item_entnum);
    void        (*send_chat)(void *ud, int32_t client_num, bool team_only, const char *text);

    /* Filesystem & cache I/O */
    void       *(*read_fs_file)(void *ud, const char *vpath, size_t *out_size);
    void        (*free_fs_file)(void *ud, void *buffer);
    void       *(*read_cache_file)(void *ud, const char *rel_path, size_t *out_size);
    bool        (*write_cache_file)(void *ud, const char *rel_path, const void *data, size_t size);

    /* Logging, debug draw & clock */
    void        (*log_print)(void *ud, int32_t level, const char *msg);
    void        (*debug_line)(void *ud, const float a[3], const float b[3],
                              uint32_t rgba, float life_s, bool depth_test);
    void        (*debug_sphere)(void *ud, const float center[3], float radius,
                                uint32_t rgba, float life_s, bool depth_test);
    void        (*debug_bounds)(void *ud, const float mins[3], const float maxs[3],
                                uint32_t rgba, float life_s, bool depth_test);
    void        (*debug_arrow)(void *ud, const float a[3], const float b[3],
                               float size, uint32_t rgba, float life_s, bool depth_test);
    void        (*debug_text)(void *ud, const float pos[3], const char *text,
                              float size, uint32_t rgba, float life_s, bool depth_test);
    uint64_t    (*microseconds)(void *ud);
} bot_world_bridge_t;

typedef struct bot_core_s bot_core_t;

/* Lifecycle */
bot_core_t *BotCore_Create(const bot_world_bridge_t *bridge);
void        BotCore_Destroy(bot_core_t *core);
void        BotCore_UpdateConfig(bot_core_t *core, const bot_config_t *cfg);
void        BotCore_OnMapLoad(bot_core_t *core, const char *map_name);
void        BotCore_OnMapUnload(bot_core_t *core);
void        BotCore_OnClientDisconnect(bot_core_t *core, int32_t client_num);

/* Per-frame execution & events */
void        BotCore_PreFrame(bot_core_t *core);
void        BotCore_PostFrame(bot_core_t *core);
void        BotCore_OnSound(bot_core_t *core, const bot_sound_event_t *ev);
void        BotCore_OnChatHeard(bot_core_t *core, int32_t sender_client,
                                bool team_only, const char *text);

/* Game ABI hooks */
void        BotCore_RegisterEdict(bot_core_t *core, int32_t entnum);
void        BotCore_UnRegisterEdict(bot_core_t *core, int32_t entnum);
bot_goal_return_t BotCore_MoveToPoint(bot_core_t *core, int32_t bot_entnum,
                                      const float point[3], float move_tolerance);
bot_goal_return_t BotCore_FollowActor(bot_core_t *core, int32_t bot_entnum,
                                      int32_t actor_entnum);
bool        BotCore_GetPathToGoal(bot_core_t *core, const bot_path_request_t *request,
                                  bot_path_info_t *info);

/* Operator control & diagnostics */
int32_t     BotCore_AddBot(bot_core_t *core, const char *name_or_char,
                           float skill_override, int32_t team_override,
                           const char *style_override);
bool        BotCore_RemoveBot(bot_core_t *core, const char *name_or_slot);
int32_t     BotCore_KickAllBots(bot_core_t *core);
bool        BotCore_BuildNav(bot_core_t *core, bool force_rebuild);
void        BotCore_GetProfileStats(const bot_core_t *core, bot_profile_stats_t *out_stats);
void        BotCore_ResetProfileStats(bot_core_t *core);
uint32_t    BotCore_FormatStatus(const bot_core_t *core, char *buf, size_t buf_size);
uint32_t    BotCore_FormatNavInfo(const bot_core_t *core, char *buf, size_t buf_size);

#ifdef __cplusplus
}
#endif
