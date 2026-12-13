# OPTIND is 1 at startup, whatever the environment says (parameters/optind2).
OPTIND=42 $TSH -c 'echo "OPTIND=$OPTIND"'
# NUL bytes in a script are dropped (parser/nul1).
printf 'echo a\0b\n' > nul.sh
$TSH nul.sh
# A script may carry a binary payload after its text (execution/shellproc6, 7),
# but a binary header is not run as a script (shellproc5).
printf 'printf "this "\necho is a test\nexit\n\0' > payload
chmod +x payload
./payload
printf "MZqFpD='\n\0'\n#'\"\necho payload two\n" > payload2
chmod +x payload2
./payload2
printf '\177ELF\001!!\012\0\0\0\0\0\0\0\0' > fakeelf
chmod +x fakeelf
./fakeelf 2>/dev/null
echo "fake ELF: $?"
# `sh -i` from a file still prompts, on stderr (parser/ps1-expand*).
echo 'echo hi' | PS1='[$v]$ ' v=prompt ENV=/dev/null $TSH +m -i 2>&1 | grep -v 'job control'
# A FIFO in a background command's redirection is the child's to wait for
# (builtins/fc1).
mkfifo fifo
cat <fifo & echo through-fifo >fifo
wait
# `!(cmd)` at the start of a command is `! (cmd)` (parser/no-space2).
set -e
!(false)
echo "!(false): ok"
