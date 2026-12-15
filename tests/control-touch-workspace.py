#!/usr/bin/env python3
"""Q050-235: the workspace preference survives a restart, over the control socket.

Starts the REAL `zene` binary headless twice over ONE user config, and proves:

  1. a fresh instance reads the default workspace ("standard") through window.appearance;
  2. `window.appearance {"workspace": "touch"}` selects the touch workspace, reports it and says
     the workspace applies now (`workspace_applies` "now", no restart pending);
  3. one `control.undo` puts the prior choice back, and redoing chooses touch again;
  4. the process is stopped and started again with the SAME --config, and the fresh process
     reports "touch" - the choice is in user configuration, not project data;
  5. the record of the choice is in the config file itself (ui/workspace), not only in memory;
  6. with the clip launcher open, choosing touch and then standard changes what the SAME running process draws
     (window.screenshot before and after each choice differ), with no restart in between.

Every wait is bounded; a hang is a failure, never a wait.

Usage: QT_QPA_PLATFORM=offscreen python3 control-touch-workspace.py <zene> [<screenshot-dir>]
Exit 0 only when every check held.
"""

import hashlib
import os
import sys
import time
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402


def workspace_of(session):
    return (session.result("window.appearance") or {}).get("workspace")


def choose(session, name):
    return session.result("window.appearance", {"workspace": name})


class Restarted(H.Instance):
    """The same user config and temp world as @a previous, in a new process.

    The temp world belongs to @a previous: this instance never removes it, so the next restart
    can read the same config file. The last world is removed once, by the original instance.
    """

    def __init__(self, previous):
        self.binary = previous.binary
        self.extra_env = dict(previous.extra_env)
        self.tmp = previous.tmp
        self.socket_path = previous.socket_path
        self.workspace = previous.workspace
        self.recovery_file = previous.recovery_file
        self.config_path = previous.config_path
        self.stderr_path = previous.stderr_path
        self.stdout_path = previous.stdout_path
        self.log_path = previous.stderr_path
        self.process = None
        self._stderr = None
        self._stdout = None

    def close(self):
        """Stop the process and close its logs; the shared temp world is not this process's to delete."""
        self.kill()
        for handle in (self._stderr, self._stdout):
            if handle:
                try:
                    handle.close()
                except (OSError, ValueError):
                    pass
        self._stderr = self._stdout = None


def stop(instance):
    """A clean stop through control.quit: the bounded wait_for_exit below is the real check."""
    try:
        if instance.alive():
            H.Client(instance.socket_path).call(1, "control.quit")
    except (H.Timeout, OSError):
        pass  # the reply races the shutdown
    exited, code, _ = instance.wait_for_exit(30)
    if not exited:
        raise H.Blocked("the instance did not stop for the restart inside 30s")
    if code != 0:
        raise H.Blocked("the instance did not shut down cleanly for the restart (code %s)" % code)


def restart(instance):
    """A clean stop, then a new process over the same temp world and --config file."""
    stop(instance)
    try:
        os.unlink(instance.socket_path)  # a clean shutdown unlinks it; a stale file is not the new instance's
    except OSError:
        pass
    fresh = Restarted(instance)
    fresh.spawn()
    return fresh


def sha256_of(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def png_chunks(data):
    """The (type, body) chunks of a PNG file's bytes."""
    pos, chunks = 8, []
    while pos < len(data):
        length = int.from_bytes(data[pos:pos + 4], "big")
        chunks.append((data[pos + 4:pos + 8], data[pos + 8:pos + 8 + length]))
        pos += 12 + length
    return chunks


def unfilter(kind, line, previous, step):
    """One PNG scanline with filter @a kind undone, given the line above it and the bytes per pixel @a step."""
    for i in range(len(line)):
        left = line[i - step] if i >= step else 0
        up = previous[i]
        upleft = previous[i - step] if i >= step else 0
        guess = left + up - upleft
        paeth = min((abs(guess - left), left), (abs(guess - up), up), (abs(guess - upleft), upleft))[1]
        add = (0, left, up, (left + up) // 2, paeth)[kind]
        line[i] = (line[i] + add) & 255
    return line


def decode_png(path):
    """The unfiltered rows of an 8-bit, non-interlaced RGB/RGBA PNG - stdlib only."""
    with open(path, "rb") as handle:
        chunks = png_chunks(handle.read())
    header = next(body for kind, body in chunks if kind == b"IHDR")
    width, height = int.from_bytes(header[0:4], "big"), int.from_bytes(header[4:8], "big")
    step = {2: 3, 6: 4}[header[9]]
    raw = zlib.decompress(b"".join(body for kind, body in chunks if kind == b"IDAT"))
    stride, rows, previous = width * step, [], bytearray(width * step)
    for y in range(height):
        start = y * (stride + 1)
        previous = unfilter(raw[start], bytearray(raw[start + 1:start + 1 + stride]), previous, step)
        rows.append(bytes(previous))
    return rows


# The window's body: below the transport bar and above the status bar, which hold the clock and CPU meter and so
# change from one shot to the next. The clip launcher, arranger and editors between them are still while idle.
BODY_TOP, BODY_BOTTOM = 90, 940


def body_of(path):
    return b"".join(decode_png(path)[BODY_TOP:BODY_BOTTOM])


def settled_body(session, outdir, name):
    """A screenshot of the window's body once it stops changing between two shots (bounded: a live clock fails it)."""
    path = os.path.join(outdir, "touch-workspace-%s.png" % name)
    previous = None
    for _ in range(40):
        shot = session.result("window.screenshot", {"path": path}) or {}
        body = body_of(path) if shot.get("path") else None
        if body is not None and body == previous:
            return path, body
        previous = body
        time.sleep(0.25)
    return path, None


def open_the_launcher(session, recorder):
    """Two tracks and a 2 x 2 grid, with the clip launcher on screen."""
    for _ in range(2):
        session.result("track.add", {"type": "sample"})
    recorder.check("the launcher grid is sized", bool(session.result("session.set_grid", {"tracks": 2, "scenes": 2})),
                   "session.set_grid answered nothing")
    for _ in range(2):
        panels = {p.get("id"): p for p in (session.result("window.get_state") or {}).get("panels") or []}
        if (panels.get("launcher") or {}).get("visible"):
            break
        session.result("window.toggle", {"editor": "launcher"})
    recorder.check("the clip launcher is open", (panels.get("launcher") or {}).get("visible") is True,
                   "launcher=%r" % panels.get("launcher"))


def check_the_open_launcher(session, recorder, outdir):
    """The finding: the launcher already on screen follows the choice, in both directions, in one process."""
    open_the_launcher(session, recorder)
    standard, before = settled_body(session, outdir, "1-standard")
    choose(session, "touch")
    touch, drawn = settled_body(session, outdir, "2-touch")
    choose(session, "standard")
    again, back = settled_body(session, outdir, "3-standard-again")
    print("launcher screenshots sha256: standard=%s touch=%s standard-again=%s"
          % (sha256_of(standard), sha256_of(touch), sha256_of(again)))
    recorder.check("each screenshot settled", None not in (before, drawn, back), "a screenshot kept changing")
    recorder.check("choosing touch re-draws the open launcher, in the same running process", before != drawn,
                   "the window body is the same before and after the choice")
    recorder.check("choosing standard again restores the standard layout exactly", back == before,
                   "the window body differs from the standard shot taken before touch")


def check_the_choice(session, recorder):
    """The live instance: default, select, read back, one undo, redo."""
    recorder.check("a fresh config reads the standard workspace", workspace_of(session) == "standard",
                   "workspace=%r" % workspace_of(session))
    chosen = choose(session, "touch")
    recorder.check("selecting the touch workspace answers it and says it applies now, with no restart pending",
                   chosen.get("workspace") == "touch" and chosen.get("workspace_applies") == "now"
                   and chosen.get("restart_pending") is False, "reply=%r" % chosen)
    recorder.check("an agent reads the saved choice back at once", workspace_of(session) == "touch",
                   "workspace=%r" % workspace_of(session))
    undone = session.result("control.undo")
    recorder.check("one undo restores the prior choice", undone is not None and workspace_of(session) == "standard",
                   "workspace=%r" % workspace_of(session))
    redone = session.result("control.redo")
    recorder.check("redo chooses the touch workspace again", redone is not None and workspace_of(session) == "touch",
                   "workspace=%r" % workspace_of(session))


def config_text(instance):
    try:
        with open(instance.config_path, encoding="utf-8", errors="replace") as handle:
            return handle.read()
    except OSError as error:
        print("note: could not read the config file (%s)" % error)
        return ""


def check_restart_keeps_it(previous, transcript, recorder):
    """A new process over the same config reads the saved choice back, from the file itself."""
    fresh = restart(previous)
    H.wait_for_socket(fresh)
    client = H.connect(fresh)
    H.wait_ready(fresh, client, transcript)
    restarted = Session(client, transcript)
    recorder.check("a restarted app keeps the selected workspace in user configuration",
                   workspace_of(restarted) == "touch", "workspace=%r" % workspace_of(restarted))
    text = config_text(fresh)
    recorder.check("the choice is in the config file itself (ui/workspace)",
                   'workspace="touch"' in text, "config has ui/workspace=%r" % ('workspace="touch"' in text))
    return fresh, restarted


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder = Recorder()
    transcript = H.Transcript()
    instance = H.start_instance(argv[1])
    second = third = None
    try:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        session = Session(client, transcript)
        outdir = os.path.abspath(argv[2]) if len(argv) > 2 else instance.tmp
        os.makedirs(outdir, exist_ok=True)
        check_the_open_launcher(session, recorder, outdir)
        check_the_choice(session, recorder)
        second, restarted = check_restart_keeps_it(instance, transcript, recorder)

        # The other direction too: choosing standard and restarting again reads standard back.
        choose(restarted, "standard")
        third = restart(second)
        third_client = H.connect(third)
        H.wait_ready(third, third_client, transcript)
        recorder.check("choosing standard and restarting reads standard back",
                       workspace_of(Session(third_client, transcript)) == "standard",
                       "workspace=%r" % workspace_of(Session(third_client, transcript)))
    finally:
        for running in (third, second, instance):
            if running is not None:
                running.close()
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("touch-workspace restart driver")
        return 1
    H.ok("touch-workspace restart driver (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
