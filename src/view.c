#include "laravel_c.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_VARS     64
#define MAX_DEPTH    8   // how deep @include may go
#define MAX_IF_DEPTH 16

typedef struct {
    Pair vars[MAX_VARS];
    int var_count;
    int if_depth;
    int if_active[MAX_IF_DEPTH];  // whether each open @if is showing its text
    int failed;
} ViewState;

static const char *lookup(const ViewState *state, const char *key, size_t len) {
    for (int i = 0; i < state->var_count; i++)
        if (strlen(state->vars[i].name) == len && strncmp(state->vars[i].name, key, len) == 0)
            return state->vars[i].value;
    return NULL;
}

static int showing(const ViewState *state) {
    return state->if_depth == 0 || state->if_active[state->if_depth - 1];
}

static char *read_file(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    Buf buf = {0};
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, file)) > 0) buf_writen(&buf, chunk, n);
    fclose(file);
    if (!buf.data) buf_write(&buf, "");
    return buf.data;
}

// Trims spaces and an optional pair of quotes around [start, end).
static void trim(const char **start, const char **end) {
    while (*start < *end && isspace((unsigned char)**start)) (*start)++;
    while (*end > *start && isspace((unsigned char)(*end)[-1])) (*end)--;
    if (*end - *start >= 2 && (**start == '\'' || **start == '"') && (*end)[-1] == **start) {
        (*start)++;
        (*end)--;
    }
}

// Reads "(...)" right after a directive. Returns the text after ')', or NULL.
static const char *directive_arg(const char *at, const char **arg, size_t *len) {
    if (*at != '(') return NULL;
    const char *close = strchr(at, ')');
    if (!close) return NULL;
    const char *start = at + 1, *end = close;
    trim(&start, &end);
    *arg = start;
    *len = (size_t)(end - start);
    return close + 1;
}

static void render_file(Buf *out, ViewState *state, const char *name, int depth);

static void render_text(Buf *out, ViewState *state, const char *text, int depth) {
    const char *at = text;
    while (*at) {
        // {{ key }} and {!! key !!}
        int raw = strncmp(at, "{!!", 3) == 0;
        if (raw || strncmp(at, "{{", 2) == 0) {
            const char *open_end = at + (raw ? 3 : 2);
            const char *close = strstr(open_end, raw ? "!!}" : "}}");
            if (close) {
                const char *start = open_end, *end = close;
                trim(&start, &end);
                if (showing(state)) {
                    const char *value = lookup(state, start, (size_t)(end - start));
                    if (!value)
                        fprintf(stderr, "laravel-c: view value \"%.*s\" was not given\n",
                                (int)(end - start), start);
                    else if (raw)
                        buf_write(out, value);
                    else
                        buf_escape(out, value);
                }
                at = close + (raw ? 3 : 2);
                continue;
            }
        }

        if (*at == '@') {
            const char *arg, *after;
            size_t len;
            if (strncmp(at, "@include", 8) == 0 && (after = directive_arg(at + 8, &arg, &len))) {
                if (showing(state)) {
                    char name[256];
                    snprintf(name, sizeof name, "%.*s", (int)len, arg);
                    render_file(out, state, name, depth + 1);
                }
                at = after;
                continue;
            }
            if (strncmp(at, "@if", 3) == 0 && (after = directive_arg(at + 3, &arg, &len))) {
                if (state->if_depth == MAX_IF_DEPTH) {
                    fprintf(stderr, "laravel-c: @if nested too deep\n");
                    state->failed = 1;
                    return;
                }
                const char *value = lookup(state, arg, len);
                state->if_active[state->if_depth] = showing(state) && value && *value;
                state->if_depth++;
                at = after;
                continue;
            }
            if (strncmp(at, "@else", 5) == 0 && state->if_depth > 0) {
                int parent = state->if_depth < 2 || state->if_active[state->if_depth - 2];
                state->if_active[state->if_depth - 1] = parent && !state->if_active[state->if_depth - 1];
                at += 5;
                continue;
            }
            if (strncmp(at, "@endif", 6) == 0 && state->if_depth > 0) {
                state->if_depth--;
                at += 6;
                continue;
            }
        }

        // Plain text: copy up to the next character that may start a tag.
        size_t run = strcspn(at + 1, "{@") + 1;
        if (showing(state)) buf_writen(out, at, run);
        at += run;
    }
}

static void render_file(Buf *out, ViewState *state, const char *name, int depth) {
    if (depth > MAX_DEPTH) {
        fprintf(stderr, "laravel-c: @include goes too deep at \"%s\"\n", name);
        state->failed = 1;
        return;
    }
    if (strstr(name, "..")) {
        fprintf(stderr, "laravel-c: view name \"%s\" may not contain ..\n", name);
        state->failed = 1;
        return;
    }
    char path[512];
    snprintf(path, sizeof path, "views/%s.html", name);
    char *text = read_file(path);
    if (!text) {
        fprintf(stderr, "laravel-c: view \"%s\" not found\n", path);
        state->failed = 1;
        return;
    }
    render_text(out, state, text, depth);
    free(text);
}

void view(Response *res, const char *name, ...) {
    ViewState state = {0};
    va_list args;
    va_start(args, name);
    const char *key;
    while ((key = va_arg(args, const char *)) != NULL) {
        const char *value = va_arg(args, const char *);
        if (state.var_count < MAX_VARS) state.vars[state.var_count++] = (Pair){key, value};
    }
    va_end(args);

    Buf out = {0};
    render_file(&out, &state, name, 0);
    if (state.if_depth != 0) fprintf(stderr, "laravel-c: view \"%s\" has an @if without @endif\n", name);

    if (state.failed) {
        buf_free(&out);
        res->status = 500;
        res_write(res, "Server Error\n");
        return;
    }
    res->content_type = "text/html; charset=utf-8";
    if (out.len) buf_writen(&res->body, out.data, out.len);
    buf_free(&out);
}
