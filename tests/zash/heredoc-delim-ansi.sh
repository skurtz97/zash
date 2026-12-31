# `$'...'` is not POSIX.  Inside a here-document delimiter's `$(...)` zash
# keeps the text as written, so the terminator is the word itself; the
# reference shells disagree with each other: bash rebuilds the delimiter from
# the parsed command and wants `$(echo 'ab')`, dash takes `$(echo ab)` because
# it has no `$'...'`, and ksh rejects the script.  Recorded so that a change
# to it is visible.
cat <<$(echo $'a\x62')
ansi: body
$(echo $'a\x62')
echo after-terminator
