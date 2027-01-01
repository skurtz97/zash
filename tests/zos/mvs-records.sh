#!/bin/sh
# z/OS: native contract cases for record-mode VSAM read framing.
#
# Defines real VSAM ESDS clusters with IDCAMS, loads records with
# build/helpers/mvs-record-helper, and checks the shell's decoded staging
# descriptor directly through that helper.  External /bin/cat output is
# avoided because its EBCDIC output tag can reconvert the staging bytes.
#
# Cases:
#   1. declared maximum above 65536 with small actual records: accepted
#   2. an actual 65536-byte record: accepted whole, one framing newline
#   3. an actual 65537-byte record: rejected EFBIG, no stdout
#   4. an actual 70000-byte record: rejected EFBIG, no stdout
#   5. zero-length record between A and TAIL with _EDC_ZERO_RECLEN=Y;
#      passes only when the fixture's physical lengths are 1,0,4, otherwise
#      reported as unverified
#   6. record ending in EBCDIC 0x15 followed by another record
#   7. empty VSAM cluster: reports the observed failure and leaves the
#      fallback/final-fldata() path unverified
#   8. missing input: deterministic failure and one diagnostic
#
# The .exp transcript records z/OS 3.1's current ZERO fixture as unverified
# (physical lengths 1,1,4); a host yielding 1,0,4 prints the passing form.
#
# Needs mvscmdauth (ZOAU) or idcams on PATH and build/helpers/mvs-record-helper
# (built by ./build.sh on z/OS).  On SMS-managed systems DEFINE CLUSTER runs
# without VOLUMES(...).  On non-SMS systems (IDC3506I), if ZASH_TEST_VOLSER is
# unset, candidate online volumes already used by $hlq.* are discovered
# automatically via dls (ZOAU) or tsocmd LISTC.  ZASH_TEST_VOLSER, when set,
# must be a 1-6 character uppercase volume serial (A-Z, 0-9, $, #, @) and
# overrides automatic selection.  The zero-length text fixture follows z/OS XL
# C/C++ Programming Guide (c-xl-programming-guide-cbcpx01_v3r2.txt: 2744-2763,
# :4920-4947); its physical records are checked rather than assumed.
if command -v idcams >/dev/null 2>&1; then
    idcams_mode=idcams
elif command -v mvscmdauth >/dev/null 2>&1; then
    idcams_mode=mvscmdauth
else
    exit 77
fi
helper=${MVS_RECORD_HELPER:-${TESTS:-.}/../build/helpers/mvs-record-helper}
[ -x "$helper" ] || helper=./build/helpers/mvs-record-helper
[ -x "$helper" ] || exit 77

volser=${ZASH_TEST_VOLSER:-}
if [ -n "$volser" ]; then
    case $volser in
    *[!A-Z0-9\$#@]*)
        echo "invalid ZASH_TEST_VOLSER: $volser" >&2
        exit 1
        ;;
    esac
    if [ "${#volser}" -gt 6 ]; then
        echo "invalid ZASH_TEST_VOLSER: $volser" >&2
        exit 1
    fi
fi

hlq=${ZASH_TEST_HLQ:-$(id -un | tr '[:lower:]' '[:upper:]')}
q=Z$(($$ % 9999999))
base=$hlq.ZASHREC.$q
small=$base.SMALL
fit=$base.FIT
over=$base.OVER
big=$base.BIG
zero=$base.ZERO
eol=$base.EOL
empty=$base.EMPTY
missing=$base.MISSING
created=

run_idcams() {
    if [ "$idcams_mode" = idcams ]; then
        idcams "$1"
        return $?
    fi
    # IDCAMS SYSIN reads columns 2..72 (column 1 is reserved); wrap on spaces
    # with trailing " -" continuation markers so no line exceeds 70 columns.
    awk -v cmd="$1" '
        BEGIN {
            n = split(cmd, w, /[[:space:]]+/)
            line = ""
            for (i = 1; i <= n; i++) {
                if (w[i] == "")
                    continue
                if (line == "") {
                    line = " " w[i]
                } else if (length(line) + 1 + length(w[i]) <= 68) {
                    line = line " " w[i]
                } else {
                    print line " -"
                    line = "  " w[i]
                }
            }
            if (line != "")
                print line
        }
    ' | mvscmdauth --pgm=idcams --sysin=stdin --sysprint=stdout
}

discover_volsers() {
    if command -v dls >/dev/null 2>&1; then
        dls -l "$hlq.*" 2>/dev/null | awk '
            {
                v = $5
                if (length(v) >= 1 && length(v) <= 6 &&
                    v ~ /^[A-Z0-9$#@]+$/ &&
                    v != "MIGRAT" && v != "ARCIVE" && !seen[v]++)
                    print v
            }
        '
    elif command -v tsocmd >/dev/null 2>&1; then
        tsocmd "LISTC LEVEL($hlq) VOL" 2>/dev/null | awk '
            /VOLSER-/ {
                v = $0
                sub(/.*VOLSER-+/, "", v)
                sub(/[^A-Z0-9$#@].*/, "", v)
                if (length(v) >= 1 && length(v) <= 6 &&
                    v ~ /^[A-Z0-9$#@]+$/ &&
                    v != "MIGRAT" && v != "ARCIVE" && !seen[v]++)
                    print v
            }
        '
    fi
}

cleanup() {
    rm -f def.out
    for n in $created; do
        run_idcams "DELETE $n PURGE" >/dev/null 2>&1
    done
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

define_cluster() {
    n=$1
    shift
    attrs=$*
    if [ -n "$volser" ]; then
        if ! run_idcams "DEFINE CLUSTER(NAME($n) $attrs VOLUMES($volser))" \
            >def.out 2>&1; then
            echo "DEFINE failed: $n" >&2
            exit 1
        fi
        created="$created $n"
        return 0
    fi
    if run_idcams "DEFINE CLUSTER(NAME($n) $attrs)" >def.out 2>&1; then
        created="$created $n"
        return 0
    fi
    if grep -q 'IDC3506I' def.out; then
        for cand in $(discover_volsers); do
            if run_idcams "DEFINE CLUSTER(NAME($n) $attrs VOLUMES($cand))" \
                >def.out 2>&1; then
                volser=$cand
                created="$created $n"
                return 0
            fi
        done
        exit 77
    fi
    echo "DEFINE failed: $n" >&2
    exit 1
}

load_records() {
    "$helper" load "$2" "//'$1'" || {
        echo "load failed: $2" >&2
        exit 1
    }
}

line_count() {
    wc -l <"$1" | tr -d ' '
}

errbytes() {
    wc -c <"$1" | tr -d ' '
}

define_cluster "$small" \
    "NONINDEXED RECORDSIZE(1 65537) SPANNED CYLINDERS(2 1) CONTROLINTERVALSIZE(32768) SHAREOPTIONS(1 3)" || exit 1
define_cluster "$fit" \
    "NONINDEXED RECORDSIZE(65536 65536) SPANNED CYLINDERS(2 1) CONTROLINTERVALSIZE(32768) SHAREOPTIONS(1 3)" || exit 1
define_cluster "$over" \
    "NONINDEXED RECORDSIZE(65537 65537) SPANNED CYLINDERS(2 1) CONTROLINTERVALSIZE(32768) SHAREOPTIONS(1 3)" || exit 1
define_cluster "$big" \
    "NONINDEXED RECORDSIZE(70000 70000) SPANNED CYLINDERS(3 1) CONTROLINTERVALSIZE(32768) SHAREOPTIONS(1 3)" || exit 1
define_cluster "$zero" \
    "NONINDEXED RECORDSIZE(1 80) TRACKS(1 1) SHAREOPTIONS(1 3)" || exit 1
define_cluster "$eol" \
    "NONINDEXED RECORDSIZE(1 80) TRACKS(1 1) SHAREOPTIONS(1 3)" || exit 1
define_cluster "$empty" \
    "NONINDEXED RECORDSIZE(80 80) TRACKS(1 1) SHAREOPTIONS(1 3)" || exit 1

export _EDC_ZERO_RECLEN=Y
load_records "$small" small
load_records "$fit" fit
load_records "$over" over
load_records "$big" overbig
load_records "$zero" zero
load_records "$eol" eol

# 1. Declared maximum is above the shell cap, actual records are tiny.
rm -f out err
"$helper" check-hex 410a420a430a 2>err >out <"//'$small'"
st=$?
IFS= read -r result <out || result=
printf 'declared-max-small: status=%s %s errbytes=%s\n' \
    "$st" "$result" "$(errbytes err)"

# 2. A small record followed by an actual 65536-byte last record: both are
#    accepted, the boundary is framed once, and EOF does not drop the tail.
rm -f out err
"$helper" check-stats 46 65539 3 2>err >out <"//'$fit'"
st=$?
IFS= read -r result <out || result=
printf 'fit-65536: status=%s %s errbytes=%s\n' \
    "$st" "$result" "$(errbytes err)"

# 3/4. Actually oversized records fail wholesale.  Open stderr before stdin
#      so the diagnostic is captured in fresh files.
for c in "over-65537:$over" "over-70000:$big"; do
    label=${c%%:*}
    dsn=${c#*:}
    rm -f out err
    "$helper" sink 2>err >out <"//'$dsn'"
    st=$?
    if "$helper" contains err "record exceeds 65536 bytes"; then
        diagnostic=yes
    else
        diagnostic=no
    fi
    lines=$(line_count err)
    printf '%s: status=%s outbytes=%s lines=%s diagnostic=%s\n' \
        "$label" "$st" "$(wc -c <out | tr -d ' ')" "$lines" "$diagnostic"
done

# 5. Zero-length record between A and TAIL.  Accept only if the fixture
#    physically contains lengths 1,0,4; otherwise report it as unverified.
rm -f phys phys.err
if "$helper" lengths "//'$zero'" >phys 2>phys.err; then
    IFS= read -r physical <phys || physical=
else
    physical=unreadable
fi
if [ "$physical" = "1,0,4" ]; then
    rm -f out err
    "$helper" check-hex 410a0a5441494c0a 2>err >out <"//'$zero'"
    st=$?
    IFS= read -r result <out || result=
    printf 'zero-tail: status=%s %s physical=%s errbytes=%s\n' \
        "$st" "$result" "$physical" "$(errbytes err)"
else
    rm -f out err
    "$helper" hex 2>err >out <"//'$zero'"
    st=$?
    IFS= read -r got <out || got=
    printf 'zero-tail: unverified status=%s physical=%s out=%s errbytes=%s\n' \
        "$st" "$physical" "$got" "$(errbytes err)"
fi

# 6. Decoded trailing 0x15 is payload newline plus framing newline.
rm -f out err
"$helper" check-hex 410a0a420a 2>err >out <"//'$eol'"
st=$?
IFS= read -r result <out || result=
printf 'eol-0x15: status=%s %s errbytes=%s\n' \
    "$st" "$result" "$(errbytes err)"

# 7. Empty cluster: report the host failure; the open/fallback path and
#    final fldata() acceptance cannot be distinguished by output bytes.
rm -f out err
"$helper" sink 2>err >out <"//'$empty'"
st=$?
lines=$(line_count err)
printf 'fallback-empty: status=%s outbytes=%s lines=%s fallback=unverified\n' \
    "$st" "$(wc -c <out | tr -d ' ')" "$lines"

# 8. Missing input: same status, empty stdout, one diagnostic naming the DSN.
#    Both calls are the same function line so the diagnostic line number
#    matches and the two captures can be compared for determinism.
missing_once() {
    "$helper" sink 2>"$1" >"$2" <"//'$missing'"
}
rm -f out1 err1 out2 err2
missing_once err1 out1
st1=$?
missing_once err2 out2
st2=$?
if cmp -s err1 err2; then
    same=yes
else
    same=no
fi
lines=$(line_count err1)
if "$helper" contains err1 "cannot open" &&
    "$helper" contains err1 "$missing"; then
    named=yes
else
    named=no
fi
printf 'missing: status=%s,%s same=%s outbytes=%s,%s lines=%s named=%s\n' \
    "$st1" "$st2" "$same" "$(wc -c <out1 | tr -d ' ')" \
    "$(wc -c <out2 | tr -d ' ')" "$lines" "$named"
