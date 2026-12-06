# A command substitution in a redirection's word or a here-document runs
# while the command's redirections are being set up.  Its own `2>` must
# hold for what it reports.  zash once pointed its diagnostics at the
# command's standard error for the whole of that setup, so the `cd`
# messages below landed in the command's log.
dir=${TMPDIR:-/tmp}/zash-rws.$$
mkdir "$dir" || exit 1
trap 'rm -rf "$dir"' EXIT
cat 2>"$dir/log" <<EOT
$(cd /nonexistent_rws 2>/dev/null || echo "cd refused")
$( (cd /nonexistent_rws) 2>/dev/null || echo "subshell cd refused")
EOT
echo "command's log: $(wc -c <"$dir/log" | tr -d ' ') bytes"
cat 2>"$dir/log" >"$dir/out$(cd /nonexistent_rws 2>/dev/null; echo .txt)" </dev/null
echo "word: $(wc -c <"$dir/log" | tr -d ' ') bytes, out file: $(ls "$dir" | grep -c out)"
