# Security tests

What the tests that guard zash's security cover, written down on
2026-12-12 while describing them for zash.abendless.com/security/.
`SECURITY.md` is the policy; this is the inventory, and the gaps.

## What runs

| What | Where | When |
| --- | --- | --- |
| Behavioural and POSIX tests | `make check` | every push and pull request |
| The same under ASan, UBSan and LeakSanitizer | `make asan` | every push and pull request |
| Valgrind memcheck | `make valgrind` | by hand |
| clang-tidy as a hard gate | `make tidy` | every push and pull request |
| CBMC bounded model checking of `mvsfmt.c` and `util.c` | `make cbmc` | every push and pull request |
| Six libFuzzer targets under ASan and UBSan | `make fuzz` (`FUZZTIME=5` in CI, 60 s each by hand) | every push and pull request |
| Resource exhaustion and isolation | `tests/zash/security.sh` | with `make check` |
| Permissions and data as data | `tests/zos/security.sh` | `make zos-check` |
| RACF: data sets, UNIX files, set-ID | `racf-datasets`, `racf-unix`, `racf-setid`, as an unprivileged user | by hand on z/OS |
| LE heap checks, HEAPCHK then HEAPZONES | `make zos-heapcheck` | by hand on z/OS |
| LE leak report | `make zos-leakcheck` | by hand on z/OS |
| Seeded fuzz of the z/OS-only paths | `tests/zos/fuzz.sh` | by hand on z/OS |

The fuzz targets are `mvsfmt`, `pattern`, `parser`, `arith`, `printf`
and `expand`. The CI step is still named "Smoke-fuzz MVS decoders and
pattern matcher" from when there were two; it runs all six.

## What #129 removed

#129 (2026-12-11) rewrote `tests/zash/security.sh` around resource
exhaustion: huge `printf` widths, extended-glob backtracking, arithmetic
and function recursion, a hostile `TMPDIR`, `set -C`, and isolation of
a forkless `$(function)`. The file it replaced checked that data never
becomes code, and none of that moved anywhere else in `tests/`. Gone:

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
from another shell. It should come back beside the new tests, as a file
of its own if that keeps the two easier to read.

The website's security page describes only what runs today, so it
neither claims these checks nor announces that they are missing.

## Loose ends

- GitHub private vulnerability reporting is off on `skurtz97/zash`,
  and `SECURITY.md` tells reporters to use it. Turn it on, or change the
  instructions. The website sends reports through
  abendless.com/contact with the "Security report" topic.
- `SECURITY.md` still lists fuzz targets for `parser.c` and
  `expand.c` as planned; all six exist.
- CodeQL is configured but only runs in the zopencommunity
  organisation, so it does not run on this repository.
