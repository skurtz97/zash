# Tilde expansion: what a user expects in assignments, words and quoting.
p() { printf '%s\n' "$*"; }

HOME=/home/h
p "assign: $(x=~; echo "$x")"
p "word: ~/sub"
p "quoted: \"~/sub\" '~'"
p "mid: a~b"
p "colon: $(PATH=/a:/b; y=${PATH}:~; echo "$y")"
p "after-colon-split: $(PATH=~/bin; echo "$PATH")"
HOME=/home/h2
p "reassigned: $(x=~/sub; echo "$x")"
