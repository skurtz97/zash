# Security Policy

## Reporting a Vulnerability

Please report security issues privately rather than opening a public issue
(see also [CONTRIBUTING.md](CONTRIBUTING.md)). Use GitHub's private
vulnerability reporting on the repository ("Security" -> "Report a
vulnerability"), or contact the maintainer privately with:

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
  On startup, `sys_setid()` detects `getuid() != geteuid()` or
  `getgid() != getegid()`. When running set-id, zash ignores `ENV` and
  profile files, and drops Linux capabilities (`sys_drop_caps()`).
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
  `src/edit_builtin.c`, `src/sys_zos.c`):** Heredocs, `fc`, vi-mode `v`,
  and MVS staging files use `mkstemp()` (mode `0600`), respect `$TMPDIR`,
  and shell-quote temporary paths with `out_quote()` before invoking an
  editor. Vi-mode `v` (`edit_read_tmp()`) reopens the edited file with
  `O_NOFOLLOW | O_NONBLOCK`, verifies regular-file ownership via `fstat()`,
  and caps the read buffer at 1 MiB.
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
- **Extglob backtracking protection (`src/pattern.c`):** Extended pattern
  matching switches to a bounded memo table (`memo_after = 4096`,
  `memo_most = 1 << 20`) to prevent exponential backtracking DoS.
- **Forkless command substitution cleanup (`src/exec.c`):**
  `forkless_need_fork()` closes both pipe descriptors if `fork()` fails
  before raising an error.

### z/OS-Specific Security Boundaries
- **AMODE 64 / AMODE 31 thunk (`src/zos_os31.S`):** `ZASHOS31` validates
  that the caller-supplied control block is non-null and strictly below
  2 GB before `SAM31`, zeroes the 31-bit save-area back/forward chains for
  safe LE/IPCS unwinding, and clears high-half register residue with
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
  `fc` and vi-mode `v` evaluate the editor variable as a shell command so
  multi-word editors (such as `EDITOR="emacs -nw"`) work. Treat those
  environment variables as trusted shell code.
- **Shell scripts and `ENV`:** As with any POSIX shell, executing untrusted
  scripts or sourcing untrusted `ENV`/profile files executes arbitrary
  commands with the caller's privileges.
- **Compiled `.zashc` files:** zash runs any script file that starts with
  the `.zashc` magic, so a `.zashc` file is a script and needs the same
  trust. The decoder does not rely on that: it checks every length,
  offset and nesting depth, and rejects any tree the parser could not
  have produced, so a corrupt file fails with "invalid .zashc file"
  instead of reaching the executor.

## Verification

- **Linux:** `make check`, `make asan` (ASan + UBSan + LeakSanitizer),
  `make zos-lint` (compiles `src/sys_zos.c` and all `src/*.c` with
  `-DZASH_LINT_MVS`), `clang-format`, and `clang-tidy`.
- **z/OS:** Native `ibm-clang -m64` build, `make check` (including
  `tests/zos/`), and Language Environment heap checking (`RPTOPTS(ON)
  HEAPCHK(ON)` via `make zos-heapcheck`).
- **Fuzzing:** `libFuzzer` targets for `parser.c`, `expand.c`, `arith.c`,
  `pattern.c`, `printf.c`, `mvsfmt.c` and the `.zashc` decoder
  (`bytecode.c`) run under ASan and UBSan in CI (`make fuzz`, five seconds
  each). Long-running fuzzing is planned (see
  [DESIGN.md](DESIGN.md#roadmap)).
