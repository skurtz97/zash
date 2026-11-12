echo "$0" | grep -c misc
a=1 b=2; echo $a $b
a=x$a; echo $a
a='with space'; b=$a; echo "$b"
a=~; [ "$a" = "$HOME" ] && echo tilde-assign
echo ~ | grep -c "^$HOME\$"
[ ~/x = "$HOME/x" ] && echo tilde-slash
echo "~" '~' a~ | cat
p=a:~:b; [ "$p" = "a:$HOME:b" ] && echo tilde-colon
x=1 y=$x; echo "[$y]"
unset a b; a=${b:=dflt}; echo $a $b
v=1; v=2 true; echo $v
v=3 :; echo $v
IFS=x; echo axb; unset IFS
: <<E
ignored
E
echo; echo ';' "&&" '|' \; \& \| \< \> \( \)
echo a;echo b&&echo c||echo d
(echo paren);(echo paren2)
{ echo brace;}
if true;then echo semi;fi
echo $- | grep -c e
echo "${0##*/}"
x='$y'; y=expanded; eval echo $x
long=$(printf '%01000d' 0); echo ${#long}
set -- 1 2 3 4 5 6 7 8 9 10 11; echo $10 ${10} ${11}
echo "$@" | wc -w | tr -d ' '
unset HOME; echo ~ ; HOME=/h; echo ~
echo a	b   c
echo {a,b} {} { }
echo -- - | wc -c | tr -d ' '
false; echo $? $?
echo ${#}; echo ${?}; echo ${-} >/dev/null
sh -c 'exit 42'; echo $?
exit 7
