#!/usr/bin/env python3
"""The MIDI paths of the engine on the test MIDI client, through the socket (D6, D7 and D8 of the Rune engine design):
no device, no port of the machine, no sound. Under ZENE_HARNESS_ENGINE_SERVE=1 the same against `zene --engine`.

 1. client        the instance runs the test client by name; its ports are listed; bytes that are no whole message, and
                  both commands under another client, are refused; midi.device_list names the clients of the build.
 2. learn         midi.learn_start maps the parameter named to the next control-change - one undo step, made by
                  controller.map - and ends; a note does not end it; cancel does; the mapped knob then follows the device.
 3. feedback      a mapped knob follows the device from end to end, and with feedback each move is written to the control's
                  output port (which output that is, is another matter: docs/KNOWN-LIMITATIONS.md, MIDI controller surfaces).
 4. step-input    a MIDI key is entered at the cursor of the clip that takes the keys, one undo step each, with the key's
                  velocity; `position` makes a rest and goes back; off, a key enters nothing.
 5. surface       a Mackie surface on the test ports: a fader moves the track's volume, the volume moves the fader.

Usage: control-midi-test-client.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

TEST_CLIENT = "Test (in-process, no device)"
KEYBOARD, SURFACE, SYNTH = "Test keyboard", "Test surface", "Test synth"


class Desk:
    """One session with an instrument track, its MIDI input on the test keyboard, and the device's two ends."""

    def __init__(self, session, recorder):
        self.session, self.recorder = session, recorder
        track = session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})
        self.track = track.get("id") or track.get("track")
        session.result("midi.reconnect_set", {"port": self.track, "name": KEYBOARD})

    def check(self, name, passed, evidence):
        self.recorder.check(name, bool(passed), "%r" % (evidence,))

    def play(self, *data, port=KEYBOARD):
        return self.session.call("midi.test_inject", {"port": port, "bytes": list(data)})

    def sent(self, after=0):
        return self.session.result("midi.test_sent", {"after": after})

    def depth(self):
        return self.session.result("control.undo_depth").get("depth")

    def knob(self, name):
        return self.session.result("track.param_get", {"track": self.track, "param": name}).get("value")

    def until(self, read, held, seconds=5.0):
        """The first reading that satisfies `held`, or the last one: input is handled on the control thread's next turn."""
        deadline = time.time() + seconds
        value = read()
        while not held(value) and time.time() < deadline:
            time.sleep(0.05)
            value = read()
        return value


def kind(reply):
    return (reply.get("error") or {}).get("kind")


def check_client(desk):
    listed = desk.session.result("midi.device_list")
    desk.check("client: the instance runs it, by name, with its four ports",
               [listed.get("client"), listed.get("readable"), listed.get("writable")]
               == [TEST_CLIENT, [KEYBOARD, SURFACE], [SYNTH, SURFACE]], listed)
    clients = listed.get("clients") or []
    desk.check("client: midi.device_list names the build's clients, and not the test one",
               any(name.startswith("Dummy") for name in clients) and TEST_CLIENT not in clients, clients)
    wrong = [desk.play(), desk.play(60, 100), desk.play(0x90, 60), desk.play(0x90, 60, 200), desk.play(0xF0, 1, 0xF7),
             desk.play(0x90, 60, 100, port="Nowhere")]
    desk.check("client: what is not whole messages for one of its inputs is refused",
               [kind(reply) for reply in wrong] == ["invalid_args"] * 6, wrong)
    two = desk.play(0x90, 60, 100, 0x80, 60, 0)
    desk.check("client: two messages in one call are two", (two.get("result") or {}).get("messages") == 2, two)


def check_learn(desk):
    session = desk.session
    before = desk.depth()
    started = session.result("midi.learn_start", {"track": desk.track, "parameter": "inst/0"})
    desk.check("learn: it waits for the parameter named, and arming is no undo step",
               started.get("learning") is True and started.get("control") and desk.depth() == before, started)
    desk.play(0x90, 60, 100, 0x80, 60, 0)
    desk.check("learn: a note does not end it", session.result("midi.learn_get_state").get("learning") is True, "")
    desk.play(0xB2, 21, 64)
    state = desk.until(lambda: session.result("midi.learn_get_state"), lambda s: s.get("learning") is False)
    desk.check("learn: the next control-change is the mapping, and the learn ends",
               state.get("learning") is False and state.get("last") == {"control": started.get("control"), "channel": 3, "controller": 21},
               state)
    desk.check("learn: the mapping is one undo step", desk.depth() == before + 1, [before, desk.depth()])
    mapped = session.result("controller.surface_state").get("controls") or []
    desk.check("learn: it is the mapping controller.surface_state shows",
               [m.get("control") or m.get("name") for m in mapped] == [started.get("control")], mapped)
    session.result("control.undo")
    desk.check("learn: control.undo takes it off", not session.result("controller.surface_state").get("controls"), "")
    session.result("midi.learn_start", {"target": started.get("control")})
    cancelled = session.result("midi.learn_cancel")
    desk.play(0xB0, 30, 64)
    time.sleep(0.2)
    desk.check("learn: cancelled, the next control-change maps nothing",
               cancelled.get("cancelled") is True and not session.result("controller.surface_state").get("controls"), cancelled)
    wrong = session.call("midi.learn_start", {"target": "no such knob"})
    desk.check("learn: an unknown parameter is refused", kind(wrong) == "not_found", wrong)


def check_feedback(desk):
    session = desk.session
    session.result("midi.learn_start", {"track": desk.track, "parameter": "inst/0", "feedback": True})
    desk.play(0xB0, 7, 127)
    state = desk.until(lambda: session.result("midi.learn_get_state"), lambda s: s.get("learning") is False)
    where = {"target": desk.track, "plugin": "inst", "index": 0}

    def value():
        return (session.result("plugin.param_get", where).get("parameter") or {}).get("value")

    desk.play(0xB0, 7, 0)
    low = desk.until(value, lambda v: v == 0)
    desk.play(0xB0, 7, 127)
    high = desk.until(value, lambda v: v == 200)
    desk.check("feedback: the mapped knob follows the device from end to end", [low, high] == [0, 200], [low, high, state])

    def writes():
        rows = session.result("controller.surface_state").get("controls") or [{}]
        return rows[0].get("output_events_written", -1)

    before = writes()
    desk.play(0xB0, 7, 64)
    desk.check("feedback: each move is written to the control's output port once", desk.until(writes, lambda n: n > before) == before + 1,
               [before, writes()])


def notes(desk, clip):
    return [[n.get("key"), n.get("position"), n.get("length"), n.get("velocity")]
            for n in desk.session.result("note.list", {"clip": clip}).get("notes", [])]


def check_step_input(desk):
    session = desk.session
    clip = session.result("clip.add", {"track": desk.track, "position": 0, "length": 192}).get("clip")
    armed = session.result("note.step_input_set", {"clip": clip, "enabled": True, "position": 24, "step": 24})
    desk.check("step-input: the clip takes the keys, a new step sets the length with it",
               [armed.get(k) for k in ("enabled", "cursor", "step", "length")] == [True, 24, 24, 24], armed)
    before = desk.depth()
    desk.play(0x90, 60, 100, 0x80, 60, 0)
    first = desk.until(lambda: notes(desk, clip), lambda n: len(n) == 1)
    session.result("note.step_input_set", {"clip": clip, "position": 72})  # a rest: on by one step from 48
    desk.play(0x90, 64, 50, 0x80, 64, 0)
    both = desk.until(lambda: notes(desk, clip), lambda n: len(n) == 2)
    desk.check("step-input: a key is entered at the cursor, and `position` made a rest between two",
               [n[:3] for n in both] == [[60, 24, 24], [64, 72, 24]], both)
    desk.check("step-input: a harder key is a louder note", len(both) == 2 and both[0][3] > both[1][3] > 0, both)
    desk.check("step-input: each key is one undo step", desk.depth() == before + 2, [before, desk.depth(), first])
    session.result("control.undo")
    now = session.result("note.step_input_get")
    desk.check("step-input: undo takes one key's note back and leaves the cursor",
               len(notes(desk, clip)) == 1 and [now.get("clip"), now.get("cursor"), now.get("enabled")] == [clip, 96, True], now)
    session.result("note.step_input_set", {"clip": clip, "enabled": False})
    desk.play(0x90, 67, 100, 0x80, 67, 0)
    time.sleep(0.3)
    desk.check("step-input: off, a key enters nothing", len(notes(desk, clip)) == 1, notes(desk, clip))


def check_surface(desk):
    session = desk.session
    connected = session.result("surface.mcu_connect", {"input": SURFACE, "output": SURFACE, "bank": 0})
    tracks = [t for t in session.result("track.list").get("tracks", []) if t.get("type") in ("instrument", "sample")]
    first = tracks[0]["id"] if tracks else ""

    def volume():
        return session.result("track.param_get", {"track": first, "param": "vol"}).get("value")

    was = volume()
    desk.play(0xE0, 0, 0, port=SURFACE)
    low = desk.until(volume, lambda v: v is not None and v < 1)
    desk.check("surface: its first fader moves the first track's volume", low is not None and low < 1 <= was, [was, low, connected])
    after = desk.sent().get("sent", 0)
    session.result("track.param_set", {"track": first, "param": "vol", "value": 100})
    moved = desk.until(lambda: [m for m in desk.sent(after).get("messages", []) if m["port"] == SURFACE and m["bytes"][0] == 0xE0],
                       bool)
    desk.check("surface: and the volume moves the fader to mid travel, 100 of 0 to 200",
               moved and moved[-1]["bytes"] == [0xE0, 0, 0x40], moved)


CHECKS = {"client": check_client, "learn": check_learn, "feedback": check_feedback, "step-input": check_step_input,
          "surface": check_surface}


def run(binary, name, recorder, transcript):
    instance = H.Instance(binary, audiodev=H.DUMMY_DEVICE, autosave=False,
                          extra_xml='  <audioengine audiodev="%s" mididev="%s"/>' % (H.DUMMY_DEVICE, TEST_CLIENT))
    with open(instance.config_path) as handle:  # one <audioengine> element: the harness's own is replaced by the one above
        config = handle.read()
    with open(instance.config_path, "w") as handle:
        handle.write(config.replace('  <audioengine audiodev="%s"/>\n' % H.DUMMY_DEVICE, "", 1))
    instance.spawn()
    with instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        try:
            CHECKS[name](Desk(Session(client, transcript), recorder))
        except Exception as error:  # a reply without the field a check reads: a failure, not a crash of the run
            recorder.check("%s: the check ran to its end" % name, False, "%s: %s" % (type(error).__name__, error))


def check_refused_elsewhere(binary, recorder, transcript):
    with H.start_instance(binary, workingdir=None) as instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        session = Session(client, transcript)
        replies = [session.call("midi.test_inject", {"bytes": [0xF8]}), session.call("midi.test_sent")]
        recorder.check("client: under another client both commands are refused", [kind(r) for r in replies] == ["refused"] * 2,
                       "%r" % (replies,))


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder = Recorder()
    transcript = H.Transcript()
    for name in argv[2:] or list(CHECKS):
        run(argv[1], name, recorder, transcript)
        if name == "client":
            check_refused_elsewhere(argv[1], recorder, transcript)
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("the test MIDI client")
        return 1
    H.ok("the test MIDI client (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
