#!/bin/sh
# Run FreeBSD's sh regression suite (bin/sh/tests) against a shell.
#
#   sh tests/conformance/freebsd.sh [-v] shell [testsdir [pattern]]
#
# testsdir is bin/sh/tests from a FreeBSD source tree and defaults to
# build/conformance/freebsd/bin/sh/tests, where fetch-freebsd.sh puts it.
# It is not part of this repository.
#
# FreeBSD's convention, from its functional_test.sh: a test is a file
# whose name ends in .N, where N is the exit status it must have.  It is
# run as "$SH file" in an empty directory, with SH naming the shell under
# test.  Its stdout must equal file.stdout and its stderr file.stderr;
# when either file is missing, that stream must be empty.
#
# KNOWN (default freebsd.known beside this script, with
# freebsd.known.zos on z/OS and freebsd.known.linux elsewhere) lists the
# tests expected to fail, one per line, with a reason.  The result of each test
# is then one of
#   pass    passed, and not listed
#   xfail   failed, and listed: a known difference
#   FAIL    failed, and not listed: a regression, or a new test
#   XPASS   passed, but listed: fixed, so take it out of the list
# and the run fails only on FAIL or XPASS.  A test listed with the reason
# "race" fails only some of the time, and one listed with "perm" passes or
# fails depending on whether the user can bypass file permissions (root,
# or on z/OS a developer's privileged account against the unprivileged CI
# account): either result is accepted for both.
# KNOWN=/dev/null runs with no list, for another shell or to see every
# failure.
#
# Each test gets TIMEOUT seconds (default 20); a test that is killed
# reports status 137.  The summary line is
#   freebsd sh tests: P passed, X xfail, F FAIL, U XPASS of T
# and with -v every FAIL is followed by what differed.  FAILLIST, when
# set, names a file to receive every failing test, listed or not.

verbose=0
if [ "$1" = -v ]; then
    verbose=1
    shift
fi
here=$(cd "$(dirname "$0")" && pwd)
shell=${1:?usage: freebsd.sh [-v] shell [testsdir [pattern]]}
dir=${2:-$here/../../build/conformance/freebsd/bin/sh/tests}
pattern=${3:-}
timeout=${TIMEOUT:-20}
if [ -n "${KNOWN:-}" ]; then
    known=$KNOWN
elif uname -s | grep OS/390 >/dev/null; then
    known="$here/freebsd.known $here/freebsd.known.zos"
else
    known="$here/freebsd.known $here/freebsd.known.linux"
fi
case $shell in
/*) ;;
*) shell=$PWD/$shell ;;
esac
if [ ! -d "$dir" ]; then
    echo "freebsd.sh: no tests in $dir; run tests/conformance/fetch-freebsd.sh" >&2
    exit 2
fi
dir=$(cd "$dir" && pwd) || exit 2
SH=$shell
export SH
work=${TMPDIR:-/tmp}/zash-conform.$$
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM
mkdir -p "$work" || exit 2
: > "$work/failed"
# The tests make their scratch files under $TMPDIR.
TMPDIR=$work
export TMPDIR
# The first word of each line that is not a comment.
# shellcheck disable=SC2086 # $known is one or two file names
cat $known > "$work/list" || exit 2
sed -e 's/#.*//' -e '/^[[:space:]]*$/d' -e 's/[[:space:]].*//' "$work/list" \
    > "$work/known" || exit 2
awk '$2 == "race" || $2 == "perm" { print $1 }' "$work/list" > "$work/flaky" || exit 2

# A shell cannot trap a signal that was ignored when it started (POSIX
# 2.11), and GitHub Actions starts its steps with SIGPIPE ignored, which
# fails the tests that trap PIPE.  Give the tests the default back where
# env(1) can (coreutils 8.31 and later).
defsig=
if env --default-signal=PIPE true 2>/dev/null; then
    defsig='env --default-signal=PIPE'
fi

if command -v timeout >/dev/null 2>&1; then
    run_test() {
        # shellcheck disable=SC2086 # $defsig is a command or nothing
        timeout -s KILL "$timeout" $defsig "$shell" "$1" \
            > "$work/out" 2> "$work/err" < /dev/null
    }
else
    # A watchdog for a system without timeout(1).  The test runs in the
    # foreground: run in the background it would start with SIGINT and
    # SIGQUIT ignored, and could not trap them.  A small sh writes its
    # process number down and then becomes the test, so the watchdog can
    # kill it by number; stopped early, the watchdog takes its sleep along.
    run_test() {
        rm -f "$work/pid"
        (
            trap 'kill "$s" 2>/dev/null; exit 0' TERM
            sleep "$timeout" &
            s=$!
            wait "$s"
            [ -s "$work/pid" ] && kill -9 "$(cat "$work/pid")" 2>/dev/null
        ) &
        dog=$!
        # shellcheck disable=SC2016 # expanded by the inner sh
        # shellcheck disable=SC2086 # $defsig is a command or nothing
        sh -c 'echo $$ > "$0"; shift; exec "$@"' "$work/pid" \
            $defsig "$shell" "$1" > "$work/out" 2> "$work/err" < /dev/null
        st=$?
        kill "$dog" 2>/dev/null
        wait "$dog" 2>/dev/null
        return "$st"
    }
fi

is_known() {
    grep -qxF "$1" "$work/known"
}

is_flaky() {
    grep -qxF "$1" "$work/flaky"
}

pass=0 xfail=0 fail=0 xpass=0
for t in $(cd "$dir" && find . -type f -name '*.[0-9]*' | sed 's,^\./,,' |
           grep -E '\.[0-9]+$' | sort); do
    case $t in
    *"$pattern"*) ;;
    *) continue ;;
    esac
    want=${t##*.}
    rm -rf "$work/run"
    mkdir "$work/run"
    (cd "$work/run" && run_test "$dir/$t")
    got=$?
    ok=1
    why=
    if [ "$got" != "$want" ]; then
        ok=0
        why="status $got, want $want"
    fi
    for s in out err; do
        exp=$dir/$t.std$s
        [ -f "$exp" ] || exp=/dev/null
        if ! cmp -s "$exp" "$work/$s"; then
            ok=0
            why="${why:+$why; }std$s differs"
        fi
    done
    if [ $ok = 1 ]; then
        if is_known "$t" && ! is_flaky "$t"; then
            xpass=$((xpass + 1))
            echo "XPASS $t: passes now; take it out of the known list"
        else
            pass=$((pass + 1))
            [ $verbose = 1 ] && echo "pass  $t"
        fi
        continue
    fi
    echo "$t" >> "$work/failed"
    if is_known "$t"; then
        xfail=$((xfail + 1))
        [ $verbose = 1 ] && echo "xfail $t: $why"
        continue
    fi
    fail=$((fail + 1))
    echo "FAIL  $t: $why"
    if [ $verbose = 1 ]; then
        for s in out err; do
            exp=$dir/$t.std$s
            [ -f "$exp" ] || exp=/dev/null
            diff "$exp" "$work/$s" | sed 's/^/    /'
        done
    fi
done
[ -n "${FAILLIST:-}" ] && cp "$work/failed" "$FAILLIST"
echo "freebsd sh tests: $pass passed, $xfail xfail, $fail FAIL, $xpass XPASS" \
     "of $((pass + xfail + fail + xpass))"
[ $fail = 0 ] && [ $xpass = 0 ]
