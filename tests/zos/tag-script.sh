# z/OS: scripts in any character set (docs/tagging.md, rules S1 and S2).
. "$TESTS/tools/taglib.sh"
each_mode

# echo '[a]'
sa="\145\143\150\157\040\047\133\141\135\047\012"
se="\205\203\210\226\100\175\255\201\275\175\025"
s37="\205\203\210\226\100\175\272\201\273\175\025"
mk t819 ISO8859-1 "$sa"
mk t1047 IBM-1047 "$se"
mk t037 IBM-037 "$s37"
mk u819 none "$sa"
mk u1047 none "$se"
mk t1208 UTF-8 "$sa"
chmod +x t819 t1047 t037 u819 u1047 t1208
for f in t819 t1047 t037 u819 u1047 t1208; do
    is "S1 zash $f" '[a]' "$("$TSH" $f)"
    is "S1 . $f" '[a]' "$(. ./$f)"
    is "S1 ./$f" '[a]' "$(./$f)"
    is "S1 ENV=$f" '[a]' "$(ENV=$PWD/$f "$TSH" -i -c : 2>/dev/null)"
done
for f in t819 t1047 t037 u819 u1047 t1208; do
    is "S1 zash <$f" '[a]' "$("$TSH" <$f)"
done

# S2: in UTF-8 the bytes reach the commands as they are.
mk u8 UTF-8 '\170\075\303\251\012\145\143\150\157\040\044\170\012'
is "S2 UTF-8 script" "$(printf '\303\251')" "$("$TSH" u8)"
summary
