# z/OS: runtest gives every test a transcript of its own.
#
# A program can tag its standard output: IBM dd tags it binary.  runtest
# kept one transcript per slot, truncated it for the next test and tagged
# it IBM-1047 text with F_SETTAG, which succeeds and leaves a binary tag
# as it is.  Every later test in the slot then had its output converted
# twice and failed.  Run runtest itself on two tests in one slot: the
# first lets dd tag its output, the second must still pass.
command -v runtest >/dev/null 2>&1 || exit 77
mkdir -p t/zos
cat >t/zos/a-dd.sh <<'EOF'
echo x | dd 2>/dev/null
EOF
printf 'x\n[status 0]\n' >t/zos/a-dd.exp
cat >t/zos/b-after.sh <<'EOF'
echo after
EOF
printf 'after\n[status 0]\n' >t/zos/b-after.exp

# The summary and any FAIL lines, read with the shell: the output is
# runtest's, an EBCDIC program's, and /bin tools misread it here.
TESTS=$PWD/t ZASH_TEST_SKIP='' ZASH_TEST_WRAP='' ZASH_EXP_SUFFIX='' \
    runtest -j 1 "$TSH" zos/ >out 2>&1
while IFS= read -r l; do
    case $l in
    FAIL* | 'zash tests:'*) echo "$l" ;;
    esac
done <out
