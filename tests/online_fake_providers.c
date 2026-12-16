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

/*
 * Synthetic unit-test providers compiled into uninstalled test shared modules
 * (`install: false`). Contains zero proprietary SDK headers, binaries, or
 * credentials. Exercises real OS dynamic library loading, ABI negotiation,
 * capability stripping, cross-slot auth-ticket brokerage, and relay loopback.
 */

#define FNTECH2_ONLINE_PROVIDER_EXPORTS 1
#include "common/online_provider_api.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#if defined(__GNUC__) || defined(__clang__)
__attribute__((unused))
#endif
static void t_strlcpy(char *dst, const char *src, size_t cap)
{
    if (!dst || cap == 0u) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0u;
    while (i + 1u < cap && src[i] != '\0') {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* =========================================================================
 * KIND 1: Valid synthetic Platform provider
 * ========================================================================= */
#if FNTECH2_TEST_PROVIDER_KIND == 1

static fntech2_online_host_t g_host;
static fntech2_online_startup_t g_startup;
static bool g_started;
static char g_last_ach[FNTECH2_ONLINE_NAME_CAPACITY];
static char g_last_rp_status[FNTECH2_ONLINE_TEXT_CAPACITY];
static int32_t g_stat_i32;
static float g_stat_f32;
static uint32_t g_active_ticket;
static uint32_t g_store_calls;

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_startup(
    const fntech2_online_host_t *host, const fntech2_online_startup_t *startup)
{
    if (!host || !startup || startup->abi_version != FNTECH2_ONLINE_ABI_VERSION) {
        return FNTECH2_ONLINE_RESULT_ABI_MISMATCH;
    }
    g_host = *host;
    g_startup = *startup;
    g_started = true;
    g_last_ach[0] = '\0';
    g_last_rp_status[0] = '\0';
    g_stat_i32 = 0;
    g_stat_f32 = 0.0f;
    g_active_ticket = 0u;
    g_store_calls = 0u;

    if (g_host.emit_event) {
        fntech2_online_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.size = sizeof(ev);
        ev.type = FNTECH2_ONLINE_EVENT_PLATFORM_READY;
        ev.result = FNTECH2_ONLINE_RESULT_OK;
        ev.value = startup->steam_app_id;
        t_strlcpy(ev.text, startup->profile_key, sizeof(ev.text));
        g_host.emit_event(g_host.context, &ev);
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static void FNTECH2_ONLINE_CALL tp_shutdown(void)
{
    g_started = false;
    g_active_ticket = 0u;
}

static void FNTECH2_ONLINE_CALL tp_run_callbacks(void)
{
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_get_status(
    fntech2_platform_status_t *out)
{
    if (!g_started || !out) return FNTECH2_ONLINE_RESULT_NOT_INITIALIZED;
    memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
    out->initialized_roles = g_startup.roles;
    out->capabilities =
        FNTECH2_PLATFORM_CAP_CLIENT |
        FNTECH2_PLATFORM_CAP_IDENTITY |
        FNTECH2_PLATFORM_CAP_ACHIEVEMENTS |
        FNTECH2_PLATFORM_CAP_STATS |
        FNTECH2_PLATFORM_CAP_RICH_PRESENCE |
        FNTECH2_PLATFORM_CAP_OVERLAY |
        FNTECH2_PLATFORM_CAP_FRIENDS |
        FNTECH2_PLATFORM_CAP_AVATARS |
        FNTECH2_PLATFORM_CAP_AUTH_TICKET |
        FNTECH2_PLATFORM_CAP_CLOUD_STORAGE;
    out->account_id = 76561198000000042ull;
    out->logged_on = 1u;
    t_strlcpy(out->persona_name, "TestRanger", sizeof(out->persona_name));
    t_strlcpy(out->social_id, "PLATFORM-76561198000000042", sizeof(out->social_id));
    t_strlcpy(out->country, "US", sizeof(out->country));
    snprintf(out->detail, sizeof(out->detail), "ach=%.120s;rp=%.120s;stores=%u;title=%u;app=%u",
             g_last_ach, g_last_rp_status, g_store_calls,
             g_startup.title_id, g_startup.steam_app_id);
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_bool_t FNTECH2_ONLINE_CALL tp_is_subscribed(uint32_t app_id)
{
    return (g_started && app_id == g_startup.steam_app_id) ? 1u : 0u;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_unlock_ach(const char *id)
{
    if (!g_started || !id || !id[0]) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    t_strlcpy(g_last_ach, id, sizeof(g_last_ach));
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_get_ach(
    const char *id, fntech2_online_bool_t *unlocked, uint32_t *unlock_time)
{
    if (!g_started || !id || !unlocked) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    *unlocked = (strcmp(g_last_ach, id) == 0) ? 1u : 0u;
    if (unlock_time) *unlock_time = *unlocked ? 1700000000u : 0u;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_clear_ach(const char *id)
{
    if (!g_started || !id) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    if (strcmp(g_last_ach, id) == 0) g_last_ach[0] = '\0';
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_get_i32(const char *n, int32_t *v)
{
    (void)n;
    if (!v) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    *v = g_stat_i32;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_set_i32(const char *n, int32_t v)
{
    (void)n;
    g_stat_i32 = v;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_get_f32(const char *n, float *v)
{
    (void)n;
    if (!v) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    *v = g_stat_f32;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_set_f32(const char *n, float v)
{
    (void)n;
    g_stat_f32 = v;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_store_stats(void)
{
    g_store_calls++;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_set_rp(const char *k, const char *v)
{
    if (!k) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    if (strcmp(k, "status") == 0) {
        t_strlcpy(g_last_rp_status, v ? v : "", sizeof(g_last_rp_status));
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_clear_rp(void)
{
    g_last_rp_status[0] = '\0';
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_overlay_url(const char *u)
{
    return (u && u[0]) ? FNTECH2_ONLINE_RESULT_OK : FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_overlay_dialog(const char *d, uint64_t id)
{
    (void)id;
    return (d && d[0]) ? FNTECH2_ONLINE_RESULT_OK : FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_get_friends(
    fntech2_platform_friend_t *friends, uint32_t cap, uint32_t *out_count)
{
    if (!out_count) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    *out_count = 2u;
    if (friends && cap >= 1u) {
        memset(&friends[0], 0, sizeof(friends[0]));
        friends[0].size = sizeof(friends[0]);
        friends[0].account_id = 76561198000000099ull;
        friends[0].app_id = g_startup.steam_app_id;
        friends[0].persona_state = 1;
        t_strlcpy(friends[0].persona_name, "Bitterman", sizeof(friends[0].persona_name));
        t_strlcpy(friends[0].social_id, "PLATFORM-76561198000000099", sizeof(friends[0].social_id));
        t_strlcpy(friends[0].presence, "Deathmatch - q2dm1 (3/8)", sizeof(friends[0].presence));
        t_strlcpy(friends[0].connect_string, "+connect_lobby LOBBY-TEST-01", sizeof(friends[0].connect_string));
    }
    if (friends && cap >= 2u) {
        memset(&friends[1], 0, sizeof(friends[1]));
        friends[1].size = sizeof(friends[1]);
        friends[1].account_id = 76561198000000105ull;
        friends[1].app_id = 0u;
        friends[1].persona_state = 1;
        t_strlcpy(friends[1].persona_name, "Ranger96", sizeof(friends[1].persona_name));
        t_strlcpy(friends[1].social_id, "PLATFORM-76561198000000105", sizeof(friends[1].social_id));
        t_strlcpy(friends[1].presence, "Online", sizeof(friends[1].presence));
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_invite(uint64_t id, const char *c)
{
    (void)c;
    return id ? FNTECH2_ONLINE_RESULT_OK : FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_avatar(
    uint64_t id, uint32_t sz, void *rgba, uint32_t cap,
    uint32_t *w, uint32_t *h, uint32_t *req)
{
    (void)id; (void)sz;
    if (w) *w = 2u;
    if (h) *h = 2u;
    if (req) *req = 16u;
    if (!rgba || cap < 16u) return FNTECH2_ONLINE_RESULT_BUFFER_TOO_SMALL;
    memset(rgba, 0xCC, 16u);
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_get_ticket(
    const char *audience, void *buf, uint32_t cap, uint32_t *out_sz, uint32_t *out_handle)
{
    const char *aud = (audience && audience[0]) ? audience : "default";
    char tok[128];
    int n = snprintf(tok, sizeof(tok), "SYNTH_TICKET_%u_%s", g_startup.steam_app_id, aud);
    if (n <= 0 || (uint32_t)n >= cap) return FNTECH2_ONLINE_RESULT_BUFFER_TOO_SMALL;
    memcpy(buf, tok, (size_t)n);
    *out_sz = (uint32_t)n;
    g_active_ticket = 77u;
    *out_handle = g_active_ticket;
    return FNTECH2_ONLINE_RESULT_OK;
}

static void FNTECH2_ONLINE_CALL tp_cancel_ticket(uint32_t handle)
{
    if (handle == g_active_ticket) g_active_ticket = 0u;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_cloud_write(const char *n, const void *d, uint32_t s)
{
    (void)n; (void)d; (void)s;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_cloud_read(const char *n, void *b, uint32_t c, uint32_t *s)
{
    (void)n; (void)b; (void)c;
    if (s) *s = 0u;
    return FNTECH2_ONLINE_RESULT_NO_DATA;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL tp_cloud_delete(const char *n)
{
    (void)n;
    return FNTECH2_ONLINE_RESULT_OK;
}

static const fntech2_platform_provider_t g_platform_provider = {
    .size = sizeof(fntech2_platform_provider_t),
    .abi_version = FNTECH2_ONLINE_ABI_VERSION,
    .info = {
        .size = sizeof(fntech2_online_provider_info_t),
        .abi_version = FNTECH2_ONLINE_ABI_VERSION,
        .capabilities =
            FNTECH2_PLATFORM_CAP_CLIENT |
            FNTECH2_PLATFORM_CAP_IDENTITY |
            FNTECH2_PLATFORM_CAP_ACHIEVEMENTS |
            FNTECH2_PLATFORM_CAP_STATS |
            FNTECH2_PLATFORM_CAP_RICH_PRESENCE |
            FNTECH2_PLATFORM_CAP_OVERLAY |
            FNTECH2_PLATFORM_CAP_FRIENDS |
            FNTECH2_PLATFORM_CAP_AVATARS |
            FNTECH2_PLATFORM_CAP_AUTH_TICKET |
            FNTECH2_PLATFORM_CAP_CLOUD_STORAGE,
        .name = "synthetic-platform-test",
        .version = "1.0.0"
    },
    .startup = tp_startup,
    .shutdown = tp_shutdown,
    .run_callbacks = tp_run_callbacks,
    .get_status = tp_get_status,
    .is_subscribed_app = tp_is_subscribed,
    .unlock_achievement = tp_unlock_ach,
    .get_achievement = tp_get_ach,
    .clear_achievement = tp_clear_ach,
    .get_stat_i32 = tp_get_i32,
    .set_stat_i32 = tp_set_i32,
    .get_stat_f32 = tp_get_f32,
    .set_stat_f32 = tp_set_f32,
    .store_stats = tp_store_stats,
    .set_rich_presence = tp_set_rp,
    .clear_rich_presence = tp_clear_rp,
    .open_overlay_url = tp_overlay_url,
    .open_overlay_dialog = tp_overlay_dialog,
    .get_friends = tp_get_friends,
    .invite_friend = tp_invite,
    .get_avatar_rgba = tp_avatar,
    .get_auth_ticket = tp_get_ticket,
    .cancel_auth_ticket = tp_cancel_ticket,
    .cloud_write = tp_cloud_write,
    .cloud_read = tp_cloud_read,
    .cloud_delete = tp_cloud_delete
};

FNTECH2_ONLINE_EXPORT const fntech2_platform_provider_t *FNTECH2_ONLINE_CALL
FnTech2Platform_GetProvider(uint32_t requested_abi_version)
{
    if (requested_abi_version != FNTECH2_ONLINE_ABI_VERSION) return NULL;
    return &g_platform_provider;
}

/* =========================================================================
 * KIND 2: Valid synthetic Online / Crossplay / Relay provider
 * ========================================================================= */
#elif FNTECH2_TEST_PROVIDER_KIND == 2

#define TEST_RELAY_QUEUE_CAP 16u

typedef struct {
    uint64_t peer_id;
    uint32_t channel;
    uint32_t size;
    uint8_t data[FNTECH2_ONLINE_MAX_RELAY_PACKET];
} test_relay_pkt_t;

static fntech2_online_host_t g_host;
static fntech2_online_startup_t g_startup;
static bool g_started;
static bool g_signed_in;
static bool g_in_lobby;
static uint32_t g_ticket_handle;
static char g_ticket_copy[128];
static char g_last_chat[FNTECH2_ONLINE_TEXT_CAPACITY];
static uint32_t g_match_reports;
static uint32_t g_last_match_bytes;
static fntech2_online_lobby_info_t g_active_lobby;
static test_relay_pkt_t g_relay_q[TEST_RELAY_QUEUE_CAP];
static uint32_t g_relay_head;
static uint32_t g_relay_count;

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_startup(
    const fntech2_online_host_t *host, const fntech2_online_startup_t *startup)
{
    if (!host || !startup || startup->abi_version != FNTECH2_ONLINE_ABI_VERSION) {
        return FNTECH2_ONLINE_RESULT_ABI_MISMATCH;
    }
    g_host = *host;
    g_startup = *startup;
    g_started = true;
    g_signed_in = false;
    g_in_lobby = false;
    g_ticket_handle = 0u;
    g_ticket_copy[0] = '\0';
    g_last_chat[0] = '\0';
    g_match_reports = 0u;
    g_last_match_bytes = 0u;
    g_relay_head = 0u;
    g_relay_count = 0u;
    memset(&g_active_lobby, 0, sizeof(g_active_lobby));
    return FNTECH2_ONLINE_RESULT_OK;
}

static void FNTECH2_ONLINE_CALL to_shutdown(void)
{
    if (g_ticket_handle && g_host.cancel_platform_auth_ticket) {
        g_host.cancel_platform_auth_ticket(g_host.context, g_ticket_handle);
        g_ticket_handle = 0u;
    }
    g_started = false;
    g_signed_in = false;
    g_in_lobby = false;
    g_relay_count = 0u;
}

static void FNTECH2_ONLINE_CALL to_run_callbacks(void)
{
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_get_status(
    fntech2_online_status_t *out)
{
    if (!g_started || !out) return FNTECH2_ONLINE_RESULT_NOT_INITIALIZED;
    memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
    out->initialized_roles = g_startup.roles;
    out->capabilities =
        FNTECH2_ONLINE_CAP_SESSION_AUTH |
        FNTECH2_ONLINE_CAP_LOBBY_SEARCH |
        FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN |
        FNTECH2_ONLINE_CAP_RELAY_TRANSPORT |
        FNTECH2_ONLINE_CAP_TEXT_CHAT |
        FNTECH2_ONLINE_CAP_VOICE |
        FNTECH2_ONLINE_CAP_MATCH_REPORT |
        FNTECH2_ONLINE_CAP_ADDONS;
    out->signed_in = g_signed_in ? 1u : 0u;
    out->crossplay_enabled = 1u;
    out->in_lobby = g_in_lobby ? 1u : 0u;
    out->is_lobby_host = g_in_lobby ? 1u : 0u;
    out->local_peer_id = 0x1001ull;
    if (g_signed_in) {
        t_strlcpy(out->social_id, "ONLINE-SOCIAL-777", sizeof(out->social_id));
        t_strlcpy(out->entity_id, "ENTITY-777", sizeof(out->entity_id));
        t_strlcpy(out->display_name, "TestRanger", sizeof(out->display_name));
        t_strlcpy(out->platform_tag, "PC", sizeof(out->platform_tag));
    }
    if (g_in_lobby) {
        t_strlcpy(out->active_lobby_id, g_active_lobby.lobby_id, sizeof(out->active_lobby_id));
        t_strlcpy(out->active_room_code, g_active_lobby.room_code, sizeof(out->active_room_code));
    }
    snprintf(out->detail, sizeof(out->detail), "ticket=%.120s;chat=%.120s;reports=%u;bytes=%u",
             g_ticket_copy, g_last_chat, g_match_reports, g_last_match_bytes);
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_sign_in(void)
{
    if (!g_started) return FNTECH2_ONLINE_RESULT_NOT_INITIALIZED;
    /* Broker platform auth ticket through host callback! */
    if (!g_host.request_platform_auth_ticket) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
    uint8_t buf[256];
    uint32_t sz = 0u, handle = 0u;
    fntech2_online_result_t rc = g_host.request_platform_auth_ticket(
        g_host.context, "crossplay", buf, sizeof(buf) - 1u, &sz, &handle);
    if (rc != FNTECH2_ONLINE_RESULT_OK || sz == 0u) {
        return rc;
    }
    buf[sz] = '\0';
    t_strlcpy(g_ticket_copy, (const char *)buf, sizeof(g_ticket_copy));
    g_ticket_handle = handle;
    g_signed_in = true;

    if (g_host.emit_event) {
        fntech2_online_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.size = sizeof(ev);
        ev.type = FNTECH2_ONLINE_EVENT_SESSION_SIGNED_IN;
        ev.result = FNTECH2_ONLINE_RESULT_OK;
        t_strlcpy(ev.text, "ONLINE-SOCIAL-777", sizeof(ev.text));
        g_host.emit_event(g_host.context, &ev);
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static void FNTECH2_ONLINE_CALL to_sign_out(void)
{
    g_signed_in = false;
    g_in_lobby = false;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_search_lobbies(
    const fntech2_online_lobby_filter_t *filter)
{
    (void)filter;
    if (!g_started) return FNTECH2_ONLINE_RESULT_NOT_INITIALIZED;
    if (g_host.emit_event) {
        fntech2_online_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.size = sizeof(ev);
        ev.type = FNTECH2_ONLINE_EVENT_LOBBY_SEARCH_COMPLETE;
        ev.result = FNTECH2_ONLINE_RESULT_OK;
        ev.value = 1u;
        g_host.emit_event(g_host.context, &ev);
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static void FNTECH2_ONLINE_CALL to_cancel_search(void) {}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_get_search_results(
    fntech2_online_lobby_info_t *out, uint32_t cap, uint32_t *out_count)
{
    if (!out_count) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    *out_count = 1u;
    if (out && cap >= 1u) {
        memset(&out[0], 0, sizeof(out[0]));
        out[0].size = sizeof(out[0]);
        out[0].current_players = 2u;
        out[0].max_players = 8u;
        out[0].protocol_version = g_startup.protocol_version;
        out[0].host_peer_id = 0x1234ull;
        out[0].crossplay = 1u;
        out[0].joinable = 1u;
        t_strlcpy(out[0].lobby_id, "LOBBY-TEST-01", sizeof(out[0].lobby_id));
        t_strlcpy(out[0].room_code, "Q2TEST", sizeof(out[0].room_code));
        t_strlcpy(out[0].server_name, "Synthetic Lobby", sizeof(out[0].server_name));
        t_strlcpy(out[0].map_name, g_startup.title_id == FNTECH2_ONLINE_TITLE_Q1RE ? "dm4" : "q2dm1",
                  sizeof(out[0].map_name));
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_create_lobby(
    const fntech2_online_lobby_create_t *cfg)
{
    if (!g_started || !cfg) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    memset(&g_active_lobby, 0, sizeof(g_active_lobby));
    g_active_lobby.size = sizeof(g_active_lobby);
    g_active_lobby.access = cfg->access;
    g_active_lobby.current_players = 1u;
    g_active_lobby.max_players = cfg->max_players;
    g_active_lobby.protocol_version = cfg->protocol_version;
    g_active_lobby.host_peer_id = 0x1001ull;
    g_active_lobby.crossplay = cfg->allow_crossplay;
    g_active_lobby.joinable = 1u;
    t_strlcpy(g_active_lobby.lobby_id, "LOBBY-CREATED-99", sizeof(g_active_lobby.lobby_id));
    t_strlcpy(g_active_lobby.room_code, "ABCD12", sizeof(g_active_lobby.room_code));
    t_strlcpy(g_active_lobby.server_name, cfg->server_name, sizeof(g_active_lobby.server_name));
    t_strlcpy(g_active_lobby.map_name, cfg->map_name, sizeof(g_active_lobby.map_name));
    g_in_lobby = true;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_join_id(const char *id)
{
    if (!id || !id[0]) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    t_strlcpy(g_active_lobby.lobby_id, id, sizeof(g_active_lobby.lobby_id));
    g_in_lobby = true;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_join_code(const char *code)
{
    if (!code || !code[0]) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    t_strlcpy(g_active_lobby.room_code, code, sizeof(g_active_lobby.room_code));
    g_in_lobby = true;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_leave_lobby(void)
{
    g_in_lobby = false;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_update_props(
    const fntech2_online_kv_t *props, uint32_t count)
{
    (void)props; (void)count;
    return g_in_lobby ? FNTECH2_ONLINE_RESULT_OK : FNTECH2_ONLINE_RESULT_FAILED;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_kick(uint64_t peer_id)
{
    return peer_id ? FNTECH2_ONLINE_RESULT_OK : FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_get_active_lobby(
    fntech2_online_lobby_info_t *info, fntech2_online_lobby_member_t *members,
    uint32_t cap, uint32_t *out_count)
{
    if (!g_in_lobby) return FNTECH2_ONLINE_RESULT_NO_DATA;
    if (info) *info = g_active_lobby;
    if (out_count) *out_count = 1u;
    if (members && cap >= 1u) {
        memset(&members[0], 0, sizeof(members[0]));
        members[0].size = sizeof(members[0]);
        members[0].peer_id = 0x1001ull;
        members[0].lobby_usernum = 0;
        members[0].is_host = 1u;
        members[0].is_local = 1u;
        t_strlcpy(members[0].social_id, "ONLINE-SOCIAL-777", sizeof(members[0].social_id));
        t_strlcpy(members[0].display_name, "TestRanger", sizeof(members[0].display_name));
        t_strlcpy(members[0].platform_tag, "PC", sizeof(members[0].platform_tag));
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_send_pkt(
    uint64_t peer_id, uint32_t ch, fntech2_online_bool_t rel,
    const void *data, uint32_t size)
{
    (void)rel;
    if (!g_started || peer_id == 0ull || !data || size == 0u ||
        size > FNTECH2_ONLINE_MAX_RELAY_PACKET) {
        return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    }
    if (g_relay_count >= TEST_RELAY_QUEUE_CAP) {
        return FNTECH2_ONLINE_RESULT_FAILED;
    }
    uint32_t tail = (g_relay_head + g_relay_count) % TEST_RELAY_QUEUE_CAP;
    g_relay_q[tail].peer_id = peer_id;
    g_relay_q[tail].channel = ch;
    g_relay_q[tail].size = size;
    memcpy(g_relay_q[tail].data, data, size);
    g_relay_count++;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_poll_pkt(
    uint64_t *out_peer, uint32_t *out_ch, void *buf, uint32_t cap, uint32_t *out_sz)
{
    if (!g_started) return FNTECH2_ONLINE_RESULT_NOT_INITIALIZED;
    if (g_relay_count == 0u) return FNTECH2_ONLINE_RESULT_NO_DATA;
    const test_relay_pkt_t *p = &g_relay_q[g_relay_head];
    if (p->size > cap) return FNTECH2_ONLINE_RESULT_BUFFER_TOO_SMALL;
    *out_peer = p->peer_id;
    *out_ch = p->channel;
    *out_sz = p->size;
    memcpy(buf, p->data, p->size);
    g_relay_head = (g_relay_head + 1u) % TEST_RELAY_QUEUE_CAP;
    g_relay_count--;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_close_peer(uint64_t peer_id)
{
    return peer_id ? FNTECH2_ONLINE_RESULT_OK : FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_get_peer_id(
    uint64_t peer_id, fntech2_online_lobby_member_t *out)
{
    if (!out || peer_id == 0ull) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
    out->peer_id = peer_id;
    out->lobby_usernum = (peer_id == 0x1234ull) ? 3 : 1;
    snprintf(out->social_id, sizeof(out->social_id), "TEST-SOCIAL-%llu",
             (unsigned long long)peer_id);
    t_strlcpy(out->display_name, "RemotePeer", sizeof(out->display_name));
    t_strlcpy(out->platform_tag, "PC", sizeof(out->platform_tag));
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_send_chat(
    const char *msg, fntech2_online_bool_t is_team)
{
    (void)is_team;
    if (!msg) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    t_strlcpy(g_last_chat, msg, sizeof(g_last_chat));
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_voice_tx(fntech2_online_bool_t tx)
{
    (void)tx;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_mute(uint64_t peer, fntech2_online_bool_t m)
{
    (void)peer; (void)m;
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_report_match(
    fntech2_online_bool_t is_end, const void *payload, uint32_t sz)
{
    (void)is_end; (void)payload;
    g_match_reports++;
    g_last_match_bytes = sz;
    return FNTECH2_ONLINE_RESULT_OK;
}

static bool g_addon_downloaded;

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_query_addons(void)
{
    if (!g_started) return FNTECH2_ONLINE_RESULT_NOT_INITIALIZED;
    if (g_host.emit_event) {
        fntech2_online_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.size = sizeof(ev);
        ev.type = FNTECH2_ONLINE_EVENT_ADDON_LIST_COMPLETE;
        ev.result = FNTECH2_ONLINE_RESULT_OK;
        ev.value = 2u;
        g_host.emit_event(g_host.context, &ev);
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_get_addons(
    fntech2_online_addon_t *out, uint32_t cap, uint32_t *cnt)
{
    if (!cnt) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    *cnt = 2u;
    if (out && cap >= 1u) {
        memset(&out[0], 0, sizeof(out[0]));
        out[0].size = sizeof(out[0]);
        out[0].addon_id = 1001ull;
        out[0].size_bytes = 28ull * 1024ull * 1024ull;
        out[0].installed = 1u;
        t_strlcpy(out[0].slug, g_startup.title_id == FNTECH2_ONLINE_TITLE_Q1RE ? "honey" : "ctf_pack", sizeof(out[0].slug));
        t_strlcpy(out[0].title, g_startup.title_id == FNTECH2_ONLINE_TITLE_Q1RE ? "Honey" : "Threewave CTF Pack", sizeof(out[0].title));
        t_strlcpy(out[0].version, "1.2", sizeof(out[0].version));
    }
    if (out && cap >= 2u) {
        memset(&out[1], 0, sizeof(out[1]));
        out[1].size = sizeof(out[1]);
        out[1].addon_id = 1002ull;
        out[1].size_bytes = 64ull * 1024ull * 1024ull;
        out[1].installed = g_addon_downloaded ? 1u : 0u;
        t_strlcpy(out[1].slug, g_startup.title_id == FNTECH2_ONLINE_TITLE_Q1RE ? "copper" : "arena_pack", sizeof(out[1].slug));
        t_strlcpy(out[1].title, g_startup.title_id == FNTECH2_ONLINE_TITLE_Q1RE ? "Copper: Underdark Overbright" : "Stroggos Arena Expansion", sizeof(out[1].title));
        t_strlcpy(out[1].version, "1.4", sizeof(out[1].version));
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static fntech2_online_result_t FNTECH2_ONLINE_CALL to_dl_addon(uint64_t id)
{
    if (!g_started || id == 0ull) return FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT;
    if (id == 1002ull) g_addon_downloaded = true;
    if (g_host.emit_event) {
        fntech2_online_event_t ev;
        memset(&ev, 0, sizeof(ev));
        ev.size = sizeof(ev);
        ev.type = FNTECH2_ONLINE_EVENT_ADDON_DOWNLOAD_COMPLETE;
        ev.result = FNTECH2_ONLINE_RESULT_OK;
        ev.subject_id = id;
        g_host.emit_event(g_host.context, &ev);
    }
    return FNTECH2_ONLINE_RESULT_OK;
}

static const fntech2_online_provider_t g_online_provider = {
    .size = sizeof(fntech2_online_provider_t),
    .abi_version = FNTECH2_ONLINE_ABI_VERSION,
    .info = {
        .size = sizeof(fntech2_online_provider_info_t),
        .abi_version = FNTECH2_ONLINE_ABI_VERSION,
        .capabilities =
            FNTECH2_ONLINE_CAP_SESSION_AUTH |
            FNTECH2_ONLINE_CAP_LOBBY_SEARCH |
            FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN |
            FNTECH2_ONLINE_CAP_RELAY_TRANSPORT |
            FNTECH2_ONLINE_CAP_TEXT_CHAT |
            FNTECH2_ONLINE_CAP_VOICE |
            FNTECH2_ONLINE_CAP_MATCH_REPORT |
            FNTECH2_ONLINE_CAP_ADDONS,
        .name = "synthetic-online-test",
        .version = "1.0.0"
    },
    .startup = to_startup,
    .shutdown = to_shutdown,
    .run_callbacks = to_run_callbacks,
    .get_status = to_get_status,
    .sign_in = to_sign_in,
    .sign_out = to_sign_out,
    .search_lobbies = to_search_lobbies,
    .cancel_lobby_search = to_cancel_search,
    .get_lobby_search_results = to_get_search_results,
    .create_lobby = to_create_lobby,
    .join_lobby_by_id = to_join_id,
    .join_lobby_by_code = to_join_code,
    .leave_lobby = to_leave_lobby,
    .update_lobby_properties = to_update_props,
    .kick_lobby_member = to_kick,
    .get_active_lobby = to_get_active_lobby,
    .send_packet = to_send_pkt,
    .poll_packet = to_poll_pkt,
    .close_peer = to_close_peer,
    .get_peer_identity = to_get_peer_id,
    .send_chat = to_send_chat,
    .set_voice_transmit = to_voice_tx,
    .set_peer_muted = to_mute,
    .report_match_details = to_report_match,
    .query_addons = to_query_addons,
    .get_addon_results = to_get_addons,
    .download_addon = to_dl_addon
};

FNTECH2_ONLINE_EXPORT const fntech2_online_provider_t *FNTECH2_ONLINE_CALL
FnTech2Online_GetProvider(uint32_t requested_abi_version)
{
    if (requested_abi_version != FNTECH2_ONLINE_ABI_VERSION) return NULL;
    return &g_online_provider;
}

/* =========================================================================
 * KIND 3: Malformed/partial provider for hardening tests
 *   - Platform slot advertises mismatched ABI version (must be rejected)
 *   - Online slot advertises RELAY_TRANSPORT + SESSION_AUTH but leaves
 *     send_packet == NULL (RELAY_TRANSPORT must be silently masked off!)
 * ========================================================================= */
#elif FNTECH2_TEST_PROVIDER_KIND == 3

static fntech2_online_result_t FNTECH2_ONLINE_CALL bad_startup(
    const fntech2_online_host_t *h, const fntech2_online_startup_t *s)
{
    (void)h; (void)s;
    return FNTECH2_ONLINE_RESULT_OK;
}
static void FNTECH2_ONLINE_CALL bad_shutdown(void) {}
static void FNTECH2_ONLINE_CALL bad_callbacks(void) {}
static fntech2_online_result_t FNTECH2_ONLINE_CALL bad_pstatus(fntech2_platform_status_t *o)
{
    (void)o;
    return FNTECH2_ONLINE_RESULT_OK;
}
static fntech2_online_result_t FNTECH2_ONLINE_CALL bad_ostatus(fntech2_online_status_t *o)
{
    memset(o, 0, sizeof(*o));
    o->size = sizeof(*o);
    o->capabilities = FNTECH2_ONLINE_CAP_SESSION_AUTH | FNTECH2_ONLINE_CAP_RELAY_TRANSPORT;
    return FNTECH2_ONLINE_RESULT_OK;
}
static fntech2_online_result_t FNTECH2_ONLINE_CALL bad_signin(void) { return FNTECH2_ONLINE_RESULT_OK; }
static void FNTECH2_ONLINE_CALL bad_signout(void) {}

static const fntech2_platform_provider_t g_bad_platform = {
    .size = sizeof(fntech2_platform_provider_t),
    .abi_version = 0x00020000u, /* Wrong major ABI version! */
    .info = {
        .size = sizeof(fntech2_online_provider_info_t),
        .abi_version = 0x00020000u,
        .capabilities = FNTECH2_PLATFORM_CAP_CLIENT,
        .name = "bad-abi-platform",
        .version = "2.0.0"
    },
    .startup = bad_startup,
    .shutdown = bad_shutdown,
    .run_callbacks = bad_callbacks,
    .get_status = bad_pstatus
};

static const fntech2_online_provider_t g_partial_online = {
    .size = sizeof(fntech2_online_provider_t),
    .abi_version = FNTECH2_ONLINE_ABI_VERSION,
    .info = {
        .size = sizeof(fntech2_online_provider_info_t),
        .abi_version = FNTECH2_ONLINE_ABI_VERSION,
        .capabilities = FNTECH2_ONLINE_CAP_SESSION_AUTH | FNTECH2_ONLINE_CAP_RELAY_TRANSPORT,
        .name = "partial-caps-online",
        .version = "1.0.0"
    },
    .startup = bad_startup,
    .shutdown = bad_shutdown,
    .run_callbacks = bad_callbacks,
    .get_status = bad_ostatus,
    .sign_in = bad_signin,
    .sign_out = bad_signout,
    /* Deliberately NULL relay pointers despite claiming RELAY_TRANSPORT! */
    .send_packet = NULL,
    .poll_packet = NULL
};

FNTECH2_ONLINE_EXPORT const fntech2_platform_provider_t *FNTECH2_ONLINE_CALL
FnTech2Platform_GetProvider(uint32_t requested_abi_version)
{
    (void)requested_abi_version;
    return &g_bad_platform;
}

FNTECH2_ONLINE_EXPORT const fntech2_online_provider_t *FNTECH2_ONLINE_CALL
FnTech2Online_GetProvider(uint32_t requested_abi_version)
{
    (void)requested_abi_version;
    return &g_partial_online;
}

#endif
