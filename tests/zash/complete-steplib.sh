# The complete builtin's data set actions and ZOAU defaults, steplib and
# withdd.  The rest of complete is in complete-builtin.sh.
[ "$(command -v tag)" = tag ] || exit 77 # needs the z/OS code: lua build.lua mvs-paths-linux-asan
Z=${TSH:-$TESTS/../zash}

# 1. Built-in ZOAU dataset completions
complete -p dcp dls dgrep
complete -A dd myddtool
complete -p myddtool

# 2. steplib builtin: inspect, check NONE, scoped execution
unset STEPLIB
steplib
STEPLIB=ORIG.LOADLIB
steplib
steplib NONE -- "$Z" -c 'printf "inner=%s\n" "$STEPLIB"'
echo "outer=$STEPLIB"
STEPLIB=NONE steplib -c
echo "check-none=$?"

# 3. withdd usage validation
withdd 2>/dev/null
echo "withdd-usage=$?"
withdd BADSPEC -- true 2>/dev/null
echo "withdd-badspec=$?"
