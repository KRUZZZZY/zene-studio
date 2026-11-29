FALSE-POSITIVE

# gui-1129: "Clock Source selects MIDI inputs; master is a separate control"

The sweep expected Edit > MIDI Clock > Clock Source to offer an internal (master) choice and the status line to
change to master/following when a source is picked. That is not the contract. Clock Source is the
follower's input selector only; master/slave mode are the separate Send Clock / Follow External Clock items.
No product change was made, so there is no regression test and no screenshot.

## Evidence (code read this session)

- `src/gui/MidiClockMenu.cpp:62-74` - `readableClockPorts()` fills the submenu from `midi.device_list`
  `readable` ports, and its comment says that is the vocabulary `clock.slave_set`'s `source_port` is spelled in.
- `src/gui/MidiClockMenu.cpp:76-98` - `addSourceItem` documents that choosing a port changes the source
  "WITHOUT touching the mode", and reads the current `slave.enabled` back and passes it unchanged to
  `clock.slave_set`. So System:Timer changing nothing in the status line is the specified behaviour.
- `src/gui/MidiClockMenu.cpp:186-189,199,208-211` - the master is the separate `Send Clock` action on
  `clock.master_set`; `Follow External Clock` / `Follow Its Tempo` are the slave switches (`:212-219`).
- `src/gui/MidiClockMenu.cpp:160-181` - the status line is `Clock <sending|not sending>, <following...>` and is
  driven by those mode flags, so "Clock not sending, not following" after picking a source is correct.
- `src/core/ControlCommandsClock.cpp:300-311` - `clock.slave_set` `source_port` "names the readable client port to
  follow ... (Edit > MIDI Clock > Clock Source offers the same list)"; no internal-master source exists in the
  command vocabulary, and the GUI must not offer a source the engine would refuse.
- `tests/src/gui/MidiClockMenuTest.cpp:29-30` - the existing test contract: Clock Source "lists what
  midi.device_list lists, choosing an entry drives clock.slave_set, and it never changes the follower's mode by
  itself".
- `data/manual/index.html:840-842` - "Clock Source there chooses which input drives the follower - Any Input or
  one of the readable MIDI ports".
- `tests/midi-clock-docs-gate.py:5` - gate that pins "Clock Source picks the follower's input".

Making Clock Source switch master/slave mode would contradict all of the above and the "never changes the
mode" test, and would add a new meaning to `clock.slave_set`; the tester's expected outcome was wrong
(Luna's own doubt is borne out). Because "the owner's expected use says otherwise", the alternative would be a
design decision (an internal-master entry that sets `clock.master_set`), which I did not make: the written
contract, test and manual all say the opposite. If the owner wants that, it is a feature request, not this bug.

## Commands

No build or test was run; the verdict rests on code reading only (unverified by execution:
`MidiClockMenuTest` was not run this session).

## Self-check

- Verdict is FALSE-POSITIVE with file:line citations above; no code changed, so no RED/GREEN, gates or
  GUI screenshot apply.

## Other findings

None.

Delegation: none - no build or test run was needed for a FALSE-POSITIVE read-only verdict, and the reading was
a handful of targeted reads smaller than writing a request.
