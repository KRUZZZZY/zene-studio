#!/usr/bin/env python3
"""Engine gaps the Rune UI lanes found (Q050-512..515, Wave 1 W1-W4), each proved through the socket.

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`). The
Dummy device's loopback cable (LMMS_DUMMY_LOOPBACK=1) feeds the engine's own output back to its input,
so a take records a tone a track plays: nothing is audible and nothing leaves the machine.

 1. take-undo-redo-save   clip.add, clip.set_record, a recording, clip.resize, control.undo x3, control.redo
                          x3: every redo answers redone:true, the clip is back at its fitted length holding the
                          take and disarmed, and project.save writes the clip WITH its audio (Q050-514 gap 3:
                          the third redo answered redone:false and the file had no <sampleclip>).
 2. take-render           render.render over that take, every other track muted, is not silent (gap 2).
 3. armed-clip-saved      a clip armed to record and not yet recorded is in the saved file (it was left out:
                          a clip's journalling is off while it is armed, and saveState skipped it).

Usage: control-rune-engine-gaps.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import array
import math
import os
import re
import sys
import time
import wave

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

LOOPBACK = {"LMMS_DUMMY_LOOPBACK": "1"}
BAR = 192
TAKE_SECONDS = 1.5


def wait_until(predicate, seconds=10.0):
    """Poll @a predicate until it holds or the budget runs out; its last value."""
    deadline = time.time() + seconds
    value = predicate()
    while not value and time.time() < deadline:
        time.sleep(0.1)
        value = predicate()
    return value


def sample_clips(path):
    """The <sampleclip ...> start tags of a saved .mmp file."""
    with open(path, encoding="utf-8", errors="replace") as handle:
        return re.findall(r"<sampleclip\b[^>]*>", handle.read())


def attr(tag, name):
    found = re.search(r'\b%s="([^"]*)"' % name, tag)
    return found.group(1) if found else None


def wav_rms(path):
    with wave.open(path) as handle:
        data = array.array("h", handle.readframes(handle.getnframes()))
    return math.sqrt(sum(s * s for s in data) / max(1, len(data))) / 32768.0


class Fixture:
    """A tone on an instrument track (the loopback's source) and an armed audio track to record it on."""

    def __init__(self, session):
        self.s = session
        tone = session.result("track.add", {"type": "instrument", "name": "Tone", "instrument": "tripleoscillator"})
        self.tone = tone.get("id")
        clip = session.result("clip.add", {"track": self.tone, "position": 0, "length": 4 * BAR})
        notes = [{"key": 69, "position": i * 48, "length": 44, "velocity": 100} for i in range(16)]
        session.result("note.add_many", {"clip": clip.get("id"), "notes": notes})
        session.result("transport.set_tempo", {"bpm": 120})
        self.vox = session.result("track.add", {"type": "sample", "name": "Vox"}).get("id")
        session.result("track.set_arm", {"track": self.vox, "armed": True, "input_channel": 0})

    def frames(self, clip):
        return self.s.result("clip.get_state", {"clip": clip}).get("frames") or 0

    def record_take(self, position=0):
        """clip.add + clip.set_record + one recording pass; the clip id (its take landed, or 0 frames)."""
        clip = self.s.result("clip.add", {"track": self.vox, "position": position, "length": BAR}).get("id")
        self.s.result("clip.set_record", {"clip": clip, "record": True})
        self.s.result("transport.seek", {"ticks": position})
        self.s.result("transport.record")
        time.sleep(TAKE_SECONDS)
        self.s.result("transport.stop")
        wait_until(lambda: self.frames(clip) > 0)
        return clip


def undo_then_redo(session, count):
    """@a count control.undo then as many control.redo; (all undos applied, all redos applied, the redos)."""
    undone = [session.result("control.undo").get("undone") for _ in range(count)]
    redone = [session.result("control.redo") for _ in range(count)]
    return undone == [True] * count, all(r.get("redone") is True for r in redone), (undone, redone)


def saved_take_tags(session, path, position):
    """The <sampleclip> tags project.save writes at @a position, or [] when the save failed."""
    saved = session.result("project.save", {"path": path})
    if not saved.get("saved"):
        return []
    return [t for t in sample_clips(path) if attr(t, "pos") == str(position)]


def check_take_undo_redo_save(session, recorder, instance, fixture):
    clip = fixture.record_take()
    taken = fixture.frames(clip)
    session.result("clip.resize", {"clip": clip, "length": 200})
    undid, redid, evidence = undo_then_redo(session, 3)
    recorder.check("take-undo-redo-save: three undos and three redos all apply", undid and redid,
                   "undone/redone=%r" % (evidence,))
    state = session.result("clip.get_state", {"clip": clip})
    fitted = state.get("length") == 200 and state.get("frames") == taken
    recorder.check("take-undo-redo-save: the clip is back fitted, holding the take", taken > 0 and fitted,
                   "taken=%r state=%r" % (taken, state))
    rearmed = session.result("clip.set_record", {"clip": clip, "record": False}).get("record_before")
    recorder.check("take-undo-redo-save: the redo left the clip disarmed", rearmed is False, "record_before=%r" % rearmed)
    tags = saved_take_tags(session, os.path.join(instance.workspace, "take.mmp"), 0)
    whole = len(tags) == 1 and attr(tags[0], "len") == "200" and len(attr(tags[0], "data") or "") > 1000
    recorder.check("take-undo-redo-save: project.save writes the clip with its audio", whole,
                   "tags=%r" % [t[:200] for t in tags])
    return clip


def check_take_render(session, recorder, instance, fixture):
    session.result("track.set_mute", {"track": fixture.tone, "muted": True})
    out = os.path.join(instance.workspace, "take.wav")
    rendered = session.result("render.render", {"out": out, "start_ticks": 0, "end_ticks": 200})
    rms = wav_rms(out) if os.path.exists(out) else 0.0
    recorder.check("take-render: render.render plays a take held only in the session", rms > 0.01,
                   "rms=%r reply=%r" % (rms, {k: rendered.get(k) for k in ("frames", "error")}))
    session.result("track.set_mute", {"track": fixture.tone, "muted": False})


def check_armed_clip_saved(session, recorder, instance, fixture):
    clip = session.result("clip.add", {"track": fixture.vox, "position": 8 * BAR, "length": BAR}).get("id")
    session.result("clip.set_record", {"clip": clip, "record": True})
    path = os.path.join(instance.workspace, "armed.mmp")
    session.result("project.save", {"path": path})
    tags = [t for t in sample_clips(path) if attr(t, "pos") == str(8 * BAR)]
    recorder.check("armed-clip-saved: a clip armed to record is in the saved file", len(tags) == 1,
                   "tags=%r" % tags)
    session.result("clip.set_record", {"clip": clip, "record": False})


CHECKS = [
    ("take-undo-redo-save", check_take_undo_redo_save),
    ("take-render", check_take_render),
    ("armed-clip-saved", check_armed_clip_saved),
]


def run_checks(binary, wanted):
    recorder = Recorder()
    transcript = H.Transcript()
    with H.start_instance(binary, workingdir=None, extra_env=LOOPBACK) as instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        session = Session(client, transcript)
        fixture = Fixture(session)
        for name, check in CHECKS:
            if not wanted or name in wanted:
                check(session, recorder, instance, fixture)
    return recorder, transcript


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder, transcript = run_checks(argv[1], set(argv[2:]))
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("Rune engine gaps")
        return 1
    H.ok("Rune engine gaps (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
