# z/OS: named pipes (docs/tagging.md, rules F1 and F2).
#
# The FIFO is tagged before the open that waits for the other end.  Tagged
# after it, a reader that got to its read() first had it unconverted, one
# time in thirty.
. "$TESTS/tools/taglib.sh"
each_mode

for w in builtin zopen ibm; do
    for r in builtin zopen ibm; do
        for i in 1 2 3 4 5; do
            rm -f p o; mkfifo p
            get $r <p >o & put $w >p; wait
            is "F1 $r <p & $w >p" '[a]' "$(<o)"
            rm -f p o; mkfifo p
            put $w >p & get $r <p >o; wait
            is "F1 $w >p & $r <p" '[a]' "$(<o)"
        done
    done
done
is "F1 tag" "t ISO8859-1" "$(tagof p)"

# F2: a tag it has already is kept.
for r in builtin ibm; do
    rm -f p o; mkfifo p; /bin/chtag -tc IBM-1047 p
    get $r <p >o & put builtin >p; wait
    is "F2 $r, tagged IBM-1047" '[a]' "$(<o)"
    is "F2 tag" "t IBM-1047" "$(tagof p)"
done
summary
