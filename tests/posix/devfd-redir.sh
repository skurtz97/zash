# Redirections are made left to right, also when the shell sets them up
# for a program without forking: in `cat 9<&0 </dev/fd/9`, /dev/fd/9 is
# what 9 has just become, the command's standard input.
echo through-9 | cat 9<&0 </dev/fd/9
printf '%s\n' EIGHT 8>&1 >/dev/fd/8 | cat 9<&0 </dev/fd/9
echo stdin | cat </dev/fd/0
(cat 7<&- </dev/fd/7) 2>/dev/null || echo "closed: fails"
# /dev/stdin on a pipe: on z/OS it links to /proc/self/fd/0, which cannot
# be opened on a pipe, so the shell opens /dev/fd/0.
echo pipe-stdin | cat </dev/stdin
echo pipe-bg | { cat & wait; } </dev/stdin
