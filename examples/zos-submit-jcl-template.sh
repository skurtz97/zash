#!/usr/bin/env zash
# zos-submit-jcl-template.sh: Render a JCL job from a template and submit it
# to JES via submit (or dry-run print to stdout with -n).
#
# Usage: zos-submit-jcl-template.sh [-n] JOBNAME ACCT PROGRAM
set -eu

dry_run=0
if [ $# -gt 0 ] && [ "$1" = "-n" ]; then
    dry_run=1
    shift
fi

if [ $# -ne 3 ]; then
    printf 'usage: %s [-n] JOBNAME ACCT PROGRAM\n' "$0" >&2
    exit 2
fi

jobname=$1
acct=$2
pgm=$3

render_jcl() {
    cat <<EOF
//${jobname} JOB (${acct}),'ZASH SUBMIT',
//             CLASS=A,MSGCLASS=H,NOTIFY=&SYSUID
//STEP1    EXEC PGM=${pgm}
//SYSPRINT DD SYSOUT=*
//SYSIN    DD DUMMY
EOF
}

if [ "$dry_run" -eq 1 ]; then
    render_jcl
else
    render_jcl | submit
fi
