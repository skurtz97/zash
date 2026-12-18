# Interactive: history expansion (set -H, on by default) and HISTCONTROL.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE=$PWD/hist HISTSIZE=50 HISTCONTROL=ignoreboth \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send echo alpha beta gamma\r
expect alpha beta gamma
send !!\r
expect alpha beta gamma
send echo !$ !^\r
expect gamma alpha
send echo !-2:2-3\r
expect beta gamma
send ^gamma^delta\r
expect delta
send echo !ech:*\r
expect beta delta
send !?alpha?\r
expect alpha
send echo 'a!b' "c!" x!=y ! [!a]\r
expect a!b c! x!=y ! [!a]
send echo \!\!\r
expect !!
send echo !nosuch\r
expect event not found
send echo !:foo\r
expect bad word specifier
send ^zzz^y\r
expect substitution failed
send ^noend\r
expect substitution failed
send  echo hidden\r
expect hidden
send set +H\r
send echo !!\r
expect !!
send fc -l\r
expect set +H
send exit\r
END
# +H on the command line disables history expansion from startup.
PS1='$ ' ENV='' HISTFILE='' \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" +H <<'END'
send echo hi\r
expect hi
send echo !!\r
expect !!
send exit\r
END
