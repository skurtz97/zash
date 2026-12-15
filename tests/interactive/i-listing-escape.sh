# Interactive: a listing that goes to the terminal shows a control
# character as $'...' instead of sending it (util.c, out_quote_listing()
# and, for type and command -V, out_shown_listing()).
# The driver drops escape sequences from what it records, so a value sent
# as it is would be seen here with its middle missing.  Captured, the same
# listings keep the bytes (tests/zash/control-chars.ascii.sh).
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" -c 120 "$TSH" -i <<'END'
send alias a=$'x\\033[31my'; alias a; type a; command -V a\r
expect $ 
send trap $'echo \\033[1mbold' USR1; trap\r
expect $ 
send env -i v=$'p\\033]0;title\\007q' "$TSH" -c 'unset PWD _CEE_RUNOPTS; export -p'\r
expect $ 
send env -i v=$'p\\033]0;title\\007q' "$TSH" -c 'unset PWD _CEE_RUNOPTS; export -p' | cat\r
expect $ 
send exit\r
END
