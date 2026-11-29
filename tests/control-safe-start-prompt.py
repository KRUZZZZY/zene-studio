#!/usr/bin/env python3
"""The safe-start prompt at the REAL startup, after a crash (cluster gui-1129).

This driver starts this build's `zene` the way a person starts it after an unclean exit - a
crash marker in its working directory, the project that was open, and a third-party plugin
module the project references - and proves the parts of the finding that no in-process test
can reach:

  1. main()'s startup path OFFERS the safe start: the prompt is built, shown and answered
     (`Safe-start prompt: shown ... and answered accept` on stderr, and the box saved as a
     PNG by the product itself), and the instance becomes usable - so it is not a hang;
  2. accepting it keeps the third-party plugin instance DISABLED for the project load that
     follows: `safestart.get_state` reports `skip_enabled` and lists the module file under
     `skipped`, and `project_path` is the project that was just loaded;
  3. declining it stops the skip for the same load: `skip_enabled` false, nothing skipped;
  4. an unattended run (no answer variable: --control-socket + Qt's offscreen platform) is
     still offered nothing modal - no prompt line, no PNG - and keeps skipping (task #625).

The prompt is driven by the product's own test seam (src/gui/SafeStartPrompt.cpp,
`ZENE_SAFE_START_ANSWER` / `ZENE_SAFE_START_CAPTURE`, compiled only under LMMS_TESTING):
it builds the real box, shows it, clicks the real button and answers with the widget's own
result. Without the fix the seam does not exist, no prompt is made, and this driver fails -
it never calls the helper itself.

Why a private copy of the binary: PluginFactory resolves a plugin name over every search
path at once, and this build tree's own plugins/ directory holds a second copy of the same
module, so which file a name resolves to would not be deterministic. The copy's own plugin
directory is empty, which leaves the fixture module in the working directory as the only
copy - third-party by the product's own definition (include/SafeStart.h).

Usage: python3 tests/control-safe-start-prompt.py <zene binary> [<evidence dir>]
Exit 0 only when every check held.
"""

import hashlib
import os
import shutil
import subprocess
import sys
import tempfile

import control_socket_harness as H

PROMPT_LINE = "Safe-start prompt: shown"
MODULE_NAME = "midiexport"
MODULE_FILE = "libmidiexport.so"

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


def prepare(root, binary):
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
    write_text(os.path.join(workspace, "zene-safe-start.marker"),
               "Zene Studio safe-start marker v1\npid=4242\ntime_unix=1\nsafe_start_runs=0\n"
               "project=%s\n" % project)
    return app, workspace, module, project


def start_like_a_person(app, workspace, project, extra_env):
    """The harness's own instance, started with the project on the command line - the way a
    person reopens the file an unclean exit left behind (H.start_instance fixes its argv, and
    `zene <project>` is the product's own way to open one at startup)."""
    instance = H.Instance(app, workingdir=workspace, extra_env=extra_env)
    instance._stderr = open(instance.stderr_path, "wb")
    instance._stdout = open(instance.stdout_path, "wb")
    command = [app, "--config", instance.config_path, "--control-socket", instance.socket_path,
               project]
    instance.process = subprocess.Popen(command, stdout=instance._stdout, stderr=instance._stderr,
                                        env=instance.env(), cwd=instance.tmp)
    H.register_instance(instance)
    return instance


def drive(app, workspace, project, extra_env, outdir, label):
    """Start the instance with the project, wait until it is usable, read the safe-start state."""
    transcript = H.Transcript()
    os.makedirs(outdir, exist_ok=True)
    instance = start_like_a_person(app, workspace, project, extra_env)
    with instance:
        H.wait_for_socket(instance)
        client = H.connect(instance)
        H.wait_ready(instance, client, transcript)
        state = client.call(1, "safestart.get_state", {})
        if state.get("error"):
            raise SystemExit("%s: safestart.get_state refused: %r" % (label, state["error"]))
        client.call(2, "window.screenshot",
                    {"path": os.path.join(outdir, "arranger-%s.png" % label)})
        try:
            client.call(3, "control.quit", {})
        except H.Blocked:
            pass
        instance.wait_for_exit(30)
        return instance.read_log(), state.get("result") or {}


def digest(path):
    with open(path, "rb") as handle:
        return hashlib.sha256(handle.read()).hexdigest()


def check(problems, name, held, detail=""):
    print("%-62s %s%s" % (name, "ok" if held else "FAILED", (" - " + detail) if detail else ""))
    if not held:
        problems.append(name)


def skipped_files(state):
    return [entry.get("file") for entry in state.get("skipped") or []]


def case_accepted(problems, binary, root, outdir):
    app, workspace, module, project = prepare(os.path.join(root, "accept"), binary)
    capture = os.path.join(outdir, "safe-start-prompt-accepted.png")
    log, state = drive(app, workspace, project,
                       {"ZENE_SAFE_START_ANSWER": "accept", "ZENE_SAFE_START_CAPTURE": capture},
                       os.path.join(outdir, "accept"), "accept")
    check(problems, "the startup prompt is shown and accepted", PROMPT_LINE in log and
          "answered accept" in log, log.strip().splitlines()[-1] if log.strip() else "no log")
    size = os.path.getsize(capture) if os.path.exists(capture) else 0
    check(problems, "the prompt is captured as the product draws it", size > 1000, "%d bytes" % size)
    if os.path.exists(capture):
        print("prompt png sha256 %s" % digest(capture))
    check(problems, "the session runs safe", state.get("safe_start") is True, repr(state.get("safe_start")))
    check(problems, "acceptance keeps the third-party skip for the project load",
          state.get("skip_enabled") is True, repr(state.get("skip_enabled")))
    check(problems, "the project's third-party instance was skipped", module in skipped_files(state),
          "skipped=%r" % (skipped_files(state),))
    check(problems, "the project was loaded after the prompt",
          (state.get("project_path") or "").endswith("crashed.mmp"), repr(state.get("project_path")))
    check(problems, "the offer is reported on the control surface",
          (state.get("offer") or {}).get("made") is True, repr(state.get("offer")))


def case_declined(problems, binary, root, outdir):
    app, workspace, module, project = prepare(os.path.join(root, "decline"), binary)
    log, state = drive(app, workspace, project, {"ZENE_SAFE_START_ANSWER": "decline"},
                       os.path.join(outdir, "decline"), "decline")
    check(problems, "declining is answered through the real button",
          PROMPT_LINE in log and "answered decline" in log, "")
    check(problems, "declining stops the skip for this session's load",
          state.get("skip_enabled") is False, repr(state.get("skip_enabled")))
    check(problems, "declining skips no third-party instance", module not in skipped_files(state),
          "skipped=%r" % (skipped_files(state),))
    check(problems, "the project still loaded", (state.get("project_path") or "").endswith("crashed.mmp"),
          repr(state.get("project_path")))


def case_unattended(problems, binary, root, outdir):
    app, workspace, module, project = prepare(os.path.join(root, "unattended"), binary)
    log, state = drive(app, workspace, project, {}, os.path.join(outdir, "unattended"), "unattended")
    check(problems, "an unattended run is offered nothing modal", PROMPT_LINE not in log, "")
    check(problems, "and it still runs safe", state.get("safe_start") is True and
          state.get("skip_enabled") is True, repr(state.get("safe_start")))
    check(problems, "so its third-party instance is skipped", module in skipped_files(state),
          "skipped=%r" % (skipped_files(state),))


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    binary = os.path.abspath(argv[1])
    outdir = os.path.abspath(argv[2]) if len(argv) > 2 else tempfile.mkdtemp(prefix="safe-start-")
    root = os.path.join(outdir, "runs")
    os.makedirs(root, exist_ok=True)
    problems = []
    case_accepted(problems, binary, root, outdir)
    case_declined(problems, binary, root, outdir)
    case_unattended(problems, binary, root, outdir)
    print()
    if problems:
        print("FAIL: %d check(s) did not hold: %s" % (len(problems), "; ".join(problems)))
        return 1
    print("PASS: the safe-start prompt is offered at startup, its answer reaches the project load,")
    print("      and an unattended run is still offered nothing modal.")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
