# A background command with nothing after it drops the copies of the
# descriptors it redirected: `f >&- &` inside $( ) must not keep the
# substitution's pipe open, so the substitution ends before f does.
f() {
	sleep 2
	: > f-done
}
x=$( f >&- & echo inside )
if [ -e f-done ]; then
	echo "the substitution waited for f"
else
	echo "substitution: $x, before f ended"
fi
while [ ! -e f-done ]; do sleep 1; done
echo "f ended"
