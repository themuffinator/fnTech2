/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Two rotations of up to ten, plus TFoL's save0 through save24.
#define SAVE_UI_MAX_SLOTS (10 + 10 + 25)

typedef struct {
    char slot[32];
    char label[64];
    char comment[128];
    char thumb_path[64];
    bool occupied;
    bool writable;
    bool deletable;
    bool is_quick;
    bool is_auto;
    bool has_thumbnail;
} save_ui_entry_t;

typedef struct {
    save_ui_entry_t entries[SAVE_UI_MAX_SLOTS];
    int             count;
    uint32_t        generation;
    bool            scanning;
    bool            ready;
} save_ui_snapshot_t;

void SaveUI_Init(void);
void SaveUI_Shutdown(void);
void SaveUI_Invalidate(void);
void SaveUI_RequestScan(void);
bool SaveUI_GetSnapshot(save_ui_snapshot_t *out);
uint32_t SaveUI_GetGeneration(void);

// Synchronous lookup helper for a single slot name (uses cached snapshot if fresh).
bool SaveUI_FindSlot(const char *slot, save_ui_entry_t *out);

#ifdef __cplusplus
}
#endif
