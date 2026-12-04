# Functions nest at most 1024 deep, ksh93's limit, and so do eval and `.`.
# After the error, the count is back where it was.  The shells get a 64 MB
# stack where the system allows it, so that the count, not the stack check,
# is what stops them (a sanitizer build's frames are large enough to reach
# the stack check first).  z/OS refuses to set the limit; its stack is LE's,
# which is large enough by default.
ulimit -s 65536 2>/dev/null

"$TSH" -c '
    f() { [ "$1" -gt 0 ] && f $(($1 - 1)); return 0; }
    f 1023 && echo "1024 levels: ok"
    command eval "f 1024" 2>&1 | sed "s/^.*: line [0-9]*: //"
    command eval "f 5000" 2>/dev/null || echo "caught: $?"
    f 1023 && echo "after the error: ok"
'
"$TSH" -c 'n=0; trap "echo eval levels \$n" EXIT; x="n=\$((n+1)); eval \"\$x\""; eval "$x"' 2>/dev/null
printf 'n=$((n+1)); . ./self.sh\n' >self.sh
"$TSH" -c 'n=0; trap "echo dot levels \$n" EXIT; . ./self.sh' 2>/dev/null
echo done
