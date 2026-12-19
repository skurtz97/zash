# z/OS: here-documents and here-strings (docs/tagging.md, rule H1).
#
# A short one is a pipe and a long one a file, so both sizes are tried.
. "$TESTS/tools/taglib.sh"
each_mode

for r in $readers; do
    is "H1 $r <<" '[a]' "$(get $r <<END
[a]
END
)"
    is "H1 $r <<'END'" '[a]' "$(get $r <<'END'
[a]
END
)"
    is "H1 $r <<<" '[a]' "$(get $r <<<'[a]')"
done
v='[a]'
is "H1 expanded by zash" '[a][a]' "$(/bin/cat <<END
$v$(/bin/echo '[a]')
END
)"
/bin/cat <<END >o
[a]
END
is "H1 ibm << >new" $E "$(raw o)"
"$gcat" <<END >o2
[a]
END
is "H1 zopen << >new" $A "$(raw o2)"

line='[a] {b} |c| \d^e~ !#$@ 0123456789 the quick brown fox jumps over it'
big=$line
while [ ${#big} -lt 100000 ]; do big="$big
$big"; done
for n in 100 600 5000 70000 100000; do
    doc=${big:0:$n}x
    for p in "$gcat" /bin/cat; do
        x=$($p <<END
$doc
END
)
        [ "$x" = "$doc" ]
        is "H1 $p, $n bytes" 0 $?
    done
done
summary
