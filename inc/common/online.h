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

#ifndef FNTECH2_COMMON_ONLINE_H
#define FNTECH2_COMMON_ONLINE_H

#include "common/online_provider_api.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*fntech2_online_event_observer_fn)(
    const fntech2_online_event_t *event, void *user_data);

/* Engine lifecycle (safe no-op on non-rerelease profiles or when libs are absent). */
void Online_Init(void);
void Online_Frame(void);
void Online_Shutdown(void);

/* Profile eligibility helper (true only for q1re and q2re). */
bool Online_ProfileSupportsServices(void);

/* Runtime capability queries (always false/0 when corresponding bridge is absent). */
bool Online_PlatformLoaded(void);
bool Online_ServiceLoaded(void);
uint64_t Online_PlatformCapabilities(void);
uint64_t Online_ServiceCapabilities(void);
bool Online_HasPlatformCapability(uint64_t cap_mask);
bool Online_HasServiceCapability(uint64_t cap_mask);
bool Online_HasRelayTransport(void);

/* Status snapshots (returns UNAVAILABLE without synthesizing state when absent). */
fntech2_online_result_t Online_GetPlatformProviderInfo(fntech2_online_provider_info_t *out_info);
fntech2_online_result_t Online_GetServiceProviderInfo(fntech2_online_provider_info_t *out_info);
fntech2_online_result_t Online_GetPlatformStatus(fntech2_platform_status_t *out_status);
fntech2_online_result_t Online_GetServiceStatus(fntech2_online_status_t *out_status);

/* Event observer registration (main-thread dispatch during Online_Frame). */
bool Online_AddEventObserver(fntech2_online_event_observer_fn fn, void *user_data);
void Online_RemoveEventObserver(fntech2_online_event_observer_fn fn, void *user_data);

/* Platform actions (quietly return UNAVAILABLE/false when absent). */
bool Online_IsSubscribedApp(uint32_t app_id);
fntech2_online_result_t Online_UnlockAchievement(const char *achievement_id);
fntech2_online_result_t Online_GetAchievement(
    const char *achievement_id, bool *out_unlocked, uint32_t *out_unlock_time);
fntech2_online_result_t Online_ClearAchievement(const char *achievement_id);
fntech2_online_result_t Online_GetStatI32(const char *name, int32_t *out_value);
fntech2_online_result_t Online_SetStatI32(const char *name, int32_t value);
fntech2_online_result_t Online_GetStatF32(const char *name, float *out_value);
fntech2_online_result_t Online_SetStatF32(const char *name, float value);
fntech2_online_result_t Online_StoreStats(void);
fntech2_online_result_t Online_SetRichPresence(const char *key, const char *value);
fntech2_online_result_t Online_ClearRichPresence(void);
fntech2_online_result_t Online_UpdateSessionPresence(
    const char *map_name, const char *gametype,
    int current_players, int max_players, const char *connect_addr);
fntech2_online_result_t Online_OpenOverlayUrl(const char *url);
fntech2_online_result_t Online_OpenOverlayDialog(const char *dialog, uint64_t subject_id);
fntech2_online_result_t Online_GetFriends(
    fntech2_platform_friend_t *friends, uint32_t capacity, uint32_t *out_count);
fntech2_online_result_t Online_InviteFriend(uint64_t account_id, const char *connect_string);
fntech2_online_result_t Online_GetAvatarRgba(
    uint64_t account_id, uint32_t avatar_size,
    void *rgba, uint32_t rgba_capacity,
    uint32_t *out_width, uint32_t *out_height, uint32_t *out_required_size);
fntech2_online_result_t Online_RequestPlatformAuthTicket(
    const char *audience, void *ticket_buf, uint32_t ticket_capacity,
    uint32_t *out_ticket_size, uint32_t *out_ticket_handle);
void Online_CancelPlatformAuthTicket(uint32_t ticket_handle);
fntech2_online_result_t Online_CloudWrite(
    const char *relative_name, const void *data, uint32_t data_size);
fntech2_online_result_t Online_CloudRead(
    const char *relative_name, void *buf, uint32_t capacity, uint32_t *out_size);
fntech2_online_result_t Online_CloudDelete(const char *relative_name);

/* Crossplay / lobby / chat / voice / match-report / add-on actions (quietly UNAVAILABLE when absent). */
fntech2_online_result_t Online_SignIn(void);
void Online_SignOut(void);
fntech2_online_result_t Online_SearchLobbies(const fntech2_online_lobby_filter_t *filter);
void Online_CancelLobbySearch(void);
fntech2_online_result_t Online_GetLobbySearchResults(
    fntech2_online_lobby_info_t *out_lobbies, uint32_t capacity, uint32_t *out_count);
fntech2_online_result_t Online_CreateLobby(const fntech2_online_lobby_create_t *config);
fntech2_online_result_t Online_JoinLobbyById(const char *lobby_id);
fntech2_online_result_t Online_JoinLobbyByCode(const char *room_code);
fntech2_online_result_t Online_LeaveLobby(void);
fntech2_online_result_t Online_UpdateLobbyProperties(
    const fntech2_online_kv_t *props, uint32_t prop_count);
fntech2_online_result_t Online_SyncHostedLobbyMetadata(
    const char *map_name, const char *gametype, const char *mod_dir,
    int current_players, int max_players);
fntech2_online_result_t Online_KickLobbyMember(uint64_t peer_id);
fntech2_online_result_t Online_GetActiveLobby(
    fntech2_online_lobby_info_t *out_info,
    fntech2_online_lobby_member_t *out_members, uint32_t member_capacity,
    uint32_t *out_member_count);
fntech2_online_result_t Online_SendLobbyChat(const char *message, bool is_team);
fntech2_online_result_t Online_SetVoiceTransmit(bool transmitting);
bool Online_IsVoiceTransmitting(void);
fntech2_online_result_t Online_SetPeerMuted(uint64_t peer_id, bool muted);
fntech2_online_result_t Online_ReportMatchDetails(
    bool is_end, const void *payload, uint32_t payload_size);
fntech2_online_result_t Online_QueryAddons(void);
fntech2_online_result_t Online_GetAddonResults(
    fntech2_online_addon_t *out_addons, uint32_t capacity, uint32_t *out_count);
fntech2_online_result_t Online_DownloadAddon(uint64_t addon_id);

/* Virtual relay packet transport (used by NA_RELAY in net.c and Q1_NET in q1_net.c). */
fntech2_online_result_t Online_SendRelayPacket(
    uint64_t peer_id, uint32_t channel, bool reliable,
    const void *data, uint32_t data_size);
fntech2_online_result_t Online_PollRelayPacket(
    uint64_t *out_peer_id, uint32_t *out_channel,
    void *buf, uint32_t capacity, uint32_t *out_size);
fntech2_online_result_t Online_CloseRelayPeer(uint64_t peer_id);
fntech2_online_result_t Online_GetRelayPeerIdentity(
    uint64_t peer_id, fntech2_online_lobby_member_t *out_member);

/* Optional fail-silent local-IPC Discord Rich Presence (cl_discord_rpc 0 default; #105).
 * Pure open named-pipe / Unix-socket IPC with zero third-party or proprietary SDKs. */
size_t Online_DiscordFormatActivityJson(int pid,
                                        const char *details,
                                        const char *state,
                                        int64_t start_ts,
                                        uint32_t nonce,
                                        char *out,
                                        size_t out_sz);
size_t Online_DiscordBuildIpcFrame(uint32_t opcode,
                                   const char *json_payload,
                                   uint8_t *out_buf,
                                   size_t out_cap);
void Online_DiscordSetPresence(const char *details,
                               const char *state,
                               int players,
                               int max_players);
void Online_DiscordFrame(void);
void Online_DiscordShutdown(void);

/* Test-only explicit startup hook so unit tests can load synthetic fake providers directly. */
#ifdef FNTECH2_ONLINE_TEST_ONLY
bool Online_TestInitWithPaths(
    const char *profile_key,
    uint32_t title_id,
    uint32_t steam_app_id,
    uint32_t roles,
    const char *retail_path,
    const char *write_dir,
    const char *platform_lib_path,
    const char *online_lib_path);
bool Online_TestValidateLibraryPath(const char *path, bool allow_absolute);
#endif

#ifdef __cplusplus
}
#endif

#endif /* FNTECH2_COMMON_ONLINE_H */
