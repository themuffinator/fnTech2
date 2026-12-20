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
*/

#ifndef SERVER_ANTILAG_H
#define SERVER_ANTILAG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SV_ANTILAG_HISTORY_FRAMES 32
#define SV_ANTILAG_MAX_CLIENTS    256

typedef struct {
    unsigned    time_ms;
    float       origin[3];
    float       mins[3];
    float       maxs[3];
    bool        valid;
} sv_antilag_sample_t;

typedef struct {
    sv_antilag_sample_t samples[SV_ANTILAG_HISTORY_FRAMES];
    int                 head;
    int                 count;
} sv_antilag_history_t;

/* Pure unit-testable history ring & interpolation primitives */
void SV_Antilag_HistoryReset(sv_antilag_history_t *h);
void SV_Antilag_HistoryPush(sv_antilag_history_t *h, unsigned time_ms,
                            const float origin[3], const float mins[3],
                            const float maxs[3]);
/* Sample historical pose at target_time_ms (linearly interpolated between
 * bracketing frames, clamped to oldest/newest valid sample). */
bool SV_Antilag_HistorySample(const sv_antilag_history_t *h, unsigned target_time_ms,
                              float out_origin[3], float out_mins[3], float out_maxs[3]);
/* Compute effective rewind duration clamped to [0, max_ms]. */
unsigned SV_Antilag_ClampRewindMs(int ping_ms, int max_ms);
/* Compute effective rewind duration with optional nudge offset (clamped [-50, +50]) and [0, max_ms]. */
unsigned SV_Antilag_ComputeRewindMs(int ping_ms, int nudge_ms, int max_ms);

#ifndef FNTECH2_ANTILAG_PURE_ONLY
struct client_s;
struct edict_s;

void SV_Antilag_Init(void);
void SV_Antilag_Reset(void);
void SV_Antilag_ResetClient(int slot);
void SV_Antilag_RecordFrame(void);
/* Temporarily rewind other live players' bounding boxes for shooter's ClientThink.
 * Returns true if any players were rewound (caller MUST call SV_Antilag_Restore). */
bool SV_Antilag_BeginRewind(const struct client_s *shooter, const struct edict_s *shooter_edict);
void SV_Antilag_Restore(void);
#endif

#ifdef __cplusplus
}
#endif

#endif /* SERVER_ANTILAG_H */
