# zash

Fast, 64-bit ASCII POSIX.1-2024 Almquist and Korn shell written in C23 for z/OS UNIX (with Linux co-development).

## STANDARDS.md is mandatory

@STANDARDS.md is the authoritative engineering standard for this repository and applies to every C and HLASM file under `src/`, `tools/`, and `fuzz/`.

- Read @STANDARDS.md in full before writing or modifying any C or HLASM.
- Every change must comply with it. A standards violation is a blocking defect, not a style preference: fix it before calling the work done.
- Review every C change against the relevant STANDARDS.md sections: C23 language level, enums and typedefs, checked arithmetic, memory safety, Doxygen comments, z/OS character-set/tagging rules, platform separation, and build-system rules.
- The compiler flags are mandatory, including `-std=c23`, `-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wpedantic -Werror`; never silence a warning to get a build through.
- Run the applicable format, tidy, and lint checks before finishing (`make format`, `make tidy`, `make zos-lint`, and the focused build/tests for what you changed).
- If a shortcut conflicts with @STANDARDS.md, @STANDARDS.md wins.

## Workflow

- Build & test (Linux): `make`, `make check`, `make zos-lint`, `make asan`, `make tidy`, `make format`
- Build & test (z/OS host `cbt`): `make zos`, `make zos-check`, `make zos-heapcheck`, `make zos-leakcheck`
- Formal & fuzz: `make prove` (ESBMC; required for a release: `STANDARDS.md` 4.4), `make fuzz` (`FUZZTIME=60`, `FUZZJOBS=N`)
- Makefiles must stay strictly POSIX (`:=`, `?=`, `ifeq`, `$(shell ...)`, and `%.o: %.c` are forbidden).
- Platform separation: z/OS-only code stays in `src/sys_zos.c` or behind `SYS_MVS` / `#ifdef __MVS__`; verify with `ci/check-platform.sh ./zash`.
- Can use Zowe CLI to perform complicated actions on z/OS.
