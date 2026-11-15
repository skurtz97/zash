# $'...' decodes backslash escapes at parse time (FreeBSD sh, ksh93).
printf '%s\n' $'tab[\t] nl[\n] bs[\\] sq[\'] dq[\"]'
printf '%s\n' $'oct\101\102 hex\x43\x44'
x=$'\a\b\f\r\v'; echo ${#x}
x=$'\e'; echo ${#x}
x=$'a\0b'; echo "[$x]"
echo $'one'two"three"$'four'
echo "$'not special in double quotes'"
echo $'' | wc -c | tr -d ' '
set -- $'a b' c; echo $#
x=$'*'; echo "$x" $'*' | wc -w | tr -d ' '
echo $'\cA' | tr '\001' 'X'
echo $'unknown \q stays'
cat <<EOF2
$'not special in a here-document'
EOF2
