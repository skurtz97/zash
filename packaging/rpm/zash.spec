# RPM spec for zash (Linux and z/OS).
#
# Ships zash, zashcheck, zashfmt, and their manual pages as one package.
# On Linux, installs under /usr and registers /usr/bin/zash in /etc/shells.
# On z/OS (os390), installs under /opt/pkg (the zopencommunity DNF5/RPM
# standard prefix) and preserves USS file tags set by `./build.sh install`.

%{!?zash_version:%global zash_version 0.8.8}
%{!?zash_release:%global zash_release 1}

# Not %%ifos: Copr reads specs with norpm, which does not know it.
%if "%{_target_os}" == "os390"
%global is_zos 1
%global _prefix /opt/pkg
%global _bindir %{_prefix}/bin
%global _mandir %{_prefix}/share/man
%global debug_package %{nil}
%else
%global is_zos 0
%global toolchain clang
# src/unity.c is the whole shell, so LTO has nothing to add, and clang's needs
# a linker plugin that Amazon Linux does not install with it.
%global _lto_cflags %{nil}
%endif

Name:           zash
Version:        %{zash_version}
Release:        %{zash_release}%{?dist}
Summary:        Fast POSIX and Korn shell for Linux and z/OS

License:        MIT
URL:            https://github.com/skurtz97/zash
Source0:        %{name}-%{version}.tar.gz

%if %{is_zos}
Prefix:         %{_prefix}
%else
BuildRequires:  clang
%if 0%{?suse_version}
BuildRequires:  ninja
%else
BuildRequires:  ninja-build
%endif
Requires(post):   grep
Requires(postun): sed
%endif

%description
zash is a small, fast POSIX.1-2024 and Korn shell written in C23 for Linux
and IBM z/OS. It includes the zashcheck portability/lint checker, the
zashfmt formatter, and manual pages for all tools.

%prep
%autosetup -n %{name}-%{version}

%build
%if %{is_zos}
./build.sh
%else
# STANDARDS.md 1.2: -O3, never -O2, and warnings are fatal.  Both follow
# %{optflags}, the later flag winning, so its hardening flags stay on.
# TARGET is empty: the CPU is the distribution's choice, in %{optflags}.
# RHEL 8 has no flags for clang: its hardening is in GCC spec files, which
# clang rejects, so ask for what they do (position-independent code) by name.
cflags=$(echo '%{optflags}' | sed -e 's/-specs=[^ ]*hardened-cc1/-fPIE/' -e 's/-specs=[^ ]*//g')
ldflags=$(echo '%{?__global_ldflags}' | sed -e 's/-specs=[^ ]*hardened-ld/-pie/' -e 's/-specs=[^ ]*//g')
./build.sh V=1 JOBS=%{_smp_build_ncpus} TARGET= CFLAGS="-std=c23 -Wall -Wextra -Wshadow -Wstrict-prototypes -Wmissing-prototypes -Wconversion -Wno-sign-conversion -Wpedantic $cflags -O3 -Werror" LDFLAGS="$ldflags" zash zashcheck zashfmt
%endif

%install
%if %{is_zos}
./build.sh install DESTDIR=%{buildroot} PREFIX=%{_prefix} LIBDIR=%{_prefix}/lib INCLUDEDIR=%{_prefix}/include
chmod 0644 %{buildroot}%{_prefix}/etc/zashrc %{buildroot}%{_prefix}/etc/skel/.zashrc %{buildroot}%{_prefix}/etc/skel/.profile
chmod 0644 %{buildroot}%{_prefix}/include/zash/builtin.h
%else
./build.sh install DESTDIR=%{buildroot} PREFIX=%{_prefix} LIBDIR=%{_libdir} INCLUDEDIR=%{_includedir} SYSCONFDIR=%{_sysconfdir}
chmod 0644 %{buildroot}%{_sysconfdir}/zashrc %{buildroot}%{_sysconfdir}/skel/.zashrc %{buildroot}%{_sysconfdir}/skel/.profile
chmod 0644 %{buildroot}%{_includedir}/zash/builtin.h
%endif
chmod 0755 %{buildroot}%{_bindir}/zash %{buildroot}%{_bindir}/zashcheck %{buildroot}%{_bindir}/zashfmt
chmod 0644 %{buildroot}%{_mandir}/man1/zash.1 %{buildroot}%{_mandir}/man1/zashbuiltins.1 %{buildroot}%{_mandir}/man1/zashcheck.1 %{buildroot}%{_mandir}/man1/zashfmt.1
%if %{is_zos}
: > zos-man.files
for p in zash zashbuiltins zashcheck zashfmt; do
    echo "%{_mandir}/man1/$p.1" >> zos-man.files
    if [ -f "%{buildroot}%{_mandir}/cat1/$p.1" ]; then
        echo "%{_mandir}/cat1/$p.1" >> zos-man.files
    fi
done
%endif

%check
%if %{is_zos}
./build.sh check
%else
# mock exports PROMPT_COMMAND, which zash honours and the tests do not expect.
unset PROMPT_COMMAND
%if 0%{?rhel} == 8
# It counts forks, and glibc 2.28 cannot spawn in another directory without one.
ZASH_TEST_SKIP='perf/startup proc/spawn-subshell' ./build.sh check
%else
ZASH_TEST_SKIP='perf/startup' ./build.sh check
%endif
%endif

%if !%{is_zos}
%post
if [ "$1" -eq 1 ] && [ -f /etc/shells ]; then
    grep -qxF '%{_bindir}/zash' /etc/shells || echo '%{_bindir}/zash' >> /etc/shells
fi

%postun
if [ "$1" -eq 0 ] && [ -f /etc/shells ]; then
    sed -i '\!^%{_bindir}/zash$!d' /etc/shells
fi
%endif

%if %{is_zos}
%files -f zos-man.files
%config(noreplace) %{_prefix}/etc/zashrc
%config(noreplace) %{_prefix}/etc/skel/.zashrc
%config(noreplace) %{_prefix}/etc/skel/.profile
%{_prefix}/lib/zash/prctl.so
%{_prefix}/include/zash/builtin.h
%else
%files
%config(noreplace) %{_sysconfdir}/zashrc
%config(noreplace) %{_sysconfdir}/skel/.zashrc
%config(noreplace) %{_sysconfdir}/skel/.profile
%{_libdir}/zash/prctl.so
%{_includedir}/zash/builtin.h
%{_mandir}/man1/zash.1*
%{_mandir}/man1/zashbuiltins.1*
%{_mandir}/man1/zashcheck.1*
%{_mandir}/man1/zashfmt.1*
%endif
%license LICENSE
%doc README.md DESIGN.md
%{_bindir}/zash
%{_bindir}/zashcheck
%{_bindir}/zashfmt

%changelog
* Mon Dec 28 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.8-1
- Release 0.8.8: run commands typed before the shell is ready to read them,
  where 0.8.7 could stop at a continuation prompt. Includes the wait fix of
  0.8.7-3

* Mon Dec 28 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.7-5
- Build on openSUSE, RHEL 8 and Amazon Linux 2027

* Mon Dec 28 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.7-4
- Rebuild with the wait fix: Copr already had a 0.8.7-3 without it

* Mon Dec 28 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.7-3
- Fix wait missing a trapped signal that arrives just before it blocks
- Include stdint.h in the SIMD test, which RHEL 9 needs
- Unset PROMPT_COMMAND in the check section so the tests pass under mock and Copr
- Test _target_os instead of using ifos, which the Copr spec parser rejects

* Sun Dec 27 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.7-1
- Release 0.8.7: replace Lua build generator with strict-POSIX build.sh
  (auto-detecting ninja/samu with .POSIX: Makefile fallback), complete all six
  z/OS BPX4* callable-service upgrades (__spawn2 forkless cd/umask subshells,
  __opendir2/__readdir2 fast globs, F_CLOSFD/close_range, __sigactionset batching,
  getrandom + race-free wait4 time, openat2 RESOLVE_BENEATH/O_NOFOLLOW + dirfd-pinned
  __chattrat), expand ESBMC formal verification to 73 proofs across 16 modules with
  pure-Python formal/run.py (fixing a real has_extglob NUL match bug), and enhance
  z/OS MVS examples and zopen buildenv
* Wed Dec 23 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.6-1
- Release 0.8.6: IBM z15 minimum/ceiling SIMD with cold-path outlining
  (-16.5% C_CODE64), 59 ESBMC proofs across 12 modules, empty-arena UB fix and
  C23 hygiene, cd -P/-Pe fixes, BSD test consolidation under tests/conformance,
  example .profile alongside etc/zashrc and skel/.zashrc in every install and
  package, and cleaned-up zopen buildenv
* Tue Dec 22 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.5-1
- Release 0.8.5: up to half the CPU time gone from interpreter-bound scripts on
  z/OS (no heap calls per assignment, names looked up once), a use-after-free
  fixed in expansions whose word assigns to their own parameter, and build.lua
  in place of the Makefile
* Tue Dec 22 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.4-1
- Release 0.8.4: vectorized string scanning (z15+ vector facility on z/OS,
  SSE4.2/AVX2 on x86-64 builds for x86-64-v2/v3), HEAPPOOLS64(ON) built in
  on z/OS for 5-14% less CPU in interpreter-bound scripts, and
  make zos-dasm for an ASMDASM disassembly of the shell
* Mon Dec 21 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.3-1
- Release 0.8.3: zashcheck reports z/OS pipe tag pitfalls (ZSC154-ZSC156),
  zashfmt keeps multi-line quoted strings in $( ) as written, set -o gmacs
  turns on the line editor, and RPM builds use -O3 with fatal warnings
* Sun Dec 20 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.2-1
- Release 0.8.2: unity build at -O3 with internal linkage, faster start-up
  with a long HISTFILE, an LE-conforming AMODE 31 stub on z/OS, make ninja,
  and make listing for the release build's assembly as HLASM

* Sat Dec 19 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.1-1
- Release 0.8.1: parameter slicing/substitution/indirection, here-strings,
  printf -v, history expansion, PROMPT_COMMAND, bracketed paste, ^X^E,
  ASCII-first z/OS tagging, free builtin, platform isolation, clarity macros,
  and default /etc/zashrc and /etc/skel/.zashrc for Linux RPMs

* Fri Dec 18 2026 Sean Kurtz <seankurtz75@gmail.com> - 0.8.0-1
- Initial RPM packaging for Linux (/usr) and z/OS (/opt/pkg)
