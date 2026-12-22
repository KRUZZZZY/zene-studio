#!/usr/bin/env python3
"""Cluster 502: `--control-socket` on a machine with no display.

THE CLAIM UNDER TEST. Starting the real binary with only
``--control-socket <path>`` and no display available (``DISPLAY`` and
``WAYLAND_DISPLAY`` unset, no displayless Qt platform named, the situation of
a headless server or CI box that did not think to name offscreen) must not
construct the GUI: ``QApplication`` on the xcb/wayland platform aborts with
"could not connect to display" before the first argument scan that parses
``--control-socket`` can listen, so the socket never becomes usable.
Measured before the fix: the process aborts (exit 134) and no socket file
is created. After it: a QCoreApplication + core engine instance listens,
answers ``control.ping`` with ``engine_ready: true``, serves core commands
(``project.get_state``, ``mixer.get_state``), refuses interface commands
(``window.screenshot``) with a typed error instead of dying, and quits
cleanly on ``control.quit``.

The two guard scenarios pin the other side of the decision, so the fix
cannot simply make every control-socket startup core-only (that would
break the GUI sweep, which drives a visible/offscreen window through the
same socket): with an explicit displayless platform named
(``QT_QPA_PLATFORM=offscreen`` in the environment, or ``-platform
offscreen`` on the command line) the GUI still starts - offscreen, but a
real main window - and ``window.screenshot`` succeeds.

The child environment STRIPS ``DISPLAY``/``WAYLAND_DISPLAY``/
``QT_QPA_PLATFORM`` from whatever the test runner inherited, so every
scenario is decided by the environment written here, never by the host.
All waits are bounded polls; a process exit before readiness is a failure
with the app log printed, never a pass.

Usage:
    python3 control-headless-socket.py <zene-binary>

Exit codes: 0 every check held; 1 a check failed; 2 cannot run (no binary).
Registered on Linux only (tests/CMakeLists.txt): the no-display decision
reads X11/Wayland environment, which Windows/macOS GUI platforms do not
have.
"""

from __future__ import annotations

import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

READY_TIMEOUT = 120.0
QUIT_TIMEOUT = 30.0
STRIPPED = ("QT_QPA_PLATFORM", "DISPLAY", "WAYLAND_DISPLAY")
DUMMY_DEVICE = "Dummy (no sound output)"


class Recorder:
    """Collects the named checks and their evidence."""

    def __init__(self):
        self.results = []

    def check(self, name, passed, evidence):
        self.results.append((name, bool(passed), evidence))

    def problems(self):
        return [(name, evidence) for name, passed, evidence in self.results if not passed]


def config_xml(workspace):
    return ('<?xml version="1.0"?>\n'
            '<!DOCTYPE lmms-config-file>\n'
            '<lmmsconfig version="0.2.0-alpha" configversion="3">\n'
            '  <app configured="1"/>\n'
            '  <audioengine audiodev="%s"/>\n'
            '  <paths workingdir="%s"/>\n'
            '</lmmsconfig>\n' % (DUMMY_DEVICE, workspace))


def child_env(tmp, extra):
    """The instance environment: the runner's, minus every display hint."""
    env = dict(os.environ)
    for name in STRIPPED:
        env.pop(name, None)
    env["HOME"] = tmp
    env["XDG_CONFIG_HOME"] = os.path.join(tmp, "config")
    env["XDG_DATA_HOME"] = os.path.join(tmp, "data")
    env.setdefault("LMMS_STEM_OFFLINE", "1")
    if extra:
        env.update(extra)
    for key in ("XDG_CONFIG_HOME", "XDG_DATA_HOME"):
        os.makedirs(env[key], exist_ok=True)
    return env


class Instance:
    """One real binary process in its own temp world."""

    def __init__(self, binary, label, env_extra=None, argv_extra=()):
        self.label = label
        self.tmp = tempfile.mkdtemp(prefix="zctl-headless-", dir="/tmp")
        self.socket_path = os.path.join(self.tmp, "zene.sock")
        self.screenshot_path = os.path.join(self.tmp, "shot.png")
        self.workspace = os.path.join(self.tmp, "workspace")
        os.makedirs(self.workspace)
        self.config_path = os.path.join(self.tmp, "lmmsrc.xml")
        with open(self.config_path, "w") as handle:
            handle.write(config_xml(self.workspace))
        self.stdout_path = os.path.join(self.tmp, "stdout.log")
        self.stderr_path = os.path.join(self.tmp, "stderr.log")
        self.argv = [os.path.abspath(binary), "--config", self.config_path,
                     "--control-socket", self.socket_path] + list(argv_extra)
        self.env = child_env(self.tmp, env_extra)
        self.process = None
        self._handles = []

    def spawn(self):
        out = open(self.stdout_path, "wb")
        err = open(self.stderr_path, "wb")
        self._handles = [out, err]
        self.process = subprocess.Popen(self.argv, stdout=out, stderr=err,
                                        env=self.env, cwd=self.tmp)
        return self.process

    def alive(self):
        return self.process is not None and self.process.poll() is None

    def log_text(self):
        text = ""
        for path in (self.stderr_path, self.stdout_path):
            try:
                with open(path, errors="replace") as handle:
                    text += handle.read()
            except OSError:
                pass
        return text

    def close(self):
        if self.process is not None and self.process.poll() is None:
            self.process.kill()
            self.process.wait()
        for handle in self._handles:
            handle.close()
        shutil.rmtree(self.tmp, ignore_errors=True)


class Client:
    """Bounded line-delimited JSON-RPC client (one connection)."""

    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(30.0)
        self.sock.connect(path)
        self.buffer = b""
        self.next_id = 0

    def call(self, command, args=None):
        self.next_id += 1
        request = {"id": self.next_id, "cmd": command,
                   "args": args or {}, "proto": 1}
        self.sock.sendall(json.dumps(request).encode("utf-8") + b"\n")
        deadline = time.time() + 30.0
        while b"\n" not in self.buffer:
            if time.time() > deadline:
                raise TimeoutError("no reply to %s" % command)
            chunk = self.sock.recv(65536)
            if not chunk:
                raise ConnectionError("instance closed the connection")
            self.buffer += chunk
        line, self.buffer = self.buffer.split(b"\n", 1)
        return json.loads(line.decode("utf-8", "replace"))

    def close(self):
        self.sock.close()


def wait_ready(instance, client):
    """Poll control.ping until engine_ready; fail fast on process exit."""
    deadline = time.time() + READY_TIMEOUT
    last = None
    while time.time() < deadline:
        if not instance.alive():
            return None, "instance exited (code %s) before engine_ready" % (
                instance.process.returncode)
        try:
            last = client.call("control.ping")
        except (OSError, TimeoutError, ValueError) as error:
            last = {"error": str(error)}
        result = (last or {}).get("result") or {}
        if last and last.get("ok") and result.get("engine_ready"):
            return last, ""
        time.sleep(0.2)
    return last, "engine never ready within %.0fs (last=%r)" % (READY_TIMEOUT, last)


def wait_exit(instance, timeout_s):
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if not instance.alive():
            return True, instance.process.returncode
        time.sleep(0.05)
    return False, None


def check_screenshot(recorder, client, instance, expect_gui):
    reply = client.call("window.screenshot", {"path": instance.screenshot_path})
    if expect_gui:
        shot = os.path.join(instance.tmp, "shot.png")
        ok = (reply.get("ok") is True and os.path.exists(shot)
              and os.path.getsize(shot) > 0)
        recorder.check("%s: window.screenshot succeeds (GUI present)" % instance.label,
                       ok, "reply=%r" % (reply,))
        return
    error = reply.get("error") or {}
    ok = reply.get("ok") is False and error.get("kind") == "requires"
    recorder.check("%s: window.screenshot refused typed (no interface)" % instance.label,
                   ok, "reply=%r" % (reply,))


def check_quit(recorder, client, instance):
    reply = client.call("control.quit")
    recorder.check("%s: control.quit answered ok" % instance.label,
                   reply.get("ok") is True, "reply=%r" % (reply,))
    client.close()
    exited, code = wait_exit(instance, QUIT_TIMEOUT)
    recorder.check("%s: process exits 0 after control.quit" % instance.label,
                   exited and code == 0, "exited=%r code=%r" % (exited, code))


def run_scenario(binary, recorder, label, expect_gui, env_extra=None, argv_extra=()):
    instance = Instance(binary, label, env_extra=env_extra, argv_extra=argv_extra)
    try:
        instance.spawn()
        client = _connect(instance, recorder)
        if client is None:
            return
        ping, why = wait_ready(instance, client)
        recorder.check("%s: engine ready over the socket" % label,
                       ping is not None and ping.get("ok") is True, why or "ping=%r" % (ping,))
        if ping is None or ping.get("ok") is not True:
            _dump_log(instance)
            return
        _check_core_commands(recorder, client, instance)
        check_screenshot(recorder, client, instance, expect_gui)
        recorder.check("%s: instance still running after screenshot" % label,
                       instance.alive(), "poll=%r" % (instance.process.poll(),))
        check_quit(recorder, client, instance)
        if not expect_gui:
            recorder.check("%s: log names the headless start" % label,
                           "without a GUI" in instance.log_text(),
                           "log tail=%r" % (instance.log_text()[-400:],))
    finally:
        instance.close()


def _connect(instance, recorder):
    deadline = time.time() + READY_TIMEOUT
    while time.time() < deadline:
        if not instance.alive():
            recorder.check("%s: socket connectable" % instance.label, False,
                           "instance exited (code %s); log=%r" % (
                               instance.process.returncode, instance.log_text()[-800:]))
            return None
        if os.path.exists(instance.socket_path):
            try:
                return Client(instance.socket_path)
            except OSError:
                pass
        time.sleep(0.05)
    recorder.check("%s: socket connectable" % instance.label, False,
                   "no socket within %.0fs; log=%r" % (
                       READY_TIMEOUT, instance.log_text()[-800:]))
    return None


def _check_core_commands(recorder, client, instance):
    project = client.call("project.get_state")
    recorder.check("%s: project.get_state ok" % instance.label,
                   project.get("ok") is True, "reply=%r" % (project,))
    mixer = client.call("mixer.get_state")
    channels = ((mixer.get("result") or {}).get("channels")) or []
    recorder.check("%s: mixer.get_state ok with the master channel" % instance.label,
                   mixer.get("ok") is True and len(channels) >= 1,
                   "reply=%r" % (mixer,))


def _dump_log(instance):
    print("\n---- app log (%s) ----\n%s" % (instance.label, instance.log_text()[-4000:]))


def report(recorder):
    print("\n==== checks ====")
    for name, passed, evidence in recorder.results:
        print("  %-64s %s" % (name, "ok" if passed else "FAILED"))
        if not passed:
            print("      %s" % evidence)
    problems = recorder.problems()
    if problems:
        print("\nFAIL: headless control-socket proof has %d failed check(s)" % len(problems))
        return 1
    print("\nPASS: %d checks, every one a measured answer" % len(recorder.results))
    return 0


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    if not os.path.exists(argv[1]):
        print("cannot run: no binary at %s" % argv[1])
        return 2
    recorder = Recorder()
    run_scenario(argv[1], recorder, "no-display", expect_gui=False)
    run_scenario(argv[1], recorder, "offscreen-env", expect_gui=True,
                 env_extra={"QT_QPA_PLATFORM": "offscreen"})
    run_scenario(argv[1], recorder, "platform-arg", expect_gui=True,
                 argv_extra=("-platform", "offscreen"))
    return report(recorder)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
