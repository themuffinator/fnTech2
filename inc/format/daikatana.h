/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2.

fnTech2 is free software; you can redistribute it and/or modify it under the
terms of the GNU General Public License as published by the Free Software
Foundation; either version 2 of the License, or (at your option) any later
version.
===========================================================================
*/

#pragma once

#include "shared/shared.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ==========================================================================
 * Daikatana 72-byte PACK archive format (.pak)
 * ========================================================================== */

#define DKPAK_ENTRY_SIZE            72
#define DKPAK_NAME_LEN              56

typedef struct dk_pak_entry_s {
    char        name[DKPAK_NAME_LEN];
    uint32_t    filepos;
    uint32_t    filelen;
    uint32_t    complen;
    uint32_t    is_compressed;
} dk_pak_entry_t;

/*
 * Decompress a Daikatana PAK byte-stream RLE/back-reference payload.
 * Returns true iff the stream terminates cleanly within bounds and writes
 * exactly out_len bytes.
 */
bool DK_DecompressPakEntry(const byte *in, size_t in_len,
                           byte *out, size_t out_len,
                           size_t *out_written);

/* ==========================================================================
 * Daikatana IBSP v41 constants & surface/content flags
 * ========================================================================== */

#define BSPVERSION_DAIKATANA        41
#define DK_HEADER_LUMPS             21
#define DK_LUMP_EXTENDED_SURFINFO   19
#define DK_LUMP_PLANE_FACES         20
#define DK_DLEAF_DISKSIZE           32

#define DK_SURF_LIGHT               0x00000001u
#define DK_SURF_FULLBRIGHT          0x00000002u
#define DK_SURF_SKY                 0x00000004u
#define DK_SURF_WARP                0x00000008u
#define DK_SURF_TRANS33             0x00000010u
#define DK_SURF_TRANS66             0x00000020u
#define DK_SURF_FLOWING             0x00000040u
#define DK_SURF_NODRAW              0x00000080u
#define DK_SURF_HINT                0x00000100u
#define DK_SURF_SKIP                0x00000200u
#define DK_SURF_WOOD                0x00000400u
#define DK_SURF_METAL               0x00000800u
#define DK_SURF_STONE               0x00001000u
#define DK_SURF_GLASS               0x00002000u
#define DK_SURF_ICE                 0x00004000u
#define DK_SURF_SNOW                0x00008000u
#define DK_SURF_MIRROR              0x00010000u
#define DK_SURF_HOLYGROUND          0x00020000u
#define DK_SURF_ALPHACHAN           0x00040000u
#define DK_SURF_MIDTEXTURE          0x00080000u
#define DK_SURF_PUDDLE              0x00100000u
#define DK_SURF_SURGE               0x00200000u
#define DK_SURF_BIGSURGE            0x00400000u
#define DK_SURF_BULLETLIGHT         0x00800000u
#define DK_SURF_FOGPLANE            0x01000000u
#define DK_SURF_SAND                0x02000000u

#define DK_CONTENTS_SOLID           0x00000001u
#define DK_CONTENTS_WINDOW          0x00000002u
#define DK_CONTENTS_AUX             0x00000004u
#define DK_CONTENTS_LAVA            0x00000008u
#define DK_CONTENTS_SLIME           0x00000010u
#define DK_CONTENTS_WATER           0x00000020u
#define DK_CONTENTS_MIST            0x00000040u
#define DK_CONTENTS_CLEAR           0x00000080u
#define DK_CONTENTS_NOTSOLID        0x00000100u
#define DK_CONTENTS_NOSHOOT         0x00000200u
#define DK_CONTENTS_FOG             0x00000400u
#define DK_CONTENTS_NITRO           0x00000800u
#define DK_CONTENTS_AREAPORTAL      0x00008000u
#define DK_CONTENTS_PLAYERCLIP      0x00010000u
#define DK_CONTENTS_MONSTERCLIP     0x00020000u
#define DK_CONTENTS_ORIGIN          0x01000000u
#define DK_CONTENTS_MONSTER         0x02000000u
#define DK_CONTENTS_DEADMONSTER     0x04000000u
#define DK_CONTENTS_DETAIL          0x08000000u
#define DK_CONTENTS_TRANSLUCENT     0x10000000u
#define DK_CONTENTS_LADDER          0x20000000u
#define DK_CONTENTS_NPCCLIP         0x40000000u

/* Map Daikatana BSP/WAL surface flags to fnTech2 renderer SURF_* flags. */
uint32_t DK_MapSurfFlags(uint32_t dk_flags);

/* Map Daikatana BSP brush contents to fnTech2 collision CONTENTS_* flags. */
uint32_t DK_MapContentsFlags(uint32_t dk_contents);

/* ==========================================================================
 * Daikatana WAL v3 texture format (892-byte header, 9 mips, 768B RGB palette)
 * ========================================================================== */

#define DK_WAL_VERSION              3
#define DK_WAL_MIPLEVELS            9
#define DK_WAL_HEADER_SIZE          892

bool DK_IsWalV3(const byte *raw, size_t raw_len);

/*
 * Decode a Daikatana v3 .wal image to RGBA32 (caller frees *out_rgba via free()).
 * Palette index 255 is decoded as alpha 0 with 8-neighbor RGB bleed.
 */
bool DK_DecodeWAL(const byte *raw, size_t raw_len,
                  byte **out_rgba, int *out_w, int *out_h,
                  bool *out_has_alpha, uint32_t *out_flags);

/* ==========================================================================
 * Windows BMP image decoder (8-bit paletted, 24-bit BGR, 32-bit BGRA)
 * ========================================================================== */

bool DK_DecodeBMP(const byte *raw, size_t raw_len,
                  bool index255_transparent,
                  byte **out_rgba, int *out_w, int *out_h,
                  bool *out_has_alpha);

/* Extract a 256-entry RGB palette (768 bytes) from an 8-bit BMP (e.g. colormap.bmp). */
bool DK_ExtractBmpPalette(const byte *raw, size_t raw_len, byte out_palette[768]);

/* ==========================================================================
 * Daikatana DKF bitmap font metadata (.dkf, 780 bytes)
 * ========================================================================== */

#define DK_FONT_MAGIC               MakeLittleLong('d', 'k', 'f', ' ')
#define DK_FONT_FILE_SIZE           780

typedef struct dk_font_s {
    uint32_t    version;
    uint32_t    height;
    uint8_t     char_width[256];
    uint8_t     char_x[256];
    uint8_t     char_y[256];
} dk_font_t;

bool DK_ParseFont(const byte *raw, size_t raw_len, dk_font_t *out_font);

/* ==========================================================================
 * Daikatana VSC (CVSC XOR 0x96) and CSV table helpers
 * ========================================================================== */

#define DK_VSC_XOR_KEY              0x96u

/*
 * Decode a Daikatana .vsc ("CVSC" + XOR 0x96) or plain-text .csv buffer into
 * a NUL-terminated heap string (caller frees *out_text via free()).
 */
bool DK_DecodeVSC(const byte *raw, size_t raw_len, char **out_text, size_t *out_len);

/*
 * Split a single CSV line in-place into up to max_cols trimmed fields.
 * Returns the number of columns extracted.
 */
int DK_SplitCsvLine(char *line, char **cols, int max_cols);

/*
 * Look up the map's soundtrack stem from decoded Daikatana music/music.vsc
 * ("<mapname>,<trackstem>" CSV rows). Returns true if found.
 */
bool DK_LookupMapMusicFromVsc(const char *vsc_text, const char *mapname,
                              char *out_track, size_t out_size);

/* ==========================================================================
 * Microsoft IMA ADPCM (WAV format tag 0x0011, 4-bit mono/stereo) decoder
 * ========================================================================== */

#define DK_WAV_FORMAT_IMA_ADPCM     0x0011u

/*
 * Decode Microsoft IMA ADPCM payload bytes into 16-bit signed interleaved PCM
 * (caller frees *out_pcm via free()). *out_samples is sample frames per channel.
 */
bool DK_DecodeImaAdpcm(const byte *in, size_t in_len,
                       int channels, int block_align,
                       int16_t **out_pcm, int *out_samples);

#ifdef __cplusplus
}
#endif
