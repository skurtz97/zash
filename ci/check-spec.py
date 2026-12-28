#!/usr/bin/env python3
"""Check that Copr can read a spec file.

    ci/check-spec.py SPEC

Copr reads the spec with norpm before it builds anything.  norpm knows less
than rpmbuild does: it stopped at %ifos, which rpmbuild accepts.  Needs
Fedora's python3-norpm.
"""

import sys

from norpm.macro import MacroRegistry
from norpm.specfile import specfile_expand

with open(sys.argv[1], encoding="utf-8") as spec:
    text = specfile_expand(spec.read(), MacroRegistry())
tags = dict(
    line.split(":", 1) for line in text.splitlines()
    if line.startswith(("Name:", "Version:", "Release:"))
)
if len(tags) != 3 or not all(value.strip() for value in tags.values()):
    sys.exit(f"{sys.argv[1]}: no Name, Version or Release: {tags}")
print({name: value.strip() for name, value in tags.items()})
