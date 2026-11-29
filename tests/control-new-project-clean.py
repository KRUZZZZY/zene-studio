#!/usr/bin/env python3
"""gui-1129 B17: a project that was just created and never edited is not "modified".

File > New and File > Open ask "The current project was modified since last saving" only when
Song::isModified() is true. This driver starts the REAL `zene` binary (with its window, offscreen),
creates a new project twice with no edit in between, lets the event loop run, and checks that
`project.get_state` reports modified:false each time, and that a real edit (track.add) still
turns the flag on. It then captures the window.

Usage:  QT_QPA_PLATFORM=offscreen python3 tests/control-new-project-clean.py <zene> [<screenshot dir>]
Exit 0 only when every check held.
"""

import os
import sys

import control_socket_harness as H
from freeze_bounce_evidence import Recorder, Session, report_results


def modified(session):
    # a window.get_state round trip lets the posted events of the previous command run first
    session.result("window.get_state")
    return session.result("project.get_state").get("modified")


def check_fresh(session, recorder, label):
    session.result("project.new")
    recorder.check("%s: an untouched new project is not modified" % label, modified(session) is False,
                   "modified=%r" % modified(session))


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder = Recorder()
    transcript = H.Transcript()
    with H.start_instance(argv[1], workingdir=None) as instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        outdir = os.path.abspath(argv[2]) if len(argv) > 2 else instance.tmp
        os.makedirs(outdir, exist_ok=True)
        session = Session(client, transcript)
        check_fresh(session, recorder, "first project.new")
        check_fresh(session, recorder, "second project.new")
        session.result("track.add", {"type": "instrument", "name": "Edited"})
        recorder.check("a real edit marks the project modified", modified(session) is True,
                       "modified=%r" % modified(session))
        session.result("project.new")
        path = os.path.join(outdir, "new-project-clean.png")
        shot = session.result("window.screenshot", {"path": path})
        recorder.check("the window renders the clean new project",
                       (shot.get("width") or 0) > 0 and os.path.exists(path), "reply=%r" % shot)
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("new-project clean-flag driver")
        return 1
    H.ok("new-project clean-flag driver (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
