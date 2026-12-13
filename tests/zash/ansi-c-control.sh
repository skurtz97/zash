# $'\c\\' is control-backslash (FreeBSD parser/dollar-quote6).
printf %s $'\c\\' | tr '\034' X
echo
printf %s $'\ca\c?' | tr '\001\177' AD
echo
