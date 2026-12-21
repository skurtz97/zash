# Interactive, real catalog: narrowing a data set name right after a Tab
# (sooner than the CSI cooldown allows another search) waits out the
# cooldown and completes, instead of ringing the bell as if nothing matched.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" \
    >out 2>&1 <<'END'
send echo "//'SYS1.\t
send \x03
send echo "//'SYS1.MACL\t
expect SYS1.MACLIB'
send \r
expect SYS1.MACLIB'"
send exit\r
END
# Builtins, not /bin/grep: ptydrive.py writes ASCII, which an EBCDIC
# utility would misread without autoconversion.
r="not completed"
while IFS= read -r l; do
    case $l in "//'SYS1.MACLIB'"*) r=completed ;; esac
done <out
echo "$r"
