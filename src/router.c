#include "cradle.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *text;  // literal text, or the parameter name
    int is_param;
} Segment;

struct Route {
    char method[8];
    char *pattern;     // owned copy; segment texts point into it
    Segment segs[CRADLE_MAX_SEGMENTS];
    int seg_count;
    int min_segs;      // fewer than seg_count when the last parameter is optional
    Handler handler;
    Middleware mw[CRADLE_MAX_MIDDLEWARE];
    int mw_count;
    Route *next;
};

struct Router {
    Route *first, *last;
    Middleware mw[CRADLE_MAX_MIDDLEWARE];
    int mw_count;
};

// Where a request is in the middleware chain: global middleware first, then the
// route's, then the handler. Like Laravel Rust's Next: a list and a position.
struct Next {
    Router *router;
    Route *route;  // NULL when no route matched
    int index;
};

// Mistakes in route setup stop the app at startup, never mid-request.
static void setup_error(const char *pattern, const char *problem) {
    fprintf(stderr, "cradle: route \"%s\": %s\n", pattern, problem);
    exit(1);
}

Router *router_new(void) {
    Router *router = calloc(1, sizeof *router);
    if (!router) { perror("calloc"); abort(); }
    return router;
}

void router_free(Router *router) {
    Route *route = router->first;
    while (route) {
        Route *next = route->next;
        free(route->pattern);
        free(route);
        route = next;
    }
    free(router);
}

Route *router_add(Router *router, const char *method, const char *pattern, Handler handler) {
    if (pattern[0] != '/') setup_error(pattern, "must start with '/'");

    Route *route = calloc(1, sizeof *route);
    if (!route) { perror("calloc"); abort(); }
    snprintf(route->method, sizeof route->method, "%s", method);
    route->handler = handler;
    route->pattern = strdup(pattern);
    if (!route->pattern) { perror("strdup"); abort(); }

    int optional_seen = 0;
    char *save = NULL;
    for (char *part = strtok_r(route->pattern, "/", &save); part;
         part = strtok_r(NULL, "/", &save)) {
        if (optional_seen) setup_error(pattern, "only the last parameter may be optional");
        if (route->seg_count == CRADLE_MAX_SEGMENTS) setup_error(pattern, "too many segments");

        Segment *seg = &route->segs[route->seg_count];
        size_t len = strlen(part);
        if (part[0] == '{') {
            if (part[len - 1] != '}') setup_error(pattern, "a parameter must look like {name}");
            part[len - 1] = '\0';
            part++;
            len -= 2;
            if (len > 0 && part[len - 1] == '?') {
                part[len - 1] = '\0';
                optional_seen = 1;
                route->min_segs = route->seg_count;
            }
            if (part[0] == '\0') setup_error(pattern, "a parameter needs a name");
            seg->is_param = 1;
        }
        seg->text = part;
        route->seg_count++;
    }
    if (!optional_seen) route->min_segs = route->seg_count;

    if (router->last) router->last->next = route;
    else router->first = route;
    router->last = route;
    return route;
}

Route *router_get(Router *router, const char *pattern, Handler handler) {
    return router_add(router, "GET", pattern, handler);
}

Route *router_post(Router *router, const char *pattern, Handler handler) {
    return router_add(router, "POST", pattern, handler);
}

void router_use(Router *router, Middleware mw) {
    if (router->mw_count == CRADLE_MAX_MIDDLEWARE) {
        fprintf(stderr, "cradle: too many global middleware\n");
        exit(1);
    }
    router->mw[router->mw_count++] = mw;
}

Route *route_use(Route *route, Middleware mw) {
    if (route->mw_count == CRADLE_MAX_MIDDLEWARE) setup_error(route->pattern, "too many middleware");
    route->mw[route->mw_count++] = mw;
    return route;
}

// Fills req->params when the route matches the request's path segments.
static int route_matches(const Route *route, Request *req, char **parts, int count) {
    if (strcmp(route->method, req->method) != 0) return 0;
    if (count < route->min_segs || count > route->seg_count) return 0;

    req->param_count = 0;
    for (int i = 0; i < count; i++) {
        const Segment *seg = &route->segs[i];
        if (!seg->is_param) {
            if (strcmp(seg->text, parts[i]) != 0) return 0;
        } else if (req->param_count < CRADLE_MAX_PARAMS) {
            req->params[req->param_count++] = (Pair){seg->text, parts[i]};
        }
    }
    return 1;
}

void next_run(Next *next, Request *req, Response *res) {
    Next rest = *next;
    rest.index++;

    int i = next->index;
    if (i < next->router->mw_count) {
        next->router->mw[i](req, res, &rest);
        return;
    }
    i -= next->router->mw_count;
    if (next->route && i < next->route->mw_count) {
        next->route->mw[i](req, res, &rest);
        return;
    }

    if (next->route) {
        next->route->handler(req, res);
    } else {
        res->status = 404;
        res_write(res, "Not Found\n");
    }
}

void router_dispatch(Router *router, Request *req, Response *res) {
    // Split the path into segments once; param values point into segbuf.
    snprintf(req->segbuf, sizeof req->segbuf, "%s", req->path);
    char *parts[CRADLE_MAX_SEGMENTS + 1];
    int count = 0;
    char *save = NULL;
    for (char *part = strtok_r(req->segbuf, "/", &save); part && count <= CRADLE_MAX_SEGMENTS;
         part = strtok_r(NULL, "/", &save)) {
        url_decode(part, 0);  // "/posts/hello%20world" gives the param "hello world"
        parts[count++] = part;
    }

    Route *found = NULL;
    for (Route *route = router->first; route; route = route->next)
        if (route_matches(route, req, parts, count)) { found = route; break; }
    if (!found) req->param_count = 0;

    Next start = {router, found, 0};
    next_run(&start, req, res);
}
