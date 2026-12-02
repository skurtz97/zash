# shellcheck disable=SC2034  # the variables are only there to be filled
# Extension: read -u fd reads a descriptor other than 0 (DESIGN.md).
printf 'one\ntwo\nthree\nfour\n' >in
exec 3<in
read -u3 a; echo "[$a] $?"
read -u 3 b; echo "[$b] $?"
IFS= read -r -u3 c; echo "[$c] $?"
read -u3 rest; echo "[$rest] $?"
read -u3 eof; echo "[$eof] $?"
exec 3<&-
# A closed or unused descriptor is an error, not end of input.
read -u3 closed; echo "closed $?"
read -u 99 bad; echo "bad $?"
# Reading standard input by number works like no -u at all.
printf 'x y\n' | { read -u0 p q; echo "[$p][$q] $?"; }
