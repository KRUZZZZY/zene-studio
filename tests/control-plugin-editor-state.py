#!/usr/bin/env python3
"""Q050-522: where plug-in editors can open, as the control surface reports it - with NO display at all.

Drives the real binary; nothing here can open a window (offscreen, or no display variable). The display half -
editors parented to a foreign window, in the application and in serve mode - is control-plugin-editor-parent.py.

 1. headless-app          The offscreen application: control.ping says editors:false with the reason;
                          plugin.editor_get_state answers (editors_available false, no editors, the reason);
                          plugin.editor_open with a 'parent' is refused 'requires' (no display) before anything
                          reads the parent.
 2. serve-editors-offscreen  `--engine --editors` on QT_QPA_PLATFORM=offscreen starts core-only - it says why on
                          stderr - and control.ping reports interface "none", editors false, and that reason.
 3. serve-editors-no-display `--engine --editors` with no QT_QPA_PLATFORM and no DISPLAY / WAYLAND_DISPLAY: core-only,
                          "DISPLAY is not set". (A GUI application could not even be constructed here; a ready
                          engine proves none was.)
 4. plain-engine          plain `--engine`: editors false and the reason names --editors; the serve line is the one
                          it always printed, and no editors line is printed at all.
 5. editors-needs-engine  `--editors` without `--engine` exits 1 and says why, before any application exists.

Usage: control-plugin-editor-state.py <zene-binary>
"""

import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import control_socket_harness as H  # noqa: E402

EXIT_BOUND = 30.0


class Instance(H.Instance):
    def __init__(self, binary, extra_args=(), platform="offscreen", strip_display=False):
        super().__init__(binary)
        self.extra_args = list(extra_args)
        self.platform = platform
        self.strip_display = strip_display

    def env(self):
        env = super().env()
        if self.platform is None:
            env.pop("QT_QPA_PLATFORM", None)
        else:
            env["QT_QPA_PLATFORM"] = self.platform
        if self.strip_display:
            for name in ("DISPLAY", "WAYLAND_DISPLAY"):
                env.pop(name, None)
        return env

    def argv(self):
        return [self.binary, "--config", self.config_path, "--control-socket", self.socket_path] + self.extra_args


def started(binary, **options):
    instance = Instance(binary, **options)
    instance.spawn()
    client = H.connect(instance)
    ping = H.wait_ready(instance, client, H.Transcript()).get("result") or {}
    return instance, client, ping


def call(client, command, args=None, request=[100]):
    request[0] += 1
    return client.call(request[0], command, args or {})


def quit_cleanly(instance, client, problems, label):
    call(client, "control.quit")
    exited, code, _ = instance.wait_for_exit(EXIT_BOUND)
    if not exited or code != 0:
        problems.append("%s: control.quit did not end the process cleanly (exited=%r code=%r)" % (label, exited, code))
    client.close()


def failed_conditions(label, conditions, evidence):
    """The problems of one check made of named conditions: none when every condition holds."""
    failed = [name for name, value in conditions.items() if not value]
    return ["%s (%s): %r" % (label, ", ".join(failed), evidence)] if failed else []


def check_headless_app(binary):
    problems = []
    instance, client, ping = started(binary)
    with instance:
        problems += failed_conditions("ping", {"editors false": ping.get("editors") is False,
                                               "reason": "no display" in str(ping.get("editors_reason")),
                                               "interface qt": ping.get("interface") == "qt"}, ping)
        state = call(client, "plugin.editor_get_state")
        result = state.get("result") or {}
        problems += failed_conditions("plugin.editor_get_state", {
            "ok": state.get("ok"), "unavailable": result.get("editors_available") is False,
            "none open": result.get("editors") == [], "offscreen": result.get("window_system") == "offscreen",
            "reason": bool(result.get("reason"))}, state)
        opened = call(client, "plugin.editor_open", {"target": "trk-0", "plugin": "inst", "parent": "x11:0x10"})
        problems += failed_conditions("editor_open with a parent, headless",
                                      {"requires": (opened.get("error") or {}).get("kind") == "requires"}, opened)
        quit_cleanly(instance, client, problems, "headless app")
    return problems


def serve_without_editors(binary, reason_part, **options):
    problems = []
    instance, client, ping = started(binary, extra_args=["--engine", "--editors"], **options)
    with instance:
        reason = str(ping.get("editors_reason"))
        problems += failed_conditions("ping", {
            "interface none": ping.get("interface") == "none", "editors false": ping.get("editors") is False,
            "says --editors": "zene --engine --editors started without editors" in reason,
            "says why": reason_part in reason}, ping)
        stderr = instance.stderr_text()
        problems += failed_conditions("stderr", {"editors off line": "plug-in editors: off - " in stderr,
                                                 "why": reason_part in stderr}, stderr[-600:])
        state = call(client, "plugin.editor_get_state").get("result") or {}
        problems += failed_conditions("plugin.editor_get_state", {
            "window system none": state.get("window_system") == "none",
            "unavailable": state.get("editors_available") is False}, state)
        opened = call(client, "plugin.editor_open", {"target": "trk-0", "plugin": "inst"})
        problems += failed_conditions("editor_open in core-only serve mode",
                                      {"requires": (opened.get("error") or {}).get("kind") == "requires"}, opened)
        quit_cleanly(instance, client, problems, "serve")
    return problems


def check_serve_editors_offscreen(binary):
    return serve_without_editors(binary, "QT_QPA_PLATFORM=offscreen")


def check_serve_editors_no_display(binary):
    return serve_without_editors(binary, "DISPLAY is not set", platform=None, strip_display=True)


def check_plain_engine(binary):
    problems = []
    instance, client, ping = started(binary, extra_args=["--engine"])
    with instance:
        if ping.get("editors") is not False or "--editors" not in str(ping.get("editors_reason")):
            problems.append("ping: %r" % ping)
        if "plug-in editors:" in instance.stderr_text():
            problems.append("plain --engine printed an editors line: %r" % instance.stderr_text()[-400:])
        if "with no interface" not in instance.stderr_text():
            problems.append("the serve line is missing from stderr")
        quit_cleanly(instance, client, problems, "plain engine")
    return problems


def check_editors_needs_engine(binary):
    problems = []
    env = H.with_vendor_library_path(binary, dict(os.environ))
    env["QT_QPA_PLATFORM"] = "offscreen"
    with H.Instance(binary) as scratch:  # a throwaway HOME and config
        env.update({"HOME": scratch.tmp, "XDG_CONFIG_HOME": scratch.tmp, "XDG_DATA_HOME": scratch.tmp})
        run = subprocess.run([binary, "--config", scratch.config_path, "--editors"], env=env, cwd=scratch.tmp,
                             capture_output=True, timeout=EXIT_BOUND, check=False)
    if run.returncode != 1 or b"--editors is only valid with --engine" not in run.stderr:
        problems.append("`--editors` alone: exit %r, stderr %r" % (run.returncode, run.stderr[-300:]))
    return problems


CHECKS = (
    ("headless-app", check_headless_app),
    ("serve-editors-offscreen", check_serve_editors_offscreen),
    ("serve-editors-no-display", check_serve_editors_no_display),
    ("plain-engine", check_plain_engine),
    ("editors-needs-engine", check_editors_needs_engine),
)


def run_check(name, check, binary):
    try:
        problems = check(binary)
    except (H.Timeout, AssertionError, OSError, subprocess.TimeoutExpired) as error:
        problems = ["%s: %s" % (type(error).__name__, error)]
    print("%s: %s" % (name, "ok" if not problems else "FAILED"))
    return name, not problems, problems


def main(argv):
    if len(argv) != 2 or not os.path.exists(argv[1]):
        print("usage: control-plugin-editor-state.py <zene-binary>", file=sys.stderr)
        return 2
    binary = os.path.abspath(argv[1])
    return H.finish([run_check(name, check, binary) for name, check in CHECKS])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
