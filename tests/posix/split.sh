n() { echo "$#:" "$@"; }
x='  a   b  c  '
n $x
n "$x"
IFS=:
x='a:b::c:'
n $x
x=':a:'
n $x
IFS=' :'
x='a : b:c  d::e'
n $x
IFS=
x='a b'
n $x
unset IFS
n $x
set -- 'a b' c ''
n "$@"
n $@
n "$*"
n $*
IFS=-; n "$*"; IFS=; n "$*"; unset IFS
n "x$@y"
set --
n "$@"
n "a$@"
n ''"$@"
set -- 1 2
n "$@$@"
e=
n $e
n "$e"
n a$e
IFS=,
v='a,b'; n $v "$v" ${v}
n $(echo 'p,q,r')
n "$(echo 'p,q,r')"
unset IFS
n $(printf 'a b\nc\td\n')
n ${zz-a b} "${zz-a b}" ${zz-"a b"} ${zz-'a b' c}
n $((1+1))$((2+2))
