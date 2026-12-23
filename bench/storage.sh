#!/bin/sh
# What storage does zash use?  z/OS only: Language Environment says.
#
#   sh bench/storage.sh [SHELL [DIR]]     (default ./zash build/storage)
#
# Runs each workload under RPTOPTS(ON) and RPTSTG(ON), keeps LE's whole
# report in DIR/NAME.txt and prints one line of it per workload.  Storage,
# unlike time, does not depend on how busy the system is, so two runs of
# one build agree and a difference between two builds is the change.
#
# _CEE_RUNOPTS is set, not added to, so the options are the same whoever
# runs it.  HEAPCHK is left off: it adds storage of its own, and
# `lua build.lua zos-leakcheck` is the run for it.
set -u

if [ "$(uname -s)" != OS/390 ]; then
    echo "storage.sh: needs z/OS: Language Environment writes the report" >&2
    exit 2
fi
zash=${1:-./zash}
dir=${2:-build/storage}
bench=$(dirname "$0")
opts='POSIX(ON),FILETAG(AUTOCVT,AUTOTAG),RPTOPTS(ON),RPTSTG(ON)'
mkdir -p "$dir" || exit 1
rm -f "$dir"/*.txt
failed=0

# row NAME ARG...: run the shell with ARGs, print NAME's line.
row() {
    name=$1
    shift
    if ! _CEE_RUNOPTS=$opts "$zash" "$@" >/dev/null 2>"$dir/$name.txt"; then
        echo "storage.sh: $name: the shell failed, see $dir/$name.txt" >&2
        failed=1
        return
    fi
    # A program the workload runs inherits the options and reports too.
    # The shell ends last, so the last report is its own.
    /bin/awk -v name="$name" '
        /Storage Report for Enclave/ { sect = ""; n = 0; split("", v) }
        /STACK64 statistics/         { sect = "stack" }
        /HEAP statistics/            { sect = $1 " " $2 }
        /Largest used by any thread/ { v["stack"] = $NF; n++ }
        sect == "64bit User" && /Total heap storage used/ { v["user"] = $NF; n++ }
        sect == "64bit Library" && /Total heap storage used/ { v["lib"] = $NF; n++ }
        sect == "64bit User" && /Get Heap requests/  { v["get"] = $NF; n++ }
        sect == "64bit User" && /Free Heap requests/ { v["free"] = $NF; n++ }
        sect == "64bit User" && /segments allocated/ { v["seg"] = $NF; n++ }
        END {
            if (n != 6)
                exit 1
            printf "%-10s %10s %10s %8s %9s %9s %9s\n", name, v["user"],
                v["lib"], v["stack"], v["seg"], v["get"], v["free"]
        }
    ' "$dir/$name.txt" || {
        echo "storage.sh: $name: no storage report in $dir/$name.txt" >&2
        failed=1
    }
}

printf '%-10s %10s %10s %8s %9s %9s %9s\n' workload 'user heap' \
    'lib heap' stack segments gets frees
row startup -c :
for w in loop functions recurse strings heredoc readloop; do
    row "$w" "$bench/$w.sh"
done
echo "reports in $dir"
exit "$failed"
