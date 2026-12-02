# Expanding a parameter must not evaluate the word it does not need.
p() { printf '%s\n' "$*"; }
n=0
bump() { n=$((n + 1)); echo b; }
p "default-used: [${unset_v:-$(bump)}] n=$n"
p "default-skipped: [${set_v:-$(bump)}] n=$n" 2>/dev/null || p "unset-set_v: skipped"
set_v=here
p "default-skipped: [${set_v:-$(bump)}] n=$n"
p "assign: [${assign_v:=$(bump)}] n=$n"
p "assign-again: [${assign_v:=$(bump)}] n=$n"
p "plus: [${set_v:+$(bump)}] n=$n"
p "quoted-word: [${unset_v:-\"a b\"}] n=$n"
p "at-not-resplit: $(set -- "a b"; for w in "$@"; do printf '[%s]' "$w"; done)"
