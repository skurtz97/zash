# Interactive: with ignoreeof set and SIGHUP ignored, a hung-up terminal
# reads as end-of-file for ever.  The shell ignores at most 50 in a row and
# then exits; before, it spun at full CPU and never left.  The driver hangs
# up and waits for the shell, so a hang shows as status 137 from the KILL.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
command -v timeout >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' timeout -s KILL 10 \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" >/dev/null 2>&1 <<'END'
send trap '' HUP; set -o ignoreeof; echo set\r
expect set
END
echo "driver: $?"
