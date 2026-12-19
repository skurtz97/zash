# z/OS: _TAG_REDIR_IN, _TAG_REDIR_OUT and _TAG_REDIR_ERR, as /bin/sh
# documents them (docs/tagging.md, rules V1 to V5).
. "$TESTS/tools/taglib.sh"
each_mode

flag() { set -- $(tagof "$1"); echo $1; }
# V1: the text flag, for output and for error.
for v in TXT:t txt:t BIN:m bin:m; do
    for w in builtin ibm; do
        rm -f f; _TAG_REDIR_OUT=${v%:*}; put $w >f; unset _TAG_REDIR_OUT
        is "V1 OUT=$v $w" ${v#*:} "$(flag f)"
        is "V1 OUT=$v $w bytes" "$(own $w)" "$(raw f)"
        rm -f f; _TAG_REDIR_ERR=${v%:*}; { put $w >&2; } 2>f; unset _TAG_REDIR_ERR
        is "V1 ERR=$v $w" ${v#*:} "$(flag f)"
    done
done
# Each for its own stream only.
rm -f f; _TAG_REDIR_ERR=BIN; put builtin >f; unset _TAG_REDIR_ERR; is "V1 ERR, not OUT" t "$(flag f)"
rm -f f; _TAG_REDIR_OUT=BIN; { put builtin >&2; } 2>f; unset _TAG_REDIR_OUT; is "V1 OUT, not ERR" t "$(flag f)"

# V2: what is tagged already keeps its tag.
mk f IBM-1047 "$oct_e"
_TAG_REDIR_OUT=BIN; put ibm >>f; unset _TAG_REDIR_OUT
is "V2 BIN >>tagged" "t IBM-1047" "$(tagof f)"

# V3: how long a setting lasts, and whom it reaches.
rm -f f g; _TAG_REDIR_OUT=BIN /bin/echo x >f; /bin/echo x >g
is "V3 prefix, the command" m "$(flag f)"; is "V3 prefix, the next one" t "$(flag g)"
rm -f f g; (_TAG_REDIR_OUT=BIN; echo x >f); echo x >g
is "V3 subshell" m "$(flag f)"; is "V3 after it" t "$(flag g)"
rm -f f; export _TAG_REDIR_OUT=BIN; "$TSH" -c 'echo x >f'; unset _TAG_REDIR_OUT
is "V3 exported" m "$(flag f)"
for v in '' nonsense; do
    rm -f f; _TAG_REDIR_OUT=$v; echo x >f; unset _TAG_REDIR_OUT
    is "V3 '$v' is as unset" "t ISO8859-1" "$(tagof f)"
done

# V4: input.
mk t819 ISO8859-1 "$oct_a"; mk t1047 IBM-1047 "$oct_e"
mk u1047 none "$oct_e"; mk u819 none "$oct_a"
hex() { /bin/od -An -v -tx1 | tr -d ' \n' | tr '[:upper:]' '[:lower:]'; }
for f in t819 u819; do
    is "V4 BIN <$f" $A "$(_TAG_REDIR_IN=BIN; hex <$f)"
    is "V4 BIN <$f, prefix" $A "$(_TAG_REDIR_IN=BIN /bin/od -An -v -tx1 <$f | tr -d ' \n' | tr '[:upper:]' '[:lower:]')"
done
for f in t1047 u1047; do is "V4 BIN <$f" $E "$(_TAG_REDIR_IN=BIN; hex <$f)"; done
for f in t819 t1047; do
    is "V4 TXT <$f ibm" '[a]' "$(_TAG_REDIR_IN=TXT; /bin/cat <$f)"
    is "V4 TXT <$f builtin" '[a]' "$(_TAG_REDIR_IN=TXT; read x <$f; echo "$x")"
done
is "V4 TXT has no effect on untagged data" $A "$(_TAG_REDIR_IN=TXT; hex <u819)"

# V5: a pipe.
_TAG_REDIR_OUT=TXT
for w in builtin ibm; do is "V5 TXT $w | ibm" '[a]' "$(put $w | _BPXK_AUTOCVT=ON /bin/cat)"; done
unset _TAG_REDIR_OUT
summary
