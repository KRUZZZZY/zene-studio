#!/usr/bin/env python3
"""Source gate for cluster new-p10-457: the Windows IOCP io_context must
declare its own operation type dependency.

The finding claimed that ``win_iocp_io_context::do_dispatch(operation*)``
passes an ``operation*`` to ``post_immediate_completion(win_iocp_operation*)``
where the two types are unrelated. On this branch that conversion is valid:
under ``ASIO_HAS_IOCP``, ``asio/detail/operation.hpp`` (line 31) typedefs
``operation`` to ``win_iocp_operation``, and both spellings currently reach
this header transitively through ``wait_op.hpp``/``timer_queue_base.hpp``.
So the bug as reported does not exist; what is fragile is that this header
uses the ``operation`` spelling (``do_dispatch``, ``abandon_operations``,
``schedule_timer``) without including the header that defines it itself.
If the transitive include ever drops out, the Windows IOCP build stops
compiling with exactly the error the finding describes -- on a platform no
hosted Linux lane compiles. This gate pins the self-contained include in
the ableton-link vendored header named by the finding.

The matching Carla hylia copy of the same vendored header is deliberately
NOT gated here (round 2): the round-1 attempt advanced the
plugins/CarlaBase/carla submodule gitlink to a local-only commit
(1306ad28f6bb) that does not exist in falktx/carla, so a fresh recursive
checkout (required by .github/workflows/build.yml) could not obtain it.
The submission therefore carries no Carla gitlink advance; the Carla copy
keeps its original pinned revision and its original header text, and this
gate checks only the in-tree ableton-link header.

Usage: win-iocp-operation-type-check.py [--root <source tree>]
Exit 0 only when the checked header includes operation.hpp itself, the
IOCP typedef aliases operation to win_iocp_operation, and every negative
probe is rejected.
"""

import argparse
import pathlib
import re
import sys

HEADERS = (
    "src/3rdparty/ableton-link/asio/include/asio/detail/win_iocp_io_context.hpp",
)
OPERATION_HPP = "src/3rdparty/ableton-link/asio/include/asio/detail/operation.hpp"
INCLUDE_NEEDLE = '#include "asio/detail/operation.hpp"'
TYPEDEF_NEEDLE = "typedef win_iocp_operation operation;"


def direct_includes(text):
    """Include spellings the file itself names, ignoring commented lines."""
    found = []
    for line in text.splitlines():
        stripped = line.strip()
        if stripped.startswith("//"):
            continue
        match = re.match(r'#\s*include\s*"([^"]+)"', stripped)
        if match:
            found.append(match.group(1))
    return found


def check_header(text):
    """Errors for one win_iocp_io_context.hpp; empty means correct."""
    errors = []
    includes = direct_includes(text)
    if "asio/detail/operation.hpp" not in includes:
        errors.append(
            'does not directly include "asio/detail/operation.hpp", the '
            "header that defines the `operation` type its own "
            "do_dispatch/abandon_operations signatures use")
    for operation_spelling in ("operation*", "op_queue<operation>"):
        if operation_spelling not in text:
            errors.append(
                "no longer uses %r - the shape this gate pins has changed; "
                "update the gate" % operation_spelling)
    if "win_iocp_operation*" not in text:
        errors.append(
            "no longer uses win_iocp_operation* - the shape this gate pins "
            "has changed; update the gate")
    return errors


def check_typedef(text):
    """Errors for operation.hpp; empty means the IOCP alias holds."""
    if TYPEDEF_NEEDLE not in text:
        return ["the IOCP typedef no longer aliases operation to "
                "win_iocp_operation"]
    return []


#: (name, fixture source, must_pass) - the predicate must reject every
#: spelling that reaches `operation` only through another header.
_SHAPE = (
    "void do_dispatch(operation* op) { post_immediate_completion(op, false); }\n"
    "void keep(op_queue<operation>& ops) {}\n"
    "win_iocp_operation* kept;\n"
)

PROBES = (
    ("no operation include at all",
     '#include "asio/detail/win_iocp_operation.hpp"\n' + _SHAPE,
     False),
    ("operation.sh via a transitive-only header",
     '#include "asio/detail/wait_op.hpp"\n' + _SHAPE,
     False),
    ("the one self-contained spelling (positive fixture)",
     '#include "asio/detail/operation.hpp"\n'
     '#include "asio/detail/win_iocp_operation.hpp"\n' + _SHAPE,
     True),
)


def _report(relative, errors, ok_message):
    """Print one file's verdict; return its failure count (0 or 1+)."""
    if errors:
        for error in errors:
            print("FAIL %s: %s" % (relative, error), file=sys.stderr)
        return len(errors)
    print("PASS %s: %s" % (relative, ok_message))
    return 0


def _check_one(root, relative, check, ok_message):
    path = root / relative
    if not path.is_file():
        print("FAIL %s: missing file" % relative, file=sys.stderr)
        return 1
    return _report(relative, check(path.read_text(encoding="utf-8")), ok_message)


def _check_headers(root):
    failures = 0
    for relative in HEADERS:
        failures += _check_one(root, relative, check_header,
                               "includes operation.hpp itself")
    return failures


def _check_typedef_file(root):
    return _check_one(root, OPERATION_HPP, check_typedef,
                      "operation aliases win_iocp_operation under IOCP")


def _check_probes():
    failures = 0
    for name, fixture, must_pass in PROBES:
        passed = not check_header(fixture)
        if passed != must_pass:
            verdict = "accepted" if passed else "rejected"
            print("FAIL probe '%s': the predicate %s it" % (name, verdict),
                  file=sys.stderr)
            failures += 1
        else:
            print("PASS probe '%s': %s"
                  % (name, "accepted" if passed else "rejected as it must be"))
    return failures


def run(argv=None):
    parser = argparse.ArgumentParser(
        description="Check the Windows IOCP io_context headers declare the "
                    "operation type they use.")
    parser.add_argument("--root", type=pathlib.Path,
                        default=pathlib.Path(__file__).resolve().parent.parent,
                        help="source tree (default: the tree this script is in)")
    args = parser.parse_args(argv)
    root = args.root.resolve()

    failures = _check_headers(root) + _check_typedef_file(root) + _check_probes()
    if failures:
        print("%d check(s) failed" % failures, file=sys.stderr)
        return 1
    print("the IOCP header includes operation.hpp itself; probes agree")
    return 0


if __name__ == "__main__":
    sys.exit(run())
