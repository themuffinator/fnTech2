/*
Copyright (C) 1997-2001 Id Software, Inc.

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

#include "shared/shared.h"
#include "common/mem_budget.h"
#include "system/hunk.h"
#include <windows.h>

static DWORD pagesize;

void Hunk_Init(void)
{
    SYSTEM_INFO si = { 0 };

    GetSystemInfo(&si);
    pagesize = si.dwPageSize;
    Q_assert(pagesize && !(pagesize & (pagesize - 1)));
}

void Hunk_Begin(memhunk_t *hunk, size_t maxsize)
{
    Q_assert(maxsize <= SIZE_MAX - (pagesize - 1));

    // reserve a huge chunk of memory, but don't commit any yet.
    // On 32-bit VA pressure, gracefully step down the reservation size by
    // halves before failing fatally so large maps/packs degrade instead of crashing.
    hunk->cursize = 0;
    hunk->mapped = 0;
    size_t attempt = Q_ALIGN(maxsize, (size_t)pagesize);
    const size_t min_floor = min(attempt, (size_t)Q_ALIGN(256u * 1024u, (size_t)pagesize));
    hunk->base = NULL;

    for (;;) {
        hunk->maxsize = attempt;
        hunk->base = VirtualAlloc(NULL, hunk->maxsize, MEM_RESERVE, PAGE_NOACCESS);
        if (hunk->base)
            break;
        if (attempt <= min_floor)
            break;
        size_t next = Q_ALIGN(attempt / 2u, (size_t)pagesize);
        if (next < min_floor)
            next = min_floor;
        if (next == attempt)
            break;
        attempt = next;
    }

    if (!hunk->base)
        Com_Error(ERR_FATAL,
                  "VirtualAlloc reserve %zu bytes failed with error %lu",
                  hunk->maxsize, GetLastError());

    if (hunk->maxsize < Q_ALIGN(maxsize, (size_t)pagesize)) {
        Com_MemBudget_NoteOOMFallback("win32-hunk");
        Com_WPrintf("Hunk_Begin: stepped down VA reservation from %zu to %zu bytes under address-space pressure.\n",
                    maxsize, hunk->maxsize);
    }
}

void *Hunk_TryAlloc(memhunk_t *hunk, size_t size, size_t align)
{
    Q_assert(size <= SIZE_MAX - (align - 1));
    Q_assert(hunk->cursize <= hunk->maxsize);

    // round to cacheline
    size = Q_ALIGN(size, align);
    if (size > hunk->maxsize - hunk->cursize)
        return NULL;

    size_t new_cur = hunk->cursize + size;

    // Commit pages only when crossing the committed high-water mark so
    // repeated allocations within already-committed pages skip kernel syscalls.
    if (new_cur > hunk->mapped) {
        size_t commit_to = Q_ALIGN(new_cur, (size_t)pagesize);
        if (commit_to > hunk->maxsize)
            commit_to = hunk->maxsize;
        if (!VirtualAlloc((byte *)hunk->base + hunk->mapped,
                          commit_to - hunk->mapped, MEM_COMMIT, PAGE_READWRITE)) {
            Com_MemBudget_NoteOOMFallback("win32-hunk-commit");
            return NULL;
        }
        hunk->mapped = commit_to;
    }

    void *buf = (byte *)hunk->base + hunk->cursize;
    hunk->cursize = new_cur;
    return buf;
}

void *Hunk_Alloc(memhunk_t *hunk, size_t size, size_t align)
{
    void *buf = Hunk_TryAlloc(hunk, size, align);
    if (!buf)
        Com_Error(ERR_FATAL, "%s: couldn't allocate %zu bytes", __func__, size);
    return buf;
}

void Hunk_FreeToWatermark(memhunk_t *hunk, size_t size)
{
    Q_assert(size <= hunk->cursize);

    size_t newsize = Q_ALIGN(size, (size_t)pagesize);
    if (newsize < hunk->mapped) {
        Q_assert(hunk->base);
        Q_assert(newsize <= hunk->maxsize);
        VirtualFree((byte *)hunk->base + newsize, hunk->mapped - newsize, MEM_DECOMMIT);
        hunk->mapped = newsize;
    }

    hunk->cursize = size;
}

void Hunk_End(memhunk_t *hunk)
{
    Q_assert(hunk->cursize <= hunk->maxsize);

    // for statistics
    hunk->mapped = Q_ALIGN(hunk->cursize, (size_t)pagesize);
}

void Hunk_Free(memhunk_t *hunk)
{
    if (hunk->base && !VirtualFree(hunk->base, 0, MEM_RELEASE))
        Com_Error(ERR_FATAL, "VirtualFree failed with error %lu", GetLastError());

    memset(hunk, 0, sizeof(*hunk));
}
