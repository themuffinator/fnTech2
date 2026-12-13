/* Adapted for fnTech2 from UFO: Alien Invasion 2.5 (https://github.com/ufoaiorg/ufoai, GPL-2.0-or-later). */
#pragma once

#include "../../ufoai_platform.h"

namespace ufoai {

typedef struct font_s {
    const char* name;
    void* face;      /* FT_Face */
    byte* buffer;    /* loaded TTF/OTF file bytes */
    int bufferSize;
    int pixelSize;
    int style;
    int lineSkip;
    int height;
    int ascent;
} font_t;

void R_FontListCache_f(void);
font_t* R_GetFont(const char* name);
void R_FontCleanCache(void);

} // namespace ufoai
