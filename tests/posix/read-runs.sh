# The read builtin copies a line in runs between the bytes that need a
# look (the delimiter, a backslash), and records which bytes were escaped
# only once one is (builtin.c, b_read()).  Escapes early, late and
# absent, with and without -r, from a file and from a pipe.
long=aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa
printf '%s\n' "$long x\\ y z" "\\ lead mid" "a:b\\:c:d" 'tail\' "next line" "  spaced   out  " >in
{ read a b; echo "[$a][$b]"
  read a b; echo "[$a][$b]"
  IFS=: read a b c; echo "[$a][$b][$c]"
  read a; echo "[$a]"
  read a b; echo "[$a][$b]"; } <in
while read -r a b; do echo "[$a][$b]"; done <in
printf '%s\n' "$long x\\ y z" "p\\ q r" | { read a b; echo "[$a][$b]"; read a b; echo "[$a][$b]"; }
{ read a; read b; cat; } <in | tail -n 2
