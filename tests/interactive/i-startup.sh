# Interactive: login profiles, ENV (parameter-expanded), and prompt escapes.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
mkdir home
printf 'echo "profile read"\nPROFILE_VAR=yes\nPS1="$ "\n' >home/.profile
# /etc/profile comes first and is the system's: a Linux distribution's may
# be bash-flavoured and fail on a construct only bash understands, and a
# z/OS system's may print a banner. It also sets USER from the account
# database. Drop what comes before ~/.profile's line and the errors from
# the transcript, and put USER back for the \u test (ENV is read after the
# profiles).
printf 'echo "env file read"\nalias ll="echo aliased"\nUSER=tester\n' >home/envfile
HOME=$PWD/home ENV='$HOME/envfile' PS1='$ ' HISTFILE='' USER=tester SHELL="$TSH" \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" -l >out 2>&1 <<'END'
expect env file read
expect $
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
# Builtins only: z/OS grep would read this ASCII file as EBCDIC.
started=
while IFS= read -r line; do
    case $line in "profile read") started=1 ;; esac
    [ -n "$started" ] || continue
    case $line in
    *'bad substitution'* | *'not found'* | *'syntax error'*) continue ;;
    esac
    printf '%s\n' "$line"
done <out
