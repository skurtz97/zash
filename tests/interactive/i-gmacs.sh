# Interactive: set -o gmacs keeps the line editor on, with the emacs keys.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
# gmacs is an editing mode, as in ksh: ^A and ^F insert in the middle
send set -o gmacs\r
send echo one  two\x01\x06\x06\x06\x06\x06X\r
expect Xone
# ^E, ^B and ^K
send echo abcdef\x05\x02\x02\x02\x0b\r
expect abc
# set -o emacs switches away from it, with the same keys
send set -o emacs\r
send echo abcdef\x01\x06\x06\x06\x06\x06X\r
expect Xabc
# ^D on an empty line leaves
send \x04
END