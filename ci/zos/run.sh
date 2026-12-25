#!/bin/sh
# Build and test a commit natively on z/OS from a Linux machine, the way
# it is done by hand: send the commit as a git bundle, build with
# build.sh and Open XL, run the test suite and conform, report the
# counts.  The runner job in .github/workflows/zos.yml calls this.
#
#   ci/zos/run.sh [REV]   build and test REV (default HEAD)
#   ci/zos/run.sh clean   end the processes a cancelled run left behind
#
# ZOS_HOST       ssh destination, an ssh config alias (default zos-ci).
#                Its non-interactive sessions need git, md5sum and Open
#                XL on PATH: ~/.ssh/environment, with sshd's
#                PermitUserEnvironment.
# ZOS_DIR        work directory there, relative to home (default
#                tmp/zash-ci).  Never under /tmp: on z/OS that is memory.
#                The checkout in it is kept between runs, so the
#                conformance suite is fetched once, not every run.
# ZOS_DEDICATED  1 when the account runs nothing but CI: `clean` then
#                ends every process it owns.  Otherwise only those whose
#                command line names ZOS_DIR, which misses a test's own
#                processes.
# ZOS_CONFORM    1 to run FreeBSD's sh suite too (conform), as before a
#                release.
# ZOS_TIMEOUT    minutes one stage may take (default 60), then `clean`.
# ZOS_LOGS       local directory to copy the stage logs to.
#
# One ssh connection carries the whole run (ControlMaster), so it
# authenticates once.
set -eu

host=${ZOS_HOST:-zos-ci}
dir=${ZOS_DIR:-tmp/zash-ci}
limit=${ZOS_TIMEOUT:-60}
case $dir in /* | *..* | '' | *[!A-Za-z0-9._/-]*) echo "run.sh: ZOS_DIR must be a plain path under home" >&2; exit 2 ;; esac

here=$(mktemp -d)
ctl=$here/ssh
ref=refs/zos-ci/run
master=false

finish() {
    git update-ref -d "$ref" 2>/dev/null || :
    if $master; then
        ssh -S "$ctl" -O exit "$host" 2>/dev/null || :
    fi
    rm -rf "$here"
}
trap finish EXIT
trap 'clean; exit 130' INT TERM

connect() {
    ssh -o ControlMaster=yes -o ControlPersist=yes -o ServerAliveInterval=30 \
        -o BatchMode=yes -S "$ctl" -fN "$host"
    master=true
}

# Run a command on z/OS over the shared connection.
zos() {
    ssh -o ControlMaster=no -o BatchMode=yes -S "$ctl" "$host" "$1"
}

clean() {
    $master || connect
    all=0
    [ "${ZOS_DEDICATED:-0}" = 1 ] && all=1
    # The stage's shell leads a process group (sshd starts it in its own
    # session) and records its pid: end that group, any process whose
    # command line names the work directory, or with ZOS_DEDICATED every
    # process the account runs, never this session or sshd.  One awk does
    # the matching, so nothing this command starts matches itself.  A
    # process waiting in MVS allocation outlives kill -9; z/OS's kill -K
    # (only after a -9) ends it.  /bin/kill: a shell's own kill may lack
    # -K.
    zos "me=\$\$
        g=\$(cat '$dir/stage.pid' 2>/dev/null || echo none)
        list() {
            ps -u \"\$(id -un)\" -o pid= -o ppid= -o pgid= -o args= |
            awk -v me=\"\$me\" -v g=\"\$g\" -v all=$all -v m='$dir' '
                \$1 == me || \$2 == me || \$4 ~ /sshd/ { next }
                /ps -u|awk -v me/ { next }
                all || \$3 == g || index(\$0, m) { print \$1 }'
        }
        p=\$(list)
        [ -n \"\$p\" ] || exit 0
        echo \"ending: \$(echo \$p)\"
        /bin/kill -9 \$p 2>/dev/null
        sleep 5
        p=\$(list)
        if [ -n \"\$p\" ]; then
            echo \"kill -K: \$(echo \$p)\"
            /bin/kill -K \$p 2>/dev/null
        fi
        rm -rf '$dir'/tmp/* '$dir/stage.pid'
        exit 0" || :
}

# Run `./build.sh ARGS` in the checkout; its output goes to NAME.log there.
# The exit status is build.sh's.
stage() {
    status=0
    timeout -k 30 "${limit}m" ssh -o ControlMaster=no -o BatchMode=yes \
        -S "$ctl" "$host" \
        "echo \$\$ >'$dir/stage.pid' && cd '$dir/src' &&
         export TMPDIR=\"\$HOME/$dir/tmp\" &&
         ./build.sh $2 >'../$1.log' 2>&1" || status=$?
    if [ "$status" = 124 ] || [ "$status" = 137 ]; then
        echo "$1: over $limit minutes; ending its processes" >&2
        clean
    fi
    return "$status"
}

summary() {
    if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
        printf '%s\n' "$1" >>"$GITHUB_STEP_SUMMARY"
    fi
    printf '%s\n' "$1"
}

if [ "${1:-}" = clean ]; then
    clean
    exit 0
fi

rev=${1:-HEAD}
sha=$(git rev-parse --verify "$rev^{commit}")
if [ "$(git rev-parse --is-shallow-repository)" = true ]; then
    echo "run.sh: a shallow clone cannot be bundled (checkout with fetch-depth: 0)" >&2
    exit 2
fi
git update-ref "$ref" "$sha"
git bundle create -q "$here/zash.bundle" "$ref"
sum=$(md5sum <"$here/zash.bundle" | cut -c1-32)

connect
zos "mkdir -p '$dir/tmp' && rm -f '$dir'/zash.bundle '$dir'/*.log"
scp -q -o ControlMaster=no -o BatchMode=yes -o ControlPath="$ctl" \
    "$here/zash.bundle" "$host:$dir/zash.bundle"
# A bundle is binary: untagged, z/OS may convert it when read.
got=$(zos "cd '$dir' && chtag -b zash.bundle && md5sum <zash.bundle" | cut -c1-32)
if [ "$got" != "$sum" ]; then
    echo "run.sh: bundle corrupted in transit ($sum here, $got there)" >&2
    exit 1
fi
# Without an index, Git writes every file again.  With one it leaves a file
# whose content has not changed as it is, even if .gitattributes now gives
# it another encoding, and the kept checkout would differ from a new clone.
head=$(zos "cd '$dir' && { [ -d src/.git ] || git init -q src; } && cd src &&
    git fetch -q ../zash.bundle '+$ref:$ref' &&
    rm -f .git/index &&
    git checkout -q -f --detach '$ref' &&
    git clean -q -ffdx -e /build/conformance/ &&
    git rev-parse HEAD")
if [ "$head" != "$sha" ]; then
    echo "run.sh: checked out $head on z/OS, not $sha" >&2
    exit 1
fi

failed=0
summary "### z/OS native build and test of $(git rev-parse --short=12 "$sha")"
summary ""
summary "| Stage | Result |"
summary "|---|---|"
uname=$(zos "uname -srvm")
if stage build ""; then
    warnings=$(zos "grep -i warning '$dir/build.log' | grep -vc FSUM9433" || :)
    summary "| build ($uname) | ok, ${warnings:-0} warnings |"
    if stage check check; then :; else failed=1; fi
    line=$(zos "grep 'zash tests:' '$dir/check.log' | tail -1" || :)
    summary "| check | ${line#zash tests: } |"
    if stage thunkcheck zos-thunkcheck; then
        summary "| zos-thunkcheck | ok |"
    else
        failed=1
        summary "| zos-thunkcheck | **failed** |"
    fi
    if stage dasmcheck zos-dasmcheck; then
        line=$(zos "grep '^dasm-check:' '$dir/dasmcheck.log' | tail -1" || :)
        summary "| zos-dasmcheck | ${line#dasm-check: } |"
    else
        failed=1
        summary "| zos-dasmcheck | **failed** |"
    fi
    if [ "${ZOS_CONFORM:-0}" = 1 ]; then
        if stage conform conform; then :; else failed=1; fi
        line=$(zos "grep '^freebsd sh tests:' '$dir/conform.log' | tail -1" || :)
        summary "| FreeBSD sh suite | ${line#freebsd sh tests: } |"
    fi
else
    failed=1
    summary "| build ($uname) | **failed** |"
fi

# What failed, from the logs: the FAIL lines with a few lines of diff.
zos "cd '$dir' && for f in build check thunkcheck dasmcheck conform; do
        [ -f \$f.log ] || continue
        tr -d '\000' < \$f.log |
            awk '/^(FAIL|XPASS) |error/{n=9} n>0{print NR\":\"\$0; n--}' |
            head -80 | sed \"s/^/\$f: /\"
     done" >&2 || :

if [ -n "${ZOS_LOGS:-}" ]; then
    mkdir -p "$ZOS_LOGS"
    for f in build check thunkcheck dasmcheck conform; do
        zos "cat '$dir/$f.log'" >"$ZOS_LOGS/$f.log" 2>/dev/null || rm -f "$ZOS_LOGS/$f.log"
    done
fi
exit "$failed"
