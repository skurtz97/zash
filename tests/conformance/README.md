# Conformance: other shells' test suites

zash's own tests (`tests/posix`, `tests/zash`, ...) say what zash should
do.  The suites here were written by other people, for other shells, so
they find what we did not think to test.

## FreeBSD sh

FreeBSD's `bin/sh/tests` holds about 500 small scripts, each named for the
exit status it must have (`parser/alias8.0` must exit 0), with expected
stdout and stderr beside it where there is any.

```sh
make conform                                # fetch once, then run
sh tests/conformance/fetch-freebsd.sh       # fetch only
sh tests/conformance/freebsd.sh -v ./zash   # run, with diffs of failures
sh tests/conformance/freebsd.sh ./zash "" parser/alias   # a subset
KNOWN=/dev/null sh tests/conformance/freebsd.sh /usr/bin/dash  # baseline
```

`fetch-freebsd.sh` checks out only `bin/sh/tests` of `freebsd-src`, at
the commit it pins, into `build/conformance/freebsd` (about 2 MB).  The
pin keeps `freebsd.known` true; moving it is a change of its own, reviewed
with whatever moves in or out of the list.

`freebsd.known` lists the tests zash fails everywhere, and
`freebsd.known.linux` and `freebsd.known.zos` those it fails on one
platform only; `freebsd.sh` reads the common list and the one for the
system it runs on.  The sections:

| Section | Meaning |
|---|---|
| `utf8` | zash is byte-oriented; FreeBSD tests multibyte locales |
| `parse-time` | zash rejects a malformed `${...}` when parsing; FreeBSD when expanding |
| `wrap` | zash arithmetic wraps on overflow, as bash's does; FreeBSD clamps or fails |
| `wording` | only the text of a message differs |
| `race` | fails some of the time; either result is accepted (none at present) |
| `linux-env`, `zos-env` | the system, not zash: a missing `/usr/bin/true`, PATH order, an `rm` that behaves differently |
| `todo: bash passes` | not yet reviewed |
| `freebsd` | dash and bash fail too: mostly FreeBSD's own output and builtins |

A listed test that passes is reported as XPASS and fails the run, as does
an unlisted test that fails, so the list cannot drift.  When a fix makes a
listed test pass, take it out of the list in the same change, and add a
test of our own under `tests/posix` or `tests/zash`: the FreeBSD suite is
not fetched on z/OS, and our own suite is what keeps the fix there.

CI (`.github/workflows/ci.yml`) runs `make conform` on Linux and puts the
summary line in the run's summary.  z/OS is run by hand, as below.

### Results

At the pinned commit, tests passed of 518:

| Shell | Linux (Fedora) | z/OS 3.1 (cbt) |
|---|---|---|
| zash 0.8.0 | 380 | 376 |
| dash 0.5.13 | 412 | |
| bash 5.3 | 412 | |
| IBM `/bin/sh` | | 297 |
| zash | 438 | 432 |

### z/OS

With zopen's `git`, `TMPDIR=$HOME/tmp gmake conform` fetches the tests
there as on Linux; `fetch-freebsd.sh` tags them ISO8859-1, since zopen's
git tags a checkout UTF-8.  Without git, fetch on Linux and copy the
tests to the same place in the z/OS tree:

```sh
(cd build/conformance/freebsd/bin/sh && tar cf - tests) > fbsd-tests.tar
# copy it across; compare md5sum on both ends, then on z/OS:
mkdir -p build/conformance/freebsd/bin/sh
(cd build/conformance/freebsd/bin/sh && tar xof ~/fbsd-tests.tar)
chtag -R -tc ISO8859-1 build/conformance
TMPDIR=$HOME/tmp gmake conform
```

The run takes about 10 seconds there.  It also passes under both of LE's
heap checkers (`HEAPCHK` and `HEAPZONES`, as `make zos-heapcheck` sets
them).

`builtins/cd1` is listed for z/OS because the usual test user there
bypasses directory permissions.  Run as the unprivileged ZASHTST
(`su -s ZASHTST`), it passes.
