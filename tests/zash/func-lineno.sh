# $FUNC_LINENO counts lines from the running function's definition, which
# is line 1, as $LINENO does in dash and FreeBSD sh.  Outside a function,
# and in a . file, it is the file's line, the same as $LINENO.
echo "top: $FUNC_LINENO $LINENO"
f() {
    echo "f, line 2 of f: $FUNC_LINENO, line 6 of the file: $LINENO"
    g
    echo "f again, line 4: $FUNC_LINENO"
}
g() { echo "g, line 1 of g: $FUNC_LINENO"; }
f
echo "back at the top: $FUNC_LINENO $LINENO"
function k {
    echo "function k, line 2: $FUNC_LINENO"
}
k
h() {
    eval 'echo "eval on line 2 of h: $FUNC_LINENO"'
    . ./dotf
    echo "after the . file, line 4 of h: $FUNC_LINENO"
}
printf 'echo "line 1 of the . file: $FUNC_LINENO"\nd() {\n  echo "d from the . file, line 2: $FUNC_LINENO"\n}\n' >dotf
h
d
eval 'e() {
    echo "e defined by eval, line 2: $FUNC_LINENO"
}'
e
r() {
    if [ "$1" -gt 0 ]; then
        r $(($1 - 1))
    fi
    echo "r $1, line 5: $FUNC_LINENO"
}
r 1
t() {
    trap 'echo "USR1 trap, kill on line 3 of t: $FUNC_LINENO"' USR1
    kill -USR1 $$
    trap - USR1
}
t
echo "end: $FUNC_LINENO $LINENO"
