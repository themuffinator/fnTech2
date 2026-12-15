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
 * Pure, engine-free retained console presentation math, smooth scrolling,
 * colored-run splitting, proportional caret hit-testing, and fuzzy/prefix
 * command completion ranking with match-highlight spans & inline ghost text.
 */

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace fntech2::ui {

constexpr int kConMaxRows = 44;
constexpr int kConMaxSegments = 4;
constexpr int kConMaxNotifyRows = 4;
constexpr int kConMaxCompletionRows = 8;

constexpr float kConCanvasHeightDp = 720.0f;
constexpr float kConMinPanelDp = 112.0f;
constexpr float kConRowHeightDp = 16.0f;
constexpr float kConCompletionRowHeightDp = 22.0f;
constexpr float kConCompletionPadDp = 6.0f;
constexpr float kConCompletionFooterHeightDp = 24.0f;

/* Splits per-character RGB colors into at most max_runs contiguous runs.
 * Trailing characters past max_runs stay inside the last run so text is
 * never truncated. */
inline int ConSplitColorRuns(const uint32_t *cell_rgb, int count, int max_runs,
                             int *out_starts, uint32_t *out_rgb)
{
    if (!cell_rgb || count <= 0 || max_runs <= 0 || !out_starts || !out_rgb) {
        return 0;
    }
    int runs = 0;
    for (int i = 0; i < count; ++i) {
        if (runs > 0 && cell_rgb[i] == out_rgb[runs - 1]) {
            continue;
        }
        if (runs == max_runs) {
            break;
        }
        out_starts[runs] = i;
        out_rgb[runs] = cell_rgb[i];
        ++runs;
    }
    return runs;
}

/* Finds the nearest caret index to x given ascending caret offsets [0..count-1].
 * Midpoints break toward the later caret. Beyond the last caret, extends by
 * fallback_advance up to max_col. */
inline int ConNearestCaret(const float *carets, int count, float x,
                           float fallback_advance, int max_col)
{
    if (!carets || count <= 0) {
        return 0;
    }
    if (max_col < count - 1) {
        max_col = count - 1;
    }
    if (x <= carets[0]) {
        return 0;
    }
    const float last = carets[count - 1];
    if (x >= last) {
        if (!(fallback_advance > 0.0f)) {
            return count - 1;
        }
        int extra = static_cast<int>((x - last) / fallback_advance + 0.5f);
        int col = (count - 1) + extra;
        return col < max_col ? col : max_col;
    }
    for (int i = 1; i < count; ++i) {
        if (x < carets[i]) {
            float mid = 0.5f * (carets[i - 1] + carets[i]);
            return (x < mid) ? (i - 1) : i;
        }
    }
    return count - 1;
}

inline float ConCaretOffset(const float *carets, int count, int col, float fallback_advance)
{
    if (!carets || count <= 0 || col <= 0) {
        return 0.0f;
    }
    if (col < count) {
        return carets[col];
    }
    return carets[count - 1] + static_cast<float>(col - (count - 1)) * fallback_advance;
}

/* Computes the pull-down panel height in dp on the 720 dp reference canvas.
 * Stops short of limit_dp (e.g., top of docked OSK) when limit_dp > 0. */
inline float ConComputePanelHeightDp(float open_fraction, float limit_dp)
{
    float h = open_fraction * kConCanvasHeightDp;
    if (limit_dp > 0.0f && h > limit_dp) {
        h = limit_dp;
    }
    if (h < kConMinPanelDp) {
        h = kConMinPanelDp;
    }
    if (h > kConCanvasHeightDp) {
        h = kConCanvasHeightDp;
    }
    return h;
}

/* Computes smooth scroll position advancing toward target_line with a floor speed
 * (min_lines_per_sec) plus proportional catch-up so long jumps never drag on. */
inline float ConAdvanceSmoothScroll(float current_line, float target_line,
                                    float dt_sec, float min_lines_per_sec)
{
    if (!(dt_sec > 0.0f)) {
        return current_line;
    }
    float diff = target_line - current_line;
    float adiff = std::fabs(diff);
    if (adiff < 0.005f) {
        return target_line;
    }
    float min_speed = std::clamp(min_lines_per_sec, 1.0f, 96.0f);
    float speed = std::max(min_speed, adiff * 14.0f);
    float step = speed * dt_sec;
    if (step >= adiff) {
        return target_line;
    }
    return current_line + (diff > 0.0f ? step : -step);
}

inline int ConVisibleLogSlots(float log_height_dp, float row_height_dp,
                              float scroll_frac_rows, int max_slots)
{
    if (!(row_height_dp > 0.0f) || max_slots <= 0) {
        return 0;
    }
    int n = static_cast<int>(std::floor((log_height_dp + scroll_frac_rows * row_height_dp) / row_height_dp));
    return std::clamp(n, 0, max_slots);
}

inline int ConLogSlotFromY(float log_bottom, float row_height, float scroll_frac_rows,
                           float y, int min_slot, int max_slot)
{
    if (max_slot < min_slot) max_slot = min_slot;
    if (!(row_height > 0.0f)) return min_slot;
    float foot = log_bottom + scroll_frac_rows * row_height;
    int slot = static_cast<int>(std::floor((foot - y) / row_height));
    return std::clamp(slot, min_slot, max_slot);
}

inline void ConComputeThumbPercent(int visible, int total, float scroll_frac,
                                   float min_percent, float &out_top_pct, float &out_size_pct)
{
    if (total <= 0 || visible >= total) {
        out_top_pct = 0.0f;
        out_size_pct = 100.0f;
        return;
    }
    float sz = (visible > 0)
        ? (100.0f * static_cast<float>(visible) / static_cast<float>(total))
        : min_percent;
    sz = std::clamp(sz, min_percent, 100.0f);
    float pos = std::clamp(scroll_frac, 0.0f, 1.0f);
    out_size_pct = sz;
    out_top_pct = (100.0f - sz) * pos;
}

inline float ConCompletionCardHeightDp(int visible_rows, bool has_footer)
{
    if (visible_rows <= 0) {
        return 0.0f;
    }
    return static_cast<float>(visible_rows) * kConCompletionRowHeightDp +
           2.0f * kConCompletionPadDp +
           (has_footer ? kConCompletionFooterHeightDp : 0.0f);
}

/* Determines how many completion rows fit inside avail_height_dp and whether
 * the metadata footer fits without clipping at reduced console heights. */
inline int ConClampCompletionRows(float avail_height_dp, bool want_footer,
                                  int max_rows, bool &out_show_footer)
{
    out_show_footer = false;
    if (max_rows <= 0) {
        return 0;
    }
    const float base_pad = 2.0f * kConCompletionPadDp;
    if (want_footer) {
        float space_with_footer = avail_height_dp - base_pad - kConCompletionFooterHeightDp;
        if (space_with_footer >= kConCompletionRowHeightDp) {
            out_show_footer = true;
            int fit = static_cast<int>(space_with_footer / kConCompletionRowHeightDp);
            return std::clamp(fit, 1, max_rows);
        }
    }
    float space_no_footer = avail_height_dp - base_pad;
    if (space_no_footer < kConCompletionRowHeightDp) {
        return 0;
    }
    int fit = static_cast<int>(space_no_footer / kConCompletionRowHeightDp);
    return std::clamp(fit, 1, max_rows);
}

/* ============================================================================
 * Command-line completion segmentation, prefix/fuzzy/wildcard ranking,
 * match highlight masks, LCP, and inline ghost text.
 * ============================================================================ */

struct ConSegmentInfo {
    int cmd_start = 0;       /* Start of active command segment (after leading / or ;) */
    int token_start = 0;     /* Start of active token inside full edit line */
    int token_end = 0;       /* End of active token inside full edit line */
    int arg_index = 0;       /* 0 = command/cvar/alias name, >= 1 = argument index */
    bool in_quotes = false;
    std::string command_name; /* Token 0 (when arg_index >= 1) */
    std::string partial;      /* Typed prefix of active token (up to caret) */
};

inline unsigned char ConLowerChar(unsigned char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<unsigned char>(c + ('a' - 'A')) : c;
}

inline ConSegmentInfo ConAnalyzeEditLine(const std::string &line, int cursor_pos)
{
    ConSegmentInfo info;
    const int len = static_cast<int>(line.size());
    cursor_pos = std::clamp(cursor_pos, 0, len);

    /* Find the last unquoted ';' before cursor_pos */
    int seg_start = 0;
    bool q = false;
    for (int i = 0; i < cursor_pos; ++i) {
        if (line[i] == '"') {
            q = !q;
        } else if (!q && line[i] == ';') {
            seg_start = i + 1;
        }
    }
    while (seg_start < len && (line[seg_start] == ' ' || line[seg_start] == '\t')) {
        ++seg_start;
    }
    if (seg_start < len && (line[seg_start] == '/' || line[seg_start] == '\\')) {
        ++seg_start;
    }
    info.cmd_start = seg_start;

    /* Find end of current command segment (next unquoted ';') */
    int seg_end = len;
    q = false;
    for (int i = seg_start; i < len; ++i) {
        if (line[i] == '"') {
            q = !q;
        } else if (!q && line[i] == ';') {
            seg_end = i;
            break;
        }
    }

    /* Tokenize segment tracking each token's span */
    struct TokSpan { int start; int end; int text_start; int text_end; bool quoted; };
    std::vector<TokSpan> toks;
    int i = seg_start;
    while (i < seg_end) {
        while (i < seg_end && (line[i] == ' ' || line[i] == '\t')) ++i;
        if (i >= seg_end) break;
        TokSpan t{};
        t.start = i;
        if (line[i] == '"') {
            t.quoted = true;
            ++i;
            t.text_start = i;
            while (i < seg_end && line[i] != '"') ++i;
            t.text_end = i;
            if (i < seg_end && line[i] == '"') ++i;
            t.end = i;
        } else {
            t.quoted = false;
            t.text_start = i;
            while (i < seg_end && line[i] != ' ' && line[i] != '\t') ++i;
            t.text_end = i;
            t.end = i;
        }
        toks.push_back(t);
    }

    if (!toks.empty()) {
        info.command_name = line.substr(toks[0].text_start,
                                        static_cast<size_t>(toks[0].text_end - toks[0].text_start));
    }

    /* Determine which token contains cursor_pos (or if starting a new trailing token) */
    for (size_t idx = 0; idx < toks.size(); ++idx) {
        const TokSpan &t = toks[idx];
        if (cursor_pos >= t.start && cursor_pos <= t.end) {
            info.arg_index = static_cast<int>(idx);
            info.token_start = t.start;
            info.token_end = t.end;
            info.in_quotes = t.quoted;
            int p_end = std::clamp(cursor_pos, t.text_start, t.text_end);
            info.partial = line.substr(t.text_start, static_cast<size_t>(p_end - t.text_start));
            return info;
        }
        if (cursor_pos < t.start) {
            info.arg_index = static_cast<int>(idx);
            info.token_start = cursor_pos;
            info.token_end = cursor_pos;
            info.partial.clear();
            return info;
        }
    }

    info.arg_index = static_cast<int>(toks.size());
    info.token_start = cursor_pos;
    info.token_end = cursor_pos;
    info.partial.clear();
    return info;
}

enum class ConCandidateKind : int {
    Command = 0,
    Cvar = 1,
    Alias = 2,
    Arg = 3
};

struct ConCompletionItem {
    std::string text;
    std::string value;       /* CVar value, "<redacted>", or "*" for active arg value */
    std::string def_value;   /* CVar default value */
    std::string flags_str;   /* e.g. "ARCHIVE | LATCH" */
    std::string description;
    ConCandidateKind kind = ConCandidateKind::Command;
    bool value_modified = false;
    bool is_fuzzy = false;
    int score = 0;           /* Lower is better */
    std::vector<uint8_t> match_mask; /* 1 for characters matching the query */
};

/* Evaluates prefix, wildcard (* / ?), substring, or subsequence fuzzy match.
 * Returns true if candidate matches needle, filling score, is_fuzzy, and mask. */
inline bool ConScoreCompletionCandidate(const std::string &candidate,
                                        const std::string &needle,
                                        int &out_score,
                                        bool &out_fuzzy,
                                        std::vector<uint8_t> &out_mask)
{
    out_mask.assign(candidate.size(), 0u);
    if (needle.empty()) {
        out_score = 0;
        out_fuzzy = false;
        return true;
    }

    const size_t clen = candidate.size();
    const size_t nlen = needle.size();

    /* Check wildcard mode (* or ?) */
    bool has_wild = (needle.find('*') != std::string::npos || needle.find('?') != std::string::npos);
    if (has_wild) {
        size_t ci = 0, ni = 0, star_ni = std::string::npos, star_ci = 0;
        while (ci < clen) {
            if (ni < nlen && (needle[ni] == '?' ||
                              ConLowerChar(static_cast<unsigned char>(candidate[ci])) ==
                              ConLowerChar(static_cast<unsigned char>(needle[ni])))) {
                if (needle[ni] != '?') out_mask[ci] = 1u;
                ++ci;
                ++ni;
            } else if (ni < nlen && needle[ni] == '*') {
                star_ni = ni++;
                star_ci = ci;
            } else if (star_ni != std::string::npos) {
                ni = star_ni + 1;
                ci = ++star_ci;
            } else {
                return false;
            }
        }
        while (ni < nlen && needle[ni] == '*') ++ni;
        if (ni != nlen) return false;
        out_fuzzy = true;
        out_score = 200 + static_cast<int>(clen);
        return true;
    }

    /* 1. Prefix match (best tier) */
    if (clen >= nlen) {
        bool prefix = true;
        for (size_t i = 0; i < nlen; ++i) {
            if (ConLowerChar(static_cast<unsigned char>(candidate[i])) !=
                ConLowerChar(static_cast<unsigned char>(needle[i]))) {
                prefix = false;
                break;
            }
        }
        if (prefix) {
            for (size_t i = 0; i < nlen; ++i) out_mask[i] = 1u;
            out_fuzzy = false;
            out_score = (clen == nlen) ? 0 : (10 + static_cast<int>(clen - nlen));
            return true;
        }
    }

    /* 2. Contiguous substring match (word-boundary preferred) */
    if (clen >= nlen) {
        size_t best_pos = std::string::npos;
        bool best_boundary = false;
        for (size_t pos = 1; pos + nlen <= clen; ++pos) {
            bool ok = true;
            for (size_t j = 0; j < nlen; ++j) {
                if (ConLowerChar(static_cast<unsigned char>(candidate[pos + j])) !=
                    ConLowerChar(static_cast<unsigned char>(needle[j]))) {
                    ok = false;
                    break;
                }
            }
            if (ok) {
                char prev = candidate[pos - 1];
                bool boundary = (prev == '_' || prev == '-' || prev == '/' || prev == '.' ||
                                 (prev >= 'a' && prev <= 'z' && candidate[pos] >= 'A' && candidate[pos] <= 'Z'));
                if (best_pos == std::string::npos || (boundary && !best_boundary)) {
                    best_pos = pos;
                    best_boundary = boundary;
                    if (boundary) break;
                }
            }
        }
        if (best_pos != std::string::npos) {
            for (size_t j = 0; j < nlen; ++j) out_mask[best_pos + j] = 1u;
            out_fuzzy = true;
            out_score = (best_boundary ? 100 : 150) + static_cast<int>(best_pos) * 2 + static_cast<int>(clen);
            return true;
        }
    }

    /* 3. Ordered subsequence fuzzy match (acronym / CamelCase / underscore aware) */
    size_t ni = 0;
    int penalty = 0;
    size_t prev_match = std::string::npos;
    for (size_t ci = 0; ci < clen && ni < nlen; ++ci) {
        if (ConLowerChar(static_cast<unsigned char>(candidate[ci])) ==
            ConLowerChar(static_cast<unsigned char>(needle[ni]))) {
            out_mask[ci] = 1u;
            if (prev_match != std::string::npos) {
                penalty += static_cast<int>(ci - prev_match - 1) * 3;
            } else {
                penalty += static_cast<int>(ci) * 2;
            }
            if (ci == 0 || candidate[ci - 1] == '_' || candidate[ci - 1] == '-' ||
                candidate[ci - 1] == '/' ||
                (candidate[ci - 1] >= 'a' && candidate[ci - 1] <= 'z' &&
                 candidate[ci] >= 'A' && candidate[ci] <= 'Z')) {
                penalty = std::max(0, penalty - 4);
            }
            prev_match = ci;
            ++ni;
        }
    }
    if (ni != nlen) {
        return false;
    }
    out_fuzzy = true;
    out_score = 300 + penalty + static_cast<int>(clen);
    return true;
}

inline void ConSortCompletionItems(std::vector<ConCompletionItem> &items)
{
    std::sort(items.begin(), items.end(), [](const ConCompletionItem &a, const ConCompletionItem &b) {
        if (a.is_fuzzy != b.is_fuzzy) return !a.is_fuzzy;
        if (a.score != b.score) return a.score < b.score;
        /* Case-insensitive alphabetical tie-breaker */
        size_t n = std::min(a.text.size(), b.text.size());
        for (size_t i = 0; i < n; ++i) {
            unsigned char ca = ConLowerChar(static_cast<unsigned char>(a.text[i]));
            unsigned char cb = ConLowerChar(static_cast<unsigned char>(b.text[i]));
            if (ca != cb) return ca < cb;
        }
        return a.text.size() < b.text.size();
    });
}

/* Computes longest common prefix among prefix matches (empty if none or fuzzy-only). */
inline std::string ConLongestCommonPrefix(const std::vector<ConCompletionItem> &items)
{
    std::string lcp;
    bool have = false;
    for (const auto &it : items) {
        if (it.is_fuzzy) continue;
        if (!have) {
            lcp = it.text;
            have = true;
        } else {
            size_t k = 0;
            size_t lim = std::min(lcp.size(), it.text.size());
            while (k < lim &&
                   ConLowerChar(static_cast<unsigned char>(lcp[k])) ==
                   ConLowerChar(static_cast<unsigned char>(it.text[k]))) {
                ++k;
            }
            lcp.resize(k);
        }
    }
    return lcp;
}

/* Computes the inline ghost-text suffix when the caret sits at end of line and
 * the active candidate starts with the typed partial token. */
inline std::string ConComputeGhostSuffix(const std::string &partial,
                                         const std::string &candidate,
                                         bool caret_at_end)
{
    if (!caret_at_end || partial.empty() || candidate.size() <= partial.size()) {
        return {};
    }
    for (size_t i = 0; i < partial.size(); ++i) {
        if (ConLowerChar(static_cast<unsigned char>(candidate[i])) !=
            ConLowerChar(static_cast<unsigned char>(partial[i]))) {
            return {};
        }
    }
    return candidate.substr(partial.size());
}

} // namespace fntech2::ui
