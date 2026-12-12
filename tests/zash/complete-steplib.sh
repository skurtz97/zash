# Tests for complete builtin (with ZOAU defaults), steplib, and withdd.
Z=${ZASH:-$TESTS/../zash}

# 1. Built-in ZOAU dataset completions
complete -p dcp dls dgrep
complete -W "start stop reload" myservice
complete -A dd myddtool
complete -p myservice myddtool
complete -r myservice
complete -p myservice
echo "removed=$?"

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
