# Interactive: login profiles, ENV (parameter-expanded), and prompt escapes.
command -v python3 >/dev/null 2>&1 || exit 77
mkdir home
printf 'echo "profile read"\nPROFILE_VAR=yes\nPS1="$ "\n' >home/.profile
printf 'echo "env file read"\nalias ll="echo aliased"\n' >home/envfile
HOME=$PWD/home ENV='$HOME/envfile' PS1='$ ' HISTFILE='' USER=tester \
    python3 "$TESTS/tools/ptydrive.py" "$TSH" -l <<'END'
expect env file read
send echo "var=$PROFILE_VAR"\r
expect var=yes
send ll\r
expect aliased
send PS1='[\\u] '\r
expect [tester]
send cd; PS1='\\W:\\x> '\r
expect home:\x>
send PS1='a\\\\b> '\r
expect a\b>
send PS1='multi\\nline> '\r
expect line>
send PS1='$ '\r
send echo done\r
expect done
send exit\r
END
