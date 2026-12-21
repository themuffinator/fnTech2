/*
Copyright (C) 2003-2006 Andrey Nazarov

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

//
// prompt.c
//

#include "shared/shared.h"
#include "common/common.h"
#include "common/cvar.h"
#include "common/field.h"
#include "common/files.h"
#include "common/prompt.h"
#include "common/console_privacy.h"

static cvar_t   *com_completion_mode;
static cvar_t   *com_completion_treshold;

static void Prompt_ShowMatches(const commandPrompt_t *prompt, char **matches, int count)
{
    int numCols = 7, numLines;
    int i, j, k;
    size_t maxlen, len, total;
    size_t colwidths[6];

    // determine number of columns needed
    do {
        numCols--;
        numLines = (count + numCols - 1) / numCols;
        total = 0;
        for (i = 0; i < numCols; i++) {
            maxlen = 0;
            k = min((i + 1) * numLines, count);
            for (j = i * numLines; j < k; j++) {
                len = strlen(matches[j]);
                maxlen = max(maxlen, len);
            }
            maxlen += 2; // account for intercolumn spaces
            maxlen = min(maxlen, prompt->widthInChars);
            colwidths[i] = maxlen;
            total += maxlen;
        }
        if (total < prompt->widthInChars) {
            break; // this number of columns does fit
        }
    } while (numCols > 1);

    for (i = 0; i < numLines; i++) {
        for (j = 0; j < numCols; j++) {
            k = j * numLines + i;
            if (k >= count) {
                break;
            }
            prompt->printf("%*s", -(int)colwidths[j], matches[k]);
        }
        prompt->printf("\n");
    }
}

static void Prompt_ShowIndividualMatches(const commandPrompt_t *prompt, char **matches,
                                         int numCommands, int numAliases, int numCvars)
{
    if (numCommands) {
        qsort(matches, numCommands, sizeof(matches[0]), SortStrcmp);

        prompt->printf("\n%i possible command%s:\n",
                       numCommands, numCommands != 1 ? "s" : "");

        Prompt_ShowMatches(prompt, matches, numCommands);
        matches += numCommands;
    }

    if (numCvars) {
        qsort(matches, numCvars, sizeof(matches[0]), SortStrcmp);

        prompt->printf("\n%i possible variable%s:\n",
                       numCvars, numCvars != 1 ? "s" : "");

        Prompt_ShowMatches(prompt, matches, numCvars);
        matches += numCvars;
    }

    if (numAliases) {
        qsort(matches, numAliases, sizeof(matches[0]), SortStrcmp);

        prompt->printf("\n%i possible alias%s:\n",
                       numAliases, numAliases != 1 ? "es" : "");

        Prompt_ShowMatches(prompt, matches, numAliases);
        matches += numAliases;
    }
}

static bool find_dup(genctx_t *ctx, const char *s)
{
    int i, r;

    for (i = 0; i < ctx->count; i++) {
        if (ctx->ignorecase)
            r = Q_strcasecmp(ctx->matches[i], s);
        else
            r = strcmp(ctx->matches[i], s);

        if (!r)
            return true;
    }

    return false;
}

void Prompt_AddMatch(genctx_t *ctx, const char *s)
{
    int r;

    if (!*s || strpbrk(s, "\"\r\n"))
        return;
    if (ctx->count >= ctx->size)
        return;

    if (ctx->ignorecase)
        r = Q_strncasecmp(ctx->partial, s, ctx->length);
    else
        r = strncmp(ctx->partial, s, ctx->length);

    if (r)
        return;

    if (ctx->ignoredups && find_dup(ctx, s))
        return;

    if (ctx->count == 0) {
        ctx->matches = Z_Realloc(ctx->matches, MIN_MATCHES * sizeof(char *));
    } else if (ctx->count >= MIN_MATCHES && (ctx->count & (ctx->count - 1)) == 0) {
        ctx->matches = Z_Realloc(ctx->matches, (size_t)ctx->count * 2u * sizeof(char *));
    }
    ctx->matches[ctx->count++] = Z_CopyString(s);
}

void Prompt_GenerateArguments(genctx_t *ctx, const char *line, completion_span_t span, bool all)
{
    // The popup may be drawn in the middle of another command. Never replace
    // that command's argv, option parser, or raw string to query a generator.
    char data[MAX_FIELD_TEXT];
    const char *argv[MAX_FIELD_TEXT];
    if (!span.arg_index || strlen(line) >= MAX_FIELD_TEXT || Console_PrivateOffset(line) >= 0)
        return;

    int pos = span.cmd_start;
    char *out = data;
    for (int i = 0; i < span.arg_index; ++i) {
        while (pos < span.token_start && line[pos] <= ' ')
            ++pos;
        bool quoted = line[pos] == '"';
        int end = Completion_TokenEnd(line, pos);
        int start = pos + quoted;
        argv[i] = out;
        memcpy(out, line + start, end - start);
        out += end - start;
        *out++ = 0;
        pos = end + quoted;
    }
    int n = span.partial_end - span.partial_start;
    memcpy(out, line + span.partial_start, n);
    out[n] = 0;
    ctx->argv = argv;
    ctx->partial = out;
    // Even in enumeration mode the option generator needs the leading '-'.
    ctx->length = all ? 0 : n;
    ctx->argnum = span.arg_index;
    Com_Generic_c(ctx, ctx->argnum);
    ctx->argv = NULL;
    ctx->partial = NULL;
}

typedef struct prompt_cycle_s {
    completion_span_t span;
    char **matches;
    int count, index;
    bool strip_quotes;
    char line[MAX_FIELD_TEXT];
    size_t cursor;
} prompt_cycle_t;

static int Prompt_CompareMatches(const void *a, const void *b)
{
    int folded = SortStricmp(a, b);
    return folded ? folded : SortStrcmp(a, b);
}

static void Prompt_FreeMatches(char **matches, int count)
{
    for (int i = 0; i < count; ++i)
        Z_Free(matches[i]);
    Z_Free(matches);
}

void Prompt_ClearCompletion(commandPrompt_t *prompt)
{
    prompt->tooMany = false;
    if (prompt->cycle) {
        Prompt_FreeMatches(prompt->cycle->matches, prompt->cycle->count);
        Z_Freep(&prompt->cycle);
    }
}

static bool Prompt_Replace(inputField_t *field, completion_span_t span, const char *value,
                           completion_edit_t edit, bool backslash, bool strip_quotes)
{
    char next[MAX_FIELD_TEXT];
    int pos = Completion_Replace(next, (int)field->maxChars, field->text, span,
                                 value, edit, backslash, strip_quotes);
    if (pos < 0)
        return false;
    IF_Replace(field, next);
    field->cursorPos = pos;
    return true;
}

static void Prompt_Cycle(commandPrompt_t *prompt, bool reverse)
{
    prompt_cycle_t *cycle = prompt->cycle;
    inputField_t *field = &prompt->inputLine;
    int tail = (int)strlen(field->text) - cycle->span.token_end;

    // Skip an already completed first/last match and choices too large to fit.
    for (int i = 0; i < cycle->count; ++i) {
        int next = cycle->index + (reverse ? -1 : 1);
        cycle->index = next < 0 ? cycle->count - 1 : next % cycle->count;
        if (!Prompt_Replace(field, cycle->span, cycle->matches[cycle->index],
                            COMPLETION_CYCLE, false, cycle->strip_quotes))
            continue;
        cycle->span.token_end = (int)strlen(field->text) - tail;
        if (strcmp(field->text, cycle->line))
            break;
    }
    Q_strlcpy(cycle->line, field->text, sizeof(cycle->line));
    cycle->cursor = field->cursorPos;
}

void Prompt_CompleteCommand(commandPrompt_t *prompt, bool backslash, bool reverse)
{
    inputField_t *field = &prompt->inputLine;
    genctx_t ctx = { 0 };
    int numCommands = 0, numCvars = 0, numAliases = 0;
    if (!field->maxChars || Console_PrivateOffset(field->text) >= 0) {
        Prompt_ClearCompletion(prompt);
        return;
    }

    if (prompt->cycle) {
        if (field->cursorPos == prompt->cycle->cursor && !strcmp(field->text, prompt->cycle->line)) {
            Prompt_Cycle(prompt, reverse);
            return;
        }
        Prompt_ClearCompletion(prompt);
    }

    completion_span_t span = Completion_Span(field->text, (int)field->cursorPos);
    ctx.size = MAX_MATCHES;
    ctx.ignorecase = true;
    if (span.arg_index) {
        Prompt_GenerateArguments(&ctx, field->text, span, false);
    } else {
        ctx.partial = field->text + span.partial_start;
        ctx.length = span.partial_end - span.partial_start;
        Cmd_Command_g(&ctx);
        numCommands = ctx.count;
        Cvar_Variable_g(&ctx);
        numCvars = ctx.count - numCommands;
        Cmd_Alias_g(&ctx);
        numAliases = ctx.count - numCommands - numCvars;
    }

    if (ctx.count > Cvar_ClampInteger(com_completion_treshold, 1, MAX_MATCHES) && !prompt->tooMany) {
        prompt->printf("Press TAB again to display all %d possibilities.\n", ctx.count);
        prompt->tooMany = true;
        Prompt_FreeMatches(ctx.matches, ctx.count);
        return;
    }
    prompt->tooMany = false;
    if (!ctx.count)
        return;

    if (ctx.count > 1) {
        // Keep type ordering for the optional grouped listing only.
        if (!span.arg_index && com_completion_mode->integer >= 2)
            Prompt_ShowIndividualMatches(prompt, ctx.matches, numCommands, numAliases, numCvars);
        qsort(ctx.matches, ctx.count, sizeof(*ctx.matches), Prompt_CompareMatches);
        int n = 1;
        for (int i = 1; i < ctx.count; ++i) {
            if (!strcmp(ctx.matches[n - 1], ctx.matches[i]))
                Z_Free(ctx.matches[i]);
            else
                ctx.matches[n++] = ctx.matches[i];
        }
        ctx.count = n;
    }
    if (ctx.count == 1) {
        Prompt_Replace(field, span, ctx.matches[0], COMPLETION_ACCEPT, backslash, ctx.stripquotes);
        Prompt_FreeMatches(ctx.matches, ctx.count);
        return;
    }

    const char *first = ctx.matches[0], *last = ctx.matches[ctx.count - 1];
    char common[MAX_FIELD_TEXT];
    int n = 0;
    while (n < MAX_FIELD_TEXT - 1 && first[n] && Q_tolower(first[n]) == Q_tolower(last[n]))
        ++n;
    memcpy(common, first, n);
    common[n] = 0;

    if (span.arg_index || com_completion_mode->integer < 2) {
        prompt->printf("]%.*s\n", span.partial_end - span.cmd_start, field->text + span.cmd_start);
        if (!span.arg_index && com_completion_mode->integer == 0) {
            for (int i = 0; i < ctx.count; ++i)
                prompt->printf("%s\n", ctx.matches[i]);
        } else {
            Prompt_ShowMatches(prompt, ctx.matches, ctx.count);
        }
    }

    // Keep the sorted list until an edit or submission. The cursor can be
    // inside a quoted token or ahead of other commands on the same line.
    prompt_cycle_t *cycle = prompt->cycle = Z_Malloc(sizeof(*cycle));
    cycle->matches = ctx.matches;
    cycle->count = ctx.count;
    cycle->index = -1;
    cycle->strip_quotes = ctx.stripquotes;
    cycle->span = span;
    int tail = (int)strlen(field->text) - span.token_end;
    bool prefix = backslash && field->text[0] != '/' && field->text[0] != '\\';
    if (*common && Prompt_Replace(field, span, common, COMPLETION_EXTEND, backslash, ctx.stripquotes)) {
        cycle->span.token_start += prefix;
        cycle->span.token_end = (int)strlen(field->text) - tail;
    } else if (prefix && strlen(field->text) + 1 < field->maxChars) {
        memmove(field->text + 1, field->text, strlen(field->text) + 1);
        field->text[0] = '\\';
        ++field->cursorPos;
        ++cycle->span.token_start;
        ++cycle->span.token_end;
    }
    Q_strlcpy(cycle->line, field->text, sizeof(cycle->line));
    cycle->cursor = field->cursorPos;
    if (reverse)
        Prompt_Cycle(prompt, true);
}

void Prompt_CompleteHistory(commandPrompt_t *prompt, bool forward)
{
    const char *s, *m = NULL;
    unsigned i, j;

    Prompt_ClearCompletion(prompt);
    if (!prompt->search) {
        s = prompt->inputLine.text;
        if (Console_PrivateOffset(s) >= 0)
            return;
        if (*s == '/' || *s == '\\') {
            s++;
        }
        if (!*s) {
            return;
        }
        prompt->search = Z_CopyString(s);
    }

    if (forward) {
        j = prompt->inputLineNum;
        if (prompt->historyLineNum == j) {
            return;
        }
        for (i = prompt->historyLineNum + 1; i != j; i++) {
            s = prompt->history[i & HISTORY_MASK];
            if (s && strstr(s, prompt->search) && Console_PrivateOffset(s) < 0) {
                if (strcmp(s, prompt->inputLine.text)) {
                    m = s;
                    break;
                }
            }
        }
    } else {
        j = prompt->inputLineNum - HISTORY_SIZE;
        if (prompt->historyLineNum == j) {
            return;
        }
        for (i = prompt->historyLineNum - 1; i != j; i--) {
            s = prompt->history[i & HISTORY_MASK];
            if (s && strstr(s, prompt->search) && Console_PrivateOffset(s) < 0) {
                if (strcmp(s, prompt->inputLine.text)) {
                    m = s;
                    break;
                }
            }
        }
    }

    if (!m) {
        return;
    }

    prompt->historyLineNum = i;
    IF_Replace(&prompt->inputLine, m);
}

void Prompt_ClearState(commandPrompt_t *prompt)
{
    Prompt_ClearCompletion(prompt);
    Z_Freep(&prompt->search);
}

/*
====================
Prompt_Action

User just pressed enter
====================
*/
const char *Prompt_Action(commandPrompt_t *prompt, prompt_submission_t *out)
{
    const char *s = prompt->inputLine.text;
    int i, j;

    Prompt_ClearState(prompt);
    Z_Freep(&prompt->draft);
    prompt->historyLineNum = prompt->inputLineNum;
    if (s[0] == 0 || ((s[0] == '/' || s[0] == '\\') && s[1] == 0)) {
        IF_Clear(&prompt->inputLine);
        return NULL; // empty line
    }

    // Execution must never depend on keeping a copy in the history ring.
    Q_strlcpy(out->text, s, sizeof(out->text));
    out->is_private = Console_PrivateOffset(s) >= 0;
    i = prompt->inputLineNum & HISTORY_MASK;
    j = (prompt->inputLineNum - 1) & HISTORY_MASK;
    if (!out->is_private && (!prompt->history[j] || strcmp(prompt->history[j], s))) {
        Z_Free(prompt->history[i]);
        prompt->history[i] = Z_CopyString(s);
        prompt->historyLineNum = ++prompt->inputLineNum;
    }

    IF_Clear(&prompt->inputLine);

    return out->is_private ? "<redacted>" : out->text;
}

static void Prompt_Recall(commandPrompt_t *prompt)
{
    const char *line = prompt->historyLineNum == prompt->inputLineNum
                     ? prompt->draft : prompt->history[prompt->historyLineNum & HISTORY_MASK];
    IF_Replace(&prompt->inputLine, line && Console_PrivateOffset(line) < 0 ? line : NULL);
}

/*
====================
Prompt_HistoryUp
====================
*/
void Prompt_HistoryUp(commandPrompt_t *prompt)
{
    Prompt_ClearState(prompt);

    if (prompt->inputLineNum - prompt->historyLineNum >= HISTORY_SIZE ||
        !prompt->history[(prompt->historyLineNum - 1) & HISTORY_MASK])
        return;

    if (prompt->historyLineNum == prompt->inputLineNum) {
        // A draft must never be part of the ring that gets saved to disk.
        const char *draft = prompt->inputLine.text;
        Z_Freep(&prompt->draft);
        if (*draft && Console_PrivateOffset(draft) < 0)
            prompt->draft = Z_CopyString(draft);
    }

    prompt->historyLineNum--;
    Prompt_Recall(prompt);
}

/*
====================
Prompt_HistoryDown
====================
*/
void Prompt_HistoryDown(commandPrompt_t *prompt)
{
    Prompt_ClearState(prompt);

    if (prompt->historyLineNum == prompt->inputLineNum) {
        return;
    }

    prompt->historyLineNum++;
    Prompt_Recall(prompt);
}

/*
====================
Prompt_Clear
====================
*/
void Prompt_Clear(commandPrompt_t *prompt)
{
    int i;

    Prompt_ClearState(prompt);
    Z_Freep(&prompt->draft);

    for (i = 0; i < HISTORY_SIZE; i++) {
        Z_Freep(&prompt->history[i]);
    }

    prompt->historyLineNum = 0;
    prompt->inputLineNum = 0;

    IF_Clear(&prompt->inputLine);
}

void Prompt_SaveHistory(const commandPrompt_t *prompt, const char *filename, int lines)
{
    qhandle_t f;
    const char *s;
    unsigned i;

    if (lines < 1) {
        return;
    }

    FS_OpenFile(filename, &f, FS_MODE_WRITE | FS_PATH_BASE);
    if (!f) {
        return;
    }

    if (lines > HISTORY_SIZE) {
        lines = HISTORY_SIZE;
    }

    for (i = prompt->inputLineNum - lines; i != prompt->inputLineNum; i++) {
        s = prompt->history[i & HISTORY_MASK];
        if (s && *s && Console_PrivateOffset(s) < 0) {
            FS_FPrintf(f, "%s\n", s);
        }
    }

    FS_CloseFile(f);
}

void Prompt_LoadHistory(commandPrompt_t *prompt, const char *filename)
{
    char buffer[MAX_FIELD_TEXT + 2];
    qhandle_t f;
    unsigned i;

    FS_OpenFile(filename, &f, FS_MODE_READ | FS_TYPE_REAL | FS_PATH_BASE | FS_DIR_HOME);
    if (!f) {
        return;
    }

    Prompt_Clear(prompt);
    i = 0;
    while (1) {
        int len = FS_ReadLine(f, buffer, sizeof(buffer));
        if (len <= 0)
            break;
        // Never interpret a continuation of an overlong line as a new command.
        if (len == sizeof(buffer) - 1 && buffer[len - 1] != '\n') {
            do {
                len = FS_ReadLine(f, buffer, sizeof(buffer));
            } while (len > 0 && buffer[len - 1] != '\n');
            continue;
        }
        while (len > 0 && (buffer[len - 1] == '\n' || buffer[len - 1] == '\r'))
            len--;
        if (!len || len >= MAX_FIELD_TEXT)
            continue;
        buffer[len] = 0;
        if (Console_PrivateOffset(buffer) >= 0)
            continue;
        Z_Free(prompt->history[i & HISTORY_MASK]);
        prompt->history[i & HISTORY_MASK] = Z_CopyString(buffer);
        i++;
    }

    FS_CloseFile(f);

    prompt->historyLineNum = i;
    prompt->inputLineNum = i;
}

/*
====================
Prompt_Init
====================
*/
void Prompt_Init(void)
{
    com_completion_mode = Cvar_Get("com_completion_mode", "1", 0);
    com_completion_treshold = Cvar_Get("com_completion_treshold", "50", 0);
}
