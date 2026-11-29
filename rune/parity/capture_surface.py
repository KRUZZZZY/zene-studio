#!/usr/bin/env python3
"""Capture the live control surface for the Rune parity inventory (Q050-516).

Starts the engine (`zene --engine`) in a throwaway sandbox - its own HOME and XDG folders, its own
`--config` naming the Dummy audio device (no sound), TMPDIR in the sandbox, no DISPLAY or
WAYLAND_DISPLAY - asks it for `control.ping` and `control.commands_list`, quits it, and writes
`control-surface.json`: the engine's version and, per command, its id, group, `mutating` and
`requires`. `check_inventory.py` judges `inventory.json` against that file.

    python3 -I rune/parity/capture_surface.py --engine BUILD/zene --out rune/parity/control-surface.json

The sandbox lives under --scratch (default: a new temporary directory) and is removed afterwards.
Only the process this script started is ever signalled.
"""

import argparse
import datetime
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time

DUMMY = "Dummy (no sound output)"
READY_S = 60.0


def sandbox(root):
    """The engine's world: (config path, environment)."""
    dirs = {k: os.path.join(root, k) for k in ("home", "config", "data", "workspace", "tmp")}
    for d in dirs.values():
        os.makedirs(d, exist_ok=True)
    config = os.path.join(root, "zenerc.xml")
    with open(config, "w", encoding="utf-8") as f:
        f.write('<?xml version="1.0"?>\n<!DOCTYPE lmms-config-file>\n'
                '<lmmsconfig version="0.2.0-alpha" configversion="3">\n'
                f'  <app configured="1"/>\n  <audioengine audiodev="{DUMMY}"/>\n'
                f'  <paths workingdir="{dirs["workspace"]}"/>\n</lmmsconfig>\n')
    env = {"PATH": os.environ.get("PATH", "/usr/bin:/bin"), "LANG": "C.UTF-8",
           "HOME": dirs["home"], "XDG_CONFIG_HOME": dirs["config"], "XDG_DATA_HOME": dirs["data"],
           "TMPDIR": dirs["tmp"], "QT_QPA_PLATFORM": "offscreen", "LMMS_STEM_OFFLINE": "1"}
    return config, env


class Client:
    """One JSON-lines connection; every wait is bounded."""

    def __init__(self, path):
        self.sock = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        self.sock.settimeout(30.0)
        self.sock.connect(path)
        self.buf = b""
        self.next_id = 1

    def call(self, cmd, args=None):
        rid = self.next_id
        self.next_id += 1
        line = json.dumps({"id": rid, "cmd": cmd, "args": args or {}, "proto": 1}) + "\n"
        self.sock.sendall(line.encode())
        while True:
            reply = json.loads(self._line())
            if reply.get("id") == rid:
                if not reply.get("ok"):
                    raise RuntimeError(f"{cmd}: {reply.get('error')}")
                return reply.get("result", {})

    def _line(self):
        while b"\n" not in self.buf:
            chunk = self.sock.recv(1 << 20)
            if not chunk:
                raise RuntimeError("the engine closed the connection")
            self.buf += chunk
        line, self.buf = self.buf.split(b"\n", 1)
        return line.decode()


def connect_ready(path, proc):
    """A connection once `control.ping` says engine_ready, within READY_S."""
    t0 = time.monotonic()
    while time.monotonic() - t0 < READY_S:
        if proc.poll() is not None:
            raise RuntimeError(f"the engine exited early with {proc.returncode}")
        try:
            c = Client(path)
            if c.call("control.ping").get("engine_ready"):
                return c
        except (OSError, RuntimeError, ValueError):
            pass
        time.sleep(0.1)
    raise RuntimeError(f"the engine was not ready within {READY_S} s")


def surface(c, engine):
    ping = c.call("control.ping")
    cmds = c.call("control.commands_list")["commands"]
    rows = sorted(({"id": x["id"], "group": x["group"], "mutating": bool(x.get("mutating")),
                    "requires": sorted(x.get("requires") or [])} for x in cmds), key=lambda r: r["id"])
    groups = {}
    for r in rows:
        groups[r["group"]] = groups.get(r["group"], 0) + 1
    return {"schema": 1, "captured_at": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
            "how": "rune/parity/capture_surface.py: zene --engine in a sandbox (own HOME, --config, Dummy audio)",
            "engine_binary": os.path.basename(engine), "engine_version": ping.get("version"),
            "interface": ping.get("interface"), "proto": ping.get("proto"),
            "count": len(rows), "group_count": len(groups), "groups": dict(sorted(groups.items())), "commands": rows}


def stop(proc, c):
    try:
        c.call("control.quit", {"save": False})
    except (OSError, RuntimeError, ValueError):
        pass
    try:
        proc.wait(timeout=20)
    except subprocess.TimeoutExpired:
        proc.terminate()
        proc.wait(timeout=10)


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--engine", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--scratch", default=None)
    a = ap.parse_args()
    root = tempfile.mkdtemp(prefix="zene-surface-", dir=a.scratch)
    config, env = sandbox(root)
    sock = os.path.join(root, "e.sock")
    proc = subprocess.Popen([a.engine, "--config", config, "--control-socket", sock, "--engine"], cwd=root, env=env,
                            stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    try:
        c = connect_ready(sock, proc)
        data = surface(c, a.engine)
        stop(proc, c)
    finally:
        if proc.poll() is None:
            proc.terminate()
            proc.wait(timeout=10)
        shutil.rmtree(root, ignore_errors=True)
    with open(a.out, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=1)
        f.write("\n")
    print(f"{data['count']} commands in {data['group_count']} groups from {data['engine_version']} -> {a.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
