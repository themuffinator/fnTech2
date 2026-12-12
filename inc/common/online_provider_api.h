/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#ifndef FNTECH2_ONLINE_PROVIDER_API_H
#define FNTECH2_ONLINE_PROVIDER_API_H

/*
 * Clean-room, C-compatible public ABI between fnTech2 and optional external
 * online-service bridge libraries for rerelease profiles (q1re, q2re).
 *
 * Rules of this boundary:
 *   - Pure C fixed-width POD types; no C++ types, STL containers, or
 *     third-party SDK headers/symbols.
 *   - Every struct carries a leading `size` field for forward-compatible
 *     validation; every string and byte buffer is caller-owned and bounded.
 *   - fnTech2 never requires any provider library and silently blocks all
 *     online features without synthesizing success when none is loaded.
 */

#include <stddef.h>
#include <stdint.h>

#if defined(_WIN32)
# define FNTECH2_ONLINE_CALL __cdecl
# if defined(FNTECH2_ONLINE_PROVIDER_EXPORTS)
#  define FNTECH2_ONLINE_EXPORT __declspec(dllexport)
# else
#  define FNTECH2_ONLINE_EXPORT
# endif
#else
# define FNTECH2_ONLINE_CALL
# if defined(FNTECH2_ONLINE_PROVIDER_EXPORTS)
#  define FNTECH2_ONLINE_EXPORT __attribute__((visibility("default")))
# else
#  define FNTECH2_ONLINE_EXPORT
# endif
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define FNTECH2_ONLINE_ABI_VERSION              0x00010000u

#define FNTECH2_PLATFORM_GET_PROVIDER_SYMBOL    "FnTech2Platform_GetProvider"
#define FNTECH2_ONLINE_GET_PROVIDER_SYMBOL      "FnTech2Online_GetProvider"

#define FNTECH2_ONLINE_NAME_CAPACITY            128u
#define FNTECH2_ONLINE_TEXT_CAPACITY            512u
#define FNTECH2_ONLINE_PATH_CAPACITY            1024u
#define FNTECH2_ONLINE_SOCIAL_ID_CAPACITY       128u
#define FNTECH2_ONLINE_LOBBY_ID_CAPACITY        128u
#define FNTECH2_ONLINE_ROOM_CODE_CAPACITY       32u
#define FNTECH2_ONLINE_KEY_CAPACITY             64u
#define FNTECH2_ONLINE_VALUE_CAPACITY           256u
#define FNTECH2_ONLINE_AUTH_TICKET_CAPACITY     4096u
#define FNTECH2_ONLINE_MAX_RELAY_PACKET         4096u
#define FNTECH2_ONLINE_MAX_LOBBY_PROPS          32u
#define FNTECH2_ONLINE_MAX_LOBBY_MEMBERS        64u
#define FNTECH2_ONLINE_MAX_LOBBY_RESULTS        128u

typedef uint32_t fntech2_online_bool_t;

typedef enum fntech2_online_result_e {
    FNTECH2_ONLINE_RESULT_OK = 0,
    FNTECH2_ONLINE_RESULT_PENDING = 1,
    FNTECH2_ONLINE_RESULT_NO_DATA = 2,
    FNTECH2_ONLINE_RESULT_UNAVAILABLE = -1,
    FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT = -2,
    FNTECH2_ONLINE_RESULT_NOT_INITIALIZED = -3,
    FNTECH2_ONLINE_RESULT_UNSUPPORTED = -4,
    FNTECH2_ONLINE_RESULT_FAILED = -5,
    FNTECH2_ONLINE_RESULT_BUFFER_TOO_SMALL = -6,
    FNTECH2_ONLINE_RESULT_ABI_MISMATCH = -7,
    FNTECH2_ONLINE_RESULT_NOT_SIGNED_IN = -8
} fntech2_online_result_t;

typedef enum fntech2_online_title_e {
    FNTECH2_ONLINE_TITLE_UNKNOWN = 0u,
    FNTECH2_ONLINE_TITLE_Q1RE = 1u,
    FNTECH2_ONLINE_TITLE_Q2RE = 2u
} fntech2_online_title_t;

typedef enum fntech2_online_role_e {
    FNTECH2_ONLINE_ROLE_CLIENT = 1u << 0,
    FNTECH2_ONLINE_ROLE_SERVER = 1u << 1
} fntech2_online_role_t;

typedef enum fntech2_online_log_level_e {
    FNTECH2_ONLINE_LOG_DEBUG = 0u,
    FNTECH2_ONLINE_LOG_INFO = 1u,
    FNTECH2_ONLINE_LOG_WARNING = 2u,
    FNTECH2_ONLINE_LOG_ERROR = 3u
} fntech2_online_log_level_t;

/* Slot 1: Platform / storefront bridge capabilities. */
typedef enum fntech2_platform_cap_e {
    FNTECH2_PLATFORM_CAP_CLIENT         = 1ull << 0,
    FNTECH2_PLATFORM_CAP_IDENTITY       = 1ull << 1,
    FNTECH2_PLATFORM_CAP_ACHIEVEMENTS   = 1ull << 2,
    FNTECH2_PLATFORM_CAP_STATS          = 1ull << 3,
    FNTECH2_PLATFORM_CAP_RICH_PRESENCE  = 1ull << 4,
    FNTECH2_PLATFORM_CAP_OVERLAY        = 1ull << 5,
    FNTECH2_PLATFORM_CAP_FRIENDS        = 1ull << 6,
    FNTECH2_PLATFORM_CAP_AVATARS        = 1ull << 7,
    FNTECH2_PLATFORM_CAP_AUTH_TICKET    = 1ull << 8,
    FNTECH2_PLATFORM_CAP_CLOUD_STORAGE  = 1ull << 9,
    FNTECH2_PLATFORM_CAP_SERVER         = 1ull << 10
} fntech2_platform_cap_t;

/* Slot 2: Crossplay / lobby / relay online bridge capabilities. */
typedef enum fntech2_online_cap_e {
    FNTECH2_ONLINE_CAP_SESSION_AUTH     = 1ull << 0,
    FNTECH2_ONLINE_CAP_LOBBY_SEARCH     = 1ull << 1,
    FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN  = 1ull << 2,
    FNTECH2_ONLINE_CAP_RELAY_TRANSPORT  = 1ull << 3,
    FNTECH2_ONLINE_CAP_TEXT_CHAT        = 1ull << 4,
    FNTECH2_ONLINE_CAP_VOICE            = 1ull << 5,
    FNTECH2_ONLINE_CAP_MATCH_REPORT     = 1ull << 6,
    FNTECH2_ONLINE_CAP_ADDONS           = 1ull << 7
} fntech2_online_cap_t;

typedef enum fntech2_online_avatar_size_e {
    FNTECH2_ONLINE_AVATAR_SMALL = 0u,
    FNTECH2_ONLINE_AVATAR_MEDIUM = 1u,
    FNTECH2_ONLINE_AVATAR_LARGE = 2u
} fntech2_online_avatar_size_t;

typedef enum fntech2_online_lobby_access_e {
    FNTECH2_ONLINE_LOBBY_PUBLIC = 0u,
    FNTECH2_ONLINE_LOBBY_FRIENDS_ONLY = 1u,
    FNTECH2_ONLINE_LOBBY_PRIVATE = 2u
} fntech2_online_lobby_access_t;

typedef enum fntech2_online_event_type_e {
    FNTECH2_ONLINE_EVENT_NONE = 0u,
    FNTECH2_ONLINE_EVENT_PLATFORM_READY,
    FNTECH2_ONLINE_EVENT_PLATFORM_STOPPED,
    FNTECH2_ONLINE_EVENT_OVERLAY_STATE,
    FNTECH2_ONLINE_EVENT_PERSONA_CHANGED,
    FNTECH2_ONLINE_EVENT_AUTH_TICKET_READY,
    FNTECH2_ONLINE_EVENT_JOIN_CONNECT_REQUESTED,
    FNTECH2_ONLINE_EVENT_JOIN_LOBBY_REQUESTED,
    FNTECH2_ONLINE_EVENT_AVATAR_LOADED,

    FNTECH2_ONLINE_EVENT_SESSION_SIGNED_IN = 100u,
    FNTECH2_ONLINE_EVENT_SESSION_SIGNED_OUT,
    FNTECH2_ONLINE_EVENT_LOBBY_SEARCH_COMPLETE,
    FNTECH2_ONLINE_EVENT_LOBBY_CREATED,
    FNTECH2_ONLINE_EVENT_LOBBY_JOINED,
    FNTECH2_ONLINE_EVENT_LOBBY_LEFT,
    FNTECH2_ONLINE_EVENT_LOBBY_UPDATED,
    FNTECH2_ONLINE_EVENT_LOBBY_MEMBER_JOINED,
    FNTECH2_ONLINE_EVENT_LOBBY_MEMBER_LEFT,
    FNTECH2_ONLINE_EVENT_LOBBY_CHAT_MESSAGE,
    FNTECH2_ONLINE_EVENT_RELAY_PEER_CONNECTED,
    FNTECH2_ONLINE_EVENT_RELAY_PEER_DISCONNECTED,
    FNTECH2_ONLINE_EVENT_ADDON_LIST_COMPLETE,
    FNTECH2_ONLINE_EVENT_ADDON_DOWNLOAD_COMPLETE
} fntech2_online_event_type_t;

typedef struct fntech2_online_kv_s {
    uint32_t size;
    char key[FNTECH2_ONLINE_KEY_CAPACITY];
    char value[FNTECH2_ONLINE_VALUE_CAPACITY];
} fntech2_online_kv_t;

typedef struct fntech2_online_event_s {
    uint32_t size;
    uint32_t type;
    int32_t result;
    uint32_t flags;
    uint64_t subject_id;
    uint64_t value;
    char text[FNTECH2_ONLINE_TEXT_CAPACITY];
    char detail[FNTECH2_ONLINE_TEXT_CAPACITY];
} fntech2_online_event_t;

typedef struct fntech2_online_startup_s {
    uint32_t size;
    uint32_t abi_version;
    uint32_t title_id;
    uint32_t steam_app_id;
    uint32_t roles;
    uint32_t protocol_version;
    char profile_key[32];
    char game_directory[64];
    char engine_version[FNTECH2_ONLINE_NAME_CAPACITY];
    char retail_install_path[FNTECH2_ONLINE_PATH_CAPACITY];
    char write_dir[FNTECH2_ONLINE_PATH_CAPACITY];
} fntech2_online_startup_t;

typedef struct fntech2_online_provider_info_s {
    uint32_t size;
    uint32_t abi_version;
    uint64_t capabilities;
    char name[FNTECH2_ONLINE_NAME_CAPACITY];
    char version[FNTECH2_ONLINE_NAME_CAPACITY];
} fntech2_online_provider_info_t;

typedef struct fntech2_platform_status_s {
    uint32_t size;
    uint32_t initialized_roles;
    uint64_t capabilities;
    uint64_t account_id;
    fntech2_online_bool_t logged_on;
    fntech2_online_bool_t overlay_active;
    char persona_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char social_id[FNTECH2_ONLINE_SOCIAL_ID_CAPACITY];
    char country[16];
    char detail[FNTECH2_ONLINE_TEXT_CAPACITY];
} fntech2_platform_status_t;

typedef struct fntech2_platform_friend_s {
    uint32_t size;
    uint32_t flags;
    uint64_t account_id;
    uint32_t app_id;
    int32_t persona_state;
    char persona_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char social_id[FNTECH2_ONLINE_SOCIAL_ID_CAPACITY];
    char presence[FNTECH2_ONLINE_TEXT_CAPACITY];
    char connect_string[FNTECH2_ONLINE_TEXT_CAPACITY];
} fntech2_platform_friend_t;

typedef struct fntech2_online_status_s {
    uint32_t size;
    uint32_t initialized_roles;
    uint64_t capabilities;
    fntech2_online_bool_t signed_in;
    fntech2_online_bool_t crossplay_enabled;
    fntech2_online_bool_t in_lobby;
    fntech2_online_bool_t is_lobby_host;
    uint64_t local_peer_id;
    char social_id[FNTECH2_ONLINE_SOCIAL_ID_CAPACITY];
    char entity_id[FNTECH2_ONLINE_SOCIAL_ID_CAPACITY];
    char display_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char platform_tag[32];
    char active_lobby_id[FNTECH2_ONLINE_LOBBY_ID_CAPACITY];
    char active_room_code[FNTECH2_ONLINE_ROOM_CODE_CAPACITY];
    char detail[FNTECH2_ONLINE_TEXT_CAPACITY];
} fntech2_online_status_t;

typedef struct fntech2_online_lobby_filter_s {
    uint32_t size;
    uint32_t max_results;
    uint32_t protocol_version;
    fntech2_online_bool_t crossplay_only;
    fntech2_online_bool_t hide_full;
    char gametype[64];
    char map_name[64];
    char mod_dir[64];
    char search_text[128];
} fntech2_online_lobby_filter_t;

typedef struct fntech2_online_lobby_create_s {
    uint32_t size;
    uint32_t access;
    uint32_t max_players;
    uint32_t protocol_version;
    fntech2_online_bool_t allow_crossplay;
    fntech2_online_bool_t dedicated;
    char server_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char map_name[64];
    char gametype[64];
    char mod_dir[64];
    char direct_address[128];
} fntech2_online_lobby_create_t;

typedef struct fntech2_online_lobby_info_s {
    uint32_t size;
    uint32_t access;
    uint32_t current_players;
    uint32_t max_players;
    uint32_t protocol_version;
    uint64_t host_peer_id;
    fntech2_online_bool_t crossplay;
    fntech2_online_bool_t joinable;
    fntech2_online_bool_t has_password;
    char lobby_id[FNTECH2_ONLINE_LOBBY_ID_CAPACITY];
    char room_code[FNTECH2_ONLINE_ROOM_CODE_CAPACITY];
    char host_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char server_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char map_name[64];
    char gametype[64];
    char mod_dir[64];
    char direct_address[128];
} fntech2_online_lobby_info_t;

typedef struct fntech2_online_lobby_member_s {
    uint32_t size;
    uint64_t peer_id;
    int32_t lobby_usernum;
    fntech2_online_bool_t is_host;
    fntech2_online_bool_t is_local;
    fntech2_online_bool_t is_muted;
    fntech2_online_bool_t is_speaking;
    char social_id[FNTECH2_ONLINE_SOCIAL_ID_CAPACITY];
    char display_name[FNTECH2_ONLINE_NAME_CAPACITY];
    char platform_tag[32];
} fntech2_online_lobby_member_t;

typedef struct fntech2_online_addon_s {
    uint32_t size;
    uint64_t addon_id;
    uint64_t size_bytes;
    fntech2_online_bool_t installed;
    char slug[64];
    char title[FNTECH2_ONLINE_NAME_CAPACITY];
    char version[32];
    char install_dir[FNTECH2_ONLINE_PATH_CAPACITY];
} fntech2_online_addon_t;

typedef void (FNTECH2_ONLINE_CALL *fntech2_online_log_fn)(
    void *context, uint32_t level, const char *message);
typedef void (FNTECH2_ONLINE_CALL *fntech2_online_event_fn)(
    void *context, const fntech2_online_event_t *event);
typedef uint64_t (FNTECH2_ONLINE_CALL *fntech2_online_ms_fn)(void *context);
typedef fntech2_online_result_t (FNTECH2_ONLINE_CALL *fntech2_online_req_ticket_fn)(
    void *context, const char *audience, void *ticket_buf, uint32_t ticket_capacity,
    uint32_t *out_ticket_size, uint32_t *out_ticket_handle);
typedef void (FNTECH2_ONLINE_CALL *fntech2_online_cancel_ticket_fn)(
    void *context, uint32_t ticket_handle);
typedef fntech2_online_result_t (FNTECH2_ONLINE_CALL *fntech2_online_get_platform_fn)(
    void *context, fntech2_platform_status_t *out_status);

typedef struct fntech2_online_host_s {
    uint32_t size;
    uint32_t abi_version;
    void *context;
    fntech2_online_log_fn log;
    fntech2_online_event_fn emit_event;
    fntech2_online_ms_fn milliseconds;
    fntech2_online_req_ticket_fn request_platform_auth_ticket;
    fntech2_online_cancel_ticket_fn cancel_platform_auth_ticket;
    fntech2_online_get_platform_fn get_platform_status;
} fntech2_online_host_t;

/*
 * Slot 1 provider table (platform / storefront bridge).
 */
typedef struct fntech2_platform_provider_s {
    uint32_t size;
    uint32_t abi_version;
    fntech2_online_provider_info_t info;

    /* Base lifecycle (required for every valid provider). */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *startup)(
        const fntech2_online_host_t *host,
        const fntech2_online_startup_t *startup);
    void (FNTECH2_ONLINE_CALL *shutdown)(void);
    void (FNTECH2_ONLINE_CALL *run_callbacks)(void);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_status)(
        fntech2_platform_status_t *out_status);

    /* FNTECH2_PLATFORM_CAP_IDENTITY */
    fntech2_online_bool_t (FNTECH2_ONLINE_CALL *is_subscribed_app)(
        uint32_t app_id);

    /* FNTECH2_PLATFORM_CAP_ACHIEVEMENTS */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *unlock_achievement)(
        const char *achievement_id);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_achievement)(
        const char *achievement_id, fntech2_online_bool_t *out_unlocked,
        uint32_t *out_unlock_time);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *clear_achievement)(
        const char *achievement_id);

    /* FNTECH2_PLATFORM_CAP_STATS (also uses store_stats) */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_stat_i32)(
        const char *name, int32_t *out_value);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *set_stat_i32)(
        const char *name, int32_t value);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_stat_f32)(
        const char *name, float *out_value);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *set_stat_f32)(
        const char *name, float value);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *store_stats)(void);

    /* FNTECH2_PLATFORM_CAP_RICH_PRESENCE */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *set_rich_presence)(
        const char *key, const char *value);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *clear_rich_presence)(void);

    /* FNTECH2_PLATFORM_CAP_OVERLAY */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *open_overlay_url)(
        const char *url);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *open_overlay_dialog)(
        const char *dialog, uint64_t subject_id);

    /* FNTECH2_PLATFORM_CAP_FRIENDS */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_friends)(
        fntech2_platform_friend_t *friends, uint32_t capacity,
        uint32_t *out_count);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *invite_friend)(
        uint64_t account_id, const char *connect_string);

    /* FNTECH2_PLATFORM_CAP_AVATARS */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_avatar_rgba)(
        uint64_t account_id, uint32_t avatar_size,
        void *rgba, uint32_t rgba_capacity,
        uint32_t *out_width, uint32_t *out_height, uint32_t *out_required_size);

    /* FNTECH2_PLATFORM_CAP_AUTH_TICKET */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_auth_ticket)(
        const char *audience, void *ticket_buf, uint32_t ticket_capacity,
        uint32_t *out_ticket_size, uint32_t *out_ticket_handle);
    void (FNTECH2_ONLINE_CALL *cancel_auth_ticket)(uint32_t ticket_handle);

    /* FNTECH2_PLATFORM_CAP_CLOUD_STORAGE */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *cloud_write)(
        const char *relative_name, const void *data, uint32_t data_size);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *cloud_read)(
        const char *relative_name, void *buf, uint32_t capacity,
        uint32_t *out_size);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *cloud_delete)(
        const char *relative_name);
} fntech2_platform_provider_t;

/*
 * Slot 2 provider table (crossplay / lobbies / relay / voice / match report).
 */
typedef struct fntech2_online_provider_s {
    uint32_t size;
    uint32_t abi_version;
    fntech2_online_provider_info_t info;

    /* Base lifecycle (required for every valid provider). */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *startup)(
        const fntech2_online_host_t *host,
        const fntech2_online_startup_t *startup);
    void (FNTECH2_ONLINE_CALL *shutdown)(void);
    void (FNTECH2_ONLINE_CALL *run_callbacks)(void);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_status)(
        fntech2_online_status_t *out_status);

    /* FNTECH2_ONLINE_CAP_SESSION_AUTH */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *sign_in)(void);
    void (FNTECH2_ONLINE_CALL *sign_out)(void);

    /* FNTECH2_ONLINE_CAP_LOBBY_SEARCH */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *search_lobbies)(
        const fntech2_online_lobby_filter_t *filter);
    void (FNTECH2_ONLINE_CALL *cancel_lobby_search)(void);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_lobby_search_results)(
        fntech2_online_lobby_info_t *out_lobbies, uint32_t capacity,
        uint32_t *out_count);

    /* FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *create_lobby)(
        const fntech2_online_lobby_create_t *config);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *join_lobby_by_id)(
        const char *lobby_id);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *join_lobby_by_code)(
        const char *room_code);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *leave_lobby)(void);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *update_lobby_properties)(
        const fntech2_online_kv_t *props, uint32_t prop_count);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *kick_lobby_member)(
        uint64_t peer_id);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_active_lobby)(
        fntech2_online_lobby_info_t *out_info,
        fntech2_online_lobby_member_t *out_members, uint32_t member_capacity,
        uint32_t *out_member_count);

    /* FNTECH2_ONLINE_CAP_RELAY_TRANSPORT */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *send_packet)(
        uint64_t peer_id, uint32_t channel, fntech2_online_bool_t reliable,
        const void *data, uint32_t data_size);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *poll_packet)(
        uint64_t *out_peer_id, uint32_t *out_channel,
        void *buf, uint32_t capacity, uint32_t *out_size);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *close_peer)(
        uint64_t peer_id);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_peer_identity)(
        uint64_t peer_id, fntech2_online_lobby_member_t *out_member);

    /* FNTECH2_ONLINE_CAP_TEXT_CHAT */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *send_chat)(
        const char *message, fntech2_online_bool_t is_team);

    /* FNTECH2_ONLINE_CAP_VOICE */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *set_voice_transmit)(
        fntech2_online_bool_t transmitting);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *set_peer_muted)(
        uint64_t peer_id, fntech2_online_bool_t muted);

    /* FNTECH2_ONLINE_CAP_MATCH_REPORT */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *report_match_details)(
        fntech2_online_bool_t is_end, const void *payload, uint32_t payload_size);

    /* FNTECH2_ONLINE_CAP_ADDONS */
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *query_addons)(void);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *get_addon_results)(
        fntech2_online_addon_t *out_addons, uint32_t capacity,
        uint32_t *out_count);
    fntech2_online_result_t (FNTECH2_ONLINE_CALL *download_addon)(
        uint64_t addon_id);
} fntech2_online_provider_t;

typedef const fntech2_platform_provider_t *(FNTECH2_ONLINE_CALL *fntech2_platform_get_provider_fn)(
    uint32_t requested_abi_version);
typedef const fntech2_online_provider_t *(FNTECH2_ONLINE_CALL *fntech2_online_get_provider_fn)(
    uint32_t requested_abi_version);

FNTECH2_ONLINE_EXPORT const fntech2_platform_provider_t *FNTECH2_ONLINE_CALL
FnTech2Platform_GetProvider(uint32_t requested_abi_version);

FNTECH2_ONLINE_EXPORT const fntech2_online_provider_t *FNTECH2_ONLINE_CALL
FnTech2Online_GetProvider(uint32_t requested_abi_version);

#ifdef __cplusplus
}
#endif

#endif /* FNTECH2_ONLINE_PROVIDER_API_H */
