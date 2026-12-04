#!/bin/sh
# A nightly settlement batch, start to finish: generate a day's
# transactions, validate every record, post the good ones to per-account
# balances, log the bad ones with a reason, and write the report.
#
# The shape of a real batch script: IFS-split read loops, case
# validation, functions, eval'd per-key variables (no arrays in POSIX),
# arithmetic, command substitution, a side descriptor for the reject
# log, sort/uniq/head pipelines and a here-document for the report.
set -u
awk 'BEGIN {
    for (i = 1; i <= 20000; i++) {
        acct = sprintf("AC%03d", (i * 37) % 120)
        amt = (i * 7919) % 100000
        type = (i % 5 == 0) ? "DR" : "CR"
        if (i % 97 == 0) amt = "x" amt
        if (i % 211 == 0) type = "ZZ"
        if (i % 389 == 0) acct = ""
        printf "%06d,%s,%s,%s,%02d\n", i, acct, type, amt, i % 24
    }
}' >txn.csv

# Cents to d.cc, keeping the sign.
money() {
    m=$1
    s=
    case $m in -*) s=- m=${m#-} ;; esac
    printf '%s%d.%02d' "$s" $((m / 100)) $((m % 100))
}

reject() {
    rejects=$((rejects + 1))
    printf '%s %s\n' "$1" "$2" >&3
}

# Add signed cents to an account, remembering each account once.
post() {
    eval "cur=\${bal_$1:-}"
    if [ -z "$cur" ]; then
        cur=0
        printf '%s\n' "$1" >>accts.lst
    fi
    eval "bal_$1=\$((cur + \$2))"
}

: >accts.lst
posted=0 rejects=0 credits=0 debits=0
exec 3>rejects.log
while IFS=, read -r id acct type amt hour; do
    case $acct in
    AC[0-9][0-9][0-9]) ;;
    *) reject "$id" no-account; continue ;;
    esac
    case $amt in
    '' | *[!0-9]*) reject "$id" bad-amount; continue ;;
    esac
    case $type in
    CR) post "$acct" "$amt"; credits=$((credits + amt)) ;;
    DR) post "$acct" "-$amt"; debits=$((debits + amt)) ;;
    *) reject "$id" "bad-type:$type"; continue ;;
    esac
    eval "n=\${hr_$hour:-0}"
    eval "hr_$hour=\$((n + 1))"
    posted=$((posted + 1))
done <txn.csv
exec 3>&-

# Balances: every account, then the classes the report wants.
over=0 big=0 sum=0
: >bal.txt
sort accts.lst >accts.srt
while read -r a; do
    eval "b=\$bal_$a"
    sum=$((sum + b))
    if [ "$b" -lt 0 ]; then
        over=$((over + 1))
    elif [ "$b" -gt 1000000 ]; then
        big=$((big + 1))
    fi
    printf '%s %d\n' "$a" "$b" >>bal.txt
done <accts.srt
naccts=$(wc -l <accts.srt)
naccts=$((naccts))
net=$((credits - debits))
if [ "$sum" -eq "$net" ]; then check=balanced; else check="OUT BY $((sum - net))"; fi

cat <<EOF
SETTLEMENT REPORT
=================
records posted   $posted
records rejected $rejects
accounts         $naccts ($over overdrawn, $big over 10000.00)
credits          $(money $credits)
debits           $(money $debits)
net              $(money $net)
ledger check     $check
EOF

echo
echo "lowest balances:"
sort -k2,2n -k1,1 bal.txt | head -5 | while read -r a b; do
    printf '  %-6s %12s\n' "$a" "$(money "$b")"
done
echo "highest balances:"
sort -k2,2nr -k1,1 bal.txt | head -5 | while read -r a b; do
    printf '  %-6s %12s\n' "$a" "$(money "$b")"
done

echo "rejects by reason:"
cut -d' ' -f2 rejects.log | sort | uniq -c | while read -r n why; do
    printf '  %-12s %4d\n' "$why" "$n"
done

echo "postings by hour (# = 50):"
for h in 00 01 02 03 04 05 06 07 08 09 10 11 12 13 14 15 16 17 18 19 20 21 22 23; do
    eval "n=\${hr_$h:-0}"
    bar=
    i=0
    while [ $i -lt $((n / 50)) ]; do
        bar="$bar#"
        i=$((i + 1))
    done
    printf '  %s %4d %s\n' "$h" "$n" "$bar"
done
rm -f txn.csv accts.lst accts.srt bal.txt rejects.log
