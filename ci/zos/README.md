# z/OS CI

Every push to `main` that changes more than documentation (`*.md`,
`docs/`, `man/`) is built and tested natively on z/OS by
`.github/workflows/zos.yml`. GitHub's runner does not run on z/OS, so
the job runs on a self-hosted runner on Linux. That runner drives the
z/OS host over ssh with `ci/zos/run.sh`, the same steps a person takes
by hand:

1. Send the commit as a git bundle and check its MD5 on both ends.
2. Tag the bundle binary.
3. Build with the system's `make` and Open XL.
4. Run `make check`, and `make conform` when the workflow is started by
   hand, as it is before a release.

The counts go to the run's summary page. The whole run uses one ssh
connection, so it authenticates once.

`run.sh` also works from a terminal:

    ZOS_HOST=cbt ci/zos/run.sh            # build and test HEAD
    ZOS_HOST=cbt ci/zos/run.sh clean      # end what a stopped run left

## Why ssh, and why only `main`

A self-hosted runner runs whatever the workflow tells it to. If it ran
pull requests, a fork's code would run on the z/OS system. The job
therefore runs on pushes to `main` (and by hand); pull requests get the
Linux CI in `ci.yml`.

On z/OS the job logs in as `ZASHCI`, an account set up only for CI:

- **No password.** It logs in with an ssh key only.
- **No SPECIAL or OPERATIONS authority.**
- **Its own data sets.** The tests create `ZASHCI.ZASHTEST.*`.
- **`su -s` to `ZASHTST`.** The RACF tests need to run as an
  unprivileged user, as they do from a developer's account.

## Setting it up

### 1. On z/OS, as a RACF administrator

1. Edit `ci/zos/zashci.jcl` to suit the system: the owner, the group,
   and the user catalog the alias points at. Then submit it. It defines
   `ZASHCI`, lets it `su -s` to `ZASHTST`, protects `ZASHCI.**`, and
   defines the catalog alias.

2. Give `ZASHCI` its home: a zFS of its own, the ssh key, and the
   environment its sessions start with.

   Where `/u` is automounted with `allocuser`, as on cbt, the automounter
   allocates and mounts `ZASHCI.OMVS.ZFS` at `/u/zashci` the first time
   `ZASHCI` itself uses the directory. A lookup by anyone else finds
   nothing. `ZASHCI` cannot log in without a key that would live there,
   so set the home up through `su -s`. The job defines
   `BPX.SRV.ZASHCI` for that. Owning the profile grants nothing, so
   permit the person who looks after the account:

       PERMIT BPX.SRV.ZASHCI CLASS(SURROGAT) ID(ADMIN) ACCESS(READ)
       SETROPTS RACLIST(SURROGAT) REFRESH

   Without an automounted `/u`, a superuser makes `/u/zashci` and gives
   it to `ZASHCI` instead.

   sshd needs `PermitUserEnvironment yes` to read `~/.ssh/environment`.
   Take the PATH and the `_BPXK_*`, `_CEE_RUNOPTS` and `_EDC_*` settings
   from a developer's `~/.ssh/environment`. They must include git,
   md5sum and Open XL. The developer copies the file somewhere `ZASHCI`
   can read it, then:

       su -s ZASHCI -c 'umask 077
           mkdir -p /u/zashci/.ssh /u/zashci/tmp
           cp /path/to/environment /u/zashci/.ssh/environment
           chtag -tc IBM-1047 /u/zashci/.ssh/environment
           cp /path/to/ci-key.pub /u/zashci/.ssh/authorized_keys
           chmod 755 /u/zashci/tmp'

   The work directory, `~/tmp/zash-ci`, holds a checkout and a build,
   about 50 MB. The automounted zFS starts small and grows when zFS's
   `aggrgrow` is on. The work directory must not be under `/tmp`, which
   on z/OS is memory.

### 2. A key and an ssh directory for the runner

    ssh-keygen -t ed25519 -N '' -C zash-zos-ci -f ci-key
    ssh-keyscan -p 2022 ZOS_ADDRESS >known_hosts

The runner's `~/.ssh` holds three files, each mode 600:

- `config`
- `id`, the private half of `ci-key` (`ci-key.pub` goes to z/OS)
- `known_hosts`

`config`:

    Host zos-ci
        HostName ZOS_ADDRESS
        Port 2022
        User ZASHCI
        IdentityFile ~/.ssh/id
        IdentitiesOnly yes
        StrictHostKeyChecking yes

Check the host key in `known_hosts` against the one z/OS reports
(`ssh-keygen -l -f /etc/ssh/ssh_host_ed25519_key.pub` there) before
trusting it. Then make sure `ssh -F config zos-ci true` works from a
shell.

### 3. The runner, in a container or VM

The runner needs only Linux x64, git, ssh and coreutils. Everything is
built and tested on z/OS.

1. Take the version and the linux-x64 SHA-256 from
   [the runner's releases](https://github.com/actions/runner/releases),
   and build the image:

       podman build -f ci/zos/runner/Containerfile \
           --build-arg RUNNER_VERSION=2.339.1 \
           --build-arg RUNNER_SHA256=54f810059f43463d2caf9d57fec2fc04fab8f57fd207c6d77be57ff7f07ba11f \
           -t zash-zos-runner ci/zos/runner

2. Get a registration token from the repository's Settings > Actions >
   Runners > New self-hosted runner. It is good for an hour and is
   needed only the first time: the registration is kept in the
   `zash-zos-runner` volume.

3. Start the runner. `keep-id` makes the mounted ssh files belong to the
   container's runner user, as ssh requires.

       podman run -d --name zash-zos-runner --restart=always \
           --userns=keep-id:uid=1001,gid=1001 \
           -v zash-zos-runner:/home/runner/state \
           -v /path/to/runner-ssh:/home/runner/.ssh:ro,z \
           -e RUNNER_URL=https://github.com/OWNER/zash \
           -e RUNNER_TOKEN=TOKEN \
           zash-zos-runner

   The runner registers with the labels `self-hosted`, `linux` and
   `zos`.

4. Set the repository variable `ZOS_RUNNER` to `true` (Settings >
   Secrets and variables > Actions > Variables). Until then the z/OS
   job is skipped, rather than waiting a day for a runner that is not
   there.

On a VM, without a container, follow GitHub's instructions for a
self-hosted runner, add the label `zos`, and put the ssh directory in
the runner user's `~/.ssh`.

## When something goes wrong

- **A stage runs over `ZOS_TIMEOUT` minutes (40 in the workflow).**
  `run.sh` ends the processes the stage left on z/OS.
- **The run is cancelled.** The workflow's last step does the same.

Because `ZASHCI` runs nothing but CI, the cleanup ends every process it
owns, except sshd and its own session. Processes still alive after
`kill -9` get z/OS's `kill -K`: a process waiting in MVS allocation
needs it.

The checkout in `~/tmp/zash-ci/src` is kept between runs, so the
FreeBSD suite is fetched only when its pinned commit moves. `git clean`
leaves `build/conformance` alone and removes everything else, so each
build starts clean.
