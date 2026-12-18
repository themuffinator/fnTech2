/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "shared/shared.h"
#include "client/save_ui.h"
#include "common/async.h"
#include "common/common.h"
#include "common/files.h"
#include "common/game_profile.h"
#include "q1/q1_server.h"
#include "server/server.h"
#include "shared/atomic.h"

#include <stdio.h>
#include <string.h>

typedef struct {
    save_ui_snapshot_t result;
    bool               is_q1;
    int                first_manual_slot;
    int                last_manual_slot;
    int                quick_slots;
    int                auto_slots;
    char               gamedir[MAX_OSPATH];
} save_ui_job_t;

static save_ui_snapshot_t g_cache;
static bool               g_dirty = true;
static bool               g_in_flight = false;
static bool               g_active = false;
static uint32_t           g_generation = 0;

static bool probe_sidecar_thumbnail(const char *gamedir, bool is_q1, const char *slot,
                                    char out_rel[64])
{
    static const char *const exts[] = { "tga", "png", "jpg" };
    out_rel[0] = '\0';
    if (!gamedir || !gamedir[0] || !slot || !slot[0]) {
        return false;
    }
    for (size_t i = 0; i < q_countof(exts); i++) {
        char full[MAX_OSPATH];
        if (is_q1) {
            if (Q_snprintf(full, sizeof(full), "%s/%s.%s", gamedir, slot, exts[i]) >= sizeof(full))
                continue;
        } else {
            if (Q_snprintf(full, sizeof(full), "%s/save/%s/thumb.%s", gamedir, slot, exts[i]) >= sizeof(full))
                continue;
        }
        FILE *fp = fopen(full, "rb");
        if (fp) {
            fclose(fp);
            if (is_q1) {
                Q_snprintf(out_rel, 64, "%s.%s", slot, exts[i]);
            } else {
                Q_snprintf(out_rel, 64, "save/%s/thumb.%s", slot, exts[i]);
            }
            return true;
        }
    }
    return false;
}

static void add_entry(save_ui_snapshot_t *snap,
                      const char *gamedir,
                      bool is_q1,
                      const char *slot,
                      const char *label,
                      const char *comment,
                      bool occupied,
                      bool writable,
                      bool deletable,
                      bool is_quick,
                      bool is_auto)
{
    if (!snap || snap->count >= SAVE_UI_MAX_SLOTS)
        return;

    save_ui_entry_t *e = &snap->entries[snap->count++];
    memset(e, 0, sizeof(*e));
    Q_strlcpy(e->slot, slot ? slot : "", sizeof(e->slot));
    Q_strlcpy(e->label, label ? label : "", sizeof(e->label));
    Q_strlcpy(e->comment, (occupied && comment && comment[0]) ? comment : "<EMPTY>", sizeof(e->comment));
    e->occupied  = occupied;
    e->writable  = writable;
    e->deletable = occupied && deletable;
    e->is_quick  = is_quick;
    e->is_auto   = is_auto;
    if (occupied) {
        e->has_thumbnail = probe_sidecar_thumbnail(gamedir, is_q1, slot, e->thumb_path);
    }
}

static bool probe_q1_save_on_disk(const char *gamedir, const char *slot, char out_comment[64])
{
    char path[MAX_OSPATH];
    out_comment[0] = '\0';
    if (!gamedir || !gamedir[0] || !slot || !slot[0])
        return false;
    if (Q_snprintf(path, sizeof(path), "%s/%s.sav", gamedir, slot) >= sizeof(path))
        return false;

    FILE *fp = fopen(path, "rb");
    if (!fp)
        return false;

    char buf[256];
    size_t n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    const char *p = buf;
    char *end = NULL;
    long ver = strtol(p, &end, 10);
    if (ver != 5 || !end || end == p)
        return false;

    p = end;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;

    size_t i = 0;
    while (*p && *p != '\r' && *p != '\n' && i < 39 && i + 1 < 64) {
        out_comment[i++] = (*p == '_') ? ' ' : *p;
        p++;
    }
    while (i > 0 && out_comment[i - 1] == ' ')
        i--;
    out_comment[i] = '\0';
    return i > 0;
}

static bool probe_q2_save_on_disk(const char *gamedir, const char *slot, char out_comment[128])
{
    char ssv_path[MAX_OSPATH];
    char game_path[MAX_OSPATH];
    out_comment[0] = '\0';

    if (!gamedir || !gamedir[0] || !slot || !slot[0])
        return false;
    if (Q_snprintf(ssv_path, sizeof(ssv_path), "%s/save/%s/server.ssv", gamedir, slot) >= sizeof(ssv_path) ||
        Q_snprintf(game_path, sizeof(game_path), "%s/save/%s/game.ssv", gamedir, slot) >= sizeof(game_path))
        return false;

    FILE *gfp = fopen(game_path, "rb");
    if (!gfp)
        return false;
    fclose(gfp);

    FILE *fp = fopen(ssv_path, "rb");
    if (!fp)
        return false;

    byte hdr[256];
    size_t n = fread(hdr, 1, sizeof(hdr), fp);
    fclose(fp);
    if (n < 16)
        return false;

    // Check SSV2 header vs classic retail 32-byte comment header.
    if (hdr[0] == 'S' && hdr[1] == 'S' && hdr[2] == 'V' && hdr[3] == '2') {
        // magic(4) + version(4) + timestamp(8) + savetype(1) + cstr mapname
        if (n <= 17)
            return false;
        uint8_t savetype = hdr[16];
        char maptitle[96];
        size_t len = 0;
        while (17 + len < n && hdr[17 + len] != 0 && len + 1 < sizeof(maptitle)) {
            maptitle[len] = (char)hdr[17 + len];
            len++;
        }
        maptitle[len] = '\0';
        if (savetype == 1)
            Q_snprintf(out_comment, 128, "ENTERING %s", maptitle[0] ? maptitle : slot);
        else if (savetype == 2)
            Q_snprintf(out_comment, 128, "AUTOSAVE %s", maptitle[0] ? maptitle : slot);
        else
            Q_strlcpy(out_comment, maptitle[0] ? maptitle : slot, 128);
        return true;
    }

    // Classic retail Q2 server.ssv begins with a 32-byte comment string.
    if (n < 32)
        return false;
    char comment[33];
    memcpy(comment, hdr, 32);
    comment[32] = '\0';
    for (int i = 0; i < 32; i++) {
        if (comment[i] != '\0' && (unsigned char)comment[i] < 32)
            comment[i] = ' ';
    }
    Q_strlcpy(out_comment, comment[0] ? comment : slot, 128);
    return true;
}

static void save_ui_scan_worker(void *arg)
{
    save_ui_job_t *job = (save_ui_job_t *)arg;
    save_ui_snapshot_t *snap = &job->result;
    memset(snap, 0, sizeof(*snap));

    if (job->is_q1) {
        // Quick saves (quick, quick1..quickN-1)
        for (int i = 0; i < job->quick_slots; i++) {
            char slot[32], label[64], comment[64];
            SV_FormatRotatingSlotName("quick", i, slot, sizeof(slot));
            if (i == 0)
                Q_strlcpy(label, "Quick Save", sizeof(label));
            else
                Q_snprintf(label, sizeof(label), "Quick Save #%d", i + 1);
            bool occ = probe_q1_save_on_disk(job->gamedir, slot, comment);
            if (i == 0 || occ) {
                add_entry(snap, job->gamedir, true, slot, label, comment, occ, (i == 0), true, true, false);
            }
        }
        // Rotating autosaves (auto, auto1..autoM-1; #80)
        for (int i = 0; i < job->auto_slots; i++) {
            char slot[32], label[64], comment[64];
            SV_FormatRotatingSlotName("auto", i, slot, sizeof(slot));
            if (i == 0)
                Q_strlcpy(label, "Auto Save", sizeof(label));
            else
                Q_snprintf(label, sizeof(label), "Auto Save #%d", i + 1);
            bool occ = probe_q1_save_on_disk(job->gamedir, slot, comment);
            if (occ) {
                add_entry(snap, job->gamedir, true, slot, label, comment, true, false, true, false, true);
            }
        }
        // Standard Quake 1 slots s0..s11
        for (int i = 0; i < 12; i++) {
            char slot[32], label[64], comment[64];
            Q_snprintf(slot, sizeof(slot), "s%d", i);
            Q_snprintf(label, sizeof(label), "Slot %d", i + 1);
            bool occ = probe_q1_save_on_disk(job->gamedir, slot, comment);
            add_entry(snap, job->gamedir, true, slot, label, comment, occ, true, true, false, false);
        }
    } else {
        // Rotating quick saves (quick, quick1..quickN-1)
        for (int i = 0; i < job->quick_slots; i++) {
            char slot[32], label[64], comment[128];
            SV_FormatRotatingSlotName("quick", i, slot, sizeof(slot));
            if (i == 0)
                Q_strlcpy(label, "Quick Save", sizeof(label));
            else
                Q_snprintf(label, sizeof(label), "Quick Save #%d", i + 1);
            bool occ = probe_q2_save_on_disk(job->gamedir, slot, comment);
            if (i == 0 || occ) {
                add_entry(snap, job->gamedir, false, slot, label, comment, occ, (i == 0), true, true, false);
            }
        }

        // Rotating autosaves (auto, auto1..autoM-1) + retail level-entry save0
        for (int i = 0; i < job->auto_slots; i++) {
            char slot[32], label[64], comment[128];
            SV_FormatRotatingSlotName("auto", i, slot, sizeof(slot));
            if (i == 0)
                Q_strlcpy(label, "Auto Save", sizeof(label));
            else
                Q_snprintf(label, sizeof(label), "Auto Save #%d", i + 1);
            bool occ = probe_q2_save_on_disk(job->gamedir, slot, comment);
            if (occ) {
                add_entry(snap, job->gamedir, false, slot, label, comment, true, false, true, false, true);
            }
        }

        {
            char comment[128];
            bool occ = probe_q2_save_on_disk(job->gamedir, "save0", comment);
            add_entry(snap, job->gamedir, false, "save0", "Level Entry (save0)", comment, occ, false, true, false, true);
        }

        if (job->first_manual_slot == 2) {
            char comment[128];
            bool occ = probe_q2_save_on_disk(job->gamedir, "save1", comment);
            add_entry(snap, job->gamedir, false, "save1", "Checkpoint (save1)", comment, occ, false, true, false, true);
        }
        for (int i = job->first_manual_slot; i <= job->last_manual_slot; i++) {
            char slot[32], label[64], comment[128];
            Q_snprintf(slot, sizeof(slot), "save%d", i);
            Q_snprintf(label, sizeof(label), "Slot %d", i);
            bool occ = probe_q2_save_on_disk(job->gamedir, slot, comment);
            add_entry(snap, job->gamedir, false, slot, label, comment, occ, true, true, false, false);
        }
    }

    snap->ready = true;
}

static void save_ui_scan_done(void *arg)
{
    save_ui_job_t *job = (save_ui_job_t *)arg;

    if (!g_active) {
        g_in_flight = false;
        Z_Free(job);
        return;
    }

    // On main thread: enrich Q2 entries with friendly MapDB titles via SV_GetSaveInfo
    // where available, without stalling on empty slots.
    if (!job->is_q1) {
        for (int i = 0; i < job->result.count; i++) {
            save_ui_entry_t *e = &job->result.entries[i];
            if (!e->occupied)
                continue;
            char *friendly = SV_GetSaveInfo(e->slot);
            if (friendly) {
                Q_strlcpy(e->comment, friendly, sizeof(e->comment));
                Z_Free(friendly);
            }
        }
    }

    g_generation++;
    g_cache = job->result;
    g_cache.generation = g_generation;
    g_cache.scanning = false;
    g_cache.ready = true;
    g_in_flight = false;

    Z_Free(job);
    // Note: never call Com_QueueAsyncWork() from inside done_cb because
    // Com_CompleteAsyncWork() holds work_lock; if g_dirty was set while
    // scanning, the next SaveUI_GetSnapshot() call starts a fresh scan.
}

void SaveUI_Init(void)
{
    memset(&g_cache, 0, sizeof(g_cache));
    g_dirty = true;
    g_in_flight = false;
    g_active = true;
}

void SaveUI_Shutdown(void)
{
    g_active = false;
    memset(&g_cache, 0, sizeof(g_cache));
    g_dirty = true;
    g_in_flight = false;
}

void SaveUI_Invalidate(void)
{
    g_dirty = true;
}

void SaveUI_RequestScan(void)
{
    if (g_in_flight) {
        g_dirty = true;
        return;
    }

    g_dirty = false;
    g_in_flight = true;
    g_cache.scanning = true;

    save_ui_job_t *job = Z_Mallocz(sizeof(*job));
    job->is_q1       = Com_GameUsesQ1Runtime();
    // TFoL reserves save1 for checkpoints. Its 23 manual rows start at save2.
    job->first_manual_slot = Com_GameIsTFOL() ? 2 : 1;
    job->last_manual_slot = Com_GameIsTFOL() ? 24 : Com_GameIsGravityBone() ? 19 : 15;
    job->quick_slots = SV_GetQuicksaveSlots();
    job->auto_slots  = SV_GetAutosaveSlots();
    Q_strlcpy(job->gamedir, fs_gamedir, sizeof(job->gamedir));

    asyncwork_t work = {
        .work_cb = save_ui_scan_worker,
        .done_cb = save_ui_scan_done,
        .cb_arg  = job,
    };
    Com_QueueAsyncWork(&work);
}

bool SaveUI_GetSnapshot(save_ui_snapshot_t *out)
{
    if (!out)
        return false;

    if (g_dirty && !g_in_flight)
        SaveUI_RequestScan();

    *out = g_cache;
    return g_cache.ready;
}

uint32_t SaveUI_GetGeneration(void)
{
    return g_cache.generation;
}

bool SaveUI_FindSlot(const char *slot, save_ui_entry_t *out)
{
    if (!slot || !slot[0] || !out)
        return false;

    if (g_dirty && !g_in_flight)
        SaveUI_RequestScan();

    // A stale "empty" result could bypass overwrite confirmation. Classic
    // menus can query SV_GetSaveInfo directly until the new scan finishes.
    if (g_in_flight || g_dirty)
        return false;

    for (int i = 0; i < g_cache.count; i++) {
        if (!Q_stricmp(g_cache.entries[i].slot, slot)) {
            *out = g_cache.entries[i];
            return true;
        }
    }
    return false;
}
