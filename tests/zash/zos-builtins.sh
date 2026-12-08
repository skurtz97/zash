# Usage errors of the z/OS-only builtins tag, alloc and free.  These
# exist only in z/OS builds (and in make mvs-paths-linux-asan's build); elsewhere the
# test is skipped.  The real work is in tests/zos/builtins.sh.
[ "$(command -v tag)" = tag ] || exit 77
tag 2>/dev/null; echo "no file: $?"
tag -q f 2>/dev/null; echo "bad option: $?"
tag -t f 2>/dev/null; echo "-t without -c: $?"
tag -c 2>/dev/null; echo "-c without code set: $?"
alloc 2>/dev/null; echo "alloc alone: $?"
free 2>/dev/null; echo "free alone: $?"
