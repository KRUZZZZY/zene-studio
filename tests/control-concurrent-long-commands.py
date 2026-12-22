#!/usr/bin/env python3
"""Long commands and other connections (Q050-518, Rune E2).

render.render waits for a child process. It used to wait on the control surface's one thread, so a
second connection - a front end's meters and playhead - got no answer until the render was done
(Phase 0 measured 1.4 to 10.8 s). Its reply is now deferred (include/ControlDeferred.h): the same
reply, sent when the child ends, with every other connection served in between.

Checks, against the REAL binary:

 1. render-does-not-block   while connection A renders, connection B's transport.get_state and
                            mixer.strip_get are answered: many answers INSIDE the render, p99 under
                            20 ms, and the longest silence far shorter than the render.
 2. render-is-a-task        B sees the render in task.list while it runs, and finished after.
 3. reply-unchanged         A's reply is the reply render.render always gave (the harness holds it to
                            the declared resultSchema; the sha256 is the file's), and a render that
                            cannot write its file is still the typed `refused` with the child's words.
 4. one-connection-in-order a request A sends WHILE its render runs is answered after the render's
                            reply, never before: one request, one reply, in order.
 5. cancel                  task.cancel from B ends the render; A gets a typed refusal that says so.
 6. disconnect              A hangs up mid-render: the engine keeps serving B and the task ends.
 7. save-beside-edits       saves on A while B edits: every request is answered, and the last save
                            reopens with every edit. (A save still holds the surface for its length -
                            printed here, measured in docs/RENDER-CHILD-WAIT.md - because the
                            document is built from the live model.)

 8. quit-mid-render         control.quit while a render runs: A's render is refused typed, the instance
                            exits 0 and the render child is gone with it.

Usage: control-concurrent-long-commands.py <zene-binary>
Exit codes: 0 every check held; 1 a check failed (the app log is printed).
"""

from __future__ import annotations

import hashlib
import json
import os
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)

BAR = 192
RENDER_BARS = 24
P99_BOUND_MS = 20.0
MIN_ANSWERS_INSIDE = 20
LONG = 600.0


class Session:
    """A socket client with a running request id."""

    def __init__(self, instance):
        self.instance = instance
        self.client = H.Client(instance.socket_path)
        self.last_id = 0

    def call(self, command, args=None, timeout=LONG):
        self.last_id += 1
        return self.client.call(self.last_id, command, args, timeout=timeout)

    def result(self, command, args=None):
        reply = self.call(command, args)
        if reply.get("ok") is not True:
            raise AssertionError("%s failed: %r" % (command, reply.get("error")))
        return reply.get("result") or {}

    def send_only(self, command, args=None):
        """Write a request without reading its reply; returns its id."""
        self.last_id += 1
        line = json.dumps({"id": self.last_id, "cmd": command, "args": args or {}, "proto": 1})
        self.client.sock.sendall(line.encode("utf-8") + b"\n")
        return self.last_id

    def read_reply(self, timeout=LONG):
        return json.loads(self.client._read_line(timeout).decode("utf-8"))  # noqa: SLF001 (the harness's reader)


class Poller(threading.Thread):
    """A front end's telemetry on its own connection: transport and the master strip, back to back."""

    def __init__(self, instance, channel):
        super().__init__(daemon=True)
        self.session = Session(instance)
        self.channel = channel
        self.samples = []  # (sent, received) wall-clock pairs
        self.stop = threading.Event()
        self.error = None

    def run(self):
        try:
            while not self.stop.is_set():
                for command, args in (("transport.get_state", None), ("mixer.strip_get", {"channel": self.channel})):
                    sent = time.time()
                    self.session.result(command, args)
                    self.samples.append((sent, time.time()))
                time.sleep(0.002)
        except (H.Timeout, AssertionError, OSError) as error:
            self.error = error

    def finish(self):
        self.stop.set()
        self.join(LONG)
        return self.samples


def percentile(values, fraction):
    ordered = sorted(values)
    return ordered[min(len(ordered) - 1, int(len(ordered) * fraction))]


def build_project(session):
    """Eight instrument tracks of notes, long enough that a render takes a while. Returns the master channel."""
    channel = None
    for track in range(8):
        added = session.result("track.add", {"type": "instrument", "instrument": "tripleoscillator",
                                            "name": "T%d" % track})
        channel = added.get("channel")
        for bar in range(0, RENDER_BARS, 2):
            clip = session.result("clip.add", {"track": added["id"], "position": bar * BAR, "length": 2 * BAR})
            notes = [{"key": 48 + (step * 5 + track) % 24, "position": step * 24, "length": 12, "velocity": 90}
                     for step in range(16)]
            session.result("note.add_many", {"clip": clip.get("id") or clip.get("clip"), "notes": notes})
    return channel


def render_args(directory, name):
    return {"out": os.path.join(directory, name), "start_ticks": 0, "end_ticks": RENDER_BARS * BAR}


def sha256(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def active_render_tasks(session):
    tasks = session.result("task.list").get("tasks") or []
    return [t for t in tasks if t.get("kind") == "render" and t.get("state") in ("running", "queued")]


def wait_for_render_task(session, seconds=30.0):
    deadline = time.time() + seconds
    while time.time() < deadline:
        tasks = active_render_tasks(session)
        if tasks:
            return tasks[0]
        time.sleep(0.01)
    return None


# ---------------------------------------------------------------------------
# the checks
# ---------------------------------------------------------------------------


def check_render_does_not_block(context):
    problems = []
    poller = Poller(context["instance"], context["channel"])
    poller.start()
    time.sleep(0.2)
    started = time.time()
    reply = context["a"].call("render.render", render_args(context["dir"], "concurrent.wav"))
    ended = time.time()
    time.sleep(0.2)
    samples = poller.finish()
    if poller.error is not None:
        problems.append("the telemetry connection failed: %s" % poller.error)
    if reply.get("ok") is not True:
        return problems + ["render.render failed: %r" % reply.get("error")]
    context["render_reply"] = reply["result"]
    return problems + telemetry_problems(samples, started, ended)


def telemetry_window(samples, started, ended):
    """(round trips wholly inside the window, the longest round trip overlapping it), in ms."""
    inside = [(received - sent) * 1000.0 for sent, received in samples if sent >= started and received <= ended]
    overlapping = [(received - sent) * 1000.0 for sent, received in samples if received >= started and sent <= ended]
    return inside, max(overlapping, default=0.0)


def telemetry_problems(samples, started, ended):
    """What the telemetry connection saw between `started` and `ended`, judged."""
    problems = []
    inside, longest = telemetry_window(samples, started, ended)
    render_ms = (ended - started) * 1000.0
    print("  render %.0f ms; %d telemetry answers inside it; p99 %.2f ms; longest silence %.0f ms"
          % (render_ms, len(inside), percentile(inside, 0.99) if inside else -1.0, longest))
    if len(inside) < MIN_ANSWERS_INSIDE:
        problems.append("only %d telemetry answers arrived while the render ran (%.0f ms); the surface "
                        "was held by it" % (len(inside), render_ms))
    elif percentile(inside, 0.99) >= P99_BOUND_MS:
        problems.append("telemetry p99 during the render was %.2f ms, over %.0f ms"
                        % (percentile(inside, 0.99), P99_BOUND_MS))
    if longest > render_ms / 2:
        problems.append("one telemetry answer waited %.0f ms of a %.0f ms render" % (longest, render_ms))
    return problems


def check_reply_unchanged(context):
    problems = []
    result = context.get("render_reply") or {}
    path = result.get("path", "")
    if not os.path.exists(path) or result.get("sha256") != sha256(path):
        problems.append("the reply's sha256 is not the file's: %r" % result)
    if result.get("range", {}).get("ticks") != RENDER_BARS * BAR or result.get("format") != "wav":
        problems.append("the reply does not describe the render asked for: %r" % result)
    refused = context["a"].call("render.render", {"out": os.path.join(context["dir"], "no-such-dir", "x.wav")})
    error = refused.get("error") or {}
    if refused.get("ok") is not False or error.get("kind") != "refused" or "render failed" not in error.get("message", ""):
        problems.append("a render that cannot write its file answered %r, expected the typed refusal" % refused)
    return problems


def check_render_is_a_task(context):
    problems = []
    a, b = context["a"], context["b"]
    request = a.send_only("render.render", render_args(context["dir"], "task.wav"))
    task = wait_for_render_task(b)
    if task is None:
        problems.append("task.list never showed a running render")
    elif not task.get("cancellable") or "task.wav" not in task.get("title", ""):
        problems.append("the render task is not cancellable or does not name its file: %r" % task)
    reply = a.read_reply()
    if reply.get("id") != request or reply.get("ok") is not True:
        problems.append("the render's reply was %r" % reply)
    if active_render_tasks(b):
        problems.append("the render task is still active after its reply")
    return problems


def check_one_connection_in_order(context):
    a, b = context["a"], context["b"]
    render = a.send_only("render.render", render_args(context["dir"], "order.wav"))
    if wait_for_render_task(b) is None:
        return ["the render never started"]
    ping = a.send_only("control.ping")  # sent while the render runs, on the SAME connection
    first, second = a.read_reply(), a.read_reply()
    if (first.get("id"), second.get("id")) != (render, ping):
        return ["replies arrived as ids %r then %r; expected the render (%r) then the ping (%r)"
                % (first.get("id"), second.get("id"), render, ping)]
    return [] if first.get("ok") and second.get("ok") else ["a pipelined reply failed: %r %r" % (first, second)]


def check_cancel(context):
    problems = []
    a, b = context["a"], context["b"]
    out = render_args(context["dir"], "cancelled.wav")
    a.send_only("render.render", out)
    task = wait_for_render_task(b)
    if task is None:
        return ["the render never started"]
    b.result("task.cancel", {"id": task["id"]})
    reply = a.read_reply()
    error = reply.get("error") or {}
    if reply.get("ok") is not False or error.get("kind") != "refused" or "cancelled" not in error.get("message", ""):
        problems.append("a cancelled render answered %r, expected a typed refusal saying so" % reply)
    if os.path.exists(out["out"]):
        problems.append("a cancelled render left %s behind" % out["out"])
    return problems


def check_disconnect(context):
    problems = []
    b = context["b"]
    leaver = Session(context["instance"])
    leaver.send_only("render.render", render_args(context["dir"], "abandoned.wav"))
    if wait_for_render_task(b) is None:
        return ["the render never started"]
    leaver.client.close()
    deadline = time.time() + LONG
    while active_render_tasks(b) and time.time() < deadline:
        time.sleep(0.05)
    if active_render_tasks(b):
        problems.append("the abandoned render's task never ended")
    if b.result("control.ping").get("engine_ready") is not True or not context["instance"].alive():
        problems.append("the engine did not survive a client leaving mid-render")
    return problems


def check_save_beside_edits(context):
    problems = []
    a = context["a"]
    path = os.path.join(context["dir"], "beside.mmp")
    names = ["beside-%d" % index for index in range(6)]
    errors = []

    def edit():
        editor = Session(context["instance"])
        try:
            for name in names:
                editor.result("track.add", {"type": "sample", "name": name})
        except (H.Timeout, AssertionError, OSError) as error:
            errors.append(error)

    worker = threading.Thread(target=edit, daemon=True)
    worker.start()
    longest = 0.0
    while worker.is_alive():
        started = time.time()
        a.result("project.save", {"path": path})
        longest = max(longest, time.time() - started)
    worker.join(LONG)
    a.result("project.save", {"path": path})
    print("  longest project.save beside the edits: %.0f ms" % (longest * 1000.0))
    if errors:
        problems.append("an edit beside a save failed: %s" % errors[0])
    a.result("project.open", {"path": path})
    saved = [t.get("name") for t in a.result("track.list").get("tracks") or []]
    missing = [name for name in names if name not in saved]
    if missing:
        problems.append("the saved project lost edits made beside the saves: %r" % missing)
    return problems


def children_of(pid):
    try:
        return open("/proc/%d/task/%d/children" % (pid, pid)).read().split()
    except OSError:
        return None  # not Linux: the child cannot be listed, so only the exit is checked


def check_quit_mid_render(context):
    """Runs LAST: it ends the instance. A quit while a render runs still exits 0, and the render
    child is reaped with it rather than left rendering into a file nobody will publish."""
    problems = []
    instance, a, b = context["instance"], context["a"], context["b"]
    render = a.send_only("render.render", render_args(context["dir"], "quit.wav"))
    if wait_for_render_task(b) is None:
        return ["the render never started"]
    children = children_of(instance.process.pid)
    b.result("control.quit")
    reply = a.read_reply()
    refusal = (reply.get("error") or {}).get("message", "")
    if (reply.get("id"), reply.get("ok")) != (render, False) or "quit" not in refusal:
        problems.append("the render's reply at quit was %r, expected a typed refusal naming the quit" % reply)
    return problems + exit_problems(instance, children)


def exit_problems(instance, children):
    problems = []
    exited, code, _ = instance.wait_for_exit(H.QUIT_TIMEOUT)
    if not exited or code != 0:
        problems.append("the instance did not exit 0 after a quit mid-render (exited=%r code=%r)" % (exited, code))
    if children and any(os.path.exists("/proc/%s" % child) for child in children):
        problems.append("the render child outlived the instance: %r" % children)
    if children == []:
        problems.append("the render task was listed but the instance had no child process")
    return problems


CHECKS = (
    ("render-does-not-block", check_render_does_not_block),
    ("reply-unchanged", check_reply_unchanged),
    ("render-is-a-task", check_render_is_a_task),
    ("one-connection-in-order", check_one_connection_in_order),
    ("cancel", check_cancel),
    ("disconnect", check_disconnect),
    ("save-beside-edits", check_save_beside_edits),
    ("quit-mid-render", check_quit_mid_render),
)


def run_check(name, check, context):
    started = time.time()
    try:
        problems = check(context)
    except (H.Timeout, AssertionError, OSError, ValueError) as error:
        problems = ["%s: %s" % (type(error).__name__, error)]
    print("%s: %s (%.1fs)" % (name, "ok" if not problems else "FAILED", time.time() - started))
    return name, not problems, problems


def main(argv):
    if len(argv) != 2 or not os.path.exists(argv[1]):
        print("usage: control-concurrent-long-commands.py <zene-binary>", file=sys.stderr)
        return 2
    with H.Instance(os.path.abspath(argv[1])) as instance:
        instance.spawn()
        first = H.connect(instance)
        H.wait_ready(instance, first, H.Transcript())
        first.close()
        a, b = Session(instance), Session(instance)
        context = {"instance": instance, "a": a, "b": b, "dir": instance.tmp, "channel": build_project(a)}
        results = [run_check(name, check, context) for name, check in CHECKS]
        code = H.finish(results)
        if code != 0:
            instance.dump_log()
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv))
