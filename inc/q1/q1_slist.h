/*
===========================================================================
Copyright (C) 1996-1997 Id Software, Inc.
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "q1/q1_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

#define Q1_SLIST_MAX_SERVERS 64

typedef struct {
    char    address[64];
    char    hostname[64];
    char    mapname[32];
    int     players;
    int     maxplayers;
    int     protocol;
    int     ping_ms;
    bool    from_master;
} q1_slist_entry_t;

/* Non-blocking NetQuake LAN / DP-master server discovery */
void Q1_SList_Init(void);
void Q1_SList_Shutdown(void);
void Q1_SList_Refresh(bool query_lan, bool query_master);
void Q1_SList_SetConsolePrint(bool enable);
void Q1_SList_Poll(void);
bool Q1_SList_IsSearching(void);
int  Q1_SList_Count(void);
const q1_slist_entry_t *Q1_SList_Get(int index);

/* Wire helpers exposed for unit testing */
size_t Q1_SList_BuildServerInfoRequest(byte *out_buf, size_t out_cap);
bool   Q1_SList_ParseServerInfoReply(const byte *data, size_t len,
                                     const char *sender_addr, int ping_ms,
                                     q1_slist_entry_t *out_entry);

#ifdef __cplusplus
}
#endif
