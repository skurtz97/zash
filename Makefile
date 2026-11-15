.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

# zash - a small, fast POSIX shell for z/OS UNIX.
#
# One flat makefile; nothing here invokes make again.
#
#   make                  build ./zash (Linux: clang, posix_spawn)
#   make check            run the test suite against ./zash
#   make asan             build ./zash-asan (ASan + UBSan) and test it
#   make valgrind         run the test suite under Valgrind
#   make bench            compare against other shells
#   make compdb           write compile_commands.json for clangd
#   make zos-ascii        z/OS build, ASCII program (IBM Open XL C/C++)
#   make zos-ebcdic       z/OS build, EBCDIC program
#   make zos-check        z/OS: run the functional tests (no sanitizers)
#   make format / tidy

CC       = clang
CSTD     = -std=c11
WARN     = -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
           -Wconversion -Wno-sign-conversion
OPT      = -O2
CFLAGS   = $(CSTD) $(WARN) $(OPT) -g
CPPFLAGS = -D_XOPEN_SOURCE=700
LDFLAGS  =
SYS      = posix

SANFLAGS = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
           -fno-omit-frame-pointer

ZCC       = ibm-clang
ZCFLAGS   = $(CSTD) $(WARN) -O2 -m64
ZCPPFLAGS = -D_XOPEN_SOURCE=600 -D_ALL_SOURCE -D_OPEN_SYS_FILE_EXT=1

PREFIX = /usr/local
BINDIR = $(PREFIX)/bin

# The line editor: "builtin" (no dependencies) or "libedit"
# (make EDIT=libedit LDLIBS=-ledit).
CLANG_FORMAT = clang-format
CLANG_TIDY   = clang-tidy

EDIT   = builtin
LDLIBS =

HDRS = src/ast.h src/charset.h src/exec.h src/expand.h src/interact.h \
       src/parser.h src/shell.h src/sys.h src/var.h
COMMON = src/alias.c src/arith.c src/builtin.c src/builtin_ext.c \
         src/complete.c src/cond.c src/exec.c src/expand.c src/history.c src/input.c \
         src/interact.c src/jobs.c src/main.c src/parser.c src/pattern.c \
         src/printf.c src/redir.c src/test.c src/trap.c src/unparse.c \
         src/util.c src/var.c src/edit_$(EDIT).c
OBJS = src/alias.o src/arith.o src/builtin.o src/builtin_ext.o \
       src/complete.o src/cond.o src/exec.o src/expand.o src/history.o src/input.o \
       src/interact.o src/jobs.o src/main.o src/parser.o src/pattern.o \
       src/printf.o src/redir.o src/test.o src/trap.o src/unparse.o \
       src/util.o src/var.o src/edit_$(EDIT).o src/sys_$(SYS).o

all: zash

zash: $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)

.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(OBJS): $(HDRS)

# Variant builds are one compile-and-link each: no second object tree.
zash-asan: $(COMMON) src/sys_posix.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CSTD) $(WARN) $(SANFLAGS) -o $@ $(COMMON) src/sys_posix.c \
	    $(LDLIBS)

zos-ascii: $(COMMON) src/sys_zos.c $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -fzos-le-char-mode=ascii -o zash \
	    $(COMMON) src/sys_zos.c $(LDLIBS)

zos-ebcdic: $(COMMON) src/sys_zos.c $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -fzos-le-char-mode=ebcdic -o zash \
	    $(COMMON) src/sys_zos.c $(LDLIBS)

check: zash
	sh tests/run.sh ./zash

asan: zash-asan
	ASAN_OPTIONS=detect_leaks=0 sh tests/run.sh ./zash-asan

# Valgrind emulates posix_spawn() with fork+exec and so cannot hand an exec
# failure back to the caller, and it does not let a program lower its own
# descriptor limit; the two tests that need those are left out.
valgrind: zash
	ZASH_TEST_WRAP="valgrind -q --error-exitcode=99 --trace-children=no" \
	ZASH_TEST_SKIP="posix/execfail zash/ulimit" sh tests/run.sh ./zash

# z/OS: behaviour only (no sanitizers or Valgrind there), against the
# ./zash that zos-ascii or zos-ebcdic built.
zos-check:
	sh tests/run.sh ./zash

bench: zash
	sh bench/run.sh $$(pwd)/zash

compdb:
	@{ printf '[\n'; first=1; \
	for f in $(COMMON) src/sys_$(SYS).c; do \
	    [ "$$first" = 1 ] || printf ',\n'; first=0; \
	    printf '{"directory":"%s","file":"%s","command":"%s %s %s -c %s"}' \
	        "$$(pwd)" "$$f" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)" "$$f"; \
	done; printf '\n]\n'; } > compile_commands.json

format:
	$(CLANG_FORMAT) -i src/*.c src/*.h

# Line coverage of the test suite, with GCC and gcov.  One compile command;
# the counters land in cov/.  Prints a per-file summary; `gcov` leaves the
# annotated sources in cov/*.gcov.
coverage:
	rm -rf cov && mkdir cov
	gcc $(CPPFLAGS) $(CSTD) -O0 --coverage -DZASH_COVERAGE -o cov/zash \
	    $(COMMON) src/sys_posix.c $(LDLIBS)
	-sh tests/run.sh cov/zash
	gcov -o cov cov/zash-*.gcda >cov/gcov.log 2>&1; mv ./*.gcov cov/; \
	cd cov && \
	awk '/^File .src\//{f=$$2} /^Lines executed/ && f {split($$2,a,":"); \
	    printf "%-24s %7s of %s\n", f, a[2], $$4; f=""}' gcov.log | tr -d "'"; \
	tail -n 1 gcov.log

doc:
	doxygen Doxyfile

tidy: compdb
	$(CLANG_TIDY) $(COMMON) src/sys_$(SYS).c

install: zash
	mkdir -p $(DESTDIR)$(BINDIR)
	cp zash $(DESTDIR)$(BINDIR)/zash

clean:
	rm -f zash zash-asan src/*.o compile_commands.json
	rm -rf doc cov

.PHONY: all check asan valgrind bench compdb format tidy doc coverage \
        install clean \
        zos-ascii zos-ebcdic zos-check
