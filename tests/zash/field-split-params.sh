# Unquoted $* and $@: each parameter is field-split on its own
# (POSIX 2.6.5), so a delimiter at the start of one still makes an empty
# field, and one at the end of the one before does not carry over.
set -- a b+ c +d e
IFS=+
set -- $*
printf '<%s>' "$@"; echo " $#"
set -- a "+d"
set -- $@
printf '<%s>' "$@"; echo " $#"
IFS=:
set -- "a:" ":b"
set -- $*
printf '<%s>' "$@"; echo " $#"
unset IFS
set -- "a " " b" "" c
set -- $@
printf '<%s>' "$@"; echo " $#"

# shift takes one unsigned decimal number.
set -- a b c d
(shift '+1') 2>/dev/null || echo "shift +1: error"
(shift 1 1) 2>/dev/null || echo "shift 1 1: error"
shift -- 2
echo "$# $*"
