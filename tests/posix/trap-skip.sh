# A trap action runs in full while a return is under way, and a return in
# the action is the function's (FreeBSD builtins/trap11, trap12).
$TSH -c 'trap "printf trap; echo ped" USR1; f() { return $(kill -USR1 $$); }; f; echo " status $?"'
f() {
    trap 'return 42' USR1
    kill -USR1 $$
    return 3
}
f
echo "return in trap: $?"
trap - USR1
# Only an unsigned decimal integer first operand means "reset"
# (FreeBSD builtins/trap2).
trap -- '0 ' USR1
t=$(trap)
echo "$t" | grep USR1
trap - USR1
# The background job's SIGINT is ignored by the shell, not on entry, so
# the job may still trap or reset it (FreeBSD builtins/trap13, trap14).
{
    trap 'exit 7' INT
    $TSH -c 'kill -INT $PPID'
    exit 3
} &
wait $!
echo "trapped INT in background: $?"
{
    trap - INT
    $TSH -c 'kill -INT $PPID'
    exit 3
} &
wait $!
r=$?
[ "$r" -gt 128 ] && echo "reset INT in background: $(kill -l $r)"
# A trapped signal that arrives while wait's redirection opens a FIFO
# still makes wait return over 128 (FreeBSD builtins/wait4, wait5).
mkfifo fifo1
trapped=
trap trapped=1 QUIT
{ kill -QUIT $$; sleep 1; exit 4; } >fifo1 &
wait $! <fifo1
r=$?
[ "$r" -gt 128 ] && [ -n "$trapped" ] && echo "wait interrupted by QUIT: ok"
wait
