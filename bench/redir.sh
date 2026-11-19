#!/bin/sh
# Opening, truncating and appending a file 2000 times each.
i=0
: >out
while [ $i -lt 6000 ]; do
    printf '%s\n' "$i" >out
    printf '%s\n' x >>out
    i=$((i + 1))
done
wc -l <out
