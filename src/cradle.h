// cradle: a small Laravel-style web framework in C.
#ifndef CRADLE_H
#define CRADLE_H

#include <stddef.h>

#define CRADLE_MAX_PARAMS     8
#define CRADLE_MAX_SEGMENTS   16
#define CRADLE_MAX_MIDDLEWARE 8
#define CRADLE_MAX_HEADERS    48
#define CRADLE_MAX_FIELDS     64
#define CRADLE_MAX_COOKIES    24

// ---- Text buffer -----------------------------------------------------------

// A piece of text that grows as you add to it.
typedef struct {
    char *data;  // always ends with '\0' once something is written
    size_t len, cap;
} Buf;

void buf_write(Buf *buf, const char *text);
void buf_writen(Buf *buf, const char *text, size_t n);
void buf_printf(Buf *buf, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void buf_escape(Buf *buf, const char *text);  // made safe to put inside HTML
void buf_free(Buf *buf);

// ---- Request ---------------------------------------------------------------

typedef struct {
    const char *name;
    const char *value;
} Pair;

typedef struct {
    char method[8];     // "GET"
    const char *path;   // "/users/42" (as sent, before decoding)
    const char *body;   // raw body bytes, body_len long
    size_t body_len;
    long long user_id;  // the logged-in user, or 0 for a guest (set by auth_session)

    Pair params[CRADLE_MAX_PARAMS];    int param_count;   // from the route: {id}
    Pair headers[CRADLE_MAX_HEADERS];  int header_count;
    Pair fields[CRADLE_MAX_FIELDS];    int field_count;   // query string + form body
    Pair cookies[CRADLE_MAX_COOKIES];  int cookie_count;

    char *raw;          // the whole request as received; the pairs point into it
    char segbuf[1024];  // decoded path segments; params point into it
} Request;

const char *req_param(const Request *req, const char *name);   // route {name}
const char *req_input(const Request *req, const char *name);   // form field or ?name=
const char *req_header(const Request *req, const char *name);  // any letter case
const char *req_cookie(const Request *req, const char *name);
// Each returns NULL when the value is absent.

// ---- Response --------------------------------------------------------------

typedef struct {
    int status;                // 200 unless you change it
    const char *content_type;  // "text/plain; charset=utf-8" unless you change it
    Buf body;
    Buf headers;               // extra header lines, added with res_header()
} Response;

void res_write(Response *res, const char *text);
void res_printf(Response *res, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void res_header(Response *res, const char *name, const char *value);
void res_redirect(Response *res, const char *url);
// max_age is in seconds; 0 deletes the cookie. Cookies are HttpOnly and SameSite=Lax.
void res_cookie(Response *res, const char *name, const char *value, int max_age);

// ---- Views -----------------------------------------------------------------

// Renders views/<name>.html as the page. After the name come key/value pairs,
// then NULL:  view(res, "home", "name", "Amine", "count", "3", NULL);
//
// Inside a view:
//   {{ key }}            the value, made safe for HTML
//   {!! key !!}          the value as-is (for HTML you built yourself)
//   @include(partials/nav)
//   @if(key) ... @else ... @endif   (true when the value is set and not empty)
void view(Response *res, const char *name, ...);

// ---- Routing ---------------------------------------------------------------

typedef struct Router Router;
typedef struct Route Route;
typedef struct Next Next;

typedef void (*Handler)(Request *req, Response *res);

// A middleware either answers itself, or calls next_run() to pass the request on.
typedef void (*Middleware)(Request *req, Response *res, Next *next);
void next_run(Next *next, Request *req, Response *res);

Router *router_new(void);
void router_free(Router *router);

// Patterns look like "/", "/users/{id}" or "/posts/{slug?}" (optional, last only).
Route *router_get(Router *router, const char *pattern, Handler handler);
Route *router_post(Router *router, const char *pattern, Handler handler);
Route *router_add(Router *router, const char *method, const char *pattern, Handler handler);

void router_use(Router *router, Middleware mw);  // runs on every request
Route *route_use(Route *route, Middleware mw);   // runs on this route only

void router_dispatch(Router *router, Request *req, Response *res);

// ---- Database (SQLite) -----------------------------------------------------

typedef struct sqlite3 Db;

typedef struct {
    int count;     // rows
    int cols;
    char **names;  // column names
    char **cells;  // count * cols values; NULL for SQL NULL
} Rows;

Db *db_open(const char *path);  // stops the app when the file can't be opened
void db_close(Db *db);

// Runs every .sql file in `dir` that hasn't run yet, in name order.
int db_migrate(Db *db, const char *dir);

// Values for each ? in the SQL come after it, as text (NULL means SQL NULL):
//   Rows *rows = db_select(db, "SELECT * FROM posts WHERE id = ?", id);
//   db_run(db, "INSERT INTO posts (title) VALUES (?)", title);
#define db_select(db, sql, ...) db_select_args(db, sql, (const char *[]){__VA_ARGS__ __VA_OPT__(,) DB_END})
#define db_run(db, sql, ...)    db_run_args(db, sql, (const char *[]){__VA_ARGS__ __VA_OPT__(,) DB_END})

Rows *db_select_args(Db *db, const char *sql, const char *args[]);  // NULL on error
long long db_run_args(Db *db, const char *sql, const char *args[]); // rows changed, or -1
long long db_last_id(Db *db);

const char *rows_get(const Rows *rows, int row, const char *col);  // NULL if absent
void rows_free(Rows *rows);

extern const char DB_END[];  // marks the end of the values; you don't pass it yourself

// ---- Login -----------------------------------------------------------------

#define CRADLE_HASH_SIZE 128

void auth_init(Db *db);  // creates the sessions table

// Turns a password into a safe-to-store hash. Returns 0 on success.
int auth_hash_password(const char *password, char out[CRADLE_HASH_SIZE]);
int auth_check_password(const char *password, const char *hash);  // 1 when it matches

void auth_login(Request *req, Response *res, long long user_id);
void auth_logout(Request *req, Response *res);

// Middleware. auth_session goes on every request (router_use) and fills
// req->user_id. auth_required sends guests to /login.
void auth_session(Request *req, Response *res, Next *next);
void auth_required(Request *req, Response *res, Next *next);

// ---- Server ----------------------------------------------------------------

int cradle_serve(Router *router, int port);

// Used inside the framework; apps don't need these.
void res_init(Response *res);
void res_free(Response *res);
void url_decode(char *text, int plus_is_space);  // decodes %20 (and '+' in forms) in place
int cradle_parse_request(char *raw, size_t len, Request *req);  // 0 when valid
size_t cradle_head_length(const char *raw, size_t len);        // 0 until the head is complete
long long cradle_content_length(const char *raw, size_t head_len);  // -1 when not usable

#endif
