# POSIX set -- and shift: option-like positional args, shift 0, shift N,
# and command shift beyond $# returning non-zero without aborting.
set -- -a -- -b c d
echo "n=$# 1=$1 2=$2 3=$3"

shift 0
echo "after0=$# 1=$1"

shift
echo "after1=$# 1=$1"

shift 2
echo "after2=$# 1=$1 2=$2"

command shift 5 2>/dev/null
st=$?
[ "$st" -ne 0 ] && echo "over-shift-err"
echo "still=$# 1=$1"

set --
echo "cleared=$#"
