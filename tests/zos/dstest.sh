# z/OS: test and [[ ]] on MVS names.
#
# -e asks the catalog (data sets named without a member) or the TIOT
# (DDs); -f, -d and -e on a member open the name and ask fldata().
#
# Needs tso(1) and a high-level qualifier the user may create data sets
# under: ZASH_TEST_HLQ, else the user ID.  Skipped (status 77) when tso is
# not available.  Everything created is deleted at the end, also when the
# test fails part way.
command -v tso >/dev/null 2>&1 || exit 77
hlq=${ZASH_TEST_HLQ:-$(id -un | tr '[:lower:]' '[:upper:]')}
q=Z$(($$ % 9999999))
pds=$hlq.ZASHTEST.$q
seq=$hlq.ZASHTEST.$q.SEQ
cleanup() {
    free 'dd(ZTDSTDD)' >/dev/null 2>&1
    tso -t "DELETE '$pds'" >/dev/null 2>&1
    tso -t "DELETE '$seq'" >/dev/null 2>&1
}
trap cleanup EXIT

tso -t "ALLOCATE DATASET('$pds') NEW CATALOG TRACKS SPACE(5,5) DIR(10) RECFM(F,B) LRECL(80) BLKSIZE(3120) DSORG(PO)" >/dev/null 2>&1
echo "allocate pds: $?"
tso -t "FREE DATASET('$pds')" >/dev/null 2>&1
tso -t "ALLOCATE DATASET('$seq') NEW CATALOG TRACKS SPACE(5,5) RECFM(V,B) LRECL(255) BLKSIZE(3120) DSORG(PS)" >/dev/null 2>&1
echo "allocate seq: $?"
tso -t "FREE DATASET('$seq')" >/dev/null 2>&1
echo member >"//'$pds(MEM1)'"
echo "write member: $?"

t() {
    if test "$@"; then r=yes; else r=no; fi
    echo "test $1 $(echo "$2" | sed "s/$hlq\.ZASHTEST\.$q/DSN/"): $r"
}

t -e "//'$seq'"
t -f "//'$seq'"
t -d "//'$seq'"
t -e "//'$pds'"
t -d "//'$pds'"
t -f "//'$pds'"
t -e "//'$pds(MEM1)'"
t -f "//'$pds(MEM1)'"
t -d "//'$pds(MEM1)'"
t -e "//'$pds(NOSUCH)'"
t -e "//'$pds.NOSUCH'"
t -f "//'$pds.NOSUCH'"
lower=$(echo "$seq" | tr '[:upper:]' '[:lower:]')
if test -e "//'$lower'"; then echo "test -e in lower case: yes"; else echo "test -e in lower case: no"; fi

alloc 'dd(ZTDSTDD)' "da('$seq')" shr
echo "alloc dd: $?"
t -e //DD:ZTDSTDD
t -f //DD:ZTDSTDD
free 'dd(ZTDSTDD)'
t -e //DD:ZTDSTDD

[[ -d "//'$pds'" ]] && echo "[[ -d DSN ]]: yes"
[[ -e "//'$pds.NOSUCH'" ]] || echo "[[ -e DSN.NOSUCH ]]: no"
