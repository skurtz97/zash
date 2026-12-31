# POSIX 2.7.4: the word that follows << is not subject to any expansion, and
# only quote removal forms the delimiter.  zash used to expand it, so `<<$EOF`
# was a syntax error ("bad here-document delimiter") and `<<$(...)` ran the
# substitution, whose output then became the delimiter.
#
# Every line here is also what bash prints, except where a comment says
# otherwise.  No substitution below ever runs: each terminator is the
# delimiter as written, so the document ends and nothing in it is expanded.

EOF=not-this
HOME=X

# 1. Unquoted delimiters: the word as written, and the body is expanded
cat <<$EOF
one: home=$HOME
$EOF
cat <<${EOF}
two: home=$HOME
${EOF}
cat <<${EOF:-a b}
three: home=$HOME
${EOF:-a b}

# 2. A command substitution in the delimiter is not run, and the script is
#    not rejected.  The marker is never created.
cat <<$(touch ran-marker)
four: home=$HOME
$(touch ran-marker)
cat <<`touch ran-marker`
five: home=$HOME
`touch ran-marker`
if [ -e ran-marker ]; then echo "marker: created"; else echo "marker: not created"; fi

# 3. Arithmetic, nesting, and a closer inside quotes
cat <<$((1+2))
six: home=$HOME
$((1+2))
cat <<$(echo $(echo b))
seven: home=$HOME
$(echo $(echo b))
cat <<$(echo ")")
eight: home=$HOME
$(echo ")")
cat <<$(echo `echo z`)
nine: home=$HOME
$(echo `echo z`)
cat <<$(echo a)b
ten: home=$HOME
$(echo a)b

# 4. Quoting any part of the delimiter quotes the whole body
cat <<"$EOF"
eleven: home=$HOME
$EOF
cat <<\E\O\F
twelve: home=$HOME
EOF
cat <<E"O"F
thirteen: home=$HOME
EOF
cat <<'$EOF'
fourteen: home=$HOME
$EOF
cat <<"$(echo a)"
fifteen: home=$HOME
$(echo a)

# 5. Quote removal still applies
cat <<a\*b
sixteen: `echo backquote`
a*b
cat <<"a b"
seventeen: $HOME
a b
cat <<'EOF'
eighteen: $HOME
EOF

# 6. A line continuation inside a substitution is removed before the word is
#    formed (POSIX 2.2.1: backslash-newline goes before tokenization), so the
#    delimiter is the joined text.  Before the fix the document did not end
#    there and every line below became body text, so `touch` would never run.
cat <<$(echo a\
b)
nineteen: home=$HOME
$(echo ab)
touch cont-marker
if [ -e cont-marker ]; then echo "cont: ran"; else echo "cont: did not run"; fi
rm -f cont-marker

# 7. The same inside an old backquote.
cat <<`echo a\
b`
twenty: home=$HOME
`echo ab`

# 8. The same inside double quotes; single quotes keep it, which is what
#    tests/zash/heredoc-delim-edge.sh measures.
cat <<$(echo "a\
b")
twentyone: home=$HOME
$(echo "ab")

# 9. An old backquote keeps its escapes as written: the delimiter is
#    `echo \$HOME`, not `echo $HOME`.
cat <<`echo \$HOME`
twentytwo: home=$HOME
`echo \$HOME`
echo "done"