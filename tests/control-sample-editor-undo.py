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
this driver starts the REAL `zene` binary headless, opens the editor on a clip
(window.sample_editor) on a generated tone, applies Fade In with sample.edit_range - the very command
the Fade In button runs - then control.undo, and captures the open editor with `window.screenshot`
(window "active") before the fade, after it and after the undo: the faded capture must differ from the
original and the restored one must equal it.

Usage: QT_QPA_PLATFORM=offscreen python3 control-sample-editor-undo.py <zene> [<screenshot dir>]
Exit 0 only when every check held.
"""

import os
import sys

import control_socket_harness as H
from freeze_bounce_evidence import Recorder, Session, report_results

import hashlib


def tone_clip(session):
    """A clip on a sample track holding a generated tone (embedded audio, clearly non-silent)."""
    track = session.result("track.add", {"type": "sample", "name": "Tone"}).get("track")
    generated = session.result("sample.generate", {"track": track, "position": 0, "length": 192, "kind": "tone"})
    return generated.get("clip") or "", generated.get("frames") or 0


def shot(session, folder, name):
    """window.screenshot of the focused window (the open Sample Editor); returns (path, sha256 of the PNG)."""
    path = os.path.join(folder, name)
    reply = session.result("window.screenshot", {"path": path, "window": "active"})
    if "error" in reply or not os.path.isfile(path):
        return path, ""
    with open(path, "rb") as handle:
        return path, hashlib.sha256(handle.read()).hexdigest()


def check_undo_redraws(session, recorder, clip, frames, folder):
    opened = session.result("window.sample_editor", {"clip": clip, "from": 0, "to": frames, "unit": "samples"})
    recorder.check("the editor opens on the whole tone", opened.get("frames") == frames and opened.get("to") == frames,
                   "reply=%r" % opened)
    original = shot(session, folder, "1-original.png")
    edited = session.result("sample.edit_range", {"clip": clip, "from": 0, "to": frames, "op": "fade_in"})
    recorder.check("sample.edit_range fade_in (the Fade In button's command) applies", "error" not in edited,
                   "reply=%r" % edited)
    faded = shot(session, folder, "2-faded.png")
    undone = session.result("control.undo")
    recorder.check("control.undo is accepted", "error" not in undone, "reply=%r" % undone)
    restored = shot(session, folder, "3-restored.png")
    recorder.check("all three captures were written", all(entry[1] for entry in (original, faded, restored)),
                   "shots=%r" % [original, faded, restored])
    recorder.check("the open editor redraws the fade (faded differs from original)", faded[1] != original[1],
                   "original=%s faded=%s" % (original[1], faded[1]))
    recorder.check("the open editor redraws the undo (restored equals original, differs from faded)",
                   restored[1] == original[1] and restored[1] != faded[1],
                   "original=%s faded=%s restored=%s" % (original[1], faded[1], restored[1]))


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
        clip, frames = tone_clip(session)
        recorder.check("a clip with audio exists", clip != "" and frames > 0, "clip=%r frames=%r" % (clip, frames))
        if clip:
            check_undo_redraws(session, recorder, clip, frames, shots)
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
