#!/usr/bin/env python3
"""An EMPTY --control-socket path is refused, not silently skipped.

THE DEFECT (finding new-p20-65, BUG 9). `--control-socket ''` was accepted: the
option set `controlSocket` to the empty string, marked the whole process
agent-driven (`lmms::setAgentInstance(true)`), and then the later
`if( !controlSocket.isEmpty() )` guard skipped `ControlServer` creation - so the
process ran in agent mode with no socket to drive it, and said nothing about it
(src/core/main.cpp:1481 before the fix). An empty path is the option's MISSING
value, not "no socket requested", which is why the sibling below
(`--control-socket` with no argument at all) was already refused.

WHAT THIS PINS, in four cases:

  1. `--control-socket ''` is refused during argument parsing: exit 1, the
     option's refusal on stderr, and NOTHING started - no crash reporter
     session marker, no "control socket listening on" line, no socket file
     anywhere in the instance's own world;
  2. the sibling `--control-socket` (option present, no argument) still exits 1
     having started nothing: an empty value must not answer differently from a
     missing one. Its MESSAGE is not asserted because that refusal goes through
     `usageError()`/`qCritical`, which this Qt build routes away from stderr
     (pre-existing and product-wide - `zene --bogus-option` is silent here too);
     the empty path's own refusal is printed directly to stderr, which is what
     makes case 1's message check meaningful;
  3. method control: the SAME binary, launched the same way, with a real path
     still binds, prints the listening line and has written its session marker -
     so case 1's silence is the empty path's doing, not a broken launcher, and
     the marker check there is not vacuous;
  4. the option repeated - a real path first, an empty one second - is refused
     the same way: every occurrence is a path, and the second one is not
     "reconfigure to no socket".

Bounded everywhere: a hang is a failure, never a wait. Case 1's bound is for the
PRE-FIX binary, which does not refuse at all and keeps running; "still running
at the bound" is the failure this test reports, with the defect named.

Usage: control-socket-empty-path.py <zene-binary>
Exit 0 only when every case passed.
"""

import os
import stat
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from control_instance_diagnosis import register_instance  # noqa: E402
from control_socket_harness import (  # noqa: E402
    Instance, Problems, SOCKET_TIMEOUT, Timeout, dump, finish, ok,
)

# A refusal is immediate (measured: exit 1 well inside a second). This bound is for
# the PRE-FIX binary, which does not refuse at all and keeps running, so it is
# seconds rather than the 120 a healthy instance gets to become ready.
REFUSAL_TIMEOUT = 25.0
# The crash reporter's session marker, written by crashreporter::beginSession() in
# main() (src/core/main.cpp:1415) and removed by endSession() on a clean exit. A
# refusal during argument parsing happens before it, so its absence is the witness
# that the process did not start a session at all.
SESSION_MARKER = "zene-session-open.marker"
LISTENING_LINE = "control socket listening on"
REFUSAL_TEXT = "No control socket path specified"
EXIT_FAILURE = 1


class SocketValueInstance(Instance):
    """The harness instance with the --control-socket VALUE(S) under test.

    `spawn()` is the harness's one method that hard-codes the option, and the
    values that option carries are what this test is about. Everything else - the
    config, the environment, the working directory - stays the harness's recipe,
    so the two binaries compared here are launched identically.
    """

    def __init__(self, binary, values, **kwargs):
        super().__init__(binary, **kwargs)
        # One entry per occurrence of the option; None means "present with no
        # argument at all".
        self.values = list(values)

    def spawn(self):
        command = [self.binary, "--config", self.config_path]
        for value in self.values:
            command.append("--control-socket")
            if value is not None:
                command.append(value)
        self._stderr = open(self.stderr_path, "wb")
        self._stdout = open(self.stdout_path, "wb")
        self.process = subprocess.Popen(command, stdout=self._stdout, stderr=self._stderr,
                                        env=self.env(), cwd=self.tmp)
        register_instance(self)
        return self.process


def socket_files(root):
    """Every filesystem socket under `root`: a server bound inside its own world."""
    found = []
    for directory, _, names in os.walk(root):
        for name in names:
            path = os.path.join(directory, name)
            try:
                if stat.S_ISSOCK(os.lstat(path).st_mode):
                    found.append(path)
            except OSError:
                continue
    return found


def check_refused(problems, instance, label, expect_message):
    """The instance must have refused: exit 1, nothing started, and (case 1) say why."""
    exited, code, elapsed = instance.wait_for_exit(REFUSAL_TIMEOUT)
    if not exited:
        problems.add(
            "%s: the instance was STILL RUNNING after %.1fs. It accepted the empty path, "
            "skipped the control server and carried on in agent mode with no socket: this "
            "is the defect. stderr so far: %r" % (label, elapsed, instance.stderr_text()[-400:]))
        instance.kill()
    else:
        problems.require(code == EXIT_FAILURE,
                         "%s: exit code %r, not the refusal's %d" % (label, code, EXIT_FAILURE))
    log = instance.read_log()
    if expect_message:
        problems.require(REFUSAL_TEXT in log,
                         "%s: stderr does not carry the refusal %r; it says: %r"
                         % (label, REFUSAL_TEXT, log[-600:]))
    problems.require(LISTENING_LINE not in log,
                     "%s: the process claims a listening control socket: %r" % (label, log[-600:]))
    problems.require(not os.path.exists(os.path.join(instance.workspace, SESSION_MARKER)),
                     "%s: the session marker %s exists, so a session started instead of the "
                     "argument parsing refusing the path" % (label, SESSION_MARKER))
    bound = socket_files(instance.tmp)
    problems.require(not bound,
                     "%s: the process bound a socket file anyway: %r" % (label, bound[:4]))


def report_case(name, problems):
    """(name, ok, problems) for finish(); finish() wants the LIST, not the object."""
    if not problems.report(name):
        return name, False, problems.items
    ok(name)
    return name, True, problems.items


def case_empty_path_is_refused(binary):
    """THE defect: an empty path set agent mode and then skipped the server."""
    name = "--control-socket '' is refused, and no session starts"
    problems = Problems()
    instance = SocketValueInstance(binary, [""])
    try:
        instance.spawn()
        check_refused(problems, instance, "empty path", expect_message=True)
        if problems:
            dump("empty-path instance stderr", instance.stderr_text()[-2000:])
    finally:
        instance.close()
    return report_case(name, problems)


def case_missing_value_is_refused(binary):
    """The sibling: the option with no argument at all still refuses and starts nothing."""
    name = "--control-socket with no argument still refuses and starts nothing"
    problems = Problems()
    instance = SocketValueInstance(binary, [None])
    try:
        instance.spawn()
        check_refused(problems, instance, "missing value", expect_message=False)
        if problems:
            dump("missing-value instance stderr", instance.stderr_text()[-2000:])
    finally:
        instance.close()
    return report_case(name, problems)


def check_listening(problems, instance):
    """The same binary with a real path binds, says so, and has a session marker."""
    try:
        instance.wait_for_socket(SOCKET_TIMEOUT)
    except Timeout as error:
        problems.add("the same binary never listened on a real path: %s" % error)
        return
    log = instance.read_log()
    problems.require(LISTENING_LINE in log,
                     "the listening line is missing from the log: %r" % log[-600:])
    problems.require(os.path.exists(os.path.join(instance.workspace, SESSION_MARKER)),
                     "the session marker is missing, so the case-1 marker check would be "
                     "vacuous: %r" % sorted(os.listdir(instance.workspace))[:8])
    try:
        bound = stat.S_ISSOCK(os.lstat(instance.socket_path).st_mode)
    except OSError as error:
        bound = False
        problems.add("the socket path cannot be stat'ed: %s" % error)
    problems.require(bound, "the socket path %s is not a socket" % instance.socket_path)


def case_a_real_path_still_listens(binary):
    """Method control: a non-empty path is unchanged, so case 1 is not a broken launcher."""
    name = "a real path still listens (method control for the cases above)"
    problems = Problems()
    instance = SocketValueInstance(binary, [""])
    try:
        # The harness owns the short path an AF_UNIX socket needs, and that path only
        # exists after construction: this case's value is the harness's own socket path.
        instance.values = [instance.socket_path]
        instance.spawn()
        check_listening(problems, instance)
        if problems:
            dump("real-path instance log", instance.read_log()[-2000:])
    finally:
        instance.close()
    return report_case(name, problems)


def case_repeated_option_is_refused(binary):
    """The option twice: a real path, then an empty one - the second is refused too."""
    name = "a repeated --control-socket with an empty second value is refused"
    problems = Problems()
    instance = SocketValueInstance(binary, [""])
    try:
        # The first occurrence names a path that does not exist yet; the second is the
        # empty one under test. A refusal happens during parsing, before any bind.
        instance.values = [os.path.join(instance.tmp, "first.sock"), ""]
        instance.spawn()
        check_refused(problems, instance, "repeated option", expect_message=True)
        if problems:
            dump("repeated-option instance stderr", instance.stderr_text()[-2000:])
    finally:
        instance.close()
    return report_case(name, problems)


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    binary = os.path.abspath(sys.argv[1])
    if not os.path.exists(binary):
        print("FAIL: no such file: %s" % binary)
        return 1
    return finish([
        case_empty_path_is_refused(binary),
        case_missing_value_is_refused(binary),
        case_a_real_path_still_listens(binary),
        case_repeated_option_is_refused(binary),
    ])


if __name__ == "__main__":
    sys.exit(main())
