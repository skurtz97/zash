seq() { awk "BEGIN { for (i = $1; i <= $2; i++) print i }"; }
echo $(echo a) `echo b` "$(echo 'c  d')" $(echo 'e  f')
x=$(printf 'trail\n\n\n'); echo "[$x]"
x=$(printf '\n\nlead'); echo "[$x]"
echo "$(echo "nested $(echo "deep $(echo est)")")"
echo `echo \`echo bq-nested\``
echo "`echo "dq in bq"`"
echo $(false; echo $?) $(true; echo $?)
x=$(exit 4); echo $?
x=$(true) y=$(exit 5); echo $?
echo $(exit 6) ; echo $?
: $(exit 7); echo $?
echo "$(for i in 1 2; do echo $i; done)"
echo $(case x in x) echo case-in-sub;; esac)
echo $( (echo subshell) )
echo $(echo a; echo b) | tr ' ' -
v=outer; echo $(v=inner; echo $v) $v
echo $(cd /; pwd) ; pwd | grep -c /
echo "$(echo 'a"b')" "$(echo "a'b")" "$(echo 'a\b')" `echo 'a\\b'`
echo $(echo \$HOME) `echo \$HOME | cut -c1`
n=$(seq 1 3000 | wc -l); echo $n
big=$(seq 1 20000); echo ${#big}
echo $(cat <<E
heredoc in sub
E
)
echo ")" $(echo ")") "$(echo ")")" $(echo '(')
echo $(echo a # comment
)
echo $(f() { echo fn; }; f)
f() { echo "$(echo in-f $1)"; }; f arg
echo $(echo one) $(echo two) $(echo three)
x=$(echo a)$(echo b); echo $x
echo "$(printf 'x\ty')"
echo a$(:)b "a$(true)b"
echo $(( $(echo 3) + $(echo 4) ))
echo $(read l <<E; echo $l
from-heredoc
E
)
echo $(</dev/null) end
echo x > file; echo $(cat file) "$(cat < file)"
echo $(echo $(echo $(echo $(echo deep))))
