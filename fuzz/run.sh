#!/bin/sh
# Fuzz one target for a while: sh fuzz/run.sh fuzz-NAME SECONDS
#
# Its output is kept until it ends and then printed whole, so that several
# can run at once (`./build.sh fuzz FUZZJOBS=8`).  Inputs are of up to 512 bytes
# unless the target is listed in the case.
set -u
n=${1#fuzz-}
len=512
case $n in
pattern | printf) len=256 ;;
complete | history) len=1024 ;;
mvsfmt | parser | zashfmt | zashcheck) len=4096 ;;
esac
mkdir -p "fuzz/corpus/$n" || exit 1
log=fuzz/corpus/$n.log
status=0
# Committed seeds are deterministic regression tests: run each enough times
# to catch state that leaks from one input to the next.
if [ -d "fuzz/seeds/$n" ]; then
    for seed in "fuzz/seeds/$n"/*; do
        [ -f "$seed" ] || continue
        if ! "./$1" -runs=12 "$seed" >"$log" 2>&1; then
            echo "=== $1: regression seed $seed failed"
            cat "$log"
            rm -f "$log"
            exit 1
        fi
    done
fi
"./$1" -max_total_time="$2" -max_len="$len" "fuzz/corpus/$n" >"$log" 2>&1 ||
    status=1
echo "=== $1: exit $status"
cat "$log"
rm -f "$log"
exit "$status"
