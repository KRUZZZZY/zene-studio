#!/usr/bin/env python3
"""GUI sweep 050/m0-train-57 (cluster gui-1201-session-c-browser-category-filter-v03-005dcb217181): the Browser
Search view's wrapped rows keep their height.

Starts the REAL `zene` binary headless over a config that carries accessible mode (the sweep's setting), makes
the Browser's Search source the one the Arrange view shows, pins the Browser open and renders the window with
window.screenshot, and proves:

  1. the process started in accessible mode;
  2. the Browser panel is on screen with Search as the source the view remembers;
  3. the screenshot of that state is written (for the record: the rows of the Search view, drawn).

The short-pane overlap itself (a pane too short for the wrapped rows) is held by BrowserSearchRowsTest
(aShortNarrowPanelDoesNotOverlapTheRows): the control socket has no command that types into the view or sizes a
pane, so this driver records the interaction it can drive.

Usage: QT_QPA_PLATFORM=offscreen python3 tests/control-browser-search-rows.py <zene> [<screenshot dir>]
Exit 0 only when every check held.
"""

import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402


def show_search(session):
    session.result("browser.remember_source", {"context": "arrange", "source": "Search"})
    session.result("window.set_view", {"view": "mix"})
    session.result("window.set_view", {"view": "arrange"})
    session.result("window.pin", {"panel": "browser", "pinned": True})
    panels = (session.result("window.get_state") or {}).get("panels") or []
    return [p for p in panels if p.get("id") == "browser"]


def check_search(session, recorder, outdir):
    appearance = session.result("window.appearance") or {}
    recorder.check("the process started in accessible mode", appearance.get("accessible") is True,
                   "appearance=%r" % appearance)
    browser = show_search(session)
    recorder.check("the Browser panel is on screen", bool(browser) and browser[0].get("visible") is True,
                   "browser=%r" % browser)
    remembered = (session.result("browser.sources") or {}).get("sources") or {}
    recorder.check("Search is the source the Arrange view shows", remembered.get("arrange") == "Search",
                   "sources=%r" % remembered)
    path = os.path.join(outdir, "browser-search-rows.png")
    shot = session.result("window.screenshot", {"path": path})
    recorder.check("the screenshot was written", os.path.exists(path) and (shot.get("width") or 0) > 100,
                   "reply=%r" % shot)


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
        check_search(Session(client, transcript), recorder, outdir)
    finally:
        instance.close()
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("browser search rows driver")
        return 1
    H.ok("browser search rows driver (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
