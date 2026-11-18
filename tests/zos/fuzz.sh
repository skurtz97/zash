# z/OS: a bounded, deterministic fuzz of the paths only z/OS has.
#
# The other z/OS tests claim what the output should be.  This one only
# claims that nothing falls over: every iteration must end with a small
# status, no runtime message from a protection exception or an ABEND,
# and a file that ls -T can still look at afterwards.
#
# The generator is inline and not a function: a function called in $( )
# runs in a subshell and would never advance the seed.  A fixed seed
# means a failure can be repeated by hand.
command -v chtag >/dev/null 2>&1 || exit 77

echo text >of   # so every branch below has a file to look at
seed=12345
crashes=0
i=0
while [ $i -lt 200 ]; do
    i=$((i + 1))
    seed=$(((seed * 1103515245 + 12345) % 2147483648))
    n=$((seed % 12))
    seed=$(((seed * 1103515245 + 12345) % 2147483648))
    k=$((seed % 9999))
    case $n in
    0) echo text >of ;;
    1) _TAG_REDIR_OUT=TXT printf 'a\nb\n' >of ;;
    2) _TAG_REDIR_OUT=BIN printf 'a\nb\n' >of; chtag -tc IBM-1047 of; cat of ;;
    3) printf 'a b c\n' | cat | tr -d ' ' >of ;;
    4) { echo a; cat of; } >of ;;
    5) { echo a >&3; echo b; } 3>&1 1>/dev/null >of ;;
    6) chtag -tc "IBM-$k" of >/dev/null 2>&1; tag of >/dev/null ;;
    7) cp -T "//'$k'" of >/dev/null 2>&1 ;;
    8) alloc "dd(f$i)" "da('sys1.maclib(getmain)')" "$((k % 2))" >/dev/null 2>&1
       free "dd(f$i)" >/dev/null 2>&1 ;;
    9) echo x | cat | cat | cat | cat | cat >of ;;
    10) read -t 0 v <of 2>/dev/null; : "$v" ;;
    11) { echo a; } 4<of 5>of2; cat of2 2>/dev/null ;;
    esac >/dev/null 2>err
    st=$?
    if [ "$st" -ge 128 ]; then
        crashes=$((crashes + 1))
        echo "iteration $i: status $st from case $n"
    fi
    if grep -q -E 'CEE3|S0C[0-9]|ABEND' err; then
        crashes=$((crashes + 1))
        echo "iteration $i: $(head -n 1 err)"
    fi
    ls -T of >/dev/null 2>&1 || echo "iteration $i: no tag for of"
done

echo "iterations: $i"
echo "crashes: $crashes"
