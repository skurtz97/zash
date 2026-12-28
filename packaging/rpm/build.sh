#!/bin/sh
# Build source and binary RPM packages for zash from the current git HEAD.
#
#   packaging/rpm/build.sh [--srpm] [--no-check] [--sign] [REV]
#
# Writes the rpmbuild tree under build/rpm/ (cleaned by `./build.sh clean`).
# On Linux, installs under /usr; on z/OS (OS/390), installs under /opt/pkg
# (the zopencommunity DNF5/RPM standard prefix).
set -eu

mode=-ba
nocheck=0
sign=0
rev=HEAD

for arg in "$@"; do
    case $arg in
    --srpm) mode=-bs ;;
    --no-check) nocheck=1 ;;
    --sign) sign=1 ;;
    -h | --help)
        echo "usage: $0 [--srpm] [--no-check] [--sign] [REV]"
        exit 0
        ;;
    -*)
        echo "build.sh: unknown option: $arg" >&2
        exit 2
        ;;
    *) rev=$arg ;;
    esac
done

if ! command -v rpmbuild >/dev/null 2>&1; then
    echo "build.sh: rpmbuild not found (install rpm-build on Fedora/RHEL, or use a Fedora container)" >&2
    exit 1
fi

top=$(git rev-parse --show-toplevel)
cd "$top"

ver=$(sed -n 's/^#define ZASH_VERSION "\(.*\)"$/\1/p' src/shell.h)
if [ -z "$ver" ]; then
    echo "build.sh: could not read ZASH_VERSION from src/shell.h" >&2
    exit 1
fi

topdir="$top/build/rpm"
mkdir -p "$topdir/BUILD" "$topdir/BUILDROOT" "$topdir/RPMS" "$topdir/SOURCES" \
    "$topdir/SPECS" "$topdir/SRPMS"

tarball="$topdir/SOURCES/zash-$ver.tar.gz"
# -o, not >: on z/OS a redirection tags the file as text and converts what
# Git writes, and the tarball is no longer a gzip file.
git archive --format=tar.gz --prefix="zash-$ver/" -o "$tarball" "$rev"
cp packaging/rpm/zash.spec "$topdir/SPECS/zash.spec"

set -- "$mode" \
    --define "_topdir $topdir" \
    --define "zash_version $ver"
if [ "$nocheck" -eq 1 ]; then
    set -- "$@" --nocheck
fi

rpmbuild "$@" "$topdir/SPECS/zash.spec"

if [ "$sign" -eq 1 ]; then
    if ! command -v rpmsign >/dev/null 2>&1; then
        echo "build.sh: rpmsign not found (install rpm-sign on Fedora/RHEL)" >&2
        exit 1
    fi
    set --
    for pkg in "$topdir"/SRPMS/zash-"$ver"-*.src.rpm \
        "$topdir"/RPMS/*/zash-"$ver"-*.rpm; do
        [ -f "$pkg" ] && set -- "$@" "$pkg"
    done
    if [ "$#" -eq 0 ]; then
        echo "build.sh: no built RPMs found to sign" >&2
        exit 1
    fi
    rpmsign --addsign "$@"
    key="$top/packaging/rpm/RPM-GPG-KEY-zash"
    if [ -f "$key" ]; then
        verify_db="$topdir/.verify-rpmdb"
        rm -rf "$verify_db"
        mkdir -p "$verify_db"
        rpm --dbpath "$verify_db" --import "$key"
        rpm --dbpath "$verify_db" -Kv "$@"
        rm -rf "$verify_db"
    fi
fi
