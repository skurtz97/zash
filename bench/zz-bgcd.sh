#!/bin/sh
i=0
while [ $i -lt 200 ]; do
    ( cd / ) &
    i=$((i + 1))
done
wait
echo "$i"
