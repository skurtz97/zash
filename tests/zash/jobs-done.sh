# A script keeps a finished background job in the table until `jobs` or
# `wait` collects it: `%N` and `jobs` still know it, killing it is not an
# error, and `wait` still gets its status.
(exit 3) &
p1=$!
: &
wait $!
sleep 1
kill %1
echo "kill: $?"
jobs
jobs
echo "listed twice"
(exit 4) &
sleep 1
wait %1
echo "wait %1: $?"
wait $p1
echo "wait p1: $?"
