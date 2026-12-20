#!/usr/bin/env zash
# Measure two builds of zash, and count which functions the workloads
# enter.  z/OS only; `codegen bench` shows the result.
#
#   zash tools/codegen/bench.sh OLD NEW COUNTED OUT
#
# The first three are builds by build.sh, COUNTED one with `calls` and of
# the same source as NEW.  OUT/results gets, for each workload,
#
#   CPU time          bench/run.sh, or bench/startup.sh's wall time
#   heap and stack    bench/storage.sh
#   function entries  the counted build (calls.c)
#
# The machine is shared and noise only ever adds time, so each time is the
# lowest of BENCH_R rounds (default 5), and the two builds take turns.
# Nothing else is run while the clock is.  The counted build is only
# counted with: its times would be the counters'.
set -eu

[ $# -eq 4 ] || {
    echo 'usage: bench.sh OLD NEW COUNTED OUT' >&2
    exit 2
}
if [ "$(uname -s)" != OS/390 ]; then
    echo 'bench.sh: needs z/OS: the builds run there' >&2
    exit 2
fi
root=$(cd "$(dirname "$0")/../.." && pwd)
old=$(cd "$1" && pwd)
new=$(cd "$2" && pwd)
counted=$(cd "$3" && pwd)
mkdir -p "$4"
out=$(cd "$4" && pwd)
shell=${SCRIPTSH:-zash}
rounds=${BENCH_R:-5}
BENCH='loop functions recurse strings heredoc readloop'
export BENCH
bench=$root/bench
export BENCH_CLOCK="$root/build/zos-tools/cpu"
export BENCH_NOW="$root/build/zos-tools/now"

rm -rf "$out"/*.txt "$out/results" "$out/work"
mkdir "$out/work"
trap 'rm -rf "$out/work"' EXIT
cd "$out/work"

i=0
while [ "$i" -lt "$rounds" ]; do
    i=$((i + 1))
    echo "round $i of $rounds" >&2
    BENCH_R=1 "$shell" "$bench/run.sh" "$old/zash=old" "$new/zash=new" \
        >>"$out/cpu.txt"
    BENCH_R=1 "$shell" "$bench/startup.sh" "$old/zash=old" "$new/zash=new" \
        >>"$out/startup.txt"
done
echo 'storage' >&2
"$shell" "$bench/storage.sh" "$old/zash" "$out/storage-old" >"$out/old.txt"
"$shell" "$bench/storage.sh" "$new/zash" "$out/storage-new" >"$out/new.txt"

# lowest FILE ROW COLUMN: the least of the numbers there.
lowest() {
    awk -v row="$2" -v col="$3" '
        $1 == row && $col ~ /^[0-9.]+$/ && (low == "" || $col + 0 < low + 0) {
            low = $col
        }
        END {
            if (low == "")
                exit 1
            print low
        }' "$1" || {
        echo "bench.sh: $1: no time for $2" >&2
        exit 1
    }
}

# storage NAME COLUMN WHAT: a figure from both storage reports.
storage() {
    a=$(awk -v row="$1" -v col="$2" '$1 == row { print $col }' "$out/old.txt")
    b=$(awk -v row="$1" -v col="$2" '$1 == row { print $col }' "$out/new.txt")
    echo "figure $a $b $3"
}

echo 'function entries' >&2
for w in startup $BENCH; do
    echo "workload $w"
    if [ "$w" = startup ]; then
        a=$(lowest "$out/startup.txt" old 2)
        b=$(lowest "$out/startup.txt" new 2)
        echo "figure $a $b start_ms"
        a=$(lowest "$out/startup.txt" old 3)
        b=$(lowest "$out/startup.txt" new 3)
        echo "figure $a $b script_start_ms"
        set -- -c :
    else
        a=$(lowest "$out/cpu.txt" "$w" 2)
        b=$(lowest "$out/cpu.txt" "$w" 3)
        echo "figure $a $b cpu_s"
        set -- "$bench/$w.sh"
    fi
    storage "$w" 2 heap_bytes
    storage "$w" 4 stack
    storage "$w" 6 heap_requests
    "$counted/calls-run" "$out/work/counters" "$counted/zash" "$@"
done >"$out/results"
