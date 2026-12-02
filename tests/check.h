// A tiny test helper: CHECK(...) records a failure and keeps going.
#ifndef CHECK_H
#define CHECK_H

#include <stdio.h>
#include <string.h>

static int checks_run, checks_failed;

#define CHECK(cond) do { \
    checks_run++; \
    if (!(cond)) { checks_failed++; fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

#define CHECK_STR(actual, expected) do { \
    const char *a_ = (actual), *e_ = (expected); \
    checks_run++; \
    if (!a_ || !e_ || strcmp(a_, e_) != 0) { \
        checks_failed++; \
        fprintf(stderr, "  FAIL %s:%d: %s is \"%s\", expected \"%s\"\n", __FILE__, __LINE__, \
                #actual, a_ ? a_ : "(null)", e_ ? e_ : "(null)"); \
    } \
} while (0)

#define CHECK_HAS(text, part) do { \
    const char *t_ = (text), *p_ = (part); \
    checks_run++; \
    if (!t_ || !strstr(t_, p_)) { \
        checks_failed++; \
        fprintf(stderr, "  FAIL %s:%d: %s does not contain \"%s\"\n    it is: \"%s\"\n", \
                __FILE__, __LINE__, #text, p_, t_ ? t_ : "(null)"); \
    } \
} while (0)

#define RUN(test) do { printf("  %s\n", #test); test(); } while (0)

#endif
