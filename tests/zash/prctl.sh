# Dynamically loadable prctl.so builtin (Linux + z/OS 3.1 BPX4PRC).
helper=$(command -v now 2>/dev/null || true)
bdir=${helper%/helpers/now}
plug=${ZASH_PLUGIN_DIR:-$bdir/plugins}/prctl.so
[ -f "$plug" ] || exit 77

builtin -f "$plug" || exit 1

# Query initial attributes in parseable mode.
out=$(prctl -p)
printf '%s\n' "$out" | grep -q '^PRCTL_NAME=' && echo "get_name: ok"
printf '%s\n' "$out" | grep -Eq '^PRCTL_DUMPABLE=[012]$' && echo "get_dumpable: ok"
printf '%s\n' "$out" | grep -Eq '^PRCTL_NO_NEW_PRIVS=[01]$' && echo "get_nnp: ok"

# Mutate inside a subshell so parent test process state stays untouched.
# Redirect to a file instead of $(...) because fork() clears PR_SET_PDEATHSIG.
(
    prctl -n zash-prctl -D 0 -P TERM || exit 1
    prctl -p >p.out
    grep -q '^PRCTL_NAME=zash-prctl$' p.out && echo "set_name: ok"
    grep -q '^PRCTL_DUMPABLE=0$' p.out && echo "set_dumpable: ok"
    grep -Eq '^PRCTL_PDEATHSIG=[1-9][0-9]*$' p.out && echo "set_pdeath: ok"
)

# Unload cleanly.
builtin -d prctl && echo "unload: ok"
command -v prctl >/dev/null 2>&1 || echo "gone: ok"
