# shellcheck disable=SC2016
# $((base#digits)), as ksh and bash accept it; an out-of-range base is an error.
"$TSH" -c 'echo $((16#ff)) $((2#1010)) $((36#z)) $((8#17))'
"$TSH" -c 'echo $((10#08))'
"$TSH" -c 'echo $((1#0))' >/dev/null 2>err
echo "rc=$?"
sed 's/^[^:]*: line [0-9]*: //' err
