# z/OS: BPX4FCT F_CLOSFD (sys_close_range) in spawn_dsn_writer() for
# background external commands writing to 1 or 2 cataloged MVS data sets.
command -v tso >/dev/null 2>&1 || exit 77
hlq=${ZASH_TEST_HLQ:-$(id -un | tr '[:lower:]' '[:upper:]')}
q=Z$(($$ % 9999999))
ds1=$hlq.ZASHCF.$q.S1
ds2=$hlq.ZASHCF.$q.S2
ds3=$hlq.ZASHCF.$q.S3
cleanup() {
    tso -t "DELETE '$ds1'" >/dev/null 2>&1
    tso -t "DELETE '$ds2'" >/dev/null 2>&1
    tso -t "DELETE '$ds3'" >/dev/null 2>&1
}
trap cleanup EXIT

for ds in "$ds1" "$ds2" "$ds3"; do
    tso -t "ALLOCATE DATASET('$ds') NEW CATALOG TRACKS SPACE(1,1) RECFM(V,B) LRECL(255) BLKSIZE(3120) DSORG(PS)" >/dev/null 2>&1
    tso -t "FREE DATASET('$ds')" >/dev/null 2>&1
done

# Single staged data set output in background (nkeep == 1)
/bin/echo "zos bg single" > "//'$ds1'" &
wait
cat < "//'$ds1'"

# Two simultaneous staged data set outputs in background (nkeep == 2)
/bin/sh -c 'echo zos_bg_out; echo zos_bg_err >&2' > "//'$ds2'" 2> "//'$ds3'" &
wait
cat < "//'$ds2'"
cat < "//'$ds3'"

# Background data set output inside command substitution (drops inherited pipe ends)
res=$(/bin/echo "zos bg cmdsub" > "//'$ds1'" & wait; echo cmdsub_done)
echo "$res"
cat < "//'$ds1'"
