# The parser copies plain text in runs straight out of its input buffer
# (4096 bytes).  A word, a quoted string, a comment or a here-document
# line that crosses a refill must come out as reading it a character at a
# time made it: from a script file, from `.`, and from a pipe, which is
# read a byte at a time.  Each string is compared with one built in a loop.
# (awk gets its quote as sq: z/OS awk has no \x escapes.)
awk -v sq="'" 'BEGIN {
    for (i = 0; i < 9000; i++) w = w substr("abcdefghij", i % 10 + 1, 1)
    print "n=5"
    print "w=" w
    for (i = 0; i < 9; i++) q = q (i ? "\n" : "") substr(w, 1, 1000)
    print "q=" sq q sq
    print "l1=$LINENO"
    print "#" w
    print "d=\"" substr(w, 1, 4500) "${n}" substr(w, 1, 4500) "\""
    print "IFS= read -r h <<EOF"
    print w
    print "EOF"
    print "IFS= read -r h2 <<EOF"
    print substr(w, 1, 8190) "$n"
    print "EOF"
    print "IFS= read -r h3 <<" sq "EOF" sq
    print substr(w, 1, 8190) "$n"
    print "EOF"
    print "v=" substr(w, 1, 5000) "/xyz:" substr(w, 1, 5000)
    print "r=\"${v/" substr(w, 1, 4990) "\\/x/_}\""
    print "l2=$LINENO"
}' >gen.sh
cat >check.sh <<'EOF'
rep() {
    s= i=0
    while [ $i -lt $1 ]; do s=${s}abcdefghij; i=$((i + 1)); done
}
rep 900; w2=$s
rep 100; c=$s q2=$s
for i in 2 3 4 5 6 7 8 9; do q2="$q2
$c"; done
rep 450; half=$s
[ "$w" = "$w2" ] && echo "word ${#w} same"
[ "$q" = "$q2" ] && echo "single-quoted ${#q} same"
[ "$d" = "${half}5$half" ] && echo "double-quoted ${#d} same"
[ "$h" = "$w2" ] && echo "here-doc line ${#h} same"
echo "here-doc ${#h2} ends ${h2#"${h2%?}"}; quoted ${#h3} ends ${h3#"${h3%??}"}"
echo "pattern ${#v} -> ${#r}: ${r%"${r#???????????????}"}"
echo "lines $l1 $l2"
EOF
# One script, built with builtins only (z/OS `cat` would convert it).
while IFS= read -r line; do printf '%s\n' "$line"; done <gen.sh >all.sh
while IFS= read -r line; do printf '%s\n' "$line"; done <check.sh >>all.sh
echo "script file:"
$TSH all.sh
echo "dot:"
$TSH -c '. ./gen.sh; . ./check.sh'
echo "pipe:"
while IFS= read -r line; do printf '%s\n' "$line"; done <all.sh | $TSH
