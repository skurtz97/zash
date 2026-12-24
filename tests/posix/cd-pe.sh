# `cd -Pe` must return 1 when the directory change succeeds via the relative
# fallback (`chdir(dest)`) past PATH_MAX and `getcwd()` fails.
"$TSH" -c '
L=$(getconf PATH_MAX . 2>/dev/null) || L=4096
[ "$L" -lt 100000 ] 2>/dev/null || L=4096
L=$((L + 100))
mkdir root || exit 2
cd -Pe root || exit 2
D=$(pwd)
depth=0
got=0
while [ ${#D} -lt "$L" ]; do
    mkdir veryverylongdirectoryname || exit 2
    cd -Pe veryverylongdirectoryname 2>/dev/null
    r=$?
    depth=$((depth + 1))
    if [ "$r" -eq 1 ]; then
        cd -Pe .. || exit 2
        depth=$((depth - 1))
        [ "$(pwd)" = "$D" ] || exit 2
        cd -P veryverylongdirectoryname 2>/dev/null || exit 2
        depth=$((depth + 1))
        got=1
        break
    fi
    [ "$r" -eq 0 ] || exit 2
    D=$D/veryverylongdirectoryname
done
while [ "$depth" -gt 0 ]; do
    cd -P .. || exit 2
    rmdir veryverylongdirectoryname || exit 2
    depth=$((depth - 1))
done
cd -P .. || exit 2
rmdir root || exit 2
echo "cd-pe=$got"
'
