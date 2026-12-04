# shellcheck disable=SC2016
# set -x writes a word holding a control character as $'...', so an escape
# sequence in a traced word (a file name, say) cannot reach the terminal.
# Words without one are quoted as before.  The octal codes are ASCII's.
x=$(printf 'a\033]0;title\007b\001')
(set -x; : "$x" "it's" 'tab	in' plain '') 2>&1

# The trace reads back as the same word.
t=$( (set -x; : "$x") 2>&1)
eval "y=${t#+ : }"
[ "$x" = "$y" ] && echo "round trip ok"
