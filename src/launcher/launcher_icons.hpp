/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
// Original procedural high-DPI RGBA emblems for the fnTech2 launcher window
// and each registered id Tech 2 game profile. Pure presentation metadata.
#pragma once

#include "common/game_profile.h"

#include <vector>

namespace fntech2::launcher {

struct IconImage {
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgba; // straight alpha, top-to-bottom
};

IconImage RenderAppIcon(int size);
IconImage DownsampleIconHalf(const IconImage &src);
IconImage RenderProfileIcon(const fntech2_game_profile_t *profile, int size);

} // namespace fntech2::launcher
