/*
 * Copyright (C) 2026 fnTech2 contributors
 *
 * Clean-room unit tests for multi-game music subsystems:
 *   - Standard MIDI File (SMF Format 0 & 1) parser & stereo GM synthesizer
 *   - Soldier of Fortune .dms Dynamic Music Script & split-stereo .adp streaming
 *   - Daikatana CVSC music.vsc map-to-track resolution
 *   - Display title formatting for all supported music extensions
 */

#include "client/sound/midi_synth.h"
#include "client/sound/qal_hotplug.h"
#include "common/error.h"
#include "format/sof.h"
#include "format/daikatana.h"
#include "shared/shared.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Minimal zone/common stubs for linking sof_assets.c in a standalone test */
void *Z_Malloc(size_t size) { return malloc(size ? size : 1); }
void *Z_Mallocz(size_t size) { return calloc(1, size ? size : 1); }
void Z_Free(void *ptr) { free(ptr); }
void Com_LPrintf(print_type_t type, const char *fmt, ...)
{
    (void)type;
    (void)fmt;
}
void Com_Error(error_type_t code, const char *fmt, ...)
{
    (void)code;
    (void)fmt;
    abort();
}

static int g_failures = 0;

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, (msg)); \
        g_failures++; \
    } \
} while (0)

static void write_be16(uint8_t *dst, uint16_t v)
{
    dst[0] = (uint8_t)((v >> 8) & 0xFFu);
    dst[1] = (uint8_t)(v & 0xFFu);
}

static void write_be32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)((v >> 24) & 0xFFu);
    dst[1] = (uint8_t)((v >> 16) & 0xFFu);
    dst[2] = (uint8_t)((v >> 8) & 0xFFu);
    dst[3] = (uint8_t)(v & 0xFFu);
}

static size_t build_test_smf_format0(uint8_t *buf, size_t cap)
{
    static const uint8_t trk[] = {
        /* Track name "Casa1 Theme" */
        0x00, 0xFF, 0x03, 0x0B, 'C','a','s','a','1',' ','T','h','e','m','e',
        /* Tempo: 500000 usec/qn (120 BPM) */
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,
        /* Program Change ch0: Church Organ (19) */
        0x00, 0xC0, 19,
        /* CC7 Volume = 120, CC10 Pan = 16 (left-biased), CC64 Sustain on */
        0x00, 0xB0, 7, 120,
        0x00, 0xB0, 10, 16,
        0x00, 0xB0, 64, 127,
        /* Note On A4 (69) vel 110 */
        0x00, 0x90, 69, 110,
        /* Pitch bend up after 60 ticks */
        0x3C, 0xE0, 0x00, 0x60,
        /* Note Off A4 after 60 ticks (held by sustain), then release sustain */
        0x3C, 0x80, 69, 0,
        0x3C, 0xB0, 64, 0,
        /* End of track */
        0x3C, 0xFF, 0x2F, 0x00
    };
    size_t total = 14u + 8u + sizeof(trk);
    if (total > cap)
        return 0;

    memcpy(buf, "MThd", 4);
    write_be32(buf + 4, 6u);
    write_be16(buf + 8, 0u);    /* Format 0 */
    write_be16(buf + 10, 1u);   /* 1 track */
    write_be16(buf + 12, 240u); /* 240 ticks/qn */

    memcpy(buf + 14, "MTrk", 4);
    write_be32(buf + 18, (uint32_t)sizeof(trk));
    memcpy(buf + 22, trk, sizeof(trk));
    return total;
}

static size_t build_test_smf_format1_drums(uint8_t *buf, size_t cap)
{
    static const uint8_t trk0[] = {
        0x00, 0xFF, 0x51, 0x03, 0x06, 0x1A, 0x80, /* 150 BPM */
        0x00, 0xFF, 0x2F, 0x00
    };
    static const uint8_t trk1[] = {
        0x00, 0xC1, 48,        /* String Ensemble */
        0x00, 0x91, 60, 100,   /* C4 */
        0x00, 0x91, 64, 100,   /* E4 */
        0x00, 0x91, 67, 100,   /* G4 */
        0x78, 0x91, 60, 0,     /* Note Off via vel=0 */
        0x00, 0x91, 64, 0,
        0x00, 0x91, 67, 0,
        0x00, 0xFF, 0x2F, 0x00
    };
    static const uint8_t trk2[] = {
        /* Channel 10 (index 9) percussion: kick, snare, hi-hat */
        0x00, 0x99, 36, 120,
        0x3C, 0x99, 38, 110,
        0x3C, 0x99, 42, 95,
        0x3C, 0xFF, 0x2F, 0x00
    };
    size_t total = 14u + 8u + sizeof(trk0) + 8u + sizeof(trk1) + 8u + sizeof(trk2);
    if (total > cap)
        return 0;

    memcpy(buf, "MThd", 4);
    write_be32(buf + 4, 6u);
    write_be16(buf + 8, 1u);    /* Format 1 */
    write_be16(buf + 10, 3u);   /* 3 tracks */
    write_be16(buf + 12, 120u); /* 120 ticks/qn */

    size_t pos = 14u;
    memcpy(buf + pos, "MTrk", 4); write_be32(buf + pos + 4, (uint32_t)sizeof(trk0)); pos += 8u;
    memcpy(buf + pos, trk0, sizeof(trk0)); pos += sizeof(trk0);
    memcpy(buf + pos, "MTrk", 4); write_be32(buf + pos + 4, (uint32_t)sizeof(trk1)); pos += 8u;
    memcpy(buf + pos, trk1, sizeof(trk1)); pos += sizeof(trk1);
    memcpy(buf + pos, "MTrk", 4); write_be32(buf + pos + 4, (uint32_t)sizeof(trk2)); pos += 8u;
    memcpy(buf + pos, trk2, sizeof(trk2)); pos += sizeof(trk2);
    return pos;
}

static void test_midi_synth(void)
{
    uint8_t smf[512];
    size_t len = build_test_smf_format0(smf, sizeof(smf));
    CHECK(len > 0, "build SMF format 0");

    s_midi_synth_t *s = S_MidiSynth_Create(smf, len, 44100);
    CHECK(s != NULL, "S_MidiSynth_Create Format 0");
    if (s) {
        CHECK(strcmp(S_MidiSynth_GetTitle(s), "Casa1 Theme") == 0, "SMF track title extracted");
        CHECK(S_MidiSynth_GetSampleRate(s) == 44100, "SMF sample rate");
        CHECK(S_MidiSynth_GetDurationSec(s) > 0.4, "SMF duration > 0.4s");

        int16_t pcm1[2048 * 2];
        int n1 = S_MidiSynth_RenderS16(s, pcm1, 2048);
        CHECK(n1 == 2048, "SMF rendered first 2048 frames");

        double sum_l = 0.0, sum_r = 0.0;
        for (int i = 0; i < n1; i++) {
            double l = (double)pcm1[i * 2 + 0] / 32768.0;
            double r = (double)pcm1[i * 2 + 1] / 32768.0;
            sum_l += l * l;
            sum_r += r * r;
        }
        double rms_l = sqrt(sum_l / (double)n1);
        double rms_r = sqrt(sum_r / (double)n1);
        CHECK(rms_l > 0.01 && rms_l < 0.99, "SMF left RMS audible and bounded");
        CHECK(rms_l > rms_r * 2.0, "SMF CC10 pan=16 biases left channel > right");

        /* Rewind must produce deterministic identical samples */
        S_MidiSynth_Rewind(s);
        int16_t pcm2[2048 * 2];
        int n2 = S_MidiSynth_RenderS16(s, pcm2, 2048);
        CHECK(n2 == n1 && memcmp(pcm1, pcm2, (size_t)n1 * 4u) == 0, "SMF rewind deterministic");

        /* Hotplug sample-rate change */
        S_MidiSynth_SetSampleRate(s, 48000);
        CHECK(S_MidiSynth_GetSampleRate(s) == 48000, "SMF live sample rate update");

        /* Drain until song completes */
        int safety = 0;
        while (!S_MidiSynth_IsFinished(s) && safety < 200) {
            (void)S_MidiSynth_RenderS16(s, pcm1, 2048);
            safety++;
        }
        CHECK(S_MidiSynth_IsFinished(s), "SMF finishes cleanly after decay");
        S_MidiSynth_Destroy(s);
    }

    /* Format 1 multi-track + Channel 10 drums */
    len = build_test_smf_format1_drums(smf, sizeof(smf));
    s_midi_synth_t *s1 = S_MidiSynth_Create(smf, len, 44100);
    CHECK(s1 != NULL, "S_MidiSynth_Create Format 1 with drums");
    if (s1) {
        int16_t pcm[4096 * 2];
        int got = S_MidiSynth_RenderS16(s1, pcm, 4096);
        CHECK(got == 4096, "Format 1 rendered 4096 frames");
        double energy = 0.0;
        for (int i = 0; i < got * 2; i++) {
            double v = (double)pcm[i] / 32768.0;
            energy += v * v;
        }
        CHECK(sqrt(energy / (double)(got * 2)) > 0.01, "Format 1 + drums audible");
        S_MidiSynth_Destroy(s1);
    }

    /* Malformed / corrupt SMF inputs must fail safely */
    CHECK(S_MidiSynth_Create(NULL, 0, 44100) == NULL, "Reject NULL SMF");
    CHECK(S_MidiSynth_Create("RIFF1234567890", 14, 44100) == NULL, "Reject non-MIDI magic");
    uint8_t bad_hdr[14] = { 'M','T','h','d', 0,0,0,6, 0,0, 0,0, 0,0 };
    CHECK(S_MidiSynth_Create(bad_hdr, sizeof(bad_hdr), 44100) == NULL, "Reject 0-track/0-div SMF");
    uint8_t bad_tracks[14] = { 'M','T','h','d', 0,0,0,6, 0,1, 0,99, 1,0 };
    CHECK(S_MidiSynth_Create(bad_tracks, sizeof(bad_tracks), 44100) == NULL, "Reject >64 track SMF");
}

static size_t append_dms_entry(uint8_t *buf, size_t pos, const char *lpath, const char *rpath,
                               uint8_t mood_type, uint8_t script_id, uint8_t loop_flag, uint8_t vol)
{
    size_t l1 = strlen(lpath) + 1u;
    size_t l2 = strlen(rpath) + 1u;
    memcpy(buf + pos, lpath, l1); pos += l1;
    memcpy(buf + pos, rpath, l2); pos += l2;
    memset(buf + pos, 0, SOF_DMS_META_SIZE);
    buf[pos + 0] = mood_type;
    buf[pos + 1] = script_id;
    buf[pos + 2] = loop_flag;
    buf[pos + 3] = vol;
    return pos + SOF_DMS_META_SIZE;
}

static void test_sof_dms_and_adp_stream(void)
{
    /* 1. Multi-track SP DMS (Intro + Tension + Action) matching TSR1.dms layout */
    uint8_t dms_buf[512];
    dms_buf[0] = 11;
    dms_buf[1] = 3; dms_buf[2] = 0; dms_buf[3] = 0;
    dms_buf[4] = 120; dms_buf[5] = 50; dms_buf[6] = 200; dms_buf[7] = 160; dms_buf[8] = 255;
    size_t pos = 9;
    pos = append_dms_entry(dms_buf, pos, "sound/music/TSR1/lIntro.adp",   "sound/music/TSR1/rIntro.adp",   0, 1, 0, 220);
    pos = append_dms_entry(dms_buf, pos, "sound/music/TSR1/lTension.adp", "sound/music/TSR1/rTension.adp", 1, 0, 0, 180);
    pos = append_dms_entry(dms_buf, pos, "sound/music/TSR1/lAction.adp",  "sound/music/TSR1/rAction.adp",  3, 0, 0, 250);

    sof_dms_t dms;
    CHECK(SoF_ParseDMS(dms_buf, pos, &dms) == Q_ERR_SUCCESS, "Parse valid 3-track SoF DMS");
    CHECK(dms.num_tracks == 3u, "DMS track count == 3");
    CHECK(dms.tracks[0].loop == false && dms.tracks[0].volume == 220, "DMS Intro one-shot & volume");
    CHECK(dms.tracks[1].loop == true  && dms.tracks[1].volume == 180, "DMS Tension looping & volume");
    CHECK(dms.tracks[2].loop == true  && dms.tracks[2].volume == 250, "DMS Action looping & volume");
    CHECK(SoF_DMS_SelectTrack(&dms, SOF_MUSIC_MOOD_INTRO) == 0, "Select Intro track");
    CHECK(SoF_DMS_SelectTrack(&dms, SOF_MUSIC_MOOD_TENSION) == 1, "Select Tension track");
    CHECK(SoF_DMS_SelectTrack(&dms, SOF_MUSIC_MOOD_ACTION) == 2, "Select Action track");

    /* 2. Malformed & path-traversal DMS inputs must fail cleanly */
    CHECK(SoF_ParseDMS(dms_buf, 5, &dms) == Q_ERR_INVALID_FORMAT, "Reject truncated DMS header");
    CHECK(SoF_ParseDMS(dms_buf, pos - 4, &dms) == Q_ERR_INVALID_FORMAT, "Reject truncated DMS metadata");

    uint8_t evil_dms[256];
    memcpy(evil_dms, dms_buf, 9);
    evil_dms[1] = 1;
    size_t epos = append_dms_entry(evil_dms, 9, "../secret.adp", "sound/music/r.adp", 0, 1, 1, 100);
    CHECK(SoF_ParseDMS(evil_dms, epos, &dms) == Q_ERR_INVALID_FORMAT, "Reject path traversal in DMS");

    /* 3. Streaming split-stereo .adp decoder */
    uint8_t adp_l[68], adp_r[68];
    uint32_t rate = 22050u;
    memcpy(adp_l, &rate, 4);
    memcpy(adp_r, &rate, 4);
    for (int i = 4; i < 68; i++) {
        adp_l[i] = 0x77; /* strong positive deltas on left */
        adp_r[i] = 0xFF; /* strong negative deltas on right */
    }

    sof_adp_stream_t sl, sr;
    CHECK(SoF_ADPStream_Init(&sl, adp_l, sizeof(adp_l)) == Q_ERR_SUCCESS, "Init left ADP stream");
    CHECK(SoF_ADPStream_Init(&sr, adp_r, sizeof(adp_r)) == Q_ERR_SUCCESS, "Init right ADP stream");
    CHECK(sl.rate == 22050 && sr.rate == 22050, "ADP sample rate 22050");

    int16_t stereo1[256 * 2];
    int got = SoF_ADPStream_DecodeStereo(&sl, &sr, stereo1, 256);
    CHECK(got == 128, "Decoded exact 64 bytes -> 128 stereo frames");
    CHECK(stereo1[10 * 2 + 0] > 0 && stereo1[10 * 2 + 1] < 0, "Split L/R stereo channels distinct");
    CHECK(SoF_ADPStream_DecodeStereo(&sl, &sr, stereo1, 256) == 0, "ADP EOF returns 0");

    /* Reset produces bit-identical output */
    SoF_ADPStream_Reset(&sl);
    SoF_ADPStream_Reset(&sr);
    int16_t stereo2[256 * 2];
    int got2 = SoF_ADPStream_DecodeStereo(&sl, &sr, stereo2, 256);
    CHECK(got2 == got && memcmp(stereo1, stereo2, (size_t)got * 4u) == 0, "ADP reset deterministic");

    /* Mono fallback when right channel is NULL */
    SoF_ADPStream_Reset(&sl);
    int got_mono = SoF_ADPStream_DecodeStereo(&sl, NULL, stereo2, 64);
    CHECK(got_mono == 64 && stereo2[5 * 2 + 0] == stereo2[5 * 2 + 1], "ADP mono fallback duplicates L->R");

    /* Bad sample rate rejected */
    uint8_t bad_adp[16] = { 0 };
    CHECK(SoF_ADPStream_Init(&sl, bad_adp, sizeof(bad_adp)) == Q_ERR_INVALID_FORMAT, "Reject 0 Hz ADP");
}

static void test_daikatana_music_vsc(void)
{
    const char *plain =
        "intro,e2c\r\n"
        "e1m1a,dm1_modern_muck\r\n"
        "e2m2a,e2b\r\n"
        "e3dm2,dm3_death\r\n";
    size_t plen = strlen(plain);
    byte *encoded = (byte *)malloc(4u + plen);
    CHECK(encoded != NULL, "alloc CVSC test buffer");
    memcpy(encoded, "CVSC", 4);
    for (size_t i = 0; i < plen; i++)
        encoded[4u + i] = (byte)((uint8_t)plain[i] ^ (uint8_t)DK_VSC_XOR_KEY);

    char *decoded = NULL;
    size_t dlen = 0;
    CHECK(DK_DecodeVSC(encoded, 4u + plen, &decoded, &dlen) && decoded != NULL, "DK_DecodeVSC music.vsc");
    free(encoded);

    if (decoded) {
        char track[MAX_QPATH];
        CHECK(DK_LookupMapMusicFromVsc(decoded, "e1m1a", track, sizeof(track)) &&
              !Q_stricmp(track, "dm1_modern_muck"), "music.vsc e1m1a -> dm1_modern_muck");
        CHECK(DK_LookupMapMusicFromVsc(decoded, "E2M2A", track, sizeof(track)) &&
              !Q_stricmp(track, "e2b"), "music.vsc case-insensitive E2M2A -> e2b");
        CHECK(DK_LookupMapMusicFromVsc(decoded, "e3dm2", track, sizeof(track)) &&
              !Q_stricmp(track, "dm3_death"), "music.vsc e3dm2 -> dm3_death");
        CHECK(!DK_LookupMapMusicFromVsc(decoded, "nonexistent_map", track, sizeof(track)),
              "music.vsc unknown map returns false");
        free(decoded);
    }
}

static void test_music_display_titles(void)
{
    char out[128];
    S_FormatMusicDisplayTitle(NULL, NULL, "midi/casa1.mid", out, sizeof(out));
    CHECK(strcmp(out, "casa1") == 0, "Format .mid basename");

    S_FormatMusicDisplayTitle(NULL, NULL, "sound/music/GER1/lTension.adp", out, sizeof(out));
    CHECK(strcmp(out, "lTension") == 0, "Format .adp basename");

    S_FormatMusicDisplayTitle(NULL, NULL, "music/milsilo.mus", out, sizeof(out));
    CHECK(strcmp(out, "milsilo") == 0, "Format .mus basename");

    S_FormatMusicDisplayTitle(NULL, NULL, "music/track02.ogg", out, sizeof(out));
    CHECK(strcmp(out, "Track 02") == 0, "Format track02.ogg");
}

static void test_midi_huge_delta_no_int_overflow(void)
{
    /* Multi-hour delta gap (> INT_MAX samples at 44100 Hz) between Note On and Note Off
     * must render full 64-sample blocks cleanly without signed int overflow UB. */
    static const uint8_t trk[] = {
        /* Slow tempo: 10,000,000 usec/qn (0x989680 -> 10 sec/qn) at 1 tick/qn */
        0x00, 0xFF, 0x51, 0x03, 0x98, 0x96, 0x80,
        /* Pan hard right (CC10=120), Pitch bend up, Note On A4 */
        0x00, 0xB0, 10, 120,
        0x00, 0xE0, 0x00, 0x60,
        0x00, 0x90, 69, 110,
        /* VLQ delta = 0x00200000 (2,097,152 ticks * 10s = ~2.1e7 sec * 44100 >> INT_MAX!) */
        0x81, 0x80, 0x80, 0x00, 0x80, 69, 0,
        0x00, 0xFF, 0x2F, 0x00
    };
    uint8_t buf[128];
    memcpy(buf, "MThd", 4);
    write_be32(buf + 4, 6u);
    write_be16(buf + 8, 0u);
    write_be16(buf + 10, 1u);
    write_be16(buf + 12, 1u); /* 1 tick/qn */
    memcpy(buf + 14, "MTrk", 4);
    write_be32(buf + 18, (uint32_t)sizeof(trk));
    memcpy(buf + 22, trk, sizeof(trk));

    s_midi_synth_t *s = S_MidiSynth_Create(buf, 22u + sizeof(trk), 44100);
    CHECK(s != NULL, "Create huge-delta SMF");
    if (s) {
        int16_t pcm[256 * 2];
        int got = S_MidiSynth_RenderS16(s, pcm, 256);
        CHECK(got == 256, "Huge-delta SMF renders full 256 frames cleanly");
        double energy_l = 0.0, energy_r = 0.0;
        for (int i = 0; i < got; i++) {
            double l = (double)pcm[i * 2 + 0] / 32768.0;
            double r = (double)pcm[i * 2 + 1] / 32768.0;
            energy_l += l * l;
            energy_r += r * r;
        }
        CHECK(energy_r > energy_l * 4.0 && energy_r > 0.01, "Hoisted right-biased pan produces strong right channel");
        S_MidiSynth_Destroy(s);
    }
}

int main(void)
{
    test_midi_synth();
    test_midi_huge_delta_no_int_overflow();
    test_sof_dms_and_adp_stream();
    test_daikatana_music_vsc();
    test_music_display_titles();

    if (g_failures > 0) {
        fprintf(stderr, "music_compat_tests: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("music_compat_tests: ALL PASSED\n");
    return 0;
}
