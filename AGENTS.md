# zash

Fast, 64-bit ASCII POSIX.1-2024 Almquist and Korn shell written in C23 for z/OS UNIX (with Linux co-development).

## STANDARDS.md is mandatory

@STANDARDS.md is the authoritative engineering standard for this repository and applies to every C and HLASM file under `src/`, `tools/`, and `fuzz/`.

- Read @STANDARDS.md in full before writing or modifying any C or HLASM.
- Every change must comply with it. A standards violation is a blocking defect, not a style preference: fix it before calling the work done.
- Review every C change against the relevant STANDARDS.md sections: C23 language level, enums and typedefs, checked arithmetic, memory safety, Doxygen comments, z/OS character-set/tagging rules, platform separation, and build-system rules.
- The compiler flags are mandatory, including `-std=c23`, `-Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wpedantic -Werror`; never silence a warning to get a build through.
- Run the applicable format, tidy, and lint checks before finishing (`sh build.sh format`, `sh build.sh tidy`, `sh build.sh zos-lint`, and the focused build/tests for what you changed).
- If a shortcut conflicts with @STANDARDS.md, @STANDARDS.md wins.

## z/OS documentation

zash builds against two C libraries: glibc on Linux, and the z/OS XL C/C++ runtime (Language Environment) on z/OS. On z/OS it also calls lower-level services directly: BPX callable services, MVS assembler services, and HLASM.

- For anything that is or might be z/OS-specific, search the IBM manuals in `~/docs/mainframe/txt` (plain text, so grep them) before you write code or state a fact. Do not rely on memory or on Linux/glibc behaviour. This covers libc function semantics, errno values, `#define`s and feature macros, file tagging and CCSIDs, `_BPXK_*`/`_TAG_*`/`_CEE_*` environment variables, `__e2a`/`__a2e`-style conversion, spawn/fork/exec, signals, terminals, pipes, BPX services, LE options, Open XL compiler flags, and HLASM.
- Start with these:
  - C runtime: `z-os-3-2-0-c-c-runtime-library-reference-library-functions.txt`, `z-os-xl-c-c-runtime-library-reference-bpxbd00_v3r2.txt`, `z-os-c-c-runtime-library-programming-guide-cbcpg01_v3r2.txt`
  - UNIX System Services: `z-os-unix-system-services-programming-assembler-callable-services-reference-bpxb100_v3r2.txt`, `z-os-unix-system-services-command-reference-bpxa500_v3r2.txt`, `z-os-unix-system-services-planning-bpxb200_v3r2.txt`, `z-os-unix-system-services-messages-and-codes-bpxa800_v3r2.txt`
  - Language Environment: `z-os-language-environment-programming-guide-for-64-bit-virtual-addressing-mode-ceeam00_v3r2.txt`, `z-os-language-environment-programming-reference-ceea300_v3r2.txt`
  - Compiler: `ibm-open-xl-c-c-2-2-for-z-os-compiler-reference-openxlccpp-compiler-reference.txt`
  - Assembler and MVS services: `high-level-assembler-for-z-os-z-vm-z-vse-hlasm-v1r6-language-reference-asmr1024.txt`, `z-os-mvs-programming-assembler-services-*`, `mvs-programming-callable-services-for-high-level-languages-ieac100_v3r2.txt`
- For a feature that must behave the same on both systems, check the z/OS manual as well as the Linux man page, and handle any difference behind `SYS_MVS` / `__MVS__`.
- When a manual and the behaviour on `cbt` disagree, `cbt` is the truth. Record the difference in DESIGN.md.

## Workflow

- Build & test (Linux): `sh build.sh`, `sh build.sh check`, `sh build.sh zos-lint`, `sh build.sh asan`, `sh build.sh tidy`, `sh build.sh format`
- Build & test (z/OS host `cbt`): `sh build.sh`, and the targets `check`, `zos-heapcheck`, `zos-leakcheck`
- Formal & fuzz: `sh build.sh prove` (ESBMC; required for a release: `STANDARDS.md` 4.4), `sh build.sh fuzz` (`FUZZTIME=60`, `FUZZJOBS=N`)
- The build is `build.sh` (strict POSIX `sh`, IBM ksh88 compatible, `shellcheck -s sh` clean) and Ninja: `sh build.sh TARGET NAME=value`. `sh build.sh help` lists the targets; `STANDARDS.md` 7.1 has its rules.
- Platform separation: z/OS-only code stays in `src/sys_zos.c` or behind `SYS_MVS` / `#ifdef __MVS__`; verify with `ci/check-platform.sh ./zash`.
- Can use Zowe CLI to perform complicated actions on z/OS.
- `cbt` has `sudo` (zopen's, no password). Use it for what needs UID 0, such as `sudo /usr/sbin/chmount -w /usr/local` before an install there and `-r` after it, and not for building or testing.
