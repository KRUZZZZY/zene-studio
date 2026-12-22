#!/usr/bin/env python3
"""What the third Rune engine lane added for the front end, each proved through the socket (the earlier lists are
tests/control-rune-engine-gaps.py, -gaps2.py and -gaps3.py; the design is docs/050-features/RUNE-ENGINE-GAPS.md).

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`). Dummy
audio, a throwaway HOME, nothing audible, nothing beyond the machine. Every check runs in its own instance.

 1. routing-unchanged    track.set_routing to the mode a folder has records nothing: the next control.undo takes back
                         the last real change (it recorded an inverse with no journal step).
 2. announcements-read   view.announcements without 'level' reports the level and writes nothing.
 3. track-payload        project.copy_tracks answers a payload project.paste_tracks takes: a track with its notes is
                         pasted from it in one undo step; text that is no payload is refused and pastes nothing.
 4. window-params        track.param_* reach the pages of the instrument window: filter, envelopes and LFOs, chord,
                         arpeggio, MIDI, tuning; a selector names its choices; every write is one undo step, also a
                         MIDI port's receive switch, whose model keeps no checkpoint.
 5. pattern-devices      clip.list and plugin.* reach a Pattern Editor track by its id: its clip per pattern, its
                         instrument's parameters, an effect loaded, set, undone.
 6. controller-order     songcontroller.rename and songcontroller.move: one undo step each, none when unchanged, a
                         connection keeps its controller across a move and a save.
 7. favorites            browser.favorites_add / _remove / _list on the file browser's list; browser.query {hidden}.
 8. scope-and-peak       mixer.meters carries the post-fader peak; meter.scope answers a channel's newest stereo frames
                         and its correlation while it plays, and lets go of the channel.

Usage: control-rune-engine-lane3.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, load_audible_instrument, report_results  # noqa: E402

SYNTH = "tripleoscillator"


def depth(session):
    return session.result("control.undo_depth").get("depth")


def held(*facts):
    """Every fact of one check holds (a check is one statement; its facts are listed, not chained)."""
    return all(facts)


def refused(reply, kind, text=""):
    error = reply.get("error") or {}
    return held(reply.get("ok") is False, error.get("kind") == kind, text in error.get("message", ""))


def track_id(reply):
    return reply.get("id") or reply.get("track")


def add_synth(session, name):
    return track_id(session.result("track.add", {"type": "instrument", "name": name, "instrument": SYNTH}))


def track_names(session):
    return [t.get("name") for t in session.result("track.list").get("tracks", [])]


def check_routing_unchanged(session, recorder, _instance):
    """A folder set to the mode it has: no step, no record, and the undo after it is the last real change's."""
    folder = track_id(session.result("track.add", {"type": "folder", "name": "F"}))
    session.result("track.rename", {"track": folder, "name": "Drums"})
    before = depth(session)
    reply = session.call("track.set_routing", {"track": folder, "routing": False})
    recorder.check("routing-unchanged: it is answered with the mode and leaves no undo step",
                   held(reply.get("ok") is True, depth(session) == before), "%r" % (reply,))
    undone = session.call("control.undo")
    recorder.check("routing-unchanged: control.undo takes back the rename before it",
                   held(undone.get("ok") is True, "F" in track_names(session)), "%r %r" % (undone, track_names(session)))


def check_announcements_read(session, recorder, _instance):
    """The level can be read, and reading it is no edit."""
    before = depth(session)
    first = session.call("view.announcements")
    recorder.check("announcements-read: without 'level' it reports one and leaves no undo step",
                   held(first.get("ok") is True, (first.get("result") or {}).get("level") in ("all", "errors", "off"),
                        depth(session) == before), "%r" % (first,))
    session.result("view.announcements", {"level": "errors"})
    recorder.check("announcements-read: it reads back what was written",
                   session.result("view.announcements").get("level") == "errors", "")


def check_track_payload(session, recorder, _instance):
    """Tracks travel as text: no clipboard is needed, on this instance or the other."""
    keys = add_synth(session, "Keys")
    clip = session.result("clip.add", {"track": keys, "position": 0, "length": 192}).get("clip")
    session.result("note.add", {"clip": clip, "key": 61, "position": 24, "length": 24})
    copied = session.result("project.copy_tracks", {"tracks": [keys]})
    payload = copied.get("payload") or ""
    recorder.check("track-payload: project.copy_tracks answers the tracks as one line of text",
                   held(copied.get("copied") == 1, len(payload) > 100, "\n" not in payload), "%r" % (sorted(copied),))
    session.result("project.new")
    count, before = len(track_names(session)), depth(session)
    pasted = session.result("project.paste_tracks", {"payload": payload})
    tracks = [t["id"] for t in session.result("track.list").get("tracks", []) if t.get("name") == "Keys"] + [""]
    clips = session.result("clip.list", {"track": tracks[0]}).get("clips") or [{}]
    notes = session.result("note.list", {"clip": clips[0].get("clip")}).get("notes") or [{}]
    recorder.check("track-payload: another project gets the track with its clip and note",
                   [notes[0].get("key"), notes[0].get("position"), len(track_names(session))] == [61, 24, count + 1],
                   "%r %r" % (pasted, notes))
    session.result("control.undo")
    recorder.check("track-payload: one undo step takes it out again",
                   [len(track_names(session)), depth(session)] == [count, before], "%r" % (track_names(session),))
    bad = [session.call("project.paste_tracks", {"payload": text}) for text in ("", "nonsense", payload[:-40], "AAAAAAAA")]
    recorder.check("track-payload: text that is no payload is refused and pastes nothing",
                   held(all(refused(r, "invalid_args", "payload") for r in bad), len(track_names(session)) == count),
                   "%r" % (bad,))


PAGES = {
    "filter.": ["enabled", "type", "cutoff", "q"],
    "chord.": ["enabled", "type", "range"],
    "arp.": ["enabled", "type", "range", "repeats", "cycle", "skip", "miss", "time", "gate", "direction", "mode"],
    "midi.in.": ["enabled", "channel", "velocity"],
    "midi.out.": ["enabled", "channel", "velocity", "note", "program", "bank_msb", "bank_lsb"],
    "tuning.": ["enabled", "scale", "keymap", "range_import"],
}
ENVELOPE = ["predelay", "attack", "hold", "decay", "sustain", "release", "amount", "lfo.predelay", "lfo.attack",
            "lfo.speed", "lfo.amount", "lfo.wave", "lfo.x100", "lfo.env_amount"]
PAGES.update({"env.%s." % target: ENVELOPE for target in ("vol", "cut", "res")})


def knobs(session, track):
    return {row.get("param"): row for row in session.result("track.param_list", {"track": track}).get("params", [])}


def value_of(session, track, name):
    return session.result("track.param_get", {"track": track, "param": name}).get("value")


def check_one_write(session, track, name, value):
    """A write reads back, is one undo step, and undo and redo move it. The facts, in that order."""
    was, before = value_of(session, track, name), depth(session)
    session.result("track.param_set", {"track": track, "param": name, "value": value})
    facts = [abs(value_of(session, track, name) - value) < 1e-4, depth(session) == before + 1]
    session.result("control.undo")
    facts.append(value_of(session, track, name) == was)
    session.result("control.redo")
    facts.append(abs(value_of(session, track, name) - value) < 1e-4)
    return facts


WRITES = {"filter.enabled": 1, "filter.type": 2, "filter.cutoff": 900, "env.vol.attack": 0.5, "env.cut.lfo.wave": 1,
          "env.res.amount": -0.25, "chord.type": 3, "arp.enabled": 1, "arp.time": 250, "arp.mode": 1,
          "midi.in.enabled": 1, "midi.in.channel": 3, "midi.out.program": 9, "midi.base_velocity": 100,
          "tuning.enabled": 1}


def check_window_params(session, recorder, instance):
    """The instrument window's other pages are the track's knobs too."""
    keys = add_synth(session, "Keys")
    check_window_list(session, recorder, keys)
    failed = {}
    for name, value in WRITES.items():
        # Without a MIDI device the engine opens a new track's input by itself, and writing 1 again is no step.
        turned = name == "midi.in.enabled" and value_of(session, keys, name) == value
        facts = check_one_write(session, keys, name, 0 if turned else value)
        if not all(facts):
            failed[name] = facts
    recorder.check("window-params: each write reads back and is one step that undo and redo move", failed == {},
                   "[reads back, one step, undone, redone]: %r" % (failed,))
    outside = session.call("track.param_set", {"track": keys, "param": "env.vol.sustain", "value": 7})
    recorder.check("window-params: a value outside the range is refused", refused(outside, "invalid_args", "outside"),
                   "%r" % (outside,))
    check_window_saved(session, recorder, os.path.join(instance.tmp, "pages.mmp"))


def check_window_list(session, recorder, keys):
    """Every page's knobs are in the list, a selector with the names of its choices."""
    listed = knobs(session, keys)
    missing = [prefix + name for prefix, names in PAGES.items() for name in names if prefix + name not in listed]
    recorder.check("window-params: track.param_list names every knob of every page", missing == [], "%r" % (missing,))
    arp = listed.get("arp.direction", {})
    recorder.check("window-params: a selector names its choices, a knob has none",
                   held(len(arp.get("choices") or []) == arp.get("max", -1) + 1, "choices" not in listed.get("arp.gate", {})),
                   "%r" % (arp,))


def check_window_saved(session, recorder, path):
    """The project file holds what was written (a MIDI switch is saved with its port's connections, so it is left out)."""
    session.result("project.save", {"path": path})
    session.result("project.new")
    session.result("project.open", {"path": path})
    again = [t["id"] for t in session.result("track.list").get("tracks", []) if t.get("name") == "Keys"] + [""]
    listed = knobs(session, again[0])
    lost = [name for name, value in WRITES.items() if name != "midi.in.enabled"
            and abs(listed.get(name, {}).get("value", 1e9) - value) > 1e-3]
    recorder.check("window-params: save and open keep what was written", lost == [], "%r" % (lost,))


def plugin_knob(session, where):
    return session.result("plugin.param_get", where).get("parameter") or {}


def check_pattern_devices(session, recorder, _instance):
    """A Pattern Editor track's clips and devices answer to its id, as a song track's do."""
    kick = session.result("pattern.track_add", {"name": "Kick", "instrument": SYNTH}).get("track")
    clips = session.call("clip.list", {"track": kick})
    recorder.check("pattern-devices: clip.list answers its clips, and the arrangement's list leaves them out",
                   held(clips.get("ok") is True, len((clips.get("result") or {}).get("clips") or []) >= 1,
                        kick not in [c.get("track") for c in session.result("clip.list").get("clips", [])]),
                   "%r" % (clips,))
    where = {"target": kick, "plugin": "inst", "index": 0}
    listed = plugin_knob(session, where)
    low, high, was = (listed.get(k, 0) for k in ("min", "max", "value"))
    wanted = low if was != low else high
    before = depth(session)
    written = session.call("plugin.param_set", dict(where, value=wanted))
    recorder.check("pattern-devices: its instrument's parameter is read and written, one undo step",
                   held(written.get("ok") is True, plugin_knob(session, where).get("value") == wanted,
                        depth(session) == before + 1), "%r %r" % (listed, written))
    session.result("control.undo")
    recorder.check("pattern-devices: control.undo writes it back",
                   plugin_knob(session, where).get("value") == was, "")
    device = next((d["id"] for d in session.result("plugin.list", {"kind": "effect"}).get("devices", [])
                   if d.get("name") == "amplifier"), "")
    loaded = session.result("plugin.load", {"target": kick, "device": device})
    state = session.result("dsp.get_state", {"target": kick})
    session.result("control.undo")
    after = session.result("dsp.get_state", {"target": kick})
    recorder.check("pattern-devices: an effect loads onto it and one undo takes it off",
                   held("Amplifier" in repr(state), "Amplifier" not in repr(after)), "%r %r" % (loaded, state))


def rack(session):
    return [c.get("name") for c in session.result("songcontroller.list").get("controllers", [])]


def check_controller_order(session, recorder, instance):
    """The Controller Rack's names and order."""
    keys = add_synth(session, "Keys")
    for name in ("A", "B", "C"):
        session.result("songcontroller.add", {"name": name})
    session.result("songcontroller.connect", {"index": 0, "track": keys, "parameter": "inst/0"})
    before = depth(session)
    renamed = session.result("songcontroller.rename", {"index": 1, "name": "Wobble"})
    recorder.check("controller-order: rename gives the name in one undo step",
                   [rack(session), renamed.get("previous"), depth(session)] == [["A", "Wobble", "C"], "B", before + 1],
                   "%r" % (renamed,))
    session.result("songcontroller.move", {"index": 0, "to": 2})
    rows = session.result("songcontroller.list").get("controllers", [])
    recorder.check("controller-order: move changes the order and the connection goes with its controller",
                   [rack(session), [r.get("connections") for r in rows]] == [["Wobble", "C", "A"], [0, 0, 1]], "%r" % (rows,))
    path = os.path.join(instance.tmp, "rack.mmp")
    unchanged = depth(session)
    session.result("songcontroller.move", {"index": 1, "to": 1})
    session.result("songcontroller.rename", {"index": 2, "name": "A"})
    recorder.check("controller-order: what changes nothing is no undo step", depth(session) == unchanged, "")
    session.result("control.undo")
    session.result("control.undo")
    recorder.check("controller-order: two undos put the order and the name back", rack(session) == ["A", "B", "C"],
                   "%r" % (rack(session),))
    session.result("control.redo")
    session.result("control.redo")
    session.result("project.save", {"path": path})
    session.result("project.new")
    session.result("project.open", {"path": path})
    rows = session.result("songcontroller.list").get("controllers", [])
    recorder.check("controller-order: a saved project keeps the order, the name and what is connected",
                   [[r.get("name"), r.get("connections")] for r in rows] == [["Wobble", 0], ["C", 0], ["A", 1]], "%r" % (rows,))
    wrong = [session.call("songcontroller.move", {"index": 0, "to": 3}),
             session.call("songcontroller.rename", {"index": 0, "name": " "})]
    recorder.check("controller-order: a place outside the list and an empty name are refused",
                   all(refused(r, "invalid_args") for r in wrong), "%r" % (wrong,))


def check_favorites(session, recorder, instance):
    """The file browser's favourites, and its hidden-content filter."""
    folder = os.path.join(instance.tmp, "sounds")
    os.makedirs(os.path.join(folder, ".secret"))
    for name in ("kick.wav", ".hidden.wav", ".secret/deep.wav"):
        with open(os.path.join(folder, name), "wb") as sound:
            sound.write(b"RIFF")
    kick = os.path.join(folder, "kick.wav")
    added = [session.result("browser.favorites_add", {"path": path}) for path in (folder, kick, kick)]
    recorder.check("favorites: a folder and a file are added once each",
                   [[r.get("changed") for r in added], [f.get("folder") for f in added[-1].get("favorites", [])]]
                   == [[True, True, False], [True, False]], "%r" % (added[-1],))
    os.remove(kick)
    listed = session.result("browser.favorites_list").get("favorites", [])
    removed = session.result("browser.favorites_remove", {"path": kick})
    recorder.check("favorites: one that is gone from the disk says so and can still be removed",
                   [[f.get("exists") for f in listed], removed.get("count")] == [[True, False], 1], "%r" % (listed,))
    wrong = [session.call("browser.favorites_remove", {"path": kick}), session.call("browser.favorites_add", {"path": kick}),
             session.call("browser.favorites_add", {"path": "relative.wav"})]
    recorder.check("favorites: an unknown, a missing and a relative path are refused",
                   [refused(wrong[0], "not_found"), refused(wrong[1], "not_found"), refused(wrong[2], "invalid_args")]
                   == [True] * 3, "%r" % (wrong,))
    found = [sorted(os.path.basename(i.get("path", "")) for i in
                    session.result("browser.query", dict(path=folder, **more)).get("items", []))
             for more in ({}, {"hidden": True})]
    recorder.check("favorites: browser.query lists hidden files and folders only when asked to",
                   found == [[], [".hidden.wav", "deep.wav"]], "%r" % (found,))


def master_row(session):
    return (session.result("mixer.meters").get("channels") or [{}])[0]


def wait_until(read, held_by, seconds=20.0):
    """The first reading that satisfies held_by, or the last one read."""
    deadline = time.time() + seconds
    value = read()
    while not held_by(value) and time.time() < deadline:
        time.sleep(0.05)
        value = read()
    return value


def check_scope_and_peak(session, recorder, _instance):
    """What a front end draws a peak meter and a goniometer from."""
    keys = track_id(session.result("track.add", {"type": "instrument", "name": "Keys"}))
    if load_audible_instrument(session, keys) is None:
        recorder.check("scope-and-peak: an instrument that sounds could be loaded", False, "none of the build's instruments")
        return
    clip = session.result("clip.add", {"track": keys, "position": 0, "length": 192 * 8}).get("clip")
    session.result("note.add", {"clip": clip, "key": 57, "position": 0, "length": 192 * 8})
    master = master_row(session).get("channel")
    first = session.result("meter.scope", {"channel": master, "points": 64})
    recorder.check("scope-and-peak: the first read of a channel has no frames yet",
                   [first.get("active"), first.get("count"), first.get("points")] == [True, 0, []], "%r" % (first,))
    session.result("transport.play")
    loud = wait_until(lambda: master_row(session), lambda r: r.get("peak_left", 0) > 0.001 and r.get("rms_left", 0) > 0.001)
    recorder.check("scope-and-peak: mixer.meters carries a post-fader peak, at least the RMS beside it",
                   held(loud.get("peak_left", 0) > 0.001, loud.get("peak_right", 0) > 0.001), "%r" % (loud,))
    picture = wait_until(lambda: session.result("meter.scope", {"channel": master, "points": 64, "stride": 8}),
                         lambda r: r.get("count") == 64 and max((abs(p[0]) for p in r["points"]), default=0) > 0.001)
    levels = [abs(side) for pair in picture.get("points", []) for side in pair]
    recorder.check("scope-and-peak: meter.scope answers the frames it was asked for, and they sound",
                   held(picture.get("count") == 64, max(levels, default=0) > 0.001, picture.get("written", 0) >= 512,
                        -1 <= picture.get("correlation", 9) <= 1), "%r" % ({k: v for k, v in picture.items() if k != "points"},))
    session.result("transport.stop")
    quiet = wait_until(lambda: master_row(session), lambda r: r.get("peak_left") == 0, 30.0)
    recorder.check("scope-and-peak: the peak falls to nothing when the sound has ended",
                   quiet.get("peak_left") == 0, "%r" % (quiet,))
    wrong = [session.call("meter.scope", {"channel": master, "points": 512, "stride": 9}),
             session.call("meter.scope", {"channel": "ch-9999"})]
    recorder.check("scope-and-peak: more frames than are kept, and no such channel, are refused",
                   [refused(wrong[0], "invalid_args", "4096"), refused(wrong[1], "not_found")] == [True, True], "%r" % (wrong,))
    recorder.check("scope-and-peak: without a channel it lets go",
                   session.result("meter.scope") == {"active": False}, "")


CHECKS = [
    ("routing-unchanged", check_routing_unchanged),
    ("announcements-read", check_announcements_read),
    ("track-payload", check_track_payload),
    ("window-params", check_window_params),
    ("pattern-devices", check_pattern_devices),
    ("controller-order", check_controller_order),
    ("favorites", check_favorites),
    ("scope-and-peak", check_scope_and_peak),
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
        recorder.problems.report("Rune engine lane 3")
        return 1
    H.ok("Rune engine lane 3 (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
