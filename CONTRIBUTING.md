# Contributing

## Issues

Log an issue for any question or problem you might have. When in doubt,
log an issue. The only exception is security disclosures, which should be
sent privately.

## Contributions

Every change goes through a pull request, documentation included, and no
pull request is merged without review.

## Validate your changes

On Linux:

```sh
./build.sh check           # the test suite
./build.sh asan            # the same under ASan, UBSan and LeakSanitizer
./build.sh format tidy     # clang-format, clang-tidy
./build.sh format-check    # verify formatting; CI enforces it
sh ci/check-attributes.sh   # z/OS can check out every file
```

Let Git run the quick ones for you, once for each clone:

```sh
git config core.hooksPath .githooks
```

Before a commit it checks the encoding of the staged files and, if C files
are staged, the formatting. Before a push it builds, runs `zos-lint` and the
test suite, and for a `v*` tag checks that the version numbers agree
(`ci/check-release.sh`). `--no-verify` skips a hook.

Write text files in ASCII (`--` for a dash). Git on z/OS converts each one
to the encoding `.gitattributes` gives it, ISO8859-1 unless the file is
listed there, and one character that encoding lacks stops the checkout.

On z/OS, build and test it as a zopen port:

```sh
zopen build -vv      # build, run ./build.sh check, install
zopen build -gp      # the same, and write the pax
```

zash is its own port: `buildenv` sets `ZOPEN_DEV_TYPE=LOCAL`, so
`zopen build` builds this checkout rather than downloading a release, and
there are no patches (`patches/LICENSE` names the license the package
metadata links to). `zopen_check_results` in `buildenv` reads the
`zash tests:` summary, so a failing test fails the build.

## Coding guidelines

- C and HLASM: [STANDARDS.md](STANDARDS.md), and [DESIGN.md](DESIGN.md)
  for the language level and the style.
- zopen framework files (`buildenv`): the
  [Google Shell Style Guide](https://google.github.io/styleguide/shellguide.html),
  as zopen recommends.

### Commits and pull requests

- One commit per logical unit of change. Commit as you go rather than
  folding a session's work into one commit.
- Keep a pull request small enough for a person to review in one sitting:
  about six to twelve focused commits at most. Open several small pull
  requests rather than one large one.
- Every bug fix comes with a test that fails without the fix.
- Run the sanitizer suite with leak detection on. `./build.sh asan` sets
  `ASAN_OPTIONS=detect_leaks=1`; keep it that way when running a
  sanitizer build by hand.

### Commit messages

A short summary of what changed and why, prefixed with the area, in the
style of the history: `fix(arith): ...`, `bench: ...`,
`docs(readme): ...`, `build: ...`, `test: ...`.

### Developer's Certificate of Origin 1.1

<pre>
By making a contribution to this project, I certify that:

 (a) The contribution was created in whole or in part by me and I
     have the right to submit it under the open source license
     indicated in the file; or

 (b) The contribution is based upon previous work that, to the best
     of my knowledge, is covered under an appropriate open source
     license and I have the right under that license to submit that
     work with modifications, whether created in whole or in part
     by me, under the same open source license (unless I am
     permitted to submit under a different license), as indicated
     in the file; or

 (c) The contribution was provided directly to me by some other
     person who certified (a), (b) or (c) and I have not modified
     it.

 (d) I understand and agree that this project and the contribution
     are public and that a record of the contribution (including all
     personal information I submit with it, including my sign-off) is
     maintained indefinitely and may be redistributed consistent with
     this project or the open source license(s) involved.
</pre>
