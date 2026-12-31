# A temporary file zash stages a here-document in has no name while it is used,
# so nothing else can open it and nothing is left behind.  The shell creates it
# relative to a pinned directory and verifies that the open descriptor reports
# st_nlink == 0 after unlinkat(); it must not go on to use a file that still has
# a link.
#
# tests/tools/unlinkfail.c interposes unlinkat() for the shell's staging files.
# Deterministic scenarios fail with EACCES/EIO/EPERM, rename or hard-link the
# original before unlinking, report ENOENT while still linked, or unlink and
# then report ENOENT.  Only the final descriptor link count is authoritative.
#
# What is promised: the redirection fails with the errno the operation gave
# (EAGAIN when the open file remains linked), no descriptor stays open, and a
# created name is reported and left behind only when it may still be linked.
# Nothing can remove a name the file system will not let go, so those leftovers
# are counted, reported here, and deleted by the test.
lib=$(command -v fdstat) || exit 77
lib=${lib%/*}/unlinkfail.so
[ -f "$lib" ] || { echo "no $lib"; exit 1; }

# The document is longer than a pipe holds, so it goes to a file under TMPDIR.
cat > inner.sh <<'INNER'
big=$(i=0
while [ "$i" -lt 2000 ]; do
    printf '%030d\n' "$i"
    i=$((i + 1))
done)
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
st_first=0
i=0
while [ "$i" -lt 4 ]; do
    { cat <<EOF
$big
EOF
    } >/dev/null 2>err.$i
    st=$?
    if [ "$i" -eq 0 ]; then
        st_first=$st
    fi
    st_all="$st_all $st"
    i=$((i + 1))
done
count_fds
after=$fd_count
# Arguments: label, expected error text, expect (empty|one|first), file check
# (present|moved|none).  Each of the four runs is checked on its own: empty
# means all four succeed, one means all four fail, and first means only the
# first fails and the next three recover.  A missing diagnostic, an extra or
# blank line, a wrong path, a missing leftover, or an unexpected status is a
# failure.
label=$1
want_err=$2
expect=$3
filecheck=${4:-none}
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
        *"cannot create here-document: $want_err (temporary file created as "*" may remain linked)"*)
            reported=$(printf '%s\n' "$err" |
                sed -n 's/.*temporary file created as \(.*\) may remain linked).*/\1/p')
            case $reported in
            "$TMPDIR"/zash*) ;;
            *) [ "$diag" = ok ] && diag=path-mismatch ;;
            esac
            if [ "$diag" = ok ]; then
                if [ "$filecheck" = present ] && [ ! -f "$reported" ]; then
                    diag=missing-leftover
                elif [ "$filecheck" = moved ] &&
                    { [ -e "$reported" ] || [ ! -f "$reported.moved" ]; }; then
                    diag=moved-mismatch
                fi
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
    if [ "$diag" = ok ]; then
        for s in $st_all; do
            if [ "$s" -ne 0 ]; then
                diag=status-mismatch
            fi
        done
    fi
elif [ "$expect" = first ]; then
    if [ "$diag" = ok ]; then
        if [ "$nonempty" -ne 1 ] || [ "$lines" -ne 1 ]; then
            diag=missing-diagnostic
        fi
    fi
    if [ "$diag" = ok ]; then
        if [ ! -s err.0 ] || [ -s err.1 ] || [ -s err.2 ] || [ -s err.3 ]; then
            diag=diagnostic-order
        fi
    fi
    if [ "$diag" = ok ]; then
        j=0
        for s in $st_all; do
            if [ "$j" -eq 0 ]; then
                if [ "$s" -eq 0 ]; then
                    diag=status-mismatch
                fi
            elif [ "$s" -ne 0 ]; then
                diag=status-mismatch
            fi
            j=$((j + 1))
        done
    fi
else
    if [ "$diag" = ok ]; then
        if [ "$nonempty" -ne 4 ] || [ "$lines" -ne 4 ]; then
            diag=missing-diagnostic
        fi
    fi
    if [ "$diag" = ok ]; then
        for s in $st_all; do
            if [ "$s" != "$st" ]; then
                diag=status-mismatch
            fi
        done
    fi
fi
if [ "$expect" = empty ] && [ "$diag" = ok ]; then
    diag=none
fi
if [ "$expect" = first ]; then
    st=$st_first
fi
echo "$label: status $st diag $diag lines $lines files $(ls -A "$TMPDIR" | wc -l | tr -d ' ') fds $((after - before))"
INNER

run() { # $1 id, $2 mode, $3 scenario, $4 errno, $5 strerror, $6 expect, $7 check, $8 count
    rm -rf tmp
    mkdir tmp
    TMPDIR=$PWD/tmp
    export TMPDIR
    count=${8:-4}
    if [ "$2" = sticky ]; then
        LD_PRELOAD=$lib UNLINKFAIL_STICKY=1 UNLINKFAIL_SCENARIO=$3 \
            UNLINKFAIL_ERRNO=$4 UNLINKFAIL_COUNT=$count UNLINKFAIL_PREFIX=zash \
            "$TSH" inner.sh "$1/$2" "$5" "$6" "$7"
    else
        LD_PRELOAD=$lib UNLINKFAIL_STICKY='' UNLINKFAIL_SCENARIO=$3 \
            UNLINKFAIL_ERRNO=$4 UNLINKFAIL_COUNT=$count UNLINKFAIL_PREFIX=zash \
            "$TSH" inner.sh "$1/$2" "$5" "$6" "$7"
    fi
    left=0
    for f in tmp/*; do
        if [ -e "$f" ]; then
            left=$((left + 1))
        fi
    done
    if [ "$left" -gt 0 ]; then
        rm -f tmp/zash*
        echo "$1/$2: removed $left leftover file(s)"
    fi
}

# unlinkat() refuses without removing: the redirection fails, reports the
# created path, leaves the name for the test to remove, and leaks no fd.
run EACCES fail fail EACCES "Permission denied" one present
# Non-sticky COUNT=1 fails only the first redirection; the next three recover
# and succeed, so non-sticky and sticky exercise different paths.
run COUNT1 fail fail EACCES "Permission denied" first present 1
run EACCES sticky fail EACCES "Permission denied" one present
run EIO fail fail EIO "Input/output error" one present
run EIO sticky fail EIO "Input/output error" one present
run EPERM fail fail EPERM "Operation not permitted" one present
run EPERM sticky fail EPERM "Operation not permitted" one present
# unlinkat() succeeds or returns ENOENT but the open inode still has a link:
# only the final st_nlink == 0 check may permit success, so all three fail
# closed with EAGAIN and leave the .moved link for the test to remove.
run RENAME fail rename "" "staging file still has a link" one moved
run HARDLINK fail hardlink "" "staging file still has a link" one moved
run ENOENT-LINKED fail enoent-linked "" "staging file still has a link" one moved
# The real link was removed even though the call reported ENOENT: the final
# descriptor check proves anonymity, so the redirection succeeds with no name.
run ENOENT-AFTER fail enoent-after "" "" empty none
