# A data set named by > or >> is written only when the command has
# finished, from a staging file, so that is when RACF (or a full data
# set) refuses it.  The refusal must fail the command, whatever kind of
# command it is: a script that writes a backup with `cmd >"//'DSN'" &&
# echo saved` must not report a save that never happened.
#
# The Linux stand-in (ZASH_TEST_MVSDIR) maps a data set to a file; a
# read-only file refuses the write as RACF READ access does on z/OS,
# where tests/zos/racf-datasets.sh checks the real thing.
[ "$(command -v tag)" = tag ] || exit 77 # needs the z/OS code: lua build.lua mvs-paths-linux-asan
[ "$(id -u)" = 0 ] && exit 77 # root writes to a read-only file
mkdir mvs
echo original >mvs/SKURTZ.RO
chmod 444 mvs/SKURTZ.RO
# The stand-in reads ZASH_TEST_MVSDIR from the process environment, so it
# is set for a new shell rather than exported from this one.
ZASH_TEST_MVSDIR=$PWD/mvs "$TSH" <<'END'
ro="//'SKURTZ.RO'"
echo new >"$ro"; echo "builtin >: $?"
echo new >>"$ro"; echo "builtin >>: $?"
cat /dev/null >"$ro"; echo "external: $?"
f() { echo new; }
f >"$ro"; echo "function: $?"
{ echo new; } >"$ro"; echo "braces: $?"
for i in 1; do echo new; done >"$ro"; echo "loop: $?"
echo new | cat >"$ro"; echo "pipeline, external last: $?"
echo new | { cat; } >"$ro"; echo "pipeline, braces last: $?"
>"$ro"; echo "redirection alone: $?"
if echo new >"$ro"; then echo "if: taken"; else echo "if: not taken"; fi
echo "content: $(cat mvs/SKURTZ.RO)"
# A data set that can be written still gives status 0.
echo fine >"//'SKURTZ.RW'"; echo "writable: $? $(cat mvs/SKURTZ.RW)"
END
