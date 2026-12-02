#include "laravel_c.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

// ---- Buf -------------------------------------------------------------------

static void reserve(Buf *buf, size_t extra) {
    size_t need = buf->len + extra + 1;
    if (need <= buf->cap) return;
    size_t cap = buf->cap ? buf->cap : 256;
    while (cap < need) cap *= 2;
    char *data = realloc(buf->data, cap);
    if (!data) { perror("realloc"); abort(); }
    buf->data = data;
    buf->cap = cap;
}

void buf_writen(Buf *buf, const char *text, size_t n) {
    reserve(buf, n);
    memcpy(buf->data + buf->len, text, n);
    buf->len += n;
    buf->data[buf->len] = '\0';
}

void buf_write(Buf *buf, const char *text) {
    buf_writen(buf, text, strlen(text));
}

void buf_printf(Buf *buf, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    int n = vsnprintf(NULL, 0, fmt, args);
    va_end(args);
    if (n < 0) return;

    reserve(buf, (size_t)n);
    va_start(args, fmt);
    vsnprintf(buf->data + buf->len, (size_t)n + 1, fmt, args);
    va_end(args);
    buf->len += (size_t)n;
}

void buf_escape(Buf *buf, const char *text) {
    for (const char *c = text; *c; c++) {
        switch (*c) {
        case '&':  buf_write(buf, "&amp;");  break;
        case '<':  buf_write(buf, "&lt;");   break;
        case '>':  buf_write(buf, "&gt;");   break;
        case '"':  buf_write(buf, "&quot;"); break;
        case '\'': buf_write(buf, "&#39;");  break;
        default:   buf_writen(buf, c, 1);
        }
    }
}

void buf_free(Buf *buf) {
    free(buf->data);
    *buf = (Buf){0};
}

// ---- Request ---------------------------------------------------------------

static const char *find(const Pair *pairs, int count, const char *name) {
    for (int i = 0; i < count; i++)
        if (strcmp(pairs[i].name, name) == 0) return pairs[i].value;
    return NULL;
}

const char *req_param(const Request *req, const char *name) {
    return find(req->params, req->param_count, name);
}

const char *req_cookie(const Request *req, const char *name) {
    return find(req->cookies, req->cookie_count, name);
}

// Form body fields come after query fields, so searching from the end lets the
// form win, as in Laravel's $request->input().
const char *req_input(const Request *req, const char *name) {
    for (int i = req->field_count - 1; i >= 0; i--)
        if (strcmp(req->fields[i].name, name) == 0) return req->fields[i].value;
    return NULL;
}

const char *req_header(const Request *req, const char *name) {
    for (int i = 0; i < req->header_count; i++)
        if (strcasecmp(req->headers[i].name, name) == 0) return req->headers[i].value;
    return NULL;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

void url_decode(char *text, int plus_is_space) {
    char *out = text;
    for (char *in = text; *in; in++) {
        int hi, lo;
        if (*in == '+' && plus_is_space) {
            *out++ = ' ';
        } else if (*in == '%' && (hi = hex_value(in[1])) >= 0 && (lo = hex_value(in[2])) >= 0) {
            *out++ = (char)(hi * 16 + lo);
            in += 2;
        } else {
            *out++ = *in;
        }
    }
    *out = '\0';
}

// ---- Response --------------------------------------------------------------

void res_init(Response *res) {
    *res = (Response){.status = 200, .content_type = "text/plain; charset=utf-8"};
}

void res_free(Response *res) {
    buf_free(&res->body);
    buf_free(&res->headers);
}

void res_write(Response *res, const char *text) {
    buf_write(&res->body, text);
}

void res_printf(Response *res, const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char *text = NULL;
    int n = vasprintf(&text, fmt, args);
    va_end(args);
    if (n < 0) return;
    buf_writen(&res->body, text, (size_t)n);
    free(text);
}

// A line break in a header would let the value start a new header of its own.
static int unsafe_header(const char *text) {
    return strpbrk(text, "\r\n") != NULL;
}

void res_header(Response *res, const char *name, const char *value) {
    if (unsafe_header(name) || unsafe_header(value)) {
        fprintf(stderr, "laravel-c: header \"%s\" dropped: it contains a line break\n", name);
        return;
    }
    buf_printf(&res->headers, "%s: %s\r\n", name, value);
}

void res_redirect(Response *res, const char *url) {
    res->status = 302;
    res_header(res, "Location", url);
}

void res_cookie(Response *res, const char *name, const char *value, int max_age) {
    if (strpbrk(name, "=;, \r\n") || strpbrk(value, ";, \r\n")) {
        fprintf(stderr, "laravel-c: cookie \"%s\" dropped: it contains ; , space or a line break\n", name);
        return;
    }
    char line[1024];
    snprintf(line, sizeof line, "%s=%s; Path=/; Max-Age=%d; HttpOnly; SameSite=Lax",
             name, value, max_age);
    res_header(res, "Set-Cookie", line);
}
