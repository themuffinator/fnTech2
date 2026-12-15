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
#include "client/gamepad_motion.h"
#include "common/game_profile.h"
#include "common/intreadwrite.h"
#include "format/daikatana.h"
#include "format/sof.h"
#include <stdio.h>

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

    switch (whence) {
    case SEEK_SET:
        if (offset < 0)
            return AVERROR(EINVAL);
        sz->readcount = min(offset, sz->cursize);
        break;
    case SEEK_CUR:
        if (offset < -(int64_t)sz->readcount)
            return AVERROR(EINVAL);
        sz->readcount += min(offset, (int64_t)(sz->cursize - sz->readcount));
        break;
    case SEEK_END:
        sz->readcount = sz->cursize;
        break;
    default:
        return AVERROR(EINVAL);
    }

    return sz->readcount;
}

static bool OGG_Load(sizebuf_t *sz)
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

    const AVInputFormat *fmt = av_find_input_format("ogg");
    if (!fmt) {
        Com_SetLastError("Ogg input format not found");
        return false;
    }

    const AVCodec *dec = avcodec_find_decoder(AV_CODEC_ID_VORBIS);
    if (!dec) {
        Com_SetLastError("Vorbis decoder not found");
        return false;
    }

    fmt_ctx = avformat_alloc_context();
    if (!fmt_ctx) {
        Com_SetLastError("Failed to allocate format context");
        return false;
    }

    avio_ctx_buffer = av_malloc(avio_ctx_buffer_size);
    if (!avio_ctx_buffer) {
        Com_SetLastError("Failed to allocate avio buffer");
        goto fail;
    }

    avio_ctx = avio_alloc_context(avio_ctx_buffer, avio_ctx_buffer_size,
                                  0, sz, sz_read_packet, NULL, sz_seek);
    if (!avio_ctx) {
        Com_SetLastError("Failed to allocate avio context");
        goto fail;
    }

    fmt_ctx->pb = avio_ctx;

    ret = avformat_open_input(&fmt_ctx, NULL, fmt, NULL);
    if (ret < 0) {
        Com_SetLastError(av_err2str(ret));
        goto fail;
    }

    if (fmt_ctx->nb_streams != 1) {
        Com_SetLastError("Multiple Ogg streams are not supported");
        goto fail;
    }

    st = fmt_ctx->streams[0];
    if (st->codecpar->codec_id != AV_CODEC_ID_VORBIS) {
        Com_SetLastError("First stream is not Vorbis");
        goto fail;
    }

    if (st->codecpar->ch_layout.nb_channels < 1 || st->codecpar->ch_layout.nb_channels > 2) {
        Com_SetLastError("Unsupported number of channels");
        goto fail;
    }

    if (st->codecpar->sample_rate < 4000 || st->codecpar->sample_rate > 192000) {
        Com_SetLastError("Unsupported sample rate");
        goto fail;
    }

    if (st->duration < 1 || st->duration > MAX_SFX_SAMPLES) {
        Com_SetLastError("Unsupported duration");
        goto fail;
    }

    dec_ctx = avcodec_alloc_context3(dec);
    if (!dec_ctx) {
        Com_SetLastError("Failed to allocate codec context");
        goto fail;
    }

    ret = avcodec_parameters_to_context(dec_ctx, st->codecpar);
    if (ret < 0) {
        Com_SetLastError("Failed to copy codec parameters to decoder context");
        goto fail;
    }

    ret = avcodec_open2(dec_ctx, dec, NULL);
    if (ret < 0) {
        Com_SetLastError("Failed to open codec");
        goto fail;
    }

    dec_ctx->pkt_timebase = st->time_base;

    pkt = av_packet_alloc();
    frame = av_frame_alloc();
    out = av_frame_alloc();
    swr_ctx = swr_alloc();
    if (!pkt || !frame || !out || !swr_ctx) {
        Com_SetLastError("Failed to allocate memory");
        goto fail;
    }

    sample_rate = S_GetSampleRate();
    if (!sample_rate)
        sample_rate = dec_ctx->sample_rate;

    ret = av_channel_layout_copy(&out->ch_layout, &dec_ctx->ch_layout);
    if (ret < 0) {
        Com_SetLastError("Failed to copy channel layout");
        goto fail;
    }
    out->format = AV_SAMPLE_FMT_S16;
    out->sample_rate = sample_rate;
    out->nb_samples = MAX_RAW_SAMPLES;

    ret = av_frame_get_buffer(out, 0);
    if (ret < 0) {
        Com_SetLastError("Failed to allocate audio buffer");
        goto fail;
    }

    int64_t nb_samples = st->duration;

    if (out->sample_rate != dec_ctx->sample_rate)
        nb_samples = av_rescale_rnd(st->duration + 2, out->sample_rate, dec_ctx->sample_rate, AV_ROUND_UP) + 2;

    if (nb_samples < 1 || nb_samples > MAX_SFX_SAMPLES) {
        Com_SetLastError("Resampled duration out of bounds");
        goto fail;
    }

    int bufsize = (int)(nb_samples << out->ch_layout.nb_channels);
    int offset = 0;
    bool eof = false;

    s_info.channels = out->ch_layout.nb_channels;
    s_info.rate = out->sample_rate;
    s_info.width = 2;
    s_info.loopstart = -1;
    s_info.data = FS_AllocTempMem(bufsize);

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

        memcpy(s_info.data + offset, out->data[0], size);
        offset += size;
    }

    if (ret < 0) {
        Com_SetLastError(av_err2str(ret));
        Z_Freep(&s_info.data);
        goto fail;
    }

    s_info.samples = offset >> s_info.channels;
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

static bool GetWavinfo(sizebuf_t *sz)
{
    int tag, samples, width, chunk_len, next_chunk;

    tag = SZ_ReadLong(sz);

#if USE_AVCODEC
    if (tag == MakeLittleLong('O','g','g','S') || !COM_CompareExtension(s_info.name, ".ogg")) {
        sz->readcount = 0;
        return OGG_Load(sz);
    }
#endif

// find "RIFF" chunk
    if (tag != TAG_RIFF) {
        Com_SetLastError("Missing RIFF chunk");
        return false;
    }

    sz->readcount += 4;
    if (SZ_ReadLong(sz) != TAG_WAVE) {
        Com_SetLastError("Missing WAVE chunk");
        return false;
    }

// save position after "WAVE" tag
    next_chunk = sz->readcount;

// find "fmt " chunk
    if (!FindChunk(sz, TAG_fmt)) {
        Com_SetLastError("Missing fmt chunk");
        return false;
    }

    s_info.format = SZ_ReadShort(sz);
    if (s_info.format != FORMAT_PCM && s_info.format != FORMAT_IMA_ADPCM) {
        Com_SetLastError("Unsupported PCM format");
        return false;
    }

    s_info.channels = SZ_ReadShort(sz);
    if (s_info.channels < 1 || s_info.channels > 2) {
        Com_SetLastError("Unsupported number of channels");
        return false;
    }

    s_info.rate = SZ_ReadLong(sz);
    if (s_info.rate < 4000 || s_info.rate > 192000) {
        Com_SetLastError("Unsupported sample rate");
        return false;
    }

    sz->readcount += 4; /* avgBytesPerSec */
    int block_align = SZ_ReadShort(sz);
    width = SZ_ReadShort(sz);
    if (s_info.format == FORMAT_IMA_ADPCM) {
        if (width != 4 || block_align < s_info.channels * 4) {
            Com_SetLastError("Unsupported IMA ADPCM parameters");
            return false;
        }
        s_info.width = 2;
    } else {
        switch (width) {
        case 8:
        case 16:
        case 24:
            s_info.width = width / 8;
            break;
        default:
            Com_SetLastError("Unsupported number of bits per sample");
            return false;
        }
    }

// find "data" chunk
    sz->readcount = next_chunk;
    chunk_len = FindChunk(sz, TAG_data);
    if (!chunk_len) {
        Com_SetLastError("Missing data chunk");
        return false;
    }

    if (s_info.format == FORMAT_IMA_ADPCM) {
        int16_t *pcm = NULL;
        int dec_samples = 0;
        if (!DK_DecodeImaAdpcm(sz->data + sz->readcount, (size_t)chunk_len,
                               s_info.channels, block_align, &pcm, &dec_samples) ||
            !pcm || dec_samples < 1) {
            free(pcm);
            Com_SetLastError("Failed to decode IMA ADPCM stream");
            return false;
        }
        if (dec_samples > MAX_SFX_SAMPLES) {
            free(pcm);
            Com_SetLastError("Too many samples");
            return false;
        }
        size_t pcm_bytes = (size_t)dec_samples * (size_t)s_info.channels * sizeof(int16_t);
        s_info.data = FS_AllocTempMem(pcm_bytes);
        memcpy(s_info.data, pcm, pcm_bytes);
        free(pcm);
        s_info.samples = dec_samples;
        s_info.loopstart = -1;
        return true;
    }

// calculate length in samples
    s_info.samples = chunk_len / (s_info.width * s_info.channels);
    if (s_info.samples < 1) {
        Com_SetLastError("No samples");
        return false;
    }
    if (s_info.samples > MAX_SFX_SAMPLES) {
        Com_SetLastError("Too many samples");
        return false;
    }

// any errors are non-fatal from this point
    s_info.data = sz->data + sz->readcount;
    s_info.loopstart = -1;

// find "cue " chunk
    sz->readcount = next_chunk;
    chunk_len = FindChunk(sz, TAG_cue);
    if (!chunk_len) {
        return true;
    }

// save position after "cue " chunk
    next_chunk = sz->readcount + Q_ALIGN(chunk_len, 2);

    sz->readcount += 24;
    samples = SZ_ReadLong(sz);
    if (samples < 0 || samples >= s_info.samples) {
        Com_DPrintf("%s has bad loop start\n", s_info.name);
        return true;
    }
    s_info.loopstart = samples;

// if the next chunk is a "LIST" chunk, look for a cue length marker
    sz->readcount = next_chunk;
    if (!FindChunk(sz, TAG_LIST)) {
        return true;
    }

    sz->readcount += 20;
    if (SZ_ReadLong(sz) != TAG_mark) {
        return true;
    }

// this is not a proper parse, but it works with cooledit...
    sz->readcount -= 8;
    samples = SZ_ReadLong(sz);  // samples in loop
    if (samples < 1 || samples > s_info.samples - s_info.loopstart) {
        Com_DPrintf("%s has bad loop length\n", s_info.name);
        return true;
    }
    s_info.samples = s_info.loopstart + samples;

    return true;
}

static void ConvertSamples(void)
{
    uint16_t *data = (uint16_t *)s_info.data;
    int count = s_info.samples * s_info.channels;

// sigh. truncate 24 bit to 16
    if (s_info.width == 3) {
        for (int i = 0; i < count; i++)
            data[i] = RL32(&s_info.data[i * 3]) >> 8;
        s_info.width = 2;
        return;
    }

#if USE_BIG_ENDIAN
    if (s_info.width == 2) {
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

    /* Search pak1.pak then pak0.pak (retail Quake precedence) */
    for (int pnum = 1; pnum >= 0; pnum--) {
        char pakpath[MAX_OSPATH];
        if (Q_snprintf(pakpath, sizeof(pakpath), "%s/id1/pak%d.pak", parent, pnum) >= sizeof(pakpath)) {
            continue;
        }
        FILE *fp = fopen(pakpath, "rb");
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
        if (dirlen == 0 || (dirlen % 64u) != 0 || dirlen > 64u * 16384u) {
            fclose(fp);
            continue;
        }
        if (fseek(fp, (long)dirofs, SEEK_SET) != 0) {
            fclose(fp);
            continue;
        }
        uint32_t count = dirlen / 64u;
        byte entry[64];
        for (uint32_t i = 0; i < count; i++) {
            if (fread(entry, 1, 64, fp) != 64) {
                break;
            }
            char ename[57];
            memcpy(ename, entry, 56);
            ename[56] = '\0';
            if (!Q_stricmp(ename, rel_name)) {
                uint32_t fpos = RL32(entry + 56);
                uint32_t flen = RL32(entry + 60);
                if (flen > 0 && flen <= 32u * 1024u * 1024u &&
                    fseek(fp, (long)fpos, SEEK_SET) == 0) {
                    byte *buf = FS_AllocTempMem(flen);
                    if (buf && fread(buf, 1, flen, fp) == flen) {
                        fclose(fp);
                        *out_data = buf;
                        return (int)flen;
                    }
                    if (buf) FS_FreeTempMem(buf);
                }
                break;
            }
        }
        fclose(fp);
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

        if (!GetWavinfo(&sz)) {
            s->error = Q_ERR_INVALID_FORMAT;
            goto fail;
        }

        if (s_info.format == FORMAT_PCM)
            ConvertSamples();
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

    if (s_info.format != FORMAT_PCM && s_info.data)
        FS_FreeTempMem(s_info.data);

fail:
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
