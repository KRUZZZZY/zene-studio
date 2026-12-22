#!/usr/bin/env python3
"""D1 of the Rune engine design: a front end in another process answers the interface commands of `zene --engine`.

Drives a real instance through three connections: `front` (the front end), `caller` (an agent) and `other`. Proves:
 1. without a front end the refusal is what it was; attaching needs a subscription and takes only commands that need the
    interface and change no project state; one front end at a time;
 2. a handled command reaches the front end as one event, with its arguments checked first; its answer - a result or an
    error - is the caller's reply, other connections are served in between, and nothing is journalled;
 3. a command it did not list is refused as before; its own call of one it answers is refused, not left waiting;
 4. no answer within the time is `busy`, and an answer after that is told so;
 5. detaching, or losing the connection, ends what was waiting at once and brings the refusal back;
 6. shortcuts.* works on the front end's actions, and a saved layout is the front end's own data (D2, D3);
 7. an instance with a window of its own takes no front end, and no other front end's layout.

Usage: control-interface-delegation.py <zene>
Exit code 0 only when every check passed.
"""

import importlib
import os
import sys
import time

import control_socket_harness as H

events = importlib.import_module("control-project-events")  # Conn: a client that keeps event lines apart from replies
Conn, check = events.Conn, events.check

HANDLES = ["window.focus_panel", "window.toggle", "arrangement.zoom_back"]
REFUSAL = "command 'window.toggle' requires an interface: this instance has no main window"


def failure(answer):
    error = answer.get("error") or {}
    return [error.get("kind"), error.get("message", "")]


def attach(conn, **args):
    return conn.reply(conn.send("interface.attach", dict({"name": "test front", "handles": HANDLES}, **args)))


def request_of(front):
    """The next interface_request event."""
    while True:
        for index, event in enumerate(front.events):
            if event["event"] == "interface_request":
                return front.events.pop(index)
        front.events.append(front.read())


def check_before(front, caller):
    check(failure(caller.reply(caller.send("window.toggle", {"editor": "mixer"}))) == ["requires", REFUSAL],
          "without a front end the refusal is word for word what it was")
    check(failure(attach(front))[0] == "refused", "attaching without a subscription is refused")
    front.ok("events.subscribe")
    state = front.ok("interface.get_state")
    check(state["attached"] is False and state["window"] is False and set(HANDLES) <= set(state["delegable"]), "get_state lists what can be handled")
    for unfit in ("no.command", "track.rename", "window.layout_save", "track.list"):
        check(failure(attach(front, handles=[unfit]))[0] == "invalid_args", "'%s' cannot be handed over" % unfit)
    check(failure(attach(front, actions=[{"title": "no id"}]))[0] == "invalid_args", "an action without an id is refused")
    check(front.ok("interface.get_state")["attached"] is False, "a refused attach attaches nothing")


def check_round_trip(front, caller, other):
    attached = attach(front, actions=[{"id": "view.mixer", "title": "Mixer", "default_chord": "F9"}])["result"]
    check([attached["name"], attached["handles"], attached["actions"][0]["id"]] == ["test front", sorted(HANDLES), "view.mixer"], "it is attached")
    check(failure(attach(front))[0] == "busy", "a second front end is refused")
    before = other.ok("control.undo_depth")["depth"], other.ok("events.get_state")["seq"]

    waiting = caller.send("window.toggle", {"editor": "mixer"})
    asked = request_of(front)
    check([asked["command"], asked["args"]] == ["window.toggle", {"editor": "mixer"}] and "id" not in asked, "the front end is asked, with the arguments")
    check(other.ok("interface.get_state")["waiting"] == 1, "another connection is served while the caller waits")
    check(failure(other.reply(other.send("interface.reply", {"request": asked["request"], "result": {}})))[0] == "refused",
          "nobody else can answer for the front end")
    answer = {"editor": "mixer", "visible": True}
    front.ok("interface.reply", {"request": asked["request"], "result": answer})
    check(caller.reply(waiting).get("result") == answer, "its answer is the caller's reply")

    waiting = caller.send("window.focus_panel", {"panel": "nowhere"})
    asked = request_of(front)
    front.ok("interface.reply", {"request": asked["request"], "error": {"kind": "not_found", "message": "no panel 'nowhere'"}})
    check(failure(caller.reply(waiting)) == ["not_found", "no panel 'nowhere'"], "so is its error")
    caller.error("window.toggle", {"editor": "no such editor"}, "invalid_args")
    after = other.ok("control.undo_depth")["depth"], other.ok("events.get_state")["seq"]
    check(before == after and not front.events, "nothing was journalled, and arguments that do not fit never reached the front end")


def binding(conn, action):
    return next((b for b in conn.ok("shortcuts.list")["bindings"] if b["id"] == action), {})


def check_shortcuts(front, caller):
    """D2: the map works on the front end's actions and keeps the keys of actions it does not have."""
    check([binding(caller, "view.mixer").get(k) for k in ("keys", "default", "overridden")] == ["F9", "F9", False], "its actions carry their own keys")
    front.events.clear()
    caller.ok("shortcuts.set", {"id": "view.mixer", "keys": "Ctrl+M"})
    caller.error("shortcuts.set", {"id": "no.such.action", "keys": "Ctrl+K"}, "not_found")
    drain = [e["event"] for e in front.wait_events(1)]
    check(binding(caller, "view.mixer")["keys"] == "Ctrl+M" and "shortcuts_changed" in drain, "a key can be set, and the front end is told")
    kept = caller.ok("shortcuts.import", {"overrides": {"File \u25b8 Save": "Ctrl+Alt+S"}})
    check(kept["unknown"] == ["File \u25b8 Save"] and binding(caller, "File \u25b8 Save")["keys"] == "Ctrl+Alt+S", "a key of an action it does not have is kept")
    caller.ok("control.undo")
    caller.ok("control.undo")
    check(binding(caller, "view.mixer")["keys"] == "F9" and not binding(caller, "File \u25b8 Save"), "each is one undo step")
    caller.ok("shortcuts.preset_apply", {"preset": "accessibility"})
    caller.ok("shortcuts.reset")
    check(caller.ok("shortcuts.list")["overridden_count"] == 0, "a shipped map can be applied, and all of it reset")
    for keys in ("NotAKey", "Ctrl+NotAKey", "Ctrl+K, NotAKey"):
        caller.error("shortcuts.set", {"id": "view.mixer", "keys": keys}, "invalid_args")
    check(binding(caller, "view.mixer")["keys"] == "F9", "keys it cannot read are refused and unbind nothing")
    device = next(d["id"] for d in caller.ok("plugin.list")["devices"] if d["kind"] == "effect" and d["loadable"])
    bound = caller.ok("shortcuts.bind_plugin", {"scope": "arranger", "device": device, "keys": "Ctrl+Alt+1"})
    check(binding(caller, bound["id"]).get("keys") == "Ctrl+Alt+1", "a plug-in bound to a key is listed for the front end")
    caller.ok("control.undo")
    check(not binding(caller, bound["id"]), "and one undo step")


def check_layouts(front, caller):
    """D3: a layout is data of the front end that gave it."""
    data = {"left": 320, "panels": ["mixer"]}
    caller.error("window.layout_save", {"name": "desk"}, "requires")
    caller.error("window.layout_save", {"name": "desk", "kind": "qt", "data": data}, "invalid_args")
    caller.error("window.layout_save", {"name": "desk", "kind": "rune"}, "invalid_args")
    front.ok("window.layout_save", {"name": "desk", "kind": "rune", "data": data})
    listed = caller.ok("window.layout_list")
    check(listed["layouts"] == ["desk"] and listed["kinds"] == {"desk": "rune"}, "a saved layout says whose it is")
    check(caller.ok("window.layout_get", {"name": "desk"}) == {"name": "desk", "kind": "rune", "data": data}, "and comes back as it was given")
    other = {"name": "desk", "kind": "other", "data": {}}
    caller.error("window.layout_save", other, "refused")
    caller.ok("window.layout_save", dict(other, replace=True))
    caller.ok("control.undo")
    check(caller.ok("window.layout_get", {"name": "desk"})["kind"] == "rune", "another kind replaces it only when told to")
    front.ok("window.layout_project_save", {"kind": "rune", "data": data})
    check(caller.ok("window.layout_get")["data"] == data and caller.ok("window.layout_list")["project_layout_kind"] == "rune", "so does the project's")
    caller.ok("control.undo")
    caller.error("window.layout_get", {}, "not_found")
    caller.ok("control.undo")
    check(caller.ok("window.layout_list")["layouts"] == [], "each is one undo step")


def check_edges(front, caller):
    check(failure(caller.reply(caller.send("window.tidy")))[0] == "requires", "a command it did not list is refused as before")
    check(failure(front.reply(front.send("window.toggle", {"editor": "mixer"})))[0] == "refused", "its own call of one it answers is refused at once")
    began = time.time()
    waiting = caller.send("window.toggle", {"editor": "mixer"})
    asked = request_of(front)
    late = failure(caller.reply(waiting))
    check(late[0] == "busy" and "test front" in late[1] and 4.5 < time.time() - began < 9, "no answer within 5 s is busy, naming the front end")
    front.error("interface.reply", {"request": asked["request"], "result": {}}, "not_found")
    check(caller.ok("control.ping") is not None, "the caller's connection goes on")


def check_ends(front, caller, path):
    waiting = caller.send("window.toggle", {"editor": "mixer"})
    request_of(front)
    front.ok("interface.detach")
    check(failure(caller.reply(waiting))[0] == "requires", "detaching ends what was waiting")
    check(failure(caller.reply(caller.send("window.toggle", {"editor": "mixer"}))) == ["requires", REFUSAL], "and brings the refusal back")
    front.error("interface.detach", {}, "not_found")

    second = Conn(path)
    second.ok("events.subscribe")
    check(attach(second, name="second").get("ok") is True, "another front end can attach then")
    waiting, began = caller.send("window.toggle", {"editor": "mixer"}), time.time()
    request_of(second)
    second.sock.close()
    gone = failure(caller.reply(waiting))
    check(gone[0] == "requires" and "second" in gone[1] and time.time() - began < 4, "a lost connection ends it at once")
    check(caller.ok("interface.get_state")["attached"] is False, "and detaches the front end")


def check_with_window(binary):
    os.environ.pop("ZENE_HARNESS_ENGINE_SERVE", None)
    with H.start_instance(binary) as instance:
        H.wait_for_socket(instance)
        H.wait_ready(instance, H.connect(instance), H.Transcript())
        front = Conn(instance.socket_path)
        front.ok("events.subscribe")
        check(failure(attach(front))[0] == "refused", "an instance with a window takes no front end")
        check(front.ok("interface.get_state")["window"] is True and front.ok("window.get_state") is not None, "and answers for itself")
        front.ok("window.layout_save", {"name": "desk", "kind": "rune", "data": {"left": 1}})
        front.error("window.layout_apply", {"name": "desk"}, "refused")
        front.ok("window.layout_save", {"name": "own"})
        check(front.ok("window.layout_apply", {"name": "own"})["name"] == "own", "its window takes its own layouts and no other front end's")


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    os.environ["ZENE_HARNESS_ENGINE_SERVE"] = "1"
    with H.start_instance(sys.argv[1]) as instance:
        H.wait_for_socket(instance)
        H.wait_ready(instance, H.connect(instance), H.Transcript())
        front, caller, other = (Conn(instance.socket_path) for _ in range(3))
        check_before(front, caller)
        check_round_trip(front, caller, other)
        check_shortcuts(front, caller)
        check_layouts(front, caller)
        check_edges(front, caller)
        check_ends(front, caller, instance.socket_path)
    check_with_window(sys.argv[1])
    print("PASS: the interface commands of an engine without a window")
    return 0


if __name__ == "__main__":
    sys.exit(main())
