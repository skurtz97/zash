# A command that cannot be found or run reports on its own standard error
# as redirected: 2>&1 inside $( ) or a pipeline stage carries the message
# with the output.  zash runs these without a process, and once sent the
# message to its own standard error instead.  Only whether a message
# arrived is printed: the wording differs between shells.
got() { if [ -n "$1" ]; then echo captured; else echo empty; fi; }
x=$(nosuch_cmd_cs 2>&1); s=$?; echo "not found: $(got "$x") $s"
x=$(/nonexistent/cmd_cs 2>&1); s=$?; echo "missing path: $(got "$x") $s"
x=$(./ 2>&1); s=$?; echo "directory: $(got "$x") $s"
x=$(nosuch_cmd_cs 2>&1 | cat); echo "pipeline stage: $(got "$x")"
n=$(nosuch_cmd_cs 2>&1 | wc -l | tr -d ' '); echo "lines down the pipe: $n"
x=$(nosuch_cmd_cs 2>/dev/null); s=$?; echo "2>/dev/null: $(got "$x") $s"
x=$(nosuch_cmd_cs 2>/dev/null | cat); echo "stage 2>/dev/null: $(got "$x")"
x=$(nosuch_cmd_cs 2>&1 >/dev/null); echo "2>&1 >/dev/null: $(got "$x")"
x=$(nosuch_cmd_cs >/dev/null 2>&1); echo ">/dev/null 2>&1: $(got "$x")"
x=$({ nosuch_cmd_cs; } 2>&1); echo "braces: $(got "$x")"
# A closed standard error takes the message with it.
x=$(nosuch_cmd_cs 2>&-); s=$?; echo "2>&-: $(got "$x") $s"
x=$(nosuch_cmd_cs 2>&- | cat); echo "stage 2>&-: $(got "$x")"
x=$({ nosuch_cmd_cs 2>&- | cat; } 2>&1); echo "stage 2>&-, shell's stderr: $(got "$x")"
x=$({ /nonexistent/cmd_cs 2>&-; } 2>&1); echo "missing path 2>&-, shell's stderr: $(got "$x")"
