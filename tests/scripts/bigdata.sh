# Integration: large data through pipelines, command substitution and
# here-documents; nothing may be lost or deadlock.
awk 'BEGIN { for (i = 1; i <= 50000; i++) print i, "line", i * 3 }' >data
wc -l <data | tr -d ' '
cksum <data | cut -d' ' -f1 >sum1
cat data | cat | cat | cksum | cut -d' ' -f1 >sum2
cmp -s sum1 sum2 && echo "pipeline intact"
big=$(cat data)
printf '%s\n' "$big" | cat | cksum | cut -d' ' -f1 >sum3
cmp -s sum1 sum3 && echo "command substitution intact"
n=0; while read -r a b c; do n=$((n + c)); done <data; echo "sum: $n"
printf '%s\n' "$big" | while read -r a b c; do :; done; echo "read loop: $a"
x=$(printf '%070000d' 0 | wc -c | tr -d ' '); echo "70000 bytes: $x" | tr -s ' '
y=$(printf '%070000d' 0 | tr 0 x | tr x y | wc -c | tr -d ' '); echo "through tr: $y" | tr -s ' '
printf '%0100000d\n' 0 | { read -r l; echo "${#l}"; }
cat <<EOF2 | wc -c | tr -d ' '
$big
EOF2
z=$( (echo a; printf '%080000d' 7 >&2) 2>/dev/null ); echo "stderr discarded: $z"
seq_sh() { i=0; while [ $i -lt "$1" ]; do echo $i; i=$((i + 1)); done; }
seq_sh 3000 | tail -n 1
echo $(seq_sh 2000) | wc -w | tr -d ' '
