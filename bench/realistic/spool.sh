#!/bin/sh
# A spool drainer, the job a cron entry runs every minute: take every
# job file out of the inbox in name order, check its payload against the
# checksum the producer stamped on it, fall back to the mirror copy when
# the primary was written short, render the job to a report, post its
# control total to the ledger, and dead-letter the jobs whose payload is
# bad in both places.  A verify pass re-reads every report's total, and
# a report closes the run.
#
# Exercises read loops with IFS, cksum in a command substitution,
# functions and printf tables, parameter expansion for the job id,
# arithmetic on cents, sed/awk/cut/sort/uniq/head pipelines, and a trap
# that leaves no half-written spool behind.
set -u
root=$(pwd)/spool.$$
mkdir -p "$root/inbox" "$root/data" "$root/mirror" "$root/done" \
    "$root/dead" "$root/archive" || exit 1
cd "$root" || exit 1
trap 'cd /; rm -rf "$root"' EXIT
trap 'exit 1' INT TERM HUP

# The producer: one payload per job, a manifest of what it wrote.
awk 'BEGIN {
    split("print mail fax", q, " ")
    for (i = 1; i <= 36; i++) {
        id = sprintf("J%03d", i)
        queue = q[(i % 3) + 1]
        cust = sprintf("C%02d", ((i * 5) % 12) + 1)
        rows = (i % 9 == 0) ? 0 : 3 + (i * 7) % 7
        f = "data/" id ".dat"
        for (j = 1; j <= rows; j++)
            printf "WID-%03d,%d,%d\n", (i * 13 + j * 7) % 200,
                1 + (i + j) % 5, 250 + (i * j * 37) % 5000 >f
        if (rows == 0) printf "" >f
        close(f)
        flag = "ok"
        if (i % 13 == 0) flag = "bad"
        else if (i % 7 == 0) flag = "short"
        printf "%s|%s|%s|%s|%s\n", id, queue, cust, id ".dat", flag >"plan"
    }
}'

# Stamp each job with the checksum of the good payload, then damage the
# ones the seed says were written short (and the ones with no mirror).
while IFS='|' read -r id queue cust data flag; do
    want=$(cksum <"data/$data")
    printf '%s|%s|%s|%s\n' "$queue" "$cust" "$data" "$want" \
        >"inbox/$id.job"
    case $flag in
    short)
        cp "data/$data" "mirror/$data"
        printf 'WID-000,1,1\n' >"data/$data"
        ;;
    bad) printf 'WID-000,1,1\n' >"data/$data" ;;
    esac
done <plan

# Cents to d.cc, keeping the sign.
money() {
    m=$1
    sign=
    case $m in -*) sign=- m=${m#-} ;; esac
    printf '%s%d.%02d' "$sign" $((m / 100)) $((m % 100))
}

# One job: a table of priced lines and a control total.
render() { # id queue customer srcdir payload
    total=0
    {
        printf 'JOB %s  %s  %s\n' "$1" "$2" "$3"
        printf '%-10s %4s %10s %12s\n' item qty price amount
        while IFS=, read -r sku qty price; do
            [ -n "$sku" ] || continue
            amt=$((qty * price))
            total=$((total + amt))
            printf '%-10s %4d %10s %12s\n' "$sku" "$qty" \
                "$(money "$price")" "$(money "$amt")"
        done <"$4/$5"
        printf 'TOTAL %s\n' "$(money "$total")"
    } >"done/$1.rpt"
    printf '%s|%s|%s|%s\n' "$1" "$2" "$3" "$total" >>ledger
}

started=0 completed=0 recovered=0 dead=0
: >ledger
: >dead.lst
for f in inbox/*.job; do
    [ -f "$f" ] || continue
    started=$((started + 1))
    b=${f##*/}
    id=${b%.job}
    IFS='|' read -r queue cust data want <"$f"
    # The producer may have been cut off mid-write; the mirror is the
    # copy taken before it started, so a short primary is retried there.
    got=$(cksum <"data/$data")
    src=data
    if [ "$got" != "$want" ]; then
        got=
        if [ -f "mirror/$data" ]; then
            got=$(cksum <"mirror/$data")
        fi
        if [ -n "$got" ] && [ "$got" = "$want" ]; then
            src=mirror
            recovered=$((recovered + 1))
        else
            dead=$((dead + 1))
            printf '%s %s\n' "$id" "$queue" >>dead.lst
            mv "$f" dead/
            continue
        fi
    fi
    render "$id" "$queue" "$cust" "$src" "$data"
    completed=$((completed + 1))
    mv "$f" archive/
done

# Verify: every posted total must be what the report itself says.
checked=0 failed=0
while IFS='|' read -r id queue cust total; do
    checked=$((checked + 1))
    got=$(sed -n 's/^TOTAL //p' "done/$id.rpt")
    if [ "$got" != "$(money "$total")" ]; then
        failed=$((failed + 1))
        printf '%s %s\n' "$id" "$queue" >>failed.lst
    fi
done <ledger

cut -d'|' -f2 ledger | sort -u >queues

cat <<EOF
SPOOL RUN
=========
jobs in inbox $started
completed     $completed
  recovered   $recovered (short payload, mirror used)
dead-lettered $dead
verified      $checked ($failed failed)

by queue:
EOF
while read -r q; do
    n=$(awk -F'|' -v q="$q" '$2 == q { n++ } END { print n + 0 }' ledger)
    s=$(awk -F'|' -v q="$q" '$2 == q { s += $4 } END { printf "%.0f", s }' ledger)
    printf '  %-8s %3d jobs %12s\n' "$q" "$n" "$(money "$s")"
done <queues

echo
echo "dead letters:"
if [ -s dead.lst ]; then
    while read -r id q; do
        printf '  %s  %-6s checksum mismatch, no mirror copy\n' "$id" "$q"
    done <dead.lst
else
    echo "  none"
fi

echo
echo "top customers by value:"
awk -F'|' '{ n[$3]++; s[$3] += $4 }
    END { for (c in n) printf "%s|%.0f|%d\n", c, s[c], n[c] }' ledger |
    sort -t'|' -k2,2nr -k1,1 | head -5 |
    while IFS='|' read -r c s n; do
        printf '  %-6s %2d jobs %12s\n' "$c" "$n" "$(money "$s")"
    done
