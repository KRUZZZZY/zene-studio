#!/usr/bin/env python3
"""Engine gaps the Rune wave-4 lanes found, each proved through the socket (third list; the first two are
tests/control-rune-engine-gaps.py and tests/control-rune-engine-gaps2.py).

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`). Dummy
audio, a throwaway HOME, nothing audible, nothing beyond the machine. Every check runs in its own instance.

 1. notes-unchanged-undo  project.notes_set with the text the notes already hold (W16): `changed: false`, no undo
                          step and no record, so the next control.undo takes back the last real change (it was
                          refused `irreversible`: the no-change call recorded an inverse with no journal step).

Usage: control-rune-engine-gaps3.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402


def depth(session):
    return session.result("control.undo_depth").get("depth")


def track_id(reply):
    return reply.get("id") or reply.get("track")


def held(*facts):
    """Every fact of one check holds (a check is one statement; its facts are listed, not chained)."""
    return all(facts)


def res(reply):
    return reply.get("result") or {}


def refused(reply, kind, text=""):
    error = reply.get("error") or {}
    return held(reply.get("ok") is False, error.get("kind") == kind, text in error.get("message", ""))


def undo_open(state):
    """control.undo_depth says the next control.undo will act."""
    return held(state.get("can_undo") is True, "undo_refused_by" not in state)


def check_notes_unchanged_undo(session, recorder, instance):
    """A notes_set that changes nothing records nothing: the undo after it is the undo of the last real change."""
    session.result("project.notes_set", {"text": "one"})
    before = depth(session)
    same = session.result("project.notes_set", {"text": "one"})
    state = session.result("control.undo_depth")
    recorder.check("notes-unchanged-undo: the same text again is changed:false and no undo step",
                   [same.get("changed"), state.get("depth")] == [False, before], "reply changed=%r depth %r -> %r"
                   % (same.get("changed"), before, state.get("depth")))
    recorder.check("notes-unchanged-undo: control.undo_depth still says the undo is available", undo_open(state),
                   "can_undo=%r undo_refused_by=%r" % (state.get("can_undo"), state.get("undo_refused_by")))
    undone = session.call("control.undo")
    recorder.check("notes-unchanged-undo: control.undo takes back the real change (it was refused irreversible)",
                   held(res(undone).get("undone") is True, session.result("project.notes_get").get("empty") is True),
                   "%r" % (undone,))
    session.result("project.notes_set", {"text": "two"})
    session.result("track.add", {"type": "sample", "name": "T"})
    count = len(session.result("track.list")["tracks"])
    session.result("project.notes_set", {"text": "two"})
    undone = session.call("control.undo")
    recorder.check("notes-unchanged-undo: after another step, the undo is that step's",
                   held(res(undone).get("undone") is True, len(session.result("track.list")["tracks"]) == count - 1,
                        session.result("project.notes_get").get("text") == "two"), "%r" % (undone,))


CHECKS = [
    ("notes-unchanged-undo", check_notes_unchanged_undo),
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
            try:
                check(Session(client, transcript), recorder, instance)
            except Exception as error:  # a reply without the field a check reads: a failure, not a crash of the run
                recorder.check("%s: the check ran to its end" % name, False, "%s: %s" % (type(error).__name__, error))
    return recorder, transcript


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder, transcript = run_checks(argv[1], set(argv[2:]))
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("Rune engine gaps, third list")
        return 1
    H.ok("Rune engine gaps, third list (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
