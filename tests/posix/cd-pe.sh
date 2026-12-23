# `cd -Pe` must return 1 when the directory change succeeds via the relative
# fallback (`chdir(dest)`) past PATH_MAX and `getcwd()` fails.
"$TSH" -c '
L=$(getconf PATH_MAX . 2>/dev/null) || L=4096
[ "$L" -lt 100000 ] 2>/dev/null || L=4096
L=$((L + 100))
mkdir root || exit 2
cd -Pe root || exit 2
D=$(pwd)
got=0
while [ ${#D} -lt "$L" ]; do
    mkdir veryverylongdirectoryname || exit 2
    cd -Pe veryverylongdirectoryname 2>/dev/null
    r=$?
    if [ "$r" -eq 1 ]; then
        cd -Pe .. || exit 2
        [ "$(pwd)" = "$D" ] || exit 2
        cd -P veryverylongdirectoryname 2>/dev/null || exit 2
        got=1
        break
    fi
    [ "$r" -eq 0 ] || exit 2
    D=$D/veryverylongdirectoryname
done
echo "cd-pe=$got"
'
