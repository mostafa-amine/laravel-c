// Turns the raw text of a request into a Request.
#include "cradle.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char *trim_spaces(char *text) {
    while (*text == ' ' || *text == '\t') text++;
    size_t len = strlen(text);
    while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t')) text[--len] = '\0';
    return text;
}

// "a=1&b=two+words" → fields a="1", b="two words". Splits `text` in place.
static void parse_fields(Request *req, char *text) {
    char *save = NULL;
    for (char *part = strtok_r(text, "&", &save); part; part = strtok_r(NULL, "&", &save)) {
        if (req->field_count == CRADLE_MAX_FIELDS) return;
        char *eq = strchr(part, '=');
        char *value = "";
        if (eq) { *eq = '\0'; value = eq + 1; }
        url_decode(part, 1);
        url_decode(value, 1);
        if (*part) req->fields[req->field_count++] = (Pair){part, value};
    }
}

// "a=1; b=2" → cookies a="1", b="2". Splits `text` in place.
static void parse_cookies(Request *req, char *text) {
    char *save = NULL;
    for (char *part = strtok_r(text, ";", &save); part; part = strtok_r(NULL, ";", &save)) {
        if (req->cookie_count == CRADLE_MAX_COOKIES) return;
        char *eq = strchr(part, '=');
        if (!eq) continue;
        *eq = '\0';
        req->cookies[req->cookie_count++] = (Pair){trim_spaces(part), trim_spaces(eq + 1)};
    }
}

size_t cradle_head_length(const char *raw, size_t len) {
    const char *end = memmem(raw, len, "\r\n\r\n", 4);
    return end ? (size_t)(end - raw) + 4 : 0;
}

long long cradle_content_length(const char *raw, size_t head_len) {
    const char *line = raw;
    const char *end = raw + head_len;
    while (line < end) {
        const char *next = memmem(line, (size_t)(end - line), "\r\n", 2);
        if (!next) break;
        if (strncasecmp(line, "Content-Length:", 15) == 0) {
            char *after = NULL;
            long long n = strtoll(line + 15, &after, 10);
            return (n < 0 || after == line + 15) ? -1 : n;
        }
        if (strncasecmp(line, "Transfer-Encoding:", 18) == 0) return -1;  // not supported
        line = next + 2;
    }
    return 0;
}

int cradle_parse_request(char *raw, size_t len, Request *req) {
    size_t head_len = cradle_head_length(raw, len);
    if (head_len == 0) return -1;
    raw[head_len - 2] = '\0';  // end the head at the blank line

    // Request line: "GET /path?query HTTP/1.1"
    char *line_end = strstr(raw, "\r\n");
    char *headers = NULL;
    if (line_end) { *line_end = '\0'; headers = line_end + 2; }

    char *save = NULL;
    char *method = strtok_r(raw, " ", &save);
    char *target = strtok_r(NULL, " ", &save);
    char *version = strtok_r(NULL, " ", &save);
    if (!method || !target || !version || strncmp(version, "HTTP/1.", 7) != 0) return -1;
    if (strlen(method) >= sizeof req->method || target[0] != '/') return -1;
    strcpy(req->method, method);

    char *query = strchr(target, '?');
    if (query) *query++ = '\0';
    req->path = target;

    // Headers: "Name: value" lines
    char *cookie_header = NULL;
    const char *content_type = "";
    for (char *h = headers ? strtok_r(headers, "\r\n", &save) : NULL; h; h = strtok_r(NULL, "\r\n", &save)) {
        char *colon = strchr(h, ':');
        if (!colon) return -1;
        *colon = '\0';
        char *value = trim_spaces(colon + 1);
        if (req->header_count < CRADLE_MAX_HEADERS) req->headers[req->header_count++] = (Pair){h, value};
        if (strcasecmp(h, "Cookie") == 0) cookie_header = value;
        if (strcasecmp(h, "Content-Type") == 0) content_type = value;
    }

    req->body = raw + head_len;
    req->body_len = len - head_len;

    if (query) parse_fields(req, query);
    // Read after the query, so form values win over ?name= values.
    if (strncasecmp(content_type, "application/x-www-form-urlencoded", 33) == 0 && req->body_len > 0)
        parse_fields(req, raw + head_len);  // raw ends with '\0', so the body does too
    // Cookies are split in place, so req_header("Cookie") then shows only the first one.
    if (cookie_header) parse_cookies(req, cookie_header);
    return 0;
}
