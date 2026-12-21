# Interactive: a HISTFILE with more lines than HISTSIZE.  The newest are
# kept, blank lines and repeats do not count, and the event numbers are those
# the whole file would give.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
printf '%s\n' 'echo 1' 'echo 2' '' 'echo 3' 'echo 3' '   ' 'echo 3' 'echo 4' \
    ' echo hidden' 'echo 4' 'echo 5' 'echo 6' >hist
for size in 3 6 50; do
    PS1='$ ' ENV='' HISTFILE=$PWD/hist HISTSIZE=$size HISTCONTROL=ignorespace \
        "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send fc -l\r
expect echo 6
send HISTFILE=\r
send exit\r
END
done
