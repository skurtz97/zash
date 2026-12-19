# z/OS: text copied to a data set is EBCDIC there, whatever the file is.
#
# zash's files are ISO8859-1, and IBM's cp and mv copy a file to a data
# set without converting it.  zash starts them with -O u and
# _BPXK_AUTOCVT on, so that they do (dsn_copy_args).  ZASH_DSN_CODESET
# names another EBCDIC code set than IBM-1047, for them and for zash's own
# redirections.
#
# "[a]" tells the code sets apart: IBM-1047 ad81bd, IBM-037 ba81bb,
# ISO8859-1 5b615d.  Needs tso(1); see dstest.sh.
command -v tso >/dev/null 2>&1 || exit 77
hlq=${ZASH_TEST_HLQ:-$(id -un | tr '[:lower:]' '[:upper:]')}
pds=$hlq.ZASHTEST.Z$(($$ % 9999999))
trap 'tso -t "DELETE '"'$pds'"'" >/dev/null 2>&1' EXIT
tso -t "ALLOCATE DATASET('$pds') NEW CATALOG TRACKS SPACE(5,5) DIR(10) RECFM(F,B) LRECL(80) BLKSIZE(3120) DSORG(PO)" >/dev/null 2>&1
echo "allocate pds: $?"
tso -t "FREE DATASET('$pds')" >/dev/null 2>&1

n=0
next() {
    n=$((n + 1))
    ds="//'$pds(M$n)'"
    rm -f src # a ">" would keep the tag it has
    echo '[a]' >src
}
# The first three bytes of the member, as they are.
show() {
    rm -f raw
    /bin/cp -B "$ds" raw
    echo "$1: $(/bin/od -An -tx1 raw | head -n 1 | tr -d ' \n' | tr '[:upper:]' '[:lower:]' | cut -c1-6)"
}

for _BPXK_AUTOCVT in ON OFF; do
    export _BPXK_AUTOCVT
    echo "-- _BPXK_AUTOCVT=$_BPXK_AUTOCVT"
    next; /bin/cp src "$ds"; show "cp"
    next; /bin/cp -T src "$ds"; show "cp -T"
    next; /bin/mv src "$ds"; show "mv"
    # With conversion off, IBM's cat passes ISO8859-1 on as its own text.
    if [ "$_BPXK_AUTOCVT" = ON ]; then
        next; cat src | /bin/cp -T /dev/fd/0 "$ds"; show "cat | cp"
    fi
    next; echo '[a]' | /bin/cp -T /dev/fd/0 "$ds"; show "echo | cp"
    next; /bin/cp -T /dev/fd/0 "$ds" <<END
[a]
END
    show "here-document"
    next; /bin/echo '[a]' >e; /bin/cp -T e "$ds"; show "IBM-1047 file"
    next; chtag -r e; /bin/cp -T e "$ds"; show "untagged IBM-1047 file"
    next; echo '[a]' >"$ds"; show "redirection"
    # What says that it is not text to convert is left alone.
    next; /bin/cp -B src "$ds"; show "cp -B"
    from=$ds
    next; /bin/cp "$from" "$ds"; show "data set to data set"
    next; chtag -b src; /bin/cp -T src "$ds"; show "binary file"
done
unset _BPXK_AUTOCVT

echo "-- IBM-037"
for ZASH_DSN_CODESET in IBM-037 37; do
    next; /bin/cp -T src "$ds"; show "cp"
    next; echo '[a]' | /bin/cp -T /dev/fd/0 "$ds"; show "echo | cp"
    next; /bin/cp -T /dev/fd/0 "$ds" <<END
[a]
END
    show "here-document"
    next; echo '[a]' >"$ds"; show "redirection"
    read x <"$ds"; echo "read back: $x"
done
unset ZASH_DSN_CODESET
read x <"$ds"; [ "$x" = '[a]' ] || echo "read as IBM-1047: not the same"

echo "-- not EBCDIC"
for ZASH_DSN_CODESET in UTF-8 ISO8859-1 nosuch; do
    next
    (/bin/cp -T src "$ds") 2>/dev/null || echo "cp: refused"
    (echo '[a]' >"$ds") 2>/dev/null || echo "redirection: refused"
done
