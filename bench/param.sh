#!/bin/sh
# Parameter expansion: trimming and length, 20000 times.
v=/usr/local/lib/zash/bin/zash
i=0
n=0
while [ $i -lt 40000 ]; do
    b=${v##*/}
    d=${v%/*}
    f=${v#*/}
    g=${v%%/*}
    n=$((n + ${#b} + ${#d} + ${#f} + ${#g}))
    i=$((i + 1))
done
echo "$n"
