# Packaging zash

`zash` ships as a single package containing `zash`, `zashcheck`, `zashfmt`,
and their four manual pages (`zash(1)`, `zashbuiltins(1)`, `zashcheck(1)`,
`zashfmt(1)`).

To install zash rather than package it, see
[Installing](../README.md#installing): Copr for the most recent builds, GitHub
releases for verified versions and for z/OS.

## RPM (Linux and z/OS)

Files live under [packaging/rpm/](rpm/):

- `zash.spec` -- single RPM spec supporting both Linux and z/OS (`%{_target_os}` is `os390`).
- `build.sh` -- builds a clean source tarball from git and runs `rpmbuild`
  into `build/rpm/` (removed by `./build.sh clean`). Pass `--sign` to sign
  the built RPMs with `rpmsign`.
- `RPM-GPG-KEY-zash` -- public OpenPGP key used to sign release RPMs.

### Install layout

| Target | Prefix | Binaries | Manual pages |
| --- | --- | --- | --- |
| Linux (Fedora / RHEL / SUSE) | `/usr` | `/usr/bin/zash{,check,fmt}` | `/usr/share/man/man1/*.1.gz` |
| z/OS (zopencommunity DNF5/RPM) | `/opt/pkg` | `/opt/pkg/bin/zash{,check,fmt}` | `/opt/pkg/share/man/man1/*.1` (+ `cat1/*.1` when `groff` is installed) |

On Linux, the package registers `/usr/bin/zash` in `/etc/shells` on install
and removes it on full uninstall, and installs default startup files at
`/etc/zashrc`, `/etc/skel/.zashrc`, and `/etc/skel/.profile` (used when
`ENV` is unset; `ENV=''` disables `zashrc` files). Neither the RPM nor the
`.deb` nor zopen nor `./build.sh install` replaces `/etc/profile`. On z/OS,
zopen, the relocatable RPM (`Prefix: /opt/pkg`), and `./build.sh install`
install all three startup files under `$PREFIX/etc/` (`zashrc`,
`skel/.zashrc`, `skel/.profile`, tagged ISO8859-1); `zash` falls back to
`$PREFIX/etc/zashrc` when `/etc/zashrc` does not exist, and the RPM preserves
the USS file tags applied by `./build.sh install`.

### Building locally

With `rpmbuild` installed (e.g. `sudo dnf install rpm-build clang ninja-build` on Fedora):

```sh
./build.sh rpm                         # source + binary RPM under build/rpm/
sh packaging/rpm/build.sh --sign       # build, sign with rpmsign, and verify
sh packaging/rpm/build.sh --srpm       # source RPM only
sh packaging/rpm/build.sh --no-check   # skip %check
```

To configure signing on Fedora / RPM 6.0+ (`sudo dnf install rpm-sign`), set
`%_gpg_name` in `~/.config/rpm/macros`:

```text
%_gpg_name seankurtz75@gmail.com
```

To build only the source tarball (`build/zash-<version>.tar.gz`):

```sh
./build.sh dist
```

### Building in a clean Fedora container (without installing host `rpm-build`)

```sh
podman run --rm -v "$PWD:/src:Z" -w /src registry.fedoraproject.org/fedora:latest \
    sh -c 'dnf install -y rpm-build rpmlint clang ninja-build git-core && ./build.sh rpm'
```

Artifacts land in `build/rpm/RPMS/` and `build/rpm/SRPMS/`.

To install a signed release RPM on Fedora (no `--nogpgcheck` needed once the
public key is imported):

```sh
sudo rpm --import packaging/rpm/RPM-GPG-KEY-zash   # one-time
sudo dnf install ./zash-[0-9]*.rpm
```

To install a locally built unsigned RPM:

```sh
sudo dnf install --nogpgcheck build/rpm/RPMS/*/zash-[0-9]*.rpm
# or:
sudo rpm -Uvh --nosignature build/rpm/RPMS/*/zash-[0-9]*.rpm
```

### Building in Copr

[skurtz97/zash](https://copr.fedorainfracloud.org/coprs/skurtz97/zash/) builds
every tag pushed to GitHub. A webhook tells Copr of the tag, and Copr clones it
and runs `.copr/Makefile` to make the source RPM. Before tagging, check that
the version in `src/shell.h` and the `%changelog` are right, and that
`zash_release` in the spec is back to 1 for a new version: `dnf` offers an
upgrade only if version and release together are higher than before.

Copr does not wait for the proofs that `release.yml` runs on the tag, so let
them pass on the `release/X` pull request first.

To build by hand, with an API token from
<https://copr.fedorainfracloud.org/api/> in `~/.config/copr`:

```sh
sh packaging/rpm/build.sh --srpm
copr-cli build skurtz97/zash build/rpm/SRPMS/zash-<version>-<release>.src.rpm
```

Copr signs what it builds with the project's own key, not `RPM-GPG-KEY-zash`.

The webhook is in the GitHub repository's Settings > Webhooks: content type
`application/json`, only the "Branch or tag creation" event (Copr ignores new
branches). Its URL is on the Copr project's Settings > Integrations page, with
`zash/` added at the end, because the tags are `vX.Y.Z` and do not name the
package. The URL holds a secret: do not commit it.

## Debian / Ubuntu (`.deb`)

Files live under [packaging/deb/](deb/) using a standard `debian/` source
package layout (`3.0 (quilt)`), sharing [zashrc](zashrc),
[skel.zashrc](skel.zashrc), and [skel.profile](skel.profile) with the RPM
package and `./build.sh install`:

- `debian/` -- `control`, `rules`, `changelog`, `copyright`, `postinst`,
  `postrm`, `docs`, and `source/format`.
- `build.sh` -- creates `build/deb/zash_<version>.orig.tar.gz` from git and
  runs `dpkg-buildpackage` into `build/deb/` (removed by `./build.sh clean`).

The package installs `/usr/bin/zash{,check,fmt}`, manual pages under
`/usr/share/man/man1/`, default startup files at `/etc/zashrc` and
`/etc/skel/.zashrc` (as Debian `conffiles`), the example `.profile` at
`/usr/share/doc/zash/examples/dot.profile` (because Debian's `bash` package
owns `/etc/skel/.profile`), and registers `/usr/bin/zash` in `/etc/shells` on
install (removed on remove/purge).

### Building locally

With `dpkg-buildpackage` and `debhelper` installed (e.g.
`sudo apt install debhelper dpkg-dev fakeroot clang ninja-build`):

```sh
./build.sh deb                               # source + binary .deb under build/deb/
sh packaging/deb/build.sh --source     # source package only
sh packaging/deb/build.sh --no-check   # skip test suite
```

### Building in a clean Debian container (without installing host `dpkg-dev`)

```sh
podman run --rm -v "$PWD:/src:Z" -w /src docker.io/library/debian:trixie \
    sh -c 'apt-get update && apt-get install -y --no-install-recommends build-essential debhelper dpkg-dev fakeroot lintian clang ninja-build git && ./build.sh deb'
```

Artifacts land in `build/deb/`. Install locally with:

```sh
sudo apt install ./build/deb/zash_[0-9]*.deb
# or:
sudo dpkg -i build/deb/zash_[0-9]*.deb
```
