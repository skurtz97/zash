# read, unset, break/continue, and dot error/edge paths.

# read -- handles variable names cleanly; missing -d / bad -u / bad opt return 2.
printf 'hello world\n' | {
    read -- a b
    echo "read=$a|$b"
}
read -d 2>/dev/null
echo "read-d-missing=$?"
read -u notafd x 2>/dev/null
echo "read-u-bad=$?"
read -u 999 x 2>/dev/null
echo "read-u-range=$?"
read -Z x 2>/dev/null
echo "read-badopt=$?"

# unset -- and unset bad option (special builtin in subshell).
uvar=1
unset -- uvar
echo "unset-dash=${uvar:-gone}"
(unset -Z uvar 2>/dev/null)
echo "unset-badopt=$?"

# break/continue with non-numeric count (special builtin in subshell).
(for i in 1; do break nope 2>/dev/null; done)
echo "break-bad=$?"
(for i in 1; do continue nope 2>/dev/null; done)
echo "cont-bad=$?"

# dot builtin with missing filename or nonexistent file (in subshell).
(. 2>/dev/null)
echo "dot-empty=$?"
(. ./no_such_dot_file_xyz 2>/dev/null)
echo "dot-missing=$?"
