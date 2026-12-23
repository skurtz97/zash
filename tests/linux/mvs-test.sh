# test and [[ ]] on MVS names, through the Linux stand-in: the catalog is
# ZASH_TEST_CATALOG, data sets written by redirection live under
# ZASH_TEST_MVSDIR (a directory there stands for a PDS).
[ "$(command -v tag)" = tag ] || exit 77 # needs the z/OS code: lua build.lua mvs-paths-linux-asan
mkdir -p mvs/SKURTZ.TEST.PDS
cat >catalog <<'END'
SKURTZ.CAT.SEQ
SKURTZ.CAT.PDS
SKURTZ.CAT.PDS(MEMA)
SKURTZ.CAT.PDS(MEMB)
C SKURTZ.CAT.KSDS
B SKURTZ.CAT.GDG
X SKURTZ.CAT.ALIAS
DD:SYSUT1
DD:SYSUT2
END
ZASH_TEST_MVSDIR="$PWD/mvs" ZASH_TEST_CATALOG="$PWD/catalog" "$TSH" <<'END'
t() { if test "$@"; then echo "test $*: yes"; else echo "test $*: no"; fi; }
yn() { if [ "$1" = 0 ]; then echo yes; else echo no; fi; }

echo one > "//'SKURTZ.TEST.SEQ'"
echo two > "//'SKURTZ.TEST.PDS(MEM1)'"

# -e: the catalog, the DD list, or what redirection wrote.
t -e "//'SKURTZ.CAT.SEQ'"
t -e "//'skurtz.cat.seq'"
t -e "//'SKURTZ.CAT'"
t -e "//'SKURTZ.TEST.SEQ'"
t -e "//'SKURTZ.NO.SUCH'"
t -e //DD:SYSUT1
t -e //dd:sysut1
t -e //DD:SYSUT9
t -e "//'SKURTZ.TEST.PDS(MEM1)'"
t -e "//'SKURTZ.TEST.PDS(NOPE)'"

# -f: a sequential data set or a member; -d: a PDS without a member.
t -f "//'SKURTZ.TEST.SEQ'"
t -d "//'SKURTZ.TEST.SEQ'"
t -f "//'SKURTZ.TEST.PDS(MEM1)'"
t -d "//'SKURTZ.TEST.PDS(MEM1)'"
t -d "//'SKURTZ.TEST.PDS'"
t -f "//'SKURTZ.TEST.PDS'"

# Not well-formed names are false, not errors.
t -e "//'SKURTZ..BAD'"
t -e "//'SKURTZ.TEST.PDS(TOOLONGNAME)'"
t -e "//'SKURTZ.TEST.SEQ"
t -e //DD:1BAD
t -e "//'SKURTZ.*'"

# -s, -r, -w answer for MVS names; other file tests (-x) stay false.
: > "//'SKURTZ.TEST.EMPTY'"
t -s "//'SKURTZ.TEST.SEQ'"
t -s "//'SKURTZ.TEST.EMPTY'"
t -r "//'SKURTZ.TEST.SEQ'"
t -w "//'SKURTZ.TEST.SEQ'"
t -x "//'SKURTZ.TEST.SEQ'"
t -n "//'SKURTZ.NO.SUCH'"

# MVS and DD globbing (catalog, PDS members, TIOT DDs).
echo "glob-ds:" //\'SKURTZ.CAT.*\'
echo "glob-mem:" //\'SKURTZ.CAT.PDS\(MEM*\)\'
echo "glob-dd:" //DD:SYS*
echo "glob-miss:" //DD:NOMATCH*

# [[ ]] asks the same questions, -a included.
[[ -e "//'SKURTZ.CAT.PDS'" ]]; echo "[[ -e CAT.PDS ]]: $(yn $?)"
[[ -a //DD:SYSUT1 ]]; echo "[[ -a DD:SYSUT1 ]]: $(yn $?)"
[[ -d "//'SKURTZ.TEST.PDS'" ]]; echo "[[ -d TEST.PDS ]]: $(yn $?)"
[[ -f "//'SKURTZ.TEST.PDS(MEM1)'" ]]; echo "[[ -f TEST.PDS(MEM1) ]]: $(yn $?)"
[[ -e "//'SKURTZ.NO.SUCH'" ]]; echo "[[ -e NO.SUCH ]]: $(yn $?)"

# VSAM clusters (-f), GDG bases (-d), and dataset aliases (-e).
t -e "//'SKURTZ.CAT.KSDS'"
t -f "//'SKURTZ.CAT.KSDS'"
t -d "//'SKURTZ.CAT.KSDS'"
t -e "//'SKURTZ.CAT.GDG'"
t -d "//'SKURTZ.CAT.GDG'"
t -f "//'SKURTZ.CAT.GDG'"
t -e "//'SKURTZ.CAT.ALIAS'"

# A UNIX path with two leading slashes is not an MVS name.
t -d //tmp
t -e //NOTMVS
END
