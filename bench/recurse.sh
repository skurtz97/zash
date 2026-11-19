#!/bin/sh
# Recursive function calls, 60 deep, 200 times.
walk() {
    [ "$1" -gt 0 ] && walk $(($1 - 1))
    return 0
}
i=0
while [ $i -lt 500 ]; do
    walk 60
    i=$((i + 1))
done
echo "$i"
