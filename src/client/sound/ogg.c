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

#include "sound.h"
#include "qal_hotplug.h"
#include "stream_async.h"
#include "format/sin.h"
#include "common/hash_map.h"
#include "common/game_profile.h"
#include "common/jobs.h"

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>

typedef struct {
    byte                *data;
    int64_t             size;
    int64_t             pos;
} ogg_vfs_io_t;

typedef struct {
    AVFormatContext     *fmt_ctx;
    AVIOContext         *avio_ctx;
    ogg_vfs_io_t        *vfs_io;
    AVCodecContext      *dec_ctx;
    int                 stream_index;
    int64_t             loop_start_sample;
    int64_t             loop_end_sample;
    int64_t             decoded_samples;
    char                autotrack[MAX_QPATH];
    char                pending_loop_vfs[MAX_QPATH];
    char                current_path[MAX_OSPATH];
    char                display_title[128];
    char                display_format[16];
    uint64_t            toast_start_ms;
    int                 playlist_pos;
    int                 loops_remaining;
    bool                playing_ambient;
} ogg_state_t;

static ogg_state_t          ogg;

static AVPacket             *ogg_pkt;
static AVFrame              *ogg_frame_in;
static AVFrame              *ogg_frame_out;
static struct SwrContext    *ogg_swr_ctx;
static bool                 ogg_swr_draining;
static bool                 ogg_manual_play;
static bool                 ogg_paused;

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
static uint32_t               ogg_async_job_gen;
static int                    ogg_async_target_rate;
static bool                   ogg_async_target_float;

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

static void ogg_async_cancel_and_wait(void)
{
    if (ogg_async_job_active) {
        Jobs_CancelTokenRequest(&ogg_async_cancel);
        Jobs_WaitList(ogg_async_handle);
        ogg_async_job_active = false;
    }
    if (ogg_async_ring) {
        S_AsyncStream_Reset(ogg_async_ring);
    }
}

static bool ogg_use_async_decode(void);
static void ogg_async_kick(void);

static float ogg_effective_volume(void)
{
    float base = ogg_volume ? Q_clipf(ogg_volume->value, 0.0f, 1.0f) : 1.0f;
    return base * Q_clipf(ogg_fade_gain, 0.0f, 1.0f) * S_GetDialogueDuckGain();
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

size_t OGG_GetStreamRingBytes(void)
{
    return ogg_async_ring ? S_AsyncStream_AllocatedBytes(ogg_async_ring) : 0;
}

static hash_map_t   *trackmap;
static const char   **tracklist;
static int          trackcount;
static int          trackindex;

static char     extensions[MAX_QPATH];

static const avformat_t formats[] = {
    { ".flac", "flac", AV_CODEC_ID_FLAC },
    { ".opus", "ogg", AV_CODEC_ID_OPUS },
    { ".ogg", "ogg", AV_CODEC_ID_VORBIS },
    { ".mp3", "mp3", AV_CODEC_ID_MP3 },
    { ".wav", "wav", AV_CODEC_ID_NONE }
};

static void init_formats(void)
{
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

    Com_DPrintf("Supported music formats: %s\n", extensions);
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

    avcodec_free_context(&ogg.dec_ctx);
    avformat_close_input(&ogg.fmt_ctx);
    if (ogg.avio_ctx) {
        av_freep(&ogg.avio_ctx->buffer);
        avio_context_free(&ogg.avio_ctx);
    }
    ogg_vfs_io_free(&ogg.vfs_io);

    memset(&ogg, 0, sizeof(ogg));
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

    S_FormatMusicDisplayTitle(artist, title, label, ogg.display_title, sizeof(ogg.display_title));

    const char *ext = COM_FileExtension(label);
    if (ext && ext[0] == '.' && ext[1]) {
        size_t i = 0;
        for (const char *p = ext + 1; *p && i + 1 < sizeof(ogg.display_format); p++)
            ogg.display_format[i++] = (char)Q_toupper((unsigned char)*p);
        ogg.display_format[i] = '\0';
    } else {
        ogg.display_format[0] = '\0';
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

    ogg.fmt_ctx = req->fmt_ctx;       req->fmt_ctx = NULL;
    ogg.avio_ctx = req->avio_ctx;     req->avio_ctx = NULL;
    ogg.vfs_io = req->vfs_io;         req->vfs_io = NULL;
    ogg.dec_ctx = req->dec_ctx;       req->dec_ctx = NULL;
    ogg.stream_index = req->stream_index;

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

    ogg_capture_loop_tags();
    ogg_capture_now_playing(label);
    ogg_begin_fade_in();
    Com_DPrintf("Playing %s (%s)\n", label, ogg.display_title);
    ogg_async_kick();
    return true;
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

    avf = find_format(COM_FileExtension(vfs_path));
    if (!avf)
        return false;

    fmt = av_find_input_format(avf->fmt);
    if (!fmt)
        return false;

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
    if (ogg_use_async_decode()) {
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
    return false;
}

static bool ogg_play_blendo_track(const char *name)
{
    char base[MAX_QPATH];
    char intro_path[MAX_QPATH];
    char main_path[MAX_QPATH];

    if (!name || !name[0])
        return false;

    if (COM_IsUint(name)) {
        int track = Q_atoi(name);
        if (track <= 0)
            return false;
        if (Q_snprintf(main_path, sizeof(main_path), "music/track%02d.ogg", track) < sizeof(main_path) &&
            FS_FileExists(main_path))
            return ogg_play_vfs(main_path);
        if (Q_snprintf(main_path, sizeof(main_path), "music/%02d.ogg", track) < sizeof(main_path) &&
            FS_FileExists(main_path))
            return ogg_play_vfs(main_path);
        return false;
    }

    if (FS_NormalizePathBuffer(base, name, sizeof(base)) >= sizeof(base))
        return false;
    char *ext = COM_FileExtension(base);
    if (find_format(ext))
        *ext = '\0';

    if (Q_snprintf(main_path, sizeof(main_path), "music/%s.ogg", base) >= sizeof(main_path))
        return false;
    if (Q_snprintf(intro_path, sizeof(intro_path), "music/%s_intro.ogg", base) < sizeof(intro_path) &&
        FS_FileExists(intro_path)) {
        if (ogg_play_vfs(intro_path)) {
            if (FS_FileExists(main_path)) {
                Q_strlcpy(ogg.pending_loop_vfs, main_path, sizeof(ogg.pending_loop_vfs));
                ogg.loops_remaining = 1;
            }
            return true;
        }
    }

    if (FS_FileExists(main_path))
        return ogg_play_vfs(main_path);

    return false;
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
    if (ogg_use_async_decode()) {
        return ogg_dispatch_async_open(path, avf->fmt, NULL);
    }

    ret = avformat_open_input(&ogg.fmt_ctx, path, fmt, NULL);
    if (ret < 0) {
        Com_EPrintf("Couldn't open %s: %s\n", path, av_err2str(ret));
        return false;
    }

    if (!ogg_open_decoder_from_fmt_ctx(path)) {
        avformat_close_input(&ogg.fmt_ctx);
        return false;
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

static int remap_track(int track)
{
    if (ogg_remap_tracks->integer && track >= 2 && track <= 11) {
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
    const char **path = HashMap_Lookup(const char *, trackmap, &name);
    return path ? *path : NULL;
}

static const char *lookup_track_path(const char *name)
{
    if (!trackcount)
        return NULL;

    if (COM_IsUint(name)) {
        int raw_track = Q_atoi(name);
        // On classic Quake II CDs, track 1 is the CD-ROM data track (silence).
        // Some expansion maps (e.g. Zaero zdm6) set worldspawn "sounds" "1".
        if (raw_track <= 0 || (raw_track == 1 && Com_GameIsQ2()))
            return NULL;
        int track = remap_track(raw_track);
        if (track <= 0)
            return NULL;
        const char *path = lookup_track(va("track%02d", track));
        if (!path)
            path = lookup_track(va("%02d", track));
        return path;
    } else {
        char normalized[MAX_OSPATH];
        if (FS_NormalizePathBuffer(normalized, name, sizeof(normalized)) >= sizeof(normalized))
            return NULL;
        // strip extension and lookup first possible format
        char *ext = COM_FileExtension(normalized);
        if (find_format(ext))
            *ext = 0;
        return lookup_track(normalized);
    }
}

static bool ogg_play_q1_vfs(const char *name);

void OGG_Play(void)
{
    const char *s, *path;
    bool force = cls.state < ca_connected;

    if (!s_started || cls.state == ca_cinematic || ogg_manual_play || Com_GameUsesQ1Runtime() || Com_GameIsUfoAI())
        return;

    if (cls.state >= ca_connected) {
        s = cl.configstrings[CS_CDTRACK];
    } else {
        s = ogg_menu_track->string;
        const fntech2_game_profile_t *prof = Com_ActiveGameProfile();
        if (prof && !Q_stricmp(prof->key, "tfol") && (!s[0] || !strcmp(s, "77"))) {
            if (FS_FileExists("music/barsong.ogg") || FS_FileExists("music/barsong_intro.ogg"))
                s = "barsong";
        }
    }

    if (!*s || !strcmp(s, "0")) {
        if (!force && ogg_ignoretrack0 && ogg_ignoretrack0->integer) {
            if (ogg.fmt_ctx || ogg_open_job_active)
                return;
            if (!ogg_enable->integer || !ogg_shuffle->integer || !trackcount)
                return;
        } else {
            OGG_Stop();
            return;
        }
    }

    // don't restart the same track
    if (*s && strcmp(s, "0") && !Q_stricmp(ogg.autotrack, s))
        return;

    // drop samples if server is changing tracks
    if (ogg.fmt_ctx || ogg_open_job_active)
        OGG_Stop();

    // don't start new track if auto playback disabled
    if (!ogg_enable->integer)
        return;

    Q_strlcpy(ogg.autotrack, s, sizeof(ogg.autotrack));
    ogg.loops_remaining = -1;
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

    if (!force && ogg_shuffle->integer && trackcount) {
        for (int i = 0; i < trackcount; i++) {
            if (trackindex == 0)
                shuffle();
            path = tracklist[trackindex];
            trackindex = (trackindex + 1) % trackcount;
            if (ogg_play(path))
                break;
        }
    } else {
        path = lookup_track_path(s);
        if (path) {
            ogg_play(path);
        } else if (Com_GameIsBlendo() && ogg_play_blendo_track(s)) {
            /* opened directly from .pk3 archive */
        } else if (Com_GameIsSiN() && ogg_play_q1_vfs(s)) {
            /* opened directly from .sin archive / .mus script */
        } else if (Com_GameIsDaikatana() && ogg_play_q1_vfs(s)) {
            /* opened directly from Daikatana music/ or VFS archive */
        } else if (Com_GameIsAnachronox() && ogg_play_q1_vfs(s)) {
            /* opened directly from Anachronox music/ or VFS */
        } else if (Com_GameUsesQ1Runtime() && ogg_play_q1_vfs(s)) {
            /* opened directly from Q1/Q1RE/Hexen II music/ or shareware VFS (#126) */
        } else {
            Com_DPrintf("No such track: %s\n", s);
        }
    }

    if (s_api)
        s_api->drop_raw_samples();
}

static bool ogg_play_q1_vfs(const char *name)
{
    static const char *const exts[] = { ".ogg", ".opus", ".flac", ".mp3", ".wav" };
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
        sin_music_script_t mus;
        if (Sin_LoadMusicScript(base, &mus)) {
            static const int mood_order[] = { 1, 2, 4, 3, 7, 5, 6 };
            for (size_t m = 0; m < q_countof(mood_order); m++) {
                const sin_music_track_t *tr = &mus.moods[mood_order[m]];
                if (!tr->path[0])
                    continue;
                if (FS_FileExists(tr->path))
                    return ogg_play_vfs(tr->path);
                if (Q_snprintf(path, sizeof(path), "sound/%s", tr->path) < sizeof(path) &&
                    FS_FileExists(path))
                    return ogg_play_vfs(path);
            }
        }
        if (Q_stricmp(COM_FileExtension(base), ".mus") != 0 &&
            Q_snprintf(path, sizeof(path), "sound/%s", base) < sizeof(path) &&
            FS_FileExists(path)) {
            return ogg_play_vfs(path);
        }
    }

    if (Q_stricmp(COM_FileExtension(base), ".mus") != 0 && FS_FileExists(base))
        return ogg_play_vfs(base);

    char *ext = COM_FileExtension(base);
    if (find_format(ext))
        *ext = '\0';

    for (size_t e = 0; e < q_countof(exts); e++) {
        if (Q_snprintf(path, sizeof(path), "music/%s%s", base, exts[e]) < sizeof(path) &&
            FS_FileExists(path)) {
            return ogg_play_vfs(path);
        }
        if (Q_snprintf(path, sizeof(path), "sound/cdtracks/%s%s", base, exts[e]) < sizeof(path) &&
            FS_FileExists(path)) {
            return ogg_play_vfs(path);
        }
    }
    return false;
}

bool OGG_PlayTrackByName(const char *track_name, bool loop)
{
    if (!s_started || !ogg_enable || !ogg_enable->integer)
        return false;

    if (!track_name || !track_name[0] || !strcmp(track_name, "0")) {
        if (ogg_ignoretrack0 && ogg_ignoretrack0->integer && (ogg.fmt_ctx || ogg_open_job_active))
            return true;
        OGG_Stop();
        return false;
    }

    if (!Q_stricmp(ogg.autotrack, track_name) && (ogg.fmt_ctx || ogg_open_job_active))
        return true;

    if (ogg.fmt_ctx || ogg_open_job_active)
        OGG_Stop();

    Q_strlcpy(ogg.autotrack, track_name, sizeof(ogg.autotrack));
    ogg.loops_remaining = loop ? -1 : 1;
    ogg.playing_ambient = false;
    ogg_manual_play = !loop;
    ogg_paused = false;

    const char *path = lookup_track_path(track_name);
    bool ok = path ? ogg_play(path) : ogg_play_q1_vfs(track_name);
    if (!ok) {
        ogg.autotrack[0] = '\0';
        ogg_manual_play = false;
        Com_DPrintf("OGG_PlayTrackByName: track '%s' not found\n", track_name);
        return false;
    }

    if (s_api)
        s_api->drop_raw_samples();
    Com_DPrintf("OGG_PlayTrackByName: playing '%s' (loop=%d)\n", track_name, loop ? 1 : 0);
    return true;
}

void OGG_SetPaused(bool paused)
{
    if (!ogg.dec_ctx && !ogg_open_job_active)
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

void OGG_Stop(void)
{
    Com_DPrintf("Stopping music playback\n");
    ogg_close();

    av_frame_unref(ogg_frame_in);
    av_frame_unref(ogg_frame_out);
    if (ogg_swr_ctx)
        swr_close(ogg_swr_ctx);

    ogg_swr_draining = false;
    ogg_manual_play = false;
    ogg_paused = false;

    if (s_api)
        s_api->drop_raw_samples();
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

static int decode_frame(void)
{
    AVCodecContext *dec = ogg.dec_ctx;
    AVPacket *pkt = ogg_pkt;

    while (1) {
        int ret = avcodec_receive_frame(dec, ogg_frame_in);
        if (ret != AVERROR(EAGAIN)) {
            if (ret >= 0 && ogg_frame_in->nb_samples > 0) {
                ogg.decoded_samples += ogg_frame_in->nb_samples;
                /* Honor Vorbis/Opus LOOPEND/LOOPLENGTH tags seamlessly during looping playback. */
                if (ogg.loop_end_sample > 0 && ogg.decoded_samples >= ogg.loop_end_sample &&
                    !ogg_manual_play && ogg_enable && ogg_enable->integer &&
                    (!ogg_shuffle || !ogg_shuffle->integer)) {
                    return AVERROR_EOF;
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

static bool ogg_rewind(void)
{
    if (ogg_manual_play || !ogg_enable->integer || ogg_shuffle->integer)
        return false;

    if (ogg.loops_remaining > 0) {
        ogg.loops_remaining--;
        if (ogg.loops_remaining == 0)
            return false;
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
    if (ret < 0)
        return false;

    avcodec_flush_buffers(ogg.dec_ctx);
    ogg.decoded_samples = (ogg.loop_start_sample > 0) ? ogg.loop_start_sample : 0;
    ret = decode_frame();
    if (ret < 0)
        return false;

    Com_DPrintf("Rewind successful (target sample %" PRId64 ")\n", ogg.decoded_samples);
    return true;
}

static bool decode_next_frame(void)
{
    if (!ogg.dec_ctx)
        return false;

    int ret = decode_frame();
    if (ret >= 0)
        return true;

    if (ret == AVERROR_EOF)
        Com_DPrintf("%s decoding audio\n", av_err2str(ret));
    else
        Com_EPrintf("Error decoding audio: %s\n", av_err2str(ret));

    // Blendo Games: after playing <track>_intro.ogg once, seamlessly loop <track>.ogg
    if (ogg.pending_loop_vfs[0]) {
        char saved_autotrack[MAX_QPATH];
        char loop_path[MAX_QPATH];
        Q_strlcpy(saved_autotrack, ogg.autotrack, sizeof(saved_autotrack));
        Q_strlcpy(loop_path, ogg.pending_loop_vfs, sizeof(loop_path));
        ogg_close();
        Q_strlcpy(ogg.autotrack, saved_autotrack, sizeof(ogg.autotrack));
        ogg.loops_remaining = -1;
        if (ogg_play_vfs(loop_path))
            return decode_frame() >= 0;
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
                return decode_frame() >= 0;
        }
        return false;
    }

    // play next file
    ogg_close();
    OGG_Play();

    return ogg.dec_ctx && decode_frame() >= 0;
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
    out->nb_samples = need;

drain:
    if (ogg_swr_draining) {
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

    // now output what we have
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

static void ogg_async_worker_fn(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    (void)user;
    (void)item_index;
    if (!ogg_async_ring || !ogg.dec_ctx)
        return;

    const uint32_t gen = ogg_async_job_gen;
    AVFrame *in = ogg_frame_in;
    AVFrame *out = ogg_frame_out;

    while (!(ctx && ctx->cancel && Jobs_CancelTokenIsCancelled(ctx->cancel)) &&
           S_AsyncStream_FreeCount(ogg_async_ring) > 0 &&
           S_AsyncStream_GetGeneration(ogg_async_ring) == gen) {

        int ret = 0;
        int need = OGG_ASYNC_BLOCK_SAMPLES;
        int have = 0;
        out->nb_samples = need;

        if (ogg_swr_draining) {
            ret = swr_convert_frame(ogg_swr_ctx, out, NULL);
            if (ret < 0) {
                S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                return;
            }
            if (out->nb_samples > 0) {
                int w = av_get_bytes_per_sample(out->format);
                int ch = out->ch_layout.nb_channels;
                size_t bytes = (size_t)out->nb_samples * (size_t)w * (size_t)ch;
                S_AsyncStream_Push(ogg_async_ring, gen, out->data[0], bytes,
                                   out->nb_samples, out->sample_rate, w, ch);
                continue;
            }
            ogg_swr_draining = false;
            S_AsyncStream_SetEof(ogg_async_ring, gen, true, false);
            return;
        }

        if (swr_is_initialized(ogg_swr_ctx)) {
            have = swr_get_out_samples(ogg_swr_ctx, 0);
            if (have < 0) {
                S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                return;
            }
        }

        bool hit_eof = false;
        while (have < need) {
            if (ctx && ctx->cancel && Jobs_CancelTokenIsCancelled(ctx->cancel))
                return;

            ret = decode_frame();
            if (ret < 0) {
                hit_eof = true;
                if (ret != AVERROR_EOF) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                    return;
                }
                if (!swr_is_initialized(ogg_swr_ctx)) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, false);
                    return;
                }
                ogg_swr_draining = true;
                break;
            }

            if (in->ch_layout.order == AV_CHANNEL_ORDER_UNSPEC)
                av_channel_layout_default(&in->ch_layout, in->ch_layout.nb_channels);

            if (!swr_is_initialized(ogg_swr_ctx)) {
                ret = reconfigure_swr_params(ogg_async_target_rate, ogg_async_target_float);
                if (ret < 0) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                    return;
                }
            }

            have = swr_get_out_samples(ogg_swr_ctx, in->nb_samples);
            if (have < 0) {
                S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                return;
            }
            if (have < need) {
                ret = convert_frame(NULL, in);
                if (ret < 0) {
                    S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
                    return;
                }
            }
        }

        if (hit_eof && ogg_swr_draining)
            continue;

        ret = convert_frame(out, in);
        if (ret == AVERROR_INPUT_CHANGED) {
            ogg_swr_draining = true;
            continue;
        }
        if (ret < 0) {
            S_AsyncStream_SetEof(ogg_async_ring, gen, true, true);
            return;
        }

        if (out->nb_samples > 0) {
            int w = av_get_bytes_per_sample(out->format);
            int ch = out->ch_layout.nb_channels;
            size_t bytes = (size_t)out->nb_samples * (size_t)w * (size_t)ch;
            S_AsyncStream_Push(ogg_async_ring, gen, out->data[0], bytes,
                               out->nb_samples, out->sample_rate, w, ch);
        }
    }
}

static bool ogg_use_async_decode(void)
{
    return ogg_async_ring && s_asyncStreamDecode && s_asyncStreamDecode->integer &&
           Jobs_IsThreaded();
}

static void ogg_async_kick(void)
{
    if (!ogg_use_async_decode() || !ogg.dec_ctx || ogg_async_job_active)
        return;

    bool eof = false, err = false;
    S_AsyncStream_GetStatus(ogg_async_ring, &eof, &err);
    if (eof || err || S_AsyncStream_FreeCount(ogg_async_ring) == 0)
        return;

    ogg_async_job_gen = S_AsyncStream_GetGeneration(ogg_async_ring);
    ogg_async_target_rate = S_GetSampleRate();
    ogg_async_target_float = s_supports_float;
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
    if (Jobs_SubmitList(&desc, &ogg_async_handle) == JOB_SUBMIT_OK) {
        ogg_async_job_active = true;
    }
}

static bool ogg_handle_track_eof_main_thread(void)
{
    /* Called strictly on main thread when worker hit EOF and ring drained. */
    if (!ogg.dec_ctx)
        return false;

    if (ogg.pending_loop_vfs[0]) {
        char saved_autotrack[MAX_QPATH];
        char loop_path[MAX_QPATH];
        Q_strlcpy(saved_autotrack, ogg.autotrack, sizeof(saved_autotrack));
        Q_strlcpy(loop_path, ogg.pending_loop_vfs, sizeof(loop_path));
        ogg_close();
        Q_strlcpy(ogg.autotrack, saved_autotrack, sizeof(ogg.autotrack));
        ogg.loops_remaining = -1;
        return ogg_play_vfs(loop_path);
    }

    if (ogg_rewind()) {
        /* ogg_rewind decoded one frame into ogg_frame_in; flush via swr on next fill */
        S_AsyncStream_Reset(ogg_async_ring);
        if (ogg_frame_in->nb_samples > 0 && swr_is_initialized(ogg_swr_ctx)) {
            convert_frame(NULL, ogg_frame_in);
        }
        ogg_async_kick();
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
    return ogg.dec_ctx != NULL;
}

void OGG_Update(void)
{
    if (!s_started || !s_active)
        return;

    ogg_poll_async_open();
    ogg_update_fade();

    if (ogg_async_job_active && Jobs_IsListComplete(ogg_async_handle)) {
        Jobs_WaitList(ogg_async_handle);
        ogg_async_job_active = false;
    }

    if (ogg_open_job_active)
        return;

    if (!ogg.dec_ctx && !ogg_swr_draining &&
        (!ogg_async_ring || S_AsyncStream_BufferedCount(ogg_async_ring) == 0)) {
        // resume auto playback if manual playback just stopped
        if (ogg_manual_play && !s_api->have_raw_samples()) {
            ogg_manual_play = false;
            OGG_Play();
        }
        if (!ogg.dec_ctx)
            return;
    }

    if (ogg_use_async_decode()) {
        /* If output device sample rate changed on reopen, cancel worker & reconfigure cleanly. */
        int cur_rate = S_GetSampleRate();
        if (cur_rate > 0 && ogg_async_target_rate > 0 && cur_rate != ogg_async_target_rate) {
            ogg_async_cancel_and_wait();
            if (ogg_swr_ctx)
                swr_close(ogg_swr_ctx);
            ogg_async_target_rate = cur_rate;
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

        bool eof = false, had_err = false;
        S_AsyncStream_GetStatus(ogg_async_ring, &eof, &had_err);
        if (!ogg_async_job_active && S_AsyncStream_BufferedCount(ogg_async_ring) == 0) {
            if (had_err) {
                Com_EPrintf("Error decoding async audio stream\n");
                OGG_Stop();
                return;
            }
            if (eof) {
                if (!ogg_handle_track_eof_main_thread()) {
                    OGG_Stop();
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

    // prepare deterministic sorted tracklist for prev/next browsing and shuffling
    trackcount = HashMap_Size(trackmap);
    tracklist  = Z_Malloc(trackcount * sizeof(tracklist[0]));

    for (int i = 0; i < trackcount; i++)
        tracklist[i] = *HashMap_GetValue(const char *, trackmap, i);

    if (trackcount > 1)
        qsort(tracklist, trackcount, sizeof(tracklist[0]), tracklist_cmp);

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

    const char *path = lookup_track_path(Cmd_Argv(2));
    if (!path && !Com_GameIsBlendo()) {
        Com_Printf("No such track: %s\n", Cmd_Argv(2));
        return;
    }

    if (!strcmp(Cmd_Argv(3), "soft"))
        ogg_close();
    else
        OGG_Stop();

    if (path ? ogg_play(path) : ogg_play_blendo_track(Cmd_Argv(2)))
        ogg_manual_play = true;
    else if (!path)
        Com_Printf("No such track: %s\n", Cmd_Argv(2));
}

static void OGG_Info_f(void)
{
    if (ogg.fmt_ctx) {
        Com_Printf("Now playing: %s%s%s%s%s\n",
                   ogg.display_title[0] ? ogg.display_title : "(unknown)",
                   ogg.display_format[0] ? " [" : "",
                   ogg.display_format,
                   ogg.display_format[0] ? "]" : "",
                   ogg_paused ? " (paused)" : "");
        av_dump_format(ogg.fmt_ctx, 0, ogg.fmt_ctx->url, 0);
    } else {
        Com_Printf("Playback stopped.\n");
    }
}

static void OGG_List_f(void)
{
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

    if (argnum == 2 && !strcmp(Cmd_Argv(1), "play")) {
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
    if (!ogg.dec_ctx) {
        Com_Printf("Playback stopped.\n");
        return;
    }

    if (Cmd_Argc() > 2)
        ogg_paused = Q_atoi(Cmd_Argv(2)) != 0;
    else
        ogg_paused ^= true;

    ogg.toast_start_ms = Sys_Milliseconds();
    S_PauseRawSamples(ogg_paused);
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

    if (!ogg.dec_ctx || !ogg.display_title[0])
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
    if (cls.state == ca_cinematic || ogg_manual_play)
        return;

    // pause/resume if already playing
    if (ogg.dec_ctx || ogg_open_job_active) {
        OGG_SetPaused(!self->integer);
        return;
    }

    if (self->integer)
        OGG_Play();
    else
        OGG_Stop();
}

static void ogg_volume_changed(cvar_t *self)
{
    Cvar_ClampValue(self, 0, 1);
}

static void ogg_menu_track_changed(cvar_t *self)
{
    if (cls.state < ca_connected)
        OGG_Play();
}

static void ogg_remap_tracks_changed(cvar_t *self)
{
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

    Cmd_Register(c_ogg);

    init_formats();

    OGG_LoadTrackList();

    ogg_async_ring = S_AsyncStream_Create(S_ASYNC_STREAM_LOOKAHEAD_BLOCKS);

    Q_assert(ogg_pkt = av_packet_alloc());
    Q_assert(ogg_frame_in = av_frame_alloc());
    Q_assert(ogg_frame_out = av_frame_alloc());
    Q_assert(ogg_swr_ctx = swr_alloc());
}

void OGG_Shutdown(void)
{
    ogg_close();

    S_AsyncStream_Destroy(ogg_async_ring);
    ogg_async_ring = NULL;

    av_packet_free(&ogg_pkt);
    av_frame_free(&ogg_frame_in);
    av_frame_free(&ogg_frame_out);
    swr_free(&ogg_swr_ctx);

    ogg_swr_draining = false;
    ogg_manual_play = false;
    ogg_paused = false;

    free_track_list();
}
