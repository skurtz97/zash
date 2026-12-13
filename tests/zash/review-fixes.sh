# Bugs a review of #143 found in its own fixes.

# 1. A `.` file read inside a forkless $(f) is still read to the end after
#    the substitution forks (a function definition makes it fork).
{
	echo 'lib_f() { echo from-lib; }'
	i=0
	while [ $i -lt 300 ]; do
		echo "# padding line $i to take the file past one 4096-byte read"
		i=$((i + 1))
	done
	echo 'lib_g() { echo end-of-lib; }'
} > lib.sh
load() { . ./lib.sh; lib_f; lib_g; }
x=$(load)
echo "dot in \$(): $x"

# 2. A signal that arrives inside a trap action waits for the action, and
#    so does a wait in the action: it is not cut short.
trap 'echo usr2' USR2
trap 'kill -USR2 $$; sleep 1 & wait $!; echo "wait in action: $?"' USR1
kill -USR1 $$

# 3. A trapped signal ends an open of a FIFO that has no other end, and
#    the trap runs: 128 + the signal, no message.
mkfifo fifo
(
	trap 'echo "fifo open: trapped"; exit 3' TERM
	me=$(sh -c 'echo $PPID') # this subshell; $$ is the script
	{ sleep 1; kill -TERM "$me"; } &
	read -r line < fifo
	echo not-reached
)
echo "fifo subshell: $?"

# 4. A background command whose input is a FIFO opens its other
#    redirections once: set -C does not refuse the file it just created.
set -C
cat > new.log < fifo &
echo through-fifo > fifo
wait
set +C
cat new.log

# 5. $LINENO in eval inside a function from a sourced file is not negative.
printf '\n\n\n\nlf() { eval "echo \\$LINENO"; }\n' > lineno.sh
. ./lineno.sh
n=$(lf)
[ "$n" -gt 0 ] && echo "lineno in eval: positive"

# 6. A for list starting with `export` is expanded as words, not as a
#    declaration.
l='a b'
for w in export x=$l; do echo "<$w>"; done
