# Smaller extensions.
chdir / && pwd
trap 'echo bye' EXIT; trap -p | grep -c EXIT
trap - EXIT
type function | head -1
x=$'a\nb'; echo "$x" | wc -l | tr -d ' '
trap 'echo t' TERM; trap | grep -c TERM; x=$(trap); echo "$x" | grep -c TERM
