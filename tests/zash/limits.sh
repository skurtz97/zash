# Runaway recursion ends in an error, not a crash.  The limit is on stack
# actually used, so only the outcome is checked, not a depth.
# A nested `.` holds its file's descriptor open, so give the shell enough
# descriptors that the nesting check, not EMFILE, stops it where allowed.
ulimit -n 4096 2>/dev/null
$TSH -c 'f() { f; }; f; echo no' 2>&1 | grep -c 'nested too deeply'
$TSH -c 'f() { f; }; f; echo no' 2>/dev/null; echo "function: $?"
$TSH -c 'x="eval \"\$x\""; eval "$x"; echo no' 2>&1 | grep -c 'nested too deeply'
printf '. ./self.sh\n' >self.sh; $TSH self.sh 2>&1 | grep -c 'nested too deeply'
awk 'BEGIN { for (i = 0; i < 200000; i++) printf "("; printf "echo x"; for (i = 0; i < 200000; i++) printf ")"; print "" }' >deep.sh
$TSH -n deep.sh 2>&1 | grep -c 'nested too deeply'
awk 'BEGIN { printf "echo "; for (i = 0; i < 200000; i++) printf "$("; printf "echo x"; for (i = 0; i < 200000; i++) printf ")"; print "" }' >deep2.sh
$TSH -n deep2.sh 2>&1 | grep -c 'nested too deeply'
awk 'BEGIN { printf "echo "; for (i = 0; i < 200000; i++) printf "\"${x:-"; printf "y"; for (i = 0; i < 200000; i++) printf "}\""; print "" }' >deep3.sh
$TSH -n deep3.sh 2>&1 | grep -c 'nested too deeply'
awk 'BEGIN { for (i = 0; i < 100000; i++) printf "if true; then "; printf "echo x"; for (i = 0; i < 100000; i++) printf "; fi"; print "" }' >deep4.sh
$TSH -n deep4.sh 2>&1 | grep -c 'nested too deeply'
# Legitimately deep recursion and long inputs still work.
f() { [ $1 -eq 0 ] || f $(($1 - 1)); }; f 300; echo "deep recursion: $?"
awk 'BEGIN { for (i = 0; i < 20000; i++) print "x=" i; print "echo $x" }' >long.sh; $TSH long.sh
awk 'BEGIN { printf "echo"; for (i = 0; i < 20000; i++) printf " a%d", i; print " | wc -w" }' >wide.sh; $TSH wide.sh | tr -d ' '
awk 'BEGIN { printf "x=\""; for (i = 0; i < 200000; i++) printf "y"; print "\"; echo ${#x}" }' >big.sh; $TSH big.sh
awk 'BEGIN { for (i = 0; i < 300; i++) printf "{ "; printf "echo nested-ok"; for (i = 0; i < 300; i++) printf "; }"; print "" }' >ok.sh; $TSH ok.sh
