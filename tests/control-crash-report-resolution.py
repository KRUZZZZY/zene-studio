#!/usr/bin/env python3
"""END-TO-END proof that a REAL crash's report is attributed to modules by the NEXT start.

Q050-224.3, stage 3 of 4 of Q050-224 ("Resolve frames to modules in post-processing").

THE CLAIM UNDER TEST. The report the crash handler writes carries raw frame
addresses and the rows of the loaded modules they fall in, and names nothing
(naming needs the loader and the allocator, which a handler must not use). The
next start rewrites the report, before it is offered: each frame line gains
"<module file>+0x<offset>", or "unresolved" when no recorded module covers it.

HOW THE CRASH IS MADE. Not planted: the real application is sent SIGSEGV
(os.kill) while it idles, so its own handler writes the report from a real
signal context and the process dies by that signal. A SECOND real instance is
then started on the SAME working directory; its main() resolves the report.

WHAT IT ASSERTS:
  * the first instance dies by SIGSEGV (exit code -11), as it would without the
    reporter;
  * the report it left has frames, a "modules=" count and "module[0]=" rows, and
    carries NO "resolution=" line - the handler named nothing;
  * after the second instance has started, the same file carries "resolution=v1",
    every "frame[i]=" line ends in "+0x<offset>" or " unresolved", frame[0] (the
    faulting frame) is attributed to a module, and the offset equals the address
    minus the bias in that module's row;
  * the raw rows and addresses are still there (nothing was dropped).

Usage:
    QT_QPA_PLATFORM=offscreen python3 control-crash-report-resolution.py <zene-binary>

Exit codes: 0 every check held; 1 a check failed; 2 cannot run (no binary).
"""

from __future__ import annotations

import os
import re
import signal
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)

REPORT_REL = os.path.join("crash-reports", "zene-crash-report.txt")
FRAME_RAW = re.compile(r"^frame\[(\d+)\]=0x([0-9a-f]+)$")
FRAME_DONE = re.compile(r"^frame\[(\d+)\]=0x([0-9a-f]+) (?:unresolved|(\S+)\+0x([0-9a-f]+))$")
MODULE_ROW = re.compile(r"^module\[(\d+)\]=0x([0-9a-f]+) 0x([0-9a-f]+) 0x([0-9a-f]+) (.+)$")


def read_report(workspace):
    path = os.path.join(workspace, REPORT_REL)
    try:
        with open(path, errors="replace") as handle:
            return handle.read()
    except OSError:
        return ""


def crash_first_instance(instance, client, transcript, problems):
    """SIGSEGV the idle application and wait for it to die by that signal."""
    H.wait_ready(instance, client, transcript)
    os.kill(instance.process.pid, signal.SIGSEGV)
    deadline = time.time() + 30
    while time.time() < deadline and instance.process.poll() is None:
        time.sleep(0.1)
    code = instance.process.poll()
    problems.require(code == -signal.SIGSEGV,
                     "the crashed instance must still die by SIGSEGV, not exit: code=%r" % (code,))


def check_handler_report(raw, problems):
    lines = raw.splitlines()
    problems.require(bool(raw), "the real crash left no report at all")
    problems.require(any(FRAME_RAW.match(line) for line in lines),
                     "the report carries no raw frame lines:\n%s" % raw)
    problems.require(any(line.startswith("modules=") for line in lines),
                     "the report carries no `modules=` count:\n%s" % raw)
    problems.require(any(MODULE_ROW.match(line) for line in lines),
                     "the report carries no module row:\n%s" % raw)
    problems.require("resolution=" not in raw,
                     "the handler must not name anything; only the next start does:\n%s" % raw)


def check_resolved_report(raw_before, resolved, problems):
    lines = resolved.splitlines()
    problems.require("\nresolution=v1\n" in resolved,
                     "the next start did not resolve the report:\n%s" % resolved)
    rows = [MODULE_ROW.match(line) for line in lines]
    rows = [row for row in rows if row]
    frames = [FRAME_DONE.match(line) for line in lines if line.startswith("frame[")]
    problems.require(frames and all(frames),
                     "a frame line is neither attributed nor `unresolved`:\n%s" % resolved)
    if not frames or not all(frames):
        return
    first = frames[0]
    problems.require(first.group(3) is not None,
                     "the faulting frame (frame[0]) was not attributed to a module: %s" % first.group(0))
    if first.group(3) is not None:
        address = int(first.group(2), 16)
        offset = int(first.group(4), 16)
        match = [row for row in rows if int(row.group(2), 16) <= address < int(row.group(3), 16)]
        problems.require(bool(match) and address - int(match[0].group(4), 16) == offset,
                         "frame[0]'s offset is not address - bias of its module row: %s" % first.group(0))
        problems.require(bool(match) and os.path.basename(match[0].group(5)) == first.group(3),
                         "frame[0]'s name is not its module row's file name: %s" % first.group(0))
    # Nothing recorded by the handler was dropped.
    for line in raw_before.splitlines():
        if FRAME_RAW.match(line) or MODULE_ROW.match(line) or line.startswith(("pc=", "signal=", "modules=")):
            problems.require(line in resolved or any(done.startswith(line + " ") for done in lines),
                             "a raw line was lost by resolution: %s" % line)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    if not os.path.exists(argv[1]):
        print("cannot run: no binary at %s" % argv[1])
        return 2
    problems = H.Problems()
    transcript = H.Transcript()
    with H.start_instance(argv[1]) as first:
        H.wait_for_socket(first)
        client = H.connect(first)
        crash_first_instance(first, client, transcript, problems)
        client.close()
        raw = read_report(first.workspace)
        check_handler_report(raw, problems)
        if raw and not problems.items:
            with H.start_instance(argv[1], workingdir=first.workspace) as second:
                H.wait_for_socket(second)
                second_client = H.connect(second)
                H.wait_ready(second, second_client, transcript)
                resolved = read_report(first.workspace)
                check_resolved_report(raw, resolved, problems)
                second_client.close()
        transcript.dump() if problems.items else None
    if problems.report("the crash-report resolution proof has %d failed check(s)" % len(problems.items)):
        H.ok("a real crash's report is attributed to modules by the next start")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
