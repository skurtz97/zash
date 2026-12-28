# A trapped signal interrupts `wait` even if it arrives after the shell has
# looked for one and before waitpid() blocks.  The shell used to sleep until
# the job ended, return the job's status and only then run the trap.
# tools/waitrace.c sends the signal at that very point, once for each
# waitrace.PID file.
lib=$(command -v fdstat) || exit 77
lib=${lib%/*}/waitrace.so
[ -f "$lib" ] || { echo "no $lib"; exit 1; }

cat >race <<'EOF'
trap 'echo trap' USR1
report() {
    [ -f "waitrace.$$" ] && echo "$1: no signal was sent"
    if [ "$2" -gt 128 ]; then
        echo "$1: interrupted by $(kill -l "$2")"
    else
        echo "$1: missed the signal, status $2"
    fi
}
(sleep 1; exit 4) &
wait $! >waitrace.$$
report "wait pid" $?
wait $!
echo "wait again: $?"

(sleep 1; exit 5) &
wait >waitrace.$$
report "wait" $?
wait

# Under `time` the shell calls wait4() instead.
(sleep 1; exit 6) &
{ time wait $! >waitrace.$$; } 2>/dev/null
report "time wait" $?
wait
EOF
LD_PRELOAD=$lib "$TSH" race
