# Copr runs this, as root in a throwaway Fedora chroot, to make the source
# RPM of a release: `make -f .copr/Makefile srpm outdir=DIR`.  A webhook asks
# for it when a tag is pushed; see packaging/README.md, "Building in Copr".
.POSIX:

srpm:
	dnf -y install git-core rpm-build
	sh packaging/rpm/build.sh --srpm
	cp build/rpm/SRPMS/zash-*.src.rpm "$(outdir)"
