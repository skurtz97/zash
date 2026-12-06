# ${x#...}, ${x##...}, ${x%...} and ${x%%...} with a pattern that is `*`
# and a literal, or a literal and `*`.  zash finds the literal directly
# for these (expand.c, trim_literal()) instead of matching the pattern at
# every cut, so each case is checked against the general matcher's
# answer: no match, the literal at either end, repeated and overlapping
# occurrences, an empty value, and quoted pattern characters, which go
# the general way.
show() { printf '[%s]' "$@"; echo; }
p=/usr/local/lib/libexample.so.1.2.3
show "${p##*/}" "${p#*/}" "${p%/*}" "${p%%/*}"
show "${p##*.}" "${p#*.}" "${p%.*}" "${p%%.*}"
show "${p#/usr*}" "${p##/usr*}" "${p%*.3}" "${p%%*.3}"
show "${p#*nomatch}" "${p##*nomatch}" "${p%nomatch*}" "${p%%nomatch*}"
show "${p#nomatch*}" "${p##nomatch*}" "${p%*nomatch}" "${p%%*nomatch}"
x=aXbXc
show "${x#*X}" "${x##*X}" "${x%X*}" "${x%%X*}"
show "${x#*bX}" "${x%Xb*}" "${x#*aXbXc}" "${x%aXbXc*}" "${x#*aXbXcd}"
show "${x#a*}" "${x##a*}" "${x%*c}" "${x%%*c}" "${x#c*}" "${x%*a}"
x=aaaa
show "${x#*aa}" "${x##*aa}" "${x%aa*}" "${x%%aa*}"
show "${x#aaaaa*}" "${x%*aaaaa}" "${x#a*}" "${x%*a}"
x=
show "${x#*a}" "${x%a*}" "${x##*}" "${x%%*}" "${x#*}" "${x%*}" "${x#a*}"
x=abc
show "${x#*}" "${x##*}" "${x%*}" "${x%%*}"
x='a*b?c[d\e'
show "${x#*"*"}" "${x%"?"*}" "${x##*\[}" "${x%%\\*}" "${x#*[b]}"
