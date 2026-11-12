seq() { awk "BEGIN { for (i = $1; i <= $2; i++) print i }"; }
r() { printf "$1" | { shift; "$@"; }; }
r 'a b c\n' eval 'read x; echo "[$x]"'
r 'a b c\n' eval 'read x y; echo "[$x] [$y]"'
r 'a b c\n' eval 'read x y z w; echo "[$x] [$y] [$z] [$w]"'
r '  a   b   \n' eval 'read x y; echo "[$x] [$y]"'
r 'a:b:c\n' eval 'IFS=: read x y; echo "[$x] [$y]"'
r 'a::c\n' eval 'IFS=: read x y z; echo "[$x] [$y] [$z]"'
r ':a:\n' eval 'IFS=: read x y z; echo "[$x] [$y] [$z]"'
r 'a b:c d\n' eval 'IFS=: read x y; echo "[$x] [$y]"'
r ' a b \n' eval 'IFS= read x; echo "[$x]"'
r 'a\\ b c\n' eval 'read x y; echo "[$x] [$y]"'
r 'a\\\nb\n' eval 'read x; echo "[$x]"'
r 'a\\ b\n' eval 'read -r x y; echo "[$x] [$y]"'
r 'a\\tb\n' eval 'read -r x; echo "[$x]"'
r 'l1\nl2\nl3\n' eval 'read a; read b; read c; read d; echo "$? [$a$b$c] [$d]"'
r 'partial' eval 'read a; echo "$? [$a]"'
r '' eval 'read a; echo "$? [$a]"'
r '\n' eval 'read a; echo "$? [$a]"'
r 'one\ntwo\n' eval 'while read l; do echo "<$l>"; done'
r 'k=v\n' eval 'IFS== read k v; echo "$k -> $v"'
r 'a b\n' eval 'read x x2 <&0; echo "$x2"'
r 'data\n' eval 'f() { read v; }; f; echo "[$v]"'
r '1 2 3 4 5\n' eval 'read a b; echo "[$b]"'
r 'a  b  \n' eval 'read a b; echo "[$b]"'
r 'a:b:c:\n' eval 'IFS=: read a b; echo "[$b]"'
r 'a:b:c::\n' eval 'IFS=: read a b; echo "[$b]"'
r 'trail \\\n' eval 'read a; echo "$? [$a]"'
echo "from file" >rf; read v <rf; echo "[$v]"
read v </dev/null; echo "devnull $? [$v]"
{ read a; read b; } <<E
first
second
E
echo "$a $b"
while IFS= read -r line; do echo "|$line|"; done <<'E'
  keep  spaces  
back\slash
E
seq 1 3 | while read n; do echo $((n*n)); done
printf 'a\nb\n' | (read x; cat)
printf 'q\nr\ns\n' | { read x; read y; echo $y; cat; }
