/*
===========================================================================
Copyright (C) 2026 fnTech2 contributors

This file is part of fnTech2 and is distributed under the terms of the GNU
General Public License, version 2 or (at your option) any later version.
===========================================================================
*/
#include "launcher_icons.hpp"
#include "common/game_icon.h"

namespace fntech2::launcher {

IconImage RenderAppIcon(int size)
{
    IconImage img;
    if (size <= 0 || size > 512) return img;
    img.width = size;
    img.height = size;
    img.rgba.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u);
    Com_GameIcon_RenderRGBA(nullptr, FNTECH2_ICON_MODE_ENGINE, nullptr, size, img.rgba.data());
    return img;
}

IconImage RenderProfileIcon(const fntech2_game_profile_t *profile, int size)
{
    IconImage img;
    if (size <= 0 || size > 512) return img;
    img.width = size;
    img.height = size;
    img.rgba.resize(static_cast<size_t>(size) * static_cast<size_t>(size) * 4u);
    Com_GameIcon_RenderRGBA(profile, FNTECH2_ICON_MODE_BUILTIN, nullptr, size, img.rgba.data());
    return img;
}

} // namespace fntech2::launcher
