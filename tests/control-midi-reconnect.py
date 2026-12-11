#!/usr/bin/env python3
"""ControlMidiReconnect - the registered proof for MIDI controller
auto-reconnection (0.3.0 feature-list row 18, OWNER-31 item 7).

The claim this file exists to check is the one the feature was built for: a
controller that was BOUND and then went away is BOUND AGAIN, without the user
doing anything, when the same device comes back at a new sequencer address.

Nothing here can be proved inside the engine, so every reading is outside it:

  * a REAL external ALSA-sequencer client (tests/midi_reconnect_probe.py, a
    separate process, exactly like a keyboard) is created, and the engine's
    binding to it is read back from the KERNEL's own subscription table
    (`aconnect -l`) as well as from the engine's report;
  * the client is KILLED BY PID - the device being unplugged - and the engine's
    own numbers have to show the loss: the assignment stays, marked not live,
    with the loss counted ONCE;
  * the client is created again under the SAME name at a NEW address (asserted
    different), and the engine has to re-attach by itself: the binding's name
    moves, the kernel's table shows the new subscription, and the project's own
    serialized <midiport inports> carries the new name after a save;
  * MIDI is then PLAYED BY THE RECONNECTED CLIENT and has to arrive: the probe
    sends to SUBSCRIBERS (no destination address), so the kernel delivers it
    ONLY IF the engine's subscription is live again, and the retro-capture
    window counts what arrives;
  * a NEGATIVE CONTROL runs against that: a second client nothing is bound to
    sends the same burst and the engine must receive NOTHING - so "the events
    arrived" cannot be true merely because a client exists;
  * the mode switch is measured in BOTH directions: disarmed, the same
    kill-then-return leaves the binding dead; armed again, it comes back;
  * and the A16 inverse: midi.reconnect_set binds a track's MIDI port, and ONE
    control.undo takes the binding back off.

It reports ctest *Skipped* (exit 77) - never *Passed* - when this host cannot
supply a real MIDI controller (no ALSA-sequencer tooling, or an engine that came
up on the dummy MIDI client), because a test that cannot make its measurement
must not report that it did.

The measurements themselves live in tests/midi_reconnect_flows.py (the Gate 7
split this repository already makes for the socket tests: plumbing here, per-case
evidence there).

Usage: QT_QPA_PLATFORM=offscreen python3 control-midi-reconnect.py <zene-binary>
"""

import os
import subprocess
import sys
import time

from control_socket_harness import (Instance, Problems, Transcript, connect,
                                    finish, wait_ready)

import midi_reconnect_flows as flows

HERE = os.path.dirname(os.path.abspath(__file__))
PROBE = os.path.join(HERE, "midi_reconnect_probe.py")
FIXTURE = os.path.join(HERE, "data", "agent-control-fixture.mmp")

# The engine's name for the ALSA-sequencer client (include/MidiAlsaSeq.h).
SEQUENCER = "ALSA-Sequencer"
CAPTURE_ARM = "midi.retro_capture_arm"


def write_text(path, text):
    with open(path, "w") as handle:
        handle.write(text)


def read_text(path):
    try:
        with open(path) as handle:
            return handle.read().strip()
    except OSError:
        return None


class Controller:
    """One external ALSA-sequencer client, owned by this test."""

    def __init__(self, tmp, name, port_name, tag):
        self.name = name
        self.port_name = port_name
        self.ready_file = os.path.join(tmp, "probe-%s.ready" % tag)
        self.burst_file = os.path.join(tmp, "probe-%s.burst" % tag)
        self.rename_file = os.path.join(tmp, "probe-%s.rename" % tag)
        self.log_path = os.path.join(tmp, "probe-%s.log" % tag)
        self.argv = [sys.executable, PROBE, "--name", name, "--port", port_name,
                     "--ready-file", self.ready_file, "--burst-file", self.burst_file,
                     "--rename-file", self.rename_file]
        self.process = None
        self.client = None
        self.port = None
        self.address = None
        self.full_name = None

    def start(self):
        self.process = subprocess.Popen(self.argv, stdout=open(self.log_path, "wb"),
                                        stderr=subprocess.STDOUT)
        return self.process

    def wait_ready(self, problems, seconds=20.0):
        """Wait for the probe's own report of the address it was given."""
        deadline = time.time() + seconds
        while time.time() < deadline:
            reported = read_text(self.ready_file)
            if reported:
                self.client, self.port = (int(part) for part in reported.split())
                self.address = "%d:%d" % (self.client, self.port)
                self.full_name = "%s %s:%s" % (self.address, self.name, self.port_name)
                return True
            if self.process.poll() is not None:
                problems.add("the external client exited (%s) before it opened a "
                             "port: %s" % (self.process.returncode,
                                           read_text(self.log_path)))
                return False
            time.sleep(0.05)
        problems.add("the external client never reported a port address")
        return False

    def burst(self, count, problems, seconds=10.0, velocity=100):
        """Ask the client to PLAY: it sends `count` note-ons TO SUBSCRIBERS.

        `velocity` is the burst's stamp: the flows give every burst its
        own velocity (101..106) so the captured window's contents say
        which burst an event came from - a mere count cannot tell a
        forbidden burst from the fence burst sent after it. The probe's
        "done" answer still only means the kernel accepted the notes;
        delivery is proved by the stamp's presence in the window.
        """
        write_text(self.burst_file, "go:%d:%d" % (count, velocity))
        deadline = time.time() + seconds
        while time.time() < deadline:
            if read_text(self.burst_file) == "done:%d:%d" % (count, velocity):
                return True
            time.sleep(0.05)
        problems.add("the external client never answered a burst of %d" % count)
        return False

    def kill(self):
        """The device being unplugged: SIGKILL, by this object's OWN pid.

        Never a pattern: `pkill -f` has already matched and killed a lane's own
        build on this box, so the kill names the exact process this test
        started, and its exit code is reported - a kill that did not happen
        makes every measurement meaningless.
        """
        self.process.kill()
        return self.process.wait()

    def rename(self, name):
        pending = self.rename_file + ".pending"
        write_text(pending, name)
        os.replace(pending, self.rename_file)
        deadline = time.time() + 20.0
        while time.time() < deadline:
            if read_text(self.rename_file) == "done":
                self.name = name
                self.full_name = "%s %s:%s" % (self.address, name, self.port_name)
                return True
            if self.process.poll() is not None:
                return False
            time.sleep(0.05)
        return False

    def close(self):
        if self.process is not None and self.process.poll() is None:
            self.process.kill()
            self.process.wait()


class Session:
    """A control client that numbers its own requests and keeps a transcript."""

    def __init__(self, client, transcript):
        self.client = client
        self.transcript = transcript
        self.last = 0

    def call(self, cmd, args=None):
        self.last += 1
        return self.client.call(self.last, cmd, args or {}, transcript=self.transcript)

    def ok(self, cmd, args=None):
        from control_socket_harness import ok_result
        return ok_result(self.call(cmd, args), self.last)


def readable_fixture(instance, full_name):
    """The committed fixture, with ONE track's MIDI port bound to `full_name`.

    A project's instrument track only opens an ALSA-sequencer INPUT port when
    its <midiport> is readable (src/core/midi/MidiPort.cpp: loadSettings ->
    updateMidiPortMode -> applyPortMode), and that same element's `inports` is
    what the engine subscribes to - so this is the user's own record of their
    controller, written where the engine reads it.
    """
    with open(FIXTURE) as handle:
        text = handle.read()
    # WHICH track is bound matters, and it is the SECOND <midiport> in the file.
    # trk-<n> ids resolve over Engine::getSong()->tracks() and nothing else
    # (src/core/ControlEditSupport.cpp, resolveTrack: song-container tracks,
    # numbered by Track::id()), and this fixture's FIRST instrument track - the
    # one named "Jupiter" - lives inside a Beat/Bassline container. Its port is
    # therefore reported by midi.reconnect_status as the port's own display name
    # ("Jupiter", MidiPort being a Model), which midi.reconnect_set cannot
    # address: measured, it refuses with "'Jupiter' is not a track id of the form
    # trk-<n>". The second instrument track is in the song container, so it is
    # the one the surface can name by id - and the A16 inverse measurement below
    # binds a track BY ID.
    first = text.index('readable="0"')
    second = text.index('readable="0"', first + 1)
    bound = (text[:second] + 'readable="1" inports="%s"' % full_name
             + text[second + len('readable="0"'):])
    # Every other <midiport> still opens its input port: a readable port is what
    # makes subscribeReadablePort reach the sequencer at all.
    bound = bound.replace('readable="0"', 'readable="1"')
    path = os.path.join(instance.tmp, "midi-reconnect.mmp")
    write_text(path, bound)
    return path


def host_aconnect():
    """The ALSA-sequencer tool this test reads the kernel's table with, or None."""
    which = subprocess.run(["sh", "-c", "command -v aconnect"],
                           capture_output=True, text=True)
    return which.stdout.strip() or None


def skipped(reason, *instances):
    for instance in instances:
        instance.close()
    print("SKIPPED: %s" % reason)
    sys.exit(77)


def step(name, function, context):
    """Run one measurement, print its problems, and return its result tuple."""
    problems = Problems()
    function(context, problems)
    print("")
    print("%-58s %s"
          % (name, "ok" if not problems else "FAILED (%d)" % len(problems.items)))
    for item in problems.items:
        print("      %s" % item)
    return (name, not problems, problems.items)


def prepare(session, instance, controller):
    """Everything the measurements need, or a 77 exit naming what is missing."""
    running = session.ok(flows.STATUS)
    if not str(running["client"]).startswith(SEQUENCER):
        skipped("the engine is running the %r MIDI client, not the %r one: no "
                "external sequencer client can be bound, and nothing can be noticed "
                "when it goes away" % (running["client"], SEQUENCER), instance)
    # The engine's port inventory is a ONE-SECOND POLL (MidiAlsaSeq::updatePortList),
    # and a project's <midiport inports> is resolved against that list when the
    # project loads: a binding written for a port the client has not listed yet
    # creates no subscription at all. So the controller has to be IN the list
    # before the project that binds it is opened.
    if not flows.wait_for_port(session, controller.full_name, True, flows.POLL):
        skipped("the engine never listed the external client %r: its port inventory "
                "did not move" % controller.full_name, instance)
    path = readable_fixture(instance, controller.full_name)
    opened = session.ok("project.open", {"path": path})
    if opened.get("loaded_with_errors"):
        skipped("the fixture did not load cleanly (%d error(s))"
                % opened.get("error_count", 0), instance)
    session.ok(CAPTURE_ARM)
    return running


def start_controller(instance, controllers, tag):
    """Start one more external client, reusing the controller name."""
    controller = Controller(instance.tmp, flows.CONTROLLER, flows.CONTROLLER_PORT, tag)
    controllers.append(controller)
    controller.start()
    problems = Problems()
    if not controller.wait_ready(problems):
        if controller.process.poll() == 77:
            return None, "this host cannot open an ALSA sequencer at all"
        return None, "the external client did not start: %s" % problems.items
    return controller, None


def start_distinct_replug(old_address, start_candidate):
    """Keep an old-address candidate as a holder; promote a different one."""
    old_client = old_address.split(":", 1)[0]
    for index in range(2):
        candidate = start_candidate(index)
        if candidate is None:
            return None
        if candidate.address.split(":", 1)[0] != old_client:
            return candidate if candidate.rename(flows.CONTROLLER) else None
    return None


def make_restart(instance, controllers, context, make_candidate=None):
    """Build the replug closure `main()` installs as context["restart"].

    One more client under the SAME name (a replug), promoted only on a
    DIFFERENT address - see start_distinct_replug. `make_candidate`
    defaults to starting a real external probe client; the flows unit
    test injects a fake one so the whole orchestration (tag numbering,
    candidate naming, holder retention, context replacement) runs
    deterministically with no sequencer and no clock.
    """
    restarts = {"tag": 0}

    def candidate(index):
        if make_candidate is not None:
            return make_candidate(instance, controllers, restarts["tag"], index)
        probe = Controller(instance.tmp, "Zene Replug Candidate %d" % index,
                           flows.CONTROLLER_PORT,
                           "again%d-%d" % (restarts["tag"], index))
        controllers.append(probe)
        probe.start()
        return probe if probe.wait_ready(Problems()) else None

    def restart():
        restarts["tag"] += 1
        started = start_distinct_replug(context["controller"].address, candidate)
        if started is None:
            print("      could not start a different-address controller")
        else:
            context["controller"] = started
        return started

    return restart


def main():
    if len(sys.argv) != 2:
        print(__doc__)
        return 2
    aconnect = host_aconnect()
    if aconnect is None:
        skipped("no ALSA-sequencer tooling on this host (aconnect=%r): this test "
                "reads the kernel's own subscription table" % aconnect)

    instance = Instance(sys.argv[1])
    transcript = Transcript()
    controllers = []
    results = []
    instance.spawn()
    try:
        client = connect(instance)
        wait_ready(instance, client, transcript)
        session = Session(client, transcript)

        controller, failure = start_controller(instance, controllers, "first")
        if controller is None:
            skipped(failure, instance)
        bystander = Controller(instance.tmp, flows.BYSTANDER, flows.CONTROLLER_PORT,
                               "bystander")
        controllers.append(bystander)
        bystander.start()
        if not bystander.wait_ready(Problems()):
            skipped("the negative-control client did not start", instance)
        def hold():
            holder = Controller(instance.tmp, "Zene Address Holder", "holder", "holder")
            controllers.append(holder)
            holder.start()
            return holder if holder.wait_ready(Problems()) else None

        running = prepare(session, instance, controller)
        print("")
        print("engine     : %r" % running["client"])
        print("controller : %s (%s), unbound control: %s (%s)"
              % (controller.full_name, controller.address, bystander.full_name,
                 bystander.address))

        restart = make_restart(instance, controllers, controller_context)

        context = {"session": session, "instance": instance, "aconnect": aconnect,
                   "controller": controller, "bystander": bystander,
                   "restart": restart, "hold": hold}
        controller_context = context
        results.append(step("the engine attached to the external client",
                            flows.check_attached, context))
        results.append(step("events played through the binding arrive, and only "
                            "through it", flows.check_delivery, context))
        results.append(step("the device is unplugged: the loss is recorded once",
                            flows.check_loss, context))
        results.append(step("the device returns at a NEW address and the engine "
                            "re-attaches", flows.check_reattach, context))
        results.append(step("the restored subscription carries MIDI again",
                            flows.check_delivery_again, context))
        results.append(step("the mode switch, measured in both directions",
                            flows.check_mode_switch, context))
        results.append(step("midi.reconnect_set binds, and ONE control.undo "
                            "removes it", flows.check_inverse, context))
        results.append(step("the instance is still answering afterwards",
                            flows.check_alive, context))
    finally:
        for controller in controllers:
            controller.close()
        instance.close()
    return finish(results)


if __name__ == "__main__":
    sys.exit(main())
