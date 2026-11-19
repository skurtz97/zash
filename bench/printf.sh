#!/bin/sh
# The printf builtin formatting 20000 lines into a file.
i=0
: >out
while [ $i -lt 40000 ]; do
    printf '%s %05d %s\n' "row" "$i" "x" >>out
    i=$((i + 1))
done
wc -l <out
