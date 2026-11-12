# Tests

```sh
make check        # Linux: functional tests against ./zash
make asan         # Linux: the same tests against an ASan + UBSan build
make valgrind     # Linux: the same tests under Valgrind
make zos-check    # z/OS: functional tests only (no sanitizers there)

sh tests/run.sh -v ./zash pipes     # one group or name pattern, verbose
```

| Directory | Contents | Expected output comes from |
|---|---|---|
| `posix/` | behaviour every POSIX shell agrees on | dash: `sh tests/regen.sh posix dash` |
| `zash/` | behaviour specific to zash | zash, reviewed by hand |
| `proc/` | how many spawns and forks a script costs | zash, reviewed by hand |
| `linux/` | Linux-only (`/dev/full`, error text) | zash on Linux |
| `zos/` | z/OS-only (`spawn()`, BPX variables, address spaces) | written by hand; **not yet run** |

Each test is a script run in an empty scratch directory. Its stdout and
stderr followed by `[status N]` must equal the `.exp` file beside it.
`$TSH` is the shell under test, for tests that start another copy.

Conventions:

- Only POSIX utilities (`awk`, `sed`, `tr`, `wc`, `sort`, `grep`), so the
  suite runs unchanged on z/OS. No `seq`, `od`, `mktemp` or GNU options.
- Nothing that depends on error-message text from the C library, except
  under `linux/`.
- A test that depends on ASCII code points or collation is named
  `*.ascii.sh`; the runner skips it for an EBCDIC build.
- On z/OS in an ASCII build the scripts must be tagged ISO8859-1 (the
  `.gitattributes` does this on checkout).

After changing behaviour on purpose, regenerate the affected group and
read the diff before committing it: an `.exp` file is a claim about what
is correct.
