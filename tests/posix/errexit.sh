(set -e; false; echo no); echo "1: $?"
(set -e; true; echo yes); echo "2: $?"
(set -e; if false; then :; fi; echo ok3); echo "3: $?"
(set -e; false || echo ok4); echo "4: $?"
(set -e; false && true; echo ok5); echo "5: $?"
(set -e; ! true; echo ok6); echo "6: $?"
(set -e; while false; do :; done; echo ok7); echo "7: $?"
(set -e; f() { false; echo no; }; f; echo no); echo "8: $?"
(set -e; f() { false; echo in-tested; }; if f; then echo ok9; fi); echo "9: $?"
(set -e; x=$(false); echo no); echo "10: $?"
(set -e; echo $(false) ok11); echo "11: $?"
(set -e; false | true; echo ok12); echo "12: $?"
(set -e; true | false; echo no); echo "13: $?"
(set -e; (exit 3); echo no); echo "14: $?"
(set -e; { false; }; echo no); echo "15: $?"
(set -e; until true; do :; done; echo ok16); echo "16: $?"
(set -e; for i in 1; do false; done; echo no); echo "17: $?"
(set -e; case x in x) false;; esac; echo no); echo "18: $?"
(set -e; eval false; echo no); echo "19: $?"
(set -e; trap 'echo trap-ran' EXIT; false; echo no); echo "20: $?"
(set -e; set +e; false; echo ok21); echo "21: $?"
(set -eu; : ${nope}; echo no) 2>/dev/null; echo "22: $?"
(set -u; echo "${nope-default}"; echo "$#" "$*"); echo "23: $?"
(set -u; echo $nope; echo no) 2>/dev/null; echo "24: $?"
(set -e; true && false; echo no); echo "25: $?"
(set -e; false; true) ; echo "26: $?"
sh_opts=$-; case $sh_opts in *e*) echo has-e;; *) echo no-e;; esac
set -e; case $- in *e*) echo has-e;; esac; set +e
(set -x; echo traced) 2>&1 | sed 's/^+* *//'
(set -v; echo verbose) 2>/dev/null
(set -n; echo no); echo "noexec $?"
(set -f; echo *); set -o noglob; echo *; set +o noglob
set -o | grep -c errexit
