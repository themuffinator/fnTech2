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

IconImage DownsampleIconHalf(const IconImage &src)
{
    IconImage dst;
    if (src.width < 2 || src.height < 2 ||
        src.rgba.size() < static_cast<size_t>(src.width) * static_cast<size_t>(src.height) * 4u) {
        return dst;
    }
    dst.width = src.width / 2;
    dst.height = src.height / 2;
    dst.rgba.resize(static_cast<size_t>(dst.width) * static_cast<size_t>(dst.height) * 4u);
    for (int y = 0; y < dst.height; ++y) {
        const unsigned char *row0 = src.rgba.data() + static_cast<size_t>(y * 2) * static_cast<size_t>(src.width) * 4u;
        const unsigned char *row1 = row0 + static_cast<size_t>(src.width) * 4u;
        unsigned char *out = dst.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(dst.width) * 4u;
        for (int x = 0; x < dst.width; ++x) {
            const size_t sx0 = static_cast<size_t>(x * 2) * 4u;
            const size_t sx1 = sx0 + 4u;
            for (size_t c = 0; c < 4u; ++c) {
                const unsigned sum = unsigned(row0[sx0 + c]) + unsigned(row0[sx1 + c]) +
                                     unsigned(row1[sx0 + c]) + unsigned(row1[sx1 + c]) + 2u;
                out[static_cast<size_t>(x) * 4u + c] = static_cast<unsigned char>(sum >> 2);
            }
        }
    }
    return dst;
}

IconImage RenderAppIcon(int size)
{
    if (size <= 0 || size > 512) return {};
    /* Cache the 128px app icon once so window icon (64px) and header emblem
     * (128px) share a single procedural SDF rasterization. */
    static IconImage cached128;
    if (size == 128) {
        if (cached128.rgba.empty()) {
            cached128.width = 128;
            cached128.height = 128;
            cached128.rgba.resize(128u * 128u * 4u);
            Com_GameIcon_RenderRGBA(nullptr, FNTECH2_ICON_MODE_ENGINE, nullptr, 128, cached128.rgba.data());
        }
        return cached128;
    }
    if (size == 64 && !cached128.rgba.empty()) {
        return DownsampleIconHalf(cached128);
    }
    IconImage img;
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
