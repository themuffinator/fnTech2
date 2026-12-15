/*
Copyright (C) 2022 Andrey Nazarov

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
#include "system/system.h"
#include "system/pthread.h"
#include "common/cvar.h"
#include "common/common.h"
#include "common/files.h"

#include <AL/alc.h>

#define QALAPI
#include "qal.h"
#include "qal_hotplug.h"

#if defined(_MSC_VER)
#include <intrin.h>
typedef volatile long qal_atomic_u32_t;
static inline uint32_t qal_atomic_or(qal_atomic_u32_t *v, uint32_t mask)
{
    return (uint32_t)_InterlockedOr(v, (long)mask);
}
static inline uint32_t qal_atomic_exchange(qal_atomic_u32_t *v, uint32_t val)
{
    return (uint32_t)_InterlockedExchange(v, (long)val);
}
static inline uint32_t qal_atomic_inc(qal_atomic_u32_t *v)
{
    return (uint32_t)_InterlockedIncrement(v);
}
static inline uint32_t qal_atomic_load(const qal_atomic_u32_t *v)
{
    return (uint32_t)_InterlockedOr((volatile long *)v, 0);
}
#else
typedef uint32_t qal_atomic_u32_t;
static inline uint32_t qal_atomic_or(qal_atomic_u32_t *v, uint32_t mask)
{
    return __atomic_fetch_or(v, mask, __ATOMIC_RELEASE);
}
static inline uint32_t qal_atomic_exchange(qal_atomic_u32_t *v, uint32_t val)
{
    return __atomic_exchange_n(v, val, __ATOMIC_ACQ_REL);
}
static inline uint32_t qal_atomic_inc(qal_atomic_u32_t *v)
{
    return __atomic_add_fetch(v, 1u, __ATOMIC_ACQ_REL);
}
static inline uint32_t qal_atomic_load(const qal_atomic_u32_t *v)
{
    return __atomic_load_n(v, __ATOMIC_ACQUIRE);
}
#endif

#ifndef ALC_SOFT_output_mode
#define ALC_OUTPUT_MODE_SOFT    0x19AC
#define ALC_STEREO_BASIC_SOFT   0x19AE
#endif

#ifndef ALC_SOFT_output_limiter
#define ALC_OUTPUT_LIMITER_SOFT 0x199A
#endif

#ifndef ALC_EXT_disconnect
#define ALC_CONNECTED           0x0313
#endif

#ifndef ALC_SOFT_reopen_device
typedef ALCboolean (ALC_APIENTRY *LPALCREOPENDEVICESOFT)(ALCdevice *device,
    const ALCchar *deviceName, const ALCint *attribs);
#endif

#ifndef ALC_SOFT_HRTF
#define ALC_HRTF_SOFT               0x1992
#define ALC_DONT_CARE_SOFT          0x0002
#define ALC_HRTF_STATUS_SOFT        0x1993
#define ALC_NUM_HRTF_SPECIFIERS_SOFT 0x1994
#define ALC_HRTF_SPECIFIER_SOFT     0x1995
#define ALC_HRTF_ID_SOFT            0x1996
typedef const ALCchar *(ALC_APIENTRY *LPALCGETSTRINGISOFT)(ALCdevice *device,
    ALCenum paramName, ALCsizei index);
typedef ALCboolean (ALC_APIENTRY *LPALCRESETDEVICESOFT)(ALCdevice *device,
    const ALCint *attribs);
#endif
#ifndef ALC_NUM_HRTF_SPECIFIERS_SOFT
#define ALC_NUM_HRTF_SPECIFIERS_SOFT 0x1994
#define ALC_HRTF_SPECIFIER_SOFT      0x1995
#define ALC_HRTF_ID_SOFT             0x1996
#endif

#ifndef ALC_SOFT_system_events
#define ALC_PLAYBACK_DEVICE_SOFT                    0x19D4
#define ALC_EVENT_TYPE_DEFAULT_DEVICE_CHANGED_SOFT  0x19D6
#define ALC_EVENT_TYPE_DEVICE_ADDED_SOFT            0x19D7
#define ALC_EVENT_TYPE_DEVICE_REMOVED_SOFT          0x19D8
#define ALC_EVENT_SUPPORTED_SOFT                    0x19D9
typedef void (ALC_APIENTRY *ALCEVENTPROCTYPESOFT)(ALCenum eventType, ALCenum deviceType,
    ALCdevice *device, ALCsizei length, const ALCchar *message, void *userParam);
typedef ALCenum (ALC_APIENTRY *LPALCEVENTISSUPPORTEDSOFT)(ALCenum eventType, ALCenum deviceType);
typedef ALCboolean (ALC_APIENTRY *LPALCEVENTCONTROLSOFT)(ALCsizei count, const ALCenum *events, ALCboolean enable);
typedef void (ALC_APIENTRY *LPALCEVENTCALLBACKSOFT)(ALCEVENTPROCTYPESOFT callback, void *userParam);
#endif

static LPALCCLOSEDEVICE qalcCloseDevice;
static LPALCCREATECONTEXT qalcCreateContext;
static LPALCGETERROR qalcGetError;
static LPALCGETINTEGERV qalcGetIntegerv;
static LPALCGETPROCADDRESS qalcGetProcAddress;
static LPALCGETSTRING qalcGetString;
static LPALCDESTROYCONTEXT qalcDestroyContext;
static LPALCISEXTENSIONPRESENT qalcIsExtensionPresent;
static LPALCMAKECONTEXTCURRENT qalcMakeContextCurrent;
static LPALCOPENDEVICE qalcOpenDevice;

/* Optional hotplug & live-reconfiguration ALC extensions */
static LPALCREOPENDEVICESOFT qalcReopenDeviceSOFT;
static LPALCRESETDEVICESOFT qalcResetDeviceSOFT;
static LPALCGETSTRINGISOFT qalcGetStringiSOFT;
static LPALCEVENTISSUPPORTEDSOFT qalcEventIsSupportedSOFT;
static LPALCEVENTCONTROLSOFT qalcEventControlSOFT;
static LPALCEVENTCALLBACKSOFT qalcEventCallbackSOFT;

typedef struct {
    const char *name;
    void *dest;
    void *builtin;
} alfunction_t;

typedef struct {
    const char *extension;
    const alfunction_t *functions;
} alsection_t;

#define QALC_FN(x)  { "alc"#x, &qalc##x, alc##x }
#define QAL_FN(x)   { "al"#x, &qal##x, al##x }

static const alsection_t sections[] = {
    {
        .functions = (const alfunction_t []) {
            QALC_FN(CloseDevice),
            QALC_FN(CreateContext),
            QALC_FN(DestroyContext),
            QALC_FN(GetError),
            QALC_FN(GetIntegerv),
            QALC_FN(GetProcAddress),
            QALC_FN(GetString),
            QALC_FN(IsExtensionPresent),
            QALC_FN(MakeContextCurrent),
            QALC_FN(OpenDevice),
            QAL_FN(BufferData),
            QAL_FN(Bufferiv),
            QAL_FN(DeleteBuffers),
            QAL_FN(DeleteSources),
            QAL_FN(Disable),
            QAL_FN(DistanceModel),
            QAL_FN(DopplerFactor),
            QAL_FN(Enable),
            QAL_FN(GenBuffers),
            QAL_FN(GenSources),
            QAL_FN(GetEnumValue),
            QAL_FN(GetError),
            QAL_FN(GetIntegerv),
            QAL_FN(GetProcAddress),
            QAL_FN(GetSourcef),
            QAL_FN(GetSourcei),
            QAL_FN(GetString),
            QAL_FN(IsExtensionPresent),
            QAL_FN(Listener3f),
            QAL_FN(Listenerf),
            QAL_FN(Listenerfv),
            QAL_FN(Source3f),
            QAL_FN(SourcePause),
            QAL_FN(SourcePlay),
            QAL_FN(SourceQueueBuffers),
            QAL_FN(SourceStop),
            QAL_FN(SourceUnqueueBuffers),
            QAL_FN(Sourcef),
            QAL_FN(Sourcei),
            QAL_FN(Source3i),
            QAL_FN(SpeedOfSound),
            { NULL }
        }
    },
    {
        .extension = "ALC_EXT_EFX",
        .functions = (const alfunction_t []) {
            QAL_FN(DeleteFilters),
            QAL_FN(Filterf),
            QAL_FN(Filteri),
            QAL_FN(GenFilters),
            QAL_FN(GenEffects),
            QAL_FN(DeleteEffects),
            QAL_FN(Effecti),
            QAL_FN(Effectiv),
            QAL_FN(Effectf),
            QAL_FN(Effectfv),
            QAL_FN(GenAuxiliaryEffectSlots),
            QAL_FN(DeleteAuxiliaryEffectSlots),
            QAL_FN(AuxiliaryEffectSloti),
            QAL_FN(AuxiliaryEffectSlotf),
            { NULL }
        }
    },
};

static cvar_t   *al_driver;
static cvar_t   *al_device;
static cvar_t   *al_hrtf;
static cvar_t   *s_alHrtfId;
static cvar_t   *s_alOutputMode;
static cvar_t   *s_alOutputLimiter;

static void *handle;
static ALCdevice *device;
static ALCcontext *context;
static pthread_t qal_preopen_thread;
static bool qal_preopen_running;
static ALCdevice *qal_preopen_device;
static bool qal_has_output_limiter;
static int qal_max_aux_sends;

static bool qal_has_hrtf;
static bool qal_has_output_mode;
static bool qal_has_disconnect;
static bool qal_system_events_active;
static bool qal_in_cvar_reset;
static ALCenum qal_subscribed_events[3];
static ALCsizei qal_num_subscribed_events;

static qal_hotplug_state_t qal_hotplug;
static qal_atomic_u32_t qal_pending_events;
static qal_atomic_u32_t qal_device_list_gen;

/* Invoked on OpenAL Soft's background notification thread: keep strictly lock-free
 * and never call engine APIs or ALC functions from inside this callback. */
static void ALC_APIENTRY qal_system_event_cb(ALCenum eventType, ALCenum deviceType,
                                             ALCdevice *ev_device, ALCsizei length,
                                             const ALCchar *message, void *userParam)
{
    (void)ev_device;
    (void)length;
    (void)message;
    (void)userParam;

    if (deviceType != ALC_PLAYBACK_DEVICE_SOFT)
        return;

    switch (eventType) {
    case ALC_EVENT_TYPE_DEFAULT_DEVICE_CHANGED_SOFT:
        qal_atomic_or(&qal_pending_events, QAL_EV_DEFAULT_CHANGED);
        qal_atomic_inc(&qal_device_list_gen);
        break;
    case ALC_EVENT_TYPE_DEVICE_ADDED_SOFT:
        qal_atomic_or(&qal_pending_events, QAL_EV_DEVICE_ADDED);
        qal_atomic_inc(&qal_device_list_gen);
        break;
    case ALC_EVENT_TYPE_DEVICE_REMOVED_SOFT:
        qal_atomic_or(&qal_pending_events, QAL_EV_DEVICE_REMOVED);
        qal_atomic_inc(&qal_device_list_gen);
        break;
    default:
        break;
    }
}

static void *qal_preopen_worker(void *arg)
{
    (void)arg;
    return alcOpenDevice(NULL);
}

static ALCdevice *qal_take_preopened_device(void)
{
    if (qal_preopen_running) {
        void *res = NULL;
        pthread_join(qal_preopen_thread, &res);
        qal_preopen_running = false;
        qal_preopen_device = (ALCdevice *)res;
    }
    ALCdevice *dev = qal_preopen_device;
    qal_preopen_device = NULL;
    return dev;
}

void QAL_StartAsyncPreopen(void)
{
    if (qal_preopen_running || qal_preopen_device || device || handle)
        return;

    al_driver = Cvar_Get("al_driver", "", 0);
    al_device = Cvar_Get("al_device", "", CVAR_ARCHIVE);
    if (al_driver->string[0] || al_device->string[0])
        return;

    if (pthread_create(&qal_preopen_thread, NULL, qal_preopen_worker, NULL) == 0) {
        qal_preopen_running = true;
    }
}

void QAL_CancelAsyncPreopen(void)
{
    ALCdevice *dev = qal_take_preopened_device();
    if (dev) {
        alcCloseDevice(dev);
    }
}

static const char *get_device_list_active(void)
{
    if (qalcIsExtensionPresent && qalcGetString) {
        if (qalcIsExtensionPresent(NULL, "ALC_ENUMERATE_ALL_EXT"))
            return qalcGetString(NULL, ALC_ALL_DEVICES_SPECIFIER);
        return qalcGetString(NULL, ALC_DEVICE_SPECIFIER);
    }

    /* Allow device enumeration using built-in OpenAL Soft even before OpenAL is
     * started (for example when inspecting Audio Settings while Software DMA is active). */
    if (!handle && (!al_driver || !*al_driver->string)) {
        if (alcIsExtensionPresent(NULL, "ALC_ENUMERATE_ALL_EXT"))
            return alcGetString(NULL, ALC_ALL_DEVICES_SPECIFIER);
        return alcGetString(NULL, ALC_DEVICE_SPECIFIER);
    }

    return NULL;
}

static void qal_unregister_system_events(void)
{
    if (!qal_system_events_active)
        return;

    if (qalcEventControlSOFT && qal_num_subscribed_events > 0) {
        qalcEventControlSOFT(qal_num_subscribed_events, qal_subscribed_events, ALC_FALSE);
    }
    if (qalcEventCallbackSOFT) {
        qalcEventCallbackSOFT(NULL, NULL);
    }

    qal_num_subscribed_events = 0;
    qal_system_events_active = false;
}

static void qal_register_system_events(void)
{
    qal_unregister_system_events();

    if (!qalcIsExtensionPresent || !qalcGetProcAddress)
        return;
    if (!qalcIsExtensionPresent(NULL, "ALC_SOFT_system_events"))
        return;

    qalcEventIsSupportedSOFT = (LPALCEVENTISSUPPORTEDSOFT)qalcGetProcAddress(NULL, "alcEventIsSupportedSOFT");
    qalcEventControlSOFT     = (LPALCEVENTCONTROLSOFT)qalcGetProcAddress(NULL, "alcEventControlSOFT");
    qalcEventCallbackSOFT    = (LPALCEVENTCALLBACKSOFT)qalcGetProcAddress(NULL, "alcEventCallbackSOFT");

    if (!qalcEventIsSupportedSOFT || !qalcEventControlSOFT || !qalcEventCallbackSOFT) {
        qalcEventIsSupportedSOFT = NULL;
        qalcEventControlSOFT = NULL;
        qalcEventCallbackSOFT = NULL;
        return;
    }

    static const ALCenum candidates[] = {
        ALC_EVENT_TYPE_DEFAULT_DEVICE_CHANGED_SOFT,
        ALC_EVENT_TYPE_DEVICE_ADDED_SOFT,
        ALC_EVENT_TYPE_DEVICE_REMOVED_SOFT,
    };

    qal_num_subscribed_events = 0;
    for (size_t i = 0; i < q_countof(candidates); i++) {
        if (qalcEventIsSupportedSOFT(candidates[i], ALC_PLAYBACK_DEVICE_SOFT) == ALC_EVENT_SUPPORTED_SOFT) {
            qal_subscribed_events[qal_num_subscribed_events++] = candidates[i];
        }
    }

    if (qal_num_subscribed_events == 0)
        return;

    qalcEventCallbackSOFT(qal_system_event_cb, NULL);
    if (!qalcEventControlSOFT(qal_num_subscribed_events, qal_subscribed_events, ALC_TRUE)) {
        qalcEventCallbackSOFT(NULL, NULL);
        qal_num_subscribed_events = 0;
        Com_DPrintf("OpenAL: ALC_SOFT_system_events failed to enable callbacks\n");
        return;
    }

    qal_system_events_active = true;
    Com_DPrintf("OpenAL: enabled ALC_SOFT_system_events (%d playback event types)\n",
                (int)qal_num_subscribed_events);
}

static void qal_device_changed(cvar_t *self)
{
    if (qal_in_cvar_reset || !device)
        return;

    if (!strcmp(self->string, "?")) {
        QAL_PrintDeviceList();
        qal_in_cvar_reset = true;
        Cvar_Reset(self);
        qal_in_cvar_reset = false;
        return;
    }

    if (qalcReopenDeviceSOFT) {
        qal_atomic_or(&qal_pending_events, QAL_EV_USER_REOPEN);
    } else {
        cvar_modified |= CVAR_SOUND;
    }
}

static void qal_hrtf_changed(cvar_t *self)
{
    (void)self;
    if (!device)
        return;

    if (qalcResetDeviceSOFT || qalcReopenDeviceSOFT) {
        qal_atomic_or(&qal_pending_events, QAL_EV_USER_RESET_HRTF);
    } else {
        cvar_modified |= CVAR_SOUND;
    }
}

static int qal_resolve_hrtf_index(void)
{
    if (!device || !qal_has_hrtf || !qalcGetIntegerv || !qalcGetStringiSOFT)
        return -1;
    if (!s_alHrtfId || !s_alHrtfId->string[0])
        return -1;

    ALCint count = 0;
    qalcGetIntegerv(device, ALC_NUM_HRTF_SPECIFIERS_SOFT, 1, &count);
    if (count <= 0)
        return -1;
    if (count > 64)
        count = 64;

    const char *names[64];
    for (ALCint i = 0; i < count; i++) {
        names[i] = qalcGetStringiSOFT(device, ALC_HRTF_SPECIFIER_SOFT, i);
    }
    return QAL_ResolveHrtfSpecifierIndex(s_alHrtfId->string, names, (int)count);
}

static size_t qal_build_active_attribs(ALCint *attrs, size_t max_attrs)
{
    int hrtf_mode = al_hrtf ? al_hrtf->integer : 0;
    int hrtf_idx = qal_resolve_hrtf_index();
    qal_output_mode_t out_mode = QAL_ParseOutputMode(s_alOutputMode ? s_alOutputMode->string : "auto");
    bool limiter_on = !s_alOutputLimiter || s_alOutputLimiter->integer != 0;
    return QAL_BuildDeviceAttribsEx(hrtf_mode, qal_has_hrtf, hrtf_idx,
                                    out_mode, qal_has_output_mode,
                                    limiter_on, qal_has_output_limiter,
                                    (int *)attrs, max_attrs);
}

static int qal_cached_sample_rate;

static void qal_refresh_sample_rate(void)
{
    qal_cached_sample_rate = 0;
    if (!device || !qalcGetIntegerv)
        return;
    ALCint freq = 0;
    qalcGetIntegerv(device, ALC_FREQUENCY, 1, &freq);
    if (freq >= 11025 && freq <= 192000)
        qal_cached_sample_rate = (int)freq;
}

static int qal_query_output_mode_flag(void)
{
    if (device && qalcIsExtensionPresent && qalcGetIntegerv &&
        qalcIsExtensionPresent(device, "ALC_SOFT_output_mode")) {
        ALCint mode = 0;
        qalcGetIntegerv(device, ALC_OUTPUT_MODE_SOFT, 1, &mode);
        Com_DDPrintf("ALC_OUTPUT_MODE_SOFT: %#x\n", mode);
        if (mode != ALC_STEREO_BASIC_SOFT)
            return 1;
    }
    return 0;
}

void QAL_Shutdown(void)
{
    qal_unregister_system_events();

    if (al_device) {
        al_device->changed = NULL;
        al_device->flags &= ~CVAR_SOUND;
    }
    if (al_hrtf) {
        al_hrtf->changed = NULL;
        al_hrtf->flags &= ~CVAR_SOUND;
    }
    if (s_alHrtfId) {
        s_alHrtfId->changed = NULL;
        s_alHrtfId->flags &= ~CVAR_SOUND;
    }
    if (s_alOutputMode) {
        s_alOutputMode->changed = NULL;
        s_alOutputMode->flags &= ~CVAR_SOUND;
    }
    if (s_alOutputLimiter) {
        s_alOutputLimiter->changed = NULL;
        s_alOutputLimiter->flags &= ~CVAR_SOUND;
    }

    if (context) {
        qalcMakeContextCurrent(NULL);
        qalcDestroyContext(context);
        context = NULL;
    }
    if (device) {
        qalcCloseDevice(device);
        device = NULL;
    }

    qalcReopenDeviceSOFT = NULL;
    qalcResetDeviceSOFT = NULL;
    qalcGetStringiSOFT = NULL;
    qalcEventIsSupportedSOFT = NULL;
    qalcEventControlSOFT = NULL;
    qalcEventCallbackSOFT = NULL;
    qalDeferUpdatesSOFT = NULL;
    qalProcessUpdatesSOFT = NULL;
    qalGetStringiSOFT = NULL;
    qal_cached_sample_rate = 0;
    qal_has_hrtf = false;
    qal_has_output_mode = false;
    qal_has_output_limiter = false;
    qal_has_disconnect = false;
    qal_max_aux_sends = 0;
    QAL_HotplugInitState(&qal_hotplug);
    qal_atomic_exchange(&qal_pending_events, QAL_EV_NONE);

    for (int i = 0; i < q_countof(sections); i++) {
        const alsection_t *sec = &sections[i];
        const alfunction_t *func;

        for (func = sec->functions; func->name; func++)
            *(void **)func->dest = NULL;
    }

    if (handle) {
        Sys_FreeLibrary(handle);
        handle = NULL;
    }

    QAL_CancelAsyncPreopen();

    if (al_driver)
        al_driver->flags &= ~CVAR_SOUND;
}

static const char *const al_drivers[] = {
#ifdef _WIN32
    "soft_oal", "openal32"
#elif (defined __APPLE__)
    "libopenal.1.dylib", "libopenal.dylib"
#else
    "libopenal.so.1", "libopenal.so"
#endif
};

void QAL_EnumDevices(void (*sink)(const char *device_name, void *ctx), void *ctx)
{
    if (!sink)
        return;

    const char *list = get_device_list_active();
    const char *names[64];
    size_t count = QAL_ParseDeviceList(list, names, q_countof(names));
    for (size_t i = 0; i < count; i++) {
        sink(names[i], ctx);
    }
}

void QAL_PrintDeviceList(void)
{
    const char *list = get_device_list_active();
    const char *names[64];
    size_t count = QAL_ParseDeviceList(list, names, q_countof(names));
    const char *active = QAL_GetDeviceName();

    if (count == 0) {
        Com_Printf("No OpenAL playback devices available\n");
        return;
    }

    Com_Printf("Available OpenAL playback devices (%zu):\n", count);
    for (size_t i = 0; i < count; i++) {
        bool is_active = active && !strcmp(active, names[i]);
        Com_Printf("  %c %s\n", is_active ? '*' : ' ', names[i]);
    }
}

void QAL_EnumHrtfs(void (*sink)(int index, const char *hrtf_name, void *ctx), void *ctx)
{
    if (!sink || !device || !qal_has_hrtf || !qalcGetIntegerv || !qalcGetStringiSOFT)
        return;

    ALCint count = 0;
    qalcGetIntegerv(device, ALC_NUM_HRTF_SPECIFIERS_SOFT, 1, &count);
    if (count > 64)
        count = 64;
    for (ALCint i = 0; i < count; i++) {
        const char *name = qalcGetStringiSOFT(device, ALC_HRTF_SPECIFIER_SOFT, i);
        if (name && *name)
            sink((int)i, name, ctx);
    }
}

void QAL_PrintHrtfList(void)
{
    if (!device || !qal_has_hrtf || !qalcGetIntegerv || !qalcGetStringiSOFT) {
        Com_Printf("HRTF enumeration not supported by active OpenAL device.\n");
        return;
    }

    ALCint count = 0;
    qalcGetIntegerv(device, ALC_NUM_HRTF_SPECIFIERS_SOFT, 1, &count);
    if (count <= 0) {
        Com_Printf("Available HRTF profiles: none\n");
        return;
    }
    if (count > 64)
        count = 64;

    int sel = qal_resolve_hrtf_index();
    const char *active_name = QAL_GetActiveHrtfName();
    Com_Printf("Available HRTF profiles (%d):\n", (int)count);
    for (ALCint i = 0; i < count; i++) {
        const char *name = qalcGetStringiSOFT(device, ALC_HRTF_SPECIFIER_SOFT, i);
        if (!name)
            continue;
        bool mark = (sel == (int)i) || (sel < 0 && active_name && !Q_stricmp(active_name, name));
        Com_Printf("  %c [%d] %s\n", mark ? '*' : ' ', (int)i, name);
    }
}

int QAL_Init(void)
{
    const alsection_t *sec;
    const alfunction_t *func;
    ALCint major, minor;
    int i;

    al_driver = Cvar_Get("al_driver", "", 0);
    al_device = Cvar_Get("al_device", "", CVAR_ARCHIVE);
    al_hrtf = Cvar_Get("al_hrtf", "0", CVAR_ARCHIVE);
    s_alHrtfId = Cvar_Get("s_alHrtfId", "", CVAR_ARCHIVE);
    s_alOutputMode = Cvar_Get("s_alOutputMode", "auto", CVAR_ARCHIVE);
    s_alOutputLimiter = Cvar_Get("s_alOutputLimiter", "1", CVAR_ARCHIVE);

    QAL_HotplugInitState(&qal_hotplug);
    qal_atomic_exchange(&qal_pending_events, QAL_EV_NONE);

    if (!*al_driver->string) {
        for (i = 0, sec = sections; i < q_countof(sections); i++, sec++)
            for (func = sec->functions; func->name; func++)
                *(void **)func->dest = func->builtin;
    } else {
        if (!Q_stricmp(al_driver->string, "auto")) {
            for (i = 0; i < q_countof(al_drivers); i++) {
                Com_DPrintf("Trying %s\n", al_drivers[i]);
                Sys_LoadLibrary(al_drivers[i], NULL, &handle);
                if (handle)
                    break;
            }
        } else {
            Com_DPrintf("Trying %s\n", al_driver->string);
            Sys_LoadLibrary(al_driver->string, NULL, &handle);
        }
        if (!handle)
            return -1;

        for (i = 0, sec = sections; i < q_countof(sections); i++, sec++) {
            if (sec->extension)
                continue;

            for (func = sec->functions; func->name; func++) {
                void *addr = Sys_GetProcAddress(handle, func->name);
                if (!addr)
                    goto fail;
                *(void **)func->dest = addr;
            }
        }
    }

    major = minor = 0;
    qalcGetIntegerv(NULL, ALC_MAJOR_VERSION, 1, &major);
    qalcGetIntegerv(NULL, ALC_MINOR_VERSION, 1, &minor);
    if (major < 1 || minor < 0 || (major == 1 && minor == 0)) {
        Com_SetLastError("At least OpenAL 1.1 required");
        goto fail;
    }

    if (!strcmp(al_device->string, "?")) {
        QAL_PrintDeviceList();
        Cvar_Reset(al_device);
    }

    if (al_device->string[0]) {
        QAL_CancelAsyncPreopen();
        device = qalcOpenDevice(al_device->string);
        if (!device) {
            Com_WPrintf("OpenAL device '%s' unavailable; falling back to system default.\n",
                        al_device->string);
            device = qalcOpenDevice(NULL);
            if (device) {
                qal_hotplug.fallback_to_default = true;
            }
        }
    } else if (!handle) {
        device = qal_take_preopened_device();
        if (!device) {
            device = qalcOpenDevice(NULL);
        }
    } else {
        QAL_CancelAsyncPreopen();
        device = qalcOpenDevice(NULL);
    }

    if (!device) {
        Com_SetLastError(va("alcOpenDevice(%s) failed", al_device->string));
        goto fail;
    }

    Com_DDPrintf("ALC_EXTENSIONS: %s\n", qalcGetString(device, ALC_EXTENSIONS));

    qal_has_hrtf = qalcIsExtensionPresent(device, "ALC_SOFT_HRTF") != ALC_FALSE;
    qal_has_output_mode = qalcIsExtensionPresent(device, "ALC_SOFT_output_mode") != ALC_FALSE;
    qal_has_output_limiter = qalcIsExtensionPresent(device, "ALC_SOFT_output_limiter") != ALC_FALSE;
    qal_has_disconnect = qalcIsExtensionPresent(device, "ALC_EXT_disconnect") != ALC_FALSE;
    bool has_efx_ext = qalcIsExtensionPresent(device, "ALC_EXT_EFX") != ALC_FALSE;
    if (qal_has_hrtf && qalcGetProcAddress) {
        qalcGetStringiSOFT = (LPALCGETSTRINGISOFT)qalcGetProcAddress(device, "alcGetStringiSOFT");
        qalcResetDeviceSOFT = (LPALCRESETDEVICESOFT)qalcGetProcAddress(device, "alcResetDeviceSOFT");
    }

    if (qal_has_hrtf || qal_has_output_mode || qal_has_output_limiter || has_efx_ext) {
        ALCint attrs[14] = { 0 };
        size_t n = qal_build_active_attribs(attrs, q_countof(attrs) - 2);
        if (has_efx_ext && n + 3 <= q_countof(attrs)) {
            attrs[n++] = ALC_MAX_AUXILIARY_SENDS;
            attrs[n++] = 2;
            attrs[n] = 0;
        }
        context = qalcCreateContext(device, n > 0 ? attrs : NULL);
    } else {
        context = qalcCreateContext(device, NULL);
    }
    if (!context) {
        Com_SetLastError("alcCreateContext failed");
        goto fail;
    }

    if (!qalcMakeContextCurrent(context)) {
        Com_SetLastError("alcMakeContextCurrent failed");
        goto fail;
    }

    if (qalcIsExtensionPresent(device, "ALC_SOFT_reopen_device")) {
        qalcReopenDeviceSOFT = (LPALCREOPENDEVICESOFT)qalcGetProcAddress(device, "alcReopenDeviceSOFT");
    }
    qal_register_system_events();

    if (handle) {
        for (i = 0, sec = sections; i < q_countof(sections); i++, sec++) {
            if (!sec->extension)
                continue;
            if (!qalcIsExtensionPresent(device, sec->extension))
                continue;

            for (func = sec->functions; func->name; func++) {
                void *addr = qalGetProcAddress(func->name);
                if (!addr)
                    break;
                *(void **)func->dest = addr;
            }

            if (func->name) {
                for (func = sec->functions; func->name; func++)
                    *(void **)func->dest = NULL;

                Com_EPrintf("Couldn't load extension %s\n", sec->extension);
                continue;
            }

            Com_DPrintf("Loaded extension %s\n", sec->extension);
        }
    } else {
        for (i = 0, sec = sections; i < q_countof(sections); i++, sec++) {
            if (!sec->extension)
                continue;
            if (qalcIsExtensionPresent(device, sec->extension))
                continue;

            for (func = sec->functions; func->name; func++)
                *(void **)func->dest = NULL;
        }
    }

    al_driver->flags |= CVAR_SOUND;
    al_device->changed = qal_device_changed;
    if (!qalcReopenDeviceSOFT)
        al_device->flags |= CVAR_SOUND;

    if (qal_has_hrtf) {
        al_hrtf->changed = qal_hrtf_changed;
        s_alHrtfId->changed = qal_hrtf_changed;
        if (!qalcResetDeviceSOFT && !qalcReopenDeviceSOFT) {
            al_hrtf->flags |= CVAR_SOUND;
            s_alHrtfId->flags |= CVAR_SOUND;
        }
    }
    if (qal_has_output_mode) {
        s_alOutputMode->changed = qal_hrtf_changed;
        if (!qalcResetDeviceSOFT && !qalcReopenDeviceSOFT)
            s_alOutputMode->flags |= CVAR_SOUND;
    }
    if (qal_has_output_limiter) {
        s_alOutputLimiter->changed = qal_hrtf_changed;
        if (!qalcResetDeviceSOFT && !qalcReopenDeviceSOFT)
            s_alOutputLimiter->flags |= CVAR_SOUND;
    }

    qal_max_aux_sends = 0;
    if (has_efx_ext && qalcGetIntegerv) {
        ALCint max_sends = 0;
        qalcGetIntegerv(device, ALC_MAX_AUXILIARY_SENDS, 1, &max_sends);
        qal_max_aux_sends = (int)max_sends;
    }

    if (qalIsExtensionPresent && qalGetProcAddress &&
        qalIsExtensionPresent("AL_SOFT_deferred_updates")) {
        qalDeferUpdatesSOFT = (LPALDEFERUPDATESSOFT)qalGetProcAddress("alDeferUpdatesSOFT");
        qalProcessUpdatesSOFT = (LPALPROCESSUPDATESSOFT)qalGetProcAddress("alProcessUpdatesSOFT");
        if (!qalDeferUpdatesSOFT || !qalProcessUpdatesSOFT) {
            qalDeferUpdatesSOFT = NULL;
            qalProcessUpdatesSOFT = NULL;
        }
    }

    if (qalIsExtensionPresent && qalGetProcAddress &&
        qalIsExtensionPresent("AL_SOFT_source_resampler")) {
        qalGetStringiSOFT = (LPALGETSTRINGISOFT)qalGetProcAddress("alGetStringiSOFT");
    }

    qal_refresh_sample_rate();
    qal_atomic_inc(&qal_device_list_gen);

    return qal_query_output_mode_flag();

fail:
    QAL_Shutdown();
    return -1;
}

bool QAL_PollHotplug(int *out_output_mode_flag)
{
    if (!device)
        return false;

    uint64_t now_ms = Sys_Milliseconds();
    uint32_t events = qal_atomic_exchange(&qal_pending_events, QAL_EV_NONE);
    bool connected = true;

    bool poll_due = (now_ms < qal_hotplug.last_poll_ms) ||
        (now_ms - qal_hotplug.last_poll_ms >= QAL_HOTPLUG_POLL_INTERVAL_MS);
    bool should_poll_disconnect = (events != QAL_EV_NONE) || poll_due;

    const char *configured = (al_device && al_device->string[0]) ? al_device->string : "";
    const bool configured_is_set = configured[0] != '\0';
    const char *avail = NULL;

    if (should_poll_disconnect) {
        qal_hotplug.last_poll_ms = now_ms;
        if (qal_has_disconnect) {
            ALCint status = ALC_TRUE;
            qalcGetIntegerv(device, ALC_CONNECTED, 1, &status);
            connected = (status != ALC_FALSE);
        }

        /* Fallback device-list hotplug polling when ALC_SOFT_system_events is
         * unavailable (e.g. system OpenAL Soft 1.23.x on Linux PulseAudio). */
        if (!qal_system_events_active && configured_is_set) {
            avail = get_device_list_active();
            if (avail) {
                bool present = QAL_DeviceListContains(avail, configured);
                if (!qal_hotplug.fallback_to_default && !present) {
                    events |= QAL_EV_DEVICE_REMOVED;
                } else if (qal_hotplug.fallback_to_default && present) {
                    events |= QAL_EV_DEVICE_ADDED;
                }
            }
        }
    }

    if (events == QAL_EV_NONE && connected &&
        (!qal_hotplug.disconnected || !poll_due))
        return false;

    if (!avail && (events != QAL_EV_NONE || !connected || qal_hotplug.disconnected)) {
        avail = get_device_list_active();
    }

    qal_hotplug_input_t in = {
        .events = events,
        .device_connected = connected,
        .has_reopen_ext = qalcReopenDeviceSOFT != NULL,
        .has_reset_ext = qalcResetDeviceSOFT != NULL,
        .configured_device = configured,
        .available_devices = avail,
        .now_ms = now_ms,
    };

    qal_hotplug_action_t action = QAL_EvaluateHotplug(&qal_hotplug, &in);
    if (action == QAL_ACTION_NONE)
        return false;

    if (action == QAL_ACTION_NEED_RESTART) {
        Com_Printf("OpenAL: audio output state changed; scheduling snd_restart.\n");
        cvar_modified |= CVAR_SOUND;
        return false;
    }

    ALCint attrs[12] = { 0 };
    const ALCint *attr_ptr = NULL;
    if (qal_has_hrtf || qal_has_output_mode || qal_has_output_limiter) {
        if (qal_build_active_attribs(attrs, q_countof(attrs)) > 0)
            attr_ptr = attrs;
    }

    bool ok = false;
    if (action == QAL_ACTION_RESET_DEVICE) {
        ok = qalcResetDeviceSOFT(device, attr_ptr) != ALC_FALSE;
        if (ok) {
            Com_Printf("OpenAL: updated device settings (mode: %s, HRTF: %s)\n",
                       QAL_GetOutputModeString(), QAL_GetHrtfStatus());
        } else {
            Com_WPrintf("OpenAL: alcResetDeviceSOFT failed; scheduling snd_restart.\n");
            cvar_modified |= CVAR_SOUND;
            return false;
        }
    } else if (action == QAL_ACTION_REOPEN_CONFIGURED) {
        ok = qalcReopenDeviceSOFT(device, configured, attr_ptr) != ALC_FALSE;
        if (ok) {
            QAL_NoteReopenResult(&qal_hotplug, action, true, configured_is_set, now_ms);
            Com_Printf("OpenAL: switched output device to %s (mode: %s, HRTF: %s)\n",
                       QAL_GetDeviceName() ? QAL_GetDeviceName() : configured,
                       QAL_GetOutputModeString(), QAL_GetHrtfStatus());
        } else {
            Com_WPrintf("OpenAL: could not open '%s'; falling back to system default.\n", configured);
            bool fb_ok = qalcReopenDeviceSOFT(device, NULL, attr_ptr) != ALC_FALSE;
            QAL_NoteReopenResult(&qal_hotplug, QAL_ACTION_REOPEN_DEFAULT, fb_ok, configured_is_set, now_ms);
            ok = fb_ok;
            if (fb_ok) {
                Com_Printf("OpenAL: active fallback output device is %s\n",
                           QAL_GetDeviceName() ? QAL_GetDeviceName() : "(system default)");
            }
        }
    } else if (action == QAL_ACTION_REOPEN_DEFAULT) {
        ok = qalcReopenDeviceSOFT(device, NULL, attr_ptr) != ALC_FALSE;
        QAL_NoteReopenResult(&qal_hotplug, action, ok, configured_is_set, now_ms);
        if (ok) {
            Com_Printf("OpenAL: migrated playback to %s (mode: %s, HRTF: %s)\n",
                       QAL_GetDeviceName() ? QAL_GetDeviceName() : "(system default)",
                       QAL_GetOutputModeString(), QAL_GetHrtfStatus());
        } else {
            Com_DPrintf("OpenAL: default output reopen failed; will retry automatically.\n");
        }
    }

    if (ok) {
        qal_refresh_sample_rate();
        qal_atomic_inc(&qal_device_list_gen);
        if (out_output_mode_flag)
            *out_output_mode_flag = qal_query_output_mode_flag();
    }

    return ok;
}

int QAL_GetSampleRate(void)
{
    if (qal_cached_sample_rate > 0)
        return qal_cached_sample_rate;
    qal_refresh_sample_rate();
    return qal_cached_sample_rate;
}

const char *QAL_GetDeviceName(void)
{
    if (!device || !qalcGetString)
        return NULL;

    if (qalcIsExtensionPresent && qalcIsExtensionPresent(NULL, "ALC_ENUMERATE_ALL_EXT")) {
        const char *name = qalcGetString(device, ALC_ALL_DEVICES_SPECIFIER);
        if (name && *name)
            return name;
    }

    return qalcGetString(device, ALC_DEVICE_SPECIFIER);
}

const char *QAL_GetHrtfStatus(void)
{
    if (!device || !qal_has_hrtf || !qalcGetIntegerv)
        return "unsupported";

    ALCint status = 0;
    qalcGetIntegerv(device, ALC_HRTF_STATUS_SOFT, 1, &status);
    return QAL_HrtfStatusToString(status);
}

const char *QAL_GetActiveHrtfName(void)
{
    if (!device || !qal_has_hrtf || !qalcGetString)
        return "none";
    const char *name = qalcGetString(device, ALC_HRTF_SPECIFIER_SOFT);
    return (name && *name) ? name : "default";
}

const char *QAL_GetOutputModeString(void)
{
    if (!device || !qal_has_output_mode || !qalcGetIntegerv)
        return "default";
    ALCint mode = 0;
    qalcGetIntegerv(device, ALC_OUTPUT_MODE_SOFT, 1, &mode);
    return QAL_OutputModeAlcEnumToString((int)mode);
}

const char *QAL_GetRequestedOutputModeString(void)
{
    return QAL_OutputModeToString(QAL_ParseOutputMode(s_alOutputMode ? s_alOutputMode->string : "auto"));
}

const char *QAL_GetOutputLimiterString(void)
{
    if (!device || !qal_has_output_limiter || !qalcGetIntegerv)
        return "unavailable";
    ALCint val = ALC_FALSE;
    qalcGetIntegerv(device, ALC_OUTPUT_LIMITER_SOFT, 1, &val);
    return val ? "enabled" : "disabled";
}

int QAL_GetMaxAuxSends(void)
{
    return qal_max_aux_sends;
}

bool QAL_HasHotplugSupport(void)
{
    return qalcReopenDeviceSOFT != NULL && (qal_system_events_active || qal_has_disconnect);
}

bool QAL_HasDisconnectSupport(void)
{
    return qal_has_disconnect;
}

unsigned QAL_GetDeviceListGeneration(void)
{
    return (unsigned)qal_atomic_load(&qal_device_list_gen);
}
