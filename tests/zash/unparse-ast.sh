# unparse.c AST printing via typeset -f across all node and cond kinds.

ast_demo() {
    if [[ ! -z foo && bar ]]; then
        time -p :
        time :
    fi
    (echo "it's ok") &
    wait
    inner_fn() {
        case $1 in
            a) echo A ;&
            b) echo B ;;
        esac
    }
    inner_fn a
}

# Print definition, verify key unparsed constructs, and re-eval via eval.
def=$(typeset -f ast_demo)
case "$def" in
    *"[[ ( ! -z foo && bar ) ]]"*) echo "cond-not-str=ok" ;;
    *) echo "cond-not-str=fail" ;;
esac
case "$def" in
    *"time -p :"*) echo "time-p=ok" ;;
    *) echo "time-p=fail" ;;
esac
case "$def" in
    *"time :"*) echo "time=ok" ;;
    *) echo "time=fail" ;;
esac
case "$def" in
    *"&"*) echo "bg=ok" ;;
    *) echo "bg=fail" ;;
esac
case "$def" in
    *"inner_fn()"*) echo "nested-func=ok" ;;
    *) echo "nested-func=fail" ;;
esac

# Single-quote escaping inside unparsed words (`'\''`).
sq_fn() {
    echo 'can'\''t'
}
sq_def=$(typeset -f sq_fn)
unset -f sq_fn
eval "$sq_def"
sq_fn
