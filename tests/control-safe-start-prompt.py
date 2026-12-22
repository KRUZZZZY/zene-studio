#!/usr/bin/env python3
"""The safe-start notice at the REAL startup, after a crash (cluster gui-1129).

This driver starts this build's `zene` the way a person starts it after an unclean exit - a
crash marker in its working directory, the project that was open, and a third-party plugin
module the project references - and proves the parts of the finding that no in-process test
can reach:

  1. main()'s startup path SHOWS the notice: `safestart.get_state` reports `offer.shown`,
     which the product sets only once the notice is really on screen (that is the assertion:
     remove the startup call and it stays false);
  2. the notice is non-modal: the instance answers `control.ping` and every command below
     while the notice is up, so the startup path never waits for a click;
  3. accepting (the default state, which is what the session is already in) keeps the
     third-party skip for the project load: `skip_enabled` true and the module file listed
     under `skipped`, with `project_path` the project just loaded;
  4. without a marker there is no notice and nothing is skipped - the notice is caused by the
     crash, not by startup;
  5. the session switch the notice's "Load Plug-ins Anyway" button calls is reachable in that
     same instance (`safestart.set_skip`), and reports back what it did;
  6. (cluster gui-1211) with NO project on the command line and `openlastproject` OFF, safe
     start still reopens the project the crash marker names - the marker's project is the
     project safe-start loads (include/SafeStart.h), not only the recent-projects preference;
     without a marker the same launch opens the default project.

With `--active-window-proof` the crash case runs on a platform that activates windows (the
`vnc` QPA plugin, port from ZENE_VNC_PORT) and additionally requires
`window.screenshot {"window": "active"}` to be the NOTICE and not the arranger - the notice
takes the keyboard when it is shown. The default run stays on the offscreen platform the rest
of the suite uses, where no window is ever activated (tests/src/gui/LibraryMenusTest.cpp:555),
so `active` falls back to the main window and only the product state is asserted there.

The buttons themselves are clicked by tests/src/gui/SafeStartPromptTest.cpp, in process: the
socket has no widget-click verb (and a bug fix may not add one), and this host has no display
for input injection. What this driver owns is that the REAL startup path puts the notice on
screen and does not block on it.

Why a private copy of the binary: PluginFactory resolves a plugin name over every search
path at once, and this build tree's own plugins/ directory holds a second copy of the same
module, so which file a name resolves to would not be deterministic. The copy's own plugin
directory is empty, which leaves the fixture module in the working directory as the only
copy - third-party by the product's own definition (include/SafeStart.h).

Usage: python3 tests/control-safe-start-prompt.py <zene binary> [<evidence dir>]
         [--active-window-proof]
Exit 0 only when every check held.
"""

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

import control_socket_harness as H

MODULE_NAME = "midiexport"
MODULE_FILE = "libmidiexport.so"
MARKER = "zene-safe-start.marker"

PROJECT = """<?xml version="1.0"?>
<!DOCTYPE multimedia-project>
<multimedia-project version="1.0" creator="LMMS" creatorversion="1.2.0" type="song">
  <head timesig_numerator="4" mastervol="100" timesig_denominator="4" bpm="140" masterpitch="0" />
  <song>
    <trackcontainer width="600" x="5" y="5" maximized="0" height="300" visible="1" type="song" minimized="0">
      <track muted="0" type="0" name="third party">
        <instrumenttrack pan="0" mixch="0" pitch="0" basenote="57" vol="100">
          <instrument name="{plugin}" />
          <fxchain numofeffects="0" enabled="0" />
        </instrumenttrack>
      </track>
    </trackcontainer>
  </song>
</multimedia-project>
"""


def write_text(path, text):
    with open(path, "w") as handle:
        handle.write(text)


def prepare(root, binary, plant_marker=True):
    """A private copy of the binary, a work dir holding the crash marker, the project and the
    third-party module. Returns (app, workspace, module, project)."""
    workspace = os.path.join(root, "workspace")
    plugins = os.path.join(workspace, "plugins")
    os.makedirs(plugins, exist_ok=True)
    app = os.path.join(root, "bin", "zene")
    os.makedirs(os.path.dirname(app), exist_ok=True)
    shutil.copy2(binary, app)
    source = os.path.join(os.path.dirname(os.path.abspath(binary)), "plugins", MODULE_FILE)
    if not os.path.exists(source):
        raise SystemExit("no plugin module to make third-party: %s" % source)
    module = os.path.join(plugins, MODULE_FILE)
    shutil.copy2(source, module)
    project = os.path.join(workspace, "crashed.mmp")
    write_text(project, PROJECT.format(plugin=MODULE_NAME))
    write_text(os.path.join(workspace, MARKER),
               "Zene Studio safe-start marker v1\npid=4242\ntime_unix=1\nsafe_start_runs=0\n"
               "project=%s\n" % project)
    if not plant_marker:
        os.unlink(os.path.join(workspace, MARKER))
    return app, workspace, module, project


def start_like_a_person(app, workspace, project, extra_env, argv_project=True):
    """The harness's own instance, started with the project on the command line - the way a
    person reopens the file an unclean exit left behind (H.start_instance fixes its argv, and
    `zene <project>` is the product's own way to open one at startup).

    `argv_project=False` starts it the way a person relaunches after a crash: no project on
    the command line at all, so what opens is whatever startup decides - which is exactly
    what cluster gui-1211 is about."""
    instance = H.Instance(app, workingdir=workspace, extra_env=extra_env)
    instance._stderr = open(instance.stderr_path, "wb")
    instance._stdout = open(instance.stdout_path, "wb")
    command = [app, "--config", instance.config_path, "--control-socket", instance.socket_path]
    if argv_project:
        command.append(project)
    instance.process = subprocess.Popen(command, stdout=instance._stdout, stderr=instance._stderr,
                                        env=instance.env(), cwd=instance.tmp)
    H.register_instance(instance)
    return instance


def drive(app, workspace, project, outdir, label, commands=None, extra_env=None,
          argv_project=True):
    """Start the instance with the project, read the notice back while it is up, capture the
    arranger and the active window, then quit. Returns (log, state, shots, extra)."""
    transcript = H.Transcript()
    os.makedirs(outdir, exist_ok=True)
    instance = start_like_a_person(app, workspace, project, extra_env or {},
                                   argv_project=argv_project)
    with instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        # The notice is up by now; a modal one would keep engine_ready false forever.
        H.wait_ready(instance, client, transcript)
        state = client.call(1, "safestart.get_state", {})
        if state.get("error"):
            raise SystemExit("%s: safestart.get_state refused: %r" % (label, state["error"]))
        main_shot = os.path.join(outdir, "arranger-%s.png" % label)
        active_shot = os.path.join(outdir, "safe-start-notice-%s.png" % label)
        main = client.call(2, "window.screenshot", {"path": main_shot, "window": "main"})
        active = client.call(3, "window.screenshot", {"path": active_shot, "window": "active"})
        extra = commands(client) if commands else {}
        try:
            client.call(9, "control.quit", {})
        except H.Blocked:
            pass
        instance.wait_for_exit(30)
        shots = {"main": (main_shot, main), "active": (active_shot, active)}
        return instance.read_log(), state.get("result") or {}, shots, extra


def digest(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def check(problems, name, held, detail=""):
    print("%-62s %s%s" % (name, "ok" if held else "FAILED", (" - " + detail) if detail else ""))
    if not held:
        problems.append(name)


def skipped_files(state):
    return [entry.get("file") for entry in state.get("skipped") or []]


def capture_the_interface(problems, shots, active_window_proof):
    """window.screenshot rendered the interface: the arranger, and whatever the window the
    platform reports as active is. Under the offscreen platform no window is ever activated
    (tests/src/gui/LibraryMenusTest.cpp:555 says so in the product's own tests), so `active`
    falls back to the main window there and the second image is the arranger again. On a
    platform with a screen the notice takes the keyboard when it is shown, so `active` IS the
    notice - the --active-window-proof run asserts exactly that."""
    main_path, main_reply = shots["main"]
    active_path, active_reply = shots["active"]
    have_both = os.path.exists(main_path) and os.path.exists(active_path)
    check(problems, "window.screenshot rendered the interface", have_both,
          "main=%r active=%r" % (main_reply, active_reply))
    if not have_both:
        return
    print("arranger png sha256 %s (%d bytes)" % (digest(main_path), os.path.getsize(main_path)))
    print("active   png sha256 %s (%d bytes)" % (digest(active_path), os.path.getsize(active_path)))
    if not active_window_proof:
        return
    main_width = (main_reply.get("result") or {}).get("width") or 0
    active_width = (active_reply.get("result") or {}).get("width") or 0
    check(problems, "the notice is the active window, not the arranger",
          digest(main_path) != digest(active_path) and 0 < active_width < main_width,
          "main width %d, active width %d" % (main_width, active_width))


def case_after_a_crash(problems, binary, root, outdir, extra_env=None, active_window_proof=False):
    """A crash marker, the project it named, and the offer the next launch must put on screen."""
    app, workspace, module, project = prepare(os.path.join(root, "crash"), binary)
    log, state, shots, _ = drive(app, workspace, project, os.path.join(outdir, "crash"), "crash",
                                 extra_env=extra_env)
    offer = state.get("offer") or {}
    check(problems, "the notice is on screen (offer.shown)", offer.get("shown") is True,
          repr(offer))
    check(problems, "the offer is made", offer.get("made") is True, repr(offer.get("made")))
    capture_the_interface(problems, shots, active_window_proof)
    check(problems, "the instance answers while the notice is up", bool(state),
          "safestart.get_state returned state")
    check(problems, "the session runs safe", state.get("safe_start") is True and
          state.get("skip_enabled") is True,
          "safe_start=%r skip_enabled=%r" % (state.get("safe_start"), state.get("skip_enabled")))
    check(problems, "the project's third-party instance was skipped", module in skipped_files(state),
          "skipped=%r" % (skipped_files(state),))
    check(problems, "the project was loaded from the crashed session's record",
          (state.get("project_path") or "").endswith("crashed.mmp"), repr(state.get("project_path")))
    check(problems, "the marker is still on disk for the next launch",
          (state.get("marker") or {}).get("exists") is True, repr(state.get("marker")))


def case_without_a_marker(problems, binary, root, outdir):
    """No crash: no notice, and the project's third-party instance loads."""
    app, workspace, module, project = prepare(os.path.join(root, "clean"), binary,
                                              plant_marker=False)
    log, state, shots, _ = drive(app, workspace, project, os.path.join(outdir, "clean"), "clean")
    offer = state.get("offer") or {}
    check(problems, "no crash means no notice", offer.get("shown") is False and
          offer.get("made") is False, repr(offer))
    check(problems, "an ordinary session does not run safe", state.get("safe_start") is False,
          repr(state.get("safe_start")))
    check(problems, "and its third-party instance loads", module not in skipped_files(state),
          "skipped=%r" % (skipped_files(state),))


def lift_the_skip(client):
    """The session switch the notice's second button calls, from the instance showing it."""
    off = client.call(4, "safestart.set_skip", {"enabled": False})
    on = client.call(5, "safestart.set_skip", {"enabled": True})
    return {"off": off, "on": on}


def case_safe_start_reopens_the_marker_project(problems, binary, root, outdir):
    """gui-1211: relaunched after a crash with NO project on the command line and
    openlastproject OFF, safe start reopens the project the marker names. The harness
    config writes no openlastproject at all, so the preference is off (the default
    project used to open instead - Luna's observation)."""
    app, workspace, module, project = prepare(os.path.join(root, "reopen"), binary)
    log, state, shots, _ = drive(app, workspace, project, os.path.join(outdir, "reopen"),
                                 "reopen", argv_project=False)
    check(problems, "the relaunch runs safe", state.get("safe_start") is True,
          "safe_start=%r" % state.get("safe_start"))
    check(problems, "safe start reopens the project the crash marker names",
          (state.get("project_path") or "").endswith("crashed.mmp"),
          repr(state.get("project_path")))
    check(problems, "and its third-party instance was skipped on that load",
          module in skipped_files(state), "skipped=%r" % (skipped_files(state),))


def case_no_marker_no_reopen(problems, binary, root, outdir):
    """The negative control for gui-1211: the same relaunch with no crash marker opens
    the default project, so the reopen above is caused by the marker, not by startup."""
    app, workspace, module, project = prepare(os.path.join(root, "no-reopen"), binary,
                                              plant_marker=False)
    log, state, shots, _ = drive(app, workspace, project, os.path.join(outdir, "no-reopen"),
                                 "no-reopen", argv_project=False)
    check(problems, "an ordinary relaunch does not run safe", state.get("safe_start") is False,
          repr(state.get("safe_start")))
    check(problems, "and does not open the marker-named project",
          not (state.get("project_path") or "").endswith("crashed.mmp"),
          repr(state.get("project_path")))


def case_the_switch_the_button_calls(problems, binary, root, outdir):
    """The button's answer is this switch: reachable, typed and reported in the same instance."""
    app, workspace, module, project = prepare(os.path.join(root, "switch"), binary)
    log, state, shots, extra = drive(app, workspace, project, os.path.join(outdir, "switch"),
                                     "switch", commands=lift_the_skip)
    off = (extra.get("off") or {}).get("result") or {}
    on = (extra.get("on") or {}).get("result") or {}
    check(problems, "the answer the notice's second button gives is reachable",
          off.get("skip_enabled") is False, repr(off))
    check(problems, "and it is the session switch, not the marker",
          off.get("marker_present") is True and off.get("safe_start") is True, repr(off))
    check(problems, "setting it back re-arms the skip", on.get("skip_enabled") is True, repr(on))


def main(argv):
    proof = "--active-window-proof" in argv
    argv = [item for item in argv if not item.startswith("--")]
    if len(argv) < 2:
        print(__doc__)
        return 2
    binary = os.path.abspath(argv[1])
    outdir = os.path.abspath(argv[2]) if len(argv) > 2 else tempfile.mkdtemp(prefix="safe-start-")
    root = os.path.join(outdir, "runs")
    os.makedirs(root, exist_ok=True)
    problems = []
    # The proof run needs a platform that ACTIVATES windows, because only then does
    # window.screenshot's "active" name anything but the main window. The harness forces the
    # offscreen platform and extra_env wins over it; the port is set so two runs can coexist.
    proof_env = ({"QT_QPA_PLATFORM": os.environ.get("ZENE_PROOF_PLATFORM", "vnc"),
                  "QT_VNC_PORT": os.environ.get("ZENE_VNC_PORT", "5977")} if proof else None)
    case_after_a_crash(problems, binary, root, outdir, extra_env=proof_env,
                       active_window_proof=proof)
    case_without_a_marker(problems, binary, root, outdir)
    case_the_switch_the_button_calls(problems, binary, root, outdir)
    case_safe_start_reopens_the_marker_project(problems, binary, root, outdir)
    case_no_marker_no_reopen(problems, binary, root, outdir)
    print()
    if problems:
        print("FAIL: %d check(s) did not hold: %s" % (len(problems), "; ".join(problems)))
        return 1
    print("PASS: after a crash the real startup path puts the safe-start notice on screen,")
    print("      never blocks on it, keeps the third-party skip for the project load, and shows")
    print("      nothing when there was no crash.%s" %
          (" The notice is the ACTIVE window (proof mode)." if proof else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
