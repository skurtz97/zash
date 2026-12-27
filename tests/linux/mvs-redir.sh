# MVS data set and DD redirection via the Linux stand-in (ZASH_TEST_MVSDIR).
# Exercises the full redir_push/redir_pop/plan_redirs/plan_finish lifecycle
# under ASan and UBSan on Linux.
[ "$(command -v tag)" = tag ] || exit 77 # needs the z/OS code: ./build.sh mvs-paths-linux-asan
mkdir -p mvs
ZASH_TEST_MVSDIR="$PWD/mvs" "$TSH" <<'END'
# 1. Builtin output (>) and external input (<)
echo "hello mvs" > "//'SKURTZ.TEST.SEQ'"
cat < "//'SKURTZ.TEST.SEQ'"

# 2. Append (>>)
echo "second line" >> "//'SKURTZ.TEST.SEQ'"
cat < "//'SKURTZ.TEST.SEQ'"

# 3. External command output + pipeline into MVS data set
printf 'alpha\nbeta\n' | tr a-z A-Z > "//'SKURTZ.TEST.PIPE'"
cat < "//'SKURTZ.TEST.PIPE'"

# 4. Compound command output and builtin read input
{ echo "row 1"; echo "row 2"; } > "//'SKURTZ.TEST.PDS(MEM1)'"
while read -r line; do
    echo "got: $line"
done < "//'SKURTZ.TEST.PDS(MEM1)'"

# 5. DD redirection (builtin, pipeline, and $(<...) command substitution)
echo "from dd" > //DD:SYSUT2
cat < //DD:SYSUT2
printf 'dd pipe\n' | tr a-z A-Z > //DD:SYSUT2
echo "cmdsub dd: $(<//DD:SYSUT2)"
echo "cmdsub dsn: $(<"//'SKURTZ.TEST.SEQ'")"

# 6. noclobber (set -C) and clobber (>|)
set -C
(echo "nope" > "//'SKURTZ.TEST.SEQ'") 2>/dev/null
echo "noclobber status: $?"
echo "overwritten" >| "//'SKURTZ.TEST.SEQ'"
set +C
cat < "//'SKURTZ.TEST.SEQ'"

# 7. Missing input fails cleanly
(cat < "//'SKURTZ.NO.SUCH.DSN'") 2>/dev/null
echo "missing status: $?"

# 8. Read/write (<>) returns unsupported cleanly
(cat <> "//'SKURTZ.TEST.SEQ'") 2>/dev/null
echo "rdwr status: $?"

# 9. Unexported shell variable TMPDIR is honored (consistently with heredoc_open)
mkdir -p tmpdir
(
    unset TMPDIR
    ZASH_TEST_MVSDIR="$PWD/mvs" "$TSH" <<'INNER'
TMPDIR="$PWD/no-such-tmp"
(echo "nope" > "//'SKURTZ.TEST.TMP'") 2>/dev/null
echo "unexported bad tmpdir out status: $?"
TMPDIR="$PWD/tmpdir"
echo "from unexported tmpdir" > "//'SKURTZ.TEST.TMP'"
cat < "//'SKURTZ.TEST.TMP'"
TMPDIR="$PWD/no-such-tmp"
(cat < "//'SKURTZ.TEST.TMP'") 2>/dev/null
echo "unexported bad tmpdir in status: $?"
INNER
)

# 10. Background external commands writing to MVS data sets (exercises
#     spawn_dsn_writer() + close_above_except() / sys_close_range()).
/bin/echo "bg single" > "//'SKURTZ.TEST.BG1'" &
wait
cat < "//'SKURTZ.TEST.BG1'"

/bin/sh -c 'echo bg_out; echo bg_err >&2' > "//'SKURTZ.TEST.BG2'" 2> "//'SKURTZ.TEST.BG3'" &
wait
cat < "//'SKURTZ.TEST.BG2'"
cat < "//'SKURTZ.TEST.BG3'"

x=$(/bin/echo "bg cmdsub" > "//'SKURTZ.TEST.BG4'" & wait; echo cmdsub_done)
echo "$x"
cat < "//'SKURTZ.TEST.BG4'"
END
