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

#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/ElementUtilities.h>

#include <algorithm>
#include <cstdio>
#include <string>

namespace fntech2::ui {

/*
 * Shared zero-reflow virtualized list & slot DOM helpers (UXLN-06 + UXLN-11).
 * Keeps active scrolling at 0 full document layout passes after first layout by
 * mutating pre-allocated ElementText nodes via SuppressAutoLayout() + AddLine().
 */
struct VirtualListSlot {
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

    static bool SetTextFast(Rml::ElementText *tn, std::string &cache, float &baseline_y,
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

    static void SetText(Rml::ElementText *tn, std::string &cache, const std::string &val)
    {
        if (!tn || cache == val) return;
        cache = val;
        tn->SetText(val);
    }

    static void SetVisible(Rml::Element *el, bool &cache, bool vis)
    {
        if (!el || cache == vis) return;
        cache = vis;
        el->SetClass("hidden", !vis);
    }

    static void SetSlotOccupied(Rml::Element *el, bool &cache, bool vis)
    {
        if (!el || cache == vis) return;
        cache = vis;
        el->SetClass("slot-empty", !vis);
    }
};

/* Unified pagination window controller shared across Maps, Servers, Demos, and Settings. */
struct VirtualListController {
    int offset = 0;
    Rml::ElementText *win_lbl = nullptr;
    float win_base = -1.0f;
    std::string win_cache;
    Rml::ElementText *win_lbl2 = nullptr;
    float win_base2 = -1.0f;
    std::string win_cache2;

    void ResetDom()
    {
        win_lbl = nullptr;
        win_base = -1.0f;
        win_cache.clear();
        win_lbl2 = nullptr;
        win_base2 = -1.0f;
        win_cache2.clear();
    }

    void ResetBaselines()
    {
        win_base = -1.0f;
        win_base2 = -1.0f;
    }

    void BindLabels(Rml::ElementDocument *doc, const char *id1, const char *id2 = nullptr)
    {
        ResetDom();
        if (!doc) return;
        if (id1) win_lbl = VirtualListSlot::EnsureTextChild(doc->GetElementById(id1));
        if (id2) win_lbl2 = VirtualListSlot::EnsureTextChild(doc->GetElementById(id2));
    }

    void Clamp(int total, int page_size)
    {
        int max_off = std::max(0, total - page_size);
        if (offset < 0) offset = 0;
        if (offset > max_off) offset = max_off;
    }

    bool UpdateWindowLabel(int total, int shown, std::string &out_label)
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "Showing %d-%d of %d",
                      total ? (offset + 1) : 0,
                      offset + shown, total);
        out_label = buf;
        bool need_layout = false;
        need_layout |= VirtualListSlot::SetTextFast(win_lbl, win_cache, win_base, out_label, false);
        need_layout |= VirtualListSlot::SetTextFast(win_lbl2, win_cache2, win_base2, out_label, false);
        return need_layout;
    }
};

} // namespace fntech2::ui
