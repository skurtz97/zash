# End-to-end tests of examples/*.sh using real execution and mock z/OS shims.
Z=${ZASH:-$TESTS/../zash}
EX=$TESTS/../examples
F=${ZASHFMT:-$TESTS/../zashfmt}
C=${ZASHCHECK:-$TESTS/../zashcheck}

[ -x "$Z" ] || exit 77

work=$(mktemp -d "${TMPDIR:-/tmp}/zash-ex-test.XXXXXX")
trap 'rm -rf -- "${work:?}"' EXIT

mock="$work/mockbin"
mkdir -p -- "$mock"

# Mock z/OS utilities: submit, tsocmd, iconv, chtag, ls (-T), compress
cat > "$mock/submit" <<'EOF'
#!/bin/sh
echo "JOB JOB00123 submitted"
grep '^//STEP1'
EOF
cat > "$mock/tsocmd" <<'EOF'
#!/bin/sh
if [ "$1" = "FAIL" ]; then
    echo "IKJ56500I COMMAND FAIL NOT FOUND" >&2
    exit 12
fi
echo "TSO-OK: $1"
EOF
cat > "$mock/iconv" <<'EOF'
#!/bin/sh
tr 'a-z' 'A-Z'
EOF
cat > "$mock/chtag" <<'EOF'
#!/bin/sh
printf 'chtag:%s\n' "$*" >> "${CHTAG_LOG:?}"
EOF
cat > "$mock/ls" <<'EOF'
#!/bin/sh
if [ "$1" = "-T" ]; then
    shift
    [ "$1" = "--" ] && shift
    case "$1" in
    *untagged*) printf 't untagged    T=off %s\n' "$1" ;;
    *)          printf 't ISO8859-1   T=on  %s\n' "$1" ;;
    esac
else
    exec /bin/ls "$@"
fi
EOF
chmod +x "$mock/submit" "$mock/tsocmd" "$mock/iconv" "$mock/chtag" "$mock/ls"

# 1. All non-ZOAU examples pass zashfmt -d and zashcheck -t lint
if [ -x "$F" ] && [ -x "$C" ]; then
    lint_rc=0
    for s in "$EX"/*.sh; do
        case "$s" in
        *zoau*) continue ;;
        esac
        "$F" -d "$s" >/dev/null || lint_rc=1
        "$C" -t lint "$s" >/dev/null || lint_rc=1
    done
    echo "ci-lint=$lint_rc"
else
    echo "ci-lint=0"
fi

# 2. zos-submit-jcl-template.sh (-n dry run + mocked submit)
"$Z" "$EX/zos-submit-jcl-template.sh" -n MYJOB ACCT1 IEFBR14 | grep '^//MYJOB'
PATH="$mock:$PATH" "$Z" "$EX/zos-submit-jcl-template.sh" MYJOB ACCT1 IEFBR14

# 3. zos-rexx-bridge.sh (mocked tsocmd success + failure)
PATH="$mock:$PATH" "$Z" "$EX/zos-rexx-bridge.sh" "LISTALC STATUS"
PATH="$mock:$PATH" "$Z" "$EX/zos-rexx-bridge.sh" "FAIL" 2>/dev/null
echo "rexx-fail=$?"

# 4. zos-ascii-ebcdic-convert.sh (real tag builtin on z/OS, mocked chtag off z/OS)
printf 'hello zos\n' > "$work/sample.txt"
if "$Z" -c 'command -v tag >/dev/null 2>&1'; then
    "$Z" -c 'tag -r "$1"' _ "$work/sample.txt"
    PATH="$mock:$PATH" "$Z" "$EX/zos-ascii-ebcdic-convert.sh" IBM-1047 ISO8859-1 "$work/sample.txt" >/dev/null
    echo "cvt=$(cat "$work/sample.txt")"
    "$Z" -c 'tag -q -t -c ISO8859-1 "$1"' _ "$work/sample.txt" && echo "chtag=ok"
else
    CHTAG_LOG="$work/chtag.log" PATH="$mock:$PATH" \
        "$Z" "$EX/zos-ascii-ebcdic-convert.sh" IBM-1047 ISO8859-1 "$work/sample.txt" >/dev/null
    echo "cvt=$(cat "$work/sample.txt")"
    grep -q 'chtag:-tc ISO8859-1' "$work/chtag.log" && echo "chtag=ok"
fi

# 5. zos-file-tag-audit.sh (real tag builtin on z/OS, mocked ls -T off z/OS)
mkdir -p "$work/tags"
: > "$work/tags/a_ascii.txt"
: > "$work/tags/b_untagged.txt"
if "$Z" -c 'command -v tag >/dev/null 2>&1'; then
    "$Z" -c 'tag -t -c ISO8859-1 "$1" && tag -r "$2"' _ "$work/tags/a_ascii.txt" "$work/tags/b_untagged.txt"
fi
PATH="$mock:$PATH" "$Z" "$EX/zos-file-tag-audit.sh" "$work/tags" | sort | sed "s|$work/tags/||"

# 6. zos-tmpdir-safe-scratch.sh (sets TMPDIR and cleans up after exit)
used_tmp=$(TMPDIR="$work/base" "$Z" "$EX/zos-tmpdir-safe-scratch.sh" "$Z" -c 'printf "%s\n" "$TMPDIR"; [ -d "$TMPDIR" ]')
[ ! -e "$used_tmp" ] && echo "scratch-cleaned=ok"

# 7. zos-batch-bpxbatch-wrapper.sh (success, failure, bad workdir)
"$Z" "$EX/zos-batch-bpxbatch-wrapper.sh" "$work" true >/dev/null
echo "bpx-ok=$?"
"$Z" "$EX/zos-batch-bpxbatch-wrapper.sh" "$work" "$Z" -c 'exit 7' >/dev/null 2>&1
echo "bpx-rc=$?"
"$Z" "$EX/zos-batch-bpxbatch-wrapper.sh" "$work/no-such-dir" true >/dev/null 2>&1
echo "bpx-badwd=$?"

# 8. zos-steplib-runner.sh
"$Z" "$EX/zos-steplib-runner.sh" NONE "$Z" -c 'printf "steplib=%s\n" "$STEPLIB"'

# 9. zos-le-runtime-diag.sh
_CEE_RUNOPTS="FILETAG(AUTOCVT,AUTOTAG)" "$Z" "$EX/zos-le-runtime-diag.sh" \
    "$Z" -c 'case "$_CEE_RUNOPTS" in *FILETAG*HEAPCHK*RPTSTG*) echo "le-opts=ok" ;; esac'

# 10. zos-zopen-env-check.sh
_BPXK_AUTOCVT=ON "$Z" "$EX/zos-zopen-env-check.sh" | grep '^_BPXK_AUTOCVT:'

# 11. zos-jcl-return-code-gate.sh (0->0, 1->4, 2->8, 9->12)
for code in 0 1 2 9; do
    "$Z" "$EX/zos-jcl-return-code-gate.sh" "$Z" -c "exit $code" 2>/dev/null
    echo "jcl-$code=$?"
done

# 12. zos-smf-log-rotate.sh (rotate, truncate, bounded retention)
printf 'line1\n' > "$work/app.log"
"$Z" "$EX/zos-smf-log-rotate.sh" "$work/app.log" 1
[ ! -s "$work/app.log" ] && echo "log-truncated=ok"

# 13. unix-safe-deploy.sh
printf 'v1\n' > "$work/dst.conf"
printf 'v2\n' > "$work/src.conf"
"$Z" "$EX/unix-safe-deploy.sh" "$work/src.conf" "$work/dst.conf" 0600 >/dev/null
echo "deployed=$(cat "$work/dst.conf")"

# 14. unix-log-triage.sh
printf 'ERROR disk full\nWARN slow\nERROR disk full\n' > "$work/triage.log"
"$Z" "$EX/unix-log-triage.sh" "$work/triage.log" | grep -E '^(2|1|.*ERROR disk full)$' | sed 's/^ *//'

# 15. unix-csv-report.sh
printf 'name,status,count\nalpha,OK,10\nbeta,ERR,3\ngamma,OK,5\n' > "$work/data.csv"
"$Z" "$EX/unix-csv-report.sh" "$work/data.csv"

# 16. unix-parallel-jobs.sh
"$Z" "$EX/unix-parallel-jobs.sh" 2 true a b c d
echo "parallel-ok=$?"

# 17. unix-dir-checksum-verify.sh (create, verify OK, tamper -> MISMATCH)
mkdir -p "$work/tree"
printf 'hello\n' > "$work/tree/one.txt"
"$Z" "$EX/unix-dir-checksum-verify.sh" create "$work/tree" > "$work/m.cksum"
"$Z" "$EX/unix-dir-checksum-verify.sh" verify "$work/m.cksum"
printf 'tampered\n' > "$work/tree/one.txt"
"$Z" "$EX/unix-dir-checksum-verify.sh" verify "$work/m.cksum" 2>/dev/null
echo "cksum-tamper=$?"

# 18. zos-ebcdic-shebang-scan.sh
mkdir -p "$work/shebang"
printf '#!/usr/bin/env zash\necho ok\n' > "$work/shebang/good.sh"
printf 'echo no-shebang\n' > "$work/shebang/bad.sh"
out=$("$Z" "$EX/zos-ebcdic-shebang-scan.sh" "$work/shebang" 2>/dev/null)
echo "shebang-rc=$?"
printf '%s\n' "$out" | sed "s|$work/shebang/||"

# 19. unix-retry-backoff.sh (succeeds immediately, fails after 2 attempts with 0s delay)
"$Z" "$EX/unix-retry-backoff.sh" 3 0 true
echo "retry-ok=$?"
"$Z" "$EX/unix-retry-backoff.sh" 2 0 false 2>/dev/null
echo "retry-fail=$?"

# 20. zos-sysinfo-dashboard.sh & zos-jobnames-pipeline-bench.sh
"$Z" "$EX/zos-sysinfo-dashboard.sh" | grep '^SYSNAME:' >/dev/null && echo "sysinfo=ok"
"$Z" "$EX/zos-jobnames-pipeline-bench.sh" 10 2>/dev/null | grep '^iterations=10 sum=55 regex_hits=10$'
