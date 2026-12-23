# Usage errors of the z/OS-only builtins tag, alloc and free.  These
# exist only in z/OS builds (and in lua build.lua mvs-paths-linux-asan's build); elsewhere the
# test is skipped.  The real work is in tests/zos/builtins.sh.
[ "$(command -v tag)" = tag ] || exit 77
tag 2>/dev/null; echo "no file: $?"
tag -Z f 2>/dev/null; echo "bad option: $?"
tag -t f 2>/dev/null; echo "-t without -c: $?"
tag -c 2>&1; echo "-c without code set: $?"
tag -u 2>&1; echo "-u without fd: $?"
tag -u x 2>&1; echo "-u bad fd: $?"
alloc 2>/dev/null; echo "alloc alone: $?"
free 2>/dev/null; echo "free alone: $?"
