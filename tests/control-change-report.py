#!/usr/bin/env python3
"""Q050-520: replies and project_changed events name what changed - a client keeps a track without rereading it.

Drives a real `zene` over two connections. The editor keeps a model of the arrangement's clips built ONLY from the
`changes` object of its replies; the subscriber keeps a second model built ONLY from the `changes` of the
project_changed events it receives. A scripted session - moves over neighbours in trim mode (a delete and a split),
crossfade and free overlap, ripple, split, delete (and its dry run), duplicate, undo and redo - runs, and at each
checkpoint and at the end both models are compared with clip.list: zero differences. Also proved: the reply's and the
event's `changes` are the same object; a dry run carries none; a 200-clip ripple's event, measured, stays within the
16 KiB event bound (and the bound's fallback is honest); and Part A's reproduction (a coalesced run of moves whose
fourth move deletes its neighbour) undoes to exactly the state before the run, naming clip.move for six commands, and
the undos after it name clip.add. Passes the same way under ZENE_HARNESS_ENGINE_SERVE=1 (zene --engine).

Usage: QT_QPA_PLATFORM=offscreen python3 tests/control-change-report.py <zene>
Exit code 0 only when every check passed.
"""

import json
import sys
import time

import control_socket_harness as H

MAX_EVENT_BYTES = 16 * 1024  # ControlEventHub::MaxEventLineBytes
REPORTING = {"clip.add", "clip.move", "clip.split", "clip.delete", "clip.duplicate", "control.undo", "control.redo"}


def check(condition, text):
    if not condition:
        raise AssertionError(text)
    print("ok: " + text)


class Line(H.Client):
    """One connection; event lines are kept (raw, for their size) apart from the replies."""

    def __init__(self, path):
        super().__init__(path)
        self.counter = 5000
        self.events = []

    def request(self, cmd, args=None):
        self.counter += 1
        wire = json.dumps({"id": self.counter, "cmd": cmd, "args": args or {}, "proto": 1}, separators=(",", ":"))
        self.sock.sendall(wire.encode() + b"\n")
        while True:
            raw = self._read_line(120.0)
            line = json.loads(raw.decode())
            if "event" in line:
                self.events.append((len(raw.rstrip(b"\n")), line))
            elif line.get("id") == self.counter:
                return line
            else:
                raise AssertionError("unexpected line: %r" % (line,))

    def ok(self, cmd, args=None):
        answer = self.request(cmd, args)
        if answer.get("ok") is not True:
            raise AssertionError("%s %r failed: %r" % (cmd, args, answer))
        return answer["result"]

    def settle(self):
        """Every event already queued has arrived: the instance flushes them before these pings' replies."""
        for _ in range(3):
            self.ok("control.ping")
            time.sleep(0.05)


def apply(model, changes):
    """The only way either model changes: what a `changes` object says."""
    for clip in changes["removed"]:
        model.pop(clip, None)
    for clip, state in changes.get("states", {}).items():
        model[clip] = (state[0], state[1], state[2])


def actual(editor):
    clips = editor.ok("clip.list", {"limit": 10000})["clips"]
    return {c["clip"]: (c["track"], c["start"], c["length"]) for c in clips}


class Session:
    def __init__(self, editor, subscriber):
        self.editor = editor
        self.subscriber = subscriber
        self.by_reply = {}
        self.by_event = {}
        self.replies = []  # (command, changes) in call order

    def do(self, cmd, args=None):
        result = self.editor.ok(cmd, args)
        if cmd in REPORTING:
            if "changes" not in result:
                raise AssertionError("%s answered no changes: %r" % (cmd, result))
            apply(self.by_reply, result["changes"])
            self.replies.append((cmd, result["changes"]))
        return result

    def consume_events(self):
        self.subscriber.settle()
        for _size, event in self.subscriber.events:
            if event.get("event") == "project_changed" and "changes" in event:
                apply(self.by_event, event["changes"])
        self.subscriber.events = []

    def compare(self, label):
        self.consume_events()
        truth = actual(self.editor)
        for name, model in (("reply", self.by_reply), ("event", self.by_event)):
            diff = {k: (model.get(k), truth.get(k)) for k in set(model) | set(truth) if model.get(k) != truth.get(k)}
            check(not diff, "%s: the %s model matches clip.list (%d clips) - differences %r" % (label, name, len(truth), diff))


def modes(editor, overlap, ripple):
    editor.ok("arrangement.modes", {"overlap": overlap, "ripple": ripple})


def clip_of(result):
    return result.get("clip") or result.get("id")


def own(s, track):
    return {k: v for k, v in actual(s.editor).items() if v[0] == track}


def part_a_run(s, track):
    """Two clips, then a coalesced run of six moves whose fourth lands on the neighbour (trim deletes it)."""
    modes(s.editor, "trim", "off")
    a = clip_of(s.do("clip.add", {"track": track, "position": 0, "length": 192}))
    b = clip_of(s.do("clip.add", {"track": track, "position": 768, "length": 192}))
    before = own(s, track)
    for position in (96, 192, 480, 768, 800, 1200):
        moved = s.do("clip.move", {"clip": a, "position": position})["changes"]
        if position == 768:
            check((moved["removed"], moved["modified"]) == ([b], [a]),
                  "the move onto the neighbour names it removed and the moved clip modified: %r" % (moved,))
    s.compare("after the coalesced run over a neighbour")
    return a, b, before


def check_part_a(s, track):
    """The Q050-520 reproduction, through the session so both models follow it."""
    a, b, before = part_a_run(s, track)
    undone = s.do("control.undo")
    named = (undone["undone_command"], undone["undone_commands"], "unrecorded_edit" in undone)
    check(named == ("clip.move", 6, False), "one undo names the coalesced run (clip.move, 6 commands): %r" % (named,))
    check(own(s, track) == before, "the undo restored exactly the state before the run: %r" % (before,))
    check((undone["changes"]["created"], undone["changes"]["modified"]) == ([b], [a]),
          "the undo's changes name the neighbour created and the moved clip modified: %r" % (undone["changes"],))
    s.compare("after the undo of the run")
    for _ in range(2):
        again = s.do("control.undo")
        check((again["undone_command"], "unrecorded_edit" in again) == ("clip.add", False),
              "the next undo names clip.add, not an unrecorded edit: %r" % (again["undone_command"],))
    s.compare("after undoing both adds")
    for _ in range(3):
        check(s.do("control.redo")["redone"] is True, "redo replays the next step")
    s.compare("after redoing the adds and the run")
    return a


def scripted_session(s, track):
    modes(s.editor, "trim", "off")
    c = clip_of(s.do("clip.add", {"track": track, "position": 1536, "length": 192}))
    d = clip_of(s.do("clip.add", {"track": track, "position": 3072, "length": 384}))
    e = clip_of(s.do("clip.add", {"track": track, "position": 4608, "length": 192}))
    # A move into the middle of a longer clip: trim splits it, the piece under the moved clip is deleted and the
    # right-hand piece is a NEW clip - the changes must name all three.
    split = s.do("clip.move", {"clip": c, "position": 3168})["changes"]
    check(len(split["created"]) == 1 and d in split["modified"] and c in split["modified"],
          "a move into a longer clip names the trimmed clip, the moved clip and the new right-hand piece: %r" % (split,))
    s.compare("trim split")
    modes(s.editor, "crossfade", "off")
    s.do("clip.move", {"clip": e, "position": 4500})
    s.compare("crossfade")
    modes(s.editor, "free", "track")
    rippled = s.do("clip.move", {"clip": c, "position": 2000})["changes"]
    check(len(rippled["modified"]) >= 2, "a ripple names every clip it shifted: %r" % (rippled,))
    s.compare("ripple")
    modes(s.editor, "trim", "off")
    halves = s.do("clip.split", {"clip": d, "position": 3100})
    check(halves["changes"]["created"] == [halves["right"]] and halves["changes"]["modified"] == [halves["left"]],
          "a split names the new right half created and the left half modified: %r" % (halves["changes"],))
    preview = s.editor.ok("clip.delete", {"clip": e, "dry_run": True})
    check("changes" not in preview, "a dry run carries no changes (it changed nothing, and cannot say what it would)")
    s.do("clip.delete", {"clip": e})
    s.do("clip.duplicate", {"clip": d})
    s.compare("split, delete, duplicate")
    modes(s.editor, "trim", "track")
    s.do("clip.move", {"clip": d, "position": 2900})
    s.compare("trim with ripple")
    for _ in range(3):
        s.do("control.undo")
    s.compare("three undos")
    for _ in range(2):
        s.do("control.redo")
    s.do("control.undo")
    s.compare("redo, redo, undo")
    modes(s.editor, "trim", "off")


def check_reply_equals_event(s, track):
    """The same object travels on both: replay one edit and compare."""
    s.consume_events()
    clip = clip_of(s.do("clip.add", {"track": track, "position": 9600, "length": 96}))
    reply = s.replies[-1][1]
    s.subscriber.settle()
    events = [e for _n, e in s.subscriber.events if e.get("command") == "clip.add"]
    check(len(events) == 1 and events[0]["changes"] == reply, "the event's changes are the reply's: %r" % (events,))
    check(reply["created"] == [clip], "clip.add names the clip it made")
    s.consume_events()


def check_large_ripple(s, editor):
    """200 clips on one track, then a move with ripple that shifts all of them: the event's size, measured."""
    track = editor.ok("track.add", {"type": "instrument"}).get("id")
    for i in range(200):
        s.do("clip.add", {"track": track, "position": 192 * (2 * i + 1), "length": 192})
    s.compare("200 clips added")
    modes(editor, "free", "track")
    first = sorted((v[1], k) for k, v in actual(editor).items() if v[0] == track)[0][1]
    changes = s.do("clip.move", {"clip": first, "position": 96})["changes"]
    check(len(changes["modified"]) == 200, "the ripple names all 200 clips modified (%d)" % len(changes["modified"]))
    s.subscriber.settle()
    sized = [(n, e) for n, e in s.subscriber.events if e.get("command") == "clip.move"]
    check(len(sized) == 1, "one event for the ripple move")
    size, event = sized[0]
    print("measure: a 200-clip ripple's project_changed line is %d bytes (bound %d); states %s" % (
        size, MAX_EVENT_BYTES, "omitted" if event["changes"].get("states_omitted") else "carried"))
    check(size <= MAX_EVENT_BYTES, "the event stays within the bound")
    check("states" in event["changes"] and len(event["changes"]["states"]) == 200,
          "the 200-clip ripple's event carries every clip's new state (no reread needed)")
    s.compare("200-clip ripple")
    modes(editor, "trim", "off")


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    with H.start_instance(argv[1]) as instance:
        probe = H.connect(instance)
        H.wait_ready(instance, probe, None)
        probe.close()
        editor, subscriber = Line(instance.socket_path), Line(instance.socket_path)
        subscriber.ok("events.subscribe", {"queue_limit": 4096})
        s = Session(editor, subscriber)
        s.by_reply = actual(editor)
        s.by_event = dict(s.by_reply)
        track = editor.ok("track.add", {"type": "instrument"}).get("id")
        check_part_a(s, track)
        scripted_session(s, track)
        check_reply_equals_event(s, track)
        check_large_ripple(s, editor)
        s.compare("end")
        editor.ok("control.quit", {"save": False})
    print("PASS")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
