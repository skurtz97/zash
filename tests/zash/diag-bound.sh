# A diagnostic is bounded (util.c, vwarn()): 2048 bytes of its text, "...",
# and the last 1000.  A message can go into a pipe the shell itself reads
# only afterwards ($( ), a pipeline stage that never started), and one
# larger than the pipe used to block the shell for good.  The end of the
# message, where the reason is, survives.
n=$(awk 'BEGIN { for (i = 0; i < 70000; i++) printf "/a" }')
x=$($n 2>&1)
echo "spawn failure in \$( ): status $?, bounded: $([ ${#x} -lt 4096 ] && echo yes)"
m=$(awk 'BEGIN { for (i = 0; i < 70000; i++) printf "a" }')
x=$($m 2>&1)
echo "not found in \$( ): status $?, bounded: $([ ${#x} -lt 4096 ] && echo yes)"
case $x in *aaa...aaa*': not found') echo "  start, ..., end" ;; *) echo "  shape: ${#x}" ;; esac
x=$($m 2>&1 | cat)
echo "not found in a stage: bounded: $([ ${#x} -lt 4096 ] && echo yes)"
x=$(cat 2>&1 <"$n")
echo "redirection: status $?, bounded: $([ ${#x} -lt 4096 ] && echo yes)"
# The bounds count a control character as the two bytes it is shown as
# (^A), so a name made of them is held to the same size.  It once came
# to 6 KiB, more than a one-page pipe holds.
c=$(awk 'BEGIN { for (i = 0; i < 3000; i++) printf "%c", 1 }')
x=$("$c" 2>&1)
echo "control characters: status $?, bounded: $([ ${#x} -lt 4096 ] && echo yes)"
