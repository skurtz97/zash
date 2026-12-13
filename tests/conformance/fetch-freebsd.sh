#!/bin/sh
# Fetch FreeBSD's sh regression suite (bin/sh/tests) at a pinned commit.
#
#   sh tests/conformance/fetch-freebsd.sh [dest]
#
# dest defaults to build/conformance/freebsd.  Only bin/sh/tests is
# checked out, from a blobless, single-commit fetch: about 2 MB.
#
# The commit is pinned so that freebsd.known stays true.  To move it,
# change FREEBSD_COMMIT, run the suite, and review what moved in or out
# of freebsd.known in the same change.
#
# z/OS: git is not needed there.  Fetch on Linux and copy the tests
# directory across (tests/conformance/README.md).

FREEBSD_REPO=${FREEBSD_REPO:-https://github.com/freebsd/freebsd-src.git}
FREEBSD_COMMIT=7b03bbd0b27938e9bcf26d779f9f83609f498180

dest=${1:-build/conformance/freebsd}
if [ -d "$dest/.git" ] &&
   [ "$(git -C "$dest" rev-parse HEAD 2>/dev/null)" = "$FREEBSD_COMMIT" ]; then
    echo "$dest is already at $FREEBSD_COMMIT"
    exit 0
fi
rm -rf "$dest"
mkdir -p "$dest" || exit 1
cd "$dest" || exit 1
git init -q &&
git remote add origin "$FREEBSD_REPO" &&
git sparse-checkout set --no-cone /bin/sh/tests/ &&
git fetch -q --depth 1 --filter=blob:none origin "$FREEBSD_COMMIT" &&
git checkout -q FETCH_HEAD || exit 1
n=$(find bin/sh/tests -type f -name '*.[0-9]*' | grep -cE '\.[0-9]+$')
echo "fetched $n tests at $FREEBSD_COMMIT into $dest/bin/sh/tests"
