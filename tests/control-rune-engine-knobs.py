#!/usr/bin/env python3
"""What the Rune device windows needed of the knobs they show, over the socket (Rune W17).

 1. drag            a run of track.param_set on one knob, and of songcontroller.param_set on one, is one undo step
                    that puts the value from before the run back; another knob starts another step.
 2. default         an undone write leaves a knob's `default` what it was, so a front end's Reset still goes there.
 3. choices         an envelope LFO's wave and a controller's wave and multiplier name their choices, and `max` is the
                    last of them; every switch of a track has a display name.
 4. controller      songcontroller.connect takes one of a track's own knobs (track + param); the controller's row says
                    what it `drives`; disconnect, undo and redo move it.
 5. parallel-move   plugin.move finds a device on a parallel chain and moves it there, undoably; a call that names
                    another chain is refused and leaves no step (both answered success and moved nothing).
 6. parallel-oop    oop.get_state lists a parallel chain's devices, with the chain's number.
 7. wave-file       songcontroller.wave_set and track.lfo_wave_set give an LFO a wave file of the user's and choose the
                    user wave, one undo step for both; undo works with the file gone; a project keeps it; what is
                    missing, no audio, no wave knob or no lfo is refused with nothing written.
 8. empty-bus       freeze.bus in a song with no clips says so (it said "the bus render failed (exit 1)").

Dummy audio, a throwaway HOME, nothing audible, nothing beyond the machine.

Usage: control-rune-engine-knobs.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import struct
import sys
import tempfile
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402


def depth(session):
    return session.result("control.undo_depth").get("depth")


def error_kind(reply):
    return (reply.get("error") or {}).get("kind")


def keys_track(session):
    added = session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})
    return added.get("id")


def knob(session, track, name):
    return session.result("track.param_get", {"track": track, "param": name})


def controller(session, index=0):
    return session.result("songcontroller.list").get("controllers", [])[index]


def controller_knob(session, name):
    return next(row for row in controller(session)["params"] if row["param"] == name)


def check_drag(session, recorder):
    track = keys_track(session)
    session.result("songcontroller.add")
    session.result("control.set_undo_coalescing", {"window_ms": 5000})
    base = depth(session)
    for value in (90, 80, 70):
        session.result("track.param_set", {"track": track, "param": "vol", "value": value})
    one = depth(session) - base
    session.result("track.param_set", {"track": track, "param": "pan", "value": 10})
    recorder.check("drag: three writes of one track knob are one step, another knob another",
                   [one, depth(session) - base] == [1, 2], "%r" % ([one, depth(session) - base],))
    session.result("control.undo")
    session.result("control.undo")
    undone = knob(session, track, "vol").get("value")
    session.result("control.redo")
    recorder.check("drag: its undo is the value before the drag, its redo the last one",
                   [undone, knob(session, track, "vol").get("value")] == [100, 70], "%r" % (undone,))
    base = depth(session)
    for value in (0.1, 0.2, 0.3):
        session.result("songcontroller.param_set", {"index": 0, "param": "base", "value": value})
    steps = depth(session) - base
    session.result("control.undo")
    undone = controller_knob(session, "base")["value"]
    session.result("control.redo")
    redone = controller_knob(session, "base")["value"]
    recorder.check("drag: a controller's knob the same", [steps, undone, round(redone, 3)] == [1, 0.5, 0.3],
                   "%r" % ([steps, undone, redone],))


def check_default(session, recorder):
    track = keys_track(session)
    session.result("track.param_set", {"track": track, "param": "vol", "value": 40})
    session.result("control.set_undo_coalescing", {"window_ms": 0})
    session.result("track.param_set", {"track": track, "param": "vol", "value": 60})
    session.result("control.undo")
    now = knob(session, track, "vol")
    session.result("control.redo")
    again = knob(session, track, "vol")
    recorder.check("default: the undo puts 40 back, the redo 60, and the default stays 100",
                   [now["value"], now["default"], again["value"], again["default"]] == [40, 100, 60, 100], "%r %r" % (now, again))


def check_choices(session, recorder):
    track = keys_track(session)
    session.result("songcontroller.add")
    rows = {"env.vol.lfo.wave": knob(session, track, "env.vol.lfo.wave"), "wave": controller_knob(session, "wave"),
            "multiplier": controller_knob(session, "multiplier")}
    recorder.check("choices: every one is named and max is the last",
                   [(len(row.get("choices") or []), row["max"]) for row in rows.values()] == [(6, 5), (8, 7), (3, 2)],
                   "%r" % (rows,))
    unnamed = [row["param"] for row in session.result("track.param_list", {"track": track})["params"] if not row["display_name"]]
    recorder.check("choices: no knob of a track is without a display name", unnamed == [], "%r" % (unnamed,))


def check_controller(session, recorder):
    track = keys_track(session)
    session.result("songcontroller.add")
    where = {"track": track, "param": "vol"}
    reply = session.call("songcontroller.connect", dict(where, index=0))
    connected = controller(session)
    recorder.check("controller: a track's own knob is connected, and the controller's row names it",
                   [reply.get("ok"), connected["connections"], len(connected.get("drives") or [])] == [True, 1, 1]
                   and connected["drives"][0].endswith("Volume"), "%r %r" % (reply, connected))
    session.result("control.undo")
    undone = controller(session)
    session.result("control.redo")
    redone = controller(session)
    recorder.check("controller: undo takes the connection off, redo puts it back",
                   [undone["connections"], undone["drives"], redone["drives"]] == [0, [], connected["drives"]],
                   "%r %r" % (undone, redone))
    off = session.call("songcontroller.disconnect", where)
    missing = session.call("songcontroller.connect", {"track": track, "param": "nothing", "index": 0})
    recorder.check("controller: disconnect takes the same address, and a knob there is not is not_found",
                   [off.get("ok"), controller(session)["connections"], error_kind(missing)] == [True, 0, "not_found"],
                   "%r %r" % (off, missing))


def parallel_pair(session):
    """A channel whose parallel chain 1 holds two devices: its id, their ids."""
    listed = session.result("plugin.list", {"kind": "effect", "loadable_only": True})["devices"]
    device = next(d["id"] for d in listed if d.get("format") == "builtin" and d.get("name") == "amplifier")
    channel = session.result("mixer.add_channel")["channel"]
    session.result("rack.add_chain", {"channel": channel})
    session.result("rack.add_chain", {"channel": channel})
    return channel, [session.result("plugin.load", {"target": channel, "device": device, "chain": 1})["id"] for _ in range(2)]


def on_parallel(session, channel):
    return [row["id"] for row in session.result("rack.get_state", {"channel": channel})["chains"][1]["device_list"]]


def check_parallel_move(session, recorder):
    channel, (first, second) = parallel_pair(session)
    base = depth(session)
    wrong = [session.call("plugin.move", {"target": channel, "plugin": second, "position": 0, "chain": chain}) for chain in (0, 2)]
    wrong.append(session.call("plugin.move", {"target": channel, "plugin": second, "position": 0}))
    recorder.check("parallel-move: another chain's number, or none, is refused, with no step",
                   [[error_kind(reply) for reply in wrong], depth(session), on_parallel(session, channel)]
                   == [["invalid_args", "not_found", "invalid_args"], base, [first, second]], "%r" % (wrong,))
    moved = session.call("plugin.move", {"target": channel, "plugin": second, "position": 0, "chain": 1})
    after = on_parallel(session, channel)
    session.result("control.undo")
    recorder.check("parallel-move: with its chain's number it moves there, and undo moves it back",
                   [moved.get("ok"), after, on_parallel(session, channel)] == [True, [second, first], [first, second]],
                   "%r %r" % (moved, after))


def check_parallel_oop(session, recorder):
    channel, pair = parallel_pair(session)
    rows = [row for row in session.result("oop.get_state")["chains"] if row["id"] == channel]
    found = {row.get("chain"): [device.get("device") or device.get("id") for device in row["devices"]] for row in rows}
    recorder.check("parallel-oop: the parallel chain's devices are listed under its number", found.get(1) == pair, "%r" % (rows,))


def wave_file(folder, name, level):
    path = os.path.join(folder, name)
    with wave.open(path, "wb") as out:
        out.setnchannels(1)
        out.setsampwidth(2)
        out.setframerate(44100)
        out.writeframes(struct.pack("<64h", *[level if i < 32 else -level for i in range(64)]))
    return path


def wave_row(session, where):
    row = controller_knob(session, "wave") if "index" in where else knob(session, where["track"], where["param"])
    return [row.get("file"), row.get("value")]


def check_one_wave(session, recorder, command, where, user_shape, folder):
    """One LFO's wave file through set, replace, undo with the files gone, redo and the empty name."""
    first, second = wave_file(folder, "first.wav", 9000), wave_file(folder, "second.wav", 20000)
    recorder.check("wave-file: %s: none is chosen at first" % command, wave_row(session, where) == ["", 0], "%r" % wave_row(session, where))
    before = depth(session)
    reply = session.result(command, dict(where, file=first))
    recorder.check("wave-file: %s: the file and the user wave are chosen in one step" % command,
                   [wave_row(session, where), reply.get("previous"), depth(session)] == [[first, user_shape], "", before + 1], "%r" % reply)
    session.result(command, dict(where, file=second))
    again = session.result(command, dict(where, file=second))
    recorder.check("wave-file: %s: another replaces it, the same again is no step" % command,
                   [wave_row(session, where), again.get("changed"), depth(session)] == [[second, user_shape], False, before + 2], "%r" % again)
    os.remove(first)
    session.result("control.undo")
    back = wave_row(session, where)
    session.result("control.undo")
    none = wave_row(session, where)
    session.result("control.redo")
    recorder.check("wave-file: %s: undo and redo need no file" % command,
                   [back, none, wave_row(session, where)] == [[first, user_shape], ["", 0], [first, user_shape]], "%r" % [back, none])
    session.result(command, dict(where, file=""))
    recorder.check("wave-file: %s: an empty name takes the wave off and leaves the shape" % command,
                   wave_row(session, where) == ["", user_shape], "%r" % wave_row(session, where))
    text = os.path.join(folder, "text.wav")
    with open(text, "w", encoding="utf-8") as out:
        out.write("no audio")
    steps = depth(session)
    kinds = [error_kind(session.call(command, dict(where, file=path))) for path in (first, text, folder)]
    recorder.check("wave-file: %s: a missing file, no audio and a folder are refused" % command,
                   [kinds, depth(session)] == [["not_found", "invalid_args", "not_found"], steps], "%r" % kinds)
    session.result(command, dict(where, file=second))
    return second


def check_wave_file(session, recorder):
    track = keys_track(session)
    session.result("songcontroller.add")
    envelope = {"track": track, "param": "env.cut.lfo.wave"}
    with tempfile.TemporaryDirectory(prefix="zene-lfo-wave-") as folder:
        kept = check_one_wave(session, recorder, "songcontroller.wave_set", {"index": 0}, 7, folder)
        check_one_wave(session, recorder, "track.lfo_wave_set", envelope, 4, folder)
        others = [knob(session, track, "env.%s.lfo.wave" % name)["file"] for name in ("vol", "res")]
        recorder.check("wave-file: the other envelopes keep their own", others == ["", ""], "%r" % others)
        wrong = [error_kind(session.call("track.lfo_wave_set", {"track": track, "param": name, "file": kept})) for name in ("vol", "nothing")]
        wrong.append(error_kind(session.call("songcontroller.wave_set", {"index": 5, "file": kept})))
        recorder.check("wave-file: a knob that is no wave, no knob and no controller are refused",
                       wrong == ["invalid_args", "not_found", "not_found"], "%r" % wrong)
        project = os.path.join(folder, "waves.mmp")
        session.result("project.save", {"path": project})
        session.result("project.open", {"path": project})
        track = next(row["id"] for row in session.result("track.list")["tracks"] if row["name"] == "Keys")
        rows = [wave_row(session, {"index": 0}), wave_row(session, {"track": track, "param": "env.cut.lfo.wave"})]
        recorder.check("wave-file: a saved project keeps both", rows == [[kept, 7], [kept, 4]], "%r" % rows)


def check_empty_bus(session, recorder):
    bus = session.result("bus.create")["channel"]
    source = session.result("mixer.add_channel")["channel"]
    session.result("mixer.route_to", {"channel": source, "to": bus})
    reply = session.call("freeze.bus", {"channel": bus})
    recorder.check("empty-bus: the refusal says the song has nothing to render",
                   error_kind(reply) == "refused" and "no clips" in reply["error"]["message"], "%r" % (reply,))


CHECKS = {"drag": check_drag, "default": check_default, "choices": check_choices, "controller": check_controller,
          "parallel-move": check_parallel_move, "parallel-oop": check_parallel_oop,
          "wave-file": check_wave_file, "empty-bus": check_empty_bus}


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder = Recorder()
    transcript = H.Transcript()
    for name in argv[2:] or list(CHECKS):
        with H.start_instance(argv[1], workingdir=None) as instance:
            H.wait_for_socket(instance)
            client = H.connect(instance)
            H.wait_ready(instance, client, transcript)
            try:
                CHECKS[name](Session(client, transcript), recorder)
            except Exception as error:  # a reply without the field a check reads: a failure, not a crash of the run
                recorder.check("%s: the check ran to its end" % name, False, "%s: %s" % (type(error).__name__, error))
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("the knobs of the Rune device windows")
        return 1
    H.ok("the knobs of the Rune device windows (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
