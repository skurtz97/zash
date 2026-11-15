# Here-documents.
x=val
cat <<EOF
plain $x `echo bq` $(echo sub) \$x \\ \` "q" 'q'
EOF
cat <<'EOF'
quoted $x `echo bq` \$x
EOF
cat <<"E O F"
spaces in delimiter $x
E O F
cat <<-EOF
	tabs stripped $x
		two tabs
	EOF
cat <<E1; cat <<E2
first
E1
second
E2
cat <<EOF | tr a-z A-Z
piped $x
EOF
f() { cat <<EOF
in function $1
EOF
}
f arg
cat <<EOF
EOF
echo "after empty"
cat <<EOF
line with \
continuation
EOF
while read -r l; do echo "read: $l"; done <<EOF
one
two
EOF
cat <<EOF >out; cat out
to file
EOF
cat <<\EOF
backslash-quoted $x
EOF
y=$(cat <<EOF
in cmdsub $x
EOF
); echo "$y"
cat <<EOF
$((1 + 2)) ${x%l}
EOF
if true; then cat <<EOF
in if
EOF
fi
cat <<EOF
EOFnot the end
 EOF
EOF
