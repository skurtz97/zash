#!/bin/sh
# Parameter expansion, pattern matching and case.
i=0; n=0
p=/usr/local/lib/libexample.so.1.2.3
while [ $i -lt 60000 ]; do
    b=${p##*/}; d=${p%/*}; e=${b%%.*}; x=${b#*.}
    case $b in lib*.so*) n=$((n + ${#e})) ;; *) n=0 ;; esac
    i=$((i + 1))
done
echo $n
