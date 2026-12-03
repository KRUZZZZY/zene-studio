#!/usr/bin/env python3
# control-sample-editor-undo.py - Ctrl+Z under an open Sample Editor redraws it (gui-1202)
#
# Copyright (c) 2026 Zene Studio contributors
#
# This file is part of LMMS - https://lmms.io
#
# This program is free software; you can redistribute it and/or
# modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation; either
# version 2 of the License, or (at your option) any later version.
"""The Sample Editor shows the clip's audio as it is, also after an undo.

The editor's buttons run sample.edit_range, and Ctrl+Z (control.undo) restores the clip's source.
The editor keeps a thumbnail of that source, so it must be told when the source changes under it:
this driver starts the REAL `zene` binary headless, opens the editor on a bounced clip
(window.sample_editor), deletes a range with sample.edit_range - the very command the Delete
button runs - and proves the open editor follows the edit and then the undo (its `frames`), and
renders the editor as `window.screenshot` (window "active") after the undo.

Usage: QT_QPA_PLATFORM=offscreen python3 control-sample-editor-undo.py <zene> [<screenshot dir>]
Exit 0 only when every check held.
"""

import os
import sys

import control_socket_harness as H
from freeze_bounce_evidence import Recorder, Session, report_results

DELETED = 4000


def bounced_clip(session, outdir):
    """A clip holding audio: a note rendered onto a new track."""
    track = session.result("track.add", {"type": "instrument", "name": "Source"}).get("track")
    clip = session.result("clip.add", {"track": track, "position": 0}).get("clip")
    session.result("note.add", {"clip": clip, "key": 60, "position": 0, "length": 96, "velocity": 100})
    bounced = session.result("bounce.land", {"track": track, "start": 0, "end": 192,
                                             "out": os.path.join(outdir, "source.wav")})
    tracks = session.result("arrangement.get_state").get("tracks", [])
    clips = next((entry.get("clips", []) for entry in tracks if entry.get("id") == bounced.get("landed_track")), [])
    return clips[0] if clips else ""


def check_undo_redraws(session, recorder, clip, shots):
    opened = session.result("window.sample_editor", {"clip": clip, "from": 1000, "to": 1000 + DELETED,
                                                     "unit": "samples"})
    frames = opened.get("frames") or 0
    recorder.check("the editor opens on the bounced clip's audio", frames > 1000 + DELETED, "reply=%r" % opened)
    edited = session.result("sample.edit_range", {"clip": clip, "from": 1000, "to": 1000 + DELETED, "op": "delete"})
    recorder.check("sample.edit_range deletes the range", "error" not in edited, "reply=%r" % edited)
    after_edit = session.result("window.sample_editor", {"clip": clip})
    recorder.check("the open editor follows the edit (it shows the shorter source)",
                   after_edit.get("frames") == frames - DELETED, "frames=%r want=%r" % (after_edit.get("frames"), frames - DELETED))
    undone = session.result("control.undo")
    recorder.check("control.undo is accepted", "error" not in undone, "reply=%r" % undone)
    after_undo = session.result("window.sample_editor", {"clip": clip})
    recorder.check("the open editor shows the restored source after the undo",
                   after_undo.get("frames") == frames, "frames=%r want=%r" % (after_undo.get("frames"), frames))
    shot = session.result("window.screenshot", {"path": os.path.join(shots, "sample-editor-after-undo.png"),
                                                "window": "active"})
    recorder.check("window.screenshot renders the editor after the undo", "error" not in shot, "reply=%r" % shot)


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
        session = Session(client, transcript)
        shots = argv[2] if len(argv) > 2 else instance.tmp
        clip = bounced_clip(session, instance.tmp)
        recorder.check("a clip with audio exists", clip != "", "clip=%r" % clip)
        if clip:
            check_undo_redraws(session, recorder, clip, shots)
        session.call("control.quit")
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("sample editor undo")
        return 1
    H.ok("sample editor undo (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
