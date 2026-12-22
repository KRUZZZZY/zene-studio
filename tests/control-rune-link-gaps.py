#!/usr/bin/env python3
"""The control-surface gaps the Rune engine link worked around (Q050-521, Rune E5).

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`):

 1. solo-apart-from-mute     track.list / track.get_state / track.overview / arrangement.get_state carry
                             muted_by_solo and muted_own beside an unchanged `muted`: a solo, a solo moved
                             to another track, its undo and redo, and the un-solo.
 2. loop-set-and-undo        transport.loop_get / loop_set: apply, read back, control.undo, control.redo.
 3. loop-refusals            an empty, inverted or argument-less loop_set is refused invalid_args, and the
                             loop is unchanged after it.
 4. clip-get-state           clip.get_state for a MIDI and an audio clip, agreeing with clip.list; an unknown
                             clip is not_found.
 5. clip-rename              clip.rename: apply, clip.list reads it, undo, redo.
 6. clip-move-to-track       clip.move with `track`: a MIDI and an audio clip move to a track of their type
                             and keep their id and state (fades, gain, transpose, envelope, warp markers,
                             notes, source); one undo puts each back, redo moves it again.
 7. clip-move-refusals       a track of another type, an unknown track and a malformed id are refused typed
                             and change nothing; clip.move without `track` replies exactly as it did.
 8. fractional-tempo         a fractional BPM is refused invalid_args by transport.set_tempo and by the tempo
                             map, and the tempo is unchanged: the engine's tempo is integer (NOT DONE,
                             docs/KNOWN-LIMITATIONS.md "Fractional tempo").
 9. project-changed-events   every new mutating command emitted the normal project_changed event.
10. loop-saved               the loop survives project.save + project.open in this instance.
11. loop-saved-serve-mode    ... and in a separate `zene --engine` instance.

Usage: control-rune-link-gaps.py <zene-binary>
Exit codes: 0 every check held; 1 a check failed (the app log is printed).
"""

from __future__ import annotations

import json
import math
import os
import struct
import sys
import time
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)

BAR = 192
WAV_RATE = 44100
WAV_FRAMES = 44100
LOOP = {"enabled": True, "start_ticks": 192, "end_ticks": 960}
KEPT = ("name", "length", "muted", "gain_db", "fade_in", "fade_out", "fade_in_shape", "fade_out_shape",
        "inverted", "transpose", "note_count", "path", "offset", "gain_envelope_points", "frames", "sample_rate",
        "kind")
MUTATIONS = ("transport.loop_set", "clip.rename", "clip.move")
AUDIO_NAME = "take one"  # a NAMED sample clip: SampleClip did not serialise its name before Q050-521


class Session:
    """One connection that keeps every project_changed line it reads beside the replies."""

    def __init__(self, instance):
        self.instance = instance
        self.client = H.connect(instance)
        H.wait_ready(instance, self.client, H.Transcript())
        self.last_id = 0
        self.events = []

    def call(self, command, args=None):
        self.last_id += 1
        line = json.dumps({"id": self.last_id, "cmd": command, "args": args or {}, "proto": 1})
        self.client.sock.sendall(line.encode("utf-8") + b"\n")
        while True:
            reply = json.loads(self.client._read_line(120.0).decode("utf-8"))  # noqa: SLF001 (the harness's reader)
            if "event" in reply:
                self.events.append(reply)
            elif reply.get("id") == self.last_id:
                return reply

    def result(self, command, args=None):
        reply = self.call(command, args)
        if reply.get("ok") is not True:
            raise AssertionError("%s %r failed: %r" % (command, args, reply.get("error")))
        return reply.get("result") or {}

    def refusal(self, command, args, kind):
        """Problems with a call that must be refused `kind`, with a message."""
        error = self.call(command, args).get("error") or {}
        if error.get("kind") != kind or not error.get("message"):
            return ["%s %r answered %r, expected a typed %s" % (command, args, error, kind)]
        return []


def write_wav(path):
    with wave.open(path, "wb") as handle:
        handle.setnchannels(1)
        handle.setsampwidth(2)
        handle.setframerate(WAV_RATE)
        frames = (int(12000 * math.sin(2 * math.pi * 220 * i / WAV_RATE)) for i in range(WAV_FRAMES))
        handle.writeframes(b"".join(struct.pack("<h", value) for value in frames))


def transpose(session, clip):
    """Transposes the clip by three semitones and returns what it then has: none in a build without Rubber Band."""
    reply = session.call("clip.set_transpose", {"clip": clip, "semitones": 3})
    if reply.get("ok") is True:
        return 3
    error = reply.get("error") or {}
    if error.get("kind") != "requires" or "Rubber Band" not in error.get("message", ""):
        raise AssertionError("clip.set_transpose failed: %r" % (error,))
    return 0


def build(session, directory):
    """Five tracks and two edited clips; returns the ids."""
    ids = {}
    for name, kind in (("A", "instrument"), ("B", "instrument"), ("C", "instrument"),
                       ("S1", "sample"), ("S2", "sample")):
        ids[name] = session.result("track.add", {"type": kind, "name": name})["id"]
    midi = session.result("clip.add", {"track": ids["A"], "position": 0, "length": 2 * BAR, "name": "riff"})["clip"]
    session.result("note.add_many", {"clip": midi, "notes": [
        {"key": 60 + step, "position": step * 48, "length": 24, "velocity": 90} for step in range(4)]})
    session.result("clip.set_mute", {"clip": midi, "muted": True})
    ids["wav"] = os.path.join(directory, "rune-link.wav")
    write_wav(ids["wav"])
    audio = session.result("clip.import_file", {"path": ids["wav"], "track": ids["S1"], "position": 0})["clip"]
    for command, args in (("clip.set_gain", {"gain_db": -6.0}), ("clip.set_fade", {"fade_in": 12, "fade_out": 12}),
                          ("clip.gain_envelope_set", {"points": [{"tick": 0, "gain_db": -3.0},
                                                                  {"tick": 24, "gain_db": 0.0}]}),
                          ("warp.add", {"source_frame": WAV_FRAMES // 2, "offset_ticks": 30}),
                          ("clip.rename", {"name": AUDIO_NAME})):
        session.result(command, dict(args, clip=audio))
    ids["transpose"] = transpose(session, audio)
    ids["midi"], ids["audio"] = midi, audio
    return ids


def state(session, clip):
    return session.result("clip.get_state", {"clip": clip})


def same(left, right):
    """Equal, with gains compared to 0.001 dB: the clip stores a linear gain and the file a dB figure."""
    if isinstance(left, float) or isinstance(right, float):
        return isinstance(left, (int, float)) and isinstance(right, (int, float)) and math.isclose(left, right, abs_tol=1e-3)
    return left == right


def differences(before, after, keys):
    return ["%s: %r -> %r" % (key, before.get(key), after.get(key)) for key in keys if not same(before.get(key), after.get(key))]


# ---------------------------------------------------------------------------
# 1. solo
# ---------------------------------------------------------------------------

# (muted, muted_by_solo, muted_own) for A, B, C; C carries its own mute throughout.
SOLO_STATES = {
    "none": {"A": (False, False, False), "B": (False, False, False), "C": (True, False, True)},
    "A": {"A": (False, False, False), "B": (True, True, False), "C": (True, True, True)},
    "B": {"A": (True, True, False), "B": (False, False, False), "C": (True, True, True)},
}


def solo_rows(session, ids):
    """Every report's (muted, muted_by_solo, muted_own) per track name, tagged by the report."""
    rows = {}
    listed = {t["id"]: t for t in session.result("track.list")["tracks"]}
    overview = {t["id"]: t for t in session.result("track.overview")["tracks"]}
    arranged = {t["id"]: t for t in session.result("arrangement.get_state")["tracks"]}
    for name in ("A", "B", "C"):
        single = session.result("track.get_state", {"track": ids[name]})
        for report, entry in (("track.list", listed[ids[name]]), ("track.get_state", single),
                              ("track.overview", overview[ids[name]]), ("arrangement.get_state", arranged[ids[name]])):
            rows[(report, name)] = (entry.get("muted"), entry.get("muted_by_solo"), entry.get("muted_own"))
    return rows


def solo_problems(session, ids, label):
    expected = SOLO_STATES[label.split(" ")[0]]
    return ["%s: %s %s reads %r, expected %r" % (label, report, name, got, expected[name])
            for (report, name), got in solo_rows(session, ids).items() if got != expected[name]]


def check_solo_apart_from_mute(session, ids):
    session.result("track.set_mute", {"track": ids["C"], "muted": True})
    problems = solo_problems(session, ids, "none")
    steps = (("track.set_solo", {"track": ids["A"], "solo": True}, "A soloed"), ("control.undo", None, "none (undo)"),
             ("control.redo", None, "A (redo)"), ("track.set_solo", {"track": ids["B"], "solo": True}, "B soloed"),
             ("track.set_solo", {"track": ids["B"], "solo": False}, "none (un-solo)"))
    for command, args, label in steps:
        session.result(command, args)
        problems += solo_problems(session, ids, label)
    return problems


# ---------------------------------------------------------------------------
# 2-3. the loop
# ---------------------------------------------------------------------------


def check_loop_set_and_undo(session, ids):
    problems = []
    original = session.result("transport.loop_get")
    applied = session.result("transport.loop_set", LOOP)
    for label, command, expected in (("apply", "transport.loop_get", LOOP), ("undo", "control.undo", original),
                                     ("redo", "control.redo", LOOP)):
        if command != "transport.loop_get":
            session.result(command)
        got = session.result("transport.loop_get")
        if got != expected:
            problems.append("after %s the loop reads %r, expected %r" % (label, got, expected))
    if applied != LOOP:
        problems.append("loop_set replied %r, expected %r" % (applied, LOOP))
    return problems


def check_loop_refusals(session, ids):
    before = session.result("transport.loop_get")
    problems = []
    for args in ({"start_ticks": 384, "end_ticks": 384}, {"start_ticks": 2000}, {"end_ticks": 100}, {},
                 {"start_ticks": -5, "end_ticks": 10}):
        problems += session.refusal("transport.loop_set", args, "invalid_args")
    after = session.result("transport.loop_get")
    if after != before:
        problems.append("a refused loop_set changed the loop: %r -> %r" % (before, after))
    return problems


# ---------------------------------------------------------------------------
# 4-5. clip.get_state, clip.rename
# ---------------------------------------------------------------------------

GET_STATE_EXPECTED = {
    "midi": {"kind": "midi", "track_type": "instrument", "note_count": 4, "path": None, "frames": None,
             "muted": True, "name": "riff"},
    "audio": {"kind": "audio", "track_type": "sample", "note_count": None, "sample_rate": WAV_RATE,
              "frames": WAV_FRAMES, "start_frame": 0, "reversed": False, "gain_db": -6.0, "fade_in": 12,
              "gain_envelope_points": 2, "name": AUDIO_NAME},
}


def listed_clip(session, clip):
    return next(c for c in session.result("clip.list")["clips"] if c["clip"] == clip)


def check_clip_get_state(session, ids):
    problems = []
    for which, expected in GET_STATE_EXPECTED.items():
        if which == "audio":
            expected = dict(expected, transpose=ids["transpose"])
        got = state(session, ids[which])
        problems += ["%s %s" % (which, d) for d in differences(expected, got, expected)]
        listed = listed_clip(session, ids[which])
        pairs = ((listed["name"], got["name"]), (listed["start"], got["position"]), (listed["length"], got["length"]),
                 (listed["kind"], got["kind"]), (listed["track"], got["track"]))
        problems += ["%s: clip.list and clip.get_state disagree: %r" % (which, pair) for pair in pairs if pair[0] != pair[1]]
    if state(session, ids["audio"]).get("path") != ids["wav"]:
        problems.append("the audio clip's path is %r, not the imported file %s" % (state(session, ids["audio"]).get("path"), ids["wav"]))
    problems += session.refusal("clip.get_state", {"clip": "clip-999999"}, "not_found")
    problems += session.refusal("clip.get_state", {"clip": "bogus"}, "invalid_args")
    return problems


def check_clip_rename(session, ids):
    problems = []
    session.result("clip.rename", {"clip": ids["midi"], "name": "verse"})
    for label, command, expected in (("apply", None, "verse"), ("undo", "control.undo", "riff"),
                                     ("redo", "control.redo", "verse")):
        if command:
            session.result(command)
        if listed_clip(session, ids["midi"])["name"] != expected:
            problems.append("after %s clip.list names the clip %r, expected %r"
                            % (label, listed_clip(session, ids["midi"])["name"], expected))
    session.result("clip.rename", {"clip": ids["midi"], "name": "riff"})
    return problems


# ---------------------------------------------------------------------------
# 6-7. clip.move to another track
# ---------------------------------------------------------------------------


def side_facts(session, clip, kind):
    """What clip.get_state does not report but a move must keep: warp markers, envelope points, notes."""
    if kind == "audio":
        points = session.result("clip.gain_envelope_get", {"clip": clip})["points"]
        return (session.result("warp.list", {"clip": clip})["marker_count"],
                [(p["tick"], round(p["gain_db"], 3)) for p in points])
    return [(n["key"], n["position"], n["length"]) for n in session.result("note.list", {"clip": clip})["notes"]]


def moved_problems(session, clip, before, facts, destination):
    after = state(session, clip)
    problems = ["kept field %s" % d for d in differences(before, after, KEPT)]
    if (after["track"], after["position"]) != (destination, 4 * BAR):
        problems.append("the clip is on %s at %s, expected %s at %d" % (after["track"], after["position"], destination, 4 * BAR))
    if side_facts(session, clip, before["kind"]) != facts:
        problems.append("the warp markers, envelope or notes changed in the move")
    return problems


def move_round_trip(session, clip, destination):
    before = state(session, clip)
    facts = side_facts(session, clip, before["kind"])
    reply = session.result("clip.move", {"clip": clip, "position": 4 * BAR, "track": destination})
    problems = [] if (reply.get("clip"), reply.get("previous_clip"), reply.get("track"), reply.get("from_track")) == (
        clip, clip, destination, before["track"]) else ["clip.move replied %r" % reply]
    problems += moved_problems(session, clip, before, facts, destination)
    session.result("control.undo")
    back = state(session, clip)
    problems += ["after undo %s" % d for d in differences(before, back, KEPT + ("track", "position"))]
    session.result("control.redo")
    problems += ["after redo: %s" % p for p in moved_problems(session, clip, before, facts, destination)]
    return problems


def check_clip_move_to_track(session, ids):
    problems = []
    for which, destination in (("midi", ids["B"]), ("audio", ids["S2"])):
        problems += ["%s: %s" % (which, p) for p in move_round_trip(session, ids[which], destination)]
    return problems


def check_sample_name_track_undo(session, ids):
    """A track checkpoint's undo brings a sample clip back WITH its name: a second clip moved over the named one's
    head trims it (the default overlap mode, trim - the engine keeps the remainder as a NEW clip), which checkpoints
    the whole track, and control.undo restores that track."""
    named = state(session, ids["audio"])
    other = session.result("clip.import_file", {"path": ids["wav"], "track": named["track"], "position": 0})["clip"]
    # Its tail covers the named clip's first 20 ticks: enough to trim it, not enough to swallow it.
    session.result("clip.move", {"clip": other, "position": named["position"] + 20 - state(session, other)["length"]})
    remainder = [c["name"] for c in session.result("clip.list", {"track": named["track"]})["clips"] if c["clip"] != other]
    problems = [] if remainder == [AUDIO_NAME] else ["after the trim the remainder is named %r, expected [%r]"
                                                     % (remainder, AUDIO_NAME)]
    session.result("control.undo")
    restored = state(session, ids["audio"])
    if (restored["name"], restored["position"], restored["length"]) != (AUDIO_NAME, named["position"], named["length"]):
        problems.append("after undo the clip reads %r, expected %r at %r"
                        % (restored["name"], AUDIO_NAME, named["position"]))
    session.result("control.undo")  # the second import
    return problems


def check_sample_name_saved(session, ids):
    """Runs after loop-saved, which saved the project and reopened it: the sample clip kept its name."""
    name = state(session, ids["audio"])["name"]
    return [] if name == AUDIO_NAME else ["after save and reopen the sample clip is named %r, expected %r" % (name, AUDIO_NAME)]


def clip_counts(session, ids):
    return {t["id"]: t["clip_count"] for t in session.result("arrangement.get_state")["tracks"] if t["id"] in ids.values()}


def check_clip_move_refusals(session, ids):
    problems = []
    before, counts = state(session, ids["midi"]), clip_counts(session, ids)
    for args, kind in (({"track": ids["S1"]}, "refused"), ({"track": "trk-999999"}, "not_found"),
                       ({"track": "bogus"}, "invalid_args")):
        problems += session.refusal("clip.move", dict(args, clip=ids["midi"], position=0), kind)
    session.result("track.set_locked", {"track": ids["C"], "locked": True})
    problems += session.refusal("clip.move", {"clip": ids["midi"], "position": 0, "track": ids["C"]}, "refused")
    session.result("track.set_locked", {"track": ids["C"], "locked": False})
    if state(session, ids["midi"]) != before or clip_counts(session, ids) != counts:
        problems.append("a refused clip.move changed the arrangement")
    plain = session.result("clip.move", {"clip": ids["midi"], "position": before["position"] + BAR})
    # `changes` is Q050-520's change report, which every structural clip edit carries; what a move
    # without 'track' must not carry is any of the cross-track fields (track, from_track, previous_clip).
    if sorted(set(plain) - {"changes"}) != ["clip", "position"] or plain["clip"] != ids["midi"]:
        problems.append("clip.move without 'track' replied %r, expected {clip, position} (and `changes`)" % plain)
    session.result("control.undo")
    return problems


# ---------------------------------------------------------------------------
# 8-9. fractional tempo, events
# ---------------------------------------------------------------------------


def check_fractional_tempo(session, ids):
    tempo = session.result("transport.get_state")["tempo"]
    problems = session.refusal("transport.set_tempo", {"bpm": 120.5}, "invalid_args")
    problems += session.refusal("transport.tempo_map_add", {"tick": 0, "bpm": 120.5}, "invalid_args")
    if session.result("transport.get_state")["tempo"] != tempo:
        problems.append("a refused fractional tempo changed the tempo")
    return problems


def check_project_changed_events(session, ids):
    for _ in range(3):
        session.result("control.ping")
        time.sleep(0.05)
    seen = {event.get("command") for event in session.events if event.get("event") == "project_changed"}
    return ["no project_changed event named %s" % command for command in MUTATIONS if command not in seen]


# ---------------------------------------------------------------------------
# 10-11. the loop in a saved project
# ---------------------------------------------------------------------------


def loop_save_problems(session, directory, label):
    path = os.path.join(directory, "loop-%s.mmp" % label)
    session.result("transport.loop_set", LOOP)
    session.result("project.save", {"path": path})
    session.result("project.new")
    if session.result("transport.loop_get") == LOOP:
        return ["%s: project.new kept the loop, so the reopen below would prove nothing" % label]
    session.result("project.open", {"path": path})
    got = session.result("transport.loop_get")
    return [] if got == LOOP else ["%s: the loop read %r after save and reopen, expected %r" % (label, got, LOOP)]


def check_loop_saved(session, ids):
    serve = os.environ.get("ZENE_HARNESS_ENGINE_SERVE") == "1"
    return loop_save_problems(session, session.instance.tmp, "serve" if serve else "application")


class EngineInstance(H.Instance):
    """Always `zene --engine`, whatever the environment says."""

    def argv(self):
        return [self.binary, "--config", self.config_path, "--control-socket", self.socket_path, "--engine"]


def check_loop_saved_serve_mode(session, ids):
    with EngineInstance(session.instance.binary) as engine:
        engine.spawn()
        return loop_save_problems(Session(engine), engine.tmp, "engine")


CHECKS = (
    ("solo-apart-from-mute", check_solo_apart_from_mute),
    ("loop-set-and-undo", check_loop_set_and_undo),
    ("loop-refusals", check_loop_refusals),
    ("clip-get-state", check_clip_get_state),
    ("clip-rename", check_clip_rename),
    ("clip-move-to-track", check_clip_move_to_track),
    ("clip-move-refusals", check_clip_move_refusals),
    ("sample-name-track-undo", check_sample_name_track_undo),
    ("fractional-tempo", check_fractional_tempo),
    ("project-changed-events", check_project_changed_events),
    ("loop-saved", check_loop_saved),
    ("sample-name-saved", check_sample_name_saved),
    ("loop-saved-serve-mode", check_loop_saved_serve_mode),
)


def run_check(name, check, session, ids):
    started = time.time()
    try:
        problems = check(session, ids)
    except (H.Timeout, AssertionError, OSError, ValueError, KeyError, StopIteration) as error:
        problems = ["%s: %s" % (type(error).__name__, error)]
    print("%s: %s (%.1fs)" % (name, "ok" if not problems else "FAILED", time.time() - started))
    return name, not problems, problems


def main(argv):
    if len(argv) != 2 or not os.path.exists(argv[1]):
        print("usage: control-rune-link-gaps.py <zene-binary>", file=sys.stderr)
        return 2
    with H.Instance(os.path.abspath(argv[1])) as instance:
        # The engine embeds audio imported from its temporary folder (a plug-in's drag file) instead of
        # referencing it; /tmp is that folder by default, and the test's files live under /tmp. A scratch
        # TMPDIR of its own makes the imported file an ordinary file reference, as a user's would be.
        instance.extra_env["TMPDIR"] = os.path.join(instance.tmp, "scratch")
        os.makedirs(instance.extra_env["TMPDIR"])
        instance.spawn()
        session = Session(instance)
        session.result("events.subscribe")
        ids = build(session, instance.tmp)
        results = [run_check(name, check, session, ids) for name, check in CHECKS]
        code = H.finish(results)
        if code != 0:
            instance.dump_log()
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv))
