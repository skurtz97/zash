#!/usr/bin/env zash
# unix-csv-report.sh: Parse a 3-column CSV file (name,status,count) safely
# with while IFS=, read -r and print totals by status.
#
# Usage: unix-csv-report.sh DATA.csv
set -eu

if [ $# -ne 1 ]; then
    printf 'usage: %s DATA.csv\n' "$0" >&2
    exit 2
fi

csv=$1
if [ ! -f "$csv" ]; then
    printf 'error: file not found: %s\n' "$csv" >&2
    exit 1
fi

ok_total=0
err_total=0
row=0

while IFS=, read -r name status count; do
    row=$((row + 1))
    if [ "$row" -eq 1 ] && [ "$name" = "name" ]; then
        continue
    fi
    case "$status" in
    OK)
        ok_total=$((ok_total + count))
        ;;
    ERR)
        err_total=$((err_total + count))
        ;;
    *)
        printf 'row %d: unknown status %s for %s\n' "$row" "$status" "$name" >&2
        ;;
    esac
done < "$csv"

printf 'OK total:  %d\n' "$ok_total"
printf 'ERR total: %d\n' "$err_total"
