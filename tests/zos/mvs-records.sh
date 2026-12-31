#!/bin/sh
# NATIVE-UNRUN (PR #254): contract cases for record-mode VSAM read framing.
#
# This test writes from the IBM manuals cited in the PR and has NOT been run
# on z/OS (no cbt access was approved).  It defines real VSAM clusters with
# IDCAMS and loads records with a small compiled helper; a Linux simulator
# run does not execute src/sys_zos.c:mvs_read_records() and is not a
# substitute for running this script on z/OS.
#
# Cases:
#   1. declared maximum above 65536 with small actual records: accepted
#   2. an actual 65536-byte record: accepted whole, one framing newline
#   3. an actual 65537-byte record: rejected EFBIG, no stdout
#   4. an actual 70000-byte record: rejected EFBIG, no stdout
#   5. zero-length record between A and TAIL with _EDC_ZERO_RECLEN=Y
#   6. record ending in EBCDIC 0x15 followed by another record
#   7. empty VSAM cluster: empty output only (the open/fallback path
#      and final fldata() acceptance are not distinguishable this way;
#      proving them needs runtime trace or a design decision)
#   8. missing input: deterministic failure and one diagnostic
#
# Fixture creation needs IDCAMS on PATH and the z/OS C compiler.  The
# zero-length fixture is created through an ESDS text stream with
# _EDC_ZERO_RECLEN=Y because record I/O never creates empty records
# (z/OS XL C/C++ Programming Guide, c-xl-programming-guide-cbcpx01_v3r2.txt:
# 2744-2763); that fixture requires native confirmation.
command -v idcams >/dev/null 2>&1 || exit 77
CC=${CC:-ibm-clang}
command -v "$CC" >/dev/null 2>&1 || exit 77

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
work=$PWD/rec-work

cleanup() {
    for n in $created; do
        idcams "DELETE $n PURGE" >/dev/null 2>&1
    done
}
trap cleanup EXIT
trap 'exit 1' HUP INT TERM

define_cluster() {
    n=$1
    shift
    if ! idcams "DEFINE CLUSTER(NAME($n) $*)" >/dev/null 2>&1; then
        echo "DEFINE failed: $n" >&2
        exit 1
    fi
    created="$created $n"
}

mkdir -p "$work" || exit 1
cat >"$work/load.c" <<'C_END'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int put(FILE *f, const unsigned char *p, size_t n) {
    return fwrite(p, 1, n, f) == n ? 0 : 1;
}

static int put_fill(FILE *f, size_t n, unsigned char byte) {
    unsigned char *buf = malloc(n);
    if (!buf)
        return 1;
    memset(buf, byte, n);
    int rc = put(f, buf, n);
    free(buf);
    return rc;
}

static int load_records(const char *path, const char *kind) {
    FILE *f = fopen(path, "wb,type=record");
    if (!f)
        return 4;
    int rc = 0;
    static const unsigned char a[] = {0xC1};
    static const unsigned char b[] = {0xC2};
    static const unsigned char c[] = {0xC3};
    static const unsigned char eol_rec[] = {0xC1, 0x15};
    if (strcmp(kind, "small") == 0) {
        rc |= put(f, a, sizeof a);
        rc |= put(f, b, sizeof b);
        rc |= put(f, c, sizeof c);
    } else if (strcmp(kind, "fit") == 0) {
        rc |= put(f, a, sizeof a);
        rc |= put_fill(f, 65536, 0xC6);
    } else if (strcmp(kind, "over") == 0) {
        rc |= put_fill(f, 65537, 0xC6);
    } else if (strcmp(kind, "overbig") == 0) {
        rc |= put_fill(f, 70000, 0xC6);
    } else if (strcmp(kind, "eol") == 0) {
        rc |= put(f, eol_rec, sizeof eol_rec);
        rc |= put(f, b, sizeof b);
    } else if (strcmp(kind, "zero") == 0) {
        fclose(f);
        f = fopen(path, "w");
        if (!f)
            return 4;
        /*
         * Text mode, ESDS, _EDC_ZERO_RECLEN=Y: IBM-1047 bytes with the
         * EBCDIC new-line X'15' as record boundary
         * (c-xl-programming-guide-cbcpx01_v3r2.txt:35038, :4920-4926).
         * The data set has no tag; under the ASCII build it still speaks
         * raw IBM-1047 with X'15' as the record delimiter
         * (docs/mvs-redirection.md, verified on z/OS 3.1).  Explicit hex,
         * not '\n' (which is X'0A' in this ASCII helper): record "A",
         * zero-length record, record "TAIL".
         */
        static const unsigned char text[] = {
            0xC1, 0x15,                   /* A */
            0x15,                         /* empty */
            0xE3, 0xC1, 0xC9, 0xD3, 0x15  /* TAIL */
        };
        rc |= put(f, text, sizeof text);
    } else {
        fclose(f);
        return 2;
    }
    if (fclose(f) != 0)
        rc |= 1;
    return rc;
}

int main(int argc, char **argv) {
    if (argc != 3)
        return 2;
    return load_records(argv[1], argv[2]);
}
C_END

# -Wno-sign-conversion matches the project's z/OS build flags for libc
# size/off_t interfaces in this throwaway fixture writer.
"$CC" -m64 -march=z15 -mtune=z15 -mzos-target=zosv3r1 \
    -fzos-le-char-mode=ascii -std=c23 -O3 \
    -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes \
    -Wconversion -Wno-sign-conversion -Wpedantic -Werror \
    -o "$work/load" "$work/load.c" || exit 1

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
load_records() {
    "$work/load" "//'$1'" "$2" || {
        echo "load failed: $2" >&2
        exit 1
    }
}
hex() {
    od -An -v -tx1 "$1" | tr -d ' \n' | tr 'A-F' 'a-f'
}
load_records "$small" small
load_records "$fit" fit
load_records "$over" over
load_records "$big" overbig
load_records "$zero" zero
load_records "$eol" eol

# 1. Declared maximum is above the shell cap, actual records are tiny.
cat <"//'$small'" >out 2>err
st=$?
printf 'declared-max-small: status=%s out=%s errbytes=%s\n' \
    "$st" "$(hex out)" "$(wc -c <err | tr -d ' ')"

# 2. A small record followed by an actual 65536-byte last record: both are
#    accepted, the boundary is framed once, and EOF does not drop the tail.
cat <"//'$fit'" >out 2>err
st=$?
bytes=$(wc -c <out | tr -d ' ')
nonf=$(tr -d 'F' <out | wc -c | tr -d ' ')
printf 'fit-65536: status=%s bytes=%s nonf=%s errbytes=%s\n' \
    "$st" "$bytes" "$nonf" "$(wc -c <err | tr -d ' ')"

# 3/4. Actually oversized records fail wholesale.
for c in "over-65537:$over" "over-70000:$big"; do
    label=${c%%:*}
    dsn=${c#*:}
    cat <"//'$dsn'" >out 2>err
    st=$?
    lines=$(wc -l <err | tr -d ' ')
    case $(cat err) in
    *"record exceeds 65536 bytes"*) diagnostic=yes ;;
    *) diagnostic=no ;;
    esac
    printf '%s: status=%s outbytes=%s lines=%s diagnostic=%s\n' \
        "$label" "$st" "$(wc -c <out | tr -d ' ')" "$lines" "$diagnostic"
done

# 5. Zero-length record between A and TAIL.
cat <"//'$zero'" >out 2>err
st=$?
printf 'zero-tail: status=%s out=%s errbytes=%s\n' \
    "$st" "$(hex out)" "$(wc -c <err | tr -d ' ')"

# 6. Decoded trailing 0x15 is payload newline plus framing newline.
cat <"//'$eol'" >out 2>err
st=$?
printf 'eol-0x15: status=%s out=%s errbytes=%s\n' \
    "$st" "$(hex out)" "$(wc -c <err | tr -d ' ')"

# 7. Empty cluster: only the empty-output contract is asserted here.  A
#    status=0/outbytes=0 result cannot show whether text open failed and
#    the rb,type=record fallback ran, or that the final fldata() accepted
#    the stream; proving that needs runtime trace or a design decision.
cat <"//'$empty'" >out 2>err
st=$?
printf 'fallback-empty: status=%s outbytes=%s errbytes=%s\n' \
    "$st" "$(wc -c <out | tr -d ' ')" "$(wc -c <err | tr -d ' ')"

# 8. Missing input: same status, empty stdout, one diagnostic naming the DSN.
cat <"//'$missing'" >out1 2>err1
st1=$?
cat <"//'$missing'" >out2 2>err2
st2=$?
if cmp -s err1 err2; then same=yes; else same=no; fi
lines=$(wc -l <err1 | tr -d ' ')
case $(cat err1) in
*"cannot open"*"$missing"*) named=yes ;;
*) named=no ;;
esac
printf 'missing: status=%s,%s same=%s outbytes=%s,%s lines=%s named=%s\n' \
    "$st1" "$st2" "$same" "$(wc -c <out1 | tr -d ' ')" \
    "$(wc -c <out2 | tr -d ' ')" "$lines" "$named"
