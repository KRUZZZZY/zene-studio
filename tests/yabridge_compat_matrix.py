#!/usr/bin/env python3
"""Run the yabridge (Wine bridge) slice of the plug-in compatibility matrix (Q050-098) and write the results.

  python3 tests/yabridge_compat_matrix.py --zene build/zene --probe build/tests/PluginCompatEditorProbe \
      --root /tmp/zene-yb098 --fetch /tmp/zene-yb098/pkgs --display :99 \
      --out docs/plugin-compat/results-yabridge-linux-x86_64.json
  python3 tests/yabridge_compat_matrix.py ... --baseline docs/plugin-compat/results-yabridge-linux-x86_64.json
  python3 tests/yabridge_compat_matrix.py ... --pin

The subjects (docs/plugin-compat/yabridge-subjects.json) pin one yabridge version and the Windows builds of a few
plug-ins. --fetch downloads and hash-verifies them; the setup builds a throwaway Wine prefix under --root/home,
copies the Windows plug-ins into the prefix's standard VST3/CLAP folders and runs `yabridgectl add` + `sync`, so the
Linux wrappers land in ~/.vst3/yabridge and ~/.clap/yabridge exactly as a user's would. Each subject is then measured
in a FRESH Zene instance (a host crash is that subject's failure, not the run's) whose HOME is that home, so the
default folders are what is exercised - no plugin.paths_set override:

  listed / load / state   over the control socket (plugin.list, plugin.load, plugin.param_*,
                          plugin.state_save / plugin.state_load - the native matrix's round-trip)
  audio                   one note clip rendered with render.queue_add and measured (peak/RMS of the WAV), taken
                          BEFORE the state round-trip moves parameters to their extremes (a moved volume would
                          silence the render). An effect is rendered through the in-tree TripleOscillator, loaded
                          first on the same track, so the chain is source -> bridged effect -> master.
  editor                  the in-process PluginCompatEditorProbe on a real (virtual) X display, as for the
                          native matrix, with ZENE_COMPAT_PROBE_HOME pointing at the synced home.

Give --root a SHORT path: the bridge's endpoint sockets live under it and a long one fails with
"File name too long". What a cell means is in tests/plugin_compat_lib.py. Only combinations this runner actually
exercised may appear in the results; tests/plugin-compat-matrix-gate.py is what keeps the published page to that.

Exit code: with --baseline, 1 when a pass regressed. Without one, 1 when any measured cell is fail or not_run
(a display-less run records editor not_run and therefore exits 1 - the published run always has a display), so
the exit code means the same thing the matrix says. The results file is written either way.
"""
import argparse
import datetime
import json
import math
import os
import pathlib
import platform
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import wave

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import control_socket_harness as H  # noqa: E402
import plugin_compat_lib as L  # noqa: E402
import plugin_compat_steps as S  # noqa: E402

CALL_TIMEOUT = 600
RENDER_TIMEOUT_S = 600
PEAK_FLOOR = 0.01  # an audio pass must be audibly there, not a silent render with a header


def run_checked(argv, env, what, timeout=900):
    run = subprocess.run(argv, env=env, capture_output=True, text=True, timeout=timeout)
    if run.returncode != 0:
        raise SystemExit("%s failed (exit %d): %s" % (what, run.returncode, (run.stderr or run.stdout)[-800:]))
    return run


def wine_version():
    if not shutil.which("wine"):
        return "wine not found"
    run = subprocess.run(["wine", "--version"], capture_output=True, text=True, timeout=60)
    return (run.stdout or run.stderr).strip() or "unknown"


def binary_of(root, subject):
    path = pathlib.Path(root) / subject["package_dir"] / subject.get("binary", subject["file"])
    return path if path.is_file() else None


def fetch_all(args, subjects):
    for name, package in subjects["packages"].items():
        L.fetch_package(name, package, args.root, args.fetch)


def bridge_env(home, root):
    env = dict(os.environ)
    env.update({"HOME": str(home), "XDG_DATA_HOME": str(home / ".local" / "share"),
                "XDG_CONFIG_HOME": str(home / ".config"), "XDG_CACHE_HOME": str(home / ".cache"),
                "XDG_RUNTIME_DIR": str(pathlib.Path(root) / "rt"), "TMPDIR": str(pathlib.Path(root) / "tmp"),
                "WINEPREFIX": str(home / ".wine"), "WINEARCH": "win64", "WINEDLLOVERRIDES": "mscoree,mshtml="})
    return env


def copy_windows_plugins(args, subjects, home):
    common = home / ".wine" / "drive_c" / "Program Files" / "Common Files"
    # Both standard folders must exist for yabridgectl add even when the selected subjects use only one format
    # (measured: a VST3-only --only run failed with "Directory could not be found" for the CLAP folder).
    for sub in ("VST3", "CLAP"):
        (common / sub).mkdir(parents=True, exist_ok=True)
    for subject in subjects["subjects"]:
        src = pathlib.Path(args.root) / subject["package_dir"] / subject["zip_path"]
        dst = common / ("VST3" if subject["format"] == "vst3" else "CLAP") / src.name
        if dst.exists():
            continue
        if src.is_dir():
            shutil.copytree(src, dst)
        elif src.is_file():
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
        else:
            raise SystemExit("subject %s: %s is neither the unpacked bundle nor a file" % (subject["id"], src))


def sync_yabridge(args, subjects, home):
    env = bridge_env(home, args.root)
    ctl = str(home / ".local" / "share" / "yabridge" / "yabridgectl")
    common = home / ".wine" / "drive_c" / "Program Files" / "Common Files"
    for sub in ("VST3", "CLAP"):
        run_checked([ctl, "add", str(common / sub)], env, "yabridgectl add %s" % sub)
    run_checked([ctl, "sync"], env, "yabridgectl sync")
    if not (home / ".vst3" / "yabridge").is_dir() or not (home / ".clap" / "yabridge").is_dir():
        raise SystemExit("yabridgectl sync produced no ~/.vst3/yabridge or ~/.clap/yabridge under %s" % home)


def setup_home(args, subjects):
    root = pathlib.Path(args.root)
    home = root / "home"
    sample = home / ".vst3" / "yabridge" / "Nekobi.vst3" / "Contents" / "x86_64-linux" / "Nekobi.so"
    if len(str(sample)) > 100:
        raise SystemExit("--root %s is too long for the bridge's endpoint sockets (%d chars for %s): use a short path like /tmp/zene-yb098"
                         % (args.root, len(str(sample)), sample))
    for sub in (".local/share", ".config", ".cache"):
        (home / sub).mkdir(parents=True, exist_ok=True)
    (root / "rt").mkdir(parents=True, exist_ok=True)
    (root / "tmp").mkdir(parents=True, exist_ok=True)
    installed = home / ".local" / "share" / "yabridge" / "yabridgectl"
    if not installed.exists():
        src = root / subjects["packages"]["yabridge"]["dir"] / "yabridge"
        shutil.copytree(src, installed.parent)
    env = bridge_env(home, root)
    if not (home / ".wine" / "system.reg").exists():
        run_checked(["wineboot", "--init"], env, "wineboot --init", timeout=600)
    copy_windows_plugins(args, subjects, home)
    sync_yabridge(args, subjects, home)
    return home


def instance_env(args, home):
    env = bridge_env(home, args.root)
    env["QT_QPA_PLATFORM"] = "offscreen"
    plugins = pathlib.Path(args.zene).resolve().parent / "plugins"
    if plugins.is_dir():
        env["LMMS_PLUGIN_DIR"] = str(plugins)
    return env


class Session:
    """One live instance in the synced home, reachable by the same calls the native matrix makes."""

    def __init__(self, args, home):
        self.instance = H.start_instance(args.zene, extra_env=instance_env(args, home))
        H.wait_for_socket(self.instance, 120)
        self.client = H.connect(self.instance)
        H.wait_ready(self.instance, self.client, H.Transcript(), 120)
        self.serial = 0

    def call(self, command, arguments=None, timeout=CALL_TIMEOUT):
        self.serial += 1
        return self.client.call(self.serial, command, arguments or {}, timeout=timeout)

    def result(self, command, arguments=None):
        reply = self.call(command, arguments)
        if not reply.get("ok"):
            raise KeyError("%s refused: %s" % (command, reply.get("error")))
        return reply.get("result") or {}

    def close(self):
        self.instance.close()


def find_device(session, subject):
    for device in session.result("plugin.list", {"format": subject["format"]}).get("devices", []):
        if device.get("name") == subject["name"]:
            return device
    return None


def triple_oscillator_device(session):
    for device in session.result("plugin.list").get("devices", []):
        if "TripleOscillator" in str(device.get("name")) or "TripleOscillator" in str(device.get("display_name")):
            return device["id"]
    return None


def error_text(reply):
    error = reply.get("error", {})
    return "%s: %s" % (error.get("kind", "error"), error.get("message", ""))


def load_subject(session, subject, device):
    """(track, plugin id) on a fresh track; an effect gets the TripleOscillator source first. None when load refused."""
    track = session.result("track.add", {"type": "instrument"})["track"]
    if subject["kind"] == "effect":
        source = triple_oscillator_device(session)
        if source:
            session.call("plugin.load", {"target": track, "device": source})
    loaded = session.call("plugin.load", {"target": track, "device": device["id"]})
    if not loaded.get("ok"):
        return track, None, error_text(loaded)
    return track, loaded["result"]["id"], ""


def wav_stats(path):
    with wave.open(path, "rb") as handle:
        frames, rate, width = handle.getnframes(), handle.getframerate(), handle.getsampwidth()
        raw = handle.readframes(frames)
    if width != 2 or not raw:
        return {"frames": frames, "rate": rate, "peak": 0.0, "rms": 0.0}
    values = struct.unpack("<%dh" % (len(raw) // 2), raw)
    peak = max(abs(v) for v in values) / 32768.0
    rms = math.sqrt(sum(v * v for v in values) / len(values)) / 32768.0
    return {"frames": frames, "rate": rate, "peak": peak, "rms": rms}


def wait_render(session, task):
    deadline = time.time() + RENDER_TIMEOUT_S
    while time.time() < deadline:
        for row in session.result("app.tasks").get("tasks", []):
            if row.get("id") == task and row.get("state") in ("done", "failed", "cancelled"):
                return row.get("state")
        time.sleep(1.0)
    return "timeout"


def audio_step(session, track, out):
    try:
        clip = session.result("clip.add", {"track": track, "position": 0})["clip"]
        session.result("note.add", {"clip": clip, "key": 60, "position": 0, "length": 192, "velocity": 100})
        task = session.result("render.queue_add", {"out": str(out)}).get("task")
        state = wait_render(session, task)
        if state != "done" or not out.exists():
            return L.cell("fail", "render.queue_add ended %s (task %s)" % (state, task))
        stats = wav_stats(str(out))
        audible = stats["peak"] > PEAK_FLOOR and stats["frames"] > 0
        detail = "rendered %d frames at %d Hz, peak %.4f, rms %.4f" % (stats["frames"], stats["rate"], stats["peak"], stats["rms"])
        return L.cell("pass" if audible else "fail", detail + ("" if audible else "; the render is silent"))
    except (H.Timeout, KeyError, OSError, wave.Error) as exc:
        return L.cell("fail", "the audio render did not complete: %s" % exc)


def socket_steps(args, subject, home):
    steps = {}
    session = Session(args, home)
    try:
        device = find_device(session, subject)
        if device is None:
            steps["listed"] = L.cell("fail", "plugin.list names no %s plug-in called %r in the default folders under the synced home"
                                     % (subject["format"], subject["name"]))
            return steps
        steps["listed"] = L.cell("pass" if device.get("loadable") else "fail",
                                 "dev id differs per run; file " + device.get("file", ""))
        track, plugin, refusal = load_subject(session, subject, device)
        if plugin is None:
            steps["load"] = L.cell("fail", "plugin.load: " + refusal)
            return steps
        steps["load"] = L.cell("pass", "plugin.load put it on a track as %s" % plugin)
        # Audio before state: the round-trip below moves parameters to their far ends (measured: CLAP Nekobi's
        # volume among them), which would silence a render taken afterwards and misreport a working plug-in.
        out = pathlib.Path(args.root) / "renders" / (subject["id"] + ".wav")
        out.parent.mkdir(parents=True, exist_ok=True)
        steps["audio"] = audio_step(session, track, out)
        with tempfile.TemporaryDirectory(prefix="zene-yb-state-") as folder:
            steps["state"] = S.state_roundtrip(session, track, plugin, folder)
    except (H.Timeout, OSError, KeyError) as exc:
        steps.setdefault("load", L.cell("fail", "the instance stopped answering: %s" % exc))
    finally:
        session.close()
    return steps


def editor_step(args, subject, home):
    if not args.probe or not args.display:
        return L.cell("not_run", "no display for the editor probe (give --display and --probe)")
    env = dict(os.environ)
    env.update(instance_env(args, home))
    env.update({"DISPLAY": args.display, "QT_QPA_PLATFORM": "xcb",
                "ZENE_COMPAT_PROBE_HOME": str(home),
                "ZENE_COMPAT_PROBE": json.dumps({"id": subject["id"], "format": subject["format"], "name": subject["name"],
                                                 "kind": subject["kind"], "vst3_dirs": [], "clap_dirs": []})})
    run = subprocess.run([args.probe, "probe"], env=env, capture_output=True, text=True, timeout=900)
    for line in run.stdout.splitlines():
        if line.startswith("COMPAT_PROBE_RESULT "):
            return json.loads(line.split(" ", 1)[1])["editor"]
    return L.cell("fail", "the probe produced no result (exit %d: %s)" % (run.returncode, (run.stderr or run.stdout)[-160:].strip()))


def measure(args, subject, home):
    steps = socket_steps(args, subject, home)
    for step in ("load", "state", "audio"):
        steps.setdefault(step, L.cell("not_run", "not reached"))
    steps["editor"] = editor_step(args, subject, home)
    return {step: steps[step] for step in L.YB_STEPS}


def environment(args, subjects, home):
    release = {}
    with open("/etc/os-release") as handle:
        release = dict(line.rstrip().split("=", 1) for line in handle if "=" in line)
    session = Session(args, home)
    try:
        version = session.call("control.version")["result"]["version"]
    finally:
        session.close()
    return {"os": release.get("PRETTY_NAME", "").strip('"'), "kernel": platform.release(), "machine": platform.machine(),
            "display": args.display_note, "zene_binary_sha256": L.sha256_of(args.zene),
            "date_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
            "zene_version": version, "yabridge_version": subjects["packages"]["yabridge"]["version"],
            "wine_version": wine_version()}


def run_all(args, subjects, home):
    rows = []
    for subject in subjects["subjects"]:
        binary = binary_of(args.root, subject)
        row = {key: subject[key] for key in ("id", "title", "format", "kind", "package")}
        row["host_modules"] = subject["host_modules"]
        row["binary"] = subject["file"]
        row["binary_sha256"] = L.sha256_of(binary) if binary else "missing"
        row["steps"] = measure(args, subject, home)
        rows.append(row)
        print("%-28s %s" % (subject["id"], " ".join("%s=%s" % (s, L.outcome_of(row, s)) for s in L.YB_STEPS)), flush=True)
    return rows


def report_changes(changes):
    worse = [c for c in changes if c["was"] == "pass" and c["now"] != "pass"]
    for change in changes:
        print("CHANGED %-40s %s -> %s %s" % (change["case"], change["was"], change["now"], change["detail"][:80]))
    print("%d case(s) changed, %d regression(s)" % (len(changes), len(worse)))
    return 1 if worse else 0


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--zene")
    parser.add_argument("--probe")
    parser.add_argument("--root", default="/tmp/zene-yb098", help="short scratch root (Wine prefix, home, renders)")
    parser.add_argument("--fetch", help="download and verify the pinned packages into this directory first")
    parser.add_argument("--display", default="", help="an X display for the editor probe (empty: editors are not_run)")
    parser.add_argument("--display-note", default="none")
    parser.add_argument("--subjects", default=str(L.YABRIDGE_SUBJECTS))
    parser.add_argument("--out")
    parser.add_argument("--baseline")
    parser.add_argument("--only", action="append", default=[], help="run only this subject id (repeatable)")
    parser.add_argument("--pin", action="store_true", help="record each plug-in binary's sha256 in the subjects file after the run")
    args = parser.parse_args()
    subjects = L.load_json(args.subjects)
    if args.fetch:
        fetch_all(args, subjects)
    # Setup syncs the full pinned set; --only narrows only what is measured (a VST3-only selection must not leave
    # the CLAP folder empty for yabridgectl to reject - measured in round 2 setup).
    home = setup_home(args, subjects)
    if args.only:
        subjects["subjects"] = [s for s in subjects["subjects"] if s["id"] in args.only]
    results = {"schema": 1, "run": environment(args, subjects, home), "rows": run_all(args, subjects, home)}
    if args.out:
        L.write_json(args.out, results)
    if args.pin:
        pins = {row["id"]: row["binary_sha256"] for row in results["rows"]}
        full = L.load_json(args.subjects)
        for subject in full["subjects"]:
            subject["binary_sha256"] = pins.get(subject["id"], subject.get("binary_sha256", ""))
        L.write_json(args.subjects, full)
    if args.baseline:
        return report_changes(L.compare_results(L.load_json(args.baseline), results, L.YB_STEPS))
    incomplete = ["%s/%s=%s" % (row["id"], step, L.outcome_of(row, step)) for row in results["rows"]
                  for step in L.YB_STEPS if L.outcome_of(row, step) in ("fail", "not_run")]
    if incomplete:
        print("%d cell(s) did not pass: %s" % (len(incomplete), ", ".join(incomplete)))
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
