#!/bin/sh
# case dispatch with several pattern lists, 20000 times.
i=0
n=0
while [ $i -lt 60000 ]; do
    case $((i % 7)) in
    0|2|4) n=$((n + 1)) ;;
    1|3) n=$((n + 2)) ;;
    5) n=$((n + 3)) ;;
    *) n=$((n + 4)) ;;
    esac
    i=$((i + 1))
done
echo "$n"
