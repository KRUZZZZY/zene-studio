#!/usr/bin/env python3
"""GUI sweep 050/m0-train-56 (cluster gui-1129-session-b-accessible-mode-large-targets): accessible mode keeps the
main window on a 1600 px screen with the note editor open.

Starts the REAL `zene` binary headless over a config that already carries accessible mode (as a restart after the
choice does), shows the note editor (the Edit view), and proves:

  1. the process started in accessible mode (window.appearance: accessible, nothing pending a restart);
  2. with the note editor on screen, window.screenshot is the 1600 px working size, not wider (the sweep saw 1762)
     - the editor's toolbar moves what does not fit into its More menu instead of widening the window;
  3. the screenshot is written, for the record.

Usage: QT_QPA_PLATFORM=offscreen python3 tests/control-accessible-shell.py <zene> [<screenshot dir>]
Exit 0 only when every check held.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

SCREEN_WIDTH = 1600


def open_editor(session):
    track = session.result("track.add", {"type": "instrument", "name": "Keys"}).get("track")
    clip = session.result("clip.add", {"track": track, "position": 0}).get("clip")
    session.result("note.add", {"clip": clip, "key": 60, "position": 0, "length": 48, "velocity": 100})
    session.result("window.set_view", {"view": "edit"})  # the Edit view puts the note editor in the centre
    panels = (session.result("window.get_state") or {}).get("panels") or []
    return {"clip": clip, "visible": [p.get("visible") for p in panels if p.get("id") == "detail"]}


def check_window(session, recorder, outdir):
    appearance = session.result("window.appearance") or {}
    recorder.check("the process started in accessible mode", appearance.get("accessible") is True
                   and appearance.get("restart_pending") is False, "appearance=%r" % appearance)
    opened = open_editor(session)
    recorder.check("the note editor is on screen", opened.get("visible") == [True], "state=%r" % opened)
    path = os.path.join(outdir, "accessible-shell-note-editor.png")
    shot = session.result("window.screenshot", {"path": path})
    width = shot.get("width") or 0
    recorder.check("the window is no wider than the %d px screen with the note editor open" % SCREEN_WIDTH,
                   0 < width <= SCREEN_WIDTH, "width=%r reply=%r" % (width, shot))
    recorder.check("the screenshot was written", os.path.exists(path), "path=%s" % path)


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder = Recorder()
    transcript = H.Transcript()
    instance = H.Instance(argv[1], autosave=False, extra_xml='  <ui density="accessible"/>')
    try:
        instance.spawn()
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        outdir = os.path.abspath(argv[2]) if len(argv) > 2 else instance.tmp
        os.makedirs(outdir, exist_ok=True)
        check_window(Session(client, transcript), recorder, outdir)
    finally:
        instance.close()
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("accessible shell driver")
        return 1
    H.ok("accessible shell driver (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
