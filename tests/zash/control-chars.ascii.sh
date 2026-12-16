# Control characters that come from data are shown, not sent, in a
# diagnostic: a command or script name holding an escape sequence would
# otherwise clear the screen, set the title or rewrite earlier output on
# the terminal of whoever reads the message, then or later in a log.
# They appear as ^X, as the line editor and the completion list show them.
#
# The listings (set, export -p, alias, trap) are input for other shells,
# the z/OS /bin/sh among them, so redirected or captured they keep the
# bytes as they are; on a terminal they use $'...'
# (tests/interactive/i-listing-escape.sh).
esc=$(printf '\033')
bel=$(printf '\007')
del=$(printf '\177')

echo "-- diagnostics"
"a${esc}[2Jb${bel}c${del}d" 2>&1
# $0 is part of every message.
name="s${esc}]0;title${bel}.sh"
echo 'nosuch_zash_cmd' >"$name"
"$TSH" "$name" 2>&1
# Past the 512 bytes formatted on the stack.
long=$(awk 'BEGIN { for (i = 0; i < 600; i++) printf "x" }')
"$long${esc}" 2>msg
# The name is the field before ": not found": 600 x, then ^[ (602 bytes).
awk -F': ' '{ m = $(NF - 1)
    print "long message: name", (m ~ /^x+\^\[$/) ? length(m) " bytes, shown" : "wrong" }' msg

echo "-- listings, captured"
x="p${esc}q"
export x
export -p | grep -c "^export x='p${esc}q'"
alias a="p${esc}q"
alias a | grep -c "${esc}"
trap "echo p${esc}q" USR1
trap | grep -c "${esc}"
