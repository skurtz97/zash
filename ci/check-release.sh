#!/bin/sh
# Do the version numbers of a commit agree?
#
#   ci/check-release.sh [REV [TAG]]
#
# The version is in src/shell.h; the RPM spec, the Debian changelog and the
# zopen buildenv repeat it.  A tag must be `v` and that version.  Copr builds
# a tag as soon as it is pushed, so a wrong one is published at once.
set -eu
rev=${1:-HEAD}
tag=${2:-}
bad=0

at() {
    git show "$rev:$1"
}
same() { # WHAT GOT WANT
    [ "$2" = "$3" ] && return
    echo "check-release: $1 is '$2', not '$3'" >&2
    bad=1
}

version=$(at src/shell.h | sed -n 's/^#define ZASH_VERSION "\(.*\)"$/\1/p')
[ -n "$version" ] || { echo "check-release: no ZASH_VERSION" >&2; exit 1; }
spec=packaging/rpm/zash.spec
release=$(at $spec | sed -n 's/.*%global zash_release \([0-9]*\)}$/\1/p')

same "$spec version" "$(at $spec |
    sed -n 's/.*%global zash_version \([^}]*\)}$/\1/p')" "$version"
same "$spec newest %changelog entry" "$(at $spec |
    sed -n '/^%changelog/,$s/^\* .* - \([^ ]*\)$/\1/p' | sed -n 1p)" \
    "$version-$release"
same "packaging/deb/debian/changelog" "$(at packaging/deb/debian/changelog |
    sed -n '1s/^zash (\(.*\)-[^-]*).*/\1/p')" "$version"
same "buildenv ZOPEN_STABLE_TAG" "$(at buildenv |
    sed -n 's/^export ZOPEN_STABLE_TAG="\(.*\)"$/\1/p')" "v$version"
[ -z "$tag" ] || same "the tag" "$tag" "v$version"

[ "$bad" = 0 ] || exit 1
echo "check-release: $version-$release ok"
