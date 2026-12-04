# kill -l accepts a signal name as well as a number, as ksh does.
kill -l 15
kill -l 0
kill -l TERM
kill -l sigterm
kill -l SIGINT
kill -l nosuch; echo "bad=$?"
# Count the lines in the shell: wc pads its output on z/OS.
kill -l 15 2>/dev/null | {
    n=0
    while read -r _; do n=$((n + 1)); done
    echo "$n"
}
