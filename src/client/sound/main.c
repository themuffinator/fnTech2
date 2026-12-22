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
// snd_main.c -- common sound functions

#include "sound.h"
#include "budget.h"
#include "qal_hotplug.h"
#include "client/gamepad.h"
#if USE_OPENAL
#include "qal.h"
#endif
#include "common/game_profile.h"
#include "common/mem_budget.h"
#include "q1/q1_client.h"
#include "renderer/asset_residency.h"

// =======================================================================
// Internal sound data & structures
// =======================================================================

unsigned    s_registration_sequence;

channel_t   *s_channels;
int         s_numchannels, s_maxchannels;

sndstarted_t    s_started;
bool            s_active;
bool            s_supports_float;
const sndapi_t  *s_api;

vec3_t      listener_origin;
vec3_t      listener_forward;
vec3_t      listener_right;
vec3_t      listener_up;
int         listener_entnum;

bool        s_registering;

int         s_paintedtime;  // sample PAIRS

// during registration it is possible to have more sounds
// than could actually be referenced during gameplay,
// because we don't want to free anything until we are
// sure we won't need it.
#define     MAX_SFX     (MAX_SOUNDS*2)
#define     SFX_HASH_SIZE 512
static sfx_t        known_sfx[MAX_SFX];
static int          num_sfx;
static int16_t      sfx_hash_head[SFX_HASH_SIZE];
static int16_t      sfx_hash_next[MAX_SFX];
static bool         sfx_hash_inited;

static void S_SfxHashReset(void)
{
    for (int i = 0; i < SFX_HASH_SIZE; i++)
        sfx_hash_head[i] = -1;
    for (int i = 0; i < MAX_SFX; i++)
        sfx_hash_next[i] = -1;
    sfx_hash_inited = true;
}

static void S_SfxHashInsert(int idx, const char *name)
{
    if (!sfx_hash_inited)
        S_SfxHashReset();
    unsigned b = FS_HashPath(name, SFX_HASH_SIZE);
    sfx_hash_next[idx] = sfx_hash_head[b];
    sfx_hash_head[b] = (int16_t)idx;
}

static void S_SfxHashRemove(int idx, const char *name)
{
    if (!sfx_hash_inited || !name[0])
        return;
    unsigned b = FS_HashPath(name, SFX_HASH_SIZE);
    int16_t *pp = &sfx_hash_head[b];
    while (*pp != -1) {
        if (*pp == (int16_t)idx) {
            *pp = sfx_hash_next[idx];
            sfx_hash_next[idx] = -1;
            return;
        }
        pp = &sfx_hash_next[*pp];
    }
}

#define     MAX_PLAYSOUNDS  128
playsound_t s_playsounds[MAX_PLAYSOUNDS];
list_t      s_freeplays;
list_t      s_pendingplays;

cvar_t      *s_volume;
cvar_t      *s_ambient;
static cvar_t   *s_volume_weapons;
static cvar_t   *s_volume_footsteps;
static cvar_t   *s_volume_items;
static cvar_t   *s_volume_chat;
static cvar_t   *s_volume_hitsound;
#if USE_DEBUG
cvar_t      *s_show;
#endif
cvar_t      *s_underwater;
cvar_t      *s_underwater_gain_hf;
cvar_t      *s_num_channels;
cvar_t      *s_bsp_soundpos;
cvar_t      *s_dialogueVolume;
cvar_t      *s_dialogueDucking;
cvar_t      *s_memoryBudgetMB;
cvar_t      *s_asyncSfxPreload;

static cvar_t   *s_enable;
static cvar_t   *s_auto_focus;
static cvar_t   *s_muteWhenUnfocused;
static bool     s_syncing_focus_cvars;

static uint64_t s_lru_seq_counter;
static size_t   s_resident_sfx_bytes;
static size_t   s_peak_sfx_bytes;
static unsigned s_evicted_count;
static unsigned s_trim_count;
static s_loop_reload_t s_loop_reload;
static unsigned s_last_loop_check;
static unsigned s_loop_reload_count;
static bool     s_check_evicted_loops;
static bool     s_in_local_sound_call;
static float    s_dialogue_duck_gain = 1.0f;

// =======================================================================
// Console functions
// =======================================================================

static void S_SoundInfo_f(void)
{
    if (!s_started) {
        Com_Printf("Sound system not started.\n");
        return;
    }

    s_api->sound_info();
    int level = s_auto_focus ? S_ClampFocusLevel(s_auto_focus->integer) : ACT_ACTIVATED;
    Com_Printf("Sound focus policy: %s (s_auto_focus=%d, s_muteWhenUnfocused=%d, active=%s)\n",
               S_FocusPolicyToString(level),
               level,
               s_muteWhenUnfocused ? (s_muteWhenUnfocused->integer ? 1 : 0) : 1,
               s_active ? "yes" : "silenced");
}

bool S_IsListenerUnderWater(void)
{
    if (!s_underwater || !s_underwater->integer)
        return false;
    if (Com_GameUsesQ1Runtime())
        return Q1_CL_IsListenerUnderwater();
    return cls.state == ca_active &&
           ((cl.frame.ps.rdflags | cl.predicted_rdflags) & RDF_UNDERWATER) != 0;
}

bool S_IsSfxInUse(const sfx_t *sfx)
{
    if (!sfx)
        return false;
    if (s_channels) {
        for (int i = 0; i < s_numchannels; i++) {
            if (s_channels[i].sfx == sfx)
                return true;
        }
    }
    playsound_t *ps;
    LIST_FOR_EACH(playsound_t, ps, &s_pendingplays, entry) {
        if (ps->sfx == sfx)
            return true;
    }
    return false;
}

static void S_EvictSfxCacheOnly(sfx_t *sfx)
{
    if (!sfx || !sfx->cache)
        return;
    size_t sz = (size_t)sfx->cache->size;
    if (s_resident_sfx_bytes >= sz)
        s_resident_sfx_bytes -= sz;
    else
        s_resident_sfx_bytes = 0;
    if (s_started && s_api && s_api->delete_sfx)
        s_api->delete_sfx(sfx);
    Z_Free(sfx->cache);
    sfx->cache = NULL;
    sfx->error = Q_ERR_SUCCESS;
}

static size_t S_AudioBudgetTarget(bool aggressive_trim)
{
    int pressure = (int)Com_MemBudget_GetLiveState(NULL, NULL);
    int budget_mb = s_memoryBudgetMB ? s_memoryBudgetMB->integer : 64;
    return S_AudioBudget_EffectiveTargetBytes(budget_mb, pressure, aggressive_trim);
}

/* A sample can back many simultaneous voices and pending plays. Count it
 * only once, using the same protection set for admission and eviction. */
static size_t S_MarkProtectedSfx(uint8_t *bits, const sfx_t *sfx)
{
    if (!sfx || sfx < known_sfx || sfx >= known_sfx + num_sfx)
        return 0;
    int index = (int)(sfx - known_sfx);
    uint8_t mask = (uint8_t)(1u << (index & 7));
    if (bits[index >> 3] & mask)
        return 0;
    bits[index >> 3] |= mask;
    return sfx->cache ? (size_t)sfx->cache->size : 0;
}

static size_t S_MarkActiveSounds(uint8_t *bits)
{
    size_t bytes = 0;
    if (s_channels) {
        for (int i = 0; i < s_numchannels; i++)
            bytes += S_MarkProtectedSfx(bits, s_channels[i].sfx);
    }
    playsound_t *ps;
    LIST_FOR_EACH(playsound_t, ps, &s_pendingplays, entry)
        bytes += S_MarkProtectedSfx(bits, ps->sfx);
    return bytes;
}

static size_t S_EnforceAudioBudget(bool aggressive_trim, const sfx_t *protected_sfx)
{
    if (!s_started || num_sfx <= 0)
        return 0;

    size_t target = S_AudioBudgetTarget(aggressive_trim);

    if (s_resident_sfx_bytes > s_peak_sfx_bytes)
        s_peak_sfx_bytes = s_resident_sfx_bytes;

    /* Fast O(1) path: under budget and not forced to trim all idle samples. */
    bool evict_all_idle = aggressive_trim && target == 0;
    if (!evict_all_idle && (target == 0 || s_resident_sfx_bytes <= target))
        return 0;

    uint8_t in_use_bits[(MAX_SFX + 7) / 8] = { 0 };
    S_MarkActiveSounds(in_use_bits);
    S_MarkProtectedSfx(in_use_bits, protected_sfx);

    s_budget_item_t *items = Z_Malloc((size_t)num_sfx * sizeof(*items));
    int *evict_slots = Z_Malloc((size_t)num_sfx * sizeof(*evict_slots));
    size_t nitems = 0;
    size_t total_resident = 0;

    for (int i = 0; i < num_sfx; i++) {
        sfx_t *sfx = &known_sfx[i];
        if (!sfx->name[0] || !sfx->cache)
            continue;
        size_t sz = (size_t)sfx->cache->size;
        total_resident += sz;
        items[nitems].slot_index = i;
        items[nitems].bytes = sz;
        items[nitems].last_used_seq = sfx->last_used_seq;
        items[nitems].in_use = ((in_use_bits[i >> 3] & (1u << (i & 7))) != 0);
        items[nitems].prior_level = (sfx->registration_sequence != s_registration_sequence);
        nitems++;
    }

    s_resident_sfx_bytes = total_resident;
    if (total_resident > s_peak_sfx_bytes)
        s_peak_sfx_bytes = total_resident;

    size_t freed_bytes = 0;
    if (nitems > 0) {
        size_t n_evict = S_AudioBudget_SelectEvictions(items, nitems, target,
                                                       evict_all_idle,
                                                       evict_slots, nitems, &freed_bytes);
        for (size_t k = 0; k < n_evict; k++) {
            int idx = evict_slots[k];
            if (idx >= 0 && idx < num_sfx) {
                known_sfx[idx].evicted_bytes = (unsigned)known_sfx[idx].cache->size;
                S_EvictSfxCacheOnly(&known_sfx[idx]);
                s_evicted_count++;
            }
        }
        if (n_evict > 0) {
            s_trim_count++;
            Com_DPrintf("Sound budget: evicted %zu idle sample(s) (%.2f MiB freed, budget=%zu MiB)\n",
                        n_evict, (double)freed_bytes / (1024.0 * 1024.0),
                        target / (1024u * 1024u));
        }
    }
    Z_Free(evict_slots);
    Z_Free(items);
    return freed_bytes;
}

void S_SyncResidencyToRenderer(void)
{
    s_residency_stats_t st;
    S_GetResidencyStats(&st);
    R_AssetResidency_SetCategory(R_ASSET_CAT_AUDIO,
                                 (uint64_t)(st.resident_sfx_bytes + st.stream_ring_bytes),
                                 0,
                                 st.resident_sfx_count,
                                 st.evicted_count, (uint64_t)st.budget_bytes);
}

float S_GetDialogueDuckGain(void)
{
    if (!Com_GameSupportsDialogueDucking())
        return 1.0f;
    return s_dialogue_duck_gain;
}

void S_OnSfxCached(sfx_t *sfx)
{
    if (!sfx)
        return;
    sfx->last_used_ms = Sys_Milliseconds();
    sfx->last_used_seq = ++s_lru_seq_counter;
    if (sfx->cache) {
        sfx->evicted_bytes = 0;
        s_resident_sfx_bytes += (size_t)sfx->cache->size;
        if (s_resident_sfx_bytes > s_peak_sfx_bytes)
            s_peak_sfx_bytes = s_resident_sfx_bytes;
    }
    if (!s_registering) {
        S_EnforceAudioBudget(false, sfx);
        S_SyncResidencyToRenderer();
    }
}

void S_TrimMemory(bool aggressive)
{
    if (!s_started)
        return;
    size_t freed = S_EnforceAudioBudget(aggressive, NULL);
    S_SyncResidencyToRenderer();
    if (aggressive) {
        Com_Printf("Sound memory trim: freed %.2f MiB of idle samples (active voices preserved).\n",
                   (double)freed / (1024.0 * 1024.0));
    }
}

void S_GetResidencyStats(s_residency_stats_t *out)
{
    if (!out)
        return;
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < num_sfx; i++) {
        const sfx_t *sfx = &known_sfx[i];
        if (!sfx->name[0])
            continue;
        out->total_sfx_slots++;
        if (sfx->cache) {
            out->resident_sfx_bytes += (size_t)sfx->cache->size;
            out->resident_sfx_count++;
        }
    }
    if (out->resident_sfx_bytes > s_peak_sfx_bytes)
        s_peak_sfx_bytes = out->resident_sfx_bytes;
    out->stream_ring_bytes = OGG_GetStreamRingBytes();
    out->budget_bytes = S_AudioBudgetTarget(false);
    out->peak_sfx_bytes = s_peak_sfx_bytes;
    out->evicted_count = s_evicted_count;
    out->trim_count = s_trim_count;
}

static void S_SoundList_f(void)
{
    int     i, count;
    sfx_t   *sfx;
    sfxcache_t  *sc;
    size_t  total;

    total = count = 0;
    for (sfx = known_sfx, i = 0; i < num_sfx; i++, sfx++) {
        if (!sfx->name[0])
            continue;
        sc = sfx->cache;
        if (sc) {
            total += sc->size;
            bool active = S_IsSfxInUse(sfx);
            const char *bus_tag = S_Acoustics_IsUiDryPath(sfx->name) ? "UI"
                                : (S_Acoustics_IsDialoguePath(sfx->name) ? "VO" : "3D");
            Com_Printf("%c%c[%s] (%2db) (%dch) %7i : %s\n",
                       sc->loopstart >= 0 ? 'L' : ' ',
                       active ? '*' : ' ',
                       bus_tag, sc->width * 8, sc->channels, sc->size, sfx->name);
        } else {
            if (sfx->name[0] == '*')
                Com_Printf("      placeholder : %s\n", sfx->name);
            else if (sfx->error)
                Com_Printf("      not loaded  : %s (%s)\n",
                           sfx->name, Q_ErrorString(sfx->error));
            else
                Com_Printf("      evicted/idle: %s\n", sfx->name);
        }
        count++;
    }
    s_residency_stats_t st;
    S_GetResidencyStats(&st);
    Com_Printf("Total sounds: %d (%u resident, %d slots)\n", count, st.resident_sfx_count, num_sfx);
    Com_Printf("Audio residency: %.2f MiB sfx + %.2f MiB stream ring (budget: %s, peak: %.2f MiB, evictions: %u, loop reloads: %u)\n",
               (double)total / (1024.0 * 1024.0),
               (double)st.stream_ring_bytes / (1024.0 * 1024.0),
               st.budget_bytes ? va("%.2f MiB", (double)st.budget_bytes / (1024.0 * 1024.0)) : "unlimited",
               (double)st.peak_sfx_bytes / (1024.0 * 1024.0),
               st.evicted_count, s_loop_reload_count);
}

static void S_Trim_f(void)
{
    S_TrimMemory(true);
}

static void S_SoundDevices_f(void)
{
#if USE_OPENAL
    QAL_PrintDeviceList();
#else
    Com_Printf("OpenAL support is not compiled in.\n");
#endif
}

static const cmdreg_t c_sound[] = {
    { "stopsound", S_StopAllSounds },
    { "soundlist", S_SoundList_f },
    { "listSounds", S_SoundList_f },
    { "soundinfo", S_SoundInfo_f },
    { "snd_devices", S_SoundDevices_f },
    { "snd_trim", S_Trim_f },

    { NULL }
};

// =======================================================================
// Init sound engine
// =======================================================================

static void S_ApplyActivation(bool force)
{
    bool active;
    int level;

    if (!s_started)
        return;

    level = s_auto_focus ? Cvar_ClampInteger(s_auto_focus, ACT_MINIMIZED, ACT_ACTIVATED) : ACT_ACTIVATED;

    active = S_ShouldAudioBeActive(cls.active, level);

    if (!force && active == s_active)
        return;

    Com_DDDPrintf("%s: %d (force=%d)\n", __func__, active, force);
    s_active = active;

    if (!s_active && cls.state == ca_cinematic && s_api && s_api->drop_raw_samples)
        s_api->drop_raw_samples();

    s_api->activate();
}

static void s_auto_focus_changed(cvar_t *self)
{
    int level = Cvar_ClampInteger(self, ACT_MINIMIZED, ACT_ACTIVATED);
    if (!s_syncing_focus_cvars && s_muteWhenUnfocused) {
        s_syncing_focus_cvars = true;
        Cvar_SetInteger(s_muteWhenUnfocused, S_MuteUnfocusedFromFocusLevel(level) ? 1 : 0, FROM_CODE);
        s_syncing_focus_cvars = false;
    }
    S_Activate();
}

static void s_mute_when_unfocused_changed(cvar_t *self)
{
    bool mute = (self->integer != 0);
    if (!s_syncing_focus_cvars && s_auto_focus) {
        s_syncing_focus_cvars = true;
        int target = S_FocusLevelFromMuteUnfocused(mute, s_auto_focus->integer);
        Cvar_SetInteger(s_auto_focus, target, FROM_CODE);
        Cvar_SetInteger(self, mute ? 1 : 0, FROM_CODE);
        s_syncing_focus_cvars = false;
    }
    S_Activate();
}

static void S_InitFocusPolicyCvars(void)
{
    cvar_t *existing_mute = Cvar_FindVar("s_muteWhenUnfocused");
    bool mute_from_user = (existing_mute != NULL && (existing_mute->flags & CVAR_CUSTOM) != 0);

    s_auto_focus = Cvar_Get("s_auto_focus", "2", CVAR_ARCHIVE);
    s_muteWhenUnfocused = Cvar_Get("s_muteWhenUnfocused", "1", CVAR_NOARCHIVE);

    s_syncing_focus_cvars = true;
    if (mute_from_user) {
        bool mute = (s_muteWhenUnfocused->integer != 0);
        int target = S_FocusLevelFromMuteUnfocused(mute, s_auto_focus->integer);
        Cvar_SetInteger(s_auto_focus, target, FROM_CODE);
        Cvar_SetInteger(s_muteWhenUnfocused, mute ? 1 : 0, FROM_CODE);
    } else {
        int level = Cvar_ClampInteger(s_auto_focus, ACT_MINIMIZED, ACT_ACTIVATED);
        Cvar_SetInteger(s_muteWhenUnfocused, S_MuteUnfocusedFromFocusLevel(level) ? 1 : 0, FROM_CODE);
    }
    s_syncing_focus_cvars = false;

    s_auto_focus->changed = s_auto_focus_changed;
    s_muteWhenUnfocused->changed = s_mute_when_unfocused_changed;
}

/*
================
S_PreopenAudioAsync

Begin opening the default OpenAL Soft output device on a helper thread so
WASAPI/OS backend enumeration overlaps video and renderer initialization.
================
*/
void S_PreopenAudioAsync(void)
{
    s_enable = Cvar_Get("s_enable", "2", CVAR_SOUND | CVAR_ARCHIVE);
#if USE_OPENAL
    if (s_enable->integer >= SS_OAL) {
        QAL_StartAsyncPreopen();
    }
#endif
}

void S_CancelAudioPreopen(void)
{
#if USE_OPENAL
    QAL_CancelAsyncPreopen();
#endif
}

/*
================
S_Init
================
*/
void S_Init(void)
{
    s_enable = Cvar_Get("s_enable", "2", CVAR_SOUND | CVAR_ARCHIVE);
    S_InitFocusPolicyCvars();
    if (s_enable->integer <= SS_NOT) {
        S_CancelAudioPreopen();
        Com_Printf("Sound initialization disabled.\n");
        return;
    }

    Com_Printf("------- S_Init -------\n");

    s_volume = Cvar_Get("s_volume", "0.7", CVAR_ARCHIVE);
    s_ambient = Cvar_Get("s_ambient", "1", CVAR_ARCHIVE);
    s_volume_weapons = Cvar_Get("s_volume_weapons", "1.0", CVAR_ARCHIVE);
    s_volume_footsteps = Cvar_Get("s_volume_footsteps", "1.0", CVAR_ARCHIVE);
    s_volume_items = Cvar_Get("s_volume_items", "1.0", CVAR_ARCHIVE);
    s_volume_chat = Cvar_Get("s_volume_chat", "1.0", CVAR_ARCHIVE);
    s_volume_hitsound = Cvar_Get("s_volume_hitsound", "1.0", CVAR_ARCHIVE);
#if USE_DEBUG
    s_show = Cvar_Get("s_show", "0", 0);
#endif
    s_underwater = Cvar_Get("s_underwater", "1", CVAR_ARCHIVE);
    s_underwater_gain_hf = Cvar_Get("s_underwater_gain_hf", "0.25", CVAR_ARCHIVE);
    s_num_channels = Cvar_Get("s_num_channels", "64", CVAR_SOUND);
    s_bsp_soundpos = Cvar_Get("s_bsp_soundpos", "1", CVAR_ARCHIVE);
    s_dialogueVolume = Cvar_Get("s_dialogueVolume", "1.0", CVAR_ARCHIVE);
    /* Profile policy enables 0.35 on dialogue-driven titles and 0.0 elsewhere. */
    s_dialogueDucking = Cvar_Get("s_dialogueDucking", "0.0", CVAR_ARCHIVE);
    s_memoryBudgetMB = Cvar_Get("s_memoryBudgetMB",
                                (sizeof(void *) <= 4) ? "32" : "64",
                                CVAR_ARCHIVE);
    s_asyncSfxPreload = Cvar_Get("s_asyncSfxPreload", "1", CVAR_ARCHIVE);
    s_dialogue_duck_gain = 1.0f;
    s_lru_seq_counter = 0;
    s_resident_sfx_bytes = 0;
    s_peak_sfx_bytes = 0;
    s_evicted_count = 0;
    s_trim_count = 0;
    s_loop_reload_count = 0;

    S_Subtitles_Init();

    s_maxchannels = Cvar_ClampInteger(s_num_channels, 16, S_MAX_CHANNELS);
    s_channels = Z_TagMallocz(sizeof(*s_channels) * s_maxchannels, TAG_SOUND);

    // start one of available sound engines
    s_started = SS_NOT;

#if USE_OPENAL
    if (s_started == SS_NOT && s_enable->integer >= SS_OAL && snd_openal.init()) {
        s_started = SS_OAL;
        s_api = &snd_openal;
    }
#endif

#if USE_SNDDMA
    if (s_started == SS_NOT && s_enable->integer >= SS_DMA && snd_dma.init()) {
        s_started = SS_DMA;
        s_api = &snd_dma;
    }
#endif

    if (s_started == SS_NOT) {
        S_CancelAudioPreopen();
        S_Subtitles_Shutdown();
        Z_Free(s_channels);
        s_channels = NULL;
        s_maxchannels = 0;
        Com_EPrintf("Sound failed to initialize.\n");
        goto fail;
    }

    Cmd_Register(c_sound);

    // init playsound list
    // clear DMA buffer
    S_StopAllSounds();

    // Enforce initial focus-silencing policy even when starting unfocused
    S_ApplyActivation(true);

    num_sfx = 0;

    s_paintedtime = 0;

    s_registration_sequence = 1;

    // start the cd track
    OGG_Play();

fail:
    Cvar_SetInteger(s_enable, s_started, FROM_CODE);
    Com_Printf("----------------------\n");
}


// =======================================================================
// Shutdown sound engine
// =======================================================================

static void S_FreeSound(sfx_t *sfx)
{
    S_SfxHashRemove((int)(sfx - known_sfx), sfx->name);
    if (sfx->cache) {
        size_t sz = (size_t)sfx->cache->size;
        if (s_resident_sfx_bytes >= sz)
            s_resident_sfx_bytes -= sz;
        else
            s_resident_sfx_bytes = 0;
    }
    if (s_started && s_api->delete_sfx)
        s_api->delete_sfx(sfx);
    Z_Free(sfx->cache);
    Z_Free(sfx->truename);
    memset(sfx, 0, sizeof(*sfx));
}

void S_FreeAllSounds(void)
{
    int     i;
    sfx_t   *sfx;

    // free all sounds
    for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++) {
        if (!sfx->name[0])
            continue;
        S_FreeSound(sfx);
    }

    num_sfx = 0;
    s_resident_sfx_bytes = 0;
    s_loop_reload = (s_loop_reload_t){ 0 };
    s_last_loop_check = 0;
    S_SfxHashReset();
    S_SyncResidencyToRenderer();
}

void S_Shutdown(void)
{
    S_CancelAudioPreopen();

    if (!s_started)
        return;

    S_StopAllSounds();
    S_FreeAllSounds();
    OGG_OnSoundShutdown();
    s_dialogue_duck_gain = 1.0f;

    Z_Free(s_channels);
    s_channels = NULL;
    s_maxchannels = 0;

    s_api->shutdown();
    s_api = NULL;

    s_started = SS_NOT;
    s_active = false;
    s_supports_float = false;

    if (s_auto_focus)
        s_auto_focus->changed = NULL;
    if (s_muteWhenUnfocused)
        s_muteWhenUnfocused->changed = NULL;

    S_Subtitles_Shutdown();
    Cmd_Deregister(c_sound);
    R_AssetResidency_SetCategory(R_ASSET_CAT_AUDIO, 0u, 0u, 0u, 0u, 0u);

    Z_LeakTest(TAG_SOUND);
}

void S_Activate(void)
{
    S_ApplyActivation(false);
}

// =======================================================================
// Load a sound
// =======================================================================

/*
==================
S_SfxForHandle
==================
*/
sfx_t *S_SfxForHandle(qhandle_t hSfx)
{
    if (hSfx <= 0 || hSfx > num_sfx || !known_sfx[hSfx - 1].name[0])
        return NULL;

    return &known_sfx[hSfx - 1];
}

static sfx_t *S_AllocSfx(void)
{
    sfx_t   *sfx;
    int     i;

    // find a free sfx
    for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++) {
        if (!sfx->name[0])
            break;
    }

    if (i == num_sfx) {
        if (num_sfx == MAX_SFX)
            return NULL;
        num_sfx++;
    }

    return sfx;
}

/*
==================
S_FindName

==================
*/
static sfx_t *S_FindName(const char *name, size_t namelen)
{
    sfx_t   *sfx;

    if (!sfx_hash_inited)
        S_SfxHashReset();

    // O(1) hash lookup instead of O(N) linear scan over MAX_SFX
    const uint64_t cur_fs_gen = FS_GetGeneration();
    unsigned b = FS_HashPath(name, SFX_HASH_SIZE);
    for (int16_t idx = sfx_hash_head[b]; idx != -1; idx = sfx_hash_next[idx]) {
        sfx = &known_sfx[idx];
        if (!FS_pathcmp(sfx->name, name)) {
            if (sfx->fs_generation != cur_fs_gen && !S_IsSfxInUse(sfx)) {
                S_EvictSfxCacheOnly(sfx);
                sfx->evicted_bytes = 0;
                sfx->last_loop_reload = 0;
                sfx->error = Q_ERR_SUCCESS;
                sfx->fs_generation = cur_fs_gen;
            }
            sfx->registration_sequence = s_registration_sequence;
            return sfx;
        }
    }

    // allocate new one
    sfx = S_AllocSfx();
    if (sfx) {
        memcpy(sfx->name, name, namelen + 1);
        sfx->registration_sequence = s_registration_sequence;
        sfx->fs_generation = cur_fs_gen;
        S_SfxHashInsert((int)(sfx - known_sfx), sfx->name);
    }
    return sfx;
}

/*
=====================
S_BeginRegistration

=====================
*/
void S_BeginRegistration(void)
{
    s_registration_sequence++;
    s_registering = true;
}

/*
==================
S_RegisterSound

==================
*/
qhandle_t S_RegisterSound(const char *name)
{
    char    buffer[MAX_QPATH];
    sfx_t   *sfx;
    size_t  len;

    if (!s_started)
        return 0;

    Q_assert(name);

    // empty names are legal, silently ignore them
    if (!*name)
        return 0;

    if (*name == '*') {
        len = Q_strlcpy(buffer, name, MAX_QPATH);
    } else if (*name == '#') {
        len = FS_NormalizePathBuffer(buffer, name + 1, MAX_QPATH);
    } else {
        const char *snd_root = Com_GameIsDaikatana() ? "sounds/" : "sound/";
        if (Com_GameIsDaikatana() && !Q_stricmpn(name, "sounds/", 7))
            len = FS_NormalizePathBuffer(buffer, name, MAX_QPATH);
        else
            len = Q_concat(buffer, MAX_QPATH, snd_root, name);
        if (len < MAX_QPATH)
            len = FS_NormalizePath(buffer);
    }

    // this MAY happen after prepending "sound/"
    if (len >= MAX_QPATH) {
        Com_DPrintf("%s: oversize name\n", __func__);
        return 0;
    }

    // normalized to empty name?
    if (len == 0) {
        Com_DPrintf("%s: empty name\n", __func__);
        return 0;
    }

    sfx = S_FindName(buffer, len);
    if (!sfx) {
        Com_DPrintf("%s: out of slots\n", __func__);
        return 0;
    }

    if (!s_registering) {
        S_LoadSound(sfx);
    }

    return (sfx - known_sfx) + 1;
}

qhandle_t S_RegisterPCM(const char *name, int rate, int width, int channels,
                        int samples, const byte *data)
{
    if (!s_started || !s_api || !name || !*name || !data ||
        rate <= 0 || (width != 1 && width != 2) ||
        (channels != 1 && channels != 2) || samples <= 0)
        return 0;

    size_t len = strlen(name);
    if (len >= MAX_QPATH)
        return 0;

    sfx_t *sfx = S_FindName(name, len);
    if (!sfx)
        return 0;

    if (!sfx->cache) {
        memset(&s_info, 0, sizeof(s_info));
        s_info.name = sfx->name;
        s_info.format = 1;
        s_info.channels = channels;
        s_info.rate = rate;
        s_info.width = width;
        s_info.loopstart = -1;
        s_info.samples = samples;
        s_info.data = (byte *)data;
        sfxcache_t *sc = s_api->upload_sfx(sfx);
        if (!sc)
            return 0;
        S_OnSfxCached(sfx);
    }

    return (sfx - known_sfx) + 1;
}

/*
====================
S_RegisterSexedSound
====================
*/
static sfx_t *S_RegisterSexedSound(int entnum, const char *base)
{
    sfx_t           *sfx;
    const char      *model;
    char            buffer[MAX_QPATH];

    // determine what model the client is using
    if (entnum > 0 && entnum <= MAX_CLIENTS)
        model = cl.clientinfo[entnum - 1].model_name;
    else
        model = cl.baseclientinfo.model_name;

    if (Com_GameIsKingpin()) {
        const char *kp_dir = (model && (strstr(model, "female") || strstr(model, "bitch") || strstr(model, "whore")))
                                 ? "sound/actors/player/female/"
                                 : "sound/actors/player/male/";
        if (Q_concat(buffer, MAX_QPATH, kp_dir, base + 1) >= MAX_QPATH)
            return NULL;
        sfx = S_FindName(buffer, FS_NormalizePath(buffer));
        if (sfx && !sfx->truename && !s_registering && !S_LoadSound(sfx) && strcmp(kp_dir, "sound/actors/player/male/")) {
            if (Q_concat(buffer, MAX_QPATH, "sound/actors/player/male/", base + 1) < MAX_QPATH) {
                FS_NormalizePath(buffer);
                sfx->error = Q_ERR_SUCCESS;
                sfx->truename = S_CopyString(buffer);
            }
        }
        return sfx;
    }

    // if we can't figure it out, they're male
    if (!*model)
        model = "male";

    // see if we already know of the model specific sound
    if (Q_concat(buffer, MAX_QPATH, "players/", model, "/", base + 1) >= MAX_QPATH
        && Q_concat(buffer, MAX_QPATH, "players/", "male", "/", base + 1) >= MAX_QPATH)
        return NULL;

    sfx = S_FindName(buffer, FS_NormalizePath(buffer));

    // see if it exists
    if (sfx && !sfx->truename && !s_registering && !S_LoadSound(sfx)) {
        // no, revert to the male sound in the pak0.pak
        if (Q_concat(buffer, MAX_QPATH, "sound/player/male/", base + 1) < MAX_QPATH) {
            FS_NormalizePath(buffer);
            sfx->error = Q_ERR_SUCCESS;
            sfx->truename = S_CopyString(buffer);
        }
    }

    return sfx;
}

static void S_RegisterSexedSounds(void)
{
    int     sounds[MAX_SFX];
    int     i, j, total;
    sfx_t   *sfx;

    // find sexed sounds
    total = 0;
    for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++) {
        if (sfx->name[0] != '*')
            continue;
        if (sfx->registration_sequence != s_registration_sequence)
            continue;
        sounds[total++] = i;
    }

    // register sounds for baseclientinfo and other valid clientinfos
    for (i = 0; i <= MAX_CLIENTS; i++) {
        if (i > 0 && !cl.clientinfo[i - 1].model_name[0])
            continue;
        for (j = 0; j < total; j++) {
            sfx = &known_sfx[sounds[j]];
            S_RegisterSexedSound(i, sfx->name);
        }
    }
}

/*
=====================
S_EndRegistration

=====================
*/
void S_EndRegistration(void)
{
    int     i;
    sfx_t   *sfx;

    S_RegisterSexedSounds();

    // clear playsound list, so we don't free sfx still present there
    S_StopAllSounds();

    const uint64_t cur_fs_gen = FS_GetGeneration();
    const bool keep_prior_lru =
        (s_memoryBudgetMB && s_memoryBudgetMB->integer > 0) &&
        num_sfx < (MAX_SFX * 3) / 4;

    // free stale sounds; when a positive audio memory budget is active, retain
    // prior-level sounds with matching FS generation for cross-map LRU reuse
    // (S_EnforceAudioBudget evicts prior_level entries first if over budget).
    for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++) {
        if (!sfx->name[0])
            continue;
        if (sfx->registration_sequence != s_registration_sequence) {
            if (!keep_prior_lru || !sfx->cache || sfx->fs_generation != cur_fs_gen) {
                S_FreeSound(sfx);
            }
            continue;
        }
        // make sure it is paged in
        if (s_started && s_api->page_in_sfx)
            s_api->page_in_sfx(sfx);
    }

    // load everything in (parallel worker decode + main-thread buffer upload when enabled)
    sfx_t *to_load[MAX_SFX];
    int n_to_load = 0;
    for (i = 0, sfx = known_sfx; i < num_sfx; i++, sfx++) {
        if (!sfx->name[0] || sfx->name[0] == '*' || sfx->cache || sfx->error)
            continue;
        if (sfx->registration_sequence != s_registration_sequence)
            continue;
        to_load[n_to_load++] = sfx;
    }
    if (n_to_load > 0)
        S_PreloadRegisteredSounds(to_load, n_to_load);

    if (s_started && s_api->end_registration)
        s_api->end_registration();

    S_Subtitles_OnRegistrationEnd();
    S_EnforceAudioBudget(false, NULL);
    S_SyncResidencyToRenderer();
    s_registering = false;
}


//=============================================================================

/*
=================
S_PickChannel

picks a channel based on priorities, empty slots, number of channels
=================
*/
channel_t *S_PickChannelForBus(int entnum, int entchannel, s_sound_bus_t incoming_bus)
{
    int         ch_idx;
    int         first_to_die = -1;
    int         empty_slot = -1;
    float       lowest_score = 1e30f;
    channel_t   *ch;

// Check for replacement sound, empty slot, or lowest-priority active voice
    for (ch_idx = 0; ch_idx < s_numchannels; ch_idx++) {
        ch = &s_channels[ch_idx];
        // channel 0 never overrides unless out of channels
        if (ch->entnum == entnum && ch->entchannel == entchannel && entchannel != 0) {
            if (entchannel > 255 && ch->sfx)
                return NULL;    // channels >255 only allow single sfx on that channel
            // always override sound from same entity
            first_to_die = ch_idx;
            empty_slot = -1;
            break;
        }

        if (!ch->sfx) {
            if (empty_slot < 0)
                empty_slot = ch_idx;
            if (entchannel == 0)
                break;
            continue;
        }

        /* Once a free channel slot has been found, only channel-override matches
         * above can supersede it; skip expensive voice-steal scoring completely. */
        if (empty_slot >= 0)
            continue;

        /* AUD-05: Strictly protect UI dry bus and dialogue from world-SFX stealing. */
        s_sound_bus_t cur_bus = (s_sound_bus_t)ch->bus;
        if (cur_bus == SND_BUS_UI_DRY && incoming_bus != SND_BUS_UI_DRY)
            continue;
        if (cur_bus == SND_BUS_DIALOGUE && incoming_bus == SND_BUS_WORLD)
            continue;

        // don't let monster sounds override player sounds
        if (ch->entnum == listener_entnum && entnum != listener_entnum &&
            incoming_bus == SND_BUS_WORLD)
            continue;

        float atten = 1.0f;
        if (ch->dist_mult > 0.0f && ch->entnum != listener_entnum && ch->entnum != -1) {
            vec3_t org;
            if (ch->fixed_origin) {
                VectorCopy(ch->origin, org);
            } else if (!Com_GameUsesQ1Runtime() && (unsigned)ch->entnum < cl.csr.max_edicts) {
                CL_GetEntitySoundOrigin((unsigned)ch->entnum, org);
            } else {
                VectorCopy(ch->origin, org);
            }
            float dist = Distance(org, listener_origin);
            float eff_dist = (dist > SOUND_FULLVOLUME) ? (dist - SOUND_FULLVOLUME) : 0.0f;
            atten = Q_clipf(1.0f - eff_dist * ch->dist_mult, 0.0f, 1.0f);
        }

        float occ = 0.0f;
#if USE_OPENAL
        occ = ch->occlusion_current;
#endif
        int life_left = ch->end - s_paintedtime;
        float score = S_Acoustics_VoiceStealScore(
            cur_bus, ch->entnum == listener_entnum, ch->master_vol, atten, occ, life_left);

        if (score < lowest_score) {
            lowest_score = score;
            first_to_die = ch_idx;
        }
    }

    if (empty_slot >= 0)
        first_to_die = empty_slot;

    if (first_to_die == -1)
        return NULL;

    ch = &s_channels[first_to_die];
    if (s_api->stop_channel)
        s_api->stop_channel(ch);
    memset(ch, 0, sizeof(*ch));

    return ch;
}

channel_t *S_PickChannel(int entnum, int entchannel)
{
    return S_PickChannelForBus(entnum, entchannel, SND_BUS_WORLD);
}

/*
=================
S_AllocPlaysound
=================
*/
static playsound_t *S_AllocPlaysound(void)
{
    playsound_t *ps = PS_FIRST(&s_freeplays);

    if (PS_TERM(ps, &s_freeplays))
        return NULL;        // no free playsounds

    // unlink from freelist
    List_Remove(&ps->entry);

    return ps;
}

/*
=================
S_FreePlaysound
=================
*/
static void S_FreePlaysound(playsound_t *ps)
{
    // unlink from channel
    List_Remove(&ps->entry);

    // add to free list
    List_Insert(&s_freeplays, &ps->entry);
}

/*
===============
S_IssuePlaysound

Take the next playsound and begin it on the channel
This is never called directly by S_Play*, but only
by the update loop.
===============
*/
void S_IssuePlaysound(playsound_t *ps)
{
    channel_t   *ch;
    sfxcache_t  *sc;

#if USE_DEBUG
    if (s_show->integer)
        Com_Printf("Issue %i\n", ps->begin);
#endif
    // pick a channel to play on (protecting UI dry & dialogue buses)
    ch = S_PickChannelForBus(ps->entnum, ps->entchannel, (s_sound_bus_t)ps->bus);
    if (!ch) {
        S_FreePlaysound(ps);
        return;
    }

    sc = S_LoadSound(ps->sfx);
    if (!sc) {
        Com_Printf("S_IssuePlaysound: couldn't load %s\n", ps->sfx->name);
        S_FreePlaysound(ps);
        return;
    }

    ps->sfx->last_used_ms = Sys_Milliseconds();
    ps->sfx->last_used_seq = ++s_lru_seq_counter;

    bool caption_dialogue = false;
    float est_dur = 2.0f;
    if (sc->length > 0) {
        if (s_started == SS_DMA) {
            int sr = S_GetSampleRate();
            est_dur = (sr > 0) ? ((float)sc->length / (float)sr) : 2.0f;
        } else {
            est_dur = (float)sc->length * 0.001f;
        }
    }
    vec3_t sub_org;
    bool sub_has_org = false;
    if (ps->attenuation > 0.0f && ps->entnum != -1 && ps->entnum != listener_entnum &&
        (s_sound_bus_t)ps->bus != SND_BUS_UI_DRY) {
        if (ps->fixed_origin) {
            VectorCopy(ps->origin, sub_org);
            sub_has_org = true;
        } else if (!Com_GameUsesQ1Runtime() && (unsigned)ps->entnum < cl.csr.max_edicts) {
            CL_GetEntitySoundOrigin((unsigned)ps->entnum, sub_org);
            sub_has_org = true;
        }
    }
    S_Subtitles_OnSoundPlayedEx(ps->sfx->name, est_dur, sub_has_org, sub_org, &caption_dialogue);

    s_sound_bus_t bus = (s_sound_bus_t)ps->bus;
    if (caption_dialogue && bus != SND_BUS_UI_DRY)
        bus = SND_BUS_DIALOGUE;

    // spatialize
    if (ps->attenuation == ATTN_STATIC)
        ch->dist_mult = ps->attenuation * 0.001f;
    else
        ch->dist_mult = ps->attenuation * 0.0005f;
    ch->master_vol = ps->volume;
    ch->pitch = (ps->pitch > 0.05f && ps->pitch <= 4.0f) ? ps->pitch : 1.0f;
    ch->bus = (uint8_t)bus;
    ch->entnum = ps->entnum;
    ch->entchannel = ps->entchannel;
    ch->sfx = ps->sfx;
    VectorCopy(ps->origin, ch->origin);
    ch->fixed_origin = ps->fixed_origin;
    ch->pos = 0;
    ch->end = s_paintedtime + sc->length;

    s_api->play_channel(ch);

    // Low-frequency audio-envelope haptic fallback (powers custom mods automatically;
    // suppressed automatically in gamepad.c whenever explicit combat haptics just fired).
    if (ps->sfx && (ps->sfx->haptic_low > 0.0f || ps->sfx->haptic_high > 0.0f) &&
        cls.state == ca_active && cls.key_dest == KEY_GAME &&
        ps->sfx->name[0] && Q_strncasecmp(ps->sfx->name, "sound/misc/menu", 15) != 0) {
        float gain = ps->volume;
        if (ps->attenuation > 0.0f && ps->entnum != listener_entnum) {
            vec3_t src_org;
            bool has_org = false;
            if (ps->fixed_origin) {
                VectorCopy(ps->origin, src_org);
                has_org = true;
            } else if (ps->entnum != -1 && !Com_GameUsesQ1Runtime() &&
                       (unsigned)ps->entnum < cl.csr.max_edicts) {
                CL_GetEntitySoundOrigin((unsigned)ps->entnum, src_org);
                has_org = true;
            }
            if (has_org) {
                float dist = Distance(src_org, listener_origin);
                float atten = 1.0f - (dist * ch->dist_mult);
                if (atten < 0.0f)
                    atten = 0.0f;
                gain *= atten * atten;
            }
        }
        if (gain >= 0.15f) {
            IN_Gamepad_HapticAudioEnvelope(ps->sfx->haptic_low, ps->sfx->haptic_high,
                                           gain, ps->sfx->haptic_duration_ms);
        }
    }

    // free the playsound
    S_FreePlaysound(ps);
}

// =======================================================================
// Start a sound effect
// =======================================================================

/*
====================
S_StartSound

Validates the params and queues the sound up
if pos is NULL, the sound will be dynamically sourced from the entity
Entchannel 0 will never override a playing sound
====================
*/
s_sound_category_t S_ClassifySoundCategory(const char *sfx_name, int entchannel)
{
    if (entchannel == 257)
        return S_CAT_HITSOUND;
    if (!sfx_name || !sfx_name[0])
        return S_CAT_GENERAL;
    if (Q_stristr(sfx_name, "marker"))
        return S_CAT_HITSOUND;
    if (Q_stristr(sfx_name, "step") || Q_stristr(sfx_name, "footstep"))
        return S_CAT_FOOTSTEPS;
    if (Q_stristr(sfx_name, "misc/talk"))
        return S_CAT_CHAT;
    if (Q_stristr(sfx_name, "weapons/") || Q_stristr(sfx_name, "weapon"))
        return S_CAT_WEAPONS;
    if (Q_stristr(sfx_name, "items/") || Q_stristr(sfx_name, "misc/ar") ||
        Q_stristr(sfx_name, "misc/pc_up") || Q_stristr(sfx_name, "misc/am_pkup") ||
        Q_stristr(sfx_name, "misc/w_pkup") || Q_stristr(sfx_name, "misc/power") ||
        Q_stristr(sfx_name, "misc/spawn"))
        return S_CAT_ITEMS;
    return S_CAT_GENERAL;
}

static float S_CategoryVolumeScale(const char *sfx_name, int entchannel)
{
    cvar_t *v = NULL;
    switch (S_ClassifySoundCategory(sfx_name, entchannel)) {
    case S_CAT_WEAPONS:   v = s_volume_weapons;   break;
    case S_CAT_FOOTSTEPS: v = s_volume_footsteps; break;
    case S_CAT_ITEMS:     v = s_volume_items;     break;
    case S_CAT_CHAT:      v = s_volume_chat;      break;
    case S_CAT_HITSOUND:  v = s_volume_hitsound;  break;
    case S_CAT_GENERAL:
    default:
        return 1.0f;
    }
    return v ? Q_clipf(v->value, 0.0f, 2.0f) : 1.0f;
}

void S_StartSoundPitch(const vec3_t origin, int entnum, int entchannel, qhandle_t hSfx, float vol, float attenuation, float timeofs, float pitch)
{
    sfxcache_t  *sc;
    playsound_t *ps, *sort;
    sfx_t       *sfx;

    if (!s_started)
        return;
    if (!s_active)
        return;
    if (!(sfx = S_SfxForHandle(hSfx)))
        return;

    if (sfx->name[0] == '*') {
        sfx = S_RegisterSexedSound(entnum, sfx->name);
        if (!sfx)
            return;
    }

    // make sure the sound is loaded
    sc = S_LoadSound(sfx);
    if (!sc)
        return;     // couldn't load the sound's data

    // make the playsound_t
    ps = S_AllocPlaysound();
    if (!ps)
        return;

    if (origin) {
        VectorCopy(origin, ps->origin);
        ps->fixed_origin = true;
    } else {
        ps->fixed_origin = false;
    }

    ps->entnum = entnum;
    ps->entchannel = entchannel;
    ps->attenuation = attenuation;
    ps->volume = Q_clipf(vol * S_CategoryVolumeScale(sfx->name, entchannel), 0.0f, 2.0f);
    ps->pitch = (pitch > 0.05f && pitch <= 4.0f) ? pitch : 1.0f;
    ps->is_local = s_in_local_sound_call;
    ps->bus = (uint8_t)S_Acoustics_ClassifyBus(sfx->name, entnum, listener_entnum, entchannel,
                                               s_in_local_sound_call,
                                               (cls.key_dest & KEY_MENU) != 0,
                                               false);
    ps->sfx = sfx;
    ps->begin = s_api->get_begin_ofs(timeofs);

    // sort into the pending sound list
    LIST_FOR_EACH(playsound_t, sort, &s_pendingplays, entry)
        if (sort->begin >= ps->begin)
            break;

    List_Append(&sort->entry, &ps->entry);
}

void S_StartSound(const vec3_t origin, int entnum, int entchannel, qhandle_t hSfx, float vol, float attenuation, float timeofs)
{
    S_StartSoundPitch(origin, entnum, entchannel, hSfx, vol, attenuation, timeofs, 1.0f);
}

void S_ParseStartSound(void)
{
    if ((unsigned)snd.index >= MAX_SOUNDS)
        return;

    qhandle_t handle = cl.sound_precache[snd.index];

    if (!handle)
        return;

#if USE_DEBUG
    if (developer->integer && !snd.has_position)
        CL_CheckEntityPresent(snd.entity, "sound");
#endif

    S_StartSound(snd.has_position ? snd.pos : NULL,
                 snd.entity, snd.channel, handle,
                 snd.volume, snd.attenuation, snd.timeofs);
}

/*
==================
S_StartLocalSound
==================
*/
void S_StartLocalSound(const char *sound)
{
    if (s_started) {
        qhandle_t sfx = S_RegisterSound(sound);
        s_in_local_sound_call = true;
        S_StartSound(NULL, listener_entnum, 0, sfx, 1, ATTN_NONE, 0);
        s_in_local_sound_call = false;
    }
}

void S_StartLocalSoundOnce(const char *sound)
{
    if (s_started) {
        qhandle_t sfx = S_RegisterSound(sound);
        s_in_local_sound_call = true;
        S_StartSound(NULL, listener_entnum, 256, sfx, 1, ATTN_NONE, 0);
        s_in_local_sound_call = false;
    }
}

/*
==================
S_StopAllSounds
==================
*/
void S_StopAllSounds(void)
{
    int     i;

    if (!s_started)
        return;

    // clear all the playsounds
    memset(s_playsounds, 0, sizeof(s_playsounds));

    List_Init(&s_freeplays);
    List_Init(&s_pendingplays);

    for (i = 0; i < MAX_PLAYSOUNDS; i++)
        List_Append(&s_freeplays, &s_playsounds[i].entry);

    s_api->stop_all_sounds();

    // clear all the channels
    memset(s_channels, 0, sizeof(*s_channels) * s_numchannels);
}

void S_RawSamples(int samples, int rate, int width, int channels, const void *data)
{
    if (s_started && s_active)
        s_api->raw_samples(samples, rate, width, channels, data, 1.0f);
}

int S_GetSampleRate(void)
{
    if (s_api && s_api->get_sample_rate)
        return s_api->get_sample_rate();
    return 0;
}

bool S_SupportsFloat(void)
{
    return s_supports_float;
}

void S_PauseRawSamples(bool paused)
{
    if (s_api && s_api->pause_raw_samples)
        s_api->pause_raw_samples(paused);
}

void S_SetRawVolume(float volume)
{
    if (s_api && s_api->set_raw_volume)
        s_api->set_raw_volume(volume);
}

void S_EnumOutputDevices(void (*sink)(const char *device_name, void *ctx), void *ctx)
{
    if (!sink)
        return;
#if USE_OPENAL
    QAL_EnumDevices(sink, ctx);
#else
    (void)ctx;
#endif
}

const char *S_GetActiveOutputDevice(void)
{
#if USE_OPENAL
    if (s_started == SS_OAL)
        return QAL_GetDeviceName();
#endif
    return NULL;
}

const char *S_GetHrtfStatusString(void)
{
#if USE_OPENAL
    if (s_started == SS_OAL)
        return QAL_GetHrtfStatus();
#endif
    return "unsupported";
}

const char *S_GetOutputModeString(void)
{
#if USE_OPENAL
    if (s_started == SS_OAL)
        return QAL_GetOutputModeString();
#endif
    return "default";
}

void S_EnumHrtfs(void (*sink)(int index, const char *hrtf_name, void *ctx), void *ctx)
{
    if (!sink)
        return;
#if USE_OPENAL
    if (s_started == SS_OAL)
        QAL_EnumHrtfs(sink, ctx);
#else
    (void)ctx;
#endif
}

unsigned S_GetOutputDeviceListGeneration(void)
{
#if USE_OPENAL
    return QAL_GetDeviceListGeneration();
#else
    return 0;
#endif
}

bool S_UseNearestBspSoundOrigin(void)
{
    return s_bsp_soundpos ? (s_bsp_soundpos->integer != 0) : true;
}

// =======================================================================
// Update sound buffer
// =======================================================================

int S_LoopEntityCount(void)
{
    if (cls.state != ca_active || !s_active || sv_paused->integer || !s_ambient->integer)
        return 0;
    return cl.frame.numEntities;
}

/* Neither mixer should do file I/O or evict buffers while collecting loops.
 * Only reconsider samples discarded by the budget, never placeholders or
 * failed loads. Limit checks across the scene and back off if the same
 * sample gets displaced repeatedly by one-shot sounds. */
sfx_t *S_LoopSound(const entity_state_t *ent, bool individual)
{
    sfx_t *sfx = S_SfxForHandle(cl.sound_precache[ent->sound]);
    if (!sfx)
        return NULL;
    if (sfx->cache) {
        if (individual)
            sfx->last_used_seq = ++s_lru_seq_counter;
        return sfx;
    }
    if (!s_check_evicted_loops || !sfx->evicted_bytes || sfx->error ||
        sfx->registration_sequence != s_registration_sequence ||
        (sfx->last_loop_reload && cls.realtime - sfx->last_loop_reload < 1000u) ||
        (s_loop_reload.bytes && s_loop_reload.bytes <= sfx->evicted_bytes) ||
        sfx->fs_generation != FS_GetGeneration())
        return NULL;

    s_last_loop_check = cls.realtime;
    float gain = S_GetEntityLoopVolume(ent);
    float attenuation = S_GetEntityLoopDistMult(ent);
    if (attenuation && !(individual && ent->number == listener_entnum)) {
        vec3_t origin;
        CL_GetEntitySoundOrigin(ent->number, origin);
        float distance = Distance(origin, listener_origin);
        /* Individual OpenAL sources use AL_LINEAR_DISTANCE_CLAMPED. */
        if (individual)
            distance = min(distance, S_AL_MAX_DISTANCE);
        gain *= 1.0f - max(0.0f, distance - SOUND_FULLVOLUME) * attenuation;
    }
    S_AudioBudget_RequestLoop(&s_loop_reload, (int)(sfx - known_sfx), sfx->evicted_bytes, gain);
    return NULL;
}

static void S_RecoverLoopSound(void)
{
    if (!s_loop_reload.bytes)
        return;

    sfx_t *sfx = &known_sfx[s_loop_reload.slot_index];
    if (sfx->cache || sfx->error || !sfx->evicted_bytes)
        return;

    size_t target = S_AudioBudgetTarget(false);
    if (!S_AudioBudget_LoopFits(sfx->evicted_bytes, s_resident_sfx_bytes, target)) {
        uint8_t bits[(MAX_SFX + 7) / 8] = { 0 };
        if (!S_AudioBudget_LoopFits(sfx->evicted_bytes, S_MarkActiveSounds(bits), target))
            return;
    }

    /* Use the normal profile-aware decoder and backend upload. Consume the
     * request even on failure so an unreadable asset cannot spin the mixer. */
    sfx->last_loop_reload = cls.realtime;
    sfx->evicted_bytes = 0;
    if (S_LoadSound(sfx))
        s_loop_reload_count++;
}

/* Merge all contributors in one pass before applying the voice limit. */
int S_MixLoopSounds(bool stereo, bool centroid, const s_loop_mix_t **out)
{
    static s_loop_mix_t mixes[MAX_SOUNDS];
    static int slots[MAX_SOUNDS];
    int count = 0;
    int entities = S_LoopEntityCount();
    for (int i = 0; i < entities; i++) {
        const entity_state_t *ent = S_LoopEntity(i);
        if (!ent)
            continue;
        sfx_t *sfx = S_LoopSound(ent, false);
        if (!sfx)
            continue;

        vec3_t origin;
        float left, right;
        float volume = S_GetEntityLoopVolume(ent);
        float dist_mult = S_GetEntityLoopDistMult(ent);
        CL_GetEntitySoundOrigin(ent->number, origin);
        S_SpatializeOrigin(origin, volume, dist_mult, &left, &right,
                           stereo && S_GetEntityLoopStereoPan(ent));
        if (left > 0 || right > 0)
            sfx->last_used_seq = ++s_lru_seq_counter;
        S_AccumulateLoopMix(mixes, slots, MAX_SOUNDS, &count, ent->sound, ent->number,
                            volume, dist_mult, left, right, centroid ? origin : NULL);
    }

    *out = mixes;
    return count;
}

int32_t volume_modified = 0;

/*
=================
S_SpatializeOrigin

Used for spatializing channels and autosounds
=================
*/
void S_SpatializeOrigin(const vec3_t origin, float master_vol, float dist_mult, float *left_vol, float *right_vol, bool stereo)
{
    vec_t       dot;
    vec_t       dist;
    vec_t       lscale, rscale, scale;
    vec3_t      source_vec;

// calculate stereo separation and distance attenuation
    VectorSubtract(origin, listener_origin, source_vec);

    dist = VectorNormalize(source_vec);
    dist -= SOUND_FULLVOLUME;
    if (dist < 0)
        dist = 0;           // close enough to be at full volume
    dist *= dist_mult;      // different attenuation levels

    if (!stereo || !dist_mult) {
        // no attenuation = no spatialization
        rscale = 1.0f;
        lscale = 1.0f;
    } else {
        dot = DotProduct(listener_right, source_vec);
        rscale = 0.5f * (1.0f + dot);
        lscale = 0.5f * (1.0f - dot);
    }

    // add in distance effect
    scale = (1.0f - dist) * rscale;
    *right_vol = master_vol * scale;
    if (*right_vol < 0)
        *right_vol = 0;

    scale = (1.0f - dist) * lscale;
    *left_vol = master_vol * scale;
    if (*left_vol < 0)
        *left_vol = 0;
}

/*
============
S_Update

Called once each time through the main loop
============
*/
void S_Update(void)
{
    if (cvar_modified & CVAR_SOUND) {
        Cbuf_AddText(&cmd_buffer, "snd_restart\n");
        cvar_modified &= ~CVAR_SOUND;
        return;
    }

    if (!s_started)
        return;

    // if the loading plaque is up, clear everything
    // out to make sure we aren't looping a dirty
    // dma buffer while loading
    if (cls.state == ca_loading) {
        // S_ClearBuffer should be already done in S_StopAllSounds
        return;
    }

    // set listener entity number
    // other parameters should be already set up by CL_CalcViewValues
    if (cls.state != ca_active) {
        listener_entnum = -1;
    } else {
        listener_entnum = cl.frame.clientNum + 1;
    }

    /* AUD-05: Smoothly update dialogue ducking multiplier when a [VO] voice plays.
     * Strictly disabled regardless of cvar value on profiles that do not utilize dialogue ducking. */
    if (!Com_GameSupportsDialogueDucking()) {
        s_dialogue_duck_gain = 1.0f;
    } else {
        bool dlg_active = false;
        if (s_channels) {
            for (int ci = 0; ci < s_numchannels; ci++) {
                if (s_channels[ci].sfx && s_channels[ci].bus == SND_BUS_DIALOGUE) {
                    dlg_active = true;
                    break;
                }
            }
        }
        float duck_amt = s_dialogueDucking ? Cvar_ClampValue(s_dialogueDucking, 0.0f, 0.85f) : 0.0f;
        float dt_sec = (cls.frametime > 0.0001f && cls.frametime < 0.5f) ? cls.frametime : 0.016f;
        s_dialogue_duck_gain = S_Acoustics_UpdateDuckingGain(
            s_dialogue_duck_gain, dlg_active, duck_amt, dt_sec);
    }

    OGG_Update();

    s_loop_reload = (s_loop_reload_t){ 0 };
    s_check_evicted_loops = !s_registering && s_evicted_count &&
                           (!s_last_loop_check || cls.realtime - s_last_loop_check >= 32u);
    s_api->update();
    S_RecoverLoopSound();
}
