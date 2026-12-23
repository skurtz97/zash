# Tests

```sh
lua build.lua check                 # functional tests against ./zash, on Linux and z/OS
lua build.lua asan                  # Linux: the same tests against an ASan + UBSan build
lua build.lua mvs-paths-linux-asan  # Linux: simulated-MVS build (tests/tools/mvs_sim.c) under ASan + UBSan
lua build.lua valgrind              # Linux: the same tests under Valgrind
lua build.lua zos-heapcheck         # z/OS: the same tests under LE HEAPCHK, then HEAPZONES

./build/helpers/runtest -v ./zash pipes   # one group or name pattern, verbose
```

| Directory | Contents | Expected output comes from |
|---|---|---|
| `posix/` | behaviour every POSIX shell agrees on | dash: `sh tests/regen.sh posix dash` |
| `scripts/` | realistic scripts combining many features | dash: `sh tests/regen.sh scripts dash` |
| `zash/` | behaviour specific to zash | zash, reviewed by hand |
| `freebsd/` | tests from FreeBSD's `sh` that ours lacked | FreeBSD |
| `netbsd/` | the same from NetBSD's `sh` | NetBSD |
| `proc/` | how many spawns and forks a script costs | zash, reviewed by hand |
| `perf/` | performance guards (start-up cost targets) | zash, reviewed by hand |
| `interactive/` | the editor, completion, history, prompts and job control on a pseudo-terminal, on every platform | zash, reviewed by hand |
| `linux/` | Linux-only (`/dev/full`, error text) | zash on Linux |
| `zos/` | z/OS-only (`spawn()`, BPX variables, address spaces) | written by hand |

Each test is a script run in an empty scratch directory. Its stdout and
stderr followed by `[status N]` must equal the `.exp` file beside it.
`$TSH` is the shell under test, for tests that start another copy.

Conventions:

- Only POSIX utilities (`awk`, `sed`, `tr`, `wc`, `sort`, `grep`), so the
  suite runs unchanged on z/OS. No `seq`, `od`, `mktemp` or GNU options.
- Nothing that depends on error-message text from the C library, except
  under `linux/`.
- On z/OS the scripts must be tagged ISO8859-1 (`.gitattributes` does
  this on checkout).

The `zos/tag-*` tests hold the rules in `docs/tagging.md`, which is changed
before they are. They share `tools/taglib.sh`.

After changing behaviour on purpose, regenerate the affected group and
read the diff before committing it: an `.exp` file is a claim about what
is correct.

## Tests from FreeBSD and NetBSD

`freebsd/` and `netbsd/` hold tests from those systems' own `sh` suites,
under those systems' licenses, not zash's: `freebsd/COPYRIGHT`, and the
header of each file in `netbsd/`. The second line of each file names the
one it came from, and a `Changed:` line says what is different here. They
were taken at these commits:

| | Repository | Commit |
|---|---|---|
| `freebsd/` | `freebsd/freebsd-src`, `bin/sh/tests` | `7b03bbd0b279` |
| `netbsd/` | `NetBSD/src`, `tests/bin/sh` | `0c565d8cfcee` |

They are not a copy of either suite. About 830 tests were run against 968
builds of zash, each with one small bug planted in it. Our own tests missed
302 of those bugs, the two suites together caught 61 of the 302, and these
files catch the same 61. Add another one only for something that no test
here covers, and look in FreeBSD's suite first: zash is modelled on its `sh`.
The whole FreeBSD suite can be run by hand (`conformance/README.md`).

## Skipping

A test that cannot run on the system exits with status 77 and is counted
as skipped, not failed.

## Interactive tests

`tests/interactive/i-*.sh` run the shell on a pseudo-terminal with the bundled
C23 driver (`tests/tools/ptydrive.c`, compiled to
`build/helpers/ptydrive`, falling back to `tests/tools/ptydrive.py`).
The driver types a script of `send`, `wait` and `expect` steps and prints
what the terminal showed, with control sequences removed and each redrawn
row reduced to its final state. `$TESTS` is the path of this directory.

These tests cover the built-in emacs-style editor, completion,
history and `fc`, prompts, and job control. They run on Linux and on
z/OS. On z/OS the driver converts its end of the pty between ASCII and
IBM-1047, as sshd does, and both drivers give the terminal the special
characters an ssh client sends (a bare z/OS pty has quit on `^V`), so a
test sees what a user logged in with ssh sees. Where the platforms'
terminals really differ (z/OS does not echo `^C` and `^Z`), the test has
a `.zos.exp`. Write a test's checks with shell builtins, not `grep` or
`sed`: under `runtest` on z/OS those read an ASCII file as EBCDIC. Tests
that only make sense against the Linux MVS simulator (`linux/mvs-*` and
`linux/i-dscomplete`) skip on plain Linux `./zash` and run under
`lua build.lua mvs-paths-linux-asan`.
