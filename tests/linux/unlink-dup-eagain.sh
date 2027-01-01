# A staging file can be created and unlinked successfully, then sys_dupfd()
# fails with EAGAIN.  No created pathname remains in `left`, so the diagnostic
# must use strerror(EAGAIN), not the "still has a link" wording reserved for a
# failed identity/link-count check.
#
# tests/tools/unlinkfail.c fails fcntl(F_DUPFD_CLOEXEC) with EAGAIN on an
# already-unlinked regular file when UNLINKFAIL_DUP_EAGAIN is set.  The
# unlinkat() scenario removes the real link and reports ENOENT, which the
# staging helper accepts after verifying st_nlink == 0.
lib=$(command -v fdstat) || exit 77
lib=${lib%/*}/unlinkfail.so
[ -f "$lib" ] || { echo "no $lib"; exit 1; }

mkdir -p tmp
cat > inner.sh <<'INNER'
big=$(i=0
while [ "$i" -lt 2000 ]; do
    printf '%030d\n' "$i"
    i=$((i + 1))
done)
count_fds() {
    set -- /proc/$$/fd/*
    fd_count=$#
}
count_fds
before=$fd_count
{
    cat <<EOF
$big
EOF
} >/dev/null 2>err
st=$?
count_fds
after=$fd_count
diag=$(sed -e 's|^.*: line [0-9]*: ||' err)
case $diag in
"cannot create here-document: Resource temporarily unavailable")
    verdict=ok
    ;;
*"staging file still has a link"*)
    verdict=wrong-link-text
    ;;
*)
    verdict="other:$diag"
    ;;
esac
echo "dup-eagain: status $st verdict $verdict files $(ls -A "$TMPDIR" | wc -l | tr -d ' ') fds $((after - before))"
INNER

TMPDIR=$PWD/tmp LD_PRELOAD=$lib UNLINKFAIL_DUP_EAGAIN=1 \
    UNLINKFAIL_SCENARIO=enoent-after "$TSH" inner.sh
