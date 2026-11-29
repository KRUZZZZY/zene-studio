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
 4. first-save-undo-truth after a FIRST save (by design reversible:false) control.undo_depth says can_undo:false
                          with undo_refused_by "project.save", journal_can_undo:true, and control.undo refuses
                          irreversible (Q050-512 gap 1: can_undo said true).
 5. save-undo-modified    undo of a later save restores the previous file and leaves the session modified:true
                          (gap 2: it said modified:false with file and session different).
 6. redo-after-track-add  track.add, track.rename, undo x2, redo x2: the same trk-<n> comes back and the rename
                          is redone (the redo built a new track, so the rename's redo was skipped; gap 2's lost
                          redo step).
 7. save-extension        project.save {path:"b.txt"} answers the file it wrote (b.txt.mmpz), its bytes, and
                          requested_path; the session's file is that file (gap 3).
 8. arm-keeps-file        track.set_arm {file:<existing>} is refused `refused` and leaves the file's bytes alone;
                          with overwrite:true it arms (Q050-514 gap 1: the file was silently truncated).
 9. readback-locks-loops  clip.get_state / clip.list report locked, track_locked, loop_ticks; track.get_state and
                          track.list report a track's locked (W2: no read reported them).
10. readback-sends        mixer.get_state reports each send's pan and enabled (W3).
11. readback-points       automation.get_state reports each point's curve and bend (W2).
12. readback-notes        note.list reports slide and lyric (W4).
13. readback-devices      dsp.get_state reports a device's delta switch and plugin_name (W3, Q050-515).
14. readback-surface      controller.surface_state names a mapped control: display_name, track, parameter (W3).
15. settings-undo-clean   undoing a preference (settings.set) leaves the project unmodified (W6).
16. channel-eq-refuses    mixer.channel_eq refuses an out-of-range band (invalid_args) instead of clamping (W3).
18. mode-set-undo         automation.mode_set records one undo step (control.undo puts the mode back), and a request
                          for the mode in force records none (W2: it emitted project_changed with no step).
19. events-take-transport a second, subscribed connection hears `transport` (playing, then stopped) and
                          `take_landed` (clip, frames > 0) for a recording, without polling (Q050-514 gap 4, W1).
21. groove-noop          groove.quantize that moves nothing leaves no undo step; one that moves a note leaves
                          one (W4: the note commands' no-ops left none, groove.quantize's did).
22. undo-history-enum     project.set_undo_history's `setting` is a schema enum: on, off, default (W5).
20. recent-after-save     project.save records the file as a recent project: after saving to two files,
                          project.recent lists the first (Q050-512 gap 4: always empty in serve mode).
17. serve-interface       in a separate `zene --engine` instance: every command the GUI layer refuses without the
                          main window (src/gui's noInterface() ids, scanned) declares requires ["interface"], and the
                          W1/W6 ones answer `requires` (W1, W6: they declared nothing).

Usage: control-rune-engine-gaps.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import array
import json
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


def check_first_save_undo_truth(session, recorder, instance, fixture):
    session.result("track.add", {"type": "sample", "name": "First save"})
    session.result("project.save", {"path": os.path.join(instance.workspace, "first.mmp")})
    depth = session.result("control.undo_depth")
    truthful = depth.get("can_undo") is False and depth.get("journal_can_undo") is True
    recorder.check("first-save-undo-truth: can_undo is false and names the save", truthful
                   and depth.get("undo_refused_by") == "project.save", "undo_depth=%r" % depth)
    refused = session.typed_error("control.undo")
    recorder.check("first-save-undo-truth: control.undo refuses it, as can_undo said", refused.get("kind") == "irreversible",
                   "error=%r" % refused)


def check_save_undo_modified(session, recorder, instance, fixture):
    path = os.path.join(instance.workspace, "first.mmp")
    session.result("track.rename", {"track": fixture.vox, "name": "Vox two"})
    session.result("project.save", {"path": path})
    undone = session.result("control.undo")
    state = session.result("project.get_state")
    recorder.check("save-undo-modified: undo of a save restores the file and marks the session modified",
                   undone.get("restored_by") == "project.restore_revision" and state.get("modified") is True,
                   "undo=%r modified=%r" % (undone.get("restored_by"), state.get("modified")))


def check_redo_after_track_add(session, recorder, instance, fixture):
    added = session.result("track.add", {"type": "instrument", "name": "Before"}).get("id")
    session.result("track.rename", {"track": added, "name": "After"})
    undid, redid, evidence = undo_then_redo(session, 2)
    state = session.result("track.get_state", {"track": added})
    recorder.check("redo-after-track-add: the same track comes back with its rename redone",
                   undid and redid and state.get("name") == "After", "state=%r undo/redo=%r" % (state, evidence))


def check_save_extension(session, recorder, instance, fixture):
    bare = os.path.join(instance.workspace, "b.txt")
    saved = session.result("project.save", {"path": bare})
    written = bare + ".mmpz"
    state = session.result("project.get_state")
    honest = saved.get("file") == written and saved.get("requested_path") == bare and (saved.get("bytes") or 0) > 0
    recorder.check("save-extension: project.save names the file it wrote", honest and os.path.exists(written),
                   "reply=%r" % {k: saved.get(k) for k in ("file", "bytes", "requested_path", "error")})
    recorder.check("save-extension: the session's file is the file written", state.get("file") == written,
                   "file=%r" % state.get("file"))


def check_arm_keeps_file(session, recorder, instance, fixture):
    session.result("track.set_arm", {"track": fixture.vox, "armed": False})
    path = os.path.join(instance.workspace, "keep-me.wav")
    with open(path, "wb") as handle:
        handle.write(b"precious" * 128)
    refused = session.typed_error("track.set_arm", {"track": fixture.vox, "armed": True, "file": path})
    with open(path, "rb") as handle:
        kept = handle.read() == b"precious" * 128
    recorder.check("arm-keeps-file: arming onto an existing file is refused and the file is untouched",
                   refused.get("kind") == "refused" and kept, "error=%r kept=%r" % (refused, kept))
    armed = session.result("track.set_arm", {"track": fixture.vox, "armed": True, "file": path, "overwrite": True})
    recorder.check("arm-keeps-file: overwrite:true arms onto it", armed.get("armed") is True, "reply=%r" % armed)
    session.result("track.set_arm", {"track": fixture.vox, "armed": False})


def find_dicts(value, predicate):
    """Every dict inside @a value (recursively) that @a predicate accepts."""
    found = []
    if isinstance(value, dict):
        found += [value] if predicate(value) else []
        for item in value.values():
            found += find_dicts(item, predicate)
    elif isinstance(value, list):
        for item in value:
            found += find_dicts(item, predicate)
    return found


def first(items):
    return items[0] if items else {}


def clip_lock_and_loop(session, track, clip):
    """clip.get_state and the clip's clip.list row, after clip.set_loop 96 and clip.set_locked."""
    session.result("clip.set_loop", {"clip": clip, "length": 96})
    session.result("clip.set_locked", {"clip": clip, "locked": True})
    state = session.result("clip.get_state", {"clip": clip})
    listed = first([c for c in session.result("clip.list", {"track": track}).get("clips") or [] if c.get("clip") == clip])
    session.result("clip.set_locked", {"clip": clip, "locked": False})
    return state, listed


def check_readback_locks_loops(session, recorder, instance, fixture):
    track = session.result("track.add", {"type": "instrument", "name": "Locks"}).get("id")
    clip = session.result("clip.add", {"track": track, "position": 0, "length": 384}).get("id")
    state, listed = clip_lock_and_loop(session, track, clip)
    both = [(r.get("locked"), r.get("loop_ticks")) for r in (state, listed)]
    recorder.check("readback-locks-loops: clip.get_state and clip.list report the lock and the loop",
                   both == [(True, 96)] * 2, "state=%r listed=%r" % (state, listed))
    session.result("track.set_locked", {"track": track, "locked": True})
    got = session.result("track.get_state", {"track": track})
    row = first([t for t in session.result("track.list").get("tracks") or [] if t.get("id") == track])
    recorder.check("readback-locks-loops: track.get_state and track.list report the track's lock",
                   [got.get("locked"), row.get("locked")] == [True, True], "state=%r row=%r" % (got, row))
    session.result("track.set_locked", {"track": track, "locked": False})


def check_readback_sends(session, recorder, instance, fixture):
    source = session.result("mixer.add_channel").get("channel")
    target = session.result("mixer.add_channel").get("channel")
    session.result("mixer.send_to", {"channel": source, "to": target, "amount": 0.5})
    session.result("mixer.send_pan", {"channel": source, "to": target, "pan": -0.5})
    session.result("mixer.send_enable", {"channel": source, "to": target, "enabled": False})
    sends = [s for c in session.result("mixer.get_state").get("channels") or [] if c.get("id") == source
             for s in c.get("sends") or [] if s.get("to") == target]
    send = first(sends)
    recorder.check("readback-sends: mixer.get_state reports the send's pan and switch",
                   send.get("pan") == -0.5 and send.get("enabled") is False, "send=%r" % send)


def check_readback_points(session, recorder, instance, fixture):
    track = session.result("track.add", {"type": "instrument", "name": "Auto", "instrument": "tripleoscillator"}).get("id")
    session.result("automation.add_point", {"track": track, "parameter": "inst/0", "ticks": 0, "value": 0.5})
    session.result("automation.add_point", {"track": track, "parameter": "inst/0", "ticks": 192, "value": 0.2})
    session.result("automation.set_curve", {"track": track, "parameter": "inst/0", "ticks": 0, "curve": "bend", "bend": 0.25})
    points = find_dicts(session.result("automation.get_state", {"track": track}), lambda d: d.get("ticks") == 0 and "out_tangent" in d)
    point = first(points)
    recorder.check("readback-points: automation.get_state reports the point's curve and bend",
                   point.get("curve") == "bend" and abs((point.get("bend") or 0) - 0.25) < 1e-6, "point=%r" % point)


def check_readback_notes(session, recorder, instance, fixture):
    track = session.result("track.add", {"type": "instrument", "name": "Notes"}).get("id")
    clip = session.result("clip.add", {"track": track, "position": 0, "length": 192}).get("id")
    session.result("note.add", {"clip": clip, "key": 60, "position": 0, "length": 48})
    note = first(session.result("note.list", {"clip": clip}).get("notes") or []).get("note")
    session.result("note.slide_set", {"clip": clip, "note": note, "slide": True})
    session.result("note.lyrics", {"clip": clip, "text": "la"})
    row = first(session.result("note.list", {"clip": clip}).get("notes") or [])
    recorder.check("readback-notes: note.list reports slide and lyric", row.get("slide") is True and row.get("lyric") == "la",
                   "row=%r" % row)


def load_builtin_effect(session, target):
    """The fx-<n> of the first loadable built-in effect on @a target, or None."""
    listed = session.result("plugin.list", {"kind": "effect", "loadable_only": True}).get("devices") or []
    builtin = [d.get("id") for d in listed if d.get("format") == "builtin"] or [d.get("id") for d in listed]
    for device in builtin[:5]:
        fx = (session.call("plugin.load", {"target": target, "device": device}).get("result") or {}).get("id")
        if fx:
            return fx
    return None


def check_readback_devices(session, recorder, instance, fixture):
    fx = load_builtin_effect(session, fixture.tone)
    session.result("plugin.delta", {"target": fixture.tone, "plugin": fx, "on": True})
    devices = find_dicts(session.result("dsp.get_state", {"target": fixture.tone}), lambda d: d.get("id") == fx and "delta" in d)
    entry = first(devices)
    recorder.check("readback-devices: dsp.get_state reports the delta switch and the plug-in's own name",
                   entry.get("delta") is True and bool(entry.get("plugin_name")),
                   "fx=%r entry=%r" % (fx, {k: entry.get(k) for k in ("id", "delta", "plugin_name", "display_name")}))
    session.result("plugin.delta", {"target": fixture.tone, "plugin": fx, "on": False})


def check_readback_surface(session, recorder, instance, fixture):
    session.result("controller.map", {"controller": 7, "channel": 2, "track": fixture.tone, "parameter": "inst/0"})
    controls = session.result("controller.surface_state").get("controls") or []
    mapped = first([c for c in controls if c.get("parameter") == "inst/0"])
    recorder.check("readback-surface: a mapped control is named and addressed",
                   bool(mapped.get("display_name")) and mapped.get("track") == fixture.tone, "controls=%r" % controls)


def check_settings_undo_clean(session, recorder, instance, fixture):
    session.result("project.save", {"path": os.path.join(instance.workspace, "prefs.mmp")})
    session.result("settings.set", {"key": "ui/smoothscroll", "value": "1"})
    undone = session.result("control.undo")
    state = session.result("project.get_state")
    recorder.check("settings-undo-clean: undoing a preference leaves the project unmodified",
                   undone.get("undone") is True and state.get("modified") is False, "undo=%r modified=%r" % (undone, state.get("modified")))


def check_channel_eq_refuses(session, recorder, instance, fixture):
    channel = session.result("mixer.add_channel").get("channel")
    refused = session.typed_error("mixer.channel_eq", {"channel": channel, "low": 30})
    state = session.result("mixer.channel_eq", {"channel": channel})
    recorder.check("channel-eq-refuses: an out-of-range band is refused and nothing changes",
                   refused.get("kind") == "invalid_args" and state.get("low") == 0, "error=%r state=%r" % (refused, state))


def automation_mode(session, track):
    entry = first(find_dicts(session.result("automation.get_state", {"track": track}),
                             lambda d: d.get("id") == "inst/0" and "mode" in d))
    return entry.get("mode")


def check_mode_set_undo(session, recorder, instance, fixture):
    track = session.result("track.add", {"type": "instrument", "name": "Modes", "instrument": "tripleoscillator"}).get("id")
    before = automation_mode(session, track)
    depth = session.result("control.undo_depth").get("depth")
    session.result("automation.mode_set", {"track": track, "parameter": "inst/0", "mode": "latch"})
    stepped = session.result("control.undo_depth").get("depth")
    session.result("automation.mode_set", {"track": track, "parameter": "inst/0", "mode": "latch"})
    again = session.result("control.undo_depth").get("depth")
    undone = session.result("control.undo")
    recorder.check("mode-set-undo: one step per change, none for a no-op, and undo restores the mode",
                   [stepped - depth, again - stepped] == [1, 0] and undone.get("undone") is True
                   and automation_mode(session, track) == before, "depths=%r undo=%r mode=%r before=%r" % (
                       (depth, stepped, again), undone, automation_mode(session, track), before))


class EventWatcher:
    """A second connection, subscribed to events, read on demand."""

    def __init__(self, instance):
        self.client = H.connect(instance)
        self.events = []
        self.client.sock.sendall(b'{"id":1,"cmd":"events.subscribe","args":{},"proto":1}\n')
        self.drain(lambda: False, 2.0)

    def drain(self, done, seconds):
        """Reads lines until @a done() holds or @a seconds pass; True when it held."""
        deadline = time.time() + seconds
        while time.time() < deadline and not done():
            try:
                line = json.loads(self.client._read_line(0.2).decode("utf-8"))  # noqa: SLF001 (the harness's reader)
            except (H.Timeout, OSError, ValueError):
                continue
            if "event" in line:
                self.events.append(line)
        return done()

    def named(self, name):
        return [e for e in self.events if e.get("event") == name]


def check_events_take_transport(session, recorder, instance, fixture):
    watcher = EventWatcher(instance)
    clip = fixture.record_take(position=24 * BAR)
    landed = lambda: [e for e in watcher.named("take_landed") if e.get("clip") == clip]  # noqa: E731
    stopped = lambda: "stopped" in [e.get("state") for e in watcher.named("transport")]  # noqa: E731
    watcher.drain(lambda: bool(landed()) and stopped(), 10.0)
    states = [e.get("state") for e in watcher.named("transport")]
    take = first(landed())
    recorder.check("events-take-transport: the take lands as an event, with its frames",
                   (take.get("frames") or 0) > 0 and take.get("track") == fixture.vox, "take=%r" % take)
    started = states.index("playing") if "playing" in states else len(states)
    recorder.check("events-take-transport: the transport's start and stop are events", "stopped" in states[started:],
                   "states=%r" % states)
    watcher.client.close()


def check_recent_after_save(session, recorder, instance, fixture):
    one = os.path.join(instance.workspace, "recent-one.mmp")
    session.result("project.save", {"path": one})
    session.result("project.save", {"path": os.path.join(instance.workspace, "recent-two.mmp")})
    listed = json.dumps(session.result("project.recent"))
    recorder.check("recent-after-save: a saved file is listed by project.recent", "recent-one.mmp" in listed, "recent=%s" % listed[:400])


def check_groove_noop(session, recorder, instance, fixture):
    track = session.result("track.add", {"type": "instrument", "name": "Groove"}).get("id")
    clip = session.result("clip.add", {"track": track, "position": 0, "length": 192}).get("id")
    session.result("note.add", {"clip": clip, "key": 60, "position": 0, "length": 24})
    session.result("note.add", {"clip": clip, "key": 62, "position": 50, "length": 24})
    depth = lambda: session.result("control.undo_depth").get("depth")  # noqa: E731
    before = depth()
    session.result("groove.quantize", {"clip": clip, "grid": 48})
    moved = depth()
    session.result("groove.quantize", {"clip": clip, "grid": 48})
    recorder.check("groove-noop: a quantize that moves a note is one step, a no-op none",
                   [moved - before, depth() - moved] == [1, 0], "depths=%r" % ((before, moved, depth()),))


def check_undo_history_enum(session, recorder, instance, fixture):
    listed = {c.get("id"): c for c in session.result("control.commands_list").get("commands") or []}
    setting = ((listed.get("project.set_undo_history") or {}).get("args_schema") or {}).get("properties", {}).get("setting", {})
    recorder.check("undo-history-enum: the setting's values are a schema enum",
                   sorted(setting.get("enum") or []) == ["default", "off", "on"], "setting=%r" % setting)


CHECKS = [
    ("take-undo-redo-save", check_take_undo_redo_save),
    ("take-render", check_take_render),
    ("armed-clip-saved", check_armed_clip_saved),
    ("first-save-undo-truth", check_first_save_undo_truth),
    ("save-undo-modified", check_save_undo_modified),
    ("redo-after-track-add", check_redo_after_track_add),
    ("save-extension", check_save_extension),
    ("arm-keeps-file", check_arm_keeps_file),
    ("readback-locks-loops", check_readback_locks_loops),
    ("readback-sends", check_readback_sends),
    ("readback-points", check_readback_points),
    ("readback-notes", check_readback_notes),
    ("readback-devices", check_readback_devices),
    ("readback-surface", check_readback_surface),
    ("settings-undo-clean", check_settings_undo_clean),
    ("channel-eq-refuses", check_channel_eq_refuses),
    ("mode-set-undo", check_mode_set_undo),
    ("events-take-transport", check_events_take_transport),
    ("recent-after-save", check_recent_after_save),
    ("groove-noop", check_groove_noop),
    ("undo-history-enum", check_undo_history_enum),
]

SERVE_REFUSED = ("window.get_state", "window.undo_history", "window.command_palette", "shortcuts.list", "app.about",
                 "window.fullscreen", "task.show")
INTERFACE_REFUSALS = (r'noInterface\(QStringLiteral\("([a-z_.]+)"\)', r'noArranger\(QStringLiteral\("([a-z_.]+)"\)',
                      r"command '([a-z_.]+)' requires an interface")


def interface_ids_in_source():
    """The command ids src/gui refuses without the main window, as its source spells them."""
    root = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "src", "gui")
    ids = set()
    for directory, _dirs, files in os.walk(root):
        for name in (f for f in files if f.endswith(".cpp")):
            with open(os.path.join(directory, name), encoding="utf-8", errors="replace") as handle:
                text = handle.read()
            for pattern in INTERFACE_REFUSALS:
                ids.update(re.findall(pattern, text))
    return ids


def undeclared_interface_commands(session):
    listed = {c.get("id"): c for c in session.result("control.commands_list").get("commands") or []}
    wanted = interface_ids_in_source()
    return wanted, sorted(i for i in wanted if "interface" not in (listed.get(i) or {}).get("requires", []))


def check_serve_interface(session, recorder):
    wanted, undeclared = undeclared_interface_commands(session)
    recorder.check("serve-interface: every command refused without the main window declares it",
                   len(wanted) > 40 and not undeclared, "scanned=%d undeclared=%r" % (len(wanted), undeclared))
    answers = {c: session.typed_error(c) for c in SERVE_REFUSED}
    wrong = {c: e for c, e in answers.items() if e.get("kind") != "requires" or "interface" not in e.get("message", "")}
    recorder.check("serve-interface: the W1/W6 commands answer `requires` an interface in serve mode", not wrong,
                   "wrong=%r" % wrong)


def run_serve_checks(binary, recorder, transcript):
    previous = os.environ.get("ZENE_HARNESS_ENGINE_SERVE")
    os.environ["ZENE_HARNESS_ENGINE_SERVE"] = "1"
    try:
        with H.start_instance(binary, workingdir=None) as instance:
            H.wait_for_socket(instance)
            client = H.connect(instance)
            H.wait_ready(instance, client, transcript)
            check_serve_interface(Session(client, transcript), recorder)
    finally:
        if previous is None:
            os.environ.pop("ZENE_HARNESS_ENGINE_SERVE")
        else:
            os.environ["ZENE_HARNESS_ENGINE_SERVE"] = previous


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
    if not wanted or "serve-interface" in wanted:
        run_serve_checks(binary, recorder, transcript)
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
