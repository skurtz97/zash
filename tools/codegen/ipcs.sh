#!/usr/bin/env zash
# Print what `codegen dump` needs to know of a system dump.  z/OS only,
# with ZOAU (mvscmdauth, dls, tsocmd).
#
#   zash tools/codegen/ipcs.sh DATASET >FILE
#
# IPCS formats the dump twice.  LEDATA 'CM' has the registers and the PSW
# of the failure, which the dump's own status no longer has: LE asked for
# the dump after handling the condition, so a traceback from there starts
# inside LE and ends there.  With the stack pointer from the first,
# LEDATA 'CEEDUMP,DSA(...)' names the function that failed.  Its callers
# are in the CEEDUMP, if LE wrote one: TERMTHDACT(UADUMP) together with
# DYNDUMP(hlq,FORCE,TDUMP) gives both.
#
# IPCS_PARM is the IPCSPARM concatenation, for a system that keeps BLSCECT
# elsewhere.  The dump directory IPCS needs is made on the volume the dump
# is on, and deleted.
set -eu

[ $# -eq 1 ] || {
    echo 'usage: ipcs.sh DATASET' >&2
    exit 2
}
dsn=$(printf '%s' "$1" | tr '[:lower:]' '[:upper:]')
volume=$(dls -ls "$dsn" | awk 'NR == 1 { print $5 }')
[ -n "$volume" ] || {
    echo "ipcs.sh: $dsn: no such data set" >&2
    exit 1
}
parm=${IPCS_PARM:-SYS1.PARMLIB,shr:SYS1.IBM.PARMLIB,shr}
ddir=$(id -un | tr '[:lower:]' '[:upper:]').CODEGEN.DDIR
work=${TMPDIR:-$HOME}/codegen-ipcs.$$
mkdir "$work"
cleanup() {
    rm -rf "$work"
    tsocmd "DELETE '$ddir' CLUSTER" >/dev/null 2>&1 || :
}
trap cleanup EXIT

tsocmd "DEFINE CLUSTER(NAME('$ddir') INDEXED REUSE SHAREOPTIONS(1,3) \
KEYS(128 0) RECORDSIZE(2560 3072) CYLINDERS(10 5) VOLUMES($volume) \
CONTROLINTERVALSIZE(24576)) INDEX(NAME('$ddir.I') \
CONTROLINTERVALSIZE(4096)) DATA(NAME('$ddir.D'))" >"$work/define" 2>&1 || {
    cat "$work/define" >&2
    exit 1
}

# SYSTSIN records are 80 bytes, so the long command is continued.
ledata() {
    cat >"$work/in" <<EOF
IPCS
SETDEF DSNAME('$dsn') -
  NOLIST NOCONFIRM NOPRINT TERMINAL
VERBX LEDATA '$1'
END
EOF
    mvscmdauth --pgm=IKJEFT01 --sysproc=SYS1.SBLSCLI0,shr --ipcsparm="$parm" \
        --ipcsddir="$ddir,shr" --ipcsprnt=dummy --ipcstoc=dummy \
        --systsin="$work/in" --systsprt="$work/out" --sysprint=dummy || {
            cat "$work/out" >&2
            exit 1
        }
    cat "$work/out"
}

ledata CM >"$work/cm"
cat "$work/cm"
dsa=$(awk '
    /GPR04:/ { r4 = $0; sub(/.*GPR04:/, "", r4); split(r4, w, " ") }
    / PSW:/ && !/PSW:00000000 00000000 00000000 00000000/ {
        print w[1] w[2]
        exit
    }' "$work/cm")
[ -n "$dsa" ] || {
    echo "ipcs.sh: $dsn: LE has no condition in it" >&2
    exit 1
}
ledata "CEEDUMP,DSA($dsa)"
