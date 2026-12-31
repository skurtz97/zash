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

# 11. Staging temp-file unlinkat failures report the created pathname and fail
#     closed for output, input, and $(<MVS) without leaking fds or committing
#     staged output.  Successful controls leave no zashmvs temporary names.
lib=$(command -v fdstat) || exit 77
lib=${lib%/*}/unlinkfail.so
[ -f "$lib" ] || { echo "no $lib"; exit 1; }
mkdir -p failtmp
ZASH_TEST_MVSDIR="$PWD/mvs" TMPDIR="$PWD/failtmp" \
LD_PRELOAD="$lib" UNLINKFAIL_STICKY=1 UNLINKFAIL_SCENARIO=fail \
UNLINKFAIL_ERRNO=EACCES UNLINKFAIL_PREFIX=zashmvs \
"$TSH" <<'END'
count_fds() {
    set -- /proc/$$/fd/*
    fd_count=$#
}
report_fail() { # $1 label, $2 stderr file
    sed -e "s|$TMPDIR/zashmvs[A-Za-z0-9]*|<tmp>|g" \
        -e 's|^.*: line [0-9]*: ||' "$2" >diag
    echo "mvs $1 diag: $(cat diag)"
    p=$(sed -n 's/.*temporary file created as \(.*\) may remain linked).*/\1/p' "$2")
    case $p in
    "$TMPDIR"/zashmvs*) where=ok ;;
    *) where=bad ;;
    esac
    if [ -n "$p" ] && [ -f "$p" ]; then
        present=present
    else
        present=missing
    fi
    echo "mvs $1 path: $where/$present"
}
count_fds
before=$fd_count
(echo "should-not-commit" > "//'SKURTZ.TEST.SEQ'") 2>out.err
out_st=$?
report_fail out out.err
(cat < "//'SKURTZ.TEST.SEQ'") 2>in.err
in_st=$?
report_fail in in.err
{ x=$(<"//'SKURTZ.TEST.SEQ'"); } 2>sub.err
sub_st=$?
report_fail cmdsub sub.err
count_fds
after=$fd_count
echo "mvs out fail status: $out_st"
echo "mvs in fail status: $in_st"
echo "mvs cmdsub fail status: $sub_st"
echo "mvs fail fds: $((after - before))"
set -- "$TMPDIR"/zashmvs*
echo "mvs fail leftovers: $#"
END
rm -f failtmp/zashmvs* diag

# 12. unlinkat() reports ENOENT after removing the real link: the final open
#     descriptor check proves anonymity, so output, input and $(<MVS) all
#     succeed and leave no temporary names behind.
ZASH_TEST_MVSDIR="$PWD/mvs" TMPDIR="$PWD/failtmp" \
LD_PRELOAD="$lib" UNLINKFAIL_STICKY='' UNLINKFAIL_SCENARIO=enoent-after \
UNLINKFAIL_PREFIX=zashmvs \
"$TSH" <<'END'
count_fds() {
    set -- /proc/$$/fd/*
    fd_count=$#
}
count_fds
before=$fd_count
(echo "after removal" > "//'SKURTZ.TEST.ENOENT'") 2>out.err
out_st=$?
echo "mvs enoent-after out status: $out_st"
echo "mvs enoent-after out err: $(wc -l <out.err | tr -d ' ')"
{ in_out=$(cat < "//'SKURTZ.TEST.ENOENT'"); } 2>in.err
in_st=$?
echo "mvs enoent-after in status: $in_st"
echo "mvs enoent-after in err: $(wc -l <in.err | tr -d ' ')"
echo "mvs enoent-after in out: $in_out"
{ x=$(<"//'SKURTZ.TEST.ENOENT'"); } 2>sub.err
sub_st=$?
echo "mvs enoent-after cmdsub status: $sub_st"
echo "mvs enoent-after cmdsub err: $(wc -l <sub.err | tr -d ' ')"
echo "mvs enoent-after cmdsub out: $x"
count_fds
after=$fd_count
echo "mvs enoent-after fds: $((after - before))"
files=$(ls -A "$TMPDIR" | wc -l | tr -d ' ')
echo "mvs enoent-after leftovers: $files"
END

# 13. Staging succeeds and is unlinked, then sys_dupfd() fails with EAGAIN:
#     no created pathname remains, so output, input and $(<MVS) report
#     strerror(EAGAIN), not the still-linked staging message.
ZASH_TEST_MVSDIR="$PWD/mvs" TMPDIR="$PWD/failtmp" \
LD_PRELOAD="$lib" UNLINKFAIL_STICKY='' UNLINKFAIL_SCENARIO=enoent-after \
UNLINKFAIL_DUP_EAGAIN=1 UNLINKFAIL_PREFIX=zashmvs \
"$TSH" <<'END'
count_fds() {
    set -- /proc/$$/fd/*
    fd_count=$#
}
show_fail() { # $1 label, $2 status, $3 stderr file
    sed -e "s|$TMPDIR/zashmvs[A-Za-z0-9]*|<tmp>|g" \
        -e 's|^.*: line [0-9]*: ||' "$3" >diag
    echo "mvs dup $1 diag: $(cat diag)"
    echo "mvs dup $1 status: $2"
}
count_fds
before=$fd_count
(echo "should-not-commit" > "//'SKURTZ.TEST.DUP'") 2>out.err
out_st=$?
show_fail out "$out_st" out.err
(cat < "//'SKURTZ.TEST.SEQ'") 2>in.err
in_st=$?
show_fail in "$in_st" in.err
{ x=$(<"//'SKURTZ.TEST.SEQ'"); } 2>sub.err
sub_st=$?
show_fail cmdsub "$sub_st" sub.err
count_fds
after=$fd_count
echo "mvs dup fds: $((after - before))"
files=$(ls -A "$TMPDIR" | wc -l | tr -d ' ')
echo "mvs dup leftovers: $files"
END

ZASH_TEST_MVSDIR="$PWD/mvs" TMPDIR="$PWD/failtmp" "$TSH" <<'END'
cat < "//'SKURTZ.TEST.SEQ'"
echo "control out" > "//'SKURTZ.TEST.CONTROL'"
cat < "//'SKURTZ.TEST.CONTROL'"
echo "cmdsub control: $(<"//'SKURTZ.TEST.CONTROL'")"
files=$(ls -A "$TMPDIR" | wc -l | tr -d ' ')
echo "mvs control files: $files"
END
