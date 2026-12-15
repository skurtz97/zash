# Interactive: job control.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END' |
send sleep 30\r
wait 0.3
send \x1a
expect Stopped
send jobs\r
expect sleep 30
send bg\r
send jobs\r
expect Running
send fg\r
wait 0.3
send \x03
wait 0.2
send echo after=$?\r
expect after=130
send sleep 0.2 &\r
wait 0.6
send \r
expect Done
send cat | wc -l\r
wait 0.2
send a\rb\r\x04
expect 2
# a stopped pipeline is one job
send sleep 31 | sleep 32\r
wait 0.3
send \x1a
expect Stopped
send sleep 33 &\r
send jobs\r
expect sleep 33
# On one line: a job that dies before the next prompt is reported there
# (z/OS is quick enough to), one reaped by wait is not.
send kill %1 %2; wait\r
send jobs\r
# ^C during a compound command abandons the rest of the line
send sleep 30; echo not-run\r
wait 0.3
send \x03
wait 0.2
send echo st=$?\r
expect st=130
# a subshell is a job too
send (sleep 34)\r
wait 0.3
send \x1a
expect Stopped
send exit\r
expect stopped jobs
send kill %1; wait\r
send set +m; sleep 0.1 & wait; echo no-monitor\r
expect no-monitor
send exit\r
END
    sed 's/^\(\[[0-9]*\]\) [0-9][0-9]*$/\1 PID/'
