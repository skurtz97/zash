# POSIX IFS field splitting: whitespace vs non-whitespace delimiters,
# empty IFS, unset IFS, and "$*" joining with the first byte of IFS.
show() {
    printf '<%d:' "$#"
    for w do printf '[%s]' "$w"; done
    printf '>\n'
}

IFS=': '
x='  a : b :: c :  '
show $x

x='::'
show $x

x=' : : '
show $x

IFS=':'
x='a:b:c:'
show $x
set -- one two three
printf 'star=%s\n' "$*"

IFS=''
x='  a  b  '
show $x
set -- one two three
printf 'empty-star=%s\n' "$*"

unset IFS
x='  a	b
c  '
show $x
set -- one two three
printf 'unset-star=%s\n' "$*"
