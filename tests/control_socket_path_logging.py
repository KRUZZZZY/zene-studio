#!/usr/bin/env python3
"""The path decision must reach stderr even when Qt's logging is muting warnings.

`ControlServer` prints two lines about the path it was handed: the typed refusal
and the stale-socket notice. They are the launcher's ONLY evidence, because an
instance that refused to start has no socket to answer on
(docs/CONTROL-SOCKET-PATH-SAFETY.md §3). Both went through `qWarning`, so Qt's
CONFIGURATION decided whether a launcher ever saw them: `QT_LOGGING_RULES`,
a `qtlogging.ini`, a message handler, journald redirection - any of those drops
the line and the failure then reads as "the refusal said nothing" and "the stale
socket was not cleaned" even though the classifier decided correctly. That is the
shape a green-on-base pass reported for tests/control-socket-path-safety.py, and
`src/core/ControlServerSocket.cpp` now writes both lines straight to stderr with
`fprintf`, which Qt's logging rules cannot touch.

The cases here spawn the real binary with `QT_LOGGING_RULES=default.warning=false`
- the documented Qt switch that mutes `qWarning`, and the same one this tree used
to bound a noisy log (docs/050-features/Q050-481.3.md) - and assert the two lines
are still there. Without the fix they are missing; with it they are byte-identical
to the unmuted run, so the assertions do not depend on Qt's configuration at all.

Why a separate module instead of two more cases in
`control-socket-path-safety.py`: that file is at 489 of Gate 7's 500 code lines
(tests/file-length-baseline.tsv) and the ratchet has no headroom. The cases take
the test module as `support` - it owns `PathInstance`, the payload and the shared
assertions - so nothing here is a second copy of them.
"""

import socket


#: Qt's own switch for muting un-categorised warnings (qWarning). A launcher
#: that sets this must still be able to read the refusal.
QUIET_QT_LOGGING = {"QT_LOGGING_RULES": "default.warning=false"}


def quiet_refusal_case(support, binary):
    """A regular file at --control-socket: typed refusal with warnings muted."""
    name = "the typed refusal reaches stderr with Qt warnings muted"
    problems = support.Problems()
    instance = support.PathInstance(binary, extra_env=QUIET_QT_LOGGING)
    try:
        path = instance.socket_path
        with open(path, "wb") as handle:
            handle.write(support.PAYLOAD)
        before = support.digest(path)
        instance.spawn()
        code = support.exit_code(instance, support.REFUSAL_TIMEOUT, problems)
        if code is not None and code == 0:
            problems.add("the instance exited 0 with a project file at the socket path")
        if support.digest(path) != before:
            problems.add("the file at the socket path is not byte-identical any more")
        support.refused_error(instance.stderr_text(), problems, "refused", path)
    finally:
        instance.close()
    return support.outcome(name, problems)


def quiet_stale_notice_case(support, binary):
    """A stale socket: replacement still happens AND is still announced."""
    name = "the stale-socket notice reaches stderr with Qt warnings muted"
    problems = support.Problems()
    instance = support.PathInstance(binary, extra_env=QUIET_QT_LOGGING)
    try:
        path = instance.socket_path
        stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        stale.bind(path)
        stale.close()
        instance.spawn()
        try:
            client = support.connect(instance)
        except (support.Blocked, support.Timeout) as error:
            problems.add("the instance never listened on the stale socket path: %s" % error)
            return support.outcome(name, problems)
        reply = client.call(1, "control.ping", timeout=support.PING_TIMEOUT)
        client.close()
        if reply.get("ok") is not True or not (reply.get("result") or {}).get("pong"):
            problems.add("control.ping on the recovered socket answered %r" % reply)
        log = instance.read_log()
        if "unlinking the stale socket file" not in log or path not in log:
            problems.add("the app log does not say the stale socket %s was unlinked and does "
                         "not name it: %r" % (path, log[-400:]))
    finally:
        instance.close()
    return support.outcome(name, problems)
