# z/OS UNIX BPX4 Callable Services & `clone` Opportunities for zash

**Date:** 2026-12-24
**Scope:** Evaluation of `clone` (`BPX1CLN`, `BPX4CLN`) and systematic audit of
all 243 z/OS UNIX callable services in IBM *z/OS 3.2 UNIX System Services
Programming: Assembler Callable Services Reference* (`SA23-2281` /
`bpxb100_v3r2`) against the z/OS Language Environment (LE) C/C++ runtime
library (`bpxbd00_v3r2` and live `/usr/include` headers + `SYS1.CSSLIB` on
z/OS 3.1).

All findings below apply to problem-state, non-APF, 64-bit ASCII (`-m64
-fzos-le-char-mode=ascii`) execution on z/OS 3.1+ (IBM z15+).

---

## 1. Executive Summary & Verdict on `clone` (`BPX4CLN`)

**Verdict on `BPX4CLN` (`clone`) for zash:** **Do not use `BPX4CLN` to
replace `spawn()` or speed up subshells.**

1. **`BPX4CLN` is `fork()` + container namespace flags, not Linux `vfork()` /
   `CLONE_VM`.** It supports only `0`, `CLONE_NEWPID`, `CLONE_NEWIPC`, and
   `CLONE_PARENT`. It does **not** support `CLONE_VM`, `CLONE_VFORK`,
   `CLONE_FILES`, `CLONE_FS`, `CLONE_SIGHAND`, or `CLONE_THREAD`. Every call
   performs the exact same full key-8 + IARV64 above-the-bar address-space copy
   as `BPX4FRK` (`fork()`).
2. **Namespace flags require privilege.** While `BPX4CLN` is callable in
   problem state (PSW key 8, `TCBPKF=8`), any `CLONE_NEW*` flag fails with
   `EPERM` (`JrNotAuthNameSp`) unless the caller is UID 0 or has at least
   `READ` access to `CONTAINERS` in the `UNIXPRIV` class.
3. **Where it could matter later:** Only if zash ever adds an optional,
   container-oriented isolation builtin (analogous to Linux `unshare`/`nsenter`,
   paired with `BPX4UNS` and `BPX4SNS`) for users authorized to
   `UNIXPRIV/CONTAINERS`.

**Real opportunities found in the full audit:** Several non-authorized `BPX4*`
callable services (and under-used LE C extensions) expose capabilities that
zash does not yet use or that LE's C headers omit completely:

- **Top immediate wins via LE C (no EBCDIC glue needed):**
  - Upgrade `sys_spawn()` from `spawn()` (`struct inheritance`) to
    `__spawn2()` (`struct __inheritance`) for atomic `SPAWN_SETCWD`,
    `SPAWN_SETUMASK`, `SPAWN_SETJOBNAME`, `SPAWN_MUSTBELOCAL`, and per-child
    `SPAWN_SETMEMLIMIT` / `SPAWN_SETREGIONSZ` / `SPAWN_SETTIMELIMIT`.
  - `__readdir2_64()` (`BPX4RD2`) for batched `dirent` + `stat` in globbing
    and tab completion (eliminating per-entry `lstat()` syscalls).
  - `__sigactionset()` (`BPX4SA2`) to install or reset up to 64 signal
    dispositions in a single syscall on startup, `trap`, and subshell reset.
  - `wait4()` / `waitid()` (`BPX4WTE`) for single-syscall child status +
    `rusage` + `WNOWAIT`, and `getrandom()` (`BPX4GRD`) for `$RANDOM` and
    temp-file names without opening `/dev/urandom`.
- **Top opportunities available ONLY via direct `BPX4*` (missing from LE C
  headers):**
  - `BPX4FCT` `F_DUPFD3` (`EQU 17`, `Fdup3CloExec = 0x1000`): atomic
    `dup2()` + `FD_CLOEXEC`, absent from `/usr/include/fcntl.h` (directly
    resolving the two-syscall workaround noted in `src/sys_zos.c:1909`).
  - `BPX4SPN` `BPXYINHE` 32-bit `INHEFLAGS` + `INHESETDEBUGENV` (`0x08`)
    omitted from `<spawn.h>`'s 16-bit `short flags`.
  - `BPX4RDX` (`read_extlink`), `BPX4GTH`
    (`__getthent`, 64-bit native process/thread/FD inspection), `BPX4RMG`
    (`resource`, kernel-wide OMVS metrics), `BPX4PIO` (`w_pioctl`), `BPX4PCT`
    (`pfsctl`), `BPX4SEL` (`selectex` with MVS ECB wait), and `BPX4DEL`
    (`deletehfs`). (`BPX4CRA` `__chattrat()` is exposed directly in z/OS 3.1
    `<sys/stat.h>` under `_OPEN_SYS_FILE_EXT=1`.)
  - *Note on `BPX4EXM` (`execmvs`) / `BPX4ATM` (`attach_execmvs`):* Although
    callable in problem state, direct MVS load-module execution is
    intentionally left to IBM ZOAU (`mvscmd`) so `zash` remains complementary
    to ZOAU rather than competitive.

---

## 2. Deep Dive: `clone` (`BPX1CLN`, `BPX4CLN`)

### 2.1 Availability and Requirements

- Introduced via APAR **OA61972** (z/OS 2.5+ and built into z/OS 3.1/3.2).
  Verified present in `SYS1.CSSLIB(BPX4CLN)` on z/OS 3.1 (`OS/390 29.00`).
- **Authorization:** Supervisor or problem state, **PSW key 8 and `TCBPKF=8`
  only** (any other key is rejected with `EAGAIN` / `JRNotKey8`).
- **Namespace privilege:** Specifying any `CLONE_NEW*` flag requires UID 0 or
  `READ` access to `CONTAINERS` in the `UNIXPRIV` class (`EPERM` /
  `JrNotAuthNameSp` otherwise).
- **AMODE:** `BPX1CLN` (31-bit) and `BPX4CLN` (64-bit, doubleword parameter
  addresses).

### 2.2 Control Block (`BPXYCLNP`) and Supported Flags

`BPX4CLN` takes `(CLNP_length, CLNP, Process_ID, Return_code, Reason_code)`
where `CLNP` is a 32-byte structure (`BPXYCLNP`, `bpxb100_v3r2` p. 1062):

| Offset | Field | Size | Value / Meaning |
| --- | --- | --- | --- |
| `+00` | `CLNP_ID` | `CL4` | Must be EBCDIC `'CLNP'` (`CLNP#ID`) |
| `+04` | `CLNP_LEN` | `H` | `32` (`CLNP#LEN`) |
| `+06` | `CLNP_VER` | `H` | `1` (`CLNP#VER`) |
| `+08` | `CLNP_FLAGS` | `BL4` | Bitmask of `CLONE_*` flags |
| `+0C` | `CLNP_EXIT_SIGNAL` | `F` | **Must be `SIGCHLD`** (any other value returns `EINVAL` / `JRUnsupportedSignal`) |
| `+10` | Reserved | `CL16` | Must be zero |

Flags documented for `BPX4CLN` (`bpxb100_v3r2` pp. 114-115, 1062):

| Flag | Hex Value | Behavior & Restrictions |
| --- | --- | --- |
| `0` | `0x00000000` | Identical to `fork()` (`BPX4FRK`). |
| `CLONE_NEWPID` | `0x20000000` | Creates child as PID 1 in a new PID namespace (max nesting depth: 4 below root; max processes in namespace: `MAXPROCSYS / 2`). Mutually exclusive with `CLONE_PARENT`. |
| `CLONE_NEWIPC` | `0x08000000` | Creates child in a new SysV IPC namespace. |
| `CLONE_PARENT` | `0x00008000` | Child's parent is the caller's parent (`SIGCHLD` goes to caller's parent). Mutually exclusive with `CLONE_NEWPID`; rejected (`EINVAL`) if called from init or a namespace init. |

**Manual vs `<sched.h>` discrepancy worth noting:** In `bpxb100_v3r2`, the
`BPX4CLN` assembler example on p. 1322 passes `CLONE_NEWNS`, and z/OS 3.1
`/usr/include/sched.h` defines `CLONE_NEWUTS` (`0x04000000`) and `CLONE_NEWNS`
(`0x00020000`) alongside `CLONE_NEWPID`, `CLONE_NEWIPC`, and `CLONE_PARENT`.
However, `BPX4CLN`'s parameter table (pp. 114-115) and `BPXYCLNP` macro
(p. 1062) only list `CLONE_NEWPID`, `CLONE_NEWIPC`, and `CLONE_PARENT`, while
`CLONE_NEWUTS` and `CLONE_NEWNS` are documented on `unshare` (`BPX4UNS`) and
`setns` (`BPX4SNS`). Any future code targeting mount or UTS namespaces should
verify empirically on a live z/OS 3.1 system or use `unshare()`/`setns()`.

### 2.3 `BPX4CLN` vs LE `<sched.h>` `clone()`

On z/OS 3.1+ under `_XPLATFORM_SOURCE` and `_LP64`, `<sched.h>` exposes:

```c
int clone(int (*fn)(void *), void *stack, int flags, void *arg, ...);
```

- **LE `clone()`** mirrors glibc's callback + caller-allocated stack signature
  (forcing the caller to allocate and manage a child stack).
- **`BPX4CLN`** returns twice like `fork()` (`Process_ID = child_pid` in the
  parent, `0` in the child, `-1` on error), requiring no separate child stack.

### 2.4 Why `zash` Should Not Use `BPX4CLN` for Process Creation

`zash`'s core z/OS performance design replaces `fork()` + `exec()` with
`spawn()` (`_BPX_SHAREAS=YES` local spawn), avoiding address-space creation and
storage copy. `BPX4CLN` inherits all of `fork()`'s costs and limitations:

- Copies subpools 0-127, 129-132, 251-252 (key 8) plus all IARV64
  above-the-bar storage belonging to the cloning thread/process.
- Does **not** propagate TIOT / MVS data-set allocations (except propagated
  `STEPLIB`/`TASKLIB`/`JOBLIB`), open DCBs, linkage stacks, access lists, or
  `IARVSERV` captured pages.
- Does **not** offer `CLONE_VM` or `CLONE_VFORK`, so it cannot accelerate
  command substitution, pipelines, or external command execution.
- `CLONE_PARENT` breaks shell job control (`$!`, `wait`, process groups).
- Namespace creation (`CLONE_NEWPID`/`CLONE_NEWIPC`) is subject to a static
  system-wide namespace limit (`MAXPROCSYS / 2`) and requires UID 0 or
  `UNIXPRIV/CONTAINERS`.

---

## 3. Calling `BPX4*` Directly from 64-bit C

Unlike `IGGCSI00` and `BPXWDY2` (which are AMODE 31 and require the HLASM
switching stub in `src/zos_os31.s`), every `BPX4*` callable service is **native
AMODE 64** with standard 64-bit OS linkage:

- **Entry resolution:** Link against `SYS1.CSSLIB` stubs (`BPX4xxx`) or look up
  the callable service vector from `CVT -> CSRTABLE` using the service numbers
  in `bpxb100_v3r2` Appendix L (no AMODE switch, no below-the-bar copy).
- **Important caveats when bypassing LE C wrappers:**
  1. **Character set (ASCII vs EBCDIC):** In a `-fzos-le-char-mode=ascii`
     build, LE's bimodal wrappers (`__*_a`) automatically convert pathnames,
     `argv`, `envp`, and string fields between ISO8859-1 and IBM-1047. Calling
     `BPX4*` directly hands raw bytes to the OMVS kernel, which expects
     **IBM-1047 EBCDIC** for paths, program names, and control-block
     eyecatchers (`'CLNP'`, `'INHE'`, etc.).
  2. **LE runtime state coherence:** Bypassing LE for signals (`BPX4SIA`,
     `BPX4SA2`, `BPX4DSD`), threads (`BPX4CTW`, `BPX4PTQ`), or process exit can
     desynchronize LE's internal signal handlers, `errno`, or thread control
     blocks. Prefer LE C wrappers whenever LE exposes the needed flags, and
     reserve direct `BPX4*` calls for options or services LE genuinely omits.

---

## 4. Audit of Non-Authorized `BPX4*` Callable Services & Gaps vs LE C

Of the 243 callable services in `bpxb100_v3r2`, the large majority run in
problem state (Table 1 standard requirements). Below are all non-authorized
services where `BPX4*` either has **no LE C wrapper** or exposes **options /
capabilities that LE's C library omits or that `zash` does not yet leverage**.

### 4.1 Tier 1: High-Value Opportunities for `zash`

| Service (`BPX4*`) | LE C Status on z/OS 3.1 | Extra Options / Capabilities | Concrete Opportunity for `zash` |
| --- | --- | --- | --- |
| `spawn` (`BPX4SPN`, `BPXYINHE`) | `spawn()` (`struct inheritance`) and `__spawn2()` (`struct __inheritance`) in `<spawn.h>` | `zash` currently calls plain `spawn()`. `__spawn2()` adds `SPAWN_SETCWD`, `SPAWN_SETUMASK`, `SPAWN_SETJOBNAME`, `SPAWN_MUSTBELOCAL`, `SPAWN_SETMEMLIMIT`, `SPAWN_SETREGIONSZ`, `SPAWN_SETTIMELIMIT`, `SPAWN_SETACCTDATA`. Direct `BPX4SPN` further exposes 32-bit `INHEFLAGS` + `INHESETDEBUGENV` (`0x08`), which `<spawn.h>`'s 16-bit `short flags` omits. | Upgrade `sys_spawn()` to `__spawn2()`: execute `(cd dir && cmd)` and `(umask 077 && cmd)` without `fork()`, set jobnames via `SPAWN_SETJOBNAME` without mutating `envp`, enforce local spawn with `SPAWN_MUSTBELOCAL`, and support per-command MVS resource limits. |
| `fcntl` (`BPX4FCT`, `BPXYFCTL`) | `fcntl()` in `<fcntl.h>` | **`F_DUPFD3` (`EQU 17`) with `Fdup3CloExec` (`0x1000`) is NOT in `<fcntl.h>`** -- atomic `dup2` + `FD_CLOEXEC`. Also has `F_CLOSFD` (close FD range `[lo..hi]` in 1 syscall), `FCTLCLOFORK` (`FD_CLOFORK`), and `F_CONTROL_CVT` (`SETCVTALL`, `SETCVTAUTOALL`). | Eliminate the two-`fcntl()` `F_DUPFD` + `F_SETFD` sequence noted in `src/sys_zos.c:1909` via `BPX4FCT` `F_DUPFD3` (or test `fcntl(fd, 17, &dup3)`), and use `F_CLOSFD` for bulk FD cleanup instead of per-FD `close()` loops. |
| `readdir2` (`BPX4RD2`) | `__readdir2()` / `__readdir2_64()` in `<dirent.h>` | Returns directory entries **and** full `stat` (`BPXYATTR`) in batched kernel buffers in a single syscall. Direct `BPX4RD2` lets the caller size the batch buffer directly. | Eliminate per-entry `lstat()` syscalls in globbing (`*.c`, `**/*`) and interactive tab completion (`src/pattern.c`, `src/complete.c`), where `zash` currently calls `readdir()` + `stat()`/`lstat()`. |
| `__sigactionset` (`BPX4SA2`, `BPXYSSET`) | `__sigactionset()` in `<signal.h>` | Examines or modifies up to 64 signal actions in **one** syscall using `ConsolMask` bitmasks, `UserData`, and `SsetOption_flags` (`SSET_IGINVAL`). | Replace multi-signal `sigaction()` loops during shell startup, `trap` reset, and subshell signal restoration with a single batched call. |
| `wait-extension` (`BPX4WTE`) | `wait4()` / `waitid()` in `<sys/wait.h>` under `_XPLATFORM_SOURCE` | Dispatches `#wait3`, `#wait4`, `#waitid` (`P_PID`, `P_PGID`, `P_ALL`, `WEXITED`, `WSTOPPED`, `WCONTINUED`, `WNOWAIT`) and returns child `rusage` in the same wait syscall. | Use `wait4()` for exact per-command CPU/resource accounting (`time` builtin) without a separate `getrusage()` race, and `WNOWAIT` if non-destructive status peeks are ever needed. |
| `execmvs` (`BPX4EXM`), `attach_execmvs` (`BPX4ATM`), `attach_exec` (`BPX4ATX`) | **No LE C wrappers** | Run (`execmvs`) or attach as a subtask (`attach_execmvs`) an MVS load module (1-8 char uppercase member in `STEPLIB`/`LNKLST`/`LPA`) with an MVS `PARM` string directly from problem state. | **Out of scope for `zash` (ZOAU boundary):** direct MVS load-module execution is intentionally left to IBM ZOAU (`mvscmd`) so `zash` complements ZOAU rather than competing with it. |
| `openat`/`openat2` (`BPX4OAT`) & `open` (`BPX4OPN`, `BPXYOPNF`) | `openat()` / `openat2()` in `<fcntl.h>` under `_XPLATFORM_SOURCE` | `openat2()` supports `RESOLVE_BENEATH`, `RESOLVE_IN_ROOT`, `RESOLVE_NO_SYMLINKS`, `RESOLVE_NO_XDEV`, `RESOLVE_CACHED`. Direct `BPX4OPN` (`BPXYOPNF`) additionally defines **`OPNFEXEC`** (`O_FLAGS2 X'80'`, execute-only open) and **`O_NOLARGEFILE`**, absent from `<fcntl.h>`. | Safer directory-relative opens and symlink-restricted path traversal for `cd -P`, dot-scripts, and security-hardened redirections; `OPNFEXEC` can check execute-only files without read permission. |
| `pipe2` (`BPX4PI2`) | `pipe2()` in `<unistd.h>` under `_XPLATFORM_SOURCE` | Supports `O_CLOEXEC` (already used in `src/sys_zos.c:1918`), `O_NONBLOCK`, and **`O_DIRECT`** (packet-mode pipes, `BPXYOPNF`). | Already leveraged for `O_CLOEXEC`; `O_DIRECT` is available if message-framed internal IPC is ever needed. |

### 4.2 Tier 2: Specialized & Future-Builtin Non-Authorized Services

| Service (`BPX4*`) | LE C Status | What It Adds & Potential zash Use |
| --- | --- | --- |
| `chattrat` (`BPX4CRA`) | `__chattrat()` / `__chattrat64()` in `<sys/stat.h>` under `_OPEN_SYS_FILE_EXT=1` (ASCII bimodal) | Directory-FD-relative attribute and file-tag (`AttFileTag`, `AttGenValue`, 64-bit timestamps) modification without TOCTOU path races; works with `O_PATH | O_DIRECTORY` `dirfd` and `AT_SYMLINK_NOFOLLOW`. |
| `read_extlink` (`BPX4RDX`) & `extlink_np` (`BPX4EXT`) | **`BPX4RDX` has no LE C wrapper** (`extlink_np` is in `<unistd.h>`) | Read/create z/OS external symbolic links pointing to MVS data sets or PDS members; useful for `test -L`, `readlink`, and completion awareness. |
| `__getthent` (`BPX4GTH`) | **No LE C wrapper** (`w_getpsent` / `BPX1GPS` is 31-bit only) | Native 64-bit process, thread, open-FD, wait-reason, and active-syscall inspection (by PID, ASID, or UID, subject to SAF). Far richer than `w_getpsent()` and avoids 31-bit thunks. |
| `resource` (`BPX4RMG`) | **No LE C wrapper** | Kernel-wide OMVS resource measurement (active processes, UIDs, files, IPC, sockets, mmap). Useful for a `sysinfo` / prompt metric or companion tools like `ztop`. |
| `w_pioctl` (`BPX4PIO`) & `pfsctl` (`BPX4PCT`) | **No LE C wrappers** | Path-based ioctls (`w_pioctl`) and physical filesystem control (`pfsctl`, e.g., zFS aggregate/file queries) without opening the target file. |
| `selectex` (`BPX4SEL`) & `mvspause`/`mvspauseinit` (`BPX4MP`/`BPX4MPI`) | **No LE C wrapper for ECB wait** (LE `select()` lacks the MVS ECB list parameter) | Wait simultaneously on POSIX file descriptors and an MVS ECB list (or combine POSIX signals with MVS `PAUSE`/`RELEASE`). Useful if `zash` ever integrates asynchronous MVS services (e.g., ENF, WTOR, async I/O) into the interactive prompt loop. |
| `loadhfs` (`BPX4LOD`), `loadhfs extended` (`BPX4LDX`), `deletehfs` (`BPX4DEL`) | **`BPX4DEL` has no LE C wrapper** | Load/unload USS executables directly into process storage by path (problem state unless `Lod_Directed` common-storage load is requested). Potential foundation for dynamically loadable shell builtins. |
| `prctl` (`BPX4PRC`) | `<sys/prctl.h>` under `_XPLATFORM_SOURCE` | `PR_SET_PDEATHSIG` (auto-signal child when shell exits), `PR_SET_CHILD_SUBREAPER`, `PR_SET_NO_NEW_PRIVS`, `PR_SET_NAME` (visible in `ps`/SDSF), `PR_GET/SET_DUMPABLE`. |
| `prlimit` (`BPX4PRL`) | `<sys/resource.h>` under `_XPLATFORM_SOURCE` | Atomically query/set another PID's limits and `RLIMIT_MEMLIMIT` (above-the-bar storage) in one syscall; enhances `ulimit`. |
| `getrandom` (`BPX4GRD`) | `<sys/random.h>` under `_XPLATFORM_SOURCE` | Direct kernel CSPRNG entropy without opening `/dev/urandom` (zero FD cost for `$RANDOM` seeding and unique temp-file creation). |
| `inotify_*` (`BPX4INI`, `BPX4IAW`, `BPX4IRW`), `epoll_*` (`BPX4EPC`, `BPX4EPL`, `BPX4EPW`), `eventfd` (`BPX4EFD`), `accept4` (`BPX4AC4`) | `<sys/inotify.h>`, `<sys/epoll.h>`, `<sys/eventfd.h>` under `_XPLATFORM_SOURCE` (APAR OA61972) | Event-driven file watching (`MAILCHECK` / config reload via `inotify` instead of periodic `stat()` polling) and scalable I/O multiplexing. |
| `tcgetcp` / `tcsetcp` / `tcsettables` (`BPX4TGC`, `BPX4TSC`, `BPX4TST`) | `<termios.h>` (`__tcgetcp` etc.) | Query or set terminal EBCDIC/ASCII codepage conversion tables directly (useful for `zash` terminal diagnostics and `stty`-like codepage inspection). |
| `unshare` (`BPX4UNS`) & `setns` (`BPX4SNS`) | `<sched.h>` under `_XPLATFORM_SOURCE` | Disassociate/reassociate PID, IPC, UTS, and mount namespaces (`CLONE_NEWPID`, `CLONE_NEWIPC`, `CLONE_NEWUTS`, `CLONE_NEWNS`). Problem state, but requires UID 0 or `UNIXPRIV/CONTAINERS`. |
| `sw_sigdlv` (`BPX4DSD`), `cond_timed_wait` (`BPX4CTW`), `set_dub_default` (`BPX4SDD`), `pthread_quiesce` (`BPX4PTQ`) | Mostly no LE C wrappers | Low-level signal delivery, kernel event waits, dubbing defaults, and thread quiesce. **Not recommended for direct use in LE C** unless strictly isolated, as they can conflict with LE's own runtime management. |

### 4.3 Tier 3: Authorized-Only Services (Out of Scope)

Services requiring APF authorization, supervisor state, PSW key 0-7, UID 0, or
special `FACILITY`/`UNIXPRIV` profiles -- including `mount`/`umount`, `chroot`,
`pivot_root`, `quiesce`/`unquiesce`, `smf_record` (`BPX4SMF`), `__wlm`
(`BPX4WLM`), `__authenticate` (`BPX4AUT`), `__passwd` (`BPX4PWD`),
`auth_check_resource_np` (`BPX4ACK`), `srx_np` (`BPX4SRX`), and `BPX4LDX` with
`Lod_Directed` -- fall outside zash's non-APF problem-state design contract.

---

## 5. Prioritized Implementation Roadmap for `zash`

Direct MVS load-module execution (`BPX4EXM` / `BPX4ATM`) is intentionally
omitted from this roadmap and left to IBM ZOAU (`mvscmd`).

| Priority | Opportunity | Interface | Effort | Expected Benefit |
| --- | --- | --- | --- | --- |
| 1 | **Done:** Switch `sys_spawn()` from `spawn()` to `__spawn2()` (`SPAWN_SETCWD`, `SPAWN_SETUMASK`, `SPAWN_SETJOBNAME`) | LE C (`<spawn.h>`) | Low | Implemented: forkless `(cd ... && cmd)` / `(umask ... && cmd)` (1.61 ms -> 0.41 ms with `_BPX_SHAREAS=YES` on z/OS 3.1, verified as unprivileged UID 435 `ZASHTST`) and clean `SPAWN_SETJOBNAME` without `envp` mutation (`SPAWN_MUSTBELOCAL` intentionally not forced on `set -o shareas`) |
| 2 | **Done:** Use `__opendir2(32K)` + `__readdir2()` (`BPX4RD2`) in globbing and tab completion | LE C (`<dirent.h>`) | Medium | Implemented via `sys_dir_open()`/`sys_dir_next()` (13.1x faster on `/bin` on z/OS 3.1: 2.22 ms -> 0.17 ms; name-only globs keep `opendir()`/`readdir()` at 0.05 ms) |
| 3 | **Done:** Bulk FD-range close via `BPX4FCT` `F_CLOSFD` (`sys_close_range()`) + `F_DUPFD3` audit | LE C (`<fcntl.h>`) | Low | Implemented `F_CLOSFD` (and Linux `close_range()`) in `spawn_dsn_writer()` (246 syscalls -> 1-2 syscalls, no 256 cap); verified on z/OS 3.1 that `F_DUPFD3` (`17`, `dup3()`) is exact-target `dup2+O_CLOEXEC` (not `F_DUPFD_CLOEXEC`), so `sys_dupfd()` keeps `F_DUPFD` + `F_SETFD` |
| 4 | **Done:** Batch signal setup/reset via `__sigactionset()` (`BPX4SA2`) | LE C (`<signal.h>`) | Low | Implemented via `sys_sigaction_set()` with `__SSET_IGINVALID` in `trap.c` (`1.06 us` vs `1.80 us` for 6-signal reset on z/OS 3.1, 1.70x faster; `os31_call_guarded` kept on `sigaction` since `oldct=64` query measured 0.99x) |
| 5 | **Done:** Use `getrandom()` (`BPX4GRD`) for `$RANDOM`/tempfiles and `wait4()` (`BPX4WTE`) / race-free `time` | LE C (`_XPLATFORM_SOURCE`) | Low | Implemented `sys_random_bytes()` (`1.01 us` vs `10.65 us` for `/dev/urandom` on z/OS 3.1, 10.5x faster, zero FDs) in `$RANDOM` and `sh_tmpfile()`; `time` uses `wait4()` on Linux and keeps `getrusage(RUSAGE_CHILDREN)` minus unrelated `jobs_reap()` reaps on z/OS after live z/OS 3.1 testing proved `BPX4WTE` truncates to 10 ms ticks and omits grandchildren |
| 6 | **Done:** Race-free directory-relative opens (`openat2` `RESOLVE_*`) and dirfd-relative tags (`BPX4CRA` `__chattrat`) | LE C (`<fcntl.h>`, `<sys/stat.h>`) | Low | Implemented `sys_open_dir()` (`O_PATH \| O_DIRECTORY`), `sys_openat_safe()` (`openat2` `RESOLVE_BENEATH \| RESOLVE_NO_SYMLINKS` in `sh_tmpfile()`), `sys_open_nofollow()` (`openat2` `O_NOFOLLOW` in `hist_open()`), and dirfd-pinned `fstatat()` + `__chattrat()` in `sys_tag_set()`/`sys_fifo_tag()` (verified on z/OS 3.1 including mode `0311` dirs and mode `0000` files) |
| 7 | **Done:** MVS system symbol substitution (`ASASYMBF`) and CPC/LPAR info (`CSRSI`) | Problem-state MVS services (`ZASHOS31`) | Medium | Implemented `sys_mvs_sym_subst()` (`ASASYMBF` via `sysinfo -S`) and `sys_csrsi()` + `mvs_csrsi_decode()` (`CSRSI` `SIV1V2` via `sysinfo -c`, with ESBMC proof and libFuzzer target), widening `ZASHOS31` to 8 parameter words |
| 8 | **Done:** `prlimit` (`RLIMIT_MEMLIMIT`), `BPX4RDX` (`read_extlink`), and `prctl` (`PR_SET_NAME`/`PDEATHSIG`/`SUBREAPER`) | LE C + direct `BPX4RDX` + `prctl.so` | Low | Implemented `sys_prlimit()` in `ulimit`, `sys_read_extlink()` (`BPX4RDX`) in `path_search`/`is_exec_file`/`type`/`whence`/`complete`, and `prctl` as a loadable `prctl.so` plugin |
| 9 | **Partial (`BPX4RMG`, `BPX4GTH`, `BPX4PIO`, `BPX4PCT`, `BPX4SEL` Done):** 64-bit diagnostics & `inotify` (`BPX4INI`) | Direct `BPX4*` + `libzsys` + LE `_XPLATFORM_SOURCE` | Medium | Implemented `BPX4RMG` (`sysinfo -r`, `mvs_rmon_decode`) and `BPX4GTH` (`sysinfo -P`, `mvs_pgth_decode`) via `ZASHBPX4` with ESBMC proofs and libFuzzer targets; `BPX4PIO` (`w_pioctl`), `BPX4PCT` (`pfsctl`), and `BPX4SEL` (`selectex` with 31-bit MVS ECBs) implemented in `libzsys` v0.7.0; `inotify` remains |
| 10 | **Done:** Dynamically loadable `.so` shell builtins (`builtin -f/-d/-l`, `dlopen`/`BPX4LOD`) and optional `libzsys` (`zsys.so`) integration | `include/zash_builtin.h`, `src/dynbuiltin.c`, `plugins/prctl.c`, `plugins/zsys.c` | High | Problem-state dynamic loading of `.so` builtins on Linux and z/OS 3.1 (64-bit ASCII XPLINK), shipping `prctl.so` and optional `zsys.so` backed by standalone `libzsys.so` |
| 11 | `BPX4CLN` / `BPX4UNS` / `BPX4SNS` container-namespace builtin | LE `<sched.h>` or `BPX4CLN` | Medium | Optional future feature for `UNIXPRIV/CONTAINERS` users only; not a `spawn()` replacement |
