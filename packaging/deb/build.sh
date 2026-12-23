#!/bin/sh
# Build source and binary Debian (.deb) packages for zash from git HEAD.
#
#   packaging/deb/build.sh [--source] [--no-check] [REV]
#
# Writes the build tree and artifacts under build/deb/ (cleaned by `lua build.lua clean`).
# Installs under /usr, registers /usr/bin/zash in /etc/shells, and ships
# default /etc/zashrc and /etc/skel/.zashrc as conffiles.
set -eu

source_only=0
nocheck=0
rev=HEAD

for arg in "$@"; do
    case $arg in
    --source) source_only=1 ;;
    --no-check) nocheck=1 ;;
    -h | --help)
        echo "usage: $0 [--source] [--no-check] [REV]"
        exit 0
        ;;
    -*)
        echo "build.sh: unknown option: $arg" >&2
        exit 2
        ;;
    *) rev=$arg ;;
    esac
done

if ! command -v dpkg-buildpackage >/dev/null 2>&1; then
    echo "build.sh: dpkg-buildpackage not found (install dpkg-dev debhelper clang on Debian/Ubuntu, or use a Debian/Ubuntu container)" >&2
    exit 1
fi

top=$(git rev-parse --show-toplevel)
cd "$top"

ver=$(sed -n 's/^#define ZASH_VERSION "\(.*\)"$/\1/p' src/shell.h)
if [ -z "$ver" ]; then
    echo "build.sh: could not read ZASH_VERSION from src/shell.h" >&2
    exit 1
fi

topdir="$top/build/deb"
rm -rf "$topdir"
mkdir -p "$topdir"

orig="$topdir/zash_${ver}.orig.tar.gz"
git archive --format=tar.gz --prefix="zash-${ver}/" -o "$orig" "$rev"
tar -xzf "$orig" -C "$topdir"
cp -R packaging/deb/debian "$topdir/zash-${ver}/debian"
chmod 0755 "$topdir/zash-${ver}/debian/rules" \
    "$topdir/zash-${ver}/debian/postinst" \
    "$topdir/zash-${ver}/debian/postrm"

cd "$topdir/zash-${ver}"
if [ "$nocheck" -eq 1 ]; then
    DEB_BUILD_OPTIONS="${DEB_BUILD_OPTIONS:+$DEB_BUILD_OPTIONS }nocheck"
    export DEB_BUILD_OPTIONS
fi

if [ "$source_only" -eq 1 ]; then
    dpkg-buildpackage -S -us -uc
else
    dpkg-buildpackage -us -uc
fi
