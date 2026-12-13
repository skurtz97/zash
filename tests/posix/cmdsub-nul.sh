# NUL bytes in command substitution output are dropped, not a cut-off.
a=$(printf 'a\0b\0 c')
echo "builtin: $a"
b=$(printf 'a\0b\0 c' | cat)
echo "pipeline: $b"
set -- $(printf '\0x\0 y\0')
echo "split: $# $*"
