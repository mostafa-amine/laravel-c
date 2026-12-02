# Laravel C

A just-for-fun, Laravel-style web framework written in C.

## Run

    make run

Then open http://localhost:8080. The example app is a tiny blog: register, log in, write posts.

## Test

    make test

Runs the framework's unit tests, then starts the example app and uses it like a browser would.
Everything is built with the crash checker (AddressSanitizer) switched on.

## Layout

- `src/` — the framework (`laravel_c.h` is everything an app uses)
- `app/` — the example app: pages, middleware and routes
- `views/` — the example app's page templates
- `database/migrations/` — the example app's tables, run in name order at startup
- `tests/` — unit tests (`unit.c`) and the full-app test (`app.sh`)
- `vendor/sqlite/` — SQLite 3.54.1, unchanged

## A taste

```c
router_use(router, auth_session);
router_get(router, "/posts/{id}", show_post);
route_use(router_post(router, "/posts", create_post), auth_required);

static void show_post(Request *req, Response *res) {
    Rows *post = db_select(db, "SELECT title FROM posts WHERE id = ?", req_param(req, "id"));
    view(res, "post", "title", rows_get(post, 0, "title"), NULL);
    rows_free(post);
}
```

Models describe a table once; `MODEL()` writes the struct and the code to load and save it:

```c
#define Post_FIELDS(X) X(INT, id) X(INT, user_id) X(TEXT, title) X(TEXT, body)
MODEL(Post, posts)

Post *post = Post_find(db, 1);             // NULL when there's no such row
text_set(&post->title, "New title");
Post_save(db, post);                       // UPDATE (or INSERT when id is 0)
PostList mine = model_where(Post, db, "user_id = ? ORDER BY id DESC", user_id);
```

A misspelled field (`post->titel`) stops the build instead of showing a blank page.

Views use Blade-like tags: `{{ value }}` (made safe for HTML), `{!! value !!}` (as-is),
`@include(partials/header)` and `@if(value) ... @else ... @endif`.

## Roadmap

1. [x] Answer one page
2. [x] Different pages for different web addresses, plus middleware
3. [x] Page templates
4. [x] Reading forms and query values
5. [x] Cookies
6. [x] Save and read data (SQLite, with migrations)
7. [x] Log in (hashed passwords, sessions)

8. [x] Models: find, all, where, save, delete

Next ideas: links between models (`post->author`), loops in views, serving files (CSS, images),
more than one visitor at a time, and form protection tokens (CSRF).
