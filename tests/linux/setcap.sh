# A shell given capabilities by its file (setcap) is privileged without a
# change of ID.  Without -p it gives them up at start-up, as a set-ID
# shell gives up its IDs (main.c, sys_posix.c), and so does `set +p`.
# With -p it keeps them, and, as a set-ID shell, takes no FPATH from
# whoever runs it (var.c).
#
# Setting a file capability needs root, so this runs only when asked to:
# ZASH_TEST_SUDO=1 and `sudo -n` works.  The copies are made outside /tmp,
# which is often mounted nosuid (file capabilities ignored there), and
# removed however the test ends.
[ "${ZASH_TEST_SUDO:-}" = 1 ] || exit 77
command -v setcap >/dev/null 2>&1 && sudo -n true 2>/dev/null || exit 77
[ -r /etc/shadow ] && exit 77 # already readable: nothing to show
dir=$HOME/.cache/zash-setcap.$$
cleanup() { rm -rf "$dir"; }
trap cleanup EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$dir/fp" || exit 1
cp "$TSH" "$dir/zash" && sudo -n setcap cap_dac_read_search+ep "$dir/zash" ||
    exit 77
echo 'zfp_sc() { echo "FPATH function ran"; }' >"$dir/fp/zfp_sc"
probe='read -r l </etc/shadow && echo "read /etc/shadow" || echo refused'
z=$dir/zash
echo "without -p: $("$z" -c "$probe" 2>/dev/null)"
echo "with -p: $("$z" -p -c "$probe" 2>/dev/null)"
echo "with -p, then set +p: $("$z" -p -c "set +p; $probe" 2>/dev/null)"
echo "FPATH with -p: $(FPATH=$dir/fp "$z" -p -c 'zfp_sc' 2>/dev/null || echo "not used")"
