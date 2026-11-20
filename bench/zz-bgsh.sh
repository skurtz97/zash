#!/bin/sh
i=0
while [ $i -lt 200 ]; do
    /bin/sh -c : &
    i=$((i + 1))
done
wait
echo "$i"
