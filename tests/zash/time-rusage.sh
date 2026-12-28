# Race-free `time` resource accounting: unrelated background reaps, grandchild
# CPU preservation, nested `time`, and exception unwinding.

# 1. An unrelated background job started before `time` and reaped during `time`
#    must not pollute `time`'s children CPU total.
mkfifo done_fifo
(
    awk 'BEGIN { s = 0; for (i = 0; i < 600000; i++) s += i; print s }' >/dev/null
    echo done >done_fifo
) &
read _ <done_fifo
sleep 1
out=$({ time { jobs >/dev/null; eval :; }; } 2>&1)
bg_leaked=$(printf '%s\n' "$out" | awk '
    /children [0-9]+\.[0-9]+s/ {
        sub(/^.*children /, "")
        sub(/s\).*$/, "")
        total += $1 + 0
    }
    END { print (total == 0 ? "clean" : "leaked:" total) }
')
echo "bg-isolation: $bg_leaked"
rm -f done_fifo

# 2. Grandchild CPU is preserved (children > 0.00s for a subshell running awk).
out=$({ time "$TSH" -c 'awk "BEGIN { s = 0; for (i = 0; i < 600000; i++) s += i; print s }" >/dev/null'; } 2>&1)
gc_ok=$(printf '%s\n' "$out" | awk '
    /children [0-9]+\.[0-9]+s/ {
        sub(/^.*children /, "")
        sub(/s\).*$/, "")
        total += $1 + 0
    }
    END { print (total > 0 ? "ok" : "zero") }
')
echo "grandchild-cpu: $gc_ok"

# 3. Nested `time` prints both reports cleanly and preserves exit status.
out=$({ time { time "$TSH" -c 'true'; }; } 2>&1)
rc=$?
reports=$(printf '%s\n' "$out" | grep -c '^real')
echo "nested: rc=$rc reports=$reports"

# 4. Exceptions inside `time` unwind `time_scope` cleanly.
"$TSH" -c 'time ${unset_var?boom}' 2>/dev/null
echo "param-err: rc=$?"
"$TSH" -ce 'time false' 2>/dev/null
echo "errexit: rc=$?"
f() { time return 7; }
f 2>/dev/null
echo "return: rc=$?"
out=$({ time -p :; } 2>&1)
echo "after-unwind: $(printf '%s\n' "$out" | grep -c '^real')"
