#!/usr/bin/env python3
"""midi_reconnect_flows_test - the delivery readings of ControlMidiReconnect,
driven deterministically, with no sequencer and no engine binary.

The registered ControlMidiReconnect proof plays notes through a real ALSA
subscription and then reads the captured window. The events are captured
on MidiAlsaSeq's receive thread (an IdlePriority QThread), while the
probe's "done" file only means the kernel accepted the notes - so any
reading taken at that instant, or waited for against a wall-clock
deadline, races that thread. The flows therefore latch on CONTENT:
every burst carries its own velocity stamp, and the check waits until
the fence burst's stamp is fully in the captured window (queue order
then proves everything sent before it was processed), with no deadline
in the test logic at all.

This file replaces the race with a latch of its own: the fake session
below makes a queued event visible only after a fixed number of
observation reads (status / to-clip), which is exactly "the receive
thread was scheduled late", with no wall-clock dependence on the
outcome - a delay of 25 observations passes here, however long the
polls take. The staged cases are the review's reproduction: forbidden
events (unbound client, or the disarmed burst) are captured while the
fence burst is still pending; a count-based fence accepts that, the
content fence in the flows does not.

Usage: python3 midi_reconnect_flows_test.py   (exit 0 only when all pass)
"""

import os
import sys
import tempfile
import importlib.util
from types import SimpleNamespace
from unittest.mock import Mock, patch

import midi_reconnect_flows as flows
import midi_reconnect_probe as probe_module
from control_socket_harness import Problems


def burst_events(count, velocity):
    return [(60 + (index % 12), velocity) for index in range(count)]


class FakeSession:
    """A control session whose captured window arrives in arrears.

    `queue(events, delay)` records a burst the probe has sent; each
    event becomes visible after `delay` further observations (status
    reads and to-clip snapshot reads), in queue order. The window read
    by a to-clip snapshot is held for the following roll.get_state,
    exactly as the real commands behave.
    """

    def __init__(self, delay=3):
        self.last = 0
        self.delay = delay
        self.obs = 0
        self.window = []
        self.pending = []
        self.snapshot = []
        # The scripted engine the mode-switch case drives.
        self.armed = True
        self.binding_live = True
        self.binding_lost = False
        self.reconnects = 1
        self.present = []
        self.third_present = False
        self.initial_controller = None
        self.disarmed_delivers = False
        self.disarmed_delay = 1
        self.armed_delay = 5

    def queue(self, events, delay=None):
        ready = self.obs + (self.delay if delay is None else delay)
        for key, velocity in events:
            self.pending.append((ready, key, velocity))

    def advance(self):
        self.obs += 1
        due = [event for event in self.pending if event[0] <= self.obs]
        self.pending = [event for event in self.pending if event[0] > self.obs]
        self.window.extend((key, vel) for _ready, key, vel in due)

    def reconcile(self):
        """The poll's reconcile, modelled: armed + device back = live."""
        if self.armed and self.third_present and self.binding_lost:
            self.binding_live = True
            self.binding_lost = False
            self.reconnects += 1

    def status_result(self):
        self.reconcile()
        entry = {"identity": flows.IDENTITY, "live": self.binding_live,
                 "lost": self.binding_lost, "reconnects": self.reconnects,
                 "name": "", "port": "trk-1"}
        return {"assignments": [entry], "lost": 1 if self.binding_lost else 0,
                "lost_count": 1 if self.binding_lost else 0}

    def clients_result(self):
        ports = [{"name": name, "direction": "read", "bound": False,
                  "engine_port": "", "identity": ""} for name in self.present]
        return {"ports": ports, "count": len(ports), "notice": "polled"}

    def arm_result(self, args):
        wanted = args.get("enabled", True)
        changed = wanted != self.armed
        self.armed = wanted
        return {"enabled": wanted, "changed": changed,
                "persisted": wanted, "notice": "polled"}

    def call(self, cmd, args=None):
        self.last += 1
        args = args or {}
        if cmd == flows.CAPTURE_STATUS:
            self.advance()
            result = {"events_buffered": len(self.window)}
        elif cmd == "midi.retro_capture_to_clip":
            self.advance()
            self.snapshot = list(self.window)
            result = {"clip": "clip-1"}
        elif cmd == "roll.get_state":
            result = {"notes": [{"key": key, "velocity": vel}
                                for key, vel in self.snapshot]}
        elif cmd == flows.STATUS:
            result = self.status_result()
        elif cmd == flows.CLIENTS:
            result = self.clients_result()
        elif cmd == flows.ARM:
            result = self.arm_result(args)
        else:
            result = {}
        return {"id": self.last, "ok": True, "result": result}


class FakeDevice:
    """A probe stand-in: burst() queues its notes with the fake session."""

    def __init__(self, session, name, address, delay=3, delivers=True):
        self.session = session
        self.name = name
        self.address = address
        self.full_name = "%s %s:controller" % (address, name)
        self.delay = delay
        self.delivers = delivers

    def burst(self, count, problems, velocity=100):
        if self.delivers:
            self.session.queue(burst_events(count, velocity), self.delay)
        return True

    def kill(self):
        if self.full_name in self.session.present:
            self.session.present.remove(self.full_name)
        if self is self.session.initial_controller:
            self.session.binding_live = False
            self.session.binding_lost = True
        return -9


class ModeDevice(FakeDevice):
    """The recreated controller: silent while disarmed unless the script
    says its burst wrongly delivers; queued with the armed delay once
    re-armed."""

    def burst(self, count, problems, velocity=100):
        session = self.session
        if session.armed:
            session.queue(burst_events(count, velocity), session.armed_delay)
        elif session.disarmed_delivers:
            session.queue(burst_events(count, velocity), session.disarmed_delay)
        return True


def check(name, condition, evidence):
    print("%-52s %s" % (name, "ok" if condition else "FAILED"))
    if not condition:
        print("      %s" % evidence)
    return condition


def delivery_context(bound_delay, bystander_delivers, bystander_delay=1):
    session = FakeSession(delay=bound_delay)
    context = {"session": session, "track": "trk-1",
               "controller": FakeDevice(session, "bound", "140:0",
                                        delay=bound_delay),
               "bystander": FakeDevice(session, "bystander", "141:0",
                                       delay=bystander_delay,
                                       delivers=bystander_delivers)}
    return context


def delayed_delivery_passes():
    context = delivery_context(bound_delay=3, bystander_delivers=False)
    problems = Problems()
    flows.check_delivery(context, problems)
    again = Problems()
    flows.check_delivery_again(context, again)
    return check("delayed delivery arrives through the binding+fence",
                 not problems and not again,
                 "%r %r" % (problems.items, again.items))


def immediate_delivery_passes():
    context = delivery_context(bound_delay=0, bystander_delivers=False)
    problems = Problems()
    flows.check_delivery(context, problems)
    return check("immediate delivery still passes",
                 not problems, "%r" % (problems.items,))


def long_delay_still_arrives():
    # 25 observations of delay: no wall-clock bound in await_stamp can
    # expire first, because there is none - only the ctest timeout does.
    context = delivery_context(bound_delay=25, bystander_delivers=False)
    problems = Problems()
    flows.check_delivery_again(context, problems)
    return check("a delivery 25 polls late still arrives (no deadline)",
                 not problems, "%r" % (problems.items,))


def forbidden_before_delayed_fence_is_caught():
    # The review's staging: the unbound burst is captured at once while
    # every bound burst (including the fence) is still pending. A count
    # fence accepts this; the content fence must not.
    context = delivery_context(bound_delay=5, bystander_delivers=True,
                               bystander_delay=1)
    problems = Problems()
    flows.check_delivery(context, problems)
    caught = any("NOTHING is bound to delivered" in item
                 for item in problems.items)
    return check("forbidden events before a delayed fence are caught",
                 caught, "%r" % (problems.items,))


def mode_context(disarmed_delivers):
    session = FakeSession(delay=3)
    session.disarmed_delivers = disarmed_delivers
    session.disarmed_delay = 1
    session.armed_delay = 5
    second = FakeDevice(session, "second", "140:0")
    holder = FakeDevice(session, "Zene Address Holder", "141:0")
    holder.full_name = "141:0 Zene Address Holder:holder"
    session.initial_controller = second
    session.present = [second.full_name, holder.full_name]
    tmp = tempfile.mkdtemp(prefix="midi-reconnect-flows-test-")
    config_path = os.path.join(tmp, "lmmsrc.xml")
    with open(config_path, "w") as handle:
        handle.write('<lmmsconfig><midi reconnect="0"/></lmmsconfig>\n')
    instance = SimpleNamespace(config_path=config_path, tmp=tmp,
                               process=SimpleNamespace(pid=424242))
    context = {"session": session, "instance": instance, "track": "trk-1",
               "controller": second, "holder": holder,
               "bystander": FakeDevice(session, "bystander", "142:0")}

    def restart():
        third = ModeDevice(session, "third", "143:0")
        session.present.append(third.full_name)
        session.third_present = True
        context["controller"] = third
        return third

    context["restart"] = restart
    return context


def mode_switch_clean_passes():
    problems = Problems()
    flows.check_mode_switch(mode_context(disarmed_delivers=False), problems)
    return check("mode switch: disarmed silent, re-armed delivers",
                 not problems, "%r" % (problems.items,))


def mode_switch_forbidden_before_fence_is_caught():
    problems = Problems()
    flows.check_mode_switch(mode_context(disarmed_delivers=True), problems)
    caught = any("while DISARMED" in item for item in problems.items)
    return check("mode switch: disarmed delivery before fence is caught",
                 caught, "%r" % (problems.items,))


class RecordingProbe:
    def __init__(self):
        self.sent = []
        self.names = []

    def send_notes(self, count, velocity=100):
        self.sent.append((count, velocity))

    def rename(self, name):
        self.names.append(name)


def probe_stamp_case(request, expected_sent, expected_file):
    tmp = tempfile.mkdtemp(prefix="midi-reconnect-probe-test-")
    burst_file = os.path.join(tmp, "burst")
    with open(burst_file, "w") as handle:
        handle.write(request)
    probe = RecordingProbe()
    try:
        probe_module.serve_burst(probe, burst_file, None)
    except Exception as error:  # the round-1 probe cannot parse a stamp
        return (False, "%r" % (error,))
    with open(burst_file) as handle:
        done = handle.read().strip()
    return (probe.sent == expected_sent and done == expected_file,
            "sent=%r file=%r" % (probe.sent, done))


def probe_burst_exactly_once():
    # Two synchronous calls with the same request: the second sees the
    # answered marker the first returned and sends nothing.
    with tempfile.TemporaryDirectory(prefix="midi-reconnect-burst-") as tmp:
        burst_file = os.path.join(tmp, "burst")
        with open(burst_file, "w") as handle:
            handle.write("go:4:103")
        probe = RecordingProbe()
        answered = probe_module.serve_burst(probe, burst_file, None)
        probe_module.serve_burst(probe, burst_file, answered)
    return check("the probe sends a burst exactly once per request",
                 probe.sent == [(4, 103)] and answered == "done:4:103",
                 "sent=%r answered=%r" % (probe.sent, answered))


def probe_parses_velocity_stamps():
    stamped_ok, stamped_evidence = probe_stamp_case("go:4:103", [(4, 103)],
                                                    "done:4:103")
    legacy_ok, legacy_evidence = probe_stamp_case("go:4", [(4, 100)], "done:4:100")
    return check("the probe parses velocity stamps (legacy defaults to 100)",
                 stamped_ok and legacy_ok,
                 "%s; %s" % (stamped_evidence, legacy_evidence))


def load_entry_module():
    spec = importlib.util.spec_from_file_location(
        "control_midi_reconnect", os.path.join(os.path.dirname(__file__),
                                               "control-midi-reconnect.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def entry_wires_restart_to_flow_context():
    module = load_entry_module()
    controller = Mock(address="130:0", full_name="controller")
    instance = Mock(tmp="/unused")
    observed = []

    def make_restart(_instance, _controllers, context):
        observed.append(context)
        return lambda: None

    def step(_description, _flow, context):
        observed.append(context)
        return True

    with patch.object(sys, "argv", ["test", "zene"]), patch.multiple(
            module, host_aconnect=Mock(return_value="aconnect"),
            Instance=Mock(return_value=instance), connect=Mock(), wait_ready=Mock(),
            Session=Mock(), start_controller=Mock(return_value=(controller, None)),
            Controller=Mock(return_value=controller),
            prepare=Mock(return_value={"client": "engine"}),
            make_restart=make_restart, step=step, finish=Mock(return_value=0),
            create=True):
        result = module.main()
    return check("entry wires restart to the active flow context",
                 result == 0 and len(observed) == 9
                 and all(context is observed[0] for context in observed)
                 and callable(observed[0]["restart"]), str(observed))


def replug_orchestration_promotes_distinct_candidate():
    # Drive the REAL restart closure the entry installs
    # (make_restart -> start_distinct_replug), with ALSA replaced by a
    # candidate factory. The allocator hands the freed number to the
    # first candidate and a new number to the second - the bar's
    # interleaving - so the original single-shot restart (start one
    # client under the controller name and keep it, whatever address)
    # returns the old-address client and fails the assertions below.
    module = load_entry_module()
    allocated = []
    promoted = []
    addresses = iter(("130:0", "132:0"))

    def make_candidate(_instance, controllers, _tag, _index):
        candidate = SimpleNamespace(address=next(addresses),
                                    name="Zene Replug Candidate", port_name="controller")
        candidate.full_name = "%s Zene Replug Candidate:controller" % candidate.address
        def rename(name, candidate=candidate):
            promoted.append((candidate.address, name))
            candidate.name = name
            candidate.full_name = "%s %s:controller" % (candidate.address, name)
            return True
        candidate.rename = rename
        controllers.append(candidate)
        allocated.append(candidate)
        return candidate

    original = SimpleNamespace(address="130:0", name=flows.CONTROLLER,
                               full_name="130:0 %s:controller" % flows.CONTROLLER)
    context = {"controller": original}
    controllers = []
    restart = module.make_restart(SimpleNamespace(tmp="/unused"), controllers,
                                  context, make_candidate)
    started = restart()
    second_promoted = len(allocated) > 1 and started is allocated[1] \
        and context["controller"] is allocated[1]
    return check("replug orchestration promotes a different address, holder retained",
                 second_promoted
                 and started.address == "132:0" and started.name == flows.CONTROLLER
                 and started.full_name == "132:0 %s:controller" % flows.CONTROLLER
                 and allocated[0] in controllers and allocated[0].name != flows.CONTROLLER
                 and promoted == [("132:0", flows.CONTROLLER)],
                 "started=%r allocated=%r promoted=%r" % (started, allocated, promoted))


def replug_orchestration_exhaustion_and_rename_failure():
    # The same real closure, driven into its two refusal paths: every
    # candidate reclaims the old number, and a distinct candidate whose
    # rename is refused. Either way restart() must refuse (None) and
    # leave the context's controller untouched - never silently keep an
    # old-address client under the controller name.
    module = load_entry_module()
    original = SimpleNamespace(address="130:0", name=flows.CONTROLLER,
                               full_name="130:0 %s:controller" % flows.CONTROLLER)

    def old_address_candidate(_instance, _controllers, _tag, _index):
        return SimpleNamespace(address="130:0", name="Zene Replug Candidate",
                               full_name="130:0 Zene Replug Candidate:controller",
                               rename=lambda _name: True)

    def refused_rename_candidate(_instance, _controllers, _tag, _index):
        return SimpleNamespace(address="134:0", name="Zene Replug Candidate",
                               full_name="134:0 Zene Replug Candidate:controller",
                               rename=lambda _name: False)

    exhausted_context = {"controller": original}
    exhausted = module.make_restart(SimpleNamespace(tmp="/unused"), [],
                                    exhausted_context, old_address_candidate)()
    refused_context = {"controller": original}
    refused = module.make_restart(SimpleNamespace(tmp="/unused"), [],
                                  refused_context, refused_rename_candidate)()
    return check("replug orchestration refuses exhaustion and rename failure",
                 exhausted is None and exhausted_context["controller"] is original
                 and refused is None and refused_context["controller"] is original,
                 "exhausted=%r refused=%r" % (exhausted, refused))


def probe_renames_candidate():
    # A direct synchronous call - no serve() loop, no deadline, no clock:
    # termination is the already-answered file content, and the
    # exactly-once assertion cannot be raced by scheduling.
    with tempfile.TemporaryDirectory(prefix="midi-reconnect-rename-") as tmp:
        rename_file = os.path.join(tmp, "rename")
        with open(rename_file, "w") as handle:
            handle.write(flows.CONTROLLER)
        probe = RecordingProbe()
        probe_module.serve_rename(probe, rename_file)
        probe_module.serve_rename(probe, rename_file)
        with open(rename_file) as handle:
            answer = handle.read()
    return check("probe promotes the candidate exactly once",
                 probe.names == [flows.CONTROLLER] and answer == "done",
                 "names=%r answer=%r" % (probe.names, answer))


def main():
    results = [delayed_delivery_passes(), immediate_delivery_passes(),
               long_delay_still_arrives(),
               forbidden_before_delayed_fence_is_caught(),
               mode_switch_clean_passes(),
               mode_switch_forbidden_before_fence_is_caught(),
               probe_parses_velocity_stamps(), probe_burst_exactly_once(),
               entry_wires_restart_to_flow_context(),
               replug_orchestration_promotes_distinct_candidate(),
               replug_orchestration_exhaustion_and_rename_failure(),
               probe_renames_candidate()]
    print("=== %s ===" % ("PASS" if all(results) else "FAIL"))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
