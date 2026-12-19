# z/OS: standard streams zash is started with, by a shell that is not zash
# (docs/tagging.md, rules N1 to N3).
. "$TESTS/tools/taglib.sh"
each_mode
export TSH gcat src

cat >body <<'END'
echo '[a]'
/bin/echo '[a]'
"$gcat" "$src"
END
# N1: an untagged output, as /bin/sh makes it, gets one character set for
# all that is written, z/OS's own.
/bin/sh -c '"$TSH" body >o'
is "N1 >new" $E$E$E "$(raw o)"
is "N1 >new tag" "t IBM-1047" "$(tagof o)"
x=$(/bin/sh -c '"$TSH" body | /bin/cat')
is "N1 | ibm" '[a] [a] [a]' "$(echo $x)"
# One that has a tag is left alone: zash writes what bash does there.
export bash
for sh in "$TSH" "$bash"; do
    export sh
    rm -f o; "$bash" -c '"$sh" body >o'
    "$bash" -c '"$sh" body | /bin/cat' >p
    is "N1 from bash" "${prev=$(raw o) $(raw p)}" "$(raw o) $(raw p)"
done

# N2: an untagged standard input is not converted, and is as it was for
# the program that reads it next.
mk e2 none "$oct_e$oct_e"
/bin/sh -c '{ "$TSH" -c :; _BPXK_AUTOCVT=OFF /bin/od -An -tx1; } <e2' >o3
is "N2 the next reader" $E$E "$(tr -d ' \n' <o3 | tr '[:upper:]' '[:lower:]')"

# N3: a tagged one is read by its tag.
mk t1047 IBM-1047 "$oct_e"
mk t819 ISO8859-1 "$oct_a"
for f in t1047 t819; do
    /bin/sh -c '"$TSH" -c "read -r x; echo \"\$x\"" <'$f >o4
    is "N3 /bin/sh <$f" '[a]' "$(<o4)"
done
summary
