// Must NOT build: a misspelled field name is caught by the compiler.
// With -DCORRECT it must build, which shows the typo is the only problem.
#include "laravel_c.h"

#define Note_FIELDS(X) X(INT, id) X(TEXT, title)
MODEL(Note, notes)

const char *title_of(Note *note) {
#ifdef CORRECT
    return note->title;
#else
    return note->titel;
#endif
}
