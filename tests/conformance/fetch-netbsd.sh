#!/bin/sh
# Fetch NetBSD's sh regression suite (src/tests/bin/sh) at a pinned commit.
#
#   sh tests/conformance/fetch-netbsd.sh [dest]
#
# dest defaults to build/conformance/netbsd.  Only tests/bin/sh is checked
# out, from a blobless, single-commit fetch of the GitHub mirror of
# NetBSD's src: well under 1 MB.
#
# The commit is pinned so that netbsd.known stays true.  To move it,
# change NETBSD_COMMIT, run the suite, and review what moved in or out of
# netbsd.known in the same change.
#
# z/OS: with zopen's git it fetches there too, and tags the tests
# ISO8859-1.  Without git, fetch on Linux and copy the tests directory
# across (tests/conformance/README.md).

NETBSD_REPO=${NETBSD_REPO:-https://github.com/NetBSD/src.git}
NETBSD_COMMIT=0c565d8cfcee695697334e5e6c73565cecc09d34

dest=${1:-build/conformance/netbsd}
if [ -d "$dest/.git" ] &&
   [ "$(git -C "$dest" rev-parse HEAD 2>/dev/null)" = "$NETBSD_COMMIT" ]; then
    echo "$dest is already at $NETBSD_COMMIT"
    exit 0
fi
rm -rf "$dest"
mkdir -p "$dest" || exit 1
cd "$dest" || exit 1
git init -q &&
git remote add origin "$NETBSD_REPO" &&
git sparse-checkout set --no-cone /tests/bin/sh/ &&
git fetch -q --depth 1 --filter=blob:none origin "$NETBSD_COMMIT" &&
git checkout -q FETCH_HEAD || exit 1
# z/OS: zopen's git tags what it checks out UTF-8; the shell and the
# runner treat text as ours is tagged (STANDARDS.md 5.2).
if uname -s | grep OS/390 >/dev/null; then
    chtag -R -tc ISO8859-1 tests/bin/sh || exit 1
fi
n=$(find tests/bin/sh -name 't_*.sh' | wc -l | tr -d ' ')
echo "fetched $n test programs at $NETBSD_COMMIT into $dest/tests/bin/sh"
