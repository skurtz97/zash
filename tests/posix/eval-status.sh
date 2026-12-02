# POSIX eval builtin: empty/whitespace arguments return 0, status
# propagation, control flow inside eval, and command eval on error.
false
eval
echo "empty=$?"

false
eval "" "   "
echo "blank=$?"

eval 'echo hi; false'
echo "cmd=$?"

f() {
    eval 'return 42'
    echo "never"
}
f
echo "ret=$?"

for x in 1 2 3; do
    echo "loop=$x"
    if [ "$x" = 2 ]; then eval 'break'; fi
done

# command eval must not abort a non-interactive script on syntax error.
command eval 'if' 2>/dev/null
st=$?
[ "$st" -ne 0 ] && echo "syntax-err-nonzero"
echo "survived"
