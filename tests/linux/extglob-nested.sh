# Nested extended patterns are matched in polynomial time.  Without the memo
# in pattern.c, +(+(a))b against 28 a's took 33 s and 40 would take hours;
# with it, 300 take a fraction of a second.  The KILL turns a regression
# into status 137 instead of a hung run.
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
