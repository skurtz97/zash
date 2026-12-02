# Command substitution: newline stripping, nesting, and backticks.
p() { printf '%s\n' "$*"; }
x=$(printf 'a\n\n\n');    p "strip: [$x]"
y=$(printf '\n\n');       p "all-newlines: [$y]"
z=$(echo ")paren");       p "paren: [$z]"
p "nested: $(echo $(echo $(echo deep)))"
p "two: $(echo one) $(echo two)"
b=`echo back; echo tick`; p "backtick-multi: [$b]"
c=`echo \`echo inner\``;  p "backtick-nested: [$c]"
d=$(printf 'x\ty');       p "tab-kept: [$d]"
e=$(false);               p "status: $?"
f=$(echo a; echo b);      p "lines: [$f]"
g="$(echo sp)";           p "quoted: [$g]"
h=$(echo 'a  b');         p "inner-space: [$h]"
