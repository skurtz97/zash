# Race-free directory-relative opens (`openat2` / `BPX4OAT`):
# - `HISTFILE` refuses both regular and dangling symlinks atomically (`O_NOFOLLOW`)
# - `sh_tmpfile()` pins `TMPDIR` with `O_PATH | O_DIRECTORY` (works on 0311
#   non-readable dirs and symlinked TMPDIR) and opens via `RESOLVE_BENEATH |
#   RESOLVE_NO_SYMLINKS`.

# 1. HISTFILE pointing to a dangling symlink must not create the target.
ln -s no_such_target dlink
printf 'echo hi\nexit\n' | HISTFILE=$PWD/dlink ENV='' "$TSH" -i >/dev/null 2>&1
test ! -e no_such_target && echo "dangling-target: absent"
test -L dlink && echo "dangling-link: intact"

# 2. HISTFILE pointing to an existing regular file via symlink leaves it alone.
printf 'precious\n' >victim
ln -s victim vlink
printf 'echo hi\nexit\n' | HISTFILE=$PWD/vlink ENV='' "$TSH" -i >/dev/null 2>&1
echo "victim: $(cat victim)"
test -L vlink && echo "vlink: intact"

# 3. sh_tmpfile() works inside a mode 0311 (write+search, non-readable) TMPDIR.
mkdir tmp311
chmod 0311 tmp311
big=$(awk 'BEGIN { for (i = 0; i < 1200; i++) printf "%030d\n", i }')
n=$(TMPDIR=$PWD/tmp311 wc -c <<EOF | tr -d ' '
$big
EOF
)
chmod 0700 tmp311
[ "$n" -gt 32768 ] && echo "tmp311: ok" || echo "tmp311: short:$n"
echo "tmp311-leftover: $(ls -A tmp311 | wc -l | tr -d ' ')"

# 4. sh_tmpfile() works when TMPDIR itself is a symlink to a directory.
mkdir realtmp
ln -s realtmp linktmp
n=$(TMPDIR=$PWD/linktmp wc -c <<EOF | tr -d ' '
$big
EOF
)
[ "$n" -gt 32768 ] && echo "linktmp: ok" || echo "linktmp: short:$n"
echo "linktmp-leftover: $(ls -A realtmp | wc -l | tr -d ' ')"
