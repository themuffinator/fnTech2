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
// snd_mem.c: sound caching

#include "sound.h"
#include "renderer/load_profiler.h"
#include "client/gamepad_motion.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "common/jobs.h"
#include "format/daikatana.h"
#include "format/sof.h"
#include <stdio.h>
#include <stdlib.h>

#define FORMAT_PCM          1
#define FORMAT_IMA_ADPCM    DK_WAV_FORMAT_IMA_ADPCM

wavinfo_t s_info;

/*
===============================================================================

OGG loading

===============================================================================
*/

#ifdef USE_AVCODEC

#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libswresample/swresample.h>

static int sz_read_packet(void *opaque, uint8_t *buf, int size)
{
    sizebuf_t *sz = opaque;

    if (size < 0)
        return AVERROR(EINVAL);

    size = min(size, sz->cursize - sz->readcount);
    if (!size)
        return AVERROR_EOF;

    memcpy(buf, sz->data + sz->readcount, size);
    sz->readcount += size;
    return size;
}

static int64_t sz_seek(void *opaque, int64_t offset, int whence)
{
    sizebuf_t *sz = opaque;

    if (whence == AVSEEK_SIZE)
        return (int64_t)sz->cursize;

    whence &= ~AVSEEK_FORCE;

    switch (whence) {
    case SEEK_SET:
        if (offset < 0 || offset > (int64_t)sz->cursize)
            return AVERROR(EINVAL);
        sz->readcount = (size_t)offset;
        break;
    case SEEK_CUR: {
        int64_t pos = (int64_t)sz->readcount + offset;
        if (pos < 0 || pos > (int64_t)sz->cursize)
            return AVERROR(EINVAL);
        sz->readcount = (size_t)pos;
        break;
    }
    case SEEK_END: {
        int64_t pos = (int64_t)sz->cursize + offset;
        if (pos < 0 || pos > (int64_t)sz->cursize)
            return AVERROR(EINVAL);
        sz->readcount = (size_t)pos;
        break;
    }
    default:
        return AVERROR(EINVAL);
    }

    return (int64_t)sz->readcount;
}

static bool OGG_Load_Into(sizebuf_t *sz, wavinfo_t *info, int target_sample_rate,
                          byte **out_owned_pcm, char *err_buf, size_t err_size)
{
    AVFormatContext *fmt_ctx = NULL;
    AVIOContext *avio_ctx = NULL;
    uint8_t *avio_ctx_buffer = NULL;
    const size_t avio_ctx_buffer_size = 4096;
    AVPacket *pkt = NULL;
    AVFrame *frame = NULL, *out = NULL;
    struct SwrContext *swr_ctx = NULL;
    AVCodecContext *dec_ctx = NULL;
    AVStream *st;
    bool res = false;
    int ret, sample_rate;

#define OGG_SET_ERR(msg) do { \
    if (err_buf && err_size) Q_strlcpy(err_buf, (msg), err_size); \
} while (0)

    const AVInputFormat *fmt = av_find_input_format("ogg");
    if (!fmt) {
        OGG_SET_ERR("Ogg input format not found");
        return false;
    }

    const AVCodec *dec = avcodec_find_decoder(AV_CODEC_ID_VORBIS);
    if (!dec) {
        OGG_SET_ERR("Vorbis decoder not found");
        return false;
    }

    fmt_ctx = avformat_alloc_context();
    if (!fmt_ctx) {
        OGG_SET_ERR("Failed to allocate format context");
        return false;
    }

    avio_ctx_buffer = av_malloc(avio_ctx_buffer_size);
    if (!avio_ctx_buffer) {
        OGG_SET_ERR("Failed to allocate avio buffer");
        goto fail;
    }

    avio_ctx = avio_alloc_context(avio_ctx_buffer, avio_ctx_buffer_size,
                                  0, sz, sz_read_packet, NULL, sz_seek);
    if (!avio_ctx) {
        OGG_SET_ERR("Failed to allocate avio context");
        goto fail;
    }

    fmt_ctx->pb = avio_ctx;

    ret = avformat_open_input(&fmt_ctx, NULL, fmt, NULL);
    if (ret < 0) {
        OGG_SET_ERR(av_err2str(ret));
        goto fail;
    }

    if (fmt_ctx->nb_streams != 1) {
        OGG_SET_ERR("Multiple Ogg streams are not supported");
        goto fail;
    }

    st = fmt_ctx->streams[0];
    if (st->codecpar->codec_id != AV_CODEC_ID_VORBIS) {
        OGG_SET_ERR("First stream is not Vorbis");
        goto fail;
    }

    if (st->codecpar->ch_layout.nb_channels < 1 || st->codecpar->ch_layout.nb_channels > 2) {
        OGG_SET_ERR("Unsupported number of channels");
        goto fail;
    }

    if (st->codecpar->sample_rate < 4000 || st->codecpar->sample_rate > 192000) {
        OGG_SET_ERR("Unsupported sample rate");
        goto fail;
    }

    if (st->duration < 1 || st->duration > MAX_SFX_SAMPLES) {
        OGG_SET_ERR("Unsupported duration");
        goto fail;
    }

    dec_ctx = avcodec_alloc_context3(dec);
    if (!dec_ctx) {
        OGG_SET_ERR("Failed to allocate codec context");
        goto fail;
    }

    ret = avcodec_parameters_to_context(dec_ctx, st->codecpar);
    if (ret < 0) {
        OGG_SET_ERR("Failed to copy codec parameters to decoder context");
        goto fail;
    }

    ret = avcodec_open2(dec_ctx, dec, NULL);
    if (ret < 0) {
        OGG_SET_ERR("Failed to open codec");
        goto fail;
    }

    dec_ctx->pkt_timebase = st->time_base;

    pkt = av_packet_alloc();
    frame = av_frame_alloc();
    out = av_frame_alloc();
    swr_ctx = swr_alloc();
    if (!pkt || !frame || !out || !swr_ctx) {
        OGG_SET_ERR("Failed to allocate memory");
        goto fail;
    }

    sample_rate = target_sample_rate > 0 ? target_sample_rate : dec_ctx->sample_rate;

    ret = av_channel_layout_copy(&out->ch_layout, &dec_ctx->ch_layout);
    if (ret < 0) {
        OGG_SET_ERR("Failed to copy channel layout");
        goto fail;
    }
    out->format = AV_SAMPLE_FMT_S16;
    out->sample_rate = sample_rate;
    out->nb_samples = MAX_RAW_SAMPLES;

    ret = av_frame_get_buffer(out, 0);
    if (ret < 0) {
        OGG_SET_ERR("Failed to allocate audio buffer");
        goto fail;
    }

    int64_t nb_samples = st->duration;

    if (out->sample_rate != dec_ctx->sample_rate)
        nb_samples = av_rescale_rnd(st->duration + 2, out->sample_rate, dec_ctx->sample_rate, AV_ROUND_UP) + 2;

    if (nb_samples < 1 || nb_samples > MAX_SFX_SAMPLES) {
        OGG_SET_ERR("Resampled duration out of bounds");
        goto fail;
    }
    int bufsize = (int)(nb_samples << out->ch_layout.nb_channels);
    int offset = 0;
    bool eof = false;

    byte *pcm_buf = (byte *)malloc((size_t)bufsize);
    if (!pcm_buf) {
        OGG_SET_ERR("Failed to allocate PCM buffer");
        goto fail;
    }

    info->channels = out->ch_layout.nb_channels;
    info->rate = out->sample_rate;
    info->width = 2;
    info->loopstart = -1;
    info->data = pcm_buf;

    while (!eof) {
        ret = avcodec_receive_frame(dec_ctx, frame);

        if (ret == AVERROR(EAGAIN)) {
            ret = av_read_frame(fmt_ctx, pkt);
            if (ret == AVERROR_EOF) {
                ret = avcodec_send_packet(dec_ctx, NULL);
            } else if (ret >= 0) {
                ret = avcodec_send_packet(dec_ctx, pkt);
                av_packet_unref(pkt);
            }
            if (ret < 0)
                break;
            continue;
        }

        out->nb_samples = MAX_RAW_SAMPLES;
        if (ret == AVERROR_EOF) {
            ret = swr_convert_frame(swr_ctx, out, NULL);
            eof = true;
        } else if (ret >= 0) {
            ret = swr_convert_frame(swr_ctx, out, frame);
        }
        if (ret < 0)
            break;

        int size = out->nb_samples << out->ch_layout.nb_channels;
        if (size > bufsize - offset) {
            size = bufsize - offset;
            eof = true;
        }

        memcpy(pcm_buf + offset, out->data[0], (size_t)size);
        offset += size;
    }

    if (ret < 0) {
        OGG_SET_ERR(av_err2str(ret));
        free(pcm_buf);
        info->data = NULL;
        goto fail;
    }

    if (offset == 0) {
        OGG_SET_ERR("No samples");
        free(pcm_buf);
        info->data = NULL;
        goto fail;
    }

    info->samples = offset >> info->channels;
    if (out_owned_pcm)
        *out_owned_pcm = pcm_buf;
    res = true;

fail:
    avformat_close_input(&fmt_ctx);
    if (avio_ctx) {
        av_freep(&avio_ctx->buffer);
    } else if (avio_ctx_buffer) {
        av_freep(&avio_ctx_buffer);
    }
    avio_context_free(&avio_ctx);
    avcodec_free_context(&dec_ctx);
    av_packet_free(&pkt);
    av_frame_free(&frame);
    av_frame_free(&out);
    swr_free(&swr_ctx);

#undef OGG_SET_ERR
    return res;
}

#endif // USE_AVCODEC

/*
===============================================================================

WAV loading

===============================================================================
*/

#define TAG_RIFF    MakeLittleLong('R','I','F','F')
#define TAG_WAVE    MakeLittleLong('W','A','V','E')
#define TAG_fmt     MakeLittleLong('f','m','t',' ')
#define TAG_cue     MakeLittleLong('c','u','e',' ')
#define TAG_LIST    MakeLittleLong('L','I','S','T')
#define TAG_mark    MakeLittleLong('m','a','r','k')
#define TAG_data    MakeLittleLong('d','a','t','a')

static int FindChunk(sizebuf_t *sz, uint32_t search)
{
    while (sz->readcount + 8 < sz->cursize) {
        uint32_t chunk = SZ_ReadLong(sz);
        uint32_t len   = SZ_ReadLong(sz);

        len = min(len, sz->cursize - sz->readcount);
        if (chunk == search)
            return len;

        sz->readcount += Q_ALIGN(len, 2);
    }

    return 0;
}

static bool GetWavinfo_Into(sizebuf_t *sz, wavinfo_t *info, int target_sample_rate,
                            byte **out_owned_pcm, char *err_buf, size_t err_size)
{
    int tag, samples, width, chunk_len, next_chunk;

#define WAV_SET_ERR(msg) do { \
    if (err_buf && err_size) Q_strlcpy(err_buf, (msg), err_size); \
} while (0)

    tag = SZ_ReadLong(sz);

#if USE_AVCODEC
    if (tag == MakeLittleLong('O','g','g','S') || !COM_CompareExtension(info->name, ".ogg")) {
        sz->readcount = 0;
        return OGG_Load_Into(sz, info, target_sample_rate, out_owned_pcm, err_buf, err_size);
    }
#else
    (void)target_sample_rate;
#endif

// find "RIFF" chunk
    if (tag != TAG_RIFF) {
        WAV_SET_ERR("Missing RIFF chunk");
        return false;
    }

    sz->readcount += 4;
    if (SZ_ReadLong(sz) != TAG_WAVE) {
        WAV_SET_ERR("Missing WAVE chunk");
        return false;
    }

// save position after "WAVE" tag
    next_chunk = sz->readcount;

// find "fmt " chunk
    chunk_len = FindChunk(sz, TAG_fmt);
    if (chunk_len < 16) {
        WAV_SET_ERR("Missing or truncated fmt chunk");
        return false;
    }

    info->format = SZ_ReadShort(sz);
    if (info->format != FORMAT_PCM && info->format != FORMAT_IMA_ADPCM) {
        WAV_SET_ERR("Unsupported PCM format");
        return false;
    }

    info->channels = SZ_ReadShort(sz);
    if (info->channels < 1 || info->channels > 2) {
        WAV_SET_ERR("Unsupported number of channels");
        return false;
    }

    info->rate = SZ_ReadLong(sz);
    if (info->rate < 4000 || info->rate > 192000) {
        WAV_SET_ERR("Unsupported sample rate");
        return false;
    }

    sz->readcount += 4; /* avgBytesPerSec */
    int block_align = SZ_ReadShort(sz);
    width = SZ_ReadShort(sz);
    if (info->format == FORMAT_IMA_ADPCM) {
        if (width != 4 || block_align < info->channels * 4) {
            WAV_SET_ERR("Unsupported IMA ADPCM parameters");
            return false;
        }
        info->width = 2;
    } else {
        switch (width) {
        case 8:
        case 16:
        case 24:
            info->width = width / 8;
            break;
        default:
            WAV_SET_ERR("Unsupported number of bits per sample");
            return false;
        }
    }

// find "data" chunk
    sz->readcount = next_chunk;
    chunk_len = FindChunk(sz, TAG_data);
    if (!chunk_len) {
        WAV_SET_ERR("Missing data chunk");
        return false;
    }

    if (info->format == FORMAT_IMA_ADPCM) {
        int16_t *pcm = NULL;
        int dec_samples = 0;
        if (!DK_DecodeImaAdpcm(sz->data + sz->readcount, (size_t)chunk_len,
                               info->channels, block_align, &pcm, &dec_samples) ||
            !pcm || dec_samples < 1) {
            free(pcm);
            WAV_SET_ERR("Failed to decode IMA ADPCM stream");
            return false;
        }
        if (dec_samples > MAX_SFX_SAMPLES) {
            free(pcm);
            WAV_SET_ERR("Too many samples");
            return false;
        }
        info->data = (byte *)pcm;
        if (out_owned_pcm)
            *out_owned_pcm = (byte *)pcm;
        info->samples = dec_samples;
        info->loopstart = -1;
        return true;
    }

// calculate length in samples
    info->samples = chunk_len / (info->width * info->channels);
    if (info->samples < 1) {
        WAV_SET_ERR("No samples");
        return false;
    }
    if (info->samples > MAX_SFX_SAMPLES) {
        WAV_SET_ERR("Too many samples");
        return false;
    }

// any errors are non-fatal from this point
    info->data = sz->data + sz->readcount;
    info->loopstart = -1;

// find "cue " chunk
    sz->readcount = next_chunk;
    chunk_len = FindChunk(sz, TAG_cue);
    if (chunk_len < 28) {
        return true;
    }

// save position after "cue " chunk
    next_chunk = sz->readcount + Q_ALIGN(chunk_len, 2);

    sz->readcount += 24;
    samples = SZ_ReadLong(sz);
    if (samples < 0 || samples >= info->samples) {
        return true;
    }
    info->loopstart = samples;

// if the next chunk is a "LIST" chunk, look for a cue length marker
    sz->readcount = next_chunk;
    if (FindChunk(sz, TAG_LIST) < 24) {
        return true;
    }

    sz->readcount += 20;
    if (SZ_ReadLong(sz) != TAG_mark) {
        return true;
    }

// this is not a proper parse, but it works with cooledit...
    sz->readcount -= 8;
    samples = SZ_ReadLong(sz);  // samples in loop
    if (samples < 1 || samples > info->samples - info->loopstart) {
        return true;
    }
    info->samples = info->loopstart + samples;

#undef WAV_SET_ERR
    return true;
}

static void ConvertSamples_Into(wavinfo_t *info)
{
    uint16_t *data = (uint16_t *)info->data;
    int count = info->samples * info->channels;

// sigh. truncate 24 bit to 16
    if (info->width == 3) {
        for (int i = 0; i < count; i++)
            data[i] = RL16(&info->data[i * 3 + 1]);
        info->width = 2;
        return;
    }

#if USE_BIG_ENDIAN
    if (info->width == 2) {
        for (int i = 0; i < count; i++)
            data[i] = LittleShort(data[i]);
    }
#endif
}

// ===============================================================================

/*
==============
S_LoadSound
==============
*/
typedef struct {
    char     name[57];
    uint32_t fpos;
    uint32_t flen;
    uint8_t  pak_idx;
} q1_classic_pak_entry_t;

static struct {
    bool                    loaded;
    char                    parent[MAX_OSPATH];
    char                    pak_paths[2][MAX_OSPATH];
    q1_classic_pak_entry_t *entries;
    uint32_t                count;
} s_q1_classic_pak_cache;

static void S_EnsureQ1ClassicPakCache(const char *parent)
{
    if (s_q1_classic_pak_cache.loaded && !strcmp(s_q1_classic_pak_cache.parent, parent)) {
        return;
    }
    free(s_q1_classic_pak_cache.entries);
    memset(&s_q1_classic_pak_cache, 0, sizeof(s_q1_classic_pak_cache));
    Q_strlcpy(s_q1_classic_pak_cache.parent, parent, sizeof(s_q1_classic_pak_cache.parent));
    s_q1_classic_pak_cache.loaded = true;

    uint32_t cap = 0;
    for (int pnum = 1; pnum >= 0; pnum--) {
        if (Q_snprintf(s_q1_classic_pak_cache.pak_paths[pnum],
                       sizeof(s_q1_classic_pak_cache.pak_paths[pnum]),
                       "%s/id1/pak%d.pak", parent, pnum) >=
            sizeof(s_q1_classic_pak_cache.pak_paths[pnum])) {
            continue;
        }
        FILE *fp = fopen(s_q1_classic_pak_cache.pak_paths[pnum], "rb");
        if (!fp) {
            continue;
        }
        byte hdr[12];
        if (fread(hdr, 1, 12, fp) != 12 || memcmp(hdr, "PACK", 4) != 0) {
            fclose(fp);
            continue;
        }
        uint32_t dirofs = RL32(hdr + 4);
        uint32_t dirlen = RL32(hdr + 8);
        if (dirlen == 0 || (dirlen % 64u) != 0 || dirlen > 64u * 16384u ||
            fseek(fp, (long)dirofs, SEEK_SET) != 0) {
            fclose(fp);
            continue;
        }
        uint32_t count = dirlen / 64u;
        byte *dirbuf = malloc(dirlen);
        if (!dirbuf || fread(dirbuf, 1, dirlen, fp) != dirlen) {
            free(dirbuf);
            fclose(fp);
            continue;
        }
        fclose(fp);

        for (uint32_t i = 0; i < count; i++) {
            const byte *entry = dirbuf + (size_t)i * 64u;
            if (Q_strncasecmp((const char *)entry, "sound/", 6) != 0) {
                continue;
            }
            if (s_q1_classic_pak_cache.count >= cap) {
                uint32_t next_cap = cap ? cap * 2u : 256u;
                q1_classic_pak_entry_t *grown = realloc(s_q1_classic_pak_cache.entries,
                                                        (size_t)next_cap * sizeof(*grown));
                if (!grown) {
                    break;
                }
                s_q1_classic_pak_cache.entries = grown;
                cap = next_cap;
            }
            q1_classic_pak_entry_t *dst = &s_q1_classic_pak_cache.entries[s_q1_classic_pak_cache.count++];
            memcpy(dst->name, entry, 56);
            dst->name[56] = '\0';
            dst->fpos = RL32(entry + 56);
            dst->flen = RL32(entry + 60);
            dst->pak_idx = (uint8_t)pnum;
        }
        free(dirbuf);
    }
}

/* Load classic 11 kHz WAV from sibling Steam Quake/id1/pak*.pak when running q1re
 * with s_q1_remastered_audio 0 (#100). Strict read-only path containment. */
static int S_TryLoadQ1ClassicPakAudio(const char *rel_name, byte **out_data)
{
    *out_data = NULL;
    if (!Com_GameIsQ1RE() || !rel_name || Q_strncasecmp(rel_name, "sound/", 6) != 0) {
        return Q_ERR(ENOENT);
    }
    if (strstr(rel_name, "..") || strchr(rel_name, '\\') || strchr(rel_name, ':')) {
        return Q_ERR(ENOENT);
    }
    cvar_t *rem = Cvar_FindVar("s_q1_remastered_audio");
    if (!rem || rem->integer != 0) {
        return Q_ERR(ENOENT);
    }
    cvar_t *bd = Cvar_FindVar("basedir");
    if (!bd || !bd->string[0]) {
        return Q_ERR(ENOENT);
    }

    char parent[MAX_OSPATH];
    Q_strlcpy(parent, bd->string, sizeof(parent));
    size_t plen = strlen(parent);
    while (plen > 0 && (parent[plen - 1] == '/' || parent[plen - 1] == '\\')) {
        parent[--plen] = '\0';
    }
    /* Only probe parent/id1 when basedir points to a "rerelease" directory */
    char *sep = NULL;
    for (size_t i = plen; i > 0; i--) {
        if (parent[i - 1] == '/' || parent[i - 1] == '\\') {
            sep = &parent[i - 1];
            break;
        }
    }
    if (!sep || Q_stricmp(sep + 1, "rerelease") != 0) {
        return Q_ERR(ENOENT);
    }
    *sep = '\0';

    S_EnsureQ1ClassicPakCache(parent);
    for (uint32_t i = 0; i < s_q1_classic_pak_cache.count; i++) {
        const q1_classic_pak_entry_t *e = &s_q1_classic_pak_cache.entries[i];
        if (!Q_stricmp(e->name, rel_name)) {
            if (e->flen > 0 && e->flen <= 32u * 1024u * 1024u) {
                FILE *fp = fopen(s_q1_classic_pak_cache.pak_paths[e->pak_idx], "rb");
                if (fp) {
                    if (fseek(fp, (long)e->fpos, SEEK_SET) == 0) {
                        byte *buf = FS_AllocTempMem(e->flen);
                        if (buf && fread(buf, 1, e->flen, fp) == e->flen) {
                            fclose(fp);
                            *out_data = buf;
                            return (int)e->flen;
                        }
                        if (buf) FS_FreeTempMem(buf);
                    }
                    fclose(fp);
                }
            }
            break;
        }
    }
    return Q_ERR(ENOENT);
}

sfxcache_t *S_LoadSound(sfx_t *s)
{
    sizebuf_t   sz;
    byte        *data = NULL;
    bool        data_is_temp = false;
    int16_t     *sof_adp_pcm = NULL;
    sfxcache_t  *sc = NULL;
    int         len;
    char        *name;
    char        alt_name[MAX_QPATH];

    if (s->name[0] == '*')
        return NULL;

// see if still in memory
    sc = s->cache;
    if (sc) {
        s->last_used_ms = Sys_Milliseconds();
        return sc;
    }

// don't retry after error
    if (s->error)
        return NULL;

// load it in
    if (s->truename)
        name = s->truename;
    else
        name = s->name;

    len = S_TryLoadQ1ClassicPakAudio(name, &data);
    if (data && len > 0) {
        data_is_temp = true;
    } else {
        len = FS_LoadFile(name, (void **)&data);
    }
    if (!data && Com_GameIsSoF()) {
        /* Soldier of Fortune mixes .wav and .adp (Raven IMA ADPCM) audio */
        const char *ext = COM_FileExtension(name);
        COM_StripExtension(alt_name, name, sizeof(alt_name));
        if (ext && !Q_stricmp(ext, ".adp"))
            Q_strlcat(alt_name, ".wav", sizeof(alt_name));
        else
            Q_strlcat(alt_name, ".adp", sizeof(alt_name));
        len = FS_LoadFile(alt_name, (void **)&data);
        if (data)
            name = alt_name;
    }
    if (!data) {
        if (len != Q_ERR(ENOENT))
            Com_EPrintf("Couldn't load %s: %s\n", Com_MakePrintable(name), Q_ErrorString(len));
        s->error = len;
        return NULL;
    }

    byte *owned_pcm = NULL;
    char err_msg[128] = { 0 };
    memset(&s_info, 0, sizeof(s_info));
    s_info.name = name;

    const char *loaded_ext = COM_FileExtension(name);
    if (Com_GameIsSoF() && loaded_ext && !Q_stricmp(loaded_ext, ".adp")) {
        int rate = 0, samples = 0;
        if (SoF_DecodeADP(data, (size_t)len, &rate, &samples, &sof_adp_pcm) != Q_ERR_SUCCESS || !sof_adp_pcm) {
            Com_SetLastError("Invalid SoF ADP audio stream");
            s->error = Q_ERR_INVALID_FORMAT;
            goto fail;
        }
        s_info.rate = rate;
        s_info.width = 2;
        s_info.channels = 1;
        s_info.loopstart = -1;
        s_info.samples = samples;
        s_info.data = (byte *)sof_adp_pcm;
        s_info.format = FORMAT_PCM;
    } else {
        SZ_InitRead(&sz, data, len);

        if (!GetWavinfo_Into(&sz, &s_info, S_GetSampleRate(), &owned_pcm, err_msg, sizeof(err_msg))) {
            if (err_msg[0])
                Com_SetLastError(err_msg);
            s->error = Q_ERR_INVALID_FORMAT;
            goto fail;
        }

        if (s_info.format == FORMAT_PCM)
            ConvertSamples_Into(&s_info);
    }

    {
        in_sfx_haptic_profile_t hprof = IN_AnalyzePcmHaptics(
            s_info.data, s_info.samples, s_info.rate, s_info.width, s_info.channels);
        s->haptic_low = hprof.low_energy;
        s->haptic_high = hprof.high_energy;
        s->haptic_duration_ms = hprof.duration_ms;
    }

    sc = s_api->upload_sfx(s);
    if (sc) {
        S_OnSfxCached(s);
        sc = s->cache;
    }

fail:
    free(owned_pcm);
    if (sof_adp_pcm)
        Z_Free(sof_adp_pcm);
    if (!sc)
        Com_EPrintf("Couldn't load %s: %s\n", Com_MakePrintable(name), Com_GetLastError());
    if (data_is_temp)
        FS_FreeTempMem(data);
    else
        FS_FreeFile(data);
    return sc;
}

/* ===============================================================================
 * AUD-05: Parallel SFX decode preloading across PERF-12 worker threads
 * =============================================================================== */

#define SFX_PRELOAD_BATCH_SIZE  64

typedef struct {
    sfx_t                   *sfx;
    char                    name[MAX_QPATH];
    byte                    *raw_data;
    int                     raw_len;
    bool                    raw_is_temp;
    bool                    raw_is_malloc;
    bool                    load_in_worker;
    int                     load_err;
    int                     target_sample_rate;
    /* Worker outputs */
    wavinfo_t               info;
    byte                    *owned_pcm;
    in_sfx_haptic_profile_t hprof;
    bool                    ok;
    char                    err_msg[128];
} sfx_preload_job_t;

static void sfx_preload_worker_fn(void *user, uint32_t item_index, job_exec_ctx_t *ctx)
{
    (void)item_index;
    (void)ctx;
    sfx_preload_job_t *job = (sfx_preload_job_t *)user;
    if (!job)
        return;

    if (job->load_in_worker) {
        byte *raw = NULL;
        size_t raw_len = 0;
        int ret = FS_LoadFileMallocParallel(job->name, &raw, &raw_len);
        if (ret < 0 || !raw || raw_len == 0) {
            free(raw);
            job->load_err = (ret < 0) ? ret : Q_ERR(ENOENT);
            job->ok = false;
            return;
        }
        job->raw_data = raw;
        job->raw_len = (int)raw_len;
        job->raw_is_malloc = true;
    }

    if (!job->raw_data || job->raw_len <= 0)
        return;

    sizebuf_t sz;
    SZ_InitRead(&sz, job->raw_data, job->raw_len);
    memset(&job->info, 0, sizeof(job->info));
    job->info.name = job->name;

    if (!GetWavinfo_Into(&sz, &job->info, job->target_sample_rate,
                         &job->owned_pcm, job->err_msg, sizeof(job->err_msg))) {
        job->ok = false;
        return;
    }

    if (job->info.format == FORMAT_PCM)
        ConvertSamples_Into(&job->info);

    job->hprof = IN_AnalyzePcmHaptics(
        job->info.data, job->info.samples, job->info.rate,
        job->info.width, job->info.channels);
    job->ok = true;
}

void S_PreloadRegisteredSounds(sfx_t *const *list, int count)
{
    if (!list || count <= 0 || !s_started)
        return;

    uint64_t t0 = Sys_Milliseconds();
    bool use_parallel = s_asyncSfxPreload && s_asyncSfxPreload->integer &&
                        Jobs_IsThreaded() && count >= 4;

    if (!use_parallel) {
        for (int i = 0; i < count; i++) {
            if (list[i])
                S_LoadSound(list[i]);
        }
        Com_DPrintf("Audio preload: %d SFX in %" PRIu64 " ms (sequential)\n",
                    count, Sys_Milliseconds() - t0);
        return;
    }

    const bool parallel_io = FS_ParallelIoEnabled() && !Com_GameIsSoF() && !Com_GameUsesQ1Runtime();
    if (parallel_io) {
        FS_RefreshDirtyDirIndices();
    }

    int target_rate = S_GetSampleRate();
    sfx_preload_job_t batch[SFX_PRELOAD_BATCH_SIZE];
    job_item_desc_t items[SFX_PRELOAD_BATCH_SIZE];

    int pos = 0;
    int decoded_total = 0;
    while (pos < count) {
        int nbatch = 0;
        while (pos < count && nbatch < SFX_PRELOAD_BATCH_SIZE) {
            sfx_t *s = list[pos++];
            if (!s || s->name[0] == '*' || s->cache || s->error)
                continue;

            const char *name = s->truename ? s->truename : s->name;
            const char *ext = COM_FileExtension(name);
            /* SoF .adp decoder uses Zone allocator — keep on main thread. */
            if (Com_GameIsSoF() && ext && !Q_stricmp(ext, ".adp")) {
                S_LoadSound(s);
                decoded_total++;
                continue;
            }

            if (parallel_io) {
                sfx_preload_job_t *j = &batch[nbatch];
                memset(j, 0, sizeof(*j));
                j->sfx = s;
                Q_strlcpy(j->name, name, sizeof(j->name));
                j->load_in_worker = true;
                j->target_sample_rate = target_rate;

                items[nbatch].fn = sfx_preload_worker_fn;
                items[nbatch].user = j;
                items[nbatch].item_index = (uint32_t)nbatch;
                nbatch++;
                continue;
            }

            byte *raw = NULL;
            bool raw_temp = false;
            int len = S_TryLoadQ1ClassicPakAudio(name, &raw);
            if (raw && len > 0) {
                raw_temp = true;
            } else {
                len = FS_LoadFile(name, (void **)&raw);
            }
            if (!raw && Com_GameIsSoF()) {
                /* Fallback for mixed SoF .wav/.adp pairs */
                S_LoadSound(s);
                decoded_total++;
                continue;
            }
            if (!raw || len <= 0) {
                if (raw) {
                    if (raw_temp) FS_FreeTempMem(raw);
                    else FS_FreeFile(raw);
                }
                if (len != Q_ERR(ENOENT))
                    Com_EPrintf("Couldn't load %s: %s\n", Com_MakePrintable(name), Q_ErrorString(len));
                s->error = len ? len : Q_ERR(ENOENT);
                continue;
            }

            sfx_preload_job_t *j = &batch[nbatch];
            memset(j, 0, sizeof(*j));
            j->sfx = s;
            Q_strlcpy(j->name, name, sizeof(j->name));
            j->raw_data = raw;
            j->raw_len = len;
            j->raw_is_temp = raw_temp;
            j->target_sample_rate = target_rate;

            items[nbatch].fn = sfx_preload_worker_fn;
            items[nbatch].user = j;
            items[nbatch].item_index = (uint32_t)nbatch;
            nbatch++;
        }

        if (nbatch == 0)
            continue;

        job_list_desc_t desc = {
            .name = "sfx_preload_decode",
            .priority = JOB_PRIORITY_NORMAL,
            .items = items,
            .item_count = (uint32_t)nbatch,
            .cancel = NULL,
        };
        job_list_handle_t handle = JOB_LIST_HANDLE_INVALID;
        const uint64_t t_aud = R_LoadPerf_BeginStage();
        if (Jobs_SubmitList(&desc, &handle) == JOB_SUBMIT_OK) {
            Jobs_WaitList(handle);
            R_LoadPerf_RecordParallelJob();
        } else {
            for (int i = 0; i < nbatch; i++)
                sfx_preload_worker_fn(&batch[i], (uint32_t)i, NULL);
        }
        R_LoadPerf_EndStage(LOAD_STAGE_AUDIO_DECODE, t_aud);

        /* Main-thread OpenAL/DMA buffer upload & cleanup in deterministic order */
        for (int i = 0; i < nbatch; i++) {
            sfx_preload_job_t *j = &batch[i];
            sfx_t *s = j->sfx;
            if (j->ok) {
                s_info = j->info;
                s->haptic_low = j->hprof.low_energy;
                s->haptic_high = j->hprof.high_energy;
                s->haptic_duration_ms = j->hprof.duration_ms;
                sfxcache_t *sc = s_api->upload_sfx(s);
                if (sc) {
                    S_OnSfxCached(s);
                    decoded_total++;
                } else {
                    Com_EPrintf("Couldn't load %s: %s\n", Com_MakePrintable(j->name), Com_GetLastError());
                }
            } else if (j->load_in_worker && j->load_err != 0) {
                if (j->load_err != Q_ERR(ENOENT))
                    Com_EPrintf("Couldn't load %s: %s\n", Com_MakePrintable(j->name), Q_ErrorString(j->load_err));
                s->error = j->load_err;
            } else {
                s->error = Q_ERR_INVALID_FORMAT;
                Com_EPrintf("Couldn't load %s: %s\n", Com_MakePrintable(j->name),
                            j->err_msg[0] ? j->err_msg : "invalid audio format");
            }
            free(j->owned_pcm);
            if (j->raw_is_malloc)
                free(j->raw_data);
            else if (j->raw_is_temp)
                FS_FreeTempMem(j->raw_data);
            else if (j->raw_data)
                FS_FreeFile(j->raw_data);
        }
    }

    Com_DPrintf("Audio preload: %d SFX in %" PRIu64 " ms (parallel workers)\n",
                decoded_total, Sys_Milliseconds() - t0);
}
