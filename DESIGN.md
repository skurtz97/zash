<p align="center">
  <img src="docs/zash-logo.svg" alt="zash" width="220">
</p>

# zash design

<p align="center">Sean Kurtz</p>

This is the reference for how zash is built and why. It records
decisions, not a wish list. Where something is planned but not built, or
written but not yet verified on z/OS, it says so.

## Contents

1. [What zash is](#what-zash-is)
2. [Language level](#language-level)
3. [Source layout](#source-layout)
4. [Process creation](#process-creation) (the central design point)
5. [Character sets](#character-sets)
6. [Memory](#memory)
7. [Parsing](#parsing)
8. [Expansion](#expansion)
9. [Redirection](#redirection)
10. [Variables](#variables)
11. [Errors and unwinding](#errors-and-unwinding)
12. [Signals and traps](#signals-and-traps)
13. [Builtins](#builtins)
14. [The z/OS layer](#the-zos-layer)
    - [File tags and automatic conversion](#file-tags-and-automatic-conversion)
    - [MVS names: completion, redirection, and the catalog](#mvs-names-completion-redirection-and-the-catalog)
    - [Per-command z/OS options](#per-command-zos-options)
    - [Checking z/OS code off z/OS](#checking-zos-code-off-zos)
15. [HLASM](#hlasm)
16. [Testing](#testing)
17. [Deliberate differences from other shells](#deliberate-differences-from-other-shells)
18. [Extensions](#extensions)
19. [zashcheck](#zashcheck)
20. [The interactive layer](#the-interactive-layer)
21. [Job control](#job-control)
22. [Roadmap](#roadmap)
23. [Open questions](#open-questions)

## What zash is

A replacement for the z/OS `/bin/sh`, modelled on FreeBSD's `sh`: a small,
quick POSIX shell of the Almquist family, with enough interactive support
to serve as a login shell. The intended users are shops with tight MSU
budgets, or shops that care how much CPU their scripts burn and do not
want to move every UNIX user to bash or zsh.

zash is new code. FreeBSD sh and dash are the models for behaviour and
for the overall shape (a tree-walking evaluator, a stack allocator,
buffered builtin output), but the internals differ where z/OS makes the
classic ash choices expensive or unsafe. The two main cases are process
creation and character encoding.

## Language level

- C23, compiled with `-std=c23` and no compiler extensions beyond a
  few attributes that are wrapped in macros. C17 was the default until
  both toolchains could be relied on at C23: IBM Open XL C/C++ 2.2
  (clang 21.1) reports `__STDC_VERSION__` 202311 and accepts
  `-std=c23`, so there is nothing left to hold back for.
- Clang on Linux, IBM Open XL C/C++ (Clang-based) on z/OS. CI pins
  clang 21, the clang Open XL 2.2 is built on, so the Linux jobs see
  the C23 front end that z/OS compiles with. The tree
  also builds cleanly with GCC (`-std=c2x -pedantic -Wall -Wextra`),
  which is checked from time to time to keep the code honest. The
  z/OS XL C/C++ (`xlc`) is not a target.
- What the code uses from C23: `[[noreturn]]`, `[[nodiscard]]`,
  `[[fallthrough]]`, `static_assert`, `alignas`, `constexpr`, `nullptr`,
  fixed-underlying-type enums (`enum name : uint8_t`), `<stdbool.h>`,
  designated initialisers, compound literals, flexible array members,
  `static` array parameters. Standard-library `<stdbit.h>` is not
  included directly; checked integer arithmetic (`ckd_add`, `ckd_sub`,
  `ckd_mul`) uses `<stdckdint.h>` on Linux via
  `__has_include(<stdckdint.h>)` and falls back to
  `__builtin_*_overflow` in `src/shell.h` on z/OS.
- Three attributes are used directly, as standard attributes:
  `[[noreturn]]` and `[[nodiscard]]` on declarations and
  `[[fallthrough]]` in a `switch`. Every fallible function in a public
  header carries `[[nodiscard]]` so ignored errors fail at compile time.
  Two more, `UNREACHABLE()` and `PRINTFLIKE` for format checking, remain
  macros in `shell.h` because the standard has no spelling for them yet.
- Constants are `constexpr` where a typed constant is better: the
  IGGCSI00 work-area offsets and sizes, `MVS_DSN_MAX`, `CSI_WORK`,
  `PDS_DIRBLK`. A `constexpr` in C is a constant expression, so it can
  still bound an array (`unsigned char work[CSI_WORK]`), give a type to
  a value, and be checked with `static_assert`. Feature switches that
  `#if` reads, and sets of related integer constants, stay macros and
  anonymous `enum`s: `#if` cannot see a `constexpr`.
- `nullptr` everywhere a null pointer constant is meant; `NULL` is not
  used. Unsafe C89 functions (`atoi`, `atol`, `sprintf`, `strcpy`,
  `strcat`, `gets`, `scanf`, `alloca`) are forbidden.
- **Safe C23 subset & formal-methods boundary:** Pure decoders,
  matchers, formatters and small platform helpers (`mvsfmt.c`, `pattern.c`,
  `printf.c`, parts of `sys_*.c`) avoid `setjmp`/`longjmp` and use explicit
  `[[nodiscard]]` integer/boolean return codes, typed enums, and checked
  arithmetic, so that they can be model-checked. Bounded model checking
  (**ESBMC**, `./build.sh prove`, before every release) proves for all inputs up
  to a size that these have no undefined behaviour and keep their
  promises across **59 proofs in 12 modules** (`formal/`): the decoders of
  `mvsfmt.c`, the arena and string builder (`util.c`, including empty arenas),
  the arithmetic operators and reading of numbers (`arith.c`), the line editor's
  editing functions (`edit_builtin.c`), pattern matching helpers (`pattern.c`),
  `printf` escape/width/integer formatting (`printf.c`), portable `vector.h`
  algorithmic equivalence (`vector.c`), ANSI-C quoting, parameter classification
  and `[[ ]]` operators (`parser.c`), literal search/trim and pure
  `substr_range()` slice bounds (`expand.c`), history words (`history.c`),
  prompt escapes (`interact.c`), and `STACK64` sizes (`sys_zos.c`). The rest is
  checked by `clang-tidy` (`./build.sh tidy`), ASan/UBSan/LSan, and
  `libFuzzer` in CI.
- Warnings: `-Wall -Wextra -Wshadow -Wstrict-prototypes
  -Wmissing-prototypes -Wconversion -Wpedantic -Werror` (with
  `-Wno-sign-conversion`), and the tree stays warning-free.

### Style

- Formatting: clang-format (`.clang-format`: LLVM base, 4-space indent,
  80 columns). `./build.sh format` applies it.
- Types are declared as `typedef struct name { ... } name;` and
  `typedef enum name : uint8_t { ... } name;` and are then used by the
  bare name.
  A struct that refers to itself uses `struct name *` inside its own
  body. An enum that only groups constants (flag bits, key codes) stays
  anonymous and gets no typedef.
- Because typedef names share a namespace with variables, a type is
  never given the name of an existing variable or function: hence
  `input_src` (there is a global `input`), `tok_kind` (the current token
  is `tok`) and `arena_marker` (the function is `arena_mark()`).
- Every function and type has a Doxygen comment (`/** @brief ... */`) at
  its definition. A member, constant or macro is documented only where its
  declaration cannot show the meaning, unit or invariant. Prototypes in
  headers are not documented a second time. Longer explanations use Markdown.
  `./build.sh doc` runs Doxygen if it is installed, and `./build.sh docs` renders this
  file and README.md to HTML and PDF in `build/docs/`, which is generated
  and not committed. The PDF comes from the HTML through a headless
  browser, so no LaTeX installation is needed. The colours are in
  `docs/style.css`, and the logo is `docs/zash-logo.svg`.
- `.clang-tidy` and `clice.toml` are provided, and `./build.sh tidy` and
  `./build.sh compdb` drive them.

## Source layout

`src/` has one module per file, each with a narrow header. Standalone
tools live in `tools/`.

| File | Contents |
| --- | --- |
| `shell.h`, `util.c` | heap, arenas, string builder, buffered output, errors |
| `charset.h` | control characters that differ between ASCII and EBCDIC |
| `ast.h` | parse tree types |
| `input.c`, `parser.c`, `parser.h` | input stack, lexer, recursive-descent parser |
| `alias.c` | alias table, `alias`, `unalias` |
| `var.c`, `var.h` | variables, scopes, positional parameters, environment |
| `expand.c`, `expand.h` | word expansion, field splitting, globbing |
| `pattern.c` | `case`/glob/trim pattern matching |
| `arith.c` | `$(( ))`, `(( ))`, `let` |
| `cond.c` | `[[ ]]` evaluator |
| `exec.c`, `exec.h` | evaluator, pipelines, command substitution |
| `jobs.c` | child processes, the job table, job control, `jobs` `fg` `bg` `wait` |
| `unparse.c` | command text for job listings |
| `redir.c` | redirection: real and planned |
| `trap.c` | signals, `trap`, `kill` |
| `builtin.c`, `test.c`, `printf.c` | POSIX builtins, the directory stack and `bind` |
| `builtin_ext.c` | `print`, `whence`, `typeset`, `let`, `setvar`, `ulimit` |
| `builtin_zos.c` | `tag`, `alloc`, `free`, `withdd`, `steplib` (z/OS and simulated-MVS test builds only) |
| `interact.c`, `interact.h` | prompts and reading lines from a terminal |
| `history.c` | history list, `HISTFILE`, `fc` |
| `edit_builtin.c` | the built-in emacs-style line editor |
| `complete.c` | completion candidates and the `complete` builtin |
| `mvsfmt.c`, `mvsfmt.h` | big-endian decoders for IGGCSI00, PDS directories, TIOT, and EBCDIC/ASCII helpers (z/OS, simulated-MVS test, and tool builds only) |
| `sys_posix.c`, `sys_zos.c`, `sys.h` | the platform layer (`spawn()`, file tagging, catalog, BPXWDYN, MVS/DD I/O); Linux MVS test simulator lives in `tests/tools/mvs_sim.c` |
| `zos_os31.s` | LE-conforming XPLINK HLASM thunk (`ZASHOS31`) that `LOAD`s and calls AMODE 31 OS-linkage services (`IGGCSI00`, `BPXWDY2`) via `SAM31` / `BASR R14,R15` / `SAM64` |
| `main.c` | startup, options, exit |
| `linkage.h` | linkage in the unity and separate-file builds |
| `vector.h`, `zvector.h`, `x64vector.h` | SIMD dispatch and z15 (arch13) / SSE4.2 / AVX2 backends |
| `unity.c` | `#include`s the C sources in `src/`: the one file a build of zash compiles |
| `tools/zashcheck.c` | the portability checker, a separate program ([zashcheck](#zashcheck)) |
| `tools/zashfmt.c` | the formatter, a separate program |
| `tools/tool_stubs.c` | shell-core hooks shared by the two standalone tools |
| `tools/dasm.sh`, `tools/dasm-check.sh` | z/OS ASMDASM disassembly wrapper and SIMD regression checker (run under `zash`) |

zash is a unity build: the builds of the shell compile `unity.c` alone, so the compiler can inline across files on z/OS as well, without link-time
optimisation. The files stay separate modules all the same. `./build.sh zos-lint`,
`./build.sh tidy` and the fuzz targets compile them one by one, so each still has
to include what it uses. A function that crosses files but belongs to the
shell alone is marked `UNITY_STATIC` (`src/linkage.h`): `static` in the unity
build, visible in the others. Without a marker a function is one `zashcheck`
or `zashfmt` uses as well. The price is that an edit to any file compiles all
of them.

Everything except `sys_zos.c` compiles and runs on Linux. That is a
design constraint, not a convenience: it is what lets the sanitizers and
Valgrind cover almost the whole shell.

## Process creation

This is where zash differs most from a classic ash, and where the z/OS
performance comes from.

### The cost model

On z/OS, `fork()` creates a new address space and copies the parent into
it. `spawn()` creates the child directly, and with `_BPX_SHAREAS=YES` (or
`REUSE`) in the child's environment the child runs as a task in the
*parent's* address space. That is far cheaper again. `/bin/sh` is fast
on z/OS largely because it uses `spawn()` this way.

A forked child can never share the address space. So the rule is:

> **Never create a process if the work can be done in the shell. If a
> process is needed, use `spawn()`. Use `fork()` only when the language
> requires a copy of the shell itself.**

Measured on z/OS, with the same compiler and source in both address
modes, several of these assumptions turn out to need qualifying:

| | `-m64` | `-m32` |
| --- | --- | --- |
| `fork()` + `wait()`, empty parent | 0.10 ms | 0.10 ms |
| `fork()` + `wait()`, 64 MB touched | 24.5 ms | 28.2 ms |
| start a trivial program | 1.6 ms | 1.6 ms |

There was a fixed penalty for Language Environment at 64 bits, about
4 ms per fork and 28 ms per program start whatever the program did or
held, when these numbers were first taken. It was not the address mode
(an assembler program with no C run-time starts in 0.8 ms at either
width) and not the enclave: it was the 64-bit C run-time on the linklist,
loaded and relocated in every new address space. In the dynamic LPA it
costs nothing, the two widths measure the same, and the real remaining
cost is the one both modes pay:

- A copy cost both modes pay, about 0.4 ms per MB of touched private
  storage. At 64 MB it swamps the address-mode difference and the two
  modes converge.

Two consequences. The rule above still holds, since `spawn()` costs no
more than `fork()` and avoids the copy, and now it rests on the copy
alone: z/OS `fork()` on a small address space is as cheap as any other
system's. The three rows zash used to lose on z/OS (`( : ) &`,
`( cd / ) &`, `( cd / )`) were lost to the run-time load and are no
longer losses, which is why the z/OS build is 64-bit. It has no 2 GB
address-space limit either.

The start-up figure does not appear in `./build.sh bench`, which measures CPU
and not wall time, but it is what a `#!` script or a `zash -c` pays.
LE's `HEAP64`/`HEAPPOOLS64`/`STACK64` settings make no measurable
difference to either cost. `HEAPPOOLS64(ON)` does cut the CPU of a
script's body by 5-14% where the interpreter dominates, so `src/main.c`
builds it in with `#pragma runopts` (OFF is LE's default).

[bench/README.md](bench/README.md) has the numbers and the method;
[docs/investigation.md](docs/investigation.md) has the probe programs
and what they leave open; [README.md](README.md#recommendations) has the
LPA change for a z/OS system.

### What each construct costs

| Construct | Mechanism |
| --- | --- |
| `cmd args` (external) | one `spawn()` |
| `builtin args`, function call | none |
| `a \| b \| c`, all external | one `spawn()` each, no forks |
| `echo x \| cmd` (output-only builtin, not last) | builtin runs in the shell and writes to the pipe, `spawn()` for `cmd` |
| `cmd \| while read ...` (last stage not external) | last stage runs in the shell, `spawn()` for `cmd` |
| `$(cmd args)` (external) | one `spawn()` with stdout on a pipe |
| `$(echo ...)`, `$(printf ...)`, `$(pwd)` | none: output captured in memory |
| `$(<file)` | none: the file is read directly |
| `$(function args)` | none: the function runs in the shell as a subshell would, and what it changes is put back; the first thing it does that cannot be put back (an external command, a pipeline, `trap`, ...) forks there, and the child carries on |
| `$(a \| b)`, all external | one `spawn()` each, no forks: the shell reads the last stage's pipe itself |
| `$(echo "$x" \| sed ...)` | one `spawn()`: the builtin's output is written into the pipe by the shell |
| `(cd dir && cmd)`, `(umask m && cmd)`, `$(cd dir && cmd)` (external, CWD/umask-free args & redirs) | one `__spawn2()` (`SPAWN_SETCWD` / `SPAWN_SETUMASK`) on z/OS or `posix_spawn_file_actions_addchdir_np()` on Linux, no forks |
| a command that is not found, in any of the positions above | none: only the message is printed |
| `cmd &` (external) | one `spawn()` |
| `sh -c 'cmd'`, last command of a script | `exec` in place, no new process |
| `( list )` | `fork()` |
| `{ list; } &`, `$( compound )` | `fork()` |
| compound command or function as a non-last pipeline stage | `fork()` |
| a script with no `#!` line | `spawn()` of zash itself on the script |

Everything `spawn()` needs is computed in the parent: arguments are
expanded, the command is looked up, redirections are opened, and the
child's file descriptors are described by an *fd plan* (see
[Redirection](#redirection)) that maps directly onto `spawn()`'s `fd_map`
argument, so nothing has to run "in the child before exec", and nothing
forces a `fork()`.

### Running builtins without a subshell

POSIX says each pipeline stage and each command substitution runs in a
subshell environment. For an external command that is free. For a builtin
it would normally mean a `fork()`.

zash avoids it for *output-only* builtins (`echo`, `printf`, `pwd`,
`test`, `true`, `false`, `type`): builtins whose only effect is writing
to stdout/stderr. Two things make that safe:

1. Builtins write through `out1`/`out2`, never to fd 1 directly. The
   output object is pointed at a pipe, or at a memory buffer, for the
   duration of the builtin. The real fd table is untouched.
2. Expansion side effects are undone. Expanding the builtin's
   arguments can assign variables (`${x=1}`, `$((i++))`). The expansion
   runs inside a *capture scope* that records every variable change and
   reverts it afterwards, so the visible behaviour matches a subshell.

The same capture scope wraps argument expansion for any command the
parent prepares on behalf of a child (pipeline stages, `&`, `$( )`).

The check runs the other way too, so a subshell can sometimes avoid a
process. `( : )` is a subshell whose body is one output-only builtin with
no redirections and no assignments. Nothing outside it can change, so it
runs in the shell. A `fork()` copies the address space on z/OS, where a
`spawn()` shares it. Measured there, 3000 empty subshells fell from
14.16 s to 0.01 s, against 0.80 s for ksh88, which never forks for
them.

While a builtin writes into a pipe in-process, `SIGPIPE` is ignored and a
failed write ends the builtin, as it would end a subshell.

**The shell must never block on its own pipe.** A builtin writing into a
pipe in-process is only safe if something else is draining it:

- If the reader is already a running process (and the far end of the
  pipeline is not the shell), the builtin streams straight into the pipe.
- If the reader is the shell itself (the last stage running in-shell,
  another in-shell builtin, or the collector of a command substitution),
  the output is gathered in memory first. Up to `PIPE_BUF` bytes are
  guaranteed to fit in an empty pipe and are written with no process at
  all. Anything larger is handed to a forked writer.
- An external last stage is started *before* any in-shell writer runs.

`echo "$line" | read a b` and `x=$(echo "$v" | tr a-z A-Z)` are therefore
free of forks, and `printf '%s' "$megabyte" | while read ...` cannot
deadlock.

Pipes the shell creates are moved above descriptor 9, so they can never
collide with, or be mistaken for, a descriptor the script names.

### A function in `$( )`

`$(function args)` used to fork. `bench/realistic/spool.sh` calls a
`$(money ...)` helper 256 times; `ZASH_PROCSTAT=1` reported `forks=256`,
about 150 us of CPU each on z/OS against ksh93's 5 us for a substitution
it runs without a process. Now the function runs in the shell
(`cmdsub_forkless()` in `exec.c`) and the same script reports `forks=0`:
0.194 s of CPU to 0.080 on z/OS 3.1, 0.096 to 0.072 on Linux, and no
other benchmark moved. The subshell is simulated:

- Output collects in memory. A writer builtin's own redirection
  (`printf ... >&2`) gets an output of its own (`run_writer()`).
- Variables are captured by a scope, which records an assignment even
  when a function's scope is inside it, unless an inner scope holds the
  old value already (a `local`, a temporary assignment). `getopts`'
  position, `$RANDOM`'s generator, `SECONDS` and `$_`, which the table
  does not hold, are put back after it.
- Options, the loop and function depth and, if `cd` ran, the working
  directory (`cwd_save()`) are put back. `exit`, `set -e` and errors end
  the substitution, not the shell. Signal traps wait until it is over.
- What cannot be put back forks at that point (`forkless_need_fork()`):
  an external command or pipeline (they write on descriptor 1, which is
  not the memory buffer), a redirection of descriptor 1 on anything but a
  writer builtin, a background job, a function definition, `unset -f`,
  and the builtins flagged `BI_FORK` (`exec`, `trap`, job and alias
  builtins, `ulimit`, `umask`, `pushd`, `popd`, `alloc`, `free`...). The
  state at that moment is the subshell's, so the child carries on from
  there, and the shell unwinds (`EXC_SUBFORK`) and reads the child's
  output after what it has collected.
- It is not used with an ERR or DEBUG trap set, which would run inside as
  the shell's own, or under job control, where `set` would resync job
  control to a subshell's view.

`tests/zash/cmdsub-forkless.sh` checks each of these against the forked
path, which it must match line for line.

### `_BPX_SHAREAS`

zash does not invent a policy. `spawn()` reads the variable from the
child's environment, so `export _BPX_SHAREAS=YES` in `/etc/profile`
behaves as it does with `/bin/sh`. A one-off `_BPX_SHAREAS=NO daemon &`
works through ordinary assignment syntax.

zash's job is to create as many children as possible with `spawn()`, so
the setting applies to them.

The same holds for `STEPLIB` and `_BPX_SPAWN_SCRIPT`.

zash applies no default of its own. `set -o shareas` is the opt-in: it
adds `_BPX_SHAREAS=YES` for foreground commands only (see
[Per-command z/OS options](#per-command-zos-options)).

It stays opt-in. On an idle z/OS 3.1 LPAR with the 64-bit C run-time in
the dynamic LPA, `_BPX_SHAREAS=NO`, `YES`, `REUSE` and `set -o shareas`
read 0.63, 0.60, 0.60 and 0.64 s on 2000 external spawns, 0.80, 0.82,
0.78 and 0.80 s on `pipeline`, and 0.19, 0.18, 0.18 and 0.19 s on
`deploy`. That is 3 to 5% at best, on spawns alone, and not worth the
surprises of a shared address space to someone who did not ask for one
(`alloc` and `free` are the reason to ask).

### Accounting

The shell counts `spawn()` and `fork()` calls. With `ZASH_PROCSTAT=1` in
the environment it prints the counts at exit. The test suite uses this to
assert that constructs cost what the table above says.

## Character sets

zash builds in 64-bit ASCII mode (`-fzos-le-char-mode=ascii`, matching
the zopen convention; EBCDIC builds have been deprecated and removed).
Even so, the source avoids character-set assumptions:

- No in-band marker bytes. A classic ash encodes quoting inside the
  word as control bytes in the 0x81+ range. In IBM-1047 those are
  ordinary letters (`0x81` is `a`). zash keeps words as a typed list of
  parts (literal, parameter, command substitution, arithmetic), each
  flagged quoted or not. There are no reserved byte values.
- No arithmetic on letters. `a`..`z` are not contiguous in EBCDIC.
  Character tests go through `<ctype.h>`. Bracket ranges use byte order;
  the supported build is ASCII, where `[a-z]` is the alphabet.
- No tables sorted by hand. Lookup tables are hashed, not binary
  searched in source order, because collation differs.
- Character literals only. Never a numeric code for a character.

zash copies bytes and transcodes nothing, the way `/bin/sh` does.  On
z/OS it builds 64-bit ASCII (`-fzos-le-char-mode=ascii`); conversion is
the runtime's, driven by the file's tag.  The shell turns automatic
conversion on for itself and tags its pipes for the writer's character
set, so ASCII and EBCDIC utilities can read them directly (EBCDIC builds
of zash are deprecated and removed).
The repository follows the zopen convention, which codes to CCSID 819
(ISO8859-1) and has git check text out tagged `ISO8859-1`;
`.gitattributes` names the few files whose text is not representable in
Latin-1 so they are checked out as UTF-8 instead.  A tag is file-system
metadata, so a file whose bytes and tag disagree is read as the tag says:
`cat -W filecodeset=UTF-8,pgmcodeset=IBM-1047` reads such a file
correctly, and `cat -B` turns conversion off for one command.

The line editor is the one place that looks at encoding: it treats UTF-8
continuation bytes as part of the character before them, so cursor
motion, deletion and redraw keep a multi-byte character whole.  It
assumes single-width characters; double-width (CJK) text and combining
marks are not measured.

## Memory

- `scratch`: a bump arena used as a stack. A command takes a mark,
  expands its words into the arena, runs, and releases to the mark. No
  per-string `free()`.
- Parse arenas: each top-level command is parsed into a
  reference-counted arena. Normally it is reset and reused for the next
  command. If the command defines a function, the function takes a
  reference and the read loop moves on to a fresh arena. Function bodies
  are therefore never copied, and are freed when the function is
  redefined or unset and no call is in progress.
- `eval`'s parse cache: a string given to `eval`, or run as a trap
  action, that is one complete command keeps its tree, so running it
  again does not parse it. This is for the POSIX stand-in for arrays,
  `eval "total_$key=\$((total_$key + n))"` in a loop: on
  `bench/realistic/settle.sh` parsing those strings was a fifth of the
  run, and the cache took 17% off it. The key is the text and the input
  line it was read at (the tree's line numbers count from there); an
  entry is used only while the aliases are as they were when it was
  parsed, the one outside thing a parse reads. It holds up to 1024
  strings of up to 1 KB, replacing the least recently used of a set of
  four. Each keeps a reference to its parse arena, as a function does,
  and so does a run in progress, so replacing an entry never frees a
  tree that is running. Those arenas start with a 512-byte chunk, not
  4 KB, since most commands parse to a few hundred bytes. A script's
  own parse arena does not: a loop's tree split over two chunks cost
  1.3% of a function-call loop on z/OS.
- The block pool (`pool_get()`): what outlives a command and is then
  replaced or dropped, that is variables' text, scopes' save records and
  positional parameters. Blocks of 32 to 512 bytes are cut from an arena
  and go back to a free list for their size; a larger one is a `malloc()`
  of its own. A new value goes into the variable's own block when it
  fits. LE's `HEAPCHK` and `HEAPZONES` see the arena's chunks and not the
  blocks in them. The ASan build has no pool, so that it sees each block.
- Heap: other long-lived things, such as function definitions, traps and
  remembered command paths.

Each arena keeps up to eight released chunks for reuse, so a loop body
crossing a chunk boundary, or a function that recurses, does not
`malloc()` and `free()` on every iteration.

The records of variables and commands come from arenas and are never
freed: `unset`, `unset -f` and `hash -r` change a record in place. So the
parse tree can keep a pointer to the record a name was found to have,
and a command that runs again does not look its names up again. In the
same way, a `$((...))` with nothing to expand in it keeps the key of its
compiled form in arith.c's cache.

Functions nest at most 1024 deep, and so do `eval` and `.`: ksh93's
limit, and far past IBM's sh, which stops functions at 100. Under that,
and for the recursion that is not counted (nested commands and
expansions), depth is bounded by the stack in use, measured from a frame
address taken in `main()` against half of what the system allows
(`sys_stack_size()`: `RLIMIT_STACK`; on z/OS, `MEMLIMIT` when that is
unlimited, and never past LE's `STACK64` maximum), capped at 32 MB. Frame
sizes differ too much between platforms and build types for a count to
bound those. Either limit produces "nested too deeply", not a crash.
Pathname expansion walks a pattern one path component per frame, so it
stops at the same limit and leaves the word unexpanded.

## Parsing

A hand-written lexer and recursive-descent parser produce the tree in
`ast.h`. Notes:

- Words are parsed into parts once, at parse time. A word that is a plain
  literal is flagged so that expansion is a pointer copy.
- Command substitutions are parsed recursively into subtrees when the
  enclosing word is read, not re-parsed at each expansion.
- Here-document bodies are read when the newline after the command is
  consumed, and parsed into parts unless the delimiter was quoted.
- `$((` always starts arithmetic. Write `$( (` for a subshell inside a
  command substitution (dash has the same rule).
- Input is a stack of sources (file, string). Commands read from stdin
  are never over-read: see `input.c`.
- The lexer copies text in runs, not a character at a time. A run of
  characters that are plain in every mode (all but blanks, the
  metacharacters, quotes, backslash, `$`, `` ` `` and `}`) goes from the
  input buffer into the word in one copy; so do single-quoted text,
  here-document lines, comments and the blanks between words. A run
  ends at the end of the buffer, and the character-at-a-time loop that
  handles everything else refills it. This took parsing 1.4 MB of
  scripts from 110 to 94 million instructions.

## Expansion

One pass over a word's parts produces fields. Each byte written carries
one bit of provenance (quoted or not), kept in a parallel buffer. Field
splitting and globbing read that buffer instead of the text, so quote
characters are never re-scanned. Field splitting happens as unquoted expansion results
are appended. A field is globbed only if it contains an unquoted
metacharacter.

Globbing and pattern matching are zash's own (`pattern.c`), not the C
library's, so behaviour is identical on every platform and in both
character sets.

A pattern without extended groups is matched against a whole string by one
loop that goes back only to the last `*`. Everything else -- `?(p)` and the
other groups, and trims and replacements whose pattern has a `*` before its
end -- is matched without backtracking: each part of the pattern turns the
set of positions reached so far into the next set, a bitmap. One run gives
every place a match can end, so `${x##p}` does not try each end in turn, and
one run backwards gives every place `${x//p}` can match. Asking about each
start and end separately, as zash did before, made `${x//+(a)b}` take 4 s on
400 characters and more than 20 s on 800; it now takes under a millisecond.
Only `!(p)` still looks at each start by itself.

## Redirection

Redirections are resolved (files opened, here-documents materialised) by
one routine and then applied in one of two ways:

- Planned, for external commands. An `fdplan` is an array saying which
  parent descriptor each child descriptor 0..9 should be. Redirections
  edit the array. Nothing is `dup2()`ed in the shell. The plan is handed
  to `spawn()` as its `fd_map` on z/OS and translated to
  `posix_spawn` file actions elsewhere.
- Real, for builtins, functions and compound commands. The affected
  descriptors are saved above 10, replaced, and restored afterwards.

Here-documents up to `PIPE_BUF` are written into a pipe by the shell;
larger ones go to an unlinked temporary file. Neither needs a process.
Anonymous staging uses `sh_tmpfile_unlinked()`: it keeps the pinned `TMPDIR`
directory descriptor open through creation, inode identity checks,
`unlinkat()`, and a final `fstat()` that must report `st_nlink == 0`; a staging
file still linked fails closed and reports its created pathname. The named
`sh_tmpfile()` remains for the history editor, which needs a pathname.

Two native z/OS questions remain unverified rather than fixed. The z/OS XL
C/C++ Runtime Library Reference defines `unlinkat()` relative to `dirfd`,
`st_nlink` as the link count, and `O_PATH` for descriptor-level operations,
but does not establish the combination used here: an `O_PATH` directory
descriptor passed to `unlinkat()` or `fstatat()`, and observing `st_nlink ==
0` on an open descriptor after its last link is removed. The Linux tests model
the calls through the platform layer; they do not confirm the native C runtime
or BPX path. Nor is NFS silly-rename behaviour measured: if an NFS client or
server keeps an open file linked under a hidden name, the `st_nlink` check is
expected to fail closed and report the created pathname, but the z/OS manuals
retrieved describe only NFS share-reservation conflicts for `unlinkat()`, not
silly-rename semantics, so that case is an open native risk.

User-visible descriptors are 0..9. The shell's own descriptors live at 10
and above and are close-on-exec.

## Variables

A hash table of `name=value` strings, so building `envp` is a matter of
collecting pointers. The array is cached and rebuilt only when an
exported variable changes. Variables inherited from the environment are
referenced in place, not copied.

Scopes are a single mechanism with three uses: `local` variables in
functions, temporary assignments (`VAR=x cmd` for builtins and
functions), and the capture scope described under
[Process creation](#running-builtins-without-a-subshell). A scope is a
list of saved variable states that is replayed when the scope is popped.

## Errors and unwinding

Errors that abort a command (`sh_error`) raise an exception with
`setjmp`/`longjmp`. `break`, `continue` and `return` do *not* use
`longjmp`. They set a flag that the evaluator's loops check, keeping the
common paths free of `setjmp`.

Code that holds state across a possible exception (pushed redirections,
variable scopes, input sources) registers it on a global stack. Whoever
catches the exception unwinds those stacks to where they were.
A non-interactive shell exits on such errors, as POSIX requires.

Signal handlers only set flags. Nothing is ever `longjmp`ed out of a
handler.

## Signals and traps

`trap` actions run between commands. Signals that were ignored when a
non-interactive shell started cannot be trapped. A spawned child gets
default dispositions for anything the shell catches (automatic on exec)
and for anything the shell ignores for its own purposes (passed to
`spawn()` explicitly).

A trapped signal interrupts `wait`, however late it comes. With a trap
set, `wait` blocks the trapped signals, polls the child and the flag, and
sleeps in `sigsuspend()`, which unblocks them and sleeps in one step. A
plain `waitpid()` misses a signal that arrives after the flag is tested
and before the call blocks; it is still used when no trap is set.

On z/OS the shell sets `_EDC_SIG_DFLT=1` in its own environment at
start-up (unless the user set it). Language Environment otherwise prints
`CEE5208S The signal SIGxxx was received.` on stderr whenever a process
dies of a signal with the default action, which is noise in a script's
output that `/bin/sh` does not produce; the runtime reads the variable
when the signal arrives, so the children the shell forks inherit it too.

## Builtins

`.` `:` `[` `break` `cd` `command` `continue` `echo` `eval` `exec` `exit`
`export` `false` `getopts` `hash` `kill` `local` `printf` `pwd` `read`
`readonly` `return` `set` `shift` `test` `times` `trap` `true` `type`
`umask` `unset` `wait`.

`echo`, `printf` and `test` are builtins because scripts call them
constantly and a process each would dominate run time.

`echo` follows XSI, like the z/OS `/bin/sh` and dash: `-n` is recognised
and backslash escapes are always interpreted.

### `read`'s read-ahead

`read` must leave the file offset just after the line it returns: the
next command may read the same open file. dash and bash read a block and
`lseek()` back what was past the line, and zash did too, with an
`fstat()` and an `isatty()` besides: five system calls a line, half of a
`while read` loop's time on z/OS, where `fstat()` alone takes 1.4 µs.

Now, as in ksh93, `read` keeps the rest of the block for the next
`read`, when the descriptor is a regular file open only for reading. The
file offset is then past the line by what is kept, so before anything
else can see the offset, `read_sync()` gives it back with one `lseek()`:

- another process: before `fork()`, `spawn()` and `exec()`, and when the
  shell exits;
- a redirection that moves or closes the descriptor, or puts it back;
- the shell reading its own input from a descriptor, which can share the
  open file (`sh <script` whose script reads its standard input);
- `read` from another descriptor, which can share it too (`4<&3`);
- a redirection opening the same file to write, so `: >file` in a loop
  that reads the file ends the loop as it did before.

Only a file open for reading alone is kept, so nothing is ever written
through it at the wrong offset. Blocks grow from 512 bytes to 8 KB while
nothing gives them back, so a loop that runs a program each line still
reads 512 bytes a line. A pipe or a terminal is read a byte at a time,
as before: what is read from a pipe cannot be given back.

A 2000-line `while read` loop makes 13 system calls instead of 10,000.
On Linux `bench/readloop.sh` went from 44.5 to 25.7 ms of CPU and
`bench/report.sh` from 35.0 to 25.1 ms.

One thing differs: a shell killed by a signal it does not trap, in the
middle of a loop of builtins, leaves the offset at the end of the block
and not after the line, as ksh93's does. `tests/zash/read-ahead.sh` runs
each case above and compares it with what zash did before.

## The z/OS layer

`sys_zos.c` is the only C file that knows about z/OS, paired with
`zos_os31.s` for AMODE 31 OS-linkage calls. It provides:

- `sys_spawn()`: `__spawn2()` (`BPX4SPN`) with `fd_map` taken from the fd plan
  and a `struct __inheritance` for signal defaults, process group, controlling
  tty, child working directory (`SPAWN_SETCWD`, `cwdlen = strlen(cwd)` without
  NUL), child file creation mask (`SPAWN_SETUMASK`), and per-command MVS job
  name (`SPAWN_SETJOBNAME`). Measured on z/OS 3.1 (`cbt`, 30 iterations of
  `/bin/true` in `/tmp`): `fork()+chdir()+execve()` took 1.61 ms/iter,
  `__spawn2(SPAWN_SETCWD)` took 1.07 ms/iter, and `__spawn2(SPAWN_SETCWD)`
  with `_BPX_SHAREAS=YES` took 0.41 ms/iter (3.9x faster).
  **Manual vs `cbt` note:** the IBM C/C++ Runtime Library Reference states
  that `SPAWN_SETUMASK` requires superuser privileges, and `bpxb100_v3r2`
  notes "appropriate privileges" for `INHESETCWD` / `INHESETUMASK`; tested on
  z/OS 3.1 as unprivileged `ZASHTST` (UID 435), both `SPAWN_SETCWD` and
  `SPAWN_SETUMASK` succeed without superuser privileges, including under
  `SPAWN_MUSTBELOCAL`. `SPAWN_MUSTBELOCAL` is not forced by `set -o shareas`
  because it rejects setuid/APF/sticky/jobname spawns with `EMVSERR`
  (`JRLocalSpawnNotAllowed`, `0x0b1b0473`) instead of falling back to a new
  address space.
- `sys_pipe()`, `sys_dupfd()`, `sys_open()`, `sys_close_range()`: close-on-exec
  variants plus single-syscall FD-range closing (`fcntl(lo, F_CLOSFD, hi)` via
  `BPX4FCT` on z/OS; `close_range()` on Linux), used by `spawn_dsn_writer()`
  to replace a 246-syscall `F_GETFD` loop and lift the hardcoded 256-FD limit.
  **Empirical z/OS 3.1 note on `F_DUPFD3`:** `BPX4FCT` action `17`
  (`F_DUPFD3`, exposed in `<unistd.h>` as `dup3()`) duplicates to an exact
  target descriptor (`dup2` + `O_CLOEXEC`, clobbering `newfd`), not lowest-free
  `>= min`, and z/OS 3.1 still lacks `F_DUPFD_CLOEXEC` (actions 14..16 and
  18..22 return `EINVAL`), so `sys_dupfd()` keeps `F_DUPFD` + `F_SETFD`.
- `sys_sigaction_set()`: batched signal disposition updates via
  `__sigactionset()` (`BPX4SA2`) with `__SSET_IGINVALID` on z/OS (looping over
  `sigaction()` on POSIX), used by `trap_init()`, `trap_jobctl()`,
  `trap_async_ignore()`, `trap_reset_child()`, `trap_reset_exec()`, and
  multi-signal `builtin_trap()`. Benchmarked on z/OS 3.1 (`cbt`, 1000
  iterations of a 6-signal reset): `1x __sigactionset()` took `1.06 us/iter`
  against `1.80 us/iter` for `6x sigaction()` (1.70x faster). `os31_call_guarded()`
  stays on `sigaction()` because requesting `oldct = 64` across all 64 signals
  measured `3.06 us/iter` vs `3.02 us/iter` for `10x sigaction()` (0.99x).
- `sys_random_bytes()`: kernel CSPRNG entropy via `getrandom()` (`BPX4GRD` on
  z/OS under `_XPLATFORM_SOURCE`, `getrandom(2)` on Linux) with zero file
  descriptors, used for initial `$RANDOM` seeding (`var.c`) and unique
  temporary-file names (`sh_tmpfile_unlinked()` for anonymous staging and the
  named `sh_tmpfile()` in `util.c`, 6-char alphanumeric suffix with
  `open(O_RDWR | O_CREAT | O_EXCL, 0600)`; the named helper keeps its
  full-path/`mkstemp()` fallback, while anonymous staging requires the pinned
  directory descriptor and verifies `st_nlink == 0`).
  Benchmarked on z/OS 3.1 (`cbt`, 1000 iterations of 8 bytes): `getrandom()`
  took `1.01 us/call` vs `10.65 us/call` for `open("/dev/urandom")+read+close`
  (10.5x faster).
- `sys_wait()` and `sys_wait_rusage_exact()`: `wait4()` (`BPX4WTE` on z/OS)
  when `ru != nullptr` and `waitpid()` otherwise. Empirically verified on
  z/OS 3.1 (`cbt`): `BPX4WTE` (`wait4()`) quantizes per-child `rusage` to
  10 ms ticks (`CLK_TCK=100`; a 4 ms child reports `0 us`) and omits
  waited-for grandchildren's CPU (`wait4` returned `0 us` vs `194578 us +
  64859 us` from `getrusage(RUSAGE_CHILDREN)`), whereas Linux `wait4()` has
  microsecond precision and includes grandchildren. Accordingly, `eval_time()`
  uses `wait4()` directly on Linux (saving two `getrusage(RUSAGE_CHILDREN)`
  syscalls) and keeps `getrusage(RUSAGE_CHILDREN)` on z/OS while subtracting
  any unrelated pre-existing background job reaped by `jobs_reap()` during
  `time`, making `time` race-free on both platforms.
- `sys_open_dir()`, `sys_openat_safe()`, `sys_open_nofollow()`: directory-relative
  opens via `openat2()` (`BPX4OAT` on z/OS under `_XPLATFORM_SOURCE`;
  `SYS_openat2` on Linux with `openat()` fallback). `sys_open_dir()` pins
  directories with `O_PATH | O_DIRECTORY | O_CLOEXEC` (succeeding even on mode
  `0311` non-readable directories on both platforms); `sh_tmpfile()` and
  `sh_tmpfile_unlinked()` open relative to the pinned `dirfd` with
  `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS`;
  `hist_open()` uses atomic `sys_open_nofollow()` (`O_NOFOLLOW | O_CLOEXEC`),
  eliminating its prior `lstat()` TOCTOU window.
- Dirfd-relative file tagging (`BPX4CRA`): `sys_tag_set()` and `sys_fifo_tag()`
  in `sys_zos.c` pin the parent directory via `sys_open_dir()` (using
  `AT_FDCWD` for bare filenames with zero extra opens) and call `fstatat()` +
  `__chattrat()` (exposed directly in z/OS 3.1 `<sys/stat.h>` under
  `_OPEN_SYS_FILE_EXT=1`, ASCII bimodal). `sys_redir_tag()` also verifies
  `st_dev`/`st_ino` match before sniffing a reopened write-only target.
- `sys_dir_open()`, `sys_dir_next()`, `sys_dir_close()`: batched directory
  reading with entry types (`__opendir2(path, 32768)` + `__readdir2()` /
  `BPX4RD2` on z/OS; `d_type` on Linux) for globbing (`pattern.c`) and tab
  completion (`complete.c`). Measured on z/OS 3.1 (`cbt`, `/bin` with 318
  entries, 30 scans): `opendir()+readdir()+lstat()` took 2.22 ms/scan against
  0.17 ms/scan for `__opendir2(32K)+__readdir2()` (13.1x faster). When a glob
  needs only names (no trailing `/`, no deeper component, `markdirs` off),
  `sys_dir_open()` uses plain `opendir()`/`readdir()` (0.05 ms/scan vs
  0.17 ms/scan for `__readdir2(d, nullptr)`).
- File tags and conversion (below).
- System facts from control blocks, the catalog, PDS directories, the
  TIOT and BPXWDYN (below).

`sys_posix.c` has the same POSIX interface, with none of the z/OS code.
The Linux test build (`./build.sh mvs-paths-linux-asan`) links `builtin_zos.c`,
`mvsfmt.c`, and `tests/tools/mvs_sim.c` to stand in for the MVS services so
the code above them can be tested (see [Checking z/OS code off
z/OS](#checking-zos-code-off-zos)). Code outside `sys_*.c` guards
z/OS-only calls with `SYS_MVS` (a compile-time 0 or 1) or `MVS_PATH()`, so
the Linux build compiles those branches away entirely, and
`ci/check-platform.sh` verifies that `./zash` holds no z/OS symbols.

It compiles and runs on z/OS. `./build.sh` (the default release build on z/OS) builds
64-bit XPLINK ASCII `./zash`, `./zashcheck` (`tools/zashcheck.c`), and
`./zashfmt` (`tools/zashfmt.c`) with `ibm-clang` -- the exact build `zopen` uses
(EBCDIC builds have been deprecated and removed).
`tests/zos/*` drive spawn, pipes, the environment handed to `spawn()`,
tagging, TSO and the MVS decoders there. `./build.sh zos-heapcheck`, the
nearest thing z/OS has to ASan, runs the whole suite twice, because IBM
advises against using LE's two heap checkers together: once under
`HEAPCHK(ON)` with heap pools off (HEAPCHK does not look inside pool
cells) and `STORAGE(FE,DE,NONE)`, so the heap is validated on every
request, free areas included, and unwritten storage reads as garbage;
then under `HEAPZONES(32,ABEND,32,ABEND)`, a check zone after every
element above and below the bar. Two tests with huge values,
`scripts/bigdata` and `zos/tag-chars`, run only under the second: the walk
takes many minutes over them. `sys_zos.c` hardware verification is complete on z/OS 3.1:
deferred tags with `_BPXK_AUTOCVT=OFF` writers, `SETCVTON` with `pccsid=0`
across `spawn()`, explicit `fccsid=1047` on untagged EBCDIC scripts,
`__ae_autoconvert_state()`, `sys_info()` control-block offsets, TIOT DD
walking, PDSE (`DSNTYPE(LIBRARY)`) directory reads via `fopen()`, and
`SPAWN_SETGROUP` job control have all been verified on hardware.

### File tags and automatic conversion

The z/OS shell's rules (z/OS UNIX Command Reference, `sh`, "Shell
variables for automatic conversion") are followed, adding what an ASCII
shell needs to work beside EBCDIC programs. [docs/tagging.md](docs/tagging.md)
is the contract: every promise by number, the test that holds it, and the
limits.

| Situation | Behaviour (ASCII build) |
| --- | --- |
| `>`, `>\|`, `>>` creating or truncating an untagged file, variable unset | new or empty target: tagged as text in the first writer's CCSID, so ISO8859-1 for zash and other ASCII programs; later writers converted to it. Left empty: ISO8859-1. Untagged text: tag left alone, writes converted to what is there |
| `_TAG_REDIR_OUT` / `_ERR` = `TXT` or `BIN` (either case), untagged empty target on fd 1 / 2 | deferred tag, text flag on / off |
| target tagged as text, variable unset | tag kept, writes converted to it; UTF-8 and binary are left alone |
| target with a tag or data, variable set; or a device | left alone |
| `_TAG_REDIR_IN=TXT`, tagged input on fd 0 | `F_CONTROL_CVT` `SETCVTON` from the tag |
| `_TAG_REDIR_IN=BIN` | `SETCVTOFF` |
| `<` or `$(<file)`, variable unset | converted by the tag; untagged, by what the first 1024 bytes plainly are |
| pipe, `_TAG_REDIR_OUT` set | deferred tag on the write end |
| pipe, variable unset | tagged ISO8859-1 text, or IBM-1047 when the writer is one of z/OS's own programs (`sys_pipe_writer()`), conversion on at both ends (`set +o pipetag` to stop) |
| FIFO, untagged | tagged ISO8859-1 text before it is opened |
| here-document temp file | tagged ISO8859-1 text, conversion on |
| script, `.` file, profile, `ENV` tagged in another CCSID | conversion on for the descriptor; UTF-8 is passed through |
| untagged script | converted if the first 1024 bytes are IBM-1047 |
| standard output or error inherited untagged, not a terminal, no tag pending | tagged IBM-1047 text, conversion on |
| process start | autoconvert switched on if off |

Decisions and reasons:

- Hooks, not lookups. `_TAG_REDIR_*` are watched by variable hooks
  (as `PATH` and `IFS` are), so a redirection tests a cached byte. A
  prefix on an external command (`_TAG_REDIR_OUT=TXT cmd >f`) never
  becomes a shell variable. `run_external()` therefore scans the
  command's own assignments, and only when there are any.
- Pipeline stages. A prefix on a stage tags that stage's pipe end:
  `_TAG_REDIR_OUT=TXT a | b` tags `a`'s output, as documented for
  `/bin/sh`.
- The tag follows the writer. The first program to write a file settles
  the CCSID, and the system knows what it is, so nothing is guessed: zash
  and zopen programs leave ISO8859-1, an IBM program leaves IBM-1047 with
  its bytes untouched.
- A pipe cannot work that way. A reader already waiting settles a deferred
  tag in the writer's place, so what the pipe carried depended on which
  program was quicker. zash knows what it starts, and tags the pipe before
  anyone uses it. A FIFO is tagged before the open, which waits: tagged
  after it, 1 run in 30 gave the reader unconverted text.
- 819 where zash is the writer: its own `>` output, here-documents, staged
  data sets.
- Conversion is switched on as well as the tag set. The tag alone converts
  only for a program whose `_BPXK_AUTOCVT` is on, and leaves a second
  writer's text unconverted in the others. `SETCVTON` with both CCSIDs 0
  means "the program's, to or from the tag's", for whoever does the I/O.
  Set at both ends of a pipe, all 30 orders of writers and readers tried
  got text right with `_BPXK_AUTOCVT` on, off and unset; the tag alone, or
  one end, did not. With `_TAG_REDIR_OUT` set zash does only what
  `/bin/sh` documents, which is the tag.
- The setting is on the open file, so it reaches the children that share
  it and nobody else. A program that opens a new file by name converts
  only if its own `_BPXK_AUTOCVT` is on: with it off, `/bin/cat f` after
  `echo x >f` shows ASCII bytes. zopen's set-up turns it on.
- Binary data reaches a reader of the writer's own character set, or one
  that turns conversion off for itself, byte for byte
  (`tests/zos/tag-binary.sh`). A copy through a program of the other
  character set (`gzip -c x | /bin/cat >y`, `/bin/cat x.gz | gcat >y`) is
  converted as text: nothing tells the system otherwise.
  `_TAG_REDIR_OUT=BIN` does not help dependably, under `/bin/sh` either.
- Data sets. IBM's `cp` and `mv` copy an ISO8859-1 file to a data set
  without converting it. zash starts them with `-O u` and `_BPXK_AUTOCVT`
  on (`dsn_copy_args()`), and with `_BPXK_PCCSID` when `ZASH_DSN_CODESET`
  names another code set than IBM-1047. Adding an option to a command is
  not something a shell does lightly; the other choice was ASCII in the
  data set with status 0.
- Guessing. Only an untagged file is examined, with `pread()`, and
  `mvs_guess_charset()` reads every byte both ways: a reading with a
  control character that text does not hold is ruled out. Binary data
  fails both, and is left alone. A script is text whatever it holds, so
  where that does not settle it the newlines do (0x15 or 0x0A).
- IBM-1047 and ISO8859-1 are the only pair `SETCVTON` takes. Any other tag
  needs `SETCVTALL`, which works before the first read or write. UTF-8 is
  left out: `SETCVTALL` would reduce it to ISO8859-1.
- Standard input the shell inherits is never converted: its conversion
  state is shared with whoever opened it. So EBCDIC text on an untagged
  inherited stdin (a `/bin/sh` pipe or `<`) reaches `read` as raw bytes,
  where a zoslib program converts it. `tests/zos/untagged-stdin.sh` pins
  it.

Cost: one `fstat()` and one or two `fcntl()` per redirection,
here-document or script, and a `pread()` for an untagged input file, never
per byte in the shell. Linux compiles it all out. The kernel's
conversion CPU is paid only where tag and program CCSID differ, as with
`/bin/sh`. `bench/tagging.sh` measures it on z/OS against `/bin/sh` and
bash.

All tagging and conversion paths above are verified on z/OS 3.1.

### MVS names: completion, redirection, and the catalog

Tab after a word starting `//` completes MVS names:

| Typed | Completes to | Source |
| --- | --- | --- |
| `"//'SYS1.MA` or `//\'SYS1.MA` | `//'SYS1.MACLIB'`, `//'SYS1.MACROS.TEST'` | catalog |
| `//NAME`, `"//'SY` | nothing: the high-level qualifier is incomplete | (none) |
| `"//'SYS1.MACLIB(GE` | `//'SYS1.MACLIB(GETMAIN)'` | PDS directory |
| `//DD:SYSP` | `//DD:SYSPRINT` | TIOT |

Catalog completion returns full data set names (no level-by-level
collapsing), sorted closest-to-pattern first so shorter/nearer matches
appear at the top. A lone candidate inside `"` gets the closing quote
and a space; outside quotes the editor adds the backslashes the shell
needs (`\'`, `\(`). Input is folded to upper case.

Nothing is searched until a whole high-level qualifier has been typed:
`//'SYS1.` and no less. A filter whose first qualifier is generic
(`SYS*`) would make Catalog Management resolve aliases generically, and
Managing Catalogs warns that such a high-level qualifier can select
several catalogs at once, with `**` meaning every user catalog. A Tab
key is no reason to ask that of the catalog address space.

One catalog search per Tab (`PREFIX**`), at least 150 ms apart (a
search that comes sooner waits out the rest instead of failing) and
behind a 5-second query cache in `src/complete.c`, so rapid Tab presses
never hammer the Catalog Address Space. Filter keys are
validated before the catalog is asked (`csi_filter_ok()`): 1-44
characters, qualifiers of 1-8, legal characters, and a first qualifier
that is not all wildcard.

The catalog search interface (`IGGCSI00`) and dynamic allocation
(`BPXWDY2`) are AMODE 31 services. Because zash is 64-bit XPLINK, both
are called through `src/zos_os31.s` (`ZASHOS31`), a small HLASM thunk. `fetch()` in AMODE 64 cannot load an AMODE 31 MVS module,
so the thunk does it: it validates that the caller's block is below the
bar (`__malloc31`), switches to AMODE 31 with `SAM31`, `LOAD`s the module
on first use from the blank-padded IBM-1047 name in the block
(`IGGCSI00`, `BPXWDY2 `), calls it with `BASR R14,R15` and a standard OS
parameter list, and switches back with `SAM64`. Each `SAM64` is followed
by `LLGTR R13,R13`, so a high half left dirty in AMODE 31 is cleared
before R13 is used as a 64-bit address.

To LE the thunk is an XPLINK function: `CELQPRLG` and `CELQEPLG` give it
an entry marker, a PPA1 and a stack frame, so tracebacks name it and find
its caller. That alone is not enough. The service uses R4 for itself, and
LE takes R4 for the stack pointer unless `CEELCA_SAVSTACK` is set, so the
thunk sets it around the call and clears it after. Measured on z/OS 3.1
(2026-12-20) with a service that cleared R4 and then failed: without the
field the process was killed, with no handler run and no CEEDUMP.

The searches are narrow on purpose:

- `CSIS1CAT` is `Y`, so a search touches one catalog only (preventing
  searching the master catalog after the user catalog).
- The entry types are non-VSAM, generation data group and data set,
  cluster, alternate index and VSAM path (`ABCGHR`). Blank would add
  user catalog connectors and aliases, and those are not data set names.
- The work area is 8 KB (`CSI_WORK` = 8192 bytes) and zash makes a
  single call (up to ~162 entries, capped cleanly without resume loops)
  to keep CAS load minimal.
- `CSINUMEN` is `0` (no requested fields), so Catalog Management returns
  50-byte name-only records without touching VOLSER/VVDS data. Catalog
  entries (type `0`) and entries in error (flag X'40') are skipped.
- Failure is final. `os31_call_guarded()` catches `SIGABND`, `SIGSEGV`,
  `SIGILL`, `SIGFPE` and `SIGBUS` via `sigsetjmp(..., 1)` for the
  duration of the call; an abend retires `csi_dead` (or `bpx_dead`) so
  later calls return immediately without retrying.

PDS directories are read with `fopen("//'DSN'", "rb,recfm=u,blksize=256")`
and decoded block by block. DD names come from walking the TIOT
(`PSATOLD`, `TCBTIO`, entries from +24, skipping freed `TIOSLTYP`
entries). `mvsfmt.c` holds the portable big-endian decoders and runs
under ASan/UBSan and libFuzzer on Linux.

MVS data set and DD redirection (`<`, `>`, `>>`, `$(<//...)`) is
implemented by staging through an ISO8859-1-tagged temp file in
`$TMPDIR` and converting between ASCII and EBCDIC on `fopen("//...")`
(see `docs/mvs-redirection.md`). Catalog search, PDS and PDSE (`DSNTYPE(LIBRARY)`) member listing,
TIOT DD completion, `alloc`/`free`, and MVS/DD redirection are all
verified on z/OS 3.1.

The VSAM record reader's native contract test is
`tests/zos/mvs-records.sh`, using `tests/tools/mvs-record-helper.c` (built on
z/OS as `build/helpers/mvs-record-helper`) for fixtures, physical record
lengths, and direct descriptor byte checks. On z/OS 3.1 (2026-12-31),
direct `sys_mvs_open_in()` on A/B/C returned `410a420a430a`; the focused test
passed 1/0/0, full `./build.sh check` passed 320/2/0, `zos-heapcheck` passed
318/2/0 (HEAPCHK skip list) and 320/2/0 (HEAPZONES), and `zos-leakcheck`
passed 319/2/0. The host differs from the manual
(`z/OS XL C/C++ Programming Guide`,
`c-xl-programming-guide-cbcpx01_v3r2.txt:2744-2763`, `:4920-4947`): the ZERO
fixture written through a text stream with `_EDC_ZERO_RECLEN=Y` physically
holds lengths `1,1,4`, the middle record being a single `X'40'` blank decoded
to `0x20`, rather than `1,0,4`. The test therefore passes zero-tail only when
the measured lengths are `1,0,4` and otherwise marks it unverified. An empty
VSAM cluster fails to open with EDC5041I and status 2, so the test reports that
failure with `fallback=unverified` and does not claim to prove the
fallback/final-`fldata()` path.

#### File tests

`test` and `[[ ]]` give `//'DSN'`, `//'DSN(MEM)'` and `//DD:NAME` their
MVS meaning, which POSIX allows for a path with exactly two leading
slashes. Only names that pass the same two-byte check and
`sys_is_mvs_path()` as redirection take this path; every other operand is
`stat()`ed, and off z/OS nothing changes.

- `-e //'DSN'`: one exact IGGCSI00 search, about 1.1 ms. It opens
  nothing: no allocation, no ENQ, no RACF READ and no HSM recall, as
  `stat()` needs no read access to a UNIX file. It does not wait out the
  150 ms that completion's generic searches are paced by.
  `-e //DD:NAME` reads the TIOT.
- `-f` (a sequential data set or a member), `-d` (a PDS or PDSE named
  without a member) and `-e` on a member open the name with `"rb"` and
  ask `fldata()`: 2.6 to 3.4 ms, 1 ms for a name the catalog lacks. That
  needs READ access and recalls a migrated data set. A name that cannot
  be opened is looked up in the catalog, so a VSAM cluster answers `-f`
  and a GDG base `-d`.
- `-r`, `-w` and `-s` (`sys_mvs_access()`) open the name too, `-w` for
  update; `-s` then reads one byte. The remaining file tests are false,
  as for a UNIX path that does not exist.
- A bare `//DSN` is not given the TSO prefix: redirection and completion
  do not guess the high-level qualifier either (`mvs_is_path()`), and the
  three agree on which names are MVS names.

`zashcheck` reports a file test on a literal MVS name, since the IBM
shell answers it false. `tests/zos/dstest.sh` runs them on z/OS.

#### Globs

MVS names expand like pathnames (`mvs_glob()` in `expand.c`):
`//\'HLQ.CAT.*\'` from the catalog, `//\'HLQ.PDS\(MEM*\)\'` from the PDS
directory and `//DD:SYS*` from the TIOT. The `*` must be outside quotes,
as in any glob. They use the same catalog, directory and TIOT code as
completion, with its rule that the first qualifier must be given, and
stop at 256 matches.

### Per-command z/OS options

| Option or feature | What it does | Cost when off |
| --- | --- | --- |
| `set -o jobnames` | passes the command name (upper case, 8 valid characters) via `__spawn2()`'s `SPAWN_SETJOBNAME` for each external command (leaving child `env` clean and skipping when `_BPX_JOBNAME` is already set or `_BPX_SHAREAS=MUST`), so SDSF, SMF 30 and WLM see `CC` or `MAKE` rather than `USERID3`. Needs READ to `BPX.JOBNAME` | two byte tests per external command |
| `set -o shareas` | `_BPX_SHAREAS=YES` for foreground commands only: background jobs and pipeline stages keep their own address spaces | same two tests |
| `set -o msgid` | `ZSHnnnnE`/`ZSHnnnnW` in front of every diagnostic. The number is a hash of the message's format string over the portable character set, so it is the same in both builds and stable while the wording is | one byte test per message |
| `time [-p] pipeline` | a keyword (times builtins, functions, whole pipelines, no process). Reports shell and children CPU separately | none |
| `ulimit -M` | MEMLIMIT (`RLIMIT_MEMLIMIT`), in MB | none |
| `ZOS_SYSNAME`, `ZOS_SYSPLEX`, `ZOS_RELEASE`, `ZOS_ASID`, `ZOS_JOBNAME` and prompt `\S` | read from CVT, ECVT, ASCB when expanded | none: dynamic variables are computed only when read |

A variable the user exported or put on the command is never overridden.

**What belongs in the shell.** Anything that works as an external command
(creating and listing data sets, submitting JCL, JES queries, operator
commands) belongs to ZOAU (`dls`, `mls`, `dtouch`, `jsub`, `jls`,
`opercmd`), and zash does not repeat it. zash has only what must live
inside a shell: grammar (`[[ ]]`, globs, redirections), its own TIOT
(`alloc`, `free`), its own open descriptors (`tag -u`), and variables
that cost no process (`ZOS_*`).

Builtins that exist only in z/OS builds (so that `free` does not hide
procps elsewhere):

| Builtin | |
| --- | --- |
| `tag [-p] file...` | show tags in `chtag -p` form without spawning `chtag` |
| `tag -t\|-m -c codeset`, `tag -b`, `tag -r` | set text, mixed or binary tags, or remove them (`__chattr()`) |
| `tag -q ...`, `tag -u fd` | `-q` answers with the exit status only; `-u` looks at an open descriptor (`fstat()`) |
| `alloc keyword...`, `free keyword...` | BPXWDYN requests (`alloc 'dd(in)' "da('x.y')" shr`). `free ddname...` takes plain names too. The DD belongs to the shell's address space, so commands see it only when they share it (`set -o shareas`) |
| `alloc -v var keyword...` | picks an unused DD name and assigns it to `var`; `free "$var"` gives it back |
| `alloc -q dd`, `alloc -p dd` | is the DD allocated; print the data set or path behind it |
| `withdd DD=DSN[:disp] ... -- command` | allocate DDs for one command and free them on every exit path |
| `steplib [-c]`, `steplib value -- command` | inspect or check `STEPLIB`, or set it for one command |

### Checking z/OS code off z/OS

z/OS has no ASan, UBSan or Valgrind. As much of the z/OS code as
possible is therefore made to run, or at least compile, on Linux:

- `./build.sh zos-lint`: `sys_zos.c` compiled with all warnings against
  `tests/tools/zos-shim/zos_shim.h` (declarations transcribed from the
  z/OS headers), and every other file with the MVS branches forced on.
- `./build.sh mvs-paths-linux-asan`: the whole suite under ASan/UBSan with the MVS
  branches on over the Linux platform layer: tagging hooks,
  `_TAG_REDIR_*` prefixes, `ZOS_*` variables.
- Stand-in catalog. With `ZASH_TEST_CATALOG` naming a file,
  `sys_posix.c` builds real IGGCSI00 work areas (EBCDIC, small, so the
  resume protocol runs), PDS directory blocks (members split across
  blocks, varying user data) and TIOT entries, and the completion code
  decodes them with the z/OS build's decoders.
  `tests/linux/i-dscomplete.sh` drives it through a pseudo-terminal.
- `./build.sh fuzz`: libFuzzer with ASan/UBSan. Twenty-one targets, the three
  decoders and the filter-key checks among them. `fuzz/redir` stubs
  `sys_open_dir()` and `sys_openat_safe()` with `ENOSYS`, so it reaches
  `sh_tmpfile_unlinked()`'s fail-closed return but not the pinned-directory
  create, `fstatat()`, `unlinkat()` and final `st_nlink` checks. A faithful
  in-memory directory stub would have to reproduce `openat2()` constraints,
  directory entries and `unlinkat()` semantics, so that path is left to the
  Linux failure tests and native z/OS confirmation rather than faked here.

What none of this covers: the real control blocks, the real IGGCSI00,
the glue, the tagging system calls. Those are tested only on z/OS, by
`./build.sh check`, which CI runs there on every push to `main` that
changes more than documentation.

## HLASM

Open XL's code generator is good but not perfect, and a shell has a few
loops that dominate its profile (scanning for IFS or metacharacters,
hashing names, pattern matching). z/Architecture has instructions that
fit these exactly (`TRT`/`TRTE`, `SRST`, `CLST`) and that a C compiler
will not always emit.

Policy:

1. Measure first, on z/OS, with a real workload.
2. Rewrite only a leaf routine with a narrow, documented interface.
3. Keep the C version. It is the reference implementation, it is
   what Linux builds use, and the tests run against both so the two
   cannot drift.
4. The choice is made at build time. The default build uses C for hot paths.

The only assembler file in the tree is `src/zos_os31.s` (`ZASHOS31`),
an AMODE 64-to-31 thunk required for calling AMODE 31 OS-linkage
services (`IGGCSI00`, `BPXWDY2`) from the 64-bit XPLINK shell. No hot-path
C routine has been rewritten in HLASM; the policy above stands for any
future candidate.

## Testing

Tests are written with the code, not after it.

| Layer | What it catches | Where |
| --- | --- | --- |
| `tests/posix/`: behaviour all POSIX shells share, expected output generated by dash | wrong results, disagreement with an established ash | Linux, z/OS |
| `tests/zash/`: behaviour specific to zash | regressions in the deliberate differences | Linux, z/OS |
| `tests/proc/`: process accounting (`ZASH_PROCSTAT`) | an unexpected `fork()` or extra process | Linux, z/OS |
| `tests/linux/`, `tests/zos/` | platform-specific behaviour (`/dev/full`, `spawn()`, BPX variables, address spaces) | one platform each |
| `tests/interactive/i-*.sh`: the interactive shell driven through a pseudo-terminal | editor keys, completion, history, prompts, job control | Linux, z/OS (bundled C23 `ptydrive.c`) |
| `./build.sh asan`: the suite under ASan + UBSan | memory errors, undefined behaviour | Linux |
| `./build.sh valgrind`: the suite under Valgrind, leak checking on | uninitialised reads, invalid frees, definite leaks | Linux |
| `./build.sh asan` also runs LeakSanitizer | leaks, including memory lost when an error unwinds | Linux |
| `./build.sh mvs-paths-linux-asan`, `./build.sh zos-lint`, `./build.sh fuzz` | the z/OS code paths, see [Checking z/OS code off z/OS](#checking-zos-code-off-zos) | Linux |
| differential runs against dash, bash, ksh93 and mksh | disagreements on POSIX and ksh behaviour (`tests/posix/` expectations come from dash) | Linux |
| `clang-tidy` (`./build.sh tidy`), `gcc -fanalyzer`, clang static analyzer | defects without a test | Linux |

`./build.sh check` is the entry point on z/OS as well: the same runner,
functionality only. There is no ASan, UBSan or Valgrind on z/OS, and the target does not
pretend otherwise.

Linux sanitizer coverage stands in for z/OS: the bug classes involved
(out-of-bounds access, use after free, signed overflow, uninitialised
memory) do not depend on the platform, and all but one C source file is
shared. What Linux cannot cover is `sys_zos.c` and `zos_os31.s`, which
rely on `./build.sh check`, `./build.sh zos-heapcheck` and `./build.sh zos-leakcheck` on
z/OS.

Rules:

- A bug fix comes with a test that fails without it.
- The suite must pass under ASan/UBSan and under Valgrind before a
  milestone is called done.
- Tests use only POSIX utilities, so that they run unchanged on z/OS.
  Where the z/OS utility disagrees with the one the expectations were
  made with, the test normalises it rather than skipping: `wc` pads its
  count (a `| tr -d ' '` after it), EBCDIC `tr` ranges are not contiguous
  and `tr -c` with a class does not strip punctuation (splitting is done
  with `sed`). `./build.sh check` also puts a bundled `sleep`
  (`tests/tools/sleep.c`) first in `PATH`,
  because `/bin/sleep` rejects a fractional interval and four tests of
  job ordering need one.
- The `tests/zos/` suite runs on z/OS via `./build.sh check` (using the
  parallel C23 runner `tests/tools/runtest.c`), and what the suite
  misses is marked `VERIFY` in the source. `tests/zos/tso.sh`,
  `tests/zos/datasets.sh` and `tests/zos/builtins.sh` still carry that mark.
- Interactive tests drive the shell through a pseudo-terminal using the
  bundled C23 driver `tests/tools/ptydrive.c` (with a Python fallback).
- Under Valgrind only the outer shell of each test is instrumented. A
  shell that a test starts itself (`$TSH -c ...`, the interactive tests)
  runs natively. The ASan build has no such gap.

## Deliberate differences from other shells

zash is the successor to the shell it replaces as well as a POSIX `sh`.
IBM's `/bin/sh` is of the KornShell (ksh88) line, and the constructs its
scripts use are all accepted here (`print`, `whence`, `typeset`,
`function f { }`, `[[ ]]`, `(( ))`, `let`, aliases, `trap ... ERR`,
`read -t`, `select`), so a script written for the IBM shell runs under
zash. What is left below falls into two kinds: places where the IBM shell
departs from POSIX, where zash follows POSIX, and the few ksh88 features
zash declines ([Deferred or declined](#deferred-or-declined)). A script
can only notice either kind if it was testing the quirk.

- The last stage of a pipeline runs in the current shell when it is
  not an external command, as in ksh and the z/OS `/bin/sh` (unlike dash
  and bash). `cmd | while read x; do ...; done` therefore needs no
  `fork()`, and variables set in the loop survive it.
- Consequently `cmd | exit 3` exits the shell, and `cmd | cd dir` changes
  its directory.
- Under job control every stage is a process. In an interactive
  shell with `set -m` (the default there) the last stage is not run in
  the shell, because it could not be stopped with the rest of the job.
  `cmd | read x` therefore does not set `x` at the prompt. bash makes
  the same choice.
- `$((` is always arithmetic (as in dash).
- `((` at the start of a command is arithmetic only if it can be.
  `((a) | b)` and `((echo x))` remain nested subshells, as POSIX has
  them. See `parse_arith_command()` for the rule, and write `( (` to be
  certain of a subshell.
- `trap` in a pipeline or `$( )` prints the traps of the shell that
  started it, until that subshell sets a trap of its own.
- `function` is a reserved word, so a command cannot be named
  `function`.
- Arithmetic has `++`, `--`, `**`, the comma operator and every `op=`.
- A script on standard input shares it with its commands. zash never
  reads ahead of the command it is running, so
  `printf 'read v\ndata\necho $v\n' | zash` prints `data` (dash does
  not).
- Exit statuses follow the ash family: 2 for a failed redirection,
  127 from `type` and `command -v` for an unknown name.
- Where the z/OS `/bin/sh` and POSIX disagree, zash follows POSIX, so a
  ksh88 script written against the IBM shell can tell in these places:
  `[ a \< b ]` (POSIX requires it, IBM's shell rejects it), `fc` (absent
  there), arithmetic across a newline, an
  unterminated here-document, unquoted `$@` keeping empty fields, and
  `command eval` ending the script on an error (POSIX says it must not).
  `bench/README.md` classifies every difference the two shells show on
  the `tests/posix` corpus, and none of them is a zash bug.
- The rule behind those two bullets: where zash and the z/OS `/bin/sh`
  disagree, zash keeps the better behaviour as long as a script written
  for IBM's ksh88 cannot tell the difference. The one case where it can
  is the status of a failed redirection, assignment or `read`: 2 here
  and 1 there. That stays, because POSIX does not pin the value and the
  shells disagree among themselves (bash says 1, dash and FreeBSD sh
  say 2), so no portable script can test for it.
- An expansion error in a command the shell prepares for a child
  (a pipeline stage, `&`, `$( )`) is reported on the shell's stderr, not
  on the stderr that command would have had.
- Control characters from data never reach the terminal raw. A
  diagnostic shows them as `^X` (as the line editor and completion list
  do), its `$0` prefix included, so a command or file name cannot clear
  the screen, set the title or rewrite earlier output. The listings
  (`set`, `export -p`, `alias`, `trap`) use `$'...'` for such a value
  when they go to a terminal, as bash does always; redirected or
  captured they keep the bytes, because the z/OS `/bin/sh` cannot read
  `$'...'`. dash and the IBM shell send them raw. `set -x` has always
  used `$'...'`.
- A set-user-ID or set-group-ID zash gives the privileges up when it
  starts, unless `-p` (`privileged`) is given, as bash, dash and mksh do.
  The z/OS `/bin/sh` keeps them. A shell runs whatever it is handed, so
  keeping them by default turns one mistaken `chmod u+s` into the owner's
  identity for everyone who can run the file. On Linux, capabilities
  the file gives a non-root shell (`setcap`) count as the same kind of
  privilege and are given up the same way; the kernel's secure-execution
  flag alone (an SELinux or AppArmor transition) does not. Started
  set-ID, with or without `-p`, the shell reads no profile, `ENV`,
  `/etc/zashrc`, or `~/.zashrc` file, takes `PS4` and `FPATH` from no
  environment, and ignores the
  Linux test hooks (`ZASH_TEST_MVSDIR`, `ZASH_TEST_CATALOG`).
  `tests/zos/racf-setid.sh` checks all of it on z/OS, and
  `tests/linux/setcap.sh` (with `ZASH_TEST_SUDO=1`) the capabilities.
- `local` is provided (as in FreeBSD sh and dash) although POSIX does
  not define it.
- `set -o pipefail` is provided (POSIX.1-2024).
- The extensions listed under [Extensions](#extensions).

## Extensions

Features beyond POSIX `sh`, taken from FreeBSD `sh` and the Korn shell.
The z/OS `/bin/sh` is described by IBM as based on the KornShell and
conforming to POSIX 1003.2-1992, and scripts written for it use `print`,
`whence`, `typeset`, `alias`, `function name { }` and `select`. zash is
the successor to that shell, not a different language, so the Korn items
are here to keep those scripts running unchanged.

### The performance rule

An extension is accepted only if it costs a script that does not use it
nothing measurable. Concretely:

- Parse-time or lookup-time only. `function f { }` and `$'...'` are
  gone after parsing. New builtins are rows in the builtin table.
- Computed on read. `RANDOM` and `SECONDS` are `V_DYNAMIC`: an unused
  one costs nothing.
- Inside a branch that is already taken. The `ERR` trap is tested
  only after a command has failed, where `errexit` was already tested.
  Integer and dynamic variables share the one flag test that read-only
  variables already needed in `var_set_n()`.
- Guarded by one test. Alias lookup is skipped while no alias is
  defined, and happens while parsing, so a loop body pays once.
- Measured. Instruction counts (`valgrind --tool=callgrind`) of the
  benchmarks before and after the whole extension and interactive work
  differ by about 0.1% (loop, strings, functions, read loop). One real
  regression was found this way and fixed: more builtins meant longer
  hash chains in the command table. Entries now store their hash and
  compare it before the name.

### Implemented

| Item | From | Notes |
| --- | --- | --- |
| `$'...'` | FreeBSD, ksh93 | decoded in the lexer |
| `alias`, `unalias` | POSIX/XSI | command position, and a value ending in a blank chains |
| `function name { }` | ksh | same node as `name() { }`, with ksh's local `$0`, options and EXIT/ERR traps |
| `(( expr ))`, `let` | ksh | reuse `arith.c` |
| `typeset`, `integer`, `autoload`, `functions` | ksh | local inside a function; justification, zero-fill, integer base, function listing/tracing and `FPATH` autoloading |
| `print [-nrRs] [-u fd]` | ksh | pure builtin: runs in-shell in pipelines and `$( )`; `-s` saves to interactive history |
| `whence [-pv]` | ksh | |
| `RANDOM`, `SECONDS` | ksh | assignable (seed, restart) |
| `trap ... ERR/DEBUG` | ksh | DEBUG runs after each command; ksh-style functions have local EXIT/ERR traps |
| `read -t seconds`, `read -d delim`, `read -s`, `read var?prompt` | ksh, FreeBSD, POSIX.1-2024 | status above 128 on timeout; `TMOUT` supplies the default |
| `setvar name value` | FreeBSD | assignment by name without `eval` |
| `ulimit` | FreeBSD, XSI | resources present on the platform |
| `chdir`, `trap -p` | FreeBSD | |
| `[[ ]]` | ksh | own parser and evaluator (`cond.c`), about 27% fewer instructions than `[ ]` |
| `time [-p]` | ksh, POSIX | keyword, shell and children CPU split |
| `command` on special builtins | POSIX | errors inside become the status instead of exiting, as in dash, bash and ksh93 |
| `set -o` `notify trackall nolog ignoreeof emacs vi markdirs bgnice gmacs viraw privileged histexpand` | both | `notify`, `trackall`, `nolog`, `vi`, `bgnice` and `viraw` are accepted and have no effect; `gmacs` turns the line editor on with the emacs key bindings, as in ksh; `markdirs` appends `/` to globbed directories |
| `jobs`, `fg`, `bg`, `wait %n`, `kill %n` | POSIX | see [Job control](#job-control) |
| `fc`, `HISTFILE`, `HISTSIZE` | POSIX | interactive shells only |
| `~+`, `~-`, `cd old new`, `cd -e`, `. file args` | ksh, POSIX.1-2024 | current/previous directory, substitution and error checks, arguments to a sourced file |
| `alias -t`, `alias -x` | ksh | tracked and exported aliases |
| `LINENO`, `FUNC_LINENO`, `ERRNO`, `$_` | ksh, FreeBSD | computed when read |
| `complete`, `bind` | bash, BSD | programmable completion and editor bindings |
| `;&` | POSIX.1-2024 | continue with the next `case` item without testing its pattern |
| `?(p)`, `*(p)`, `+(p)`, `@(p)`, `!(p)` | ksh | extended patterns, including nesting and alternatives |
| `base#number` | bash, ksh93 | 2 to 64, digits `0-9` `a-z` `A-Z` `@` `_` |
| `**` | ksh | right-associative integer exponentiation, wrapping like multiplication |
| `<<< word` | bash, ksh93 | opened as a here-document is: a pipe, or a temporary file when too long for one |
| `${v:off:len}`, `${v/p/r}`, `${v//p/r}`, `${v/#p/r}`, `${v/%p/r}`, `${!v}` | bash, ksh93 | in bytes, as `${#v}` is; `${@:o:n}` slices `$0 $1 ...`; `${!v}` follows a name, a number or a special parameter |
| `printf -v var` | bash | the output is assigned, not written; in a subshell or pipeline stage the assignment is lost, as there |
| `pushd`, `popd`, `dirs` | bash | the zopen `.depsenv` of every package uses them when `type echo` reads as bash's and `[[ ]]` works; without them zash re-sourced the same `.env` forever |
| `withdd`, `steplib` | zash | scoped DD allocation and `STEPLIB` on z/OS |

### Deferred or declined

- Indexed arrays. Variables hold one string, and arrays touch `var.c`
  and `expand.c` on the hot path. Only if real scripts need them, and
  measured first.
- Co-processes (`|&`, `print -p`).
- ksh93 and bash extras: associative arrays, floating point, process
  substitution.
- A `tso` builtin. Measured on z/OS 3.1, `tsocmd` runs a TSO/E command
  in under 0.02 s with no CPU recorded (it is not a 64-bit LE program, so
  it pays no 28 ms start), and keeps the command's return code where
  IBM's `/bin/tso` turns 8 into 255. In-process TSO/E (`IKJTSOEV`,
  `IKJEFTSR`) would save that little and put an abend in a TSO service
  into the shell's own address space. `alloc` and `free` cover the
  dynamic allocation scripts used TSO for.
- A bytecode compiler. `zashc` (#135) wrote `.zashc` files and was
  removed after 0.8.0: it made zash neither small nor readable, and its
  decoder was a second parser of untrusted input to keep safe (#140). A
  script is always parsed from its text.
- `MAIL` checking and FreeBSD's `-p` privileged mode. IBM's
  `/bin/sh` also takes the `-k`, `-K`, `-L` and `-t` letters, which zash
  does not: no script in the corpus uses them, and `-p` would have to
  ignore `ENV`, `PATH` and the exported environment to mean anything.

## zashcheck

`zashcheck` (`tools/zashcheck.c`) reports what in a script POSIX.1-2024
sh or the z/OS `/bin/sh` lacks. It is zash's parser (`parser.c`,
`input.c`, `alias.c`, `util.c`) with its own `main()`, built as a separate
program so that zash carries none of it. It runs nothing: it parses the
whole file and walks the tree.

- The tree shows most constructs (`[[ ]]`, `(( ))`, `select`, `function
  name {`, `;&`), and the walker reads command names, options and
  arithmetic text. The one construct the parser consumes without trace is
  `$'...'`, which it decodes as it reads; `parser.c` reports it through
  `PARSER_NOTE()`, which is empty unless `ZASH_CHECK` is defined, so
  zash's `parser.o` is the same machine code with or without the hook.
- The shell-core symbols the shared files reach (error unwinding, `PATH`
  lookup for `alias -t`, interactive input) have one-line definitions in
  `tools/tool_stubs.c`, shared with `zashfmt`, so the evaluator is not linked.
- A function the script defines is not reported as the builtin of the
  same name from its definition on.

What the z/OS `/bin/sh` has and lacks was measured on z/OS 3.1 by running
each construct, with and without `set -o korn` (which changes nothing):

| The z/OS `/bin/sh` has | It lacks |
| --- | --- |
| `[[ ]]` (not `=~`), `function name {`, `select` | `(( ))`, `[[ =~ ]]`, extended globs, `$'...'`, `;&` |
| `typeset`, `integer`, `let`, `print`, `whence`, `autoload`, `functions` | `**`, `++`/`--` and `,` in arithmetic |
| `base#number`, `alias -t`, `read -u`, `trap ... ERR/DEBUG` | `local`, `read -t`, `read -d`, `cd -e`, `trap -p` |
| `$RANDOM`, `$SECONDS`, `type` | `set -o pipefail`, `echo -n`, `test ==`, `test <`/`>` |

## The interactive layer

The editor itself is reached only by an interactive shell. The single
hook on the shared path is one test in `input_fill()`: "is this input a
terminal in an interactive shell?"

- Prompts (`interact.c`). PS1 and PS2 get FreeBSD's backslash
  escapes (`\h \H \u \w \W \$`) and then parameter, command and
  arithmetic expansion. The prompt is expanded from inside the lexer, so
  the parser's state is saved around it, and an error in the expansion
  falls back to the raw text instead of failing at every prompt.
- The built-in editor (`edit_builtin.c`) needs only a terminal that
  understands four ANSI sequences. There is no terminfo or curses
  dependency. The line is drawn on one row that scrolls sideways, and is
  redrawn in a single `write()` per key. It provides emacs-style motion,
  kill and yank keys, `^R` incremental search, `^X^E` (`edit-command-line`)
  editing in `$VISUAL` or `$EDITOR`, bracketed paste (pasted newlines
  stay in the line until Enter), and Tab completion. History expansion
  (`set -H`), `PROMPT_COMMAND` and `HISTCONTROL=ignorespace` follow bash.
  UTF-8 is handled as far as single-width characters.
- Prompt width (`esc_seq_len()` in `interact.c`). A prompt is measured by
  skipping the sequences a terminal understands, so that colour and
  titles take no columns. That is more than CSI: an OSC title or
  hyperlink runs to BEL or `ESC \`, DCS runs the same way, and
  `tput sgr0` is the three-byte `ESC ( B` before `ESC [ m`, so a prompt
  built with `$(tput ...)` is measured right.
- One editor, linked in, no library. libedit was a compile-time
  alternative (`make EDIT=libedit`) and was dropped: FreeBSD and NetBSD
  `sh` use it because it is in their base system, which is not the case
  on z/OS, and it cost about a third of a millisecond at start (three
  more shared libraries, `el_init()`, an `~/.editrc` read, a copy of the
  history) against the same cost per key. `bench/README.md` has the
  measurement. What it bought was `~/.editrc` bindings and a kill ring,
  which `bind` and the built-in editor's own bindings cover.
- Completion is split by what it needs. `complete.c` finds candidates,
  escapes them (`complete_escaped()`) and lays out a listing
  (`complete_listing_page()`); the editor decides where the word starts and
  redraws, since a completion replaces the middle of the line.
- Completion (`complete.c`) covers variables after `$`, aliases,
  functions, builtins and `PATH` programs in command position, and files
  elsewhere, with `/` after a directory. The `complete` builtin registers
  word lists and generators; ZOAU data set commands default to catalog
  completion. Completed text is backslash-escaped unless the word is
  inside quotes.
- History (`history.c`): whole commands (a PS2 line is appended to
  its entry), `HISTSIZE`, `HISTFILE` (mode 0600, never a symlink or
  another user's file, and read only from its last 4 MiB), and `fc -l`,
  `fc -s`, `fc -e`.
- Character sets. Key codes and ESC come from `charset.h`. The
  EBCDIC values are IBM-1047 and have not been tried on a z/OS terminal.

## Job control

Job control is on when `set -m` is. For an interactive shell on a
terminal that is the default (`jobs.c`).

- Without it, nothing changes: a foreground child is one `waitpid()`,
  and no process group or job record exists for it. Background children
  are recorded so that `wait`, `jobs`, `kill %n` and `$!` work.
- With it, each command that creates processes is a job in its own
  process group. The evaluator brackets process creation with
  `job_begin()` and `job_wait_fg()` or `job_end_bg()`. While a job is
  being launched, `fork_shell()` and `spawn_command()` ask `jobs.c` for
  the group to join.
- Spawn and the terminal. A forked child puts itself in the group
  and takes the terminal before it runs anything. A spawned child cannot
  run code, so the platform layer does it: `POSIX_SPAWN_SETPGROUP` plus,
  on glibc 2.35 and later, the `tcsetpgrp` file action. On z/OS it is
  `SPAWN_SETGROUP` and `SPAWN_SETTCPGRP` in the inheritance structure. Where neither exists the parent hands over the terminal
  and sends `SIGCONT`, in case the child touched the terminal first.
- The shell ignores `SIGTSTP`, `SIGTTIN` and `SIGTTOU`, takes the
  terminal back when a job stops or ends, and restores the terminal
  modes if the job stopped or was killed.
- `^C` reaches only the foreground job. When a job dies of `SIGINT` the
  shell abandons the rest of the command line, as it would without job
  control.
- Job listings need command text. The shell does not keep it, so
  `unparse.c` rebuilds it from the tree when a job is recorded.

## Roadmap

What is left to do. What is done is described in the sections above, and
what was turned down is under
[Deferred or declined](#deferred-or-declined).

1. **The zopen port.** `zopencommunity/zashport` does not exist yet.
   `buildenv` and the `cicd-*.groovy` files are written and updated for v0.8.6
   (`ZOPEN_SYSTEM_PREREQ="zos31"`, parallel `JOBS`, `ZOPEN_CLEAN`, standalone
   `zopen_append_to_validate_install()`, and `zopen_install_caveats()`); no PR
   has been opened against `zopencommunity`. All installs and packages ship
   `etc/zashrc`, `etc/skel/.zashrc`, and `etc/skel/.profile` (tagged
   ISO8859-1 on z/OS; Debian `.deb` places the example profile at
   `/usr/share/doc/zash/examples/dot.profile` to avoid colliding with `bash`).
   z/OS builds target IBM z15 (`arch13`) as both minimum and ceiling
   (`ZASH_HAS_ZVEC_Z15`, cold-path outlining in `src/zvector.h` cutting
   `C_CODE64` by 16.5%, and `./build.sh zos-dasmcheck` enforcing zero
   `SRST`, `CLST`, and post-z15 instructions). See [docs/simd.md](docs/simd.md),
   [docs/esbmc.md](docs/esbmc.md), and
   [docs/dasm-analysis-2026-12-23.md](docs/dasm-analysis-2026-12-23.md).
2. **The RPM on z/OS.** `packaging/rpm/` builds one `zash` package for
   both systems, and CI builds and installs the Linux one. The z/OS half
   (`/opt/pkg`, file tags kept, formatted `cat1` pages) follows
   [zopen's RPM guide](https://zopen.community/Guides/RpmSetup) but has
   never been built: on the z/OS 3.1 system used for testing `rpmbuild`
   ends at once with `CEE3561S`, a function missing from the C++ run-time
   (2026-12-18).
3. **Process substitution, `<(list)` and `>(list)`, if it can be fast.**
   The usual way forks a subshell for each one, and on z/OS a `fork()`
   costs much more than a `spawn()`. It is only worth having with a plan
   like the one for `$( )` ([what each construct
   costs](#what-each-construct-costs)), the cheapest that fits:

   - No process. Where `$(list)` runs in the shell, `<(list)` can too:
     the output is gathered in memory and handed over as a here-document
     is, in a pipe up to `PIPE_BUF` and in a temporary file above it.
     `<(cat file)` and `<(<file)` can be the file itself.
   - One `spawn()` for each external command, writing into a pipe whose
     other end the reader gets as `/dev/fd/N`.
   - `fork()` only for what `$( )` still forks for.

   To settle before writing any of it: output without an end, which
   cannot be gathered first (`head -1 <(f)`); a reader that stops early;
   when the shell waits for the list, and where its status goes; which tag
   the pipe gets, as the reader can be an EBCDIC program; and whether
   z/OS programs can open `/dev/fd/N` on an inherited pipe. Then measure
   it against `$( )` and a temporary file, and against bash, and drop it
   if it does not win.
4. **`ZASHBTCH` native MVS batch runner.** A small 64-bit ASCII PDSE
   Program Object (`tools/zashbatch.c`, ~25-40 KB) that bridges
   `//STDIN DD *`, `//STDOUT`, `//STDERR`, `//STDENV`, and `//STDPARM` and
   spawns `zash` locally (`__spawn2` + `SPAWN_MUSTBELOCAL`, no UID 0
   required) so static JCL DDs stay live in the TIOT for `//DD:NAME`
   redirections with 1:1 MVS step return codes. See
   [docs/notes/zashbtch-todo.md](docs/notes/zashbtch-todo.md).
5. **`BPX4*` callable-service performance upgrades.** Detailed in
   [docs/bpx4-callable-services.md](docs/bpx4-callable-services.md):
   - ~~`__spawn2()` / `BPX4SPN`~~ (**done**): `sys_spawn()` now uses
     `__spawn2()` with `SPAWN_SETCWD`, `SPAWN_SETUMASK`, and
     `SPAWN_SETJOBNAME` for forkless `(cd ... && cmd)` / `(umask ... && cmd)`
     and clean per-command job names.
   - ~~`BPX4RD2` (`__readdir2_64`)~~ (**done**): `sys_dir_open()` /
     `sys_dir_next()` uses `__opendir2(32K)` + `__readdir2()` (64-bit
     `struct stat` under `-m64`) on z/OS and `d_type` on Linux for globbing
     and tab completion (13.1x faster directory+stat scans on `cbt`).
   - ~~`BPX4FCT` `F_DUPFD3` & `F_CLOSFD`~~ (**done**): `sys_close_range()`
     uses `F_CLOSFD` on z/OS (and `close_range()` on Linux) to replace the
     246-syscall `F_GETFD` loop in `spawn_dsn_writer()`; empirically verified
     on z/OS 3.1 that `F_DUPFD3` (`17`, `dup3()`) is exact-target `dup2` +
     `O_CLOEXEC` (not `F_DUPFD_CLOEXEC`), so `sys_dupfd()` keeps `F_DUPFD` +
     `F_SETFD`.
   - ~~`BPX4SA2` (`__sigactionset`)~~ (**done**): `sys_sigaction_set()`
     batches startup, job-control, async-ignore, subshell/exec reset, and
     multi-signal `trap` updates into one syscall on z/OS (`1.06 us` vs
     `1.80 us` for 6 signals on `cbt`, 1.70x faster).
   - ~~`BPX4WTE` (`wait4`) & `BPX4GRD` (`getrandom`)~~ (**done**):
     `sys_random_bytes()` uses `getrandom()` (`1.01 us` vs `10.65 us` for
     `/dev/urandom` on `cbt`, 10.5x faster, zero FDs) for `$RANDOM` seeding
     and `sh_tmpfile()`; `sys_wait()` uses `wait4()` directly in `time` on
     Linux, while on z/OS 3.1 (where `BPX4WTE` truncates to 10 ms ticks and
     omits grandchildren) `time` keeps `getrusage(RUSAGE_CHILDREN)` and
     subtracts unrelated `jobs_reap()` reaps for race-free microsecond
     accounting.
   - ~~`BPX4OAT` (`openat2` `RESOLVE_*`) & `BPX4CRA` (`chattrat`)~~ (**done**):
     `sys_open_dir()` (`O_PATH | O_DIRECTORY`), `sys_openat_safe()` (`openat2`
     `RESOLVE_BENEATH | RESOLVE_NO_SYMLINKS` in `sh_tmpfile()` and
     `sh_tmpfile_unlinked()`), and
     `sys_open_nofollow()` (`openat2` `O_NOFOLLOW` in `hist_open()`);
     `sys_tag_set()` and `sys_fifo_tag()` use dirfd-pinned `fstatat()` +
     `__chattrat()` (`BPX4CRA`, exposed in z/OS 3.1 `<sys/stat.h>`).
6. **z/OS system integration & callable-service enhancements.**
   - **`ddlist` builtin (ISPF `DDLIST` / `ISRDDN`-style):** inspect active
     TIOT/XTIOT DD allocations and concatenations in-process (DD name,
     dataset names, volumes, dispositions, `MEMBER <name>` search across
     allocated PDS/PDSEs, `ONLY`/`EXCLUDE` filtering, and `ENQ` contention
     display) without leaving the shell or spawning TSO/ISPF.
   - `ASASYMBM` / `ASASYMBF` MVS system symbol substitution and `CSRSI`
     CPC/LPAR system information exposed lazily with zero external
     processes.
   - `BPX4PRC` (`prctl`), `BPX4PRL` (`prlimit`), `BPX4RDX`
     (`read_extlink`), `BPX4GTH` (`__getthent`), `BPX4RMG` (`resource`),
     `BPX4PIO` (`w_pioctl`), `BPX4PCT` (`pfsctl`), `BPX4INI` (`inotify`
     for `MAILCHECK`), and evaluating `BPX4LOD`/`BPX4LDX`/`BPX4DEL`
     (`loadhfs`/`deletehfs`) for optional loadable builtins.
   - **Boundary with IBM ZOAU:** Direct MVS load-module execution
     (`BPX4EXM`/`BPX4ATM`) is intentionally excluded and left to IBM ZOAU
     (`mvscmd`) so `zash` complements ZOAU rather than competing with it.

[docs/mvs-redirection.md](docs/mvs-redirection.md) lists what data set
redirection does not do yet.

## Open questions

- Should an interactive shell predefine the Korn aliases (`history`,
  `r`)? At present nothing is predefined, so the alias table stays empty
  unless the user fills it.
- `a | b &` and `{ a; } | b` still fork where a spawn-only plan exists.
  The measurement says a z/OS fork costs 0.10 ms once the C run-time is
  in the LPA and 4.2 ms when it is not (see [the cost
  model](#the-cost-model)), so the gain comes from the run-time load,
  not from the plan.
