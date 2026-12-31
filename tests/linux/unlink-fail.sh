# A temporary file zash stages a here-document in has no name while it is used,
# so nothing else can open it and nothing is left behind.  unlink() can fail,
# and zash must not go on to use a file that still has a name.
#
# tests/tools/unlinkfail.c fails unlink() for the shell's temporary files.
# One-shot mode fails one call per name and lets the retry through; sticky
# mode never lets go, as a file system that refuses the name outright does.
#
# What is promised: the redirection fails with the errno unlink() gave, no
# descriptor stays open, and a name is left behind only when the file system
# persistently refuses to remove it.  Nothing can remove a name the file
# system will not let go, so those leftovers are counted, reported here, and
# deleted by the test.
lib=$(command -v fdstat) || exit 77
lib=${lib%/*}/unlinkfail.so
[ -f "$lib" ] || { echo "no $lib"; exit 1; }

# The document is longer than a pipe holds, so it goes to a file under TMPDIR.
cat > inner.sh <<'INNER'
big=$(awk 'BEGIN { for (i = 0; i < 2000; i++) printf "%030d\n", i }')
# Count the shell's own descriptors without a pipeline: a pipeline's
# transient fds can be observed through /proc/$$/fd while it is torn down.
count_fds() {
    set -- /proc/$$/fd/*
    fd_count=$#
}
count_fds
before=$fd_count
st=0
st_all=""
i=0
while [ "$i" -lt 4 ]; do
    { cat <<EOF
$big
EOF
    } >/dev/null 2>err.$i
    st=$?
    st_all="$st_all $st"
    i=$((i + 1))
done
count_fds
after=$fd_count
# Each of the four runs is checked on its own, against the count expected for
# this kind of run: none when the redirection is meant to succeed, and
# exactly one line in every one of the four when it is meant to fail.  A
# missing diagnostic, an extra or blank line, a wrong path, or a status that
# differs between runs is a failure.
expect=$4
diag=ok
lines=0
nonempty=0
i=0
while [ "$i" -lt 4 ]; do
    if [ -s err.$i ]; then
        nonempty=$((nonempty + 1))
        n=$(wc -l <err.$i | tr -d ' ')
        lines=$((lines + n))
        if [ "$n" -ne 1 ] && [ "$diag" = ok ]; then
            diag=line-count
        fi
        err=$(cat err.$i)
        case $err in
        *"cannot create here-document"*"$3"*" is left)"*)
            reported=$(printf '%s\n' "$err" |
                sed -n 's/.*(\(.*\) is left).*/\1/p')
            if [ -z "$reported" ] || [ ! -f "$reported" ] ||
                [ "${reported%/*}" != "$TMPDIR" ]; then
                [ "$diag" = ok ] && diag=path-mismatch
            fi
            ;;
        *)
            [ "$diag" = ok ] && diag="other:$err"
            ;;
        esac
    fi
    i=$((i + 1))
done
# Per-run diagnostics first, then the statuses, and "none" is only assigned
# last: an expected-empty run must not turn the verdict into "none" before
# the status loop, or a status that differed between the four runs would be
# hidden.
if [ "$expect" = empty ]; then
    if [ "$nonempty" -ne 0 ] && [ "$diag" = ok ]; then
        diag=unexpected-diagnostic
    fi
else
    if { [ "$nonempty" -ne 4 ] || [ "$lines" -ne 4 ]; } && [ "$diag" = ok ]; then
        diag=missing-diagnostic
    fi
fi
for s in $st_all; do
    if [ "$s" != "$st" ] && [ "$diag" = ok ]; then
        diag=status-mismatch
    fi
done
if [ "$expect" = empty ] && [ "$diag" = ok ]; then
    diag=none
fi
echo "$1/$2: status $st diag $diag lines $lines files $(ls -A "$TMPDIR" | wc -l | tr -d ' ') fds $((after - before))"
INNER

run() { # $1 errno, $2 mode, $3 strerror text, $4 expect (empty|one)
    rm -rf tmp
    mkdir tmp
    TMPDIR=$PWD/tmp
    export TMPDIR
    if [ "$2" = sticky ]; then
        UNLINKFAIL_STICKY=1 UNLINKFAIL_ERRNO=$1 UNLINKFAIL_COUNT=4 \
            LD_PRELOAD=$lib "$TSH" inner.sh "$1" "$2" "$3" "$4"
    else
        UNLINKFAIL_STICKY= UNLINKFAIL_ERRNO=$1 UNLINKFAIL_COUNT=4 \
            LD_PRELOAD=$lib "$TSH" inner.sh "$1" "$2" "$3" "$4"
    fi
    left=$(ls -A tmp | wc -l | tr -d ' ')
    if [ "$left" -gt 0 ]; then
        rm -f tmp/zash*
        echo "$1/$2: removed $left leftover file(s)"
    fi
}

# EINTR is the one failure worth trying again: one-shot EINTR recovers, so the
# redirection succeeds and nothing is left; sticky EINTR exhausts the retries.
run EINTR once "Interrupted system call" empty
run EINTR sticky "Interrupted system call" one
# EIO and EPERM are the file system refusing: no retry, so the redirection
# fails and the name stays until the test removes it.
run EIO once "Input/output error" one
run EIO sticky "Input/output error" one
run EPERM once "Operation not permitted" one
run EPERM sticky "Operation not permitted" one
