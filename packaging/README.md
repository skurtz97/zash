# Packaging zash

`zash` ships as a single package containing `zash`, `zashcheck`, `zashfmt`,
and their four manual pages (`zash(1)`, `zashbuiltins(1)`, `zashcheck(1)`,
`zashfmt(1)`).

## RPM (Linux and z/OS)

Files live under [packaging/rpm/](rpm/):

- `zash.spec` -- single RPM spec supporting both Linux and z/OS (`%ifos os390`).
- `build.sh` -- builds a clean source tarball from git and runs `rpmbuild`
  into `build/rpm/` (removed by `lua build.lua clean`).

### Install layout

| Target | Prefix | Binaries | Manual pages |
| --- | --- | --- | --- |
| Linux (Fedora / RHEL / SUSE) | `/usr` | `/usr/bin/zash{,check,fmt}` | `/usr/share/man/man1/*.1.gz` |
| z/OS (zopencommunity DNF5/RPM) | `/opt/pkg` | `/opt/pkg/bin/zash{,check,fmt}` | `/opt/pkg/share/man/man1/*.1` (+ `cat1/*.1` when `groff` is installed) |

On Linux, the package registers `/usr/bin/zash` in `/etc/shells` on install
and removes it on full uninstall, and installs default startup files at
`/etc/zashrc`, `/etc/skel/.zashrc`, and `/etc/skel/.profile` (used when
`ENV` is unset; `ENV=''` disables `zashrc` files). Neither the RPM nor the
`.deb` nor zopen nor `lua build.lua install` replaces `/etc/profile`. On z/OS,
zopen, the relocatable RPM (`Prefix: /opt/pkg`), and `lua build.lua install`
install all three startup files under `$PREFIX/etc/` (`zashrc`,
`skel/.zashrc`, `skel/.profile`, tagged ISO8859-1); `zash` falls back to
`$PREFIX/etc/zashrc` when `/etc/zashrc` does not exist, and the RPM preserves
the USS file tags applied by `lua build.lua install`.

### Building locally

With `rpmbuild` installed (e.g. `sudo dnf install rpm-build clang lua ninja-build` on Fedora):

```sh
lua build.lua rpm                    # source + binary RPM under build/rpm/
sh packaging/rpm/build.sh --srpm       # source RPM only
sh packaging/rpm/build.sh --no-check   # skip %check
```

To build only the source tarball (`build/zash-<version>.tar.gz`):

```sh
lua build.lua dist
```

### Building in a clean Fedora container (without installing host `rpm-build`)

```sh
podman run --rm -v "$PWD:/src:Z" -w /src registry.fedoraproject.org/fedora:latest \
    sh -c 'dnf install -y rpm-build rpmlint clang lua ninja-build git-core && lua build.lua rpm'
```

Artifacts land in `build/rpm/RPMS/` and `build/rpm/SRPMS/`.

To install a locally built (unsigned) RPM on Fedora 45+ / RPM 6.0+:

```sh
sudo dnf install --nogpgcheck build/rpm/RPMS/*/zash-[0-9]*.rpm
# or:
sudo rpm -Uvh --nosignature build/rpm/RPMS/*/zash-[0-9]*.rpm
```

## Debian / Ubuntu (`.deb`)

Files live under [packaging/deb/](deb/) using a standard `debian/` source
package layout (`3.0 (quilt)`), sharing [zashrc](zashrc),
[skel.zashrc](skel.zashrc), and [skel.profile](skel.profile) with the RPM
package and `lua build.lua install`:

- `debian/` -- `control`, `rules`, `changelog`, `copyright`, `postinst`,
  `postrm`, `docs`, and `source/format`.
- `build.sh` -- creates `build/deb/zash_<version>.orig.tar.gz` from git and
  runs `dpkg-buildpackage` into `build/deb/` (removed by `lua build.lua clean`).

The package installs `/usr/bin/zash{,check,fmt}`, manual pages under
`/usr/share/man/man1/`, default startup files at `/etc/zashrc` and
`/etc/skel/.zashrc` (as Debian `conffiles`), the example `.profile` at
`/usr/share/doc/zash/examples/dot.profile` (because Debian's `bash` package
owns `/etc/skel/.profile`), and registers `/usr/bin/zash` in `/etc/shells` on
install (removed on remove/purge).

### Building locally

With `dpkg-buildpackage` and `debhelper` installed (e.g.
`sudo apt install debhelper dpkg-dev fakeroot clang lua5.4 ninja-build`):

```sh
lua build.lua deb                               # source + binary .deb under build/deb/
sh packaging/deb/build.sh --source     # source package only
sh packaging/deb/build.sh --no-check   # skip test suite
```

### Building in a clean Debian container (without installing host `dpkg-dev`)

```sh
podman run --rm -v "$PWD:/src:Z" -w /src docker.io/library/debian:trixie \
    sh -c 'apt-get update && apt-get install -y --no-install-recommends build-essential debhelper dpkg-dev fakeroot lintian clang lua5.4 ninja-build git && lua build.lua deb'
```

Artifacts land in `build/deb/`. Install locally with:

```sh
sudo apt install ./build/deb/zash_[0-9]*.deb
# or:
sudo dpkg -i build/deb/zash_[0-9]*.deb
```
