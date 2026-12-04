# Interactive: HISTFILE set in the ENV file is loaded.  History used to be
# read before ENV ran, so nothing was loaded and the save at exit replaced
# the file with this session alone.
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
printf 'echo old-one\necho old-two\n' >hist
printf 'HISTFILE=%s/hist\n' "$PWD" >envfile
PS1='$ ' ENV=$PWD/envfile HISTSIZE=50 \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
send fc -l\r
expect old-two
send exit\r
END
echo "--- saved:"
cat hist
