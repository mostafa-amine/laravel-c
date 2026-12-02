CC      ?= cc
CFLAGS   = -std=gnu23 -Wall -Wextra -g -fsanitize=address,undefined -Isrc -Ivendor/sqlite
LDLIBS   = -lcrypt -lm
# SQLite is big and well tested: build it once, fast, without the crash checker.
SQLITE_FLAGS = -O2 -DSQLITE_THREADSAFE=0 -DSQLITE_DQS=0 -DSQLITE_OMIT_LOAD_EXTENSION

FRAMEWORK = $(wildcard src/*.c)
HEADERS   = src/laravel_c.h
SQLITE    = build/sqlite3.o

laravel-c: $(FRAMEWORK) $(wildcard app/*.c) $(wildcard app/*.h) $(HEADERS) $(SQLITE)
	$(CC) $(CFLAGS) -o $@ $(FRAMEWORK) $(wildcard app/*.c) $(SQLITE) $(LDLIBS)

build/sqlite3.o: vendor/sqlite/sqlite3.c
	@mkdir -p build
	$(CC) $(SQLITE_FLAGS) -c -o $@ $<

build/unit-tests: $(FRAMEWORK) tests/unit.c tests/check.h $(HEADERS) $(SQLITE)
	$(CC) $(CFLAGS) -o $@ $(FRAMEWORK) tests/unit.c $(SQLITE) $(LDLIBS)

run: laravel-c
	./laravel-c

test: build/unit-tests laravel-c
	cd tests && ../build/unit-tests
	@$(CC) $(CFLAGS) -DCORRECT -fsyntax-only tests/bad/typo_field.c
	@if $(CC) $(CFLAGS) -fsyntax-only tests/bad/typo_field.c 2>/dev/null; \
	  then echo "FAIL a misspelled model field still builds"; exit 1; \
	  else echo "ok   a misspelled model field stops the build"; fi
	tests/app.sh

clean:
	rm -rf laravel-c build

.PHONY: run test clean
