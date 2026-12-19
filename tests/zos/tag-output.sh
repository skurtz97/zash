# z/OS: what a redirection writes, and how the file is tagged.
# docs/tagging.md, rules O1 to O8.
. "$TESTS/tools/taglib.sh"
each_mode

# O1: a new or empty file takes the first writer's character set.
for w in $writers; do
    rm -f f
    put $w >f
    is "O1 $w >new tag" "$(owntag $w)" "$(tagof f)"
    is "O1 $w >new" "$(own $w)" "$(raw f)"
done
for w in builtin ibm; do
    mk f none ''
    put $w >>f
    is "O1 $w >>empty" "$(own $w)" "$(raw f)"
    # It had data, and ">" empties it.
    mk f none "$oct_e"
    put $w >f
    is "O1 $w >untagged" "$(own $w)" "$(raw f)"
done

# O1, however the redirection is written.
for w in builtin ibm; do
    rm -f f; put $w >|f; is "O1 $w >|" "$(own $w)" "$(raw f)"
    rm -f f; put $w 1<>f; is "O1 $w <>" "$(own $w)" "$(raw f)"
    rm -f f; { put $w >&2; } 2>f; is "O1 $w 2>" "$(own $w)" "$(raw f)"
    rm -f f; exec 5>f; put $w >&5; exec 5>&-; is "O1 $w exec 5>" "$(own $w)" "$(raw f)"
    rm -f f; (set -C; put $w >f); is "O1 $w noclobber" "$(own $w)" "$(raw f)"
    rm -f f; for i in 1; do put $w; done >f; is "O1 $w loop" "$(own $w)" "$(raw f)"
    rm -f f; put $w >f & wait; is "O1 $w &" "$(own $w)" "$(raw f)"
done
# Not through a function: the program's own redirection.
rm -f f; /bin/echo '[a]' >f; is "O1 ibm direct" $E "$(raw f)"
rm -f f; "$gcat" "$src" >f; is "O1 zopen direct" $A "$(raw f)"
rm -f f; "$TSH" -c "exec /bin/echo '[a]' >f"; is "O1 ibm exec" $E "$(raw f)"

# O2: later writers are converted to the first one's.
for a in builtin zopen ibm; do
    for b in builtin zopen ibm; do
        rm -f f
        { put $a; put $b; put $a; } >f
        o=$(own $a)
        is "O2 $a then $b" "$o$o$o" "$(raw f)"
    done
done

# O2, the file opened twice before anybody has written: ISO8859-1, and
# everything is converted to it, whichever descriptor is written first.
for a in builtin zopen ibm; do
    for b in builtin zopen ibm; do
        rm -f f; { put $a; put $b >&2; } >f 2>>f
        is "O2 twice, $a then $b" "$A$A" "$(raw f)"
        rm -f f; { put $a >&2; put $b; } >>f 2>>f
        is "O2 twice, $a on 2 then $b" "$A$A" "$(raw f)"
    done
done
for w in builtin zopen ibm; do
    rm -f f; put $w >f 2>f; is "O2 $w >f 2>f" $A "$(raw f)"
    rm -f f; exec 5>f 6>>f; put $w >&6; put ibm >&5; exec 5>&- 6>&-
    is "O2 $w exec twice" $A "$(raw f)"
    is "O2 $w exec twice, tag" "t ISO8859-1" "$(tagof f)"
    # In processes of their own, two of a kind agree on the first one's.
    rm -f f
    (sleep 1; put $w) >f & (sleep 1; put $w) >>f & wait
    o=$(own $w)
    case $(raw f) in
    "$o" | "$o$o" | "$A$A") got=ok ;;
    *) got=$(raw f) ;;
    esac
    is "O2 $w twice, two processes" ok "$got"
done
# What a program has written already is not changed by a second open.
rm -f f; { put ibm; put builtin 2>>f >&2; } >f
is "O2 second open after a write" "$E$E" "$(raw f)"
# O3: a text tag is kept, and everything is converted to it.
for w in $writers; do
    for t in "ISO8859-1 $oct_a $A" "IBM-1047 $oct_e $E" "IBM-037 $oct_037 ba81bb15"; do
        set -- $t
        mk f "$1" "$2"
        put $w >>f
        is "O3 $w >>$1" "$3$3" "$(raw f)"
        put $w >f
        is "O3 $w >$1" "$3" "$(raw f)"
        is "O3 $w >$1 tag" "t $1" "$(tagof f)"
    done
done

# O4: text added to untagged text is converted to what is there.
for w in $writers; do
    mk f none "$oct_a"
    put $w >>f
    is "O4 $w >>untagged ASCII" "$A$A" "$(raw f)"
    mk f none "$oct_e"
    put $w >>f
    is "O4 $w >>untagged EBCDIC" "$E$E" "$(raw f)"
    is "O4 $w >>untagged tag" "- untagged" "$(tagof f)"
done

# O5: nothing is converted into a binary file, or untagged binary data.
for w in builtin ibm; do
    mk f binary '\000\001\377'
    put $w >>f
    is "O5 $w >>binary" "0001ff$(own $w)" "$(raw f)"
    is "O5 $w >>binary tag" "b binary" "$(tagof f)"
    mk f none '\000\001\377'
    put $w >>f
    is "O5 $w >>untagged binary" "0001ff$(own $w)" "$(raw f)"
done

# O6: UTF-8 is bytes, and an ASCII program's are kept, unless
# _BPXK_AUTOCVT=ALL asks the system to convert them from ISO8859-1.
mk f UTF-8 ''
if [ $TAG_CVT = ALL ]; then printf '\351\n' >>f; else printf '\303\251\n' >>f; fi
is "O6 >>UTF-8" "c3a90a" "$(raw f)"
is "O6 >>UTF-8 tag" "t UTF-8" "$(tagof f)"

# O7: a device is left alone.
before=$(/bin/ls -lE /dev/null)
put builtin >/dev/null
put ibm >>/dev/null
is "O7 /dev/null" "$before" "$(/bin/ls -lE /dev/null)"

# O8: a file created and left empty is ISO8859-1.  Untagged, what zopen's
# bash wrote to it later was ASCII that nothing said was ASCII.
rm -f f; : >f; is "O8 : >f" "t ISO8859-1" "$(tagof f)"
rm -f f; : <>f; is "O8 : <>f" "t ISO8859-1" "$(tagof f)"
rm -f f; /bin/true >f; is "O8 ibm, no output" "t ISO8859-1" "$(tagof f)"
"$bash" -c "echo '[a]' >f"; is "O8 then bash" '[a]' "$(<f)"
# With conversion off /bin/sh writes EBCDIC whatever the tag says.
if [ $TAG_CVT != OFF ]; then
    rm -f f; : >f; /bin/sh -c "echo '[a]' >f"; is "O8 then /bin/sh" '[a]' "$(<f)"
fi
summary
