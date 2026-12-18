# ${x:off:len}, ${x/p/r} and its //, /# and /% forms, and ${!x}, as bash
# and ksh93 have them.
v=hello.world
echo "${v:2}|${v:2:3}|${v: -5}|${v: -5:2}|${v:1:-1}|${v:99}|${v:2:0}|${v:1:}|"
i=1
echo "${v:i+1:${#v}-4}|${v:(-3)}"
v=a.b.c
echo "${v/./-}|${v//./-}|${v/#a/X}|${v/%c/X}|${v/./}|${v//[.]/}|${v//b*/Z}"
echo "${v/#/^}|${v/%/\$}|${v/#b/X}|${v/%b/X}|${v//x/y}|${v//}"
v=aaa
echo "${v//a/bb}|${v//?/x}|${v/a*/}|${v//"a"/q}|${v/'*'/s}"
v='a*b*c'
echo "${v//\*/+}|${v//'*'/-}|${v/\**/-}"
v='a b'
for w in ${v/ /:} "${v/ /_ _}"; do echo "<$w>"; done
set -- ab cb dd
echo "${@:2}|${@:2:1}|${@: -1}|${*:1:2}|${#}"
for w in "${@/b/X}"; do echo "[$w]"; done
echo "${*//d/Y}"
x=y y=z n=2
echo "${!x}|${!#}|${!n}|${!u}|${!u:-unset}"
p=name
: "${!p=val}"
echo "name=$name"
(echo "${!v}") 2>/dev/null || echo bad-name=$?
(v=abc; echo "${v:1:-3}") 2>/dev/null || echo negative=$?
(set -u; echo "${!u}") 2>/dev/null || echo nounset=$?
# ${!?}, ${!-w}, ${!=w} and ${!+w} are $! with an operator, as POSIX
# reads them, not an indirect $? or $- (FreeBSD expansion/question1.0).
(echo "${!?}") 2>/dev/null || echo no-bg=$?
echo "${!-none}|${!+set}|"
: &
[ "${!?}" = "$!" ] && [ "${!-x}" = "$!" ] && echo "bang=${!+set}"
wait
# Leading slash pattern, empty-string wildcard match, ternary offset,
# empty $@ slice, negative $@ length, and unparser round-trip of / and }.
v="a/b/c"; echo "${v////X}|${v///}|${v///b/Y}"
v=""; echo "${v/*/X}|${v//*/X}|${v/a/X}"
v="abcdef"; echo "${v:(1?2:3)}|${v:(0?1:2):2}"
set --; echo "empty-at:${@:0:0}"
set -- a b c; (echo "${@:1:-1}") 2>/dev/null || echo neg-at=$?
f() { echo ${v/\//X} "${v/'/'/X}" ${v/a\}b/X}; }
eval "$(typeset -f f)"
v='a/b a}b'; f
