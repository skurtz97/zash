# A command that is not found costs no process, redirected or not: the
# message is written where its stderr would have gone (exec.c,
# report_notfound()).  Only the external commands here are spawned.
nosuch_cmd_pn 2>/dev/null
x=$(nosuch_cmd_pn 2>&1); [ -n "$x" ] && echo captured
x=$(nosuch_cmd_pn 2>&1 | cat); [ -n "$x" ] && echo "stage captured"
nosuch_cmd_pn 2>/dev/null | cat
x=$(/nonexistent/cmd_pn 2>&1); [ -n "$x" ] && echo "path captured"
echo done
