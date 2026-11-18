# z/OS: a bounded, deterministic fuzz of the paths only z/OS has.
#
# The other z/OS tests claim what the output should be.  This one only
# claims that nothing falls over: every iteration must end with a small
# status, no runtime message from a protection exception or an ABEND,
# and a file that ls -T can still look at afterwards.
#
# The seed is fixed, so a failure is reproducible: run the same line by
# hand.  Keep the generator this simple; it is not a statistics tool.
command -v chtag >/dev/null 2>&1 || exit 77

seed=12345
rnd() {
    seed=$(((seed * 1103515245 + 12345) % 2147483648))
    echo $((seed % $1))
}

crashes=0
i=0
while [ $i -lt 200 ]; do
    i=$((i + 1))
    case $(rnd 12) in
    0) echo text >of ;;
    1) _TAG_REDIR_OUT=TXT printf 'a\nb\n' >of ;;
    2) _TAG_REDIR_OUT=BIN printf 'a\nb\n' >of; chtag -tc IBM-1047 of; cat of ;;
    3) printf 'a b c\n' | cat | tr -d ' ' >of ;;
    4) { echo a; cat of; } >of ;;
    5) { echo a >&3; echo b; } 3>&1 1>/dev/null >of ;;
    6) chtag -tc "IBM-$(rnd 999)" of >/dev/null 2>&1; tag of >/dev/null ;;
    7) cp -T "//'$(rnd 100000)'" of >/dev/null 2>&1 ;;
    8) alloc "dd(f$i)" "da('sys1.maclib(getmain)')" "$(rnd 2)" >/dev/null 2>&1
       free "dd(f$i)" >/dev/null 2>&1 ;;
    9) echo x | cat | cat | cat | cat | cat >of ;;
    10) read -t 0 v <of 2>/dev/null; : "$v" ;;
    11) { echo a; } 4<of 5>of2; cat of2 2>/dev/null ;;
    esac >/dev/null 2>err
    st=$?
    [ "$st" -ge 128 ] && {
        crashes=$((crashes + 1))
        echo "iteration $i: status $st"
    }
    if grep -q -E 'CEE3|S0C[0-9]|ABEND' err; then
        crashes=$((crashes + 1))
        echo "iteration $i: $(head -n 1 err)"
    fi
    ls -T of >/dev/null 2>&1 || echo "iteration $i: no tag for of"
done

echo "iterations: $i"
echo "crashes: $crashes"
