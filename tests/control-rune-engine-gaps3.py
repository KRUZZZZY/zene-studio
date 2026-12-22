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
 3. routing-refusal-step  track.set_routing refused on a folder with no child (W13) leaves no undo step and keeps
                          the redo stack (the handler recorded its step before the folder refused).
 4. snap-point            clip.set_snap_point (W13): clip.get_state and clip.list report `snap_ticks`, a set to the
                          value the clip already has is no undo step, and control.undo puts the previous one back.
 5. link-sync-controllers a link group whose reference clip has a controller lane (W13): the group shares the notes
                          and the lane, so no member is `divergent`, clip.link_sync on a group in sync
                          writes nothing, leaves no undo step and does not block the next control.undo; a member
                          that joins with other notes is still rewritten.
 6. pattern-track-commands  track.get_state, track.rename, track.set_mute and track.set_solo reach the Pattern Editor's
                          own tracks by the ids pattern.get_state lists (W3; they answered "no track trk-N (the song
                          has M)"), each undoable; a solo there is among the editor's tracks and leaves the song's
                          alone; a command that restructures (track.remove, track.move) still refuses, and says why.
 7. rack-chain-devices    rack.get_state lists each chain's devices (`device_list`, the rows dsp.get_state reports),
                          a parallel chain's included (W3: only a count per chain was readable).
 8. track-params          track.param_list / track.param_get / track.param_set: an instrument track's and a sample
                          track's own knobs (volume, panning, pitch and the rest of the track's automatable models)
                          are listed, read and written, one undo step a write (nothing reached them).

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


def check_routing_refusal_step(session, recorder, instance):
    """A refused track.set_routing changes nothing: no undo step, and the redo stack is kept."""
    folder = track_id(session.result("track.add", {"type": "folder", "name": "Fold"}))
    session.result("track.rename", {"track": folder, "name": "Renamed"})
    session.result("control.undo")   # one step on the redo stack
    before = session.result("control.undo_depth")
    reply = session.call("track.set_routing", {"track": folder, "routing": True})
    after = session.result("control.undo_depth")
    recorder.check("routing-refusal-step: a folder with no child is refused (refused)",
                   refused(reply, "refused", "at least one child"), "%r" % (reply,))
    recorder.check("routing-refusal-step: the refusal left no undo step",
                   after.get("depth") == before.get("depth"), "depth %r -> %r" % (before.get("depth"), after.get("depth")))
    recorder.check("routing-refusal-step: the refusal kept the redo stack",
                   [before.get("can_redo"), after.get("can_redo")] == [True, True],
                   "can_redo %r -> %r" % (before.get("can_redo"), after.get("can_redo")))
    redone = session.call("control.redo")
    recorder.check("routing-refusal-step: control.redo still redoes the rename",
                   held(res(redone).get("redone") is True,
                        session.result("track.get_state", {"track": folder}).get("name") == "Renamed"), "%r" % (redone,))
    child = track_id(session.result("track.add", {"type": "sample", "name": "Child"}))
    session.result("track.set_folder", {"track": child, "folder": folder})
    base = depth(session)
    routed = session.result("track.set_routing", {"track": folder, "routing": True})
    recorder.check("routing-refusal-step: with a child the switch still works and is one step",
                   [routed.get("routing"), depth(session)] == [True, base + 1], "reply=%r depth %r -> %r"
                   % (routed, base, depth(session)))
    session.result("control.undo")
    recorder.check("routing-refusal-step: and its undo switches the mode back",
                   session.result("track.folder_get_state", {"track": folder}).get("routing") is False, "")


def snap_of(session, clip):
    return session.result("clip.get_state", {"clip": clip}).get("snap_ticks")


def snap_point_undo(session, recorder, clip, base):
    """Each real set is one step; the undo of each puts the previous point back."""
    session.result("clip.set_snap_point", {"clip": clip, "ticks": 96})
    session.result("control.undo")
    recorder.check("snap-point: control.undo puts the previous snap point back", snap_of(session, clip) == 48, "")
    session.result("control.undo")
    recorder.check("snap-point: and the one before that", [depth(session), snap_of(session, clip)] == [base, 0],
                   "depth=%r snap=%r" % (depth(session), snap_of(session, clip)))
    outside = session.call("clip.set_snap_point", {"clip": clip, "ticks": 768})
    recorder.check("snap-point: a point outside the clip is still refused (invalid_args)",
                   refused(outside, "invalid_args"), "%r" % (outside,))


def check_snap_point(session, recorder, instance):
    """The snap point is readable where the clip is read, and setting the value it has is not an edit."""
    track = track_id(session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))
    clip = session.result("clip.add", {"track": track, "position": 0, "length": 768})["clip"]
    recorder.check("snap-point: clip.get_state reports snap_ticks, 0 for a new clip", snap_of(session, clip) == 0,
                   "snap_ticks=%r" % (snap_of(session, clip),))
    base = depth(session)
    first = session.result("clip.set_snap_point", {"clip": clip, "ticks": 48})
    listed = [row.get("snap_ticks") for row in session.result("clip.list", {"track": track}).get("clips", [])
              if clip in (row.get("clip"), row.get("id"))]
    recorder.check("snap-point: a set is one step and clip.get_state / clip.list read it back",
                   [first.get("ticks"), first.get("changed"), depth(session), snap_of(session, clip), listed]
                   == [48, True, base + 1, 48, [48]],
                   "reply=%r depth %r -> %r get_state=%r list=%r" % (first, base, depth(session), snap_of(session, clip), listed))
    again = session.result("clip.set_snap_point", {"clip": clip, "ticks": 48})
    state = session.result("control.undo_depth")
    recorder.check("snap-point: the same value again is no undo step, and says so",
                   [again.get("ticks"), again.get("changed"), state.get("depth"), undo_open(state)]
                   == [48, False, base + 1, True], "reply=%r depth=%r can_undo=%r" % (again, state.get("depth"), state.get("can_undo")))
    snap_point_undo(session, recorder, clip, base)


def link_group(session, clip):
    groups = session.result("clip.link_get_state", {"clip": clip}).get("groups") or [{}]
    return groups[0]


def link_noop_sync(session, recorder, one, two, points):
    """A sync of a group in sync: nothing written, no step, the next undo is the last real change's."""
    base = depth(session)
    synced = session.result("clip.link_sync", {"clip": one})
    state = session.result("control.undo_depth")
    recorder.check("link-sync-controllers: clip.link_sync on a group in sync writes nothing and leaves no step",
                   [synced.get("written_count"), synced.get("divergent_before"), state.get("depth")] == [0, [], base],
                   "reply=%r depth %r -> %r" % (synced, base, state.get("depth")))
    recorder.check("link-sync-controllers: the group still reads in sync after the sync",
                   link_group(session, one).get("divergent") == [], "%r" % (link_group(session, one),))
    recorder.check("link-sync-controllers: and the no-op sync does not block the next undo", undo_open(state),
                   "can_undo=%r undo_refused_by=%r" % (state.get("can_undo"), state.get("undo_refused_by")))
    lanes = session.result("clip.controllers_get", {"clip": two}).get("lanes")
    kept = session.result("clip.controllers_get", {"clip": one}).get("lanes") or [{}]
    recorder.check("link-sync-controllers: the group shares the controller lane (cluster 5138), the reference keeps its own",
                   [[lane.get("points") for lane in lanes or []], kept[0].get("points")] == [[points], points], "member=%r reference=%r" % (lanes, kept))
    undone = session.call("control.undo")
    recorder.check("link-sync-controllers: control.undo after the no-op sync undoes the link (it is the last change)",
                   held(res(undone).get("undone") is True,
                        session.result("clip.link_get_state", {"clip": one}).get("linked") is False), "%r" % (undone,))
    session.result("control.redo")


def check_link_sync_controllers(session, recorder, instance):
    """A controller lane on the reference clip reaches the members with the link: the group is in sync and a sync is a no-op."""
    track = track_id(session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))
    one = session.result("clip.add", {"track": track, "position": 0, "length": 768})["clip"]
    two = session.result("clip.add", {"track": track, "position": 768, "length": 768})["clip"]
    points = [{"tick": 0, "value": 0}, {"tick": 96, "value": 127}]
    session.result("clip.controllers_set", {"clip": one, "lane": "cc:1", "points": points})
    session.result("note.add", {"clip": one, "key": 60, "position": 0, "length": 48, "velocity": 100})
    created = session.result("clip.link_create", {"clip": one, "clips": [two]})
    recorder.check("link-sync-controllers: link_create mirrors the notes and reports the group in sync",
                   [created.get("divergent"), created.get("in_sync"), session.result("note.list", {"clip": two}).get("count")]
                   == [[], [one, two], 1], "divergent=%r in_sync=%r" % (created.get("divergent"), created.get("in_sync")))
    link_noop_sync(session, recorder, one, two, points)
    # A member that joins with other notes is the drift a socket client can make: link_create repairs it.
    three = session.result("clip.add", {"track": track, "position": 1536, "length": 768})["clip"]
    session.result("note.add", {"clip": three, "key": 72, "position": 0, "length": 48, "velocity": 90})
    joined = session.result("clip.link_create", {"clip": one, "clips": [three]})
    keys = [n.get("key") for n in session.result("note.list", {"clip": three}).get("notes", [])]
    recorder.check("link-sync-controllers: a member that joins with other notes is rewritten and in sync",
                   [joined.get("divergent"), keys] == [[], [60]], "joined=%r keys=%r" % (joined, keys))


def editor_track(session, track):
    rows = [row for row in session.result("pattern.get_state").get("tracks", []) if row.get("track") == track]
    return (rows + [{}])[0]


def pattern_track_state_and_name(session, recorder, kick, song_ids):
    """track.get_state and track.rename on an editor track, and the rename's undo."""
    state = session.call("track.get_state", {"track": kick["track"]})
    recorder.check("pattern-track-commands: track.get_state answers for a Pattern Editor track",
                   [res(state).get(k) for k in ("id", "name", "type", "container", "index")]
                   == [kick["track"], "Kick", "instrument", "pattern_editor", kick["index"]], "%r" % (state,))
    recorder.check("pattern-track-commands: a song track says container song",
                   session.result("track.get_state", {"track": song_ids[0]}).get("container") == "song", "")
    base = depth(session)
    renamed = session.call("track.rename", {"track": kick["track"], "name": "Kick 2"})
    recorder.check("pattern-track-commands: track.rename renames it (one step), and pattern.get_state reads the name",
                   [renamed.get("ok"), editor_track(session, kick["track"]).get("name"), depth(session)]
                   == [True, "Kick 2", base + 1], "%r" % (renamed,))
    session.result("control.undo")
    after = editor_track(session, kick["track"])
    recorder.check("pattern-track-commands: control.undo puts the name back, the track and its clips kept",
                   [after.get("name"), [c.get("clip") for c in after.get("clips", [])]]
                   == ["Kick", [c.get("clip") for c in kick.get("clips", [])]], "%r" % (after,))


def song_flags(session):
    return [(t["id"], t["muted"], t["soloed"]) for t in session.result("track.list")["tracks"]]


def pattern_track_mute(session, recorder, kick):
    base = depth(session)
    muted = session.call("track.set_mute", {"track": kick["track"], "muted": True})
    recorder.check("pattern-track-commands: track.set_mute mutes it (one step)",
                   [res(muted).get("muted"), editor_track(session, kick["track"]).get("muted"), depth(session)]
                   == [True, True, base + 1], "%r" % (muted,))
    session.result("control.undo")
    recorder.check("pattern-track-commands: control.undo unmutes it",
                   editor_track(session, kick["track"]).get("muted") is False, "")


def pattern_track_solo(session, recorder, kick, snare, song_ids):
    """A solo on an editor track is among the editor's tracks; the song's tracks are left alone."""
    song_before = song_flags(session)
    base = depth(session)
    soloed = session.call("track.set_solo", {"track": snare["track"], "solo": True})
    rows = {row.get("id"): row.get("muted") for row in res(soloed).get("tracks", [])}
    recorder.check("pattern-track-commands: track.set_solo soloes it among the Pattern Editor's tracks",
                   [res(soloed).get("soloed"), rows.get(kick["track"]), rows.get(snare["track"]),
                    sorted(set(rows) & set(song_ids)), editor_track(session, snare["track"]).get("soloed"),
                    editor_track(session, kick["track"]).get("muted")] == [True, True, False, [], True, True],
                   "%r" % (soloed,))
    recorder.check("pattern-track-commands: the song's tracks keep their mute and solo",
                   song_flags(session) == song_before, "before=%r after=%r" % (song_before, song_flags(session)))
    session.result("control.undo")
    recorder.check("pattern-track-commands: one control.undo takes the solo and its mutes back",
                   [editor_track(session, snare["track"]).get("soloed"), editor_track(session, kick["track"]).get("muted"),
                    depth(session)] == [False, False, base],
                   "kick=%r snare=%r" % (editor_track(session, kick["track"]), editor_track(session, snare["track"])))


def check_pattern_track_commands(session, recorder, instance):
    """The four track commands that act on the track object reach the Pattern Editor's tracks; the rest refuse."""
    song_ids = [t["id"] for t in session.result("track.list")["tracks"]]
    kick = session.result("pattern.track_add", {"name": "Kick", "instrument": "tripleoscillator"})
    snare = session.result("pattern.track_add", {"name": "Snare", "instrument": "tripleoscillator"})
    pattern_track_state_and_name(session, recorder, kick, song_ids)
    pattern_track_mute(session, recorder, kick)
    pattern_track_solo(session, recorder, kick, snare, song_ids)
    count = len(session.result("pattern.get_state")["tracks"])
    refusals = [session.call(command, args) for command, args in (
        ("track.remove", {"track": kick["track"]}), ("track.move", {"track": kick["track"], "index": 0}))]
    recorder.check("pattern-track-commands: track.remove and track.move still refuse it (not_found), naming the editor",
                   [refused(r, "not_found", "Pattern Editor track") for r in refusals]
                   + [len(session.result("pattern.get_state")["tracks"])] == [True, True, count], "%r" % (refusals,))
    gone = session.call("track.get_state", {"track": "trk-99999"})
    recorder.check("pattern-track-commands: an id neither has is not_found, as before",
                   refused(gone, "not_found", "no track trk-99999"), "%r" % (gone,))


def two_effects(session):
    """The catalogue ids of two built-in effects, by name."""
    listed = session.result("plugin.list", {"kind": "effect", "loadable_only": True}).get("devices") or []
    devices = {d.get("name"): d.get("id") for d in listed if d.get("format") == "builtin"}
    names = [name for name in ("amplifier", "bassbooster") if name in devices]
    return [devices[name] for name in (names + sorted(devices))[:2]]


def rack_chains(session, channel):
    """rack.get_state's chains, each with a device_list that is a list (None when the field is missing)."""
    chains = (session.result("rack.get_state", {"channel": channel}).get("chains") or []) + [{}, {}]
    return chains[:2]


def rack_own_chain_and_undo(session, recorder, channel, own_list, own):
    """Chain 0's row is dsp.get_state's row for the channel; the undo of a load empties the parallel chain's list."""
    own_rows = session.result("dsp.get_state", {"target": channel}).get("chains", [{}])[0].get("devices") or [{}]
    recorder.check("rack-chain-devices: chain 0's row is the row dsp.get_state reports for the channel",
                   [(own_list + [None])[0], own_rows[0].get("id")] == [own_rows[0], own.get("id")],
                   "rack=%r dsp=%r" % ([r.get("id") for r in own_list], own_rows[0].get("id")))
    session.result("control.undo")
    after = rack_chains(session, channel)[1]
    recorder.check("rack-chain-devices: after the load's undo the parallel chain lists nothing",
                   [after.get("device_list"), after.get("devices")] == [[], 0], "%r" % (after,))


def check_rack_chain_devices(session, recorder, instance):
    """rack.get_state lists every chain's devices, a parallel chain's included."""
    effects = two_effects(session)
    recorder.check("rack-chain-devices: two effects to load", len(effects) == 2, "%r" % (effects,))
    channel = session.result("mixer.add_channel").get("channel")
    own = session.result("plugin.load", {"target": channel, "device": effects[0]})
    session.result("rack.add_chain", {"channel": channel})
    parallel = session.result("plugin.load", {"target": channel, "device": effects[1], "chain": 1})
    chains = rack_chains(session, channel)
    lists = [chain.get("device_list") or [] for chain in chains]
    recorder.check("rack-chain-devices: every chain has device_list, and devices is still the count",
                   [[chain.get("devices") for chain in chains], [len(rows) for rows in lists]] == [[1, 1], [1, 1]],
                   "chains=%r" % ([(c.get("chain"), c.get("devices"), type(c.get("device_list")).__name__) for c in chains],))
    row = (lists[1] + [{}])[0]
    recorder.check("rack-chain-devices: the parallel chain's device is the one plugin.load put there, with its parameters",
                   [row.get("id"), row.get("index"), row.get("plugin"), row.get("enabled"), len(row.get("parameters") or []) > 0]
                   == [parallel.get("id"), 0, parallel.get("plugin"), True, True],
                   "row=%r loaded=%r" % ({k: v for k, v in row.items() if k != "parameters"}, parallel))
    rack_own_chain_and_undo(session, recorder, channel, lists[0], own)


def knobs(session, track):
    return {row.get("param"): row for row in session.result("track.param_list", {"track": track}).get("params", [])}


def track_param_write(session, recorder, keys):
    """A write is one step, read back; the value it has is none; undo and redo move it."""
    base = depth(session)
    written = session.call("track.param_set", {"track": keys, "param": "vol", "value": 55})
    read = session.result("track.param_get", {"track": keys, "param": "vol"})
    recorder.check("track-params: track.param_set writes the volume (one step), track.param_get reads it back",
                   [res(written).get("value"), res(written).get("previous"), res(written).get("changed"), read.get("value"),
                    depth(session)] == [55, 100, True, 55, base + 1], "set=%r get=%r" % (written, read))
    again = session.result("track.param_set", {"track": keys, "param": "vol", "value": 55})
    state = session.result("control.undo_depth")
    recorder.check("track-params: the value it has is no undo step, and says so",
                   [again.get("changed"), state.get("depth"), undo_open(state)] == [False, base + 1, True], "%r" % (again,))
    session.result("control.undo")
    undone = knobs(session, keys).get("vol", {}).get("value")
    session.result("control.redo")
    recorder.check("track-params: control.undo puts the previous value back and control.redo writes it again",
                   [undone, knobs(session, keys).get("vol", {}).get("value")] == [100, 55], "undone=%r" % (undone,))
    saved = session.result("track.get_state", {"track": keys})
    recorder.check("track-params: the track is otherwise as it was", [saved.get("muted"), saved.get("name")] == [False, "Keys"],
                   "%r" % (saved,))


def track_param_kinds(session, recorder, keys):
    """A whole-number knob, a switch, and the refusals: nothing is clamped or rounded."""
    replies = [session.call("track.param_set", {"track": keys, "param": param, "value": value}) for param, value in
               (("pitchrange", 12), ("usemasterpitch", 0), ("pan", -30.5))]
    now = knobs(session, keys)
    recorder.check("track-params: an int knob, a switch and a float knob are written",
                   [r.get("ok") for r in replies] + [now.get(p, {}).get("value") for p in ("pitchrange", "usemasterpitch", "pan")]
                   == [True, True, True, 12, 0, -30.5], "%r" % ([res(r).get("value") for r in replies],))
    base = depth(session)
    bad = [session.call("track.param_set", {"track": keys, "param": param, "value": value}) for param, value in
           (("vol", 500), ("pitchrange", 2.5), ("usemasterpitch", 2), ("vol", "loud"))]
    recorder.check("track-params: out of range, a fraction for an int knob and a non-number are refused (invalid_args)",
                   [refused(r, "invalid_args") for r in bad] + [depth(session), knobs(session, keys).get("vol", {}).get("value")]
                   == [True, True, True, True, base, 55], "%r" % ([r.get("error") for r in bad],))
    missing = [session.call("track.param_get", {"track": keys, "param": "cutoff"}),
               session.call("track.param_get", {"track": "trk-99999", "param": "vol"})]
    recorder.check("track-params: a name the track does not have, and a track there is not, are not_found",
                   [refused(missing[0], "not_found", "vol, pan"), refused(missing[1], "not_found")] == [True, True],
                   "%r" % (missing,))


def check_track_params(session, recorder, instance):
    """A track's own knobs are listed, read and written over the socket."""
    keys = track_id(session.result("track.add", {"type": "instrument", "name": "Keys", "instrument": "tripleoscillator"}))
    audio = track_id(session.result("track.add", {"type": "sample", "name": "Audio"}))
    listed = session.call("track.param_list", {"track": keys})
    names = [row.get("param") for row in res(listed).get("params", [])]
    recorder.check("track-params: track.param_list lists an instrument track's knobs",
                   names[:8] == ["vol", "pan", "pitch", "pitchrange", "basenote", "firstkey", "lastkey", "usemasterpitch"],
                   "%r" % (listed if not names else names,))
    vol = knobs(session, keys).get("vol", {})
    recorder.check("track-params: a row carries the value, range, step, default and type",
                   [vol.get(k) for k in ("type", "value", "min", "max", "default", "automated")]
                   == ["float", 100, 0, 200, 100, False], "%r" % (vol,))
    recorder.check("track-params: a sample track has volume and panning; a folder has none",
                   [sorted(knobs(session, audio)),
                    sorted(knobs(session, track_id(session.result("track.add", {"type": "folder", "name": "F"}))))]
                   == [["pan", "vol"], []], "%r" % (sorted(knobs(session, audio)),))
    track_param_write(session, recorder, keys)
    track_param_kinds(session, recorder, keys)
    kick = session.result("pattern.track_add", {"name": "Kick", "instrument": "tripleoscillator"})
    session.result("track.param_set", {"track": kick.get("track"), "param": "vol", "value": 80})
    recorder.check("track-params: a Pattern Editor track's knobs are reached too",
                   knobs(session, kick.get("track")).get("vol", {}).get("value") == 80, "")
    path = os.path.join(instance.tmp, "knobs.mmp")
    session.result("project.save", {"path": path})
    session.result("project.new")
    session.result("project.open", {"path": path})
    reopened = [t["id"] for t in session.result("track.list")["tracks"] if t.get("name") == "Keys"] + [""]
    recorder.check("track-params: save and open keep what was written",
                   [knobs(session, reopened[0]).get(p, {}).get("value") for p in ("vol", "pitchrange", "pan")]
                   == [55, 12, -30.5], "%r" % (knobs(session, reopened[0]),))


CHECKS = [
    ("notes-unchanged-undo", check_notes_unchanged_undo),
    ("notes-size", check_notes_size),
    ("routing-refusal-step", check_routing_refusal_step),
    ("snap-point", check_snap_point),
    ("link-sync-controllers", check_link_sync_controllers),
    ("pattern-track-commands", check_pattern_track_commands),
    ("rack-chain-devices", check_rack_chain_devices),
    ("track-params", check_track_params),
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
