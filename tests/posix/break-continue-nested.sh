# Nested break N and continue N across for/while/until loops,
# including N greater than the current loop depth.
for i in 1 2 3; do
    for j in a b c; do
        if [ "$i$j" = 1b ]; then continue; fi
        if [ "$i$j" = 2b ]; then continue 2; fi
        if [ "$i$j" = 3b ]; then break 2; fi
        echo "$i$j"
    done
    echo "end-$i"
done

echo "--- break beyond depth"
for x in p q; do
    echo "in-$x"
    break 9
    echo "never"
done
echo "after-$?"

echo "--- continue in until"
n=0
until [ "$n" -ge 4 ]; do
    n=$((n + 1))
    if [ "$n" -eq 2 ]; then continue; fi
    echo "u=$n"
done
