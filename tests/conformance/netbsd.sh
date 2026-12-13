#!/bin/sh
# Run NetBSD's sh regression suite (src/tests/bin/sh) against a shell.
#
#   sh tests/conformance/netbsd.sh [-v] shell [testsdir [pattern]]
#
# The tests are ATF test programs: each t_*.sh defines test cases whose
# bodies run `atf_check ... ${TEST_SH} -c '...'`.  Rather than depend on
# atf-sh, this file defines the few atf_* functions they use, sources each
# program in a subshell of the shell running this script (not the shell
# under test, so a bug in it cannot upset the harness), and runs each case
# in an empty directory of its own with TEST_SH set to the shell.
#
# Results are by case, "t_arith:constants".  netbsd.known lists the ones
# expected to fail, as freebsd.known does for FreeBSD's suite: a listed
# case that passes, or an unlisted one that fails, fails the run.  A case
# that skips itself (atf_skip, a missing program) counts as skipped.
#
# NetBSD's own atf_expect_fail marks NetBSD sh bugs; it is ignored here,
# since what the case checks is still the right answer.
#
# Environment: TIMEOUT (seconds per case, default 60), KNOWN (below).

# A shell cannot trap a signal that was ignored when it started (POSIX
# 2.11), and GitHub Actions starts its steps with SIGPIPE ignored.  Start
# again with the default, where env(1) can, so every case inherits it.
if [ -z "${NETBSD_SH_DEFSIG:-}" ] &&
   env --default-signal=PIPE true 2>/dev/null; then
    NETBSD_SH_DEFSIG=1 exec env --default-signal=PIPE \
        "${NETBSD_HARNESS_SH:-sh}" "$0" "$@"
fi

# bash run as sh sets POSIXLY_CORRECT, and some cases skip themselves
# when it is set: the result must not depend on the harness shell.
unset POSIXLY_CORRECT

verbose=false
if [ "$1" = -v ]; then
    verbose=true
    shift
fi
if [ $# -lt 1 ]; then
    echo "usage: $0 [-v] shell [testsdir [pattern]]" >&2
    exit 2
fi
case $1 in
/*) shell=$1 ;;
*) shell=$(pwd)/$1 ;;
esac
here=$(cd "$(dirname "$0")" && pwd)
dir=${2:-build/conformance/netbsd/tests/bin/sh}
pattern=${3:-}
timeout=${TIMEOUT:-60}
# The known lists: KNOWN if set (KNOWN=/dev/null runs with none, for
# another shell), else netbsd.known plus the one for this platform.
if [ -n "${KNOWN:-}" ]; then
    known=$KNOWN
elif uname -s | grep OS/390 >/dev/null; then
    known="$here/netbsd.known $here/netbsd.known.zos"
else
    known="$here/netbsd.known $here/netbsd.known.linux"
fi

[ -x "$shell" ] || { echo "$0: $shell: not executable" >&2; exit 2; }
[ -d "$dir" ] || { echo "$0: $dir: no tests (fetch-netbsd.sh)" >&2; exit 2; }
dir=$(cd "$dir" && pwd) || exit 2
work=${TMPDIR:-/tmp}/zash-netbsd.$$
trap 'rm -rf "$work"' EXIT
trap 'exit 1' INT TERM
mkdir -p "$work" || exit 2
# shellcheck disable=SC2086 # $known is one or two file names
cat $known > "$work/list" || exit 2
sed -e 's/#.*//' -e '/^[[:space:]]*$/d' -e 's/[[:space:]].*//' "$work/list" \
    > "$work/known" || exit 2

# ---- the atf-sh subset ----------------------------------------------------

# Record the case's result and leave its subshell.
_atf_result() {
    printf '%s\n' "$1" > "$_atf_resfile"
    exit 0
}
atf_fail() { _atf_result "failed: $*"; }
atf_pass() { _atf_result "passed"; }
atf_skip() { _atf_result "skipped: $*"; }
atf_expect_fail() { :; }
atf_expect_pass() { :; }
atf_set() { :; }
atf_get() { :; }
atf_test_case() {
    _atf_cases="$_atf_cases $1"
    eval "_atf_cleanup_$1=false"
    [ "$2" = cleanup ] && eval "_atf_cleanup_$1=true"
}
atf_add_test_case() { _atf_added="$_atf_added $1"; }
atf_get_srcdir() { printf '%s\n' "$_atf_srcdir"; }
atf_require_prog() {
    command -v "$1" >/dev/null 2>&1 || atf_skip "no $1"
}

# Escapes as atf-check reads them in inline: (\n, \t, \\, octal).
_atf_unescape() {
    printf '%b' "$1"
}

# One expectation on one output file.  $1 is the file, $2 what to expect.
_atf_out_ok() {
    case $2 in
    empty) [ ! -s "$1" ] ;;
    ignore) : ;;
    inline:*)
        _atf_unescape "${2#inline:}" > "$_atf_tmp/want"
        cmp -s "$1" "$_atf_tmp/want" ;;
    file:*) cmp -s "$1" "${2#file:}" ;;
    save:*) cp "$1" "${2#save:}" ;;
    match:*) grep -E -q -e "${2#match:}" "$1" ;;
    not-match:*) ! grep -E -q -e "${2#not-match:}" "$1" ;;
    not-empty) [ -s "$1" ] ;;
    not-inline:*)
        _atf_unescape "${2#not-inline:}" > "$_atf_tmp/want"
        ! cmp -s "$1" "$_atf_tmp/want" ;;
    *) echo "atf_check: unknown output check: $2" >&2; return 1 ;;
    esac
}

# 0 if exit status $1 is what $2 asks for.
_atf_status_ok() {
    case $2 in
    ignore) return 0 ;;
    exit) [ "$1" -lt 128 ] ;;
    exit:*) [ "$1" -eq "${2#exit:}" ] ;;
    not-exit:*) [ "$1" -ne "${2#not-exit:}" ] ;;
    signal) [ "$1" -gt 128 ] ;;
    signal:*)
        _s=${2#signal:}
        case $_s in
        *[!0-9]*) _s=$(kill -l "$_s" 2>/dev/null) || return 1 ;;
        esac
        [ "$1" -eq $((128 + _s)) ] ;;
    not-signal:*) [ "$1" -le 128 ] ;;
    *) echo "atf_check: unknown status check: $2" >&2; return 1 ;;
    esac
}

atf_check() {
    _st_want=exit:0
    _no=0
    _ne=0
    _x=false
    OPTIND=1
    # Each -o and -e is kept whole in a variable of its own: an inline:
    # expectation can hold newlines.
    while getopts s:o:e:x _opt; do
        case $_opt in
        s) _st_want=$OPTARG ;;
        o) _no=$((_no + 1)); eval "_o_$_no=\$OPTARG" ;;
        e) _ne=$((_ne + 1)); eval "_e_$_ne=\$OPTARG" ;;
        x) _x=true ;;
        *) atf_fail "atf_check: bad option" ;;
        esac
    done
    shift $((OPTIND - 1))
    [ "$_no" -gt 0 ] || { _no=1; _o_1=empty; }
    [ "$_ne" -gt 0 ] || { _ne=1; _e_1=empty; }
    # The command reads the case's stdin, as with atf-check: some cases
    # pipe a script into it.
    if $_x; then
        sh -c "$*" > "$_atf_tmp/out" 2> "$_atf_tmp/err"
    else
        "$@" > "$_atf_tmp/out" 2> "$_atf_tmp/err"
    fi
    _st=$?
    _atf_check_n=$((_atf_check_n + 1))
    _why=
    _atf_status_ok "$_st" "$_st_want" || _why="status $_st, want $_st_want"
    _i=1
    while [ "$_i" -le "$_no" ]; do
        eval "_w=\$_o_$_i"
        _atf_out_ok "$_atf_tmp/out" "$_w" ||
            _why="${_why:+$_why; }stdout not ${_w%%:*}"
        _i=$((_i + 1))
    done
    _i=1
    while [ "$_i" -le "$_ne" ]; do
        eval "_w=\$_e_$_i"
        _atf_out_ok "$_atf_tmp/err" "$_w" ||
            _why="${_why:+$_why; }stderr not ${_w%%:*}"
        _i=$((_i + 1))
    done
    if [ -n "$_why" ]; then
        if $verbose; then
            {
                echo "    check $_atf_check_n: $*"
                echo "    $_why"
                sed 's/^/    out| /' "$_atf_tmp/out"
                sed 's/^/    err| /' "$_atf_tmp/err"
            } > "$work/detail"
        fi
        atf_fail "check $_atf_check_n: $_why"
    fi
}

# ---- running -------------------------------------------------------------

# Print the cases a test program adds, one per line.
list_cases() (
    _atf_added=
    _atf_cases=
    _atf_srcdir=$(dirname "$1")
    . "$1" > /dev/null 2>&1
    atf_init_test_cases > /dev/null 2>&1
    for _c in $_atf_added; do
        echo "$_c"
    done
)

# Run case $2 of program $1, leaving its result in $work/result.
run_case() (
    TEST_SH=$shell
    export TEST_SH
    _atf_srcdir=$(dirname "$1")
    _atf_resfile=$work/result
    _atf_tmp=$work/tmp
    _atf_check_n=0
    rm -rf "$work/case" "$_atf_tmp"
    mkdir "$work/case" "$_atf_tmp" || exit 2
    cd "$work/case" || exit 2
    HOME=$work/case
    export HOME
    . "$1" > /dev/null 2>&1
    eval "_cleanup=\$_atf_cleanup_$2"
    (
        "$2_body"
        _atf_result passed
    ) > "$work/case.out" 2>&1 < /dev/null
    if [ "$_cleanup" = true ] && command -v "$2_cleanup" >/dev/null 2>&1; then
        ( "$2_cleanup" ) > /dev/null 2>&1 < /dev/null
    fi
)

# A watchdog, so that a case that hangs fails instead of hanging the run.
# Each case runs in a process group of its own (set -m, below), and the
# whole group is killed: killing only run_case's subshell would leave the
# shell under test and whatever it started running, with init as parent.
run_with_timeout() {
    : > "$work/result"
    run_case "$@" < /dev/null &
    _pid=$!
    (
        trap 'kill "$_s" 2>/dev/null; exit 0' TERM
        sleep "$timeout" &
        _s=$!
        wait "$_s"
        kill -9 -"$_pid" 2>/dev/null || kill -9 "$_pid" 2>/dev/null
        echo "failed: timed out after ${timeout}s" > "$work/result"
    ) &
    _dog=$!
    wait "$_pid" 2>/dev/null
    kill "$_dog" 2>/dev/null
    wait "$_dog" 2>/dev/null
    # Anything the case started and left running goes too.
    kill -9 -"$_pid" 2>/dev/null
    [ -s "$work/result" ] || echo "failed: no result" > "$work/result"
}

is_known() {
    grep -qxF "$1" "$work/known"
}

# dotcmd/t_dotcmd.sh runs scripts that NetBSD's Makefile generates with
# scoped_command and the shell under test (it names the shell in their
# #! line).  Generate them the same way, into a copy of the directory.
gen_dotcmd() {
    src=$dir/dotcmd
    [ -f "$src/scoped_command" ] || return 0
    mkdir -p "$work/dotcmd" || return 1
    cp "$src/t_dotcmd.sh" "$work/dotcmd/" || return 1
    cp -R "$src/out" "$work/dotcmd/" || return 1
    scopes='case compound file for func subshell until while'
    for cmd_scope in $scopes; do
        for cmd in return break continue; do
            TEST_SH=$shell "$shell" "$src/scoped_command" "$cmd_scope" \
                "$cmd" "$cmd" > "$work/dotcmd/${cmd}_${cmd_scope}" ||
                return 1
            for dot_scope in $scopes; do
                f=$work/dotcmd/${dot_scope}_${cmd}_${cmd_scope}
                TEST_SH=$shell "$shell" "$src/scoped_command" "$dot_scope" \
                    ". \"${cmd}_${cmd_scope}\"" dotcmd dotcmd > "$f" ||
                    return 1
                chmod +x "$f"
            done
        done
    done
}
gen_dotcmd || echo "$0: could not generate the dotcmd scripts" >&2

# Background jobs get process groups of their own, for the watchdog.  It
# also keeps a case's `kill 0` from reaching the harness.
set -m 2>/dev/null

pass=0 skip=0 xfail=0 fail=0 xpass=0
for prog in $(cd "$dir" && find . -name 't_*.sh' | sed 's,^\./,,' | sort); do
    path=$dir/$prog
    [ "$prog" = dotcmd/t_dotcmd.sh ] && [ -f "$work/dotcmd/t_dotcmd.sh" ] &&
        path=$work/dotcmd/t_dotcmd.sh
    name=${prog##*/}
    name=${name%.sh}
    for c in $(list_cases "$path"); do
        id=$name:$c
        case $id in
        *"$pattern"*) ;;
        *) continue ;;
        esac
        rm -f "$work/detail"
        run_with_timeout "$path" "$c"
        res=$(cat "$work/result")
        case $res in
        passed)
            if is_known "$id"; then
                xpass=$((xpass + 1))
                echo "XPASS $id: passes now; take it out of the known list"
            else
                pass=$((pass + 1))
                $verbose && echo "pass  $id"
            fi
            ;;
        skipped*)
            skip=$((skip + 1))
            $verbose && echo "skip  $id: ${res#skipped: }"
            ;;
        *)
            if is_known "$id"; then
                xfail=$((xfail + 1))
                $verbose && echo "xfail $id: ${res#failed: }"
            else
                fail=$((fail + 1))
                echo "FAIL  $id: ${res#failed: }"
                if $verbose; then
                    # An atf_check's detail, or what the case itself said.
                    if [ -f "$work/detail" ]; then
                        cat "$work/detail"
                    else
                        sed 's/^/    | /' "$work/case.out" | tail -n 20
                    fi
                fi
            fi
            ;;
        esac
    done
done
total=$((pass + skip + xfail + fail + xpass))
echo "netbsd sh tests: $pass passed, $skip skipped, $xfail xfail, $fail FAIL, $xpass XPASS of $total"
[ "$fail" -eq 0 ] && [ "$xpass" -eq 0 ]
