# Security Policy

## Reporting a Vulnerability

Please report security issues privately rather than opening a public issue
(see also [CONTRIBUTING.md](CONTRIBUTING.md)). Send the report through
<https://abendless.com/contact>, choosing the "Security report" topic,
with:

- A minimal reproducer (script, input, or environment setup).
- The platform and build (`z/OS` version / `ibm-clang` or Linux / `clang`),
  plus `zash --version` or commit hash.
- The impact (crash, memory corruption, privilege/file-access bypass, or
  denial of service).

## Security Design and Controls

zash is a C23 POSIX/Korn shell with zero runtime dependencies outside libc,
targeting z/OS UNIX (64-bit ASCII) with Linux co-development. The following
defenses are implemented and verified in the codebase:

### Privilege and Startup Isolation
- **Set-ID protection (`src/main.c`, `src/sys_zos.c`, `src/sys_posix.c`):**
  On startup, `sys_setid()` detects a real/effective user or group ID
  mismatch, and Linux file capabilities. When running set-id, zash ignores
  `ENV` and profile files and drops Linux capabilities (`sys_drop_caps()`).
  Unless `-p` was given, it also drops the effective IDs to the real ones.
- **No elevated installation:** zash is designed to run as an unprivileged
  user binary. It must **not** be installed setuid, APF-authorized (`AC=1`),
  or Program-Controlled (`extattr +p`) unless explicitly audited for that
  environment.

### File, Descriptor, and Temporary-File Safety
- **Close-on-exec everywhere (`src/sys_posix.c`, `src/sys_zos.c`):**
  `sys_open()` opens files with `O_CLOEXEC` where supported and falls back
  to `fcntl(fd, F_SETFD, FD_CLOEXEC)` on systems without `O_CLOEXEC`, so
  internal shell descriptors do not leak across `fork()`/`exec()`.
- **History file hardening (`src/history.c`):** `hist_open()` opens
  `HISTFILE` with `O_NONBLOCK` and `O_NOFOLLOW`, strips `O_TRUNC` until
  after `fstat()` verifies `S_ISREG` and `st_uid == geteuid()`, preventing
  symlink redirection and FIFO blocking attacks (`tests/linux/histfile-fifo.sh`).
- **Safe temporary files (`src/redir.c`, `src/history.c`,
  `src/sys_zos.c`):** Heredocs, `fc` and MVS staging files use `mkstemp()`
  (mode `0600`) through `sh_tmpfile()`, respect `$TMPDIR`, and shell-quote
  temporary paths with `out_quote()` before invoking an editor. `fc`
  reopens the edited file through `hist_open()`: `O_NOFOLLOW | O_NONBLOCK`,
  then an `fstat()` check that it is a regular file owned by the user.
- **No-clobber atomicity (`src/redir.c`):** `set -C` (`noclobber`) creates
  new files with `O_WRONLY | O_CREAT | O_EXCL` in a single atomic step.

### Memory Safety and Algorithmic DoS Defenses
- **C23 strict warning ratchet (`STANDARDS.md`):** Built with `-std=c23
  -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes
  -Wconversion -Wpedantic` under both `clang` (Linux) and `ibm-clang`
  (z/OS). Banned unbounded string functions (`strcpy`, `strcat`, `sprintf`,
  `gets`) are not used.
- **Bounded recursion and stack guards (`src/exec.c`, `src/arith.c`):**
  Function calls, `.` / `eval` nesting, and arithmetic variable expansion
  enforce explicit depth limits (`nest_max`, `var_expr_max`) and stack
  headroom checks (`stack_low()`).
- **Extglob matching without backtracking (`src/pattern.c`):** Extended
  patterns run over sets of string positions, so nested repeats such as
  `+(+(a))b` cannot make the time grow exponentially with the length of the
  value. Results kept to speed up `!(...)` are limited to 16 MB for a match
  (`KEEP_MOST`), and nesting is limited by `stack_low()`. Nested `!(...)` is
  still the slowest: three deep takes seconds on a 16,000-character value.
- **Forkless command substitution cleanup (`src/exec.c`):**
  `forkless_need_fork()` closes both pipe descriptors if `fork()` fails
  before raising an error.

### z/OS-Specific Security Boundaries
- **AMODE 64 / AMODE 31 thunk (`src/zos_os31.s`):** `ZASHOS31` validates
  that the caller-supplied control block is non-null and strictly below
  2 GB before `SAM31`, zeroes the 31-bit save-area back/forward chains for
  safe LE/IPCS unwinding, holds the stack pointer in `CEELCA_SAVSTACK`
  so LE can handle an abend in the service, and clears high-half register residue with
  `LLGTR R13,R13` after `SAM64`.
- **Catalog Search Interface (`src/sys_zos.c`):**
  - `test -e //'DSN'` issues a single exact `IGGCSI00` lookup with no
    dataset open, no ENQ, no RACF READ check, and no HSM recall.
  - Interactive completion paces generic catalog searches (`nanosleep`)
    and bounds the CSI work area to avoid stressing the Catalog address
    space.
- **RACF/SAF and SMF accounting:** `alloc`/`free` (`BPXWDY2`) and MVS
  opens (`<`, `>`, `>>`, `test -f`, `test -d`, `test -e //'DSN(MEM)'`) run
  under the caller's own RACF/SAF ACEE. Opening an unauthorized dataset
  fails normally and generates standard SMF Type 80 (`ICH408I`) audit
  records; opening a migrated dataset triggers normal HSM recall.
- **No environment tampering (`STANDARDS.md`):** zash does not silently
  override `_BPXK_AUTOCVT`, `_EDC_SUSV3`, `_BPX_SHAREAS`, or `_CEE_RUNOPTS`
  for child processes, and never alters file tags or conversion state on
  inherited terminal descriptors.

## Trust Boundaries

- **`$VISUAL`, `$EDITOR`, and `$FCEDIT`:** Consistent with POSIX and bash,
  `fc` evaluates the editor variable as a shell command so
  multi-word editors (such as `EDITOR="emacs -nw"`) work. Treat those
  environment variables as trusted shell code.
- **Shell scripts and `ENV`:** As with any POSIX shell, executing untrusted
  scripts or sourcing untrusted `ENV`/profile files executes arbitrary
  commands with the caller's privileges.

## Verification

- **Linux:** `./build.sh check`, `./build.sh asan` (ASan + UBSan + LeakSanitizer),
  `./build.sh mvs-paths-linux-asan` (simulated-MVS build under ASan + UBSan +
  LSan), `./build.sh zos-lint` (compiles `src/sys_zos.c` and all `src/*.c` with
  `-DZASH_LINT_MVS`), `sh ci/check-platform.sh ./zash`, `clang-format`, and
  `clang-tidy`.
- **z/OS:** Native `ibm-clang -m64` build, `./build.sh check` (including
  `tests/zos/`), and Language Environment heap checking
  (`HEAPCHK`, then `HEAPZONES`, via `./build.sh zos-heapcheck`).
- **Fuzzing:** 21 `libFuzzer` targets under ASan + UBSan (plus LSan in CI)
  for parsers, expansion, arithmetic, patterns, builtins, interactive
  input, history, jobs and the MVS name decoders (`fuzz/`, `./build.sh fuzz`),
  smoke-run in CI. Before a release, every parser of untrusted input that
  changed has been fuzzed or reviewed ([STANDARDS.md](STANDARDS.md) 4.3).
- **Proofs:** `./build.sh prove` runs 75 proofs with ESBMC and Bitwuzla
  (`formal/run.py`), proving small functions free of undefined behaviour
  for every input up to a size, before every release (4.4).
