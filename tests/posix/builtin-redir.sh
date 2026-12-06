# Output redirections of builtins that only write (echo, printf, pwd,
# true, false, :).  zash opens the file and points the builtin's output
# at it instead of moving descriptor 1 (exec.c, run_writer()), so each
# case checks that the result is what moving it would give: where the
# output and the messages go, the order of redirections, a closed
# descriptor, noclobber, a failed redirection, and a special builtin.
show() { for f; do printf '%s: ' "$f"; tr '\n' '|' <"$f"; echo; done; }
echo one >f; echo two >>f; printf '%s\n' three four >>f; show f
echo out 2>&1 >g; show g
x=$( { echo to-stderr 1>&2 2>/dev/null; } 2>&1); echo "1>&2 2>/dev/null: $x"
x=$( { echo seen 2>&1 1>/dev/null; } 2>&1); echo "2>&1 1>/dev/null: [$x]"
echo closed >&- 2>/dev/null; echo ">&-: status $?"
echo kept 2>&-; echo "2>&-: status $?"
printf '%d\n' abc >h 2>e; echo "printf error: status $?, message $(test -s e && echo in e)"; show h
pwd >p; [ "$(cat p)" = "$(pwd)" ] && echo "pwd >p: same"
false >q; echo "false >q: status $?, q $(test -e q && echo exists)"
: >r; echo ": >r: $(test -e r && test ! -s r && echo empty file)"
set -C
echo first >c; { echo second >c; } 2>/dev/null; echo "noclobber: status $?"; show c
echo forced >|c; show c
set +C
{ echo lost >/nonexistent/dir/f; } 2>/dev/null; echo "missing dir: status $?"
exec 3>three; echo via3 >&3; echo also 1>&3; exec 3>&-; show three
(: >/nonexistent/dir/f) 2>/dev/null; echo "special builtin, failed redirection: status $?"
