#!/usr/bin/env python3
"""Deterministic regression test for the bridged-home editor probe (Q050-098 round 2).

The round-1 review found that the editor probe printed `listed:false` / editor `not_run` yet still exited 0
("3 passed, 0 failed"), so reversing the `ZENE_COMPAT_PROBE_HOME` handling in
tests/src/gui/PluginCompatEditorProbe.cpp passed every test. This driver closes that hole: it runs the probe
against a synced yabridge home with ZENE_COMPAT_PROBE_REQUIRE=1 - the mode in which the probe itself fails
unless the subject is listed and its editor outcome is pass - and checks BOTH the probe's exit code and the
printed COMPAT_PROBE_RESULT cell. Exit 0 only when the bridged plug-in is listed and its editor passes.

Prerequisite (the same setup docs/PLUGIN-COMPATIBILITY.md documents): a yabridge home synced by
tests/yabridge_compat_matrix.py under --home's parent root (default /tmp/zene-yb098/home), plus an X display
(default :99, e.g. Xvfb or Xvnc) for the editor. Missing prerequisites are exit 1 with the reason named,
never a silent pass.

Usage:
  python3 tests/yabridge_editor_probe_regression.py --probe build/tests/PluginCompatEditorProbe \
      --home /tmp/zene-yb098/home --display :99
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys

SUBJECT = {"id": "yb-vst3-dragonfly-room", "format": "vst3", "name": "Dragonfly Room Reverb",
           "kind": "effect", "vst3_dirs": [], "clap_dirs": []}
PROBE_TIMEOUT_S = 900


def probe_env(home, display):
    root = pathlib.Path(home).parent
    (root / "rt").mkdir(parents=True, exist_ok=True)
    (root / "tmp").mkdir(parents=True, exist_ok=True)
    env = dict(os.environ)
    env.update({"DISPLAY": display, "QT_QPA_PLATFORM": "xcb",
                "ZENE_COMPAT_PROBE_HOME": str(home), "ZENE_COMPAT_PROBE_REQUIRE": "1",
                "ZENE_COMPAT_PROBE": json.dumps(SUBJECT),
                "XDG_RUNTIME_DIR": str(root / "rt"), "TMPDIR": str(root / "tmp"),
                "WINEPREFIX": str(pathlib.Path(home) / ".wine")})
    return env


def check_home(home):
    wrappers = pathlib.Path(home) / ".vst3" / "yabridge" / "DragonflyRoomReverb.vst3"
    if not wrappers.is_dir():
        return "no synced yabridge wrapper at %s - run tests/yabridge_compat_matrix.py once to sync --home" % wrappers
    if not (pathlib.Path(home) / ".wine" / "system.reg").is_file():
        return "no Wine prefix under %s - run tests/yabridge_compat_matrix.py once to sync --home" % home
    return ""


def parse_result(stdout):
    for line in stdout.splitlines():
        if line.startswith("COMPAT_PROBE_RESULT "):
            return json.loads(line.split(" ", 1)[1])
    return None


def judge(run, result):
    """(ok, reason) from the probe's exit code and its printed cell - both must say the editor passed."""
    if run.returncode != 0:
        return False, "probe exited %d (ZENE_COMPAT_PROBE_REQUIRE failed it)" % run.returncode
    if result is None:
        return False, "the probe printed no COMPAT_PROBE_RESULT"
    if result.get("listed") is not True:
        return False, "listed is %r, not true" % (result.get("listed"),)
    editor = (result.get("editor") or {}).get("outcome")
    if editor != "pass":
        return False, "editor outcome is %r, not pass" % (editor,)
    return True, "listed and editor pass for %s" % SUBJECT["id"]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--probe", required=True, help="path to the built PluginCompatEditorProbe binary")
    parser.add_argument("--home", default="/tmp/zene-yb098/home", help="the synced yabridge home")
    parser.add_argument("--display", default=":99", help="X display for the editor (Xvfb/Xvnc)")
    args = parser.parse_args()
    problem = check_home(args.home)
    if problem:
        print("FAIL: %s" % problem)
        return 1
    run = subprocess.run([args.probe, "probe"], env=probe_env(args.home, args.display),
                         capture_output=True, text=True, timeout=PROBE_TIMEOUT_S)
    result = parse_result(run.stdout)
    ok, reason = judge(run, result)
    print("%s: %s" % ("PASS" if ok else "FAIL", reason))
    if result is not None:
        print("probe listed=%r editor=%s" % (result.get("listed"), (result.get("editor") or {}).get("outcome")))
    if not ok:
        print((run.stderr or run.stdout)[-1200:])
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
