#include "laravel_c.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sqlite3.h"

const char DB_END[] = "";

Db *db_open(const char *path) {
    sqlite3 *db = NULL;
    if (sqlite3_open(path, &db) != SQLITE_OK) {
        fprintf(stderr, "laravel-c: can't open database %s: %s\n", path, sqlite3_errmsg(db));
        exit(1);
    }
    sqlite3_busy_timeout(db, 5000);
    sqlite3_exec(db, "PRAGMA foreign_keys = ON; PRAGMA journal_mode = WAL;", NULL, NULL, NULL);
    return db;
}

void db_close(Db *db) {
    sqlite3_close(db);
}

long long db_last_id(Db *db) {
    return sqlite3_last_insert_rowid(db);
}

// Prepares `sql` and fills each ? from args. Returns NULL (and prints why) on error.
static sqlite3_stmt *prepare(Db *db, const char *sql, const char *args[]) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        fprintf(stderr, "laravel-c: SQL error: %s\n  in: %s\n", sqlite3_errmsg(db), sql);
        return NULL;
    }
    int given = 0;
    while (args[given] != DB_END) given++;
    int wanted = sqlite3_bind_parameter_count(stmt);
    if (given != wanted) {
        fprintf(stderr, "laravel-c: SQL wants %d values but got %d\n  in: %s\n", wanted, given, sql);
        sqlite3_finalize(stmt);
        return NULL;
    }
    for (int i = 0; i < given; i++) {
        if (args[i]) sqlite3_bind_text(stmt, i + 1, args[i], -1, SQLITE_TRANSIENT);
        else sqlite3_bind_null(stmt, i + 1);
    }
    return stmt;
}

static char *copy(const char *text) {
    if (!text) return NULL;
    char *out = strdup(text);
    if (!out) { perror("strdup"); abort(); }
    return out;
}

Rows *db_select_args(Db *db, const char *sql, const char *args[]) {
    sqlite3_stmt *stmt = prepare(db, sql, args);
    if (!stmt) return NULL;

    Rows *rows = calloc(1, sizeof *rows);
    if (!rows) { perror("calloc"); abort(); }
    rows->cols = sqlite3_column_count(stmt);
    rows->names = calloc((size_t)rows->cols + 1, sizeof(char *));
    if (!rows->names) { perror("calloc"); abort(); }
    for (int c = 0; c < rows->cols; c++) rows->names[c] = copy(sqlite3_column_name(stmt, c));

    int cap = 0, rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (rows->count == cap) {
            cap = cap ? cap * 2 : 16;
            char **cells = realloc(rows->cells, (size_t)cap * (size_t)rows->cols * sizeof(char *) + 1);
            if (!cells) { perror("realloc"); abort(); }
            rows->cells = cells;
        }
        for (int c = 0; c < rows->cols; c++)
            rows->cells[rows->count * rows->cols + c] =
                copy((const char *)sqlite3_column_text(stmt, c));
        rows->count++;
    }
    if (rc != SQLITE_DONE) {
        fprintf(stderr, "laravel-c: SQL error: %s\n  in: %s\n", sqlite3_errmsg(db), sql);
        sqlite3_finalize(stmt);
        rows_free(rows);
        return NULL;
    }
    sqlite3_finalize(stmt);
    return rows;
}

long long db_run_args(Db *db, const char *sql, const char *args[]) {
    sqlite3_stmt *stmt = prepare(db, sql, args);
    if (!stmt) return -1;
    int rc;
    while ((rc = sqlite3_step(stmt)) == SQLITE_ROW) {}
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        fprintf(stderr, "laravel-c: SQL error: %s\n  in: %s\n", sqlite3_errmsg(db), sql);
        return -1;
    }
    return sqlite3_changes64(db);
}

const char *rows_get(const Rows *rows, int row, const char *col) {
    if (!rows || row < 0 || row >= rows->count) return NULL;
    for (int c = 0; c < rows->cols; c++)
        if (strcmp(rows->names[c], col) == 0) return rows->cells[row * rows->cols + c];
    return NULL;
}

void rows_free(Rows *rows) {
    if (!rows) return;
    for (int i = 0; i < rows->count * rows->cols; i++) free(rows->cells[i]);
    for (int c = 0; c < rows->cols; c++) free(rows->names[c]);
    free(rows->cells);
    free(rows->names);
    free(rows);
}

// ---- Migrations ------------------------------------------------------------

static int is_sql(const struct dirent *entry) {
    size_t len = strlen(entry->d_name);
    return len > 4 && strcmp(entry->d_name + len - 4, ".sql") == 0;
}

static char *read_all(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    Buf buf = {0};
    char chunk[4096];
    size_t n;
    while ((n = fread(chunk, 1, sizeof chunk, file)) > 0) buf_writen(&buf, chunk, n);
    fclose(file);
    if (!buf.data) buf_write(&buf, "");
    return buf.data;
}

int db_migrate(Db *db, const char *dir) {
    if (db_run(db, "CREATE TABLE IF NOT EXISTS migrations ("
                   "name TEXT PRIMARY KEY, ran_at INTEGER NOT NULL DEFAULT (unixepoch()))") < 0)
        return -1;

    struct dirent **entries = NULL;
    int count = scandir(dir, &entries, is_sql, alphasort);
    if (count < 0) {
        fprintf(stderr, "laravel-c: can't read migrations folder %s\n", dir);
        return -1;
    }

    int result = 0;
    for (int i = 0; i < count; i++) {
        const char *name = entries[i]->d_name;
        if (result == 0) {
            Rows *done = db_select(db, "SELECT 1 FROM migrations WHERE name = ?", name);
            int already = done && done->count > 0;
            rows_free(done);
            if (!already) {
                char path[1024];
                snprintf(path, sizeof path, "%s/%s", dir, name);
                char *sql = read_all(path);
                char *error = NULL;
                if (!sql
                    || sqlite3_exec(db, "BEGIN", NULL, NULL, &error) != SQLITE_OK
                    || sqlite3_exec(db, sql, NULL, NULL, &error) != SQLITE_OK
                    || db_run(db, "INSERT INTO migrations (name) VALUES (?)", name) < 0
                    || sqlite3_exec(db, "COMMIT", NULL, NULL, &error) != SQLITE_OK) {
                    fprintf(stderr, "laravel-c: migration %s failed: %s\n", name,
                            error ? error : "can't read the file");
                    sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
                    result = -1;
                } else {
                    printf("Migrated: %s\n", name);
                }
                sqlite3_free(error);
                free(sql);
            }
        }
        free(entries[i]);
    }
    free(entries);
    return result;
}
