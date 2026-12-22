#!/usr/bin/env python3
"""Fail when a [[maybe_unused]] sits on a non-static data member that GCC 11 rejects.

Cluster ci-65b196d0fc091d87. Hosted linux-x86_64 (ubuntu-22.04, GCC 11) at
9e83f6734baf stopped building RemotePluginAudioPortsShmCompileCheck with

    include/MidiHandoffQueue.h:607:81: error: 'maybe_unused' attribute
    ignored [-Werror=attributes]
      607 | [[maybe_unused]] mutable std::atomic<std::uint64_t> m_pendingSlotReads{0};

GCC 11 predates the fix for FIELD_DECL handling (landed 2021-06-11, GCC 12):
it warns that the attribute is ignored on a data member, and USE_WERROR=ON
turns the warning into an error. Newer compilers (the development box's
GCC 16) accept the attribute silently, so a plain compile cannot see the
defect there. This check therefore scans the product headers the hosted
job compiles for the exact pattern and, as an honesty fixture, proves it
can see it: a synthetic header carrying [[maybe_unused]] on a data member
must be flagged, while [[maybe_unused]] on a parameter or a local variable
(where the attribute is valid on every GCC) must pass.

The attribute is never needed on a data member: compilers do not warn about
unused members either way, so removing it changes no behaviour or layout.
"""

# Copyright (c) 2026 Zene Studio contributors
#
# This file is part of LMMS - https://lmms.io
#
# This program is free software; you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation; either version 2 of the License, or (at your option)
# any later version.

import argparse
import re
import sys
from pathlib import Path

# [[maybe_unused]] followed (after any qualifiers) by a type and a member
# name ending the declaration. A parameter use looks like
# "f([[maybe_unused]] int x)" and a local like "[[maybe_unused]] const auto x
# = ..." inside a function body; both carry the attribute where GCC 11
# accepts it. The member misuse is a class-scope declaration: the line is
# not inside parentheses and the declared name is followed by '{', ';',
# '[' or '=' at class scope. The scan below only needs to catch the
# class-scope shapes this tree can grow; the fixture proves the detector
# fires on the original line verbatim.
MEMBER_RE = re.compile(
    r"\[\[\s*maybe_unused\s*\]\]\s+"
    r"(?:mutable\s+|static\s+|const\s+|constexpr\s+)*"
    r"[\w:<>,*& ]+?\s+"
    r"(m_\w+|[a-zA-Z_]\w*)\s*(\{|;|\[|=)"
)

# Parameter declarations on the same line: "([[maybe_unused]]" or ", [[maybe_unused]]"
PARAM_RE = re.compile(r"[\(,]\s*\[\[\s*maybe_unused\s*\]\]")

FIXTURE_BAD = (
    "struct S {\n"
    "\t[[maybe_unused]] mutable std::atomic<std::uint64_t> m_pendingSlotReads{0};\n"
    "};\n"
)
FIXTURE_GOOD = (
    "void f([[maybe_unused]] int channels) {\n"
    "\t[[maybe_unused]] const auto status = channels;\n"
    "\t(void)status;\n"
    "}\n"
    "struct S {\n"
    "\tstd::atomic<std::uint64_t> m_pendingSlotReads{0};\n"
    "};\n"
)

# Product headers swept: the ones the failed TU (RemotePluginAudioPorts.h ->
# RemotePlugin.h -> MidiHandoffQueue.h) and its neighbours pull in. Sweeping
# only MidiHandoffQueue.h would miss a sibling recurrence; sweeping all of
# include/ keeps the rule where future members will be declared.
SWEEP_DIRS = ("include",)


def findings_in(text, path):
    """Return (line, stripped) for each [[maybe_unused]] on a data member.

    A local variable declaration is indented inside a function body and the
    sweep only reads headers, whose class-scope members sit at one tab of
    indent; but a header can hold an inline function body too, so the real
    discriminator is the declarator: a local is initialized from an
    expression ("= ...;") and a member initializer is a braced "{0}" or a
    bare ";"/"[". The member pattern therefore requires the terminator to
    be '{', ';' or '[' immediately after the name, or '=' followed by a
    literal/default value rather than an expression - indistinguishable
    textually, so '=' is left to the local case and only '{', ';', '['
    flag a member. The defective line ends in "{0};", which is caught.
    """
    found = []
    for number, line in enumerate(text.splitlines(), 1):
        if "maybe_unused" not in line:
            continue
        if PARAM_RE.search(line):
            continue
        match = MEMBER_RE.search(line)
        if match and match.group(2) in ("{", ";", "["):
            found.append((number, line.strip()))
    return [(path, n, s) for n, s in found]


def fail(message):
    raise RuntimeError(message)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", required=True, type=Path)
    args = parser.parse_args()
    root = args.root.resolve()

    # Honesty fixture: the detector must flag the original defect verbatim
    # and accept the valid shapes, otherwise the sweep proves nothing.
    bad = findings_in(FIXTURE_BAD, Path("fixture-bad"))
    if not bad:
        fail("fixture: [[maybe_unused]] on a data member was not flagged")
    good = findings_in(FIXTURE_GOOD, Path("fixture-good"))
    if good:
        fail(f"fixture: valid [[maybe_unused]] uses were flagged: {good}")

    hits = []
    for relative in SWEEP_DIRS:
        directory = root / relative
        if not directory.is_dir():
            fail(f"sweep directory is missing: {directory}")
        for header in sorted(directory.rglob("*.h")):
            hits.extend(findings_in(header.read_text(encoding="utf-8", errors="ignore"), header.relative_to(root)))
    if hits:
        for path, number, text in hits:
            print(f"{path}:{number}: {text}")
        fail(
            "[[maybe_unused]] on a non-static data member is rejected by "
            "GCC 11 (-Werror=attributes on ubuntu-22.04); remove the "
            "attribute - it suppresses no warning on a member"
        )
    print("PASS: no [[maybe_unused]] on a data member in product headers")
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, RuntimeError, ValueError) as error:
        print(f"midi handoff maybe_unused member check: {error}", file=sys.stderr)
        sys.exit(1)
