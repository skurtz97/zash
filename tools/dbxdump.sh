#!/usr/bin/env zash
# Open a system dump in dbx.  z/OS only, with ZOAU (tsocmd, dls, dtouch).
#
#   zash tools/dbxdump.sh DUMP
#
# DUMP is a file, or the name of a data set.
#
# dbx reads a dump through IPCS, which needs a dump directory.  dbx would
# make one itself, but from an environment where TSO refuses DEFINE CLUSTER,
# and on a volume VSAM01.  So one is made here, named to dbx, and deleted.
#
# It goes on DDIR_VOLUME, or else where the system puts a new data set.
set -eu

[ $# -eq 1 ] || {
    echo 'usage: dbxdump.sh DUMP' >&2
    exit 2
}
if [ -f "$1" ]; then
    dump=$1
else
    dsn=$(printf '%s' "$1" | tr '[:lower:]' '[:upper:]')
    dls "$dsn" </dev/null >/dev/null 2>&1 || {
        echo "dbxdump.sh: $1: no such file or data set" >&2
        exit 1
    }
    dump="//'$dsn'"
fi

# The commands below get no input: it is meant for dbx.

# dbx puts the user ID in front of the name it is given.
name=ZASH.D$(($$ % 10000000))
ddir=$(id -un | tr '[:lower:]' '[:upper:]').$name

volume=${DDIR_VOLUME:-}
if [ -z "$volume" ]; then
    dtouch -tseq "$ddir" </dev/null
    volume=$(dls -ls "$ddir" </dev/null | awk 'NR == 1 { print $5 }')
    drm "$ddir" </dev/null
fi

# IPCS can hold the directory for a moment after dbx has ended.
cleanup() {
    for wait in 1 2 4 8; do
        out=$(tsocmd "DELETE '$ddir' CLUSTER" </dev/null 2>&1) && return
        sleep "$wait"
    done
    printf 'dbxdump.sh: delete %s later (end dbx with quit):\n%s\n' "$ddir" "$out" >&2
}
out=$(tsocmd "DEFINE CLUSTER(NAME('$ddir') INDEXED REUSE SHAREOPTIONS(1,3) \
KEYS(128 0) RECORDSIZE(2560 3072) CYLINDERS(10 5) VOLUMES($volume) \
CONTROLINTERVALSIZE(24576)) INDEX(NAME('$ddir.I') \
CONTROLINTERVALSIZE(4096)) DATA(NAME('$ddir.D'))" </dev/null 2>&1) || {
    printf '%s\n' "$out" >&2
    exit 1
}
trap cleanup EXIT

# dbx64.dll is in /usr/lib, which LIBPATH need not have: `ssh host command`
# reads no profile, only ~/.ssh/environment.
export LIBPATH="/usr/lib:${LIBPATH:-}" _DBX_GCOREDDIRSTR="DSN($name)"

# Without `quit`, at the end of its input, dbx is killed and IPCS keeps the
# directory for minutes.
if [ -t 0 ]; then
    /bin/dbx -C "$dump"
else
    { cat; echo quit; } | /bin/dbx -C "$dump"
fi
