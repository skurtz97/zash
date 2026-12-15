# Redirection edge cases: <>, >|, set -C noclobber, <<-, exec persistent fd, large heredoc.

# <> opens for read and write, at offset 0, without truncating.
printf 'abc\n' > rwfile
exec 3<>rwfile
read -u 3 v
echo "rw=$v"
exec 3>&-

# <> creates a missing file, empty.
rm -f rwnew
: <>rwnew
[ -f rwnew ] && [ ! -s rwnew ] && echo "rw-create=ok"

# A descriptor opened by exec stays open across commands until 3>&-: two
# separate writes land one after the other, then the fd is gone.
exec 3>persist
echo one >&3
echo two >&3
exec 3>&-
echo "persist=$(tr '\n' ' ' < persist)"
(echo three >&3) 2>/dev/null
echo "closed=$?"

# set -C (noclobber) blocks > on existing regular file, allows >| and /dev/null.
printf 'orig\n' > noclob
set -C
(echo new > noclob) 2>/dev/null
echo "noclob-refuse=$?"
echo "still=$(cat noclob)"
echo forced >| noclob
echo "clob-force=$(cat noclob)"
echo ok > /dev/null
echo "noclob-devnull=$?"
set +C

# <<- strips leading tabs only, not spaces; quoted vs unquoted delimiter.
x=VAL
cat <<-EOF
	tab-$x
    space-$x
	EOF
cat <<-'EOF'
	quoted-$x
	EOF

# Large heredoc (> PIPE_BUF) spills to temp file and still reads intact.
big=$(awk 'BEGIN { for (i = 0; i < 600; i++) printf "0123456789" }')
got=$(cat <<EOF
$big
EOF
)
echo "big-len=${#got}"
