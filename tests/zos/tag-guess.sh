# z/OS: what untagged data is taken for (docs/tagging.md, "Untagged data").
#
# Each line: the bytes, and what `read` makes of them.  Both in octal.
. "$TESTS/tools/taglib.sh"
each_mode

guess() {
    mk f none "$2"
    x=
    IFS= read -r x <f
    is "$1" "$(printf "$3")" "$x"
}
guess "ASCII" '\141\142\143\012' abc
guess "ASCII, no newline" '\141\142\143' abc
guess "ASCII, one letter" '\141' a
guess "ASCII, tab and CR" '\141\011\142\015\012' '\141\011\142\015'
guess "Latin-1" '\143\141\146\351\012' '\143\141\146\351'
guess "UTF-8" '\143\303\251\012' '\143\303\251'
guess "UTF-8, no newline" '\303\251' '\303\251'
guess "UTF-8, three bytes" '\342\202\254\012' '\342\202\254'
guess "EBCDIC" '\201\202\203\025' abc
guess "EBCDIC, no newline" '\201\202\203' abc
guess "EBCDIC, capitals" '\301\302\303' ABC
guess "EBCDIC, digits" '\361\362\363' 123
guess "EBCDIC, blanks" '\201\100\202\025' 'a b'
guess "EBCDIC, tab" '\201\005\202\025' 'a\011b'
guess "EBCDIC, brackets" '\255\201\275\025' '[a]'
guess "EBCDIC, a newline alone" '\025\201\025' ''
# Binary data is not touched.
guess "NUL in EBCDIC" '\201\202\001\001\012' '\201\202\001\001'
guess "gzip header" '\037\213\010\010\012' '\037\213\010\010'

# Only the first 1024 bytes are looked at.
long=$(printf '%.0s\\201' 1 2 3 4 5 6 7 8 9 10)
l=; for i in 1 2 3 4 5 6 7 8 9 10 11; do l=$l$long; done   # 110 letters
b=; for i in 1 2 3 4 5 6 7 8 9 10; do b=$b$l; done          # 1100
guess "EBCDIC, NUL after the first block" "\\201\\025$b\\000" a
guess "EBCDIC, NUL in the first block" "\\201\\201\\000$b\\012" "$(printf '%s' "\\201\\201$b")"
summary
