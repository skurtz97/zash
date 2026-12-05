# A redirection that cannot be made is reported on the command's standard
# error as redirected so far, because redirections are performed in
# order: an earlier 2>/dev/null hides the message.  zash opens an
# external command's files in the shell before the command starts, which
# once sent the message to the shell's own standard error instead.
cat 2>/dev/null </nonexistent/in
echo "external, input: $?"
cat 2>/dev/null >nonexistent/out
echo "external, output: $?"
cat 2>/dev/null <&7
echo "external, bad descriptor: $?"
true 2>/dev/null </nonexistent/in
echo "builtin, input: $?"
# 2>&1 sends the message on into the pipe, where wc counts it.
n=$(cat 2>&1 </nonexistent/in | wc -l | tr -d ' ')
echo "2>&1 into a pipe: $n line"
f() { cat; }
f 2>/dev/null </nonexistent/in
echo "function: $?"
