trap 'echo exit-trap' EXIT
trap 'echo usr1' USR1; kill -USR1 $$; echo after-usr1
trap 'echo term' TERM; kill $$; echo after-term
trap - USR1; trap '' USR2; kill -USR2 $$; echo ignored-usr2
trap | grep -c TERM
(trap 'echo sub-exit' EXIT; echo in-sub)
(trap 'echo sub-int' INT; kill -INT $$ 2>/dev/null; :) ; echo "sub done"
trap 'echo hup; trap - HUP' HUP; kill -HUP $$; echo one-shot
f() { trap 'echo ret-in-trap' USR1; kill -USR1 $$; echo f-end; }; f
(trap 'exit 3' USR1; kill -USR1 $$; echo no) ; echo "trap-exit status: n/a"
(trap 'echo e1; exit 5' EXIT; exit 2); echo "exit-in-exit-trap $?"
(trap 'echo e2' EXIT; false); echo "exit trap keeps status $?"
(trap 'echo $?' EXIT; exit 9); echo $?
(trap 'echo sig-0' 0; :)
trap 'echo int' 2; kill -2 $$; echo after-int; trap - 2
sleep 5 & pid=$!; kill $pid; wait $pid; echo "killed $?"
sleep 0 & wait $!; echo "bg ok $?"
(exit 3) & wait $!; echo "bg status $?"
true & true & wait; echo "wait all $?"
wait 99999 2>/dev/null; echo "wait unknown $?"
kill -l >/dev/null; echo "kill -l $?"
kill -0 $$; echo "kill -0 $?"
echo last
