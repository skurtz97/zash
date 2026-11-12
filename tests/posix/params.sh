unset u; e=; s=val
echo "[${u-d}] [${u:-d}] [${e-d}] [${e:-d}] [${s-d}] [${s:-d}]"
echo "[${u+a}] [${u:+a}] [${e+a}] [${e:+a}] [${s+a}] [${s:+a}]"
echo "[${u=one}] [$u] [${e:=two}] [$e] [${s:=no}]"
echo "${#s} ${#e} ${#}"
p=/usr/local/lib/libfoo.so.1.2
echo "${p%.*} ${p%%.*} ${p#*/} ${p##*/} ${p%/*}"
echo "${p#/usr} ${p%"${p#??????}"} ${p##*[.]}"
f="a*b"
echo "${f%\*b}" "${f#a\*}" "${f%"*b"}"
set -- one two three
echo "$1 $2 $3 ${3} $# $* $@"
echo "${1}0 ${10-unset10}"
x=abc; echo ${x}def "${x:-}" ${y:-"a b"} ${y:-a b}
echo "${u2:-$(echo sub)}" "${u2:-`echo bq`}" "${u2:-$((1+2))}"
(echo "${nope?custom message}") 2>&1 | sed 's/^.*nope/nope/'
echo "status $?"
(: "${nope2:?}") 2>/dev/null; echo "status $?"
echo "$$" | grep -c '^[0-9][0-9]*$'
true; echo $?; false; echo $?
echo "${s#v}" "${s%l}" "${s#x}" "${s##}" "${s%%*}"
v='a/b/c'; echo "${v%%/*}" "${v##*/}" "${v#*/}" "${v%/*}"
set --; echo "[$*] [$@] $#"
echo "${HOME:+homeset}"
