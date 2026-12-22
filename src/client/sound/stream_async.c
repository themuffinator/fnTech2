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

#include "stream_async.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
typedef CRITICAL_SECTION s_stream_mutex_t;
static bool sm_init(s_stream_mutex_t *m)    { InitializeCriticalSection(m); return true; }
static void sm_destroy(s_stream_mutex_t *m) { DeleteCriticalSection(m); }
static void sm_lock(s_stream_mutex_t *m)    { EnterCriticalSection(m); }
static void sm_unlock(s_stream_mutex_t *m)  { LeaveCriticalSection(m); }
#else
#include <pthread.h>
typedef pthread_mutex_t s_stream_mutex_t;
static bool sm_init(s_stream_mutex_t *m)    { return pthread_mutex_init(m, NULL) == 0; }
static void sm_destroy(s_stream_mutex_t *m) { pthread_mutex_destroy(m); }
static void sm_lock(s_stream_mutex_t *m)    { pthread_mutex_lock(m); }
static void sm_unlock(s_stream_mutex_t *m)  { pthread_mutex_unlock(m); }
#endif

struct s_async_stream_ring_s {
    s_stream_mutex_t        lock;
    s_async_pcm_block_t     *blocks;
    uint32_t                max_blocks;
    uint32_t                head;
    uint32_t                tail;
    uint32_t                count;
    uint32_t                generation;
    bool                    eof;
    bool                    had_error;
};

s_async_stream_ring_t *S_AsyncStream_Create(uint32_t max_blocks)
{
    if (max_blocks == 0)
        max_blocks = S_ASYNC_STREAM_LOOKAHEAD_BLOCKS;
    if (max_blocks > 16u)
        max_blocks = 16u;

    s_async_stream_ring_t *r = (s_async_stream_ring_t *)calloc(1, sizeof(*r));
    if (!r)
        return NULL;
    r->blocks = (s_async_pcm_block_t *)calloc(max_blocks, sizeof(*r->blocks));
    if (!r->blocks || !sm_init(&r->lock)) {
        free(r->blocks);
        free(r);
        return NULL;
    }
    r->max_blocks = max_blocks;
    r->generation = 1u;
    return r;
}

void S_AsyncStream_Destroy(s_async_stream_ring_t *ring)
{
    if (!ring)
        return;
    sm_lock(&ring->lock);
    for (uint32_t i = 0; i < ring->max_blocks; i++) {
        free(ring->blocks[i].pcm);
        ring->blocks[i].pcm = NULL;
    }
    free(ring->blocks);
    ring->blocks = NULL;
    sm_unlock(&ring->lock);
    sm_destroy(&ring->lock);
    free(ring);
}

uint32_t S_AsyncStream_Reset(s_async_stream_ring_t *ring)
{
    if (!ring)
        return 0;
    sm_lock(&ring->lock);
    ring->head = 0;
    ring->tail = 0;
    ring->count = 0;
    ring->eof = false;
    ring->had_error = false;
    ring->generation++;
    if (ring->generation == 0)
        ring->generation = 1u;
    uint32_t gen = ring->generation;
    sm_unlock(&ring->lock);
    return gen;
}

uint32_t S_AsyncStream_GetGeneration(s_async_stream_ring_t *ring)
{
    if (!ring)
        return 0;
    sm_lock(&ring->lock);
    uint32_t gen = ring->generation;
    sm_unlock(&ring->lock);
    return gen;
}

uint32_t S_AsyncStream_WritableGeneration(s_async_stream_ring_t *ring)
{
    if (!ring)
        return 0;
    sm_lock(&ring->lock);
    bool writable = ring->count < ring->max_blocks && !ring->eof && !ring->had_error;
    uint32_t gen = writable ? ring->generation : 0;
    sm_unlock(&ring->lock);
    return gen;
}

uint32_t S_AsyncStream_BufferedCount(s_async_stream_ring_t *ring)
{
    if (!ring)
        return 0;
    sm_lock(&ring->lock);
    uint32_t c = ring->count;
    sm_unlock(&ring->lock);
    return c;
}

uint32_t S_AsyncStream_FreeCount(s_async_stream_ring_t *ring)
{
    if (!ring)
        return 0;
    sm_lock(&ring->lock);
    uint32_t f = ring->max_blocks - ring->count;
    sm_unlock(&ring->lock);
    return f;
}

size_t S_AsyncStream_AllocatedBytes(s_async_stream_ring_t *ring)
{
    if (!ring)
        return 0;
    sm_lock(&ring->lock);
    size_t total = 0;
    for (uint32_t i = 0; i < ring->max_blocks; i++)
        total += ring->blocks[i].capacity;
    sm_unlock(&ring->lock);
    return total;
}

bool S_AsyncStream_Push(s_async_stream_ring_t *ring,
                        uint32_t generation,
                        const void *pcm,
                        size_t bytes,
                        int samples,
                        int sample_rate,
                        int width,
                        int channels)
{
    if (!ring || !pcm || samples <= 0 || sample_rate <= 0 ||
        (width != 1 && width != 2 && width != 4) ||
        (channels != 1 && channels != 2))
        return false;
    size_t frame_bytes = (size_t)width * (size_t)channels;
    if ((size_t)samples > SIZE_MAX / frame_bytes || bytes != (size_t)samples * frame_bytes)
        return false;

    sm_lock(&ring->lock);
    if (generation != ring->generation || ring->count >= ring->max_blocks ||
        ring->eof || ring->had_error) {
        sm_unlock(&ring->lock);
        return false;
    }

    s_async_pcm_block_t *blk = &ring->blocks[ring->tail];
    if (blk->capacity < bytes) {
        uint8_t *nb = (uint8_t *)realloc(blk->pcm, bytes);
        if (!nb) {
            sm_unlock(&ring->lock);
            return false;
        }
        blk->pcm = nb;
        blk->capacity = bytes;
    }

    memcpy(blk->pcm, pcm, bytes);
    blk->bytes = bytes;
    blk->samples = samples;
    blk->sample_rate = sample_rate;
    blk->width = width;
    blk->channels = channels;
    blk->generation = generation;

    ring->tail = (ring->tail + 1u) % ring->max_blocks;
    ring->count++;
    sm_unlock(&ring->lock);
    return true;
}

bool S_AsyncStream_Pop(s_async_stream_ring_t *ring,
                       void *out_pcm,
                       size_t out_cap,
                       size_t *out_bytes,
                       int *out_samples,
                       int *out_sample_rate,
                       int *out_width,
                       int *out_channels)
{
    if (!ring || !out_pcm || out_cap == 0)
        return false;

    sm_lock(&ring->lock);
    if (ring->count == 0) {
        sm_unlock(&ring->lock);
        return false;
    }

    s_async_pcm_block_t *blk = &ring->blocks[ring->head];
    if (out_cap < blk->bytes) {
        sm_unlock(&ring->lock);
        return false;
    }
    memcpy(out_pcm, blk->pcm, blk->bytes);

    if (out_bytes) *out_bytes = blk->bytes;
    if (out_samples) *out_samples = blk->samples;
    if (out_sample_rate) *out_sample_rate = blk->sample_rate;
    if (out_width) *out_width = blk->width;
    if (out_channels) *out_channels = blk->channels;

    ring->head = (ring->head + 1u) % ring->max_blocks;
    ring->count--;
    sm_unlock(&ring->lock);
    return true;
}

const s_async_pcm_block_t *S_AsyncStream_Peek(s_async_stream_ring_t *ring)
{
    if (!ring)
        return NULL;

    sm_lock(&ring->lock);
    if (ring->count == 0) {
        sm_unlock(&ring->lock);
        return NULL;
    }
    const s_async_pcm_block_t *blk = &ring->blocks[ring->head];
    sm_unlock(&ring->lock);
    return blk;
}

bool S_AsyncStream_Consume(s_async_stream_ring_t *ring)
{
    if (!ring)
        return false;

    sm_lock(&ring->lock);
    if (ring->count == 0) {
        sm_unlock(&ring->lock);
        return false;
    }
    ring->head = (ring->head + 1u) % ring->max_blocks;
    ring->count--;
    sm_unlock(&ring->lock);
    return true;
}

void S_AsyncStream_SetEof(s_async_stream_ring_t *ring, uint32_t generation, bool eof, bool had_error)
{
    if (!ring)
        return;
    sm_lock(&ring->lock);
    if (generation == ring->generation) {
        ring->eof = eof;
        ring->had_error = had_error;
    }
    sm_unlock(&ring->lock);
}

void S_AsyncStream_GetStatus(s_async_stream_ring_t *ring, bool *out_eof, bool *out_error)
{
    if (!ring) {
        if (out_eof) *out_eof = false;
        if (out_error) *out_error = false;
        return;
    }
    sm_lock(&ring->lock);
    if (out_eof) *out_eof = ring->eof;
    if (out_error) *out_error = ring->had_error;
    sm_unlock(&ring->lock);
}
