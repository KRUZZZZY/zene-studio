#!/usr/bin/env python3
"""gui-1203 B17: a bounced audio clip is left out of a DAWproject export, and the reply says so.

Starts the REAL `zene` binary (with its window, offscreen), builds the sweep's project (a track with a
note, bounced to a new audio track), exports it with the command File > Export DAWproject sends, and
checks that the reply's `loss.audio_clips_skipped` counts the bounced clip - the number the menu turns
into its "not in the file" notice (dawProjectExportNotice, proved in TrackRenderMenuTest). It then captures
the window. The menu's own file dialog cannot be driven over the control socket, so the notice text is
proved by the unit test and this driver proves the reply it reads and the state it describes.

Usage:  QT_QPA_PLATFORM=offscreen python3 tests/control-dawproject-export-loss.py <zene> [<screenshot dir>]
Exit 0 only when every check held.
"""

import os
import sys

import control_socket_harness as H
from freeze_bounce_evidence import Recorder, Session, report_results


def bounced_project(session):
    track = session.result("track.add", {"type": "instrument", "name": "To bounce"}).get("track")
    clip = session.result("clip.add", {"track": track, "position": 0}).get("clip")
    session.result("note.add", {"clip": clip, "key": 60, "position": 0, "length": 96, "velocity": 100})
    landed = session.call("bounce.land", {"track": track, "start": 0, "end": 192})
    return landed.get("ok")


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
        outdir = os.path.abspath(argv[2]) if len(argv) > 2 else instance.tmp
        os.makedirs(outdir, exist_ok=True)
        session = Session(client, transcript)
        recorder.check("the bounce landed an audio clip", bounced_project(session) is True, "bounce.land")
        path = os.path.join(outdir, "bounced.dawproject")
        exported = session.result("dawproject.export", {"path": path, "overwrite": True})
        loss = exported.get("loss") or {}
        recorder.check("the export reply counts the bounced audio clip it left out",
                       (loss.get("audio_clips_skipped") or 0) >= 1, "loss=%r" % loss)
        shot_path = os.path.join(outdir, "dawproject-export-loss.png")
        shot = session.result("window.screenshot", {"path": shot_path})
        recorder.check("the window renders the project that was exported",
                       (shot.get("width") or 0) > 0 and os.path.exists(shot_path), "reply=%r" % shot)
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("dawproject export loss driver")
        return 1
    H.ok("dawproject export loss driver (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
