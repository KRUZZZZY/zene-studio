#!/usr/bin/env python3
"""midi_reconnect_flows_test - the delivery readings of ControlMidiReconnect,
driven deterministically, with no sequencer and no engine binary.

The registered ControlMidiReconnect proof plays notes through a real ALSA
subscription and then reads how many the engine captured. The events are
captured on MidiAlsaSeq's receive thread (an IdlePriority QThread,
src/core/midi/MidiAlsaSeq.cpp run()), while the probe's "done" file only
means the notes were handed to the kernel - so a reading taken at that
instant races the receive thread, and under load the delayed thread made
the proof fail on a healthy engine.

This file replaces that race with a latch: the fake session below advances
its captured count only after a fixed number of status reads since a
burst, which is exactly "the receive thread was scheduled late", with no
wall-clock dependence on the outcome. The old immediate reading fails the
delayed cases; the bounded wait passes them, and the fence after the
unbound client's burst still catches a client that delivered when it
should not have.

Usage: python3 midi_reconnect_flows_test.py   (exit 0 only when all pass)
"""

import sys

import midi_reconnect_flows as flows
from control_socket_harness import Problems


class FakeSession:
    """A control session whose capture count arrives in arrears.

    `queue()` records a burst the probe has sent; the count only moves
    after `delay` further status reads, however long they take - the
    delayed receive thread, modelled by read count instead of time.
    """

    def __init__(self, delay):
        self.last = 0
        self.delay = delay
        self.count = 0
        self.pending = 0
        self.reads_left = 0

    def queue(self, events):
        self.pending += events
        self.reads_left = self.delay

    def read_count(self):
        if self.pending and self.reads_left > 0:
            self.reads_left -= 1
            if self.reads_left > 0:
                return self.count
        self.count += self.pending
        self.pending = 0
        return self.count

    def call(self, cmd, args=None):
        self.last += 1
        result = {"events_buffered": self.read_count()}
        return {"id": self.last, "ok": True, "result": result}


class FakeController:
    """A probe stand-in: burst() queues its notes with the fake session."""

    def __init__(self, session, delivers):
        self.session = session
        self.delivers = delivers

    def burst(self, count, problems):
        if self.delivers:
            self.session.queue(count)
        return True


def delivery_context(delay, bystander_delivers):
    session = FakeSession(delay)
    context = {"session": session,
               "controller": FakeController(session, True),
               "bystander": FakeController(session, bystander_delivers)}
    return context


def check(name, condition, evidence):
    print("%-46s %s" % (name, "ok" if condition else "FAILED"))
    if not condition:
        print("      %s" % evidence)
    return condition


def delayed_delivery_passes():
    context = delivery_context(delay=3, bystander_delivers=False)
    problems = Problems()
    flows.check_delivery(context, problems)
    again = Problems()
    flows.check_delivery_again(context, again)
    return check("delayed delivery arrives through the binding",
                 not problems and not again,
                 "%r %r" % (problems.items, again.items))


def immediate_delivery_passes():
    context = delivery_context(delay=0, bystander_delivers=False)
    problems = Problems()
    flows.check_delivery(context, problems)
    return check("immediate delivery still passes",
                 not problems, "%r" % (problems.items,))


def erroneous_bystander_is_caught():
    context = delivery_context(delay=3, bystander_delivers=True)
    problems = Problems()
    flows.check_delivery(context, problems)
    caught = any("fence" in item for item in problems.items)
    return check("an unbound client that delivered is caught",
                 caught, "%r" % (problems.items,))


def silent_binding_fails_within_the_bound():
    context = delivery_context(delay=3, bystander_delivers=False)
    context["controller"] = FakeController(context["session"], False)
    saved = flows.POLL
    flows.POLL = 0.5
    try:
        problems = Problems()
        flows.check_delivery_again(context, problems)
    finally:
        flows.POLL = saved
    return check("a burst that never arrives fails, boundedly",
                 bool(problems.items), "no problem was recorded")


def main():
    results = [delayed_delivery_passes(), immediate_delivery_passes(),
               erroneous_bystander_is_caught(),
               silent_binding_fails_within_the_bound()]
    print("=== %s ===" % ("PASS" if all(results) else "FAIL"))
    return 0 if all(results) else 1


if __name__ == "__main__":
    sys.exit(main())
