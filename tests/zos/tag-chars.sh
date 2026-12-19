# z/OS: every character survives the way there and back, and so does a
# file larger than any buffer (docs/tagging.md, rule C1).
. "$TESTS/tools/taglib.sh"
each_mode

all=
for a in 0 1 2 3; do
    for b in 0 1 2 3 4 5 6 7; do
        for c in 0 1 2 3 4 5 6 7; do all="$all\\$a$b$c"; done
    done
done
mk s ISO8859-1 "$all"
want=$(raw s)
/bin/cat <s >e
is "C1 tag" "t IBM-1047" "$(tagof e)"
[ "$(raw e)" != "$want" ]; is "C1 is converted" 0 $?
"$gcat" <e >back; is "C1 file" "$want" "$(raw back)"
"$gcat" <s | /bin/cat | "$gcat" >back2; is "C1 pipes" "$want" "$(raw back2)"

# The printable characters, against IBM's iconv.
p=
for a in 0 1 2 3; do
    for b in 0 1 2 3 4 5 6 7; do
        case $a$b in 0[0-3] | 2[0-3]) continue ;; esac
        for c in 0 1 2 3 4 5 6 7; do
            [ $a$b$c = 177 ] || p="$p\\$a$b$c"
        done
    done
done
mk q binary "$p"
_BPXK_AUTOCVT=OFF /bin/sh -c '/bin/iconv -f ISO8859-1 -t IBM-1047 q >qe'
chtag -tc ISO8859-1 q
/bin/cat <q >qz
is "C1 as iconv does it" "$(raw qe)" "$(raw qz)"

# 1 MB, with lines that end anywhere in a buffer.
line='[a] {b} |c| \d^e~ !#$@ 0123456789 the quick brown fox'
x=$line
while [ ${#x} -lt 65000 ]; do x="$x
$x"; done
for i in 1 2 3 4 5 6 7 8; do echo "$x"; echo "$x"; done >big
sum() { _BPXK_AUTOCVT=OFF /bin/cksum "$1" >sum; read a b c <sum; echo "$a $b"; }
s=$(sum big)
/bin/cat <big >big.e; "$gcat" <big.e >big.a; is "C1 1 MB, files" "$s" "$(sum big.a)"
"$gcat" <big | /bin/cat | "$gcat" >big.b; is "C1 1 MB, pipes" "$s" "$(sum big.b)"
y=$(/bin/cat <big); { echo "$y"; } >big.c; is "C1 1 MB, substitution" "$s" "$(sum big.c)"
while IFS= read -r l; do echo "$l"; done <big.e >big.d; is "C1 1 MB, read" "$s" "$(sum big.d)"
summary
