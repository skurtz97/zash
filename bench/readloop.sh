#!/bin/sh
# Read a file line by line, split fields, count.
awk 'BEGIN { for (i = 0; i < 40000; i++) print "user" i ":x:" i ":100:/home/user" i }' >bench.tmp
n=0
while IFS=: read -r name pw uid gid home; do
    case $home in */user*) n=$((n + uid % 3)) ;; esac
done <bench.tmp
rm -f bench.tmp
echo $n
