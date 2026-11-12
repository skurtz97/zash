seq() { awk "BEGIN { for (i = $1; i <= $2; i++) print i }"; }
x='a b'; y=
echo "${x:-"q r"}" "${y:-"q r"}" ${y:-"q  r"} ${y:-q  r}
echo "${y:-'single in dq'}" ${y:-'single  unq'}
echo "${y:-\$esc}" "${y:-a\}b}" ${y:-a\}b}
echo "${x#"a "}" "${x%' b'}" "${x#a\ }"
echo ${x+"$x"} "${x+$x}" | cat
z='*'; echo "${z}" ${z:+"$z"} "${y:-*}" | cat
echo "${x:+a  b}" ${x:+a  b} "${x:+"a  b"}"
set -- 'a b' 'c d'
for i in "$@"; do echo "[$i]"; done
for i in $@; do echo "[$i]"; done
for i in "$*"; do echo "[$i]"; done
for i in "pre $@ post"; do echo "[$i]"; done
for i in "${@}"; do echo "[$i]"; done
for i in ${1+"$@"}; do echo "[$i]"; done
for i in "${@:-none}"; do echo "[$i]"; done
set --; for i in "${@:-none}"; do echo "[$i]"; done
for i in "$@"; do echo no; done; echo "zero iterations"
a="$@"; echo "[$a]"
set -- x 'y z'; a="$@"; echo "[$a]"; a=$*; echo "[$a]"; a=$@; echo "[$a]"
IFS=:; a="$*"; echo "[$a]"; a=$*; echo "[$a]"; unset IFS
echo "$(echo "$(echo "a b")")"
echo '$(not run)' "\$(not run)" \$\(not run\)
echo "a\"b" "a\\b" "a\$b" "a\`b" "a\zb" 'a\b'
echo "\
continued"
e=''; echo a${e}b "a${e}b" a"$e"b ${e}a
set -- $e; echo $#; set -- "$e"; echo $#; set -- $e"" ; echo $#
set -- a$e; echo $#; set -- ${e:-}; echo $#; set -- "${e:-}"; echo $#
s='  x  '; set -- $s; echo "$# [$1]"; set -- "$s"; echo "$# [$1]"
set -- a b c; echo "${#}" "${#1}" "$#1" "${1}1"
echo "$1$2$3" "$1 $2" $1$2 "${1}${2}"
t=abc; echo ${t#a} ${t%c} ${t#?} ${t%?} ${t#*} ${t%*} ${t##*} ${t%%*}x
t=aXbXc; echo ${t%X*} ${t%%X*} ${t#*X} ${t##*X}
t='a/b.c/d.e'; echo ${t##*/} ${t%/*} ${t%.*} ${t%%.*} ${t#*.} ${t##*.}
t='[x]'; echo "${t#[}" "${t%]}" "${t#\[}"
t='a*b'; echo "${t#a*}" "${t#a\*}" "${t##a*}"
p='?'; t=abc; echo "${t#$p}" "${t#"$p"}"
echo "${#t}" ${#t} "${#p}"
u=; echo "${u:-}" "[${u:+x}]" "[${u-x}]" "[${u+x}]"
n=3; echo $((n)) $(($n)) $((${n})) $(( n + ${n} )) "$((n*2))"
echo $((1 + 1))$((2))a
: ${newv:=assigned}; echo $newv
: ${newv:=again}; echo $newv
echo ${unset1-${unset2-${unset3-deep}}}
echo ${unset1:-"${unset2:-'q'}"}
v='a b'; set -- ${v}c; echo $#:$1:$2
v="x  y"; echo $v "$v" $v$v "$v$v"
echo "a" "b"	"c"
echo a'b'"c"d
echo '' x ''; echo "" | wc -c | tr -d ' '
i=0; while [ $i -lt 300 ]; do i=$((i+1)); eval "v$i=$i"; done; echo $v1 $v150 $v300
f() { f2() { echo inner-defined; }; }; f; f2
deep() { [ $1 -eq 0 ] && echo bottom && return; deep $(($1-1)); }; deep 200
many=$(seq 1 2000); set -- $many; echo $# ${2000}
echo "$(printf '%s\n' "$@" | wc -l | tr -d ' ')"
