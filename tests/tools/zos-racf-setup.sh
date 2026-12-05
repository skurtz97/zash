#!/bin/sh
# One-time RACF setup for the z/OS security tests (tests/zos/racf-*.sh).
#
#   sh tests/tools/zos-racf-setup.sh setup      define the test identity
#   sh tests/tools/zos-racf-setup.sh teardown   remove it again
#   sh tests/tools/zos-racf-setup.sh status     show what is defined
#
# A user with SPECIAL, OPERATIONS or a UNIXPRIV superuser grant never sees
# z/OS refuse anything, and RACF gives every user ALTER to the data sets
# under their own high-level qualifier.  The tests therefore run the shell
# as a second, unprivileged user and look at what it is refused:
#
#   ZASHGRP   group, OMVS GID from BPX.NEXT.USER
#   ZASHTST   user in ZASHGRP: no SPECIAL, OPERATIONS or AUDITOR, no
#             password (a protected user: it cannot log on), OMVS UID from
#             BPX.NEXT.USER, home /tmp, program /bin/sh
#   BPX.SRV.ZASHTST   SURROGAT profile, UACC(NONE), READ for the user
#             running the tests, so that `su -s ZASHTST` works without a
#             password
#
# The tests define their own data set profiles under the runner's
# high-level qualifier and delete them with the data sets.  Run this as a
# user with SPECIAL.  ZASH_RACF_RUNNER names the user to permit (default:
# the caller).
set -u
mode=${1:-status}
user=ZASHTST
group=ZASHGRP
runner=${ZASH_RACF_RUNNER:-$(id -un | tr '[:lower:]' '[:upper:]')}

# tsocmd echoes the command before its output.
racf() {
    tsocmd "$*" 2>&1
}

case $mode in
setup)
    racf "ADDGROUP $group SUPGROUP(SYS1) OWNER($runner)" \
        "DATA('ZASH SECURITY TESTS') OMVS(AUTOGID)"
    racf "ADDUSER $user DFLTGRP($group) OWNER($runner) NAME('ZASH SEC TEST')" \
        "NOPASSWORD DATA('ZASH SECURITY TESTS: UNPRIVILEGED')" \
        "OMVS(AUTOUID HOME('/tmp') PROGRAM('/bin/sh'))"
    racf "RDEFINE SURROGAT BPX.SRV.$user UACC(NONE) OWNER($runner)" \
        "DATA('ZASH SECURITY TESTS')"
    racf "PERMIT BPX.SRV.$user CLASS(SURROGAT) ID($runner) ACCESS(READ)"
    racf "SETROPTS RACLIST(SURROGAT) REFRESH"
    echo "+ su -s $user -c id"
    su -s "$user" -c id
    ;;
teardown)
    racf "RDELETE SURROGAT BPX.SRV.$user"
    racf "SETROPTS RACLIST(SURROGAT) REFRESH"
    racf "DELUSER $user"
    racf "DELGROUP $group"
    ;;
status)
    racf "LISTUSER $user OMVS NORACF"
    racf "LISTGRP $group OMVS NORACF"
    racf "RLIST SURROGAT BPX.SRV.$user AUTHUSER"
    ;;
*)
    echo "usage: zos-racf-setup.sh setup|teardown|status" >&2
    exit 2
    ;;
esac
