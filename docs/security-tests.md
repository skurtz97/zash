# Security tests

What the tests that guard zash's security cover, written down on
2026-12-12 while describing them for zash.abendless.com/security/.
`SECURITY.md` is the policy; this is the inventory, and the gaps.

## What runs

| What | Where | When |
| --- | --- | --- |
| Behavioural and POSIX tests | `lua build.lua check` | every push and pull request |
| The same under ASan, UBSan and LeakSanitizer | `lua build.lua asan` | every push and pull request |
| Valgrind memcheck | `lua build.lua valgrind` | by hand |
| clang-tidy as a hard gate | `lua build.lua tidy` | every push and pull request |
| 59 ESBMC proofs with Bitwuzla (`formal/run.sh`) | `lua build.lua prove` | every release |
| 21 libFuzzer targets under ASan and UBSan, plus LSan in CI | `lua build.lua fuzz` (`FUZZTIME=3` in CI, 60 s each by hand) | every push and pull request |
| Resource exhaustion and isolation | `tests/zash/security.sh` | with `lua build.lua check` |
| Data never becomes code | `tests/zash/data-as-code.sh` | with `lua build.lua check` |
| Permissions and data as data | `tests/zos/security.sh` | `lua build.lua check` |
| RACF: data sets, UNIX files, set-ID | `racf-datasets`, `racf-unix`, `racf-setid` in `lua build.lua check`, as ZASHTST | on z/OS when the surrogate is available |
| LE heap checks, HEAPCHK then HEAPZONES | `lua build.lua zos-heapcheck` | by hand on z/OS |
| LE leak report | `lua build.lua zos-leakcheck` | by hand on z/OS |
| Seeded fuzz of the z/OS-only paths | `tests/zos/fuzz.sh` | by hand on z/OS |

A push to `main` that changes only documentation (`*.md`, `docs/`, `man/`)
runs none of the checks marked every push; pull requests always do.

The fuzz targets are `mvsfmt`, `pattern`, `parser`, `arith`, `printf`,
`expand`, `zashfmt`, `zashcheck`, `test`, `cond`, `interact`, `complete`,
`edit`, `builtins`, `history`, `read`, `trap`, `exec`, `opts`, `jobs` and
`redir`. The CI step is "Smoke-fuzz every libFuzzer target (ASan + UBSan
+ LSan)".

## What #129 removed, and #142 restored

#129 (2026-12-11) rewrote `tests/zash/security.sh` around resource
exhaustion: huge `printf` widths, extended-glob backtracking, arithmetic
and function recursion, a hostile `TMPDIR`, `set -C`, and isolation of
a forkless `$(function)`. The file it replaced checked that data never
becomes code, and at first none of that moved anywhere else in `tests/`.
At that point, gone:

1. Exported functions in every form bash has used, and the Shellshock
   trailing command.
2. `a[$(cmd)]` and other text in places that take a number: zash has
   no arrays, and every such place must reject the text.
3. The same text arriving through the environment.
4. About 18 inherited variables (`PS1`, `ENV`, ...) holding `$(...)`,
   which a non-interactive shell must not expand.
5. An inherited `IFS`, which start-up resets.
6. `%n` in a `printf` format, which the builtin refuses.
7. `set`, `export -p`, `alias` and `trap` output read back by another
   shell: quotes, command substitution, backquotes, newlines and escape
   sequences come back as the same bytes.
8. Descriptors a child must not inherit: the script, a here-document,
   a saved copy of a redirected descriptor, the shell's own pipes.
9. A name without a slash found only on `PATH`: not in the current
   directory when `PATH` is unset, not by `.`, and `command -p` using
   the system path.
10. A new `PATH` forgetting where a name was found.
11. `O_EXCL` refusing a symlink, so `set -C` cannot be made to create a
    file somewhere else.

The old file is `git show 874a554^:tests/zash/security.sh` (and
`security.exp`). Its expected output was reviewed by hand, not taken
from another shell. #142 (2026-12-13) brought all eleven checks back as
`tests/zash/data-as-code.sh`, beside the resource-exhaustion tests. It
runs with `lua build.lua check` on Linux and on z/OS.

## Loose ends

- GitHub private vulnerability reporting is off on `skurtz97/zash`.
  `SECURITY.md` now sends reports through abendless.com/contact with the
  "Security report" topic, as the website does.
- CodeQL is configured but only runs in the zopencommunity
  organisation, so it does not run on this repository.
