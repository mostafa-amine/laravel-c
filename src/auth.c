#include "cradle.h"

#include <crypt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>

#define SESSION_COOKIE "cradle_session"
#define SESSION_SECONDS (60 * 60 * 24 * 30)  // 30 days

static Db *auth_db;

void auth_init(Db *db) {
    auth_db = db;
    if (db_run(db, "CREATE TABLE IF NOT EXISTS sessions ("
                   "id TEXT PRIMARY KEY, "
                   "user_id INTEGER NOT NULL, "
                   "expires_at INTEGER NOT NULL)") < 0)
        exit(1);
    db_run(db, "DELETE FROM sessions WHERE expires_at <= unixepoch()");
}

// ---- Passwords (yescrypt, the same kind Linux uses for its own logins) ------

int auth_hash_password(const char *password, char out[CRADLE_HASH_SIZE]) {
    char salt[CRYPT_GENSALT_OUTPUT_SIZE];
    if (!crypt_gensalt_rn("$y$", 0, NULL, 0, salt, sizeof salt)) return -1;

    struct crypt_data *data = calloc(1, sizeof *data);
    if (!data) return -1;
    const char *hash = crypt_r(password, salt, data);
    int ok = hash && hash[0] != '*' && strlen(hash) < CRADLE_HASH_SIZE;
    if (ok) strcpy(out, hash);
    free(data);
    return ok ? 0 : -1;
}

int auth_check_password(const char *password, const char *hash) {
    if (!password || !hash || !*hash) return 0;
    struct crypt_data *data = calloc(1, sizeof *data);
    if (!data) return 0;
    const char *again = crypt_r(password, hash, data);

    // Compare every byte, so the time taken doesn't hint at how close a guess was.
    int same = again && again[0] != '*' && strlen(again) == strlen(hash);
    if (same) {
        unsigned char diff = 0;
        for (size_t i = 0; hash[i]; i++) diff |= (unsigned char)(again[i] ^ hash[i]);
        same = diff == 0;
    }
    free(data);
    return same;
}

// ---- Sessions --------------------------------------------------------------

static int new_session_id(char out[65]) {
    unsigned char bytes[32];
    if (getrandom(bytes, sizeof bytes, 0) != (ssize_t)sizeof bytes) return -1;
    for (size_t i = 0; i < sizeof bytes; i++) sprintf(out + i * 2, "%02x", bytes[i]);
    return 0;
}

void auth_login(Request *req, Response *res, long long user_id) {
    // A fresh id on every login, so an id someone saw before logging in is useless.
    const char *old = req_cookie(req, SESSION_COOKIE);
    if (old) db_run(auth_db, "DELETE FROM sessions WHERE id = ?", old);

    char id[65], user[32], seconds[32];
    if (new_session_id(id) != 0) {
        res->status = 500;
        return;
    }
    snprintf(user, sizeof user, "%lld", user_id);
    snprintf(seconds, sizeof seconds, "%d", SESSION_SECONDS);
    db_run(auth_db, "INSERT INTO sessions (id, user_id, expires_at) VALUES (?, ?, unixepoch() + ?)",
           id, user, seconds);
    res_cookie(res, SESSION_COOKIE, id, SESSION_SECONDS);
    req->user_id = user_id;
}

void auth_logout(Request *req, Response *res) {
    const char *id = req_cookie(req, SESSION_COOKIE);
    if (id) db_run(auth_db, "DELETE FROM sessions WHERE id = ?", id);
    res_cookie(res, SESSION_COOKIE, "", 0);
    req->user_id = 0;
}

void auth_session(Request *req, Response *res, Next *next) {
    req->user_id = 0;
    const char *id = req_cookie(req, SESSION_COOKIE);
    if (id) {
        Rows *rows = db_select(auth_db,
            "SELECT user_id FROM sessions WHERE id = ? AND expires_at > unixepoch()", id);
        const char *user = rows_get(rows, 0, "user_id");
        if (user) req->user_id = atoll(user);
        rows_free(rows);
    }
    next_run(next, req, res);
}

void auth_required(Request *req, Response *res, Next *next) {
    if (req->user_id == 0) {
        res_redirect(res, "/login");
        return;
    }
    next_run(next, req, res);
}
