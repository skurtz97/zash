# Interactive, real catalog: a Tab on a name no catalog filter can hold
# (an underscore) finds nothing, and the catalog still answers afterwards.
# csi_search() refused the filter without calling IGGCSI00, and csi_run()
# took the entry point never filled in for a failed LOAD and retired the
# catalog for the session: from then on `test -e` on every data set was
# false.
command -v python3 >/dev/null 2>&1 || exit 77
PS1='$ ' ENV='' HISTFILE='' python3 "$TESTS/tools/ptydrive.py" "$TSH" \
    >out 2>&1 <<'END'
send echo "//'SYS1.MY_\t
send \x03
send test -e "//'SYS1.MACLIB'" && echo "maclib: there" || echo "maclib: gone"\r
wait 1
send exit\r
END
# Builtins, not /bin/grep: ptydrive.py writes ASCII, which an EBCDIC
# utility would misread without autoconversion.
r="no answer"
while IFS= read -r l; do
    case $l in
    "maclib: there"*) r="catalog still answers" ;;
    "maclib: gone"*) r="catalog retired" ;;
    esac
done <out
echo "$r"
