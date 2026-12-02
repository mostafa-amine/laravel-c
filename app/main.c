// Example app: a tiny blog with accounts, built on Laravel C.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "laravel_c.h"
#include "models.h"

static Db *db;

// The logged-in user, or NULL for a guest. Free with User_free.
static User *current_user(Request *req) {
    return req->user_id ? User_find(db, req->user_id) : NULL;
}

static const char *name_of(const User *user) { return user ? user->name : NULL; }
static const char *or_empty(const char *text) { return text ? text : ""; }

// ---- Pages -----------------------------------------------------------------

static void home(Request *req, Response *res) {
    PostList posts = model_where(Post, db, "1 ORDER BY id DESC");

    // No loops in views yet, so build the list here; buf_escape keeps it safe.
    Buf list = {0};
    for (int i = 0; i < posts.count; i++) {
        Post *post = &posts.items[i];
        User *author = User_find(db, post->user_id);
        buf_printf(&list, "<div class=\"post\"><a href=\"/posts/%lld\">", post->id);
        buf_escape(&list, post->title);
        buf_write(&list, "</a> <span class=\"muted\">by ");
        buf_escape(&list, author ? author->name : "someone");
        buf_write(&list, "</span></div>\n");
        User_free(author);
    }

    User *user = current_user(req);
    view(res, "home", "title", "Home", "user_name", name_of(user), "posts", list.data, NULL);
    User_free(user);
    Post_free_list(&posts);
    buf_free(&list);
}

static void show_post(Request *req, Response *res) {
    Post *post = Post_find(db, atoll(req_param(req, "id")));
    if (!post) {
        res->status = 404;
        res_write(res, "Not Found\n");
        return;
    }
    User *author = User_find(db, post->user_id);
    User *user = current_user(req);
    view(res, "post",
         "title", post->title,
         "user_name", name_of(user),
         "post_title", post->title,
         "post_body", post->body,
         "author", author ? author->name : "someone",
         NULL);
    User_free(user);
    User_free(author);
    Post_free(post);
}

static void new_post_form(Request *req, Response *res) {
    User *user = current_user(req);
    view(res, "new_post", "title", "New post", "user_name", name_of(user), NULL);
    User_free(user);
}

static void create_post(Request *req, Response *res) {
    const char *title = or_empty(req_input(req, "title"));
    const char *body = or_empty(req_input(req, "body"));
    if (!*title || !*body) {
        User *user = current_user(req);
        res->status = 422;
        view(res, "new_post",
             "title", "New post",
             "user_name", name_of(user),
             "error", "Please fill in a title and some text.",
             "old_title", title,
             "old_body", body,
             NULL);
        User_free(user);
        return;
    }

    Post *post = Post_new();
    post->user_id = req->user_id;
    text_set(&post->title, title);
    text_set(&post->body, body);
    if (Post_save(db, post) != 0) {
        res->status = 500;
        res_write(res, "Server Error\n");
    } else {
        char url[64];
        snprintf(url, sizeof url, "/posts/%lld", post->id);
        res_redirect(res, url);
    }
    Post_free(post);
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

    if (!*name || !strchr(email, '@')) {
        register_error(res, "Please give your name and a real email.", name, email);
        return;
    }
    if (strlen(password) < 8) {
        register_error(res, "The password needs 8 characters or more.", name, email);
        return;
    }

    UserList taken = model_where(User, db, "email = ?", email);
    int exists = taken.count > 0;
    User_free_list(&taken);
    if (exists) {
        register_error(res, "That email already has an account.", name, email);
        return;
    }

    char hash[LC_HASH_SIZE];
    if (auth_hash_password(password, hash) != 0) {
        res->status = 500;
        res_write(res, "Server Error\n");
        return;
    }
    User *user = User_new();
    text_set(&user->name, name);
    text_set(&user->email, email);
    text_set(&user->password, hash);
    if (User_save(db, user) != 0) {
        res->status = 500;
        res_write(res, "Server Error\n");
    } else {
        auth_login(req, res, user->id);
        res_redirect(res, "/");
    }
    User_free(user);
}

static void login_form(Request *req, Response *res) {
    (void)req;
    view(res, "login", "title", "Log in", NULL);
}

static void login(Request *req, Response *res) {
    const char *email = or_empty(req_input(req, "email"));
    const char *password = or_empty(req_input(req, "password"));

    UserList found = model_where(User, db, "email = ?", email);
    User *user = found.count ? &found.items[0] : NULL;
    int ok = user && auth_check_password(password, user->password);
    long long id = ok ? user->id : 0;
    User_free_list(&found);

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
