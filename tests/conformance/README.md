# Conformance: FreeBSD's sh test suite

zash is modelled on FreeBSD's `sh`, and this measures how close it is.
The tests in it that found something our own had missed are copied into
`tests/freebsd` and run in every `lua build.lua check` (`tests/README.md`); the
whole suite runs for a release.

FreeBSD's `bin/sh/tests` holds about 500 small scripts, each named for the
exit status it must have (`parser/alias8.0` must exit 0), with expected
stdout and stderr beside it where there is any.

```sh
lua build.lua conform                                          # fetch once, then run
sh tests/conformance/fetch-freebsd.sh                          # fetch only
sh tests/conformance/freebsd.sh -v ./zash                      # run, with diffs of failures
sh tests/conformance/freebsd.sh ./zash "" parser/alias         # a subset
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
| `echo`, `names` | zash's echo is XSI's (no `-e`); function names are POSIX names |
| `race` | fails some of the time; either result is accepted (none at present) |
| `env`, `linux-env`, `zos-env` | the system, not zash: FreeBSD's own files, a missing `/usr/bin/true`, PATH order, an `rm` that behaves differently |
| `freebsd` | FreeBSD sh behaviour or extensions (`set -T`, `jobid`, `hash -v`, ...); dash and bash fail these too |

Every entry has been reviewed, and the reason is on its line.

A listed test that passes is reported as XPASS and fails the run, as does
an unlisted test that fails, so the list cannot drift.  When a fix makes a
listed test pass, take it out of the list in the same change, and add a
test under `tests/posix`, `tests/zash` or `tests/freebsd`: `lua build.lua check`,
which runs for every merge, is what keeps the fix.

`.github/workflows/release.yml` runs it on Linux for a release: on its pull
request and on its tag.  On z/OS, run the z/OS workflow by hand before the
release (`gh workflow run zos.yml`): the runs a merge starts leave it out.

## Results

At the pinned commit, tests passed of 518:

| Shell | Linux (Fedora) | z/OS 3.1 (cbt) |
|---|---|---|
| zash 0.8.0 | 380 | 376 |
| dash 0.5.13 | 412 | |
| bash 5.3 | 412 | |
| IBM `/bin/sh` | | 297 |
| zash | 456 | 432 |

## z/OS

With zopen's `git`, `TMPDIR=$HOME/tmp lua build.lua conform` fetches the tests
there as on Linux; `fetch-freebsd.sh` tags them ISO8859-1, since zopen's
git tags a checkout UTF-8.  Without git, fetch on Linux and copy the
tests to the same place in the z/OS tree:

```sh
(cd build/conformance/freebsd/bin/sh && tar cf - tests) > fbsd-tests.tar
# copy it across; compare md5sum on both ends, then on z/OS:
mkdir -p build/conformance/freebsd/bin/sh
(cd build/conformance/freebsd/bin/sh && tar xof ~/fbsd-tests.tar)
chtag -R -tc ISO8859-1 build/conformance
TMPDIR=$HOME/tmp lua build.lua conform
```

The run takes about 10 seconds there.  It also passes under both of LE's
heap checkers (`HEAPCHK` and `HEAPZONES`, as `lua build.lua zos-heapcheck` sets
them).

`builtins/cd1` is listed for z/OS because the usual test user there
bypasses directory permissions.  Run as the unprivileged ZASHTST
(`su -s ZASHTST`), it passes.
