#!/bin/sh
# (( )) as a command, which ksh93 has and ksh88 does not (ksh88 has let
# and $(( ))).  Shells without it are reported as n/a.
( ((1)) ) 2>/dev/null || exit 3
i=0
sum=0
while ((i < 200000)); do
    ((sum += (i % 100) * 2))
    ((i += 1))
done
echo "$i $sum"
