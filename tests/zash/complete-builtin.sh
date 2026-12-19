# The complete builtin: word lists and actions, -p, -r, and its errors.
complete -W "start stop reload" myservice
complete -A file -- myfile
complete -A command mycmd
complete -A var myvar
complete -p myservice myfile mycmd myvar
complete -W "start stop" myservice # the last one counts
complete -p myservice
complete -r myservice
complete -p myservice; echo "removed=$?"
complete -p myfile; echo "others stay=$?"
complete -r
complete -p; echo "none=$?"
complete -A nosuch cmd 2>&1; echo "bad action=$?"
complete -A 2>&1; echo "no action=$?"
complete -W 2>&1; echo "no words=$?"
complete -Z cmd 2>&1; echo "bad option=$?"
complete -W words 2>/dev/null; echo "no command=$?"
