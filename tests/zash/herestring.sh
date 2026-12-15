# <<< word: the word, expanded without splitting or globbing, and a newline.
read a b <<< "one two"
echo "$a|$b"
x='l1
l2'
while read -r l; do echo "<$l>"; done <<< "$x"
cat <<<$HOME/x | sed "s|$HOME|~|"
wc -c <<< '' | tr -d ' '
tr a-z A-Z <<< "$(echo hi) ${x%?} *"
cat 3<<< three <&3
f() { cat <<< "in $1"; }; f fn; typeset -f f
big=$(awk 'BEGIN{for(i=0;i<3000;i++) printf "x"}'); wc -c <<< "$big" | tr -d ' '
{ read q; echo "q=$q"; } <<< brace
echo done <<<ignored
big=$(awk 'BEGIN{for(i=0;i<70000;i++) printf "x"}'); wc -c <<< "$big" | tr -d ' '
a=$(typeset -f f); eval "$a"; [ "$a" = "$(typeset -f f)" ] && echo round-trip=ok
