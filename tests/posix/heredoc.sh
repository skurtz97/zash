seq() { awk "BEGIN { for (i = $1; i <= $2; i++) print i }"; }
x=val
cat <<EOF
plain $x $(echo cmd) $((1+1)) `echo bq`
  indented \$x \\ \` "quotes" 'single'
EOF
cat <<'EOF'
quoted $x $(echo cmd) \n
EOF
cat <<\EOF
bs $x
EOF
cat <<-EOF
	tabbed $x
		two
	EOF
cat <<"E O F"
spaced delim $x
E O F
cat <<A; cat <<B
first
A
second
B
cat <<EOF | tr a-z A-Z
upper
EOF
while read l; do echo "[$l]"; done <<EOF
l1
l2
EOF
f() { cat <<EOF
in function $1
EOF
}
f arg
cat <<EOF
line\
continued
EOF
cat <<EOF

blank above
EOF
if true; then cat <<EOF
in if
EOF
fi
x=$(cat <<EOF
in cmdsub
EOF
)
echo "$x"
cat <<EOF >out; cat out
to file
EOF
cat <<EOF
$x
"$x"
'$x'
EOF
cat <<EOF
$(echo "a
b")
EOF
big=$(seq 1 3000)
cat <<EOF | wc -l | tr -d ' '
$big
EOF
cat <<EOF && echo after-and
and-list
EOF
cat <<'E1' <<'E2'
one (ignored)
E1
two (wins)
E2
cat <<EOF
unterminated is ok at end of file
