#!/usr/bin/env python3
"""The socket PATH is destructive to bind, so binding must never eat what is there.

Reproduced on the release configuration (commit ba24a9578, 2026-09-12):

    $ printf 'IMPORTANT PROJECT DATA\\n' > /tmp/socktest/song.mmp      # 92 bytes
    $ QT_QPA_PLATFORM=offscreen ./build-rel/zene --control-socket /tmp/socktest/song.mmp
    $ ls -l /tmp/socktest/song.mmp
      -rw-rw-r-- 0 bytes  kind=socket      <-- the file's contents are GONE

`ControlServer::openBoundSocket()` called `unlink(address.sun_path)` before EVERY
`bind()`, so whatever the caller had at that path was destroyed and replaced by
the socket, silently, and the process reported nothing. `--control-socket
~/song.mmp` is the mistake the report found; reusing a path from a previous run is
the other. The data loss is the whole reason this surface exists to be readable.

The rule this test pins down (docs/CONTROL-SOCKET-PATH-SAFETY.md):
  * nothing at the path        -> bind normally;
  * a socket NOTHING is
    listening on               -> a stale socket from a crashed run: unlinking it
                                  is the only way to bind, so do it - and SAY SO;
  * a socket something IS
    listening on               -> refuse, typed `refused`: unlinking a LIVE
                                  socket orphans its listener, and a third-party
                                  socket (an ssh-agent's, docker.sock, an X11
                                  socket) is not ours to replace;
  * anything else (regular
    file, symlink, FIFO)       -> refuse, typed `refused`, naming the path: do not
                                  unlink, do not bind, do not start the server;
  * a directory                -> refuse, typed `invalid_args`: a directory can
                                  never be a socket path, and nothing is at risk of
                                  being deleted (see the doc for why the two kinds
                                  differ here).
It also pins the other half of "who owns the path": on exit, the server unlinks
only the inode IT bound -- if the path was replaced while it was listening, that
socket belongs to someone else and is left alone, audibly.

The refusal is read where an agent can read it: an instance that refused to start
has no socket to answer on, so the process writes the surface's OWN typed error to
stderr, byte-for-byte the wire shape
(`{"id":-1,"ok":false,"error":{"kind":...,"message":...}}`), and exits non-zero.

Cases: (1) a regular file survives byte-identical, the refusal names it and
nothing listens; (2) a stale socket is still cleaned up and the instance listens;
(3) a free path still binds, with no unlink line and no refusal; (4) a directory
is `invalid_args` and survives with its contents; (5) a symlink is `refused` and
BOTH the link and its target survive; (6) a LIVE foreign listener is `refused` and
its socket is not touched (same inode, still accepting); (7) a socket that replaced
ours while we listened survives our clean exit; (8) a request line over
`ControlServer::MaxRequestLineBytes` is refused, typed, and the connection is
retired (drained, then closed) instead of buffering without bound.

Usage:
  QT_QPA_PLATFORM=offscreen python3 control-socket-path-safety.py <lmms>
Exit code 0 only when every case passed.
"""

import hashlib
import json
import os
import socket
import stat
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

from control_socket_harness import (  # noqa: E402
    PING_TIMEOUT, QUIT_TIMEOUT, READY_TIMEOUT, Blocked, Instance, Problems,
    Timeout, Transcript, connect, finish, ok, start_instance, wait_ready,
)
from control_socket_flows import read_cap_refusal, read_pipelined_reply  # noqa: E402
from control_socket_path_logging import quiet_refusal_case, quiet_stale_notice_case  # noqa: E402

# A refusal is immediate (measured: exit 1 within a second); this bound is for the
# PRE-FIX binary, which does not refuse at all and keeps running: the control run
# pays this per refusal case, so it is seconds, not the 60 a healthy instance gets.
REFUSAL_TIMEOUT = 25.0

# The cap in include/ControlServer.h (ControlServer::MaxRequestLineBytes).
REQUEST_LINE_CAP = 1024 * 1024
# A reply far larger than the shrunk receive buffer must still arrive. Generous,
# because the server now waits (bounded, 2 s) for the buffer to drain before it
# finishes the line, and this case reads exactly one line.
LARGE_REPLY_TIMEOUT = 30.0
# Big enough that a destroyed file is unmistakable, small enough to print.
PAYLOAD = b"IMPORTANT PROJECT DATA\n" * 4
# The one line the test parses; the process writes the typed object after it.
REFUSAL_MARKER = "control socket: "


class PathInstance(Instance):
    """The harness Instance, with the socket path chosen by the case.

    The harness hard-codes <tmp>/zene.sock and every case here is ABOUT the path
    handed to --control-socket, so the name has to be settable.
    """

    def __init__(self, binary, socket_name="zene.sock", **kwargs):
        super().__init__(binary, **kwargs)
        self.socket_path = os.path.join(self.tmp, socket_name)


def digest(path):
    """sha256 of a file, or a marker saying why it could not be read at all.

    A socket cannot be read (`ENXIO`, "No such device or address"): that is the
    defect this test is for, so it has to come back as a FAILED CHECK with
    evidence, not as a traceback that hides the other cases.
    """
    try:
        with open(path, "rb") as handle:
            return hashlib.sha256(handle.read()).hexdigest()
    except OSError as error:
        return "<unreadable: %s>" % error


def typed_errors(text):
    """Every typed error the process wrote, decoded from the wire-shaped line.

    Key order is NOT assumed: `QJsonDocument::Compact` serialises an object with
    its keys sorted, so the line starts with `"error"`, not `"id"`.
    """
    found = []
    for line in text.splitlines():
        start = line.find("{")
        if start < 0:
            continue
        try:
            reply = json.loads(line[start:])
        except ValueError:
            continue
        if isinstance(reply, dict) and "ok" in reply and "error" in reply:
            found.append(reply)
    return found


def typed_error(text):
    """The first typed error in the log, or None."""
    found = typed_errors(text)
    return (found[0].get("error") or {}) if found else None


def refused_error(text, problems, expected_kind, path):
    """Assert the log carries a typed error of `expected_kind` naming `path`."""
    error = typed_error(text)
    if error is None:
        problems.add("no typed refusal on stderr (a line carrying the protocol's own "
                     '{"ok":false,"error":{...}} object); the process said: %r' % text[-600:])
        return None
    if error.get("kind") != expected_kind:
        problems.add("the refusal kind is %r, expected %r: %r"
                     % (error.get("kind"), expected_kind, error))
    if path not in (error.get("message") or ""):
        problems.add("the refusal does not name the offending path %s: %r" % (path, error))
    return error


def exit_code(instance, seconds, problems):
    """Bounded wait for the refusal's exit; None when it did not exit at all."""
    exited, code, elapsed = instance.wait_for_exit(seconds)
    if not exited:
        problems.add("the process was still running %.1fs later; a path refusal is immediate "
                     "(the deadlock here is what the test is for)" % elapsed)
        return None
    return code


def assert_no_listener(path, problems):
    """Nothing may accept a connection: the server must not have been started."""
    probe = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    probe.settimeout(2.0)
    try:
        probe.connect(path)
    except OSError as error:
        print("no server listening at %s (expected): %s" % (path, error))
    else:
        problems.add("something ACCEPTED a connection at %s: the server started on a path it "
                     "should have refused" % path)
    finally:
        probe.close()


def outcome(name, problems):
    """(name, ok, problems) for finish(); finish() wants the LIST, not the object."""
    if not problems.report(name):
        return name, False, problems.items
    ok(name)
    return name, True, problems.items


def case_regular_file(binary):
    """THE defect: a project file at --control-socket."""
    name = "a regular file at --control-socket is refused and left byte-identical"
    problems = Problems()
    instance = PathInstance(binary)
    try:
        path = instance.socket_path
        with open(path, "wb") as handle:
            handle.write(PAYLOAD)
        before, size_before = digest(path), os.path.getsize(path)
        instance.spawn()
        code = exit_code(instance, REFUSAL_TIMEOUT, problems)
        if code is not None and code == 0:
            problems.add("the instance exited 0 with a project file at the socket path; it must "
                         "fail (measured exit %s)" % code)
        info = os.lstat(path)
        if stat.S_ISSOCK(info.st_mode):
            problems.add("the file was replaced by a socket: THE DEFECT (0-byte socket)")
        if os.path.getsize(path) != size_before:
            problems.add("the file is now %d bytes, was %d" % (os.path.getsize(path), size_before))
        after = digest(path)
        if after != before:
            problems.add("the file is NOT byte-identical: sha256 %s -> %s" % (before, after))
        refused_error(instance.stderr_text(), problems, "refused", path)
        assert_no_listener(path, problems)
    finally:
        instance.close()
    return outcome(name, problems)


def case_stale_socket(binary):
    """A crashed run's socket file: unlinking it is correct - and must be audible."""
    name = "a stale socket is still cleaned up, is reported, and the instance listens"
    problems = Problems()
    instance = PathInstance(binary)
    try:
        path = instance.socket_path
        stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        stale.bind(path)   # creates the socket FILE...
        stale.close()      # ...and leaves it behind, exactly like a SIGKILLed run
        if not stat.S_ISSOCK(os.lstat(path).st_mode):
            problems.add("the fixture did not leave a socket file at %s" % path)
        instance.spawn()
        try:
            client = connect(instance)
        except (Blocked, Timeout) as error:
            problems.add("the instance never listened on the stale socket path: %s" % error)
            return outcome(name, problems)
        reply = client.call(1, "control.ping", timeout=PING_TIMEOUT)
        client.close()
        if reply.get("ok") is not True or not (reply.get("result") or {}).get("pong"):
            problems.add("control.ping on the recovered socket answered %r" % reply)
        log = instance.read_log()
        if "unlinking the stale socket file" not in log or path not in log:
            problems.add("the app log does not say the stale socket %s was unlinked and does not "
                         "name it: %r" % (path, log[-600:]))
        if typed_errors(log):
            problems.add("a stale socket was refused instead of replaced: %r" % typed_errors(log))
    finally:
        instance.close()
    return outcome(name, problems)


def case_free_path(binary):
    """The ordinary case must not regress: a free path binds, silently."""
    name = "a free path still binds normally (no refusal, no unlink line)"
    problems = Problems()
    instance = start_instance(binary)
    try:
        path = instance.socket_path
        if os.path.lexists(path):
            problems.add("the harness left something at the fresh socket path %s" % path)
        try:
            client = connect(instance)
        except (Blocked, Timeout) as error:
            problems.add("the instance never listened on a free path: %s" % error)
            return outcome(name, problems)
        reply = client.call(1, "control.ping", timeout=PING_TIMEOUT)
        client.close()
        if reply.get("ok") is not True or not (reply.get("result") or {}).get("pong"):
            problems.add("control.ping on a fresh path answered %r" % reply)
        log = instance.read_log()
        if "unlinking the stale socket file" in log:
            problems.add("the instance claims it unlinked a stale socket at a path that did not "
                         "exist: %r" % log[-600:])
        if typed_errors(log):
            problems.add("a free path was refused: %r" % typed_errors(log))
    finally:
        instance.close()
    return outcome(name, problems)


def case_directory(binary):
    """A directory can never be a socket path: invalid_args, and nothing is deleted."""
    name = "a directory at --control-socket is invalid_args, and survives with its contents"
    problems = Problems()
    instance = PathInstance(binary)
    try:
        path = instance.socket_path
        os.makedirs(path)
        keeper = os.path.join(path, "song.mmp")
        with open(keeper, "wb") as handle:
            handle.write(PAYLOAD)
        before = digest(keeper)
        instance.spawn()
        code = exit_code(instance, REFUSAL_TIMEOUT, problems)
        if code is not None and code == 0:
            problems.add("the instance exited 0 with a directory at the socket path")
        if not os.path.isdir(path):
            problems.add("the directory at the socket path was removed or replaced")
        if not os.path.isfile(keeper) or digest(keeper) != before:
            problems.add("a file inside the directory was damaged")
        refused_error(instance.stderr_text(), problems, "invalid_args", path)
    finally:
        instance.close()
    return outcome(name, problems)


def case_symlink(binary):
    """lstat, not stat: a symlink is refused, so unlink() can never delete the link."""
    name = "a symlink at --control-socket is refused, and link and target both survive"
    problems = Problems()
    instance = PathInstance(binary)
    try:
        path = instance.socket_path
        target = os.path.join(instance.tmp, "real-song.mmp")
        with open(target, "wb") as handle:
            handle.write(PAYLOAD)
        os.symlink(target, path)
        before = digest(target)
        instance.spawn()
        code = exit_code(instance, REFUSAL_TIMEOUT, problems)
        if code is not None and code == 0:
            problems.add("the instance exited 0 with a symlink at the socket path")
        if not os.path.islink(path):
            problems.add("the symlink at the socket path was removed or replaced")
        if not os.path.isfile(target) or digest(target) != before:
            problems.add("the symlink's target was damaged")
        refused_error(instance.stderr_text(), problems, "refused", path)
    finally:
        instance.close()
    return outcome(name, problems)


def prime_over_cap_probe(instance, client, problems):
    """Get this connection to where the over-cap write means something, or say why not.

    The 2 MiB write needs a server DRAINING the socket: the socket is serviced only while
    the event loop runs (CI's linux-arm64 start blocks it ~34s, and a sendall against a
    non-reading server fills the kernel buffer and blocks). wait_ready runs on THIS
    connection where replies are read in order, one per ping, so it leaves none in flight.
    """
    try:
        wait_ready(instance, client, Transcript(), seconds=READY_TIMEOUT)
    except (Blocked, Timeout) as error:
        problems.add("the instance never became ready, so the cap could not be exercised: %s" % error)
        return False
    try:
        client.sock.sendall(b"x" * (REQUEST_LINE_CAP * 2))
    except (Blocked, OSError) as error:
        problems.add("the server did not drain the over-cap request line: %s" % error)
        return False
    return True


def assert_retired_not_buffered(client, problems):
    """Retired, not buffered: after the cap a well-formed request gets no reply.

    Pre-cap the junk was spliced into the next line and answered, so this discriminates.
    """
    try:
        quiet = client.call(7, "control.ping", timeout=5.0)
    except Timeout as no_reply:
        print("no reply to a request sent after the over-cap line (expected): %s" % no_reply)
    else:
        problems.add("the connection is still serving requests after an over-cap line: it "
                     "answered %r, so the line was buffered rather than capped" % quiet)


def case_request_line_cap(binary):
    """One line, no newline, twice the cap: refused typed, then the connection is retired."""
    name = "an over-cap request line is refused typed and the connection is retired"
    problems = Problems()
    instance = start_instance(binary)
    try:
        client = connect(instance)
        if not prime_over_cap_probe(instance, client, problems):
            client.close()
            return outcome(name, problems)
        # A late reply to an EARLIER request can precede the refusal: read_cap_refusal.
        reply = read_cap_refusal(client, problems)
        if reply is None:
            client.close()
            return outcome(name, problems)
        error = reply.get("error") or {}
        if reply.get("ok") is not False or error.get("kind") != "invalid_args":
            problems.add("an over-cap request line answered %r, expected a typed invalid_args "
                         "refusal" % reply)
        if str(REQUEST_LINE_CAP) not in (error.get("message") or ""):
            problems.add("the refusal does not name the %d-byte cap: %r"
                         % (REQUEST_LINE_CAP, error))
        if reply.get("id") != -1:
            problems.add("the refusal carries id %r: an over-cap line must not be dispatched as "
                         "a request" % reply.get("id"))
        assert_retired_not_buffered(client, problems)
        client.close()
    finally:
        instance.close()
    return outcome(name, problems)


def case_live_socket(binary):
    """A LIVE listener at the path: refuse, and touch nothing (fuzz audit F1/F2)."""
    name = "a live listener at --control-socket is refused, and the listener survives"
    problems = Problems()
    instance = PathInstance(binary)
    try:
        path = instance.socket_path
        live = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        live.bind(path)
        live.listen(8)
        before = os.lstat(path).st_ino
        instance.spawn()
        code = exit_code(instance, REFUSAL_TIMEOUT, problems)
        if code is not None and code == 0:
            problems.add("the instance exited 0 with a FOREIGN live socket at the socket path")
        if not os.path.lexists(path):
            problems.add("the live socket at the path was UNLINKED")
        elif not stat.S_ISSOCK(os.lstat(path).st_mode):
            problems.add("the live socket was replaced by a different kind of file")
        elif os.lstat(path).st_ino != before:
            problems.add("the socket at the path is a different inode: the live socket was "
                         "replaced (inode %s -> %s)" % (before, os.lstat(path).st_ino))
        refused_error(instance.stderr_text(), problems, "refused", path)
        live.settimeout(5.0)
        try:
            accepted, _ = live.accept()
        except OSError as error:
            problems.add("the foreign listener can no longer accept connections: %s" % error)
        else:
            accepted.close()
        live.close()
    finally:
        instance.close()
    return outcome(name, problems)


def case_exit_ownership(binary, extra_env=None):
    """close() must not unlink a path it no longer owns (fuzz audit F1, the deletion half)."""
    name = "a socket that replaced ours survives our clean exit" + (" with Qt warnings muted" if extra_env else "")
    problems = Problems()
    instance = start_instance(binary, extra_env=extra_env)
    try:
        path = instance.socket_path
        transcript = Transcript()
        try:
            client = connect(instance)
            wait_ready(instance, client, transcript, seconds=READY_TIMEOUT)
        except (Blocked, Timeout) as error:
            problems.add("the instance never became ready: %s" % error)
            transcript.dump()
            return outcome(name, problems)
        # F1's mechanism, in the open: while this instance is listening, somebody
        # else unlinks its socket file and binds their own at the same path.
        os.unlink(path)
        replacement = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        replacement.bind(path)
        replacement.listen(8)
        replaced_inode = os.lstat(path).st_ino
        reply = client.call(90, "control.quit", timeout=QUIT_TIMEOUT)
        client.close()
        exited, _, elapsed = instance.wait_for_exit(QUIT_TIMEOUT)
        if not exited:
            problems.add("control.quit (answered %r) did not end the instance within %.0fs"
                         % (reply, QUIT_TIMEOUT))
        if not os.path.lexists(path):
            problems.add("the instance's exit UNLINKED the replacement socket at the path: a live "
                         "listener there is now unreachable with isListening() still true (F1)")
        elif os.lstat(path).st_ino != replaced_inode:
            problems.add("the replacement socket was replaced during the exit")
        log = instance.read_log()
        if "not unlinking" not in log or path not in log:
            problems.add("the exit neither unlinked nor said it was leaving the replacement alone: "
                         "%r" % log[-600:])
        replacement.close()
    finally:
        instance.close()
    return outcome(name, problems)


def case_large_reply_to_a_slow_peer(binary):
    """A reply larger than the connection can take at once arrives WHOLE, not retired.

    THE Darwin defect this case exists for. The listener is non-blocking, so a reply
    bigger than the free space in the connection's send buffer takes part of the line
    and then EAGAIN; writeAll() called that a failed write and dropClient() retired
    the connection, so the peer read EOF in the middle of a reply it had every right
    to expect. On both macOS jobs of the v0.2.1-alpha tag run that is the whole of two
    failures, each one caught with its transcript exactly one line short of the
    answer:

        -> {"id":3,"cmd":"control.commands_list","args":{},"proto":1}     <- EOF

    control.commands_list is the reply that reaches it: every command with its
    schemas, MEASURED at 47578 bytes on this tree. Linux's AF_UNIX send buffer is
    212992 bytes (net.core.wmem_default), so one such reply fits with room to spare
    and the same write never EAGAINs - which is why this suite was green here. macOS
    keeps a far smaller AF_UNIX send buffer, so the SAME reply takes the EAGAIN path
    there. Pipelining enough requests that the total exceeds the Linux bound
    reproduces the Darwin path on any platform without tuning a socket buffer, and
    that is what makes this case the local half of the proof.
    """
    name = "a reply larger than the connection can take at once arrives whole"
    problems = Problems()
    instance = start_instance(binary)
    try:
        client = connect(instance)
        wait_ready(instance, client, Transcript(), seconds=READY_TIMEOUT)

        # 8 x 47578 bytes is ~380 KiB, well past the 208 KiB Linux send buffer, so
        # the server's writes MUST run out of room part way through. Pipelined, and
        # not read for a moment, so the bytes stay queued.
        pipelined = 8
        base_id = 900
        client.sock.sendall(b"".join(
            (json.dumps({"id": base_id + i, "cmd": "control.commands_list", "args": {},
                         "proto": 1}, separators=(",", ":")) + "\n").encode("utf-8")
            for i in range(pipelined)))
        time.sleep(0.5)  # let the server's writes fill the connection unread

        received = 0
        got = 0
        try:
            for i in range(pipelined):
                expected = base_id + i
                reply, length = read_pipelined_reply(client, expected, LARGE_REPLY_TIMEOUT)
                received += length
                got += 1
                if reply.get("id") != expected or reply.get("ok") is not True:
                    problems.add("reply %d was %r, expected the ok reply for id %d"
                                 % (i, reply, expected))
                    break
        except (Blocked, Timeout) as failure:
            problems.add("reply %d of %d never arrived (%d bytes in): %s (the connection "
                         "was retired instead of being waited for)"
                         % (got + 1, pipelined, received, failure))
            return outcome(name, problems)

        if received <= 262144:
            # Self-guard: under the Linux send buffer the defect cannot be reached
            # here at all, so a green from that run would mean nothing and must be
            # reported as such rather than counted as proof.
            problems.add("this case proves nothing here: only %d bytes were needed, "
                         "under the ~208 KiB send buffer the EAGAIN path needs"
                         % received)
            return outcome(name, problems)
        return outcome(name, problems)
    finally:
        instance.close()


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    binary = os.path.abspath(sys.argv[1])
    if not os.path.exists(binary):
        print("FAIL: no such file: %s" % binary)
        return 1
    return finish([
        case_regular_file(binary),
        case_stale_socket(binary),
        case_free_path(binary),
        case_directory(binary),
        case_symlink(binary),
        case_live_socket(binary),
        case_exit_ownership(binary),
        case_exit_ownership(binary, extra_env={"QT_LOGGING_RULES": "default.warning=false"}),
        case_request_line_cap(binary),
        case_large_reply_to_a_slow_peer(binary),
        quiet_refusal_case(sys.modules[__name__], binary),
        quiet_stale_notice_case(sys.modules[__name__], binary),
    ])


if __name__ == "__main__":
    sys.exit(main())
