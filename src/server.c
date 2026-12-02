#include "cradle.h"

#include <arpa/inet.h>
#include <signal.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <unistd.h>

#define MAX_HEAD (64 * 1024)
#define MAX_BODY (1024 * 1024)

static const char *status_text(int status) {
    switch (status) {
    case 200: return "OK";
    case 201: return "Created";
    case 204: return "No Content";
    case 301: return "Moved Permanently";
    case 302: return "Found";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 413: return "Content Too Large";
    case 422: return "Unprocessable Content";
    case 500: return "Internal Server Error";
    default:  return "Unknown";
    }
}

static void write_all(int fd, const char *data, size_t len) {
    while (len > 0) {
        ssize_t n = write(fd, data, len);
        if (n <= 0) return;  // the browser went away
        data += n;
        len -= (size_t)n;
    }
}

// Reads one whole request (head and body). Returns 0, or the error status to send.
static int read_request(int fd, Buf *buf) {
    char chunk[8192];
    size_t head_len = 0, total = 0;
    for (;;) {
        if (head_len == 0 && buf->len > 0) {
            head_len = cradle_head_length(buf->data, buf->len);
            if (head_len) {
                long long body = cradle_content_length(buf->data, head_len);
                if (body < 0) return 400;
                if (body > MAX_BODY) return 413;
                total = head_len + (size_t)body;
            } else if (buf->len > MAX_HEAD) {
                return 413;
            }
        }
        if (head_len && buf->len >= total) return 0;

        ssize_t n = read(fd, chunk, sizeof chunk);
        if (n <= 0) return 400;
        buf_writen(buf, chunk, (size_t)n);
    }
}

static void send_response(int client, Response *res) {
    char head[512];
    int head_len = snprintf(head, sizeof head,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n",
        res->status, status_text(res->status), res->content_type, res->body.len);
    write_all(client, head, (size_t)head_len);
    if (res->headers.len) write_all(client, res->headers.data, res->headers.len);
    write_all(client, "\r\n", 2);
    if (res->body.len) write_all(client, res->body.data, res->body.len);
}

static void handle_client(Router *router, int client) {
    Buf raw = {0};
    Request req = {0};
    Response res;
    res_init(&res);

    int error = read_request(client, &raw);
    if (error == 0 && cradle_parse_request(raw.data, raw.len, &req) != 0) error = 400;

    if (error) {
        if (raw.len == 0) { buf_free(&raw); return; }  // connection closed without a request
        res.status = error;
        res_printf(&res, "%s\n", status_text(error));
    } else {
        req.raw = raw.data;
        router_dispatch(router, &req, &res);
    }

    send_response(client, &res);
    res_free(&res);
    buf_free(&raw);
}

int cradle_serve(Router *router, int port) {
    signal(SIGPIPE, SIG_IGN);  // a browser closing early must not kill the server

    int server = socket(AF_INET, SOCK_STREAM, 0);
    if (server < 0) { perror("socket"); return 1; }

    int on = 1;
    setsockopt(server, SOL_SOCKET, SO_REUSEADDR, &on, sizeof on);

    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);  // this computer only, for now
    addr.sin_port = htons((unsigned short)port);

    if (bind(server, (struct sockaddr *)&addr, sizeof addr) < 0) { perror("bind"); return 1; }
    if (listen(server, 16) < 0) { perror("listen"); return 1; }
    printf("Listening on http://localhost:%d\n", port);
    fflush(stdout);

    for (;;) {
        int client = accept(server, NULL, NULL);
        if (client < 0) { perror("accept"); continue; }
        // A slow visitor may not hold the (single) server forever.
        struct timeval timeout = {.tv_sec = 5};
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
        handle_client(router, client);
        close(client);
    }
}
