# z/OS: text in data sets, in each EBCDIC code set and record format
# (docs/tagging.md, rules D1 to D4).  Needs tso(1); see dstest.sh.
#
# The bytes are checked against IBM's iconv.  dsn-codeset.sh has the ways
# of getting text to a data set; this has the characters.
command -v tso >/dev/null 2>&1 || exit 77
. "$TESTS/tools/taglib.sh"
hlq=${ZASH_TEST_HLQ:-$(id -un | tr '[:lower:]' '[:upper:]')}
q=$hlq.ZASHTEST.Y$(($$ % 9999999))
trap 'for s in FB VB PO; do tso -t "DELETE '\''$q.$s'\''"; done >/dev/null 2>&1' EXIT
new() {
    tso -t "ALLOCATE DATASET('$q.$1') NEW CATALOG TRACKS SPACE(5,5) $2" >/dev/null 2>&1
    is "allocate $1" 0 $?
    tso -t "FREE DATASET('$q.$1')" >/dev/null 2>&1
}
new FB "RECFM(F,B) LRECL(80) BLKSIZE(3120) DSORG(PS)"
new VB "RECFM(V,B) LRECL(255) BLKSIZE(27998) DSORG(PS)"
new PO "RECFM(F,B) LRECL(80) BLKSIZE(3120) DIR(10) DSORG(PO)"

# Every ASCII punctuation character: the ones EBCDIC code sets disagree on.
text='[]{}|\^~!#$@"`<>&*()-_=+;:,./?%'"'"' azAZ09'
echo "$text" >t
printf '%s' "$text" >t0; chtag -b t0
for cs in unset IBM-1047 IBM-037 IBM-273 IBM-277 IBM-297 IBM-500 IBM-1140; do
    if [ $cs = unset ]; then unset ZASH_DSN_CODESET; to=IBM-1047; else ZASH_DSN_CODESET=$cs; to=$cs; fi
    _BPXK_AUTOCVT=OFF /bin/sh -c "/bin/iconv -f ISO8859-1 -t $to t0 >want"
    want=$(raw want)
    for s in FB VB 'PO(M)'; do
        ds="//'$q.$s'"
        echo "$text" >"$ds"
        rm -f b; /bin/cp -B "$ds" b
        x=$(raw b); is "D1 $cs $s >" "$want" "${x:0:${#want}}"
        IFS= read -r x <"$ds"; is "D2 $cs $s <" "$text" "$x"
        is "D2 $cs $s cat <" "$text" "$(/bin/cat <"$ds")"
        /bin/cp t "$ds"
        rm -f b; /bin/cp -B "$ds" b
        x=$(raw b); is "D3 $cs $s cp" "$want" "${x:0:${#want}}"
    done
    for s in FB VB; do
        ds="//'$q.$s'"
        echo one >"$ds"; echo "$text" >>"$ds"; /bin/echo three >>"$ds"
        is "D4 $cs $s >>" "one
$text
three" "$("$gcat" <"$ds")"
    done
done
summary
