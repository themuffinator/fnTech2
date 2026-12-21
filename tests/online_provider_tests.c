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

#include "common/online.h"
#include "q1/q1_net.h"
#include "q1/q1_online.h"
#include "common/sizebuf.h"
#include "common/zone.h"
#include "system/system.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <time.h>
#endif

/* Minimal standalone stubs needed by q1_net.c and sizebuf.c in unit test harness. */
void *Z_Malloc(size_t size) { return malloc(size ? size : 1u); }
void *Z_Mallocz(size_t size) { return calloc(1u, size ? size : 1u); }
void *Z_Realloc(void *ptr, size_t size) { return realloc(ptr, size ? size : 1u); }
void *Z_TagMalloc(size_t size, memtag_t tag) { (void)tag; return malloc(size ? size : 1u); }
void *Z_TagMallocz(size_t size, memtag_t tag) { (void)tag; return calloc(1u, size ? size : 1u); }
void Z_Free(void *ptr) { free(ptr); }
void Z_Freep(void *ptr) { void **p = (void **)ptr; if (p && *p) { free(*p); *p = NULL; } }
cvar_t *Cvar_FindVar(const char *var_name) { (void)var_name; return NULL; }
cvar_t *Cvar_Get(const char *var_name, const char *value, int flags)
{
    (void)var_name; (void)value; (void)flags;
    return NULL;
}
void Com_LPrintf(print_type_t type, const char *fmt, ...) { (void)type; (void)fmt; }
q_noreturn void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(2);
}
unsigned Sys_Milliseconds(void)
{
#ifdef _WIN32
    return (unsigned)GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned)(ts.tv_sec * 1000u + ts.tv_nsec / 1000000u);
#endif
}
#include "common/game_profile.h"

fntech2_profile_id_t Com_ActiveGameProfileId(void) { return FNTECH2_PROFILE_Q1RE; }
bool Com_GameIsHexen2(void) { return false; }
bool Com_GameIsHexenWorld(void) { return false; }
bool Com_GameIsHexen2Family(void) { return false; }
bool Com_GameIsQW(void) { return false; }
void QW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
void HW_SV_Listen(bool enable, int port) { (void)enable; (void)port; }
void Q1_NET_GetServerInfoCallback(q1_net_server_info_t *out) { if (out) memset(out, 0, sizeof(*out)); }
void Q1_NET_GetPlayerInfoCallback(int p, char *n, size_t nc, int *c, int *f, int *t,
                                  char *a, size_t ac, bool *found)
{
    (void)p; (void)n; (void)nc; (void)c; (void)f; (void)t; (void)a; (void)ac;
    if (found) *found = false;
}

#define CHECK(cond) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
        return 1; \
    } \
} while (0)

static int g_observer_events = 0;
static uint32_t g_last_event_type = 0u;

static void test_observer(const fntech2_online_event_t *ev, void *user)
{
    (void)user;
    g_observer_events++;
    g_last_event_type = ev->type;
}

static int test_path_hardening(void)
{
    CHECK(Online_TestValidateLibraryPath("fntech2_platform64.dll", false));
    CHECK(Online_TestValidateLibraryPath("libfntech2_online.so", false));
    CHECK(!Online_TestValidateLibraryPath("../evil.dll", true));
    CHECK(!Online_TestValidateLibraryPath("sub/evil.dll", true));
    CHECK(!Online_TestValidateLibraryPath("..\\evil.dll", true));
    CHECK(!Online_TestValidateLibraryPath("", true));
    CHECK(!Online_TestValidateLibraryPath("bad\nname.dll", true));
#ifdef _WIN32
    CHECK(Online_TestValidateLibraryPath("C:\\abs\\fntech2_online64.dll", true));
    CHECK(!Online_TestValidateLibraryPath("C:\\abs\\..\\evil.dll", true));
    CHECK(!Online_TestValidateLibraryPath("C:\\abs\\fntech2_online64.dll", false));
#else
    CHECK(Online_TestValidateLibraryPath("/abs/libfntech2_online.so", true));
    CHECK(!Online_TestValidateLibraryPath("/abs/../evil.so", true));
    CHECK(!Online_TestValidateLibraryPath("/abs/libfntech2_online.so", false));
#endif
    return 0;
}

static int test_quiet_absence_and_profile_gating(const char *plat_lib, const char *onl_lib)
{
    /* 1. Missing libraries on q2re -> quietly unavailable, zero fake state */
    CHECK(Online_TestInitWithPaths("q2re", FNTECH2_ONLINE_TITLE_Q2RE, 2320u,
                                   FNTECH2_ONLINE_ROLE_CLIENT | FNTECH2_ONLINE_ROLE_SERVER,
                                   "C:\\fake\\q2re", "C:\\fake\\home",
                                   "nonexistent_platform_lib_999.dll",
                                   "nonexistent_online_lib_999.dll"));
    CHECK(Online_ProfileSupportsServices());
    CHECK(!Online_PlatformLoaded());
    CHECK(!Online_ServiceLoaded());
    CHECK(Online_PlatformCapabilities() == 0ull);
    CHECK(Online_ServiceCapabilities() == 0ull);
    CHECK(!Online_HasRelayTransport());

    fntech2_platform_status_t pst;
    CHECK(Online_GetPlatformStatus(&pst) == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(pst.logged_on == 0u && pst.account_id == 0ull);

    fntech2_online_status_t ost;
    CHECK(Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(ost.signed_in == 0u && ost.social_id[0] == '\0');

    CHECK(Online_UnlockAchievement("ACH_E1M1") == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(Online_SetRichPresence("status", "base1") == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(Online_SignIn() == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(Online_JoinLobbyByCode("ABCD12") == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(Online_SendLobbyChat("hello", false) == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    CHECK(Online_ReportMatchDetails(true, "data", 4u) == FNTECH2_ONLINE_RESULT_UNAVAILABLE);

    uint8_t dummy[16] = { 1, 2, 3, 4 };
    CHECK(Online_SendRelayPacket(0x1234ull, 0u, false, dummy, 4u) == FNTECH2_ONLINE_RESULT_UNAVAILABLE);

    /* Q1_NET relay connect must quietly return NULL when bridge is absent */
    Q1_NET_Init();
    Q1_Online_Init();
    CHECK(Q1_NET_Connect("relay:1234") == NULL);
    CHECK(Q1_Online_NotifyAchievement("Q1_E1M1") == FNTECH2_ONLINE_RESULT_UNAVAILABLE);
    Q1_Online_Shutdown();
    Q1_NET_Shutdown();
    Online_Shutdown();

    /* 2. Classic profiles (q2, q1, q2-test) must NEVER load bridge libs even if supplied */
    CHECK(Online_TestInitWithPaths("q2", FNTECH2_ONLINE_TITLE_UNKNOWN, 2320u,
                                   FNTECH2_ONLINE_ROLE_CLIENT,
                                   "C:\\fake\\q2", "C:\\fake\\home",
                                   plat_lib, onl_lib));
    CHECK(!Online_ProfileSupportsServices());
    CHECK(!Online_PlatformLoaded());
    CHECK(!Online_ServiceLoaded());
    Online_Shutdown();

    CHECK(Online_TestInitWithPaths("q1", FNTECH2_ONLINE_TITLE_UNKNOWN, 2310u,
                                   FNTECH2_ONLINE_ROLE_CLIENT,
                                   "C:\\fake\\q1", "C:\\fake\\home",
                                   plat_lib, onl_lib));
    CHECK(!Online_ProfileSupportsServices());
    CHECK(!Online_PlatformLoaded());
    CHECK(!Online_ServiceLoaded());
    Online_Shutdown();
    return 0;
}

static int test_malformed_abi_and_capability_stripping(const char *bad_lib)
{
    CHECK(Online_TestInitWithPaths("q2re", FNTECH2_ONLINE_TITLE_Q2RE, 2320u,
                                   FNTECH2_ONLINE_ROLE_CLIENT,
                                   "C:\\fake\\q2re", "C:\\fake\\home",
                                   bad_lib, bad_lib));
    /* Platform slot in bad_lib has wrong ABI version -> must be rejected cleanly */
    CHECK(!Online_PlatformLoaded());
    CHECK(Online_PlatformCapabilities() == 0ull);

    /* Online slot in bad_lib has valid ABI + SESSION_AUTH, but NULL relay functions:
     * RELAY_TRANSPORT must be masked off automatically! */
    CHECK(Online_ServiceLoaded());
    CHECK(Online_HasServiceCapability(FNTECH2_ONLINE_CAP_SESSION_AUTH));
    CHECK(!Online_HasServiceCapability(FNTECH2_ONLINE_CAP_RELAY_TRANSPORT));
    CHECK(!Online_HasRelayTransport());

    uint8_t payload[4] = { 9, 8, 7, 6 };
    CHECK(Online_SendRelayPacket(0x1234ull, 0u, false, payload, 4u) == FNTECH2_ONLINE_RESULT_UNAVAILABLE);

    Online_Shutdown();
    return 0;
}

static int test_q2re_dual_slot_flow(const char *plat_lib, const char *onl_lib)
{
    g_observer_events = 0;
    g_last_event_type = 0u;

    CHECK(Online_TestInitWithPaths("q2re", FNTECH2_ONLINE_TITLE_Q2RE, 2320u,
                                   FNTECH2_ONLINE_ROLE_CLIENT | FNTECH2_ONLINE_ROLE_SERVER,
                                   "C:\\fake\\q2re", "C:\\fake\\home",
                                   plat_lib, onl_lib));
    CHECK(Online_AddEventObserver(test_observer, NULL));
    CHECK(Online_PlatformLoaded());
    CHECK(Online_ServiceLoaded());
    CHECK(Online_HasPlatformCapability(FNTECH2_PLATFORM_CAP_ACHIEVEMENTS |
                                       FNTECH2_PLATFORM_CAP_RICH_PRESENCE |
                                       FNTECH2_PLATFORM_CAP_AUTH_TICKET));
    CHECK(Online_HasServiceCapability(FNTECH2_ONLINE_CAP_SESSION_AUTH |
                                      FNTECH2_ONLINE_CAP_LOBBY_HOST_JOIN |
                                      FNTECH2_ONLINE_CAP_RELAY_TRANSPORT |
                                      FNTECH2_ONLINE_CAP_MATCH_REPORT));

    /* Drain startup platform-ready event */
    Online_Frame();
    CHECK(g_observer_events >= 1);
    CHECK(g_last_event_type == FNTECH2_ONLINE_EVENT_PLATFORM_READY);

    /* Achievements, Stats, Subscription, Cloud Storage & Rich Presence */
    fntech2_online_provider_info_t pinfo, sinfo;
    CHECK(Online_GetPlatformProviderInfo(&pinfo) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(strcmp(pinfo.name, "synthetic-platform-test") == 0);
    CHECK(Online_GetServiceProviderInfo(&sinfo) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(strcmp(sinfo.name, "synthetic-online-test") == 0);

    CHECK(Online_IsSubscribedApp(2320u));
    CHECK(!Online_IsSubscribedApp(99999u));
    CHECK(Online_UnlockAchievement("ACH_Q2RE_BASE1") == FNTECH2_ONLINE_RESULT_OK);
    bool ach_unlocked = false;
    uint32_t ach_time = 0u;
    CHECK(Online_GetAchievement("ACH_Q2RE_BASE1", &ach_unlocked, &ach_time) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(ach_unlocked && ach_time == 1700000000u);

    CHECK(Online_SetStatI32("frags", 42) == FNTECH2_ONLINE_RESULT_OK);
    int32_t stat_i = 0;
    CHECK(Online_GetStatI32("frags", &stat_i) == FNTECH2_ONLINE_RESULT_OK && stat_i == 42);
    CHECK(Online_SetStatF32("accuracy", 0.75f) == FNTECH2_ONLINE_RESULT_OK);
    float stat_f = 0.0f;
    CHECK(Online_GetStatF32("accuracy", &stat_f) == FNTECH2_ONLINE_RESULT_OK && stat_f > 0.7f);
    CHECK(Online_StoreStats() == FNTECH2_ONLINE_RESULT_OK);

    /* Cloud storage path traversal rejection + happy path */
    CHECK(Online_CloudWrite("../escape.sav", "bad", 3u) == FNTECH2_ONLINE_RESULT_INVALID_ARGUMENT);
    CHECK(Online_CloudWrite("save0/game.sav", "ok", 2u) == FNTECH2_ONLINE_RESULT_OK);
    uint32_t cread = 99u;
    char cbuf[8];
    CHECK(Online_CloudRead("save0/game.sav", cbuf, sizeof(cbuf), &cread) == FNTECH2_ONLINE_RESULT_NO_DATA);
    CHECK(cread == 0u);
    CHECK(Online_CloudDelete("save0/game.sav") == FNTECH2_ONLINE_RESULT_OK);

    CHECK(Online_UpdateSessionPresence("base1", "Co-op", 2, 4, NULL) == FNTECH2_ONLINE_RESULT_OK);

    fntech2_platform_status_t pst;
    CHECK(Online_GetPlatformStatus(&pst) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(pst.logged_on == 1u);
    CHECK(pst.account_id == 76561198000000042ull);
    CHECK(strstr(pst.detail, "ach=ACH_Q2RE_BASE1") != NULL);
    CHECK(strstr(pst.detail, "rp=Co-op - base1 (2/4)") != NULL);
    CHECK(strstr(pst.detail, "title=2;app=2320") != NULL);

    /* Cross-slot auth-ticket brokerage: Online_SignIn asks host -> Platform slot! */
    CHECK(Online_SignIn() == FNTECH2_ONLINE_RESULT_OK);
    Online_Frame();
    CHECK(g_last_event_type == FNTECH2_ONLINE_EVENT_SESSION_SIGNED_IN);

    fntech2_online_status_t ost;
    CHECK(Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(ost.signed_in == 1u);
    CHECK(strcmp(ost.social_id, "ONLINE-SOCIAL-777") == 0);
    CHECK(strstr(ost.detail, "ticket=SYNTH_TICKET_2320_crossplay") != NULL);

    /* Lobby creation, search, member identity, chat, match details */
    fntech2_online_lobby_create_t create_cfg;
    memset(&create_cfg, 0, sizeof(create_cfg));
    create_cfg.size = sizeof(create_cfg);
    create_cfg.max_players = 8u;
    create_cfg.protocol_version = 2023u;
    create_cfg.allow_crossplay = 1u;
    snprintf(create_cfg.server_name, sizeof(create_cfg.server_name), "Q2RE Test");
    snprintf(create_cfg.map_name, sizeof(create_cfg.map_name), "q2dm1");
    CHECK(Online_CreateLobby(&create_cfg) == FNTECH2_ONLINE_RESULT_OK);

    fntech2_online_lobby_info_t active_info;
    fntech2_online_lobby_member_t active_members[4];
    uint32_t mcount = 0u;
    CHECK(Online_GetActiveLobby(&active_info, active_members, 4u, &mcount) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(strcmp(active_info.room_code, "ABCD12") == 0);
    CHECK(mcount == 1u && strcmp(active_members[0].social_id, "ONLINE-SOCIAL-777") == 0);

    CHECK(Online_SendLobbyChat("glhf", false) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(Online_SyncHostedLobbyMetadata("q2dm1", "dm", "baseq2", 2, 8) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(!Online_IsVoiceTransmitting());
    CHECK(Online_SetVoiceTransmit(true) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(Online_IsVoiceTransmitting());
    CHECK(Online_SetVoiceTransmit(false) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(!Online_IsVoiceTransmitting());
    CHECK(Online_QueryAddons() == FNTECH2_ONLINE_RESULT_OK);
    fntech2_online_addon_t addons[4];
    uint32_t acount = 0u;
    CHECK(Online_GetAddonResults(addons, 4u, &acount) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(acount == 2u && addons[0].installed == 1u && addons[1].installed == 0u);
    CHECK(Online_DownloadAddon(addons[1].addon_id) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(Online_GetAddonResults(addons, 4u, &acount) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(acount == 2u && addons[1].installed == 1u);
    CHECK(Online_ReportMatchDetails(true, "MATCHBLOB", 9u) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(strstr(ost.detail, "chat=glhf;reports=1;bytes=9") != NULL);

    /* Verified peer identity lookup for Q2RE ClientChooseSlot / ClientConnect */
    fntech2_online_lobby_member_t peer_id;
    CHECK(Online_GetRelayPeerIdentity(0x1234ull, &peer_id) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(peer_id.lobby_usernum == 3);
    CHECK(strcmp(peer_id.social_id, "TEST-SOCIAL-4660") == 0);

    /* Virtual relay packet loopback */
    const char *msg = "KEX2023_PKT";
    CHECK(Online_SendRelayPacket(0x1234ull, 1u, false, msg, (uint32_t)strlen(msg)) == FNTECH2_ONLINE_RESULT_OK);
    uint64_t rpeer = 0ull;
    uint32_t rch = 0u, rsz = 0u;
    char rbuf[64] = { 0 };
    CHECK(Online_PollRelayPacket(&rpeer, &rch, rbuf, sizeof(rbuf) - 1u, &rsz) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(rpeer == 0x1234ull && rch == 1u && rsz == strlen(msg) && strcmp(rbuf, msg) == 0);

    Online_RemoveEventObserver(test_observer, NULL);
    Online_Shutdown();
    CHECK(!Online_PlatformLoaded() && !Online_ServiceLoaded());
    return 0;
}

static int test_q1re_dual_slot_and_q1_net_relay(const char *plat_lib, const char *onl_lib)
{
    CHECK(Online_TestInitWithPaths("q1re", FNTECH2_ONLINE_TITLE_Q1RE, 2310u,
                                   FNTECH2_ONLINE_ROLE_CLIENT | FNTECH2_ONLINE_ROLE_SERVER,
                                   "C:\\fake\\q1re", "C:\\fake\\home",
                                   plat_lib, onl_lib));
    CHECK(Online_PlatformLoaded());
    CHECK(Online_ServiceLoaded());

    Q1_NET_Init();
    Q1_Online_Init();

    /* Q1RE achievements, presence, and auth ticket brokerage with AppID 2310 */
    CHECK(Q1_Online_NotifyAchievement("ACH_Q1RE_E1M1") == FNTECH2_ONLINE_RESULT_OK);
    CHECK(Q1_Online_UpdatePresence("e1m1", "Co-op", 2, 4, NULL) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(Online_SignIn() == FNTECH2_ONLINE_RESULT_OK);

    fntech2_platform_status_t pst;
    CHECK(Online_GetPlatformStatus(&pst) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(strstr(pst.detail, "ach=ACH_Q1RE_E1M1") != NULL);
    CHECK(strstr(pst.detail, "title=1;app=2310") != NULL);

    fntech2_online_status_t ost;
    CHECK(Online_GetServiceStatus(&ost) == FNTECH2_ONLINE_RESULT_OK);
    CHECK(strstr(ost.detail, "ticket=SYNTH_TICKET_2310_crossplay") != NULL);

    /* Q1_NET virtual relay transport round-trip across real dynamic library */
    q1_qsocket_t *client_sock = Q1_NET_Connect("relay:55AA:0");
    CHECK(client_sock != NULL);
    CHECK(client_sock->is_relay);
    CHECK(client_sock->relay_peer_id == 0x55AAull);
    CHECK(Q1_NET_CanSendMessage(client_sock));

    byte send_data[64];
    sizebuf_t sb_send;
    SZ_InitWrite(&sb_send, send_data, sizeof(send_data));
    SZ_WriteString(&sb_send, "Q1RE_RELIABLE_HELLO");
    CHECK(Q1_NET_SendMessage(client_sock, &sb_send) == 1);

    /* Reliable packet looped back by synthetic provider -> read via Q1_NET_GetMessage */
    byte recv_data[64];
    sizebuf_t sb_recv;
    SZ_InitWrite(&sb_recv, recv_data, sizeof(recv_data));
    int rtype = Q1_NET_GetMessage(client_sock, &sb_recv);
    CHECK(rtype == 1);
    CHECK(strcmp((const char *)sb_recv.data, "Q1RE_RELIABLE_HELLO") == 0);

    /* Unreliable packet round-trip */
    SZ_Clear(&sb_send);
    SZ_WriteString(&sb_send, "Q1RE_UNRELIABLE_FRAME");
    CHECK(Q1_NET_SendUnreliableMessage(client_sock, &sb_send) == 1);
    SZ_Clear(&sb_recv);
    rtype = Q1_NET_GetMessage(client_sock, &sb_recv);
    CHECK(rtype == 2);
    CHECK(strcmp((const char *)sb_recv.data, "Q1RE_UNRELIABLE_FRAME") == 0);

    /* New inbound peer auto-accepted by Q1_NET_CheckNewConnections */
    byte inbound[16];
    inbound[0] = 1u; /* reliable tag */
    memcpy(inbound + 1, "JOIN", 5u);
    CHECK(Online_SendRelayPacket(0x77BBull, 0u, true, inbound, 6u) == FNTECH2_ONLINE_RESULT_OK);
    q1_qsocket_t *accepted = Q1_NET_CheckNewConnections();
    CHECK(accepted != NULL);
    CHECK(accepted->is_relay && accepted->relay_peer_id == 0x77BBull);
    SZ_Clear(&sb_recv);
    CHECK(Q1_NET_GetMessage(accepted, &sb_recv) == 1);
    CHECK(strcmp((const char *)sb_recv.data, "JOIN") == 0);

    Q1_NET_Close(accepted);
    Q1_NET_Close(client_sock);
    Q1_Online_Shutdown();
    Q1_NET_Shutdown();
    Online_Shutdown();
    return 0;
}

static int test_discord_ipc_framing(void)
{
    /* #105: Cleanroom Discord Rich Presence JSON escaping & LE32 IPC frame layout */
    char json[512];
    size_t jlen = Online_DiscordFormatActivityJson(
        4242, "Quake \"1\" \\ id1", "e1m1\nSlipgate", 1700000000LL, 7u, json, sizeof(json));
    CHECK(jlen > 0 && jlen == strlen(json));
    CHECK(strstr(json, "\"cmd\":\"SET_ACTIVITY\"") != NULL);
    CHECK(strstr(json, "\"pid\":4242") != NULL);
    CHECK(strstr(json, "Quake \\\"1\\\" \\\\ id1") != NULL);
    CHECK(strstr(json, "e1m1Slipgate") != NULL); /* control chars stripped */
    CHECK(strstr(json, "\"start\":1700000000") != NULL);
    CHECK(strstr(json, "\"nonce\":\"fntech2-7\"") != NULL);

    uint8_t frame[600];
    size_t flen = Online_DiscordBuildIpcFrame(1u, json, frame, sizeof(frame));
    CHECK(flen == 8u + jlen);
    CHECK(frame[0] == 1u && frame[1] == 0u && frame[2] == 0u && frame[3] == 0u);
    uint32_t encoded_len = (uint32_t)frame[4] | ((uint32_t)frame[5] << 8) |
                           ((uint32_t)frame[6] << 16) | ((uint32_t)frame[7] << 24);
    CHECK(encoded_len == (uint32_t)jlen);
    CHECK(memcmp(frame + 8, json, jlen) == 0);

    /* Reject undersized buffer cleanly */
    CHECK(Online_DiscordBuildIpcFrame(1u, json, frame, 4u) == 0u);
    CHECK(Online_DiscordBuildIpcFrame(1u, json, frame, 8u + jlen - 1u) == 0u);

    /* Undersized JSON buffer must fail cleanly (return 0) instead of emitting truncated JSON */
    char tiny_json[32];
    memset(tiny_json, 'X', sizeof(tiny_json));
    CHECK(Online_DiscordFormatActivityJson(
        4242, "Quake II", "q2dm1", 1700000000LL, 1u, tiny_json, sizeof(tiny_json)) == 0u);
    CHECK(tiny_json[0] == '\0');
    CHECK(Online_DiscordFormatActivityJson(
        4242, "Quake II", "q2dm1", 1700000000LL, 1u, tiny_json, 0u) == 0u);

    /* Presence setter and fail-silent shutdown work safely without Discord running */
    Online_DiscordSetPresence("Quake II", "q2dm1", 2, 8);
    Online_DiscordShutdown();
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "Usage: %s <platform_lib> <online_lib> <bad_lib>\n", argv[0]);
        return 1;
    }

    if (test_path_hardening() != 0) return 1;
    if (test_quiet_absence_and_profile_gating(argv[1], argv[2]) != 0) return 1;
    if (test_malformed_abi_and_capability_stripping(argv[3]) != 0) return 1;
    if (test_q2re_dual_slot_flow(argv[1], argv[2]) != 0) return 1;
    if (test_q1re_dual_slot_and_q1_net_relay(argv[1], argv[2]) != 0) return 1;
    if (test_discord_ipc_framing() != 0) return 1;

    printf("online_provider_tests: all checks passed\n");
    return 0;
}
