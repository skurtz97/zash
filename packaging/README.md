# Packaging zash

`zash` ships as a single package containing `zash`, `zashcheck`, `zashfmt`,
and their four manual pages (`zash(1)`, `zashbuiltins(1)`, `zashcheck(1)`,
`zashfmt(1)`).

## RPM (Linux and z/OS)

Files live under [packaging/rpm/](rpm/):

- `zash.spec` -- single RPM spec supporting both Linux and z/OS (`%ifos os390`).
- `build.sh` -- builds a clean source tarball from git and runs `rpmbuild`
  into `build/rpm/` (removed by `make clean`).

### Install layout

| Target | Prefix | Binaries | Manual pages |
| --- | --- | --- | --- |
| Linux (Fedora / RHEL / SUSE) | `/usr` | `/usr/bin/zash{,check,fmt}` | `/usr/share/man/man1/*.1.gz` |
| z/OS (zopencommunity DNF5/RPM) | `/opt/pkg` | `/opt/pkg/bin/zash{,check,fmt}` | `/opt/pkg/share/man/man1/*.1` (+ `cat1/*.1` when `groff` is installed) |

On Linux, the package registers `/usr/bin/zash` in `/etc/shells` on install
and removes it on full uninstall, and installs default interactive startup
files at `/etc/zashrc` and `/etc/skel/.zashrc` (used when `ENV` is unset;
`ENV=''` disables both). On z/OS, the package is relocatable
(`Prefix: /opt/pkg`) and preserves the USS file tags applied by `make install`.

### Building locally

With `rpmbuild` installed (e.g. `sudo dnf install rpm-build clang make` on Fedora):

```sh
make rpm                    # source + binary RPM under build/rpm/
sh packaging/rpm/build.sh --srpm       # source RPM only
sh packaging/rpm/build.sh --no-check   # skip %check
```

To build only the source tarball (`build/zash-<version>.tar.gz`):

```sh
make dist
```

### Building in a clean Fedora container (without installing host `rpm-build`)

```sh
podman run --rm -v "$PWD:/src:Z" -w /src registry.fedoraproject.org/fedora:latest \
    sh -c 'dnf install -y rpm-build rpmlint clang make git-core && make rpm'
```

Artifacts land in `build/rpm/RPMS/` and `build/rpm/SRPMS/`.

To install a locally built (unsigned) RPM on Fedora 45+ / RPM 6.0+:

```sh
sudo dnf install --nogpgcheck build/rpm/RPMS/*/zash-[0-9]*.rpm
# or:
sudo rpm -Uvh --nosignature build/rpm/RPMS/*/zash-[0-9]*.rpm
```
