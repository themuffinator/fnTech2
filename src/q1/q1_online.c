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

#include "q1/q1_online.h"
#include "q1/q1_net.h"
#include "common/online.h"

#include <stdio.h>
#include <string.h>

#ifndef FNTECH2_ONLINE_TEST_ONLY
#include "common/cmd.h"
#include "common/game_profile.h"
#endif

static bool q1_online_initialized;

static bool q1_relay_available(void)
{
    return Online_HasRelayTransport();
}

static bool q1_relay_send(uint64_t peer_id, uint32_t channel, bool reliable,
                          const void *data, uint32_t data_size)
{
    return Online_SendRelayPacket(peer_id, channel, reliable, data, data_size)
        == FNTECH2_ONLINE_RESULT_OK;
}

static int q1_relay_poll(uint64_t *out_peer_id, uint32_t *out_channel,
                         void *buf, uint32_t capacity, uint32_t *out_size)
{
    fntech2_online_result_t rc = Online_PollRelayPacket(
        out_peer_id, out_channel, buf, capacity, out_size);
    if (rc == FNTECH2_ONLINE_RESULT_OK) {
        return 1;
    }
    if (rc == FNTECH2_ONLINE_RESULT_NO_DATA) {
        return 0;
    }
    return -1;
}

static void q1_relay_close(uint64_t peer_id)
{
    (void)Online_CloseRelayPeer(peer_id);
}

static const q1_net_relay_ops_t q1_relay_ops = {
    .available = q1_relay_available,
    .send      = q1_relay_send,
    .poll      = q1_relay_poll,
    .close     = q1_relay_close
};

static void q1_online_event_observer(const fntech2_online_event_t *event, void *user_data)
{
    (void)user_data;
    if (!event) {
        return;
    }

#ifndef FNTECH2_ONLINE_TEST_ONLY
    if (!Com_GameIsQ1RE()) {
        return;
    }

    if (event->type == FNTECH2_ONLINE_EVENT_JOIN_CONNECT_REQUESTED && event->text[0]) {
        /* Sanitize before queueing into command buffer (reject command separators). */
        if (!strpbrk(event->text, ";\n\r\"")) {
            Cbuf_AddText(&cmd_buffer, va("connect \"%s\"\n", event->text));
        }
    } else if (event->type == FNTECH2_ONLINE_EVENT_JOIN_LOBBY_REQUESTED && event->text[0]) {
        (void)Online_JoinLobbyById(event->text);
    }
#endif
}

void Q1_Online_Init(void)
{
    if (q1_online_initialized) {
        return;
    }
    q1_online_initialized = true;
    Q1_NET_SetRelayTransport(&q1_relay_ops);
    Online_AddEventObserver(q1_online_event_observer, NULL);
}

void Q1_Online_Frame(void)
{
    /* Events are pumped by Online_Frame() in Qcommon_Frame(). */
}

void Q1_Online_Shutdown(void)
{
    if (!q1_online_initialized) {
        return;
    }
    Online_RemoveEventObserver(q1_online_event_observer, NULL);
    Q1_NET_SetRelayTransport(NULL);
    q1_online_initialized = false;
}

fntech2_online_result_t Q1_Online_NotifyAchievement(const char *achievement_id)
{
#ifndef FNTECH2_ONLINE_TEST_ONLY
    if (!Com_GameIsQ1RE()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
#endif
    return Online_UnlockAchievement(achievement_id);
}

fntech2_online_result_t Q1_Online_UpdatePresence(
    const char *map_name, const char *gametype,
    int current_players, int max_players, const char *connect_addr)
{
#ifndef FNTECH2_ONLINE_TEST_ONLY
    if (!Com_GameIsQ1RE()) {
        return FNTECH2_ONLINE_RESULT_UNAVAILABLE;
    }
#endif
    return Online_UpdateSessionPresence(map_name, gametype, current_players,
                                        max_players, connect_addr);
}
