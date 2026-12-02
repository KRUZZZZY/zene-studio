#!/usr/bin/env python3
"""Engine gaps the Rune wave-3 lanes found, each proved through the socket (second list; the first is
tests/control-rune-engine-gaps.py).

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`). Dummy
audio, a throwaway HOME, nothing audible, nothing beyond the machine. Every check runs in its own instance,
so one check's project never reaches the next.

 1. child-keeps-markers   render.render starts a child of this binary with the instance's --config, so the child
                          shares the working directory. The instance's safe-start marker is byte-identical after
                          the render and its crash-session marker is still there (the child read the marker as a
                          crashed predecessor - it rendered in safe-start mode, third-party plug-ins skipped -
                          rewrote it with its own pid and unlinked both markers on its clean exit, so a later crash
                          of the instance went unnoticed and safestart.clear found nothing to clear).

Usage: control-rune-engine-gaps2.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "agent-control-fixture.mmp")


def read_bytes(path):
    try:
        with open(path, "rb") as handle:
            return handle.read()
    except OSError:
        return None


def check_child_keeps_markers(session, recorder, instance):
    state = session.result("safestart.get_state")
    marker = state["marker_path"]
    session_marker = os.path.join(os.path.dirname(marker), "zene-session-open.marker")
    # The instance rewrites its own marker when a project opens (the project hint), so the comparison starts here.
    session.result("project.open", {"path": FIXTURE})
    before = read_bytes(marker)
    had_session = os.path.exists(session_marker)
    out = os.path.join(instance.workspace, "child.wav")
    rendered = session.result("render.render", {"out": out})
    recorder.check("child-keeps-markers: the child rendered", rendered.get("frames", 0) > 0 and os.path.exists(out),
                   "frames=%r" % rendered.get("frames"))
    after = read_bytes(marker)
    recorder.check("child-keeps-markers: the safe-start marker is the instance's own, untouched",
                   before is not None and after == before, "before=%r after=%r" % (before, after))
    recorder.check("child-keeps-markers: the crash-session marker is still there",
                   had_session and os.path.exists(session_marker),
                   "before=%r after=%r" % (had_session, os.path.exists(session_marker)))
    cleared = session.call("safestart.clear")
    recorder.check("child-keeps-markers: safestart.clear still has the marker to clear",
                   cleared.get("ok") is True and cleared["result"].get("cleared") is True, "reply=%r" % (cleared,))


CHECKS = [
    ("child-keeps-markers", check_child_keeps_markers),
]


def run_checks(binary, wanted):
    recorder = Recorder()
    transcript = H.Transcript()
    for name, check in CHECKS:
        if wanted and name not in wanted:
            continue
        with H.start_instance(binary, workingdir=None) as instance:
            H.wait_for_socket(instance)
            client = H.connect(instance)
            H.wait_ready(instance, client, transcript)
            check(Session(client, transcript), recorder, instance)
    return recorder, transcript


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder, transcript = run_checks(argv[1], set(argv[2:]))
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("Rune engine gaps, second list")
        return 1
    H.ok("Rune engine gaps, second list (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
