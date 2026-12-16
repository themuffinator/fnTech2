// SPDX-License-Identifier: GPL-2.0-or-later
// Shared by the C prompt and the standalone C++ console model.
#pragma once

#include <stdbool.h>
#include <string.h>

#define MAX_FIELD_TEXT 256

typedef struct {
    int cmd_start, cmd_end;
    int first_start, first_end; // first argument (e.g. the variable in "set name value")
    int arg_index;
    int token_start, token_end; // replacement range, including any quotes
    int partial_start, partial_end; // search range, excluding quotes and text past the caret
    bool quoted;
} completion_span_t;

// Returns the first separator or closing quote. Quotes can also separate
// adjacent tokens without intervening spaces, as in Cmd_TokenizeString.
static inline int Completion_TokenEnd(const char *line, int pos)
{
    if (line[pos] == '"') {
        ++pos;
        while (line[pos] && line[pos] != '"')
            ++pos;
    } else {
        while (line[pos] > ' ' && line[pos] != ';' && line[pos] != '"')
            ++pos;
    }
    return pos;
}

// Match Cbuf_Execute and Cmd_TokenizeString without executing macros or
// tokenizing later commands. A caret in whitespace can start a new argument.
static inline completion_span_t Completion_Span(const char *line, int cursor)
{
    completion_span_t span;
    memset(&span, 0, sizeof(span));
    int len = (int)strlen(line);
    if (cursor < 0) cursor = 0;
    if (cursor > len) cursor = len;

    bool quoted = false;
    int pos = 0;
    for (int i = 0; i < cursor; ++i) {
        if (line[i] == '"')
            quoted = !quoted;
        else if (!quoted && line[i] == ';')
            pos = i + 1;
    }
    while (pos < cursor && line[pos] <= ' ')
        ++pos;
    if (pos < cursor && (line[pos] == '/' || line[pos] == '\\'))
        ++pos;
    for (;;) {
        while (pos < cursor && line[pos] <= ' ')
            ++pos;
        span.token_start = pos;
        span.quoted = line[pos] == '"';
        span.partial_start = pos + span.quoted;
        pos = Completion_TokenEnd(line, pos);
        span.partial_end = pos;
        if (span.arg_index == 0) {
            span.cmd_start = span.token_start;
            span.cmd_end = pos;
        } else if (span.arg_index == 1) {
            span.first_start = span.partial_start;
            span.first_end = pos;
        }
        if (span.quoted && line[pos] == '"')
            ++pos;
        span.token_end = pos;
        if (cursor <= pos || pos == span.token_start) {
            if (span.partial_end > cursor)
                span.partial_end = cursor < span.partial_start ? span.partial_start : cursor;
            return span;
        }
        ++span.arg_index;
    }
}

static inline bool Completion_IsDirectory(const char *value)
{
    size_t n = strlen(value);
    return n && value[n - 1] == '/';
}

typedef enum {
    COMPLETION_EXTEND, // keep typing the common prefix
    COMPLETION_CYCLE,  // complete token, no trailing space
    COMPLETION_ACCEPT
} completion_edit_t;

// Build the entire edit before changing the field. Never truncate the tail
// (which may contain other commands) or insert unrepresentable quoted text.
// Returns the new caret, or -1 if the edit cannot fit.
static inline int Completion_Replace(char *out, int max_chars, const char *line,
                                     completion_span_t span, const char *value,
                                     completion_edit_t edit, bool backslash, bool strip_quotes)
{
    if (!*value || strpbrk(value, "\"\r\n") || max_chars <= 0 || max_chars >= MAX_FIELD_TEXT)
        return -1;
    const char *tail = line + span.token_end;
    bool prefix = backslash && line[0] != '/' && line[0] != '\\';
    bool quote = span.quoted || strpbrk(value, ";$") || (!strip_quotes && strpbrk(value, " \t"));
    bool complete = edit != COMPLETION_EXTEND && !Completion_IsDirectory(value);
    bool close = quote && (complete || *tail);
    size_t n = strlen(value);
    size_t size = prefix + span.token_start + quote + n + close + strlen(tail);
    if (size > (size_t)max_chars)
        return -1;

    int pos = 0;
    if (prefix)
        out[pos++] = '\\';
    memcpy(out + pos, line, span.token_start);
    pos += span.token_start;
    if (quote)
        out[pos++] = '"';
    memcpy(out + pos, value, n);
    pos += (int)n;
    if (close)
        out[pos++] = '"';
    if (edit == COMPLETION_ACCEPT && complete && !*tail && pos + 1 < max_chars)
        out[pos++] = ' ';
    memcpy(out + pos, tail, strlen(tail) + 1);
    if (close && !complete)
        --pos; // keep typing inside the quote
    return pos < max_chars ? pos : -1;
}
