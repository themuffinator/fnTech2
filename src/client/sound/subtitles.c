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

#include "subtitles.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JSMN_STATIC
#define JSMN_PARENT_LINKS
#include "common/jsmn.h"

static bool sub_streq_ci(const char *a, const char *b)
{
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b))
            return false;
        a++;
        b++;
    }
    return *a == '\0' && *b == '\0';
}

static bool sub_prefix_ci(const char *s, const char *pre)
{
    while (*pre) {
        if (!*s || tolower((unsigned char)*s) != tolower((unsigned char)*pre))
            return false;
        s++;
        pre++;
    }
    return true;
}

static void sub_copy_sanitized(const char *src, size_t src_len, char *dst, size_t dst_sz)
{
    if (!dst || dst_sz == 0)
        return;
    if (!src || src_len == 0) {
        dst[0] = '\0';
        return;
    }

    size_t o = 0;
    for (size_t i = 0; i < src_len && o + 1 < dst_sz; i++) {
        char c = src[i];
        if (c == '\\' && i + 1 < src_len) {
            char next = src[i + 1];
            if (next == 'n' || next == 'r' || next == 't') {
                dst[o++] = ' ';
                i++;
                continue;
            }
            if (next == '"' || next == '\\' || next == '/') {
                dst[o++] = next;
                i++;
                continue;
            }
        }
        unsigned char uc = (unsigned char)c;
        if (uc < 0x20u || uc == 0x7fu) {
            if (c == '\n' || c == '\r' || c == '\t')
                dst[o++] = ' ';
            continue;
        }
        dst[o++] = c;
    }
    dst[o] = '\0';

    /* Trim leading/trailing whitespace */
    size_t start = 0;
    while (dst[start] == ' ')
        start++;
    if (start > 0) {
        memmove(dst, dst + start, o - start + 1);
        o -= start;
    }
    while (o > 0 && dst[o - 1] == ' ')
        dst[--o] = '\0';
}

void S_Caption_NormalizeKey(const char *raw_path, char *out_key, size_t out_size)
{
    if (!out_key || out_size == 0)
        return;
    out_key[0] = '\0';
    if (!raw_path || !*raw_path)
        return;

    /* Skip leading slashes / '#' / '*' markers */
    while (*raw_path == '/' || *raw_path == '\\' || *raw_path == '#')
        raw_path++;

    if (sub_prefix_ci(raw_path, "sound/") || sub_prefix_ci(raw_path, "sound\\"))
        raw_path += 6;
    else if (sub_prefix_ci(raw_path, "sounds/") || sub_prefix_ci(raw_path, "sounds\\"))
        raw_path += 7;

    size_t o = 0;
    for (const char *p = raw_path; *p && o + 1 < out_size; p++) {
        char c = (*p == '\\') ? '/' : (char)tolower((unsigned char)*p);
        if (c == '/' && o > 0 && out_key[o - 1] == '/')
            continue;
        out_key[o++] = c;
    }
    out_key[o] = '\0';

    /* Strip known audio extension */
    char *dot = strrchr(out_key, '.');
    char *slash = strrchr(out_key, '/');
    if (dot && (!slash || dot > slash)) {
        if (strcmp(dot, ".wav") == 0 || strcmp(dot, ".ogg") == 0 ||
            strcmp(dot, ".adp") == 0 || strcmp(dot, ".mp3") == 0 ||
            strcmp(dot, ".flac") == 0 || strcmp(dot, ".opus") == 0) {
            *dot = '\0';
        }
    }
}

void S_CaptionPack_Free(s_caption_pack_t *pack)
{
    if (!pack)
        return;
    free(pack->entries);
    memset(pack, 0, sizeof(*pack));
}

bool S_CaptionPack_Add(s_caption_pack_t *pack,
                       const char *key_or_path,
                       const char *speaker,
                       const char *text,
                       float duration_sec,
                       bool is_dialogue)
{
    if (!pack || !key_or_path || !*key_or_path || !text || !*text)
        return false;

    char norm_key[S_CAPTION_KEY_MAX];
    S_Caption_NormalizeKey(key_or_path, norm_key, sizeof(norm_key));
    if (!norm_key[0])
        return false;

    /* Replace existing entry if key already exists */
    for (size_t i = 0; i < pack->count; i++) {
        if (strcmp(pack->entries[i].key, norm_key) == 0) {
            s_caption_entry_t *e = &pack->entries[i];
            sub_copy_sanitized(speaker ? speaker : "", speaker ? strlen(speaker) : 0,
                               e->speaker, sizeof(e->speaker));
            sub_copy_sanitized(text, strlen(text), e->text, sizeof(e->text));
            e->duration_sec = (duration_sec > 0.0f && duration_sec <= 60.0f) ? duration_sec : 0.0f;
            e->is_dialogue = is_dialogue;
            return true;
        }
    }

    if (pack->count >= S_CAPTION_MAX_ENTRIES)
        return false;

    if (pack->count >= pack->capacity) {
        size_t ncap = pack->capacity ? pack->capacity * 2u : 64u;
        if (ncap > S_CAPTION_MAX_ENTRIES)
            ncap = S_CAPTION_MAX_ENTRIES;
        s_caption_entry_t *ne = (s_caption_entry_t *)realloc(pack->entries, ncap * sizeof(*ne));
        if (!ne)
            return false;
        pack->entries = ne;
        pack->capacity = ncap;
    }

    s_caption_entry_t *e = &pack->entries[pack->count++];
    memset(e, 0, sizeof(*e));
    snprintf(e->key, sizeof(e->key), "%s", norm_key);
    sub_copy_sanitized(speaker ? speaker : "", speaker ? strlen(speaker) : 0,
                       e->speaker, sizeof(e->speaker));
    sub_copy_sanitized(text, strlen(text), e->text, sizeof(e->text));
    e->duration_sec = (duration_sec > 0.0f && duration_sec <= 60.0f) ? duration_sec : 0.0f;
    e->is_dialogue = is_dialogue;
    return true;
}

static int jsmn_skip(const jsmntok_t *toks, int count, int idx)
{
    if (idx < 0 || idx >= count)
        return count;
    int next = idx + 1;
    if (toks[idx].type == JSMN_OBJECT) {
        for (int i = 0; i < toks[idx].size && next < count; i++) {
            next = jsmn_skip(toks, count, next);
            next = jsmn_skip(toks, count, next);
        }
    } else if (toks[idx].type == JSMN_ARRAY) {
        for (int i = 0; i < toks[idx].size && next < count; i++) {
            next = jsmn_skip(toks, count, next);
        }
    }
    return next;
}

static bool jsmn_eq(const char *json, const jsmntok_t *t, const char *s)
{
    size_t slen = strlen(s);
    return t->type == JSMN_STRING &&
           t->end >= t->start &&
           (size_t)(t->end - t->start) == slen &&
           memcmp(json + t->start, s, slen) == 0;
}

bool S_CaptionPack_ParseJson(const char *json, size_t len,
                             s_caption_pack_t *out_pack,
                             char *err_buf, size_t err_size)
{
    if (!out_pack)
        return false;
    S_CaptionPack_Free(out_pack);

    if (!json || len == 0) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "empty caption file");
        return false;
    }
    if (len > S_CAPTION_MAX_FILE_BYTES) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "caption file exceeds 512 KiB limit");
        return false;
    }

    jsmn_parser p;
    jsmn_init(&p);
    int ntoks = jsmn_parse(&p, json, len, NULL, 0);
    if (ntoks <= 0 || ntoks > 32768) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "malformed JSON or too many tokens");
        return false;
    }

    jsmntok_t *toks = (jsmntok_t *)malloc((size_t)ntoks * sizeof(*toks));
    if (!toks) {
        if (err_buf && err_size) snprintf(err_buf, err_size, "out of memory");
        return false;
    }

    jsmn_init(&p);
    int parsed = jsmn_parse(&p, json, len, toks, (unsigned)ntoks);
    if (parsed <= 0 || toks[0].type != JSMN_OBJECT) {
        free(toks);
        if (err_buf && err_size) snprintf(err_buf, err_size, "root JSON value must be an object");
        return false;
    }

    int entries_idx = -1;
    int idx = 1;
    for (int f = 0; f < toks[0].size && idx < parsed; f++) {
        int key_i = idx;
        int val_i = idx + 1;
        if (val_i >= parsed) break;
        if (jsmn_eq(json, &toks[key_i], "entries") && toks[val_i].type == JSMN_OBJECT) {
            entries_idx = val_i;
        }
        idx = jsmn_skip(toks, parsed, val_i);
    }

    if (entries_idx < 0) {
        free(toks);
        if (err_buf && err_size) snprintf(err_buf, err_size, "missing \"entries\" object");
        return false;
    }

    int cur = entries_idx + 1;
    int nentries = toks[entries_idx].size;
    for (int e = 0; e < nentries && cur < parsed; e++) {
        int key_i = cur;
        int val_i = cur + 1;
        if (val_i >= parsed) break;

        if (toks[key_i].type == JSMN_STRING) {
            char key_raw[S_CAPTION_KEY_MAX];
            sub_copy_sanitized(json + toks[key_i].start,
                               (size_t)(toks[key_i].end - toks[key_i].start),
                               key_raw, sizeof(key_raw));

            if (toks[val_i].type == JSMN_STRING) {
                char txt[S_CAPTION_TEXT_MAX];
                sub_copy_sanitized(json + toks[val_i].start,
                                   (size_t)(toks[val_i].end - toks[val_i].start),
                                   txt, sizeof(txt));
                if (txt[0])
                    S_CaptionPack_Add(out_pack, key_raw, "", txt, 0.0f, true);
            } else if (toks[val_i].type == JSMN_OBJECT) {
                char speaker[S_CAPTION_SPEAKER_MAX] = { 0 };
                char txt[S_CAPTION_TEXT_MAX] = { 0 };
                float dur = 0.0f;
                bool is_dialogue = true;

                int sub = val_i + 1;
                for (int sf = 0; sf < toks[val_i].size && sub < parsed; sf++) {
                    int sk = sub;
                    int sv = sub + 1;
                    if (sv >= parsed) break;
                    if (jsmn_eq(json, &toks[sk], "speaker") && toks[sv].type == JSMN_STRING) {
                        sub_copy_sanitized(json + toks[sv].start,
                                           (size_t)(toks[sv].end - toks[sv].start),
                                           speaker, sizeof(speaker));
                    } else if (jsmn_eq(json, &toks[sk], "text") && toks[sv].type == JSMN_STRING) {
                        sub_copy_sanitized(json + toks[sv].start,
                                           (size_t)(toks[sv].end - toks[sv].start),
                                           txt, sizeof(txt));
                    } else if (jsmn_eq(json, &toks[sk], "duration") && toks[sv].type == JSMN_PRIMITIVE) {
                        char num[32];
                        size_t nl = (size_t)(toks[sv].end - toks[sv].start);
                        if (nl >= sizeof(num)) nl = sizeof(num) - 1;
                        memcpy(num, json + toks[sv].start, nl);
                        num[nl] = '\0';
                        dur = (float)atof(num);
                    } else if (jsmn_eq(json, &toks[sk], "category") && toks[sv].type == JSMN_STRING) {
                        char cat[32];
                        sub_copy_sanitized(json + toks[sv].start,
                                           (size_t)(toks[sv].end - toks[sv].start),
                                           cat, sizeof(cat));
                        if (sub_streq_ci(cat, "sfx") || sub_streq_ci(cat, "effect") || sub_streq_ci(cat, "ambient"))
                            is_dialogue = false;
                    }
                    sub = jsmn_skip(toks, parsed, sv);
                }

                if (txt[0])
                    S_CaptionPack_Add(out_pack, key_raw, speaker, txt, dur, is_dialogue);
            }
        }
        cur = jsmn_skip(toks, parsed, val_i);
    }

    free(toks);
    return true;
}

const s_caption_entry_t *S_CaptionPack_Lookup(const s_caption_pack_t *pack,
                                              const char *sfx_path)
{
    if (!pack || !pack->entries || pack->count == 0 || !sfx_path || !*sfx_path)
        return NULL;

    char key[S_CAPTION_KEY_MAX];
    S_Caption_NormalizeKey(sfx_path, key, sizeof(key));
    if (!key[0])
        return NULL;

    for (size_t i = 0; i < pack->count; i++) {
        if (strcmp(pack->entries[i].key, key) == 0)
            return &pack->entries[i];
    }
    return NULL;
}

void S_SubtitleQueue_Clear(s_subtitle_queue_t *q)
{
    if (!q)
        return;
    memset(q, 0, sizeof(*q));
}

void S_SubtitleQueue_PushEx(s_subtitle_queue_t *q,
                            const char *speaker,
                            const char *text,
                            float duration_sec,
                            float hold_sec,
                            bool is_dialogue,
                            int8_t dir_hint,
                            uint64_t now_ms)
{
    if (!q || !text || !*text)
        return;

    if (dir_hint < -1) dir_hint = -1;
    if (dir_hint > 1)  dir_hint = 1;

    char clean_spk[S_CAPTION_SPEAKER_MAX];
    char clean_txt[S_CAPTION_TEXT_MAX];
    sub_copy_sanitized(speaker ? speaker : "", speaker ? strlen(speaker) : 0,
                       clean_spk, sizeof(clean_spk));
    sub_copy_sanitized(text, strlen(text), clean_txt, sizeof(clean_txt));
    if (!clean_txt[0])
        return;

    if (duration_sec <= 0.1f) {
        /* Estimate comfortable reading time (~16 chars/sec, min 1.8s, max 8.0s) */
        duration_sec = (float)strlen(clean_txt) / 16.0f;
        if (duration_sec < 1.8f) duration_sec = 1.8f;
        if (duration_sec > 8.0f) duration_sec = 8.0f;
    }
    if (hold_sec < 0.0f) hold_sec = 0.0f;
    if (hold_sec > 5.0f) hold_sec = 5.0f;

    uint64_t total_ms = (uint64_t)((duration_sec + hold_sec) * 1000.0f);
    if (total_ms < 500ULL)
        total_ms = 500ULL;

    /* Deduplicate identical active caption line by refreshing its expiration & direction */
    for (size_t i = 0; i < S_SUBTITLE_MAX_VISIBLE; i++) {
        s_subtitle_slot_t *s = &q->slots[i];
        if (s->active && s->expire_ms > now_ms &&
            strcmp(s->text, clean_txt) == 0 &&
            strcmp(s->speaker, clean_spk) == 0) {
            s->expire_ms = now_ms + total_ms;
            s->dir_hint = dir_hint;
            return;
        }
    }

    /* Pick first expired/inactive slot, or evict oldest active slot */
    int target = -1;
    uint64_t oldest_start = UINT64_MAX;
    for (size_t i = 0; i < S_SUBTITLE_MAX_VISIBLE; i++) {
        s_subtitle_slot_t *s = &q->slots[i];
        if (!s->active || s->expire_ms <= now_ms) {
            target = (int)i;
            break;
        }
        if (s->start_ms < oldest_start) {
            oldest_start = s->start_ms;
            target = (int)i;
        }
    }
    if (target < 0)
        target = 0;

    s_subtitle_slot_t *dst = &q->slots[target];
    snprintf(dst->speaker, sizeof(dst->speaker), "%s", clean_spk);
    snprintf(dst->text, sizeof(dst->text), "%s", clean_txt);
    dst->start_ms = now_ms;
    dst->expire_ms = now_ms + total_ms;
    dst->is_dialogue = is_dialogue;
    dst->dir_hint = dir_hint;
    dst->active = true;
}

void S_SubtitleQueue_Push(s_subtitle_queue_t *q,
                          const char *speaker,
                          const char *text,
                          float duration_sec,
                          float hold_sec,
                          bool is_dialogue,
                          uint64_t now_ms)
{
    S_SubtitleQueue_PushEx(q, speaker, text, duration_sec, hold_sec, is_dialogue, 0, now_ms);
}

int8_t S_Subtitle_ComputeDirectionHint(const float src_origin[3],
                                       const float listener_origin[3],
                                       const float listener_forward[3],
                                       const float listener_right[3])
{
    if (!src_origin || !listener_origin || !listener_forward || !listener_right)
        return 0;

    float dx = src_origin[0] - listener_origin[0];
    float dy = src_origin[1] - listener_origin[1];
    float dz = src_origin[2] - listener_origin[2];
    float dist = sqrtf(dx * dx + dy * dy + dz * dz);
    if (dist < 32.0f)
        return 0;

    dx /= dist;
    dy /= dist;
    dz /= dist;

    float fwd = dx * listener_forward[0] + dy * listener_forward[1] + dz * listener_forward[2];
    if (fwd > 0.707f)
        return 0; /* within ~45 deg front cone (on-screen) */

    float right = dx * listener_right[0] + dy * listener_right[1] + dz * listener_right[2];
    if (right < -0.20f)
        return -1;
    if (right > 0.20f)
        return 1;
    return 0;
}

void S_Subtitle_FormatView(const char *speaker,
                           const char *text,
                           int8_t dir_hint,
                           bool show_direction,
                           char *out_buf,
                           size_t out_size)
{
    if (!out_buf || out_size == 0)
        return;
    out_buf[0] = '\0';
    if (!text || !*text)
        return;

    const char *prefix = (show_direction && dir_hint < 0) ? "< " : "";
    const char *suffix = (show_direction && dir_hint > 0) ? " >" : "";
    if (speaker && speaker[0]) {
        snprintf(out_buf, out_size, "%s%s: %s%s", prefix, speaker, text, suffix);
    } else {
        snprintf(out_buf, out_size, "%s%s%s", prefix, text, suffix);
    }
}

size_t S_SubtitleQueue_GetVisible(s_subtitle_queue_t *q,
                                  int mode,
                                  uint64_t now_ms,
                                  s_subtitle_view_t *out_lines,
                                  size_t max_lines)
{
    if (!q || mode <= 0 || !out_lines || max_lines == 0)
        return 0;

    int indices[S_SUBTITLE_MAX_VISIBLE];
    size_t n = 0;

    for (size_t i = 0; i < S_SUBTITLE_MAX_VISIBLE; i++) {
        s_subtitle_slot_t *s = &q->slots[i];
        if (!s->active)
            continue;
        if (now_ms >= s->expire_ms) {
            s->active = false;
            continue;
        }
        if (mode == 1 && !s->is_dialogue)
            continue;
        indices[n++] = (int)i;
    }

    /* Sort oldest -> newest so lines stack stably from top to bottom */
    for (size_t i = 0; i < n; i++) {
        for (size_t j = i + 1; j < n; j++) {
            if (q->slots[indices[j]].start_ms < q->slots[indices[i]].start_ms) {
                int tmp = indices[i];
                indices[i] = indices[j];
                indices[j] = tmp;
            }
        }
    }

    size_t out_n = n < max_lines ? n : max_lines;
    for (size_t i = 0; i < out_n; i++) {
        const s_subtitle_slot_t *s = &q->slots[indices[i]];
        s_subtitle_view_t *v = &out_lines[i];
        snprintf(v->speaker, sizeof(v->speaker), "%s", s->speaker);
        snprintf(v->text, sizeof(v->text), "%s", s->text);
        v->is_dialogue = s->is_dialogue;
        v->dir_hint = s->dir_hint;

        uint64_t rem = s->expire_ms - now_ms;
        float alpha = 1.0f;
        if (rem < 400ULL)
            alpha = (float)rem / 400.0f;
        if (alpha < 0.0f) alpha = 0.0f;
        if (alpha > 1.0f) alpha = 1.0f;
        v->alpha = alpha;
    }
    return out_n;
}

/* =========================================================================
 * Engine integration (omitted in pure standalone unit tests)
 * ========================================================================= */
#ifndef FNTECH2_SUBTITLES_PURE_ONLY

#include "sound.h"
#include "common/game_profile.h"
#include "common/loc.h"
#include "format/heretic2.h"

static cvar_t               *cl_subtitles;
static cvar_t               *cl_subtitles_hold;
static cvar_t               *cl_subtitles_scale;
static cvar_t               *cl_subtitles_directional;
static s_caption_pack_t     g_caption_pack;
static s_subtitle_queue_t   g_subtitle_queue;
static bool                 g_subtitles_inited;

static void sub_load_json_vfs(const char *vpath)
{
    if (!FS_FileExists(vpath))
        return;
    void *data = NULL;
    int len = FS_LoadFile(vpath, &data);
    if (len <= 0 || !data) {
        if (data) FS_FreeFile(data);
        return;
    }
    char err[128] = { 0 };
    s_caption_pack_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    if (S_CaptionPack_ParseJson((const char *)data, (size_t)len, &tmp, err, sizeof(err))) {
        for (size_t i = 0; i < tmp.count; i++) {
            const s_caption_entry_t *e = &tmp.entries[i];
            S_CaptionPack_Add(&g_caption_pack, e->key, e->speaker, e->text,
                              e->duration_sec, e->is_dialogue);
        }
        Com_DPrintf("Subtitles: loaded %zu caption entries from %s\n", tmp.count, vpath);
        S_CaptionPack_Free(&tmp);
    } else {
        Com_WPrintf("Subtitles: failed to parse %s (%s)\n", vpath, err);
    }
    FS_FreeFile(data);
}

static void sub_index_heretic2_levelmsg(void)
{
    if (!Com_GameIsHeretic2() || !FS_FileExists("levelmsg.txt"))
        return;
    void *buf = NULL;
    int len = FS_LoadFile("levelmsg.txt", &buf);
    if (len <= 0 || !buf) {
        if (buf) FS_FreeFile(buf);
        return;
    }

    size_t indexed = 0;
    for (int id = 1; id <= 1024; id++) {
        char text[256] = { 0 };
        char wav[MAX_QPATH] = { 0 };
        if (!H2_LookupMessageLine((const char *)buf, (size_t)len, id,
                                  text, sizeof(text), wav, sizeof(wav))) {
            continue;
        }
        if (wav[0] && text[0]) {
            if (S_CaptionPack_Add(&g_caption_pack, wav, "", text, 0.0f, true))
                indexed++;
        }
    }
    FS_FreeFile(buf);
    if (indexed > 0)
        Com_DPrintf("Subtitles: indexed %zu Heretic II levelmsg.txt voice captions\n", indexed);
}

void S_Subtitles_Reload(void)
{
    S_CaptionPack_Free(&g_caption_pack);

    const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
    const char *key = (prof && prof->key) ? prof->key : "q2";
    const char *gamedir = fs_gamedir[0] ? fs_gamedir : (prof && prof->base_game ? prof->base_game : "baseq2");

    /* Load default pack first, then profile-specific overrides, then native hooks */
    sub_load_json_vfs("captions/default.json");

    char path[MAX_QPATH];
    if (Q_snprintf(path, sizeof(path), "games/%s/%s/captions/%s.json", key, gamedir, key) < sizeof(path))
        sub_load_json_vfs(path);
    if (Q_snprintf(path, sizeof(path), "captions/%s.json", key) < sizeof(path))
        sub_load_json_vfs(path);

    sub_index_heretic2_levelmsg();
}

static void S_Subtitles_Reload_f(void)
{
    S_Subtitles_Reload();
    Com_Printf("Subtitles: %zu caption entries active (cl_subtitles=%d).\n",
               g_caption_pack.count, cl_subtitles ? cl_subtitles->integer : 0);
}

static void S_Subtitles_Test_f(void)
{
    int8_t dir_hint = 0;
    bool is_dialogue = true;
    int first_arg = 1;
    if (Cmd_Argc() >= 2) {
        const char *tag = Cmd_Argv(1);
        if (!Q_stricmp(tag, "left") || !Q_stricmp(tag, "<")) {
            dir_hint = -1;
            is_dialogue = false;
            first_arg = 2;
        } else if (!Q_stricmp(tag, "right") || !Q_stricmp(tag, ">")) {
            dir_hint = 1;
            is_dialogue = false;
            first_arg = 2;
        } else if (!Q_stricmp(tag, "sfx")) {
            is_dialogue = false;
            first_arg = 2;
        }
    }
    int rem = Cmd_Argc() - first_arg;
    const char *spk = (rem >= 2) ? Cmd_Argv(first_arg) : (is_dialogue ? "Command" : "");
    const char *txt = (rem >= 2) ? Cmd_ArgsFrom(first_arg + 1)
                    : (rem == 1 ? Cmd_Argv(first_arg) : "Incoming Strogg transmission — stay alert.");
    S_Subtitles_PushEx(spk, txt, 4.0f, is_dialogue, dir_hint);
    Com_Printf("Subtitles: queued test caption (%s%s%s, dir=%d)\n",
               spk, spk[0] ? ": " : "", txt, (int)dir_hint);
}

static const cmdreg_t c_subtitles[] = {
    { "snd_subtitles_reload", S_Subtitles_Reload_f },
    { "subtitle_test", S_Subtitles_Test_f },
    { NULL }
};

void S_Subtitles_Init(void)
{
    cl_subtitles = Cvar_Get("cl_subtitles", "0", CVAR_ARCHIVE);
    cl_subtitles_hold = Cvar_Get("cl_subtitles_hold", "1.5", CVAR_ARCHIVE);
    cl_subtitles_scale = Cvar_Get("cl_subtitles_scale", "1.0", CVAR_ARCHIVE);
    cl_subtitles_directional = Cvar_Get("cl_subtitles_directional", "1", CVAR_ARCHIVE);
    S_SubtitleQueue_Clear(&g_subtitle_queue);
    if (!g_subtitles_inited) {
        Cmd_Register(c_subtitles);
        g_subtitles_inited = true;
    }
    S_Subtitles_Reload();
}

void S_Subtitles_Shutdown(void)
{
    S_CaptionPack_Free(&g_caption_pack);
    S_SubtitleQueue_Clear(&g_subtitle_queue);
    if (g_subtitles_inited) {
        Cmd_Deregister(c_subtitles);
        g_subtitles_inited = false;
    }
}

void S_Subtitles_OnRegistrationEnd(void)
{
    S_SubtitleQueue_Clear(&g_subtitle_queue);
    S_Subtitles_Reload();
}

static void sub_localize_if_token(const char *in, char *out, size_t out_sz)
{
    if (!in || !*in) {
        if (out && out_sz) out[0] = '\0';
        return;
    }
    if (in[0] == '$') {
        Loc_Localize(in, true, NULL, 0, out, out_sz);
        if (out[0])
            return;
    }
    Q_strlcpy(out, in, out_sz);
}

void S_Subtitles_PushEx(const char *speaker, const char *text, float duration_sec,
                        bool is_dialogue, int8_t dir_hint)
{
    if (!text || !*text)
        return;
    char loc_spk[S_CAPTION_SPEAKER_MAX];
    char loc_txt[S_CAPTION_TEXT_MAX];
    sub_localize_if_token(speaker ? speaker : "", loc_spk, sizeof(loc_spk));
    sub_localize_if_token(text, loc_txt, sizeof(loc_txt));

    float hold = cl_subtitles_hold ? Cvar_ClampValue(cl_subtitles_hold, 0.0f, 5.0f) : 1.5f;
    S_SubtitleQueue_PushEx(&g_subtitle_queue, loc_spk, loc_txt, duration_sec,
                           hold, is_dialogue, dir_hint, Sys_Milliseconds());
}

void S_Subtitles_Push(const char *speaker, const char *text, float duration_sec, bool is_dialogue)
{
    S_Subtitles_PushEx(speaker, text, duration_sec, is_dialogue, 0);
}

bool S_Subtitles_OnSoundPlayedEx(const char *sfx_name, float duration_sec,
                                 bool has_origin, const vec3_t src_origin,
                                 bool *out_is_dialogue)
{
    if (out_is_dialogue)
        *out_is_dialogue = false;
    if (!sfx_name || !*sfx_name)
        return false;

    const s_caption_entry_t *e = S_CaptionPack_Lookup(&g_caption_pack, sfx_name);
    if (!e)
        return false;

    if (out_is_dialogue)
        *out_is_dialogue = e->is_dialogue;

    if (cl_subtitles && cl_subtitles->integer > 0) {
        if (cl_subtitles->integer >= 2 || e->is_dialogue) {
            float dur = e->duration_sec > 0.0f ? e->duration_sec : duration_sec;
            int8_t dir_hint = 0;
            if (has_origin && src_origin && cl_subtitles->integer >= 2 &&
                (!cl_subtitles_directional || cl_subtitles_directional->integer != 0)) {
                dir_hint = S_Subtitle_ComputeDirectionHint(
                    src_origin, listener_origin, listener_forward, listener_right);
            }
            S_Subtitles_PushEx(e->speaker, e->text, dur, e->is_dialogue, dir_hint);
        }
    }
    return true;
}

bool S_Subtitles_OnSoundPlayed(const char *sfx_name, float duration_sec, bool *out_is_dialogue)
{
    return S_Subtitles_OnSoundPlayedEx(sfx_name, duration_sec, false, NULL, out_is_dialogue);
}

void S_Subtitles_FormatLine(const s_subtitle_line_t *line, char *out_buf, size_t out_size)
{
    if (!line || !out_buf || out_size == 0)
        return;
    bool show_dir = (!cl_subtitles_directional || cl_subtitles_directional->integer != 0);
    S_Subtitle_FormatView(line->speaker, line->text, line->dir_hint, show_dir, out_buf, out_size);
}

size_t S_Subtitles_GetVisible(s_subtitle_line_t *out_lines, size_t max_lines)
{
    if (!out_lines || max_lines == 0 || !cl_subtitles || cl_subtitles->integer <= 0)
        return 0;

    s_subtitle_view_t views[S_SUBTITLE_MAX_VISIBLE];
    size_t want = max_lines < S_SUBTITLE_MAX_VISIBLE ? max_lines : S_SUBTITLE_MAX_VISIBLE;
    size_t n = S_SubtitleQueue_GetVisible(&g_subtitle_queue,
                                          cl_subtitles->integer,
                                          Sys_Milliseconds(),
                                          views, want);
    for (size_t i = 0; i < n; i++) {
        Q_strlcpy(out_lines[i].speaker, views[i].speaker, sizeof(out_lines[i].speaker));
        Q_strlcpy(out_lines[i].text, views[i].text, sizeof(out_lines[i].text));
        out_lines[i].alpha = views[i].alpha;
        out_lines[i].is_dialogue = views[i].is_dialogue;
        out_lines[i].dir_hint = views[i].dir_hint;
    }
    return n;
}

void S_Subtitles_Clear(void)
{
    S_SubtitleQueue_Clear(&g_subtitle_queue);
}

#endif /* !FNTECH2_SUBTITLES_PURE_ONLY */
