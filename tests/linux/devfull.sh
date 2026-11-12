# Write errors are reported and turn into a failure status.
echo x >/dev/full; echo "echo s=$?"
printf '%s\n' x >/dev/full; echo "printf s=$?"
(echo a; echo b) >/dev/full; echo "subshell s=$?"
echo ok
