#!/usr/bin/env zash
# Disassemble the shell's own code from a built program object with the
# HLASM Toolkit Feature's disassembler, ASMDASM.  z/OS only, with ZOAU
# (mvscmd, dtouch, drm) and the Toolkit in ASM.SASMMOD2.
#
#   zash tools/dasm.sh PROGRAM OUTDIR
#
# Two sections are disassembled, each into OUTDIR as NAME.s (source) and
# NAME.lst (ASMDASM's listing: ESD, RLD, label table, text):
#
#   zash       the C code, the largest section in class C_CODE64
#   zash_os31  ZASHOS31, the AMODE 31 thunk (src/zos_os31.s), in B_TEXT
#
# The binder names the C section ($PRIV000010 today), so it is looked up in
# an AMBLIST map of PROGRAM rather than written here.  ASMDASM reads only
# the first 8 characters of a CSECT name (ASMD001 is "name over 8
# characters"), which is enough with the class given: C_CODE64 holds only
# that section and CELQSTRT.  The thunk's section, ZASHOS31#C, cannot be
# named at all -- ASMDASM ends abnormally on "ZASHOS31#C B_TEXT" -- but it
# is the module's ESDID 0001, which ASMDASM takes when no CSECT is given;
# its title is checked to say so.  The Language Environment parts of the
# module are not disassembled: ASMDASM stops on their copyright notices
# (ASMD010), and they are not ours to.
#
# ASMDASM reads a program object only as a PDSE member, so PROGRAM is copied
# into a PDSE made for the run and deleted after it.  It goes under the
# user's HLQ.  Output comes back as untagged IBM-1047 records; it is
# converted to ISO8859-1 and tagged, like every other text file in the tree.
set -eu

[ $# -eq 2 ] || {
    echo 'usage: dasm.sh PROGRAM OUTDIR' >&2
    exit 2
}
prog=$1
out=$2
steplib=${ASMDASM_STEPLIB:-ASM.SASMMOD2}

[ -f "$prog" ] || {
    echo "dasm.sh: $prog: no such file" >&2
    exit 1
}
mkdir -p "$out"
# mvscmd takes a path that does not start with / for a data set name
# (BGYSC0214E Invalid dataset name BUILD/DASM/...), so OUTDIR is made absolute.
out=$(cd "$out" && pwd)

# The commands below get no input except where it is meant for ASMDASM:
# ZOAU's commands read stdin.

# AMBLIST lists each class's elements as "offset length ED rmode alignment
# name"; the C code is the longest element of C_CODE64 (the other one is
# CELQSTRT, LE's entry stub).
map=$out/zash.map
echo ' LISTLOAD OUTPUT=MAP' | amblist "$prog" > "$map"
csect=
best=0
for pair in $(awk '
    /RESIDENT CLASS:/ { in_code = ($NF == "C_CODE64"); next }
    in_code {
        for (i = 2; i <= NF; i++)
            if ($i == "ED") { print $(i - 1) ":" $NF; break }
    }' "$map"); do
    len=$((0x${pair%%:*}))
    if [ "$len" -gt "$best" ]; then
        best=$len
        csect=${pair#*:}
    fi
done
[ -n "$csect" ] || {
    echo "dasm.sh: no C_CODE64 section in $prog (map: $map)" >&2
    exit 1
}

hlq=$(id -un | tr '[:lower:]' '[:upper:]')
lib=$hlq.ZASH.A$(($$ % 10000000))
# Redirect ZOAU stdout away from the caller's fd 1: ZOAU truncates regular
# files inherited on stdout, leaving leading NUL holes in redirected CI logs.
dtouch -tpdse -ru "$lib" </dev/null >/dev/null
trap 'drm "$lib" </dev/null >/dev/null 2>&1 || echo "dasm.sh: delete $lib" >&2' EXIT
cp -X "$prog" "//'$lib(ZASH)'"

# dasm NAME [CSECT CLASS]: one Module-CSECT statement, one run.
dasm() {
    name=$1
    shift
    rm -f "$out/$name.in.asc" "$out/$name.in.ebc" "$out/$name.mvscmd.log" \
        "$out/$name.s.ebc" "$out/$name.lst.ebc"
    # Pass SYSIN as an untagged IBM-1047 file rather than --sysin=stdin to
    # avoid short-pipe races with mvscmd (ASMD001) and keep ZOAU off stdout.
    printf 'ZASH %s\n' "$*" > "$out/$name.in.asc"
    iconv -f ISO8859-1 -t IBM-1047 "$out/$name.in.asc" > "$out/$name.in.ebc"
    chtag -r "$out/$name.in.ebc"
    if ! mvscmd --pgm=ASMDASM --steplib="$steplib" --syslib="$lib" \
            --sysin="$out/$name.in.ebc,recfm=FB,lrecl=80,filedata=text" \
            --sysprint="$out/$name.lst.ebc,recfm=FBA,lrecl=121,blksize=3630,filedata=text" \
            --syspunch="$out/$name.s.ebc,recfm=FB,lrecl=80,blksize=3200,filedata=text" \
            </dev/null > "$out/$name.mvscmd.log" 2>&1; then
        cat "$out/$name.mvscmd.log" >&2
        rm -f "$out/$name.in.asc" "$out/$name.in.ebc" "$out/$name.mvscmd.log"
        return 1
    fi
    rm -f "$out/$name.in.asc" "$out/$name.in.ebc" "$out/$name.mvscmd.log"
    for f in "$name.s" "$name.lst"; do
        iconv -f IBM-1047 -t ISO8859-1 "$out/$f.ebc" > "$out/$f"
        chtag -tc ISO8859-1 "$out/$f"
        rm -f "$out/$f.ebc"
    done
    printf '%s  CSECT %s, %s lines\n' "$out/$name.s" \
        "$(sed -n '1s/.* CSECT \([^ ]*\) .*/\1/p' "$out/$name.s")" \
        "$(wc -l < "$out/$name.s" | tr -d ' ')"
}

dasm zash "$csect" C_CODE64
dasm zash_os31
case $(head -n 1 "$out/zash_os31.s") in
"ZASHOS31 TITLE 'Disassembly of CSECT ZASHOS31 "*) ;;
*)
    echo "dasm.sh: ESDID 0001 of $prog is not ZASHOS31: $out/zash_os31.s" >&2
    exit 1
    ;;
esac
