# z/OS: what the shell does when RACF refuses a data set.
#
# A user with SPECIAL or OPERATIONS is never refused, and RACF gives every
# user ALTER to the data sets under their own high-level qualifier, so the
# shell runs here as ZASHTST, the unprivileged user that
# tests/tools/zos-racf-setup.sh defines.  The data set is the test user's,
# protected for the length of the test by a discrete profile that is
# deleted with it.  Skipped when tso, tsocmd or `su -s ZASHTST` is not
# available.  The RACF commands go through tsocmd: tso(1) runs the Dynamic
# TSO Environment, which refuses authorized commands such as ADDSD.
#
# Each refusal is logged by RACF (ICH408I, SMF type 80); the test causes
# a few.  The scratch directory is in /tmp (ZASHTST cannot reach the
# runner's), and everything is removed however the test ends.
command -v tso >/dev/null 2>&1 || exit 77
command -v tsocmd >/dev/null 2>&1 || exit 77
# su starts in the current directory, which ZASHTST may not reach.
(cd / && su -s ZASHTST -c true) </dev/null >/dev/null 2>&1 || exit 77
hlq=$(id -un | tr '[:lower:]' '[:upper:]')
DSN=$hlq.ZASHSEC.Z$(($$ % 9999999))
dir=/tmp/zashsec.$$
cleanup() {
    cd /
    rm -rf "$dir"
    tso -t "DELETE '$DSN'" >/dev/null 2>&1
    tsocmd "DELDSD '$DSN'" >/dev/null 2>&1
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir "$dir" "$dir/tmp" && chmod 777 "$dir" "$dir/tmp" || exit 1
TMPDIR=$dir/tmp
export DSN TMPDIR

tso -t "ALLOCATE DATASET('$DSN') NEW CATALOG TRACKS SPACE(5,5) RECFM(V,B) LRECL(255) BLKSIZE(3120) DSORG(PS)" >/dev/null 2>&1
echo "allocate: $?"
tso -t "FREE DATASET('$DSN')" >/dev/null 2>&1
# 1600 bytes: more than a pipe is used for, so a read is staged in a file.
awk 'BEGIN { for (i = 0; i < 100; i++) printf "secret line %03d\n", i }' \
    >"//'$DSN'"
echo "written by the owner: $?"
tsocmd "ADDSD '$DSN' UACC(NONE)" >/dev/null 2>&1
echo "profile, UACC(NONE): $?"

# What ZASHTST tries.  Messages are left out: their text is the C
# library's.  The staging files must be gone in every case.
cat >"$dir/try.sh" <<'EOF'
: >out
cat <"//'$DSN'" >out
echo "  cat <: status $?, $(wc -l <out | tr -d ' ') lines"
read -r line <"//'$DSN'"
echo "  read <: status $?"
x=$(cat <"//'$DSN'")
echo "  \$(cat <): ${#x} bytes"
echo "  the shell is still running"
echo new >"//'$DSN'"
echo "  echo >: status $?"
echo new >>"//'$DSN'"
echo "  echo >>: status $?"
cat out >"//'$DSN'"
echo "  cat >: status $?"
{ echo new; } >"//'$DSN'"
echo "  { } >: status $?"
if echo new >"//'$DSN'"; then echo "  if: taken"; else echo "  if: not taken"; fi
echo "  staging files left: $(ls -A "$TMPDIR" | wc -l | tr -d ' ')"
EOF
chmod 644 "$dir/try.sh"
as_user() {
    echo "-- ZASHTST, $1"
    (cd "$dir" && su -s ZASHTST -c "\"$TSH\" try.sh" 2>/dev/null)
}
owner_view() {
    echo "-- owner: $(cat <"//'$DSN'" | wc -l | tr -d ' ') lines, first: $(head -n 1 <"//'$DSN'")"
}

as_user "no access"
owner_view
tsocmd "PERMIT '$DSN' ID(ZASHTST) ACCESS(READ)" >/dev/null 2>&1
echo "permit READ: $?"
as_user "READ"
owner_view
# With UPDATE the same commands write: the refusals above were RACF's.
tsocmd "PERMIT '$DSN' ID(ZASHTST) ACCESS(UPDATE)" >/dev/null 2>&1
echo "permit UPDATE: $?"
as_user "UPDATE"
owner_view
