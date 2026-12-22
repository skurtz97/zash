# Interactive: <prefix>/etc/zashrc fallback when /etc/zashrc does not exist.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
[ -f /etc/zashrc ] && exit 77

mkdir -p prefix/bin prefix/etc linkbin home
cp "$TSH" prefix/bin/zash
chmod +x prefix/bin/zash
ln -s "$PWD/prefix/bin/zash" linkbin/zash
printf 'PREFIX_RC=from_prefix\nPS1="$ "\necho "prefix zashrc read"\n' >prefix/etc/zashrc

echo "-- direct prefix/bin/zash sources prefix/etc/zashrc"
(
    unset ENV
    HOME=$PWD/home PS1='$ ' HISTFILE='' \
        "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$PWD/prefix/bin/zash" <<'END'
expect prefix zashrc read
send echo "v=$PREFIX_RC"\r
expect v=from_prefix
send exit\r
END
) | grep -E 'prefix zashrc read|v='

echo "-- ENV='' skips prefix/etc/zashrc"
HOME=$PWD/home ENV='' PS1='$ ' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$PWD/prefix/bin/zash" <<'END' |
send echo "v=${PREFIX_RC:-none}"\r
expect v=none
send exit\r
END
    grep -E 'prefix zashrc read|v='

echo "-- symlink resolves prefix/etc/zashrc"
(
    unset ENV
    HOME=$PWD/home PS1='$ ' HISTFILE='' \
        "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$PWD/linkbin/zash" <<'END'
expect prefix zashrc read
send echo "v=$PREFIX_RC"\r
expect v=from_prefix
send exit\r
END
) | grep -E 'prefix zashrc read|v='
