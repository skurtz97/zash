# print: the Korn shell's echo.
print one two
print -n no-newline; print
print 'esc\tape\n-'
print -r 'raw\tape'
print -R -n 'raw -n is text'
print -- -n
print - -r
print -u2 to-stderr 2>&1
print -u 2 also 2>&1
exec 3>out.txt; print -u3 to-three; exec 3>&-; cat out.txt
print -u9 x; echo "status=$?"
print -z 2>/dev/null; echo "status=$?"
print 'stop\chere'; print
x=$(print sub); echo "[$x]"
print a | tr a b
print
