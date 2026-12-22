#!/usr/bin/env python3
"""The MIDI paths of the engine on the test MIDI client, through the socket (D6, D7 and D8 of the Rune engine design):
no device, no port of the machine, no sound. Under ZENE_HARNESS_ENGINE_SERVE=1 the same against `zene --engine`.

 1. client        the instance runs the test client by name; its ports are listed; bytes that are no whole message, and
                  both commands under another client, are refused; midi.device_list names the clients of the build.
 2. learn         midi.learn_start maps the parameter named to the next control-change - one undo step, made by
                  controller.map - and ends; a note does not end it; cancel does; the mapped knob then follows the device.
 2b. own-knobs    a track's own knob is learned, mapped, unmapped and undone by id: of two tracks with one name, only the
                  one named is touched.
2b2. lfo-knobs    of two LFO controllers, a knob of the one named by `index` and `param` is learned, mapped, flagged,
                  unmapped and undone; the song's tempo is learned by name.
 2c. faders       a mixer channel's fader is mapped, one undo step.
 3. feedback      a mapped knob follows the device from end to end, and with feedback each move is written to the control's
                  output port (which output that is, is another matter: docs/KNOWN-LIMITATIONS.md, MIDI controller surfaces).
 4. step-input    a MIDI key is entered at the cursor of the clip that takes the keys, one undo step each, with the key's
                  velocity; `position` makes a rest and goes back; off, a key enters nothing.
 4b. step-chord   keys held together are one step and one undo, each with its own velocity; it goes in when the first is let
                  go, a new cursor meanwhile keeps it, and the later releases add nothing; a key struck again whose release
                  was lost starts a new step. note.step_input refuses velocities that do not match its keys.
 5. surface       a Mackie surface on the test ports: a fader moves the track's volume, the volume moves the fader.

Usage: control-midi-test-client.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import json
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

    def __init__(self, session, recorder, instance):
        self.session, self.recorder, self.instance = session, recorder, instance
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


def mapped_to(desk):
    """The control-change number of each mapping there is."""
    return [c.get("controller") for c in desk.session.result("controller.surface_state").get("controls") or []]


def check_own_knobs(desk):
    session = desk.session
    twin = session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})["id"]
    vol = lambda track: session.result("track.param_get", {"track": track, "param": "vol"}).get("value")  # noqa: E731
    session.result("midi.learn_start", {"track": twin, "param": "vol"})
    desk.play(0xB2, 30, 1)
    state = desk.until(lambda: session.result("midi.learn_get_state"), lambda s: s.get("learning") is False)
    desk.check("own-knobs: a track's own knob is learned", (state.get("last") or {}).get("controller") == 30, state)
    desk.check("own-knobs: a learned knob goes where the control that was moved stands", 1 < settled(desk, lambda: vol(twin)) < 2, vol(twin))
    desk.play(0xB2, 30, 127)
    moved = desk.until(lambda: vol(twin), lambda v: v is not None and v > 199)
    desk.check("own-knobs: the device moves that track's knob, not its namesake's", moved > 199 and vol(desk.track) == 100, [moved, vol(desk.track)])
    session.result("controller.map", {"track": desk.track, "param": "vol", "controller": 31, "channel": 3})
    session.result("controller.unmap", {"track": twin, "param": "vol"})
    rows = {r.get("controller"): [r.get("track"), r.get("param")] for r in session.result("controller.surface_state")["controls"]}
    desk.check("own-knobs: the list says whose knob each mapping is", rows == {31: [desk.track, "vol"]}, rows)
    left = mapped_to(desk)
    desk.check("own-knobs: unmapping one leaves its namesake mapped", left == [31], left)
    session.result("control.undo")
    session.result("control.undo")
    desk.check("own-knobs: undo leaves both knobs where they were", settled(desk, lambda: [vol(twin), vol(desk.track)]) == [200, 100], vol(twin))
    left = mapped_to(desk)
    desk.check("own-knobs: undo puts the one back and takes the other off", left == [30], left)
    check_flags(desk, twin)
    check_log_knob(desk)
    desk.play(0xB2, 30, 0)
    low = desk.until(lambda: vol(twin), lambda v: v is not None and v < 1)
    desk.check("own-knobs: and the device moves the right one again", low < 1 and vol(desk.track) == 100, [low, vol(desk.track)])


def settled(desk, read):
    """A value once the engine has rendered some periods with it."""
    time.sleep(0.2)
    return read()


def check_log_knob(desk):
    """A knob with a logarithmic scale is held, and taken over, where its value lies on the controller's travel."""
    session = desk.session
    where = {"track": desk.track, "param": "filter.cutoff"}
    cutoff = lambda: session.result("track.param_get", where).get("value")  # noqa: E731
    session.result("track.param_set", dict(where, value=1000))
    session.result("controller.map", dict(where, controller=40, channel=3))
    held = settled(desk, cutoff)
    desk.check("own-knobs: a mapped cutoff keeps its value", abs(held - 1000) <= 1, held)
    session.result("controller.map", dict(where, controller=40, channel=3, soft_takeover=True))
    mapped = [r for r in session.result("controller.surface_state")["controls"] if r.get("param") == where["param"]][0]
    armed = session.result("controller.soft_takeover", dict(where, enabled=True))
    desk.check("own-knobs: mapped with soft takeover, it waits at the same place", mapped.get("takeover_target") == armed.get("takeover_target"), mapped)
    at = armed.get("takeover_target", 0)
    desk.play(0xB2, 40, int(at * 127) - 20)
    desk.play(0xB2, 40, int(at * 127))
    near = desk.until(cutoff, lambda v: abs(v - 1000) > 1)
    desk.check("own-knobs: soft takeover takes it over near its value", 0.05 < at < 0.95 and 800 < near < 1200, [at, near])


def check_flags(desk, twin):
    """Soft takeover and LED feedback of one of two mappings that share a name, by its place."""
    session = desk.session
    session.result("controller.map", {"track": desk.track, "param": "vol", "controller": 31, "channel": 3})
    by_name = session.call("controller.soft_takeover", {"control": "Keys>Volume"})
    desk.check("own-knobs: a name two mappings share is refused", kind(by_name) == "refused", by_name)
    session.result("controller.soft_takeover", {"track": twin, "param": "vol", "enabled": True})
    session.result("controller.feedback", {"track": desk.track, "param": "vol", "enabled": True})
    rows = {r["track"]: [r["soft_takeover"], r["feedback"]] for r in session.result("controller.surface_state")["controls"]}
    desk.check("own-knobs: soft takeover and feedback reach the one that is meant", rows == {twin: [True, False], desk.track: [False, True]}, rows)
    session.result("controller.soft_takeover", {"track": twin, "param": "vol", "enabled": False})
    none = session.call("controller.feedback", {"track": twin, "param": "pan"})
    desk.check("own-knobs: a knob without a mapping is refused", kind(none) == "not_found", none)


def check_faders(desk):
    session = desk.session
    channel = session.result("mixer.add_channel").get("id") or session.result("mixer.get_state")["channels"][-1]["id"]
    fader = lambda: [c for c in session.result("mixer.get_state")["channels"] if c["id"] == channel][0]["volume"]  # noqa: E731
    session.result("controller.map", {"track": channel, "param": "volume", "controller": 32, "channel": 3})
    desk.play(0xB2, 32, 0)
    low = desk.until(fader, lambda v: v < 0.01)
    desk.check("faders: a mixer channel's fader is mapped too", low < 0.01, low)
    row = session.result("controller.surface_state")["controls"][0]
    desk.check("faders: and listed by its channel", [row.get("track"), row.get("param")] == [channel, "volume"], row)
    session.result("control.undo")
    left = mapped_to(desk)
    desk.check("faders: and is one undo step", left == [], left)
    wrong = session.call("controller.map", {"track": channel, "param": "width", "controller": 33})
    desk.check("faders: a channel's other settings are refused", kind(wrong) == "not_found", wrong)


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


def check_lfo_knobs(desk):
    """An LFO controller's own knob by `index` and `param`, one of two LFOs; and the song's tempo by name."""
    session = desk.session
    for _ in range(2):
        session.result("songcontroller.add")

    def speeds():
        rows = session.result("songcontroller.list").get("controllers", [])
        return [next(p["value"] for p in row["params"] if p["param"] == "speed") for row in rows]

    def mapped():
        rows = session.result("controller.surface_state").get("controls", [])
        return [[r.get("index"), r.get("param"), r.get("controller"), r.get("soft_takeover")] for r in rows]

    at = {"index": 1, "param": "speed"}
    was = speeds()
    learning = session.result("midi.learn_start", at)
    desk.play(0xB0, 30, 64)
    rows = desk.until(mapped, bool)
    desk.check("lfo-knobs: the knob of the LFO named is learned and listed by index and param", rows == [[1, "speed", 30, False]], [learning, rows])
    desk.play(0xB0, 30, 127)
    now = desk.until(speeds, lambda v: v[1] > was[1])
    desk.check("lfo-knobs: it follows the device, the other LFO does not", now[0] == was[0] and now[1] > was[1], [was, now])
    session.result("controller.soft_takeover", dict(at, enabled=True))
    desk.check("lfo-knobs: soft takeover takes the same address", mapped() == [[1, "speed", 30, True]], mapped())
    session.result("control.undo")
    session.result("controller.unmap", at)
    off = mapped()
    session.result("control.undo")
    desk.check("lfo-knobs: unmapped, and undo maps it again", [off, mapped()] == [[], [[1, "speed", 30, False]]], [off, mapped()])
    wrong = [kind(session.call("controller.map", dict(where, controller=5))) for where in
             ({"index": 7, "param": "speed"}, {"index": 0, "param": "nothing"})]
    own = kind(session.call("songcontroller.connect", {"index": 0, "param": "speed"}))
    desk.check("lfo-knobs: no such LFO, no such knob, and an LFO driving itself are refused",
               [wrong, own] == [["not_found", "not_found"], "refused"], [wrong, own])
    session.result("midi.learn_start", {"target": "Tempo"})
    desk.play(0xB0, 31, 10)
    desk.until(mapped, lambda rows: len(rows) == 2)
    desk.play(0xB0, 31, 127)
    tempo = desk.until(lambda: session.result("transport.get_state").get("tempo"), lambda v: v and v > 900)
    desk.check("lfo-knobs: the song's tempo is learned by name and follows", tempo and tempo > 900, tempo)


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


def check_step_chord(desk):
    session = desk.session
    clip = session.result("clip.add", {"track": desk.track, "position": 0, "length": 192}).get("clip")
    session.result("note.step_input_set", {"clip": clip, "enabled": True, "position": 0, "step": 24})
    before = desk.depth()
    desk.play(0x90, 67, 40, 0x90, 60, 110)
    time.sleep(0.3)
    desk.check("step-chord: nothing goes in while the keys are held", notes(desk, clip) == [], notes(desk, clip))
    session.result("note.step_input_set", {"clip": clip, "position": 48})
    desk.play(0x80, 60, 0)
    chord = sorted(desk.until(lambda: notes(desk, clip), lambda n: len(n) == 2))
    desk.check("step-chord: two keys held together are one step at the cursor, which moved on under them",
               [n[:3] for n in chord] == [[60, 48, 24], [67, 48, 24]], chord)
    desk.check("step-chord: each has its own velocity", len(chord) == 2 and chord[0][3] > chord[1][3] > 0, chord)
    desk.play(0x80, 67, 0)
    time.sleep(0.3)
    now = session.result("note.step_input_get")
    desk.check("step-chord: the last release adds nothing, and it was one undo step",
               [len(notes(desk, clip)), now.get("cursor"), desk.depth()] == [2, 72, before + 1], [now, desk.depth(), before])
    session.result("control.undo")
    desk.check("step-chord: one undo takes the chord back", notes(desk, clip) == [], notes(desk, clip))
    entered = session.result("note.step_input", {"clip": clip, "keys": [64, 60], "velocities": [30, 90], "position": 0})
    rows = sorted(notes(desk, clip))
    desk.check("step-chord: velocities go with the keys in the order given", [[n[0], n[3]] for n in rows] == [[60, 90], [64, 30]],
               [entered, rows])
    refused = [session.call("note.step_input", dict({"clip": clip}, **more)) for more in
               ({"keys": [60, 64], "velocities": [90]}, {"key": 60, "velocities": [90]}, {"keys": [60], "velocities": [201]})]
    desk.check("step-chord: velocities that do not match the keys, or are out of range, are refused and write nothing",
               [kind(r) for r in refused] == ["invalid_args"] * 3 and len(notes(desk, clip)) == 2, refused)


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


class Listener:
    """A second connection's `parameter_moved` events."""

    def __init__(self, instance):
        self.client = H.connect(instance)
        self.client.sock.sendall(b'{"id":1,"cmd":"events.subscribe","args":{},"proto":1}\n')
        self.moves = []

    def wait(self, done, seconds=3.0):
        deadline = time.time() + seconds
        while time.time() < deadline and not done(self.moves):
            try:
                line = json.loads(self.client._read_line(0.1).decode("utf-8"))  # noqa: SLF001 (the harness's reader)
            except (H.Timeout, OSError, ValueError):
                continue
            if line.get("event") == "parameter_moved":
                self.moves.append(line)
        return self.moves


def place(row):
    """Where a mapping or a move is: the owner, and the knob's or the device parameter's id."""
    return {k: row[k] for k in ("track", "param", "parameter") if k in row}


def moved_places(desk):
    """Three places a controller may move: a track's knob, a channel's fader, a parallel chain's device."""
    session = desk.session
    channel = session.result("mixer.add_channel").get("channel")
    session.result("rack.add_chain", {"channel": channel})
    effect = [d["id"] for d in session.result("plugin.list", {"kind": "effect"})["devices"] if d["name"] == "amplifier"][0]
    amp = session.result("plugin.load", {"target": channel, "device": effect, "chain": 1})["id"]
    return [{"track": desk.track, "param": "vol"}, {"track": channel, "param": "volume"}, {"track": channel, "parameter": amp + "/0"}]


def last_moves(moves):
    return {m["controller"]: [place(m), m["value"]] for m in moves}


def check_moves(desk):
    """What a controller moves is told to a front end, a device's on a parallel chain too."""
    ears = Listener(desk.instance)
    places = moved_places(desk)
    for number, where in enumerate(places):
        desk.session.result("controller.map", dict(where, controller=50 + number, channel=3))
    listed = [place(r) for r in desk.session.result("controller.surface_state")["controls"]]
    desk.check("moves: a parallel chain's device is mapped, and listed by its place", listed == places, listed)
    ears.wait(lambda m: len(m) >= 3, 1.0)
    depth = desk.depth()
    for number in range(3):
        desk.play(0xB2, 50 + number, 20)
        desk.play(0xB2, 50 + number, 127)
    want = {50: [places[0], 200], 51: [places[1], 2], 52: [places[2], 1]}
    ears.wait(lambda m: last_moves(m) == want)
    desk.check("moves: each move is an event, with whose it is and its value", last_moves(ears.moves) == want, last_moves(ears.moves))
    count = len(ears.moves)
    ears.wait(lambda m: False, 0.3)
    desk.check("moves: a controller at rest says nothing, and a move is no undo step", [len(ears.moves), desk.depth()] == [count, depth], ears.moves[count:])
    ears.client.close()


CHECKS = {"client": check_client, "moves": check_moves, "learn": check_learn, "own-knobs": check_own_knobs,
          "faders": check_faders, "lfo-knobs": check_lfo_knobs, "feedback": check_feedback, "step-input": check_step_input, "step-chord": check_step_chord,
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
            CHECKS[name](Desk(Session(client, transcript), recorder, instance))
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
