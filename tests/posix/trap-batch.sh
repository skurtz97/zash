# Batched signal setup/reset (sys_sigaction_set / BPX4SA2 __sigactionset):
# multi-signal trap set/ignore/reset, uncatchable KILL in batch, subshell reset,
# and async background ignore.

# 1. Multi-signal trap catch.
n=0
trap 'n=$((n + 1)); echo "caught:$n"' USR1 USR2
kill -USR1 $$
kill -USR2 $$
echo "after_catch:$n"

# 2. Multi-signal ignore.
trap '' USR1 USR2
kill -USR1 $$
kill -USR2 $$
echo "after_ignore:ok"

# 3. Uncatchable KILL alongside USR1 must not abort the batch (__SSET_IGINVALID).
trap 'echo should_not_run' USR1
trap '' KILL USR1 2>/dev/null
kill -USR1 $$
echo "after_kill_batch:ok"

# 4. Multi-signal reset back to default (verify in a child process).
trap - USR1 USR2
("$TSH" -c 'kill -USR1 $$; echo should_not_reach'; exit $?) 2>/dev/null
st=$?
[ "$st" -gt 128 ] && echo "reset_killed:yes" || echo "reset_killed:no($st)"

# 5. Subshell reset: multiple trapped signals reset to DFL, ignored stays IGN,
#    and $(trap) still prints parent traps.
trap 'echo parent_u1' USR1
trap 'echo parent_u2' USR2
trap 'echo parent_hup' HUP
trap '' QUIT
saved=$(trap)
printf '%s\n' "$saved" | grep -c 'parent_u'
(
    "$TSH" -c 'kill -QUIT $$; echo subshell_quit_ignored:ok'
    "$TSH" -c 'kill -USR2 $$; echo subshell_should_not_reach'
    exit $?
) 2>/dev/null
st=$?
[ "$st" -gt 128 ] && echo "subshell_usr2_dfl:yes" || echo "subshell_usr2_dfl:no($st)"
trap - USR1 USR2 HUP QUIT

# 6. Background async ignore allows explicit trap - INT inside the child.
{
    trap - INT
    echo "bg_ok"
} &
wait
