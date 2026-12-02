#!/bin/sh
# Self-contained CI runner for zash on both z/OS (CBT) and Linux.
#
# Always checks out into $HOME/tmp/ci/zash, pulls the latest commits from
# GitHub, builds and runs the test suite, posts a GitHub commit status via
# `gh`, and (when testing `main` and passing) installs zash to both
# /usr/local/bin and $HOME/.local/bin.
#
# Usage:
#   sh tests/tools/ci.sh [ref]      test one ref (default: main)
#   sh tests/tools/ci.sh --poll     test any unseen main or same-repo PR SHA
set -eu

REPO=${ZASH_CI_REPO:-skurtz97/zash}
REMOTE=${ZASH_CI_REMOTE:-git@github.com:${REPO}.git}
CI_ROOT="$HOME/tmp/ci"
CI_DIR="$CI_ROOT/zash"
SEEN="$CI_ROOT/zash-seen"
LOCK="$CI_ROOT/zash.lock"

case $(uname -s) in
OS/390)
    PLATFORM=zos
    CTX="CI / z/OS (CBT)"
    if [ -z "${SSL_CERT_FILE:-}" ] &&
        [ -r /usr/local/zopen/etc/pki/tls/certs/cacert.pem ]; then
        SSL_CERT_FILE=/usr/local/zopen/etc/pki/tls/certs/cacert.pem
        export SSL_CERT_FILE
    fi
    ;;
Linux)
    PLATFORM=linux
    CTX="CI / Linux (local)"
    ;;
*)
    PLATFORM=other
    CTX="CI / $(uname -s)"
    ;;
esac

mkdir -p "$CI_ROOT"
if ! mkdir "$LOCK" 2>/dev/null; then
    echo "ci.sh: another run holds $LOCK" >&2
    exit 0
fi
trap 'rmdir "$LOCK" 2>/dev/null || true' EXIT INT TERM

if [ ! -d "$CI_DIR/.git" ]; then
    git clone "$REMOTE" "$CI_DIR"
fi
cd "$CI_DIR"

post_status() {
    sha=$1
    state=$2
    desc=$3
    if command -v gh >/dev/null 2>&1; then
        gh api "repos/$REPO/statuses/$sha" \
            -f state="$state" \
            -f context="$CTX" \
            -f description="$desc" >/dev/null 2>&1 || true
    fi
}

install_both() {
    mkdir -p "$HOME/.local/bin"
    cp zash "$HOME/.local/bin/zash"
    echo "ci.sh: installed $HOME/.local/bin/zash"
    if [ -w /usr/local/bin ] || [ -w /usr/local/bin/zash ]; then
        cp zash /usr/local/bin/zash
        echo "ci.sh: installed /usr/local/bin/zash"
    else
        echo "ci.sh: skipped /usr/local/bin/zash (not writable)" >&2
    fi
}

sync_dev_repo() {
    dev="${ZASH_DEV_DIR:-$HOME/src/zash}"
    [ -d "$dev/.git" ] || return 0
    branch=$(git -C "$dev" symbolic-ref --short HEAD 2>/dev/null || true)
    if [ "$branch" != "main" ]; then
        echo "ci.sh: skipped $dev (on branch '${branch:-detached}', not main)"
        return 0
    fi
    if ! git -C "$dev" diff --quiet || ! git -C "$dev" diff --cached --quiet; then
        echo "ci.sh: skipped $dev (uncommitted tracked changes)"
        return 0
    fi
    if git -C "$dev" pull --ff-only origin main >/dev/null 2>&1; then
        echo "ci.sh: fast-forwarded $dev to $(git -C "$dev" rev-parse --short HEAD)"
    else
        echo "ci.sh: could not fast-forward $dev" >&2
    fi
}

run_sha() {
    sha=$1
    is_main=$2
    echo "ci.sh: [$PLATFORM] testing $sha (main=$is_main)"
    post_status "$sha" pending "Running $CTX"
    git checkout --detach --force "$sha" >/dev/null 2>&1
    git clean -fdx -e build >/dev/null 2>&1 || true

    ok=1
    if [ "$PLATFORM" = zos ]; then
        if ! make zos-check; then
            ok=0
        fi
    else
        if ! (make && make zos-lint && ZASH_TEST_SKIP='perf/startup' make check && make asan); then
            ok=0
        fi
    fi

    if [ "$ok" = 1 ]; then
        if [ "$is_main" = 1 ]; then
            install_both
            sync_dev_repo
        fi
        post_status "$sha" success "Passed on $PLATFORM"
        echo "ci.sh: PASS $sha"
        return 0
    else
        post_status "$sha" failure "Failed on $PLATFORM"
        echo "ci.sh: FAIL $sha" >&2
        return 1
    fi
}

if [ "${1:-}" = "--poll" ]; then
    touch "$SEEN"
    git fetch --prune origin '+refs/heads/main:refs/remotes/origin/main' \
        '+refs/pull/*/head:refs/remotes/origin/pr/*' >/dev/null 2>&1 || true
    rc=0
    main_sha=$(git rev-parse origin/main)
    if ! grep -qx "$main_sha" "$SEEN"; then
        if run_sha "$main_sha" 1; then
            echo "$main_sha" >>"$SEEN"
        else
            echo "$main_sha" >>"$SEEN"
            rc=1
        fi
    fi
    if command -v gh >/dev/null 2>&1; then
        owner=${REPO%%/*}
        prs=$(gh pr list --repo "$REPO" --state open \
            --json headRefOid,headRepositoryOwner \
            --jq ".[] | select(.headRepositoryOwner.login == \"$owner\") | .headRefOid" \
            2>/dev/null || true)
        for sha in $prs; do
            if ! grep -qx "$sha" "$SEEN"; then
                git fetch origin "$sha" >/dev/null 2>&1 || continue
                if ! run_sha "$sha" 0; then
                    rc=1
                fi
                echo "$sha" >>"$SEEN"
            fi
        done
    fi
    exit "$rc"
fi

ref=${1:-main}
git fetch --prune origin "$ref"
sha=$(git rev-parse FETCH_HEAD)
is_main=0
[ "$ref" = "main" ] && is_main=1
run_sha "$sha" "$is_main"
