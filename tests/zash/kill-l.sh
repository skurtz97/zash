# kill -l accepts a signal name as well as a number, as ksh does.
kill -l 15
kill -l 0
kill -l TERM
kill -l sigterm
kill -l SIGINT
kill -l nosuch; echo "bad=$?"
kill -l 15 2>/dev/null | wc -l
