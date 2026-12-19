# Interactive: /etc/zashrc and ~/.zashrc fallback when ENV is unset.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
mkdir home
printf 'ZASHRC_VAR=from_zashrc\nPS1="$ "\necho "zashrc read"\n' >home/.zashrc
printf 'OTHER_VAR=from_env\necho "other read"\n' >home/other

echo "-- ENV unset sources ~/.zashrc"
(
    unset ENV
    HOME=$PWD/home PS1='$ ' HISTFILE='' \
        "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
expect zashrc read
send echo "v=$ZASHRC_VAR"\r
expect v=from_zashrc
send exit\r
END
) | grep -E 'zashrc read|v='

echo "-- ENV='' skips ~/.zashrc"
HOME=$PWD/home ENV='' PS1='$ ' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END' |
send echo "v=${ZASHRC_VAR:-none}"\r
expect v=none
send exit\r
END
    grep -E 'zashrc read|v='

echo "-- ENV=file overrides ~/.zashrc"
HOME=$PWD/home ENV='$HOME/other' PS1='$ ' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END' |
expect other read
send echo "z=${ZASHRC_VAR:-none} o=$OTHER_VAR"\r
expect z=none o=from_env
send exit\r
END
    grep -E 'zashrc read|other read|z='
