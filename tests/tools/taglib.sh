# Shared by tests/zos/tag-*.sh: file tags and character sets on z/OS.
#
# docs/tagging.md is the contract, and its rule numbers are the ones the
# tests print.  What is expected comes from that document and from bytes
# written in octal, never from what zash happens to do.
#
# The text is always "[a]", because it tells the character sets apart:
#   ISO8859-1 5b615d0a   IBM-1047 ad81bd15   IBM-037 ba81bb15
#
# A test prints how many checks it made, so one that stops early fails.
[ -x /bin/chtag ] || exit 77
gcat=$(command -v gcat) || exit 77
bash=$(command -v bash) || exit 77
unset _TAG_REDIR_IN _TAG_REDIR_OUT _TAG_REDIR_ERR ZASH_DSN_CODESET

A=5b615d0a
E=ad81bd15
checks=0
wrong=0

# Run the test once for each _BPXK_AUTOCVT, each in a directory of its own.
each_mode() {
    [ -z "$TAG_CVT" ] || return 0
    for m in ON OFF ALL unset; do
        mkdir $m
        (
            cd $m || exit 1
            if [ $m = unset ]; then unset _BPXK_AUTOCVT; else export _BPXK_AUTOCVT=$m; fi
            TAG_CVT=$m "$TSH" "$0"
        ) >out.$m 2>&1 &
    done
    wait
    for m in ON OFF ALL unset; do
        echo "-- _BPXK_AUTOCVT $m"
        while IFS= read -r line; do echo "$line"; done <out.$m
    done
    exit 0
}

# is WHAT WANT GOT
is() {
    checks=$((checks + 1))
    [ "$2" = "$3" ] && return
    wrong=$((wrong + 1))
    echo "$1: want <$2> got <$3>"
}

summary() {
    echo "$checks checks, $wrong wrong"
}

# The bytes of a file, whatever its tag.
raw() {
    _BPXK_AUTOCVT=OFF /bin/od -An -v -tx1 "$1" | tr -d ' \n' | tr '[:upper:]' '[:lower:]'
}

# Its tag: "t ISO8859-1", "- untagged", "b binary"
tagof() {
    set -- $(/bin/ls -T "$1")
    echo "$1 $2"
}

# mk FILE TAG OCTAL: a file with exactly these bytes, written by /bin/sh.
mk() {
    rm -f "$1"
    _BPXK_AUTOCVT=OFF /bin/sh -c 'printf "$1" >"$2"' sh "$3" "$1"
    case $2 in
    none) /bin/chtag -r "$1" ;;
    binary) /bin/chtag -b "$1" ;;
    *) /bin/chtag -tc "$2" "$1" ;;
    esac
}
oct_a='\133\141\135\012'
oct_e='\255\201\275\025'
oct_037='\272\201\273\025'

# Programs that write "[a]", and the bytes each one writes.
writers="builtin subshell nested zopen bash ibm ibmsh"
put() {
    case $1 in
    builtin) echo '[a]' ;;
    subshell) (echo '[a]') ;;
    nested) "$TSH" -c "echo '[a]'" ;;
    zopen) "$gcat" "$src" ;;
    bash) "$bash" -c "echo '[a]'" ;;
    ibm) /bin/echo '[a]' ;;
    ibmsh) /bin/sh -c "echo '[a]'" ;;
    esac
}
own() {
    case $1 in
    ibm*) echo $E ;;
    *) echo $A ;;
    esac
}
owntag() {
    case $1 in
    ibm*) echo "t IBM-1047" ;;
    *) echo "t ISO8859-1" ;;
    esac
}

# Programs that read a line and write it.
readers="builtin nested zopen bash ibm ibmsh"
get() {
    case $1 in
    builtin) IFS= read -r x; echo "$x" ;;
    nested) "$TSH" -c 'IFS= read -r x; echo "$x"' ;;
    zopen) "$gcat" ;;
    bash) "$bash" -c 'IFS= read -r x; echo "$x"' ;;
    ibm) /bin/cat ;;
    ibmsh) /bin/sh -c 'IFS= read -r x; echo "$x"' ;;
    esac
}

src=$PWD/src819
[ -z "$TAG_CVT" ] || mk "$src" ISO8859-1 "$oct_a"
