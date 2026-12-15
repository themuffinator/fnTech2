/*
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

#include "rml_runtime.hpp"
#include "common/aspect.h"
#include "rml_console_osk.hpp"
#include "rml_assets_embed.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/DataModelHandle.h>
#include <RmlUi/Core/Decorator.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/ElementUtilities.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/PropertyDefinition.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#if defined(_WIN32)
#include <cstdlib>
#endif

namespace fntech2::ui {

namespace {

constexpr size_t kMaxVisibleRows = 8;
constexpr size_t kMaxSettingSlots = 10;
constexpr size_t kSettingsTabGroups = 7; /* 0 = search, 1..6 = tabs 1..6 */
constexpr size_t kMaxStorageSlots = 9;
constexpr size_t kMaxSaveSlots = 16;
constexpr uint32_t kMaxOffscreenLayers = 4;
constexpr double kPrefetchIdleDelaySec = 0.25;

std::string SanitizeCmdArg(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if (c < 0x20 || c == '"' || c == ';' || c == '\n' || c == '\r')
            continue;
        out.push_back((char)c);
    }
    return out;
}

inline unsigned char AsciiLower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + ('a' - 'A')) : c;
}

bool EqualsIcase(const char *a, size_t alen, const char *b, size_t blen)
{
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; ++i) {
        if (AsciiLower((unsigned char)a[i]) != AsciiLower((unsigned char)b[i]))
            return false;
    }
    return true;
}

bool EqualsIcase(const std::string &a, const std::string &b)
{
    return EqualsIcase(a.data(), a.size(), b.data(), b.size());
}

bool EqualsIcase(const std::string &a, const char *b)
{
    return EqualsIcase(a.data(), a.size(), b, std::strlen(b));
}

std::string ToLowerAscii(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back((char)AsciiLower(c));
    }
    return out;
}

bool ContainsIcase(const char *haystack, size_t hlen, const std::string &needle)
{
    const size_t nlen = needle.size();
    if (nlen == 0) return true;
    if (nlen > hlen) return false;
    const unsigned char first = AsciiLower((unsigned char)needle[0]);
    const size_t last = hlen - nlen;
    for (size_t i = 0; i <= last; ++i) {
        if (AsciiLower((unsigned char)haystack[i]) != first)
            continue;
        size_t j = 1;
        for (; j < nlen; ++j) {
            if (AsciiLower((unsigned char)haystack[i + j]) != AsciiLower((unsigned char)needle[j]))
                break;
        }
        if (j == nlen) return true;
    }
    return false;
}

bool ContainsIcase(const std::string &haystack, const std::string &needle)
{
    return ContainsIcase(haystack.data(), haystack.size(), needle);
}

bool ContainsIcase(const char *haystack, const std::string &needle)
{
    if (needle.empty()) return true;
    if (!haystack) return false;
    return ContainsIcase(haystack, std::strlen(haystack), needle);
}

std::string FormatAudioDeviceLabel(const std::string &raw, size_t max_chars)
{
    if (raw.empty())
        return "System Default";

    static const std::string kPrefix = "openal soft on ";
    std::string view = raw;
    if (view.size() > kPrefix.size() && ToLowerAscii(view.substr(0, kPrefix.size())) == kPrefix) {
        view = view.substr(kPrefix.size());
    }
    if (view.empty())
        return "System Default";
    if (max_chars > 3 && view.size() > max_chars) {
        return view.substr(0, max_chars - 3) + "...";
    }
    return view;
}

bool ParseWxH(const std::string &s, int &out_w, int &out_h)
{
    if (s.empty()) return false;
    const char *p = s.c_str();
    char *endw = nullptr;
    long w = std::strtol(p, &endw, 10);
    if (!endw || endw == p || (*endw != 'x' && *endw != 'X'))
        return false;
    char *endh = nullptr;
    long h = std::strtol(endw + 1, &endh, 10);
    if (!endh || endh == endw + 1)
        return false;
    if (w < 320 || w > 16384 || h < 240 || h > 16384)
        return false;
    out_w = static_cast<int>(w);
    out_h = static_cast<int>(h);
    return true;
}

std::string ExtractGeometrySize(const std::string &geom, int fallback_w, int fallback_h)
{
    int w = 0, h = 0;
    if (ParseWxH(geom, w, h)) {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%dx%d", w, h);
        return std::string(buf);
    }
    int fw = (fallback_w >= 320 && fallback_w <= 16384) ? fallback_w : 1280;
    int fh = (fallback_h >= 240 && fallback_h <= 16384) ? fallback_h : 720;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%dx%d", fw, fh);
    return std::string(buf);
}

std::string ExtractGeometryPosSuffix(const std::string &geom)
{
    if (geom.empty()) return {};
    const char *p = geom.c_str();
    char *endw = nullptr;
    std::strtol(p, &endw, 10);
    if (!endw || endw == p || (*endw != 'x' && *endw != 'X'))
        return {};
    char *endh = nullptr;
    std::strtol(endw + 1, &endh, 10);
    if (!endh || endh == endw + 1)
        return {};
    if (*endh == '+' || *endh == '-')
        return std::string(endh);
    return {};
}

std::vector<std::pair<std::string, std::string>> ParseExclusiveModeList(const std::string &modelist)
{
    std::vector<std::pair<std::string, std::string>> out;
    const char *p = modelist.c_str();
    int mode_idx = 1;
    while (*p) {
        while (*p && std::isspace(static_cast<unsigned char>(*p)))
            ++p;
        if (!*p)
            break;
        const char *start = p;
        while (*p && !std::isspace(static_cast<unsigned char>(*p)))
            ++p;
        std::string tok(start, static_cast<size_t>(p - start));
        if (!EqualsIcase(tok, "desktop") && !EqualsIcase(tok, "borderless")) {
            int w = 0, h = 0;
            if (ParseWxH(tok, w, h)) {
                int freq = 0;
                size_t at_pos = tok.find('@');
                if (at_pos != std::string::npos) {
                    freq = std::atoi(tok.c_str() + at_pos + 1);
                }
                char label[48];
                if (freq > 0) {
                    std::snprintf(label, sizeof(label), "%dx%d @ %d Hz", w, h, freq);
                } else {
                    std::snprintf(label, sizeof(label), "%dx%d", w, h);
                }
                out.emplace_back(std::to_string(mode_idx), std::string(label));
            }
        }
        ++mode_idx;
    }
    return out;
}

bool LooksLikeFontBytes(const std::vector<uint8_t> &buf)
{
    if (buf.size() < 12) return false;
    return (buf[0] == 0 && buf[1] == 1 && buf[2] == 0 && buf[3] == 0) ||
           std::memcmp(buf.data(), "OTTO", 4) == 0 ||
           std::memcmp(buf.data(), "true", 4) == 0 ||
           std::memcmp(buf.data(), "ttcf", 4) == 0;
}

bool ReadHostFontFile(const std::string &path, std::vector<uint8_t> &out)
{
    if (path.empty()) return false;
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) return false;
    std::streamsize sz = f.tellg();
    if (sz <= 12 || sz > 32 * 1024 * 1024) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)sz);
    if (!f.read(reinterpret_cast<char *>(out.data()), sz)) {
        out.clear();
        return false;
    }
    if (!LooksLikeFontBytes(out)) {
        out.clear();
        return false;
    }
    return true;
}

std::vector<std::string> CandidateSystemFonts(bool bold)
{
    std::vector<std::string> out;
#if defined(_WIN32)
    const char *windir = std::getenv("WINDIR");
    std::string base = (windir && windir[0]) ? std::string(windir) : "C:\\Windows";
    base += "\\Fonts\\";
    if (bold) {
        out.push_back(base + "segoeuib.ttf");
        out.push_back(base + "seguisb.ttf");
        out.push_back(base + "arialbd.ttf");
        out.push_back(base + "tahomabd.ttf");
    } else {
        out.push_back(base + "segoeui.ttf");
        out.push_back(base + "tahoma.ttf");
        out.push_back(base + "arial.ttf");
    }
#elif defined(__APPLE__)
    if (bold) {
        out.push_back("/System/Library/Fonts/Supplemental/Arial Bold.ttf");
        out.push_back("/System/Library/Fonts/Helvetica.ttc");
    } else {
        out.push_back("/System/Library/Fonts/SFNS.ttf");
        out.push_back("/System/Library/Fonts/Helvetica.ttc");
        out.push_back("/System/Library/Fonts/Supplemental/Arial.ttf");
    }
#else
    if (bold) {
        out.push_back("/usr/share/fonts/truetype/noto/NotoSans-Bold.ttf");
        out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf");
        out.push_back("/usr/share/fonts/TTF/DejaVuSans-Bold.ttf");
        out.push_back("/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf");
    } else {
        out.push_back("/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf");
        out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf");
        out.push_back("/usr/share/fonts/TTF/DejaVuSans.ttf");
        out.push_back("/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf");
    }
#endif
    return out;
}

std::vector<std::string> CandidateSystemMonoFonts(bool bold)
{
    std::vector<std::string> out;
#if defined(_WIN32)
    const char *windir = std::getenv("WINDIR");
    std::string base = (windir && windir[0]) ? std::string(windir) : "C:\\Windows";
    base += "\\Fonts\\";
    if (bold) {
        out.push_back(base + "consolab.ttf");
        out.push_back(base + "courbd.ttf");
        out.push_back(base + "CascadiaMono.ttf");
    } else {
        out.push_back(base + "consola.ttf");
        out.push_back(base + "CascadiaMono.ttf");
        out.push_back(base + "lucon.ttf");
        out.push_back(base + "cour.ttf");
    }
#elif defined(__APPLE__)
    if (bold) {
        out.push_back("/System/Library/Fonts/Supplemental/Courier New Bold.ttf");
        out.push_back("/System/Library/Fonts/Menlo.ttc");
    } else {
        out.push_back("/System/Library/Fonts/Menlo.ttc");
        out.push_back("/System/Library/Fonts/Monaco.ttf");
        out.push_back("/System/Library/Fonts/Supplemental/Courier New.ttf");
    }
#else
    if (bold) {
        out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono-Bold.ttf");
        out.push_back("/usr/share/fonts/TTF/DejaVuSansMono-Bold.ttf");
        out.push_back("/usr/share/fonts/truetype/noto/NotoSansMono-Bold.ttf");
        out.push_back("/usr/share/fonts/truetype/liberation/LiberationMono-Bold.ttf");
    } else {
        out.push_back("/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf");
        out.push_back("/usr/share/fonts/TTF/DejaVuSansMono.ttf");
        out.push_back("/usr/share/fonts/truetype/noto/NotoSansMono-Regular.ttf");
        out.push_back("/usr/share/fonts/truetype/liberation/LiberationMono-Regular.ttf");
    }
#endif
    return out;
}

struct SettingDef {
    const char *key;
    const char *label;
    const char *desc;
    int tab; /* 1=Display, 2=Graphics, 3=Audio, 4=Controls, 5=Gameplay/HUD, 6=Accessibility */
    bool display_tx;
    bool snd_restart;
    settings_dep_kind_t dep;
    std::vector<std::pair<const char *, const char *>> choices; /* (value, label) */
};

const std::vector<SettingDef> &GetSettingDefs()
{
    static const std::vector<SettingDef> kDefs = {
        /* Tab 1: Display */
        { "r_renderer", "Rendering Backend", "Switch live between OpenGL and Vulkan", 1, true, false, SETTINGS_DEP_VULKAN_COMPILED,
          { { "opengl", "OpenGL" }, { "vulkan", "Vulkan" } } },
        { "vid_fullscreen", "Display Mode", "Windowed, Borderless Fullscreen, or Exclusive Fullscreen", 1, true, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Windowed" }, { "1", "Borderless Fullscreen" }, { "2", "Exclusive Fullscreen" } } },
        { "vid_resolution", "Resolution", "Window size in Windowed mode or exclusive display mode", 1, true, false, SETTINGS_DEP_RESOLUTION_SELECTABLE,
          {} },
        { "vid_display", "Display Monitor", "Target monitor for windowed and fullscreen placement", 1, true, false, SETTINGS_DEP_ALWAYS,
          {} },
        { "r_noborder", "Borderless Window", "Remove title bar and frame when windowed (Alt+drag to move)", 1, false, false, SETTINGS_DEP_WINDOWED,
          { { "0", "Off" }, { "1", "On (Borderless)" } } },
        { "r_centerWindow", "Center Window", "Center windowed client area inside target monitor work area", 1, false, false, SETTINGS_DEP_WINDOWED,
          { { "0", "Off" }, { "1", "On (Centered)" } } },
        { "r_displayRefresh", "Fullscreen Refresh", "Override exclusive fullscreen refresh rate (0 = desktop / mode default)", 1, true, false, SETTINGS_DEP_EXCLUSIVE_FULLSCREEN,
          { { "0", "Desktop / Auto" }, { "60", "60 Hz" }, { "75", "75 Hz" }, { "120", "120 Hz" }, { "144", "144 Hz" }, { "165", "165 Hz" }, { "240", "240 Hz" }, { "360", "360 Hz" } } },
        { "gl_swapinterval", "Vertical Sync", "Frame presentation pacing (-1 Adaptive, 0 Off, 1 On)", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" }, { "-1", "Adaptive" } } },
        { "r_maxfps", "Frame Rate Cap", "Target client framerate ceiling", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Unlimited" }, { "60", "60 FPS" }, { "120", "120 FPS" }, { "144", "144 FPS" }, { "240", "240 FPS" }, { "360", "360 FPS" } } },
        { "cl_maxfps_unfocused", "Unfocused Frame Cap", "Frame rate ceiling while unfocused in-game (0 = unlimited)", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Unlimited" }, { "15", "15 FPS" }, { "30", "30 FPS" }, { "60", "60 FPS" }, { "120", "120 FPS" } } },
        { "gl_multisamples", "Anti-Aliasing (MSAA)", "Hardware multisample anti-aliasing", 1, true, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "2", "2x MSAA" }, { "4", "4x MSAA" }, { "8", "8x MSAA" } } },
        { "gl_resolution_scale", "Resolution Scale", "Internal 3D render scale (downscale for speed or >100% supersampling)", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.5", "50%" }, { "0.75", "75%" }, { "1.0", "100% (Native)" }, { "1.25", "125%" }, { "1.5", "150% (SSAA)" }, { "2.0", "200% (SSAA)" } } },
        { "r_resolutionscale_filter", "Upscale Filter", "Bilinear smooth, crisp nearest-neighbor, or single-pass Contrast-Adaptive Sharpening (CAS)", 1, false, false, SETTINGS_DEP_RES_SCALE_ENABLED,
          { { "0", "Linear (Smooth)" }, { "1", "Nearest (Crisp)" }, { "2", "CAS Sharpen" } } },
        { "r_taa", "Temporal AA (TAA/TAAU)", "Strictly opt-in Halton-jittered temporal anti-aliasing and sub-native upscaling (default Off)", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Default)" }, { "1", "On (TAA)" } } },
        { "cl_adjustfov", "Aspect / FOV Scaling", "Horizontal vs Hor+/Vert+ widescreen scaling", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Fixed Hor" }, { "1", "Hor+ / Vert+" }, { "2", "Fixed Vert" } } },
        { "r_crop_43", "4:3 Screen Crop", "Frame active gameplay, HUD, menus, and retro displays in true 4:3 with black bars", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On (4:3)" } } },
        { "r_gamma", "Display Gamma", "Live full-scene gamma curve (<1.0 brighter, >1.0 darker)", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.6", "0.6 (Bright)" }, { "0.8", "0.8" }, { "1.0", "1.0 (Default)" }, { "1.2", "1.2" }, { "1.4", "1.4 (Dark)" } } },
        { "r_ignorehwgamma", "Gamma Method", "Safe shader/FBO gamma (recommended) vs legacy OS LUT gamma", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "Shader / FBO (Safe)" }, { "0", "Allow HW Gamma" } } },
        { "cl_gameIcon", "Window / Taskbar Icon", "High-DPI fnTech2 emblem, per-game remake, or installed game icon", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "fnTech2 Emblem" }, { "1", "Game Remake" }, { "2", "Install Icon" } } },
        { "cl_pause_on_unfocus", "Pause When Unfocused", "Automatically pause single-player when window loses focus", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_inhibitScreenSaver", "Keep Screen Awake", "Prevent OS screensaver or display sleep while focused (e.g. gamepad play)", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Allow Sleep)" }, { "1", "On (Keep Awake)" } } },
        { "r_minimizeOnFocusLoss", "Minimize on Focus Loss", "Exclusive fullscreen behavior when clicking another window or monitor", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "-1", "Auto (Single Monitor)" }, { "0", "Never" }, { "1", "Always" } } },
        { "cl_flashWindow", "Flash Taskbar", "Flash taskbar or dock when map loading completes while unfocused", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_vk_present_wait", "Vulkan Present Wait", "Optional VK_KHR_present_wait 1-frame hardware pacing for lower latency", 1, false, false, SETTINGS_DEP_VULKAN_COMPILED,
          { { "0", "Off (Default)" }, { "1", "On (Low Latency)" } } },
        { "r_vk_exclusive_fullscreen", "Vulkan Exclusive Mode", "Opt-in VK_EXT_full_screen_exclusive in exclusive fullscreen (Off = flip-model safe)", 1, true, false, SETTINGS_DEP_VULKAN_COMPILED,
          { { "0", "Off (Flip Model)" }, { "1", "On (Exclusive)" } } },
        { "r_noFastRestart", "Window Reuse on Restart", "Reuse existing window seamlessly during mode changes", 1, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Fast Reuse" }, { "1", "Always Recreate" } } },

        /* Tab 2: Graphics */
        { "gl_texturemode", "Texture Filtering", "Nearest-mipmap pixel-art through Trilinear", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "GL_NEAREST", "Nearest (Retro)" }, { "GL_NEAREST_MIPMAP_LINEAR", "Nearest Mip (Crisp)" },
            { "GL_LINEAR_MIPMAP_NEAREST", "Bilinear" }, { "GL_LINEAR_MIPMAP_LINEAR", "Trilinear" } } },
        { "gl_anisotropy", "Anisotropic Filtering", "Oblique surface texture clarity", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "Off" }, { "2", "2x" }, { "4", "4x" }, { "8", "8x" }, { "16", "16x" } } },
        { "r_shadowmaps", "Dynamic Shadow Maps", "GPU shadow mapping for dynamic lights", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_shadowmaps_classic_dlights", "Classic Q2 Dynamic Shadows", "Cast GPU shadowmaps from classic weapon/explosion dynamic lights", 2, false, false, SETTINGS_DEP_SHADOWMAPS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_lighting_mode", "Lighting Mode", "Classic retail lightmaps, Hybrid auto-Sun + lightmaps, or Realtime dynamic lights & GI", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "classic", "Classic (Baked)" }, { "hybrid", "Hybrid" }, { "realtime", "Realtime" } } },
        { "r_sun_auto", "Automatic Map Sun", "Automatically detect outdoor Sun direction and sky color from BSP & skybox", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Auto" } } },
        { "r_realtime_gi", "Indirect GI Bounce", "Coarse 3D irradiance bounce fill or Tier 2/3 dynamic visibility-aware multi-bounce GI", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Static Grid" }, { "2", "Dynamic Bounce" }, { "3", "Multi-Bounce Ray GI" } } },
        { "r_ssao", "Screen-Space AO", "Optional depth-reconstructed horizon ambient occlusion (off in classic presets)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "SSAO Fast" }, { "2", "GTAO Quality" } } },
        { "r_ssr", "Screen-Space Reflections", "Energy-conserving Forward+ glossy screen-space reflections replacing IBL specular by hit confidence", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Fast (Half-Res)" }, { "2", "Quality (Cone + Temporal)" } } },
        { "r_contact_shadows", "Contact Shadows", "Short-range screen-space micro-occlusion toward the hero Sun/shadow light", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_light_cookies", "Projected Light Cookies", "2D spotlight optics and 360-deg octahedral gobos sampled in lighting and volumetrics", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_light_ies", "IES Photometric Profiles", "IESNA LM-63 architectural candela light distribution profiles", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_coronas", "HDR Light Coronas", "Depth-occluded linear HDR light halos with smooth near-camera fade", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_shadow_vogel_pcf", "Vogel Blue-Noise PCF", "Golden-angle 5-9 tap blue-noise rotated shadow filtering for smoother penumbras", 2, false, false, SETTINGS_DEP_SHADOWMAPS,
          { { "0", "Off (Poisson)" }, { "1", "On (Vogel)" } } },
        { "r_shadow_csm_stable_cascades", "Stable Sun Cascades", "Keep near Sun shadow cascades turn-steady to eliminate edge swimming", 2, false, false, SETTINGS_DEP_SHADOWMAPS,
          { { "0", "Tight Fit" }, { "1", "1 Near" }, { "2", "2 Near (Default)" }, { "3", "All Near" } } },
        { "r_shadow_csm_far_map", "Cached Far Cascade", "Cache the farthest Sun cascade over the whole level for distant shadows", 2, false, false, SETTINGS_DEP_SHADOWMAPS,
          { { "0", "Off" }, { "1", "Cached Far" } } },
        { "r_volumetrics", "Volumetric Lighting & Fog", "Off (zero VRAM), Tier 1 half-res raymarch fallback, or Tier 2/3 compute 3D froxels", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Raymarch (Tier 1)" }, { "2", "3D Froxels (Compute)" } } },
        { "r_volumetric_quality", "Volumetric Quality", "3D froxel grid resolution and Tier 1 raymarch step count", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Low (80x45x48)" }, { "1", "Medium (120x68x64)" }, { "2", "High (160x90x96)" }, { "3", "Ultra (160x90x128)" } } },
        { "r_volumetric_density", "Volumetric Haze Density", "Global atmospheric scattering medium density", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0005", "Subtle" }, { "0.0012", "Balanced" }, { "0.0025", "Atmospheric" }, { "0.005", "Dense" } } },
        { "r_volumetric_intensity", "Volumetric Scatter Intensity", "Overall scattered radiance multiplier with soft exposure ceilings", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.5", "50%" }, { "0.85", "85% (Default)" }, { "1.0", "100%" }, { "1.5", "150%" } } },
        { "r_volumetric_anisotropy", "Volumetric Phase Anisotropy", "Henyey-Greenstein forward-scattering focus for sunbeams and flashlights", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Isotropic (0.0)" }, { "0.4", "Soft (0.4)" }, { "0.62", "Balanced (0.62)" }, { "0.8", "Focused Shafts (0.8)" } } },
        { "r_volumetric_sun_intensity", "Volumetric Sun Shafts", "Outdoor Sun CSM god-ray contribution", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.5", "Subtle" }, { "1.0", "Default" }, { "1.5", "Strong" } } },
        { "r_volumetric_max_distance", "Volumetric Max Distance", "Far frustum range of volumetric light shafts and fog integration", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "1024", "1024 u" }, { "2048", "2048 u (Default)" }, { "3072", "3072 u" }, { "4096", "4096 u" } } },
        { "r_volumetric_max_lights", "Volumetric Max Lights", "Maximum dynamic/shadowed lights evaluated per froxel or raymarch pixel", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "8", "8 Lights" }, { "16", "16 Lights (Default)" }, { "24", "24 Lights" }, { "32", "32 Lights" } } },
        { "r_volumetric_noise", "Volumetric Noise Turbulence", "Animated 3D procedural density modulation inside fog media", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.25", "Subtle" }, { "0.5", "Moderate" }, { "0.85", "Dramatic" } } },
        { "r_volumetric_temporal", "Volumetric Temporal Reprojection", "Temporally stabilize 3D froxels with disocclusion and velocity clamping", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On (Default)" } } },
        { "r_volumetric_fog_replace", "Volumetric Fog Replacement", "Keep faithful Q1RE/Q2RE analytical fog with layered volumetric shafts (0), or replace map global/height fog with true 3D volumetric media (1)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Layered (Faithful Map Fog)" }, { "1", "Replace Q1RE/Q2RE Fog" } } },
        { "r_pbr", "PBR Materials", "Off (legacy byte-identical), Authored PBR packs/.mat/.script only, or Authored + bounded stock synthesis", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Legacy)" }, { "1", "Authored Packs" }, { "2", "Authored + Stock PBR" } } },
        { "r_parallax", "Parallax Occlusion Mapping", "Distance-faded heightmap relief depth on PBR surfaces", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Fast (6-Step)" }, { "2", "Quality (Self-Shadow)" } } },
        { "r_pbr_ibl_strength", "PBR IBL & Probe Strength", "Skybox prefiltered IBL and local box-parallax reflection probe intensity", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.5", "Subtle (50%)" }, { "1.0", "Balanced (100%)" }, { "1.5", "Vivid (150%)" } } },
        { "r_pbr_spec_aa", "PBR Specular Anti-Aliasing", "Toksvig normal-length and geometric curvature roughness filtering to eliminate specular shimmer", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On (Default)" } } },
        { "r_pbr_sss", "PBR Subsurface Scattering", "Approximate wrap-diffuse and back-lit transmission on flesh, foliage, slime, and crystals", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_pbr_clearcoat", "PBR Clearcoat", "Energy-conserving secondary clearcoat lobe for visors, wet surfaces, and painted armor", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_weather_wetness", "Outdoor Weather Wetness", "Sky-gated rain sheen and animated puddle ripples strictly on outdoor exposed surfaces", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_portals", "Portals & Security Cameras", "1-bounce render-to-texture mirrors, linked portals, and live security monitors (0 cost when absent)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_smoke_lighting", "Lit & Absorbing Smoke", "Environment-lit and background-absorbing smoke/dust particles keeping fire/plasma emissive", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_reactive_decals", "Physically Reactive Decals", "Glossy Fresnel blood sheen and rough blast-scorch PBR roughness modulation", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_hdr_scotopic", "Scotopic Dark Adaptation", "Subtle low-light rod-vision desaturation coupled to HDR adapted exposure", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_model_subdivision", "Load-Time Model Subdivision", "Crease-preserving Phong tessellation (4x/16x) preserving exact base collision bounds (reload map)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Stock)" }, { "1", "Level 1 (4x)" }, { "2", "Level 2 (16x)" } } },
        { "r_mipStreaming", "Progressive Mip Streaming", "Stream high-res top mips asynchronously while strictly honoring r_textureMemoryLimit", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Full Load)" }, { "1", "On (Streaming)" } } },
        { "r_decals", "Lit World Decals", "BSP-clipped bullet holes, scorch marks, blaster/rail burns, and blood splatters", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_particles_style", "Particle Style", "1997 square pixels, smooth soft dots, or enhanced procedural GPU atlas", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Classic (1997)" }, { "1", "Soft" }, { "2", "Enhanced" } } },
        { "r_colorPipeline", "Color Pipeline", "Legacy sRGB or scene-referred linear HDR shading and mipgen", 2, false, true, SETTINGS_DEP_ALWAYS,
          { { "legacy", "Legacy (sRGB)" }, { "linear", "Linear HDR" } } },
        { "r_hdrDisplay", "HDR Display Output", "Native scRGB / HDR10 ST 2084 output (Auto follows active monitor OS HDR state)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "SDR (Off)" }, { "1", "HDR (Force On)" }, { "2", "HDR (Auto OS)" } } },
        { "r_hdrOutputPaperWhite", "HDR Paper White", "SDR white reference in nits (Auto syncs with OS SDR brightness slider)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Auto (OS Slider)" }, { "80", "80 nits" }, { "120", "120 nits" }, { "200", "200 nits (Default)" }, { "250", "250 nits" }, { "300", "300 nits" } } },
        { "r_outputDither", "Output Banding Dither", "1-LSB triangular PDF dithering to eliminate dark-scene banding", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_hdrOutputCalibration", "HDR Calibration Screen", "Interactive peak-nits / black-floor and luminance ramp patterns", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Peak & Black Floor" }, { "2", "Linear/sRGB Ramps" } } },
        { "r_depthFade", "Depth-Fade Soft Particles", "Smoothly fade smoke and explosions near world geometry intersections", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_ext_alpha_to_coverage", "MSAA Alpha-to-Coverage", "Anti-alias cutout grates and fences when MSAA is active", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_liquid_quality", "Liquid Quality", "Tiered water, slime, and lava rendering: Classic, Low, Medium (5-mip refraction & flow), High (3D waves, SSR, ripples), Ultra (deferred caustics)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Classic" }, { "1", "Low" }, { "2", "Medium" }, { "3", "High" }, { "4", "Ultra" } } },
        { "r_liquid_lightmaps", "Liquid Lightmaps", "Light and shadow water, slime, and lava using the map's baked lighting (live toggle)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Classic Flat)" }, { "1", "On (Lit & Shadowed)" } } },
        { "r_motionBlur", "Camera Motion Blur", "Depth-reprojected camera motion blur with viewmodel exclusion and fast-turn clamping (HUD crisp)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Low (8 taps)" }, { "2", "Medium (12 taps)" }, { "3", "High (16 taps)" } } },
        { "r_motionBlurStrength", "Motion Blur Strength", "Shutter exposure intensity for camera motion blur", 2, false, false, SETTINGS_DEP_MOTION_BLUR,
          { { "0.25", "Subtle (25%)" }, { "0.5", "Light (50%)" }, { "0.65", "Default (65%)" }, { "1.0", "Cinematic (100%)" }, { "1.5", "Strong (150%)" } } },
        { "r_motionBlurMax", "Motion Blur Velocity Cap", "Maximum blur trail radius during fast flick turns (fraction of viewport)", 2, false, false, SETTINGS_DEP_MOTION_BLUR,
          { { "0.015", "Tight (1.5%)" }, { "0.025", "Moderate (2.5%)" }, { "0.035", "Default (3.5%)" }, { "0.05", "Wide (5.0%)" }, { "0.07", "Maximum (7.0%)" } } },
        { "r_celShadingSteps", "Cel-Shading Lighting Bands", "Quantize model lighting into discrete cel bands", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "2", "2 Bands" }, { "3", "3 Bands" }, { "4", "4 Bands" }, { "6", "6 Bands" }, { "8", "8 Bands" } } },
        { "r_celShadingWorld", "World Cel Outlines", "Depth/edge ink outlines across world geometry", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_surfaceLightProxies", "Surface Light Proxies", "Synthesize subtle dynamic fill lights from glowing classic SURF_LIGHT surfaces", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "cl_playerHighlight", "Player Visibility Quick Mode", "Quick toggle for MP/Co-op player rimlight and stencil outlines", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Rim Glow" }, { "2", "Outline" }, { "3", "Rim + Outline" } } },
        { "r_player_outline_enemy", "Enemy Outline Strength", "Clip-space silhouette outline opacity on enemy players (line-of-sight only)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "0.35", "Subtle (35%)" }, { "0.65", "Medium (65%)" }, { "0.85", "Strong (85%)" }, { "1", "Full (100%)" } } },
        { "r_player_outline_team", "Team / Co-op Outline Strength", "Clip-space silhouette outline opacity on teammates and co-op allies", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "0.35", "Subtle (35%)" }, { "0.65", "Medium (65%)" }, { "0.85", "Strong (85%)" }, { "1", "Full (100%)" } } },
        { "r_player_rimlight_enemy", "Enemy Rimlight Strength", "Single-pass Fresnel edge glow on visible enemies (-1 follows enemy outline)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "-1", "Follow Outline" }, { "0", "Off" }, { "0.35", "Subtle (35%)" }, { "0.65", "Medium (65%)" }, { "1", "Full (100%)" } } },
        { "r_player_rimlight_team", "Team / Co-op Rimlight Strength", "Single-pass Fresnel edge glow on visible allies (-1 follows team outline)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "-1", "Follow Outline" }, { "0", "Off" }, { "0.35", "Subtle (35%)" }, { "0.65", "Medium (65%)" }, { "1", "Full (100%)" } } },
        { "r_player_outline_width", "Player Outline Width", "Screen-space outline thickness in pixels", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "1.0 px (Thin)" }, { "1.5", "1.5 px" }, { "2.5", "2.5 px (Default)" }, { "3.5", "3.5 px" }, { "5", "5.0 px (Bold)" } } },
        { "r_player_outline_team_colors", "Outline Color Mode", "Use team colors in TDM/CTF (co-op allies always use team color) vs relationship colors", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Enemy / Ally" }, { "1", "Team Colors (TDM/CTF)" } } },
        { "r_player_outline_through_walls", "Through-Wall Ally Outlines", "Allow teammate, co-op ally, or spectator outlines to show behind walls", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Line of Sight Only)" }, { "1", "Team, Co-op & Spectators" }, { "2", "Spectators Only" } } },
        { "r_player_outline_occluded_alpha", "Behind-Wall Outline Opacity", "Opacity multiplier for behind-wall outline segments relative to visible segments", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Hidden (0%)" }, { "0.35", "Dim (35%)" }, { "0.55", "Default (55%)" }, { "0.75", "Bright (75%)" }, { "1", "Full (100%)" } } },
        { "r_player_outline_distance_fade", "Outline Distance Taper", "Taper outline width on distant players so silhouettes stay crisp instead of blobby", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Fixed Pixel Width" }, { "1", "Distance Taper (Default)" } } },
        { "r_player_rimlight_power", "Player Rimlight Falloff", "Fresnel grazing exponent for player rimlight (0 disables rimlight)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1.5", "Broad (1.5)" }, { "2.2", "Medium (2.2)" }, { "2.75", "Default (2.75)" }, { "3.75", "Tight (3.75)" }, { "5", "Razor (5.0)" } } },
        { "r_player_rimlight_floor", "Player Rimlight Base Tint", "Minimum center-facing tint floor blended across visible player silhouettes", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Edge Only (0%)" }, { "0.08", "Default (8%)" }, { "0.16", "Medium (16%)" }, { "0.25", "Strong (25%)" } } },
        { "r_pickup_style", "Pickup Item Visibility", "World pickup visibility mode: colored 3D models or Q3A-style simple item sprite icons (Q1/QW/Q2)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Colored (Always)" }, { "2", "Colored (MP Only)" }, { "3", "Simple Icons (Always)" }, { "4", "Simple Icons (MP Only)" } } },
        { "r_pickup_shading_strength", "Item Tint Strength", "Blend strength for colored pickup item shading", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.25", "25%" }, { "0.5", "50%" }, { "0.75", "75%" }, { "1", "100% (Default)" } } },
        { "r_pickup_icon_scale", "Simple Item Icon Scale", "World size multiplier for Q3A-style simple item sprite icons", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.75", "Small (75%)" }, { "1", "Normal (100%)" }, { "1.25", "Large (125%)" }, { "1.5", "Extra Large (150%)" } } },
        { "r_vwep_shading", "Colored Held Weapons", "Single-pass lit color tinting for third-person carried player weapons (Q1/QW/Q2)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Always" }, { "2", "Multiplayer Only" } } },
        { "r_vwep_shading_strength", "Held Weapon Tint Strength", "Blend strength for third-person held weapon shading", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.25", "25%" }, { "0.5", "50%" }, { "0.75", "75%" }, { "1", "100% (Default)" } } },
        { "cl_viewShake", "View Shake Scale", "Scale damage and recoil camera kick (accessibility / competitive)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (0%)" }, { "0.5", "Half (50%)" }, { "1", "Full (100%)" } } },
        { "r_lightmap_nearest", "Nearest Lightmaps", "Disable lightmap filtering for crisp 1997 software-renderer block shading", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Linear (Smooth)" }, { "1", "Nearest (1997)" } } },
        { "gl_bilerp_pics", "2D UI Pic Filtering", "Unfiltered crisp 2D graphics vs bilinear smoothing", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Nearest (Crisp)" }, { "1", "Linear" }, { "2", "Linear + Scrap" } } },
        { "gl_bilerp_chars", "2D Font Filtering", "Unfiltered crisp bitmap characters vs bilinear smoothing", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Nearest (Crisp)" }, { "1", "Linear" } } },
        { "gl_zfix", "Coplanar Z-Fighting Fix", "Hardware depth-bias mitigation for classic overlapping brush models", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "gl_znear", "Near Clip Plane", "Viewmodel near-plane clipping distance (0.5..8.0)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.5", "0.5 (Closest)" }, { "1", "1.0" }, { "2", "2.0 (Default)" }, { "4", "4.0" }, { "8", "8.0" } } },
        { "r_shadowmap_size", "Shadow Map Resolution", "Per-light shadow atlas resolution", 2, false, false, SETTINGS_DEP_SHADOWMAPS,
          { { "256", "256 px" }, { "512", "512 px" }, { "1024", "1024 px" }, { "2048", "2048 px" } } },
        { "r_shadow_filter", "Shadow Filter Quality", "Shadow edge filtering algorithm", 2, false, false, SETTINGS_DEP_SHADOWMAPS,
          { { "0", "Hard" }, { "1", "PCF Soft" }, { "2", "VSM" }, { "3", "EVSM" }, { "4", "PCSS Ultra" } } },
        { "gl_shadows", "Classic Planar Shadows", "Original stencil/planar ground shadows", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" }, { "2", "Fade" } } },
        { "r_clustered_lights", "Clustered Dynamic Lights", "Compute-clustered multi-light shading", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Classic Loop" }, { "1", "Clustered" } } },
        { "gl_bloom", "Bloom Post-Processing", "Soft glow on bright emissive surfaces", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "gl_hdr", "HDR Pipeline", "High dynamic range float scene and tone mapping", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "gl_hdr_tonemap", "HDR Tone Mapper", "HDR highlight compression curve (ACES, AgX, PBR Neutral, Reinhard)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "ACES Filmic" }, { "1", "AgX" }, { "2", "PBR Neutral" }, { "3", "Reinhard" } } },
        { "gl_hdr_auto_exposure", "HDR Auto-Exposure", "Temporal luminance adaptation with 18% middle-gray target", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "gl_color_correction", "Color Grading / Tone Map", "Filmic tone mapping and color LUT", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_dof", "Optical Depth of Field", "Bokeh depth of field on wheels/effects", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_crt", "Retro CRT Filter", "Final-pass CRT scanlines, phosphor mask, curvature, and chroma", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_crt_amount", "CRT Amount", "Blend strength for final-pass CRT emulation", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.25", "25%" }, { "0.5", "50%" }, { "0.75", "75%" }, { "1.0", "100%" } } },
        { "r_crt_scanline_strength", "CRT Scanlines", "Luminance-aware scanline darkening strength", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.35", "Subtle" }, { "0.55", "Default" }, { "0.75", "Strong" }, { "1.0", "Max" } } },
        { "r_crt_mask_strength", "CRT Shadow Mask", "RGB phosphor triad and slot mask strength", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.2", "Subtle" }, { "0.35", "Default" }, { "0.6", "Strong" }, { "1.0", "Max" } } },
        { "r_crt_curvature", "CRT Curvature", "Screen barrel curvature and edge mask amount", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Flat" }, { "0.01", "Default" }, { "0.04", "Mild" }, { "0.08", "Classic" }, { "0.15", "Curved" } } },
        { "r_crt_chromatic", "CRT Chromatic Aberration", "Radial red/blue edge separation in texels", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.75", "Subtle" }, { "1.35", "Default" }, { "2.5", "Strong" }, { "4.0", "Heavy" } } },
        { "r_signal_ntsc", "Analog Video Signal", "Composable YIQ chroma subsampling and NTSC composite dot-crawl", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (RGB/VGA)" }, { "1", "S-Video (YIQ)" }, { "2", "NTSC Composite" } } },
        { "r_signal_ntsc_strength", "Analog Signal Strength", "Blend strength for S-Video / NTSC composite chroma filtering", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.25", "25%" }, { "0.5", "50%" }, { "0.75", "75% (Default)" }, { "1.0", "100%" } } },
        { "r_display_lcd", "1998 TFT/LCD Display", "Active-matrix RGB subpixel grid, 18-bit RGB666 FRC dither, and motion ghosting", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_display_lcd_grid", "LCD Subpixel Grid", "RGB vertical subpixel triad and inter-pixel gate matrix visibility", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.25", "Subtle" }, { "0.45", "Default" }, { "0.75", "Strong" }, { "1.0", "Max" } } },
        { "r_display_lcd_ghosting", "LCD Motion Ghosting", "1998 TFT panel pixel response persistence trail", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.2", "Fast" }, { "0.35", "Default" }, { "0.6", "Vintage" }, { "0.8", "Heavy" } } },
        { "r_display_mono", "Monochrome CRT Phosphor", "Monochrome Amber (P3), Green (P1), or White (P4) CRT phosphor display", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Amber (P3)" }, { "2", "Green (P1)" }, { "3", "White (P4)" } } },
        { "r_display_mono_persistence", "Phosphor Persistence", "Temporal phosphor afterglow trail behind moving bright objects", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.25", "Short" }, { "0.45", "Default" }, { "0.7", "Long" }, { "0.85", "Heavy" } } },
        { "r_voodoo", "3dfx Voodoo2 Mode", "16-bit RGB565 dither, 22-bit 4x1 DAC post-filter, and 3dfx RAMDAC gamma", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_voodoo_dither", "Voodoo2 Dithering", "SST-2 RGB565 ordered dithering pattern", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "4x4 SST-2" }, { "2", "2x2 Coarse" } } },
        { "r_voodoo_filter", "Voodoo2 22-bit DAC Filter", "4x1 horizontal video DAC reconstruction strength", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off (16-bit)" }, { "0.5", "50%" }, { "1.0", "100% (22-bit)" } } },
        { "r_voodoo_gamma", "Voodoo2 RAMDAC Gamma", "3dfx hardware gamma LUT lift (1.0 = neutral, 1.3 = SSTV2)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "1.0", "1.0 (Neutral)" }, { "1.15", "1.15" }, { "1.3", "1.3 (3dfx)" }, { "1.5", "1.5" }, { "1.7", "1.7 (Bright)" } } },
        { "r_voodoo_res_height", "Voodoo2 Virtual Resolution", "Aspect-preserving virtual framebuffer height for dither & DAC grain", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Native" }, { "480", "480p (640x480)" }, { "600", "600p (800x600)" }, { "768", "768p (1024x768 SLI)" } } },
        { "r_retro_software", "1997 Software Mode", "Authentic ref_soft 256-color active-game palette quantization and ordered dithering", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_retro_software_palette", "Software Color Quantization", "Quantize through active game 256-color palette LUT or RGB565", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "16-bit RGB565" }, { "1", "256-Color Palette" } } },
        { "r_retro_software_dither", "Software Dithering", "Ordered dithering pattern before palette/color lookup", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "4x4 Bayer" }, { "2", "2x2 Coarse" } } },
        { "r_retro_software_res_height", "Software Virtual Resolution", "Aspect-preserving virtual framebuffer height for ref_soft pixels", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Native" }, { "240", "240p (320x240 DOS)" }, { "360", "360p" }, { "480", "480p (640x480)" }, { "600", "600p (800x600)" } } },
        { "r_psx", "PlayStation 1 (PSX) Mode", "GTE vertex snapping, affine UV texture swim, and 15-bit RGB555 Bayer dithering", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_psx_snap", "PSX Vertex Snapping", "Snap 3D geometry vertices to coarse virtual screen pixels (GTE integer wobble)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_psx_affine", "PSX Affine Texture Swim", "Blend between perspective-correct and affine (noperspective) UVs", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off" }, { "0.35", "Subtle" }, { "0.75", "Default" }, { "1.0", "Full Affine" } } },
        { "r_psx_dither", "PSX 15-bit Dithering", "RGB555 4x4 Bayer ordered dithering", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On (RGB555)" } } },
        { "r_psx_res_height", "PSX Virtual Resolution", "Aspect-preserving virtual grid height for GTE vertex snap and pixels", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Native" }, { "240", "240p (320x240)" }, { "360", "360p" }, { "480", "480p" } } },
        { "r_lerpmodels", "Model Frame Interpolation", "Smoothly interpolate alias/skeletal keyframes (Off = choppy PSX/Quake stepping)", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Stepped)" }, { "1", "On (Smooth)" } } },
        { "r_n64", "Nintendo 64 (N64) Mode", "3-point barycentric texture filtering, Magic Square RGB555 dither, and VI anti-alias blur", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_n64_3point", "N64 3-Point Texture Filter", "Authentic 3-texel barycentric triangle filtering in 3D world and entity shaders", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_n64_vi_blur", "N64 VI Anti-Alias Blur", "Horizontal 5-tap dedither and soft vertical Video Interface filter strength", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Off (Raw RDP)" }, { "0.5", "50%" }, { "0.85", "85% (Default)" }, { "1.0", "100% (Soft VI)" } } },
        { "r_n64_dither", "N64 Magic Square Dither", "15-bit RGB555 quantization with N64 RDP 4x4 Magic Square matrix", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_n64_res_height", "N64 Virtual Resolution", "Aspect-preserving virtual framebuffer height for VI blur and RDP dither", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Native" }, { "240", "240p (320x240)" }, { "360", "360p" }, { "480", "480p (Expansion Pak)" } } },
        { "gl_waterwarp", "Underwater Screen Warp", "Classic underwater sinusoidal distortion", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "gl_polyblend", "Screen Tint Blending", "Underwater, powerup, and damage tinting", 2, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },

        /* Tab 3: Audio */
        { "s_enable", "Sound Engine", "Audio mixer backend (OpenAL Soft or Software DMA)", 3, false, true, SETTINGS_DEP_ALWAYS,
          { { "0", "Disabled" }, { "1", "Software DMA" }, { "2", "OpenAL Soft" } } },
        { "al_device", "Audio Output Device", "Live playback endpoint (switches seamlessly on OpenAL Soft)", 3, false, false, SETTINGS_DEP_OPENAL,
          {} },
        { "s_alOutputMode", "Speaker Output Mode", "Target playback layout (Auto, Headphones, Speakers, Quad, 5.1, 6.1, 7.1)", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "auto", "Auto" }, { "headphones", "Headphones" }, { "speakers", "Speakers (Stereo)" },
            { "quad", "Quad (4.0)" }, { "5.1", "5.1 Surround" }, { "6.1", "6.1 Surround" }, { "7.1", "7.1 Surround" } } },
        { "al_hrtf", "HRTF 3D Audio", "Headphone binaural spatialization (Off, Auto-Detect, or Force)", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0", "Off" }, { "1", "Auto" }, { "2", "Force Headphones" } } },
        { "s_alHrtfId", "HRTF Profile", "Named OpenAL Soft binaural HRTF dataset (.mhr profile)", 3, false, false, SETTINGS_DEP_OPENAL,
          {} },
        { "s_alOutputLimiter", "Output Limiter", "OpenAL Soft master soft limiter preventing multi-explosion clipping", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0", "Off" }, { "1", "On (Default)" } } },
        { "s_volume", "Master Volume", "Sound effects output gain", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Mute" }, { "0.1", "10%" }, { "0.2", "20%" }, { "0.3", "30%" }, { "0.4", "40%" },
            { "0.5", "50%" }, { "0.6", "60%" }, { "0.7", "70%" }, { "0.8", "80%" }, { "0.9", "90%" }, { "1.0", "100%" } } },
        { "s_dialogueVolume", "Dialogue Volume", "Independent gain scaling for spoken dialogue and briefings", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Mute" }, { "0.5", "50%" }, { "0.75", "75%" }, { "1.0", "100% (Default)" },
            { "1.25", "125%" }, { "1.5", "150%" }, { "2.0", "200%" } } },
        { "s_dialogueDucking", "Dialogue Ducking", "Gently dip world SFX and music while spoken dialogue plays", 3, false, false, SETTINGS_DEP_DIALOGUE_DUCKING,
          { { "0.0", "Off" }, { "0.25", "Subtle (-2.5 dB)" }, { "0.35", "Default (-3.7 dB)" }, { "0.5", "Strong (-6 dB)" } } },
        { "ogg_volume", "Music Volume", "Soundtrack playback gain (OGG / FLAC / Opus / MP3 / WAV / MIDI / ADP)", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.0", "Mute" }, { "0.1", "10%" }, { "0.2", "20%" }, { "0.3", "30%" }, { "0.4", "40%" },
            { "0.5", "50%" }, { "0.6", "60%" }, { "0.7", "70%" }, { "0.8", "80%" }, { "0.9", "90%" }, { "1.0", "100%" } } },
        { "cl_subtitles", "Dialogue Subtitles", "Universal playback-driven subtitles and closed captions", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Dialogue Only" }, { "2", "Dialogue + SFX Captions" } } },
        { "cl_subtitles_directional", "Directional Captions", "Show < / > off-screen direction cues on spatial SFX captions", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "ogg_enable", "Music Playback", "Enable soundtrack streaming", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "s_musicFadeMs", "Music Fade Time", "Smooth fade duration on track switches, pause, and focus loss", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Instant (0 ms)" }, { "150", "150 ms" }, { "250", "250 ms (Default)" }, { "400", "400 ms" } } },
        { "s_asyncStreamDecode", "Async Stream Decoding", "Decode soundtrack blocks on background worker threads to prevent hitches", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Main Thread)" }, { "1", "On (Worker Lookahead)" } } },
        { "s_asyncSfxPreload", "Parallel SFX Preload", "Decode level SFX in parallel across background worker threads", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Sequential)" }, { "1", "On (Parallel Workers)" } } },
        { "ogg_shuffle", "Shuffle Soundtrack", "Randomize discovered music tracks during gameplay", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "ogg_ignoretrack0", "Keep Music on Track 0", "Continue playing soundtrack on maps that request track 0", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "ogg_showtrack", "Now Playing Indicator", "Show track name toast or corner badge when music plays", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "Toast" }, { "2", "Always On" } } },
        { "al_reverb", "OpenAL EFX Reverb", "Per-map spatial environmental reverb", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0", "Off" }, { "1", "On" } } },
        { "s_alAudioZones", "BSP Acoustic Zones", "Use precompiled .azb room acoustic zones when available", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0", "Off (Ray Probe)" }, { "1", "On (.azb + Fallback)" } } },
        { "s_alOcclusion", "Wall & Liquid Occlusion", "Ray-traced low-pass muffling behind walls, doors, and liquids", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0", "Off" }, { "1", "On" } } },
        { "s_alOcclusionStrength", "Occlusion Strength", "Intensity of wall and door sound muffling", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0.5", "50% (Subtle)" }, { "1.0", "100% (Default)" }, { "1.5", "150% (Strong)" }, { "2.0", "200% (Max)" } } },
        { "s_alAirAbsorption", "Air Absorption", "Distance-based high-frequency rolloff through air (OpenAL EFX)", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0.0", "Off" }, { "1.0", "1.0 (Natural)" }, { "2.0", "2.0 (Default)" }, { "4.0", "4.0 (Strong)" } } },
        { "s_underwater", "Underwater Audio Filter", "Low-pass muffling while submerged", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "s_doppler", "Doppler Pitch Shift", "Velocity-based pitch shift on moving entities and projectiles", 3, false, false, SETTINGS_DEP_OPENAL,
          { { "0", "Off" }, { "1", "On" } } },
        { "s_bsp_soundpos", "BSP Brush Sound Origin", "Nearest-point AABB vs classic midpoint on doors & machinery", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Classic Center" }, { "1", "Nearest Point" } } },
        { "s_memoryBudgetMB", "Audio Memory Budget", "Maximum resident sample cache before LRU idle eviction", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Unlimited" }, { "16", "16 MB" }, { "32", "32 MB" }, { "64", "64 MB" }, { "128", "128 MB" } } },
        { "s_auto_focus", "Background Audio", "Pause sound & music when window loses focus or minimizes", 3, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Always Play" }, { "1", "When Visible" }, { "2", "When Focused" } } },

        /* Tab 4: Controls */
        { "sensitivity", "Mouse Sensitivity", "Aim turning speed multiplier", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.5", "0.5" }, { "1", "1.0" }, { "1.5", "1.5" }, { "2", "2.0" }, { "2.5", "2.5" },
            { "3", "3.0" }, { "4", "4.0" }, { "5", "5.0" }, { "6", "6.0" }, { "8", "8.0" }, { "10", "10.0" } } },
        { "m_invert_y", "Invert Mouse Y", "Flip vertical mouse look direction", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "m_autosens", "FOV Auto-Sensitivity", "Scale aim sensitivity automatically with FOV", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "m_filter", "Mouse View Filter", "Multi-sample moving-average smoothing", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "2-Sample" }, { "3", "3-Sample" }, { "4", "4-Sample" } } },
        { "in_lateLook", "Presentation Late Look", "Opt-in cosmetic-only low-latency view angle update (off by default)", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Default)" }, { "1", "On (Cosmetic)" } } },
        { "cl_mouseAccelStyle", "Mouse Accel Curve", "Classic Q2, rate power, or CPI/Quake Live curve", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Classic" }, { "1", "Rate Power" }, { "2", "CPI / QL" } } },
        { "cl_crouch_toggle", "Crouch Mode", "Hold or toggle crouch on key/button press", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Hold" }, { "1", "Toggle" } } },
        { "cl_sprint_toggle", "Walk / Sprint Toggle", "Hold or toggle speed modifier on key/button press", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Hold" }, { "1", "Toggle" } } },
        { "in_gamepad", "SDL3 Gamepad Input", "Enable automatic controller discovery and play", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "in_gamepadIndex", "Active Controller", "Select which connected SDL3 controller drives input", 4, false, false, SETTINGS_DEP_GAMEPAD,
          {} },
        { "in_gamepadAutoHandover", "Multi-Pad Auto-Handover", "Switch active control to the last-used controller while filtering virtual remapper twins", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off (Fixed Index)" }, { "1", "On (Last Used)" } } },
        { "in_gamepadDisconnectPause", "Auto-Pause on Disconnect", "Automatically pause single-player when the active controller disconnects", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On (Single-Player)" } } },
        { "ui_prompt_style", "Button Prompt Glyphs", "Auto-detect active controller family or force prompt icons", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "auto", "Auto-Detect" }, { "kbm", "Keyboard / Mouse" }, { "xbox", "Xbox" },
            { "playstation", "PlayStation" }, { "nintendo", "Nintendo" }, { "deck", "Steam Deck" } } },
        { "ui_onScreenKeyboard", "On-Screen Keyboard", "Retained software keyboard for controller, touch, or console text input", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Never" }, { "1", "Auto (Controller / Touch)" }, { "2", "Always" } } },
        { "in_touchscreen", "Touchscreen Input", "Route SDL3 touch taps and drags to menus, console, and on-screen keyboard", 4, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_layout", "Stick Layout Preset", "Modern, Southpaw, Legacy, or native Flick Stick + Gyro", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Modern" }, { "1", "Southpaw" }, { "2", "Legacy" }, { "3", "Flick Stick" } } },
        { "joy_deadzone_left", "Left Stick Deadzone", "Radial inner deadzone for movement stick", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.05", "5%" }, { "0.10", "10%" }, { "0.15", "15%" }, { "0.20", "20%" }, { "0.25", "25%" }, { "0.30", "30%" } } },
        { "joy_deadzone_right", "Right Stick Deadzone", "Radial inner deadzone for aim stick", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.05", "5%" }, { "0.10", "10%" }, { "0.15", "15%" }, { "0.20", "20%" }, { "0.25", "25%" }, { "0.30", "30%" } } },
        { "joy_outer_deadzone", "Outer Rim Margin", "Outer stick margin so worn sticks still reach 100% speed", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.0", "0%" }, { "0.05", "5%" }, { "0.10", "10%" }, { "0.15", "15%" } } },
        { "joy_axial_deadzone", "Axial Deadzone", "Optional per-axis cardinal snap deadzone", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.0", "Off (Radial)" }, { "0.05", "5%" }, { "0.10", "10%" }, { "0.15", "15%" } } },
        { "joy_response_curve", "Stick Response Curve", "Power curve exponent (1.0 linear, 1.7 precision default)", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "1.0", "1.0 (Linear)" }, { "1.4", "1.4" }, { "1.7", "1.7 (Default)" }, { "2.0", "2.0" }, { "2.5", "2.5" } } },
        { "joy_yawspeed", "Stick Yaw Speed", "Horizontal stick turn speed (degrees/sec)", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "120", "120 deg/s" }, { "180", "180 deg/s" }, { "220", "220 deg/s" }, { "280", "280 deg/s" }, { "360", "360 deg/s" } } },
        { "joy_pitchspeed", "Stick Pitch Speed", "Vertical stick look speed (degrees/sec)", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "100", "100 deg/s" }, { "140", "140 deg/s" }, { "160", "160 deg/s" }, { "200", "200 deg/s" }, { "260", "260 deg/s" } } },
        { "joy_outer_boost", "Outer-Rim Turn Boost", "Extra turn acceleration at full stick deflection", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "1.0", "Off (1.0x)" }, { "1.3", "1.3x" }, { "1.6", "1.6x (Default)" }, { "2.0", "2.0x" }, { "2.5", "2.5x" } } },
        { "joy_flick_time", "Flick Stick Snap Time", "Smooth flick duration when Flick Stick layout is active", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.05", "50 ms (Fast)" }, { "0.10", "100 ms (Default)" }, { "0.15", "150 ms" }, { "0.20", "200 ms (Smooth)" } } },
        { "joy_invert_pitch", "Invert Controller Pitch", "Flip vertical right-stick aim direction", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_gyro_mode", "Gyro Aiming Mode", "Native SDL3 motion aiming activation mode", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "Always On" }, { "2", "Hold to Enable" }, { "3", "Ratchet (Hold Off)" }, { "4", "Toggle" } } },
        { "joy_gyro_space", "Gyro Reference Space", "Gravity-aligned world vertical yaw vs controller local axes", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Player (Gravity)" }, { "1", "Controller Local" } } },
        { "joy_gyro_sens", "Gyro Sensitivity (RWS)", "Real-World Scale turn ratio (2.0x = 90 deg real -> 180 deg game)", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "1.0", "1.0x RWS" }, { "1.5", "1.5x RWS" }, { "2.0", "2.0x RWS" }, { "2.5", "2.5x RWS" },
            { "3.0", "3.0x RWS" }, { "4.0", "4.0x RWS" }, { "5.0", "5.0x RWS" } } },
        { "joy_gyro_pitch_scale", "Gyro Pitch Ratio", "Vertical sensitivity relative to horizontal RWS", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.5", "50%" }, { "0.75", "75% (Default)" }, { "1.0", "100% (1:1)" } } },
        { "joy_gyro_tightening", "Gyro Tremor Tightening", "Subtle low-speed steadiness filter (0 = pure raw)", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off (Raw)" }, { "2", "2 deg/s" }, { "4", "4 deg/s" }, { "8", "8 deg/s" } } },
        { "joy_gyro_autocal", "Gyro Auto-Calibration", "Continuously remove stationary drift when controller rests", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_gyro_touchpad", "Touchpad Gyro Control", "Use DualSense / Steam Deck capacitive touch for gyro enable/ratchet", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_rumble", "Controller Haptics", "Combat-event and audio-envelope tactile vibration", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_rumble_scale", "Haptics Intensity", "Overall rumble motor strength multiplier", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.25", "25%" }, { "0.5", "50%" }, { "0.75", "75%" }, { "1.0", "100%" }, { "1.25", "125%" } } },
        { "joy_trigger_rumble", "Impulse Trigger Haptics", "Directional Xbox / SDL3 trigger motor kick on fire & hits", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_rumble_audio", "Audio-Envelope Fallback", "Low-frequency sound-driven haptics for custom mods", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },
        { "joy_rumble_gyro_dampen", "Gyro Rumble Dampening", "Scale down rumble while gyro aiming to keep aim rock-steady", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0.0", "0% (Full Silence)" }, { "0.25", "25% (Default)" }, { "0.5", "50%" }, { "1.0", "100% (No Dampen)" } } },
        { "joy_led", "Controller RGB Lightbar", "Reflect player health, damage flashes, and underwater state on DualSense/DS4 LED", 4, false, false, SETTINGS_DEP_GAMEPAD,
          { { "0", "Off" }, { "1", "On" } } },

        /* Tab 5: Gameplay & HUD */
        { "ui_hud_mode", "HUD Style", "Classic retail HUD or optional modern RmlUi overlay", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "classic", "Classic" }, { "modern", "Modern" }, { "minimal", "Minimal" }, { "competitive", "Competitive" } } },
        { "scr_hud_aspect", "HUD Aspect Anchor", "Constrain HUD inside a centered safe frame on 21:9 / 32:9 ultrawide displays while keeping 3D full-width", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "auto", "Auto (16:9 on Ultrawide)" }, { "4:3", "4:3 Centered" }, { "16:9", "16:9 Centered" }, { "21:9", "21:9 Centered" }, { "full", "Full Display Width" } } },
        { "cl_hud_squeezedigits", "4-Digit HUD Auto-Squeeze", "Auto-squeeze 4+ digit HUD counters cleanly into classic 3-digit slots", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "On (Default)" }, { "0", "Off (Classic Clip)" } } },
        { "cl_gun", "Weapon Viewmodel", "Show, hide, or draw first-person weapon model cleanly", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Hidden" }, { "1", "Visible" }, { "2", "Always Visible" } } },
        { "hand", "Weapon Handedness", "Right-handed, left-handed, or centered weapon placement", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Right" }, { "1", "Left" }, { "2", "Center" } } },
        { "cl_gunfov", "Weapon Viewmodel FOV", "Independent first-person weapon FOV (synced with r_gunfov)", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Match World FOV" }, { "60", "60 deg" }, { "75", "75 deg" }, { "90", "90 deg (Default)" }, { "100", "100 deg" }, { "110", "110 deg" } } },
        { "cl_gun_x", "Weapon Offset X (Forward)", "Adjust first-person weapon forward/backward depth", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "-4", "-4" }, { "-2", "-2" }, { "0", "0 (Default)" }, { "2", "+2" }, { "4", "+4" } } },
        { "cl_gun_y", "Weapon Offset Y (Side)", "Adjust first-person weapon horizontal offset", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "-4", "-4" }, { "-2", "-2" }, { "0", "0 (Default)" }, { "2", "+2" }, { "4", "+4" } } },
        { "cl_gun_z", "Weapon Offset Z (Height)", "Adjust first-person weapon vertical offset", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "-4", "-4" }, { "-2", "-2" }, { "0", "0 (Default)" }, { "2", "+2" }, { "4", "+4" } } },
        { "cl_gunalpha", "Weapon Opacity", "Transparency of first-person weapon model", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.25", "25%" }, { "0.5", "50%" }, { "0.75", "75%" }, { "1", "100% (Opaque)" } } },
        { "bobskip", "Disable View Bob", "Eliminate walking view/weapon bobbing for comfort", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Classic Bob)" }, { "1", "On (Steady Camera)" } } },
        { "cl_crosshair_vector", "Procedural Vector Crosshair", "Resolution-independent GPU SDF vector crosshair across OpenGL & Vulkan", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Classic Pic)" }, { "1", "Cross" }, { "2", "Dot" }, { "3", "Circle" }, { "4", "T-Shape" }, { "5", "Bracket" } } },
        { "cl_crosshair_size", "Vector Crosshair Size", "Arm length or diameter of procedural vector crosshair", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "4", "4 px" }, { "6", "6 px" }, { "8", "8 px (Default)" }, { "12", "12 px" }, { "16", "16 px" }, { "24", "24 px" } } },
        { "cl_crosshair_thickness", "Vector Crosshair Thickness", "Stroke width of procedural vector crosshair", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "1 px" }, { "2", "2 px (Default)" }, { "3", "3 px" }, { "4", "4 px" }, { "6", "6 px" } } },
        { "cl_crosshair_gap", "Vector Crosshair Gap", "Center gap around aim point", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "0 px" }, { "2", "2 px" }, { "4", "4 px (Default)" }, { "6", "6 px" }, { "10", "10 px" } } },
        { "cl_crosshair_outline", "Vector Crosshair Outline", "Dark contrast outline around vector crosshair", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "1 px (Default)" }, { "2", "2 px" }, { "3", "3 px" } } },
        { "cl_crosshair_color", "Vector Crosshair Color", "Base tint color of procedural vector crosshair", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "#38f278", "Green" }, { "#ffffff", "White" }, { "#38bdf8", "Cyan" }, { "#facc15", "Yellow" }, { "#f59e0b", "Amber" }, { "#ef4444", "Red" }, { "#e879f9", "Magenta" } } },
        { "cl_crosshair_alpha", "Vector Crosshair Opacity", "Opacity of procedural vector crosshair", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.5", "50%" }, { "0.75", "75%" }, { "0.95", "95% (Default)" }, { "1.0", "100%" } } },
        { "cl_crosshair_health_tint", "Vector Crosshair Health Tint", "Shift vector crosshair color from green to red as health drops", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "cl_crosshair_hit_pulse", "Vector Crosshair Hit Pulse", "Briefly expand and flash vector crosshair on hit confirmation", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On (Default)" } } },
        { "scr_showfps", "HUD FPS Counter", "Show live frames-per-second counter inside HUD safe frame", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "scr_showframetime", "HUD Frame Time (ms)", "Show smoothed frame time in milliseconds", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "scr_showspeed", "HUD Speedometer (ups)", "Show horizontal movement velocity across Q1 & Q2 profiles", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "scr_showtimer", "HUD Level Timer", "Show elapsed level timer (MM:SS.d)", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "scr_showkills", "HUD Kills & Secrets", "Show monster kills and secrets telemetry across profiles", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "r_screenshot_timestamp", "Auto-Named Screenshots", "Save automatic screenshots as <profile>_<map>_YYYY-MM-DD_HH-MM-SS.png", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "On (Timestamped)" }, { "0", "Off (Legacy quakeXXX)" } } },
        { "cl_weapon_bar", "Weapon Bar Mode", "Weapon switcher strip layout", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Disabled" }, { "1", "Static Left" }, { "2", "Static Right" },
            { "3", "Static Center" }, { "4", "Timed Q3" }, { "5", "Timed Q2R" } } },
        { "ch_scale", "Crosshair Scale", "Crosshair size multiplier", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.5", "0.5x" }, { "0.75", "0.75x" }, { "1", "1.0x" }, { "1.25", "1.25x" }, { "1.5", "1.5x" }, { "2", "2.0x" } } },
        { "ch_health", "Color Crosshair by Health", "Tint crosshair as player health drops", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "cl_run", "Always Run", "Default movement speed without holding Shift", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Walk Default" }, { "1", "Always Run" } } },
        { "cl_loadpaused", "Pause on Save / Level Load", "Prevent unfair hits during load or wait for keypress after load", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (Retail)" }, { "1", "Pause During Load" }, { "2", "Pause Until Keypress" } } },
        { "sv_map_fixes", "Classic Map Entity Fixes", "Opt-in CRC-verified fixes for known retail campaign map bugs", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off (1997 Vanilla)" }, { "1", "On (CRC-Verified)" } } },
        { "sv_quicksave_slots", "Rotating Quicksave Slots", "Number of rolling quicksave backups kept on disk", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "1 Slot" }, { "3", "3 Slots (Default)" }, { "5", "5 Slots" }, { "10", "10 Slots" } } },
        { "sv_autosave_slots", "Rotating Autosave Slots", "Number of rolling autosave backups kept on disk", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "1 Slot" }, { "3", "3 Slots (Default)" }, { "5", "5 Slots" } } },
        { "fs_mod_config_isolation", "Per-Mod Config Isolation", "Keep mod keybinds and settings separate from the base game", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "1", "Isolated (Default)" }, { "0", "Shared Base Config" } } },
        { "con_retained", "Console Presentation", "Retained RmlUi pull-down console with live completion card or classic character console", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Classic" }, { "1", "Modern (Retained)" } } },
        { "con_completionPopup", "Console Completion Popup", "Live floating command and CVar completion card while typing in the console", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Tab Only" }, { "1", "Live Popup" } } },
        { "con_scrollSmooth", "Smooth Console Scroll", "Exponentially damped scrollback interpolation in the retained console", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Instant" }, { "1", "Smooth" } } },
        { "con_scrollLines", "Console Wheel Scroll", "Number of lines scrolled per mouse wheel notch in the console", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "2", "2 Lines" }, { "4", "4 Lines" }, { "6", "6 Lines (Default)" }, { "10", "10 Lines" }, { "16", "16 Lines" } } },
        { "con_height", "Console Height", "Default pull-down fraction of the viewport height", 5, false, false, SETTINGS_DEP_ALWAYS,
          { { "0.25", "25% (Compact)" }, { "0.4", "40%" }, { "0.5", "50% (Default)" }, { "0.75", "75%" }, { "1.0", "100% (Full)" } } },

        /* Tab 6: Accessibility */
        { "ui_text_scale", "Text Size", "Independent typography scaling (100% - 200%)", 6, false, false, SETTINGS_DEP_ALWAYS,
          { { "100", "100%" }, { "125", "125%" }, { "150", "150%" }, { "175", "175%" }, { "200", "200%" } } },
        { "ui_reduced_motion", "Reduced Motion", "Disable UI transitions and motion accents", 6, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "ui_reduced_flashing", "Reduced Flashing", "Suppress high-frequency visual flashes", 6, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
        { "ui_opaque_backing", "Opaque Menu Backing", "Replace translucent backdrop with solid dark scrim", 6, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Translucent" }, { "1", "Opaque" } } },
        { "ui_high_contrast", "High Contrast Mode", "Solid black backing with bold focus borders", 6, false, false, SETTINGS_DEP_ALWAYS,
          { { "0", "Off" }, { "1", "On" } } },
    };
    return kDefs;
}

std::string LookupSettingDesc(const std::string &key)
{
    static const std::unordered_map<std::string, std::string> kMap = []() {
        std::unordered_map<std::string, std::string> m;
        const auto &defs = GetSettingDefs();
        m.reserve(defs.size() * 2);
        for (const auto &def : defs) {
            if (def.key && def.desc)
                m.emplace(ToLowerAscii(def.key), std::string(def.desc));
        }
        return m;
    }();
    auto it = kMap.find(ToLowerAscii(key));
    return (it != kMap.end()) ? it->second : std::string();
}

class FnSystemInterface final : public Rml::SystemInterface {
public:
    explicit FnSystemInterface(const HostCallbacks &host) : host_(host) {}

    double GetElapsedTime() override
    {
        return host_.get_time_sec ? host_.get_time_sec() : 0.0;
    }

    bool LogMessage(Rml::Log::Type type, const Rml::String &message) override
    {
        if (host_.log) {
            int lvl = 0;
            if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT) lvl = 2;
            else if (type == Rml::Log::LT_WARNING) lvl = 1;
            host_.log(lvl, message.c_str());
        }
        return true;
    }

    void SetClipboardText(const Rml::String &text) override
    {
        if (host_.set_clipboard) host_.set_clipboard(text);
    }

    void GetClipboardText(Rml::String &text) override
    {
        if (host_.get_clipboard) text = host_.get_clipboard();
        else text.clear();
    }

private:
    const HostCallbacks &host_;
};

class FnFileInterface final : public Rml::FileInterface {
public:
    struct PrefetchCache {
        std::mutex mu;
        std::unordered_map<std::string, std::string> files;
        std::unordered_set<std::string> inflight;
        std::atomic<bool> alive{ true };
    };

    explicit FnFileInterface(const HostCallbacks &host)
        : host_(host), cache_(std::make_shared<PrefetchCache>()) {}

    ~FnFileInterface() override
    {
        if (cache_) cache_->alive.store(false, std::memory_order_release);
    }

    void QueueAsyncPrefetch(const std::string &vpath)
    {
        std::string norm = NormalizePath(vpath);
        if (!IsSafeVirtualPath(norm) || !cache_) return;
        {
            std::lock_guard<std::mutex> lk(cache_->mu);
            if (cache_->files.count(norm) || cache_->inflight.count(norm)) return;
            cache_->inflight.insert(norm);
        }

        struct AsyncJob {
            std::shared_ptr<PrefetchCache> cache;
            std::string path;
            std::function<bool(const std::string &, std::string &)> load_vfs;
        };
        auto *job = new AsyncJob{ cache_, norm, host_.load_vfs_file };

        auto worker = [](void *ctx) {
            std::unique_ptr<AsyncJob> j(static_cast<AsyncJob *>(ctx));
            if (!j || !j->cache || !j->cache->alive.load(std::memory_order_acquire)) return;
            std::string data;
            bool ok = false;
            if (j->load_vfs && j->load_vfs(j->path, data)) {
                ok = true;
            } else if (const auto *asset = embedded::Find(j->path.c_str())) {
                data.assign(reinterpret_cast<const char *>(asset->data), asset->size);
                ok = true;
            }
            if (!j->cache->alive.load(std::memory_order_acquire)) return;
            std::lock_guard<std::mutex> lk(j->cache->mu);
            j->cache->inflight.erase(j->path);
            if (ok) j->cache->files[j->path] = std::move(data);
        };

        if (host_.queue_async_work && host_.queue_async_work(worker, job)) {
            return;
        }
        /* Synchronous fallback in headless unit tests / benchmarks */
        worker(job);
    }

    bool IsPrefetched(const std::string &vpath) const
    {
        if (!cache_) return false;
        std::string norm = NormalizePath(vpath);
        std::lock_guard<std::mutex> lk(cache_->mu);
        return cache_->files.count(norm) > 0;
    }

    Rml::FileHandle Open(const Rml::String &path) override
    {
        std::string norm = NormalizePath(path);
        if (!IsSafeVirtualPath(norm)) {
            if (host_.log) {
                std::string msg = "RmlUi FileInterface: rejected unsafe path '" + path + "'";
                host_.log(1, msg.c_str());
            }
            return 0;
        }

        if (cache_) {
            std::lock_guard<std::mutex> lk(cache_->mu);
            auto it = cache_->files.find(norm);
            if (it != cache_->files.end()) {
                return AllocHandle(it->second);
            }
        }

        std::string resolved = norm;
        if (resolved == "ui/theme.rcss") {
            std::string prof = host_.get_profile_key ? host_.get_profile_key() : "q2";
            if (prof == "q1" || prof == "q1re" || prof == "qw") resolved = "ui/theme_q1.rcss";
            else if (prof == "q2" || prof == "q2-demo" || prof == "q2-test" || prof == "q2re")
                resolved = "ui/theme_q2.rcss";
            else
                resolved = "ui/theme_tactical.rcss";
        }

        std::string content;
        /* Optional VFS user/mod override strictly within sandboxed ui/ path */
        if (host_.load_vfs_file && host_.load_vfs_file(resolved, content)) {
            /* Also append optional ui/theme_override.rcss to theme.rcss if present */
            if (norm == "ui/theme.rcss") {
                std::string extra;
                if (host_.load_vfs_file("ui/theme_override.rcss", extra)) {
                    content.push_back('\n');
                    content += extra;
                }
            }
            return AllocHandle(std::move(content));
        }

        if (const auto *asset = embedded::Find(resolved.c_str())) {
            content.assign(reinterpret_cast<const char *>(asset->data), asset->size);
            if (norm == "ui/theme.rcss" && host_.load_vfs_file) {
                std::string extra;
                if (host_.load_vfs_file("ui/theme_override.rcss", extra)) {
                    content.push_back('\n');
                    content += extra;
                }
            }
            return AllocHandle(std::move(content));
        }

        return 0;
    }

    void Close(Rml::FileHandle file) override
    {
        handles_.erase(file);
    }

    size_t Read(void *buffer, size_t size, Rml::FileHandle file) override
    {
        auto it = handles_.find(file);
        if (it == handles_.end() || !buffer) return 0;
        auto &h = it->second;
        size_t rem = h.pos < h.data.size() ? (h.data.size() - h.pos) : 0;
        size_t n = std::min(size, rem);
        if (n > 0) {
            std::memcpy(buffer, h.data.data() + h.pos, n);
            h.pos += n;
        }
        return n;
    }

    bool Seek(Rml::FileHandle file, long offset, int origin) override
    {
        auto it = handles_.find(file);
        if (it == handles_.end()) return false;
        auto &h = it->second;
        long long base = 0;
        if (origin == SEEK_CUR) base = (long long)h.pos;
        else if (origin == SEEK_END) base = (long long)h.data.size();
        long long next = base + (long long)offset;
        if (next < 0) next = 0;
        if (next > (long long)h.data.size()) next = (long long)h.data.size();
        h.pos = (size_t)next;
        return true;
    }

    size_t Tell(Rml::FileHandle file) override
    {
        auto it = handles_.find(file);
        return (it != handles_.end()) ? it->second.pos : 0;
    }

    size_t Length(Rml::FileHandle file) override
    {
        auto it = handles_.find(file);
        return (it != handles_.end()) ? it->second.data.size() : 0;
    }

private:
    struct OpenMem {
        std::string data;
        size_t pos = 0;
    };

    static std::string NormalizePath(const std::string &in)
    {
        std::string s = in;
        for (char &c : s) {
            if (c == '\\') c = '/';
        }
        while (!s.empty() && s.front() == '/') s.erase(s.begin());
        return s;
    }

    Rml::FileHandle AllocHandle(std::string data)
    {
        Rml::FileHandle id = next_handle_++;
        handles_.emplace(id, OpenMem{ std::move(data), 0 });
        return id;
    }

    const HostCallbacks &host_;
    std::shared_ptr<PrefetchCache> cache_;
    Rml::FileHandle next_handle_ = 1;
    std::unordered_map<Rml::FileHandle, OpenMem> handles_;
};

class FnRenderInterface final : public Rml::RenderInterface {
public:
    FnRenderInterface(const HostCallbacks &host, PerfStats &stats)
        : host_(host), stats_(stats)
    {
        queued_draws_.reserve(256);
        tex_slots_.reserve(32);
    }

    void BeginFrame()
    {
        stats_.raw_draw_calls = 0;
        stats_.coalesced_draw_calls = 0;
        stats_.vertices = 0;
        stats_.geometry_compiles = 0;
        stats_.texture_uploads = 0;
        has_prev_batch_ = false;
        prev_was_sdf_ = false;
        scissor_enabled_ = false;
        has_transform_ = false;
        layer_depth_ = 0;
        queued_draws_.clear();
        head_ = -1;
        tail_ = -1;
        run_scissor_valid_ = false;
        tex_slots_.clear();
    }

    void EmitSdfPanel(float x, float y, float w, float h,
                      float radius, float border_width,
                      uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba)
    {
        if (w <= 0.5f || h <= 0.5f) return;
        RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };

        if (has_transform_) {
            FlushQueuedDraws();
            EmitSdfNow(x, y, w, h, radius, border_width,
                       fill_rgba, border_rgba, glow_rgba, scissor_enabled_, cur_sc);
            return;
        }

        float min_x = x, min_y = y, max_x = x + w, max_y = y + h;
        if (scissor_enabled_) {
            if (min_x < (float)cur_sc.left)   min_x = (float)cur_sc.left;
            if (min_y < (float)cur_sc.top)    min_y = (float)cur_sc.top;
            if (max_x > (float)cur_sc.right)  max_x = (float)cur_sc.right;
            if (max_y > (float)cur_sc.bottom) max_y = (float)cur_sc.bottom;
        }

        QueuedDraw qd{};
        qd.is_sdf = true;
        qd.sdf_x = x;
        qd.sdf_y = y;
        qd.sdf_w = w;
        qd.sdf_h = h;
        qd.sdf_radius = radius;
        qd.sdf_border = border_width;
        qd.sdf_fill = fill_rgba;
        qd.sdf_border_rgba = border_rgba;
        qd.sdf_glow_rgba = glow_rgba;
        qd.min_x = min_x;
        qd.min_y = min_y;
        qd.max_x = max_x;
        qd.max_y = max_y;
        qd.sc = cur_sc;
        qd.scissor_enabled = scissor_enabled_;
        EnqueueDraw(qd);
    }

    Rml::LayerHandle PushLayer() override
    {
        FlushQueuedDraws();
        if (layer_depth_ >= kMaxOffscreenLayers) return 0;
        RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };
        uint32_t h = host_.push_layer ? host_.push_layer(scissor_enabled_ ? &cur_sc : nullptr) : 0u;
        if (h) layer_depth_++;
        has_prev_batch_ = false;
        prev_was_sdf_ = false;
        return static_cast<Rml::LayerHandle>(h);
    }

    void CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination,
                         Rml::BlendMode blend_mode,
                         Rml::Span<const Rml::CompiledFilterHandle> /*filters*/) override
    {
        FlushQueuedDraws();
        if (host_.composite_layer && source) {
            RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };
            host_.composite_layer(static_cast<uint32_t>(source),
                                  static_cast<uint32_t>(destination),
                                  blend_mode == Rml::BlendMode::Replace,
                                  1.0f,
                                  scissor_enabled_ ? &cur_sc : nullptr);
            stats_.raw_draw_calls++;
            stats_.coalesced_draw_calls++;
            stats_.vertices += 4u;
        }
        has_prev_batch_ = false;
        prev_was_sdf_ = false;
    }

    void PopLayer() override
    {
        FlushQueuedDraws();
        if (layer_depth_ > 0) {
            layer_depth_--;
            if (host_.pop_layer) host_.pop_layer();
        }
        has_prev_batch_ = false;
        prev_was_sdf_ = false;
    }

    void EndFrame()
    {
        FlushQueuedDraws();
    }

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override
    {
        if (vertices.empty() || indices.empty()) return 0;

        vbuf_.resize(vertices.size());
        float min_x = vertices[0].position.x;
        float max_x = min_x;
        float min_y = vertices[0].position.y;
        float max_y = min_y;
        for (size_t i = 0; i < vertices.size(); ++i) {
            float x = vertices[i].position.x;
            float y = vertices[i].position.y;
            if (x < min_x) min_x = x;
            if (x > max_x) max_x = x;
            if (y < min_y) min_y = y;
            if (y > max_y) max_y = y;
            vbuf_[i].pos[0] = x;
            vbuf_[i].pos[1] = y;
            vbuf_[i].uv[0] = vertices[i].tex_coord.x;
            vbuf_[i].uv[1] = vertices[i].tex_coord.y;
            const auto &c = vertices[i].colour;
            vbuf_[i].rgba = (uint32_t)c.red |
                            ((uint32_t)c.green << 8) |
                            ((uint32_t)c.blue << 16) |
                            ((uint32_t)c.alpha << 24);
        }

        ibuf_.resize(indices.size());
        for (size_t i = 0; i < indices.size(); ++i) {
            ibuf_[i] = indices[i] >= 0 ? (uint32_t)indices[i] : 0u;
        }

        uint32_t h = 0;
        if (host_.compile_geometry) {
            h = host_.compile_geometry(vbuf_.data(), (uint32_t)vbuf_.size(),
                                       ibuf_.data(), (uint32_t)ibuf_.size());
        } else {
            h = next_dummy_geom_++;
        }
        if (h) {
            if (h >= geom_meta_.size()) {
                geom_meta_.resize((size_t)h + 64u);
            }
            if (!geom_meta_[h].alive) {
                active_geoms_++;
            }
            geom_meta_[h] = { (uint32_t)vbuf_.size(), min_x, min_y, max_x, max_y, true };
            stats_.geometry_compiles++;
            stats_.active_geometries = active_geoms_;
        }
        return (Rml::CompiledGeometryHandle)h;
    }

    void RenderGeometry(Rml::CompiledGeometryHandle geometry,
                        Rml::Vector2f translation,
                        Rml::TextureHandle texture) override
    {
        uint32_t g = (uint32_t)geometry;
        if (!g) return;
        uint32_t tex = (uint32_t)texture;
        RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };

        if (has_transform_) {
            FlushQueuedDraws();
            EmitDraw(g, translation.x, translation.y, transform_.data(), tex,
                     scissor_enabled_, cur_sc);
            return;
        }

        float min_x = translation.x, min_y = translation.y;
        float max_x = translation.x, max_y = translation.y;
        if (g < geom_meta_.size() && geom_meta_[g].alive) {
            min_x += geom_meta_[g].min_x;
            min_y += geom_meta_[g].min_y;
            max_x += geom_meta_[g].max_x;
            max_y += geom_meta_[g].max_y;
        }
        if (scissor_enabled_) {
            if (min_x < (float)cur_sc.left)   min_x = (float)cur_sc.left;
            if (min_y < (float)cur_sc.top)    min_y = (float)cur_sc.top;
            if (max_x > (float)cur_sc.right)  max_x = (float)cur_sc.right;
            if (max_y > (float)cur_sc.bottom) max_y = (float)cur_sc.bottom;
        }

        QueuedDraw qd{};
        qd.is_sdf = false;
        qd.geom = g;
        qd.tex = tex;
        qd.tx = translation.x;
        qd.ty = translation.y;
        qd.min_x = min_x;
        qd.min_y = min_y;
        qd.max_x = max_x;
        qd.max_y = max_y;
        qd.sc = cur_sc;
        qd.scissor_enabled = scissor_enabled_;
        EnqueueDraw(qd);
    }

    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override
    {
        uint32_t g = (uint32_t)geometry;
        if (!g) return;
        if (host_.release_geometry) host_.release_geometry(g);
        if (g < geom_meta_.size() && geom_meta_[g].alive) {
            geom_meta_[g].alive = false;
            if (active_geoms_ > 0) active_geoms_--;
        }
        stats_.active_geometries = active_geoms_;
    }

    Rml::TextureHandle LoadTexture(Rml::Vector2i &texture_dimensions,
                                   const Rml::String &source) override
    {
        int w = 0, h = 0;
        uint32_t tex = 0;
        if (host_.load_texture) {
            tex = host_.load_texture(source, w, h);
        }
        texture_dimensions.x = w;
        texture_dimensions.y = h;
        if (tex) {
            textures_.insert(tex);
            stats_.texture_uploads++;
            stats_.active_textures = (uint32_t)textures_.size();
        }
        return (Rml::TextureHandle)tex;
    }

    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                       Rml::Vector2i source_dimensions) override
    {
        if (source.empty() || source_dimensions.x <= 0 || source_dimensions.y <= 0)
            return 0;
        uint32_t tex = 0;
        if (host_.create_texture) {
            tex = host_.create_texture(source.data(), source_dimensions.x, source_dimensions.y);
        } else {
            tex = next_dummy_tex_++;
        }
        if (tex) {
            textures_.insert(tex);
            stats_.texture_uploads++;
            stats_.active_textures = (uint32_t)textures_.size();
        }
        return (Rml::TextureHandle)tex;
    }

    void ReleaseTexture(Rml::TextureHandle texture) override
    {
        uint32_t tex = (uint32_t)texture;
        if (!tex) return;
        if (host_.release_texture) host_.release_texture(tex);
        textures_.erase(tex);
        stats_.active_textures = (uint32_t)textures_.size();
    }

    void EnableScissorRegion(bool enable) override
    {
        scissor_enabled_ = enable;
    }

    void SetScissorRegion(Rml::Rectanglei region) override
    {
        scissor_.left = region.Left();
        scissor_.top = region.Top();
        scissor_.right = region.Right();
        scissor_.bottom = region.Bottom();
    }

    void SetTransform(const Rml::Matrix4f *transform) override
    {
        if (!transform) {
            has_transform_ = false;
            return;
        }
        has_transform_ = true;
        std::memcpy(transform_.data(), transform->data(), sizeof(float) * 16);
    }

private:
    struct GeomMeta {
        uint32_t verts = 0;
        float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
        bool alive = false;
    };

    struct QueuedDraw {
        bool is_sdf = false;
        uint32_t geom = 0;
        uint32_t tex = 0;
        float tx = 0.0f, ty = 0.0f;
        float sdf_x = 0.0f, sdf_y = 0.0f, sdf_w = 0.0f, sdf_h = 0.0f;
        float sdf_radius = 0.0f, sdf_border = 0.0f;
        uint32_t sdf_fill = 0, sdf_border_rgba = 0, sdf_glow_rgba = 0;
        float min_x = 0.0f, min_y = 0.0f, max_x = 0.0f, max_y = 0.0f;
        RectPx sc;
        bool scissor_enabled = false;
        int prev = -1;
        int next = -1;
    };

    struct TexSlot {
        bool is_sdf;
        uint32_t tex;
        int last_idx;
    };

    // Overlap-safe O(1)-splice batching across BOTH SDF panels and textured/glyph geometry:
    // coalesces non-overlapping items sharing identical (pipeline/texture, scissor)
    // while strictly preserving painter's order for any overlapping AABBs.
    void EnqueueDraw(QueuedDraw qd)
    {
        qd.prev = -1;
        qd.next = -1;
        const int new_idx = static_cast<int>(queued_draws_.size());
        queued_draws_.push_back(qd);

        if (!run_scissor_valid_ ||
            run_scissor_enabled_ != qd.scissor_enabled ||
            run_scissor_.left != qd.sc.left || run_scissor_.top != qd.sc.top ||
            run_scissor_.right != qd.sc.right || run_scissor_.bottom != qd.sc.bottom) {
            run_scissor_valid_ = true;
            run_scissor_enabled_ = qd.scissor_enabled;
            run_scissor_ = qd.sc;
            tex_slots_.clear();
        }

        const uint32_t slot_tex = qd.is_sdf ? 0u : qd.tex;
        int slot_idx = -1;
        for (size_t i = 0; i < tex_slots_.size(); ++i) {
            if (tex_slots_[i].is_sdf == qd.is_sdf && tex_slots_[i].tex == slot_tex) {
                slot_idx = static_cast<int>(i);
                break;
            }
        }

        int insert_after = tail_;
        if (slot_idx >= 0) {
            const int target_idx = tex_slots_[static_cast<size_t>(slot_idx)].last_idx;
            if (target_idx != tail_) {
                int cur = tail_;
                bool blocked = false;
                while (cur != -1 && cur != target_idx) {
                    const QueuedDraw &prev = queued_draws_[static_cast<size_t>(cur)];
                    if (!(qd.max_x <= prev.min_x || prev.max_x <= qd.min_x ||
                          qd.max_y <= prev.min_y || prev.max_y <= qd.min_y)) {
                        blocked = true;
                        break;
                    }
                    cur = prev.prev;
                }
                if (!blocked && cur == target_idx) {
                    insert_after = target_idx;
                }
            }
            tex_slots_[static_cast<size_t>(slot_idx)].last_idx = new_idx;
        } else {
            tex_slots_.push_back(TexSlot{ qd.is_sdf, slot_tex, new_idx });
        }

        if (head_ == -1) {
            head_ = tail_ = new_idx;
        } else if (insert_after == tail_) {
            queued_draws_[static_cast<size_t>(tail_)].next = new_idx;
            queued_draws_[static_cast<size_t>(new_idx)].prev = tail_;
            tail_ = new_idx;
        } else {
            const int nxt = queued_draws_[static_cast<size_t>(insert_after)].next;
            queued_draws_[static_cast<size_t>(new_idx)].prev = insert_after;
            queued_draws_[static_cast<size_t>(new_idx)].next = nxt;
            queued_draws_[static_cast<size_t>(insert_after)].next = new_idx;
            if (nxt != -1) {
                queued_draws_[static_cast<size_t>(nxt)].prev = new_idx;
            }
        }
    }

    void EmitSdfNow(float x, float y, float w, float h,
                    float radius, float border_width,
                    uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba,
                    bool sc_en, const RectPx &sc)
    {
        if (host_.render_sdf_panel) {
            host_.render_sdf_panel(x, y, w, h, radius, border_width,
                                   fill_rgba, border_rgba, glow_rgba,
                                   sc_en ? &sc : nullptr);
        }
        stats_.raw_draw_calls++;
        stats_.vertices += 4u; /* Resolution-independent O(1) GPU 2D SDF quad */
        if (!has_prev_batch_ || !prev_was_sdf_ ||
            prev_sc_.left != sc.left || prev_sc_.top != sc.top ||
            prev_sc_.right != sc.right || prev_sc_.bottom != sc.bottom) {
            stats_.coalesced_draw_calls++;
            has_prev_batch_ = true;
            prev_was_sdf_ = true;
            prev_sc_ = sc;
        }
    }

    void EmitDraw(uint32_t g, float tx, float ty, const float *mat,
                  uint32_t tex, bool sc_en, const RectPx &sc)
    {
        if (host_.render_geometry) {
            host_.render_geometry(g, tx, ty, mat, tex, true, sc_en ? &sc : nullptr);
        }
        stats_.raw_draw_calls++;
        if (g < geom_meta_.size() && geom_meta_[g].alive) {
            stats_.vertices += geom_meta_[g].verts;
        }
        if (!has_prev_batch_ || prev_was_sdf_ || prev_tex_ != tex ||
            prev_sc_.left != sc.left || prev_sc_.top != sc.top ||
            prev_sc_.right != sc.right || prev_sc_.bottom != sc.bottom) {
            stats_.coalesced_draw_calls++;
            has_prev_batch_ = true;
            prev_was_sdf_ = false;
            prev_tex_ = tex;
            prev_sc_ = sc;
        }
    }

    void FlushQueuedDraws()
    {
        for (int cur = head_; cur != -1; cur = queued_draws_[static_cast<size_t>(cur)].next) {
            const QueuedDraw &qd = queued_draws_[static_cast<size_t>(cur)];
            if (qd.is_sdf) {
                EmitSdfNow(qd.sdf_x, qd.sdf_y, qd.sdf_w, qd.sdf_h,
                           qd.sdf_radius, qd.sdf_border,
                           qd.sdf_fill, qd.sdf_border_rgba, qd.sdf_glow_rgba,
                           qd.scissor_enabled, qd.sc);
            } else {
                EmitDraw(qd.geom, qd.tx, qd.ty, nullptr, qd.tex, qd.scissor_enabled, qd.sc);
            }
        }
        queued_draws_.clear();
        head_ = -1;
        tail_ = -1;
        run_scissor_valid_ = false;
        tex_slots_.clear();
    }

    const HostCallbacks &host_;
    PerfStats &stats_;
    bool scissor_enabled_ = false;
    RectPx scissor_;
    bool has_transform_ = false;
    std::array<float, 16> transform_{};
    bool has_prev_batch_ = false;
    bool prev_was_sdf_ = false;
    uint32_t layer_depth_ = 0;
    uint32_t prev_tex_ = 0;
    RectPx prev_sc_;
    uint32_t next_dummy_geom_ = 1;
    uint32_t next_dummy_tex_ = 1;
    uint32_t active_geoms_ = 0;
    int head_ = -1;
    int tail_ = -1;
    bool run_scissor_valid_ = false;
    bool run_scissor_enabled_ = false;
    RectPx run_scissor_;
    std::vector<GeomMeta> geom_meta_;
    std::vector<Vertex2D> vbuf_;
    std::vector<uint32_t> ibuf_;
    std::vector<QueuedDraw> queued_draws_;
    std::vector<TexSlot> tex_slots_;
    std::unordered_set<uint32_t> textures_;
};

/* Resolution-independent O(1) GPU 2D SDF rounded-panel decorator (UXLN-06).
 * Emits 4 vertices / 2 triangles per rounded panel regardless of 720p..4K DPI. */
class DecoratorSdfPanel final : public Rml::Decorator {
public:
    DecoratorSdfPanel(float radius_dp, float border_dp,
                      Rml::Colourb fill_col, Rml::Colourb border_col)
        : radius_dp_(radius_dp), border_dp_(border_dp),
          fill_col_(fill_col), border_col_(border_col) {}

    Rml::DecoratorDataHandle GenerateElementData(Rml::Element * /*element*/,
                                                   Rml::BoxArea /*paint_area*/) const override
    {
        return static_cast<Rml::DecoratorDataHandle>(1);
    }

    void ReleaseElementData(Rml::DecoratorDataHandle /*element_data*/) const override {}

    void RenderElement(Rml::Element *element, Rml::DecoratorDataHandle /*element_data*/) const override
    {
        if (!element) return;
        auto *ri = static_cast<FnRenderInterface *>(Rml::GetRenderInterface());
        if (!ri) return;

        Rml::Vector2f pos = element->GetAbsoluteOffset(Rml::BoxArea::Border);
        Rml::Vector2f sz = element->GetBox().GetSize(Rml::BoxArea::Border);
        if (sz.x <= 0.5f || sz.y <= 0.5f) return;

        float dp = 1.0f;
        if (Rml::Context *ctx = element->GetContext()) {
            dp = ctx->GetDensityIndependentPixelRatio();
        }
        float opacity = std::clamp(element->GetComputedValues().opacity(), 0.0f, 1.0f);
        auto pack = [opacity](Rml::Colourb c) -> uint32_t {
            uint32_t a = static_cast<uint32_t>(std::lround(static_cast<float>(c.alpha) * opacity));
            if (a > 255u) a = 255u;
            return static_cast<uint32_t>(c.red) |
                   (static_cast<uint32_t>(c.green) << 8) |
                   (static_cast<uint32_t>(c.blue) << 16) |
                   (a << 24);
        };
        ri->EmitSdfPanel(pos.x, pos.y, sz.x, sz.y,
                         radius_dp_ * dp, border_dp_ * dp,
                         pack(fill_col_), pack(border_col_), 0u);
    }

private:
    float radius_dp_;
    float border_dp_;
    Rml::Colourb fill_col_;
    Rml::Colourb border_col_;
};

class DecoratorSdfPanelInstancer final : public Rml::DecoratorInstancer {
public:
    DecoratorSdfPanelInstancer()
    {
        id_radius_ = RegisterProperty("radius", "6dp").AddParser("length").GetId();
        id_border_ = RegisterProperty("border-width", "1dp").AddParser("length").GetId();
        id_fill_ = RegisterProperty("fill-color", "rgba(18, 26, 34, 232)").AddParser("color").GetId();
        id_border_col_ = RegisterProperty("border-color", "rgba(255, 255, 255, 34)").AddParser("color").GetId();
        RegisterShorthand("decorator", "radius, border-width, fill-color, border-color",
                          Rml::ShorthandType::FallThrough);
    }

    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String & /*name*/,
                                                     const Rml::PropertyDictionary &properties,
                                                     const Rml::DecoratorInstancerInterface & /*iface*/) override
    {
        float radius = 6.0f;
        float border = 1.0f;
        Rml::Colourb fill(18, 26, 34, 232);
        Rml::Colourb bcol(255, 255, 255, 34);

        if (const Rml::Property *p = properties.GetProperty(id_radius_))
            radius = p->Get<float>();
        if (const Rml::Property *p = properties.GetProperty(id_border_))
            border = p->Get<float>();
        if (const Rml::Property *p = properties.GetProperty(id_fill_))
            fill = p->Get<Rml::Colourb>();
        if (const Rml::Property *p = properties.GetProperty(id_border_col_))
            bcol = p->Get<Rml::Colourb>();

        return Rml::MakeShared<DecoratorSdfPanel>(radius, border, fill, bcol);
    }

private:
    Rml::PropertyId id_radius_;
    Rml::PropertyId id_border_;
    Rml::PropertyId id_fill_;
    Rml::PropertyId id_border_col_;
};

struct CachedFontBuffers {
    bool probed = false;
    std::vector<uint8_t> regular;
    std::vector<uint8_t> bold;
    std::vector<uint8_t> mono_regular;
    std::vector<uint8_t> mono_bold;
};

CachedFontBuffers &GetProcessFontCache()
{
    static CachedFontBuffers cache;
    return cache;
}

struct SettingSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *desc = nullptr;
    Rml::ElementText *val = nullptr;
    Rml::Element *reset = nullptr;
    Rml::Element *prev = nullptr;
    Rml::Element *next = nullptr;
    bool visible = false;
    bool disabled = false;
    bool modified = false;
    std::string cached_label;
    std::string cached_desc;
    std::string cached_val;
};

struct StorageSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *path = nullptr;
    Rml::ElementText *size = nullptr;
    bool visible = false;
    std::string cached_label;
    std::string cached_path;
    std::string cached_size;
};

struct MapSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *title = nullptr;
    Rml::ElementText *bsp = nullptr;
    Rml::ElementText *types = nullptr;
    bool visible = false;
    float base_title = -1.0f;
    float base_bsp = -1.0f;
    float base_types = -1.0f;
    std::string cached_title;
    std::string cached_bsp;
    std::string cached_types;
};

struct ServerSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *map = nullptr;
    Rml::ElementText *players = nullptr;
    Rml::ElementText *ping = nullptr;
    bool visible = false;
    float base_name = -1.0f;
    float base_map = -1.0f;
    float base_players = -1.0f;
    float base_ping = -1.0f;
    std::string cached_name;
    std::string cached_map;
    std::string cached_players;
    std::string cached_ping;
};

struct DemoSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *name = nullptr;
    Rml::ElementText *ext = nullptr;
    bool visible = false;
    float base_name = -1.0f;
    float base_ext = -1.0f;
    std::string cached_name;
    std::string cached_ext;
};

struct SaveSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *label = nullptr;
    Rml::ElementText *comment = nullptr;
    Rml::Element *load_btn = nullptr;
    Rml::Element *save_col = nullptr;
    Rml::Element *save_btn = nullptr;
    Rml::Element *del_btn = nullptr;
    bool visible = false;
    bool occupied = false;
    bool writable = false;
    bool deletable = false;
    bool save_col_vis = false;
    std::string cached_label;
    std::string cached_comment;
};

struct ModSlotDom {
    Rml::Element *row = nullptr;
    Rml::ElementText *title = nullptr;
    Rml::ElementText *dir = nullptr;
    bool visible = false;
    std::string cached_title;
    std::string cached_dir;
};

} // namespace

bool IsSafeVirtualPath(const std::string &path)
{
    if (path.empty() || path.size() > 260) return false;
    if (path.find(':') != std::string::npos) return false;
    if (path.find("..") != std::string::npos) return false;
    if (path[0] == '/' || path[0] == '\\') return false;
    for (unsigned char c : path) {
        if (c < 0x20) return false;
    }
    if (path.rfind("ui/", 0) != 0) return false;
    return true;
}

struct RmlRuntime::Impl {
    HostCallbacks host;
    PerfStats stats;
    std::unique_ptr<FnSystemInterface> sys_iface;
    std::unique_ptr<FnFileInterface> file_iface;
    std::unique_ptr<FnRenderInterface> render_iface;
    std::unique_ptr<DecoratorSdfPanelInstancer> sdf_instancer;

    SettingSlotDom tab_setting_slots[kSettingsTabGroups][kMaxSettingSlots];
    Rml::Element *settings_tab_btns[8] = {};
    Rml::Element *settings_panes[9] = {}; /* 0..7 = tabs 0..7, 8 = search */
    Rml::Element *settings_pagers[kSettingsTabGroups] = {};
    Rml::ElementText *settings_pager_lbls[kSettingsTabGroups] = {};
    std::string settings_pager_cache[kSettingsTabGroups];
    bool settings_pager_vis[kSettingsTabGroups] = {};
    std::vector<SettingRowView> tab_settings[kSettingsTabGroups];
    int tab_offsets[kSettingsTabGroups] = {};
    bool tab_populated[kSettingsTabGroups] = {};
    int active_settings_pane = -1;
    int active_settings_btn = -1;

    StorageSlotDom storage_slots[kMaxStorageSlots];
    MapSlotDom map_slots[kMaxVisibleRows];
    ServerSlotDom server_slots[kMaxVisibleRows];
    DemoSlotDom demo_slots[kMaxVisibleRows];
    SaveSlotDom save_slots[kMaxSaveSlots];
    ModSlotDom mod_slots[kMaxVisibleRows];
    Rml::ElementText *maps_win_lbl = nullptr;
    float maps_win_base = -1.0f;
    std::string maps_win_cache;
    Rml::ElementText *servers_win_lbl = nullptr;
    float servers_win_base = -1.0f;
    std::string servers_win_cache;
    Rml::ElementText *demos_win_lbl = nullptr;
    float demos_win_base = -1.0f;
    std::string demos_win_cache;
    Rml::ElementText *demos_win_lbl2 = nullptr;
    float demos_win_base2 = -1.0f;
    std::string demos_win_cache2;

    int settings_offset = 0;
    bool settings_has_paging = false;
    std::string settings_window_label;
    int maps_visible_count = 0;
    int demos_visible_count = 0;
    int mods_visible_count = 0;

    Rml::Context *context = nullptr;
    Rml::DataModelHandle model_handle;
    std::unordered_map<std::string, Rml::ElementDocument *> docs;
    std::unordered_set<std::string> fallback_screens;
    Rml::ElementDocument *hud_doc = nullptr;
    std::unique_ptr<RetainedConsoleOsk> con_osk;

    bool initialized = false;
    bool rml_global_init = false;
    bool menu_open = false;
    std::string active_screen;
    std::vector<std::string> screen_stack;

    int width = 1280;
    int height = 720;
    float dpi_scale = 1.0f;

    /* Zero-layout-at-rest & idle prefetch state */
    bool dirty_layout = true;
    bool pointer_down = false;
    bool using_gamepad = false;
    double last_activity_sec = 0.0;
    size_t prefetch_cursor = 0;
    bool fonts_loaded = false;
    std::vector<uint8_t> font_regular_buf;
    std::vector<uint8_t> font_bold_buf;
    std::vector<uint8_t> font_mono_regular_buf;
    std::vector<uint8_t> font_mono_bold_buf;

    /* Bound model state (dirty-checked before notifying RmlUi) */
    std::string profile_key = "q2";
    std::string profile_title = "Quake II";
    std::string renderer_label = "OpenGL";
    std::string version_str = "fnTech2";
    std::string resolution_label = "1280x720";
    std::string active_game_dir = "baseq2";
    std::string preset_key = "balanced";
    std::string preset_badge = "Balanced";
    std::string hud_mode_label = "Classic";
    std::string hero_heading = "Ready to Play";
    std::string hero_subtitle = "Select a campaign, server, or experience preset.";
    std::string status_notice = "All changes saved cleanly.";
    bool in_game = false;
    bool quit_modal_open = false;

    /* Accessibility */
    bool opaque_backing = false;
    bool high_contrast = false;
    bool reduced_motion = false;
    int text_scale_idx = 0; /* 0=100%, 1=125%, 2=150%, 3=175%, 4=200% */

    /* Contextual prompt bar */
    std::string prompt_select = "Enter";
    std::string prompt_back = "Esc";
    std::string prompt_tabs = "1-8";
    std::string prompt_device = "Keyboard / Mouse";

    /* Settings state & transaction */
    int settings_tab = 0;
    std::string settings_filter;
    std::string prev_settings_filter;
    std::vector<SettingRowView> visible_settings;
    std::vector<std::string> audio_devices;
    std::vector<std::string> hrtf_profiles;
    std::vector<std::pair<int, std::string>> displays;
    std::string now_playing_label = "No track playing";
    bool now_playing_paused = false;
    std::vector<std::pair<int, std::string>> gamepads;
    std::string gp_status_title = "No Controller Detected";
    std::string gp_status_meta = "Connect an Xbox, DualSense, Switch Pro, or Steam Deck controller via USB or Bluetooth.";
    std::string gp_battery_pill = "Disconnected";
    bool gp_low_battery = false;
    std::string gp_sticks_label = "L (0.00, 0.00)  |  R (0.00, 0.00)";
    std::string gp_gyro_label = "Gyro: Unavailable";
    std::string gp_cal_label = "Calibration: Ready";
    std::string gp_rumble_label = "Haptics: Idle";
    std::string gp_dz_l_pct = "15%";
    std::string gp_dz_r_pct = "15%";
    std::string gp_out_off = "2dp";
    std::string gp_out_sz = "88dp";
    std::string gp_dz_l_off = "39dp";
    std::string gp_dz_l_sz = "14dp";
    std::string gp_dz_r_off = "39dp";
    std::string gp_dz_r_sz = "14dp";
    std::string gp_dot_lx = "41dp";
    std::string gp_dot_ly = "41dp";
    std::string gp_dot_rx = "41dp";
    std::string gp_dot_ry = "41dp";
    std::string gp_l_coord = "(+0.00, +0.00)";
    std::string gp_r_coord = "(+0.00, +0.00)";
    std::string gp_lt_pct = "0%";
    std::string gp_rt_pct = "0%";
    std::string gp_lt_width = "0%";
    std::string gp_rt_width = "0%";
    int gp_buttons_mask = 0;
    bool gp_btn[16] = {};
    std::string gp_lbl_south = "A";
    std::string gp_lbl_east = "B";
    std::string gp_lbl_west = "X";
    std::string gp_lbl_north = "Y";
    std::string gp_lbl_lb = "LB";
    std::string gp_lbl_rb = "RB";
    std::string gp_lbl_lt = "LT";
    std::string gp_lbl_rt = "RT";
    std::string gp_lbl_back = "View";
    std::string gp_lbl_start = "Menu";
    std::string gp_gt[16] = {
        "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp",
        "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp", "2dp"
    };
    std::string storage_mode_label = "normal";
    std::string storage_cache_summary = "0 cache file(s) (0 B)";
    std::vector<StorageRowView> storage_rows;
    settings_tx_t tx;
    bool tx_dirty = false;
    bool tx_awaiting_confirm = false;
    int tx_countdown = 15;

    /* Campaigns / Maps (virtualized) */
    int skill_level = 1;
    std::string skill_label = "Medium";
    std::string maps_filter;
    std::string prev_maps_filter;
    std::vector<MapItem> all_maps;
    std::vector<size_t> filtered_maps;
    bool maps_filter_dirty = true;
    std::vector<MapItem> vis_maps;
    int maps_offset = 0;
    std::string maps_total_label = "0 maps";
    std::string maps_window_label = "0 / 0";
    std::string selected_map_bsp;
    std::string selected_map_title;
    std::string selected_map_types;
    std::string selected_map_levelshot;
    bool selected_map_has_levelshot = false;

    /* Multiplayer & Bots (virtualized) */
    int mp_tab = 0;
    std::string servers_filter;
    std::string prev_servers_filter;
    bool srv_non_empty = false;
    bool srv_not_full = false;
    std::string direct_connect_addr = "127.0.0.1:27910";
    std::vector<ServerItem> all_servers;
    std::unordered_map<std::string, size_t> server_index_by_addr;
    std::vector<size_t> filtered_servers;
    bool servers_filter_dirty = true;
    std::vector<ServerItem> vis_servers;
    int servers_offset = 0;
    std::string servers_total_label = "0 servers";
    std::string servers_window_label = "0 / 0";
    std::string host_map = "q2dm1";
    std::string host_map_title;
    std::string host_map_types;
    std::string host_map_levelshot;
    bool host_map_has_levelshot = false;
    std::string prev_host_map;
    int host_rules = 0;
    std::string host_rules_label = "Deathmatch";
    int host_maxclients = 8;
    int host_bots = 4;
    int host_bot_skill = 3;
    std::string host_bot_skill_label = "Veteran (3)";
    int host_bot_autofill = 0;
    std::string host_bot_autofill_label = "Off";

    /* Saves (virtualized) */
    std::vector<SaveItem> vis_saves;
    bool save_modal_open = false;
    std::string save_modal_action;
    std::string save_modal_slot;
    std::string save_modal_title;
    std::string save_modal_body;
    std::string save_modal_confirm_label = "Confirm";

    /* Demos (virtualized) */
    std::string demos_filter;
    std::string prev_demos_filter;
    std::vector<DemoItem> all_demos;
    std::vector<size_t> filtered_demos;
    bool demos_filter_dirty = true;
    std::vector<DemoItem> vis_demos;
    int demos_offset = 0;
    std::string demos_total_label = "0 demos";
    std::string demos_window_label = "0 / 0";

    /* Throttling & HUD value caches */
    double last_gp_poll_sec = -10.0;
    int last_hud_health = INT_MIN;
    int last_hud_armor = INT_MIN;
    int last_hud_ammo = INT_MIN;
    int last_hud_fps = INT_MIN;
    int last_hud_inset_dp = -1;

    /* Mods */
    std::vector<ModItem> vis_mods;

    /* Player Setup */
    std::string player_name = "Player";
    std::string prev_player_name = "Player";
    std::string player_model = "male";
    std::string player_skin = "grunt";
    int player_hand = 0;
    std::string player_hand_label = "Right";
    std::string player_rail_color = "blue";
    std::vector<std::string> player_models;
    std::vector<std::string> player_skins;

    /* Modern HUD snapshot */
    std::string hud_health = "100";
    std::string hud_armor = "0";
    std::string hud_ammo = "0";
    std::string hud_fps_label = "60 FPS";
    std::string hud_map_label;
    std::string hud_now_playing;
    std::string hud_subtitle_line;
    std::string hud_subtitle_line_1;
    std::string hud_subtitle_line_2;
    std::string hud_subtitle_line_3;

    presets_host_t MakePresetsHost()
    {
        presets_host_t ph{};
        ph.user = this;
        ph.get_cvar = [](const char *name, void *u) -> const char * {
            auto *self = static_cast<Impl *>(u);
            static thread_local std::string scratch;
            scratch = self->host.get_cvar ? self->host.get_cvar(name) : "";
            return scratch.c_str();
        };
        ph.set_cvar = [](const char *name, const char *val, void *u) {
            auto *self = static_cast<Impl *>(u);
            if (self->host.set_cvar) self->host.set_cvar(name, val);
        };
        ph.exec_cmd = [](const char *cmd, void *u) {
            auto *self = static_cast<Impl *>(u);
            if (self->host.exec_cmd) self->host.exec_cmd(cmd);
        };
        ph.get_profile_key = [](void *u) -> const char * {
            auto *self = static_cast<Impl *>(u);
            return self->profile_key.c_str();
        };
        ph.vulkan_compiled = [](void *u) -> bool {
            auto *self = static_cast<Impl *>(u);
            return self->host.vulkan_compiled ? self->host.vulkan_compiled() : false;
        };
        return ph;
    }

    presets_host_t MakeEffectivePresetsHost()
    {
        presets_host_t ph = MakePresetsHost();
        ph.get_cvar = [](const char *name, void *u) -> const char * {
            auto *self = static_cast<Impl *>(u);
            static thread_local std::string scratch;
            scratch = self->EffectiveCvar(name ? name : "", "");
            return scratch.c_str();
        };
        return ph;
    }

    template <typename T>
    void SetBound(T &field, const T &val, const char *var_name)
    {
        if (field != val) {
            field = val;
            if (model_handle) model_handle.DirtyVariable(var_name);
            dirty_layout = true;
        }
    }

    std::string GetCvar(const char *name, const char *fallback = "") const
    {
        if (!host.get_cvar) return fallback;
        std::string v = host.get_cvar(name);
        return v.empty() ? std::string(fallback) : v;
    }

    std::string EffectiveCvar(const char *name, const char *fallback = "") const
    {
        if (name && *name) {
            for (size_t i = 0; i < tx.count; ++i) {
                if (EqualsIcase(tx.entries[i].cvar_name, name))
                    return tx.entries[i].new_value;
            }
        }
        return GetCvar(name, fallback);
    }

    void SetCvar(const char *name, const char *val)
    {
        if (host.set_cvar) host.set_cvar(name, val);
    }

    std::string ActivePromptStyleKey() const
    {
        std::string style = ToLowerAscii(GetCvar("ui_prompt_style", "auto"));
        if (style == "auto" || style.empty()) {
            GamepadTelemetry t;
            if (host.get_gamepad_telemetry && host.get_gamepad_telemetry(t) &&
                t.connected && !t.prompt_family.empty()) {
                return ToLowerAscii(t.prompt_family);
            }
            if (using_gamepad) return "xbox";
            return "kbm";
        }
        return style;
    }

    void UpdatePromptGlyphs()
    {
        std::string style = ToLowerAscii(GetCvar("ui_prompt_style", "auto"));
        if (style == "auto" || style.empty()) {
            if (using_gamepad) {
                GamepadTelemetry t;
                if (host.get_gamepad_telemetry && host.get_gamepad_telemetry(t) &&
                    t.connected && !t.prompt_family.empty()) {
                    style = ToLowerAscii(t.prompt_family);
                } else {
                    style = "xbox";
                }
            } else {
                style = "kbm";
            }
        }
        if (style == "playstation") {
            SetBound(prompt_select, std::string("Cross"), "prompt_select");
            SetBound(prompt_back, std::string("Circle"), "prompt_back");
            SetBound(prompt_tabs, std::string("L1 / R1"), "prompt_tabs");
            SetBound(prompt_device, std::string("PlayStation"), "prompt_device");
        } else if (style == "nintendo") {
            SetBound(prompt_select, std::string("A"), "prompt_select");
            SetBound(prompt_back, std::string("B"), "prompt_back");
            SetBound(prompt_tabs, std::string("L / R"), "prompt_tabs");
            SetBound(prompt_device, std::string("Nintendo"), "prompt_device");
        } else if (style == "deck") {
            SetBound(prompt_select, std::string("A"), "prompt_select");
            SetBound(prompt_back, std::string("B"), "prompt_back");
            SetBound(prompt_tabs, std::string("L1 / R1"), "prompt_tabs");
            SetBound(prompt_device, std::string("Steam Deck"), "prompt_device");
        } else if (style == "xbox") {
            SetBound(prompt_select, std::string("A"), "prompt_select");
            SetBound(prompt_back, std::string("B"), "prompt_back");
            SetBound(prompt_tabs, std::string("LB / RB"), "prompt_tabs");
            SetBound(prompt_device, std::string("Xbox Gamepad"), "prompt_device");
        } else {
            SetBound(prompt_select, std::string("Enter"), "prompt_select");
            SetBound(prompt_back, std::string("Esc"), "prompt_back");
            SetBound(prompt_tabs, std::string("1-8"), "prompt_tabs");
            SetBound(prompt_device, std::string("Keyboard / Mouse"), "prompt_device");
        }
    }

    void RefreshCoreState()
    {
        if (host.get_profile_key) SetBound(profile_key, host.get_profile_key(), "profile_key");
        if (host.get_profile_title) SetBound(profile_title, host.get_profile_title(), "profile_title");
        if (host.get_renderer_name) {
            std::string rn = host.get_renderer_name();
            std::string lbl = (ToLowerAscii(rn) == "vulkan") ? "Vulkan" : "OpenGL";
            SetBound(renderer_label, lbl, "renderer_label");
        }
        if (host.get_version_string) SetBound(version_str, host.get_version_string(), "version_str");
        if (host.get_active_game_dir) SetBound(active_game_dir, host.get_active_game_dir(), "active_game_dir");

        char res_buf[64];
        std::snprintf(res_buf, sizeof(res_buf), "%dx%d", width, height);
        SetBound(resolution_label, std::string(res_buf), "resolution_label");

        bool ig = host.is_in_game ? host.is_in_game() : false;
        SetBound(in_game, ig, "in_game");
        if (ig) {
            SetBound(hero_heading, std::string("Session Paused"), "hero_heading");
            SetBound(hero_subtitle, "Running " + profile_title + " on " + renderer_label + ". Press Resume or Esc to return immediately.", "hero_subtitle");
        } else {
            SetBound(hero_heading, profile_title + " — Ready", "hero_heading");
            SetBound(hero_subtitle, std::string("Select a campaign, multiplayer match, or experience preset from Vanilla to Ultra."), "hero_subtitle");
        }

        /* Preset status */
        std::string pkey = GetCvar("ui_experience_preset", "balanced");
        experience_preset_t pid = Presets_FindByKey(pkey.c_str());
        if (pid == PRESET_INVALID) pid = PRESET_BALANCED;
        const preset_desc_t *pdesc = Presets_GetDesc(pid);
        presets_host_t ph = MakePresetsHost();
        bool custom = Presets_AnyRowModifiedWithHost(pid, &ph);
        SetBound(preset_key, std::string(pdesc->key), "preset_key");
        std::string badge = std::string(pdesc->label) + (custom ? " (Custom)" : "");
        SetBound(preset_badge, badge, "preset_badge");

        /* Accessibility cvars */
        SetBound(opaque_backing, std::atoi(GetCvar("ui_opaque_backing", "0").c_str()) != 0, "opaque_backing");
        SetBound(high_contrast, std::atoi(GetCvar("ui_high_contrast", "0").c_str()) != 0, "high_contrast");
        SetBound(reduced_motion, std::atoi(GetCvar("ui_reduced_motion", "0").c_str()) != 0, "reduced_motion");
        int ts = std::atoi(GetCvar("ui_text_scale", "100").c_str());
        int ts_idx = 0;
        if (ts >= 200) ts_idx = 4;
        else if (ts >= 175) ts_idx = 3;
        else if (ts >= 150) ts_idx = 2;
        else if (ts >= 125) ts_idx = 1;
        SetBound(text_scale_idx, ts_idx, "text_scale_idx");

        /* HUD mode label */
        std::string hm = ToLowerAscii(GetCvar("ui_hud_mode", "classic"));
        std::string hlbl = "Classic";
        if (hm == "modern") hlbl = "Modern";
        else if (hm == "minimal") hlbl = "Minimal";
        else if (hm == "competitive") hlbl = "Competitive";
        SetBound(hud_mode_label, hlbl, "hud_mode_label");

        /* Display transaction status */
        SetBound(tx_dirty, tx.active && !tx.awaiting_confirm && tx.count > 0, "tx_dirty");
        SetBound(tx_awaiting_confirm, tx.awaiting_confirm, "tx_awaiting_confirm");
        if (tx.awaiting_confirm) {
            uint64_t now_ms = host.get_time_sec ? (uint64_t)(host.get_time_sec() * 1000.0) : 0ULL;
            int rem = (int)SettingsTx_RemainingSeconds(&tx, now_ms);
            SetBound(tx_countdown, rem, "tx_countdown");
        }

        UpdatePromptGlyphs();
    }

    std::vector<std::pair<std::string, std::string>> ChoicesForSetting(const SettingDef &def, const std::string &cur) const
    {
        std::vector<std::pair<std::string, std::string>> out;
        if (std::strcmp(def.key, "al_device") == 0) {
            out.emplace_back("", "System Default");
            bool found_cur = cur.empty();
            for (const auto &dev : audio_devices) {
                if (dev.empty()) continue;
                out.emplace_back(dev, FormatAudioDeviceLabel(dev, 38));
                if (ToLowerAscii(dev) == ToLowerAscii(cur))
                    found_cur = true;
            }
            if (!found_cur) {
                out.emplace_back(cur, FormatAudioDeviceLabel(cur, 26) + " (Unplugged)");
            }
            return out;
        }
        if (std::strcmp(def.key, "s_alHrtfId") == 0) {
            out.emplace_back("", "Default (Auto)");
            bool found_cur = cur.empty();
            for (const auto &prof : hrtf_profiles) {
                if (prof.empty()) continue;
                std::string label = prof;
                if (label.size() > 38) label = label.substr(0, 35) + "...";
                out.emplace_back(prof, label);
                if (ToLowerAscii(prof) == ToLowerAscii(cur))
                    found_cur = true;
            }
            if (!found_cur) {
                std::string label = cur;
                if (label.size() > 28) label = label.substr(0, 25) + "...";
                out.emplace_back(cur, label + " (Custom)");
            }
            return out;
        }
        if (std::strcmp(def.key, "vid_resolution") == 0) {
            int fs_mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
            if (fs_mode == 1 || fs_mode < 0) {
                out.emplace_back("desktop", "Native Desktop");
                return out;
            }
            if (fs_mode >= 2) {
                out = ParseExclusiveModeList(GetCvar("vid_modelist", ""));
                if (out.empty()) {
                    out.emplace_back(cur.empty() ? "2" : cur, "Desktop Default");
                }
                return out;
            }
            /* Windowed mode: standard resolutions + current vid_geometry size */
            static const char *const kWinRes[] = {
                "640x480", "800x600", "1024x768", "1280x720", "1280x800",
                "1366x768", "1600x900", "1920x1080", "2560x1080",
                "2560x1440", "3440x1440", "3840x2160"
            };
            bool has_cur = false;
            int cur_w = 0, cur_h = 0;
            bool cur_valid = ParseWxH(cur, cur_w, cur_h);
            for (const char *r : kWinRes) {
                out.emplace_back(r, r);
                if (cur_valid && EqualsIcase(cur, r))
                    has_cur = true;
            }
            if (cur_valid && !has_cur) {
                long long cur_area = static_cast<long long>(cur_w) * cur_h;
                auto pos = out.end();
                for (auto it = out.begin(); it != out.end(); ++it) {
                    int w = 0, h = 0;
                    if (ParseWxH(it->first, w, h)) {
                        long long area = static_cast<long long>(w) * h;
                        if (cur_area < area || (cur_area == area && cur_w < w)) {
                            pos = it;
                            break;
                        }
                    }
                }
                out.insert(pos, { cur, cur });
            }
            return out;
        }
        if (std::strcmp(def.key, "vid_display") == 0) {
            if (displays.empty()) {
                out.emplace_back("0", "Display 1 (Primary)");
                return out;
            }
            for (const auto &d : displays) {
                char idx_buf[16];
                std::snprintf(idx_buf, sizeof(idx_buf), "%d", d.first);
                std::string label = d.second;
                if (label.size() > 38) label = label.substr(0, 35) + "...";
                out.emplace_back(idx_buf, label);
            }
            return out;
        }
        if (std::strcmp(def.key, "in_gamepadIndex") == 0) {
            if (gamepads.empty()) {
                out.emplace_back("0", "No Controller Detected");
                return out;
            }
            for (const auto &gp_entry : gamepads) {
                char idx_buf[16];
                std::snprintf(idx_buf, sizeof(idx_buf), "%d", gp_entry.first);
                std::string label = std::to_string(gp_entry.first + 1) + ": " + gp_entry.second;
                if (label.size() > 38) label = label.substr(0, 35) + "...";
                out.emplace_back(idx_buf, label);
            }
            return out;
        }
        out.reserve(def.choices.size());
        for (const auto &ch : def.choices) {
            out.emplace_back(ch.first, ch.second);
        }
        return out;
    }

    void RefreshDisplayList()
    {
        if (host.fetch_displays) {
            displays = host.fetch_displays();
        }
    }

    void RefreshAudioStatus()
    {
        if (host.fetch_audio_devices) {
            audio_devices = host.fetch_audio_devices();
        }
        if (host.fetch_hrtf_profiles) {
            hrtf_profiles = host.fetch_hrtf_profiles();
        }
        bool paused = false;
        std::string np = host.get_now_playing ? host.get_now_playing(paused) : std::string();
        if (np.empty()) {
            SetBound(now_playing_label, std::string("No track playing"), "now_playing_label");
            SetBound(now_playing_paused, false, "now_playing_paused");
        } else {
            std::string full = paused ? (np + " (Paused)") : np;
            SetBound(now_playing_label, full, "now_playing_label");
            SetBound(now_playing_paused, paused, "now_playing_paused");
        }
    }

    void RefreshGamepadStatus(bool refresh_devices)
    {
        if (refresh_devices && host.fetch_gamepads) {
            gamepads = host.fetch_gamepads();
        }
        GamepadTelemetry t;
        if (!host.get_gamepad_telemetry || !host.get_gamepad_telemetry(t)) {
            return;
        }

        if (t.connected) {
            SetBound(gp_status_title, t.active_name, "gp_status_title");
            std::string caps = "Family: " + t.prompt_family + " | Pads: " + std::to_string(std::max(1, t.connected_count));
            if (t.handover_count > 0)
                caps += " | Handovers: " + std::to_string(t.handover_count);
            if (t.twin_echoes_ignored > 0)
                caps += " | Twins Filtered: " + std::to_string(t.twin_echoes_ignored);
            caps += t.has_gyro ? (t.has_accel ? " | IMU: Gyro+Accel" : " | IMU: Gyro") : " | IMU: None";
            if (t.has_trigger_rumble) caps += " | Impulse Triggers";
            SetBound(gp_status_meta, caps, "gp_status_meta");
            SetBound(gp_battery_pill, std::string("BAT: ") + t.battery_label, "gp_battery_pill");
        } else {
            SetBound(gp_status_title, std::string("No Controller Detected"), "gp_status_title");
            SetBound(gp_status_meta, std::string("Connect Xbox, DualSense, Switch Pro, or Steam Deck (USB/BT) for live motion, sticks, triggers & haptics."), "gp_status_meta");
            SetBound(gp_battery_pill, std::string("Disconnected"), "gp_battery_pill");
        }
        SetBound(gp_low_battery, t.low_battery_warning, "gp_low_battery");

        /* Active-family glyph labels */
        if (t.prompt_family == "playstation") {
            SetBound(gp_lbl_south, std::string("Cross"), "gp_lbl_south");
            SetBound(gp_lbl_east, std::string("Circle"), "gp_lbl_east");
            SetBound(gp_lbl_west, std::string("Square"), "gp_lbl_west");
            SetBound(gp_lbl_north, std::string("Tri"), "gp_lbl_north");
            SetBound(gp_lbl_lb, std::string("L1"), "gp_lbl_lb");
            SetBound(gp_lbl_rb, std::string("R1"), "gp_lbl_rb");
            SetBound(gp_lbl_lt, std::string("L2"), "gp_lbl_lt");
            SetBound(gp_lbl_rt, std::string("R2"), "gp_lbl_rt");
            SetBound(gp_lbl_back, std::string("Create"), "gp_lbl_back");
            SetBound(gp_lbl_start, std::string("Opts"), "gp_lbl_start");
        } else if (t.prompt_family == "nintendo") {
            SetBound(gp_lbl_south, std::string("B"), "gp_lbl_south");
            SetBound(gp_lbl_east, std::string("A"), "gp_lbl_east");
            SetBound(gp_lbl_west, std::string("Y"), "gp_lbl_west");
            SetBound(gp_lbl_north, std::string("X"), "gp_lbl_north");
            SetBound(gp_lbl_lb, std::string("L"), "gp_lbl_lb");
            SetBound(gp_lbl_rb, std::string("R"), "gp_lbl_rb");
            SetBound(gp_lbl_lt, std::string("ZL"), "gp_lbl_lt");
            SetBound(gp_lbl_rt, std::string("ZR"), "gp_lbl_rt");
            SetBound(gp_lbl_back, std::string("-"), "gp_lbl_back");
            SetBound(gp_lbl_start, std::string("+"), "gp_lbl_start");
        } else {
            SetBound(gp_lbl_south, std::string("A"), "gp_lbl_south");
            SetBound(gp_lbl_east, std::string("B"), "gp_lbl_east");
            SetBound(gp_lbl_west, std::string("X"), "gp_lbl_west");
            SetBound(gp_lbl_north, std::string("Y"), "gp_lbl_north");
            SetBound(gp_lbl_lb, std::string("LB"), "gp_lbl_lb");
            SetBound(gp_lbl_rb, std::string("RB"), "gp_lbl_rb");
            SetBound(gp_lbl_lt, std::string("LT"), "gp_lbl_lt");
            SetBound(gp_lbl_rt, std::string("RT"), "gp_lbl_rt");
            SetBound(gp_lbl_back, std::string("View"), "gp_lbl_back");
            SetBound(gp_lbl_start, std::string("Menu"), "gp_lbl_start");
        }

        auto fmt_dp = [](float v) -> std::string {
            char b[24];
            std::snprintf(b, sizeof(b), "%.1fdp", v);
            return std::string(b);
        };
        auto fmt_pct = [](float v) -> std::string {
            char b[24];
            std::snprintf(b, sizeof(b), "%.0f%%", std::clamp(v * 100.0f, 0.0f, 100.0f));
            return std::string(b);
        };

        const float arena = 92.0f;
        const float half = arena * 0.5f;
        float dz_l = std::clamp(t.deadzone_left, 0.0f, 0.90f);
        float dz_r = std::clamp(t.deadzone_right, 0.0f, 0.90f);
        float out_dz = std::clamp(t.outer_deadzone, 0.0f, 0.40f);
        float out_d = std::max(8.0f, (1.0f - out_dz) * arena);
        float dz_l_d = std::max(6.0f, dz_l * arena);
        float dz_r_d = std::max(6.0f, dz_r * arena);

        SetBound(gp_dz_l_pct, fmt_pct(dz_l), "gp_dz_l_pct");
        SetBound(gp_dz_r_pct, fmt_pct(dz_r), "gp_dz_r_pct");
        SetBound(gp_out_sz, fmt_dp(out_d), "gp_out_sz");
        SetBound(gp_out_off, fmt_dp((arena - out_d) * 0.5f), "gp_out_off");
        SetBound(gp_dz_l_sz, fmt_dp(dz_l_d), "gp_dz_l_sz");
        SetBound(gp_dz_l_off, fmt_dp((arena - dz_l_d) * 0.5f), "gp_dz_l_off");
        SetBound(gp_dz_r_sz, fmt_dp(dz_r_d), "gp_dz_r_sz");
        SetBound(gp_dz_r_off, fmt_dp((arena - dz_r_d) * 0.5f), "gp_dz_r_off");

        float lx = std::clamp(t.left_x, -1.0f, 1.0f);
        float ly = std::clamp(t.left_y, -1.0f, 1.0f);
        float rx = std::clamp(t.right_x, -1.0f, 1.0f);
        float ry = std::clamp(t.right_y, -1.0f, 1.0f);
        SetBound(gp_dot_lx, fmt_dp(half + lx * 40.0f - 5.0f), "gp_dot_lx");
        SetBound(gp_dot_ly, fmt_dp(half + ly * 40.0f - 5.0f), "gp_dot_ly");
        SetBound(gp_dot_rx, fmt_dp(half + rx * 40.0f - 5.0f), "gp_dot_rx");
        SetBound(gp_dot_ry, fmt_dp(half + ry * 40.0f - 5.0f), "gp_dot_ry");

        char buf[128];
        std::snprintf(buf, sizeof(buf), "(%+.2f, %+.2f)", lx, ly);
        SetBound(gp_l_coord, std::string(buf), "gp_l_coord");
        std::snprintf(buf, sizeof(buf), "(%+.2f, %+.2f)", rx, ry);
        SetBound(gp_r_coord, std::string(buf), "gp_r_coord");

        std::string lt_p = fmt_pct(t.left_trigger);
        std::string rt_p = fmt_pct(t.right_trigger);
        SetBound(gp_lt_pct, lt_p, "gp_lt_pct");
        SetBound(gp_rt_pct, rt_p, "gp_rt_pct");
        SetBound(gp_lt_width, lt_p, "gp_lt_width");
        SetBound(gp_rt_width, rt_p, "gp_rt_width");
        SetBound(gp_buttons_mask, static_cast<int>(t.buttons_mask & 0x7FFFFFFFu), "gp_buttons_mask");
        static const uint32_t kGpBtnBits[16] = {
            1u, 2u, 4u, 8u, 512u, 1024u, 128u, 256u,
            2048u, 4096u, 8192u, 16384u, 16u, 64u, 2097152u, 4194304u
        };
        for (int i = 0; i < 16; i++) {
            char bname[16];
            std::snprintf(bname, sizeof(bname), "gp_btn_%d", i);
            SetBound(gp_btn[i], (t.buttons_mask & kGpBtnBits[i]) != 0u, bname);
        }

        for (int i = 0; i < 16; i++) {
            float bar_h = std::clamp((t.gyro_trace[i] / 120.0f) * 28.0f, 2.0f, 28.0f);
            char var_name[16];
            std::snprintf(var_name, sizeof(var_name), "gp_gt_%d", i);
            SetBound(gp_gt[i], fmt_dp(bar_h), var_name);
        }

        std::snprintf(buf, sizeof(buf), "Sticks  L (%+.2f, %+.2f)   R (%+.2f, %+.2f)",
                      t.left_x, t.left_y, t.right_x, t.right_y);
        SetBound(gp_sticks_label, std::string(buf), "gp_sticks_label");

        if (t.has_gyro || std::fabs(t.gyro_yaw_dps) > 0.01f || std::fabs(t.gyro_pitch_dps) > 0.01f) {
            std::snprintf(buf, sizeof(buf), "Gyro  Yaw %+.1f deg/s   Pitch %+.1f deg/s",
                          t.gyro_yaw_dps, t.gyro_pitch_dps);
        } else {
            std::snprintf(buf, sizeof(buf), "Gyro  No IMU sensor active");
        }
        SetBound(gp_gyro_label, std::string(buf), "gp_gyro_label");

        if (t.gyro_calibrating) {
            std::snprintf(buf, sizeof(buf), "Calibration  Hold still... %.0f%% (%.2f deg/s)",
                          t.gyro_cal_progress * 100.0f, t.gyro_stability_dps);
        } else if (t.gyro_calibrated) {
            std::snprintf(buf, sizeof(buf), "Calibration  Locked (drift %.2f deg/s)",
                          t.gyro_stability_dps);
        } else {
            std::snprintf(buf, sizeof(buf), "Calibration  Auto-ready (stability %.2f deg/s)",
                          t.gyro_stability_dps);
        }
        SetBound(gp_cal_label, std::string(buf), "gp_cal_label");

        if (t.rumble_low > 0.01f || t.rumble_high > 0.01f || t.rumble_lt > 0.01f || t.rumble_rt > 0.01f) {
            std::snprintf(buf, sizeof(buf), "Haptics  Lo %.0f%%  Hi %.0f%%  Trig %.0f/%.0f%% (damp %.0f%%)",
                          t.rumble_low * 100.0f, t.rumble_high * 100.0f,
                          t.rumble_lt * 100.0f, t.rumble_rt * 100.0f,
                          t.rumble_dampen * 100.0f);
        } else {
            std::snprintf(buf, sizeof(buf), "Haptics  Idle (gyro dampen ready)");
        }
        SetBound(gp_rumble_label, std::string(buf), "gp_rumble_label");
    }

    void ResetAllSlotCaches()
    {
        for (size_t g = 0; g < kSettingsTabGroups; ++g) {
            for (auto &s : tab_setting_slots[g]) s = SettingSlotDom{};
            settings_pagers[g] = nullptr;
            settings_pager_lbls[g] = nullptr;
            settings_pager_cache[g].clear();
            settings_pager_vis[g] = false;
            tab_populated[g] = false;
            tab_offsets[g] = 0;
        }
        for (auto &b : settings_tab_btns) b = nullptr;
        for (auto &p : settings_panes) p = nullptr;
        active_settings_pane = -1;
        active_settings_btn = -1;
        for (auto &s : storage_slots) s = StorageSlotDom{};
        for (auto &s : map_slots) s = MapSlotDom{};
        for (auto &s : server_slots) s = ServerSlotDom{};
        for (auto &s : demo_slots) s = DemoSlotDom{};
        for (auto &s : save_slots) s = SaveSlotDom{};
        for (auto &s : mod_slots) s = ModSlotDom{};
        maps_win_lbl = nullptr; maps_win_base = -1.0f; maps_win_cache.clear();
        servers_win_lbl = nullptr; servers_win_base = -1.0f; servers_win_cache.clear();
        demos_win_lbl = nullptr; demos_win_base = -1.0f; demos_win_cache.clear();
        demos_win_lbl2 = nullptr; demos_win_base2 = -1.0f; demos_win_cache2.clear();
    }

    void ResetSlotBaselines()
    {
        for (auto &s : map_slots) { s.base_title = -1.0f; s.base_bsp = -1.0f; s.base_types = -1.0f; }
        for (auto &s : server_slots) { s.base_name = -1.0f; s.base_map = -1.0f; s.base_players = -1.0f; s.base_ping = -1.0f; }
        for (auto &s : demo_slots) { s.base_name = -1.0f; s.base_ext = -1.0f; }
        maps_win_base = -1.0f;
        servers_win_base = -1.0f;
        demos_win_base = -1.0f;
        demos_win_base2 = -1.0f;
    }

    /* Fast zero-reflow single-line text update via upstream RmlUi 6.3
     * ElementText::SuppressAutoLayout() + ClearLines()/AddLine().
     * Returns true if a full document layout pass is still required (first layout). */
    static bool SetSlotTextFast(Rml::ElementText *tn, std::string &cache, float &baseline_y,
                                const std::string &val, bool right_align = false)
    {
        if (!tn) return false;
        if (baseline_y < 0.0f && !tn->GetLines().empty()) {
            baseline_y = tn->GetLines()[0].position.y;
        }
        if (cache == val) return false;
        cache = val;
        if (baseline_y >= 0.0f) {
            tn->SuppressAutoLayout();
            tn->SetText(val);
            tn->ClearLines();
            if (!val.empty()) {
                float px = 0.0f;
                if (right_align) {
                    Rml::Element *parent = tn->GetParentNode();
                    float box_w = parent ? parent->GetBox().GetSize(Rml::BoxArea::Content).x : 0.0f;
                    int sw = Rml::ElementUtilities::GetStringWidth(tn, val);
                    px = std::max(0.0f, box_w - static_cast<float>(sw));
                }
                tn->AddLine(Rml::Vector2f(px, baseline_y), val);
            }
            return false;
        }
        tn->SetText(val);
        return true;
    }

    static Rml::ElementText *EnsureTextChild(Rml::Element *el)
    {
        if (!el) return nullptr;
        if (Rml::Element *first = el->GetFirstChild()) {
            if (first->GetTagName() == "#text")
                return static_cast<Rml::ElementText *>(first);
        }
        Rml::ElementDocument *doc = el->GetOwnerDocument();
        if (!doc) return nullptr;
        Rml::ElementPtr tn = doc->CreateTextNode(Rml::String());
        Rml::ElementText *raw = static_cast<Rml::ElementText *>(tn.get());
        el->AppendChild(std::move(tn));
        return raw;
    }

    static void SetSlotText(Rml::ElementText *tn, std::string &cache, const std::string &val)
    {
        if (!tn || cache == val) return;
        cache = val;
        tn->SetText(val);
    }

    static void SetSlotVisible(Rml::Element *el, bool &cache, bool vis)
    {
        if (!el || cache == vis) return;
        cache = vis;
        el->SetClass("hidden", !vis);
    }

    void InitSettingSlotGroup(Rml::ElementDocument *doc, size_t group,
                              const char *host_id, const char *pager_id, const char *pager_lbl_id)
    {
        settings_pagers[group] = doc->GetElementById(pager_id);
        settings_pager_lbls[group] = EnsureTextChild(doc->GetElementById(pager_lbl_id));
        settings_pager_vis[group] = false;
        settings_pager_cache[group].clear();

        Rml::Element *host_el = doc->GetElementById(host_id);
        if (!host_el) return;
        std::string html;
        html.reserve(kMaxSettingSlots * 512);
        for (size_t i = 0; i < kMaxSettingSlots; ++i) {
            char buf[640];
            std::snprintf(buf, sizeof(buf),
                "<div id=\"sg%zu_%zu\" class=\"setting-row slot-empty\">"
                "<div class=\"setting-info\">"
                "<div id=\"sg%zu_%zu_l\" class=\"setting-label\"></div>"
                "<div id=\"sg%zu_%zu_d\" class=\"setting-desc\"></div>"
                "</div>"
                "<div class=\"setting-controls\">"
                "<div id=\"sg%zu_%zu_r\" class=\"reset-badge hidden\" data-event-click=\"reset_setting_slot(%zu, %zu)\">Reset</div>"
                "<div id=\"sg%zu_%zu_p\" class=\"btn btn-sm\" data-event-click=\"step_setting_slot(%zu, %zu, -1)\">&lt;</div>"
                "<div id=\"sg%zu_%zu_v\" class=\"setting-val\"></div>"
                "<div id=\"sg%zu_%zu_n\" class=\"btn btn-sm\" data-event-click=\"step_setting_slot(%zu, %zu, 1)\">&gt;</div>"
                "</div></div>",
                group, i, group, i, group, i,
                group, i, group, i,
                group, i, group, i,
                group, i,
                group, i, group, i);
            html += buf;
        }
        host_el->SetInnerRML(html);
        for (size_t i = 0; i < kMaxSettingSlots; ++i) {
            auto &s = tab_setting_slots[group][i];
            s = SettingSlotDom{};
            std::string p = "sg" + std::to_string(group) + "_" + std::to_string(i);
            s.row = doc->GetElementById(p);
            s.label = EnsureTextChild(doc->GetElementById(p + "_l"));
            s.desc = EnsureTextChild(doc->GetElementById(p + "_d"));
            s.reset = doc->GetElementById(p + "_r");
            s.prev = doc->GetElementById(p + "_p");
            s.val = EnsureTextChild(doc->GetElementById(p + "_v"));
            s.next = doc->GetElementById(p + "_n");
            s.visible = false;
            s.modified = false;
            s.disabled = false;
        }
    }

    void SyncSettingsTabVisibility(bool force_all = false)
    {
        int target_pane = !settings_filter.empty() ? 8 : std::clamp(settings_tab, 0, 7);
        int target_btn = settings_filter.empty() ? std::clamp(settings_tab, 0, 7) : -1;
        if (!force_all && target_pane == active_settings_pane && target_btn == active_settings_btn) {
            return;
        }
        if (force_all) {
            for (int i = 0; i < 8; ++i) {
                if (settings_tab_btns[i]) {
                    settings_tab_btns[i]->SetClass("active", i == target_btn);
                }
            }
            for (int i = 0; i < 9; ++i) {
                if (settings_panes[i]) {
                    const bool vis = (i == target_pane);
                    settings_panes[i]->SetClass("tab-inactive", false);
                    settings_panes[i]->SetProperty("visibility", vis ? "visible" : "hidden");
                }
            }
        } else {
            if (active_settings_btn >= 0 && active_settings_btn < 8 && settings_tab_btns[active_settings_btn])
                settings_tab_btns[active_settings_btn]->SetClass("active", false);
            if (target_btn >= 0 && target_btn < 8 && settings_tab_btns[target_btn])
                settings_tab_btns[target_btn]->SetClass("active", true);
            if (active_settings_pane >= 0 && active_settings_pane < 9 && settings_panes[active_settings_pane]) {
                settings_panes[active_settings_pane]->SetProperty("visibility", "hidden");
            }
            if (target_pane >= 0 && target_pane < 9 && settings_panes[target_pane]) {
                settings_panes[target_pane]->SetProperty("visibility", "visible");
            }
        }
        active_settings_pane = target_pane;
        active_settings_btn = target_btn;
    }

    void InitDocumentSlots(const std::string &screen, Rml::ElementDocument *doc)
    {
        if (!doc) return;
        if (screen == "settings") {
            for (int i = 0; i < 8; ++i) {
                settings_tab_btns[i] = doc->GetElementById("tab-btn-" + std::to_string(i));
                settings_panes[i] = doc->GetElementById("pane-tab-" + std::to_string(i));
            }
            settings_panes[8] = doc->GetElementById("pane-search");
            InitSettingSlotGroup(doc, 0, "search-slot-host", "search-pager", "search-pager-lbl");
            InitSettingSlotGroup(doc, 1, "tab1-slot-host", "tab1-pager", "tab1-pager-lbl");
            InitSettingSlotGroup(doc, 2, "tab2-slot-host", "tab2-pager", "tab2-pager-lbl");
            InitSettingSlotGroup(doc, 3, "tab3-slot-host", "tab3-pager", "tab3-pager-lbl");
            InitSettingSlotGroup(doc, 4, "tab4-slot-host", "tab4-pager", "tab4-pager-lbl");
            InitSettingSlotGroup(doc, 5, "tab5-slot-host", "tab5-pager", "tab5-pager-lbl");
            InitSettingSlotGroup(doc, 6, "tab6-slot-host", "tab6-pager", "tab6-pager-lbl");
            for (int t = 1; t <= 6; ++t) {
                RebuildSettingsGroup(t, true);
            }
            SyncSettingsTabVisibility(true);
            if (Rml::Element *host_el = doc->GetElementById("storage-slot-host")) {
                std::string html;
                html.reserve(kMaxStorageSlots * 384);
                for (size_t i = 0; i < kMaxStorageSlots; ++i) {
                    char buf[512];
                    std::snprintf(buf, sizeof(buf),
                        "<div id=\"st_%zu\" class=\"setting-row hidden\">"
                        "<div class=\"setting-info\">"
                        "<div id=\"st_%zu_l\" class=\"setting-label\"></div>"
                        "<div id=\"st_%zu_p\" class=\"setting-desc\"></div>"
                        "</div>"
                        "<div class=\"setting-controls\">"
                        "<div id=\"st_%zu_s\" class=\"setting-val\"></div>"
                        "<div class=\"btn btn-sm\" data-event-click=\"open_storage_slot(%zu)\">Open</div>"
                        "</div></div>",
                        i, i, i, i, i);
                    html += buf;
                }
                host_el->SetInnerRML(html);
                for (size_t i = 0; i < kMaxStorageSlots; ++i) {
                    auto &s = storage_slots[i];
                    s = StorageSlotDom{};
                    std::string p = "st_" + std::to_string(i);
                    s.row = doc->GetElementById(p);
                    s.label = EnsureTextChild(doc->GetElementById(p + "_l"));
                    s.path = EnsureTextChild(doc->GetElementById(p + "_p"));
                    s.size = EnsureTextChild(doc->GetElementById(p + "_s"));
                    s.visible = false;
                }
            }
        } else if (screen == "campaigns") {
            if (Rml::Element *host_el = doc->GetElementById("maps-slot-host")) {
                std::string html;
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    char buf[384];
                    std::snprintf(buf, sizeof(buf),
                        "<div id=\"mr_%zu\" class=\"table-row hidden\" data-event-mouseover=\"preview_map_slot(%zu)\" data-event-click=\"launch_map_slot(%zu)\">"
                        "<div id=\"mr_%zu_t\" class=\"col-grow\"></div>"
                        "<div id=\"mr_%zu_b\" class=\"col-md\"></div>"
                        "<div id=\"mr_%zu_y\" class=\"col-sm\"></div>"
                        "<div class=\"col-sm\">PLAY &gt;</div></div>",
                        i, i, i, i, i, i);
                    html += buf;
                }
                host_el->SetInnerRML(html);
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    auto &s = map_slots[i];
                    s = MapSlotDom{};
                    std::string p = "mr_" + std::to_string(i);
                    s.row = doc->GetElementById(p);
                    s.title = EnsureTextChild(doc->GetElementById(p + "_t"));
                    s.bsp = EnsureTextChild(doc->GetElementById(p + "_b"));
                    s.types = EnsureTextChild(doc->GetElementById(p + "_y"));
                    s.visible = false;
                }
            }
            maps_win_lbl = EnsureTextChild(doc->GetElementById("maps-window-lbl"));
            maps_win_base = -1.0f;
            maps_win_cache.clear();
        } else if (screen == "multiplayer") {
            if (Rml::Element *host_el = doc->GetElementById("servers-slot-host")) {
                std::string html;
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    char buf[384];
                    std::snprintf(buf, sizeof(buf),
                        "<div id=\"svr_%zu\" class=\"table-row hidden\" data-event-click=\"connect_server_slot(%zu)\">"
                        "<div id=\"svr_%zu_n\" class=\"col-grow\"></div>"
                        "<div id=\"svr_%zu_m\" class=\"col-md\"></div>"
                        "<div id=\"svr_%zu_p\" class=\"col-sm\"></div>"
                        "<div id=\"svr_%zu_g\" class=\"col-sm\"></div></div>",
                        i, i, i, i, i, i);
                    html += buf;
                }
                host_el->SetInnerRML(html);
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    auto &s = server_slots[i];
                    s = ServerSlotDom{};
                    std::string p = "svr_" + std::to_string(i);
                    s.row = doc->GetElementById(p);
                    s.name = EnsureTextChild(doc->GetElementById(p + "_n"));
                    s.map = EnsureTextChild(doc->GetElementById(p + "_m"));
                    s.players = EnsureTextChild(doc->GetElementById(p + "_p"));
                    s.ping = EnsureTextChild(doc->GetElementById(p + "_g"));
                    s.visible = false;
                }
            }
            servers_win_lbl = EnsureTextChild(doc->GetElementById("servers-window-lbl"));
            servers_win_base = -1.0f;
            servers_win_cache.clear();
        } else if (screen == "demos") {
            if (Rml::Element *host_el = doc->GetElementById("demos-slot-host")) {
                std::string html;
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    char buf[320];
                    std::snprintf(buf, sizeof(buf),
                        "<div id=\"dr_%zu\" class=\"table-row hidden\" data-event-click=\"play_demo_slot(%zu)\">"
                        "<div id=\"dr_%zu_n\" class=\"col-grow\"></div>"
                        "<div id=\"dr_%zu_e\" class=\"col-md\"></div>"
                        "<div class=\"col-sm\">PLAY &gt;</div></div>",
                        i, i, i, i);
                    html += buf;
                }
                host_el->SetInnerRML(html);
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    auto &s = demo_slots[i];
                    s = DemoSlotDom{};
                    std::string p = "dr_" + std::to_string(i);
                    s.row = doc->GetElementById(p);
                    s.name = EnsureTextChild(doc->GetElementById(p + "_n"));
                    s.ext = EnsureTextChild(doc->GetElementById(p + "_e"));
                    s.visible = false;
                }
            }
            demos_win_lbl = EnsureTextChild(doc->GetElementById("demos-window-lbl"));
            demos_win_base = -1.0f;
            demos_win_cache.clear();
            demos_win_lbl2 = EnsureTextChild(doc->GetElementById("demos-window-lbl2"));
            demos_win_base2 = -1.0f;
            demos_win_cache2.clear();
        } else if (screen == "saves") {
            if (Rml::Element *host_el = doc->GetElementById("saves-slot-host")) {
                std::string html;
                for (size_t i = 0; i < kMaxSaveSlots; ++i) {
                    char buf[640];
                    std::snprintf(buf, sizeof(buf),
                        "<div id=\"sav_%zu\" class=\"table-row hidden\">"
                        "<div id=\"sav_%zu_l\" class=\"col-md\"></div>"
                        "<div id=\"sav_%zu_c\" class=\"col-grow\"></div>"
                        "<div class=\"col-sm\"><span id=\"sav_%zu_ld\" class=\"btn btn-sm hidden\" data-event-click=\"load_save_slot(%zu)\">Load</span></div>"
                        "<div id=\"sav_%zu_sc\" class=\"col-sm hidden\"><span id=\"sav_%zu_sv\" class=\"btn btn-primary btn-sm hidden\" data-event-click=\"write_save_slot(%zu)\">Save</span></div>"
                        "<div class=\"col-sm\"><span id=\"sav_%zu_dl\" class=\"btn btn-danger btn-sm hidden\" data-event-click=\"delete_save_slot(%zu)\">Delete</span></div>"
                        "</div>",
                        i, i, i, i, i, i, i, i, i, i);
                    html += buf;
                }
                host_el->SetInnerRML(html);
                for (size_t i = 0; i < kMaxSaveSlots; ++i) {
                    auto &s = save_slots[i];
                    s = SaveSlotDom{};
                    std::string p = "sav_" + std::to_string(i);
                    s.row = doc->GetElementById(p);
                    s.label = EnsureTextChild(doc->GetElementById(p + "_l"));
                    s.comment = EnsureTextChild(doc->GetElementById(p + "_c"));
                    s.load_btn = doc->GetElementById(p + "_ld");
                    s.save_col = doc->GetElementById(p + "_sc");
                    s.save_btn = doc->GetElementById(p + "_sv");
                    s.del_btn = doc->GetElementById(p + "_dl");
                    s.visible = false;
                    s.occupied = false;
                    s.writable = false;
                    s.deletable = false;
                    s.save_col_vis = false;
                }
            }
        } else if (screen == "mods") {
            if (Rml::Element *host_el = doc->GetElementById("mods-slot-host")) {
                std::string html;
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    char buf[320];
                    std::snprintf(buf, sizeof(buf),
                        "<div id=\"mod_%zu\" class=\"table-row hidden\" data-event-click=\"load_mod_slot(%zu)\">"
                        "<div id=\"mod_%zu_t\" class=\"col-grow\"></div>"
                        "<div id=\"mod_%zu_d\" class=\"col-md\"></div>"
                        "<div class=\"col-sm\">LOAD &gt;</div></div>",
                        i, i, i, i);
                    html += buf;
                }
                host_el->SetInnerRML(html);
                for (size_t i = 0; i < kMaxVisibleRows; ++i) {
                    auto &s = mod_slots[i];
                    s = ModSlotDom{};
                    std::string p = "mod_" + std::to_string(i);
                    s.row = doc->GetElementById(p);
                    s.title = EnsureTextChild(doc->GetElementById(p + "_t"));
                    s.dir = EnsureTextChild(doc->GetElementById(p + "_d"));
                    s.visible = false;
                }
            }
        }
    }

    void SyncStorageSlots()
    {
        for (size_t i = 0; i < kMaxStorageSlots; ++i) {
            auto &s = storage_slots[i];
            if (!s.row) continue;
            if (i < storage_rows.size()) {
                SetSlotVisible(s.row, s.visible, true);
                SetSlotText(s.label, s.cached_label, storage_rows[i].label);
                SetSlotText(s.path, s.cached_path, storage_rows[i].path);
                SetSlotText(s.size, s.cached_size, storage_rows[i].size_label);
            } else {
                SetSlotVisible(s.row, s.visible, false);
            }
        }
    }

    static void SetSlotEmpty(Rml::Element *el, bool &cache, bool vis)
    {
        if (!el || cache == vis) return;
        cache = vis;
        el->SetClass("slot-empty", !vis);
    }

    void SyncSettingsGroupSlots(int group)
    {
        if (group < 0 || group >= static_cast<int>(kSettingsTabGroups)) return;
        const auto &rows = tab_settings[group];
        int &offset = tab_offsets[group];
        int total = static_cast<int>(rows.size());
        if (offset < 0) offset = 0;
        if (total > 0 && offset >= total)
            offset = std::max(0, total - static_cast<int>(kMaxSettingSlots));

        size_t shown = 0;
        for (size_t i = 0; i < kMaxSettingSlots; ++i) {
            auto &s = tab_setting_slots[group][i];
            if (!s.row) continue;
            size_t idx = static_cast<size_t>(offset) + i;
            if (idx < rows.size()) {
                const auto &rv = rows[idx];
                SetSlotEmpty(s.row, s.visible, true);
                if (s.disabled != !rv.enabled) {
                    s.disabled = !rv.enabled;
                    s.row->SetClass("disabled", s.disabled);
                    if (s.prev) s.prev->SetClass("hidden", s.disabled);
                    if (s.next) s.next->SetClass("hidden", s.disabled);
                }
                SetSlotVisible(s.reset, s.modified, rv.modified);
                SetSlotText(s.label, s.cached_label, rv.label);
                SetSlotText(s.desc, s.cached_desc, rv.desc);
                SetSlotText(s.val, s.cached_val, rv.value_label);
                shown++;
            } else {
                SetSlotEmpty(s.row, s.visible, false);
            }
        }

        bool paging = total > static_cast<int>(kMaxSettingSlots);
        SetSlotVisible(settings_pagers[group], settings_pager_vis[group], paging);
        if (paging) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d settings",
                          offset + 1, offset + static_cast<int>(shown), total);
            SetSlotText(settings_pager_lbls[group], settings_pager_cache[group], std::string(buf));
        }
    }

    void SyncSettingsSlots()
    {
        int group = !settings_filter.empty() ? 0 : settings_tab;
        if (group >= 0 && group < static_cast<int>(kSettingsTabGroups)) {
            SyncSettingsGroupSlots(group);
        }
    }

    bool SyncMapSlots()
    {
        bool need_layout = false;
        for (size_t i = 0; i < kMaxVisibleRows; ++i) {
            auto &s = map_slots[i];
            if (!s.row) continue;
            if (i < vis_maps.size()) {
                if (!s.visible) { SetSlotVisible(s.row, s.visible, true); need_layout = true; }
                need_layout |= SetSlotTextFast(s.title, s.cached_title, s.base_title, vis_maps[i].title, false);
                need_layout |= SetSlotTextFast(s.bsp, s.cached_bsp, s.base_bsp, vis_maps[i].bsp, false);
                need_layout |= SetSlotTextFast(s.types, s.cached_types, s.base_types, vis_maps[i].types, true);
            } else {
                if (s.visible) { SetSlotVisible(s.row, s.visible, false); need_layout = true; }
            }
        }
        SetBound(maps_visible_count, static_cast<int>(vis_maps.size()), "maps_visible_count");
        return need_layout;
    }

    bool SyncServerSlots()
    {
        bool need_layout = false;
        for (size_t i = 0; i < kMaxVisibleRows; ++i) {
            auto &s = server_slots[i];
            if (!s.row) continue;
            if (i < vis_servers.size()) {
                if (!s.visible) { SetSlotVisible(s.row, s.visible, true); need_layout = true; }
                need_layout |= SetSlotTextFast(s.name, s.cached_name, s.base_name, vis_servers[i].name, false);
                need_layout |= SetSlotTextFast(s.map, s.cached_map, s.base_map, vis_servers[i].map, false);
                need_layout |= SetSlotTextFast(s.players, s.cached_players, s.base_players, vis_servers[i].players, true);
                need_layout |= SetSlotTextFast(s.ping, s.cached_ping, s.base_ping, std::to_string(vis_servers[i].ping) + " ms", true);
            } else {
                if (s.visible) { SetSlotVisible(s.row, s.visible, false); need_layout = true; }
            }
        }
        return need_layout;
    }

    bool SyncDemoSlots()
    {
        bool need_layout = false;
        for (size_t i = 0; i < kMaxVisibleRows; ++i) {
            auto &s = demo_slots[i];
            if (!s.row) continue;
            if (i < vis_demos.size()) {
                if (!s.visible) { SetSlotVisible(s.row, s.visible, true); need_layout = true; }
                need_layout |= SetSlotTextFast(s.name, s.cached_name, s.base_name, vis_demos[i].name, false);
                need_layout |= SetSlotTextFast(s.ext, s.cached_ext, s.base_ext, vis_demos[i].ext, false);
            } else {
                if (s.visible) { SetSlotVisible(s.row, s.visible, false); need_layout = true; }
            }
        }
        SetBound(demos_visible_count, static_cast<int>(vis_demos.size()), "demos_visible_count");
        return need_layout;
    }

    void SyncSaveSlots()
    {
        for (size_t i = 0; i < kMaxSaveSlots; ++i) {
            auto &s = save_slots[i];
            if (!s.row) continue;
            if (i < vis_saves.size()) {
                const auto &sv = vis_saves[i];
                SetSlotVisible(s.row, s.visible, true);
                SetSlotText(s.label, s.cached_label, sv.label);
                SetSlotText(s.comment, s.cached_comment, sv.comment);
                SetSlotVisible(s.load_btn, s.occupied, sv.occupied);
                SetSlotVisible(s.save_col, s.save_col_vis, in_game);
                SetSlotVisible(s.save_btn, s.writable, in_game && sv.writable);
                SetSlotVisible(s.del_btn, s.deletable, sv.deletable);
            } else {
                SetSlotVisible(s.row, s.visible, false);
            }
        }
    }

    void SyncModSlots()
    {
        for (size_t i = 0; i < kMaxVisibleRows; ++i) {
            auto &s = mod_slots[i];
            if (!s.row) continue;
            if (i < vis_mods.size()) {
                SetSlotVisible(s.row, s.visible, true);
                SetSlotText(s.title, s.cached_title, vis_mods[i].title);
                SetSlotText(s.dir, s.cached_dir, vis_mods[i].dir);
            } else {
                SetSlotVisible(s.row, s.visible, false);
            }
        }
        SetBound(mods_visible_count, static_cast<int>(vis_mods.size()), "mods_visible_count");
    }

    void RefreshStorageInfo()
    {
        std::string mode = "normal";
        std::string cache_sum = "0 cache file(s) (0 B)";
        std::vector<StorageRowView> rows;
        if (host.fetch_storage_info) {
            rows = host.fetch_storage_info(mode, cache_sum);
        }
        SetBound(storage_mode_label, mode, "storage_mode_label");
        SetBound(storage_cache_summary, cache_sum, "storage_cache_summary");
        storage_rows = std::move(rows);
        SyncStorageSlots();
        dirty_layout = true;
    }

    std::string CurrentSettingValue(const SettingDef &def) const
    {
        if (std::strcmp(def.key, "vid_fullscreen") == 0) {
            int mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
            if (mode >= 2) return "2";
            if (mode == 1 || mode < 0) return "1";
            return "0";
        }
        if (std::strcmp(def.key, "vid_resolution") == 0) {
            int mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
            if (mode == 1 || mode < 0) return "desktop";
            if (mode >= 2) return std::to_string(mode);
            return ExtractGeometrySize(EffectiveCvar("vid_geometry", ""), width, height);
        }
        /* Show staged draft value if one exists in the display transaction. */
        for (size_t i = 0; i < tx.count; ++i) {
            if (std::strcmp(tx.entries[i].cvar_name, def.key) == 0)
                return tx.entries[i].new_value;
        }
        if (std::strcmp(def.key, "al_device") == 0 ||
            std::strcmp(def.key, "s_alHrtfId") == 0) {
            return host.get_cvar ? host.get_cvar(def.key) : std::string();
        }
        return GetCvar(def.key, def.choices.empty() ? "" : def.choices[0].first);
    }

    void RebuildSettingsGroup(int group, bool force)
    {
        const bool searching = (group == 0);
        if (!searching && (group < 1 || group > 6)) return;
        if (searching && settings_filter.empty()) return;

        presets_host_t ph = MakePresetsHost();
        presets_host_t eff_ph = MakeEffectivePresetsHost();
        experience_preset_t pid = Presets_FindByKey(preset_key.c_str());
        if (pid == PRESET_INVALID) pid = PRESET_BALANCED;

        std::vector<SettingRowView> next;
        next.reserve(tab_settings[group].size() ? tab_settings[group].size() : 24);
        for (const auto &def : GetSettingDefs()) {
            if (!searching && def.tab != group) continue;
            if (searching && !ContainsIcase(def.label, settings_filter) &&
                !ContainsIcase(def.desc, settings_filter) &&
                !ContainsIcase(def.key, settings_filter)) {
                continue;
            }
            SettingRowView row;
            row.key = def.key;
            row.label = def.label;
            const char *reason = "";
            row.enabled = Settings_EvaluateDependencyWithHost(def.dep, &eff_ph, &reason);
            row.desc = row.enabled ? def.desc : (reason && reason[0] ? std::string(reason) : std::string(def.desc));
            row.modified = Presets_IsRowModifiedWithHost(pid, def.key, &ph);

            std::string cur = CurrentSettingValue(def);
            row.value_label = cur;
            bool matched = false;
            const bool is_dynamic_choice =
                (std::strcmp(def.key, "al_device") == 0 ||
                 std::strcmp(def.key, "s_alHrtfId") == 0 ||
                 std::strcmp(def.key, "vid_display") == 0 ||
                 std::strcmp(def.key, "vid_resolution") == 0 ||
                 std::strcmp(def.key, "in_gamepadIndex") == 0);
            if (!is_dynamic_choice) {
                for (const auto &ch : def.choices) {
                    if (EqualsIcase(cur, ch.first)) {
                        row.value_label = ch.second;
                        matched = true;
                        break;
                    }
                }
                if (!matched && !cur.empty() && !def.choices.empty()) {
                    char *endp = nullptr;
                    double v = std::strtod(cur.c_str(), &endp);
                    if (endp && *endp == '\0') {
                        for (const auto &ch : def.choices) {
                            char *cend = nullptr;
                            double cv = std::strtod(ch.first, &cend);
                            if (cend && *cend == '\0' && std::fabs(v - cv) < 0.005) {
                                row.value_label = ch.second;
                                break;
                            }
                        }
                    }
                }
            } else {
                auto choices = ChoicesForSetting(def, cur);
                for (const auto &ch : choices) {
                    if (EqualsIcase(cur, ch.first)) {
                        row.value_label = ch.second;
                        matched = true;
                        break;
                    }
                }
                if (!matched && !cur.empty() && !choices.empty()) {
                    char *endp = nullptr;
                    double v = std::strtod(cur.c_str(), &endp);
                    if (endp && *endp == '\0') {
                        for (const auto &ch : choices) {
                            char *cend = nullptr;
                            double cv = std::strtod(ch.first.c_str(), &cend);
                            if (cend && *cend == '\0' && std::fabs(v - cv) < 0.005) {
                                row.value_label = ch.second;
                                matched = true;
                                break;
                            }
                        }
                    }
                }
                if (!matched && std::strcmp(def.key, "vid_resolution") == 0 && !choices.empty()) {
                    row.value_label = choices[0].second;
                }
            }
            next.push_back(std::move(row));
        }

        auto &cur_vec = tab_settings[group];
        bool changed = force || !tab_populated[group] || (next.size() != cur_vec.size());
        if (!changed) {
            for (size_t i = 0; i < next.size(); ++i) {
                if (next[i].key != cur_vec[i].key ||
                    next[i].value_label != cur_vec[i].value_label ||
                    next[i].enabled != cur_vec[i].enabled ||
                    next[i].modified != cur_vec[i].modified ||
                    next[i].desc != cur_vec[i].desc) {
                    changed = true;
                    break;
                }
            }
        }
        if (changed) {
            cur_vec = std::move(next);
            tab_populated[group] = true;
            SyncSettingsGroupSlots(group);
            dirty_layout = true;
        }
    }

    void RebuildSettingsRows()
    {
        SyncSettingsTabVisibility();
        const bool searching = !settings_filter.empty();
        if (searching) {
            RebuildSettingsGroup(0, false);
        } else if (settings_tab >= 1 && settings_tab <= 6) {
            RebuildSettingsGroup(settings_tab, false);
        }
    }

    void UpdateMapPreviewByBsp(const std::string &bsp, bool for_host)
    {
        std::string found_title = bsp;
        std::string found_types;
        std::string found_ls;

        for (const auto &m : all_maps) {
            if (ToLowerAscii(m.bsp) == ToLowerAscii(bsp)) {
                found_title = m.title.empty() ? m.bsp : m.title;
                found_types = m.types;
                found_ls = m.levelshot;
                break;
            }
        }

        if (for_host) {
            SetBound(host_map_title, found_title, "host_map_title");
            SetBound(host_map_types, found_types, "host_map_types");
            SetBound(host_map_levelshot, found_ls, "host_map_levelshot");
            SetBound(host_map_has_levelshot, !found_ls.empty(), "host_map_has_levelshot");
        } else {
            SetBound(selected_map_bsp, bsp, "selected_map_bsp");
            SetBound(selected_map_title, found_title, "selected_map_title");
            SetBound(selected_map_types, found_types, "selected_map_types");
            SetBound(selected_map_levelshot, found_ls, "selected_map_levelshot");
            SetBound(selected_map_has_levelshot, !found_ls.empty(), "selected_map_has_levelshot");
        }
    }

    void RebuildMapsWindow()
    {
        if (maps_filter_dirty) {
            filtered_maps.clear();
            filtered_maps.reserve(all_maps.size());
            for (size_t i = 0; i < all_maps.size(); ++i) {
                const auto &m = all_maps[i];
                if (ContainsIcase(m.title, maps_filter) || ContainsIcase(m.bsp, maps_filter) ||
                    ContainsIcase(m.types, maps_filter))
                    filtered_maps.push_back(i);
            }
            maps_filter_dirty = false;
        }
        int total = (int)filtered_maps.size();
        int max_off = std::max(0, total - (int)kMaxVisibleRows);
        if (maps_offset < 0) maps_offset = 0;
        if (maps_offset > max_off) maps_offset = max_off;

        vis_maps.clear();
        vis_maps.reserve(kMaxVisibleRows);
        for (int i = maps_offset; i < total && vis_maps.size() < kMaxVisibleRows; ++i)
            vis_maps.push_back(all_maps[filtered_maps[i]]);

        bool need_layout = SyncMapSlots();

        if (!vis_maps.empty()) {
            if (selected_map_bsp.empty())
                UpdateMapPreviewByBsp(vis_maps[0].bsp, false);
        } else if (!selected_map_bsp.empty()) {
            UpdateMapPreviewByBsp("", false);
        }

        char buf[64];
        std::snprintf(buf, sizeof(buf), "%d maps", total);
        SetBound(maps_total_label, std::string(buf), "maps_total_label");
        std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d",
                      total ? maps_offset + 1 : 0,
                      maps_offset + (int)vis_maps.size(), total);
        maps_window_label = buf;
        need_layout |= SetSlotTextFast(maps_win_lbl, maps_win_cache, maps_win_base, maps_window_label, false);
        if (need_layout) dirty_layout = true;
    }

    void RebuildServersWindow()
    {
        if (servers_filter_dirty) {
            filtered_servers.clear();
            filtered_servers.reserve(all_servers.size());
            for (size_t i = 0; i < all_servers.size(); ++i) {
                const auto &s = all_servers[i];
                if (srv_non_empty && s.num_players <= 0) continue;
                if (srv_not_full && s.max_players > 0 && s.num_players >= s.max_players) continue;
                if (!ContainsIcase(s.name, servers_filter) && !ContainsIcase(s.map, servers_filter))
                    continue;
                filtered_servers.push_back(i);
            }
            std::sort(filtered_servers.begin(), filtered_servers.end(),
                      [this](size_t ia, size_t ib) {
                          const ServerItem &a = all_servers[ia];
                          const ServerItem &b = all_servers[ib];
                          if (a.num_players != b.num_players) return a.num_players > b.num_players;
                          return a.ping < b.ping;
                      });
            servers_filter_dirty = false;
        }

        int total = (int)filtered_servers.size();
        int max_off = std::max(0, total - (int)kMaxVisibleRows);
        if (servers_offset < 0) servers_offset = 0;
        if (servers_offset > max_off) servers_offset = max_off;

        vis_servers.clear();
        vis_servers.reserve(kMaxVisibleRows);
        for (int i = servers_offset; i < total && vis_servers.size() < kMaxVisibleRows; ++i)
            vis_servers.push_back(all_servers[filtered_servers[i]]);

        bool need_layout = SyncServerSlots();

        char buf[64];
        std::snprintf(buf, sizeof(buf), "%d servers", total);
        SetBound(servers_total_label, std::string(buf), "servers_total_label");
        std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d",
                      total ? servers_offset + 1 : 0,
                      servers_offset + (int)vis_servers.size(), total);
        servers_window_label = buf;
        need_layout |= SetSlotTextFast(servers_win_lbl, servers_win_cache, servers_win_base, servers_window_label, false);
        if (need_layout) dirty_layout = true;
    }

    void RebuildDemosWindow()
    {
        if (demos_filter_dirty) {
            filtered_demos.clear();
            filtered_demos.reserve(all_demos.size());
            for (size_t i = 0; i < all_demos.size(); ++i) {
                if (ContainsIcase(all_demos[i].name, demos_filter))
                    filtered_demos.push_back(i);
            }
            demos_filter_dirty = false;
        }
        int total = (int)filtered_demos.size();
        int max_off = std::max(0, total - (int)kMaxVisibleRows);
        if (demos_offset < 0) demos_offset = 0;
        if (demos_offset > max_off) demos_offset = max_off;

        vis_demos.clear();
        vis_demos.reserve(kMaxVisibleRows);
        for (int i = demos_offset; i < total && vis_demos.size() < kMaxVisibleRows; ++i)
            vis_demos.push_back(all_demos[filtered_demos[i]]);

        bool need_layout = SyncDemoSlots();

        char buf[64];
        std::snprintf(buf, sizeof(buf), "%d demos", total);
        SetBound(demos_total_label, std::string(buf), "demos_total_label");
        std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d",
                      total ? demos_offset + 1 : 0,
                      demos_offset + (int)vis_demos.size(), total);
        demos_window_label = buf;
        need_layout |= SetSlotTextFast(demos_win_lbl, demos_win_cache, demos_win_base, demos_window_label, false);
        need_layout |= SetSlotTextFast(demos_win_lbl2, demos_win_cache2, demos_win_base2, demos_window_label, false);
        if (need_layout) dirty_layout = true;
    }

    void RefreshScreenData(const std::string &screen)
    {
        RefreshCoreState();
        if (screen == "settings") {
            if (settings_tab == 1) RefreshDisplayList();
            if (settings_tab == 3) RefreshAudioStatus();
            if (settings_tab == 4) RefreshGamepadStatus(true);
            if (settings_tab == 7) RefreshStorageInfo();
            RebuildSettingsRows();
        } else if (screen == "campaigns") {
            if (all_maps.empty() && host.fetch_maps) {
                all_maps = host.fetch_maps();
                maps_filter_dirty = true;
            }
            RebuildMapsWindow();
        } else if (screen == "multiplayer") {
            static const char *const kRuleNames[] = {
                "Deathmatch", "Team Deathmatch", "Capture The Flag", "Cooperative"
            };
            static const char *const kBotSkills[] = {
                "Novice (1)", "Casual (2)", "Veteran (3)", "Hardcore (4)", "Nightmare (5)"
            };
            std::string nextMap = GetCvar("_ui_nextserver", "");
            if (!nextMap.empty()) {
                SetBound(host_map, nextMap, "host_map");
            }
            std::string rstr = GetCvar("_ui_start_rules", "dm");
            int rIdx = 0;
            if (EqualsIcase(rstr, "tdm")) rIdx = 1;
            else if (EqualsIcase(rstr, "ctf")) rIdx = 2;
            else if (EqualsIcase(rstr, "coop")) rIdx = 3;
            host_rules = rIdx;
            SetBound(host_rules_label, std::string(kRuleNames[host_rules]), "host_rules_label");
            int mc = std::atoi(GetCvar("maxclients", "8").c_str());
            if (mc >= 2 && mc <= 32) SetBound(host_maxclients, mc, "host_maxclients");
            int bc = std::clamp(std::atoi(GetCvar("bot_startCount", "4").c_str()), 0, 16);
            SetBound(host_bots, bc, "host_bots");
            int bs = std::clamp((int)std::lround(std::atof(GetCvar("bot_skill", "3").c_str())), 1, 5);
            SetBound(host_bot_skill, bs, "host_bot_skill");
            SetBound(host_bot_skill_label, std::string(kBotSkills[bs - 1]), "host_bot_skill_label");
            int af = std::clamp(std::atoi(GetCvar("bot_minClients", "0").c_str()), 0, 16);
            host_bot_autofill = af;
            SetBound(host_bot_autofill_label, af <= 0 ? std::string("Off") : (std::to_string(af) + " players"), "host_bot_autofill_label");

            if (all_maps.empty() && host.fetch_maps) {
                all_maps = host.fetch_maps();
                maps_filter_dirty = true;
            }
            UpdateMapPreviewByBsp(host_map, true);
            prev_host_map = host_map;
            if (all_servers.empty() && host.request_server_refresh) host.request_server_refresh();
            RebuildServersWindow();
        } else if (screen == "saves") {
            if (host.fetch_saves) {
                vis_saves = host.fetch_saves();
                for (auto &sv : vis_saves) {
                    if (sv.label.empty())
                        sv.label = sv.slot;
                }
                SyncSaveSlots();
                dirty_layout = true;
            }
        } else if (screen == "demos") {
            if (all_demos.empty() && host.fetch_demos) {
                all_demos = host.fetch_demos();
                demos_filter_dirty = true;
            }
            RebuildDemosWindow();
        } else if (screen == "mods") {
            if (host.fetch_mods) {
                vis_mods = host.fetch_mods();
                SyncModSlots();
                dirty_layout = true;
            }
        } else if (screen == "player") {
            std::string nm = GetCvar("name", "Player");
            SetBound(player_name, nm, "player_name");
            prev_player_name = nm;
            std::string sk = GetCvar("skin", "male/grunt");
            size_t slash = sk.find('/');
            if (slash != std::string::npos) {
                SetBound(player_model, sk.substr(0, slash), "player_model");
                SetBound(player_skin, sk.substr(slash + 1), "player_skin");
            }
            if (host.fetch_player_models) player_models = host.fetch_player_models();
            if (host.fetch_player_skins) player_skins = host.fetch_player_skins(player_model);
            player_hand = std::atoi(GetCvar("hand", "0").c_str());
            const char *hl = (player_hand == 1) ? "Left" : ((player_hand == 2) ? "Center" : "Right");
            SetBound(player_hand_label, std::string(hl), "player_hand_label");
            SetBound(player_rail_color, GetCvar("cl_railcore_color", "blue"), "player_rail_color");
        }
    }

    Rml::ElementDocument *LoadOrGetDocument(const std::string &screen)
    {
        auto it = docs.find(screen);
        if (it != docs.end()) return it->second;
        if (!context || fallback_screens.count(screen)) return nullptr;

        double t0 = host.get_time_sec ? host.get_time_sec() : 0.0;
        std::string path = "ui/" + screen + ".rml";
        Rml::ElementDocument *doc = context->LoadDocument(path);
        double t1 = host.get_time_sec ? host.get_time_sec() : 0.0;
        stats.last_page_open_ms = (t1 - t0) * 1000.0;
        if (!doc) {
            fallback_screens.insert(screen);
            if (host.log) {
                std::string msg = "RmlUi: failed to load '" + path + "', falling back to classic UI for this screen.";
                host.log(1, msg.c_str());
            }
            return nullptr;
        }
        docs[screen] = doc;
        InitDocumentSlots(screen, doc);
        return doc;
    }

    bool SwitchScreen(const std::string &screen, bool push_history)
    {
        double t0 = host.get_time_sec ? host.get_time_sec() : 0.0;
        Rml::ElementDocument *doc = LoadOrGetDocument(screen);
        if (!doc) return false;

        if (!active_screen.empty() && active_screen != screen) {
            auto prev_it = docs.find(active_screen);
            if (prev_it != docs.end() && prev_it->second) prev_it->second->Hide();
            if (push_history) screen_stack.push_back(active_screen);
        }

        active_screen = screen;
        menu_open = true;
        RefreshScreenData(screen);
        doc->Show();
        dirty_layout = true;
        last_activity_sec = host.get_time_sec ? host.get_time_sec() : 0.0;
        double t1 = last_activity_sec;
        stats.last_page_open_ms = (t1 - t0) * 1000.0;
        return true;
    }

    void HandleAction(const std::string &act)
    {
        last_activity_sec = host.get_time_sec ? host.get_time_sec() : 0.0;
        if (host.play_sound) host.play_sound("misc/menu1.wav");

        if (act == "resume") {
            if (host.on_close_menu) host.on_close_menu();
        } else if (act == "continue") {
            if (host.exec_cmd) {
                if (profile_key == "q1" || profile_key == "q1re") host.exec_cmd("map start\n");
                else if (profile_key == "q2-test") host.exec_cmd("map demo1\n");
                else host.exec_cmd("newgame\n");
            }
            if (host.on_close_menu) host.on_close_menu();
        } else if (act == "quicksave") {
            if (host.exec_cmd) host.exec_cmd("quicksave\n");
            SetBound(status_notice, std::string("Quicksave requested."), "status_notice");
            if (host.on_close_menu) host.on_close_menu();
        } else if (act == "quickload") {
            if (host.exec_cmd) host.exec_cmd("quickload\n");
            SetBound(status_notice, std::string("Quickload requested."), "status_notice");
            if (host.on_close_menu) host.on_close_menu();
        } else if (act == "cancel_save_modal") {
            SetBound(save_modal_open, false, "save_modal_open");
        } else if (act == "confirm_save_modal") {
            std::string modal_act = save_modal_action;
            std::string modal_slot = save_modal_slot;
            SetBound(save_modal_open, false, "save_modal_open");
            if (!modal_slot.empty() && host.exec_cmd) {
                std::string safe_slot = SanitizeCmdArg(modal_slot);
                if (!safe_slot.empty()) {
                    if (modal_act == "delete") {
                        std::string cmd = "deletesave \"" + safe_slot + "\"\n";
                        host.exec_cmd(cmd.c_str());
                        SetBound(status_notice, "Deleted save slot '" + safe_slot + "'.", "status_notice");
                        RefreshScreenData("saves");
                    } else if (modal_act == "overwrite") {
                        std::string cmd = "save \"" + safe_slot + "\"\n";
                        host.exec_cmd(cmd.c_str());
                        SetBound(status_notice, "Saved to slot '" + safe_slot + "'.", "status_notice");
                        if (host.on_close_menu) host.on_close_menu();
                    }
                }
            }
        } else if (act == "disconnect") {
            if (host.exec_cmd) host.exec_cmd("disconnect\n");
            SetBound(status_notice, std::string("Disconnected to title."), "status_notice");
            RefreshCoreState();
        } else if (act == "switch_classic") {
            if (host.on_switch_classic) host.on_switch_classic();
        } else if (act == "prompt_quit") {
            SetBound(quit_modal_open, true, "quit_modal_open");
        } else if (act == "cancel_quit") {
            SetBound(quit_modal_open, false, "quit_modal_open");
        } else if (act == "confirm_quit") {
            if (host.exec_cmd) host.exec_cmd("quit\n");
        } else if (act == "back") {
            if (save_modal_open) {
                SetBound(save_modal_open, false, "save_modal_open");
            } else if (quit_modal_open) {
                SetBound(quit_modal_open, false, "quit_modal_open");
            } else if (!screen_stack.empty()) {
                std::string prev = screen_stack.back();
                screen_stack.pop_back();
                SwitchScreen(prev, false);
            } else {
                if (host.on_close_menu) host.on_close_menu();
            }
        } else if (act == "preset_autodetect") {
            preset_hw_caps_t caps{};
            caps.observation_valid = (width > 0 && height > 0);
            caps.renderer_is_vulkan = (ToLowerAscii(renderer_label) == "vulkan");
            caps.is_discrete_gpu = true;
            caps.has_shadowmaps = true;
            caps.has_compute_shaders = true;
            caps.dedicated_vram_mib = 2048;
            caps.drawable_width = width;
            caps.drawable_height = height;
            experience_preset_t rec = Presets_AutoDetect(&caps);
            if (rec != PRESET_INVALID) {
                presets_host_t ph = MakePresetsHost();
                Presets_ApplyWithHost(rec, &ph);
                SetBound(status_notice, std::string("Auto-detected preset: ") + Presets_GetDesc(rec)->label, "status_notice");
                RefreshScreenData(active_screen);
            }
        } else if (act == "tx_apply") {
            presets_host_t ph = MakePresetsHost();
            uint64_t now_ms = host.get_time_sec ? (uint64_t)(host.get_time_sec() * 1000.0) : 0ULL;
            SettingsTx_Apply(&tx, now_ms, &ph);
            RefreshScreenData(active_screen);
        } else if (act == "tx_confirm") {
            SettingsTx_Confirm(&tx);
            SetBound(status_notice, std::string("Display settings confirmed."), "status_notice");
            RefreshScreenData(active_screen);
        } else if (act == "tx_revert") {
            presets_host_t ph = MakePresetsHost();
            SettingsTx_Revert(&tx, &ph);
            SetBound(status_notice, std::string("Display settings reverted."), "status_notice");
            RefreshScreenData(active_screen);
        } else if (act == "music_prev") {
            if (host.exec_cmd) host.exec_cmd("ogg prev\n");
            SetBound(status_notice, std::string("Switched to previous soundtrack track."), "status_notice");
            RefreshAudioStatus();
        } else if (act == "music_toggle") {
            if (host.exec_cmd) host.exec_cmd("ogg pause\n");
            SetBound(status_notice, std::string("Toggled soundtrack playback."), "status_notice");
            RefreshAudioStatus();
        } else if (act == "music_next") {
            if (host.exec_cmd) host.exec_cmd("ogg next\n");
            SetBound(status_notice, std::string("Switched to next soundtrack track."), "status_notice");
            RefreshAudioStatus();
        } else if (act == "joy_gyro_calibrate") {
            if (host.exec_cmd) host.exec_cmd("joy_gyro_calibrate\n");
            SetBound(status_notice, std::string("Gyro calibration started — hold controller still for 1.5s."), "status_notice");
            RefreshGamepadStatus(false);
        } else if (act == "joy_rumble_test") {
            if (host.exec_cmd) host.exec_cmd("joy_rumble_test\n");
            SetBound(status_notice, std::string("Triggered dual-motor & impulse-trigger haptic test."), "status_notice");
            RefreshGamepadStatus(false);
        } else if (act == "joy_rumble_low") {
            if (host.exec_cmd) host.exec_cmd("joy_rumble_motor low\n");
            SetBound(status_notice, std::string("Testing low-frequency (heavy) motor."), "status_notice");
            RefreshGamepadStatus(false);
        } else if (act == "joy_rumble_high") {
            if (host.exec_cmd) host.exec_cmd("joy_rumble_motor high\n");
            SetBound(status_notice, std::string("Testing high-frequency (crisp) motor."), "status_notice");
            RefreshGamepadStatus(false);
        } else if (act == "joy_rumble_lt") {
            if (host.exec_cmd) host.exec_cmd("joy_rumble_motor lt\n");
            SetBound(status_notice, std::string("Testing left impulse trigger motor."), "status_notice");
            RefreshGamepadStatus(false);
        } else if (act == "joy_rumble_rt") {
            if (host.exec_cmd) host.exec_cmd("joy_rumble_motor rt\n");
            SetBound(status_notice, std::string("Testing right impulse trigger motor."), "status_notice");
            RefreshGamepadStatus(false);
        } else if (act == "joy_bind_defaults") {
            if (host.exec_cmd) host.exec_cmd("joy_bind_defaults\n");
            SetBound(status_notice, std::string("Applied default SDL3 gamepad bindings."), "status_notice");
        } else if (act == "joy_preset_flickstick") {
            if (host.exec_cmd) host.exec_cmd("joy_preset flickstick\n");
            SetBound(status_notice, std::string("Applied Flick Stick + Ratchet Gyro preset."), "status_notice");
            RefreshScreenData(active_screen);
        } else if (act == "joy_preset_modern") {
            if (host.exec_cmd) host.exec_cmd("joy_preset modern\n");
            SetBound(status_notice, std::string("Applied Modern dual-stick preset."), "status_notice");
            RefreshScreenData(active_screen);
        } else if (act == "storage_refresh") {
            RefreshStorageInfo();
            SetBound(status_notice, std::string("Refreshed storage paths and sizes."), "status_notice");
        } else if (act == "storage_clean_caches") {
            std::string msg = "Cache cleaner unavailable.";
            if (host.clean_storage_caches) {
                host.clean_storage_caches(msg);
            } else if (host.exec_cmd) {
                host.exec_cmd("cache_clear\n");
                msg = "Requested regenerable cache clean.";
            }
            RefreshStorageInfo();
            SetBound(status_notice, msg, "status_notice");
        } else if (act == "storage_pick_screenshots") {
            std::string msg = "Folder picker unavailable.";
            if (host.pick_storage_folder) host.pick_storage_folder("fs_screenshotPath", msg);
            else if (host.exec_cmd) { host.exec_cmd("pickScreenshotsFolder\n"); msg = "Choose screenshots folder..."; }
            SetBound(status_notice, msg, "status_notice");
        } else if (act == "storage_pick_videos") {
            std::string msg = "Folder picker unavailable.";
            if (host.pick_storage_folder) host.pick_storage_folder("fs_videoPath", msg);
            else if (host.exec_cmd) { host.exec_cmd("pickVideosFolder\n"); msg = "Choose videos folder..."; }
            SetBound(status_notice, msg, "status_notice");
        } else if (act == "storage_pick_cache") {
            std::string msg = "Folder picker unavailable.";
            if (host.pick_storage_folder) host.pick_storage_folder("fs_cachepath", msg);
            else if (host.exec_cmd) { host.exec_cmd("pickCacheFolder\n"); msg = "Choose cache folder..."; }
            SetBound(status_notice, msg, "status_notice");
        } else if (act == "storage_reset_defaults") {
            SetCvar("fs_screenshotPath", "system");
            SetCvar("fs_videoPath", "system");
            SetCvar("fs_cachepath", "");
            RefreshStorageInfo();
            SetBound(status_notice, std::string("Reset storage paths to system defaults."), "status_notice");
        } else if (act == "toggle_srv_non_empty") {
            SetBound(srv_non_empty, !srv_non_empty, "srv_non_empty");
            servers_offset = 0;
            servers_filter_dirty = true;
            RebuildServersWindow();
        } else if (act == "toggle_srv_not_full") {
            SetBound(srv_not_full, !srv_not_full, "srv_not_full");
            servers_offset = 0;
            servers_filter_dirty = true;
            RebuildServersWindow();
        } else if (act == "refresh_servers") {
            if (host.request_server_refresh) host.request_server_refresh();
            SetBound(status_notice, std::string("Refreshing server list..."), "status_notice");
        } else if (act == "direct_connect") {
            std::string safe_addr = SanitizeCmdArg(direct_connect_addr);
            if (!safe_addr.empty() && host.exec_cmd) {
                std::string cmd = "connect \"" + safe_addr + "\"\n";
                host.exec_cmd(cmd.c_str());
                if (host.on_close_menu) host.on_close_menu();
            }
        } else if (act == "start_server") {
            std::string safe_map = SanitizeCmdArg(host_map);
            if (host.exec_cmd && !safe_map.empty()) {
                static const char *const kRuleKeys[] = { "dm", "tdm", "ctf", "coop" };
                const char *rk = kRuleKeys[std::clamp(host_rules, 0, 3)];
                const int needed = std::max(host_maxclients, std::max(host_bots + 1, host_bot_autofill));
                std::string cmd = "set _ui_nextserver \"" + safe_map +
                    "\"; set _ui_start_rules \"" + rk +
                    "\"; set maxclients " + std::to_string(needed) +
                    "; set bot_startCount " + std::to_string(host_bots) +
                    "; set bot_skill " + std::to_string(host_bot_skill) +
                    "; set bot_minClients " + std::to_string(host_bot_autofill) +
                    "; bot_startmatch\n";
                host.exec_cmd(cmd.c_str());
                if (host.on_close_menu) host.on_close_menu();
            }
        }
    }

    void ApplyPreset(const std::string &key)
    {
        experience_preset_t pid = Presets_FindByKey(key.c_str());
        if (pid == PRESET_INVALID) return;
        presets_host_t ph = MakePresetsHost();
        Presets_ApplyWithHost(pid, &ph);
        SetBound(status_notice, std::string("Applied preset: ") + Presets_GetDesc(pid)->label, "status_notice");
        RefreshScreenData(active_screen);
    }

    void StepSetting(const std::string &key, int dir)
    {
        presets_host_t eff_ph = MakeEffectivePresetsHost();
        for (const auto &def : GetSettingDefs()) {
            if (key != def.key) continue;
            if (!Settings_EvaluateDependencyWithHost(def.dep, &eff_ph, nullptr))
                return;
            if (key == "vid_display") RefreshDisplayList();
            if (key == "al_device" || key == "s_alHrtfId") RefreshAudioStatus();
            if (key == "in_gamepadIndex") RefreshGamepadStatus(true);
            std::string cur = CurrentSettingValue(def);
            auto choices = ChoicesForSetting(def, cur);
            if (choices.empty()) continue;
            int idx = 0;
            bool matched = false;
            for (size_t i = 0; i < choices.size(); ++i) {
                if (ToLowerAscii(cur) == ToLowerAscii(choices[i].first)) {
                    idx = (int)i;
                    matched = true;
                    break;
                }
            }
            if (!matched && !cur.empty()) {
                char *endp = nullptr;
                double v = std::strtod(cur.c_str(), &endp);
                if (endp && *endp == '\0') {
                    double best_d = 1e9;
                    for (size_t i = 0; i < choices.size(); ++i) {
                        char *cend = nullptr;
                        double cv = std::strtod(choices[i].first.c_str(), &cend);
                        if (cend && *cend == '\0') {
                            double d = std::fabs(v - cv);
                            if (d < best_d) { best_d = d; idx = (int)i; }
                        }
                    }
                }
            }
            int next = (idx + dir + (int)choices.size()) % (int)choices.size();
            std::string target_cvar = def.key;
            std::string nval = choices[next].first;

            if (key == "vid_fullscreen" && nval == "2") {
                auto modes = ParseExclusiveModeList(GetCvar("vid_modelist", ""));
                if (!modes.empty()) {
                    nval = modes[0].first;
                }
            } else if (key == "vid_resolution") {
                int fs_mode = std::atoi(EffectiveCvar("vid_fullscreen", "0").c_str());
                if (fs_mode == 0) {
                    target_cvar = "vid_geometry";
                    if (std::atoi(EffectiveCvar("r_centerWindow", "0").c_str()) == 0) {
                        nval += ExtractGeometryPosSuffix(EffectiveCvar("vid_geometry", ""));
                    }
                } else if (fs_mode >= 2) {
                    target_cvar = "vid_fullscreen";
                } else {
                    return;
                }
            }

            if (def.display_tx) {
                presets_host_t ph = MakePresetsHost();
                SettingsTx_Stage(&tx, target_cvar.c_str(), nval.c_str(), true, def.snd_restart, &ph);
                SetBound(status_notice, std::string("Staged ") + def.label + " — click Apply Display.", "status_notice");
            } else {
                SetCvar(target_cvar.c_str(), nval.c_str());
                if (def.snd_restart && host.exec_cmd) host.exec_cmd("snd_restart\n");
                SetBound(status_notice, std::string(def.label) + " = " + choices[next].second, "status_notice");
            }
            RefreshScreenData(active_screen);
            return;
        }
    }

    void ResetSetting(const std::string &key)
    {
        experience_preset_t pid = Presets_FindByKey(preset_key.c_str());
        if (pid == PRESET_INVALID) pid = PRESET_BALANCED;
        presets_host_t ph = MakePresetsHost();
        if (Presets_ResetRowWithHost(pid, key.c_str(), &ph)) {
            SetBound(status_notice, "Reset " + key + " to preset default.", "status_notice");
            RefreshScreenData(active_screen);
        }
    }

    void StepPlayer(const std::string &field, int dir)
    {
        if (field == "model" && !player_models.empty()) {
            auto it = std::find(player_models.begin(), player_models.end(), player_model);
            int idx = (it != player_models.end()) ? (int)(it - player_models.begin()) : 0;
            idx = (idx + dir + (int)player_models.size()) % (int)player_models.size();
            player_model = player_models[idx];
            if (host.fetch_player_skins) player_skins = host.fetch_player_skins(player_model);
            player_skin = player_skins.empty() ? "grunt" : player_skins[0];
            SetCvar("skin", (player_model + "/" + player_skin).c_str());
        } else if (field == "skin" && !player_skins.empty()) {
            auto it = std::find(player_skins.begin(), player_skins.end(), player_skin);
            int idx = (it != player_skins.end()) ? (int)(it - player_skins.begin()) : 0;
            idx = (idx + dir + (int)player_skins.size()) % (int)player_skins.size();
            player_skin = player_skins[idx];
            SetCvar("skin", (player_model + "/" + player_skin).c_str());
        } else if (field == "hand") {
            player_hand = (player_hand + dir + 3) % 3;
            char buf[8];
            std::snprintf(buf, sizeof(buf), "%d", player_hand);
            SetCvar("hand", buf);
        } else if (field == "rail") {
            static const char *const kColors[] = { "blue", "cyan", "green", "yellow", "red", "magenta", "white" };
            int n = (int)(sizeof(kColors) / sizeof(kColors[0]));
            int idx = 0;
            for (int i = 0; i < n; ++i) {
                if (ToLowerAscii(player_rail_color) == kColors[i]) { idx = i; break; }
            }
            idx = (idx + dir + n) % n;
            SetCvar("cl_railcore_color", kColors[idx]);
        }
        RefreshScreenData("player");
    }

    void RegisterDataModel()
    {
        Rml::DataModelConstructor ctor = context->CreateDataModel("ui");
        if (!ctor) return;

        if (auto sh = ctor.RegisterStruct<SettingRowView>()) {
            sh.RegisterMember("key", &SettingRowView::key);
            sh.RegisterMember("label", &SettingRowView::label);
            sh.RegisterMember("desc", &SettingRowView::desc);
            sh.RegisterMember("value_label", &SettingRowView::value_label);
            sh.RegisterMember("enabled", &SettingRowView::enabled);
            sh.RegisterMember("modified", &SettingRowView::modified);
        }
        ctor.RegisterArray<std::vector<SettingRowView>>();

        if (auto mh = ctor.RegisterStruct<MapItem>()) {
            mh.RegisterMember("title", &MapItem::title);
            mh.RegisterMember("bsp", &MapItem::bsp);
            mh.RegisterMember("types", &MapItem::types);
            mh.RegisterMember("levelshot", &MapItem::levelshot);
        }
        ctor.RegisterArray<std::vector<MapItem>>();

        if (auto svh = ctor.RegisterStruct<ServerItem>()) {
            svh.RegisterMember("name", &ServerItem::name);
            svh.RegisterMember("map", &ServerItem::map);
            svh.RegisterMember("players", &ServerItem::players);
            svh.RegisterMember("address", &ServerItem::address);
            svh.RegisterMember("ping", &ServerItem::ping);
        }
        ctor.RegisterArray<std::vector<ServerItem>>();

        if (auto sah = ctor.RegisterStruct<SaveItem>()) {
            sah.RegisterMember("slot", &SaveItem::slot);
            sah.RegisterMember("label", &SaveItem::label);
            sah.RegisterMember("comment", &SaveItem::comment);
            sah.RegisterMember("occupied", &SaveItem::occupied);
            sah.RegisterMember("writable", &SaveItem::writable);
            sah.RegisterMember("deletable", &SaveItem::deletable);
        }
        ctor.RegisterArray<std::vector<SaveItem>>();

        if (auto dh = ctor.RegisterStruct<DemoItem>()) {
            dh.RegisterMember("name", &DemoItem::name);
            dh.RegisterMember("ext", &DemoItem::ext);
        }
        ctor.RegisterArray<std::vector<DemoItem>>();

        if (auto mdh = ctor.RegisterStruct<ModItem>()) {
            mdh.RegisterMember("title", &ModItem::title);
            mdh.RegisterMember("dir", &ModItem::dir);
        }
        ctor.RegisterArray<std::vector<ModItem>>();

        if (auto sth = ctor.RegisterStruct<StorageRowView>()) {
            sth.RegisterMember("folder_index", &StorageRowView::folder_index);
            sth.RegisterMember("label", &StorageRowView::label);
            sth.RegisterMember("path", &StorageRowView::path);
            sth.RegisterMember("size_label", &StorageRowView::size_label);
        }
        ctor.RegisterArray<std::vector<StorageRowView>>();

        ctor.Bind("profile_key", &profile_key);
        ctor.Bind("profile_title", &profile_title);
        ctor.Bind("renderer_label", &renderer_label);
        ctor.Bind("version_str", &version_str);
        ctor.Bind("resolution_label", &resolution_label);
        ctor.Bind("active_game_dir", &active_game_dir);
        ctor.Bind("preset_key", &preset_key);
        ctor.Bind("preset_badge", &preset_badge);
        ctor.Bind("hud_mode_label", &hud_mode_label);
        ctor.Bind("hero_heading", &hero_heading);
        ctor.Bind("hero_subtitle", &hero_subtitle);
        ctor.Bind("status_notice", &status_notice);
        ctor.Bind("in_game", &in_game);
        ctor.Bind("quit_modal_open", &quit_modal_open);

        ctor.Bind("opaque_backing", &opaque_backing);
        ctor.Bind("high_contrast", &high_contrast);
        ctor.Bind("reduced_motion", &reduced_motion);
        ctor.Bind("text_scale_idx", &text_scale_idx);

        ctor.Bind("prompt_select", &prompt_select);
        ctor.Bind("prompt_back", &prompt_back);
        ctor.Bind("prompt_tabs", &prompt_tabs);
        ctor.Bind("prompt_device", &prompt_device);

        ctor.Bind("settings_tab", &settings_tab);
        ctor.Bind("settings_filter", &settings_filter);
        ctor.Bind("settings_has_paging", &settings_has_paging);
        ctor.Bind("settings_window_label", &settings_window_label);
        ctor.Bind("visible_settings", &visible_settings);
        ctor.Bind("now_playing_label", &now_playing_label);
        ctor.Bind("now_playing_paused", &now_playing_paused);
        ctor.Bind("gp_status_title", &gp_status_title);
        ctor.Bind("gp_status_meta", &gp_status_meta);
        ctor.Bind("gp_battery_pill", &gp_battery_pill);
        ctor.Bind("gp_low_battery", &gp_low_battery);
        ctor.Bind("gp_sticks_label", &gp_sticks_label);
        ctor.Bind("gp_gyro_label", &gp_gyro_label);
        ctor.Bind("gp_cal_label", &gp_cal_label);
        ctor.Bind("gp_rumble_label", &gp_rumble_label);
        ctor.Bind("gp_dz_l_pct", &gp_dz_l_pct);
        ctor.Bind("gp_dz_r_pct", &gp_dz_r_pct);
        ctor.Bind("gp_out_off", &gp_out_off);
        ctor.Bind("gp_out_sz", &gp_out_sz);
        ctor.Bind("gp_dz_l_off", &gp_dz_l_off);
        ctor.Bind("gp_dz_l_sz", &gp_dz_l_sz);
        ctor.Bind("gp_dz_r_off", &gp_dz_r_off);
        ctor.Bind("gp_dz_r_sz", &gp_dz_r_sz);
        ctor.Bind("gp_dot_lx", &gp_dot_lx);
        ctor.Bind("gp_dot_ly", &gp_dot_ly);
        ctor.Bind("gp_dot_rx", &gp_dot_rx);
        ctor.Bind("gp_dot_ry", &gp_dot_ry);
        ctor.Bind("gp_l_coord", &gp_l_coord);
        ctor.Bind("gp_r_coord", &gp_r_coord);
        ctor.Bind("gp_lt_pct", &gp_lt_pct);
        ctor.Bind("gp_rt_pct", &gp_rt_pct);
        ctor.Bind("gp_lt_width", &gp_lt_width);
        ctor.Bind("gp_rt_width", &gp_rt_width);
        ctor.Bind("gp_buttons_mask", &gp_buttons_mask);
        for (int i = 0; i < 16; i++) {
            char bname[16];
            std::snprintf(bname, sizeof(bname), "gp_btn_%d", i);
            ctor.Bind(bname, &gp_btn[i]);
        }
        ctor.Bind("gp_lbl_south", &gp_lbl_south);
        ctor.Bind("gp_lbl_east", &gp_lbl_east);
        ctor.Bind("gp_lbl_west", &gp_lbl_west);
        ctor.Bind("gp_lbl_north", &gp_lbl_north);
        ctor.Bind("gp_lbl_lb", &gp_lbl_lb);
        ctor.Bind("gp_lbl_rb", &gp_lbl_rb);
        ctor.Bind("gp_lbl_lt", &gp_lbl_lt);
        ctor.Bind("gp_lbl_rt", &gp_lbl_rt);
        ctor.Bind("gp_lbl_back", &gp_lbl_back);
        ctor.Bind("gp_lbl_start", &gp_lbl_start);
        for (int i = 0; i < 16; i++) {
            char var_name[16];
            std::snprintf(var_name, sizeof(var_name), "gp_gt_%d", i);
            ctor.Bind(var_name, &gp_gt[i]);
        }
        ctor.Bind("storage_mode_label", &storage_mode_label);
        ctor.Bind("storage_cache_summary", &storage_cache_summary);
        ctor.Bind("storage_rows", &storage_rows);
        ctor.Bind("tx_dirty", &tx_dirty);
        ctor.Bind("tx_awaiting_confirm", &tx_awaiting_confirm);
        ctor.Bind("tx_countdown", &tx_countdown);

        ctor.Bind("skill_level", &skill_level);
        ctor.Bind("skill_label", &skill_label);
        ctor.Bind("maps_filter", &maps_filter);
        ctor.Bind("vis_maps", &vis_maps);
        ctor.Bind("maps_total_label", &maps_total_label);
        ctor.Bind("maps_window_label", &maps_window_label);
        ctor.Bind("maps_visible_count", &maps_visible_count);
        ctor.Bind("selected_map_bsp", &selected_map_bsp);
        ctor.Bind("selected_map_title", &selected_map_title);
        ctor.Bind("selected_map_types", &selected_map_types);
        ctor.Bind("selected_map_levelshot", &selected_map_levelshot);
        ctor.Bind("selected_map_has_levelshot", &selected_map_has_levelshot);

        ctor.Bind("mp_tab", &mp_tab);
        ctor.Bind("servers_filter", &servers_filter);
        ctor.Bind("srv_non_empty", &srv_non_empty);
        ctor.Bind("srv_not_full", &srv_not_full);
        ctor.Bind("direct_connect_addr", &direct_connect_addr);
        ctor.Bind("vis_servers", &vis_servers);
        ctor.Bind("servers_total_label", &servers_total_label);
        ctor.Bind("servers_window_label", &servers_window_label);
        ctor.Bind("host_map", &host_map);
        ctor.Bind("host_map_title", &host_map_title);
        ctor.Bind("host_map_types", &host_map_types);
        ctor.Bind("host_map_levelshot", &host_map_levelshot);
        ctor.Bind("host_map_has_levelshot", &host_map_has_levelshot);
        ctor.Bind("host_rules_label", &host_rules_label);
        ctor.Bind("host_maxclients", &host_maxclients);
        ctor.Bind("host_bots", &host_bots);
        ctor.Bind("host_bot_skill", &host_bot_skill);
        ctor.Bind("host_bot_skill_label", &host_bot_skill_label);
        ctor.Bind("host_bot_autofill_label", &host_bot_autofill_label);

        ctor.Bind("vis_saves", &vis_saves);
        ctor.Bind("save_modal_open", &save_modal_open);
        ctor.Bind("save_modal_title", &save_modal_title);
        ctor.Bind("save_modal_body", &save_modal_body);
        ctor.Bind("save_modal_confirm_label", &save_modal_confirm_label);

        ctor.Bind("demos_filter", &demos_filter);
        ctor.Bind("vis_demos", &vis_demos);
        ctor.Bind("demos_total_label", &demos_total_label);
        ctor.Bind("demos_window_label", &demos_window_label);
        ctor.Bind("demos_visible_count", &demos_visible_count);

        ctor.Bind("vis_mods", &vis_mods);
        ctor.Bind("mods_visible_count", &mods_visible_count);

        ctor.Bind("player_name", &player_name);
        ctor.Bind("player_model", &player_model);
        ctor.Bind("player_skin", &player_skin);
        ctor.Bind("player_hand_label", &player_hand_label);
        ctor.Bind("player_rail_color", &player_rail_color);

        ctor.Bind("hud_health", &hud_health);
        ctor.Bind("hud_armor", &hud_armor);
        ctor.Bind("hud_ammo", &hud_ammo);
        ctor.Bind("hud_fps_label", &hud_fps_label);
        ctor.Bind("hud_map_label", &hud_map_label);
        ctor.Bind("hud_now_playing", &hud_now_playing);
        ctor.Bind("hud_subtitle_line", &hud_subtitle_line);
        ctor.Bind("hud_subtitle_line_1", &hud_subtitle_line_1);
        ctor.Bind("hud_subtitle_line_2", &hud_subtitle_line_2);
        ctor.Bind("hud_subtitle_line_3", &hud_subtitle_line_3);

        ctor.BindEventCallback("action", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) HandleAction(args[0].Get<Rml::String>());
        });
        ctor.BindEventCallback("open_screen", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) SwitchScreen(args[0].Get<Rml::String>(), true);
        });
        ctor.BindEventCallback("apply_preset", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) ApplyPreset(args[0].Get<Rml::String>());
        });
        ctor.BindEventCallback("set_settings_tab", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) {
                settings_tab = std::clamp(args[0].Get<int>(), 0, 7);
                if (settings_tab == 1) RefreshDisplayList();
                if (settings_tab == 3) RefreshAudioStatus();
                if (settings_tab == 4) RefreshGamepadStatus(true);
                if (settings_tab == 7) RefreshStorageInfo();
                RebuildSettingsRows();
                dirty_layout = true;
            }
        });
        ctor.BindEventCallback("open_storage_folder", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) {
                int idx = args[0].Get<int>();
                std::string msg = "Could not open folder.";
                if (host.open_storage_folder) host.open_storage_folder(idx, msg);
                SetBound(status_notice, msg, "status_notice");
            }
        });
        ctor.BindEventCallback("open_storage_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty()) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot >= storage_rows.size()) return;
            std::string msg = "Could not open folder.";
            if (host.open_storage_folder) host.open_storage_folder(storage_rows[slot].folder_index, msg);
            SetBound(status_notice, msg, "status_notice");
        });
        ctor.BindEventCallback("step_setting", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.size() >= 2) StepSetting(args[0].Get<Rml::String>(), args[1].Get<int>());
        });
        ctor.BindEventCallback("reset_setting", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) ResetSetting(args[0].Get<Rml::String>());
        });
        ctor.BindEventCallback("step_setting_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.size() < 3) return;
            int group = std::clamp(args[0].Get<int>(), 0, static_cast<int>(kSettingsTabGroups) - 1);
            size_t idx = static_cast<size_t>(tab_offsets[group]) + static_cast<size_t>(std::max(0, args[1].Get<int>()));
            if (idx < tab_settings[group].size()) StepSetting(tab_settings[group][idx].key, args[2].Get<int>());
        });
        ctor.BindEventCallback("reset_setting_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.size() < 2) return;
            int group = std::clamp(args[0].Get<int>(), 0, static_cast<int>(kSettingsTabGroups) - 1);
            size_t idx = static_cast<size_t>(tab_offsets[group]) + static_cast<size_t>(std::max(0, args[1].Get<int>()));
            if (idx < tab_settings[group].size()) ResetSetting(tab_settings[group][idx].key);
        });
        ctor.BindEventCallback("launch_map_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot >= vis_maps.size()) return;
            std::string cmd = "deathmatch 0; map \"" + vis_maps[slot].bsp + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        });
        ctor.BindEventCallback("preview_map_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty()) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot < vis_maps.size()) UpdateMapPreviewByBsp(vis_maps[slot].bsp, false);
        });
        ctor.BindEventCallback("connect_server_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot >= vis_servers.size()) return;
            std::string cmd = "connect \"" + vis_servers[slot].address + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        });
        ctor.BindEventCallback("play_demo_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot >= vis_demos.size()) return;
            std::string cmd = "demo \"" + vis_demos[slot].name + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        });
        ctor.BindEventCallback("load_save_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot >= vis_saves.size() || !vis_saves[slot].occupied) return;
            std::string cmd = "load \"" + vis_saves[slot].slot + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        });
        ctor.BindEventCallback("write_save_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (idx >= vis_saves.size() || !vis_saves[idx].writable) return;
            const auto &sv = vis_saves[idx];
            if (sv.occupied) {
                save_modal_action = "overwrite";
                save_modal_slot = sv.slot;
                SetBound(save_modal_title, "Overwrite " + (sv.label.empty() ? sv.slot : sv.label) + "?", "save_modal_title");
                SetBound(save_modal_body, "Replace existing save \"" + sv.comment + "\" in slot '" + sv.slot + "'? Writes are atomic and protect against half-written corruption.", "save_modal_body");
                SetBound(save_modal_confirm_label, std::string("Overwrite"), "save_modal_confirm_label");
                SetBound(save_modal_open, true, "save_modal_open");
                return;
            }
            std::string cmd = "save \"" + sv.slot + "\"\n";
            host.exec_cmd(cmd.c_str());
            if (host.on_close_menu) host.on_close_menu();
        });
        ctor.BindEventCallback("delete_save_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty()) return;
            size_t idx = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (idx >= vis_saves.size() || !vis_saves[idx].deletable) return;
            const auto &sv = vis_saves[idx];
            save_modal_action = "delete";
            save_modal_slot = sv.slot;
            SetBound(save_modal_title, "Delete " + (sv.label.empty() ? sv.slot : sv.label) + "?", "save_modal_title");
            SetBound(save_modal_body, "Permanently delete save \"" + sv.comment + "\" (" + sv.slot + ") from disk?", "save_modal_body");
            SetBound(save_modal_confirm_label, std::string("Delete"), "save_modal_confirm_label");
            SetBound(save_modal_open, true, "save_modal_open");
        });
        ctor.BindEventCallback("load_mod_slot", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            size_t slot = static_cast<size_t>(std::max(0, args[0].Get<int>()));
            if (slot >= vis_mods.size()) return;
            std::string cmd = "mod_switch \"" + vis_mods[slot].dir + "\"\n";
            host.exec_cmd(cmd.c_str());
            RefreshCoreState();
        });
        ctor.BindEventCallback("set_skill", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) {
                static const char *const kSkills[] = { "Easy", "Medium", "Hard", "Nightmare" };
                int s = std::clamp(args[0].Get<int>(), 0, 3);
                SetBound(skill_level, s, "skill_level");
                SetBound(skill_label, std::string(kSkills[s]), "skill_label");
                char buf[8];
                std::snprintf(buf, sizeof(buf), "%d", s);
                SetCvar("skill", buf);
            }
        });
        ctor.BindEventCallback("launch_map", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty() && host.exec_cmd) {
                std::string bsp = SanitizeCmdArg(args[0].Get<Rml::String>());
                if (!bsp.empty()) {
                    std::string cmd = "deathmatch 0; map \"" + bsp + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    if (host.on_close_menu) host.on_close_menu();
                }
            }
        });
        ctor.BindEventCallback("preview_map", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) {
                UpdateMapPreviewByBsp(args[0].Get<Rml::String>(), false);
            }
        });
        ctor.BindEventCallback("set_mp_tab", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty()) SetBound(mp_tab, args[0].Get<int>(), "mp_tab");
        });
        ctor.BindEventCallback("connect_server", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty() && host.exec_cmd) {
                std::string safe_addr = SanitizeCmdArg(args[0].Get<Rml::String>());
                if (!safe_addr.empty()) {
                    std::string cmd = "connect \"" + safe_addr + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    if (host.on_close_menu) host.on_close_menu();
                }
            }
        });
        ctor.BindEventCallback("step_host", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.size() < 2) return;
            std::string field = args[0].Get<Rml::String>();
            int delta = args[1].Get<int>();
            if (field == "rules") {
                static const char *const kRuleNames[] = {
                    "Deathmatch", "Team Deathmatch", "Capture The Flag", "Cooperative"
                };
                int next = (host_rules + delta) % 4;
                if (next < 0) next += 4;
                host_rules = next;
                SetBound(host_rules_label, std::string(kRuleNames[host_rules]), "host_rules_label");
            } else if (field == "maxclients") {
                SetBound(host_maxclients, std::clamp(host_maxclients + delta, 2, 32), "host_maxclients");
            } else if (field == "bots") {
                SetBound(host_bots, std::clamp(host_bots + delta, 0, 16), "host_bots");
            } else if (field == "bot_skill") {
                static const char *const kBotSkills[] = {
                    "Novice (1)", "Casual (2)", "Veteran (3)", "Hardcore (4)", "Nightmare (5)"
                };
                SetBound(host_bot_skill, std::clamp(host_bot_skill + delta, 1, 5), "host_bot_skill");
                SetBound(host_bot_skill_label, std::string(kBotSkills[host_bot_skill - 1]), "host_bot_skill_label");
            } else if (field == "bot_autofill") {
                host_bot_autofill = std::clamp(host_bot_autofill + delta, 0, 16);
                std::string lbl = (host_bot_autofill <= 0) ? "Off" : (std::to_string(host_bot_autofill) + " players");
                SetBound(host_bot_autofill_label, lbl, "host_bot_autofill_label");
            }
        });
        ctor.BindEventCallback("load_save", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty() && host.exec_cmd) {
                std::string safe_slot = SanitizeCmdArg(args[0].Get<Rml::String>());
                if (!safe_slot.empty()) {
                    std::string cmd = "load \"" + safe_slot + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    if (host.on_close_menu) host.on_close_menu();
                }
            }
        });
        ctor.BindEventCallback("write_save", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty() || !host.exec_cmd) return;
            std::string slot = args[0].Get<Rml::String>();
            if (slot.empty()) return;
            bool is_occupied = false;
            std::string label = slot;
            std::string comment;
            for (const auto &sv : vis_saves) {
                if (sv.slot == slot) {
                    is_occupied = sv.occupied;
                    if (!sv.label.empty()) label = sv.label;
                    comment = sv.comment;
                    break;
                }
            }
            if (is_occupied) {
                save_modal_action = "overwrite";
                save_modal_slot = slot;
                SetBound(save_modal_title, "Overwrite " + label + "?", "save_modal_title");
                SetBound(save_modal_body, "Replace existing save \"" + comment + "\" in slot '" + slot + "'? Writes are atomic and protect against half-written corruption.", "save_modal_body");
                SetBound(save_modal_confirm_label, std::string("Overwrite"), "save_modal_confirm_label");
                SetBound(save_modal_open, true, "save_modal_open");
                return;
            }
            std::string safe_slot = SanitizeCmdArg(slot);
            if (!safe_slot.empty()) {
                std::string cmd = "save \"" + safe_slot + "\"\n";
                host.exec_cmd(cmd.c_str());
                if (host.on_close_menu) host.on_close_menu();
            }
        });
        ctor.BindEventCallback("delete_save", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.empty()) return;
            std::string slot = args[0].Get<Rml::String>();
            if (slot.empty()) return;
            std::string label = slot;
            std::string comment;
            for (const auto &sv : vis_saves) {
                if (sv.slot == slot) {
                    if (!sv.label.empty()) label = sv.label;
                    comment = sv.comment;
                    break;
                }
            }
            save_modal_action = "delete";
            save_modal_slot = slot;
            SetBound(save_modal_title, "Delete " + label + "?", "save_modal_title");
            SetBound(save_modal_body, "Permanently delete save \"" + comment + "\" (" + slot + ") from disk?", "save_modal_body");
            SetBound(save_modal_confirm_label, std::string("Delete"), "save_modal_confirm_label");
            SetBound(save_modal_open, true, "save_modal_open");
        });
        ctor.BindEventCallback("play_demo", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty() && host.exec_cmd) {
                std::string safe_demo = SanitizeCmdArg(args[0].Get<Rml::String>());
                if (!safe_demo.empty()) {
                    std::string cmd = "demo \"" + safe_demo + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    if (host.on_close_menu) host.on_close_menu();
                }
            }
        });
        ctor.BindEventCallback("load_mod", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (!args.empty() && host.exec_cmd) {
                std::string safe_mod = SanitizeCmdArg(args[0].Get<Rml::String>());
                if (!safe_mod.empty()) {
                    std::string cmd = "mod_switch \"" + safe_mod + "\"\n";
                    host.exec_cmd(cmd.c_str());
                    RefreshCoreState();
                }
            }
        });
        ctor.BindEventCallback("step_player", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.size() >= 2) StepPlayer(args[0].Get<Rml::String>(), args[1].Get<int>());
        });
        ctor.BindEventCallback("scroll_list", [this](Rml::DataModelHandle, Rml::Event &, const Rml::VariantList &args) {
            if (args.size() < 2) return;
            std::string which = args[0].Get<Rml::String>();
            int delta = args[1].Get<int>();
            if (which == "maps") { maps_offset += delta; RebuildMapsWindow(); }
            else if (which == "servers") { servers_offset += delta; RebuildServersWindow(); }
            else if (which == "demos") { demos_offset += delta; RebuildDemosWindow(); }
            else if (which == "settings") {
                int group = !settings_filter.empty() ? 0 : settings_tab;
                if (group >= 0 && group < static_cast<int>(kSettingsTabGroups)) {
                    tab_offsets[group] += delta;
                    SyncSettingsGroupSlots(group);
                    dirty_layout = true;
                }
            }
        });

        model_handle = ctor.GetModelHandle();
    }

    void LoadFonts()
    {
        if (fonts_loaded) return;
        CachedFontBuffers &fc = GetProcessFontCache();
        if (!fc.probed) {
            fc.probed = true;
            for (const auto &p : CandidateSystemFonts(false)) {
                if (ReadHostFontFile(p, fc.regular)) break;
            }
            for (const auto &p : CandidateSystemFonts(true)) {
                if (ReadHostFontFile(p, fc.bold)) break;
            }
            for (const auto &p : CandidateSystemMonoFonts(false)) {
                if (ReadHostFontFile(p, fc.mono_regular)) break;
            }
            for (const auto &p : CandidateSystemMonoFonts(true)) {
                if (ReadHostFontFile(p, fc.mono_bold)) break;
            }
        }

        if (!fc.regular.empty()) {
            if (Rml::LoadFontFace(Rml::Span<const Rml::byte>(fc.regular.data(), fc.regular.size()),
                                  "fnTech2 UI", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, true)) {
                fonts_loaded = true;
            }
        }
        if (!fc.bold.empty()) {
            Rml::LoadFontFace(Rml::Span<const Rml::byte>(fc.bold.data(), fc.bold.size()),
                              "fnTech2 UI", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold, false);
        }
        bool mono_loaded = false;
        if (!fc.mono_regular.empty()) {
            mono_loaded = Rml::LoadFontFace(Rml::Span<const Rml::byte>(fc.mono_regular.data(), fc.mono_regular.size()),
                                            "fnTech2 Mono", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, false);
        }
        if (!mono_loaded && !fc.regular.empty()) {
            Rml::LoadFontFace(Rml::Span<const Rml::byte>(fc.regular.data(), fc.regular.size()),
                              "fnTech2 Mono", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, false);
        }
        if (!fc.mono_bold.empty()) {
            Rml::LoadFontFace(Rml::Span<const Rml::byte>(fc.mono_bold.data(), fc.mono_bold.size()),
                              "fnTech2 Mono", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold, false);
        }
    }

    /* Pre-warm FreeType ASCII glyph atlas for all base.rcss sizes/weights during
     * Init() so the very first cold OpenScreen("title") meets <= 16 ms across 720p..4K. */
    void WarmupFontAtlas()
    {
        if (!context || !fonts_loaded) return;
        static const char kWarmupRml[] =
            "<rml><head>"
            "<link type=\"text/rcss\" href=\"base.rcss\" />"
            "<link type=\"text/rcss\" href=\"theme.rcss\" />"
            "<style>"
            "body { font-family: \"fnTech2 UI\"; font-size: 15dp; color: #fff; }"
            ".s10b { font-size: 10dp; font-weight: bold; }"
            ".s105 { font-size: 10.5dp; }"
            ".s105b { font-size: 10.5dp; font-weight: bold; }"
            ".s11b { font-size: 11dp; font-weight: bold; }"
            ".s115 { font-size: 11.5dp; }"
            ".s115b { font-size: 11.5dp; font-weight: bold; }"
            ".s12 { font-size: 12dp; }"
            ".s12b { font-size: 12dp; font-weight: bold; }"
            ".s13 { font-size: 13dp; }"
            ".s13b { font-size: 13dp; font-weight: bold; }"
            ".s14 { font-size: 14dp; }"
            ".s14b { font-size: 14dp; font-weight: bold; }"
            ".s15 { font-size: 15dp; }"
            ".s16b { font-size: 16dp; font-weight: bold; }"
            ".s22b { font-size: 22dp; font-weight: bold; }"
            ".s26b { font-size: 26dp; font-weight: bold; }"
            ".s28b { font-size: 28dp; font-weight: bold; }"
            ".m12 { font-family: \"fnTech2 Mono\"; font-size: 12dp; }"
            ".m13 { font-family: \"fnTech2 Mono\"; font-size: 13dp; }"
            "</style></head><body>"
            "<div class=\"s10b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s105\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s105b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s11b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s115\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s115b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s12\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s12b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s13\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s13b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s14\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s14b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s15\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s16b\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.,!?:;'-_/+*=%()[]|&amp;&lt;&gt;\"#</div>"
            "<div class=\"s22b\">ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 &amp;-:/</div>"
            "<div class=\"s26b\">FNTECH2 QUAKE II HEXEN SIN HERETIC KINGPIN</div>"
            "<div class=\"s28b\">0123456789</div>"
            "<div class=\"m12\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.:/-_</div>"
            "<div class=\"m13\">ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.:/-_</div>"
            "</body></rml>";
        if (Rml::ElementDocument *wdoc = context->LoadDocumentFromMemory(kWarmupRml, "ui/_warmup.rml")) {
            wdoc->Show();
            context->Update();
            if (render_iface) render_iface->BeginFrame();
            context->Render();
            if (render_iface) render_iface->EndFrame();
            wdoc->Close();
            context->Update();
        }
    }

    void UpdateDpRatio()
    {
        if (!context) return;
        float by_h = (height > 0) ? ((float)height / 720.0f) : 1.0f;
        float by_w = (width > 0) ? ((float)width / 1280.0f) : 1.0f;
        float base = std::min(by_h, by_w);
        float clamped = std::clamp(base, 0.75f, 3.0f);
        context->SetDensityIndependentPixelRatio(clamped);
    }

    void RunIdlePrefetch(double now_sec)
    {
        if (!menu_open || !context) return;
        if ((now_sec - last_activity_sec) < kPrefetchIdleDelaySec) return;

        static const char *const kPrefetchOrder[] = {
            "settings", "campaigns", "multiplayer", "saves", "demos", "mods", "player"
        };
        const size_t n = sizeof(kPrefetchOrder) / sizeof(kPrefetchOrder[0]);
        /* Kick off async off-main-thread RML/RCSS I/O prefetch for upcoming screens via Com_QueueAsyncWork */
        if (file_iface && prefetch_cursor < n) {
            std::string next_path = std::string("ui/") + kPrefetchOrder[prefetch_cursor] + ".rml";
            if (!file_iface->IsPrefetched(next_path)) {
                file_iface->QueueAsyncPrefetch(next_path);
            }
            if (prefetch_cursor + 1 < n) {
                std::string lookahead = std::string("ui/") + kPrefetchOrder[prefetch_cursor + 1] + ".rml";
                if (!file_iface->IsPrefetched(lookahead)) {
                    file_iface->QueueAsyncPrefetch(lookahead);
                }
            }
        }
        while (prefetch_cursor < n) {
            const char *name = kPrefetchOrder[prefetch_cursor++];
            if (docs.count(name) || fallback_screens.count(name)) continue;
            Rml::ElementDocument *doc = LoadOrGetDocument(name);
            if (doc) {
                doc->Hide();
                stats.prefetched_screens++;
            }
            break; /* At most one prefetched document per idle frame to prevent hitches. */
        }
    }
};

RmlRuntime::RmlRuntime(HostCallbacks host)
    : impl_(std::make_unique<Impl>())
{
    impl_->host = std::move(host);
    SettingsTx_Init(&impl_->tx);
}

RmlRuntime::~RmlRuntime()
{
    Shutdown();
}

bool RmlRuntime::Init(int width, int height, float dpi_scale)
{
    if (impl_->initialized) return true;
    impl_->width = std::max(width, 320);
    impl_->height = std::max(height, 240);
    impl_->dpi_scale = dpi_scale > 0.0f ? dpi_scale : 1.0f;

    impl_->sys_iface = std::make_unique<FnSystemInterface>(impl_->host);
    impl_->file_iface = std::make_unique<FnFileInterface>(impl_->host);
    impl_->render_iface = std::make_unique<FnRenderInterface>(impl_->host, impl_->stats);

    Rml::SetSystemInterface(impl_->sys_iface.get());
    Rml::SetFileInterface(impl_->file_iface.get());
    Rml::SetRenderInterface(impl_->render_iface.get());

    if (!Rml::Initialise()) {
        Shutdown();
        return false;
    }
    impl_->rml_global_init = true;

    impl_->sdf_instancer = std::make_unique<DecoratorSdfPanelInstancer>();
    Rml::Factory::RegisterDecoratorInstancer("sdf-panel", impl_->sdf_instancer.get());

    impl_->LoadFonts();

    impl_->context = Rml::CreateContext("fntech2_ui", Rml::Vector2i(impl_->width, impl_->height));
    if (!impl_->context) {
        Shutdown();
        return false;
    }

    impl_->UpdateDpRatio();
    impl_->WarmupFontAtlas();
    impl_->RegisterDataModel();
    impl_->RefreshCoreState();

    impl_->con_osk = std::make_unique<RetainedConsoleOsk>(
        impl_->host,
        [this]() { if (impl_->render_iface) impl_->render_iface->BeginFrame(); },
        [this]() { if (impl_->render_iface) impl_->render_iface->EndFrame(); },
        [](const std::string &k) { return LookupSettingDesc(k); },
        [this]() { return impl_->ActivePromptStyleKey(); });
    impl_->con_osk->Init(impl_->width, impl_->height,
                         impl_->context->GetDensityIndependentPixelRatio(),
                         impl_->context);

    impl_->initialized = true;
    impl_->dirty_layout = true;
    return true;
}

void RmlRuntime::Shutdown()
{
    if (impl_->con_osk) {
        impl_->con_osk->Shutdown();
        impl_->con_osk.reset();
    }
    if (impl_->context) {
        for (auto &kv : impl_->docs) {
            if (kv.second) kv.second->Close();
        }
        impl_->docs.clear();
        if (impl_->hud_doc) {
            impl_->hud_doc->Close();
            impl_->hud_doc = nullptr;
        }
        impl_->context->Update();
        Rml::RemoveContext("fntech2_ui");
        impl_->context = nullptr;
    }
    impl_->ResetAllSlotCaches();
    impl_->model_handle = Rml::DataModelHandle();
    if (impl_->rml_global_init) {
        Rml::Shutdown();
        impl_->rml_global_init = false;
    }
    impl_->sdf_instancer.reset();
    Rml::SetRenderInterface(nullptr);
    Rml::SetFileInterface(nullptr);
    Rml::SetSystemInterface(nullptr);
    impl_->render_iface.reset();
    impl_->file_iface.reset();
    impl_->sys_iface.reset();
    impl_->initialized = false;
    impl_->menu_open = false;
    impl_->active_screen.clear();
    impl_->screen_stack.clear();
    impl_->fonts_loaded = false;
    impl_->prefetch_cursor = 0;
    impl_->fallback_screens.clear();
}

bool RmlRuntime::IsInitialized() const { return impl_->initialized; }

void RmlRuntime::Resize(int width, int height, float dpi_scale)
{
    int w = std::max(width, 320);
    int h = std::max(height, 240);
    float d = dpi_scale > 0.0f ? dpi_scale : 1.0f;
    if (w == impl_->width && h == impl_->height && std::fabs(d - impl_->dpi_scale) < 1e-3f)
        return;

    impl_->width = w;
    impl_->height = h;
    impl_->dpi_scale = d;
    if (impl_->context) {
        impl_->context->SetDimensions(Rml::Vector2i(w, h));
        impl_->UpdateDpRatio();
        impl_->ResetSlotBaselines();
        impl_->RefreshCoreState();
        impl_->dirty_layout = true;
        if (impl_->con_osk) {
            impl_->con_osk->Resize(w, h, impl_->context->GetDensityIndependentPixelRatio());
        }
    }
}

bool RmlRuntime::OpenScreen(const std::string &screen_name)
{
    if (!impl_->initialized) return false;
    impl_->screen_stack.clear();
    impl_->SetBound(impl_->quit_modal_open, false, "quit_modal_open");
    impl_->SetBound(impl_->save_modal_open, false, "save_modal_open");
    if (screen_name == "startserver") {
        impl_->SetBound(impl_->mp_tab, 1, "mp_tab");
        return impl_->SwitchScreen("multiplayer", false);
    }
    return impl_->SwitchScreen(screen_name, false);
}

void RmlRuntime::CloseMenu()
{
    if (!impl_->menu_open) return;
    for (auto &kv : impl_->docs) {
        if (kv.second) kv.second->Hide();
    }
    impl_->menu_open = false;
    impl_->active_screen.clear();
    impl_->screen_stack.clear();
    impl_->SetBound(impl_->quit_modal_open, false, "quit_modal_open");
    impl_->SetBound(impl_->save_modal_open, false, "save_modal_open");
    if (impl_->con_osk) impl_->con_osk->OnMenuClosed();
    impl_->dirty_layout = true;
}

bool RmlRuntime::IsMenuOpen() const { return impl_->menu_open; }
bool RmlRuntime::IsOpaque() const { return impl_->menu_open && (impl_->opaque_backing || impl_->high_contrast); }
std::string RmlRuntime::ActiveScreen() const { return impl_->active_screen; }

void RmlRuntime::Tick(double now_sec)
{
    if (!impl_->initialized || !impl_->context) return;

    impl_->stats.layout_passes = 0;
    impl_->stats.cpu_update_ms = 0.0;

    /* Tick 15-second Keep-or-Revert display transaction if awaiting confirm */
    if (impl_->tx.awaiting_confirm) {
        presets_host_t ph = impl_->MakePresetsHost();
        uint64_t now_ms = (uint64_t)(now_sec * 1000.0);
        if (SettingsTx_Tick(&impl_->tx, now_ms, &ph)) {
            impl_->SetBound(impl_->status_notice, std::string("Display settings timed out and reverted."), "status_notice");
            impl_->RefreshScreenData(impl_->active_screen);
        } else {
            int rem = (int)SettingsTx_RemainingSeconds(&impl_->tx, now_ms);
            impl_->SetBound(impl_->tx_countdown, rem, "tx_countdown");
        }
    }

    if (impl_->con_osk) {
        impl_->con_osk->Tick(now_sec, impl_->menu_open);
    }

    if (!impl_->menu_open) return;

    /* Sync live text inputs (search filters, player name) when changed by typing */
    if (impl_->settings_filter != impl_->prev_settings_filter) {
        impl_->prev_settings_filter = impl_->settings_filter;
        impl_->settings_offset = 0;
        impl_->RebuildSettingsRows();
    }
    if (impl_->maps_filter != impl_->prev_maps_filter) {
        impl_->prev_maps_filter = impl_->maps_filter;
        impl_->maps_offset = 0;
        impl_->maps_filter_dirty = true;
        impl_->RebuildMapsWindow();
    }
    if (impl_->servers_filter != impl_->prev_servers_filter) {
        impl_->prev_servers_filter = impl_->servers_filter;
        impl_->servers_offset = 0;
        impl_->servers_filter_dirty = true;
        impl_->RebuildServersWindow();
    }
    if (impl_->demos_filter != impl_->prev_demos_filter) {
        impl_->prev_demos_filter = impl_->demos_filter;
        impl_->demos_offset = 0;
        impl_->demos_filter_dirty = true;
        impl_->RebuildDemosWindow();
    }
    if (impl_->player_name != impl_->prev_player_name) {
        impl_->prev_player_name = impl_->player_name;
        impl_->SetCvar("name", impl_->player_name.c_str());
    }
    if (impl_->host_map != impl_->prev_host_map) {
        impl_->prev_host_map = impl_->host_map;
        impl_->UpdateMapPreviewByBsp(impl_->host_map, true);
    }

    if (impl_->active_screen == "settings" && impl_->settings_tab == 4 &&
        (now_sec - impl_->last_gp_poll_sec >= 0.05 || now_sec < impl_->last_gp_poll_sec)) {
        impl_->last_gp_poll_sec = now_sec;
        impl_->RefreshGamepadStatus(false);
    }

    impl_->RunIdlePrefetch(now_sec);

    /* Zero-layout-at-rest gate (UXLN-06):
     * Only invoke Context::Update() when state/input/layout is dirty, pointer
     * is held, an input box is focused, or RmlUi itself scheduled a timer. */
    bool editing_text = false;
    if (Rml::Element *foc = impl_->context->GetFocusElement()) {
        if (foc->GetTagName() == "input") editing_text = true;
    }
    double next_delay = impl_->context->GetNextUpdateDelay();
    bool rml_due = (next_delay <= 0.0);

    if (impl_->dirty_layout || impl_->pointer_down || editing_text || rml_due) {
        double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : now_sec;
        impl_->context->Update();
        double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : now_sec;
        impl_->stats.cpu_update_ms = (t1 - t0) * 1000.0;
        impl_->stats.layout_passes = 1;
        impl_->dirty_layout = false;
    }
}

void RmlRuntime::RenderMenu()
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;

    if (impl_->hud_doc && impl_->hud_doc->IsVisible()) {
        impl_->hud_doc->Hide();
        impl_->context->Update();
    }

    impl_->render_iface->BeginFrame();
    double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->context->Render();
    impl_->render_iface->EndFrame();
    double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->stats.cpu_render_ms = (t1 - t0) * 1000.0;
}

void RmlRuntime::RenderHud(const HudSnapshot &hud)
{
    if (!impl_->initialized || !impl_->context || impl_->menu_open || !hud.show_hud)
        return;

    if (!impl_->hud_doc) {
        impl_->hud_doc = impl_->context->LoadDocument("ui/hud.rml");
        if (!impl_->hud_doc) return;
        impl_->dirty_layout = true;
    }
    if (!impl_->hud_doc->IsVisible()) {
        impl_->hud_doc->Show();
        impl_->dirty_layout = true;
    }

    std::string hud_aspect_mode = impl_->GetCvar("scr_hud_aspect");
    aspect_crop_rect_t hr = Aspect_CalcHudViewportRect(
        impl_->width, impl_->height, hud_aspect_mode.empty() ? "auto" : hud_aspect_mode.c_str());
    int inset_dp = std::max(0, static_cast<int>(std::lround(hr.x / std::max(impl_->dpi_scale, 0.25f))));
    if (inset_dp != impl_->last_hud_inset_dp) {
        impl_->last_hud_inset_dp = inset_dp;
        if (Rml::Element *root = impl_->hud_doc->GetElementById("hud-root")) {
            char pbuf[32];
            std::snprintf(pbuf, sizeof(pbuf), "%ddp", 18 + inset_dp);
            root->SetProperty("padding-left", pbuf);
            root->SetProperty("padding-right", pbuf);
            impl_->dirty_layout = true;
        }
    }

    char buf[32];
    if (hud.health != impl_->last_hud_health) {
        impl_->last_hud_health = hud.health;
        std::snprintf(buf, sizeof(buf), "%d", hud.health);
        impl_->SetBound(impl_->hud_health, std::string(buf), "hud_health");
    }
    if (hud.armor != impl_->last_hud_armor) {
        impl_->last_hud_armor = hud.armor;
        std::snprintf(buf, sizeof(buf), "%d", hud.armor);
        impl_->SetBound(impl_->hud_armor, std::string(buf), "hud_armor");
    }
    if (hud.ammo != impl_->last_hud_ammo) {
        impl_->last_hud_ammo = hud.ammo;
        std::snprintf(buf, sizeof(buf), "%d", hud.ammo);
        impl_->SetBound(impl_->hud_ammo, std::string(buf), "hud_ammo");
    }
    if (hud.fps != impl_->last_hud_fps) {
        impl_->last_hud_fps = hud.fps;
        std::snprintf(buf, sizeof(buf), "%d FPS", hud.fps);
        impl_->SetBound(impl_->hud_fps_label, std::string(buf), "hud_fps_label");
    }
    impl_->SetBound(impl_->hud_map_label, hud.map_label, "hud_map_label");
    impl_->SetBound(impl_->hud_now_playing, hud.now_playing, "hud_now_playing");
    std::string sub0, sub1, sub2, sub3;
    if (!hud.subtitle_lines.empty()) {
        if (hud.subtitle_lines.size() > 0) sub0 = hud.subtitle_lines[0];
        if (hud.subtitle_lines.size() > 1) sub1 = hud.subtitle_lines[1];
        if (hud.subtitle_lines.size() > 2) sub2 = hud.subtitle_lines[2];
        if (hud.subtitle_lines.size() > 3) sub3 = hud.subtitle_lines[3];
    } else if (!hud.subtitle_line.empty()) {
        sub0 = hud.subtitle_line;
    }
    impl_->SetBound(impl_->hud_subtitle_line, sub0, "hud_subtitle_line");
    impl_->SetBound(impl_->hud_subtitle_line_1, sub1, "hud_subtitle_line_1");
    impl_->SetBound(impl_->hud_subtitle_line_2, sub2, "hud_subtitle_line_2");
    impl_->SetBound(impl_->hud_subtitle_line_3, sub3, "hud_subtitle_line_3");

    if (impl_->dirty_layout) {
        double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
        impl_->context->Update();
        double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
        impl_->stats.cpu_update_ms = (t1 - t0) * 1000.0;
        impl_->stats.layout_passes = 1;
        impl_->dirty_layout = false;
    } else {
        impl_->stats.layout_passes = 0;
        impl_->stats.cpu_update_ms = 0.0;
    }

    impl_->render_iface->BeginFrame();
    double t0 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->context->Render();
    impl_->render_iface->EndFrame();
    double t1 = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->stats.cpu_render_ms = (t1 - t0) * 1000.0;
}

void RmlRuntime::OnMouseMove(int x, int y)
{
    if (!impl_->initialized || !impl_->context) return;
    if (impl_->con_osk && impl_->con_osk->OnOskMouseMove(x, y)) return;
    if (!impl_->menu_open) return;
    if (impl_->using_gamepad) {
        impl_->using_gamepad = false;
        impl_->UpdatePromptGlyphs();
    }
    impl_->context->ProcessMouseMove(x, y, 0);
    impl_->dirty_layout = true;
}

void RmlRuntime::OnMouseButton(int button, bool down)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;
    impl_->pointer_down = down;
    impl_->last_activity_sec = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    if (down) impl_->context->ProcessMouseButtonDown(button, 0);
    else impl_->context->ProcessMouseButtonUp(button, 0);
    impl_->dirty_layout = true;
}

void RmlRuntime::OnMouseWheel(float delta_y)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;
    if (delta_y != 0.0f) {
        const int step = (delta_y > 0.0f) ? 3 : -3;
        if (impl_->active_screen == "settings" &&
            (impl_->settings_tab > 0 || !impl_->settings_filter.empty())) {
            int group = !impl_->settings_filter.empty() ? 0 : impl_->settings_tab;
            if (group >= 0 && group < static_cast<int>(kSettingsTabGroups) &&
                impl_->tab_settings[group].size() > kMaxSettingSlots) {
                impl_->tab_offsets[group] += step;
                impl_->SyncSettingsGroupSlots(group);
                impl_->dirty_layout = true;
                return;
            }
        }
        if (impl_->active_screen == "campaigns" && impl_->filtered_maps.size() > kMaxVisibleRows) {
            impl_->maps_offset += step;
            impl_->RebuildMapsWindow();
            return;
        }
        if (impl_->active_screen == "multiplayer" && impl_->mp_tab == 0 &&
            impl_->filtered_servers.size() > kMaxVisibleRows) {
            impl_->servers_offset += step;
            impl_->RebuildServersWindow();
            return;
        }
        if (impl_->active_screen == "demos" && impl_->filtered_demos.size() > kMaxVisibleRows) {
            impl_->demos_offset += step;
            impl_->RebuildDemosWindow();
            return;
        }
    }
    impl_->context->ProcessMouseWheel(Rml::Vector2f(0.0f, delta_y), 0);
    impl_->dirty_layout = true;
}

bool RmlRuntime::OnKeyEvent(int rml_key, int modifiers, bool down, bool is_gamepad)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return false;
    if (impl_->using_gamepad != is_gamepad) {
        impl_->using_gamepad = is_gamepad;
        impl_->UpdatePromptGlyphs();
    }
    impl_->last_activity_sec = impl_->host.get_time_sec ? impl_->host.get_time_sec() : 0.0;
    impl_->dirty_layout = true;

    if (down && rml_key == Rml::Input::KI_ESCAPE) {
        if (impl_->con_osk && impl_->con_osk->IsOskActive() && !impl_->con_osk->IsOskServingConsole()) {
            impl_->con_osk->ExecOskCommand("cancel", 0);
            impl_->dirty_layout = true;
            return true;
        }
        impl_->HandleAction("back");
        return true;
    }

    if (down && impl_->active_screen == "settings") {
        Rml::Element *foc = impl_->context->GetFocusElement();
        bool in_text_input = (foc && foc->GetTagName() == "input");
        if (!in_text_input) {
            if (rml_key >= Rml::Input::KI_1 && rml_key <= Rml::Input::KI_8) {
                impl_->settings_tab = rml_key - Rml::Input::KI_1;
                if (impl_->settings_tab == 1) impl_->RefreshDisplayList();
                if (impl_->settings_tab == 3) impl_->RefreshAudioStatus();
                if (impl_->settings_tab == 4) impl_->RefreshGamepadStatus(true);
                if (impl_->settings_tab == 7) impl_->RefreshStorageInfo();
                impl_->RebuildSettingsRows();
                impl_->dirty_layout = true;
                return true;
            }
            if (rml_key == Rml::Input::KI_PRIOR || rml_key == Rml::Input::KI_NEXT) {
                int delta = (rml_key == Rml::Input::KI_NEXT) ? 1 : -1;
                impl_->settings_tab = (impl_->settings_tab + delta + 8) % 8;
                if (impl_->settings_tab == 1) impl_->RefreshDisplayList();
                if (impl_->settings_tab == 3) impl_->RefreshAudioStatus();
                if (impl_->settings_tab == 4) impl_->RefreshGamepadStatus(true);
                if (impl_->settings_tab == 7) impl_->RefreshStorageInfo();
                impl_->RebuildSettingsRows();
                impl_->dirty_layout = true;
                return true;
            }
        }
    }

    if (down && (rml_key == Rml::Input::KI_RETURN || rml_key == Rml::Input::KI_NUMPADENTER)) {
        if (Rml::Element *foc = impl_->context->GetFocusElement()) {
            if (foc->GetTagName() != "input") {
                foc->Click();
                return true;
            }
        }
    }

    auto ki = static_cast<Rml::Input::KeyIdentifier>(rml_key);
    if (down) impl_->context->ProcessKeyDown(ki, modifiers);
    else impl_->context->ProcessKeyUp(ki, modifiers);
    return true;
}

void RmlRuntime::OnCharEvent(uint32_t codepoint)
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open) return;
    if (codepoint < 32) return;
    impl_->context->ProcessTextInput(static_cast<Rml::Character>(codepoint));
    impl_->dirty_layout = true;
}

void RmlRuntime::ClearServers()
{
    impl_->all_servers.clear();
    impl_->server_index_by_addr.clear();
    impl_->filtered_servers.clear();
    impl_->servers_filter_dirty = true;
    impl_->servers_offset = 0;
    if (impl_->active_screen == "multiplayer") impl_->RebuildServersWindow();
}

void RmlRuntime::AddOrUpdateServer(const ServerItem &item)
{
    auto it = impl_->server_index_by_addr.find(item.address);
    if (it != impl_->server_index_by_addr.end()) {
        impl_->all_servers[it->second] = item;
    } else {
        impl_->server_index_by_addr.emplace(item.address, impl_->all_servers.size());
        impl_->all_servers.push_back(item);
    }
    impl_->servers_filter_dirty = true;
    if (impl_->active_screen == "multiplayer") impl_->RebuildServersWindow();
}

void RmlRuntime::SetMapsForTest(std::vector<MapItem> maps)
{
    impl_->all_maps = std::move(maps);
    impl_->maps_filter_dirty = true;
    impl_->maps_offset = 0;
    if (impl_->active_screen == "campaigns") impl_->RebuildMapsWindow();
}

void RmlRuntime::SetDemosForTest(std::vector<DemoItem> demos)
{
    impl_->all_demos = std::move(demos);
    impl_->demos_filter_dirty = true;
    impl_->demos_offset = 0;
    if (impl_->active_screen == "demos") impl_->RebuildDemosWindow();
}

void RmlRuntime::SetSettingsFilter(const std::string &filter)
{
    impl_->tab_offsets[0] = 0;
    impl_->SetBound(impl_->settings_filter, filter, "settings_filter");
    impl_->prev_settings_filter = filter;
    impl_->settings_offset = 0;
    impl_->RebuildSettingsRows();
}

void RmlRuntime::SetSettingsTab(int tab)
{
    int clamped = std::clamp(tab, 0, 7);
    if (impl_->settings_tab == clamped && impl_->settings_filter.empty())
        return;
    impl_->settings_tab = clamped;
    impl_->SyncSettingsTabVisibility();
    if (clamped == 1) {
        impl_->RefreshDisplayList();
        impl_->RebuildSettingsGroup(1, false);
    }
    if (clamped == 3 && !impl_->tab_populated[3]) impl_->RefreshAudioStatus();
    if (clamped == 4 && !impl_->tab_populated[4]) impl_->RefreshGamepadStatus(true);
    if (clamped == 7 && impl_->storage_rows.empty()) impl_->RefreshStorageInfo();
    if (clamped >= 2 && clamped <= 6 && !impl_->tab_populated[clamped]) {
        impl_->RebuildSettingsGroup(clamped, false);
    }
    impl_->dirty_layout = true;
}

void RmlRuntime::ScrollList(const std::string &which, int delta)
{
    if (which == "maps") { impl_->maps_offset += delta; impl_->RebuildMapsWindow(); }
    else if (which == "servers") { impl_->servers_offset += delta; impl_->RebuildServersWindow(); }
    else if (which == "demos") { impl_->demos_offset += delta; impl_->RebuildDemosWindow(); }
    else if (which == "settings") {
        int group = !impl_->settings_filter.empty() ? 0 : impl_->settings_tab;
        if (group >= 0 && group < static_cast<int>(kSettingsTabGroups)) {
            impl_->tab_offsets[group] += delta;
            impl_->SyncSettingsGroupSlots(group);
            impl_->dirty_layout = true;
        }
    }
}

void RmlRuntime::MarkDirty()
{
    impl_->dirty_layout = true;
}

void RmlRuntime::RefreshDisplays()
{
    if (!impl_->initialized) return;
    impl_->RefreshDisplayList();
    if (impl_->active_screen == "settings") {
        impl_->RebuildSettingsGroup(1, true);
        if (!impl_->settings_filter.empty()) {
            impl_->RebuildSettingsGroup(0, true);
        }
        impl_->dirty_layout = true;
    } else {
        impl_->tab_populated[1] = false;
    }
}

void RmlRuntime::StepSettingForTest(const std::string &key, int dir)
{
    if (!impl_->initialized) return;
    impl_->StepSetting(key, dir);
}

void RmlRuntime::ApplyDisplayTxForTest()
{
    if (!impl_->initialized) return;
    impl_->HandleAction("tx_apply");
}

void RmlRuntime::RevertDisplayTxForTest()
{
    if (!impl_->initialized) return;
    impl_->HandleAction("tx_revert");
}

std::vector<SettingRowView> RmlRuntime::SettingsRowsForTabForTest(int tab) const
{
    if (!impl_->initialized || tab < 0 || tab >= static_cast<int>(kSettingsTabGroups))
        return {};
    return impl_->tab_settings[tab];
}

const PerfStats &RmlRuntime::Stats() const { return impl_->stats; }

std::string RmlRuntime::FormatPerfJson() const
{
    const auto &s = impl_->stats;
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "FNTECH2_UI_PERF_JSON {\"screen\":\"%s\",\"width\":%d,\"height\":%d,"
                  "\"cpu_update_ms\":%.4f,\"cpu_render_ms\":%.4f,\"page_open_ms\":%.3f,"
                  "\"layout_passes\":%u,\"geometry_compiles\":%u,\"raw_draws\":%u,"
                  "\"coalesced_draws\":%u,\"vertices\":%u,\"textures\":%u,\"prefetched\":%u}",
                  impl_->active_screen.c_str(), impl_->width, impl_->height,
                  s.cpu_update_ms, s.cpu_render_ms, s.last_page_open_ms,
                  s.layout_passes, s.geometry_compiles, s.raw_draw_calls,
                  s.coalesced_draw_calls, s.vertices, s.active_textures,
                  s.prefetched_screens);
    return std::string(buf);
}

bool RmlRuntime::ScreenHasFallback(const std::string &screen) const
{
    return impl_->fallback_screens.count(screen) > 0;
}

bool RmlRuntime::WantsTextInput() const
{
    if (!impl_->initialized || !impl_->context || !impl_->menu_open)
        return false;
    Rml::Element *foc = impl_->context->GetFocusElement();
    return foc && foc->GetTagName() == "input";
}

void RmlRuntime::SyncFromCvars()
{
    if (!impl_->initialized) return;
    impl_->RefreshCoreState();
    if (impl_->menu_open && !impl_->active_screen.empty()) {
        impl_->RefreshScreenData(impl_->active_screen);
    }
    if (impl_->con_osk) impl_->con_osk->SyncFromCvars();
    impl_->dirty_layout = true;
}

bool RmlRuntime::IsPlayerPreviewActive() const
{
    return impl_->menu_open && impl_->active_screen == "player";
}

RectPx RmlRuntime::PlayerPreviewRectPx() const
{
    if (impl_->initialized && impl_->menu_open && impl_->active_screen == "player") {
        auto it = impl_->docs.find("player");
        if (it != impl_->docs.end() && it->second) {
            if (Rml::Element *el = it->second->GetElementById("preview-viewport")) {
                Rml::Vector2f off = el->GetAbsoluteOffset(Rml::BoxArea::Content);
                Rml::Vector2f sz = el->GetBox().GetSize(Rml::BoxArea::Content);
                if (sz.x > 32.0f && sz.y > 64.0f) {
                    int pad = 8;
                    int bottom_caption = 34;
                    RectPx r;
                    r.left = std::clamp((int)off.x + pad, 0, impl_->width);
                    r.top = std::clamp((int)off.y + pad, 0, impl_->height);
                    r.right = std::clamp((int)(off.x + sz.x) - pad, r.left, impl_->width);
                    r.bottom = std::clamp((int)(off.y + sz.y) - bottom_caption, r.top, impl_->height);
                    return r;
                }
            }
        }
    }
    RectPx r;
    r.left = (int)(impl_->width * 0.56f);
    r.top = (int)(impl_->height * 0.16f);
    r.right = (int)(impl_->width * 0.94f);
    r.bottom = (int)(impl_->height * 0.84f);
    return r;
}

std::string RmlRuntime::SelectedPlayerModel() const
{
    return impl_->player_model;
}

std::string RmlRuntime::SelectedPlayerSkin() const
{
    return impl_->player_skin;
}

bool RmlRuntime::RenderConsole()
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    return impl_->con_osk->RenderConsole();
}

bool RmlRuntime::IsConsoleActive() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsConsoleActive();
}

void RmlRuntime::OnConsoleOpenStateChanged(bool open)
{
    if (impl_->initialized && impl_->con_osk) {
        impl_->con_osk->OnConsoleOpenStateChanged(open);
    }
}

bool RmlRuntime::OnConsoleKeyEvent(int rml_key, int modifiers, bool down, GamepadButton pad_btn)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    return impl_->con_osk->OnConsoleKeyEvent(rml_key, modifiers, down, pad_btn);
}

bool RmlRuntime::OnConsoleMouseButton(int button, bool down)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    return impl_->con_osk->OnConsoleMouseButton(button, down);
}

bool RmlRuntime::OnConsoleMouseWheel(float delta_y)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    return impl_->con_osk->OnConsoleMouseWheel(delta_y);
}

void RmlRuntime::OnConsoleCharEvent(uint32_t codepoint)
{
    if (impl_->initialized && impl_->con_osk) {
        impl_->con_osk->OnConsoleCharEvent(codepoint);
    }
}

void RmlRuntime::OnConsoleMouseMove(int x, int y)
{
    if (impl_->initialized && impl_->con_osk) {
        impl_->con_osk->OnConsoleMouseMove(x, y);
    }
}

void RmlRuntime::OnConsoleMouseLeave()
{
    if (impl_->initialized && impl_->con_osk) {
        impl_->con_osk->OnConsoleMouseLeave();
    }
}

bool RmlRuntime::OnConsoleEscape()
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    return impl_->con_osk->OnConsoleEscape();
}

void RmlRuntime::ConsolePointerTest(int x, int y, bool has_drag, int end_x, int end_y)
{
    if (impl_->initialized && impl_->con_osk) {
        impl_->con_osk->ConsolePointerTest(x, y, has_drag, end_x, end_y);
    }
}

std::string RmlRuntime::FormatConsoleReport() const
{
    if (!impl_->initialized || !impl_->con_osk) return "Retained console: not initialized";
    return impl_->con_osk->FormatConsoleReport();
}

void RmlRuntime::RenderOsk()
{
    if (impl_->initialized && impl_->con_osk) {
        impl_->con_osk->RenderOsk(impl_->menu_open);
    }
}

bool RmlRuntime::IsOskActive() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsOskActive();
}

bool RmlRuntime::IsOskServingConsole() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsOskServingConsole();
}

bool RmlRuntime::OnOskGamepadKey(GamepadButton pad_btn, bool down)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    bool handled = impl_->con_osk->OnOskGamepadKey(pad_btn, down);
    if (handled) impl_->dirty_layout = true;
    return handled;
}

bool RmlRuntime::OnOskMouseButton(int button, bool down)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    bool handled = impl_->con_osk->OnOskMouseButton(button, down);
    if (handled) impl_->dirty_layout = true;
    return handled;
}

bool RmlRuntime::OnOskMouseWheel(float delta_y)
{
    if (!impl_->initialized || !impl_->con_osk) return false;
    bool handled = impl_->con_osk->OnOskMouseWheel(delta_y);
    if (handled) impl_->dirty_layout = true;
    return handled;
}

bool RmlRuntime::IsPointerOverOsk() const
{
    return impl_->initialized && impl_->con_osk && impl_->con_osk->IsPointerOverOsk();
}

std::string RmlRuntime::ExecOskCommand(const std::string &verb, int arg_index)
{
    if (!impl_->initialized || !impl_->con_osk) return "OSK: not initialized";
    std::string res = impl_->con_osk->ExecOskCommand(verb, arg_index);
    impl_->dirty_layout = true;
    return res;
}

uint32_t RmlRuntime::ConsoleLayoutPasses() const
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->ConsoleLayoutPasses() : 0u;
}

uint32_t RmlRuntime::OskLayoutPasses() const
{
    return (impl_->initialized && impl_->con_osk) ? impl_->con_osk->OskLayoutPasses() : 0u;
}

} // namespace fntech2::ui
