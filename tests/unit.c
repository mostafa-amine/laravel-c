// Unit tests for the Laravel C framework. Run with `make test` (from the tests/ folder,
// so views resolve to tests/views).
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include "check.h"
#include "laravel_c.h"

// ---- Helpers ---------------------------------------------------------------

// Parses `text` as a request. The caller frees req->raw.
static int parse(const char *text, Request *req) {
    *req = (Request){0};
    req->raw = strdup(text);
    return lc_parse_request(req->raw, strlen(text), req);
}

// Sends `text` through the router and returns the response. Caller frees both.
static void send(Router *router, const char *text, Request *req, Response *res) {
    res_init(res);
    if (parse(text, req) != 0) { res->status = 400; return; }
    router_dispatch(router, req, res);
}

static void done(Request *req, Response *res) {
    free(req->raw);
    res_free(res);
}

// Hides what the framework prints on purpose (expected warnings) while a test runs.
static int saved_out = -1, saved_err = -1;
static void quiet_begin(void) {
    fflush(NULL);
    saved_out = dup(1);
    saved_err = dup(2);
    int null = open("/dev/null", O_WRONLY);
    dup2(null, 1);
    dup2(null, 2);
    close(null);
}
static void quiet_end(void) {
    fflush(NULL);
    dup2(saved_out, 1);
    dup2(saved_err, 2);
    close(saved_out);
    close(saved_err);
}

// Runs `fn` in a child process and returns its exit code (for setup errors that exit).
static int exit_code_of(void (*fn)(void)) {
    fflush(NULL);
    pid_t pid = fork();
    if (pid == 0) {
        quiet_begin();
        fn();
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

// ---- Step 4: reading requests and forms -------------------------------------

static void parses_method_path_and_query(void) {
    Request req;
    CHECK(parse("GET /search?q=hello+world&tag=a%26b&empty= HTTP/1.1\r\nHost: x\r\n\r\n", &req) == 0);
    CHECK_STR(req.method, "GET");
    CHECK_STR(req.path, "/search");
    CHECK_STR(req_input(&req, "q"), "hello world");
    CHECK_STR(req_input(&req, "tag"), "a&b");
    CHECK_STR(req_input(&req, "empty"), "");
    CHECK(req_input(&req, "missing") == NULL);
    free(req.raw);
}

static void form_body_wins_over_query(void) {
    Request req;
    CHECK(parse("POST /save?name=fromquery&page=2 HTTP/1.1\r\n"
                "Content-Type: application/x-www-form-urlencoded\r\n"
                "Content-Length: 25\r\n\r\n"
                "name=from+form&note=a%2Bb", &req) == 0);
    CHECK_STR(req_input(&req, "name"), "from form");
    CHECK_STR(req_input(&req, "page"), "2");
    CHECK_STR(req_input(&req, "note"), "a+b");
    free(req.raw);
}

static void non_form_body_is_left_alone(void) {
    Request req;
    CHECK(parse("POST /api HTTP/1.1\r\nContent-Type: application/json\r\n\r\n{\"a\":1}", &req) == 0);
    CHECK(req_input(&req, "a") == NULL);
    CHECK(req.body_len == 7);
    CHECK(strncmp(req.body, "{\"a\":1}", 7) == 0);
    free(req.raw);
}

static void headers_ignore_letter_case(void) {
    Request req;
    CHECK(parse("GET / HTTP/1.1\r\nX-Thing:   spaced value  \r\n\r\n", &req) == 0);
    CHECK_STR(req_header(&req, "x-thing"), "spaced value");
    CHECK_STR(req_header(&req, "X-THING"), "spaced value");
    CHECK(req_header(&req, "Other") == NULL);
    free(req.raw);
}

static void refuses_broken_requests(void) {
    Request req;
    const char *broken[] = {
        "GET /\r\n\r\n",                         // no HTTP version
        "GET nope HTTP/1.1\r\n\r\n",             // address must start with /
        "GET / HTTP/1.1\r\nNoColon\r\n\r\n",     // header without ':'
        "GET / HTTP/1.1\r\nHost: x\r\n",         // head never ends
        "LONGMETHOD / HTTP/1.1\r\n\r\n",         // method too long
        "GET / FTP/1.0\r\n\r\n",                 // not HTTP
    };
    for (size_t i = 0; i < sizeof broken / sizeof *broken; i++) {
        CHECK(parse(broken[i], &req) != 0);
        free(req.raw);
    }
}

static void reads_content_length(void) {
    const char *a = "POST / HTTP/1.1\r\ncontent-length: 12\r\n\r\n";
    CHECK(lc_content_length(a, strlen(a)) == 12);
    const char *b = "GET / HTTP/1.1\r\n\r\n";
    CHECK(lc_content_length(b, strlen(b)) == 0);
    const char *c = "POST / HTTP/1.1\r\nContent-Length: -5\r\n\r\n";
    CHECK(lc_content_length(c, strlen(c)) == -1);
    const char *d = "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n";
    CHECK(lc_content_length(d, strlen(d)) == -1);
    CHECK(lc_head_length("GET / HTTP/1.1\r\n", 16) == 0);
}

// ---- Step 2: routes and middleware ------------------------------------------

static void say_home(Request *req, Response *res) { (void)req; res_write(res, "home"); }
static void say_user(Request *req, Response *res) { res_printf(res, "user %s", req_param(req, "id")); }
static void say_post(Request *req, Response *res) {
    const char *slug = req_param(req, "slug");
    res_printf(res, "post %s", slug ? slug : "(all)");
}
static void say_saved(Request *req, Response *res) { (void)req; res_write(res, "saved"); }
static void say_new(Request *req, Response *res) { (void)req; res_write(res, "new form"); }

static Router *test_router(void) {
    Router *router = router_new();
    router_get(router, "/", say_home);
    router_get(router, "/users/new", say_new);
    router_get(router, "/users/{id}", say_user);
    router_get(router, "/posts/{slug?}", say_post);
    router_post(router, "/save", say_saved);
    return router;
}

static void expect(Router *router, const char *request, int status, const char *body) {
    Request req;
    Response res;
    send(router, request, &req, &res);
    if (res.status != status || strcmp(res.body.data ? res.body.data : "", body) != 0) {
        checks_failed++;
        fprintf(stderr, "  FAIL %s\n    got %d \"%s\", expected %d \"%s\"\n", request, res.status,
                res.body.data ? res.body.data : "", status, body);
    }
    checks_run++;
    done(&req, &res);
}

static void routes_match_addresses(void) {
    Router *router = test_router();
    expect(router, "GET / HTTP/1.1\r\n\r\n", 200, "home");
    expect(router, "GET /users/42 HTTP/1.1\r\n\r\n", 200, "user 42");
    expect(router, "GET /users/42/ HTTP/1.1\r\n\r\n", 200, "user 42");
    expect(router, "GET /users/new HTTP/1.1\r\n\r\n", 200, "new form");  // first match wins
    expect(router, "GET /users/hello%20there HTTP/1.1\r\n\r\n", 200, "user hello there");
    expect(router, "GET /users/a+b HTTP/1.1\r\n\r\n", 200, "user a+b");  // + is literal in paths
    expect(router, "GET /posts HTTP/1.1\r\n\r\n", 200, "post (all)");
    expect(router, "GET /posts/first HTTP/1.1\r\n\r\n", 200, "post first");
    expect(router, "GET /users/42/extra HTTP/1.1\r\n\r\n", 404, "Not Found\n");
    expect(router, "GET /users HTTP/1.1\r\n\r\n", 404, "Not Found\n");
    expect(router, "GET /save HTTP/1.1\r\n\r\n", 404, "Not Found\n");  // wrong method
    expect(router, "POST /save HTTP/1.1\r\n\r\n", 200, "saved");
    router_free(router);
}

static Buf trace;

static void mw_global(Request *req, Response *res, Next *next) {
    buf_write(&trace, "global>");
    next_run(next, req, res);
    buf_write(&trace, "<global");
}
static void mw_route(Request *req, Response *res, Next *next) {
    buf_write(&trace, "route>");
    next_run(next, req, res);
}
static void mw_stop(Request *req, Response *res, Next *next) {
    (void)req; (void)next;
    buf_write(&trace, "stop");
    res->status = 403;
}
static void traced(Request *req, Response *res) { (void)req; (void)res; buf_write(&trace, "page"); }

static void middleware_runs_in_order(void) {
    Router *router = router_new();
    router_use(router, mw_global);
    route_use(router_get(router, "/open", traced), mw_route);
    route_use(route_use(router_get(router, "/closed", traced), mw_route), mw_stop);

    Request req;
    Response res;
    send(router, "GET /open HTTP/1.1\r\n\r\n", &req, &res);
    CHECK_STR(trace.data, "global>route>page<global");
    done(&req, &res);

    buf_free(&trace);
    send(router, "GET /closed HTTP/1.1\r\n\r\n", &req, &res);
    CHECK_STR(trace.data, "global>route>stop<global");
    CHECK(res.status == 403);
    done(&req, &res);

    buf_free(&trace);
    send(router, "GET /missing HTTP/1.1\r\n\r\n", &req, &res);
    CHECK_STR(trace.data, "global><global");  // global middleware sees 404s too
    CHECK(res.status == 404);
    done(&req, &res);

    buf_free(&trace);
    router_free(router);
}

static void bad_optional(void) { router_get(router_new(), "/a/{b?}/c", say_home); }
static void empty_param(void) { router_get(router_new(), "/a/{}", say_home); }
static void no_slash(void) { router_get(router_new(), "a", say_home); }
static void unclosed_param(void) { router_get(router_new(), "/a/{b", say_home); }

static void bad_routes_stop_the_app(void) {
    CHECK(exit_code_of(bad_optional) == 1);
    CHECK(exit_code_of(empty_param) == 1);
    CHECK(exit_code_of(no_slash) == 1);
    CHECK(exit_code_of(unclosed_param) == 1);
}

// ---- Step 5: responses and cookies ------------------------------------------

static void responses_carry_headers_and_cookies(void) {
    Response res;
    res_init(&res);
    res_header(&res, "X-Test", "yes");
    res_cookie(&res, "theme", "dark", 3600);
    quiet_begin();
    res_header(&res, "X-Bad", "a\r\nSet-Cookie: evil=1");  // dropped: would add a header
    res_cookie(&res, "bad", "a;b", 60);                      // dropped: ; would add a setting
    quiet_end();
    res_redirect(&res, "/next");
    CHECK(res.status == 302);
    CHECK_HAS(res.headers.data, "X-Test: yes\r\n");
    CHECK_HAS(res.headers.data, "Set-Cookie: theme=dark; Path=/; Max-Age=3600; HttpOnly; SameSite=Lax\r\n");
    CHECK_HAS(res.headers.data, "Location: /next\r\n");
    CHECK(strstr(res.headers.data, "evil") == NULL);
    CHECK(strstr(res.headers.data, "bad=") == NULL);
    res_free(&res);
}

static void reads_cookies(void) {
    Request req;
    CHECK(parse("GET / HTTP/1.1\r\nCookie: a=1; theme=dark;  spaced = yes \r\n\r\n", &req) == 0);
    CHECK_STR(req_cookie(&req, "a"), "1");
    CHECK_STR(req_cookie(&req, "theme"), "dark");
    CHECK_STR(req_cookie(&req, "spaced"), "yes");
    CHECK(req_cookie(&req, "none") == NULL);
    free(req.raw);
}

static void escapes_html(void) {
    Buf buf = {0};
    buf_escape(&buf, "<a href=\"x\">Tom & Jerry's</a>");
    CHECK_STR(buf.data, "&lt;a href=&quot;x&quot;&gt;Tom &amp; Jerry&#39;s&lt;/a&gt;");
    buf_free(&buf);
}

// ---- Step 3: views -----------------------------------------------------------

static void views_fill_in_values(void) {
    Response res;
    res_init(&res);
    view(&res, "greet", "name", "<b>Sam</b>", "html", "<i>ok</i>", NULL);
    CHECK(res.status == 200);
    CHECK_STR(res.content_type, "text/html; charset=utf-8");
    CHECK_STR(res.body.data,
              "Hello &lt;b&gt;Sam&lt;/b&gt;! Raw: <i>ok</i>. Mail me@example.com {nope}\n");
    res_free(&res);
}

static void views_include_others(void) {
    Response res;
    res_init(&res);
    view(&res, "include", "name", "Sam", NULL);
    CHECK_STR(res.body.data, "<p>[Sam]</p>");
    res_free(&res);
}

static void views_choose_with_if(void) {
    Response res;
    res_init(&res);
    view(&res, "ifs", "a", "yes", "b", "", NULL);
    CHECK_STR(res.body.data, "A| not-B| A-only| shown");  // text after @else is kept as written
    res_free(&res);

    res_init(&res);
    view(&res, "ifs", "a", "yes", "b", "yes", NULL);
    CHECK_STR(res.body.data, "A|B|AB|hidden");
    res_free(&res);
}

static void views_fail_safely(void) {
    quiet_begin();
    Response res;

    res_init(&res);
    view(&res, "does_not_exist", NULL);
    CHECK(res.status == 500);
    res_free(&res);

    res_init(&res);
    view(&res, "../unit", NULL);  // may not leave the views folder
    CHECK(res.status == 500);
    res_free(&res);

    res_init(&res);
    view(&res, "loop", NULL);     // includes itself forever
    CHECK(res.status == 500);
    res_free(&res);

    res_init(&res);
    view(&res, "unclosed", "a", "yes", NULL);
    CHECK(res.status == 200);
    res_free(&res);

    quiet_end();
}

// ---- Step 6: database ----------------------------------------------------------

static void database_reads_and_writes(void) {
    Db *db = db_open(":memory:");
    CHECK(db_run(db, "CREATE TABLE notes (id INTEGER PRIMARY KEY, text TEXT, extra TEXT)") == 0);
    CHECK(db_run(db, "INSERT INTO notes (text, extra) VALUES (?, ?)", "first", NULL) == 1);
    CHECK(db_last_id(db) == 1);
    CHECK(db_run(db, "INSERT INTO notes (text) VALUES (?)", "'); DROP TABLE notes; --") == 1);

    Rows *rows = db_select(db, "SELECT id, text, extra FROM notes ORDER BY id");
    CHECK(rows && rows->count == 2);
    CHECK_STR(rows_get(rows, 0, "text"), "first");
    CHECK(rows_get(rows, 0, "extra") == NULL);  // SQL NULL
    CHECK_STR(rows_get(rows, 1, "text"), "'); DROP TABLE notes; --");  // stored as plain text
    CHECK(rows_get(rows, 0, "nope") == NULL);
    CHECK(rows_get(rows, 5, "text") == NULL);
    rows_free(rows);

    rows = db_select(db, "SELECT text FROM notes WHERE id = ?", "2");  // text "2" matches number 2
    CHECK(rows && rows->count == 1);
    rows_free(rows);

    quiet_begin();
    CHECK(db_run(db, "INSERT INTO notes (text) VALUES (?)") == -1);            // value missing
    CHECK(db_run(db, "INSERT INTO notes (text) VALUES (?)", "a", "b") == -1);  // one too many
    CHECK(db_select(db, "SELEKT nonsense") == NULL);
    quiet_end();

    CHECK(rows_get(NULL, 0, "text") == NULL);
    rows_free(NULL);
    db_close(db);
}

static void write_file(const char *path, const char *text) {
    FILE *file = fopen(path, "w");
    fputs(text, file);
    fclose(file);
}

static void migrations_run_once(void) {
    char dir[] = "/tmp/laravel-c-migrations-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char path[256];
    snprintf(path, sizeof path, "%s/001_a.sql", dir);
    write_file(path, "CREATE TABLE a (id INTEGER);");
    snprintf(path, sizeof path, "%s/002_b.sql", dir);
    write_file(path, "CREATE TABLE b (id INTEGER); INSERT INTO b VALUES (1);");
    snprintf(path, sizeof path, "%s/notes.txt", dir);
    write_file(path, "not a migration");

    quiet_begin();
    Db *db = db_open(":memory:");
    CHECK(db_migrate(db, dir) == 0);
    CHECK(db_migrate(db, dir) == 0);  // second time: nothing new to run
    Rows *rows = db_select(db, "SELECT count(*) AS n FROM b");
    CHECK_STR(rows_get(rows, 0, "n"), "1");  // not inserted twice
    rows_free(rows);

    // A broken migration is undone completely and stops the rest.
    snprintf(path, sizeof path, "%s/003_broken.sql", dir);
    write_file(path, "CREATE TABLE c (id INTEGER); THIS IS NOT SQL;");
    snprintf(path, sizeof path, "%s/004_after.sql", dir);
    write_file(path, "CREATE TABLE d (id INTEGER);");
    CHECK(db_migrate(db, dir) == -1);
    quiet_end();
    rows = db_select(db, "SELECT name FROM sqlite_master WHERE name IN ('c', 'd')");
    CHECK(rows && rows->count == 0);
    rows_free(rows);
    rows = db_select(db, "SELECT name FROM migrations ORDER BY name");
    CHECK(rows && rows->count == 2);
    rows_free(rows);
    db_close(db);

    char command[300];
    snprintf(command, sizeof command, "rm -rf %s", dir);
    CHECK(system(command) == 0);
}

// ---- Models ------------------------------------------------------------------

#define Note_FIELDS(X) X(INT, id) X(INT, stars) X(TEXT, title) X(TEXT, body)
MODEL(Note, notes)

static Db *model_db(void) {
    Db *db = db_open(":memory:");
    db_run(db, "CREATE TABLE notes (id INTEGER PRIMARY KEY, stars INTEGER, title TEXT, body TEXT, "
               "created_at INTEGER NOT NULL DEFAULT (unixepoch()))");
    return db;
}

static void models_save_and_find(void) {
    Db *db = model_db();
    Note *note = Note_new();
    note->stars = 5;
    text_set(&note->title, "First");
    CHECK(note->id == 0);
    CHECK(Note_save(db, note) == 0);
    CHECK(note->id == 1);  // the new id is filled in

    Note *found = Note_find(db, 1);
    CHECK(found != NULL);
    CHECK(found && found->stars == 5);
    CHECK_STR(found ? found->title : NULL, "First");
    CHECK(found && found->body == NULL);  // never set: stays empty (SQL NULL)

    // Saving again updates the same row instead of adding one.
    text_set(&found->title, "First, edited");
    text_set(&found->body, "now with text");
    CHECK(Note_save(db, found) == 0);
    CHECK(found->id == 1);
    Note *again = Note_find(db, 1);
    CHECK_STR(again ? again->title : NULL, "First, edited");
    CHECK_STR(again ? again->body : NULL, "now with text");
    Rows *count = db_select(db, "SELECT count(*) AS n FROM notes");
    CHECK_STR(rows_get(count, 0, "n"), "1");
    rows_free(count);

    // Columns the model doesn't list keep their database defaults.
    Rows *created = db_select(db, "SELECT created_at FROM notes WHERE id = 1");
    CHECK(rows_get(created, 0, "created_at") && atoll(rows_get(created, 0, "created_at")) > 0);
    rows_free(created);

    CHECK(Note_find(db, 99) == NULL);
    Note_free(again);
    Note_free(found);
    Note_free(note);
    Note_free(NULL);
    db_close(db);
}

static void models_list_and_filter(void) {
    Db *db = model_db();
    const char *titles[] = {"b", "a", "c"};
    for (int i = 0; i < 3; i++) {
        Note *note = Note_new();
        note->stars = i + 1;
        text_set(&note->title, titles[i]);
        Note_save(db, note);
        Note_free(note);
    }

    NoteList all = Note_all(db);
    CHECK(all.count == 3);
    CHECK(all.count == 3 && all.items[0].id == 1 && all.items[2].id == 3);  // oldest first
    Note_free_list(&all);
    CHECK(all.items == NULL && all.count == 0);

    NoteList good = model_where(Note, db, "stars >= ? ORDER BY title", "2");
    CHECK(good.count == 2);
    CHECK_STR(good.count == 2 ? good.items[0].title : NULL, "a");
    CHECK_STR(good.count == 2 ? good.items[1].title : NULL, "c");
    Note_free_list(&good);

    NoteList none = model_where(Note, db, "title = ?", "x' OR '1'='1");  // treated as plain text
    CHECK(none.count == 0);
    Note_free_list(&none);

    quiet_begin();
    NoteList broken = model_where(Note, db, "no_such_column = ?", "1");
    quiet_end();
    CHECK(broken.count == 0 && broken.items == NULL);
    Note_free_list(&broken);
    db_close(db);
}

static void models_delete(void) {
    Db *db = model_db();
    Note *note = Note_new();
    text_set(&note->title, "short-lived");
    Note_save(db, note);
    CHECK(Note_delete(db, note) == 0);
    CHECK(Note_find(db, note->id) == NULL);
    CHECK(Note_delete(db, note) == -1);  // already gone

    // Updating a row that no longer exists fails instead of silently doing nothing.
    text_set(&note->title, "ghost");
    CHECK(Note_save(db, note) == -1);
    Note_free(note);
    db_close(db);
}

static void text_set_copies(void) {
    char typed[] = "typed";
    char *field = NULL;
    text_set(&field, typed);
    typed[0] = 'X';  // changing the original doesn't change the field
    CHECK_STR(field, "typed");
    text_set(&field, NULL);
    CHECK(field == NULL);
}

// ---- Step 7: login --------------------------------------------------------------

static void passwords_hash_and_check(void) {
    char a[LC_HASH_SIZE], b[LC_HASH_SIZE];
    CHECK(auth_hash_password("correct horse", a) == 0);
    CHECK(auth_hash_password("correct horse", b) == 0);
    CHECK(strncmp(a, "$y$", 3) == 0);
    CHECK(strcmp(a, b) != 0);  // a fresh random salt each time
    CHECK(strstr(a, "correct") == NULL);
    CHECK(auth_check_password("correct horse", a) == 1);
    CHECK(auth_check_password("correct horse", b) == 1);
    CHECK(auth_check_password("wrong horse", a) == 0);
    CHECK(auth_check_password("", a) == 0);
    CHECK(auth_check_password("correct horse", NULL) == 0);
    CHECK(auth_check_password("correct horse", "") == 0);
    CHECK(auth_check_password("correct horse", "plain text") == 0);
}

static Db *auth_test_db;

static void who_am_i(Request *req, Response *res) { res_printf(res, "user %lld", req->user_id); }
static void do_login(Request *req, Response *res) { auth_login(req, res, 7); }
static void do_logout(Request *req, Response *res) { auth_logout(req, res); }

// Pulls the session id out of a Set-Cookie header. Empty when not found.
static void session_from(const Response *res, char out[65]) {
    out[0] = '\0';
    const char *at = res->headers.data ? strstr(res->headers.data, "laravel_c_session=") : NULL;
    if (at) snprintf(out, 65, "%.64s", at + strlen("laravel_c_session="));
}

static void request_with_session(Router *router, const char *line, const char *session,
                                 Request *req, Response *res) {
    char text[512];
    snprintf(text, sizeof text, "%s HTTP/1.1\r\nCookie: laravel_c_session=%s\r\n\r\n", line, session);
    send(router, text, req, res);
}

static void sessions_log_people_in_and_out(void) {
    auth_test_db = db_open(":memory:");
    auth_init(auth_test_db);

    Router *router = router_new();
    router_use(router, auth_session);
    router_get(router, "/me", who_am_i);
    route_use(router_get(router, "/secret", who_am_i), auth_required);
    router_post(router, "/login", do_login);
    router_post(router, "/logout", do_logout);

    Request req;
    Response res;

    // A guest is sent to the login page.
    send(router, "GET /secret HTTP/1.1\r\n\r\n", &req, &res);
    CHECK(res.status == 302);
    CHECK_HAS(res.headers.data, "Location: /login\r\n");
    done(&req, &res);

    // Logging in hands out a long random session id in a cookie.
    char first[65], second[65];
    send(router, "POST /login HTTP/1.1\r\n\r\n", &req, &res);
    session_from(&res, first);
    CHECK(strlen(first) == 64);
    CHECK_HAS(res.headers.data, "HttpOnly");
    done(&req, &res);

    request_with_session(router, "GET /secret", first, &req, &res);
    CHECK_STR(res.body.data, "user 7");
    done(&req, &res);

    // Logging in again replaces the old session, so the old id stops working.
    request_with_session(router, "POST /login", first, &req, &res);
    session_from(&res, second);
    CHECK(strlen(second) == 64 && strcmp(first, second) != 0);
    done(&req, &res);
    request_with_session(router, "GET /me", first, &req, &res);
    CHECK_STR(res.body.data, "user 0");
    done(&req, &res);

    // A made-up id is a guest.
    request_with_session(router, "GET /me", "0000000000000000000000000000000000000000000000000000000000000000",
                         &req, &res);
    CHECK_STR(res.body.data, "user 0");
    done(&req, &res);

    // An expired session is a guest.
    db_run(auth_test_db, "UPDATE sessions SET expires_at = unixepoch() - 1 WHERE id = ?", second);
    request_with_session(router, "GET /me", second, &req, &res);
    CHECK_STR(res.body.data, "user 0");
    done(&req, &res);
    db_run(auth_test_db, "UPDATE sessions SET expires_at = unixepoch() + 60 WHERE id = ?", second);

    // Logging out ends the session on the server, not just in the browser.
    request_with_session(router, "POST /logout", second, &req, &res);
    CHECK_HAS(res.headers.data, "laravel_c_session=; Path=/; Max-Age=0");
    done(&req, &res);
    request_with_session(router, "GET /me", second, &req, &res);
    CHECK_STR(res.body.data, "user 0");
    done(&req, &res);

    router_free(router);
    db_close(auth_test_db);
}

// -------------------------------------------------------------------------------

int main(void) {
    printf("Reading requests and forms\n");
    RUN(parses_method_path_and_query);
    RUN(form_body_wins_over_query);
    RUN(non_form_body_is_left_alone);
    RUN(headers_ignore_letter_case);
    RUN(refuses_broken_requests);
    RUN(reads_content_length);

    printf("Routes and middleware\n");
    RUN(routes_match_addresses);
    RUN(middleware_runs_in_order);
    RUN(bad_routes_stop_the_app);

    printf("Responses and cookies\n");
    RUN(responses_carry_headers_and_cookies);
    RUN(reads_cookies);
    RUN(escapes_html);

    printf("Views\n");
    RUN(views_fill_in_values);
    RUN(views_include_others);
    RUN(views_choose_with_if);
    RUN(views_fail_safely);

    printf("Database\n");
    RUN(database_reads_and_writes);
    RUN(migrations_run_once);

    printf("Models\n");
    RUN(models_save_and_find);
    RUN(models_list_and_filter);
    RUN(models_delete);
    RUN(text_set_copies);

    printf("Login\n");
    RUN(passwords_hash_and_check);
    RUN(sessions_log_people_in_and_out);

    printf("\n%d checks, %d failed\n", checks_run, checks_failed);
    return checks_failed ? 1 : 0;
}
