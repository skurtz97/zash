# The command name after redirections is subject to alias substitution,
# and so is a word after a compound command (ash and dash do this).
alias say='echo said'
eval '</dev/null say one'
eval '2>/dev/null x=1 say two'
alias drop='| tr a-z A-Z'
eval '{ echo grouped; } drop'
eval '(echo sub)drop'
