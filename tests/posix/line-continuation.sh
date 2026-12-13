# POSIX removes backslash-newline before tokenizing, so it may split
# operators and parameter expansions (FreeBSD parser/line-cont*).
case x in
x\
) ;\
; *) echo wrong
esac &\
& echo 'and-and' |\
| echo never
v=abcd
echo "$\
v.$\
{v}.${\
v}.${v\
}"
set -- a b c d e f g h i j
echo "${1\
0\
}" "${#\
v}" "${v\
%\
%\
c*}"
echo "$(\
(
1\
+ 1)\
)"
w=`printf %s 'a\
b'`
echo "$w"
cat <\
<\
-\
E\
O\
F
	heredoc
EOF
echo x >\
/dev/null && echo redirect
printf 'echo piped;\\\n echo two &\\\n& echo three\n' | $TSH
