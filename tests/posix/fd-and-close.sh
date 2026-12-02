# File descriptor plumbing: order matters, and closed fds stay closed.
# shellcheck disable=SC2069,SC2018,SC2019  # the redirection order and tr ranges are the test
p() { printf '%s\n' "$*"; }
{ echo out; echo err >&2; } >both 2>&1
p "both-lines: $(wc -l <both | tr -d ' ')"
{ echo err >&2; echo out; } 2>&1 >only-out
p "only-out: [$(cat only-out)]"
{ echo out; echo err >&2; } >one 2>two
p "separate: [$(cat one)] [$(cat two)]"
exec 3>f3; echo to-three >&3; exec 3>&-; p "fd3: [$(cat f3)]"
exec 4<f3; read -r l <&4; exec 4<&-; p "fd4: [$l]"
echo closed >&- 2>/dev/null; p "write-closed: $?"
p "close-unused: $( exec 7>&- ; echo $?)"
: > empty; p "empty-pipe-lines: $(cat < empty | wc -l | tr -d ' ')"
cat <<HD | tr a-z A-Z
heredoc into a pipe
HD
