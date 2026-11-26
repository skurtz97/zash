# Interactive: prompts.
command -v python3 >/dev/null 2>&1 || exit 77
# Keys, redraw and listings belong to the editor: libedit reads its keys
# from ~/.editrc and draws in its own way, so this one is the built-in
# editor's.  tests/linux/i-complete covers the completion both share.
case $("$TSH" -c 'echo "$ZASH_EDITOR"' 2>/dev/null) in
libedit) exit 77 ;;
esac
mkdir here && cd here || exit 1
PS1='$ ' PS2='more> ' ENV='' HISTFILE='' HOME=$PWD \
    python3 "$TESTS/tools/ptydrive.py" "$TSH" <<'END'
send PS1='[\\W:$?] '\r
send false\r
expect [here:1]
send PS1='\\w> '\r
expect ~>
send mkdir d && cd d\r
expect ~/d>
send PS1='$(echo cmd)-$((1+2))> '\r
expect cmd-3>
send echo "two\r
expect more>
send lines"\r
expect lines
send PS1='${nosuch?bad} '\r
send echo survived\r
expect survived
# bash's \[ \] mark text that does not move the cursor; they are
# dropped, so the prompt is the visible part only.
send PS1='\\[\\W\\]: '\r
send echo markers\r
expect d: echo markers
send PS1='$ '\r
send set -o ignoreeof\r
send \x04
expect leave
send set +o ignoreeof\r
send echo $- | grep -c i\r
send exit\r
END
