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

#pragma once

#define AL_ALEXT_PROTOTYPES

#include <AL/al.h>
#include <AL/alext.h>
#include <AL/efx.h>
#include <AL/efx-presets.h>

#ifndef QALAPI
#define QALAPI extern
#endif

#ifndef AL_SOFT_direct_channels_remix
#define AL_REMIX_UNMATCHED_SOFT     0x0002
#endif

#ifndef AL_EXT_SOURCE_RADIUS
#define AL_SOURCE_RADIUS            0x1031
#endif

// AL 1.1
QALAPI LPALBUFFERDATA qalBufferData;
QALAPI LPALBUFFERIV qalBufferiv;
QALAPI LPALDELETEBUFFERS qalDeleteBuffers;
QALAPI LPALDELETESOURCES qalDeleteSources;
QALAPI LPALDISABLE qalDisable;
QALAPI LPALDISTANCEMODEL qalDistanceModel;
QALAPI LPALDOPPLERFACTOR qalDopplerFactor;
QALAPI LPALENABLE qalEnable;
QALAPI LPALGENBUFFERS qalGenBuffers;
QALAPI LPALGENSOURCES qalGenSources;
QALAPI LPALGETENUMVALUE qalGetEnumValue;
QALAPI LPALGETERROR qalGetError;
QALAPI LPALGETINTEGERV qalGetIntegerv;
QALAPI LPALGETPROCADDRESS qalGetProcAddress;
QALAPI LPALGETSOURCEF qalGetSourcef;
QALAPI LPALGETSOURCEI qalGetSourcei;
QALAPI LPALGETSTRING qalGetString;
QALAPI LPALISEXTENSIONPRESENT qalIsExtensionPresent;
QALAPI LPALLISTENER3F qalListener3f;
QALAPI LPALLISTENERF qalListenerf;
QALAPI LPALLISTENERFV qalListenerfv;
QALAPI LPALSOURCE3F qalSource3f;
QALAPI LPALSOURCEPAUSE qalSourcePause;
QALAPI LPALSOURCEPLAY qalSourcePlay;
QALAPI LPALSOURCEQUEUEBUFFERS qalSourceQueueBuffers;
QALAPI LPALSOURCESTOP qalSourceStop;
QALAPI LPALSOURCEUNQUEUEBUFFERS qalSourceUnqueueBuffers;
QALAPI LPALSOURCEF qalSourcef;
QALAPI LPALSOURCEI qalSourcei;
QALAPI LPALSOURCE3I qalSource3i;
QALAPI LPALSPEEDOFSOUND qalSpeedOfSound;

// ALC_EXT_EFX
QALAPI LPALDELETEFILTERS qalDeleteFilters;
QALAPI LPALFILTERF qalFilterf;
QALAPI LPALFILTERI qalFilteri;
QALAPI LPALGENFILTERS qalGenFilters;
QALAPI LPALGENEFFECTS qalGenEffects;
QALAPI LPALDELETEEFFECTS qalDeleteEffects;
QALAPI LPALEFFECTI qalEffecti;
QALAPI LPALEFFECTIV qalEffectiv;
QALAPI LPALEFFECTF qalEffectf;
QALAPI LPALEFFECTFV qalEffectfv;
QALAPI LPALGENAUXILIARYEFFECTSLOTS qalGenAuxiliaryEffectSlots;
QALAPI LPALDELETEAUXILIARYEFFECTSLOTS qalDeleteAuxiliaryEffectSlots;
QALAPI LPALAUXILIARYEFFECTSLOTI qalAuxiliaryEffectSloti;
QALAPI LPALAUXILIARYEFFECTSLOTF qalAuxiliaryEffectSlotf;

// AL_SOFT_deferred_updates (optional)
#ifndef AL_SOFT_deferred_updates
typedef void (AL_APIENTRY *LPALDEFERUPDATESSOFT)(void);
typedef void (AL_APIENTRY *LPALPROCESSUPDATESSOFT)(void);
#endif
QALAPI LPALDEFERUPDATESSOFT qalDeferUpdatesSOFT;
QALAPI LPALPROCESSUPDATESSOFT qalProcessUpdatesSOFT;

// AL_SOFT_source_resampler (optional; #93)
#ifndef AL_SOFT_source_resampler
#define AL_NUM_RESAMPLERS_SOFT      0x1210
#define AL_DEFAULT_RESAMPLER_SOFT   0x1211
#define AL_SOURCE_RESAMPLER_SOFT    0x1212
#define AL_RESAMPLER_NAME_SOFT      0x1213
typedef const ALchar *(AL_APIENTRY *LPALGETSTRINGISOFT)(ALenum pname, ALsizei index);
#endif
QALAPI LPALGETSTRINGISOFT qalGetStringiSOFT;

void QAL_StartAsyncPreopen(void);
void QAL_CancelAsyncPreopen(void);
int QAL_Init(void);
void QAL_Shutdown(void);
int QAL_GetSampleRate(void);
const char *QAL_GetDeviceName(void);
const char *QAL_GetHrtfStatus(void);
const char *QAL_GetActiveHrtfName(void);
const char *QAL_GetOutputModeString(void);
const char *QAL_GetRequestedOutputModeString(void);
const char *QAL_GetOutputLimiterString(void);
int QAL_GetMaxAuxSends(void);
bool QAL_HasHotplugSupport(void);
bool QAL_HasDisconnectSupport(void);
bool QAL_PollHotplug(int *out_output_mode_flag);
void QAL_EnumDevices(void (*sink)(const char *device_name, void *ctx), void *ctx);
void QAL_PrintDeviceList(void);
void QAL_EnumHrtfs(void (*sink)(int index, const char *hrtf_name, void *ctx), void *ctx);
void QAL_PrintHrtfList(void);
unsigned QAL_GetDeviceListGeneration(void);
