# shellcheck disable=SC2283,SC2046,SC2068,SC1089
# ^ cleaner lints this makefile as shell: `NAME = value`, `$(CFLAGS)` and a
#   recipe that is not a script are make syntax, not shell.
.POSIX:
.SUFFIXES:
.SUFFIXES: .c .o

# zash - a small, fast POSIX shell for z/OS UNIX.
#
# One flat makefile; the only make it runs again is `all`'s one-line
# choice of build for the host.
#
#   make                  release build of ./zash, ./zashcheck and ./zashfmt
#                         (z/OS: 64-bit ASCII IBM Open XL; Linux: clang)
#   make check            run the test suite against ./zash
#   make asan             build ./zash-asan, run the suite under ASan + UBSan
#   make valgrind         run the test suite under Valgrind
#   make coverage         line coverage of the suite, gcc and gcov, into cov/
#   make bench            compare against other shells
#   make fuzz             build every libFuzzer target, run each FUZZTIME s (60)
#   make compdb           write compile_commands.json for clangd
#   make ninja            write build.ninja: then `ninja`, `ninja check`, any
#                         target here, built by Ninja
#   make format           clang-format the sources
#   make tidy             clang-tidy the sources (runs compdb first)
#   make debug            ./zash-debug under lldb (ARGS='-c "echo hi"')
#   make attach           lldb -p $(PID)
#   make install          copy ./zash into $(DESTDIR)$(BINDIR), the
#                         manual pages into $(DESTDIR)$(MANDIR)/man1
#   make dist             source tarball build/zash-<version>.tar.gz
#   make rpm              build source and binary RPMs under build/rpm/
#   make man              check that the mdoc manual pages render (groff)
#   make clean            remove what the targets above write
#
#   make spec             typeset docs/zash-spec.pdf with typst
#   make doc              the source reference, Doxygen into build/docs/
#   make other-docs       spec and doc: the documentation tools z/OS lacks
#   make docs             HTML and PDF of README.md and DESIGN.md, in build/docs/
#
#   make zos              z/OS release build of ./zash (64-bit ASCII, IBM Open XL)
#   make zos-check        z/OS: the functional test suite (64-bit ASCII)
#   make zos-heapcheck    z/OS: the same tests twice, under LE HEAPCHK
#                         and then under LE HEAPZONES
#   make zos-stackcheck   z/OS: the same tests under HEAPCHK once more,
#                         in a build with a canary on every frame
#   make zos-leakcheck    z/OS: the same tests, LE leak reports into build/leaks
#   make zos-storage      z/OS: heap and stack use, from LE's storage report
#   make zos-lint         compile the z/OS code paths on Linux, shim headers
#   make mvs-paths-linux-asan
#                         Linux: the suite with the z/OS (SYS_MVS) code
#                         paths compiled in, under ASan and UBSan
#   make zos-debug        z/OS debug build ./zash-dbg (dbx wants -g)
#   make zos-dbx          z/OS: dbx on ./zash-dbg (BIN=zash-rdbg for the
#                         optimised build, ARGS='-c "echo hi"')
#   make zos-attach       z/OS: dbx -a $(PID)
#   make zos-dump         z/OS: read an SVC or SYSMDUMP dump (DUMP=file)
#   make zos-amblist      z/OS: map the program object's CSECTs with AMBLIST
#   make dump             z/OS: assembly evidence + save-chain/SAVSTACK checks
#   make listing          z/OS: formatted Open XL listing for sys_zos.c, in build/listing/
#   make zos-thunkcheck   z/OS: dbx proof of the SAVSTACK/save-chain contract
#   make world            z/OS: every build, each with its listing (see below)
#   make zos-codegen      z/OS: what the compiler made of zash, in build/codegen
#                         for build/zos-tools/codegen to show (docs/codegen.md)
#   make zos-codegen-opt  z/OS: what it did not optimise, and why
#   make zos-codegen-diff z/OS: which code changed since commit OLD=rev
#   make zos-codegen-bench z/OS: that, with the benchmarks of both and the
#                         functions they enter (OLD=rev)
#   make zos-codegen-dump z/OS: the source line a crash was at (DUMP=CEEDUMP
#                         file or system dump data set)

CC       = clang
CSTD     = -std=c23
# Every compile command here uses these: a warning stops the build.
WARN     = -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
           -Wconversion -Wno-sign-conversion -Wpedantic -Werror
# Release and fuzz builds at -O3.  The sanitizer and coverage builds stay
# low on purpose: inlined frames make their reports harder to read than the
# few percent they would gain.
OPT      = -O3
CFLAGS   = $(CSTD) $(WARN) $(OPT)
CPPFLAGS = -D_XOPEN_SOURCE=700
LDFLAGS  =
SYS      = posix

SANFLAGS = -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined \
           -fno-omit-frame-pointer

ZCC       = ibm-clang
ZAS       = as
# IBM's iconv, by path: it maps a line feed to X'15' (NL), which is where
# HLASM and the EBCDIC tools split records.  GNU libiconv (a zopen package,
# and on PATH inside `zopen build`) maps it to X'25' (LF), and HLASM then
# reads the whole source as one record that is too long (ASMA999U).
ZICONV    = /bin/iconv
# 64-bit.  A start used to cost 29 ms against 1 ms at 31 bits, and fork()
# 4.2 ms against 0.10; both were the 64-bit C run-time being loaded out of
# the linklist instead of the LPA.  With the run-time LPA-resident the two
# widths cost the same, so the shell is built at the width IBM builds for.
# bench/README.md and docs/investigation.md have the measurements.
# Target IBM z/Architecture generation (z13, z14, z15, z16).  Override with
# `make ZARCH=z13` or `ZARCH=z14` when building for older mainframes.
ZARCH     = z15
ZCFLAGS   = $(CSTD) $(WARN) -O3 -m64 -march=$(ZARCH) -mzvector \
            -fzos-le-char-mode=ascii

# _POSIX_C_SOURCE=200809L: z/OS exposes SUSv4 names only through it
# (_XOPEN_SOURCE 700 is not accepted).  _EXT: IBM extensions (fetch()).
# _OPEN_SYS_EXT=1: __get_system_settings() (BPXPRMxx OMVS settings).
ZCPPFLAGS = -D_XOPEN_SOURCE=600 -D_POSIX_C_SOURCE=200809L -D_ALL_SOURCE \
            -D_EXT -D_OPEN_SYS_FILE_EXT=1 -D_OPEN_SYS_EXT=1

PREFIX = /usr/local
BINDIR = $(PREFIX)/bin
MANDIR = $(PREFIX)/share/man

# Test helpers (runtest, ptydrive, sleep, ...).  Set before the first rule
# that names one as a prerequisite: make expands those as it reads them.
ZTOOLS = build/zos-tools

CLANG_FORMAT = clang-format
CLANG_TIDY   = clang-tidy
CBMC         = cbmc

LLDB = lldb
DBGFLAGS = -O0 -g3 -fno-omit-frame-pointer 
# dbx is what z/OS has; lldb and gdb are not there.  (`NAME = value` is
# make syntax, as everywhere else in this file; z/OS make rejects `?=`.)
# It loads dbx64.dll from /usr/lib.  A session can have a LIBPATH without that
# directory, and dbx then ends with "CEE3501S The module dbx64.dll was not
# found", so put it back.
DBX = LIBPATH=/usr/lib:$$LIBPATH /bin/dbx
# dbx needs -g and read/write load; no optimisation or inlining.
# Release-Debug: optimised, but still names functions and lines in a dump.
ZRELDBGFLAGS = -O3 -g1 -m64
ZDBGFLAGS = -O0 -g3 -m64 -fno-omit-frame-pointer
ARGS =
# Which build dbx works on: zash-dbg (source, locals), zash-rdbg (optimised,
# functions and lines named, no locals), zash (no debug data, addresses only).
BIN = zash-dbg
PID =
DUMP =
DUMPDIR = build/dump
# Open XL listing output (-mzos-listing=json), and its formatter.
# The listing is the disassembly: section offset, object code, pseudo assembly.
LISTDIR  = build/listing
ZLISTFMT = ibm-clang-listing-formatter
# LISTLOAD|LISTIDR|LISTOBJ, see mvs-diagnosis-tools-and-aids for the syntax
AMBLIST_STMT = LISTLOAD OUTPUT=BOTH


# The shell that runs the scripts under tools/codegen.  SCRIPTSH=sh will do
# where zash is not installed yet.
SCRIPTSH = zash
# `make zos-codegen-diff OLD=rev`: the commit to compare with.
OLD =
CODEGENDIR = build/codegen

LDLIBS =

HDRS = src/ast.h src/charset.h src/exec.h src/expand.h src/interact.h src/mvsfmt.h \
       src/parser.h src/shell.h src/sys.h src/var.h src/zvec.h
# zash is a unity build: src/unity.c #includes the sources below, and the
# builds of the shell compile that one file.  Only zash-dbg and zash-rdbg
# compile the files one by one, for `listings`.  The lists are unity.c's
# prerequisites, and what zos-lint, tidy and compdb go through one by one.
# A new source goes here and in src/unity.c; zos-lint compares the two.
UNITY = src/unity.c
COMMON = src/alias.c src/arith.c src/builtin.c src/builtin_ext.c \
         src/complete.c src/cond.c src/exec.c src/expand.c src/history.c src/input.c \
         src/interact.c src/jobs.c src/main.c src/parser.c src/pattern.c \
         src/printf.c src/redir.c src/test.c src/trap.c src/unparse.c \
         src/util.c src/var.c src/edit_builtin.c
# What only z/OS has.  Linux links it for the test build alone, which has
# tests/tools/mvs_sim.c in place of the MVS services.
MVSSRC = src/builtin_zos.c src/mvsfmt.c
POSIXSRC = $(UNITY) $(COMMON) src/sys_$(SYS).c
# Without unity.c: tools/codegen/build.sh compiles and links what is here.
ZOSSRC = $(COMMON) $(MVSSRC) src/sys_zos.c
SIMSRC = $(UNITY) $(COMMON) $(MVSSRC) src/sys_posix.c tests/tools/mvs_sim.c
OBJS = src/unity.o

# z/OS builds zash with IBM Open XL (ibm-clang, not clang) and without
# posix_spawn, so plain `make` builds the z/OS release build + tools there.
# z/OS /bin/make is POSIX make (no $(shell), no conditionals), so the shell
# picks.
all:
	@if uname -s | grep OS/390 >/dev/null; then \
	    $(MAKE) zos zos-zashcheck zos-zashfmt; \
	else \
	    $(MAKE) zash zashcheck zashfmt; \
	fi

# The z/OS default release build: 64-bit XPLINK, ASCII.  `make` and `make zash`
# both land here on z/OS.
#
# POSIX make has no conditionals, so the shell picks the build instead.
# The prerequisites are the sources rather than $(OBJS): z/OS links
# src/zos_os31.o as well, and compiles with other flags, so it must never
# wait for src/unity.o.  On Linux the sources are newer than the object
# exactly when zash-posix has work, so the delegation below is a no-op when
# everything is up to date.
zash: $(UNITY) $(ZOSSRC) src/sys_$(SYS).c $(HDRS)
	@if uname -s | grep OS/390 >/dev/null; then \
	    $(MAKE) zos; \
	else \
	    $(MAKE) zash-posix; \
	fi

zash-posix: $(OBJS)
	$(CC) $(CFLAGS) $(LDFLAGS) -o zash $(OBJS) $(LDLIBS)

# zashcheck: reports what in a script POSIX sh or the z/OS /bin/sh would
# not run, plus ShellCheck-style bug and z/OS pitfall checks.  Built from
# tools/zashcheck.c and zash's parser with ZASH_CHECK defined.
CHECK_SRC = tools/zashcheck.c tools/tool_stubs.c src/parser.c src/util.c \
            src/alias.c src/input.c src/mvsfmt.c

zashcheck: $(CHECK_SRC) $(HDRS)
	@if uname -s | grep OS/390 >/dev/null; then \
	    $(MAKE) zos-zashcheck; \
	else \
	    $(MAKE) zashcheck-posix; \
	fi

zashcheck-posix: $(CHECK_SRC) $(HDRS)
	$(CC) $(CPPFLAGS) -Isrc -DZASH_CHECK $(CFLAGS) $(LDFLAGS) -o zashcheck \
	    $(CHECK_SRC) $(LDLIBS)

zashcheck-asan: $(CHECK_SRC) $(HDRS)
	$(CC) $(CPPFLAGS) -Isrc -DZASH_CHECK $(CSTD) $(WARN) $(SANFLAGS) -o $@ \
	    $(CHECK_SRC) $(LDLIBS)

# zashfmt: deterministic, lossless ASCII formatter for zash, POSIX, Korn and
# similar shell scripts.  Pre-validates syntax with zash's parser.
FMT_SRC = tools/zashfmt.c tools/tool_stubs.c src/parser.c src/util.c \
          src/alias.c src/input.c

zashfmt: $(FMT_SRC) $(HDRS)
	@if uname -s | grep OS/390 >/dev/null; then \
	    $(MAKE) zos-zashfmt; \
	else \
	    $(MAKE) zashfmt-posix; \
	fi

zashfmt-posix: $(FMT_SRC) $(HDRS)
	$(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(LDFLAGS) -o zashfmt $(FMT_SRC) $(LDLIBS)

zashfmt-asan: $(FMT_SRC) $(HDRS)
	$(CC) $(CPPFLAGS) -Isrc $(CSTD) $(WARN) $(SANFLAGS) -o $@ $(FMT_SRC) $(LDLIBS)


# Debug build: unoptimised, full debug info, separate binary.
zash-debug: $(POSIXSRC) $(HDRS)
	$(CC) $(CPPFLAGS) $(CSTD) $(WARN) $(DBGFLAGS) -o $@ $(UNITY) $(LDLIBS)

# make debug ARGS='-c "echo hi"'
debug: zash-debug
	$(LLDB) -- ./zash-debug $(ARGS)


# make attach PID=12345
attach:
	@if [ -z "$(PID)" ]; then echo 'usage: make attach PID=pid' >&2; exit 2; fi
	$(LLDB) -p $(PID)


# z/OS debug build: same sources, -O0 -g3, no inlining.
zos-debug: zash-dbg

zash-dbg: $(ZOSSRC) src/zos_os31.dbg.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(CSTD) $(WARN) $(ZDBGFLAGS) -march=$(ZARCH) -mzvector \
	    -fzos-le-char-mode=ascii \
	    -o $@ $(ZOSSRC) src/zos_os31.dbg.o $(LDLIBS)

# Release-Debug: the shipped optimisation level with the debug data a dump
# needs to name the frame it died in.  Bigger than the release build and
# slower to start, so it is a diagnostic build, not the one that ships.
zash-rdbg: $(ZOSSRC) src/zos_os31.dbg.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(CSTD) $(WARN) $(ZRELDBGFLAGS) -march=$(ZARCH) -mzvector \
	    -fzos-le-char-mode=ascii \
	    -o $@ $(ZOSSRC) src/zos_os31.dbg.o $(LDLIBS)

# One listing per build, beside its binary: every translation unit's compiler
# listing concatenated in link order, then the HLASM thunk's own assembler
# listing.  Offsets are section-relative; `make zos-amblist` maps a dump
# address to the CSECT, and thence to the listing.  Release-Release gets no
# listing, because it carries no debug data to line up against.
# z/OS make has no pattern rules, hence the two shell loops.  Not a unity
# build: the formatter needs more than 2 GB for the whole shell at once.
listings: zos-debug zash-rdbg
	@for v in dbg rdbg; do \
	  d=$(LISTDIR)/zash-$$v; mkdir -p $$d; \
	  case $$v in dbg) F="$(ZDBGFLAGS)";; *) F="$(ZRELDBGFLAGS)";; esac; \
	  for f in $(ZOSSRC); do \
	    b=`basename $$f .c`; \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) $(WARN) $$F -march=$(ZARCH) -mzvector \
	        -fzos-le-char-mode=ascii \
	        -mzos-listing=json -mzos-listing-file-name=$$d/$$b.json \
	        -c $$f -o $$d/$$b.o || exit 1; \
	    $(ZLISTFMT) -o $$d/$$b.lst $$d/$$b.json || exit 1; \
	  done; \
	  $(ZICONV) -f UTF-8 -t IBM-1047 src/zos_os31.s > $$d/zos_os31.s && \
	  chtag -tc IBM-1047 $$d/zos_os31.s && \
	  $(ZAS) -aers=$$d/zos_os31.ebc.lst -o $$d/zos_os31.o $$d/zos_os31.s && \
	  $(ZICONV) -f IBM-1047 -t UTF-8 $$d/zos_os31.ebc.lst > $$d/zos_os31.lst || exit 1; \
	  cat $$d/*.lst > zash-$$v.lst || exit 1; \
	  echo "zash-$$v.lst"; \
	done

# The whole matrix.
#   Debug-Debug      -O0 -g3   zash-dbg   dbx steps source
#   Release-Debug    -O3 -g1   zash-rdbg  optimised, still debuggable
#   Release-Release  -O3 -g0   zash       what ships: no debug data
world: zos zos-zashcheck zos-zashfmt listings
	@ls -l zash zash-rdbg zash-dbg zash-dbg.lst zash-rdbg.lst

# make zos-dbx ARGS='-c "echo hi"'
#
# Subcommands worth knowing: `st in main` to stop in a function, where,
# next, print, dump, catch SIGNAL, and multproc on|parent|child to follow
# a fork or spawn.  Break by function or address here: with ibm-clang's
# debug info dbx reports `st at "file":line` as source not found, though
# next and where do report file and line.
zos-dbx: $(BIN)
	$(DBX) ./$(BIN) $(ARGS)

# make zos-attach PID=12345
zos-attach: $(BIN)
	@if [ -z "$(PID)" ]; then echo 'usage: make zos-attach PID=pid' >&2; exit 2; fi
	$(DBX) -a $(PID) ./$(BIN)

# make zos-dump DUMP=/tmp/sysmdu, or DUMP=HLQ.DATA.SET
#
# dbx reads SVC, SYSMDUMP and LE's DYNDUMP dumps, not SYSUDUMP or CEEDUMP.
# It takes the program from the path in the dump, so run this where the
# program was started.
zos-dump:
	@if [ -z "$(DUMP)" ]; then echo 'usage: make zos-dump DUMP=file' >&2; exit 2; fi
	@$(SCRIPTSH) tools/dbxdump.sh "$(DUMP)"

# Map the CSECTs, AMODE/RMODE and entry points of the built program object.
# amblist reads the control statement on stdin and needs a leading blank;
# the output is long, so it goes to a file.
zos-amblist: zos src/zos_os31.o
	mkdir -p build
	echo ' $(AMBLIST_STMT)' | amblist ./zash > build/zash.amblist
	echo ' LISTOBJ' | amblist src/zos_os31.o > build/zos_os31.amblist

# Formatted Open XL listing for the file that calls AMODE 31 code:
# -mzos-listing=json writes the JSON intermediate, and
# ibm-clang-listing-formatter turns it into object code plus pseudo assembly.
listing:
	@mkdir -p $(LISTDIR)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -fzos-le-char-mode=ascii \
	    -mzos-listing=json -mzos-listing-file-name=$(LISTDIR)/sys_zos.json \
	    -c src/sys_zos.c -o $(LISTDIR)/sys_zos.o
	$(ZLISTFMT) -o $(LISTDIR)/sys_zos.lst $(LISTDIR)/sys_zos.json
	@echo '$(LISTDIR)/sys_zos.lst'

# Assembly evidence for the ZASHOS31 OS-linkage thunk: the HLASM listing of
# the stub, and the compiler's own assembly at the call site.  The checks
# decide whether the thunk is LE-correct: the 31-bit save chain terminated
# before the callee runs, caller registers restored after it, and
# CEELCA_SAVSTACK stored immediately before the BALR that leaves 64-bit
# LE and cleared immediately after it returns.  Artifacts stay in
# build/dump/; a missing instruction fails the target.
dump:
	@mkdir -p $(DUMPDIR)
	$(ZICONV) -f UTF-8 -t IBM-1047 src/zos_os31.s > $(DUMPDIR)/zos_os31.ebc.s
	chtag -tc IBM-1047 $(DUMPDIR)/zos_os31.ebc.s
	$(ZAS) -mgoff -aers=$(DUMPDIR)/zos_os31.lst -o $(DUMPDIR)/zos_os31.o \
	    $(DUMPDIR)/zos_os31.ebc.s
	$(ZCC) -S $(ZCPPFLAGS) $(ZCFLAGS) src/sys_zos.c -o $(DUMPDIR)/sys_zos.s
	@echo '== ZASHOS31: save chain, callee call, restore'
	@grep -F -e 'STMG  R14,R13' -e 'ST    R0,4(R13)' -e 'ST    R0,8(R13)' \
	    -e 'BASR  R14,R15' -e 'LMG   R0,R13' -e 'BR    R14' \
	    $(DUMPDIR)/zos_os31.lst
	@grep -F -q -e 'STMG  R14,R13,REGS(R15)' -e 'LMG   R0,R13,REGS+16(R15)' \
	    $(DUMPDIR)/zos_os31.lst \
	    && grep -F -q -e 'ST    R0,4(R13)' -e 'ST    R0,8(R13)' \
	    $(DUMPDIR)/zos_os31.lst \
	    && echo 'PASS 31-bit save chain terminated, caller registers restored' \
	    || { echo 'FAIL save/restore sequence missing'; exit 1; }
	@echo '== caller: CEELCA_SAVSTACK brackets the call'
	@grep -n -E 'Load ZASHOS31|stg 4,32[(][0-9]+[)]|balr 14,15|mvghi 32[(][0-9]+[)],0' \
	    $(DUMPDIR)/sys_zos.s
	@awk '/stg 4,32[(][0-9]+[)]/{s=NR} /balr 14,15/{b=NR} /mvghi 32[(][0-9]+[)],0/{m=NR} \
	    END{exit !(s && b && m && s<b && b<m)}' $(DUMPDIR)/sys_zos.s \
	    && echo 'PASS SAVSTACK stored before the BALR, cleared after return' \
	    || { echo 'FAIL CEELCA_SAVSTACK bracket'; exit 1; }

# The same two claims, observed in a live call instead of read off a
# listing: tests/zos/os31.dbx stops on ZASHOS31's first instruction and at
# the BASR, and prints the registers the caller set up plus the save area
# the stub built (zeroed back- and forward-chain).
#
# dbx exits with the program's return code and the probe command (`alloc` of
# a data set that need not exist) fails on most systems, so PASS/FAIL comes
# from the transcript: two stops fired, no unresolved symbol.
THUNKLOG = build/thunkcheck.log

# dbx reads its command file as EBCDIC records; the files in git are UTF-8.
# It also prompts on stdin when a command fails, hence the </dev/null below.
build/os31.ebc: tests/zos/os31.dbx
	@mkdir -p build
	$(ZICONV) -f UTF-8 -t IBM-1047 $< > $@
	chtag -tc IBM-1047 $@

build/os31dump.ebc: tests/zos/os31dump.dbx
	@mkdir -p build
	$(ZICONV) -f UTF-8 -t IBM-1047 $< > $@
	chtag -tc IBM-1047 $@

zos-thunkcheck: zos-debug build/os31.ebc
	@test -f zos_os31.ebc.dbg || { \
	    echo 'FAIL zos_os31.ebc.dbg missing: dbx needs the `as -g` side file'; \
	    exit 1; }
	-$(DBX) -c build/os31.ebc ./zash-dbg < /dev/null > $(THUNKLOG) 2>&1
	@n=$$(grep -c 'stopped in ZASHOS31' $(THUNKLOG)); \
	 g=$$(grep -c 'is not defined' $(THUNKLOG)); \
	 if [ $$n -eq 2 ] && [ $$g -eq 0 ]; then \
	    echo "PASS 2 thunk stops, symbols loaded (transcript: $(THUNKLOG))"; \
	 else \
	    echo "FAIL stops=$$n unresolved=$$g"; tail -5 $(THUNKLOG); exit 1; \
	 fi

# Same stop, but it branches the callee address to 8 and lets LE take the
# program check, so build/dump/ gets a CEEDUMP whose traceback ends at the
# call of the thunk and whose storage shows the frame ESPIE walked.  zash guards these calls and
# would survive the program check, hence a debug build without the guard.
build/zash-unguarded: $(ZOSSRC) src/zos_os31.dbg.o $(HDRS)
	@mkdir -p build
	$(ZCC) $(ZCPPFLAGS) -DZASH_OS31_UNGUARDED $(CSTD) $(WARN) $(ZDBGFLAGS) \
	    -march=$(ZARCH) -mzvector -fzos-le-char-mode=ascii \
	    -o $@ $(ZOSSRC) src/zos_os31.dbg.o $(LDLIBS)

zos-dump-live: build/zash-unguarded build/os31dump.ebc
	@mkdir -p $(DUMPDIR) && rm -f $(DUMPDIR)/CEEDUMP.*
	-_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP)' _CEE_DMPTARG=$$(pwd)/$(DUMPDIR) \
	    $(DBX) -c build/os31dump.ebc build/zash-unguarded < /dev/null
	@ls -l $(DUMPDIR)/CEEDUMP.*

# HLASM reads its source as EBCDIC records split at X'15'; the file in git
# is ASCII (UTF-8), so convert a copy first.
src/zos_os31.o: src/zos_os31.s
	$(ZICONV) -f UTF-8 -t IBM-1047 src/zos_os31.s > src/zos_os31.ebc.s
	chtag -tc IBM-1047 src/zos_os31.ebc.s
	$(ZAS) -mgoff -o src/zos_os31.o src/zos_os31.ebc.s
	rm -f src/zos_os31.ebc.s

# dbx resolves a CSECT name from DWARF, so the debug build assembles the same
# source again with -g; the shipped object stays lean.
src/zos_os31.dbg.o: src/zos_os31.s
	$(ZICONV) -f UTF-8 -t IBM-1047 src/zos_os31.s > src/zos_os31.ebc.s
	chtag -tc IBM-1047 src/zos_os31.ebc.s
	$(ZAS) -g -mgoff -o src/zos_os31.dbg.o src/zos_os31.ebc.s
	rm -f src/zos_os31.ebc.s





.c.o:
	$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(OBJS): $(POSIXSRC) $(HDRS)

# Variant builds are one compile-and-link each: no second object tree.
# The Linux build with the z/OS code switched on (SYS_MVS) over simulated MVS
# services, under ASan and UBSan.  No other Linux build has that code: it
# exercises the z/OS builtins, data set redirection, completion and
# globbing, the tagging hooks and the ZOS_* variables.
zash-mvslint: $(SIMSRC) $(HDRS)
	$(CC) $(CPPFLAGS) -DZASH_LINT_MVS $(CSTD) $(WARN) $(SANFLAGS) -o $@ \
	    $(UNITY) tests/tools/mvs_sim.c $(LDLIBS)

mvs-paths-linux-asan: zash-mvslint $(ZTOOLS)/runtest $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat
	ASAN_OPTIONS=detect_leaks=1 ZASH_TEST_SKIP='perf/startup' \
	    ./$(ZTOOLS)/runtest ./zash-mvslint

zash-asan: $(POSIXSRC) $(HDRS)
	$(CC) $(CPPFLAGS) $(CSTD) $(WARN) $(SANFLAGS) -o $@ $(UNITY) $(LDLIBS)

# z/OS release build: 64-bit ASCII (zopen and interactive UNIX).
zos: $(UNITY) $(ZOSSRC) src/zos_os31.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -o zash \
	    $(UNITY) src/zos_os31.o $(LDLIBS)

# On z/OS the input layer reads a script in the character set it is tagged
# with (sys_input_cvt()), so the platform layer is linked as well.
zos-zashcheck: $(CHECK_SRC) src/sys_zos.c src/zos_os31.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) -Isrc -DZASH_CHECK $(ZCFLAGS) \
	    -o zashcheck $(CHECK_SRC) src/sys_zos.c src/zos_os31.o \
	    $(LDLIBS)

zos-zashfmt: $(FMT_SRC) src/mvsfmt.c src/sys_zos.c src/zos_os31.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) -Isrc $(ZCFLAGS) \
	    -o zashfmt $(FMT_SRC) src/mvsfmt.c src/sys_zos.c src/zos_os31.o \
	    $(LDLIBS)

# /bin/sleep on z/OS takes whole seconds -- "0.3" is an error -- and the
# tests order background jobs with sub-second sleeps.  The z/OS test runs
# put a sleep that takes fractions in front of PATH.
$(ZTOOLS)/sleep: tests/tools/zos-sleep.c
	@mkdir -p $(ZTOOLS)
	$(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m32 $(WARN) \
	    -fzos-le-char-mode=ascii -o $@ tests/tools/zos-sleep.c

# The start-up benchmark's clock.  The compiler is chosen in the recipe,
# not by a conditional: z/OS make has .IF, GNU make has ifeq, and one
# recipe both understand is cheaper than two make dialects.  The z/OS
# build is EBCDIC, because the harness that reads the number is the
# system's sh.
$(ZTOOLS)/now: tests/tools/now.c
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m32 $(WARN) \
	        -o $@ tests/tools/now.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tests/tools/now.c; \
	fi

# The body benchmarks' clock: CPU time from getrusage(), to the
# microsecond, where a shell's `times` counts in 1/100 s.  EBCDIC on
# z/OS for the same reason as `now`.
$(ZTOOLS)/cpu: tests/tools/cpu.c
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m32 $(WARN) \
	        -o $@ tests/tools/cpu.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tests/tools/cpu.c; \
	fi

# One child at a time, wall and CPU.  `bench/le-init.sh` cannot use a shell
# loop for that: on z/OS the shell is an LE program, so its children would
# pay the shell's own LE price instead of the price of a bare start.
$(ZTOOLS)/spawn: tests/tools/spawn.c
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m32 $(WARN) \
	        -o $@ tests/tools/spawn.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tests/tools/spawn.c; \
	fi

# A CSI work area read back through the shell's own decoder: tests/zos/
# csi-parse.sh.
$(ZTOOLS)/csi: tests/tools/csi.c src/mvsfmt.c src/mvsfmt.h src/charset.h
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m64 $(WARN) -Isrc \
	        -fzos-le-char-mode=ascii -o $@-ascii \
	        tests/tools/csi.c src/mvsfmt.c; \
	    cp $@-ascii $@; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -Isrc \
	        -o $@ tests/tools/csi.c src/mvsfmt.c; \
	fi

# Parallel C23 test runner and PTY driver (zero harness fork()s and adaptive PTY waits).
$(ZTOOLS)/runtest: tests/tools/runtest.c
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m64 $(WARN) \
	        -o $@ tests/tools/runtest.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tests/tools/runtest.c; \
	fi

$(ZTOOLS)/ptydrive: tests/tools/ptydrive.c
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m64 $(WARN) \
	        -fzos-le-char-mode=ascii -o $@ tests/tools/ptydrive.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tests/tools/ptydrive.c; \
	fi

# What a descriptor really is (type, mode, link count): the security tests
# check that a here-document's temporary file is private and unlinked.
$(ZTOOLS)/fdstat: tests/tools/fdstat.c
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m64 $(WARN) \
	        -fzos-le-char-mode=ascii -o $@ tests/tools/fdstat.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tests/tools/fdstat.c; \
	fi

# codegen (tools/codegen.c) shows what the compiler made of zash: it reads
# the listings, optimisation records and AMBLIST map of a z/OS build.  The
# builds are made on z/OS, below; the tool also reads a copy of one here.
CODEGEN_SRC = tools/codegen.c tools/tool_stubs.c src/parser.c src/util.c \
              src/alias.c src/input.c src/mvsfmt.c

$(ZTOOLS)/codegen: $(CODEGEN_SRC) $(HDRS)
	@mkdir -p $(ZTOOLS)
	@if uname -s | grep -q OS/390; then \
	    $(MAKE) src/zos_os31.o && \
	    $(ZCC) $(ZCPPFLAGS) -Isrc $(ZCFLAGS) -o $@ $(CODEGEN_SRC) \
	        src/sys_zos.c src/zos_os31.o $(LDLIBS); \
	else \
	    $(CC) $(CPPFLAGS) -Isrc $(CFLAGS) $(LDFLAGS) -o $@ \
	        $(CODEGEN_SRC) $(LDLIBS); \
	fi

$(ZTOOLS)/codegen-asan: $(CODEGEN_SRC) $(HDRS)
	@mkdir -p $(ZTOOLS)
	$(CC) $(CPPFLAGS) -Isrc $(CSTD) $(WARN) $(SANFLAGS) -o $@ \
	    $(CODEGEN_SRC) $(LDLIBS)

zos-codegen: $(ZTOOLS)/codegen
	$(SCRIPTSH) tools/codegen/build.sh $(CODEGENDIR)/now
	@./$(ZTOOLS)/codegen top $(CODEGENDIR)/now

zos-codegen-opt: $(ZTOOLS)/codegen
	$(SCRIPTSH) tools/codegen/build.sh $(CODEGENDIR)/now
	@./$(ZTOOLS)/codegen opt $(CODEGENDIR)/now

zos-codegen-diff: $(ZTOOLS)/codegen
	@if [ -z "$(OLD)" ]; then echo 'usage: make zos-codegen-diff OLD=rev' >&2; exit 2; fi
	$(SCRIPTSH) tools/codegen/build.sh $(CODEGENDIR)/now
	$(SCRIPTSH) tools/codegen/build.sh -r $(OLD) $(CODEGENDIR)/old
	@./$(ZTOOLS)/codegen diff $(CODEGENDIR)/old $(CODEGENDIR)/now

# The dump has to be of this source, built with the release flags: codegen
# compares the code in it with the listing, and stops if they differ.
zos-codegen-dump: $(ZTOOLS)/codegen
	@if [ -z "$(DUMP)" ]; then echo 'usage: make zos-codegen-dump DUMP=file|dataset' >&2; exit 2; fi
	$(SCRIPTSH) tools/codegen/build.sh $(CODEGENDIR)/now
	@if [ -f "$(DUMP)" ] || echo "$(DUMP)" | grep / >/dev/null; then \
	    ./$(ZTOOLS)/codegen dump $(CODEGENDIR)/now "$(DUMP)"; \
	else \
	    $(SCRIPTSH) tools/codegen/ipcs.sh "$(DUMP)" > $(CODEGENDIR)/ipcs.txt && \
	    ./$(ZTOOLS)/codegen dump $(CODEGENDIR)/now $(CODEGENDIR)/ipcs.txt; \
	fi

# The same comparison, with what bench/ measures of the two builds and the
# functions each workload enters.  Takes a few minutes; nothing else
# should be running.
zos-codegen-bench: $(ZTOOLS)/codegen $(ZTOOLS)/cpu $(ZTOOLS)/now
	@if [ -z "$(OLD)" ]; then echo 'usage: make zos-codegen-bench OLD=rev' >&2; exit 2; fi
	$(SCRIPTSH) tools/codegen/build.sh $(CODEGENDIR)/now
	$(SCRIPTSH) tools/codegen/build.sh -r $(OLD) $(CODEGENDIR)/old
	$(SCRIPTSH) tools/codegen/build.sh $(CODEGENDIR)/calls calls
	SCRIPTSH=$(SCRIPTSH) $(SCRIPTSH) tools/codegen/bench.sh $(CODEGENDIR)/old \
	    $(CODEGENDIR)/now $(CODEGENDIR)/calls $(CODEGENDIR)/bench
	@./$(ZTOOLS)/codegen bench $(CODEGENDIR)/calls $(CODEGENDIR)/old \
	    $(CODEGENDIR)/now $(CODEGENDIR)/bench/results

# build and both its test passes instead.
check:
	@if uname -s | grep OS/390 >/dev/null; then \
	    $(MAKE) zos-check; \
	else \
	    $(MAKE) zash zashcheck zashfmt $(ZTOOLS)/now $(ZTOOLS)/runtest \
	        $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat $(ZTOOLS)/codegen && \
	        ./$(ZTOOLS)/runtest ./zash; \
	fi

# Other shells' regression suites (tests/conformance/README.md): FreeBSD's
# bin/sh/tests and NetBSD's tests/bin/sh.  Each is fetched at a pinned
# commit under build/conformance, again when the pin moves (the fetch
# scripts do nothing otherwise), and a run fails on any change from its
# known list.  conform runs both, and stops at the first that fails.
conform: conform-freebsd conform-netbsd

conform-build:
	@if uname -s | grep OS/390 >/dev/null; then \
	    $(MAKE) zos; \
	else \
	    $(MAKE) zash; \
	fi

conform-freebsd: conform-build
	@if command -v git >/dev/null 2>&1; then \
	    sh tests/conformance/fetch-freebsd.sh; \
	elif [ ! -d build/conformance/freebsd/bin/sh/tests ]; then \
	    echo 'no git: copy the tests across (tests/conformance/README.md)'; \
	    exit 1; \
	fi
	sh tests/conformance/freebsd.sh ./zash

conform-netbsd: conform-build
	@if command -v git >/dev/null 2>&1; then \
	    sh tests/conformance/fetch-netbsd.sh; \
	elif [ ! -d build/conformance/netbsd/tests/bin/sh ]; then \
	    echo 'no git: copy the tests across (tests/conformance/README.md)'; \
	    exit 1; \
	fi
	@# The harness runs under dash or bash where there is one: IBM's /bin/sh
	@# hangs in its watchdog (tests/conformance/README.md).
	hsh=$$(command -v dash || command -v bash || echo sh); \
	    NETBSD_HARNESS_SH="$$hsh" "$$hsh" tests/conformance/netbsd.sh ./zash

# z/OS has no ASan, but Language Environment has two heap checkers, and
# IBM advises against running them together (LE Programming Reference,
# HEAPCHK), so the suite runs once under each.  Either turns damage into a
# U4042 abend.
#
# ZHEAPCHK validates the whole heap on every request.  It does not look
# inside heap pool cells, so the pools are off.  STORAGE fills new heap
# with X'FE' and freed heap with X'DE': HEAPCHK then checks the free areas
# too (a write after free), and a read of storage never written comes back
# as garbage instead of a lucky zero.  The third STORAGE value, the stack,
# has no effect on an AMODE 64 stack.
#
# ZHEAPZONES puts a 32-byte check zone after every element, below the bar
# (__malloc31, for the AMODE 31 calls) and above, checked when it is
# freed.  It covers heap pools as well, so those are left as the site has
# them.
#
# Meant for a run on the real system:
#   make zos-heapcheck
ZHEAPCHK   = HEAPCHK(ON) HEAPPOOLS(OFF) HEAPPOOLS64(OFF) STORAGE(FE,DE,NONE)
ZHEAPZONES = HEAPZONES(32,ABEND,32,ABEND)
zos-heapcheck: zos zos-zashcheck zos-zashfmt $(ZTOOLS)/sleep $(ZTOOLS)/csi \
               $(ZTOOLS)/runtest $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat
	@mkdir -p $(DUMPDIR) && rm -f $(DUMPDIR)/CEEDUMP.*
	@echo '== pass 1: $(ZHEAPCHK)'
	_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP),$(ZHEAPCHK)' \
	    _CEE_DMPTARG="$$(pwd)/$(DUMPDIR)" \
	    PATH="$$(pwd)/$(ZTOOLS):$$PATH" ./$(ZTOOLS)/runtest ./zash
	@echo '== pass 2: $(ZHEAPZONES)'
	_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP),$(ZHEAPZONES)' \
	    _CEE_DMPTARG="$$(pwd)/$(DUMPDIR)" \
	    PATH="$$(pwd)/$(ZTOOLS):$$PATH" ./$(ZTOOLS)/runtest ./zash

# STACKPROTECT, which IBM recommends against stack overlays (Open XL
# spells it -fstack-protector-all), puts a canary above every frame's
# locals and checks it at the return: a smashed return address ends the
# process where it happened, instead of surfacing later as heap damage.
# The check build runs the suite once under the canaries and the full
# HEAPCHK pass together: canaries for the stack, the heap walk for the
# heap.  HEAPZONES stays out (IBM advises against combining it with
# HEAPCHK) and the pools are off, as in pass 1 of zos-heapcheck.
#
#   make zos-stackcheck
zash-spc: $(UNITY) $(ZOSSRC) src/zos_os31.o $(HDRS)
	$(ZCC) $(ZCPPFLAGS) $(ZCFLAGS) -fstack-protector-all \
	    -o $@ $(UNITY) src/zos_os31.o $(LDLIBS)

zos-stackcheck: zash-spc $(ZTOOLS)/sleep $(ZTOOLS)/csi \
                $(ZTOOLS)/runtest $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat
	@mkdir -p $(DUMPDIR) && rm -f $(DUMPDIR)/CEEDUMP.*
	_CEE_RUNOPTS='TRAP(ON),TERMTHDACT(UADUMP),$(ZHEAPCHK)' \
	    _CEE_DMPTARG="$$(pwd)/$(DUMPDIR)" \
	    PATH="$$(pwd)/$(ZTOOLS):$$PATH" ./$(ZTOOLS)/runtest ./zash-spc

# LE's other checker: no per-call heap walk, but a report at normal
# termination naming every allocation still live at exit.  Each process
# writes one CEEDUMP into build/leaks, for reading when a leak is
# suspected; tests/zos/leak.sh is the part that fails by itself.
#
# zash/limits dies of storage exhaustion here: the checker keeps an entry
# for every allocation still live, and that test recurses very deep.
#
#   make zos-leakcheck
zos-leakcheck: zos zos-zashcheck zos-zashfmt $(ZTOOLS)/sleep $(ZTOOLS)/csi \
               $(ZTOOLS)/runtest $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat
	@rm -rf build/leaks && mkdir -p build/leaks
	_CEE_RUNOPTS='HEAPCHK(ON,0,0,16,0)' \
	    _CEE_DMPTARG="$$(pwd)/build/leaks" \
	    ZASH_TEST_SKIP='zash/limits' \
	    PATH="$$(pwd)/$(ZTOOLS):$$PATH" ./$(ZTOOLS)/runtest ./zash
	@echo "reports in build/leaks: $$(ls build/leaks | wc -l)"

# What storage the shell uses, from Language Environment's own report: one
# line per workload here, the whole reports in build/storage.  The numbers
# to compare with are in bench/README.md.
#
#   make zos-storage
zos-storage: zos
	sh bench/storage.sh ./zash build/storage

asan: zash-asan zashcheck-asan zashfmt-asan $(ZTOOLS)/codegen-asan $(ZTOOLS)/runtest $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat
	ASAN_OPTIONS=detect_leaks=1:abort_on_error=0 ZASH_TEST_SKIP='perf/startup' \
	    ZASHCHECK=$$(pwd)/zashcheck-asan ZASHFMT=$$(pwd)/zashfmt-asan \
	    CODEGEN=$$(pwd)/$(ZTOOLS)/codegen-asan \
	    ./$(ZTOOLS)/runtest ./zash-asan

# Valgrind emulates posix_spawn() with fork+exec and so cannot hand an exec
# failure back to the caller, and it does not let a program lower its own
# descriptor limit; the two tests that need those are left out.
# Compile the z/OS build's C on Linux, as far as that can go: sys_zos.c
# against declarations transcribed from the z/OS headers
# (tests/tools/zos-shim), alone and in the unity build, everything else with
# SYS_MVS forced on.  Catches type errors and warnings in code that only
# z/OS would otherwise see, and a source that does not compile by itself.
zos-lint:
	$(CC) $(CSTD) $(WARN) -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE \
	    -Itests/tools/zos-shim -include tests/tools/zos-shim/zos_shim.h \
	    -fsyntax-only src/sys_zos.c
	$(CC) $(CSTD) $(WARN) -D_XOPEN_SOURCE=700 -D_DEFAULT_SOURCE \
	    -Itests/tools/zos-shim -include tests/tools/zos-shim/zos_shim.h \
	    -fsyntax-only $(UNITY)
	@listed=$$(printf '%s\n' $(COMMON) $(MVSSRC) src/sys_posix.c \
	    src/sys_zos.c | sort); \
	included=$$(sed -n 's/^#include "\(.*\.c\)"$$/src\/\1/p' $(UNITY) | sort); \
	[ "$$listed" = "$$included" ] || \
	    { echo 'zos-lint: COMMON and MVSSRC do not match $(UNITY)' >&2; exit 1; }
	@! grep -nE '^(ifeq|ifneq|ifdef|ifndef|else|endif)[[:space:](]|\$$\(shell[[:space:]]' Makefile || \
	    { echo 'Makefile: GNU make only syntax, which z/OS make cannot parse' >&2; exit 1; }
	for f in $(COMMON) $(MVSSRC); do \
	    $(CC) $(CPPFLAGS) $(CSTD) $(WARN) -DZASH_LINT_MVS -fsyntax-only $$f || exit 1; \
	done

# libFuzzer targets (clang).  Each is built from its harness in fuzz/, the
# parts of the shell it exercises, and, unless it needs none, fuzz/stubs.c:
# weak stand-ins for the rest.  `make fuzz` builds them all and runs each
# for FUZZTIME seconds.
FUZZTIME = 60
# With the z/OS code, which parses names and work areas that others wrote.
FUZZCC = $(CC) $(CPPFLAGS) -DZASH_LINT_MVS $(CSTD) $(WARN) -g -O3 \
         -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=all
FUZZ_STUBS = fuzz/stubs.c
# Expansion and what it needs: the core several harnesses share.
FUZZ_CORE = src/expand.c src/parser.c src/pattern.c src/arith.c src/var.c \
            src/alias.c src/input.c src/mvsfmt.c src/util.c

FUZZ_MVSFMT_SRC = fuzz/mvsfmt.c src/mvsfmt.c
fuzz-mvsfmt: $(FUZZ_MVSFMT_SRC) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_MVSFMT_SRC)

FUZZ_PATTERN_SRC = fuzz/pattern.c src/pattern.c
fuzz-pattern: $(FUZZ_PATTERN_SRC) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_PATTERN_SRC)

FUZZ_PARSER_SRC = fuzz/parser.c src/parser.c src/unparse.c src/alias.c \
                  src/input.c src/util.c
fuzz-parser: $(FUZZ_PARSER_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_PARSER_SRC) $(FUZZ_STUBS)

FUZZ_ARITH_SRC = fuzz/arith.c src/arith.c src/util.c
fuzz-arith: $(FUZZ_ARITH_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_ARITH_SRC) $(FUZZ_STUBS)

FUZZ_PRINTF_SRC = fuzz/printf.c src/printf.c src/util.c
fuzz-printf: $(FUZZ_PRINTF_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_PRINTF_SRC) $(FUZZ_STUBS)

FUZZ_EXPAND_SRC = fuzz/expand.c $(FUZZ_CORE)
fuzz-expand: $(FUZZ_EXPAND_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_EXPAND_SRC) $(FUZZ_STUBS)

FUZZ_ZASHFMT_SRC = fuzz/zashfmt.c tools/tool_stubs.c src/parser.c src/util.c \
                   src/alias.c src/input.c src/mvsfmt.c
fuzz-zashfmt: $(FUZZ_ZASHFMT_SRC) tools/zashfmt.c $(HDRS)
	$(FUZZCC) -UZASH_LINT_MVS -Isrc -o $@ $(FUZZ_ZASHFMT_SRC)

FUZZ_ZASHCHECK_SRC = fuzz/zashcheck.c tools/tool_stubs.c src/parser.c \
                     src/util.c src/alias.c src/input.c src/mvsfmt.c
fuzz-zashcheck: $(FUZZ_ZASHCHECK_SRC) tools/zashcheck.c $(HDRS)
	$(FUZZCC) -UZASH_LINT_MVS -Isrc -DZASH_CHECK -o $@ $(FUZZ_ZASHCHECK_SRC)

FUZZ_TEST_SRC = fuzz/test.c src/test.c src/util.c
fuzz-test: $(FUZZ_TEST_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_TEST_SRC) $(FUZZ_STUBS)

FUZZ_COND_SRC = fuzz/cond.c src/cond.c src/test.c $(FUZZ_CORE)
fuzz-cond: $(FUZZ_COND_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_COND_SRC) $(FUZZ_STUBS)

FUZZ_INTERACT_SRC = fuzz/interact.c src/interact.c src/edit_builtin.c \
                    $(FUZZ_CORE)
fuzz-interact: $(FUZZ_INTERACT_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_INTERACT_SRC) $(FUZZ_STUBS)

FUZZ_COMPLETE_SRC = fuzz/complete.c src/complete.c src/var.c src/alias.c \
                    src/mvsfmt.c src/util.c
fuzz-complete: $(FUZZ_COMPLETE_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_COMPLETE_SRC) $(FUZZ_STUBS)

FUZZ_EDIT_SRC = fuzz/edit.c src/util.c
fuzz-edit: $(FUZZ_EDIT_SRC) src/edit_builtin.c $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_EDIT_SRC) $(FUZZ_STUBS)

FUZZ_BUILTINS_SRC = fuzz/builtins.c src/builtin_ext.c src/arith.c src/var.c \
                    src/alias.c src/util.c
fuzz-builtins: $(FUZZ_BUILTINS_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_BUILTINS_SRC) $(FUZZ_STUBS)

FUZZ_HISTORY_SRC = fuzz/history.c src/history.c src/util.c
fuzz-history: $(FUZZ_HISTORY_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_HISTORY_SRC) $(FUZZ_STUBS)

FUZZ_READ_SRC = fuzz/read.c src/printf.c src/var.c src/alias.c src/util.c
fuzz-read: $(FUZZ_READ_SRC) src/builtin.c $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_READ_SRC) $(FUZZ_STUBS)

FUZZ_TRAP_SRC = fuzz/trap.c src/trap.c src/util.c
fuzz-trap: $(FUZZ_TRAP_SRC) $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_TRAP_SRC) $(FUZZ_STUBS)

FUZZ_EXEC_SRC = fuzz/exec.c src/cond.c src/test.c src/printf.c \
                src/builtin_ext.c src/unparse.c $(FUZZ_CORE)
fuzz-exec: $(FUZZ_EXEC_SRC) src/exec.c $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_EXEC_SRC) $(FUZZ_STUBS)

FUZZ_OPTS_SRC = fuzz/opts.c src/util.c
fuzz-opts: $(FUZZ_OPTS_SRC) src/main.c $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_OPTS_SRC) $(FUZZ_STUBS)

FUZZ_JOBS_SRC = fuzz/jobs.c src/util.c
fuzz-jobs: $(FUZZ_JOBS_SRC) src/jobs.c $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_JOBS_SRC) $(FUZZ_STUBS)

FUZZ_REDIR_SRC = fuzz/redir.c $(FUZZ_CORE)
fuzz-redir: $(FUZZ_REDIR_SRC) src/redir.c $(FUZZ_STUBS) $(HDRS)
	$(FUZZCC) -o $@ $(FUZZ_REDIR_SRC) $(FUZZ_STUBS)

FUZZ_CODEGEN_SRC = fuzz/codegen.c tools/tool_stubs.c src/parser.c src/util.c \
                   src/alias.c src/input.c src/mvsfmt.c
fuzz-codegen: $(FUZZ_CODEGEN_SRC) tools/codegen.c $(HDRS)
	$(FUZZCC) -UZASH_LINT_MVS -Isrc -o $@ $(FUZZ_CODEGEN_SRC)

FUZZ_TARGETS = fuzz-mvsfmt fuzz-pattern fuzz-parser fuzz-arith fuzz-printf \
               fuzz-expand fuzz-zashfmt fuzz-zashcheck fuzz-test fuzz-cond \
               fuzz-interact fuzz-complete fuzz-edit fuzz-builtins \
               fuzz-history fuzz-read fuzz-trap fuzz-exec fuzz-opts fuzz-jobs \
               fuzz-redir fuzz-codegen

# Each target gets inputs of up to 512 bytes unless listed in the case.
fuzz: $(FUZZ_TARGETS)
	for t in $(FUZZ_TARGETS); do \
	    n=$${t#fuzz-}; len=512; \
	    case $$n in \
	    pattern|printf) len=256 ;; \
	    complete) len=1024 ;; \
	    mvsfmt|parser|zashfmt|zashcheck) len=4096 ;; \
	    codegen) len=65536 ;; \
	    esac; \
	    mkdir -p fuzz/corpus/$$n || exit 1; \
	    ./$$t -max_total_time=$(FUZZTIME) -max_len=$$len fuzz/corpus/$$n || exit 1; \
	done

# Bounded model checking (CBMC) on pure, setjmp-free decoders and helpers.
cbmc:
	CBMC="$(CBMC)" CC="$(CC)" sh formal/run-cbmc.sh

valgrind: zash $(ZTOOLS)/runtest $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat
	ZASH_TEST_WRAP="valgrind -q --error-exitcode=99 --trace-children=no --leak-check=full --errors-for-leak-kinds=definite" \
	ZASH_TEST_SKIP="posix/execfail posix/cmdsub-stderr posix/shell-startup-input scripts/library zash/ulimit zash/diag-bound zash/subshell-script-fd proc/notfound perf/startup" \
	    ./$(ZTOOLS)/runtest ./zash

# z/OS: 64-bit ASCII release build + companion tools.
zos-check: zos zos-zashcheck zos-zashfmt $(ZTOOLS)/sleep $(ZTOOLS)/csi $(ZTOOLS)/runtest \
           $(ZTOOLS)/ptydrive $(ZTOOLS)/fdstat $(ZTOOLS)/codegen
	PATH="$$(pwd)/$(ZTOOLS):$$PATH" ./$(ZTOOLS)/runtest ./zash

bench: zash $(ZTOOLS)/now $(ZTOOLS)/spawn $(ZTOOLS)/cpu
	sh bench/run.sh $$(pwd)/zash
	sh bench/startup.sh $$(pwd)/zash

compdb:
	@mkdir -p build
	@{ printf '[\n'; first=1; \
	for f in $(COMMON) src/sys_$(SYS).c; do \
	    [ "$$first" = 1 ] || printf ',\n'; first=0; \
	    printf '{"directory":"%s","file":"%s","command":"%s %s %s -c %s"}' \
	        "$$(pwd)" "$$f" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)" "$$f"; \
	done; \
	for f in $(MVSSRC); do \
	    printf ',\n{"directory":"%s","file":"%s","command":"%s %s -DZASH_LINT_MVS %s -c %s"}' \
	        "$$(pwd)" "$$f" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)" "$$f"; \
	done; \
	printf ',\n{"directory":"%s","file":"tools/tool_stubs.c","command":"%s %s -Isrc %s -c tools/tool_stubs.c"}' \
	    "$$(pwd)" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)"; \
	printf ',\n{"directory":"%s","file":"tools/zashfmt.c","command":"%s %s -Isrc %s -c tools/zashfmt.c"}' \
	    "$$(pwd)" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)"; \
	printf ',\n{"directory":"%s","file":"tools/mk2ninja.c","command":"%s %s %s -c tools/mk2ninja.c"}' \
	    "$$(pwd)" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)"; \
	printf ',\n{"directory":"%s","file":"tools/codegen.c","command":"%s %s -Isrc %s -c tools/codegen.c"}' \
	    "$$(pwd)" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)"; \
	printf ',\n{"directory":"%s","file":"tools/zashcheck.c","command":"%s %s -Isrc -DZASH_CHECK %s -c tools/zashcheck.c"}' \
	    "$$(pwd)" "$(CC)" "$(CPPFLAGS)" "$(CSTD) $(WARN)"; \
	printf '\n]\n'; } > build/compile_commands.json

# build.ninja, converted from this file by a C program.  It needs nothing but
# a compiler, so somebody without make can build and run it by hand.  To set
# a macro, as with make, run it that way: build/mk2ninja CC=clang-21.
ninja: build/mk2ninja
	./build/mk2ninja

build/mk2ninja: tools/mk2ninja.c
	@mkdir -p build
	@if uname -s | grep -q OS/390; then \
	    $(ZCC) $(ZCPPFLAGS) $(CSTD) -O3 -m64 $(WARN) \
	        -fzos-le-char-mode=ascii -o $@ tools/mk2ninja.c; \
	else \
	    $(CC) $(CPPFLAGS) $(CSTD) -O3 $(WARN) -o $@ tools/mk2ninja.c; \
	fi

format:
	$(CLANG_FORMAT) -i src/*.c src/*.h tools/*.c tools/codegen/*.c

# Line coverage of the test suite, with GCC and gcov.  One compile command;
# the counters land in cov/.  Prints a per-file summary; `gcov` leaves the
# annotated sources in cov/*.gcov.
coverage:
	rm -rf cov && mkdir cov
	gcc $(CPPFLAGS) $(CSTD) -Werror -O0 --coverage -DZASH_COVERAGE -o cov/zash \
	    $(UNITY) $(LDLIBS)
	-sh tests/run.sh cov/zash
	gcov -o cov cov/zash-*.gcda >cov/gcov.log 2>&1; mv ./*.gcov cov/; \
	cd cov && \
	awk '/^File .src\//{f=$$2} /^Lines executed/ && f {split($$2,a,":"); \
	    printf "%-24s %7s of %s\n", f, a[2], $$4; f=""}' gcov.log | tr -d "'"; \
	tail -n 1 gcov.log

# The source reference.  build/docs/html/ for browsing, and
# build/docs/zash-reference.pdf as one file to send: Doxygen's LaTeX output
# built with pdflatex, which needs its packages installed (Fedora:
# texlive-{amsfonts,wasysym,fancyhdr,cmap,tocbibind,etoolbox,float,varwidth,
# adjustbox,alphalph,caption,changepage,enumitem,etoc,fancyvrb,geometry,
# hanging,multirow,natbib,newunicodechar,stackengine,tabularray,tocloft,ulem,
# xltabular,ec,cm-super,metafont,collection-fontsrecommended}).  Without
# pdflatex, build/docs/html is all you get.  The LaTeX build is quiet unless
# it fails; its log is build/docs/latex.log.
doc:
	@rm -rf build/docs/html build/docs/latex build/docs/zash-reference.pdf
	@mkdir -p build/docs
	doxygen Doxyfile
	@if command -v pdflatex >/dev/null 2>&1; then \
	    $(MAKE) -C build/docs/latex > build/docs/latex.log 2>&1 \
	        && cp build/docs/latex/refman.pdf build/docs/zash-reference.pdf \
	        && echo "build/docs/zash-reference.pdf"; \
	else \
	    echo "doc: pdflatex not found, build/docs/html only"; \
	fi

# HTML and PDF of the two documents, in build/docs/ (which is not committed).
# The PDF comes from the HTML through a headless browser, so no LaTeX
# installation is needed; without one, the HTML is still written.
# The colours are the ones docs/zash-spec.typ uses.
# z/OS make has no $(shell) and rejects ?=, so the recipe finds the browser.
# Set CHROME on the command line to override it.
DOCS = README DESIGN
CHROME =

docs: doc
	@mkdir -p build/docs
	printf '%s\n' \
	    'body { max-width: 46em; margin: 2em auto; padding: 0 1em;' \
	    '       font: 16px/1.55 Helvetica, Arial, sans-serif; color: #1b1f24;' \
	    '       -webkit-print-color-adjust: exact; print-color-adjust: exact; }' \
	    'h1 { border-bottom: 2px solid #3fb950; padding-bottom: .2em; }' \
	    'a { color: #1f5fa8; }' \
	    'code { color: #7a3e9d; }' \
	    'pre { background: #f6f8fa; border: 1px solid #d0d7de; padding: .6em;' \
	    '      white-space: pre-wrap; }' \
	    'th { background: #eef3fb; }' \
	    'tr:nth-child(even) td { background: #fafbfc; }' \
	    'blockquote { border-left: 4px solid #3fb950; margin-left: 0;' \
	    '             padding-left: 1em; color: #57606a; }' \
	    'img { max-width: 100%; }' > build/docs/style.css
	for d in $(DOCS); do \
	    awk '/^<p align="center">$$/{print "<p align=\"center\"><img " \
	        "src=\"docs/zash-logo.svg\" alt=\"zash\" width=\"128\"></p>"; \
	        skip=1; next} skip && /^<\/p>$$/{skip=0; next} !skip' \
	        $$d.md > build/docs/$$d.md; \
	    pandoc -s --embed-resources --resource-path=. \
	        --metadata pagetitle="zash $$d" --css build/docs/style.css \
	        -o build/docs/$$d.html build/docs/$$d.md || exit 1; \
	    rm -f build/docs/$$d.md; \
	    chrome="$(CHROME)"; \
	    [ -n "$$chrome" ] || \
	        chrome=$$(command -v google-chrome || command -v chromium || \
	            command -v chromium-browser); \
	    if [ -n "$$chrome" ]; then \
	        $$chrome --headless --disable-gpu --no-sandbox \
	            --no-pdf-header-footer --user-data-dir=build/docs/.chrome \
	            --print-to-pdf="$$(pwd)/build/docs/$$d.pdf" \
	            "file://$$(pwd)/build/docs/$$d.html" >/dev/null 2>&1 || exit 1; \
	    else \
	        echo "docs: no browser found, build/docs/$$d.html only"; \
	    fi; \
	done

# The language specification: docs/zash-spec.typ, typeset by typst.
spec:
	sh docs/spec-pdf.sh

# The pages are mdoc.  groff is on z/OS as well as Linux, so this is the same
# check on both; -z reads the markup without writing the page.
man:
	groff -mdoc -Tutf8 -ww -z man/zash.1 man/zashbuiltins.1 man/zashcheck.1 man/zashfmt.1

# The documentation that needs a tool z/OS does not have: typst for the
# specification, Doxygen for the source reference.
other-docs: spec doc

tidy: compdb
	$(CLANG_TIDY) -p build $(COMMON) $(MVSSRC) src/sys_$(SYS).c tools/tool_stubs.c tools/zashfmt.c tools/zashcheck.c \
	    tools/mk2ninja.c tools/codegen.c

# No prerequisite: on z/OS the generic zash target needs objects that only
# the Linux build produces.  zopen builds first and then installs.
install: zashcheck zashfmt
	mkdir -p $(DESTDIR)$(BINDIR) $(DESTDIR)$(MANDIR)/man1
	cp zash $(DESTDIR)$(BINDIR)/zash
	cp zashcheck $(DESTDIR)$(BINDIR)/zashcheck
	cp zashfmt $(DESTDIR)$(BINDIR)/zashfmt
	cp man/zash.1 man/zashbuiltins.1 man/zashcheck.1 man/zashfmt.1 $(DESTDIR)$(MANDIR)/man1/
	@if uname -s | grep OS/390 >/dev/null; then \
	    chtag -tc ISO8859-1 $(DESTDIR)$(MANDIR)/man1/zash.1 \
	        $(DESTDIR)$(MANDIR)/man1/zashbuiltins.1 \
	        $(DESTDIR)$(MANDIR)/man1/zashcheck.1 \
	        $(DESTDIR)$(MANDIR)/man1/zashfmt.1; \
	    if command -v groff >/dev/null 2>&1; then \
	        mkdir -p $(DESTDIR)$(MANDIR)/cat1; \
	        for p in zash zashbuiltins zashcheck zashfmt; do \
	            groff -mdoc -Tascii -P-cbo "man/$$p.1" 2>/dev/null | \
	                $(ZICONV) -f ISO8859-1 -t IBM-1047 \
	                > "$(DESTDIR)$(MANDIR)/cat1/$$p.1" && \
	            chtag -tc IBM-1047 "$(DESTDIR)$(MANDIR)/cat1/$$p.1"; \
	        done; \
	    fi; \
	fi

dist:
	@ver=$$(sed -n 's/^#define ZASH_VERSION "\(.*\)"$$/\1/p' src/shell.h); \
	mkdir -p build; \
	git archive --format=tar.gz --prefix="zash-$$ver/" -o "build/zash-$$ver.tar.gz" HEAD; \
	echo "build/zash-$$ver.tar.gz"

rpm:
	sh packaging/rpm/build.sh

# Everything a build writes is under build/, docs/, cov/, tests/out/,
# fuzz/corpus/, named zash*, or a .o/.txt in the tree root, so clean
# deletes by those patterns instead of naming targets: a new variant or a
# new experiment never needs an edit here.  Make cannot know what a recipe
# writes, which is why out-of-tree builds exist; a naming discipline gets
# the same result without a second object tree to keep in step.
clean:
	rm -rf build cov tests/out fuzz/corpus
	rm -f *.o src/*.o src/*.ebc.s *.txt *.amblist
	rm -f zash* fuzz-* compile_commands.json build.ninja .ninja_*

.PHONY: zash-posix zashcheck-posix zashfmt-posix debug attach listings \
        fuzz cbmc zos-lint mvs-paths-linux-asan all check conform conform-build conform-freebsd conform-netbsd asan valgrind bench compdb ninja format tidy \
        doc docs spec man other-docs coverage install dist rpm clean \
        zos zos-zashcheck zos-zashfmt zos-check zos-heapcheck zos-stackcheck zos-leakcheck zos-storage zos-debug \
        zos-dbx zos-attach zos-dump zos-amblist dump listing zos-thunkcheck \
        world \
        zos-codegen zos-codegen-opt zos-codegen-diff zos-codegen-dump zos-codegen-bench \
        zos-dump-live
