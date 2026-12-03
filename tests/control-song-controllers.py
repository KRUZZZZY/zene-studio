#!/usr/bin/env python3
"""The song's controllers over the socket: songcontroller.list / add / remove / param_set / connect / disconnect.

The Controller Rack's LFO controllers (and the peak controllers a Peak Controller effect publishes) had no command:
nothing in the control surface read Song::controllers(). This drives the six commands against the REAL binary (and,
under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`): an LFO is added, listed with its knobs, written,
connected to a track parameter, disconnected, removed and brought back, every write one undo step that control.undo
and control.redo move, the refusals writing nothing, and a save keeping all of it. Dummy audio, a throwaway HOME,
nothing audible, nothing beyond the machine.

Usage: control-song-controllers.py <zene-binary>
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


LFO_KNOBS = ["base", "speed", "amount", "phase", "wave", "multiplier"]


def rack(session):
    return session.result("songcontroller.list").get("controllers", [])


def rack_knob(session, index, param):
    rows = rack(session)
    params = rows[index].get("params", []) if index < len(rows) else []
    return next((row.get("value") for row in params if row.get("param") == param), None)


def controller_add(session, recorder):
    """An LFO is added, listed with its knobs, and the add is one step undo removes and redo makes again."""
    base = depth(session)
    recorder.check("a new project lists none", session.result("songcontroller.list").get("count") == 0, "")
    added = session.call("songcontroller.add", {"name": "Sweep"})
    rows = rack(session)
    first = (rows + [{}])[0]
    recorder.check("songcontroller.add makes an LFO controller (one step) and songcontroller.list shows it",
                   [res(added).get("index"), len(rows), first.get("name"), first.get("type"), first.get("connections"),
                    [row.get("param") for row in first.get("params", [])], depth(session)]
                   == [0, 1, "Sweep", "lfo", 0, LFO_KNOBS, base + 1], "add=%r list=%r" % (added, rows))
    recorder.check("the knobs read their defaults",
                   [rack_knob(session, 0, "base"), rack_knob(session, 0, "speed"), rack_knob(session, 0, "amount")] == [0.5, 2, 1],
                   "%r" % (first.get("params"),))
    session.result("control.undo")
    gone = len(rack(session))
    session.result("control.redo")
    back = (rack(session) + [{}])[0]
    recorder.check("control.undo removes the added controller and control.redo makes it again",
                   [gone, back.get("name"), back.get("type")] == [0, "Sweep", "lfo"], "gone=%r back=%r" % (gone, back))
    other = session.call("songcontroller.add", {"type": "peak"})
    recorder.check("a type it does not make is refused (invalid_args)", refused(other, "invalid_args", "type"),
                   "%r" % (other,))


def controller_knobs(session, recorder):
    """A knob write is one step, read back; the value it has is none; refusals write nothing."""
    base = depth(session)
    written = session.call("songcontroller.param_set", {"index": 0, "param": "speed", "value": 5})
    recorder.check("songcontroller.param_set writes a knob (one step), read back by the list",
                   [res(written).get("value"), res(written).get("previous"), res(written).get("changed"),
                    rack_knob(session, 0, "speed"), depth(session)] == [5, 2, True, 5, base + 1], "%r" % (written,))
    again = session.result("songcontroller.param_set", {"index": 0, "param": "speed", "value": 5})
    state = session.result("control.undo_depth")
    recorder.check("the value a knob has is no undo step, and says so",
                   [again.get("changed"), state.get("depth"), undo_open(state)] == [False, base + 1, True], "%r" % (again,))
    session.result("control.undo")
    undone = rack_knob(session, 0, "speed")
    session.result("control.redo")
    recorder.check("control.undo puts the previous value back and control.redo writes it again",
                   [undone, rack_knob(session, 0, "speed")] == [2, 5], "undone=%r" % (undone,))
    session.result("songcontroller.param_set", {"index": 0, "param": "wave", "value": 3})
    base = depth(session)
    bad = [session.call("songcontroller.param_set", {"index": 0, "param": param, "value": value}) for param, value in
           (("base", 2), ("wave", 1.5), ("speed", "fast"))]
    recorder.check("out of range, a fraction for a whole-number knob and a non-number are refused",
                   [refused(r, "invalid_args") for r in bad] + [depth(session), rack_knob(session, 0, "base"),
                                                                 rack_knob(session, 0, "wave")]
                   == [True, True, True, base, 0.5, 3], "%r" % ([r.get("error") for r in bad],))
    missing = [session.call("songcontroller.param_set", {"index": 0, "param": "cutoff", "value": 1}),
               session.call("songcontroller.param_set", {"index": 7, "param": "speed", "value": 1}),
               session.call("songcontroller.remove", {"index": 7})]
    recorder.check("a knob it does not have, and a place with no controller, are not_found",
                   [refused(missing[0], "not_found", "base, speed"), refused(missing[1], "not_found"),
                    refused(missing[2], "not_found")] == [True, True, True], "%r" % (missing,))


def controller_target(session, recorder):
    """An instrument track and one of its parameters, as automation.* addresses it."""
    keys = track_id(session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))
    parameters = session.result("automation.get_state", {"track": keys})["tracks"][0].get("parameters") or []
    recorder.check("the track has a parameter to connect", len(parameters) > 0, "%r" % (parameters[:2],))
    return {"track": keys, "parameter": (parameters + [{}])[0].get("id")}


def connections(session):
    return [row.get("connections") for row in rack(session)]


def controller_connect(session, recorder, target):
    """Connect and disconnect are one step each; a connected controller is not removed."""
    base = depth(session)
    joined = session.call("songcontroller.connect", dict(target, index=0))
    recorder.check("songcontroller.connect connects a parameter to the controller (one step)",
                   [res(joined).get("connected"), res(joined).get("index"), connections(session), depth(session)]
                   == [True, 0, [1], base + 1], "%r" % (joined,))
    twice = session.call("songcontroller.connect", dict(target, index=0))
    kept = session.call("songcontroller.remove", {"index": 0})
    recorder.check("a second connection and the removal of a connected controller are refused, no step",
                   [refused(twice, "refused", "already"), refused(kept, "refused", "connected"), connections(session),
                    depth(session)] == [True, True, [1], base + 1], "twice=%r remove=%r" % (twice, kept))
    session.result("control.undo")
    undone = connections(session)
    session.result("control.redo")
    recorder.check("control.undo takes the connection off and control.redo makes it again",
                   [undone, connections(session)] == [[0], [1]], "undone=%r" % (undone,))
    parted = session.call("songcontroller.disconnect", target)
    none = session.call("songcontroller.disconnect", target)
    recorder.check("songcontroller.disconnect takes it off (one step); a parameter with none is not_found",
                   [res(parted).get("connected"), res(parted).get("index"), connections(session), refused(none, "not_found"),
                    depth(session)] == [False, 0, [0], True, base + 2], "parted=%r none=%r" % (parted, none))
    session.result("control.undo")
    recorder.check("control.undo of the disconnect connects it to the same controller again",
                   connections(session) == [1], "%r" % (connections(session),))
    session.result("control.redo")


def controller_remove(session, recorder):
    """A removal moves the later ones down; its undo makes the controller again, where it was, as it was."""
    session.result("songcontroller.add", {"name": "Wobble"})
    base = depth(session)
    removed = session.call("songcontroller.remove", {"index": 0})
    after = [(row.get("index"), row.get("name")) for row in rack(session)]
    recorder.check("songcontroller.remove removes an unconnected LFO (one step); the next moves down",
                   [res(removed).get("removed"), res(removed).get("name"), after, depth(session)]
                   == [True, "Sweep", [(0, "Wobble")], base + 1], "%r list=%r" % (removed, after))
    session.result("control.undo")
    names = [row.get("name") for row in rack(session)]
    recorder.check("control.undo makes it again at the place it had, knobs as they were",
                   [names, rack_knob(session, 0, "speed"), rack_knob(session, 0, "wave")] == [["Sweep", "Wobble"], 5, 3],
                   "%r" % (rack(session),))
    session.result("control.redo")
    redone = [row.get("name") for row in rack(session)]
    session.result("control.undo")
    recorder.check("control.redo removes it again", redone == ["Wobble"], "%r" % (redone,))


def check_song_controllers(session, recorder, instance):
    """The song's controllers (the Controller Rack) are listed, added, removed, written and connected over the socket."""
    controller_add(session, recorder)
    controller_knobs(session, recorder)
    target = controller_target(session, recorder)
    controller_connect(session, recorder, target)
    controller_remove(session, recorder)
    session.result("songcontroller.connect", dict(target, index=1))
    path = os.path.join(instance.tmp, "rack.mmp")
    session.result("project.save", {"path": path})
    session.result("project.new")
    empty = len(rack(session))
    session.result("project.open", {"path": path})
    rows = rack(session)
    recorder.check("save and open keep the controllers, a knob and the connection",
                   [empty, [row.get("name") for row in rows], connections(session), rack_knob(session, 0, "speed")]
                   == [0, ["Sweep", "Wobble"], [0, 1], 5], "%r" % (rows,))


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
        check_song_controllers(Session(client, transcript), recorder, instance)
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("song controllers")
        return 1
    H.ok("song controllers (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
