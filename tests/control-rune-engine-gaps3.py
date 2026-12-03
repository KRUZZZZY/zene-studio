#!/usr/bin/env python3
"""Engine gaps the Rune wave-4 lanes found, each proved through the socket (third list; the first two are
tests/control-rune-engine-gaps.py and tests/control-rune-engine-gaps2.py).

Checks, against the REAL binary (and, under ZENE_HARNESS_ENGINE_SERVE=1, against `zene --engine`). Dummy
audio, a throwaway HOME, nothing audible, nothing beyond the machine. Every check runs in its own instance.

 1. notes-unchanged-undo  project.notes_set with the text the notes already hold (W16): `changed: false`, no undo
                          step and no record, so the next control.undo takes back the last real change (it was
                          refused `irreversible`: the no-change call recorded an inverse with no journal step).
 2. notes-size            project.notes_set's limit is one a request can reach (W16): notes of exactly the limit
                          are written and read back, one byte more is refused `invalid_args` under the caller's
                          own id, and a request LINE over the server's cap is answered too (`invalid_args`, id -1,
                          then the connection closes) - never silence. The limit was 1 MiB, the same as the cap on
                          the whole request line, so notes near it could only ever get the id -1 answer.

Usage: control-rune-engine-gaps3.py <zene-binary> [check-name ...]
Exit codes: 0 every check held; 1 a check failed (the transcript is printed).
"""

from __future__ import annotations

import json
import os
import socket
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import control_socket_harness as H  # noqa: E402  (path set above)
from freeze_bounce_evidence import Recorder, Session, report_results  # noqa: E402

NOTES_LIMIT = 512 * 1024        # project.notes_set's bound on the html it is given, in bytes
REQUEST_LINE_CAP = 1024 * 1024  # ControlServer::MaxRequestLineBytes

def depth(session):
    return session.result("control.undo_depth").get("depth")


def track_id(reply):
    return reply.get("id") or reply.get("track")


def held(*facts):
    """Every fact of one check holds (a check is one statement; its facts are listed, not chained)."""
    return all(facts)


def res(reply):
    return reply.get("result") or {}


def refused(reply, kind, text=""):
    error = reply.get("error") or {}
    return held(reply.get("ok") is False, error.get("kind") == kind, text in error.get("message", ""))


def undo_open(state):
    """control.undo_depth says the next control.undo will act."""
    return held(state.get("can_undo") is True, "undo_refused_by" not in state)


def check_notes_unchanged_undo(session, recorder, instance):
    """A notes_set that changes nothing records nothing: the undo after it is the undo of the last real change."""
    session.result("project.notes_set", {"text": "one"})
    before = depth(session)
    same = session.result("project.notes_set", {"text": "one"})
    state = session.result("control.undo_depth")
    recorder.check("notes-unchanged-undo: the same text again is changed:false and no undo step",
                   [same.get("changed"), state.get("depth")] == [False, before], "reply changed=%r depth %r -> %r"
                   % (same.get("changed"), before, state.get("depth")))
    recorder.check("notes-unchanged-undo: control.undo_depth still says the undo is available", undo_open(state),
                   "can_undo=%r undo_refused_by=%r" % (state.get("can_undo"), state.get("undo_refused_by")))
    undone = session.call("control.undo")
    recorder.check("notes-unchanged-undo: control.undo takes back the real change (it was refused irreversible)",
                   held(res(undone).get("undone") is True, session.result("project.notes_get").get("empty") is True),
                   "%r" % (undone,))
    session.result("project.notes_set", {"text": "two"})
    session.result("track.add", {"type": "sample", "name": "T"})
    count = len(session.result("track.list")["tracks"])
    session.result("project.notes_set", {"text": "two"})
    undone = session.call("control.undo")
    recorder.check("notes-unchanged-undo: after another step, the undo is that step's",
                   held(res(undone).get("undone") is True, len(session.result("track.list")["tracks"]) == count - 1,
                        session.result("project.notes_get").get("text") == "two"), "%r" % (undone,))


def raw_reply(instance, line, seconds=20.0):
    """One request line on a connection of its own; the reply line, or what came instead of one."""
    peer = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    peer.settimeout(seconds)
    got = b""
    try:
        peer.connect(instance.socket_path)
        try:
            peer.sendall(line)
        except OSError:
            pass  # the server may close while the tail of an over-cap line is still being sent
        while not got.endswith(b"\n"):
            chunk = peer.recv(1 << 16)
            if not chunk:
                break
            got += chunk
        return json.loads(got.decode("utf-8"))
    except OSError as error:  # a timeout is the silence this check exists to catch
        return {"silence": "%s: %s" % (type(error).__name__, error), "bytes": len(got)}
    except ValueError:
        return {"unparsed": got[:200].decode("utf-8", "replace")}
    finally:
        peer.close()


def notes_over_cap_line(session, recorder, instance, read):
    """A request line over the server's cap never reaches the command; the server answers it all the same."""
    request = {"id": 4242, "cmd": "project.notes_set", "args": {"text": "x" * REQUEST_LINE_CAP}, "proto": 1}
    reply = raw_reply(instance, json.dumps(request, separators=(",", ":")).encode("utf-8") + b"\n")
    recorder.check("notes-size: a request line over the server's cap is answered (invalid_args, id -1), not silence",
                   held(refused(reply, "invalid_args", str(REQUEST_LINE_CAP)), reply.get("id") == -1), "%r" % (reply,))
    recorder.check("notes-size: the engine still answers, and the notes are the ones written",
                   held(session.call("control.ping").get("ok") is True, session.result("project.notes_get") == read), "")


def check_notes_size(session, recorder, instance):
    """The notes limit is reachable, one byte over is refused under the caller's id, an over-cap line is answered."""
    written = session.call("project.notes_set", {"html": "<p>" + "x" * (NOTES_LIMIT - 7) + "</p>"})
    read = session.result("project.notes_get")
    sizes = [len(read.get("html", "")), len(read.get("text", ""))]
    # (with the interface the notes editor reports the markup in its own, longer document form)
    recorder.check("notes-size: notes of exactly the limit (%d bytes) are written and read back" % NOTES_LIMIT,
                   held(res(written).get("changed") is True, sizes[0] >= NOTES_LIMIT, sizes[1] == NOTES_LIMIT - 7),
                   "ok=%r html=%d text=%d" % (written.get("ok"), sizes[0], sizes[1]))
    before = depth(session)
    over = session.call("project.notes_set", {"html": "<p>" + "x" * (NOTES_LIMIT - 6) + "</p>"})
    recorder.check("notes-size: one byte over the limit is refused invalid_args under the caller's id, nothing written",
                   held(refused(over, "invalid_args", str(NOTES_LIMIT)), session.result("project.notes_get") == read,
                        depth(session) == before), "ok=%r error=%r" % (over.get("ok"), over.get("error")))
    notes_over_cap_line(session, recorder, instance, read)
    described = [c.get("description", "") for c in session.result("control.commands_list").get("commands", [])
                 if c.get("id") == "project.notes_set"] + [""]
    recorder.check("notes-size: the description names the limit and the request-line cap",
                   held("512 KiB" in described[0], "request line" in described[0]), "%r" % (described[0],))


CHECKS = [
    ("notes-unchanged-undo", check_notes_unchanged_undo),
    ("notes-size", check_notes_size),
]


def run_checks(binary, wanted):
    recorder = Recorder()
    transcript = H.Transcript()
    for name, check in CHECKS:
        if wanted and name not in wanted:
            continue
        with H.start_instance(binary, workingdir=None) as instance:
            H.wait_for_socket(instance)
            client = H.connect(instance)
            H.wait_ready(instance, client, transcript)
            try:
                check(Session(client, transcript), recorder, instance)
            except Exception as error:  # a reply without the field a check reads: a failure, not a crash of the run
                recorder.check("%s: the check ran to its end" % name, False, "%s: %s" % (type(error).__name__, error))
    return recorder, transcript


def main(argv):
    if len(argv) < 2:
        print(__doc__)
        return 2
    recorder, transcript = run_checks(argv[1], set(argv[2:]))
    report_results(recorder)
    if recorder.problems:
        transcript.dump()
        recorder.problems.report("Rune engine gaps, third list")
        return 1
    H.ok("Rune engine gaps, third list (every check held)")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
