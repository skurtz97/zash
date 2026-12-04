# Interactive: a file name with a control byte must not drive the terminal.
# The name is printed in the completion list with the control byte shown as
# ^X, as the line editor shows one in the line being edited.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
esc=$(printf '\033')
mkdir d && cd d && touch "x${esc}[2Jz" xplain
PS1='$ ' ENV='' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send echo x\t\t
expect x^[[2Jz
expect xplain
send \r
expect x
send exit\r
END
