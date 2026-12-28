# Interactive: commands typed before the shell is ready to read them all run.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
# While a line is edited, Enter is a carriage return and stays one in the
# terminal's queue: the next lines are for the editor, control keys and all.
send echo one\recho two\recho tree\x02\x02\x02h\r
expect three
# Typed while a program has the terminal in raw mode, Enter is a carriage
# return too, and still ends the line once the program is done.
# On z/OS the editor gets that line and draws it, hence the .zos.exp.
send stty -icanon -echo -icrnl -echonl; sleep 1; stty icanon echo icrnl\r
wait 0.4
send echo [$((40 + 2))]\r
expect [42]
send \x04
END
