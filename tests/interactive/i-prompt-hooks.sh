# Interactive: PROMPT_COMMAND, bracketed paste, ^X^E, and the set -o vi note.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
printf 'printf "echo edited-%%s-status=\$?\\n" "$(cat "$1" | tr -d "\\n")" >"$1"\n' >ed.sh
PS1='$ ' ENV='' HISTFILE=$PWD/hist VISUAL="sh $PWD/ed.sh" \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send PROMPT_COMMAND='n=$((n+1))'; false\r
send echo n=$n status=$?\r
expect n=1 status=1
send PROMPT_COMMAND='nosuchcmd'\r
expect not found
send unset PROMPT_COMMAND\r
send \x1b[200~echo pasted-ran\r\x1b[201~\x01#\r
send echo after-paste\r
expect after-paste
send \x1b[200~echo one\r\necho two\x1b[201~\r
expect two
send \x1b[200~cat <<'EOF'\na\n\nb\nEOF\x1b[201~\r
expect b
send false\r
send foo\x18\x05
expect edited-foo-status=1
send set -o vi\r
expect emacs keys only
send exit\r
END
