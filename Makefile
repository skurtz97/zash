# shellcheck disable=SC2283,SC2068,SC1089
# ^ cleaner lints this makefile as shell; `NAME = value` is make syntax,
#   and $(OBJS)-style make expansions are not shell arrays or a syntax error.
.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

# zash - a small, fast POSIX shell for z/OS UNIX.
#
# One flat makefile; nothing here invokes make again.
#
#   make                  build ./zash (Linux: clang, posix_spawn)
#   make check            run the test suite against ./zash
#   make asan             build ./zash-asan, run the suite under ASan + UBSan
#   make valgrind         run the test suite under Valgrind
#   make coverage         line coverage of the suite, gcc and gcov, into cov/
#   make bench            compare against other shells
#   make fuzz             fuzz the MVS decoders for FUZZTIME seconds (60)
#   make compdb           write compile_commands.json for clangd
#   make format           clang-format the sources
#   make tidy             clang-tidy the sources (runs compdb first)
#   make debug            ./zash-debug under lldb (ARGS='-c "echo hi"')
#   make attach           lldb -p $(PID)
#   make install          copy ./zash into $(DESTDIR)$(BINDIR)
#   make clean            remove what the targets above write
#
#   make spec             typeset formal/zash-spec.pdf with typst
#   make doc              the source reference, Doxygen into doc/
#   make other-docs       spec and doc: the documentation tools z/OS lacks
#
#   make zos-ascii        z/OS build, ASCII program (IBM Open XL C/C++)
#   make zos-ebcdic       z/OS build, EBCDIC program
#   make zos-check        z/OS: the functional tests, then the EBCDIC ones
#   make zos-heapcheck    z/OS: the same tests under LE heap checking
#   make zos-lint         compile the z/OS code paths on Linux, shim headers
#   make mvs-asan         the suite with SYS_MVS forced on, under ASan
#   make zos-debug        z/OS debug build ./zash-dbg (dbx wants -g)
#   make zos-dbx          z/OS: ./zash-dbg under dbx (ARGS='-c "echo hi"')
#   make zos-attach       z/OS: dbx -a $(PID)
#   make zos-dump         z/OS: read an SVC or SYSMDUMP dump (DUMP=file)
#   make zos-amblist      z/OS: map the program object's CSECTs with AMBLIST

CC       = clang
CSTD     = -std=c17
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
ZAS       = as
ZCFLAGS   = $(CSTD) $(WARN) -O2 -m64

# _POSIX_C_SOURCE=200809L: z/OS exposes SUSv4 names only through it
# (_XOPEN_SOURCE 700 is not accepted).  _EXT: IBM extensions (fetch()).
ZCPPFLAGS = -D_XOPEN_SOURCE=600 -D_POSIX_C_SOURCE=200809L -D_ALL_SOURCE \
            -D_EXT -D_OPEN_SYS_FILE_EXT=1

PREFIX = /usr/local
BINDIR = $(PREFIX)/bin

# The line editor: "builtin" (no dependencies) or "libedit"
# (make EDIT=libedit LDLIBS=-ledit).
CLANG_FORMAT = clang-format
CLANG_TIDY   = clang-tidy

LLDB = lldb
DBGFLAGS = -O0 -g3 -fno-omit-frame-pointer 
# dbx is what z/OS has; lldb and gdb are not there.  (`NAME = value` is
# make syntax, as everywhere else in this file; z/OS make rejects `?=`.)
DBX = dbx
# dbx needs -g and read/write load; no optimisation or inlining.
ZDBGFLAGS = -O0 -g3 -m64 -fno-omit-frame-pointer
ARGS =
PID =
DUMP =
# LISTLOAD|LISTIDR|LISTOBJ, see mvs-diagnosis-tools-and-aids for the syntax
AMBLIST_STMT = LISTLOAD OUTPUT=BOTH


EDIT   = builtin
LDLIBS =

HDRS = src/ast.h src/charset.h src/exec.h src/expand.h src/interact.h src/mvsfmt.h \
       src/parser.h src/shell.h src/sys.h src/var.h
COMMON = src/alias.c src/arith.c src/builtin.c src/builtin_ext.c \
         src/complete.c src/cond.c src/exec.c src/expand.c src/history.c src/input.c \
         src/interact.c src/jobs.c src/main.c src/mvsfmt.c src/parser.c src/pattern.c \
         src/printf.c src/redir.c src/test.c src/trap.c src/unparse.c \
         src/util.c src/var.c src/edit_$(EDIT).c
OBJS = src/alias.o src/arith.o src/builtin.o src/builtin_ext.o \
       src/complete.o src/cond.o src/exec.o src/expand.o src/history.o src/input.o \
       src/interact.o src/jobs.o src/main.o src/mvsfmt.o src/parser.o src/pattern.o \
       src/printf.o src/redir.o src/test.o src/trap.o src/unparse.o \
       src/util.o src/var.o src/edit_$(EDIT).o src/sys_$(SYS).o

all: zash

zash: $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJS) $(LDLIBS)


# Debug build: unoptimised, full debug info, separate binary.
zash-debug: $(COMMON) src/sys_posix.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CSTD) $(WARN) $(DBGFLAGS) -o $@ $(COMMON) src/sys_posix.c \
	    $(LDLIBS)

# make debug ARGS='-c "echo hi"'
debug: zash-debug
	$(LLDB) -- ./zash-debug $(ARGS)


# make attach PID=12345
attach:
	@if [ -z "$(PID)" ]; then echo 'usage: make attach PID=pid' >&2; exit 2; fi
	$(LLDB) -p $(PID)


# z/OS debug build: same sources, -O0 -g3, no inlining.
zos-debug: zash-dbg

zash-dbg: $(COMMON) src/sys_zos.c src/zos_csi.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(CSTD) $(WARN) $(ZDBGFLAGS) -fzos-le-char-mode=ascii \
	    -o $@ $(COMMON) src/sys_zos.c src/zos_csi.o $(LDLIBS)

# make zos-dbx ARGS='-c "echo hi"'
#
# Subcommands worth knowing: `st in main` to stop in a function, where,
# next, print, dump, catch SIGNAL, and multproc on|parent|child to follow
# a fork or spawn.  Break by function or address here: with ibm-clang's
# debug info dbx reports `st at "file":line` as source not found, though
# next and where do report file and line.  A dump taken by the system is
# read with `make zos-dump DUMP=file` (dbx reads SVC and SYSMDUMP dumps,
# not SYSUDUMP or CEEDUMP).
zos-dbx: zash-dbg
	$(DBX) ./zash-dbg $(ARGS)

# make zos-attach PID=12345
zos-attach: zash-dbg
	@if [ -z "$(PID)" ]; then echo 'usage: make zos-attach PID=pid' >&2; exit 2; fi
	$(DBX) -a $(PID) ./zash-dbg

# make zos-dump DUMP=/tmp/sysmdu
zos-dump: zash-dbg
	@if [ -z "$(DUMP)" ]; then echo 'usage: make zos-dump DUMP=file' >&2; exit 2; fi
	$(DBX) -C $(DUMP) ./zash-dbg

# Map the CSECTs, AMODE/RMODE and entry points of the built program object,
# and of the HLASM routine's object module.  amblist reads the control
# statement on stdin and needs a leading blank; the output is long, so it
# goes to a file.
zos-amblist: zos-ascii src/zos_csi.o
	echo ' $(AMBLIST_STMT)' | amblist ./zash > zash.amblist
	echo ' LISTOBJ' | amblist src/zos_csi.o > zos_csi.amblist


# HLASM reads its source as EBCDIC records split at X'15'; the file in git
# is ASCII (tagged UTF-8), so convert a copy first.
src/zos_csi.o: src/zos_csi.s
	iconv -f UTF-8 -t IBM-1047 src/zos_csi.s > src/zos_csi.ebc.s
	chtag -tc IBM-1047 src/zos_csi.ebc.s
	$(ZAS) -mgoff -o src/zos_csi.o src/zos_csi.ebc.s
	rm -f src/zos_csi.ebc.s




.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(OBJS): $(HDRS)

# Variant builds are one compile-and-link each: no second object tree.
# The Linux build with the z/OS code paths switched on (SYS_MVS) over the
# Linux platform layer, under ASan and UBSan: exercises the tagging hooks,
# _TAG_REDIR_* handling and ZOS_* variables in everything but the calls.
zash-mvslint: $(COMMON) src/sys_posix.c $(HDRS)
	$(CC) $(CPPFLAGS) -DZASH_LINT_MVS $(CSTD) $(WARN) $(SANFLAGS) -o $@ \
	    $(COMMON) src/sys_posix.c $(LDLIBS)

mvs-asan: zash-mvslint
	ASAN_OPTIONS=detect_leaks=1 sh tests/run.sh ./zash-mvslint

zash-asan: $(COMMON) src/sys_posix.c $(HDRS)
	$(CC) $(CPPFLAGS) $(CSTD) $(WARN) $(SANFLAGS) -o $@ $(COMMON) src/sys_posix.c \
	    $(LDLIBS)

# z/OS: ASCII is the build zopen uses, and the one ./zash is.  EBCDIC
# goes to its own name so the two never overwrite each other: make would
# otherwise call a rebuild of the other mode "up to date" and leave the
# old one in place.
zos-ascii: $(COMMON) src/sys_zos.c src/zos_csi.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -fzos-le-char-mode=ascii -o zash \
	    $(COMMON) src/sys_zos.c src/zos_csi.o $(LDLIBS)

zos-ebcdic: $(COMMON) src/sys_zos.c src/zos_csi.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -fzos-le-char-mode=ebcdic -o zash-ebcdic \
	    $(COMMON) src/sys_zos.c src/zos_csi.o $(LDLIBS)

check: zash
	sh tests/run.sh ./zash

# z/OS has no ASan, but Language Environment can put a check zone after
# every heap element and validate the heap on every request, which turns
# an overlay into a U4042 abend.  Meant for a run on the real system:
#   make zos-heapcheck
zos-heapcheck:
	_CEE_RUNOPTS='HEAPZONES(0,ABEND,32,ABEND) HEAPCHK(ON)' \
	    sh tests/run.sh ./zash

asan: zash-asan
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 sh tests/run.sh ./zash-asan

# Valgrind emulates posix_spawn() with fork+exec and so cannot hand an exec
# failure back to the caller, and it does not let a program lower its own
# descriptor limit; the two tests that need those are left out.
# Compile the z/OS build's C on Linux, as far as that can go: sys_zos.c
# against declarations transcribed from the z/OS headers
# (tests/tools/zos-shim), everything else with SYS_MVS forced on.  Catches
# type errors and warnings in code that only z/OS would otherwise see.
zos-lint:
	$(CC) $(CSTD) $(WARN) -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE \
	    -Itests/tools/zos-shim -include tests/tools/zos-shim/zos_shim.h \
	    -fsyntax-only src/sys_zos.c
	for f in $(COMMON); do \
	    $(CC) $(CPPFLAGS) $(CSTD) $(WARN) -DZASH_LINT_MVS -fsyntax-only $$f || exit 1; \
	done

# Fuzz the MVS decoders (needs clang with libFuzzer): FUZZTIME seconds.
FUZZTIME = 60
fuzz-mvsfmt: fuzz/mvsfmt.c src/mvsfmt.c src/mvsfmt.h src/charset.h
	$(CC) $(CSTD) $(WARN) -g -O1 -fsanitize=fuzzer,address,undefined \
	    -fno-sanitize-recover=all -o $@ fuzz/mvsfmt.c src/mvsfmt.c

fuzz: fuzz-mvsfmt
	mkdir -p fuzz/corpus
	./fuzz-mvsfmt -max_total_time=$(FUZZTIME) -max_len=4096 fuzz/corpus

valgrind: zash
	ZASH_TEST_WRAP="valgrind -q --error-exitcode=99 --trace-children=no --leak-check=full --errors-for-leak-kinds=definite" \
	ZASH_TEST_SKIP="posix/execfail scripts/library zash/ulimit" sh tests/run.sh ./zash

# z/OS: behaviour only (no sanitizers or Valgrind there), against the
# ./zash that zos-ascii or zos-ebcdic built.
zos-check: zos-ascii zos-ebcdic
	sh tests/run.sh ./zash
	sh tests/run.sh ./zash-ebcdic zos/ebcdic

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

# The language specification: formal/zash-spec.typ, typeset by typst.
spec:
	sh scripts/spec-pdf.sh

# The documentation that needs a tool z/OS does not have: typst for the
# specification, Doxygen for the source reference.
other-docs: spec doc

tidy: compdb
	$(CLANG_TIDY) $(COMMON) src/sys_$(SYS).c

install: zash
	mkdir -p $(DESTDIR)$(BINDIR)
	cp zash $(DESTDIR)$(BINDIR)/zash

clean:
	rm -f zash zash-asan zash-dbg zash-debug zash-mvslint fuzz-mvsfmt \
	    src/*.o compile_commands.json
	rm -f zash.amblist zos_csi.amblist
	rm -rf doc cov

.PHONY: fuzz zos-lint mvs-asan all check asan valgrind bench compdb format tidy \
        doc spec other-docs coverage install clean \
        zos-ascii zos-ebcdic zos-check zos-heapcheck zos-debug zos-dbx \
        zos-attach zos-dump zos-amblist
