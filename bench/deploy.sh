#!/bin/sh
# A small deployment: lay out sources, render a config for each one,
# then check what was written.  find-free but sed, printf and test
# heavy, as the scripts this shell is meant for are.
rm -rf dep.tmp
mkdir -p dep.tmp/src dep.tmp/etc
printf '# generated\nlisten = PORT\nname = NAME\n' >dep.tmp/template
i=0
while [ $i -lt 100 ]; do
    printf 'name=svc%d\nport=%d\n' "$i" $((8000 + i)) >"dep.tmp/src/svc$i.conf"
    i=$((i + 1))
done
n=0
for f in dep.tmp/src/*.conf; do
    base=${f##*/}
    port=$(sed -n 's/^port=//p' "$f")
    name=$(sed -n 's/^name=//p' "$f")
    sed -e "s/PORT/$port/" -e "s/NAME/$name/" dep.tmp/template >"dep.tmp/etc/$base"
    n=$((n + 1))
done
bad=0
for f in dep.tmp/etc/*.conf; do
    if grep -q '^listen = 8[0-9][0-9][0-9]$' "$f"; then :; else bad=$((bad + 1)); fi
done
rm -rf dep.tmp
printf 'rendered=%d bad=%d\n' "$n" "$bad"
