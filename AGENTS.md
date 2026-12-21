# zash

Fast, 64-bit ASCII POSIX.1-2024 Almquist and Korn shell written in C23 for z/OS UNIX (with Linux co-development).

- Authoritative specification (read on demand, not inlined, must review before submit PR): @STANDARDS.md
- Build & test (Linux): `make`, `make check`, `make zos-lint`, `make asan`, `make tidy`, `make format`
- Build & test (z/OS host `cbt`): `make zos`, `make zos-check`, `make zos-heapcheck`, `make zos-leakcheck`
- Formal & fuzz: `make prove` (ESBMC; required for a release: `STANDARDS.md` 4.4), `make fuzz` (`FUZZTIME=60`, `FUZZJOBS=N`)
- Makefiles must stay strictly POSIX (`:=`, `?=`, `ifeq`, `$(shell ...)`, and `%.o: %.c` are forbidden).
- Platform separation: z/OS-only code stays in `src/sys_zos.c` or behind `SYS_MVS` / `#ifdef __MVS__`; verify with `ci/check-platform.sh ./zash`.
- Can use Zowe CLI to perform complicated actions on z/OS.
