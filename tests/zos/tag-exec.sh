# z/OS: a program converts the files it opens by name the same way however
# zash starts it (docs/tagging.md, rule E1).
#
# A spawned program inherits zash's conversion state.  One that replaces
# zash does not, and with _BPXK_AUTOCVT unset the last command of a script
# read its files unconverted.
. "$TESTS/tools/taglib.sh"
each_mode

mk f819 ISO8859-1 "$oct_a"
if [ $TAG_CVT = OFF ]; then want=$A; else want=$E; fi
for c in '/bin/cat f819 >o; :' '/bin/cat f819 >o' 'exec /bin/cat f819 >o' \
    '(/bin/cat f819 >o); :' '(/bin/cat f819 >o)' '/bin/cat f819 >o & wait' \
    '{ /bin/cat f819; } >o' 'x() { /bin/cat f819; }; x >o'; do
    rm -f o
    "$TSH" -c "$c"
    is "E1 $c" $want "$(raw o)"
done
# A script for /bin/sh, which is an ASCII file if zash wrote it.  With
# conversion off /bin/sh cannot read one, whoever starts it.
if [ $TAG_CVT != OFF ]; then
    printf '#!/bin/sh\necho "[a]"\n' >s
    chmod +x s
    for c in './s; :' './s' 'exec ./s' '(./s)'; do
        is "E1 $c" '[a]' "$("$TSH" -c "$c" 2>&1)"
    done
fi
# A setting of the user's is not touched.
x=$("$TSH" -c '_BPXK_AUTOCVT=OFF exec /bin/cat f819 >o'; raw o)
is "E1 set by the command" $A "$x"
summary
