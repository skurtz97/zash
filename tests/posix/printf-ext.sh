# printf: conversions, widths, escapes and errors.
printf '%5.2f|%-8.3e|%g|%G\n' 3.14159 31415.9 0.0001 1e20
printf '%*d|%-*d|%.*f\n' 6 42 6 42 2 2.71828
# A negative '*' precision means no precision at all; a negative width
# is a '-' flag.  (It used to build "%.-5jd", which printf rejected.)
printf '%.*d|%.*s|%*.*f|%0*d|\n' -5 1 -1 abc 3 -2 1.5 -6 42
printf '%c%c%c\n' abc "" z | wc -c | tr -d ' '
printf '%5c|%-5c|\n' x y
printf '%x %X %o %u %i\n' 255 255 8 42 -7
printf '%#x %#o %+d % d %05d\n' 255 8 5 5 42
printf '%d %d\n' "'A" '"B'
printf '%s\n' "a\tb"
printf '%b\n' 'a\tb\0101'
printf 'a\rb\vc\fd\ae\\f\n' | tr '\r\v\f\a' 'RVFA'
printf '%b|' 'stop\chere' more; echo
printf '%s %s\n' one two three
printf '%d\n' 12abc 2>/dev/null; echo "partial=$?"
printf '%d\n' abc 2>/dev/null; echo "nan=$?"
printf '%f\n' xyz 2>/dev/null; echo "nanf=$?"
printf '%d\n' 0x1f 010 -0
printf '%.3s|%10.4s|\n' abcdef abcdef
long=$(awk 'BEGIN { for (i = 0; i < 5000; i++) printf "x" }'); printf '%s' "$long" | wc -c | tr -d ' '
printf '%s\n' -n
printf -- '--\n'
printf '\101\102\n'
printf 'no newline'; echo
printf '%d %s\n' 1 a 2 b 3
printf '%d\n' 9223372036854775807 -9223372036854775808
# Missing arguments: empty string, 0, and a NUL (six bytes with the bars).
printf '%s|%d|%c|\n' | wc -c | tr -d ' '
printf "%s\n" "$(printf '%s' 'trailing


')x"

# Integers and text are formatted by the shell itself, not by the C library.
printf '[%5d][%-5d][%05d][%+d][% d][%.4d][%8.4d][%-8.4d][%08.4d]\n' \
    42 42 42 42 42 42 42 42 42
printf '[%5d][%05d][%-05d][%+.3d][%.0d][%.d][%3.0d]\n' -42 -42 -42 -42 0 0 0
printf '[%x][%X][%#x][%#X][%#08x][%#x][%#.4x]\n' 255 255 255 255 255 0 255
printf '[%o][%#o][%#o][%#.0o][%#.5o][%8o]\n' 8 8 0 0 8 8
printf '[%u][%x][%d][%d]\n' -1 -1 9223372036854775807 -9223372036854775808
printf '[%5s][%-5s][%.2s][%5.2s][%-5.2s][%3c][%-3c][%5b][%.1b]\n' \
    ab ab abc abc abc x x 'a\tb' xyz
printf '[%*d][%*d][%.*d][%.*s]\n' 5 42 -5 42 -1 42 -1 text
printf '[%70d]\n[%-70s]\n[%.70d]\n' 1 x 2
