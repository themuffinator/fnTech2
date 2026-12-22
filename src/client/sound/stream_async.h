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
 * Bounded 3-block lookahead PCM ring for worker-thread async audio streaming (AUD-04).
 *
 * Keeps a single-producer (PERF-12 job worker) / single-consumer (main thread
 * OGG_Update) thread-safe block queue with generation-tagged cancellation so
 * track starts, switches, stops, and sample-rate changes never hitch or race.
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define S_ASYNC_STREAM_LOOKAHEAD_BLOCKS     3u

typedef struct {
    uint8_t     *pcm;
    size_t      capacity;
    size_t      bytes;
    int         samples;
    int         sample_rate;
    int         width;
    int         channels;
    uint32_t    generation;
} s_async_pcm_block_t;

typedef struct s_async_stream_ring_s s_async_stream_ring_t;

s_async_stream_ring_t *S_AsyncStream_Create(uint32_t max_blocks);
void S_AsyncStream_Destroy(s_async_stream_ring_t *ring);

/* Advance generation and discard queued blocks (called on stop/track switch). */
uint32_t S_AsyncStream_Reset(s_async_stream_ring_t *ring);

uint32_t S_AsyncStream_GetGeneration(s_async_stream_ring_t *ring);
/* Snapshot the generation and queue state under one lock. A full or finished
 * stream returns zero so the caller can skip scheduling a decode job. */
uint32_t S_AsyncStream_WritableGeneration(s_async_stream_ring_t *ring);
uint32_t S_AsyncStream_BufferedCount(s_async_stream_ring_t *ring);
uint32_t S_AsyncStream_FreeCount(s_async_stream_ring_t *ring);
size_t S_AsyncStream_AllocatedBytes(s_async_stream_ring_t *ring);

/* Queue one complete interleaved mono/stereo block (8/16-bit or float).
 * Returns false for invalid PCM, stale generation, a full ring, or OOM. */
bool S_AsyncStream_Push(s_async_stream_ring_t *ring,
                        uint32_t generation,
                        const void *pcm,
                        size_t bytes,
                        int samples,
                        int sample_rate,
                        int width,
                        int channels);

/* Copy the oldest block. If the destination is too small, return false
 * and leave the block queued so the caller can retry. */
bool S_AsyncStream_Pop(s_async_stream_ring_t *ring,
                       void *out_pcm,
                       size_t out_cap,
                       size_t *out_bytes,
                       int *out_samples,
                       int *out_sample_rate,
                       int *out_width,
                       int *out_channels);

/* AUD-05: Zero-copy single-consumer handoff.
 * S_AsyncStream_Peek returns a pointer to the oldest queued block (valid until
 * S_AsyncStream_Consume, S_AsyncStream_Reset, or S_AsyncStream_Destroy on the
 * consumer thread; producer never overwrites head while count > 0). */
const s_async_pcm_block_t *S_AsyncStream_Peek(s_async_stream_ring_t *ring);
bool S_AsyncStream_Consume(s_async_stream_ring_t *ring);

void S_AsyncStream_SetEof(s_async_stream_ring_t *ring, uint32_t generation, bool eof, bool had_error);
void S_AsyncStream_GetStatus(s_async_stream_ring_t *ring, bool *out_eof, bool *out_error);

#ifdef __cplusplus
}
#endif
