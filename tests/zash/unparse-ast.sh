# unparse.c: typeset -f prints [[ ! ... && ... ]] (CN_NOT, CN_STRING), time
# and time -p (N_TIME), background & (N_BG), a nested function (N_FUNC),
# case ;& fall-through, and a single quote inside a quoted word.  The text
# is checked whole, then parsed again: printing that must give the same
# text, and the re-parsed functions must still run.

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

def=$(typeset -f ast_demo)
printf '%s\n' "$def"
unset -f ast_demo
eval "$def"
if [ "$(typeset -f ast_demo)" = "$def" ]; then
    echo round-trip=ok
else
    echo "round-trip=differs: $(typeset -f ast_demo)"
fi

# Run the re-parsed function (time's report, on stderr, varies): the
# background subshell prints, then ;& falls through from a) into b).
ast_demo 2>/dev/null
inner_fn b

sq_fn() {
    echo 'can'\''t'
}
sq_def=$(typeset -f sq_fn)
unset -f sq_fn
eval "$sq_def"
sq_fn
