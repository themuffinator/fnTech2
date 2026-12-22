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

#pragma once

#include "rml_runtime.hpp"

#include <RmlUi/Core.h>
#include <RmlUi/Core/Decorator.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#include <array>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fntech2::ui {

/* String & display parsing utilities shared across retained UI modules */
std::string SanitizeCmdArg(const std::string &in);
unsigned char AsciiLower(unsigned char c);
bool EqualsIcase(const char *a, size_t alen, const char *b, size_t blen);
bool EqualsIcase(const std::string &a, const std::string &b);
bool EqualsIcase(const std::string &a, const char *b);
std::string ToLowerAscii(const std::string &s);
bool ContainsIcase(const char *haystack, size_t hlen, const std::string &needle);
bool ContainsIcase(const std::string &haystack, const std::string &needle);
bool ContainsIcase(const char *haystack, const std::string &needle);
std::string FormatAudioDeviceLabel(const std::string &raw, size_t max_chars);
bool ParseWxH(const std::string &s, int &out_w, int &out_h);
std::string ExtractGeometrySize(const std::string &geom, int fallback_w, int fallback_h);
std::string ExtractGeometryPosSuffix(const std::string &geom);
std::vector<std::pair<std::string, std::string>> ParseExclusiveModeList(const std::string &modelist);

/* Load cached host sans + monospace + classic bitmap-to-TTF fonts into RmlUi */
bool LoadProcessFontsIntoRml(const HostCallbacks *host = nullptr);

class FnSystemInterface final : public Rml::SystemInterface {
public:
    explicit FnSystemInterface(const HostCallbacks &host);

    void SetClockSec(double now_sec);
    void SyncClockToHost();

    double GetElapsedTime() override;
    bool LogMessage(Rml::Log::Type type, const Rml::String &message) override;
    void SetClipboardText(const Rml::String &text) override;
    void GetClipboardText(Rml::String &text) override;

private:
    const HostCallbacks &host_;
    bool has_clock_ = false;
    double clock_sec_ = 0.0;
};

// Call after clearing RmlUi's stylesheet and template caches once for a theme switch.
void ReloadDocumentTheme(Rml::ElementDocument *doc);

class FnFileInterface final : public Rml::FileInterface {
public:
    struct PrefetchCache {
        std::mutex mu;
        std::unordered_map<std::string, std::string> files;
        std::unordered_set<std::string> inflight;
        std::atomic<bool> alive{ true };
    };

    explicit FnFileInterface(const HostCallbacks &host);
    ~FnFileInterface() override;

    void SetThemeRcss(std::string rcss);
    const std::string &ActiveThemeRcss() const { return active_theme_rcss_; }

    void QueueAsyncPrefetch(const std::string &vpath);
    bool IsPrefetched(const std::string &vpath) const;

    Rml::FileHandle Open(const Rml::String &path) override;
    void Close(Rml::FileHandle file) override;
    size_t Read(void *buffer, size_t size, Rml::FileHandle file) override;
    bool Seek(Rml::FileHandle file, long offset, int origin) override;
    size_t Tell(Rml::FileHandle file) override;
    size_t Length(Rml::FileHandle file) override;

private:
    struct OpenMem {
        std::string data;
        size_t pos = 0;
    };

    static std::string NormalizePath(const std::string &in);
    Rml::FileHandle AllocHandle(std::string data);

    const HostCallbacks &host_;
    std::shared_ptr<PrefetchCache> cache_;
    std::string active_theme_rcss_;
    Rml::FileHandle next_handle_ = 1;
    std::unordered_map<Rml::FileHandle, OpenMem> handles_;
};

class FnRenderInterface final : public Rml::RenderInterface {
public:
    FnRenderInterface(const HostCallbacks &host, PerfStats &stats);

    static void RegisterSettingsPane();
    void WarmSettingsPane(Rml::Element *element);

    void BeginFrame();
    void EndFrame();

    void EmitSdfPanel(float x, float y, float w, float h,
                      float radius, float border_width,
                      uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba);

    Rml::LayerHandle PushLayer() override;
    void CompositeLayers(Rml::LayerHandle source, Rml::LayerHandle destination,
                         Rml::BlendMode blend_mode,
                         Rml::Span<const Rml::CompiledFilterHandle> filters) override;
    void PopLayer() override;

    Rml::CompiledGeometryHandle CompileGeometry(Rml::Span<const Rml::Vertex> vertices,
                                                Rml::Span<const int> indices) override;
    void RenderGeometry(Rml::CompiledGeometryHandle geometry,
                        Rml::Vector2f translation,
                        Rml::TextureHandle texture) override;
    void ReleaseGeometry(Rml::CompiledGeometryHandle geometry) override;

    Rml::TextureHandle LoadTexture(Rml::Vector2i &texture_dimensions,
                                   const Rml::String &source) override;
    Rml::TextureHandle GenerateTexture(Rml::Span<const Rml::byte> source,
                                       Rml::Vector2i source_dimensions) override;
    void ReleaseTexture(Rml::TextureHandle texture) override;

    void EnableScissorRegion(bool enable) override;
    void SetScissorRegion(Rml::Rectanglei region) override;
    void SetTransform(const Rml::Matrix4f *transform) override;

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

    void EnqueueDraw(QueuedDraw qd);
    void EmitSdfNow(float x, float y, float w, float h,
                    float radius, float border_width,
                    uint32_t fill_rgba, uint32_t border_rgba, uint32_t glow_rgba,
                    bool sc_en, const RectPx &sc);
    void EmitDraw(uint32_t g, float tx, float ty, const float *mat,
                  uint32_t tex, bool sc_en, const RectPx &sc);
    void FlushQueuedDraws();

    const HostCallbacks &host_;
    PerfStats &stats_;
    bool warming_pane_ = false;
    bool scissor_enabled_ = false;
    RectPx scissor_;
    bool has_transform_ = false;
    bool has_translate_only_ = false;
    float tx_off_ = 0.0f;
    float ty_off_ = 0.0f;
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

/*
 * Resolution-independent O(1) GPU 2D SDF rounded-panel decorator (UXLN-06 + UXLN-11).
 * Syntax: `decorator: sdf-panel(<radius> <border-width> <fill-color> <border-color> [<glow-color>]);`
 * Emits 4 vertices / 2 triangles per rounded panel regardless of 720p..4K DPI.
 */
class DecoratorSdfPanelInstancer final : public Rml::DecoratorInstancer {
public:
    DecoratorSdfPanelInstancer();

    Rml::SharedPtr<Rml::Decorator> InstanceDecorator(const Rml::String &name,
                                                     const Rml::PropertyDictionary &properties,
                                                     const Rml::DecoratorInstancerInterface &iface) override;

private:
    Rml::PropertyId id_radius_;
    Rml::PropertyId id_border_;
    Rml::PropertyId id_fill_;
    Rml::PropertyId id_border_col_;
    Rml::PropertyId id_glow_col_;
};

} // namespace fntech2::ui
