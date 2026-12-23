# Interactive: completion of MVS names (data sets, members, DD names).
# Off z/OS the catalog is a stand-in (ZASH_TEST_CATALOG, see tests/tools/mvs_sim.c)
# that is turned into real CSI work areas, PDS directory blocks and TIOT
# entries, so this drives the same decoding the z/OS build uses.
[ "$(command -v tag)" = tag ] || exit 77 # needs the z/OS code: lua build.lua mvs-paths-linux-asan
[ -x "${PTYDRIVE:-}" ] || command -v python3 >/dev/null 2>&1 || exit 77
{
    echo "X SYS1"
    echo "SYS1.MAC.A.B.C"
    echo "SYS1.MAC"
    echo "SYS1.MACLIB"
    echo "SYS1.MACLIB(GETMAIN)"
    echo "SYS1.MACLIB(FREEMAIN)"
    echo "SYS1.MACLIB(IEFJFCB)"
    echo "SYS1.MACROS.OLD"
    echo "SYS1.MODGEN"
    echo "SYS1.PARMLIB"
    echo "DD:SYSIN"
    echo "DD:SYSPRINT"
    echo "DD:STEPLIB"
    # enough entries to exceed one 8 KB work area (162 entries) and one screen
    i=1
    while [ $i -le 200 ]; do
        echo "BIG.DATA.SET$i"
        echo "BIG.PDS(M$i)"
        i=$((i + 1))
    done
} >catalog
PS1='$ ' ENV='' HISTFILE='' ZASH_TEST_CATALOG=$PWD/catalog \
    "${PTYDRIVE:-$TESTS/tools/ptydrive.py}" "$TSH" <<'END'
# quoted absolute name: full data set names in one CSI call, sorted closest
# to the pattern first (exact, fewest qualifiers, shortest, alphabetical)
send echo "//'sys1.mac\t\t
expect 'SYS1.MAC.A.B.C'
send \x03
# wildcard pattern in DSNAME: lists matching full names without invalid **
send echo "//'SYS1.*LIB\t\t
expect 'SYS1.PARMLIB'
send \x03
send echo "//'SYS1.MACL\t\r
expect //'SYS1.MACLIB'
# full name completes directly without stepping qualifier by qualifier
send echo "//'SYS1.MACR\t\r
expect //'SYS1.MACROS.OLD'
# a high-level qualifier on its own is not searched at all: a filter like
# SYS* would have Catalog Management resolve aliases across catalogs
send echo "//'SY\t\tZ\r
expect //'SYZ
send \x03
# members of a PDS, quoted and closed
send echo "//'SYS1.MACLIB(GE\t\r
expect //'SYS1.MACLIB(GETMAIN)'
send echo "//'SYS1.MACLIB(\t\t
expect IEFJFCB
send \x03
# escaped instead of double-quoted: the editor adds the backslashes
send echo //\\'SYS1.PARM\t\r
expect //'SYS1.PARMLIB'
# many entries: single CSI call caps at work area (truncated) and pages on Tab
send echo "//'BIG.DATA.\t\t
expect Tab for more; narrow prefix for all
# pressing Tab again pages through the cached list without re-querying CAS
send \t
expect (end; Tab to wrap; narrow prefix for all)
send \x03
# narrowing the prefix finds an entry past the first page
send echo "//'BIG.DATA.SET149\t\r
expect //'BIG.DATA.SET149'
send echo "//'BIG.PDS(M150\t\r
expect //'BIG.PDS(M150)'
# DD names
send echo //DD:SYSP\t\r
expect //DD:SYSPRINT
# no match: bell, nothing inserted
send echo "//'NOSUCH.\t\tZ\r
expect //'NOSUCH.Z
send \x03
send exit\r
END
