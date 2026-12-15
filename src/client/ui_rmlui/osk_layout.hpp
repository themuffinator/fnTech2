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

/*
 * Pure, engine-free on-screen keyboard (OSK) layout, Unicode case/UTF-8,
 * layer selection, and 2D controller navigation policy.
 *
 * Designed for controller, touch, and mouse text entry across both the
 * retained in-game console (ASCII Latin + Symbols + Console action row) and
 * retained modern UI text fields (full UTF-8 across 5 script/symbol layers).
 */

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>

namespace fntech2::ui {

constexpr int kOskCols = 11;
constexpr int kOskCharRows = 4;
constexpr int kOskCharKeys = kOskCols * kOskCharRows; /* 44 */

constexpr int kOskFuncRow = 4;
constexpr int kOskConsoleRow = 5;

enum class OskLayer : int {
    Latin = 0,
    WestEuropean = 1,
    CentralEuropean = 2,
    Cyrillic = 3,
    Symbols = 4,
    Count = 5
};

enum class OskFuncKey : int {
    Shift = 0,
    Layer = 1,
    Space = 2,
    Left = 3,
    Right = 4,
    Delete = 5,
    Done = 6,
    Count = 7
};

enum class OskConsoleKey : int {
    Complete = 0,
    Older = 1,
    Newer = 2,
    PageUp = 3,
    PageDown = 4,
    Count = 5
};

enum class OskShowMode : int {
    Never = 0,
    Auto = 1,
    Always = 2
};

/* Reference 720 dp canvas height of the console-docked OSK panel (including
 * header bar, 4 char rows, function row, console row, padding, and bottom gap).
 * Used to keep the pull-down console above the OSK without overlap. */
constexpr float kOskConsolePanelHeightDp = 310.0f;
constexpr float kOskConsoleBottomGapDp = 14.0f;
constexpr float kOskConsolePanelTopDp = 720.0f - kOskConsolePanelHeightDp - kOskConsoleBottomGapDp;

inline bool OskIsValidLayer(int layer)
{
    return layer >= 0 && layer < static_cast<int>(OskLayer::Count);
}

/* Clean-room uppercase transform for scripts represented across the 5 layers. */
inline char32_t OskToUpper(char32_t cp)
{
    if (cp >= U'a' && cp <= U'z') {
        return cp - 0x20u;
    }
    if (cp >= 0x00E0u && cp <= 0x00FEu && cp != 0x00F7u) {
        return cp - 0x20u;
    }
    if (cp == 0x00FFu) {
        return 0x0178u; /* y-diaeresis -> Y-diaeresis */
    }
    if (cp == 0x0131u) {
        return 0x0049u; /* Turkish dotless i -> I */
    }
    if ((cp >= 0x0100u && cp <= 0x0137u) || (cp >= 0x014Au && cp <= 0x0177u)) {
        return (cp & 1u) ? (cp - 1u) : cp;
    }
    if ((cp >= 0x0139u && cp <= 0x0148u) || (cp >= 0x0179u && cp <= 0x017Eu)) {
        return (cp & 1u) ? cp : (cp - 1u);
    }
    if (cp >= 0x0430u && cp <= 0x044Fu) {
        return cp - 0x20u; /* Cyrillic basic lowercase */
    }
    if (cp >= 0x0450u && cp <= 0x045Fu) {
        return cp - 0x50u; /* io, Ukrainian ie/i/yi */
    }
    if (cp == 0x0491u) {
        return 0x0490u; /* Ukrainian ghe with upturn */
    }
    return cp;
}

/* Returns the Unicode scalar value for a character key (0..43), or 0 if invalid. */
inline char32_t OskKeyCodepoint(int layer, int key_index, bool shift)
{
    static const char32_t kLayers[static_cast<int>(OskLayer::Count)][kOskCharKeys + 1] = {
        /* 0: Latin QWERTY + digits */
        U"1234567890-"
        U"qwertyuiop'"
        U"asdfghjkl.@"
        U"zxcvbnm,?!_",

        /* 1: Western European accents (FR/DE/IT/ES/PT) */
        U"\u00E0\u00E1\u00E2\u00E3\u00E4\u00E7\u00E8\u00E9\u00EA\u00EB\u00EC"
        U"\u00ED\u00EE\u00EF\u00F1\u00F2\u00F3\u00F4\u00F5\u00F6\u00F9\u00FA"
        U"\u00FB\u00FC\u0153\u00DF\u00BF\u00A1\u00BA\u00AA\u00AB\u00BB'"
        U"\u2019\u201C\u201D\u201E\u2013\u2026\u00B7-.,?",

        /* 2: Central / Eastern European & Turkish accents (PL/CS/HU/TR) */
        U"\u0105\u0107\u0119\u0142\u0144\u00F3\u015B\u017A\u017C\u00E1\u00E9"
        U"\u00ED\u00FA\u00FD\u010D\u010F\u011B\u0148\u0159\u0161\u0165\u016F"
        U"\u017E\u00F6\u00FC\u0151\u0171\u00E7\u011F\u0131\u015F\u00E2\u00EE"
        U"\u00FB\u201E\u201D\u00AB\u00BB\u2019-.,?!",

        /* 3: Cyrillic (RU/UK) */
        U"\u0439\u0446\u0443\u043A\u0435\u043D\u0433\u0448\u0449\u0437\u0445"
        U"\u0444\u044B\u0432\u0430\u043F\u0440\u043E\u043B\u0434\u0436\u044D"
        U"\u044F\u0447\u0441\u043C\u0438\u0442\u044C\u0431\u044E\u044A\u0451"
        U"\u0456\u0457\u0454\u0491'.,-!?:",

        /* 4: Symbols & console punctuation */
        U"1234567890="
        U"!?.,:;'\"@#&"
        U"+-*/\\_()[]%"
        U"<>{}~^|$`\u00B0\u00A7",
    };

    if (!OskIsValidLayer(layer) || key_index < 0 || key_index >= kOskCharKeys) {
        return 0;
    }
    char32_t cp = kLayers[layer][key_index];
    return shift ? OskToUpper(cp) : cp;
}

inline const char *OskLayerButtonLabel(int layer)
{
    static const char *const kLabels[static_cast<int>(OskLayer::Count)] = {
        "abc",
        "\xC3\xA0\xC3\xA9",       /* ae-acute */
        "\xC4\x85\xC5\x99",       /* a-ogonek r-caron */
        "\xD0\xB0\xD0\xB1\xD0\xB2", /* abv */
        "#+="
    };
    return OskIsValidLayer(layer) ? kLabels[layer] : "";
}

inline const char *OskLayerTitle(int layer)
{
    static const char *const kTitles[static_cast<int>(OskLayer::Count)] = {
        "LATIN",
        "WEST EU",
        "CENTRAL EU",
        "CYRILLIC",
        "SYMBOLS"
    };
    return OskIsValidLayer(layer) ? kTitles[layer] : "LATIN";
}

inline int OskNextLayer(int layer, bool console_mode)
{
    if (console_mode) {
        return (layer == static_cast<int>(OskLayer::Latin))
            ? static_cast<int>(OskLayer::Symbols)
            : static_cast<int>(OskLayer::Latin);
    }
    if (!OskIsValidLayer(layer)) {
        return static_cast<int>(OskLayer::Latin);
    }
    return (layer + 1) % static_cast<int>(OskLayer::Count);
}

inline int OskInitialLayer(const char *language, bool numeric_field)
{
    if (numeric_field) {
        return static_cast<int>(OskLayer::Symbols);
    }
    if (language) {
        std::string lower;
        for (const char *p = language; *p; ++p) {
            unsigned char c = static_cast<unsigned char>(*p);
            lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c));
        }
        if (lower == "russian" || lower == "ru" || lower == "ukrainian" || lower == "uk") {
            return static_cast<int>(OskLayer::Cyrillic);
        }
    }
    return static_cast<int>(OskLayer::Latin);
}

inline bool OskLayerReaches(char32_t cp)
{
    for (int layer = 0; layer < static_cast<int>(OskLayer::Count); ++layer) {
        for (int idx = 0; idx < kOskCharKeys; ++idx) {
            if (OskKeyCodepoint(layer, idx, false) == cp ||
                OskKeyCodepoint(layer, idx, true) == cp) {
                return true;
            }
        }
    }
    return false;
}

inline std::string OskEncodeUtf8(char32_t cp)
{
    std::string out;
    if (cp == 0 || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) {
        return out;
    }
    if (cp < 0x80u) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800u) {
        out.push_back(static_cast<char>(0xC0u | (cp >> 6)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else if (cp < 0x10000u) {
        out.push_back(static_cast<char>(0xE0u | (cp >> 12)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    } else {
        out.push_back(static_cast<char>(0xF0u | (cp >> 18)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
        out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
    }
    return out;
}

/* Evaluates whether the OSK should be visible given mode, console override,
 * last-input-device type, and platform native OSK availability. */
inline bool OskShouldAutoShow(int mode, bool last_input_controller_or_touch,
                              bool platform_has_screen_keyboard)
{
    if (mode <= 0) {
        return false;
    }
    if (mode >= 2) {
        return true;
    }
    return last_input_controller_or_touch && !platform_has_screen_keyboard;
}

/* Evaluates console OSK visibility combining explicit edit-line toggle button
 * override (-1 force hide, 0 automatic, +1 force show) with auto policy. */
inline bool OskShouldShowForConsole(int mode, int console_pref,
                                    bool last_input_controller_or_touch,
                                    bool platform_has_screen_keyboard)
{
    if (console_pref > 0) {
        return true;
    }
    if (console_pref < 0) {
        return false;
    }
    return OskShouldAutoShow(mode, last_input_controller_or_touch, platform_has_screen_keyboard);
}

/* Controller grid focus state with geometric vertical alignment across the
 * 11-column character grid, 7-item function row, and optional 5-item console row. */
struct OskFocusCursor {
    int row = 2; /* Center key ('g' on Latin) on fresh open */
    int col = 5;

    static int ColumnsInRow(int r, bool console_mode)
    {
        if (r >= 0 && r < kOskCharRows) return kOskCols;
        if (r == kOskFuncRow) return static_cast<int>(OskFuncKey::Count);
        if (r == kOskConsoleRow && console_mode) return static_cast<int>(OskConsoleKey::Count);
        return kOskCols;
    }

    static int RowCount(bool console_mode)
    {
        return console_mode ? (kOskConsoleRow + 1) : (kOskFuncRow + 1);
    }

    /* Normalized horizontal center [0..1] for each slot so vertical moves feel
     * spatially intuitive between uneven row widths (including wide Space key). */
    static float SlotCenterX(int r, int c, bool console_mode)
    {
        if (r == kOskFuncRow) {
            static const float kFuncCenters[7] = {
                0.07f, 0.19f, 0.43f, 0.64f, 0.72f, 0.82f, 0.94f
            };
            int idx = std::clamp(c, 0, 6);
            return kFuncCenters[idx];
        }
        int cols = ColumnsInRow(r, console_mode);
        if (cols <= 1) return 0.5f;
        return (static_cast<float>(std::clamp(c, 0, cols - 1)) + 0.5f) / static_cast<float>(cols);
    }

    static int NearestColForX(int r, float norm_x, bool console_mode)
    {
        int cols = ColumnsInRow(r, console_mode);
        int best_c = 0;
        float best_d = 10.0f;
        for (int c = 0; c < cols; ++c) {
            float d = std::abs(SlotCenterX(r, c, console_mode) - norm_x);
            if (d < best_d) {
                best_d = d;
                best_c = c;
            }
        }
        return best_c;
    }

    void Reset()
    {
        row = 2;
        col = 5;
    }

    void Clamp(bool console_mode)
    {
        int rows = RowCount(console_mode);
        if (row < 0) row = 0;
        if (row >= rows) row = rows - 1;
        int cols = ColumnsInRow(row, console_mode);
        if (col < 0) col = 0;
        if (col >= cols) col = cols - 1;
    }

    void Move(int drow, int dcol, bool console_mode)
    {
        Clamp(console_mode);
        const int rows = RowCount(console_mode);
        if (drow != 0) {
            float norm_x = SlotCenterX(row, col, console_mode);
            row = (row + drow % rows + rows) % rows;
            col = NearestColForX(row, norm_x, console_mode);
        }
        if (dcol != 0) {
            int cols = ColumnsInRow(row, console_mode);
            col = (col + dcol % cols + cols) % cols;
        }
    }

    int CharKeyIndex() const
    {
        if (row >= 0 && row < kOskCharRows && col >= 0 && col < kOskCols) {
            return row * kOskCols + col;
        }
        return -1;
    }

    std::string FocusId(bool console_mode) const
    {
        if (row >= 0 && row < kOskCharRows) {
            return "osk-key-" + std::to_string(row * kOskCols + col);
        }
        if (row == kOskFuncRow) {
            static const char *const kIds[7] = {
                "osk-shift", "osk-layer", "osk-space", "osk-left",
                "osk-right", "osk-delete", "osk-done"
            };
            return kIds[std::clamp(col, 0, 6)];
        }
        if (row == kOskConsoleRow && console_mode) {
            static const char *const kIds[5] = {
                "osk-complete", "osk-older", "osk-newer", "osk-pgup", "osk-pgdn"
            };
            return kIds[std::clamp(col, 0, 4)];
        }
        return "";
    }
};

} // namespace fntech2::ui
