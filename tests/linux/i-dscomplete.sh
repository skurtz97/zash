# Interactive: completion of MVS names (data sets, members, DD names).
# Off z/OS the catalog is a stand-in (ZASH_TEST_CATALOG, see sys_posix.c)
# that is turned into real CSI work areas, PDS directory blocks and TIOT
# entries, so this drives the same decoding the z/OS build uses.
command -v python3 >/dev/null 2>&1 || exit 77
hlq=$(id -un | tr '[:lower:]' '[:upper:]')
{
    echo "X SYS1"
    echo "SYS1.MACLIB"
    echo "SYS1.MACLIB(GETMAIN)"
    echo "SYS1.MACLIB(FREEMAIN)"
    echo "SYS1.MACLIB(IEFJFCB)"
    echo "SYS1.MACROS.OLD"
    echo "SYS1.MODGEN"
    echo "SYS1.PARMLIB"
    echo "$hlq.JCL"
    echo "$hlq.JCL(BUILD)"
    echo "$hlq.SRC.C"
    echo "DD:SYSIN"
    echo "DD:SYSPRINT"
    echo "DD:STEPLIB"
    # enough entries to need several CSI calls (resume) and directory blocks
    i=1
    while [ $i -le 150 ]; do
        echo "BIG.DATA.SET$i"
        echo "BIG.PDS(M$i)"
        i=$((i + 1))
    done
} >catalog
PS1='$ ' ENV='' HISTFILE='' ZASH_TEST_CATALOG=$PWD/catalog \
    python3 "$TESTS/tools/ptydrive.py" "$TSH" <<'END'
# quoted absolute name: one qualifier at a time, lower case folded
send echo "//'sys1.mac\t\t
expect MACROS.
send \x15
send echo "//'SYS1.MACL\t\r
expect //'SYS1.MACLIB'
# a qualifier with more below it ends in "." and takes another Tab
send echo "//'SYS1.MACR\tO\t\r
expect //'SYS1.MACROS.OLD'
# first qualifier: aliases and HLQs
send echo "//'SY\t\t
expect PARMLIB
send \x15
# members of a PDS, quoted and closed
send echo "//'SYS1.MACLIB(GE\t\r
expect //'SYS1.MACLIB(GETMAIN)'
send echo "//'SYS1.MACLIB(\t\t
expect IEFJFCB
send \x15
# escaped instead of double-quoted: the editor adds the backslashes
send echo //\\'SYS1.PARM\t\r
expect //'SYS1.PARMLIB'
# relative to the user's HLQ
send echo //JC\t\r
expect //JCL
send echo //JCL\\(B\t\r
expect //JCL(BUILD)
# many entries: resume across work areas, members across blocks
send echo "//'BIG.DATA.SET14\t\t
expect SET149
send \x15
send echo "//'BIG.PDS(M150\t\r
expect //'BIG.PDS(M150)'
# DD names
send echo //DD:SYSP\t\r
expect //DD:SYSPRINT
# no match: bell, line unchanged
send echo "//'NOSUCH.\t"\r
expect //'NOSUCH.
END
