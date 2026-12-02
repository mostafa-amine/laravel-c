// Example app: a tiny blog with accounts, built on Laravel C.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "laravel_c.h"

static Db *db;

// The logged-in user's name, for the menu bar. Caller frees with rows_free.
static Rows *current_user(Request *req) {
    if (!req->user_id) return NULL;
    char id[32];
    snprintf(id, sizeof id, "%lld", req->user_id);
    return db_select(db, "SELECT id, name FROM users WHERE id = ?", id);
}

static const char *or_empty(const char *text) { return text ? text : ""; }

// ---- Pages -----------------------------------------------------------------

static void home(Request *req, Response *res) {
    Rows *posts = db_select(db,
        "SELECT posts.id, posts.title, users.name AS author FROM posts "
        "JOIN users ON users.id = posts.user_id ORDER BY posts.id DESC");

    // No loops in views yet, so build the list here; buf_escape keeps it safe.
    Buf list = {0};
    for (int i = 0; posts && i < posts->count; i++) {
        buf_printf(&list, "<div class=\"post\"><a href=\"/posts/%s\">", rows_get(posts, i, "id"));
        buf_escape(&list, rows_get(posts, i, "title"));
        buf_write(&list, "</a> <span class=\"muted\">by ");
        buf_escape(&list, rows_get(posts, i, "author"));
        buf_write(&list, "</span></div>\n");
    }

    Rows *user = current_user(req);
    view(res, "home",
         "title", "Home",
         "user_name", rows_get(user, 0, "name"),
         "posts", list.data,
         NULL);
    rows_free(user);
    rows_free(posts);
    buf_free(&list);
}

static void show_post(Request *req, Response *res) {
    Rows *post = db_select(db,
        "SELECT posts.title, posts.body, users.name AS author FROM posts "
        "JOIN users ON users.id = posts.user_id WHERE posts.id = ?", req_param(req, "id"));
    if (!post || post->count == 0) {
        res->status = 404;
        res_write(res, "Not Found\n");
        rows_free(post);
        return;
    }
    Rows *user = current_user(req);
    view(res, "post",
         "title", rows_get(post, 0, "title"),
         "user_name", rows_get(user, 0, "name"),
         "post_title", rows_get(post, 0, "title"),
         "post_body", rows_get(post, 0, "body"),
         "author", rows_get(post, 0, "author"),
         NULL);
    rows_free(user);
    rows_free(post);
}

static void new_post_form(Request *req, Response *res) {
    Rows *user = current_user(req);
    view(res, "new_post", "title", "New post", "user_name", rows_get(user, 0, "name"), NULL);
    rows_free(user);
}

static void create_post(Request *req, Response *res) {
    const char *title = or_empty(req_input(req, "title"));
    const char *body = or_empty(req_input(req, "body"));
    if (!*title || !*body) {
        Rows *user = current_user(req);
        res->status = 422;
        view(res, "new_post",
             "title", "New post",
             "user_name", rows_get(user, 0, "name"),
             "error", "Please fill in a title and some text.",
             "old_title", title,
             "old_body", body,
             NULL);
        rows_free(user);
        return;
    }
    char user_id[32], url[64];
    snprintf(user_id, sizeof user_id, "%lld", req->user_id);
    db_run(db, "INSERT INTO posts (user_id, title, body) VALUES (?, ?, ?)", user_id, title, body);
    snprintf(url, sizeof url, "/posts/%lld", db_last_id(db));
    res_redirect(res, url);
}

// ---- Accounts --------------------------------------------------------------

static void register_form(Request *req, Response *res) {
    (void)req;
    view(res, "register", "title", "Register", NULL);
}

static void register_error(Response *res, const char *error, const char *name, const char *email) {
    res->status = 422;
    view(res, "register", "title", "Register", "error", error,
         "old_name", name, "old_email", email, NULL);
}

static void register_user(Request *req, Response *res) {
    const char *name = or_empty(req_input(req, "name"));
    const char *email = or_empty(req_input(req, "email"));
    const char *password = or_empty(req_input(req, "password"));

    if (!*name || !strchr(email, '@'))
        { register_error(res, "Please give your name and a real email.", name, email); return; }
    if (strlen(password) < 8)
        { register_error(res, "The password needs 8 characters or more.", name, email); return; }

    Rows *taken = db_select(db, "SELECT 1 FROM users WHERE email = ?", email);
    int exists = taken && taken->count > 0;
    rows_free(taken);
    if (exists) { register_error(res, "That email already has an account.", name, email); return; }

    char hash[LC_HASH_SIZE];
    if (auth_hash_password(password, hash) != 0 ||
        db_run(db, "INSERT INTO users (name, email, password) VALUES (?, ?, ?)", name, email, hash) < 0) {
        res->status = 500;
        res_write(res, "Server Error\n");
        return;
    }
    auth_login(req, res, db_last_id(db));
    res_redirect(res, "/");
}

static void login_form(Request *req, Response *res) {
    (void)req;
    view(res, "login", "title", "Log in", NULL);
}

static void login(Request *req, Response *res) {
    const char *email = or_empty(req_input(req, "email"));
    const char *password = or_empty(req_input(req, "password"));

    Rows *user = db_select(db, "SELECT id, password FROM users WHERE email = ?", email);
    int ok = auth_check_password(password, rows_get(user, 0, "password"));
    long long id = ok ? atoll(rows_get(user, 0, "id")) : 0;
    rows_free(user);

    if (!ok) {
        res->status = 422;
        view(res, "login", "title", "Log in", "error", "Wrong email or password.",
             "old_email", email, NULL);
        return;
    }
    auth_login(req, res, id);
    res_redirect(res, "/");
}

static void logout(Request *req, Response *res) {
    auth_logout(req, res);
    res_redirect(res, "/");
}

// ---- Middleware ------------------------------------------------------------

// Runs on every request: prints "GET /posts/1 -> 200".
static void log_requests(Request *req, Response *res, Next *next) {
    next_run(next, req, res);
    printf("%s %s -> %d\n", req->method, req->path, res->status);
    fflush(stdout);
}

// ---- Routes ----------------------------------------------------------------

int main(void) {
    const char *db_path = getenv("LARAVEL_C_DB") ? getenv("LARAVEL_C_DB") : "app.db";
    int port = getenv("LARAVEL_C_PORT") ? atoi(getenv("LARAVEL_C_PORT")) : 8080;

    db = db_open(db_path);
    if (db_migrate(db, "database/migrations") != 0) return 1;
    auth_init(db);

    Router *router = router_new();
    router_use(router, log_requests);
    router_use(router, auth_session);

    router_get(router, "/", home);
    router_get(router, "/register", register_form);
    router_post(router, "/register", register_user);
    router_get(router, "/login", login_form);
    router_post(router, "/login", login);
    router_post(router, "/logout", logout);

    route_use(router_get(router, "/posts/new", new_post_form), auth_required);
    route_use(router_post(router, "/posts", create_post), auth_required);
    router_get(router, "/posts/{id}", show_post);

    int result = lc_serve(router, port);
    router_free(router);
    db_close(db);
    return result;
}
