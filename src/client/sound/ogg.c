/*
Copyright (C) 2022 Andrey Nazarov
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

#include "sound.h"
#include "qal_hotplug.h"
#include "stream_async.h"
#include "midi_synth.h"
#include "format/sin.h"
#include "format/sof.h"
#include "common/hash_map.h"
#include "common/game_profile.h"
#include "common/jobs.h"

#ifdef _MSC_VER
#include <intrin.h>
#endif

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>

typedef enum {
    OGG_BACKEND_NONE = 0,
    OGG_BACKEND_FFMPEG,
    OGG_BACKEND_MIDI,
    OGG_BACKEND_SOF_ADP
} ogg_backend_t;

typedef struct {
    byte                *data;
    int64_t             size;
    int64_t             pos;
} ogg_vfs_io_t;

typedef struct {
    ogg_backend_t       backend;

    /* FFmpeg backend state */
    AVFormatContext     *fmt_ctx;
    AVIOContext         *avio_ctx;
    ogg_vfs_io_t        *vfs_io;
    AVCodecContext      *dec_ctx;
    int                 stream_index;
    int64_t             loop_start_sample;
    int64_t             loop_end_sample;
    int64_t             decoded_samples;

    /* Clean-room SMF MIDI backend state */
    s_midi_synth_t      *midi_synth;

    /* Clean-room Soldier of Fortune .dms split-stereo .adp backend state */
    byte                *sof_left_buf;
    byte                *sof_right_buf;
    sof_adp_stream_t    sof_left;
    sof_adp_stream_t    sof_right;

    /* Track lifecycle, reopen fallback, and chaining metadata */
    char                autotrack[MAX_QPATH];
    char                pending_next_track[MAX_QPATH];
    char                source_path[MAX_OSPATH];
    bool                source_is_vfs;
    char                current_path[MAX_OSPATH];
    char                display_title[128];
    char                display_format[16];
    uint64_t            toast_start_ms;
    int                 playlist_pos;
    int                 loops_remaining;
    float               track_volume;
    bool                playing_ambient;
} ogg_state_t;

static ogg_state_t          ogg;

static AVPacket             *ogg_pkt;
static AVFrame              *ogg_frame_in;
static AVFrame              *ogg_frame_out;
static struct SwrContext    *ogg_swr_ctx;
static bool                 ogg_swr_draining;
static bool                 ogg_swr_draining_reconfig;
static bool                 ogg_manual_play;
static bool                 ogg_paused;

/* Persistent external-track request (Q1/Q1RE/QW/Hexen2/HW/UFO:AI) preserved
 * across snd_restart and ogg_enable 0->1 toggles. */
static bool                 ogg_external_active;
static char                 ogg_external_track[MAX_QPATH];
static char                 ogg_external_next[MAX_QPATH];
static bool                 ogg_external_loop;

static cvar_t   *ogg_enable;
static cvar_t   *ogg_volume;
static cvar_t   *ogg_shuffle;
static cvar_t   *ogg_menu_track;
static cvar_t   *ogg_remap_tracks;
static cvar_t   *ogg_loop_count;
static cvar_t   *ogg_ambient_track;
static cvar_t   *ogg_ignoretrack0;
static cvar_t   *ogg_showtrack;
static cvar_t   *s_asyncStreamDecode;
static cvar_t   *s_musicFadeMs;

/* Legacy compatibility cvars bridged bidirectionally to ogg_enable/ogg_volume */
static cvar_t   *cd_nocd;
static cvar_t   *s_musicvolume;
static cvar_t   *s_musicenabled;
static cvar_t   *cl_ogg_music;
static cvar_t   *cl_ogg_volume;
static bool     ogg_syncing_cvars;

/* Smooth music fade-in / fade-out & dialogue ducking state (AUD-05) */
static float    ogg_fade_gain = 1.0f;
static float    ogg_fade_target = 1.0f;
static bool     ogg_fade_pause_on_zero;
static float    ogg_last_applied_vol = -1.0f;

/* Worker-thread 3-block lookahead stream decoding state (AUD-04 / AUD-05 zero-copy) */
static s_async_stream_ring_t *ogg_async_ring;
static job_cancel_token_t     ogg_async_cancel;
static job_list_handle_t      ogg_async_handle;
static bool                   ogg_async_job_active;
static volatile long          ogg_async_worker_done;
static uint32_t               ogg_async_job_gen;
static int                    ogg_async_target_rate;
static bool                   ogg_async_target_float;
static bool                   ogg_async_allow_loop_end;
static int16_t                ogg_synth_pcm_buf[4096 * 2];

/* Worker-thread async track open state (AUD-05: eliminates main-thread avformat_open_input hitches) */
typedef struct {
    char                path[MAX_OSPATH];
    char                fmt_name[16];
    ogg_vfs_io_t        *vfs_io;
    /* Worker outputs */
    AVFormatContext     *fmt_ctx;
    AVIOContext         *avio_ctx;
    AVCodecContext      *dec_ctx;
    int                 stream_index;
    bool                succeeded;
    char                error_msg[128];
} ogg_async_open_req_t;

static ogg_async_open_req_t  *ogg_open_req;
static job_cancel_token_t     ogg_open_cancel;
static job_list_handle_t      ogg_open_handle;
static bool                   ogg_open_job_active;

static void ogg_vfs_io_free(ogg_vfs_io_t **pio)
{
    if (!pio || !*pio)
        return;
    if ((*pio)->data) {
        free((*pio)->data);
        (*pio)->data = NULL;
    }
    free(*pio);
    *pio = NULL;
}

static void ogg_open_req_free(ogg_async_open_req_t **preq)
{
    if (!preq || !*preq)
        return;
    ogg_async_open_req_t *r = *preq;
    avcodec_free_context(&r->dec_ctx);
    avformat_close_input(&r->fmt_ctx);
    if (r->avio_ctx) {
        av_freep(&r->avio_ctx->buffer);
        avio_context_free(&r->avio_ctx);
    }
    ogg_vfs_io_free(&r->vfs_io);
    free(r);
    *preq = NULL;
}

static void ogg_open_cancel_and_wait(void)
{
    if (ogg_open_job_active) {
        Jobs_CancelTokenRequest(&ogg_open_cancel);
        Jobs_WaitList(ogg_open_handle);
        ogg_open_job_active = false;
    }
    ogg_open_req_free(&ogg_open_req);
}

static bool ogg_can_async_open(void);
static bool ogg_use_async_decode(void);
static void ogg_async_kick(void);
static void ogg_ensure_decoder_init(void);
static void ogg_ensure_tracks_loaded(void);
static bool ogg_formats_inited;
static bool ogg_tracks_loaded;

static float ogg_effective_volume(void)
{
    float base = ogg_volume ? Q_clipf(ogg_volume->value, 0.0f, 1.0f) : 1.0f;
    float mult = (ogg.track_volume > 0.0f) ? ogg.track_volume : 1.0f;
    return Q_clipf(base * mult * Q_clipf(ogg_fade_gain, 0.0f, 1.0f) * S_GetDialogueDuckGain(), 0.0f, 1.0f);
}

static void ogg_begin_fade_in(void)
{
    float fade_ms = s_musicFadeMs ? Cvar_ClampValue(s_musicFadeMs, 0.0f, 2000.0f) : 250.0f;
    ogg_fade_pause_on_zero = false;
    ogg_fade_target = 1.0f;
    ogg_fade_gain = (fade_ms >= 10.0f) ? 0.0f : 1.0f;
    ogg_last_applied_vol = -1.0f;
}

static void ogg_update_fade(void)
{
    float fade_ms = s_musicFadeMs ? Cvar_ClampValue(s_musicFadeMs, 0.0f, 2000.0f) : 250.0f;
    float dt = (cls.frametime > 0.0001f && cls.frametime < 0.5f) ? cls.frametime : 0.016f;

    if (fade_ms < 10.0f) {
        ogg_fade_gain = ogg_fade_target;
    } else if (ogg_fade_gain != ogg_fade_target) {
        float step = dt / (fade_ms * 0.001f);
        if (ogg_fade_gain < ogg_fade_target) {
            ogg_fade_gain = min(ogg_fade_target, ogg_fade_gain + step);
        } else {
            ogg_fade_gain = max(ogg_fade_target, ogg_fade_gain - step);
        }
    }

    if (ogg_fade_pause_on_zero && ogg_fade_gain <= 0.002f) {
        ogg_fade_gain = 0.0f;
        ogg_fade_pause_on_zero = false;
        ogg_paused = true;
        S_PauseRawSamples(true);
    }

    float eff = ogg_effective_volume();
    if (s_api && s_api->set_raw_volume && fabsf(eff - ogg_last_applied_vol) > 0.002f) {
        s_api->set_raw_volume(eff);
        ogg_last_applied_vol = eff;
    }
}

static hash_map_t   *trackmap;
static const char   **tracklist;
static int          trackcount;
static int          trackindex;

static char         extensions[MAX_QPATH];

static const avformat_t formats[] = {
    { ".flac", "flac", AV_CODEC_ID_FLAC },
    { ".opus", "ogg", AV_CODEC_ID_OPUS },
    { ".ogg", "ogg", AV_CODEC_ID_VORBIS },
    { ".mp3", "mp3", AV_CODEC_ID_MP3 },
    { ".wav", "wav", AV_CODEC_ID_NONE }
};

static bool ogg_is_active(void)
{
    return ogg.backend != OGG_BACKEND_NONE;
}

static bool ogg_is_midi_ext(const char *ext)
{
    return ext && (!Q_stricmp(ext, ".mid") || !Q_stricmp(ext, ".midi"));
}

static bool ogg_is_known_music_ext(const char *ext)
{
    if (!ext || !ext[0])
        return false;
    if (ogg_is_midi_ext(ext))
        return true;
    for (int i = 0; i < q_countof(formats); i++) {
        if (!Q_stricmp(ext, formats[i].ext))
            return true;
    }
    return false;
}

static bool ogg_profile_allows_vfs_music(void)
{
    return Com_GameIsKMQ2() || Com_GameIsSiN() || Com_GameIsDaikatana() ||
           Com_GameIsAnachronox() || Com_GameIsSoF() ||
           Com_GameUsesQ1Runtime() || Com_GameIsUfoAI();
}

static bool ogg_prefers_midi(void)
{
    if (!Com_GameIsHexen2Family())
        return false;
    cvar_t *bgmtype = Cvar_FindVar("bgmtype");
    return bgmtype && !Q_stricmp(bgmtype->string, "midi");
}

static bool ogg_bgmtype_disabled(void)
{
    if (!Com_GameIsHexen2Family())
        return false;
    cvar_t *bgmtype = Cvar_FindVar("bgmtype");
    return bgmtype && (!Q_stricmp(bgmtype->string, "none") ||
                       !Q_stricmp(bgmtype->string, "off") ||
                       !Q_stricmp(bgmtype->string, "0"));
}

static inline bool ogg_worker_is_done(void)
{
#if defined(_MSC_VER)
    return _InterlockedCompareExchange(&ogg_async_worker_done, 0, 0) != 0;
#else
    return __atomic_load_n(&ogg_async_worker_done, __ATOMIC_ACQUIRE) != 0;
#endif
}

static inline void ogg_worker_mark_done(long val)
{
#if defined(_MSC_VER)
    _InterlockedExchange(&ogg_async_worker_done, val);
#else
    __atomic_store_n(&ogg_async_worker_done, val, __ATOMIC_RELEASE);
#endif
}

static void ogg_async_cancel_and_wait(void)
{
    if (ogg_async_job_active) {
        Jobs_CancelTokenRequest(&ogg_async_cancel);
        if (!ogg_worker_is_done()) {
            Jobs_WaitList(ogg_async_handle);
        }
        ogg_async_job_active = false;
    }
    if (ogg_async_ring && ogg_async_job_gen) {
        S_AsyncStream_Reset(ogg_async_ring);
        ogg_async_job_gen = 0;
    }
}

static void ogg_async_kick(void);
static bool ogg_open_track_any(const char *name, bool allow_vfs, bool *out_set_loop);

size_t OGG_GetStreamRingBytes(void)
{
    return ogg_async_ring ? S_AsyncStream_AllocatedBytes(ogg_async_ring) : 0;
}

static void init_formats(void)
{
    extensions[0] = '\0';
    for (int i = 0; i < q_countof(formats); i++) {
        const avformat_t *f = &formats[i];
        if (!av_find_input_format(f->fmt))
            continue;
        if (f->codec_id != AV_CODEC_ID_NONE &&
            !avcodec_find_decoder(f->codec_id))
            continue;
        if (*extensions)
            Q_strlcat(extensions, ";", sizeof(extensions));
        Q_strlcat(extensions, f->ext, sizeof(extensions));
    }

    /* Clean-room SMF synthesizer is always available alongside FFmpeg formats. */
    if (*extensions)
        Q_strlcat(extensions, ";", sizeof(extensions));
    Q_strlcat(extensions, ".mid;.midi", sizeof(extensions));

    Com_DPrintf("Supported music formats: %s\n", extensions);
}

static void ogg_ensure_decoder_init(void)
{
    if (!ogg_formats_inited) {
        init_formats();
        ogg_formats_inited = true;
    }
    if (!ogg_async_ring) {
        ogg_async_ring = S_AsyncStream_Create(S_ASYNC_STREAM_LOOKAHEAD_BLOCKS);
    }
    if (!ogg_pkt) {
        Q_assert(ogg_pkt = av_packet_alloc());
    }
    if (!ogg_frame_in) {
        Q_assert(ogg_frame_in = av_frame_alloc());
    }
    if (!ogg_frame_out) {
        Q_assert(ogg_frame_out = av_frame_alloc());
    }
    if (!ogg_swr_ctx) {
        Q_assert(ogg_swr_ctx = swr_alloc());
    }
}

static void ogg_ensure_tracks_loaded(void)
{
    if (!ogg_formats_inited) {
        init_formats();
        ogg_formats_inited = true;
    }
    if (!ogg_tracks_loaded) {
        OGG_LoadTrackList();
        ogg_tracks_loaded = true;
    }
}

static const avformat_t *find_format(const char *ext)
{
    for (int i = 0; i < q_countof(formats); i++)
        if (!Q_stricmp(ext, formats[i].ext))
            return &formats[i];
    return NULL;
}

static int ogg_vfs_read(void *opaque, uint8_t *buf, int buf_size)
{
    ogg_vfs_io_t *io = opaque;
    if (!io || !io->data || io->pos >= io->size)
        return AVERROR_EOF;

    int64_t remain = io->size - io->pos;
    int to_read = (remain < buf_size) ? (int)remain : buf_size;
    if (to_read <= 0)
        return AVERROR_EOF;

    memcpy(buf, io->data + io->pos, (size_t)to_read);
    io->pos += to_read;
    return to_read;
}

static int64_t ogg_vfs_seek(void *opaque, int64_t offset, int whence)
{
    ogg_vfs_io_t *io = opaque;
    if (!io || !io->data)
        return AVERROR(EINVAL);

    if (whence == AVSEEK_SIZE)
        return io->size;

    int64_t target = 0;
    switch (whence & ~AVSEEK_FORCE) {
    case SEEK_SET: target = offset; break;
    case SEEK_CUR: target = io->pos + offset; break;
    case SEEK_END: target = io->size + offset; break;
    default: return AVERROR(EINVAL);
    }

    if (target < 0 || target > io->size)
        return AVERROR(EINVAL);

    io->pos = target;
    return target;
}

static void ogg_close(void)
{
    ogg_open_cancel_and_wait();
    ogg_async_cancel_and_wait();

    if (ogg_swr_ctx)
        swr_close(ogg_swr_ctx);
    if (ogg_frame_in)
        av_frame_unref(ogg_frame_in);
    if (ogg_frame_out)
        av_frame_unref(ogg_frame_out);
    ogg_swr_draining = false;
    ogg_swr_draining_reconfig = false;

    avcodec_free_context(&ogg.dec_ctx);
    avformat_close_input(&ogg.fmt_ctx);
    if (ogg.avio_ctx) {
        av_freep(&ogg.avio_ctx->buffer);
        avio_context_free(&ogg.avio_ctx);
    }
    ogg_vfs_io_free(&ogg.vfs_io);

    if (ogg.midi_synth) {
        S_MidiSynth_Destroy(ogg.midi_synth);
        ogg.midi_synth = NULL;
    }

    if (ogg.sof_left_buf) {
        FS_FreeFile(ogg.sof_left_buf);
        ogg.sof_left_buf = NULL;
    }
    if (ogg.sof_right_buf) {
        FS_FreeFile(ogg.sof_right_buf);
        ogg.sof_right_buf = NULL;
    }

    memset(&ogg, 0, sizeof(ogg));
    ogg.track_volume = 1.0f;
    ogg.loop_start_sample = -1;
    ogg.loop_end_sample = -1;
}

static const char *ogg_lookup_tag(const AVDictionary *dict, const char *key)
{
    if (!dict)
        return NULL;
    const AVDictionaryEntry *e = av_dict_get(dict, key, NULL, 0);
    return (e && e->value && e->value[0]) ? e->value : NULL;
}

static void ogg_capture_now_playing_custom(const char *artist, const char *title,
                                           const char *label, const char *fmt_override)
{
    S_FormatMusicDisplayTitle(artist, title, label, ogg.display_title, sizeof(ogg.display_title));

    if (fmt_override && fmt_override[0]) {
        Q_strlcpy(ogg.display_format, fmt_override, sizeof(ogg.display_format));
    } else {
        const char *ext = COM_FileExtension(label);
        if (ext && ext[0] == '.' && ext[1]) {
            size_t i = 0;
            for (const char *p = ext + 1; *p && i + 1 < sizeof(ogg.display_format); p++)
                ogg.display_format[i++] = (char)Q_toupper((unsigned char)*p);
            ogg.display_format[i] = '\0';
        } else {
            ogg.display_format[0] = '\0';
        }
    }

    Q_strlcpy(ogg.current_path, label ? label : "", sizeof(ogg.current_path));
    ogg.toast_start_ms = Sys_Milliseconds();
    ogg.playlist_pos = -1;
    if (label && tracklist && trackcount > 0) {
        for (int i = 0; i < trackcount; i++) {
            if (!Q_stricmp(tracklist[i], label)) {
                ogg.playlist_pos = i;
                break;
            }
        }
    }
}

static void ogg_capture_now_playing(const char *label)
{
    const AVStream *st = (ogg.fmt_ctx && ogg.stream_index >= 0 &&
                          ogg.stream_index < (int)ogg.fmt_ctx->nb_streams)
                         ? ogg.fmt_ctx->streams[ogg.stream_index]
                         : NULL;

    const char *artist = ogg_lookup_tag(ogg.fmt_ctx ? ogg.fmt_ctx->metadata : NULL, "artist");
    if (!artist && st)
        artist = ogg_lookup_tag(st->metadata, "artist");

    const char *title = ogg_lookup_tag(ogg.fmt_ctx ? ogg.fmt_ctx->metadata : NULL, "title");
    if (!title && st)
        title = ogg_lookup_tag(st->metadata, "title");

    ogg_capture_now_playing_custom(artist, title, label, NULL);
}

static void ogg_capture_loop_tags(void)
{
    ogg.loop_start_sample = -1;
    ogg.loop_end_sample = -1;
    ogg.decoded_samples = 0;

    if (!ogg.fmt_ctx || !ogg.dec_ctx)
        return;

    const AVStream *st = (ogg.stream_index >= 0 && ogg.stream_index < (int)ogg.fmt_ctx->nb_streams)
                         ? ogg.fmt_ctx->streams[ogg.stream_index]
                         : NULL;

    const char *lstart = ogg_lookup_tag(ogg.fmt_ctx->metadata, "LOOPSTART");
    if (!lstart && st) lstart = ogg_lookup_tag(st->metadata, "LOOPSTART");

    const char *llen = ogg_lookup_tag(ogg.fmt_ctx->metadata, "LOOPLENGTH");
    if (!llen && st) llen = ogg_lookup_tag(st->metadata, "LOOPLENGTH");

    const char *lend = ogg_lookup_tag(ogg.fmt_ctx->metadata, "LOOPEND");
    if (!lend && st) lend = ogg_lookup_tag(st->metadata, "LOOPEND");

    int sr = ogg.dec_ctx->sample_rate > 0 ? ogg.dec_ctx->sample_rate : 44100;
    if (S_Acoustics_ParseMusicLoopTags(lstart, llen, lend, sr,
                                       &ogg.loop_start_sample, &ogg.loop_end_sample)) {
        Com_DPrintf("Music loop tags: LOOPSTART=%" PRId64 ", LOOPEND=%" PRId64 " (@ %d Hz)\n",
                    ogg.loop_start_sample, ogg.loop_end_sample, sr);
    }
}

static void ogg_open_worker_fn(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    (void)item_index;
    ogg_async_open_req_t *req = (ogg_async_open_req_t *)user;
    if (!req)
        return;
    if (ctx && ctx->cancel && Jobs_CancelTokenIsCancelled(ctx->cancel))
        return;

    const AVInputFormat *fmt = av_find_input_format(req->fmt_name);
    if (!fmt) {
        Q_snprintf(req->error_msg, sizeof(req->error_msg), "input format %s unavailable", req->fmt_name);
        return;
    }

    int ret = 0;
    if (req->vfs_io) {
        unsigned char *avio_buf = av_malloc(32768);
        if (!avio_buf) {
            Q_strlcpy(req->error_msg, "failed to allocate avio buffer", sizeof(req->error_msg));
            return;
        }
        req->avio_ctx = avio_alloc_context(avio_buf, 32768, 0, req->vfs_io,
                                           ogg_vfs_read, NULL, ogg_vfs_seek);
        if (!req->avio_ctx) {
            av_free(avio_buf);
            Q_strlcpy(req->error_msg, "failed to allocate avio context", sizeof(req->error_msg));
            return;
        }
        req->fmt_ctx = avformat_alloc_context();
        if (!req->fmt_ctx) {
            Q_strlcpy(req->error_msg, "failed to allocate format context", sizeof(req->error_msg));
            return;
        }
        req->fmt_ctx->pb = req->avio_ctx;
        req->fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;
        ret = avformat_open_input(&req->fmt_ctx, req->path, fmt, NULL);
    } else {
        ret = avformat_open_input(&req->fmt_ctx, req->path, fmt, NULL);
    }

    if (ret < 0) {
        Q_strlcpy(req->error_msg, av_err2str(ret), sizeof(req->error_msg));
        return;
    }

    if (ctx && ctx->cancel && Jobs_CancelTokenIsCancelled(ctx->cancel))
        return;

    ret = avformat_find_stream_info(req->fmt_ctx, NULL);
    if (ret < 0) {
        Q_strlcpy(req->error_msg, av_err2str(ret), sizeof(req->error_msg));
        return;
    }

    ret = av_find_best_stream(req->fmt_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (ret < 0) {
        Q_strlcpy(req->error_msg, "couldn't find audio stream", sizeof(req->error_msg));
        return;
    }

    req->stream_index = ret;
    const AVStream *st = req->fmt_ctx->streams[req->stream_index];
    const AVCodec *dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) {
        Q_snprintf(req->error_msg, sizeof(req->error_msg), "missing audio codec %s",
                   avcodec_get_name(st->codecpar->codec_id));
        return;
    }

    req->dec_ctx = avcodec_alloc_context3(dec);
    if (!req->dec_ctx) {
        Q_strlcpy(req->error_msg, "failed to allocate decoder context", sizeof(req->error_msg));
        return;
    }
    ret = avcodec_parameters_to_context(req->dec_ctx, st->codecpar);
    if (ret < 0) {
        Q_strlcpy(req->error_msg, "failed to copy codec parameters", sizeof(req->error_msg));
        return;
    }
    ret = avcodec_open2(req->dec_ctx, dec, NULL);
    if (ret < 0) {
        Q_strlcpy(req->error_msg, "failed to open audio codec", sizeof(req->error_msg));
        return;
    }

    req->dec_ctx->pkt_timebase = st->time_base;
    req->succeeded = true;
}

static bool ogg_dispatch_async_open(const char *path, const char *fmt_name, ogg_vfs_io_t *vfs_io)
{
    ogg_open_cancel_and_wait();

    ogg_async_open_req_t *req = calloc(1, sizeof(*req));
    if (!req) {
        ogg_vfs_io_free(&vfs_io);
        return false;
    }
    Q_strlcpy(req->path, path, sizeof(req->path));
    Q_strlcpy(req->fmt_name, fmt_name, sizeof(req->fmt_name));
    req->vfs_io = vfs_io;
    req->stream_index = -1;

    Jobs_CancelTokenInit(&ogg_open_cancel);
    job_item_desc_t item = {
        .fn = ogg_open_worker_fn,
        .user = req,
        .item_index = 0,
    };
    job_list_desc_t desc = {
        .name = "ogg_track_open",
        .priority = JOB_PRIORITY_NORMAL,
        .items = &item,
        .item_count = 1u,
        .cancel = &ogg_open_cancel,
    };

    if (Jobs_SubmitList(&desc, &ogg_open_handle) != JOB_SUBMIT_OK) {
        ogg_open_req_free(&req);
        return false;
    }

    ogg_open_req = req;
    ogg_open_job_active = true;
    Q_strlcpy(ogg.current_path, path, sizeof(ogg.current_path));
    return true;
}

static void ogg_poll_async_open(void)
{
    if (!ogg_open_job_active || !Jobs_IsListComplete(ogg_open_handle))
        return;

    Jobs_WaitList(ogg_open_handle);
    ogg_open_job_active = false;

    ogg_async_open_req_t *req = ogg_open_req;
    ogg_open_req = NULL;
    if (!req)
        return;

    if (!req->succeeded || !req->fmt_ctx || !req->dec_ctx) {
        Com_EPrintf("Couldn't open %s: %s\n", req->path,
                    req->error_msg[0] ? req->error_msg : "open failed");
        ogg_open_req_free(&req);
        return;
    }

    /* Swap out any prior decoder cleanly on the main thread, preserving track metadata */
    ogg_async_cancel_and_wait();
    avcodec_free_context(&ogg.dec_ctx);
    avformat_close_input(&ogg.fmt_ctx);
    if (ogg.avio_ctx) {
        av_freep(&ogg.avio_ctx->buffer);
        avio_context_free(&ogg.avio_ctx);
    }
    ogg_vfs_io_free(&ogg.vfs_io);
    if (ogg_swr_ctx)
        swr_close(ogg_swr_ctx);
    ogg_swr_draining = false;

    ogg.backend = OGG_BACKEND_FFMPEG;
    ogg.fmt_ctx = req->fmt_ctx;       req->fmt_ctx = NULL;
    ogg.avio_ctx = req->avio_ctx;     req->avio_ctx = NULL;
    ogg.vfs_io = req->vfs_io;         req->vfs_io = NULL;
    ogg.dec_ctx = req->dec_ctx;       req->dec_ctx = NULL;
    ogg.stream_index = req->stream_index;
    Q_strlcpy(ogg.source_path, req->path, sizeof(ogg.source_path));
    ogg.source_is_vfs = (ogg.vfs_io != NULL);

    char label[MAX_OSPATH];
    Q_strlcpy(label, req->path, sizeof(label));
    ogg_open_req_free(&req);

    if (s_api)
        s_api->drop_raw_samples();

    ogg_capture_loop_tags();
    ogg_capture_now_playing(label);
    ogg_begin_fade_in();
    Com_DPrintf("Playing %s (%s) [async open]\n", label, ogg.display_title);
    ogg_async_kick();
}

static bool ogg_open_decoder_from_fmt_ctx(const char *label)
{
    const AVStream  *st;
    const AVCodec   *dec;
    int             ret;

    ret = avformat_find_stream_info(ogg.fmt_ctx, NULL);
    if (ret < 0) {
        Com_EPrintf("Couldn't find stream info: %s\n", av_err2str(ret));
        return false;
    }

#if USE_DEBUG
    if (developer->integer)
        av_dump_format(ogg.fmt_ctx, 0, label, 0);
#endif

    ret = av_find_best_stream(ogg.fmt_ctx, AVMEDIA_TYPE_AUDIO, -1, -1, NULL, 0);
    if (ret < 0) {
        Com_EPrintf("Couldn't find audio stream\n");
        return false;
    }

    ogg.stream_index = ret;
    st = ogg.fmt_ctx->streams[ogg.stream_index];

    dec = avcodec_find_decoder(st->codecpar->codec_id);
    if (!dec) {
        Com_EPrintf("Failed to find audio codec %s\n", avcodec_get_name(st->codecpar->codec_id));
        return false;
    }

    ogg.dec_ctx = avcodec_alloc_context3(dec);
    if (!ogg.dec_ctx) {
        Com_EPrintf("Failed to allocate audio codec context\n");
        return false;
    }

    ret = avcodec_parameters_to_context(ogg.dec_ctx, st->codecpar);
    if (ret < 0) {
        Com_EPrintf("Failed to copy audio codec parameters to decoder context\n");
        avcodec_free_context(&ogg.dec_ctx);
        return false;
    }

    ret = avcodec_open2(ogg.dec_ctx, dec, NULL);
    if (ret < 0) {
        Com_EPrintf("Failed to open audio codec\n");
        avcodec_free_context(&ogg.dec_ctx);
        return false;
    }

    ogg.dec_ctx->pkt_timebase = st->time_base;
    ogg.backend = OGG_BACKEND_FFMPEG;
    if (ogg.track_volume <= 0.0f)
        ogg.track_volume = 1.0f;

    ogg_capture_loop_tags();
    ogg_capture_now_playing(label);
    ogg_begin_fade_in();
    Com_DPrintf("Playing %s (%s)\n", label, ogg.display_title);
    ogg_async_kick();
    return true;
}

static bool ogg_play_midi_buffer(const void *data, size_t len, const char *label)
{
    int rate = S_GetSampleRate();
    if (rate <= 0)
        rate = 44100;

    s_midi_synth_t *synth = S_MidiSynth_Create(data, len, rate);
    if (!synth)
        return false;

    ogg.midi_synth = synth;
    ogg.backend = OGG_BACKEND_MIDI;
    if (ogg.track_volume <= 0.0f)
        ogg.track_volume = 1.0f;

    const char *midi_title = S_MidiSynth_GetTitle(synth);
    ogg_capture_now_playing_custom(NULL, (midi_title && midi_title[0]) ? midi_title : NULL,
                                   label, "MIDI");
    ogg_begin_fade_in();
    Com_DPrintf("Playing MIDI %s (%s)\n", label, ogg.display_title);
    return true;
}

static bool ogg_play_midi_vfs(const char *vfs_path)
{
    void *data = NULL;
    int len = FS_LoadFile(vfs_path, &data);
    if (len <= 0 || !data) {
        if (data)
            FS_FreeFile(data);
        return false;
    }

    bool ok = ogg_play_midi_buffer(data, (size_t)len, vfs_path);
    FS_FreeFile(data);
    if (ok) {
        Q_strlcpy(ogg.source_path, vfs_path, sizeof(ogg.source_path));
        ogg.source_is_vfs = true;
    }
    return ok;
}

static bool ogg_play_midi_os(const char *os_path)
{
    FILE *fp = fopen(os_path, "rb");
    if (!fp)
        return false;

    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return false;
    }
    long fsz = ftell(fp);
    if (fsz <= 0 || fsz > 4 * 1024 * 1024 || fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return false;
    }

    void *buf = Z_Malloc((size_t)fsz);
    bool read_ok = (fread(buf, 1, (size_t)fsz, fp) == (size_t)fsz);
    fclose(fp);
    if (!read_ok) {
        Z_Free(buf);
        return false;
    }

    bool ok = ogg_play_midi_buffer(buf, (size_t)fsz, os_path);
    Z_Free(buf);
    if (ok) {
        Q_strlcpy(ogg.source_path, os_path, sizeof(ogg.source_path));
        ogg.source_is_vfs = false;
    }
    return ok;
}

static bool ogg_play_vfs(const char *vfs_path)
{
    const avformat_t    *avf;
    const AVInputFormat *fmt;
    void                *file_data = NULL;
    int                 file_len;
    int                 ret;

    Q_assert(!ogg.fmt_ctx);
    Q_assert(!ogg.dec_ctx);
    Q_assert(!ogg.midi_synth);

    if (ogg_is_midi_ext(COM_FileExtension(vfs_path)))
        return ogg_play_midi_vfs(vfs_path);

    ogg_ensure_decoder_init();

    avf = find_format(COM_FileExtension(vfs_path));
    if (!avf)
        return false;

    fmt = av_find_input_format(avf->fmt);
    if (!fmt)
        return false;

    byte *malloc_data = NULL;
    size_t malloc_len = 0;
    if (FS_LoadFileMallocParallel(vfs_path, &malloc_data, &malloc_len) >= 0 &&
        malloc_data && malloc_len > 0) {
        ogg_vfs_io_t *io = calloc(1, sizeof(*io));
        if (!io) {
            free(malloc_data);
            return false;
        }
        io->data = malloc_data;
        io->size = (int64_t)malloc_len;
        io->pos = 0;
        if (ogg_can_async_open()) {
            return ogg_dispatch_async_open(vfs_path, avf->fmt, io);
        }
        unsigned char *avio_buf = av_malloc(32768);
        if (!avio_buf) {
            ogg_vfs_io_free(&io);
            return false;
        }
        ogg.vfs_io = io;
        ogg.avio_ctx = avio_alloc_context(avio_buf, 32768, 0, ogg.vfs_io, ogg_vfs_read, NULL, ogg_vfs_seek);
        if (!ogg.avio_ctx) {
            av_free(avio_buf);
            ogg_vfs_io_free(&ogg.vfs_io);
            return false;
        }
        ogg.fmt_ctx = avformat_alloc_context();
        if (!ogg.fmt_ctx) {
            av_freep(&ogg.avio_ctx->buffer);
            avio_context_free(&ogg.avio_ctx);
            ogg_vfs_io_free(&ogg.vfs_io);
            return false;
        }
        ogg.fmt_ctx->pb = ogg.avio_ctx;
        ogg.fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

        ret = avformat_open_input(&ogg.fmt_ctx, vfs_path, fmt, NULL);
        if (ret < 0) {
            Com_EPrintf("Couldn't open VFS track %s: %s\n", vfs_path, av_err2str(ret));
            goto fail;
        }

        Q_strlcpy(ogg.source_path, vfs_path, sizeof(ogg.source_path));
        ogg.source_is_vfs = true;

        if (!ogg_open_decoder_from_fmt_ctx(vfs_path))
            goto fail;

        return true;
    }

    file_len = FS_LoadFile(vfs_path, &file_data);
    if (file_len <= 0 || !file_data) {
        if (file_data)
            FS_FreeFile(file_data);
        return false;
    }

    ogg_vfs_io_t *io = calloc(1, sizeof(*io));
    if (!io) {
        FS_FreeFile(file_data);
        return false;
    }
    io->data = malloc((size_t)file_len);
    if (!io->data) {
        free(io);
        FS_FreeFile(file_data);
        return false;
    }
    memcpy(io->data, file_data, (size_t)file_len);
    io->size = file_len;
    io->pos = 0;
    FS_FreeFile(file_data);

    /* Offload FFmpeg open/probe/codec init onto PERF-12 worker thread when async enabled */
    if (ogg_can_async_open()) {
        return ogg_dispatch_async_open(vfs_path, avf->fmt, io);
    }

    unsigned char *avio_buf = av_malloc(32768);
    if (!avio_buf) {
        ogg_vfs_io_free(&io);
        return false;
    }

    ogg.vfs_io = io;
    ogg.avio_ctx = avio_alloc_context(avio_buf, 32768, 0, ogg.vfs_io, ogg_vfs_read, NULL, ogg_vfs_seek);
    if (!ogg.avio_ctx) {
        av_free(avio_buf);
        ogg_vfs_io_free(&ogg.vfs_io);
        return false;
    }

    ogg.fmt_ctx = avformat_alloc_context();
    if (!ogg.fmt_ctx) {
        av_freep(&ogg.avio_ctx->buffer);
        avio_context_free(&ogg.avio_ctx);
        ogg_vfs_io_free(&ogg.vfs_io);
        return false;
    }

    ogg.fmt_ctx->pb = ogg.avio_ctx;
    ogg.fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    ret = avformat_open_input(&ogg.fmt_ctx, vfs_path, fmt, NULL);
    if (ret < 0) {
        Com_EPrintf("Couldn't open VFS track %s: %s\n", vfs_path, av_err2str(ret));
        goto fail;
    }

    Q_strlcpy(ogg.source_path, vfs_path, sizeof(ogg.source_path));
    ogg.source_is_vfs = true;

    if (!ogg_open_decoder_from_fmt_ctx(vfs_path))
        goto fail;

    return true;

fail:
    avcodec_free_context(&ogg.dec_ctx);
    avformat_close_input(&ogg.fmt_ctx);
    if (ogg.avio_ctx) {
        av_freep(&ogg.avio_ctx->buffer);
        avio_context_free(&ogg.avio_ctx);
    }
    ogg_vfs_io_free(&ogg.vfs_io);
    ogg.source_path[0] = '\0';
    ogg.source_is_vfs = false;
    return false;
}

static bool ogg_play_kmq2_vfs(const char *name)
{
    static const char *const exts[] = { ".ogg", ".opus", ".flac", ".mp3", ".wav" };
    char base[MAX_QPATH];
    char intro_path[MAX_QPATH];
    char main_path[MAX_QPATH];

    if (!name || !name[0])
        return false;

    if (COM_IsUint(name)) {
        int track = Q_atoi(name);
        if (track <= 0)
            return false;
        for (size_t e = 0; e < q_countof(exts); e++) {
            if (Q_snprintf(main_path, sizeof(main_path), "music/track%02d%s", track, exts[e]) < sizeof(main_path) &&
                FS_FileExists(main_path))
                return ogg_play_vfs(main_path);
            if (Q_snprintf(main_path, sizeof(main_path), "music/%02d%s", track, exts[e]) < sizeof(main_path) &&
                FS_FileExists(main_path))
                return ogg_play_vfs(main_path);
        }
        return false;
    }

    if (FS_NormalizePathBuffer(base, name, sizeof(base)) >= sizeof(base))
        return false;
    if (!Q_stricmpn(base, "music/", 6))
        memmove(base, base + 6, strlen(base + 6) + 1);
    char *ext = COM_FileExtension(base);
    if (find_format(ext))
        *ext = '\0';

    for (size_t e = 0; e < q_countof(exts); e++) {
        if (Q_snprintf(main_path, sizeof(main_path), "music/%s%s", base, exts[e]) >= sizeof(main_path))
            continue;
        if (Q_snprintf(intro_path, sizeof(intro_path), "music/%s_intro%s", base, exts[e]) < sizeof(intro_path) &&
            FS_FileExists(intro_path)) {
            if (ogg_play_vfs(intro_path)) {
                if (FS_FileExists(main_path)) {
                    Q_strlcpy(ogg.pending_next_track, main_path, sizeof(ogg.pending_next_track));
                    ogg.loops_remaining = 1;
                }
                return true;
            }
        }
        if (FS_FileExists(main_path))
            return ogg_play_vfs(main_path);
    }

    return false;
}

static bool ogg_play_sof_dms(const char *spec)
{
    if (!spec || !spec[0])
        return false;

    char set_name[MAX_QPATH];
    char mood_str[32] = { 0 };
    const char *pipe = strchr(spec, '|');
    if (pipe) {
        size_t slen = (size_t)(pipe - spec);
        if (slen == 0 || slen >= sizeof(set_name))
            return false;
        memcpy(set_name, spec, slen);
        set_name[slen] = '\0';
        Q_strlcpy(mood_str, pipe + 1, sizeof(mood_str));
    } else {
        Q_strlcpy(set_name, spec, sizeof(set_name));
    }

    char dms_path[MAX_QPATH];
    if (strchr(set_name, '/') || strchr(set_name, '\\')) {
        Q_strlcpy(dms_path, set_name, sizeof(dms_path));
    } else {
        Q_snprintf(dms_path, sizeof(dms_path), "sound/music/%s", set_name);
    }
    COM_DefaultExtension(dms_path, ".dms", sizeof(dms_path));
    FS_NormalizePath(dms_path);

    void *dms_raw = NULL;
    int dms_len = FS_LoadFile(dms_path, &dms_raw);
    if (dms_len <= 0 || !dms_raw) {
        if (dms_raw)
            FS_FreeFile(dms_raw);
        return false;
    }

    sof_dms_t dms;
    int parse_err = SoF_ParseDMS(dms_raw, (size_t)dms_len, &dms);
    FS_FreeFile(dms_raw);
    if (parse_err != Q_ERR_SUCCESS || dms.num_tracks == 0)
        return false;

    sof_music_mood_t mood = mood_str[0] ? SoF_MusicMoodFromName(mood_str) : SOF_MUSIC_MOOD_INTRO;
    int tr_idx = SoF_DMS_SelectTrack(&dms, mood);
    if (tr_idx < 0 || (uint32_t)tr_idx >= dms.num_tracks)
        return false;

    const sof_dms_track_t *tr = &dms.tracks[tr_idx];
    void *lbuf = NULL;
    int llen = FS_LoadFile(tr->left_path, &lbuf);
    if (llen <= 4 || !lbuf) {
        if (lbuf)
            FS_FreeFile(lbuf);
        return false;
    }

    void *rbuf = NULL;
    int rlen = 0;
    if (tr->right_path[0] && Q_stricmp(tr->right_path, tr->left_path) != 0) {
        rlen = FS_LoadFile(tr->right_path, &rbuf);
        if (rlen <= 4 || !rbuf) {
            if (rbuf)
                FS_FreeFile(rbuf);
            rbuf = NULL;
            rlen = 0;
        }
    }

    if (SoF_ADPStream_Init(&ogg.sof_left, lbuf, (size_t)llen) != Q_ERR_SUCCESS) {
        FS_FreeFile(lbuf);
        if (rbuf)
            FS_FreeFile(rbuf);
        return false;
    }
    if (rbuf) {
        if (SoF_ADPStream_Init(&ogg.sof_right, rbuf, (size_t)rlen) != Q_ERR_SUCCESS) {
            FS_FreeFile(rbuf);
            rbuf = NULL;
            memset(&ogg.sof_right, 0, sizeof(ogg.sof_right));
        }
    } else {
        memset(&ogg.sof_right, 0, sizeof(ogg.sof_right));
    }

    ogg.sof_left_buf = (byte *)lbuf;
    ogg.sof_right_buf = (byte *)rbuf;
    ogg.backend = OGG_BACKEND_SOF_ADP;
    ogg.track_volume = (tr->volume > 0) ? Q_clipf((float)tr->volume / 255.0f, 0.25f, 1.0f) : 1.0f;

    if (!tr->loop) {
        ogg.loops_remaining = 1;
        int next_idx = SoF_DMS_SelectTrack(&dms, SOF_MUSIC_MOOD_TENSION);
        if (next_idx >= 0 && next_idx != tr_idx) {
            Q_snprintf(ogg.pending_next_track, sizeof(ogg.pending_next_track),
                       "%s|tension", set_name);
        }
    } else {
        ogg.loops_remaining = -1;
    }

    const char *base_adp = COM_SkipPath(tr->left_path);
    char clean_stem[64];
    COM_StripExtension(clean_stem, base_adp, sizeof(clean_stem));
    const char *disp_track = clean_stem;
    if ((disp_track[0] == 'l' || disp_track[0] == 'L') && disp_track[1] &&
        Q_isupper((unsigned char)disp_track[1])) {
        disp_track++;
    }
    char pretty_title[128];
    if (Q_stricmp(disp_track, set_name) != 0)
        Q_snprintf(pretty_title, sizeof(pretty_title), "%s - %s", set_name, disp_track);
    else
        Q_strlcpy(pretty_title, set_name, sizeof(pretty_title));
    ogg_capture_now_playing_custom(NULL, pretty_title, tr->left_path, "ADP");
    ogg_begin_fade_in();
    Com_DPrintf("Playing SoF DMS %s -> %s (vol=%.2f, loop=%d)\n",
                dms_path, tr->left_path, ogg.track_volume, tr->loop ? 1 : 0);
    return true;
}

// open from filesystem only. since packfiles are downloadable, music from
// packfiles can pose security risk due to huge lavf/lavc attack surface.
static bool ogg_play(const char *path)
{
    const avformat_t    *avf;
    const AVInputFormat *fmt;
    int                 ret;

    Q_assert(!ogg.fmt_ctx);
    Q_assert(!ogg.dec_ctx);
    Q_assert(!ogg.midi_synth);

    if (ogg_is_midi_ext(COM_FileExtension(path)))
        return ogg_play_midi_os(path);

    ogg_ensure_decoder_init();

    avf = find_format(COM_FileExtension(path));
    if (!avf) {
        Com_EPrintf("Bad filename: %s\n", path);
        return false;
    }

    fmt = av_find_input_format(avf->fmt);
    if (!fmt) {
        Com_EPrintf("Failed to find input format %s\n", avf->fmt);
        return false;
    }

    /* Offload FFmpeg open/probe/codec init onto PERF-12 worker thread when async enabled */
    if (ogg_can_async_open()) {
        return ogg_dispatch_async_open(path, avf->fmt, NULL);
    }

    ret = avformat_open_input(&ogg.fmt_ctx, path, fmt, NULL);
    if (ret < 0) {
        Com_EPrintf("Couldn't open %s: %s\n", path, av_err2str(ret));
        return false;
    }

    Q_strlcpy(ogg.source_path, path, sizeof(ogg.source_path));
    ogg.source_is_vfs = false;

    if (!ogg_open_decoder_from_fmt_ctx(path)) {
        avformat_close_input(&ogg.fmt_ctx);
        ogg.source_path[0] = '\0';
        return false;
    }

    return true;
}

static bool ogg_play_sin_mus(const char *spec)
{
    if (!spec || !spec[0])
        return false;

    char base[MAX_QPATH];
    char mood_name[32] = { 0 };
    char fallback_name[32] = { 0 };

    const char *p1 = strchr(spec, '|');
    if (p1) {
        size_t blen = (size_t)(p1 - spec);
        if (blen == 0 || blen >= sizeof(base))
            return false;
        memcpy(base, spec, blen);
        base[blen] = '\0';
        const char *p2 = strchr(p1 + 1, '|');
        if (p2) {
            size_t mlen = (size_t)(p2 - (p1 + 1));
            if (mlen >= sizeof(mood_name)) mlen = sizeof(mood_name) - 1;
            memcpy(mood_name, p1 + 1, mlen);
            mood_name[mlen] = '\0';
            Q_strlcpy(fallback_name, p2 + 1, sizeof(fallback_name));
        } else {
            Q_strlcpy(mood_name, p1 + 1, sizeof(mood_name));
        }
    } else {
        if (FS_NormalizePathBuffer(base, spec, sizeof(base)) >= sizeof(base))
            return false;
    }

    sin_music_script_t mus;
    if (!Sin_LoadMusicScript(base, &mus))
        return false;

    int chosen_mood = -1;
    int req_mood = mood_name[0] ? Sin_MusicMoodFromName(mood_name) : -1;
    int fb_mood = fallback_name[0] ? Sin_MusicMoodFromName(fallback_name) : -1;
    if (req_mood > 0 && req_mood < SIN_MUSIC_MAX_MOODS && mus.moods[req_mood].path[0]) {
        chosen_mood = req_mood;
    } else if (fb_mood > 0 && fb_mood < SIN_MUSIC_MAX_MOODS && mus.moods[fb_mood].path[0]) {
        chosen_mood = fb_mood;
    } else {
        static const int mood_order[] = { 1, 2, 4, 3, 7, 5, 6 };
        for (size_t m = 0; m < q_countof(mood_order); m++) {
            int idx = mood_order[m];
            if (mus.moods[idx].path[0]) {
                chosen_mood = idx;
                break;
            }
        }
    }

    if (chosen_mood <= 0)
        return false;

    const sin_music_track_t *tr = &mus.moods[chosen_mood];
    char path[MAX_QPATH];
    bool opened = false;
    if (FS_FileExists(tr->path)) {
        opened = ogg_play_vfs(tr->path);
    } else if (Q_snprintf(path, sizeof(path), "sound/%s", tr->path) < sizeof(path) &&
               FS_FileExists(path)) {
        opened = ogg_play_vfs(path);
    }

    if (!opened)
        return false;

    ogg.track_volume = (tr->volume > 0.0f) ? Q_clipf(tr->volume, 0.05f, 1.0f) : 1.0f;
    if (!tr->loop) {
        ogg.loops_remaining = 1;
        /* Chain non-looping stingers (success/failure/surprise) back to fallback or normal */
        static const char *const kMoodNames[SIN_MUSIC_MAX_MOODS] = {
            "none", "normal", "action", "suspense",
            "mystery", "success", "failure", "surprise",
            "special", "aux1", "aux2", "aux3",
            "aux4", "aux5", "aux6", "aux7"
        };
        int next_mood = (fb_mood > 0 && fb_mood != chosen_mood && mus.moods[fb_mood].path[0])
                        ? fb_mood
                        : ((chosen_mood != 1 && mus.moods[1].path[0]) ? 1 : -1);
        if (next_mood > 0 && next_mood < SIN_MUSIC_MAX_MOODS) {
            Q_snprintf(ogg.pending_next_track, sizeof(ogg.pending_next_track),
                       "%s|%s|%s", base, kMoodNames[next_mood], kMoodNames[next_mood]);
        }
    } else {
        ogg.loops_remaining = -1;
    }

    return true;
}

static void shuffle(void)
{
    for (int i = trackcount - 1; i > 0; i--) {
        int j = Q_rand_uniform(i + 1);
        SWAP(const char *, tracklist[i], tracklist[j]);
    }
}

static int remap_q2_track(int track)
{
    if ((Com_GameIsQ2() || Com_GameIsQ2RE()) && ogg_remap_tracks->integer && track >= 2 && track <= 11) {
        if (!Q_stricmp(cl.gamedir, "rogue"))
            return track + 10;

        if (!Q_stricmp(cl.gamedir, "xatrix")) {
            static const byte remap[10] = { 9, 13, 14, 7, 16, 2, 15, 3, 4, 18 };
            return remap[track - 2];
        }
    }

    return track;
}

static const char *lookup_track(const char *name)
{
    if (!trackmap)
        return NULL;
    const char **path = HashMap_Lookup(const char *, trackmap, &name);
    return path ? *path : NULL;
}

static bool path_is_inside_gamedir(const char *fullpath, const char *gamedir)
{
    if (!fullpath || !fullpath[0] || !gamedir || !gamedir[0])
        return false;

    size_t gd_len = strlen(gamedir);
    const char *p = fullpath;
    while (*p) {
        if ((*p == '/' || *p == '\\') &&
            !Q_strncasecmp(p + 1, gamedir, gd_len) &&
            (p[1 + gd_len] == '/' || p[1 + gd_len] == '\\')) {
            return true;
        }
        p++;
    }
    return false;
}

static const char *lookup_numeric_track(int track)
{
    if (track <= 0)
        return NULL;
    const char *path = lookup_track(va("track%02d", track));
    if (!path)
        path = lookup_track(va("%02d", track));
    if (!path && track >= 100) {
        path = lookup_track(va("track%d", track));
        if (!path)
            path = lookup_track(va("%d", track));
    }
    return path;
}

static const char *lookup_track_path(const char *name)
{
    if (!name || !name[0])
        return NULL;
    ogg_ensure_tracks_loaded();
    if (!trackcount)
        return NULL;

    /* Heretic II game modules may supply "<track> <mode>" in H2_CS_CDTRACK. */
    char token_buf[MAX_OSPATH];
    if (Com_GameIsHeretic2() && strchr(name, ' ')) {
        const char *sp = strchr(name, ' ');
        size_t tlen = (size_t)(sp - name);
        if (tlen > 0 && tlen < sizeof(token_buf)) {
            memcpy(token_buf, name, tlen);
            token_buf[tlen] = '\0';
            if (COM_IsUint(token_buf))
                name = token_buf;
        }
    }

    if (COM_IsUint(name)) {
        int raw_track = Q_atoi(name);
        // On classic Quake II CDs, track 1 is the CD-ROM data track (silence).
        // Some expansion maps (e.g. Zaero zdm6) set worldspawn "sounds" "1".
        if (raw_track <= 0 || (raw_track == 1 && (Com_GameIsQ2() || Com_GameIsQ2Demo())))
            return NULL;

        int remapped = remap_q2_track(raw_track);
        if (remapped != raw_track) {
            /* If the user placed ripped mission-pack tracks directly inside
             * rogue/music/ or xatrix/music/, honor those directly; otherwise
             * use the remapped combined Steam/GOG soundtrack (with fallback
             * to unremapped if track12..21 are absent). */
            const char *direct = lookup_numeric_track(raw_track);
            if (direct && path_is_inside_gamedir(direct, cl.gamedir))
                return direct;
            const char *remapped_path = lookup_numeric_track(remapped);
            if (remapped_path)
                return remapped_path;
            return direct;
        }

        return lookup_numeric_track(raw_track);
    } else {
        char normalized[MAX_OSPATH];
        if (FS_NormalizePathBuffer(normalized, name, sizeof(normalized)) >= sizeof(normalized))
            return NULL;
        // strip optional leading music/ prefix so "music/track02.ogg" matches trackmap key "track02"
        const char *key = normalized;
        if (!Q_stricmpn(key, "music/", 6))
            key += 6;
        // strip extension and lookup first possible format
        char *ext = COM_FileExtension(key);
        if (ogg_is_known_music_ext(ext))
            *ext = 0;
        const char *found = lookup_track(key);
        if (!found && key != normalized)
            found = lookup_track(normalized);
        return found;
    }
}

static bool ogg_play_q1_vfs(const char *name)
{
    static const char *const exts[] = { ".ogg", ".opus", ".flac", ".mp3", ".wav" };
    static const char *const midi_exts[] = { ".mid", ".midi" };
    char path[MAX_QPATH];

    if (!name || !name[0])
        return false;

    if (COM_IsUint(name)) {
        int track = Q_atoi(name);
        if (track <= 0)
            return false;
        static const char *const prefixes[] = {
            "music/track", "music/", "sound/cdtracks/track"
        };
        for (size_t p = 0; p < q_countof(prefixes); p++) {
            for (size_t e = 0; e < q_countof(exts); e++) {
                if (Q_snprintf(path, sizeof(path), "%s%02d%s", prefixes[p], track, exts[e]) < sizeof(path) &&
                    FS_FileExists(path)) {
                    return ogg_play_vfs(path);
                }
                if (track >= 100 &&
                    Q_snprintf(path, sizeof(path), "%s%d%s", prefixes[p], track, exts[e]) < sizeof(path) &&
                    FS_FileExists(path)) {
                    return ogg_play_vfs(path);
                }
            }
        }
        return false;
    }

    char base[MAX_QPATH];
    if (FS_NormalizePathBuffer(base, name, sizeof(base)) >= sizeof(base))
        return false;

    if (Com_GameIsSiN()) {
        // Resolve SiN .mus text scripts BEFORE trying raw audio open so FFmpeg
        // does not intercept and reject an existing VFS .mus script path.
        if (ogg_play_sin_mus(name))
            return true;
        if (Q_stricmp(COM_FileExtension(base), ".mus") != 0 &&
            Q_snprintf(path, sizeof(path), "sound/%s", base) < sizeof(path) &&
            FS_FileExists(path)) {
            return ogg_play_vfs(path);
        }
    }

    bool prefer_midi = ogg_prefers_midi();

    /* Strip extension on a working stem for prefix searches */
    char stem[MAX_QPATH];
    Q_strlcpy(stem, base, sizeof(stem));
    if (!Q_stricmpn(stem, "music/", 6))
        memmove(stem, stem + 6, strlen(stem + 6) + 1);
    else if (!Q_stricmpn(stem, "midi/", 5))
        memmove(stem, stem + 5, strlen(stem + 5) + 1);
    char *sext = COM_FileExtension(stem);
    if (ogg_is_known_music_ext(sext))
        *sext = '\0';

    if (prefer_midi) {
        if (ogg_is_midi_ext(COM_FileExtension(base)) && FS_FileExists(base))
            return ogg_play_midi_vfs(base);
        for (size_t e = 0; e < q_countof(midi_exts); e++) {
            if (Q_snprintf(path, sizeof(path), "midi/%s%s", stem, midi_exts[e]) < sizeof(path) &&
                FS_FileExists(path))
                return ogg_play_midi_vfs(path);
            if (Q_snprintf(path, sizeof(path), "music/%s%s", stem, midi_exts[e]) < sizeof(path) &&
                FS_FileExists(path))
                return ogg_play_midi_vfs(path);
        }
    }

    if (Q_stricmp(COM_FileExtension(base), ".mus") != 0 &&
        Q_stricmp(COM_FileExtension(base), ".dms") != 0 &&
        FS_FileExists(base)) {
        return ogg_play_vfs(base);
    }

    for (size_t e = 0; e < q_countof(exts); e++) {
        if (Q_snprintf(path, sizeof(path), "music/%s%s", stem, exts[e]) < sizeof(path) &&
            FS_FileExists(path)) {
            return ogg_play_vfs(path);
        }
        if (Q_snprintf(path, sizeof(path), "sound/cdtracks/%s%s", stem, exts[e]) < sizeof(path) &&
            FS_FileExists(path)) {
            return ogg_play_vfs(path);
        }
    }

    /* Fall back to packed MIDI files (e.g. retail Hexen II data1/pak0.pak midi/*.mid) */
    if (!prefer_midi) {
        if (ogg_is_midi_ext(COM_FileExtension(base)) && FS_FileExists(base))
            return ogg_play_midi_vfs(base);
        for (size_t e = 0; e < q_countof(midi_exts); e++) {
            if (Q_snprintf(path, sizeof(path), "midi/%s%s", stem, midi_exts[e]) < sizeof(path) &&
                FS_FileExists(path))
                return ogg_play_midi_vfs(path);
            if (Q_snprintf(path, sizeof(path), "music/%s%s", stem, midi_exts[e]) < sizeof(path) &&
                FS_FileExists(path))
                return ogg_play_midi_vfs(path);
        }
    }

    return false;
}

static bool ogg_open_track_any(const char *name, bool allow_vfs, bool *out_set_loop)
{
    if (out_set_loop)
        *out_set_loop = false;
    if (!name || !name[0])
        return false;

    if (Com_GameIsSoF()) {
        /* Prefer Soldier of Fortune .dms Dynamic Music Scripts, then external trackmap */
        if (ogg_play_sof_dms(name)) {
            if (out_set_loop)
                *out_set_loop = true;
            return true;
        }
    }

    if (Com_GameIsSiN()) {
        if (ogg_play_sin_mus(name)) {
            if (out_set_loop)
                *out_set_loop = true;
            return true;
        }
    }

    if (ogg_prefers_midi() && allow_vfs) {
        if (ogg_play_q1_vfs(name))
            return true;
    }

    const char *path = lookup_track_path(name);
    if (path && ogg_play(path))
        return true;

    if (!allow_vfs)
        return false;

    if (Com_GameIsKMQ2() && ogg_play_kmq2_vfs(name)) {
        if (out_set_loop && ogg.pending_next_track[0])
            *out_set_loop = true;
        return true;
    }

    if (ogg_profile_allows_vfs_music() && ogg_play_q1_vfs(name))
        return true;

    return false;
}

static const char *ogg_resolve_menu_track(void)
{
    const char *s = ogg_menu_track ? ogg_menu_track->string : "";
    bool is_default_q2re = (!s[0] || !strcmp(s, "77"));

    if (!is_default_q2re)
        return s;

    if (Com_GameIsQ2RE())
        return "77";

    if (Com_GameIsTFOL()) {
        if (FS_FileExists("music/barsong.ogg") || FS_FileExists("music/barsong_intro.ogg"))
            return "barsong";
        return "";
    }

    if (Com_GameIsDaikatana()) {
        if (lookup_track_path("menu_01") || FS_FileExists("music/menu_01.mp3") ||
            FS_FileExists("music/menu_01.ogg"))
            return "menu_01";
        return "";
    }

    if (Com_GameIsAnachronox()) {
        if (lookup_track_path("mp3/theme/anoxtheme") ||
            FS_FileExists("music/mp3/theme/anoxtheme.mp3"))
            return "mp3/theme/anoxtheme";
        return "";
    }

    /* Classic retail titles (Q2, Q2 Demo, Q2 Test, Heretic II, Kingpin, etc.)
     * have silent main menus by default; explicit ogg_menu_track overrides still play. */
    return "";
}

static bool ogg_play_shuffled(void)
{
    ogg_ensure_tracks_loaded();
    if (!trackcount || !tracklist)
        return false;
    for (int i = 0; i < trackcount; i++) {
        if (trackindex == 0)
            shuffle();
        const char *path = tracklist[trackindex];
        trackindex = (trackindex + 1) % trackcount;
        if (ogg_play(path))
            return true;
    }
    return false;
}

void OGG_Play(void)
{
    const char *s;
    bool force = cls.state < ca_connected;

    if (!s_started || cls.state == ca_cinematic || ogg_manual_play)
        return;

    if (ogg_bgmtype_disabled()) {
        OGG_Stop();
        return;
    }

    /* Q1/Q1RE/QW/Hexen2/HW and UFO:AI drive tracks via OGG_PlayTrackByName /
     * OGG_PlayChainedTrack. Support snd_restart, ogg_enable 0->1, and ogg_shuffle here. */
    if (Com_GameUsesQ1Runtime() || Com_GameIsUfoAI()) {
        if (!ogg_enable || !ogg_enable->integer)
            return;

        if (!ogg_is_active() && !ogg_open_job_active) {
            if (ogg_shuffle && ogg_shuffle->integer && ogg_external_active) {
                ogg_ensure_tracks_loaded();
                if (trackcount > 0) {
                    ogg.loops_remaining = -1;
                    ogg.track_volume = 1.0f;
                    if (ogg_play_shuffled() && s_api)
                        s_api->drop_raw_samples();
                    return;
                }
            }
            if (ogg_external_active && ogg_external_track[0]) {
                char saved_track[MAX_QPATH];
                char saved_next[MAX_QPATH];
                bool saved_loop = ogg_external_loop;
                Q_strlcpy(saved_track, ogg_external_track, sizeof(saved_track));
                Q_strlcpy(saved_next, ogg_external_next, sizeof(saved_next));
                if (saved_next[0])
                    OGG_PlayChainedTrack(saved_track, saved_next);
                else
                    OGG_PlayTrackByName(saved_track, saved_loop);
            }
        }
        return;
    }

    if (cls.state >= ca_connected) {
        s = cl.configstrings[CS_CDTRACK];
    } else {
        s = ogg_resolve_menu_track();
    }

    if (!*s || !strcmp(s, "0")) {
        if (!force && ogg_ignoretrack0 && ogg_ignoretrack0->integer) {
            if (ogg_is_active() || ogg_open_job_active)
                return;
            if (!ogg_enable->integer || !ogg_shuffle->integer)
                return;
            ogg_ensure_tracks_loaded();
            if (!trackcount)
                return;
        } else {
            OGG_Stop();
            return;
        }
    }

    // don't restart the same track
    if (*s && strcmp(s, "0") && !Q_stricmp(ogg.autotrack, s) && (ogg_is_active() || ogg_open_job_active))
        return;

    // drop samples if server is changing tracks
    if (ogg_is_active() || ogg_open_job_active)
        OGG_Stop();

    // don't start new track if auto playback disabled
    if (!ogg_enable->integer)
        return;

    Q_strlcpy(ogg.autotrack, s, sizeof(ogg.autotrack));
    ogg.loops_remaining = -1;
    ogg.track_volume = 1.0f;
    ogg.playing_ambient = false;

    if (!force && ogg_loop_count && ogg_loop_count->integer &&
        cl.csr.cdloopcount != (uint16_t)-1) {
        const char *loop_str = cl.configstrings[cl.csr.cdloopcount];
        if (loop_str[0] && COM_IsUint(loop_str)) {
            int count = Q_atoi(loop_str);
            if (count > 0)
                ogg.loops_remaining = count;
        }
    }

    if (!force && ogg_shuffle->integer) {
        ogg_ensure_tracks_loaded();
        if (trackcount) {
            (void)ogg_play_shuffled();
        } else {
            bool opener_set_loop = false;
            if (!ogg_open_track_any(s, ogg_profile_allows_vfs_music(), &opener_set_loop)) {
                Com_DPrintf("No such track: %s\n", s);
            }
        }
    } else {
        bool opener_set_loop = false;
        if (!ogg_open_track_any(s, ogg_profile_allows_vfs_music(), &opener_set_loop)) {
            Com_DPrintf("No such track: %s\n", s);
        }
    }

    if (s_api)
        s_api->drop_raw_samples();
}

static bool ogg_play_named_internal(const char *track_name,
                                    const char *next_loop_track,
                                    bool loop,
                                    bool stop_on_missing)
{
    if (ogg_bgmtype_disabled()) {
        OGG_Stop();
        return false;
    }

    if (!track_name || !track_name[0] || !strcmp(track_name, "0")) {
        if (ogg_ignoretrack0 && ogg_ignoretrack0->integer && (ogg_is_active() || ogg_open_job_active))
            return true;
        if (stop_on_missing)
            OGG_Stop();
        return false;
    }

    /* Record desired external track even if sound or ogg_enable is currently off
     * so snd_restart or toggling ogg_enable 0->1 resumes playback immediately. */
    if (stop_on_missing || !ogg_external_active) {
        ogg_external_active = true;
        Q_strlcpy(ogg_external_track, track_name, sizeof(ogg_external_track));
        Q_strlcpy(ogg_external_next, next_loop_track ? next_loop_track : "", sizeof(ogg_external_next));
        ogg_external_loop = loop;
    }

    if (!s_started || !ogg_enable || !ogg_enable->integer)
        return false;

    if (!Q_stricmp(ogg.autotrack, track_name) && (ogg_is_active() || ogg_open_job_active) &&
        (!next_loop_track || !next_loop_track[0] || !Q_stricmp(ogg.pending_next_track, next_loop_track))) {
        return true;
    }

    if (!stop_on_missing && (ogg_is_active() || ogg_open_job_active)) {
        /* Probe whether the requested track actually exists before disturbing
         * currently playing music (crucial for Hexen II CD + MIDI fallback). */
        bool exists = (lookup_track_path(track_name) != NULL);
        if (!exists && ogg_profile_allows_vfs_music()) {
            static const char *const probe_exts[] = { ".ogg", ".opus", ".flac", ".mp3", ".wav", ".mid", ".midi" };
            char base[MAX_QPATH], probe[MAX_QPATH];
            if (FS_NormalizePathBuffer(base, track_name, sizeof(base)) < sizeof(base)) {
                if (FS_FileExists(base)) {
                    exists = true;
                } else if (COM_IsUint(base)) {
                    int tr = Q_atoi(base);
                    static const char *const prefs[] = { "music/track", "music/", "sound/cdtracks/track" };
                    for (size_t p = 0; p < q_countof(prefs) && !exists; p++) {
                        for (size_t e = 0; e < 5 && !exists; e++) {
                            if (Q_snprintf(probe, sizeof(probe), "%s%02d%s", prefs[p], tr, probe_exts[e]) < sizeof(probe) &&
                                FS_FileExists(probe))
                                exists = true;
                        }
                    }
                } else {
                    char stem[MAX_QPATH];
                    Q_strlcpy(stem, base, sizeof(stem));
                    if (!Q_stricmpn(stem, "music/", 6)) memmove(stem, stem + 6, strlen(stem + 6) + 1);
                    else if (!Q_stricmpn(stem, "midi/", 5)) memmove(stem, stem + 5, strlen(stem + 5) + 1);
                    char *sext = COM_FileExtension(stem);
                    if (ogg_is_known_music_ext(sext)) *sext = '\0';
                    for (size_t e = 0; e < q_countof(probe_exts) && !exists; e++) {
                        if ((Q_snprintf(probe, sizeof(probe), "music/%s%s", stem, probe_exts[e]) < sizeof(probe) && FS_FileExists(probe)) ||
                            (Q_snprintf(probe, sizeof(probe), "midi/%s%s", stem, probe_exts[e]) < sizeof(probe) && FS_FileExists(probe)) ||
                            (Q_snprintf(probe, sizeof(probe), "sound/cdtracks/%s%s", stem, probe_exts[e]) < sizeof(probe) && FS_FileExists(probe))) {
                            exists = true;
                        }
                    }
                }
            }
        }
        if (!exists) {
            Com_DPrintf("OGG_TryPlayTrackByName: '%s' not found; keeping active track '%s'\n",
                        track_name, ogg.autotrack);
            return false;
        }
    }

    if (ogg_is_active() || ogg_open_job_active) {
        ogg_close();
        if (ogg_frame_in)
            av_frame_unref(ogg_frame_in);
        if (ogg_frame_out)
            av_frame_unref(ogg_frame_out);
        if (ogg_swr_ctx)
            swr_close(ogg_swr_ctx);
        ogg_swr_draining = false;
    }

    Q_strlcpy(ogg.autotrack, track_name, sizeof(ogg.autotrack));
    ogg.loops_remaining = (next_loop_track && next_loop_track[0]) ? 1 : (loop ? -1 : 1);
    ogg.track_volume = 1.0f;
    ogg.playing_ambient = false;
    ogg_manual_play = !loop && !(next_loop_track && next_loop_track[0]);
    ogg_paused = false;

    bool opener_set_loop = false;
    bool ok = ogg_open_track_any(track_name, true, &opener_set_loop);
    if (!ok) {
        ogg.autotrack[0] = '\0';
        ogg_manual_play = false;
        Com_DPrintf("OGG_PlayTrackByName: track '%s' not found\n", track_name);
        return false;
    }

    if (next_loop_track && next_loop_track[0] && !ogg.pending_next_track[0]) {
        Q_strlcpy(ogg.pending_next_track, next_loop_track, sizeof(ogg.pending_next_track));
        ogg.loops_remaining = 1;
    }

    ogg_external_active = true;
    Q_strlcpy(ogg_external_track, track_name, sizeof(ogg_external_track));
    Q_strlcpy(ogg_external_next, next_loop_track ? next_loop_track : "", sizeof(ogg_external_next));
    ogg_external_loop = loop;

    if (s_api)
        s_api->drop_raw_samples();
    Com_DPrintf("OGG_PlayTrackByName: playing '%s' (loop=%d)\n", track_name, loop ? 1 : 0);
    return true;
}

bool OGG_PlayTrackByName(const char *track_name, bool loop)
{
    return ogg_play_named_internal(track_name, NULL, loop, true);
}

bool OGG_TryPlayTrackByName(const char *track_name, bool loop)
{
    return ogg_play_named_internal(track_name, NULL, loop, false);
}

bool OGG_PlayChainedTrack(const char *first_track, const char *loop_track)
{
    if (!loop_track || !loop_track[0] || !strcmp(loop_track, "0"))
        return ogg_play_named_internal(first_track, NULL, false, true);
    if (first_track && !Q_stricmp(first_track, loop_track))
        return ogg_play_named_internal(first_track, NULL, true, true);
    return ogg_play_named_internal(first_track, loop_track, true, true);
}

bool OGG_IsPlaying(void)
{
    return ogg_is_active() || ogg_open_job_active;
}

void OGG_SetPaused(bool paused)
{
    if (!ogg_is_active() && !ogg_open_job_active)
        return;

    float fade_ms = s_musicFadeMs ? Cvar_ClampValue(s_musicFadeMs, 0.0f, 2000.0f) : 250.0f;
    if (paused) {
        if (fade_ms >= 10.0f && s_api && s_api->set_raw_volume && !ogg_paused) {
            /* Smoothly ramp gain to zero before issuing alSourcePause (eliminates clicks). */
            ogg_fade_target = 0.0f;
            ogg_fade_pause_on_zero = true;
            return;
        }
        ogg_fade_pause_on_zero = false;
        ogg_fade_gain = 0.0f;
        ogg_fade_target = 0.0f;
        ogg_paused = true;
        S_PauseRawSamples(true);
    } else {
        ogg_fade_pause_on_zero = false;
        ogg_paused = false;
        if (fade_ms >= 10.0f && s_api && s_api->set_raw_volume) {
            ogg_fade_gain = 0.0f;
            ogg_fade_target = 1.0f;
            ogg_last_applied_vol = -1.0f;
            s_api->set_raw_volume(0.0f);
        } else {
            ogg_fade_gain = 1.0f;
            ogg_fade_target = 1.0f;
        }
        S_PauseRawSamples(false);
    }
}

static void ogg_stop_internal(bool clear_external, bool drop_raw)
{
    Com_DPrintf("Stopping music playback\n");
    ogg_close();

    if (ogg_frame_in)
        av_frame_unref(ogg_frame_in);
    if (ogg_frame_out)
        av_frame_unref(ogg_frame_out);
    if (ogg_swr_ctx)
        swr_close(ogg_swr_ctx);

    ogg_swr_draining = false;
    ogg_manual_play = false;
    ogg_paused = false;
    ogg_fade_gain = 1.0f;
    ogg_fade_target = 1.0f;
    ogg_fade_pause_on_zero = false;
    ogg_last_applied_vol = -1.0f;

    if (clear_external) {
        ogg_external_active = false;
        ogg_external_track[0] = '\0';
        ogg_external_next[0] = '\0';
        ogg_external_loop = false;
    }

    if (drop_raw && s_api)
        s_api->drop_raw_samples();
}

void OGG_Stop(void)
{
    ogg_stop_internal(true, true);
}

void OGG_OnSoundShutdown(void)
{
    /* Preserve desired external track across snd_restart so S_Init -> OGG_Play resumes it. */
    ogg_stop_internal(false, true);
}

void OGG_Restart(void)
{
    OGG_LoadTrackList();
    OGG_OnSoundShutdown();
    OGG_Play();
}

static int read_packet(AVPacket *pkt)
{
    while (1) {
        int ret = av_read_frame(ogg.fmt_ctx, pkt);
        if (ret < 0)
            return ret;
        if (pkt->stream_index == ogg.stream_index)
            return ret;
        av_packet_unref(pkt);
    }
}

static bool ogg_loop_end_enabled_main_thread(void)
{
    return !ogg_manual_play && ogg_enable && ogg_enable->integer &&
           (!ogg_shuffle || !ogg_shuffle->integer);
}

static int decode_frame(bool allow_loop_end)
{
    AVCodecContext *dec = ogg.dec_ctx;
    AVPacket *pkt = ogg_pkt;

    while (1) {
        int ret = avcodec_receive_frame(dec, ogg_frame_in);
        if (ret != AVERROR(EAGAIN)) {
            if (ret >= 0 && ogg_frame_in->nb_samples > 0) {
                int64_t prev_decoded = ogg.decoded_samples;
                ogg.decoded_samples += ogg_frame_in->nb_samples;
                /* Honor Vorbis/Opus LOOPEND/LOOPLENGTH tags seamlessly during looping playback. */
                if (allow_loop_end && ogg.loop_end_sample > 0) {
                    if (prev_decoded >= ogg.loop_end_sample) {
                        av_frame_unref(ogg_frame_in);
                        return AVERROR_EOF;
                    }
                    if (ogg.decoded_samples > ogg.loop_end_sample) {
                        ogg_frame_in->nb_samples = (int)(ogg.loop_end_sample - prev_decoded);
                        ogg.decoded_samples = ogg.loop_end_sample;
                    }
                }
            }
            return ret;
        }

        ret = read_packet(pkt);
        if (ret == AVERROR_EOF) {
            ret = avcodec_send_packet(dec, NULL);
        } else if (ret >= 0) {
            ret = avcodec_send_packet(dec, pkt);
            av_packet_unref(pkt);
        }
        if (ret < 0)
            return ret;
    }
}

static bool ogg_reopen_ffmpeg_current(void)
{
    if (!ogg.source_path[0])
        return false;

    char saved_path[MAX_OSPATH];
    char saved_autotrack[MAX_QPATH];
    char saved_next[MAX_QPATH];
    bool saved_vfs = ogg.source_is_vfs;
    int saved_loops = ogg.loops_remaining;
    float saved_vol = ogg.track_volume;
    bool saved_amb = ogg.playing_ambient;

    Q_strlcpy(saved_path, ogg.source_path, sizeof(saved_path));
    Q_strlcpy(saved_autotrack, ogg.autotrack, sizeof(saved_autotrack));
    Q_strlcpy(saved_next, ogg.pending_next_track, sizeof(saved_next));

    ogg_close();
    Q_strlcpy(ogg.autotrack, saved_autotrack, sizeof(ogg.autotrack));
    Q_strlcpy(ogg.pending_next_track, saved_next, sizeof(ogg.pending_next_track));
    ogg.loops_remaining = saved_loops;
    ogg.track_volume = saved_vol;
    ogg.playing_ambient = saved_amb;

    bool ok = saved_vfs ? ogg_play_vfs(saved_path) : ogg_play(saved_path);
    return ok && (ogg_open_job_active || (ogg.dec_ctx && decode_frame(ogg_loop_end_enabled_main_thread()) >= 0));
}

static bool ogg_rewind(void)
{
    if (ogg_manual_play || !ogg_enable->integer || ogg_shuffle->integer)
        return false;

    if (ogg.loops_remaining > 0) {
        ogg.loops_remaining--;
        if (ogg.loops_remaining == 0)
            return false;
    }

    if (ogg.backend == OGG_BACKEND_MIDI && ogg.midi_synth) {
        S_MidiSynth_Rewind(ogg.midi_synth);
        Com_DPrintf("MIDI rewind successful\n");
        return true;
    }

    if (ogg.backend == OGG_BACKEND_SOF_ADP) {
        SoF_ADPStream_Reset(&ogg.sof_left);
        if (ogg.sof_right.data)
            SoF_ADPStream_Reset(&ogg.sof_right);
        Com_DPrintf("SoF ADP rewind successful\n");
        return true;
    }

    int64_t seek_ts = 0;
    if (ogg.loop_start_sample > 0 && ogg.dec_ctx && ogg.dec_ctx->sample_rate > 0 &&
        ogg.fmt_ctx && ogg.stream_index >= 0 &&
        ogg.stream_index < (int)ogg.fmt_ctx->nb_streams) {
        const AVStream *st = ogg.fmt_ctx->streams[ogg.stream_index];
        AVRational sr_tb = { 1, ogg.dec_ctx->sample_rate };
        seek_ts = av_rescale_q(ogg.loop_start_sample, sr_tb, st->time_base);
        if (seek_ts < 0)
            seek_ts = 0;
    }

    int ret = av_seek_frame(ogg.fmt_ctx, ogg.stream_index, seek_ts, AVSEEK_FLAG_BACKWARD);
    if (ret >= 0) {
        avcodec_flush_buffers(ogg.dec_ctx);
        ogg.decoded_samples = (ogg.loop_start_sample > 0) ? ogg.loop_start_sample : 0;
        ret = decode_frame(ogg_loop_end_enabled_main_thread());
        if (ret >= 0) {
            Com_DPrintf("Rewind successful (target sample %" PRId64 ")\n", ogg.decoded_samples);
            return true;
        }
    }

    /* Fallback for formats/streams where av_seek_frame fails: reopen cleanly. */
    Com_DPrintf("Seek rewind failed, reopening %s\n", ogg.source_path);
    return ogg_reopen_ffmpeg_current();
}

static bool ogg_advance_pending_next(void)
{
    if (!ogg.pending_next_track[0])
        return false;

    char saved_autotrack[MAX_QPATH];
    char next_track[MAX_QPATH];
    Q_strlcpy(saved_autotrack, ogg.autotrack, sizeof(saved_autotrack));
    Q_strlcpy(next_track, ogg.pending_next_track, sizeof(next_track));
    ogg_close();
    Q_strlcpy(ogg.autotrack, saved_autotrack, sizeof(ogg.autotrack));
    ogg.loops_remaining = -1;
    ogg.track_volume = 1.0f;

    bool opener_set_loop = false;
    return ogg_open_track_any(next_track, true, &opener_set_loop);
}

static bool decode_next_frame(void)
{
    if (!ogg.dec_ctx)
        return false;

    int ret = decode_frame(ogg_loop_end_enabled_main_thread());
    if (ret >= 0)
        return true;

    if (ret == AVERROR_EOF)
        Com_DPrintf("%s decoding audio\n", av_err2str(ret));
    else
        Com_EPrintf("Error decoding audio: %s\n", av_err2str(ret));

    // Chained next track (Blendo/KMQ2 _intro -> loop, Q1 cdtrack -> looptrack, SiN stinger -> fallback)
    if (ogg.pending_next_track[0]) {
        if (ogg_advance_pending_next()) {
            if (ogg.backend == OGG_BACKEND_FFMPEG)
                return ogg.dec_ctx && decode_frame(ogg_loop_end_enabled_main_thread()) >= 0;
            return false; /* Switched to MIDI/ADP; let OGG_Update pump it */
        }
        return false;
    }

    // try to rewind if possible
    if (ogg_rewind())
        return true;

    // if loop count finished, switch to optional ambient track or stop cleanly
    if (ogg.loops_remaining == 0 && !ogg.playing_ambient) {
        char saved_autotrack[MAX_QPATH];
        Q_strlcpy(saved_autotrack, ogg.autotrack, sizeof(saved_autotrack));
        ogg_close();
        Q_strlcpy(ogg.autotrack, saved_autotrack, sizeof(ogg.autotrack));
        ogg.loops_remaining = -1;
        ogg.playing_ambient = true;

        if (ogg_ambient_track && ogg_ambient_track->string[0]) {
            const char *ambient_path = lookup_track_path(ogg_ambient_track->string);
            if (ambient_path && ogg_play(ambient_path))
                return ogg.dec_ctx && decode_frame(ogg_loop_end_enabled_main_thread()) >= 0;
        }
        return false;
    }

    // play next file (e.g. shuffle mode)
    ogg_close();
    OGG_Play();

    return ogg.dec_ctx && decode_frame(ogg_loop_end_enabled_main_thread()) >= 0;
}

static int reconfigure_swr_params(int target_rate, bool target_float)
{
    AVFrame *in = ogg_frame_in;
    AVFrame *out = ogg_frame_out;
    int sample_rate = target_rate;
    int ret;

    if (!sample_rate)
        sample_rate = out->sample_rate;
    if (!sample_rate)
        sample_rate = in->sample_rate;

    swr_close(ogg_swr_ctx);
    av_frame_unref(out);

    out->ch_layout = (AVChannelLayout)AV_CHANNEL_LAYOUT_STEREO;
    out->format = target_float ? AV_SAMPLE_FMT_FLT : AV_SAMPLE_FMT_S16;
    out->sample_rate = sample_rate;
    out->nb_samples = MAX_RAW_SAMPLES;

    ret = swr_config_frame(ogg_swr_ctx, out, in);
    if (ret < 0)
        return ret;

    ret = swr_init(ogg_swr_ctx);
    if (ret < 0)
        return ret;

    ret = av_frame_get_buffer(out, 0);
    if (ret < 0)
        return ret;

    return 0;
}

static int reconfigure_swr(void)
{
    return reconfigure_swr_params(S_GetSampleRate(), s_supports_float);
}

static void flush_samples(const AVFrame *out)
{
    Com_DDDPrintf("%d raw samples\n", out->nb_samples);

    float vol = ogg_effective_volume();
    ogg_last_applied_vol = vol;
    if (!s_api->raw_samples(out->nb_samples, out->sample_rate,
                            av_get_bytes_per_sample(out->format),
                            out->ch_layout.nb_channels,
                            out->data[0], vol))
        s_api->drop_raw_samples();
}

static int convert_frame(AVFrame *out, AVFrame *in)
{
    int ret = swr_convert_frame(ogg_swr_ctx, out, in);
    if (ret < 0)
        return ret;
    in->nb_samples = 0; // don't convert again
    return 0;
}

static int convert_audio(void)
{
    AVFrame *in = ogg_frame_in;
    AVFrame *out = ogg_frame_out;
    int ret = 0, need, have = 0;

    if (ogg_paused)
        return 0;

    // get available free space
    need = s_api->need_raw_samples();
    if (need <= 0)
        return 0;

    Q_assert(need <= MAX_RAW_SAMPLES);

drain:
    if (ogg_swr_draining) {
        out->nb_samples = need;
        ret = swr_convert_frame(ogg_swr_ctx, out, NULL);
        if (ret < 0)
            return ret;
        if (out->nb_samples) {
            flush_samples(out);
            return 0;
        }

        Com_DDPrintf("Draining done\n");
        ogg_swr_draining = false;

        if (!ogg.dec_ctx) {
            // playback just stopped
            swr_close(ogg_swr_ctx);
            av_frame_unref(in);
            av_frame_unref(out);
            return 0;
        }

        ret = reconfigure_swr();
        if (ret < 0)
            return ret;
        ret = convert_frame(NULL, in);
        if (ret < 0)
            return ret;
    }

    // If OpenAL reopened onto an output device with a different native sample rate,
    // reconfigure the resampler seamlessly so playback pitch stays accurate.
    int cur_rate = S_GetSampleRate();
    if (cur_rate > 0 && swr_is_initialized(ogg_swr_ctx) &&
        out->sample_rate > 0 && out->sample_rate != cur_rate) {
        Com_DPrintf("Music output rate changed (%d -> %d Hz), reconfiguring resampler\n",
                    out->sample_rate, cur_rate);
        ret = reconfigure_swr();
        if (ret < 0)
            return ret;
    }

    // see how much we buffered
    if (swr_is_initialized(ogg_swr_ctx)) {
        have = swr_get_out_samples(ogg_swr_ctx, 0);
        if (have < 0)
            return have;
    }

    // buffer more frames to fill available space
    while (have < need) {
        if (!decode_next_frame()) {
            if (!swr_is_initialized(ogg_swr_ctx))
                return 0;
            Com_DDPrintf("No next frame, draining\n");
            ogg_swr_draining = true;
            goto drain;
        }

        // work around swr channel layout bug
        if (in->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
            av_channel_layout_default(&in->ch_layout, in->ch_layout.nb_channels);

        // now that we have a frame, configure swr
        if (!swr_is_initialized(ogg_swr_ctx)) {
            ret = reconfigure_swr();
            if (ret < 0)
                return ret;
        }

        have = swr_get_out_samples(ogg_swr_ctx, in->nb_samples);
        if (have < 0)
            return have;
        if (have < need) {
            ret = convert_frame(NULL, in);
            if (ret < 0)
                break;
        }
    }

    // Reconfiguration allocates a full-size frame. Restore the mixer's free
    // space limit before conversion so DMA never has to truncate the result.
    out->nb_samples = need;
    if (ret >= 0)
        ret = convert_frame(out, in);

    if (ret == AVERROR_INPUT_CHANGED) {
        // wait for swr buffer to drain, then reconfigure
        Com_DDPrintf("Input changed, draining\n");
        ogg_swr_draining = true;
        goto drain;
    }

    if (ret < 0)
        return ret;

    if (out->nb_samples)
        flush_samples(out);

    return 0;
}

#define OGG_ASYNC_BLOCK_SAMPLES     4096

static bool ogg_async_push_frame(const AVFrame *out, uint32_t gen)
{
    int width = av_get_bytes_per_sample(out->format);
    int channels = out->ch_layout.nb_channels;
    size_t bytes = (size_t)out->nb_samples * (size_t)width * (size_t)channels;
    if (S_AsyncStream_Push(ogg_async_ring, gen, out->data[0], bytes,
                           out->nb_samples, out->sample_rate, width, channels))
        return true;

    /* The sole producer checked for space before decoding. Don't consume
     * the rest of the track silently if allocation or validation failed. */
    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
    return false;
}

static void ogg_async_worker_fn(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    (void)user;
    (void)item_index;
    if (!ogg_async_ring || !ogg.dec_ctx) {
        ogg_worker_mark_done(1);
        return;
    }

    const uint32_t gen = ogg_async_job_gen;
    AVFrame *in = ogg_frame_in;
    AVFrame *out = ogg_frame_out;

    while (!(ctx && ctx->cancel && Jobs_CancelTokenIsCancelled(ctx->cancel)) &&
           S_AsyncStream_WritableGeneration(ogg_async_ring) == gen) {

        int ret = 0;
        int need = OGG_ASYNC_BLOCK_SAMPLES;
        int have = 0;
        out->nb_samples = need;

        if (ogg_swr_draining) {
            ret = swr_convert_frame(ogg_swr_ctx, out, NULL);
            if (ret < 0) {
                S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                break;
            }
            if (out->nb_samples > 0) {
                if (!ogg_async_push_frame(out, gen))
                    break;
                continue;
            }
            ogg_swr_draining = false;
            if (ogg_swr_draining_reconfig) {
                ogg_swr_draining_reconfig = false;
                ret = reconfigure_swr_params(ogg_async_target_rate, ogg_async_target_float);
                if (ret < 0) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                    break;
                }
                if (in->nb_samples > 0) {
                    ret = convert_frame(NULL, in);
                    if (ret < 0) {
                        S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                        break;
                    }
                }
                continue;
            }
            S_AsyncStream_SetEof(ogg_async_ring, gen, true, false);
            break;
        }

        if (swr_is_initialized(ogg_swr_ctx)) {
            have = swr_get_out_samples(ogg_swr_ctx, 0);
            if (have < 0) {
                S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                break;
            }
        }

        bool hit_eof = false;
        bool need_reconfig_drain = false;
        while (have < need) {
            if (ctx && ctx->cancel && Jobs_CancelTokenIsCancelled(ctx->cancel)) {
                ogg_worker_mark_done(1);
                return;
            }

            if (in->nb_samples <= 0) {
                ret = decode_frame(ogg_async_allow_loop_end);
                if (ret < 0) {
                    hit_eof = true;
                    if (ret != AVERROR_EOF) {
                        S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                        ogg_worker_mark_done(1);
                        return;
                    }
                    if (!swr_is_initialized(ogg_swr_ctx)) {
                        S_AsyncStream_SetEof(ogg_async_ring, gen, true, false);
                        ogg_worker_mark_done(1);
                        return;
                    }
                    ogg_swr_draining = true;
                    ogg_swr_draining_reconfig = false;
                    break;
                }
            }

            if (in->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                av_channel_layout_default(&in->ch_layout, in->ch_layout.nb_channels);

            if (!swr_is_initialized(ogg_swr_ctx)) {
                ret = reconfigure_swr_params(ogg_async_target_rate, ogg_async_target_float);
                if (ret < 0) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                    ogg_worker_mark_done(1);
                    return;
                }
            }

            have = swr_get_out_samples(ogg_swr_ctx, in->nb_samples);
            if (have < 0) {
                S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                ogg_worker_mark_done(1);
                return;
            }
            if (have < need) {
                ret = convert_frame(NULL, in);
                if (ret == AVERROR_INPUT_CHANGED) {
                    ogg_swr_draining = true;
                    ogg_swr_draining_reconfig = true;
                    need_reconfig_drain = true;
                    break;
                }
                if (ret < 0) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                    ogg_worker_mark_done(1);
                    return;
                }
            }
        }

        if ((hit_eof || need_reconfig_drain) && ogg_swr_draining)
            continue;

        /* reconfigure_swr_params sets nb_samples to MAX_RAW_SAMPLES. */
        out->nb_samples = need;
        ret = convert_frame(out, in);
        if (ret == AVERROR_INPUT_CHANGED) {
            ogg_swr_draining = true;
            ogg_swr_draining_reconfig = true;
            continue;
        }
        if (ret < 0) {
            S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
            break;
        }

        if (out->nb_samples > 0 && !ogg_async_push_frame(out, gen))
            break;
    }

    ogg_worker_mark_done(1);
}

static bool ogg_can_async_open(void)
{
    return ogg_async_ring && s_asyncStreamDecode && s_asyncStreamDecode->integer &&
           Jobs_IsThreaded();
}

static bool ogg_use_async_decode(void)
{
    return ogg.backend == OGG_BACKEND_FFMPEG && ogg_can_async_open();
}

static void ogg_async_kick(void)
{
    if (!ogg_use_async_decode() || !ogg.dec_ctx || ogg_async_job_active)
        return;

    uint32_t gen = S_AsyncStream_WritableGeneration(ogg_async_ring);
    if (!gen)
        return;

    ogg_async_job_gen = gen;
    ogg_async_target_rate = S_GetSampleRate();
    ogg_async_target_float = s_supports_float;
    ogg_async_allow_loop_end = ogg_loop_end_enabled_main_thread();
    Jobs_CancelTokenInit(&ogg_async_cancel);

    job_item_desc_t item = {
        .fn = ogg_async_worker_fn,
        .user = NULL,
        .item_index = 0,
    };
    job_list_desc_t desc = {
        .name = "ogg_stream_decode",
        .priority = JOB_PRIORITY_HIGH,
        .items = &item,
        .item_count = 1u,
        .cancel = &ogg_async_cancel,
    };
    ogg_worker_mark_done(0);
    if (Jobs_SubmitList(&desc, &ogg_async_handle) == JOB_SUBMIT_OK) {
        ogg_async_job_active = true;
    } else {
        ogg_worker_mark_done(1);
    }
}

static bool ogg_handle_track_eof_main_thread(void)
{
    /* Called strictly on main thread when stream hit EOF and ring drained. */
    if (!ogg_is_active())
        return false;

    if (ogg.pending_next_track[0]) {
        return ogg_advance_pending_next();
    }

    if (ogg_rewind()) {
        if (ogg.backend == OGG_BACKEND_FFMPEG && !ogg_open_job_active) {
            /* ogg_rewind decoded one frame into ogg_frame_in; keep it pending for the worker */
            S_AsyncStream_Reset(ogg_async_ring);
            if (ogg_frame_in->nb_samples > 0 &&
                ogg_frame_in->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC) {
                av_channel_layout_default(&ogg_frame_in->ch_layout, ogg_frame_in->ch_layout.nb_channels);
            }
            ogg_async_kick();
        }
        return true;
    }

    if (ogg.loops_remaining == 0 && !ogg.playing_ambient) {
        char saved_autotrack[MAX_QPATH];
        Q_strlcpy(saved_autotrack, ogg.autotrack, sizeof(saved_autotrack));
        ogg_close();
        Q_strlcpy(ogg.autotrack, saved_autotrack, sizeof(ogg.autotrack));
        ogg.loops_remaining = -1;
        ogg.playing_ambient = true;

        if (ogg_ambient_track && ogg_ambient_track->string[0]) {
            const char *ambient_path = lookup_track_path(ogg_ambient_track->string);
            if (ambient_path && ogg_play(ambient_path))
                return true;
        }
        return false;
    }

    ogg_close();
    OGG_Play();
    return ogg_is_active() || ogg_open_job_active;
}

static void ogg_update_custom_stream(void)
{
    if (ogg_paused)
        return;

    int need = s_api->need_raw_samples();
    if (need <= 0)
        return;

    int want = min(need, (int)(q_countof(ogg_synth_pcm_buf) / 2));
    int got = 0;
    int rate = 44100;

    if (ogg.backend == OGG_BACKEND_MIDI && ogg.midi_synth) {
        int cur_rate = S_GetSampleRate();
        if (cur_rate > 0 && cur_rate != S_MidiSynth_GetSampleRate(ogg.midi_synth))
            S_MidiSynth_SetSampleRate(ogg.midi_synth, cur_rate);
        rate = S_MidiSynth_GetSampleRate(ogg.midi_synth);
        got = S_MidiSynth_RenderS16(ogg.midi_synth, ogg_synth_pcm_buf, want);
    } else if (ogg.backend == OGG_BACKEND_SOF_ADP) {
        rate = ogg.sof_left.rate;
        int dst_rate = S_GetSampleRate();
        int sof_want = want;
        if (rate > 0 && dst_rate > 0 && rate != dst_rate) {
            int64_t scaled = ((int64_t)need * (int64_t)rate) / (int64_t)dst_rate;
            if (scaled < 1)
                scaled = 1;
            sof_want = (int)min(scaled, (int64_t)(q_countof(ogg_synth_pcm_buf) / 2));
        }
        got = SoF_ADPStream_DecodeStereo(&ogg.sof_left,
                                         ogg.sof_right.data ? &ogg.sof_right : NULL,
                                         ogg_synth_pcm_buf, sof_want);
    }

    if (got > 0) {
        if (!s_api->raw_samples(got, rate, 2, 2, ogg_synth_pcm_buf, ogg_effective_volume()))
            s_api->drop_raw_samples();
        return;
    }

    /* Stream reached EOF: chain intro -> loop, rewind, or advance.
     * Preserve already-queued OpenAL tail buffers when stopping naturally. */
    if (!ogg_handle_track_eof_main_thread()) {
        ogg_stop_internal(false, false);
    }
}

void OGG_Update(void)
{
    if (!s_started || !s_active)
        return;

    ogg_poll_async_open();
    ogg_update_fade();

    if (ogg_async_job_active && (ogg_worker_is_done() || Jobs_IsListComplete(ogg_async_handle))) {
        if (!ogg_worker_is_done())
            Jobs_WaitList(ogg_async_handle);
        ogg_async_job_active = false;
    }

    if (ogg_open_job_active)
        return;

    if (!ogg_is_active() && !ogg_async_job_active && !ogg_swr_draining &&
        (!ogg_async_ring || S_AsyncStream_BufferedCount(ogg_async_ring) == 0)) {
        // resume auto playback if manual playback just stopped
        if (ogg_manual_play && !s_api->have_raw_samples()) {
            ogg_manual_play = false;
            OGG_Play();
        }
        if (!ogg_is_active())
            return;
    }

    if (ogg.backend == OGG_BACKEND_MIDI || ogg.backend == OGG_BACKEND_SOF_ADP) {
        ogg_update_custom_stream();
        return;
    }

    if (ogg_use_async_decode()) {
        /* If output device sample rate or float support changed on reopen, cancel worker & reconfigure cleanly. */
        int cur_rate = S_GetSampleRate();
        bool cur_float = s_supports_float;
        if ((cur_rate > 0 && ogg_async_target_rate > 0 && cur_rate != ogg_async_target_rate) ||
            (ogg_async_target_rate > 0 && cur_float != ogg_async_target_float)) {
            ogg_async_cancel_and_wait();
            if (ogg_swr_ctx)
                swr_close(ogg_swr_ctx);
            ogg_swr_draining = false;
            ogg_swr_draining_reconfig = false;
            ogg_async_target_rate = cur_rate;
            ogg_async_target_float = cur_float;
        }

        if (!ogg_paused) {
            while (s_api->need_raw_samples() >= OGG_ASYNC_BLOCK_SAMPLES) {
                /* AUD-05: Zero-copy peek/consume directly from async PCM ring */
                const s_async_pcm_block_t *blk = S_AsyncStream_Peek(ogg_async_ring);
                if (!blk || !blk->pcm)
                    break;
                float vol = ogg_effective_volume();
                ogg_last_applied_vol = vol;
                bool queued = s_api->raw_samples(blk->samples, blk->sample_rate,
                                                 blk->width, blk->channels,
                                                 blk->pcm, vol);
                S_AsyncStream_Consume(ogg_async_ring);
                if (!queued) {
                    s_api->drop_raw_samples();
                    break;
                }
            }
        }

        if (!ogg_async_job_active && S_AsyncStream_BufferedCount(ogg_async_ring) == 0) {
            bool eof = false, had_err = false;
            S_AsyncStream_GetStatus(ogg_async_ring, &eof, &had_err);
            if (had_err) {
                Com_EPrintf("Error decoding async audio stream\n");
                OGG_Stop();
                return;
            }
            if (eof) {
                if (!ogg_handle_track_eof_main_thread()) {
                    /* Preserve already-queued OpenAL tail buffers on natural EOF. */
                    ogg_stop_internal(false, false);
                }
                return;
            }
        }

        ogg_async_kick();
        return;
    }

    /* Synchronous fallback (s_asyncStreamDecode 0 or single-threaded mode) */
    ogg_async_cancel_and_wait();
    int ret = convert_audio();
    if (ret < 0) {
        Com_EPrintf("Error converting audio: %s\n", av_err2str(ret));
        OGG_Stop();
    }
}

static void add_music_subdir(const char *path, const char *subdir, unsigned flags)
{
    char fullpath[MAX_OSPATH];
    size_t len;

    len = Q_snprintf(fullpath, sizeof(fullpath), "%s/%s", path, subdir);
    if (len >= sizeof(fullpath))
        return;

#ifndef _WIN32
    if (!FS_ResolveCaseInsensitivePath(path, subdir, fullpath, sizeof(fullpath)))
        return;
    len = strlen(fullpath);
#endif

    listfiles_t list = { .filter = extensions, .flags = flags };
    Sys_ListFiles_r(&list, fullpath, 0);
    FS_FinalizeList(&list);

    if (HashMap_Size(trackmap) > MAX_LISTED_FILES - list.count) {
        FS_FreeList(list.files);
        return;
    }

    for (int i = 0; i < list.count; i++) {
        char *val = list.files[i];
        char base[MAX_OSPATH];

        COM_StripExtension(base, val + len + 1, sizeof(base));
        if (!lookup_track(base)) {
            char *key = Z_CopyString(base);
            HashMap_Insert(trackmap, &key, &val);
            Com_DDPrintf("Adding %s\n", val);
        } else {
            Z_Free(val);
        }
    }

    Z_Free(list.files);
}

static void add_music_dir(const char *path, unsigned flags)
{
    add_music_subdir(path, "music", flags);
    if (Com_GameIsHeretic2())
        add_music_subdir(path, "Music", flags);
    if (Com_GameUsesQ1Runtime()) {
        add_music_subdir(path, "sound/cdtracks", flags);
        add_music_subdir(path, "midi", flags);
    }
    if (Com_GameIsQ2() || Com_GameIsQ2Demo() || Com_GameIsQ2RE() || Com_GameIsKMQ2()) {
        add_music_subdir(path, "midi", flags);
    }
}

static void add_rerelease_sibling_music_fallback(void)
{
    if (!sys_basedir || !sys_basedir->string[0])
        return;

    /* Steam Quake and Steam Quake II ship the official OGG soundtracks under
     * <basedir>/rerelease/<gamedir>/music/ while leaving the classic root
     * folders without a music/ directory. Adding these LAST preserves strict
     * precedence for any user/mod/classic music files already discovered. */
    if (Com_GameIsQ2() || Com_GameIsQ2Demo() || Com_GameIsQ2Test() || Com_GameIsKMQ2()) {
        add_music_subdir(sys_basedir->string, "rerelease/baseq2/music", 0);
    } else if (Com_GameIsQ1() || Com_GameIsQW()) {
        if (fs_game && fs_game->string[0] && Q_stricmp(fs_game->string, "id1") != 0) {
            char sub[MAX_OSPATH];
            if (Q_snprintf(sub, sizeof(sub), "rerelease/%s/music", fs_game->string) < sizeof(sub))
                add_music_subdir(sys_basedir->string, sub, 0);
        }
        add_music_subdir(sys_basedir->string, "rerelease/id1/music", 0);
    }
}

static void free_track_list(void)
{
    if (trackmap) {
        for (int i = 0; i < trackcount; i++) {
            Z_Free(*HashMap_GetKey  (char *, trackmap, i));
            Z_Free(*HashMap_GetValue(char *, trackmap, i));
        }

        HashMap_Destroy(trackmap);
        trackmap = NULL;
    }

    Z_Free(tracklist);
    tracklist  = NULL;
    trackcount = trackindex = 0;
}

static int tracklist_cmp(const void *a, const void *b)
{
    const char *sa = *(const char *const *)a;
    const char *sb = *(const char *const *)b;
    return Q_stricmp(sa, sb);
}

void OGG_LoadTrackList(void)
{
    if (!ogg_formats_inited) {
        init_formats();
        ogg_formats_inited = true;
    }
    if (!*extensions)
        return;

    free_track_list();

    trackmap = HashMap_Create(char *, char *, HashCaseStr, HashCaseStrCmp);

    const char *path = NULL;
    while ((path = FS_NextPath(path)))
        add_music_dir(path, FS_SEARCH_RECURSIVE);

    // GOG hacks. not recursing here to avoid security issues.
    if (sys_homedir->string[0])
        add_music_dir(sys_homedir->string, 0);

    add_music_dir(sys_basedir->string, 0);

    // Steam Rerelease soundtrack fallback (lowest priority)
    add_rerelease_sibling_music_fallback();

    // prepare deterministic sorted tracklist for prev/next browsing and shuffling
    trackcount = HashMap_Size(trackmap);
    tracklist  = Z_Malloc(trackcount * sizeof(tracklist[0]));

    for (int i = 0; i < trackcount; i++)
        tracklist[i] = *HashMap_GetValue(const char *, trackmap, i);

    if (trackcount > 1)
        qsort(tracklist, trackcount, sizeof(tracklist[0]), tracklist_cmp);

    ogg_tracks_loaded = true;
    Com_DPrintf("Found %d music tracks.\n", trackcount);
}

static void OGG_Play_f(void)
{
    if (Cmd_Argc() < 3) {
        Com_Printf("Usage: %s %s <track>\n", Cmd_Argv(0), Cmd_Argv(1));
        return;
    }

    if (!s_started) {
        Com_Printf("Sound system not started.\n");
        return;
    }

    if (cls.state == ca_cinematic) {
        Com_Printf("Can't play music in cinematic mode.\n");
        return;
    }

    const char *arg = Cmd_Argv(2);
    const char *path = lookup_track_path(arg);
    if (!path && !ogg_profile_allows_vfs_music()) {
        Com_Printf("No such track: %s\n", arg);
        return;
    }

    if (!strcmp(Cmd_Argv(3), "soft"))
        ogg_close();
    else
        OGG_Stop();

    bool opener_set_loop = false;
    if (path ? ogg_play(path) : ogg_open_track_any(arg, true, &opener_set_loop)) {
        ogg_manual_play = true;
    } else {
        Com_Printf("No such track: %s\n", arg);
    }
}

static void OGG_Info_f(void)
{
    if (ogg_is_active()) {
        /* av_dump_format needs exclusive access to the decoder. Wait for
         * lookahead to finish without discarding any queued audio. */
        if (ogg.backend == OGG_BACKEND_FFMPEG && ogg_async_job_active) {
            Jobs_WaitList(ogg_async_handle);
            ogg_async_job_active = false;
        }
        Com_Printf("Now playing: %s%s%s%s%s\n",
                   ogg.display_title[0] ? ogg.display_title : "(unknown)",
                   ogg.display_format[0] ? " [" : "",
                   ogg.display_format,
                   ogg.display_format[0] ? "]" : "",
                   ogg_paused ? " (paused)" : "");
        if (ogg.backend == OGG_BACKEND_FFMPEG && ogg.fmt_ctx) {
            av_dump_format(ogg.fmt_ctx, 0, ogg.fmt_ctx->url, 0);
        } else if (ogg.backend == OGG_BACKEND_MIDI && ogg.midi_synth) {
            Com_Printf("  MIDI synth: %d Hz, duration %.1fs\n",
                       S_MidiSynth_GetSampleRate(ogg.midi_synth),
                       S_MidiSynth_GetDurationSec(ogg.midi_synth));
        } else if (ogg.backend == OGG_BACKEND_SOF_ADP) {
            Com_Printf("  SoF DMS ADP stream: %d Hz, track_vol %.2f\n",
                       ogg.sof_left.rate, ogg.track_volume);
        }
    } else {
        Com_Printf("Playback stopped.\n");
    }
}

static void OGG_List_f(void)
{
    ogg_ensure_tracks_loaded();
    if (!trackcount || !tracklist) {
        Com_Printf("No music tracks found.\n");
        return;
    }

    Com_Printf("Available music tracks (%d):\n", trackcount);
    for (int i = 0; i < trackcount; i++) {
        bool is_active = ogg.current_path[0] && !Q_stricmp(ogg.current_path, tracklist[i]);
        char title[128];
        S_FormatMusicDisplayTitle(NULL, NULL, tracklist[i], title, sizeof(title));
        const char *ext = COM_FileExtension(tracklist[i]);
        Com_Printf("  %c [%2d] %s (%s)\n",
                   is_active ? '*' : ' ', i + 1, title,
                   (ext && ext[0] == '.') ? ext + 1 : "audio");
    }
}

static void OGG_Cmd_c(genctx_t *ctx, int argnum)
{
    if (argnum == 1) {
        Prompt_AddMatch(ctx, "info");
        Prompt_AddMatch(ctx, "list");
        Prompt_AddMatch(ctx, "play");
        Prompt_AddMatch(ctx, "stop");
        Prompt_AddMatch(ctx, "next");
        Prompt_AddMatch(ctx, "prev");
        Prompt_AddMatch(ctx, "pause");
        return;
    }

    if (argnum == 2 && !strcmp(ctx->argv[ctx->argnum - 1], "play")) {
        ogg_ensure_tracks_loaded();
        ctx->ignorecase = true;
        for (int i = 0; i < trackcount; i++)
            Prompt_AddMatch(ctx, *HashMap_GetKey(const char *, trackmap, i));
    }
}

static void OGG_StepTrack(int delta)
{
    if (!s_started) {
        Com_Printf("Sound system not started.\n");
        return;
    }

    if (cls.state == ca_cinematic) {
        Com_Printf("Can't play music in cinematic mode.\n");
        return;
    }

    ogg_ensure_tracks_loaded();
    if (trackcount <= 0 || !tracklist) {
        ogg_manual_play = false;
        ogg.autotrack[0] = 0;
        OGG_Play();
        return;
    }

    int next_idx = ogg.playlist_pos;
    if (next_idx < 0 || next_idx >= trackcount) {
        next_idx = (delta >= 0) ? 0 : (trackcount - 1);
    } else {
        next_idx = (next_idx + delta + trackcount) % trackcount;
    }

    OGG_Stop();
    for (int tries = 0; tries < trackcount; tries++) {
        int idx = (next_idx + tries * (delta >= 0 ? 1 : -1) + trackcount) % trackcount;
        if (ogg_play(tracklist[idx])) {
            ogg.playlist_pos = idx;
            ogg.loops_remaining = -1;
            ogg_manual_play = true;
            ogg_paused = false;
            Com_Printf("Now playing: %s%s%s%s\n",
                       ogg.display_title,
                       ogg.display_format[0] ? " [" : "",
                       ogg.display_format,
                       ogg.display_format[0] ? "]" : "");
            return;
        }
    }
}

static void OGG_Next_f(void)
{
    OGG_StepTrack(1);
}

static void OGG_Prev_f(void)
{
    OGG_StepTrack(-1);
}

static void OGG_Pause_f(void)
{
    if (!ogg_is_active() && !ogg_open_job_active) {
        Com_Printf("Playback stopped.\n");
        return;
    }

    bool pause = (Cmd_Argc() > 2) ? (Q_atoi(Cmd_Argv(2)) != 0) : !ogg_paused;
    OGG_SetPaused(pause);
    ogg.toast_start_ms = Sys_Milliseconds();
}

static void OGG_Cmd_f(void)
{
    const char *cmd = Cmd_Argv(1);

    if (!strcmp(cmd, "info"))
        OGG_Info_f();
    else if (!strcmp(cmd, "list"))
        OGG_List_f();
    else if (!strcmp(cmd, "play"))
        OGG_Play_f();
    else if (!strcmp(cmd, "stop"))
        OGG_Stop();
    else if (!strcmp(cmd, "next"))
        OGG_Next_f();
    else if (!strcmp(cmd, "prev") || !strcmp(cmd, "previous"))
        OGG_Prev_f();
    else if (!strcmp(cmd, "pause") || !strcmp(cmd, "toggle"))
        OGG_Pause_f();
    else
        Com_Printf("Usage: %s <info|list|play|stop|next|prev|pause>\n", Cmd_Argv(0));
}

/* Universal compatibility 'cd' command for Q2-lineage scripts, mods, and players. */
static void OGG_CD_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: cd <play|loop|stop|pause|resume|on|off|info|reset> [track]\n");
        return;
    }
    const char *sub = Cmd_Argv(1);
    if (!Q_stricmp(sub, "on")) {
        Cvar_SetInteger(ogg_enable, 1, FROM_CONSOLE);
    } else if (!Q_stricmp(sub, "off")) {
        Cvar_SetInteger(ogg_enable, 0, FROM_CONSOLE);
    } else if (!Q_stricmp(sub, "stop")) {
        OGG_Stop();
    } else if (!Q_stricmp(sub, "pause")) {
        OGG_SetPaused(true);
    } else if (!Q_stricmp(sub, "resume")) {
        OGG_SetPaused(false);
    } else if (!Q_stricmp(sub, "info")) {
        OGG_Info_f();
    } else if (!Q_stricmp(sub, "reset")) {
        OGG_Restart();
    } else if (!Q_stricmp(sub, "loop") && Cmd_Argc() >= 3) {
        OGG_PlayTrackByName(Cmd_Argv(2), true);
    } else if (!Q_stricmp(sub, "play") && Cmd_Argc() >= 3) {
        OGG_PlayTrackByName(Cmd_Argv(2), false);
    }
}

static void OGG_Music_f(void)
{
    if (Cmd_Argc() < 2) {
        Com_Printf("Usage: music <trackname|number|stop|pause|resume>\n");
        return;
    }
    const char *arg = Cmd_Argv(1);
    if (!Q_stricmp(arg, "stop") || !Q_stricmp(arg, "off") || !strcmp(arg, "0")) {
        OGG_Stop();
        return;
    }
    if (!Q_stricmp(arg, "pause")) {
        OGG_SetPaused(true);
        return;
    }
    if (!Q_stricmp(arg, "resume")) {
        OGG_SetPaused(false);
        return;
    }
    OGG_PlayTrackByName(arg, true);
}

static void OGG_MusicStop_f(void)   { OGG_Stop(); }
static void OGG_MusicPause_f(void)  { OGG_SetPaused(true); }
static void OGG_MusicResume_f(void) { OGG_SetPaused(false); }

bool OGG_GetNowPlaying(char *out_title, size_t title_size,
                       char *out_format, size_t format_size,
                       bool *out_paused, float *out_toast_alpha)
{
    if (out_title && title_size > 0)
        out_title[0] = '\0';
    if (out_format && format_size > 0)
        out_format[0] = '\0';
    if (out_paused)
        *out_paused = false;
    if (out_toast_alpha)
        *out_toast_alpha = 0.0f;

    if (!ogg_is_active() || !ogg.display_title[0])
        return false;

    if (out_title && title_size > 0)
        Q_strlcpy(out_title, ogg.display_title, title_size);
    if (out_format && format_size > 0)
        Q_strlcpy(out_format, ogg.display_format, format_size);
    if (out_paused)
        *out_paused = ogg_paused || !s_active;
    if (out_toast_alpha) {
        int mode = ogg_showtrack ? ogg_showtrack->integer : 1;
        *out_toast_alpha = S_ComputeToastAlpha(mode, Sys_Milliseconds(), ogg.toast_start_ms, 4500ULL);
    }

    return true;
}

static void ogg_enable_changed(cvar_t *self)
{
    if (!ogg_syncing_cvars) {
        ogg_syncing_cvars = true;
        if (cd_nocd)
            Cvar_SetInteger(cd_nocd, self->integer ? 0 : 1, FROM_CODE);
        if (s_musicenabled)
            Cvar_SetInteger(s_musicenabled, self->integer ? 1 : 0, FROM_CODE);
        if (cl_ogg_music)
            Cvar_SetInteger(cl_ogg_music, self->integer ? 1 : 0, FROM_CODE);
        ogg_syncing_cvars = false;
    }

    if (cls.state == ca_cinematic || ogg_manual_play)
        return;

    // pause/resume if already playing
    if (ogg_is_active() || ogg_open_job_active) {
        OGG_SetPaused(!self->integer);
        return;
    }

    if (self->integer) {
        if (!ogg_tracks_loaded) {
            OGG_LoadTrackList();
            ogg_tracks_loaded = true;
        }
        OGG_Play();
    } else {
        OGG_Stop();
    }
}

static void ogg_volume_changed(cvar_t *self)
{
    float v = Cvar_ClampValue(self, 0, 1);

    if (ogg_is_active() && cls.state != ca_cinematic)
        S_SetRawVolume(ogg_effective_volume());

    if (!ogg_syncing_cvars) {
        ogg_syncing_cvars = true;
        if (s_musicvolume)
            Cvar_SetValue(s_musicvolume, v, FROM_CODE);
        if (cl_ogg_volume)
            Cvar_SetValue(cl_ogg_volume, v, FROM_CODE);
        cvar_t *bgm = Cvar_FindVar("bgmvolume");
        if (bgm)
            Cvar_SetValue(bgm, v, FROM_CODE);
        ogg_syncing_cvars = false;
    }
}

void OGG_SyncVolumeFromLegacy(float value)
{
    if (!ogg_volume || ogg_syncing_cvars)
        return;
    float v = Q_clipf(value, 0.0f, 1.0f);
    ogg_syncing_cvars = true;
    Cvar_SetValue(ogg_volume, v, FROM_CODE);
    if (ogg_is_active() && cls.state != ca_cinematic)
        S_SetRawVolume(ogg_effective_volume());
    ogg_syncing_cvars = false;
}

static void legacy_cd_nocd_changed(cvar_t *self)
{
    if (ogg_syncing_cvars || !ogg_enable)
        return;
    ogg_syncing_cvars = true;
    Cvar_SetInteger(ogg_enable, self->integer ? 0 : 1, FROM_CODE);
    ogg_syncing_cvars = false;
    ogg_enable_changed(ogg_enable);
}

static void legacy_music_enabled_changed(cvar_t *self)
{
    if (ogg_syncing_cvars || !ogg_enable)
        return;
    ogg_syncing_cvars = true;
    Cvar_SetInteger(ogg_enable, self->integer ? 1 : 0, FROM_CODE);
    ogg_syncing_cvars = false;
    ogg_enable_changed(ogg_enable);
}

static void legacy_music_volume_changed(cvar_t *self)
{
    if (ogg_syncing_cvars || !ogg_volume)
        return;
    float v = Cvar_ClampValue(self, 0, 1);
    OGG_SyncVolumeFromLegacy(v);
}

static void ogg_menu_track_changed(cvar_t *self)
{
    (void)self;
    if (cls.state < ca_connected)
        OGG_Play();
}

static void ogg_remap_tracks_changed(cvar_t *self)
{
    (void)self;
    if (cls.state >= ca_connected)
        OGG_Play();
}

static void OGG_VolumeStep(cvar_t *var, const char *label, float delta)
{
    if (!var)
        return;
    float next = Q_clipf(var->value + delta, 0.0f, 1.0f);
    /* Avoid floating-point drift like 0.30000001 */
    next = floorf(next * 10.0f + 0.5f) * 0.1f;
    Cvar_SetValue(var, next, FROM_CONSOLE);
    if (var->value > 0.0f)
        Com_Printf("%s: %i%%\n", label, (int)Q_rint(var->value * 100.0f));
    else
        Com_Printf("%s: muted\n", label);
}

static void OGG_VolumeLower_f(void)      { OGG_VolumeStep(s_volume, "Volume", -0.1f); }
static void OGG_VolumeRaise_f(void)      { OGG_VolumeStep(s_volume, "Volume", +0.1f); }
static void OGG_MusicVolumeLower_f(void) { OGG_VolumeStep(ogg_volume, "Music Volume", -0.1f); }
static void OGG_MusicVolumeRaise_f(void) { OGG_VolumeStep(ogg_volume, "Music Volume", +0.1f); }

static const cmdreg_t c_ogg[] = {
    { "ogg", OGG_Cmd_f, OGG_Cmd_c },
    { "cd", OGG_CD_f },
    { "music", OGG_Music_f },
    { "music_stop", OGG_MusicStop_f },
    { "music_pause", OGG_MusicPause_f },
    { "music_resume", OGG_MusicResume_f },
    { "volume_lower", OGG_VolumeLower_f },
    { "volume_raise", OGG_VolumeRaise_f },
    { "musicvolume_lower", OGG_MusicVolumeLower_f },
    { "musicvolume_raise", OGG_MusicVolumeRaise_f },
    { NULL }
};

void OGG_Init(void)
{
    ogg_enable = Cvar_Get("ogg_enable", "1", CVAR_ARCHIVE);
    ogg_enable->changed = ogg_enable_changed;
    ogg_volume = Cvar_Get("ogg_volume", "1", CVAR_ARCHIVE);
    ogg_volume->changed = ogg_volume_changed;
    ogg_shuffle = Cvar_Get("ogg_shuffle", "0", CVAR_ARCHIVE);
    ogg_menu_track = Cvar_Get("ogg_menu_track", "77", CVAR_ARCHIVE);
    ogg_menu_track->changed = ogg_menu_track_changed;
    ogg_remap_tracks = Cvar_Get("ogg_remap_tracks", "1", CVAR_ARCHIVE);
    ogg_remap_tracks->changed = ogg_remap_tracks_changed;
    ogg_loop_count = Cvar_Get("ogg_loop_count", "0", CVAR_ARCHIVE);
    ogg_ambient_track = Cvar_Get("ogg_ambient_track", "", CVAR_ARCHIVE);
    ogg_ignoretrack0 = Cvar_Get("ogg_ignoretrack0", "0", CVAR_ARCHIVE);
    ogg_showtrack = Cvar_Get("ogg_showtrack", "1", CVAR_ARCHIVE);
    s_asyncStreamDecode = Cvar_Get("s_asyncStreamDecode", "1", CVAR_ARCHIVE);
    s_musicFadeMs = Cvar_Get("s_musicFadeMs", "250", CVAR_ARCHIVE);
    ogg_fade_gain = 1.0f;
    ogg_fade_target = 1.0f;
    ogg_fade_pause_on_zero = false;
    ogg_last_applied_vol = -1.0f;

    /* Bridge legacy game-specific music cvars without clobbering user ogg_* config
     * or baking modified user values into the legacy cvar's default_string. */
    cd_nocd = Cvar_Get("cd_nocd", "0", 0);
    if ((cd_nocd->flags & CVAR_MODIFIED) && cd_nocd->integer && !(ogg_enable->flags & CVAR_MODIFIED)) {
        Cvar_SetInteger(ogg_enable, 0, FROM_CODE);
    } else {
        Cvar_SetInteger(cd_nocd, ogg_enable->integer ? 0 : 1, FROM_CODE);
    }
    cd_nocd->changed = legacy_cd_nocd_changed;

    if (Com_GameIsSoF()) {
        s_musicvolume = Cvar_Get("s_musicvolume", "1.00", CVAR_ARCHIVE);
        if ((s_musicvolume->flags & CVAR_MODIFIED) && !(ogg_volume->flags & CVAR_MODIFIED))
            OGG_SyncVolumeFromLegacy(s_musicvolume->value);
        else
            Cvar_SetByVar(s_musicvolume, va("%.2f", ogg_volume->value), FROM_CODE);
        s_musicvolume->changed = legacy_music_volume_changed;

        s_musicenabled = Cvar_Get("s_musicenabled", "1", CVAR_ARCHIVE);
        if ((s_musicenabled->flags & CVAR_MODIFIED) && !(ogg_enable->flags & CVAR_MODIFIED))
            Cvar_SetInteger(ogg_enable, s_musicenabled->integer ? 1 : 0, FROM_CODE);
        else
            Cvar_SetInteger(s_musicenabled, ogg_enable->integer ? 1 : 0, FROM_CODE);
        s_musicenabled->changed = legacy_music_enabled_changed;
    }

    if (Com_GameIsKMQ2()) {
        cl_ogg_music = Cvar_Get("cl_ogg_music", "1", 0);
        if ((cl_ogg_music->flags & CVAR_MODIFIED) && !(ogg_enable->flags & CVAR_MODIFIED))
            Cvar_SetInteger(ogg_enable, cl_ogg_music->integer ? 1 : 0, FROM_CODE);
        else
            Cvar_SetInteger(cl_ogg_music, ogg_enable->integer ? 1 : 0, FROM_CODE);
        cl_ogg_music->changed = legacy_music_enabled_changed;

        cl_ogg_volume = Cvar_Get("cl_ogg_volume", "1.00", 0);
        if ((cl_ogg_volume->flags & CVAR_MODIFIED) && !(ogg_volume->flags & CVAR_MODIFIED))
            OGG_SyncVolumeFromLegacy(cl_ogg_volume->value);
        else
            Cvar_SetByVar(cl_ogg_volume, va("%.2f", ogg_volume->value), FROM_CODE);
        cl_ogg_volume->changed = legacy_music_volume_changed;
    }

    Cmd_Register(c_ogg);

    /* Defer FFmpeg probing, decoder allocation, and recursive music directory
     * enumeration until music playback or track browsing is actually requested. */
    ogg_formats_inited = false;
    ogg_tracks_loaded = false;
    ogg.track_volume = 1.0f;
}

void OGG_Shutdown(void)
{
    ogg_stop_internal(true, true);

    if (ogg_enable) ogg_enable->changed = NULL;
    if (ogg_volume) ogg_volume->changed = NULL;
    if (ogg_menu_track) ogg_menu_track->changed = NULL;
    if (ogg_remap_tracks) ogg_remap_tracks->changed = NULL;
    Cmd_Deregister(c_ogg);

    S_AsyncStream_Destroy(ogg_async_ring);
    ogg_async_ring = NULL;

    av_packet_free(&ogg_pkt);
    av_frame_free(&ogg_frame_in);
    av_frame_free(&ogg_frame_out);
    swr_free(&ogg_swr_ctx);

    if (cd_nocd) cd_nocd->changed = NULL;
    if (s_musicvolume) s_musicvolume->changed = NULL;
    if (s_musicenabled) s_musicenabled->changed = NULL;
    if (cl_ogg_music) cl_ogg_music->changed = NULL;
    if (cl_ogg_volume) cl_ogg_volume->changed = NULL;
    cd_nocd = s_musicvolume = s_musicenabled = cl_ogg_music = cl_ogg_volume = NULL;
    ogg_swr_draining = false;
    ogg_swr_draining_reconfig = false;
    ogg_manual_play = false;
    ogg_paused = false;

    free_track_list();
    ogg_tracks_loaded = false;
    ogg_formats_inited = false;
}
