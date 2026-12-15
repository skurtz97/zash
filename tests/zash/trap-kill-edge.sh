# trap and kill edge cases: kill -l, bad pid/usage, trap -p bad signal, numeric reset.

# kill -l lists known signals (at least HUP, INT, TERM).
sigs=$(kill -l)
case " $sigs " in
    *" HUP "*|*" INT "*) echo "kill-l-list=ok" ;;
    *) echo "kill-l-list=fail:$sigs" ;;
esac
case " $sigs " in
    *" TERM "*) echo "kill-l-term=ok" ;;
    *) echo "kill-l-term=fail" ;;
esac

# kill -l with status > 128 and bad signal.
echo "kill-l-130=$(kill -l 130)"
kill -l 99999 2>/dev/null
echo "kill-l-bad=$?"

# kill with no args -> usage (2); bad pid -> 1; -s 0 / -- on self -> 0.
kill 2>/dev/null
echo "kill-noargs=$?"
kill notapid 2>/dev/null
echo "kill-badpid=$?"
kill -s 0 -- "$$"
echo "kill-self=$?"
kill -0 "$$"
echo "kill-zero=$?"
kill -BADSIG "$$" 2>/dev/null
echo "kill-badsig=$?"

# trap -p with valid and invalid signals.
trap 'echo bye' EXIT
trap -p EXIT
trap -p NOTASIG 2>/dev/null
echo "trap-p-bad=$?"

# Numeric first arg resets trap (POSIX `trap 0` resets EXIT).
trap 0
echo "after-reset:$(trap -p EXIT)"

# Subshell inherits parent's trap display via `trap -p` until modified.
trap 'echo parent-exit' EXIT
(trap -p EXIT)
trap - EXIT
