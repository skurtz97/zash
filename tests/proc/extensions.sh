# The extension builtins cost no processes either.
ZASH_PROCSTAT=1 $TSH -c 'x=$(print hi); y=$(whence -v echo); : "$x$y"' 2>&1
ZASH_PROCSTAT=1 $TSH -c 'alias p="print aliased"; eval p >/dev/null' 2>&1
ZASH_PROCSTAT=1 $TSH -c 'i=0; while ((i < 50)); do ((i++)); let "j = i * 2"; done; typeset -i k=j+1; setvar v "$k"; f() { function g { :; }; g; }; f' 2>&1
ZASH_PROCSTAT=1 $TSH -c 'trap ": $RANDOM $SECONDS" ERR; false; x=$'"'"'a\tb'"'"'; : "$x"' 2>&1
ZASH_PROCSTAT=1 $TSH -c 'print one | cat >/dev/null' 2>&1
ZASH_PROCSTAT=1 $TSH -c 'sleep 0 & jobs >/dev/null; x=$(jobs -p); wait' 2>&1
