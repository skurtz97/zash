# Edge cases for $'...' ANSI-C quoting (octal/hex digits, \c, NUL, empty).
printf '%s\n' $'\1012'
printf '%s\n' $'\x41z'
printf %s $'\xA' | tr '\012' 'L'
echo
printf %s $'\c\\' | tr '\034' 'B'
echo
printf %s $'\ca\cA\c?' | tr '\001\177' 'AD'
echo
printf '%s\n' $'pre\0dropped'post
set -- $'' mid $''
echo "$#:[$1]:[$2]:[$3]"
printf '%s\n' $'line1\
line2'
