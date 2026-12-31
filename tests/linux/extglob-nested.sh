# Nested extended patterns are matched by the set-based matcher in pattern.c:
# it maps sets of positions in the subject with no memo table and no
# backtracking.  The KILL turns a regression into status 137 instead of a
# hung run.
command -v timeout >/dev/null 2>&1 || exit 77
a40=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
a=$a40$a40$a40$a40$a40$a40$a40$a40 # 320

timeout -s KILL 20 "$TSH" -c '
    case ${1}c in +(+(a))b) echo match;; *) echo no match;; esac
    case ${1}c in *(a|aa)*(a|aa)b) echo match;; *) echo no match;; esac
    case ${1}b in +(+(a))b) echo match;; *) echo no match;; esac
    x=${1}b; echo "${x##+(+(a))}"
' sh "$a"
echo "status $?"
