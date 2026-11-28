#!/usr/bin/env python3
"""Private, headless X displays for tests that need real windows (Q050-522), and a probe that reads them.

Nothing here may reach the desktop of the person running the tests:

- Every display is one THIS module started: a headless `Xvnc` (no VNC port, no TCP), or a headless
  `kwin_wayland --virtual` with its own rootless Xwayland. `require_private()` refuses any other display -
  an empty name, `:0`, `:1`, or a display this process did not start - and every function that opens a
  connection or builds an environment calls it first. python-xlib is never handed an empty name (it would
  fall back to $DISPLAY).
- `private_env()` replaces DISPLAY, removes WAYLAND_DISPLAY, points DBUS_SESSION_BUS_ADDRESS at a private bus
  (or at nothing) and XDG_RUNTIME_DIR at a private directory, and silences audio servers.
- `stop()` ends every process it started, verifies each is gone, and removes the lock and socket files of its
  display.

The probe (`XProbe`) is what any third process can do with plain X11 + EWMH: list and stack windows, read
WM_TRANSIENT_FOR / _NET_WM_STATE / _NET_WM_WINDOW_TYPE, ask the window manager to activate or close a window, or
send a window WM_DELETE_WINDOW the way a window manager does on a title-bar click. It never writes a relation onto a
window it does not own: the tests that use it prove the engine sets the relation itself.
"""

import os
import shutil
import signal
import socket
import subprocess
import tempfile
import time

OWNER_DISPLAYS = {"", ":0", ":0.0", ":1", ":1.0"}
_STARTED = set()
SILENT = {"PULSE_SERVER": "unix:/nonexistent", "PIPEWIRE_REMOTE": "/nonexistent", "JACK_NO_START_SERVER": "1",
          "NO_AT_BRIDGE": "1"}


class Unavailable(Exception):
    """A tool the private display needs is not on this machine (the test skips with the reason)."""


def require_private(display):
    """Refuse any display this process did not start itself."""
    if not isinstance(display, str) or display in OWNER_DISPLAYS or display not in _STARTED:
        raise SystemExit("private_x_display: refusing display %r - only a display this test started may be used "
                         "(started: %s)" % (display, sorted(_STARTED)))
    return display


def private_env(base, display, runtime_dir, bus=None):
    """@a base with the display, bus, runtime directory and audio servers replaced by private ones."""
    require_private(display)
    env = {k: v for k, v in base.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "DBUS_SESSION_BUS_ADDRESS",
                                                       "XAUTHORITY", "SESSION_MANAGER", "XDG_SESSION_ID")}
    env.update(SILENT)
    env["DISPLAY"] = display
    env["XDG_RUNTIME_DIR"] = runtime_dir
    env["XDG_SESSION_TYPE"] = "x11"
    env["DBUS_SESSION_BUS_ADDRESS"] = bus or ("unix:path=%s/no-session-bus" % runtime_dir)
    return env


def _display_taken(number):
    path = "/tmp/.X11-unix/X%d" % number
    if os.path.exists("/tmp/.X%d-lock" % number) or os.path.exists(path):
        return True
    probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    try:
        probe.connect("\0" + path)  # the abstract socket an X server also listens on
        return True
    except OSError:
        return False
    finally:
        probe.close()


def _free_numbers():
    first = 150 + os.getpid() % 40
    return [n for n in list(range(first, 199)) + list(range(150, first)) if not _display_taken(n)]


def _wait_connectable(number, process, seconds):
    path = "/tmp/.X11-unix/X%d" % number
    deadline = time.time() + seconds
    while time.time() < deadline:
        if process.poll() is not None:
            return False
        probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        try:
            probe.connect(path)
            return True
        except OSError:
            time.sleep(0.05)
        finally:
            probe.close()
    return False


def _stop_process(process, group=False, seconds=5.0):
    if process is None or process.poll() is not None:
        return
    try:
        if group:
            os.killpg(process.pid, signal.SIGTERM)
        else:
            process.terminate()
        process.wait(seconds)
    except (subprocess.TimeoutExpired, OSError):
        try:
            if group:
                os.killpg(process.pid, signal.SIGKILL)
            else:
                process.kill()
            process.wait(seconds)
        except (subprocess.TimeoutExpired, OSError):
            pass


class Xvnc:
    """A headless X server with no window manager: `Xvnc :N -SecurityTypes None -rfbport -1 -nolisten tcp`."""

    name = "xvnc"

    def __init__(self):
        if shutil.which("Xvnc") is None:
            raise Unavailable("Xvnc is not installed (TigerVNC's headless X server)")
        self.dir = tempfile.mkdtemp(prefix="zene-x-")
        os.chmod(self.dir, 0o700)
        self.runtime = os.path.join(self.dir, "run")
        os.makedirs(self.runtime, mode=0o700)
        self.display = None
        self.process = None
        self.bus = None
        self.has_wm = False
        self.pids = []

    def start(self):
        for number in _free_numbers()[:5]:
            log = open(os.path.join(self.dir, "xvnc-%d.log" % number), "wb")
            cmd = ["Xvnc", ":%d" % number, "-SecurityTypes", "None", "-localhost", "-rfbport", "-1",
                   "-rfbunixpath", os.path.join(self.dir, "vnc.sock"), "-nolisten", "tcp",
                   "-geometry", "1600x1000", "-depth", "24"]
            env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY")}
            process = subprocess.Popen(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, start_new_session=True)
            if _wait_connectable(number, process, 10):
                self.process = process
                self.display = ":%d" % number
                self.pids = [process.pid]
                _STARTED.add(self.display)
                return self
            _stop_process(process)
        raise Unavailable("Xvnc did not come up on a free display (logs in %s)" % self.dir)

    def env(self, base):
        return private_env(base, self.display, self.runtime, self.bus)

    def stop(self):
        _stop_process(self.process, group=True)
        self.process = None
        if self.display:
            _STARTED.discard(self.display)
        shutil.rmtree(self.dir, ignore_errors=True)


class KWinXwayland:
    """A headless KWin Wayland session with its rootless Xwayland on :N, on a private session bus and home.

    KWin is the X11 window manager of its Xwayland clients, as on a Plasma Wayland desktop: the engine and the
    test's parent window are both X11 clients of it (S4 case B1). The X socket is made here and handed over with
    --xwayland-fd, as kwin_wayland_wrapper does."""

    name = "kwin"

    def __init__(self):
        for tool in ("kwin_wayland", "Xwayland", "dbus-daemon"):
            if shutil.which(tool) is None:
                raise Unavailable("%s is not installed" % tool)
        self.dir = tempfile.mkdtemp(prefix="zene-kwin-")
        os.chmod(self.dir, 0o700)
        self.runtime = os.path.join(self.dir, "run")
        self.home = os.path.join(self.dir, "home")
        for path in (self.runtime, self.home, self.home + "/.config", self.home + "/.local/share", self.home + "/.cache"):
            os.makedirs(path, mode=0o700, exist_ok=True)
        self.display = None
        self.process = None
        self.dbus = None
        self.bus = "unix:path=%s/bus" % self.runtime
        self.has_wm = True
        self.sockets = []
        self.lock = None
        self.pids = []

    def _private_base(self):
        env = {k: v for k, v in os.environ.items()
               if k not in ("DISPLAY", "WAYLAND_DISPLAY", "QT_QPA_PLATFORM", "DBUS_SESSION_BUS_ADDRESS", "XAUTHORITY",
                            "SESSION_MANAGER", "KDE_FULL_SESSION", "XDG_SESSION_ID", "XDG_SEAT", "XDG_VTNR",
                            "XDG_SESSION_TYPE", "XDG_CURRENT_DESKTOP")}
        env.update(SILENT)
        env.update({"HOME": self.home, "XDG_CONFIG_HOME": self.home + "/.config",
                    "XDG_DATA_HOME": self.home + "/.local/share", "XDG_CACHE_HOME": self.home + "/.cache",
                    "XDG_RUNTIME_DIR": self.runtime, "DBUS_SESSION_BUS_ADDRESS": self.bus})
        return env

    def _start_bus(self):
        self.dbus = subprocess.Popen(["dbus-daemon", "--session", "--nofork", "--nopidfile", "--address", self.bus],
                                     env=self._private_base(), stdout=subprocess.DEVNULL,
                                     stderr=open(os.path.join(self.dir, "dbus.log"), "wb"), start_new_session=True)
        deadline = time.time() + 10
        while time.time() < deadline and not os.path.exists(self.runtime + "/bus"):
            if self.dbus.poll() is not None:
                raise Unavailable("the private dbus-daemon exited (%s)" % self.dbus.returncode)
            time.sleep(0.05)
        self.pids.append(self.dbus.pid)

    def _bind(self, number):
        path = "/tmp/.X11-unix/X%d" % number
        os.makedirs("/tmp/.X11-unix", exist_ok=True)
        fs = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        fs.bind(path)
        fs.listen(16)
        ab = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        ab.bind("\0" + path)
        ab.listen(16)
        self.lock = "/tmp/.X%d-lock" % number
        with open(self.lock, "w") as handle:
            handle.write("%10d\n" % os.getpid())
        self.sockets = [fs, ab]
        return path

    def start(self):
        self._start_bus()
        number = _free_numbers()[0]
        self._bind(number)
        self.display = ":%d" % number
        _STARTED.add(self.display)
        env = self._private_base()
        fds = [s.fileno() for s in self.sockets]
        cmd = ["kwin_wayland", "--virtual", "--no-lockscreen", "--width", "1600", "--height", "1000",
               "--socket", "zene-kwin-%d" % os.getpid(), "--xwayland", "--xwayland-display", self.display]
        for fd in fds:
            cmd += ["--xwayland-fd", str(fd)]
        self.process = subprocess.Popen(cmd, env=env, pass_fds=fds, start_new_session=True,
                                        stdout=open(os.path.join(self.dir, "kwin.log"), "wb"), stderr=subprocess.STDOUT)
        self.pids.append(self.process.pid)
        with open(self.lock, "w") as handle:
            handle.write("%10d\n" % self.process.pid)
        if not self._wait_wm(30):
            log = self.log_tail()
            self.stop()
            raise Unavailable("kwin_wayland did not manage its Xwayland display within 30 s: %s" % log)
        return self

    def _wait_wm(self, seconds):
        """Until KWin is the window manager of the X display (_NET_SUPPORTING_WM_CHECK on the root window)."""
        deadline = time.time() + seconds
        while time.time() < deadline:
            if self.process.poll() is not None:
                return False
            try:
                probe = XProbe(self.display)
                ok = probe.wm_name() is not None
                probe.close()
                if ok:
                    return True
            except Exception:  # noqa: BLE001 - Xwayland is still starting
                pass
            time.sleep(0.2)
        return False

    def log_tail(self):
        try:
            with open(os.path.join(self.dir, "kwin.log"), errors="replace") as handle:
                return handle.read()[-1500:]
        except OSError:
            return ""

    def env(self, base):
        return private_env(base, self.display, self.runtime, self.bus)

    def stop(self):
        _stop_process(self.process, group=True)
        _stop_process(self.dbus, group=True)
        for sock in self.sockets:
            sock.close()
        self.sockets = []
        if self.display:
            number = int(self.display[1:])
            for path in ("/tmp/.X%d-lock" % number, "/tmp/.X11-unix/X%d" % number):
                try:
                    if os.path.exists(path):
                        os.unlink(path)
                except OSError:
                    pass
            _STARTED.discard(self.display)
        shutil.rmtree(self.dir, ignore_errors=True)


def leftover(pids):
    """The pids of @a pids that still exist, with their command lines (for the test's report)."""
    alive = []
    for pid in pids:
        try:
            with open("/proc/%d/cmdline" % pid, "rb") as handle:
                alive.append((pid, handle.read().replace(b"\0", b" ").decode(errors="replace")))
        except OSError:
            pass
    return alive


class XProbe:
    """A python-xlib connection to a private display, reading and poking top-level windows from outside."""

    def __init__(self, display_name):
        from Xlib import X, Xatom, Xutil, display, error  # python-xlib, imported here so a missing one skips
        from Xlib.protocol import event
        self.X, self.Xatom, self.Xutil, self.error, self.event = X, Xatom, Xutil, error, event
        self.d = display.Display(require_private(display_name))
        self.d.set_error_handler(lambda *a: None)  # a window that went away is not this probe's failure
        self.root = self.d.screen().root

    def close(self):
        try:
            self.d.close()
        except Exception:  # noqa: BLE001
            pass

    def atom(self, name):
        return self.d.intern_atom(name)

    def _prop(self, wid, name):
        try:
            prop = self.d.create_resource_object("window", wid).get_full_property(self.atom(name), self.X.AnyPropertyType)
        except self.error.XError:
            return None
        return prop.value if prop else None

    def wm_name(self):
        check = self._prop(self.root.id, "_NET_SUPPORTING_WM_CHECK")
        if not check:
            return None
        name = self._prop(int(check[0]), "_NET_WM_NAME")
        return name.decode("utf-8", "replace") if isinstance(name, bytes) else (name or "")

    def stacking(self):
        value = self._prop(self.root.id, "_NET_CLIENT_LIST_STACKING")
        return [int(w) for w in value] if value is not None else []

    def active(self):
        value = self._prop(self.root.id, "_NET_ACTIVE_WINDOW")
        return int(value[0]) if value is not None and len(value) else 0

    def above(self, a, b):
        order = self.stacking()
        return order.index(a) > order.index(b) if a in order and b in order else None

    def transient_for(self, wid):
        value = self._prop(wid, "WM_TRANSIENT_FOR")
        return int(value[0]) if value is not None and len(value) else 0

    def atoms(self, wid, name):
        value = self._prop(wid, name)
        return [self.d.get_atom_name(int(a)) for a in value] if value is not None else []

    def title(self, wid):
        name = self._prop(wid, "_NET_WM_NAME") or self._prop(wid, "WM_NAME")
        return name.decode("utf-8", "replace") if isinstance(name, bytes) else name

    def pid(self, wid):
        value = self._prop(wid, "_NET_WM_PID")
        return int(value[0]) if value is not None and len(value) else None

    def exists(self, wid):
        try:
            self.d.create_resource_object("window", wid).get_attributes()
            return True
        except self.error.XError:
            return False

    def viewable(self, wid):
        try:
            return self.d.create_resource_object("window", wid).get_attributes().map_state == self.X.IsViewable
        except self.error.XError:
            return False

    def toplevels_of(self, pid):
        """Viewable top-level windows whose _NET_WM_PID is @a pid: the window manager's client list where there is
        one, else the root window's children (with no window manager every top-level is one of them)."""
        managed = self._prop(self.root.id, "_NET_CLIENT_LIST")
        candidates = [int(w) for w in managed] if managed is not None else [c.id for c in self.root.query_tree().children]
        return [wid for wid in candidates if self.pid(wid) == pid and self.viewable(wid)]

    def wait(self, predicate, seconds=10.0, step=0.02):
        deadline = time.time() + seconds
        while time.time() < deadline:
            value = predicate()
            if value:
                return value
            time.sleep(step)
        return predicate()

    # ---- a top-level window of the test's own: the stand-in for a front end's window ----
    def create_window(self, title, x=100, y=100, width=700, height=500):
        X = self.X
        window = self.root.create_window(x, y, width, height, 0, self.d.screen().root_depth, X.InputOutput,
                                         X.CopyFromParent, background_pixel=self.d.screen().white_pixel,
                                         event_mask=X.StructureNotifyMask)
        window.set_wm_name(title)
        window.change_property(self.atom("_NET_WM_NAME"), self.atom("UTF8_STRING"), 8, title.encode())
        window.change_property(self.atom("_NET_WM_PID"), self.Xatom.CARDINAL, 32, [os.getpid()])
        window.set_wm_hints(flags=self.Xutil.InputHint, input=1)
        window.set_wm_protocols([self.atom("WM_DELETE_WINDOW")])
        window.map()
        self.d.sync()
        return window.id

    def destroy_window(self, wid):
        self.d.create_resource_object("window", wid).destroy()
        self.d.sync()

    # ---- requests a window manager answers, and the message it sends ----
    def _client_message(self, wid, name, data, to_root=True):
        target = self.d.create_resource_object("window", wid)
        message = self.event.ClientMessage(window=target, client_type=self.atom(name), data=(32, (data + [0] * 5)[:5]))
        if to_root:
            self.root.send_event(message, event_mask=self.X.SubstructureRedirectMask | self.X.SubstructureNotifyMask)
        else:
            target.send_event(message)
        self.d.flush()

    def activate(self, wid):
        # source 2 = a pager: the window manager treats it as the user's own request (EWMH _NET_ACTIVE_WINDOW).
        self._client_message(wid, "_NET_ACTIVE_WINDOW", [2, self.X.CurrentTime, 0])

    def close_via_wm(self, wid):
        # _NET_CLOSE_WINDOW: the window manager sends WM_DELETE_WINDOW, as for a click on the title bar's close.
        self._client_message(wid, "_NET_CLOSE_WINDOW", [self.X.CurrentTime, 2])

    def send_delete(self, wid):
        # What a window manager sends the client on a title-bar close (ICCCM WM_DELETE_WINDOW), with no WM present.
        self._client_message(wid, "WM_PROTOCOLS", [self.atom("WM_DELETE_WINDOW"), self.X.CurrentTime], to_root=False)
