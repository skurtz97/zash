# Kernel CSPRNG entropy (`sys_random_bytes()` / `BPX4GRD`) for `$RANDOM`
# seeding and temporary-file creation (`sh_tmpfile()`).

# 1. Back-to-back shells started in the same second get distinct `$RANDOM`
#    sequences rather than correlated `time() ^ pid` seeds.
a=$("$TSH" -c 'echo "$RANDOM:$RANDOM:$RANDOM"')
b=$("$TSH" -c 'echo "$RANDOM:$RANDOM:$RANDOM"')
c=$("$TSH" -c 'echo "$RANDOM:$RANDOM:$RANDOM"')
d=$("$TSH" -c 'echo "$RANDOM:$RANDOM:$RANDOM"')
if [ "$a" = "$b" ] && [ "$b" = "$c" ] && [ "$c" = "$d" ]; then
    echo "entropy: identical"
else
    echo "entropy: distinct"
fi

# 2. Explicit `RANDOM=seed` remains deterministic.
s1=$("$TSH" -c 'RANDOM=42; echo "$RANDOM:$RANDOM:$RANDOM"')
s2=$("$TSH" -c 'RANDOM=42; echo "$RANDOM:$RANDOM:$RANDOM"')
[ "$s1" = "$s2" ] && echo "seeded: deterministic" || echo "seeded: mismatch"

# 3. Rapid large here-documents exercise `sh_tmpfile()` with random suffixes.
mkdir tmpdir
TMPDIR=$PWD/tmpdir
export TMPDIR
big=$(awk 'BEGIN { for (i = 0; i < 1200; i++) printf "%030d\n", i }')
ok=1
for i in 1 2 3 4 5; do
    n=$(wc -c <<EOF | tr -d ' '
$big
EOF
    )
    [ "$n" -gt 32768 ] || ok=0
done
echo "heredocs: ok=$ok leftover=$(ls -A tmpdir | wc -l | tr -d ' ')"
