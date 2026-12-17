#!/bin/sh
# Start the z/OS runner: register it the first time (RUNNER_URL and a
# registration token in RUNNER_TOKEN), then run it.  The registration
# lives in the state volume, so later starts need no token.
set -eu

dir=/home/runner/state
if [ ! -x "$dir/run.sh" ]; then
    cp -a /opt/actions-runner/. "$dir/"
fi
cd "$dir"

if [ ! -f .runner ]; then
    : "${RUNNER_URL:?set RUNNER_URL, e.g. https://github.com/OWNER/zash}"
    : "${RUNNER_TOKEN:?set RUNNER_TOKEN to a registration token}"
    ./config.sh --unattended --replace \
        --url "$RUNNER_URL" --token "$RUNNER_TOKEN" \
        --name "${RUNNER_NAME:-zash-zos}" --labels zos --work work
fi
unset RUNNER_TOKEN

# The ssh config, key and known_hosts come from a mount: fail now, not at
# the first job, when it is missing.
if [ ! -r "$HOME/.ssh/config" ]; then
    echo "entrypoint: mount the ssh directory at $HOME/.ssh (ci/zos/README.md)" >&2
    exit 1
fi
exec ./run.sh
