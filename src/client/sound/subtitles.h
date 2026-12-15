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
 * Universal playback-driven dialogue subtitles / closed captions (AUD-04).
 *
 * Pure core (caption JSON sidecar parser, path normalization/lookup, and
 * timed queue with reading hold + fade) is directly unit-testable with
 * -DFNTECH2_SUBTITLES_PURE_ONLY=1.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S_CAPTION_MAX_FILE_BYTES    (512u * 1024u)
#define S_CAPTION_MAX_ENTRIES       2048u
#define S_CAPTION_KEY_MAX           128u
#define S_CAPTION_SPEAKER_MAX       64u
#define S_CAPTION_TEXT_MAX          256u
#define S_SUBTITLE_MAX_VISIBLE      4u

typedef struct {
    char    key[S_CAPTION_KEY_MAX];         /* normalized lowercase path without leading sound/ or ext */
    char    speaker[S_CAPTION_SPEAKER_MAX];
    char    text[S_CAPTION_TEXT_MAX];
    float   duration_sec;                   /* <= 0 means derive from audio duration / text length */
    bool    is_dialogue;
} s_caption_entry_t;

typedef struct {
    s_caption_entry_t   *entries;
    size_t              count;
    size_t              capacity;
    int32_t             *hash_slots;
    size_t              hash_cap;
} s_caption_pack_t;

typedef struct {
    char        speaker[S_CAPTION_SPEAKER_MAX];
    char        text[S_CAPTION_TEXT_MAX];
    uint64_t    start_ms;
    uint64_t    expire_ms;
    bool        is_dialogue;
    int8_t      dir_hint;   /* -1 = left '<', 0 = center/front, +1 = right '>' */
    bool        active;
} s_subtitle_slot_t;

typedef struct {
    s_subtitle_slot_t   slots[S_SUBTITLE_MAX_VISIBLE];
} s_subtitle_queue_t;

typedef struct {
    char    speaker[S_CAPTION_SPEAKER_MAX];
    char    text[S_CAPTION_TEXT_MAX];
    float   alpha;
    bool    is_dialogue;
    int8_t  dir_hint;
} s_subtitle_view_t;

/* Normalize a sound path into a canonical lookup key (lowercase, forward slash,
 * strips leading sound/ or sounds/ and trailing .wav/.ogg/.adp/.mp3). */
void S_Caption_NormalizeKey(const char *raw_path, char *out_key, size_t out_size);

void S_CaptionPack_Free(s_caption_pack_t *pack);

bool S_CaptionPack_Add(s_caption_pack_t *pack,
                       const char *key_or_path,
                       const char *speaker,
                       const char *text,
                       float duration_sec,
                       bool is_dialogue);

/* Strict bounds-checked JSON sidecar parser for captions/<profile>.json. */
bool S_CaptionPack_ParseJson(const char *json, size_t len,
                             s_caption_pack_t *out_pack,
                             char *err_buf, size_t err_size);

const s_caption_entry_t *S_CaptionPack_Lookup(const s_caption_pack_t *pack,
                                              const char *sfx_path);

void S_SubtitleQueue_Clear(s_subtitle_queue_t *q);

void S_SubtitleQueue_Push(s_subtitle_queue_t *q,
                          const char *speaker,
                          const char *text,
                          float duration_sec,
                          float hold_sec,
                          bool is_dialogue,
                          uint64_t now_ms);

void S_SubtitleQueue_PushEx(s_subtitle_queue_t *q,
                            const char *speaker,
                            const char *text,
                            float duration_sec,
                            float hold_sec,
                            bool is_dialogue,
                            int8_t dir_hint,
                            uint64_t now_ms);

/* AUD-05: Compute off-screen directional cue (-1='<', 0=center/front, +1='>')
 * for spatialized world SFX captions relative to listener forward/right axes. */
int8_t S_Subtitle_ComputeDirectionHint(const float src_origin[3],
                                       const float listener_origin[3],
                                       const float listener_forward[3],
                                       const float listener_right[3]);

/* Format a caption line with optional speaker prefix and '< ' / ' >' directional cue. */
void S_Subtitle_FormatView(const char *speaker,
                           const char *text,
                           int8_t dir_hint,
                           bool show_direction,
                           char *out_buf,
                           size_t out_size);

/* Retrieve currently visible lines sorted oldest-to-newest with smooth fade-out alpha. */
size_t S_SubtitleQueue_GetVisible(s_subtitle_queue_t *q,
                                  int mode, /* 0=off, 1=dialogue, 2=all */
                                  uint64_t now_ms,
                                  s_subtitle_view_t *out_lines,
                                  size_t max_lines);

#ifdef __cplusplus
}
#endif
