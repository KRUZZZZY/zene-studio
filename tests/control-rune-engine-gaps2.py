#!/usr/bin/env python3
"""Engine gaps the Rune wave-3 lanes found, each proved through the socket (second list; the first is
tests/control-rune-engine-gaps.py).

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`). Dummy
audio, a throwaway HOME, nothing audible, nothing beyond the machine. Every check runs in its own instance,
so one check's project never reaches the next.

 1. child-keeps-markers   render.render starts a child of this binary with the instance's --config, so the child
                          shares the working directory. The instance's safe-start marker is byte-identical after
                          the render and its crash-session marker is still there (the child read the marker as a
                          crashed predecessor - it rendered in safe-start mode, third-party plug-ins skipped -
                          rewrote it with its own pid and unlinked both markers on its clean exit, so a later crash
                          of the instance went unnoticed and safestart.clear found nothing to clear).
 2. settings-paths        settings.set on a paths/* key (W12): the value is what settings.get then reads, it is in
                          the config file, a directory is reported as the engine normalised it, and control.undo
                          puts the previous folder back (the key was written to the config map only, which the
                          save overwrote from the folder field: persisted true, an undo step, nothing changed).
 3. carla-without-runtime track.add with carlapatchbay or carlarack (W9): with no Carla runtime the engine keeps
                          running and answers (the module called through the stand-in library's null plug-in and
                          the engine died, exit -11).
 4. project-notes         project.notes_get / project.notes_set: plain text and html, the read-back, undo and redo,
                          a new project's empty notes, and a save/open round trip.
 5. note-audition         note.audition_start sounds one note through the track's instrument and channel with the
                          transport stopped (read on the master's meter), note.audition_stop releases it,
                          duration_ms releases it by itself, a track with no instrument is refused.
 6. revisions-restore-reload  revisions.restore {reload: true} (W11): the session is the restored revision, the
                          replaced file comes back the same way; without reload the reply says the session was
                          not reloaded.
 7. pattern-tracks        the Pattern Editor's own tracks (W3): pattern.get_state lists them with the clip each
                          pattern plays, pattern.track_add and pattern.track_remove add and remove one (one undo
                          step each), and note.add / note.list reach a pattern clip's notes by its clip id.

Usage: control-rune-engine-gaps2.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import os
import shutil
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

FIXTURE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "data", "agent-control-fixture.mmp")


def read_bytes(path):
    try:
        with open(path, "rb") as handle:
            return handle.read()
    except OSError:
        return None


def check_child_keeps_markers(session, recorder, instance):
    state = session.result("safestart.get_state")
    marker = state["marker_path"]
    session_marker = os.path.join(os.path.dirname(marker), "zene-session-open.marker")
    # The instance rewrites its own marker when a project opens (the project hint), so the comparison starts here.
    session.result("project.open", {"path": FIXTURE})
    before = read_bytes(marker)
    had_session = os.path.exists(session_marker)
    out = os.path.join(instance.workspace, "child.wav")
    rendered = session.result("render.render", {"out": out})
    recorder.check("child-keeps-markers: the child rendered", rendered.get("frames", 0) > 0 and os.path.exists(out),
                   "frames=%r" % rendered.get("frames"))
    after = read_bytes(marker)
    recorder.check("child-keeps-markers: the safe-start marker is the instance's own, untouched",
                   before is not None and after == before, "before=%r after=%r" % (before, after))
    recorder.check("child-keeps-markers: the crash-session marker is still there",
                   had_session and os.path.exists(session_marker),
                   "before=%r after=%r" % (had_session, os.path.exists(session_marker)))
    cleared = session.call("safestart.clear")
    recorder.check("child-keeps-markers: safestart.clear still has the marker to clear",
                   cleared.get("ok") is True and cleared["result"].get("cleared") is True, "reply=%r" % (cleared,))


def check_settings_paths(session, recorder, instance):
    """settings.set on a paths/* key reaches the folder field the engine reads, the config file and undo."""
    folder = os.path.join(instance.tmp, "my soundfonts")
    os.makedirs(folder)
    before = session.result("settings.get", {"key": "paths/sf2dir"})
    depth = session.result("control.undo_depth").get("depth")
    written = session.result("settings.set", {"key": "paths/sf2dir", "value": folder})
    read = session.result("settings.get", {"key": "paths/sf2dir"})
    recorder.check("settings-paths: settings.set paths/sf2dir is what settings.get then reads",
                   written.get("value") == folder and read.get("value") == folder and read.get("present") is True,
                   "set=%r get=%r" % (written.get("value"), read))
    recorder.check("settings-paths: the reply names the value it replaced",
                   written.get("previous") == before.get("value"), "previous=%r before=%r"
                   % (written.get("previous"), before.get("value")))
    with open(instance.config_path, encoding="utf-8", errors="replace") as handle:
        config = handle.read()
    recorder.check("settings-paths: the config file holds the folder", 'sf2dir="%s"' % folder in config,
                   "sf2dir attribute: %r" % [part.split('"')[1] for part in config.split('sf2dir=')[1:]])
    working = os.path.join(instance.tmp, "other work")
    os.makedirs(working)
    moved = session.result("settings.set", {"key": "paths/workingdir", "value": working})
    recorder.check("settings-paths: a directory is reported as the engine normalised it (trailing slash)",
                   moved.get("value") == working + "/"
                   and session.result("settings.get", {"key": "paths/workingdir"}).get("value") == working + "/",
                   "value=%r" % moved.get("value"))
    session.result("control.undo")
    session.result("control.undo")
    after = session.result("settings.get", {"key": "paths/sf2dir"})
    recorder.check("settings-paths: two undo steps put both folders back",
                   after.get("value") == before.get("value")
                   and session.result("settings.get", {"key": "paths/workingdir"}).get("value")
                   == instance.workspace.rstrip("/") + "/"
                   and session.result("control.undo_depth").get("depth") == depth,
                   "sf2dir=%r workingdir=%r" % (after.get("value"),
                                                session.result("settings.get", {"key": "paths/workingdir"})))


def check_carla_without_runtime(session, recorder, instance):
    """track.add with a Carla instrument: with no Carla runtime the engine keeps running (it died, exit -11)."""
    for name in ("carlapatchbay", "carlarack"):
        listed = [d for d in session.result("plugin.list", {"kind": "instrument"}).get("devices") or []
                  if d.get("name") == name]
        if not listed:
            recorder.check("carla: %s is not in this build's catalogue (nothing to load)" % name, True, "")
            continue
        reply = session.call("track.add", {"type": "instrument", "name": name, "instrument": name})
        alive = instance.process.poll() is None
        recorder.check("carla: the engine is still running after track.add with %s" % name, alive,
                       "exit status %r, reply %r" % (instance.process.poll(), reply))
        if not alive:
            return
        recorder.check("carla: track.add with %s answered" % name, reply.get("ok") in (True, False)
                       and (reply.get("ok") is True or bool(reply.get("error", {}).get("kind"))), "%r" % (reply,))
        recorder.check("carla: the engine still answers after %s" % name,
                       session.call("control.ping").get("ok") is True, "")


def check_project_notes(session, recorder, instance):
    """project.notes_get / notes_set: read, write as text and as html, undo, redo, and a save/open round trip."""
    first = session.call("project.notes_get")
    recorder.check("project-notes: project.notes_get answers", first.get("ok") is True, "%r" % (first,))
    if first.get("ok") is not True:
        return
    depth = session.result("control.undo_depth").get("depth")
    written = session.result("project.notes_set", {"text": "Verse in D minor\nbridge: <tacet> & 4 bars"})
    read = session.result("project.notes_get")
    recorder.check("project-notes: plain text is read back as it was written",
                   read.get("text") == "Verse in D minor\nbridge: <tacet> & 4 bars" and read.get("empty") is False
                   and written.get("changed") is True and "&lt;tacet&gt;" in read.get("html", ""),
                   "written=%r read=%r" % (written, read))
    recorder.check("project-notes: one undo step", session.result("control.undo_depth").get("depth") == depth + 1, "")
    path = os.path.join(instance.tmp, "with-notes.mmp")
    session.result("project.save", {"path": path})
    with open(path, encoding="utf-8", errors="replace") as handle:
        saved = handle.read()
    recorder.check("project-notes: the saved project carries the notes in <projectnotes>",
                   "<projectnotes" in saved and "Verse in D minor" in saved, "")
    session.result("project.new")
    cleared = session.result("project.notes_get")
    recorder.check("project-notes: a new project does not keep the last project's notes",
                   "Verse in D minor" not in cleared.get("text", "x"), "%r" % (cleared,))
    session.result("project.open", {"path": path})
    reopened = session.result("project.notes_get")
    recorder.check("project-notes: save and open keep them",
                   reopened.get("text") == "Verse in D minor\nbridge: <tacet> & 4 bars", "%r" % (reopened,))
    session.result("project.notes_set", {"html": "<p><b>Final</b> mix</p>"})
    recorder.check("project-notes: html is accepted and its text reported",
                   session.result("project.notes_get").get("text") == "Final mix", "")
    session.result("control.undo")
    recorder.check("project-notes: control.undo puts the previous notes back",
                   session.result("project.notes_get").get("text") == "Verse in D minor\nbridge: <tacet> & 4 bars", "")
    session.result("control.redo")
    recorder.check("project-notes: control.redo writes them again",
                   session.result("project.notes_get").get("text") == "Final mix", "")
    refused = session.call("project.notes_set", {"text": "a", "html": "<p>a</p>"})
    recorder.check("project-notes: both forms at once are refused (invalid_args)",
                   refused.get("ok") is False and refused.get("error", {}).get("kind") == "invalid_args", "%r" % (refused,))
    session.result("project.notes_set", {"text": ""})
    recorder.check("project-notes: an empty text clears them",
                   session.result("project.notes_get").get("empty") is True, "")


def loudest(session, channel, reads=60, until=None):
    """The largest RMS mixer.meters reports for `channel`; stops early once `until(level)` holds for a read."""
    peak = 0.0
    for _ in range(reads):
        frame = {c["channel"]: c for c in session.result("mixer.meters")["channels"]}
        level = max(frame[channel]["rms_left"], frame[channel]["rms_right"])
        peak = max(peak, level)
        if until is not None and until(level):
            return level
        time.sleep(0.02)
    return peak if until is None else level


def audition_timed(session, recorder, track, master):
    """duration_ms: the note sounds and releases itself."""
    timed = session.result("note.audition_start", {"track": track["id"], "key": 60, "duration_ms": 150})
    heard = loudest(session, master, until=lambda level: level > 0.001)
    gone = None
    for _ in range(100):
        gone = session.result("note.audition_stop", {"track": track["id"], "key": 61})  # releases nothing; reads `held`
        if gone.get("held") == []:
            break
        time.sleep(0.02)
    recorder.check("note-audition: a note with duration_ms sounds and releases itself",
                   timed.get("duration_ms") == 150 and heard > 0.001 and gone.get("held") == []
                   and gone.get("released") == [], "timed=%r heard=%.6f gone=%r" % (timed, heard, gone))


def check_note_audition(session, recorder, instance):
    """note.audition_start sounds one note through the track's channel; note.audition_stop releases it."""
    track = session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"})
    master = session.result("mixer.get_state")["channels"][0]["id"]
    quiet = loudest(session, master, reads=10)
    started = session.call("note.audition_start", {"track": track["id"], "key": 69, "velocity": 110})
    recorder.check("note-audition: note.audition_start answers and holds the key",
                   started.get("ok") is True and started["result"].get("sounding") is True
                   and started["result"].get("held") == [69], "%r" % (started,))
    if started.get("ok") is not True:
        return
    heard = loudest(session, master, until=lambda level: level > 0.001)
    recorder.check("note-audition: the note is heard on the master while the transport is stopped",
                   quiet < 0.0001 and heard > 0.001 and session.result("transport.get_state").get("playing") is False,
                   "quiet=%.6f heard=%.6f" % (quiet, heard))
    stopped = session.result("note.audition_stop", {"track": track["id"]})
    recorder.check("note-audition: note.audition_stop releases it", stopped.get("released") == [69]
                   and stopped.get("held") == [], "%r" % (stopped,))
    silent = loudest(session, master, reads=250, until=lambda level: level < 0.0001)
    recorder.check("note-audition: the channel falls silent after the release", silent < 0.0001, "level=%.6f" % silent)
    audition_timed(session, recorder, track, master)
    audio = session.result("track.add", {"type": "sample", "name": "Audio"})
    refused = session.call("note.audition_start", {"track": audio["id"], "key": 60})
    recorder.check("note-audition: a track with no instrument is refused (refused)",
                   refused.get("ok") is False and refused.get("error", {}).get("kind") == "refused", "%r" % (refused,))
    recorder.check("note-audition: nothing was journalled", session.result("control.undo_depth").get("depth") == 2,
                   "%r" % session.result("control.undo_depth"))


def check_revisions_restore_reload(session, recorder, instance):
    """revisions.restore with reload: the session is the restored revision, not only the file."""
    path = os.path.join(instance.tmp, "revisions.mmp")
    session.result("transport.set_tempo", {"bpm": 140})
    session.result("project.save", {"path": path})
    session.result("transport.set_tempo", {"bpm": 100})
    session.result("project.save", {"path": path})
    ids = [entry.get("id") for entry in session.result("revisions.list", {"include_git": False}).get("revisions") or []]
    recorder.check("revisions-reload: the first save is revision 0", "rev0" in ids, "%r" % ids)
    plain = session.result("revisions.restore", {"id": "rev0"})
    recorder.check("revisions-reload: without reload the session is unchanged, and the reply says so",
                   session.result("transport.get_state").get("tempo") == 100 and plain.get("reloaded") is False,
                   "tempo=%r reply keys=%r" % (session.result("transport.get_state").get("tempo"), sorted(plain)))
    # That restore rotated the 100 BPM file in as revision 0; the session is still the 100 BPM one.
    session.result("transport.set_tempo", {"bpm": 90})
    session.result("project.save", {"path": path})  # live 90; rev0 is the restored 140 file
    reply = session.call("revisions.restore", {"id": "rev0", "reload": True})
    recorder.check("revisions-reload: revisions.restore takes reload", reply.get("ok") is True, "%r" % (reply,))
    if reply.get("ok") is not True:
        return
    result = reply["result"]
    recorder.check("revisions-reload: the session is the restored revision",
                   result.get("reloaded") is True
                   and session.result("transport.get_state").get("tempo") == 140, "tempo=%r reloaded=%r"
                   % (session.result("transport.get_state").get("tempo"), result.get("reloaded")))
    session.result("control.undo")
    recorder.check("revisions-reload: one undo puts the replaced file and the session back",
                   session.result("transport.get_state").get("tempo") == 90
                   and session.result("project.get_state").get("file") == path,
                   "tempo=%r" % session.result("transport.get_state").get("tempo"))
    other = os.path.join(instance.tmp, "elsewhere.mmp")
    shutil.copy(path, other)
    shutil.copy(path, other + ".rev0")
    listed = [entry.get("id") for entry in session.result("revisions.list", {"project": other, "include_git": False})["revisions"]]
    recorder.check("revisions-reload: the other project has a revision", "rev0" in listed, "%r" % listed)
    reply = session.call("revisions.restore", {"project": other, "id": "rev0", "reload": True})
    recorder.check("revisions-reload: a project that is not open is restored, and the reply says no session was reloaded",
                   reply.get("ok") is True and reply["result"].get("reloaded") is False
                   and "not the project open" in reply["result"].get("reload_note", ""), "%r" % (reply,))


def pattern_names(session):
    return [track["name"] for track in session.result("pattern.get_state").get("tracks", [])]


def pattern_track_added(session, recorder, base, patterns):
    """pattern.track_add: the track is the editor's, with a clip per pattern; returns the reply."""
    song_before = [track["id"] for track in session.result("track.list")["tracks"]]
    added = session.result("pattern.track_add", {"name": "Kick", "instrument": "tripleoscillator"})
    state = session.result("pattern.get_state")
    last = state["tracks"][-1] if state.get("tracks") else {}
    recorder.check("pattern-tracks: pattern.track_add makes the track, with one clip per pattern",
                   [added.get("name"), added.get("type"), added.get("index"), added.get("track")]
                   == ["Kick", "instrument", len(base), last.get("track")] and pattern_names(session) == base + ["Kick"]
                   and [clip.get("pattern") for clip in added.get("clips", [])] == list(range(patterns)),
                   "added=%r state=%r" % (added, state))
    song_after = [track["id"] for track in session.result("track.list")["tracks"]]
    recorder.check("pattern-tracks: the new track is the editor's, not a song track",
                   song_after == song_before and added.get("track") not in song_after
                   and all(p.get("pattern_track") in song_after for p in state["patterns"]),
                   "song=%r patterns=%r" % (song_after, state.get("patterns")))
    return added, song_after


def pattern_clip_notes(session, recorder, clip):
    """The note commands reach a pattern clip by its id, and undo takes the edit back."""
    note = session.call("note.add", {"clip": clip, "key": 36, "position": 0, "length": 48, "velocity": 100})
    notes = session.result("note.list", {"clip": clip})
    recorder.check("pattern-tracks: note.add and note.list reach the pattern clip",
                   note.get("ok") is True and notes.get("count") == 1 and notes["notes"][0].get("key") == 36,
                   "note=%r notes=%r" % (note, notes))
    recorder.check("pattern-tracks: pattern.get_state counts the note",
                   session.result("pattern.get_state")["tracks"][-1]["clips"][0].get("notes") == 1, "")
    session.result("control.undo")
    recorder.check("pattern-tracks: control.undo takes the note back",
                   session.result("note.list", {"clip": clip}).get("count") == 0, "")
    session.result("control.redo")


def pattern_track_removed(session, recorder, base, added):
    """pattern.track_remove and its undo and redo, beside a second track."""
    session.result("pattern.track_add", {"type": "sample", "name": "Loop"})
    removed = session.result("pattern.track_remove", {"track": added["track"]})
    recorder.check("pattern-tracks: pattern.track_remove removes that track only",
                   [removed.get("removed"), removed.get("index")] == [added["track"], len(base)]
                   and pattern_names(session) == base + ["Loop"], "removed=%r names=%r" % (removed, pattern_names(session)))
    session.result("control.undo")
    back = session.result("pattern.get_state")
    kick = back["tracks"][len(base)] if len(back.get("tracks", [])) > len(base) else {"clips": [{}]}
    recorder.check("pattern-tracks: control.undo builds it again at its row, with its note",
                   pattern_names(session) == base + ["Kick", "Loop"] and kick["clips"][0].get("notes") == 1, "%r" % (back,))
    session.result("control.redo")
    recorder.check("pattern-tracks: control.redo removes it again", pattern_names(session) == base + ["Loop"],
                   "%r" % (pattern_names(session),))
    session.result("control.undo")
    session.result("control.undo")   # the second pattern.track_add
    recorder.check("pattern-tracks: undoing pattern.track_add removes the added track",
                   pattern_names(session) == base + ["Kick"], "%r" % (pattern_names(session),))


def pattern_first_track(session, recorder):
    """A song with no pattern: the first editor track brings the song's first pattern track, both one undo step."""
    for pattern in session.result("pattern.get_state")["patterns"]:
        session.result("track.remove", {"track": pattern["pattern_track"]})
    for track in session.result("pattern.get_state")["tracks"]:
        session.result("pattern.track_remove", {"track": track["track"]})
    empty = session.result("pattern.get_state")
    song_empty = len(session.result("track.list")["tracks"])
    made = session.result("pattern.track_add", {"name": "First"})
    with_first = session.result("pattern.get_state")
    recorder.check("pattern-tracks: with no pattern, pattern.track_add makes the song's first pattern track too",
                   [empty.get("pattern_count"), empty.get("tracks"), empty.get("current")] == [0, [], -1]
                   and [with_first.get("pattern_count"), pattern_names(session), len(made.get("clips", []))] == [1, ["First"], 1]
                   and len(session.result("track.list")["tracks"]) == song_empty + 1,
                   "empty=%r made=%r with=%r" % (empty, made, with_first))
    session.result("control.undo")
    undone = session.result("pattern.get_state")
    recorder.check("pattern-tracks: one control.undo removes both",
                   [undone.get("pattern_count"), undone.get("tracks")] == [0, []]
                   and len(session.result("track.list")["tracks"]) == song_empty, "%r" % (undone,))


def check_pattern_tracks(session, recorder, instance):
    """The Pattern Editor's tracks are listed, added and removed, and their clips' notes are reachable."""
    first = session.call("pattern.get_state")
    recorder.check("pattern-tracks: pattern.get_state answers",
                   first.get("ok") is True and isinstance(first["result"].get("tracks"), list)
                   and first["result"].get("pattern_count") == len(first["result"].get("patterns", [])), "%r" % (first,))
    if first.get("ok") is not True:
        return
    base = [track["name"] for track in first["result"]["tracks"]]   # the default project's own (one drum track)
    added, song_tracks = pattern_track_added(session, recorder, base, first["result"]["pattern_count"])
    pattern_clip_notes(session, recorder, added["clips"][0]["clip"])
    pattern_track_removed(session, recorder, base, added)
    path = os.path.join(instance.workspace, "patterns.mmp")
    session.result("project.save", {"path": path})
    session.result("project.new")
    session.result("project.open", {"path": path})
    reopened = session.result("pattern.get_state")
    recorder.check("pattern-tracks: save and open keep the track and its note",
                   pattern_names(session) == base + ["Kick"] and reopened["tracks"][-1]["clips"][0].get("notes") == 1,
                   "%r" % (reopened,))
    kinds = [session.call("pattern.track_remove", {"track": track}).get("error", {}).get("kind")
             for track in (song_tracks[0], "trk-99999")]
    recorder.check("pattern-tracks: a track the editor does not have is not_found (a song track too)",
                   kinds == ["not_found", "not_found"], "%r" % (kinds,))
    pattern_first_track(session, recorder)


CHECKS = [
    ("child-keeps-markers", check_child_keeps_markers),
    ("settings-paths", check_settings_paths),
    ("carla-without-runtime", check_carla_without_runtime),
    ("project-notes", check_project_notes),
    ("note-audition", check_note_audition),
    ("revisions-restore-reload", check_revisions_restore_reload),
    ("pattern-tracks", check_pattern_tracks),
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
        recorder.problems.report("Rune engine gaps, second list")
        return 1
    H.ok("Rune engine gaps, second list (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
