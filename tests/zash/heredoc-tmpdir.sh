# A TMPDIR too long for the here-document temp path falls back to a pipe
# instead of writing a truncated name.
long=$(awk 'BEGIN { for (i = 0; i < 5000; i++) printf "x" }')
TMPDIR=/$long
cat <<TXT
hi
TXT
echo "status=$?"
# A here-document larger than PIPE_BUF with an overly long TMPDIR fails
# with ENAMETOOLONG (not a stale/Success errno).
big=$(awk 'BEGIN { for (i = 0; i < 6000; i++) printf "a" }')
err=$( (cat <<TXT
$big
TXT
) 2>&1 )
rc=$?
echo "big_rc=$rc"
case "$err" in
*Success*) echo "stale-errno" ;;
*here-document*) echo "has-diag" ;;
*) echo "unexpected: $err" ;;
esac
