# $TSH is the shell under test.
$TSH -c 'echo c-string'
$TSH -c 'echo "$0 $1 $2 $#"' name a b
$TSH -c 'exit 5'; echo $?
$TSH -c 'false'; echo $?
$TSH -c 'echo a; echo b'
$TSH -c 'nonexistent_zz' 2>/dev/null; echo $?
$TSH -c 'echo "unterminated' 2>/dev/null; echo "syntax $?"
$TSH -c 'if true; then' 2>/dev/null; echo "syntax $?"
$TSH -c ')' 2>/dev/null; echo "syntax $?"
$TSH /nonexistent/script 2>/dev/null || echo "noscript fails"
echo 'echo from-stdin' | $TSH
echo 'echo "args $1 $2"' | $TSH -s x y
printf 'echo one\necho two\n' | $TSH
printf 'echo script-file $1\n' >sf.sh; $TSH sf.sh arg; $TSH ./sf.sh arg2
printf 'exit 3\necho no\n' >ex.sh; $TSH ex.sh; echo $?
printf 'echo no-trailing-newline' | $TSH
printf 'echo a\n\n\n# comment\necho b\n' | $TSH
$TSH -e -c 'false; echo no'; echo "-e $?"
$TSH -u -c 'echo $nope; echo no' 2>/dev/null; echo "-u $?"
$TSH -ec 'echo combined; false; echo no'; echo $?
$TSH -c 'echo $-' | grep -c c >/dev/null; echo "dash-c ok"
$TSH -x -c 'echo traced' 2>&1 | tr -d '+ '
$TSH -n -c 'echo no'; echo "-n $?"
$TSH -f -c 'echo *'
$TSH +e -c 'false; echo plus-e'
$TSH -c 'echo "$@"' zero one 'two three' | wc -w | tr -d ' '
$TSH -c 'trap "echo exit-trap" EXIT; exit 2'; echo $?
$TSH -c 'trap "echo exit-trap-exec" EXIT; echo last-command'
$TSH -c 'echo sub; (exit 4)'; echo $?
$TSH -c 'exec 2>/dev/null; nonexistent_yy; echo after'
printf 'foo() {\n echo multi\n}\nfoo\n' | $TSH
printf 'for i in 1 2\ndo\necho $i\ndone\n' | $TSH
printf 'cat <<E\nhere-stdin\nE\necho after\n' | $TSH
printf 'echo a &&\necho b\n' | $TSH
printf 'echo "multi\nline"\n' | $TSH
x=exported; export x; $TSH -c 'echo $x'
unset x; $TSH -c 'echo "[${x-unset}]"'
$TSH -c 'exit 256'; echo $?
$TSH -c 'kill -TERM $$'; echo "sig $?"
$TSH -c 'exit' ; echo "bare exit $?"
$TSH -c 'false; exit'; echo "exit keeps $?"
$TSH -c 'echo $PPID' | grep -c "^$$\$"
