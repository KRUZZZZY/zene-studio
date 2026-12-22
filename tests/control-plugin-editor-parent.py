#!/usr/bin/env python3
"""Q050-522 (Rune E6): plug-in editors parented to another process's window, on a PRIVATE X display.

    python3 control-plugin-editor-parent.py <zene> <clap-fixture-dir> <vst3-fixture-dir> --session xvnc|kwin

The Phase 0 S4 checks (side-projects/zene-rune-prototype/spikes/s4), ported into the product tree and run against
the real binary - with the relation made BY THE ENGINE: nothing here writes WM_TRANSIENT_FOR or _NET_WM_STATE on an
engine window (S4 needed an outside helper for that; this test only reads them).

A window of the test's own stands in for the front end's window. Over the control socket the engine opens a plug-in's
editor with `parent` = that window's id, and the test reads the result off the display: WM_TRANSIENT_FOR, the window
type, _NET_WM_STATE; the editor closed by command and from its own window (the closed event arrives on a subscribed
connection); `on_top`; a parent that is not there, and one destroyed while the editor is open (the engine survives);
plugin.editor_get_state. Twice - the application, and serve mode with editors (`zene --engine --editors`, where it
also checks that no other window opens and the display commands refuse typed) - for a CLAP and a VST3 plug-in: the
tree's own fixtures (clap-test-gain, vst3-test-instrument), whose editors embed in the engine's window.

Sessions (each is a display this test starts and stops itself; it refuses any other):
  xvnc  headless Xvnc with NO window manager: what the engine writes and how it closes. Stacking and focus are a
        window manager's policy, so they are not judged here.
  kwin  headless kwin_wayland with its Xwayland (S4 case B1): KWin is the window manager. Adds the S4 stay-above
        check - the parent activated, the editor is still stacked above it - focus both ways, the close through the
        window manager, and the negative control: WITHOUT a parent the editor drops below the activated window.

Exit 77 (ctest SKIP) when the session cannot start here (no Xvnc / kwin_wayland / python-xlib / fixtures), with the
reason; never a pass without running.

Manual evidence with a real third-party plug-in (not registered: it is a download): `--subject lsp` with the two plug-in
directories of LSP Plugins (the Arch packages lsp-plugins-clap / lsp-plugins-vst3, extracted - not installed) runs the
same checks on "Compressor Stereo" in both formats, as Phase 0 did, closing LSP's own first-run "Update notification"
dialog when it appears (its own X connection; it is not an engine window).
"""

import argparse
import json
import os
import socket
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import control_socket_harness as H  # noqa: E402
import private_x_display as PX  # noqa: E402

SKIP = 77
CLAP_ID = "org.lmms.test.clap-gain"
VST3_NAME = "Zene VST3 Test Instrument"
SETTLE = 0.5


class DisplayInstance(H.Instance):
    """The harness's instance on a private X display (xcb) instead of offscreen; serve mode with editors on request."""

    def __init__(self, binary, server, serve, engine_only=False):
        super().__init__(binary)
        self.server = server
        self.serve = serve
        self.engine_only = engine_only

    def env(self):
        env = self.server.env(super().env())
        env["QT_QPA_PLATFORM"] = "xcb"
        return env

    def argv(self):
        base = [self.binary, "--config", self.config_path, "--control-socket", self.socket_path]
        if self.engine_only:
            return base + ["--engine"]
        return base + (["--engine", "--editors"] if self.serve else [])


class Session:
    def __init__(self, client):
        self.client = client
        self.serial = 100

    def call(self, command, args=None, timeout=60):
        self.serial += 1
        return self.client.call(self.serial, command, args or {}, timeout=timeout)

    def ok(self, command, args=None):
        reply = self.call(command, args)
        if not reply.get("ok"):
            raise AssertionError("%s %s failed: %s" % (command, json.dumps(args), reply.get("error")))
        return reply.get("result") or {}


class Events:
    """A second connection subscribed to the event stream; collects every line."""

    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.connect(path)
        self.sock.settimeout(0.05)
        self.buffer = b""
        self.lines = []
        self.sock.sendall(json.dumps({"id": 1, "cmd": "events.subscribe", "args": {}, "proto": 1}).encode() + b"\n")
        reply = self.wait(lambda line: line.get("id") == 1, 15)
        if not reply or not reply.get("ok"):
            raise AssertionError("events.subscribe failed: %r" % reply)

    def pump(self):
        try:
            while True:
                chunk = self.sock.recv(65536)
                if not chunk:
                    break
                self.buffer += chunk
        except (socket.timeout, BlockingIOError):
            pass
        while b"\n" in self.buffer:
            line, self.buffer = self.buffer.split(b"\n", 1)
            self.lines.append(json.loads(line.decode()))

    def wait(self, predicate, seconds=10):
        deadline = time.time() + seconds
        while time.time() < deadline:
            self.pump()
            found = next((line for line in self.lines if predicate(line)), None)
            if found is not None:
                return found
            time.sleep(0.02)
        return None

    def editor(self, kind, reason, window=None, seconds=10):
        """The next plugin_editor event of @a kind and @a reason (for @a window when given), taken off the list."""
        wanted = {"event": "plugin_editor", "kind": kind, "reason": reason}
        if window is not None:
            wanted["window"] = window
        found = self.wait(lambda line: all(line.get(k) == v for k, v in wanted.items()), seconds)
        if found:
            self.lines.remove(found)
        return found

    def close(self):
        self.sock.close()


class Recorder:
    def __init__(self, label):
        self.label = label
        self.results = []

    def expect(self, name, conditions, evidence=None):
        """One check made of named conditions; the failed ones are named in the evidence."""
        failed = [label for label, value in conditions.items() if not value]
        self.check(name, not failed, {"failed": failed, "evidence": evidence} if failed else evidence)

    def check(self, name, passed, evidence=None):
        self.results.append(("%s: %s" % (self.label, name), bool(passed), evidence))
        print("%s %s: %s%s" % ("PASS" if passed else "FAIL", self.label, name,
                                "" if passed or evidence is None else "  -- %s" % json.dumps(evidence, default=str)[:600]))


def kind_of(reply):
    return (reply.get("error") or {}).get("kind")


LSP_NAME = "Compressor Stereo"


def load_lsp(session):
    """--subject lsp: Compressor Stereo in both formats, each on a sample track of its own."""
    devices = {}
    for fmt in ("clap", "vst3"):
        found = [d["id"] for d in session.ok("plugin.list", {"format": fmt}).get("devices", [])
                 if LSP_NAME in (d.get("name"), d.get("display_name"))]
        if not found:
            raise AssertionError("LSP %s not found by the scan in format %s" % (LSP_NAME, fmt))
        track = session.ok("track.add", {"type": "sample", "name": "lsp-" + fmt})["id"]
        devices[fmt] = {"target": track, "plugin": session.ok("plugin.load", {"target": track, "device": found[0]})["id"]}
    return devices


def load_devices(session, clap_dir, vst3_dir, subject="fixtures"):
    session.ok("plugin.paths_set", {"format": "clap", "dirs": [clap_dir]})
    session.ok("plugin.paths_set", {"format": "vst3", "dirs": [vst3_dir]})
    session.call("plugin.rescan", {}, timeout=300)
    if subject == "lsp":
        return load_lsp(session)
    clap = [d["id"] for d in session.ok("plugin.list", {"format": "clap"}).get("devices", []) if d.get("clap_id") == CLAP_ID]
    vst3 = [d["id"] for d in session.ok("plugin.list", {"format": "vst3"}).get("devices", [])
            if VST3_NAME in (d.get("name"), d.get("display_name"))]
    if not clap or not vst3:
        raise AssertionError("fixtures not found by the scan: clap %r vst3 %r" % (clap, vst3))
    sample = session.ok("track.add", {"type": "sample", "name": "editor-parent"})["id"]
    fx = session.ok("plugin.load", {"target": sample, "device": clap[0]})["id"]
    instrument = session.ok("track.add", {"type": "instrument", "name": "editor-parent-vst3"})["id"]
    session.ok("plugin.load", {"target": instrument, "device": vst3[0]})
    return {"clap": {"target": sample, "plugin": fx}, "vst3": {"target": instrument, "plugin": "inst"}}


def gone(probe, window):
    probe.wait(lambda: not probe.viewable(window), 5)
    return not probe.viewable(window)


def result_of(reply):
    return reply.get("result") or {}


class Scenario:
    def __init__(self, session, events, probe, server, recorder, instance):
        self.s = session
        self.events = events
        self.x = probe
        self.server = server
        self.r = recorder
        self.instance = instance

    def alive(self):
        return self.instance.alive() and self.s.call("control.ping").get("ok") is True

    dismiss_dialogs = False

    def managed(self, window):
        """The window manager manages @a window (kwin), or it is mapped (no window manager)."""
        if self.server.has_wm:
            found = self.x.wait(lambda: window in self.x.stacking(), 10)
        else:
            found = self.x.wait(lambda: self.x.viewable(window), 10)
        if self.dismiss_dialogs:
            self.dismiss_plugin_dialogs()
        return found

    def dismiss_plugin_dialogs(self):
        """LSP's first-run "Update notification": a plug-in's own window, closed as a person would close it."""
        time.sleep(1.5)
        managed = self.x.stacking() if self.server.has_wm else [c.id for c in self.x.root.query_tree().children]
        for wid in [w for w in managed if self.x.title(w) == "Update notification"]:
            (self.x.close_via_wm if self.server.has_wm else self.x.send_delete)(wid)
            time.sleep(0.5)

    def editors_of(self, key, value):
        return [e for e in self.s.ok("plugin.editor_get_state").get("editors", []) if e.get(key) == value]

    def activated(self, window):
        """Activate @a window through the window manager and settle; the active window after it."""
        self.x.activate(window)
        time.sleep(SETTLE)
        return self.x.active()

    def stay_above(self, name, editor, parent):
        """S4's check: the parent activated, then the editor, then the parent again; the editor stays above."""
        first = {"active_is_parent": self.activated(parent) == parent, "editor_above_parent": self.x.above(editor, parent)}
        editor_active = self.activated(editor) == editor
        again = {"active_is_parent": self.activated(parent) == parent, "editor_above_parent": self.x.above(editor, parent)}
        evidence = {"first": first, "editor_activatable": editor_active, "again": again, "stacking": self.x.stacking()}
        self.r.expect(name + ": parent active, editor stays above it", {
            "parent active": first["active_is_parent"], "above": first["editor_above_parent"] is True,
            "parent active again": again["active_is_parent"], "still above": again["editor_above_parent"] is True}, evidence)
        self.r.expect(name + ": focus moves both ways", {
            "to the parent": first["active_is_parent"], "to the editor": editor_active,
            "back to the parent": again["active_is_parent"]}, evidence)

    def open_parented(self, fmt, device, parent_value, parent):
        reply = self.s.call("plugin.editor_open", dict(device, parent=parent_value))
        result = result_of(reply)
        window = result.get("window")
        self.r.expect("%s open with parent %r answers the placement" % (fmt, parent_value), {
            "ok": reply.get("ok"), "open": result.get("open") is True, "window": isinstance(window, int),
            "parent": result.get("parent") == parent, "on_top": result.get("on_top") is False,
            "window_system": result.get("window_system") == "x11"}, reply)
        return window if reply.get("ok") else None

    def parent_checks(self, fmt, device):
        parent = self.x.create_window("zene-test-front-end-%s" % fmt)
        self.managed(parent)
        window = self.open_parented(fmt, device, parent, parent)
        if window:
            self.parented_window(fmt, device, window, parent)
            self.closed_by_command(fmt, device, window)
            self.window_close(fmt, device, parent)
        self.x.destroy_window(parent)

    def parented_window(self, fmt, device, window, parent):
        self.managed(window)
        self.r.expect("%s editor is WM_TRANSIENT_FOR the parent (set by the engine)" % fmt,
                      {"transient": self.x.transient_for(window) == parent},
                      {"transient_for": self.x.transient_for(window), "parent": parent})
        self.r.expect("%s editor is a dialog-type window" % fmt,
                      {"dialog": "_NET_WM_WINDOW_TYPE_DIALOG" in self.x.atoms(window, "_NET_WM_WINDOW_TYPE")},
                      self.x.atoms(window, "_NET_WM_WINDOW_TYPE"))
        self.r.expect("%s editor window belongs to the engine" % fmt,
                      {"pid": self.x.pid(window) == self.instance.process.pid}, {"pid": self.x.pid(window)})
        opened = self.events.editor("opened", "command", window) or {}
        self.r.expect("%s 'opened' event" % fmt, {
            "event": bool(opened), "parent": opened.get("parent") == parent, "no seq": "seq" not in opened,
            "project_seq": isinstance(opened.get("project_seq"), int)}, opened)
        state = self.s.ok("plugin.editor_get_state")
        listed = [e for e in state.get("editors", []) if e.get("window") == window]
        entry = listed[0] if len(listed) == 1 else {}
        self.r.expect("%s plugin.editor_get_state lists it" % fmt, {
            "listed once": bool(entry), "parent": entry.get("parent") == parent,
            "target": entry.get("target") == device["target"], "plugin": entry.get("plugin") == device["plugin"],
            "available": state.get("editors_available") is True, "x11": state.get("window_system") == "x11"}, state)
        if self.server.has_wm:
            self.stay_above(fmt + " parented", window, parent)

    def closed_by_command(self, fmt, device, window):
        closed = self.s.call("plugin.editor_close", device)
        self.r.expect("%s closed by command" % fmt,
                      {"was_open": result_of(closed).get("was_open") is True, "gone": gone(self.x, window)}, closed)
        event = self.events.editor("closed", "command", window)
        self.r.expect("%s 'closed' event, reason command" % fmt, {"event": event is not None}, event)
        self.r.expect("%s gone from plugin.editor_get_state" % fmt, {"gone": not self.editors_of("window", window)})

    def window_close(self, fmt, device, parent):
        """Closed from its own window: the window manager's close (kwin), or the WM_DELETE_WINDOW it would send."""
        window = self.open_parented(fmt, device, "x11:0x%x" % parent, parent)
        if not window:
            return
        self.managed(window)
        time.sleep(SETTLE)
        (self.x.close_via_wm if self.server.has_wm else self.x.send_delete)(window)
        self.r.expect("%s closed from its window" % fmt, {"gone": gone(self.x, window)})
        event = self.events.editor("closed", "window", window) or {}
        self.r.expect("%s 'closed' event, reason window" % fmt,
                      {"event": bool(event), "target": event.get("target") == device["target"]}, event)
        after = self.s.call("plugin.editor_close", device)
        self.r.expect("%s the engine saw it close (was_open false) and is alive" % fmt,
                      {"was_open false": result_of(after).get("was_open") is False, "alive": self.alive()}, after)

    def unplaced_control(self, fmt, device):
        """No parent, no on_top: the reply is what it always was; under a WM the editor drops below (S4's FAIL)."""
        parent = self.x.create_window("zene-test-front-end-control-%s" % fmt)
        self.managed(parent)
        reply = self.s.call("plugin.editor_open", device)
        self.r.expect("%s open without placement: reply keys unchanged" % fmt, {
            "ok": reply.get("ok"), "keys": sorted(result_of(reply).keys()) == ["name", "open", "plugin", "plugin_name", "target"]}, reply)
        # (2026-11-29, Rune engine lane: `plugin_name`, the plug-in's own name, is an additive key of every
        # editor_open / editor_close reply; the placement keys are still absent without placement.)
        listed = self.editors_of("target", device["target"])
        window = listed[0].get("window") if listed else None
        if window:
            self.unplaced_window(fmt, window, listed[0], parent)
        self.s.call("plugin.editor_close", device)
        if window:
            gone(self.x, window)
        self.on_top(fmt, device, parent)
        self.x.destroy_window(parent)

    def unplaced_window(self, fmt, window, entry, parent):
        self.managed(window)
        self.r.expect("%s without placement: no WM_TRANSIENT_FOR, a normal window" % fmt, {
            "no transient": self.x.transient_for(window) == 0, "no parent listed": entry.get("parent") is None,
            "not a dialog": "_NET_WM_WINDOW_TYPE_DIALOG" not in self.x.atoms(window, "_NET_WM_WINDOW_TYPE")},
            {"transient_for": self.x.transient_for(window), "entry": entry})
        if self.server.has_wm:
            self.r.expect("%s negative control: without a parent the editor drops below the activated window" % fmt,
                          {"parent active": self.activated(parent) == parent, "below": self.x.above(window, parent) is False},
                          {"active": self.x.active(), "parent": parent, "stacking": self.x.stacking()})

    def on_top(self, fmt, device, parent):
        reply = self.s.call("plugin.editor_open", dict(device, on_top=True))
        result = result_of(reply)
        window = result.get("window")
        self.r.expect("%s on_top answers" % fmt, {"ok": reply.get("ok"), "on_top": result.get("on_top") is True,
                                                 "no parent": result.get("parent") is None, "window": isinstance(window, int)}, reply)
        if not window:
            return
        self.managed(window)
        time.sleep(SETTLE)
        state = self.x.atoms(window, "_NET_WM_STATE")
        self.r.expect("%s on_top: _NET_WM_STATE_ABOVE, no transient" % fmt,
                      {"above": "_NET_WM_STATE_ABOVE" in state, "no transient": self.x.transient_for(window) == 0}, state)
        if self.server.has_wm:
            self.r.expect("%s on_top: stays above the activated window" % fmt,
                          {"parent active": self.activated(parent) == parent, "above": self.x.above(window, parent) is True},
                          self.x.stacking())
        self.moved(fmt, device, window, parent)

    def moved(self, fmt, device, window, parent):
        """Asked for a parent while open on top: closed and reopened as that window's transient."""
        moved = self.s.call("plugin.editor_open", dict(device, parent=parent))
        moved_window = result_of(moved).get("window") or 0
        closed = self.events.editor("closed", "command", window)
        reopened = self.events.editor("opened", "command", moved_window)
        self.managed(moved_window)
        self.r.expect("%s another placement reopens it there" % fmt, {
            "ok": moved.get("ok"), "closed event": closed is not None, "opened event": reopened is not None,
            "transient": self.x.transient_for(moved_window) == parent,
            "not above": "_NET_WM_STATE_ABOVE" not in self.x.atoms(moved_window, "_NET_WM_STATE")},
            {"reply": moved, "closed": closed, "reopened": reopened})
        self.s.call("plugin.editor_close", device)
        gone(self.x, moved_window)

    def bad_parents(self, fmt, device):
        dead = self.x.create_window("zene-test-dead-%s" % fmt)
        self.x.destroy_window(dead)
        reply = self.s.call("plugin.editor_open", dict(device, parent=dead))
        self.r.expect("%s a parent that is not there: not_found, engine alive" % fmt,
                      {"not_found": kind_of(reply) == "not_found", "alive": self.alive()}, reply)
        refusals = {json.dumps(value): kind_of(self.s.call("plugin.editor_open", dict(device, parent=value)))
                    for value in (0, -3, 1.5, "zz", "wayland:5", "windows:0x10", "0x1ffffffff", [1], True)}
        self.r.expect("%s malformed parents: invalid_args" % fmt, {k: v == "invalid_args" for k, v in refusals.items()}, refusals)
        self.r.expect("%s nothing opened by a refusal" % fmt, {"none": not self.editors_of("target", device["target"])})
        self.vanishing_parent(fmt, device)

    def vanishing_parent(self, fmt, device):
        """The parent goes away while the editor is open: the engine is unaffected."""
        parent = self.x.create_window("zene-test-vanishing-%s" % fmt)
        self.managed(parent)
        window = self.open_parented(fmt, device, parent, parent)
        if not window:
            return
        self.managed(window)
        self.x.destroy_window(parent)
        time.sleep(SETTLE)
        listed = self.editors_of("window", window)
        closed = self.s.call("plugin.editor_close", device)
        self.r.expect("%s parent destroyed while open: engine alive, editor still closes" % fmt, {
            "alive": self.alive(), "listed": len(listed) == 1, "closes": result_of(closed).get("was_open") is True},
            {"listed": listed, "closed": closed})

    def serve_only_editors(self, devices):
        """Serve mode: no window but editors; the display commands refuse typed and open nothing."""
        pid = self.instance.process.pid
        self.r.expect("serve: no window before an editor opens", {"none": self.x.toplevels_of(pid) == []},
                      self.x.toplevels_of(pid))
        refusals = {}
        for command, args in (("app.help", {}), ("app.help", {"reference": True}), ("app.online_help", {}),
                              ("app.tour", {"name": "first-beat"}), ("telemetry.consent", {}),
                              ("plugin.selected_editor_open", {}), ("window.get_state", {}),
                              ("window.step_grid", {}), ("window.settings", {})):
            refusals["%s %s" % (command, json.dumps(args))] = kind_of(self.s.call(command, args)) or "answered"
        time.sleep(SETTLE)
        self.r.expect("serve: display and window commands refuse typed ('requires')",
                      {k: v == "requires" for k, v in refusals.items()}, refusals)
        self.r.expect("serve: still no window, engine alive", {"none": self.x.toplevels_of(pid) == [], "alive": self.alive()},
                      self.x.toplevels_of(pid))
        reply = self.s.call("plugin.editor_open", devices["clap"])
        listed = self.s.ok("plugin.editor_get_state").get("editors", [])
        windows = self.x.wait(lambda: self.x.toplevels_of(pid), 10)
        self.r.expect("serve: the editor is the only window", {
            "ok": reply.get("ok"), "one editor": len(listed) == 1, "only it": windows == [e.get("window") for e in listed]},
            {"reply": reply, "listed": listed, "windows": windows})
        self.s.call("plugin.editor_close", devices["clap"])


def connected(instance):
    H.wait_for_socket(instance)
    client = H.connect(instance)
    H.wait_ready(instance, client, H.Transcript(), seconds=120)
    return client, Session(client)


def run_scenario(args, server, serve, recorder, instance, session):
    label = "serve" if serve else "app"
    ping = session.ok("control.ping")
    interface = "none" if serve else "qt"
    recorder.expect("%s ping: editors true, interface %s" % (label, interface),
                    {"editors": ping.get("editors") is True, "interface": ping.get("interface") == interface}, ping)
    devices = load_devices(session, args.clap_dir, args.vst3_dir, args.subject)
    events = Events(instance.socket_path)
    probe = PX.XProbe(server.display)
    try:
        scenario = Scenario(session, events, probe, server, recorder, instance)
        scenario.dismiss_dialogs = args.subject == "lsp"
        if serve:
            scenario.serve_only_editors(devices)
        for fmt in ("clap", "vst3"):
            scenario.parent_checks(fmt, devices[fmt])
            scenario.unplaced_control(fmt, devices[fmt])
            scenario.bad_parents(fmt, devices[fmt])
        # Quit with an editor open: serve mode closes it while its QApplication exists, and exits 0.
        session.call("plugin.editor_open", devices["vst3"])
        session.call("control.quit")
        exited, code, _ = instance.wait_for_exit(60)
        recorder.expect("%s quits cleanly with an editor open" % label, {"exited": exited, "code 0": code == 0},
                        {"exited": exited, "code": code})
    finally:
        events.close()
        probe.close()


def run_mode(args, server, serve, recorder):
    instance = DisplayInstance(args.zene, server, serve)
    instance.spawn()
    try:
        client, session = connected(instance)
        run_scenario(args, server, serve, recorder, instance, session)
        client.close()
    except Exception as error:  # noqa: BLE001 - any failure is this mode's failure, reported with the app's log
        recorder.check("%s run" % ("serve" if serve else "app"), False, "%s: %s" % (type(error).__name__, error))
        instance.dump_log()
    finally:
        instance.close()


def plain_engine_has_no_editors(args, server, recorder):
    """Plain --engine on the same display stays core-only: editors false, editor_open refused 'requires'."""
    instance = DisplayInstance(args.zene, server, serve=True, engine_only=True)
    instance.spawn()
    try:
        client, session = connected(instance)
        ping = session.ok("control.ping")
        reply = session.call("plugin.editor_open", {"target": "trk-0", "plugin": "inst", "parent": 1})
        recorder.expect("plain --engine on a display: editors false, editor_open refused 'requires'", {
            "editors false": ping.get("editors") is False, "interface none": ping.get("interface") == "none",
            "requires": kind_of(reply) == "requires"}, {"ping": ping, "open": reply})
        session.call("control.quit")
        instance.wait_for_exit(30)
        client.close()
    except (H.Timeout, AssertionError, OSError) as error:
        recorder.check("plain --engine run", False, str(error))
    finally:
        instance.close()


def unavailable(args):
    """Why this run cannot happen here (the ctest SKIP), or None."""
    for path in (args.zene, args.clap_dir, args.vst3_dir):
        if not os.path.exists(path):
            return "%s does not exist (build zene and the clap-test-gain / vst3-test-instrument fixtures)" % path
    try:
        import Xlib  # noqa: F401
    except ImportError:
        return "python-xlib is not installed (the probe that reads the private display)"
    return None


def run_session(args, server):
    print("private display %s (%s), window manager: %s" % (server.display, server.name, "KWin" if server.has_wm else "none"))
    recorder = Recorder(args.session)
    try:
        for serve in (False, True):
            run_mode(args, server, serve, recorder)
        plain_engine_has_no_editors(args, server, recorder)
    finally:
        pids = list(server.pids)
        server.stop()
        left = PX.leftover(pids)
        print("stopped %s %s; leftover: %s" % (server.name, server.display, left or "none"))
    failed = [name for name, passed, _ in recorder.results if not passed]
    print("\n%d checks, %d failed" % (len(recorder.results), len(failed)))
    for name in failed:
        print("  FAILED: %s" % name)
    return 1 if failed or left else 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("zene")
    parser.add_argument("clap_dir")
    parser.add_argument("vst3_dir")
    parser.add_argument("--session", choices=("xvnc", "kwin"), required=True)
    parser.add_argument("--subject", choices=("fixtures", "lsp"), default="fixtures")
    args = parser.parse_args()
    args.zene, args.clap_dir, args.vst3_dir = (os.path.abspath(p) for p in (args.zene, args.clap_dir, args.vst3_dir))
    why = unavailable(args)
    if why:
        print("SKIP: %s" % why)
        return SKIP
    try:
        server = (PX.Xvnc() if args.session == "xvnc" else PX.KWinXwayland()).start()
    except PX.Unavailable as reason:
        print("SKIP: %s" % reason)
        return SKIP
    return run_session(args, server)


if __name__ == "__main__":
    sys.exit(main())
