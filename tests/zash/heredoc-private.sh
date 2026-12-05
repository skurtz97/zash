# A here-document too long for a pipe goes to a temporary file, and that
# file must be readable by its owner only, whatever the umask, and have no
# name by the time the command runs: no other user may open it, and none
# is left behind.  Where TMPDIR cannot hold the file the command fails;
# the text is not written anywhere else instead.
#
# The document is 62000 bytes, past PIPE_BUF on Linux (4096) and on z/OS
# (16384).  fdstat (tests/tools/fdstat.c) prints what fstat() says about
# descriptor 0: on z/OS /dev/fd/0 is a device of its own, so `ls -lL`
# cannot show it.
fdstat=${TESTS:-.}/../build/zos-tools/fdstat
[ -x "$fdstat" ] || exit 77

mkdir tmp
TMPDIR=$PWD/tmp
export TMPDIR
big=$(awk 'BEGIN { for (i = 0; i < 2000; i++) printf "%030d\n", i }')

for mask in 000 022 077; do
    (
        umask $mask
        "$fdstat" 0 <<EOF | sed "s/^/umask $mask: /"
$big
EOF
    )
done

# The text arrives whole, and nothing is in TMPDIR while the command runs
# or after it.
{
    echo "bytes read: $(wc -c | tr -d ' ')"
    echo "files in TMPDIR while reading: $(ls -A tmp | wc -l | tr -d ' ')"
} <<EOF
$big
EOF
echo "files in TMPDIR after: $(ls -A tmp | wc -l | tr -d ' ')"

# A TMPDIR that does not exist: the command does not run.
TMPDIR=$PWD/missing
"$fdstat" 0 2>/dev/null <<EOF
$big
EOF
echo "missing TMPDIR: status $?"
[ -e missing ] && echo "missing TMPDIR: created" || echo "missing TMPDIR: not created"
