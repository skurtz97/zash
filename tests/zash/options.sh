# Option names beyond POSIX are accepted.
for o in notify trackall ignoreeof nolog emacs vi; do
    set -o $o && set +o $o && echo "$o ok"
done
set -o vi; set -o | grep -E '^(vi|emacs) '
set -o emacs; set -o | grep -E '^(vi|emacs) '
set -h; set -b; case $- in *h*b* | *b*h*) echo "letters" ;; esac
set +h +b
set -m 2>/dev/null; set +m; echo "monitor toggles"
set -o nosuch 2>/dev/null; echo unreached
