# z/OS: text through pipes and command substitution.
# docs/tagging.md, rules P1 to P3.
. "$TESTS/tools/taglib.sh"
each_mode

# P1: every writer into every reader.
for w in $writers; do
    is "P1 \$($w)" '[a]' "$(put $w)"
    is "P1 \`$w\`" '[a]' "`put $w`"
    for r in $readers; do
        is "P1 $w | $r" '[a]' "$(put $w | get $r)"
    done
done
# The programs as pipeline stages themselves, not in a function.
is "P1 direct ibm | zopen" '[a]' "$(/bin/echo '[a]' | "$gcat")"
is "P1 direct zopen | ibm" '[a]' "$("$gcat" "$src" | /bin/cat)"
is "P1 direct \$(ibm)" '[a]' "$(/bin/echo '[a]')"
# Three stages, the character set changing each time.
is "P1 ibm zopen ibm" '[a]' "$(/bin/echo '[a]' | "$gcat" | /bin/cat)"
is "P1 zopen ibm zopen" '[a]' "$("$gcat" "$src" | /bin/cat | "$gcat")"
# Writers of both kinds into one pipe.
for r in builtin zopen ibm; do
    x=$({ put ibm; put builtin; put zopen; put ibm; } | { get $r; "$gcat"; })
    is "P1 four writers | $r" '[a] [a] [a] [a]' "$(echo $x)"
done
is "P1 2>&1 |" '[a]' "$({ put ibm >&2; } 2>&1 | /bin/cat)"

# P2: it does not matter who is quicker.  Six at once, each in a file:
# all of them, in four modes, can reach the user's limit of processes.
for w in builtin zopen ibm; do
    for r in builtin zopen ibm; do
        { sleep 1; put $w; } | get $r >late.w.$w.$r &
        put $w | { sleep 1; get $r; } >late.r.$w.$r &
    done
    wait
done
for w in builtin zopen ibm; do
    for r in builtin zopen ibm; do
        is "P2 late $w | $r" '[a]' "$(<late.w.$w.$r)"
        is "P2 $w | late $r" '[a]' "$(<late.r.$w.$r)"
    done
done

# P3: set +o pipetag leaves a pipe untagged and unconverted.
x=$(set +o pipetag; echo '[a]' | _BPXK_AUTOCVT=OFF /bin/od -An -tx1 >o; tr -d ' \n' <o | tr '[:upper:]' '[:lower:]')
is "P3 +o pipetag" $A "$x"
summary
