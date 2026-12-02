// The shared part of models; MODEL() in laravel_c.h writes the rest per model.
#include "laravel_c.h"

#include <stdio.h>
#include <string.h>

void text_set(char **field, const char *value) {
    char *copy = NULL;
    if (value) {
        copy = strdup(value);
        if (!copy) { perror("strdup"); abort(); }
    }
    free(*field);
    *field = copy;
}

void model_load_INT(long long *field, const char *cell) { *field = cell ? atoll(cell) : 0; }
void model_load_TEXT(char **field, const char *cell) { text_set(field, cell); }

const char *model_dump_INT(long long value, char space[32]) {
    snprintf(space, 32, "%lld", value);
    return space;
}
const char *model_dump_TEXT(const char *value, char space[32]) {
    (void)space;
    return value;
}

void model_free_INT(long long *field) { (void)field; }
void model_free_TEXT(char **field) { text_set(field, NULL); }

static void write_names(Buf *sql, const char *const names[], int count, const char *skip,
                        const char *after_each) {
    int first = 1;
    for (int i = 0; i < count; i++) {
        if (skip && strcmp(names[i], skip) == 0) continue;
        if (!first) buf_write(sql, ", ");
        buf_write(sql, names[i]);
        buf_write(sql, after_each);
        first = 0;
    }
}

// Table and column names come from MODEL() in the code, never from visitors.
Rows *model_select(Db *db, const char *table, const char *const names[], int count,
                   const char *where, const char *args[]) {
    Buf sql = {0};
    buf_write(&sql, "SELECT ");
    write_names(&sql, names, count, NULL, "");
    buf_printf(&sql, " FROM %s", table);
    if (where) buf_printf(&sql, " WHERE %s", where);
    else buf_write(&sql, " ORDER BY id");
    Rows *rows = db_select_args(db, sql.data, args);
    buf_free(&sql);
    return rows;
}

int model_save(Db *db, const char *table, const char *const names[], const char *values[],
               int count, long long *id) {
    // The values to send, without id; then id itself for an update.
    const char *args[count + 1];
    int n = 0;
    for (int i = 0; i < count; i++)
        if (strcmp(names[i], "id") != 0) args[n++] = values[i];

    Buf sql = {0};
    long long changed;
    if (*id == 0) {
        buf_printf(&sql, "INSERT INTO %s (", table);
        write_names(&sql, names, count, "id", "");
        buf_write(&sql, ") VALUES (");
        for (int i = 0; i < n; i++) buf_write(&sql, i ? ", ?" : "?");
        buf_write(&sql, ")");
        args[n] = DB_END;
        changed = db_run_args(db, sql.data, args);
        if (changed == 1) *id = db_last_id(db);
    } else {
        char id_text[32];
        buf_printf(&sql, "UPDATE %s SET ", table);
        write_names(&sql, names, count, "id", " = ?");
        buf_write(&sql, " WHERE id = ?");
        args[n] = model_dump_INT(*id, id_text);
        const char *with_end[count + 2];
        memcpy(with_end, args, sizeof(const char *) * (size_t)(n + 1));
        with_end[n + 1] = DB_END;
        changed = db_run_args(db, sql.data, with_end);
    }
    buf_free(&sql);
    return changed == 1 ? 0 : -1;
}

int model_delete(Db *db, const char *table, long long id) {
    char sql[256], id_text[32];
    snprintf(sql, sizeof sql, "DELETE FROM %s WHERE id = ?", table);
    return db_run(db, sql, model_dump_INT(id, id_text)) == 1 ? 0 : -1;
}
