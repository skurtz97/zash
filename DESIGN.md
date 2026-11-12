# zash design

This is the reference for how zash is built and why. It describes
decisions, not a wish list: where something is planned but not built, or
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
15. [HLASM](#hlasm)
16. [Testing](#testing)
17. [Deliberate differences from other shells](#deliberate-differences-from-other-shells)
18. [Roadmap](#roadmap)
19. [Open questions](#open-questions)

## What zash is

A replacement for the z/OS `/bin/sh`, modelled on FreeBSD's `sh`: a POSIX
shell from the Almquist family that is small, quick at scripts, and has
enough interactive support to be a login shell. The intended users are
shops with tight MSU budgets, or that simply care how much CPU their shell
scripts burn, and that do not want to move every UNIX user to bash or zsh,
which are slow scripting shells and pull scripts away from portable `sh`.

zash is new code. FreeBSD sh and dash are the models for behaviour and
for the overall shape (a tree-walking evaluator, a stack allocator,
buffered builtin output), but the internals differ where z/OS makes the
classic ash choices expensive or unsafe, chiefly process creation and
character encoding.

## Language level

- **C23**, compiled with `-std=c23`.
- **Clang on Linux, IBM Open XL C/C++ (Clang-based) on z/OS.** No other
  compiler is a target. The legacy z/OS XL C/C++ (`xlc`) cannot compile
  C23 and is not supported.
- **Clang 21 on both platforms.** Open XL C/C++ on z/OS is currently
  based on Clang 21.1.1, and Linux development uses Clang 21 as well, so
  the two front ends accept the same language. All of C23 that Clang 21
  implements is fair game, and the code uses it where it makes the code
  clearer or safer:

  | Feature | Used for |
  |---|---|
  | `constexpr` objects | sizes and limits, instead of `#define` |
  | `bool`, `true`, `false`, `nullptr` | everywhere |
  | `[[noreturn]]`, `[[nodiscard]]`, `[[maybe_unused]]`, `[[fallthrough]]` | intent the compiler can check |
  | enums with a fixed underlying type | compact, typed tags in the tree |
  | `typeof`, `auto` | generic helpers and obvious initialisers |
  | `static_assert` | layout and table-size assumptions |
  | `<stdckdint.h>` | overflow-checked arithmetic |
  | `unreachable()`, digit separators, `{}` initialisers | as needed |
  | `#embed` | available; no use for it yet |

  A Linux build with an older Clang is not supported. **To verify on
  z/OS:** that the installed Open XL release accepts `-std=c23` and the
  library pieces (`<stdckdint.h>`, `unreachable()`), which come from the
  compiler's own headers rather than the z/OS C library.
- Warnings: `-Wall -Wextra`, and the tree stays warning-free.
- Formatting: clang-format, LLVM base, 4-space indent, 80 columns.

## Source layout

One directory, one module per file, each with a narrow header.

| File | Contents |
|---|---|
| `shell.h`, `util.c` | heap, arenas, string builder, buffered output, errors |
| `ast.h` | parse tree types |
| `input.c`, `parser.c`, `parser.h` | input stack, lexer, recursive-descent parser |
| `var.c`, `var.h` | variables, scopes, positional parameters, environment |
| `expand.c`, `expand.h` | word expansion, field splitting, globbing |
| `pattern.c` | `case`/glob/trim pattern matching |
| `arith.c` | `$(( ))` |
| `exec.c`, `exec.h` | evaluator, pipelines, command substitution, jobs |
| `redir.c` | redirection: real and planned |
| `trap.c` | signals and `trap` |
| `builtin.c`, `test.c`, `printf.c` | builtins |
| `sys_posix.c`, `sys_zos.c`, `sys.h` | the only platform-specific code |
| `main.c` | startup, options, the read-eval loop |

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
*parent's* address space, which is far cheaper again. `/bin/sh` is fast
on z/OS largely because it uses `spawn()` this way.

A forked child can never share the address space. So the rule is:

> **Never create a process if the work can be done in the shell. If a
> process is needed, use `spawn()`. Use `fork()` only when the language
> requires a copy of the shell itself.**

### What each construct costs

| Construct | Mechanism |
|---|---|
| `cmd args` (external) | one `spawn()` |
| `builtin args`, function call | none |
| `a \| b \| c`, all external | one `spawn()` each, no forks |
| `echo x \| cmd` (output-only builtin, not last) | builtin runs in the shell, writing to the pipe; `spawn()` for `cmd` |
| `cmd \| while read ...` (last stage not external) | last stage runs in the shell; `spawn()` for `cmd` |
| `$(cmd args)` (external) | one `spawn()` with stdout on a pipe |
| `$(echo ...)`, `$(printf ...)`, `$(pwd)` | none: output captured in memory |
| `$(<file)` | none: the file is read directly |
| `$(a \| b)`, all external | one `spawn()` each, no forks: the shell reads the last stage's pipe itself |
| `$(echo "$x" \| sed ...)` | one `spawn()`: the builtin's output is written into the pipe by the shell |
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
argument. Nothing has to run "in the child before exec", which is what
normally forces a `fork()`.

### Running builtins without a subshell

POSIX says each pipeline stage and each command substitution runs in a
subshell environment. For an external command that is free. For a builtin
it would normally mean a `fork()`.

zash avoids it for *output-only* builtins (`echo`, `printf`, `pwd`,
`test`, `true`, `false`, `type`): builtins whose only effect is writing
to stdout/stderr. Two things make that safe:

1. **Builtins write through `out1`/`out2`, never to fd 1 directly.** The
   output object is pointed at a pipe, or at a memory buffer, for the
   duration of the builtin. The real fd table is untouched.
2. **Expansion side effects are undone.** Expanding the builtin's
   arguments can assign variables (`${x=1}`, `$((i++))`). The expansion
   runs inside a *capture scope* that records every variable change and
   reverts it afterwards, so the visible behaviour matches a subshell.

The same capture scope wraps argument expansion for any command the
parent prepares on behalf of a child (pipeline stages, `&`, `$( )`).

While a builtin writes into a pipe in-process, `SIGPIPE` is ignored and a
failed write just ends the builtin, as it would end a subshell.

**The shell must never block on its own pipe.** A builtin writing into a
pipe in-process is only safe if something else is draining it:

- If the reader is already a running process (and the far end of the
  pipeline is not the shell), the builtin streams straight into the pipe.
- If the reader is the shell itself (the last stage running in-shell,
  another in-shell builtin, or the collector of a command substitution),
  the output is gathered in memory first. Up to `PIPE_BUF` bytes are
  guaranteed to fit in an empty pipe and are written with no process at
  all; anything larger is handed to a forked writer.
- An external last stage is started *before* any in-shell writer runs.

`echo "$line" | read a b` and `x=$(echo "$v" | tr a-z A-Z)` are therefore
free of forks, and `printf '%s' "$megabyte" | while read ...` cannot
deadlock.

Pipes the shell creates are moved above descriptor 9, so they can never
collide with, or be mistaken for, a descriptor the script names.

### `_BPX_SHAREAS`

zash does not invent a policy. The variable is read by `spawn()` from the
environment passed to the child, so `export _BPX_SHAREAS=YES` in
`/etc/profile` behaves exactly as it does with `/bin/sh`, and a one-off
`_BPX_SHAREAS=NO daemon &` works through ordinary assignment syntax.
zash's job is to make sure that as many children as possible are created
by `spawn()`, so the setting actually applies to them.

The same holds for `STEPLIB` and `_BPX_SPAWN_SCRIPT`.

Whether zash should apply a default of its own (for example, never
sharing the address space with background jobs) is an
[open question](#open-questions).

### Accounting

The shell counts `spawn()` and `fork()` calls. With `ZASH_PROCSTAT=1` in
the environment it prints the counts at exit. The test suite uses this to
assert that constructs cost what the table above says.

## Character sets

zash builds in ASCII mode (`-fzos-le-char-mode=ascii`, the zopen
convention) or in EBCDIC (IBM-1047), chosen at compile time. The source
never assumes either:

- **No in-band marker bytes.** A classic ash encodes quoting inside the
  word as control bytes in the 0x81+ range. In IBM-1047 those are
  ordinary letters (`0x81` is `a`). zash keeps words as a typed list of
  parts (literal, parameter, command substitution, arithmetic), each
  flagged quoted or not. There are no reserved byte values.
- **No arithmetic on letters.** `a`..`z` are not contiguous in EBCDIC.
  Character tests go through `<ctype.h>`, and bracket ranges such as
  `[a-z]` are evaluated by alphabet position when both ends are letters
  of the same case (or both digits), by code point otherwise.
- **No tables sorted by hand.** Lookup tables are hashed, not binary
  searched in source order, because collation differs.
- **Character literals only.** Never a numeric code for a character.

## Memory

- **`scratch`**: a bump arena used as a stack. A command takes a mark,
  expands its words into the arena, runs, and releases to the mark. No
  per-string `free()`.
- **Parse arenas**: each top-level command is parsed into a
  reference-counted arena. Normally it is reset and reused for the next
  command. If the command defines a function, the function takes a
  reference and the read loop moves on to a fresh arena. Function bodies
  are therefore never copied, and are freed when the function is
  redefined or unset and no call is in progress.
- **Heap**: long-lived things only: variables, the command table, traps.

Each arena keeps one released chunk for reuse, so a loop body that
straddles a chunk boundary does not `malloc()` and `free()` on every
iteration.

Recursion depth (functions, `eval`, `.`, nested commands and expansions)
is bounded by the stack actually in use, measured from a frame address
taken in `main()` against half of `RLIMIT_STACK`, not by a count: frame
sizes differ too much between platforms and build types for a count to
mean anything. Running out produces "nested too deeply", not a crash.

## Parsing

A hand-written lexer and recursive-descent parser produce the tree in
`ast.h`. Points worth knowing:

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

## Expansion

One pass over a word's parts produces fields. Each byte written carries
one bit of provenance (quoted or not), kept in a parallel buffer, which
is what field splitting and globbing need; nothing is re-scanned for
quote characters. Field splitting happens as unquoted expansion results
are appended. A field is globbed only if it contains an unquoted
metacharacter.

Globbing and pattern matching are zash's own (`pattern.c`), not the C
library's, so behaviour is identical on every platform and in both
character sets.

## Redirection

Redirections are resolved (files opened, here-documents materialised) by
one routine and then applied in one of two ways:

- **Planned**, for external commands. An `fdplan` is an array saying which
  parent descriptor each child descriptor 0..9 should be. Redirections
  edit the array; nothing is `dup2()`ed in the shell. The plan is handed
  to `spawn()` as its `fd_map` on z/OS and translated to
  `posix_spawn` file actions elsewhere.
- **Real**, for builtins, functions and compound commands. The affected
  descriptors are saved above 10, replaced, and restored afterwards.

Here-documents up to `PIPE_BUF` are written into a pipe by the shell;
larger ones go to an unlinked temporary file. Neither needs a process.

User-visible descriptors are 0..9. The shell's own descriptors live at 10
and above and are close-on-exec.

## Variables

A hash table of `name=value` strings, so building `envp` is a matter of
collecting pointers; the array is cached and rebuilt only when an
exported variable changes. Variables inherited from the environment are
referenced in place, not copied.

**Scopes** are a single mechanism with three uses: `local` variables in
functions, temporary assignments (`VAR=x cmd` for builtins and
functions), and the capture scope described under
[Process creation](#running-builtins-without-a-subshell). A scope is a
list of saved variable states that is replayed when the scope is popped.

## Errors and unwinding

Errors that abort a command (`sh_error`) raise an exception with
`setjmp`/`longjmp`. `break`, `continue` and `return` do *not* use
`longjmp`; they set a flag that the evaluator's loops check, which keeps
the common paths free of `setjmp`.

Code that holds state across a possible exception (pushed redirections,
variable scopes, input sources) registers it on a global stack, and
whoever catches the exception unwinds those stacks to where they were.
A non-interactive shell exits on such errors, as POSIX requires.

Signal handlers only set flags. Nothing is ever `longjmp`ed out of a
handler.

## Signals and traps

`trap` actions run between commands. Signals that were ignored when a
non-interactive shell started cannot be trapped. A spawned child gets
default dispositions for anything the shell catches (automatic on exec)
and for anything the shell ignores for its own purposes (passed to
`spawn()` explicitly).

Job control (process groups, `fg`, `bg`, `^Z`) is part of the interactive
milestone.

## Builtins

`.` `:` `[` `break` `cd` `command` `continue` `echo` `eval` `exec` `exit`
`export` `false` `getopts` `hash` `kill` `local` `printf` `pwd` `read`
`readonly` `return` `set` `shift` `test` `times` `trap` `true` `type`
`umask` `unset` `wait`.

`echo`, `printf` and `test` are builtins because scripts call them
constantly and a process each would dominate run time.

`echo` follows XSI, like the z/OS `/bin/sh` and dash: `-n` is recognised
and backslash escapes are always interpreted.

## The z/OS layer

`sys_zos.c` is the only file that knows about z/OS. It provides:

- `sys_spawn()`: `spawn()` with `fd_map` taken from the fd plan and a
  `struct inheritance` for signal defaults and process group.
- `sys_pipe()`, `sys_dupfd()`, `sys_open()`: close-on-exec variants.

It has **not been compiled or run on z/OS yet**. It is written from IBM's
documentation; places that need confirming on a real system are marked
`VERIFY` in the source. Known items:

- whether `spawn()` handles `#!` without `_BPX_SPAWN_SCRIPT=YES`; zash
  handles `ENOEXEC` itself either way;
- `spawn()` entry point and argument conversion in ASCII-mode builds;
- availability of `pipe2()`, `O_CLOEXEC`, `F_DUPFD_CLOEXEC`;
- file tagging and auto-conversion for scripts and redirections in ASCII
  builds (not implemented yet).

z/OS-specific builtins and features (MVS data set access, `tso`, tagging
controls) come after the core is verified there.

## HLASM

Open XL's code generator is good but not perfect, and a shell has a few
loops that dominate its profile (scanning for IFS or metacharacters,
hashing names, pattern matching). z/Architecture has instructions that
fit these exactly (`TRT`/`TRTE`, `SRST`, `CLST`) and that a C compiler
will not always emit.

Policy:

1. **Measure first**, on z/OS, with a real workload.
2. Rewrite only a leaf routine with a narrow, documented interface.
3. **Keep the C version.** It is the reference implementation, it is
   what Linux builds use, and the tests run against both so the two
   cannot drift.
4. The choice is made at build time; the default build is pure C.

No HLASM exists yet.

## Testing

Tests are written with the code, not after it.

| Layer | What it catches | Where |
|---|---|---|
| `tests/posix/`: behaviour all POSIX shells share; expected output generated by dash | wrong results, disagreement with an established ash | Linux, z/OS |
| `tests/zash/`: behaviour specific to zash | regressions in the deliberate differences | Linux, z/OS |
| `tests/proc/`: process accounting (`ZASH_PROCSTAT`) | an unexpected `fork()` or extra process | Linux, z/OS |
| `tests/linux/`, `tests/zos/` | platform-specific behaviour (`/dev/full`; `spawn()`, BPX variables, address spaces) | one platform each |
| `make asan`: the suite under ASan + UBSan | memory errors, undefined behaviour | Linux |
| `make valgrind`: the suite under Valgrind | uninitialised reads, invalid frees | Linux |
| Parser fuzzing and randomised arithmetic against bash (ad hoc so far) | crashes on malformed input, evaluator disagreements | Linux |

`make zos-check` is the z/OS entry point: the same runner, functionality
only. There is no ASan, UBSan or Valgrind on z/OS, and the target does not
pretend otherwise.

Linux sanitizer coverage stands in for z/OS: the bug classes involved
(out-of-bounds access, use after free, signed overflow, uninitialised
memory) do not depend on the platform, and all but one source file is
shared. What Linux cannot cover is charset-dependent behaviour and
`sys_zos.c`; those rely on the behavioural suite run on z/OS in both
character modes.

Rules:

- A bug fix comes with a test that fails without it.
- The suite must pass under ASan/UBSan and under Valgrind before a
  milestone is called done.
- Tests use only POSIX utilities, so that they run unchanged on z/OS.
- A test that depends on ASCII ordering or code points is named
  `*.ascii.sh` and is skipped for an EBCDIC build; anywhere else such a
  dependency is a bug in the test.
- The `tests/zos/` expectations were written from documentation and have
  not been run. The first z/OS build must review them, not trust them.

## Deliberate differences from other shells

- **The last stage of a pipeline runs in the current shell** when it is
  not an external command (as in ksh and the z/OS `/bin/sh`; unlike dash
  and bash). `cmd | while read x; do ...; done` therefore needs no
  `fork()`, and variables set in the loop survive it.
- Consequently `cmd | exit 3` exits the shell, and `cmd | cd dir` changes
  its directory.
- **`$((` is always arithmetic** (as in dash).
- **Arithmetic** has `++`, `--`, the comma operator and every `op=`.
- **A script on standard input shares it with its commands.** zash never
  reads ahead of the command it is running, so
  `printf 'read v\ndata\necho $v\n' | zash` prints `data` (dash does
  not).
- **Exit statuses follow the ash family**: 2 for a failed redirection,
  127 from `type` and `command -v` for an unknown name.
- **An expansion error in a command the shell prepares for a child**
  (a pipeline stage, `&`, `$( )`) is reported on the shell's stderr, not
  on the stderr that command would have had.
- **`local`** is provided (as in FreeBSD sh and dash) although POSIX does
  not define it.
- **`set -o pipefail`** is provided (POSIX.1-2024).

## Roadmap

1. **Scripting core** (done on Linux): parser, expansion, spawn-first
   execution, redirection, traps, builtins, tests, benchmarks against
   dash on Linux.
2. **First z/OS build**: compile with Open XL in both character modes,
   resolve every `VERIFY`, run the suite, benchmark against `/bin/sh`
   with and without `_BPX_SHAREAS`.
3. **Interactive layer**: built-in line editor with history and file and
   command completion; libedit as a compile-time alternative; job
   control; aliases; `fc`.
4. **z/OS features**: file tagging and auto-conversion, MVS data sets,
   `tso`, z/OS-specific builtins.
5. **Tuning**: profile on z/OS; HLASM where it is justified.

## Open questions

- Should zash apply any `_BPX_SHAREAS` default of its own, such as
  excluding background jobs, or stay a pure pass-through like `/bin/sh`?
- Is `read` from a pipe worth optimising beyond one byte per `read()`?
- `a | b &` and `{ a; } | b` still fork where a spawn-only plan exists;
  worth doing once z/OS measurements say how much a fork really costs.
