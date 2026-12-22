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

#include "rml_interfaces.hpp"
#include "rml_classic_font.hpp"
#include "rml_assets_embed.h"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/PropertyDefinition.h>
#include <RmlUi/Core/StreamMemory.h>
#include <RmlUi/Core/StyleSheetContainer.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>

namespace fntech2::ui {

namespace {

constexpr uint32_t kMaxOffscreenLayers = 4;

// Render just the pane's stacking context to populate its retained geometry.
// Calling this directly leaves visibility, focus and hit testing unchanged.
class SettingsPane final : public Rml::Element {
public:
    using Rml::Element::Element;
    void WarmGeometry() { Render(); }
};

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
    out.resize(static_cast<size_t>(sz));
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

struct CachedFontBuffers {
    bool probed = false;
    std::vector<uint8_t> regular;
    std::vector<uint8_t> bold;
    std::vector<uint8_t> mono_regular;
    std::vector<uint8_t> mono_bold;
    std::vector<uint8_t> pixel_regular;
    std::vector<uint8_t> pixel_bold;
    std::string classic_profile;
    std::vector<uint8_t> classic_regular;
    std::vector<uint8_t> classic_bold;
};

CachedFontBuffers &GetProcessFontCache()
{
    static CachedFontBuffers cache;
    return cache;
}

class DecoratorSdfPanel final : public Rml::Decorator {
public:
    DecoratorSdfPanel(float radius_dp, float border_dp,
                      Rml::Colourb fill_col, Rml::Colourb border_col, Rml::Colourb glow_col)
        : radius_dp_(radius_dp), border_dp_(border_dp),
          fill_col_(fill_col), border_col_(border_col), glow_col_(glow_col) {}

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
        float opacity = 1.0f;
        for (Rml::Element *cur = element; cur; cur = cur->GetParentNode()) {
            const float op = cur->GetComputedValues().opacity();
            if (op < 0.999f) {
                opacity *= std::clamp(op, 0.0f, 1.0f);
                if (opacity <= 0.001f) return;
            }
        }
        auto pack_fast = [](Rml::Colourb c) -> uint32_t {
            return static_cast<uint32_t>(c.red) |
                   (static_cast<uint32_t>(c.green) << 8) |
                   (static_cast<uint32_t>(c.blue) << 16) |
                   (static_cast<uint32_t>(c.alpha) << 24);
        };
        if (opacity >= 0.999f) {
            ri->EmitSdfPanel(pos.x, pos.y, sz.x, sz.y,
                             radius_dp_ * dp, border_dp_ * dp,
                             pack_fast(fill_col_), pack_fast(border_col_), pack_fast(glow_col_));
            return;
        }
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
                         pack(fill_col_), pack(border_col_), pack(glow_col_));
    }

private:
    float radius_dp_;
    float border_dp_;
    Rml::Colourb fill_col_;
    Rml::Colourb border_col_;
    Rml::Colourb glow_col_;
};

} // namespace

std::string SanitizeCmdArg(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    for (unsigned char c : in) {
        if (c < 0x20 || c == '"' || c == ';' || c == '\n' || c == '\r')
            continue;
        out.push_back(static_cast<char>(c));
    }
    return out;
}

unsigned char AsciiLower(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

bool EqualsIcase(const char *a, size_t alen, const char *b, size_t blen)
{
    if (alen != blen) return false;
    for (size_t i = 0; i < alen; ++i) {
        if (AsciiLower(static_cast<unsigned char>(a[i])) !=
            AsciiLower(static_cast<unsigned char>(b[i])))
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
        out.push_back(static_cast<char>(AsciiLower(c)));
    }
    return out;
}

bool ContainsIcase(const char *haystack, size_t hlen, const std::string &needle)
{
    const size_t nlen = needle.size();
    if (nlen == 0) return true;
    if (nlen > hlen) return false;
    const unsigned char first = AsciiLower(static_cast<unsigned char>(needle[0]));
    const size_t last = hlen - nlen;
    for (size_t i = 0; i <= last; ++i) {
        if (AsciiLower(static_cast<unsigned char>(haystack[i])) != first)
            continue;
        size_t j = 1;
        for (; j < nlen; ++j) {
            if (AsciiLower(static_cast<unsigned char>(haystack[i + j])) !=
                AsciiLower(static_cast<unsigned char>(needle[j])))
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

bool LoadProcessFontsIntoRml(const HostCallbacks *host)
{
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
        fc.pixel_regular = BuildBuiltinRetroPixelTrueType("fnTech2 Pixel", false);
        fc.pixel_bold    = BuildBuiltinRetroPixelTrueType("fnTech2 Pixel", true);
    }

    bool loaded = false;
    if (!fc.regular.empty()) {
        if (Rml::LoadFontFace(Rml::Span<const Rml::byte>(fc.regular.data(), fc.regular.size()),
                              "fnTech2 UI", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, true)) {
            loaded = true;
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

    /* Clean-room built-in retro 8x8 pixel TrueType font (always available, normal + bold) */
    if (!fc.pixel_regular.empty()) {
        bool ok = Rml::LoadFontFace(
            Rml::Span<const Rml::byte>(fc.pixel_regular.data(), fc.pixel_regular.size()),
            "fnTech2 Pixel", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, !loaded);
        if (ok) loaded = true;
    }
    if (!fc.pixel_bold.empty()) {
        Rml::LoadFontFace(
            Rml::Span<const Rml::byte>(fc.pixel_bold.data(), fc.pixel_bold.size()),
            "fnTech2 Pixel", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold, false);
    }

    /* Active game classic font extracted from the user's local conchars atlas (normal + bold),
     * falling back cleanly to fnTech2 Pixel when unavailable or in headless tests. */
    std::string pkey = (host && host->get_profile_key) ? host->get_profile_key() : std::string();
    if (host && host->extract_classic_conchars && (fc.classic_regular.empty() || fc.classic_profile != pkey)) {
        std::vector<uint8_t> rgba;
        int aw = 0, ah = 0;
        if (host->extract_classic_conchars(rgba, aw, ah) &&
            aw >= 64 && ah >= 64 && rgba.size() >= static_cast<size_t>(aw) * static_cast<size_t>(ah) * 4u) {
            auto reg = BuildClassicTrueTypeFromConcharsRgba(rgba.data(), aw, ah, "fnTech2 Classic", false);
            auto bld = BuildClassicTrueTypeFromConcharsRgba(rgba.data(), aw, ah, "fnTech2 Classic", true);
            if (!reg.empty() && !bld.empty()) {
                fc.classic_regular = std::move(reg);
                fc.classic_bold    = std::move(bld);
                fc.classic_profile = pkey;
            }
        }
    }
    const auto &c_reg = !fc.classic_regular.empty() ? fc.classic_regular : fc.pixel_regular;
    const auto &c_bld = !fc.classic_bold.empty() ? fc.classic_bold : fc.pixel_bold;
    if (!c_reg.empty()) {
        Rml::LoadFontFace(Rml::Span<const Rml::byte>(c_reg.data(), c_reg.size()),
                          "fnTech2 Classic", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, false);
    }
    if (!c_bld.empty()) {
        Rml::LoadFontFace(Rml::Span<const Rml::byte>(c_bld.data(), c_bld.size()),
                          "fnTech2 Classic", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold, false);
    }

    /* Optional modder/user drop-in VFS HUD font (ui/hud_font.ttf) */
    if (host && host->load_vfs_file) {
        std::string custom_bytes;
        if (host->load_vfs_file("ui/hud_font.ttf", custom_bytes) && custom_bytes.size() > 12) {
            std::vector<uint8_t> tmp(custom_bytes.begin(), custom_bytes.end());
            if (LooksLikeFontBytes(tmp)) {
                Rml::LoadFontFace(Rml::Span<const Rml::byte>(tmp.data(), tmp.size()),
                                  "fnTech2 Custom", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Normal, false);
                Rml::LoadFontFace(Rml::Span<const Rml::byte>(tmp.data(), tmp.size()),
                                  "fnTech2 Custom", Rml::Style::FontStyle::Normal, Rml::Style::FontWeight::Bold, false);
            }
        }
    }
    return loaded;
}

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

/* =========================================================================
 * FnSystemInterface
 * ========================================================================= */

FnSystemInterface::FnSystemInterface(const HostCallbacks &host)
    : host_(host)
{
}

void FnSystemInterface::SetClockSec(double now_sec)
{
    clock_sec_ = now_sec;
    has_clock_ = true;
}

void FnSystemInterface::SyncClockToHost()
{
    if (host_.get_time_sec) {
        clock_sec_ = host_.get_time_sec();
        has_clock_ = true;
    } else {
        has_clock_ = false;
    }
}

double FnSystemInterface::GetElapsedTime()
{
    if (has_clock_) return clock_sec_;
    return host_.get_time_sec ? host_.get_time_sec() : 0.0;
}

bool FnSystemInterface::LogMessage(Rml::Log::Type type, const Rml::String &message)
{
    if (host_.log) {
        int lvl = 0;
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT) lvl = 2;
        else if (type == Rml::Log::LT_WARNING) lvl = 1;
        host_.log(lvl, message.c_str());
    }
    return true;
}

void FnSystemInterface::SetClipboardText(const Rml::String &text)
{
    if (host_.set_clipboard) host_.set_clipboard(text);
}

void FnSystemInterface::GetClipboardText(Rml::String &text)
{
    if (host_.get_clipboard) text = host_.get_clipboard();
    else text.clear();
}

/* =========================================================================
 * FnFileInterface
 * ========================================================================= */

void ReloadDocumentTheme(Rml::ElementDocument *doc)
{
    if (!doc || !doc->GetContext()) return;

    // ReloadStyleSheet clears both global caches on every call. Re-read the
    // document without a live context so inline styles and custom templates
    // are preserved, sharing the parsed files across this batch of documents.
    const auto &path = doc->GetSourceURL();
    Rml::String source;
    if (Rml::GetFileInterface()->LoadFile(path, source)) {
        // RmlUi resolves linked, template and inline sheets at </head>.
        // Avoid rebuilding the whole body of an unchanged built-in menu.
        // A mod may use different markup, so parse custom documents in full.
        const auto *asset = embedded::Find(path.c_str());
        if (asset && asset->size == source.size() &&
            std::memcmp(source.data(), asset->data, source.size()) == 0) {
            const auto end = source.find("</head>");
            if (end != Rml::String::npos) {
                source.resize(end + sizeof("</head>") - 1);
                source += "</rml>";
            }
        }
        Rml::StreamMemory stream(reinterpret_cast<const Rml::byte *>(source.data()), source.size());
        stream.SetSourceURL(path);
        auto parsed = Rml::Factory::InstanceDocumentStream(nullptr, &stream, doc->GetContext()->GetDocumentsBaseTag());
        if (parsed) {
            const auto *sheet = static_cast<Rml::ElementDocument *>(parsed.get())->GetStyleSheetContainer();
            // Each document evaluates its own media queries, including those
            // for the independent console and keyboard contexts.
            doc->SetStyleSheetContainer(sheet ? sheet->CombineStyleSheetContainer({}) : nullptr);
            return;
        }
    }
    // Preserve RmlUi's normal diagnostics and recovery on a failed read.
    doc->ReloadStyleSheet();
}

FnFileInterface::FnFileInterface(const HostCallbacks &host)
    : host_(host), cache_(std::make_shared<PrefetchCache>())
{
}

FnFileInterface::~FnFileInterface()
{
    if (cache_) cache_->alive.store(false, std::memory_order_release);
}

void FnFileInterface::SetThemeRcss(std::string rcss)
{
    active_theme_rcss_ = std::move(rcss);
    if (cache_) {
        std::lock_guard<std::mutex> lk(cache_->mu);
        cache_->files.erase("ui/theme.rcss");
        cache_->files.erase("ui/theme_override.rcss");
    }
}

void FnFileInterface::QueueAsyncPrefetch(const std::string &vpath)
{
    std::string norm = NormalizePath(vpath);
    if (!IsSafeVirtualPath(norm) || !cache_) return;
    /* Synthesized sheets and their overrides must follow live theme changes. */
    if (norm == "ui/menu.rcss" || norm == "ui/theme.rcss" || norm == "ui/theme_override.rcss")
        return;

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
    const auto &loader = host_.load_vfs_file_async ? host_.load_vfs_file_async : host_.load_vfs_file;
    auto *job = new AsyncJob{ cache_, norm, loader };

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
    worker(job);
}

bool FnFileInterface::IsPrefetched(const std::string &vpath) const
{
    if (!cache_) return false;
    std::string norm = NormalizePath(vpath);
    std::lock_guard<std::mutex> lk(cache_->mu);
    return cache_->files.count(norm) > 0;
}

Rml::FileHandle FnFileInterface::Open(const Rml::String &path)
{
    std::string norm = NormalizePath(path);
    if (!IsSafeVirtualPath(norm)) {
        if (host_.log) {
            std::string msg = "RmlUi FileInterface: rejected unsafe path '" + path + "'";
            host_.log(1, msg.c_str());
        }
        return 0;
    }

    /* Synthesized virtual theme stylesheet (profile tokens + optional override + @media) */
    if (norm == "ui/theme.rcss") {
        return AllocHandle(active_theme_rcss_);
    }

    // RmlUi caches parsed files, but merges separate links into a new rule
    // tree for every document. Parse the common menu cascade as one file.
    // Resolve base.rcss through the same VFS path as a standalone link.
    const bool menu_sheet = norm == "ui/menu.rcss";
    if (menu_sheet) norm = "ui/base.rcss";
    std::string content;
    bool loaded = false;
    if (cache_) {
        std::lock_guard<std::mutex> lk(cache_->mu);
        auto it = cache_->files.find(norm);
        if (it != cache_->files.end()) {
            content = it->second;
            loaded = true;
        }
    }

    if (!loaded && !(host_.load_vfs_file && host_.load_vfs_file(norm, content))) {
        const auto *asset = embedded::Find(norm.c_str());
        if (!asset) return 0;
        content.assign(reinterpret_cast<const char *>(asset->data), asset->size);
    }
    if (menu_sheet) {
        content += '\n';
        content += active_theme_rcss_;
    }
    return AllocHandle(std::move(content));
}

void FnFileInterface::Close(Rml::FileHandle file)
{
    handles_.erase(file);
}

size_t FnFileInterface::Read(void *buffer, size_t size, Rml::FileHandle file)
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

bool FnFileInterface::Seek(Rml::FileHandle file, long offset, int origin)
{
    auto it = handles_.find(file);
    if (it == handles_.end()) return false;
    auto &h = it->second;
    long long base = 0;
    if (origin == SEEK_CUR) base = static_cast<long long>(h.pos);
    else if (origin == SEEK_END) base = static_cast<long long>(h.data.size());
    long long next = base + static_cast<long long>(offset);
    if (next < 0) next = 0;
    if (next > static_cast<long long>(h.data.size())) next = static_cast<long long>(h.data.size());
    h.pos = static_cast<size_t>(next);
    return true;
}

size_t FnFileInterface::Tell(Rml::FileHandle file)
{
    auto it = handles_.find(file);
    return (it != handles_.end()) ? it->second.pos : 0;
}

size_t FnFileInterface::Length(Rml::FileHandle file)
{
    auto it = handles_.find(file);
    return (it != handles_.end()) ? it->second.data.size() : 0;
}

std::string FnFileInterface::NormalizePath(const std::string &in)
{
    std::string s = in;
    for (char &c : s) {
        if (c == '\\') c = '/';
    }
    while (!s.empty() && s.front() == '/') s.erase(s.begin());
    return s;
}

Rml::FileHandle FnFileInterface::AllocHandle(std::string data)
{
    Rml::FileHandle id = next_handle_++;
    handles_.emplace(id, OpenMem{ std::move(data), 0 });
    return id;
}

/* =========================================================================
 * FnRenderInterface
 * ========================================================================= */

FnRenderInterface::FnRenderInterface(const HostCallbacks &host, PerfStats &stats)
    : host_(host), stats_(stats)
{
    queued_draws_.reserve(256);
    tex_slots_.reserve(32);
}

void FnRenderInterface::RegisterSettingsPane()
{
    static Rml::ElementInstancerGeneric<SettingsPane> instancer;
    Rml::Factory::RegisterElementInstancer("settings-pane", &instancer);
}

void FnRenderInterface::WarmSettingsPane(Rml::Element *element)
{
    // Mod documents using ordinary divs keep the usual first-render path.
    auto *pane = dynamic_cast<SettingsPane *>(element);
    if (!pane || pane->IsVisible() || !pane->GetContext()) return;

    // Match Context::Render's state boundaries. Both backends retain compiled
    // vertices in CPU memory. Skip draw and layer submissions during this pass.
    auto &manager = pane->GetContext()->GetRenderManager();
    manager.PrepareRender(pane->GetContext()->GetDimensions());
    warming_pane_ = true;
    pane->WarmGeometry();
    manager.ResetState();
    warming_pane_ = false;
}

void FnRenderInterface::BeginFrame()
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
    has_translate_only_ = false;
    tx_off_ = 0.0f;
    ty_off_ = 0.0f;
    layer_depth_ = 0;
    queued_draws_.clear();
    head_ = -1;
    tail_ = -1;
    run_scissor_valid_ = false;
    tex_slots_.clear();
}

void FnRenderInterface::EndFrame()
{
    FlushQueuedDraws();
}

void FnRenderInterface::EmitSdfPanel(float x, float y, float w, float h,
                                     float radius, float border_width,
                                     uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba)
{
    if (warming_pane_ || w <= 0.5f || h <= 0.5f) return;
    RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };

    if (has_translate_only_) {
        x += tx_off_;
        y += ty_off_;
    }

    if (has_transform_) {
        const float *m = transform_.data();
        const float x0 = m[0] * x + m[4] * y + m[12];
        const float y0 = m[1] * x + m[5] * y + m[13];
        const float x1 = m[0] * (x + w) + m[4] * (y + h) + m[12];
        const float y1 = m[1] * (x + w) + m[5] * (y + h) + m[13];
        const float tx = std::min(x0, x1);
        const float ty = std::min(y0, y1);
        const float tw = std::fabs(x1 - x0);
        const float th = std::fabs(y1 - y0);
        const float sx = std::sqrt(m[0] * m[0] + m[1] * m[1]);
        const float sy = std::sqrt(m[4] * m[4] + m[5] * m[5]);
        const float smin = std::min(sx, sy);
        if (tw <= 0.5f || th <= 0.5f) return;
        FlushQueuedDraws();
        EmitSdfNow(tx, ty, tw, th, radius * smin, border_width * smin,
                   fill_rgba, border_rgba, glow_rgba, scissor_enabled_, cur_sc);
        return;
    }

    float min_x = x, min_y = y, max_x = x + w, max_y = y + h;
    if (scissor_enabled_) {
        if (min_x < static_cast<float>(cur_sc.left))   min_x = static_cast<float>(cur_sc.left);
        if (min_y < static_cast<float>(cur_sc.top))    min_y = static_cast<float>(cur_sc.top);
        if (max_x > static_cast<float>(cur_sc.right))  max_x = static_cast<float>(cur_sc.right);
        if (max_y > static_cast<float>(cur_sc.bottom)) max_y = static_cast<float>(cur_sc.bottom);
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

Rml::LayerHandle FnRenderInterface::PushLayer()
{
    if (warming_pane_) return 0;
    FlushQueuedDraws();
    if (layer_depth_ >= kMaxOffscreenLayers) return 0;
    RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };
    uint32_t h = host_.push_layer ? host_.push_layer(scissor_enabled_ ? &cur_sc : nullptr) : 0u;
    if (h) layer_depth_++;
    has_prev_batch_ = false;
    prev_was_sdf_ = false;
    return static_cast<Rml::LayerHandle>(h);
}

void FnRenderInterface::CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination,
                                        Rml::BlendMode blend_mode,
                                        Rml::Span<const Rml::CompiledFilterHandle> /*filters*/)
{
    if (warming_pane_) return;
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

void FnRenderInterface::PopLayer()
{
    if (warming_pane_) return;
    FlushQueuedDraws();
    if (layer_depth_ > 0) {
        layer_depth_--;
        if (host_.pop_layer) host_.pop_layer();
    }
    has_prev_batch_ = false;
    prev_was_sdf_ = false;
}

Rml::CompiledGeometryHandle FnRenderInterface::CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                               Rml::Span<const int> indices)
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
        vbuf_[i].rgba = static_cast<uint32_t>(c.red) |
                        (static_cast<uint32_t>(c.green) << 8) |
                        (static_cast<uint32_t>(c.blue) << 16) |
                        (static_cast<uint32_t>(c.alpha) << 24);
    }

    ibuf_.resize(indices.size());
    for (size_t i = 0; i < indices.size(); ++i) {
        ibuf_[i] = indices[i] >= 0 ? static_cast<uint32_t>(indices[i]) : 0u;
    }

    uint32_t h = 0;
    if (host_.compile_geometry) {
        h = host_.compile_geometry(vbuf_.data(), static_cast<uint32_t>(vbuf_.size()),
                                   ibuf_.data(), static_cast<uint32_t>(ibuf_.size()));
    } else {
        h = next_dummy_geom_++;
    }
    if (h) {
        if (h >= geom_meta_.size()) {
            geom_meta_.resize(static_cast<size_t>(h) + 64u);
        }
        if (!geom_meta_[h].alive) {
            active_geoms_++;
        }
        geom_meta_[h] = { static_cast<uint32_t>(vbuf_.size()), min_x, min_y, max_x, max_y, true };
        stats_.geometry_compiles++;
        stats_.active_geometries = active_geoms_;
    }
    return static_cast<Rml::CompiledGeometryHandle>(h);
}

void FnRenderInterface::RenderGeometry(Rml::CompiledGeometryHandle geometry,
                                       Rml::Vector2f translation,
                                       Rml::TextureHandle texture)
{
    if (warming_pane_) return;
    uint32_t g = static_cast<uint32_t>(geometry);
    if (!g) return;
    uint32_t tex = static_cast<uint32_t>(texture);
    RectPx cur_sc = scissor_enabled_ ? scissor_ : RectPx{ 0, 0, -1, -1 };

    if (has_transform_) {
        FlushQueuedDraws();
        EmitDraw(g, translation.x, translation.y, transform_.data(), tex,
                 scissor_enabled_, cur_sc);
        return;
    }

    if (has_translate_only_) {
        translation.x += tx_off_;
        translation.y += ty_off_;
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
        if (min_x < static_cast<float>(cur_sc.left))   min_x = static_cast<float>(cur_sc.left);
        if (min_y < static_cast<float>(cur_sc.top))    min_y = static_cast<float>(cur_sc.top);
        if (max_x > static_cast<float>(cur_sc.right))  max_x = static_cast<float>(cur_sc.right);
        if (max_y > static_cast<float>(cur_sc.bottom)) max_y = static_cast<float>(cur_sc.bottom);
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

void FnRenderInterface::ReleaseGeometry(Rml::CompiledGeometryHandle geometry)
{
    uint32_t g = static_cast<uint32_t>(geometry);
    if (!g) return;
    if (host_.release_geometry) host_.release_geometry(g);
    if (g < geom_meta_.size() && geom_meta_[g].alive) {
        geom_meta_[g].alive = false;
        if (active_geoms_ > 0) active_geoms_--;
    }
    stats_.active_geometries = active_geoms_;
}

Rml::TextureHandle FnRenderInterface::LoadTexture(Rml::Vector2i &texture_dimensions,
                                                  const Rml::String &source)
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
        stats_.active_textures = static_cast<uint32_t>(textures_.size());
    }
    return static_cast<Rml::TextureHandle>(tex);
}

Rml::TextureHandle FnRenderInterface::GenerateTexture(Rml::Span<const Rml::byte> source,
                                                      Rml::Vector2i source_dimensions)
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
        stats_.active_textures = static_cast<uint32_t>(textures_.size());
    }
    return static_cast<Rml::TextureHandle>(tex);
}

void FnRenderInterface::ReleaseTexture(Rml::TextureHandle texture)
{
    uint32_t tex = static_cast<uint32_t>(texture);
    if (!tex) return;
    if (host_.release_texture) host_.release_texture(tex);
    textures_.erase(tex);
    stats_.active_textures = static_cast<uint32_t>(textures_.size());
}

void FnRenderInterface::EnableScissorRegion(bool enable)
{
    scissor_enabled_ = enable;
}

void FnRenderInterface::SetScissorRegion(Rml::Rectanglei region)
{
    scissor_.left = region.Left();
    scissor_.top = region.Top();
    scissor_.right = region.Right();
    scissor_.bottom = region.Bottom();
}

void FnRenderInterface::SetTransform(const Rml::Matrix4f *transform)
{
    if (!transform) {
        has_transform_ = false;
        has_translate_only_ = false;
        tx_off_ = 0.0f;
        ty_off_ = 0.0f;
        return;
    }
    const float *m = transform->data();
    /* Pure 2D translation (including identity) stays on the draw-coalescing fast path
     * by folding (m[12], m[13]) into geometry & SDF coordinates with zero batch breaks. */
    const bool is_affine_translate =
        std::fabs(m[0] - 1.0f) < 1e-4f && std::fabs(m[1]) < 1e-4f && std::fabs(m[2]) < 1e-4f && std::fabs(m[3]) < 1e-4f &&
        std::fabs(m[4]) < 1e-4f && std::fabs(m[5] - 1.0f) < 1e-4f && std::fabs(m[6]) < 1e-4f && std::fabs(m[7]) < 1e-4f &&
        std::fabs(m[8]) < 1e-4f && std::fabs(m[9]) < 1e-4f && std::fabs(m[10] - 1.0f) < 1e-4f && std::fabs(m[11]) < 1e-4f &&
        std::fabs(m[14]) < 1e-4f && std::fabs(m[15] - 1.0f) < 1e-4f;
    if (is_affine_translate) {
        has_transform_ = false;
        tx_off_ = m[12];
        ty_off_ = m[13];
        has_translate_only_ = (std::fabs(tx_off_) >= 1e-3f || std::fabs(ty_off_) >= 1e-3f);
        return;
    }
    has_translate_only_ = false;
    tx_off_ = 0.0f;
    ty_off_ = 0.0f;
    has_transform_ = true;
    std::memcpy(transform_.data(), m, sizeof(float) * 16);
}

void FnRenderInterface::EnqueueDraw(QueuedDraw qd)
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

void FnRenderInterface::EmitSdfNow(float x, float y, float w, float h,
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
    stats_.vertices += 4u;
    if (!has_prev_batch_ || !prev_was_sdf_ ||
        prev_sc_.left != sc.left || prev_sc_.top != sc.top ||
        prev_sc_.right != sc.right || prev_sc_.bottom != sc.bottom) {
        stats_.coalesced_draw_calls++;
        has_prev_batch_ = true;
        prev_was_sdf_ = true;
        prev_sc_ = sc;
    }
}

void FnRenderInterface::EmitDraw(uint32_t g, float tx, float ty, const float *mat,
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

void FnRenderInterface::FlushQueuedDraws()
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

/* =========================================================================
 * DecoratorSdfPanelInstancer
 * ========================================================================= */

DecoratorSdfPanelInstancer::DecoratorSdfPanelInstancer()
{
    id_radius_     = RegisterProperty("radius", "6dp").AddParser("length").GetId();
    id_border_     = RegisterProperty("border-width", "1dp").AddParser("length").GetId();
    id_fill_       = RegisterProperty("fill-color", "rgba(18, 26, 34, 232)").AddParser("color").GetId();
    id_border_col_ = RegisterProperty("border-color", "rgba(255, 255, 255, 34)").AddParser("color").GetId();
    id_glow_col_   = RegisterProperty("glow-color", "rgba(0, 0, 0, 0)").AddParser("color").GetId();
    RegisterShorthand("decorator", "radius, border-width, fill-color, border-color, glow-color",
                      Rml::ShorthandType::FallThrough);
}

Rml::SharedPtr<Rml::Decorator> DecoratorSdfPanelInstancer::InstanceDecorator(
    const Rml::String & /*name*/,
    const Rml::PropertyDictionary &properties,
    const Rml::DecoratorInstancerInterface & /*iface*/)
{
    float radius = 6.0f;
    float border = 1.0f;
    Rml::Colourb fill(18, 26, 34, 232);
    Rml::Colourb bcol(255, 255, 255, 34);
    Rml::Colourb gcol(0, 0, 0, 0);

    if (const Rml::Property *p = properties.GetProperty(id_radius_))
        radius = p->Get<float>();
    if (const Rml::Property *p = properties.GetProperty(id_border_))
        border = p->Get<float>();
    if (const Rml::Property *p = properties.GetProperty(id_fill_))
        fill = p->Get<Rml::Colourb>();
    if (const Rml::Property *p = properties.GetProperty(id_border_col_))
        bcol = p->Get<Rml::Colourb>();
    if (const Rml::Property *p = properties.GetProperty(id_glow_col_))
        gcol = p->Get<Rml::Colourb>();

    return Rml::MakeShared<DecoratorSdfPanel>(radius, border, fill, bcol, gcol);
}

} // namespace fntech2::ui
