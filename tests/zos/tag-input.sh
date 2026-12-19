# z/OS: what a program reads from a file zash opens for it.
# docs/tagging.md, rules I1 to I5.
. "$TESTS/tools/taglib.sh"
each_mode

mk t819 ISO8859-1 "$oct_a"
mk t1047 IBM-1047 "$oct_e"
mk t037 IBM-037 "$oct_037"
mk u819 none "$oct_a"
mk u1047 none "$oct_e"
mk t1208 UTF-8 '\303\251\012'
mk bin binary '\000\001\201\202\025\377'
mk ubin none '\000\001\201\202\025\377'
mk b1047 binary "$oct_e"

# I1 tagged text, I2 untagged text: every program reads the characters.
for r in $readers; do
    for f in t819 t1047 t037 u819 u1047; do
        is "I1/I2 $r <$f" '[a]' "$(get $r <$f)"
    done
done
for f in t819 t1047 t037 u819 u1047; do
    is "I1/I2 \$(<$f)" '[a]' "$(<$f)"
    x=; read x 3<$f <&3; is "I1/I2 3<$f" '[a]' "$x"
    x=; exec 4<$f; read x <&4; exec 4<&-; is "I1/I2 exec 4<$f" '[a]' "$x"
    x=; while read y; do x=$x$y; done <$f; is "I1/I2 while <$f" '[a]' "$x"
    is "I1/I2 ibm direct <$f" '[a]' "$(/bin/cat <$f)"
    is "I1/I2 in a pipeline <$f" '[a]' "$(/bin/cat <$f | "$gcat")"
done
mk two ISO8859-1 "$oct_a$oct_a"
x=$({ read y; echo "$y"; /bin/cat; } <two)
is "I1 builtin then ibm" '[a]
[a]' "$x"

# I3: binary data arrives as it is.
for f in bin ubin; do
    is "I3 ibm <$f" 000181821 "$(/bin/od -An -v -tx1 <$f | tr -d ' \n' | cut -c1-9)"
    rm -f o; /bin/cat <$f >o; is "I3 ibm copy <$f" "$(raw $f)" "$(raw o)"
done
# Not from the untagged one: zoslib converts that for itself.
rm -f o; "$gcat" <bin >o; is "I3 zopen copy <bin" "$(raw bin)" "$(raw o)"
is "I3 <binary-tagged text" ad81bd15 "$(/bin/od -An -v -tx1 <b1047 | tr -d ' \n' | tr '[:upper:]' '[:lower:]')"

# I4: UTF-8 is bytes to an ASCII program, unless _BPXK_AUTOCVT=ALL asks
# the system to convert it.
if [ $TAG_CVT = ALL ]; then e='\351'; else e='\303\251'; fi
for r in builtin nested zopen; do
    is "I4 $r <UTF-8" "$(printf "$e")" "$(get $r <t1208)"
done

# I5: reading changes no tag.
for f in "t819 t ISO8859-1" "t1047 t IBM-1047" "t037 t IBM-037" "u819 - untagged" "u1047 - untagged" "t1208 t UTF-8" "bin b binary"; do
    is "I5 ${f%% *}" "${f#* }" "$(tagof ${f%% *})"
done
summary
