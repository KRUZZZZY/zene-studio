FALSE-POSITIVE

## The finding

`new-p21-54`: "rack.layer_zone_add undo removes the last zone, not necessarily the zone it added"
(`src/core/ControlCommandsRackLayers.cpp:302`), claimed symptom: *"layer_zone_add followed by another zone mutation
before undo; the wrong zone is deleted"*.

## Decision

The described symptom does not occur on this branch, and the code it points at is the deliberate shape the
command family shares: the undo step drops the zone **the command appended** by dropping the last zone, guarded by
the count taken immediately before the append. That is the same zone, because every zone mutation the product can
make is itself one journal step and `ProjectJournal::undo()` pops exactly **one** step, newest first (LIFO). The
"another zone mutation before undo" of the finding is a step above the add, so it is undone *before* the add's step
runs, and the add's step therefore sees exactly the list its own append left.

## Code evidence (file:line)

| Claim | Evidence |
| --- | --- |
| `addZone` only ever appends, and the index it returns is `zoneCount()-1` | `src/core/RackZones.cpp:114-124` (`m_zones.push_back`, `return zoneCount() - 1`) |
| `before` is taken immediately before that append, and the undo drops the last zone only while the list is longer than `before` | `src/core/ControlCommandsRackLayers.cpp:298-306` |
| Undo is one step, LIFO: `undo()` pops one step, runs its actions in reverse push order, and passes a step over only when it restored nothing *and* carried no action (an action step always sets `did`) | `src/core/ProjectJournal.cpp:136-176` (action loop 158-169; skip at 170) |
| The sibling zone removal's undo re-inserts the captured zone **at its own index**, so a removal undone before the add leaves the added zone last again | `src/core/ControlCommandsRackLayers.cpp:355-359` |
| `rack.layer_zone_set`'s undo writes the previous ranges back **at the same index**; it never changes the count | `src/core/ControlCommandsRackLayers.cpp:433-439` |
| `rack.layer_add`'s undo is `removeLayer(index)`, which drops only the zones naming the added chain and slides the later ones down (`zonesWithout`), the exact inverse of the append | `src/core/ControlCommandsRackLayers.cpp:175-183`, `src/core/InstrumentLayers.cpp:262-281`, `src/core/InstrumentLayers.cpp:309-320` |
| `rack.layer_remove`'s undo re-creates the layer and re-assigns the whole captured zone list (`insertLayer` + `assign`) | `src/core/ControlCommandsRackLayers.cpp:250-259`, `src/core/InstrumentLayers.cpp:244-260` |
| The two siblings of the same shape are identical and deliberate (their comment states the reason: a later edit to another zone must not make the undo eat a zone nobody asked about) | `src/core/ControlCommandsRackZones.cpp:141-162`, `src/core/ControlCommandsPluginParts.cpp:186-190` |

The layer rack's zone list has no writer outside that family: a `src/` search for `zones().addZone`,
`zones().insertZone`, `zones().removeZone`, `zones().assign`, `zones().clear` and `zones().reindexChains` returns
only `src/core/ControlCommandsRackLayers.cpp` (plus each command's exact inverse shown above) and
`src/core/InstrumentLayers.cpp`'s own layer add/remove/load paths, which are the two commands listed in the table.
So there is no product path that appends a layer zone without a step of its own, which is what the finding's
"when" would need.

## Evidence from the running product

The exact sequence of the finding, driven against the real `zene` binary over its control socket (scratch driver,
not committed: `logs/drive-zone-undo.py`). Every step reads the zone list back with `rack.layers`.

```
$ cd /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-54
$ QT_QPA_PLATFORM=offscreen python3 /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-54.r1/logs/drive-zone-undo.py \
      > /home/kruzzzzy/.config/kads/zene/state/runs/new-p21-54.r1/logs/drive-zone-undo.log 2>&1
EXIT=0
```

```
track trk-9
added A -> zone-0
added B -> zone-1
after add A 60..70 and B 80..90            [(0, 60, 70, 'layer-0'), (1, 80, 90, 'layer-0')]
after remove zone-0 (A)                    [(0, 80, 90, 'layer-0')]
after undo 1                               [(0, 60, 70, 'layer-0'), (1, 80, 90, 'layer-0')]
ok   undo 1 (the removal of A): [(0, 60, 70, 'layer-0'), (1, 80, 90, 'layer-0')]
after undo 2                               [(0, 60, 70, 'layer-0')]
ok   undo 2 (the add of B) - B must go: [(0, 60, 70, 'layer-0')]
after undo 3                               []
ok   undo 3 (the add of A) - A must go: []
after add C 40..50                         [(0, 40, 50, 'layer-0')]
after set zone-0 to 10..20                 [(0, 10, 20, 'layer-0')]
after undo 4                               [(0, 40, 50, 'layer-0')]
ok   undo 4 (the set) - C must be back at 40..50: [(0, 40, 50, 'layer-0')]
after undo 5                               []
ok   undo 5 (the add of C) - C must go: []
loadable instruments: []
no loadable instrument: the layer-1 variant cannot run here
layer_zone_add on layer-5: ok=False kind=invalid_args
ok   a refused add leaves the zone list alone: []
layer_zone_remove zone-9: ok=False kind=not_found
undo depth: 1 -> 2 after one layer_zone_add
ok   rack.layer_zone_add is ONE undo step: 1
ok   control.undo takes exactly that one step back: 1
ok   the zone it added is the one it took back: []
after add D 30..35                         [(0, 30, 35, 'layer-0')]
after undo 6                               []
ok   undo 6 (the add of D): []
after redo 1                               [(0, 30, 35, 'layer-0')]
ok   redo 1 (the add of D) - D is back, last: [(0, 30, 35, 'layer-0')]

=== PASS ===
```

Two zone adds, then a removal between them and the undo: the removal comes back first, then the add of B removes
**B** and the add of A removes **A** — the zone each command appended, in each case the one at the end of the list
at the moment its own step runs. A `layer_zone_set` in between behaves the same way. `rack.layer_zone_add` is one
undo step (depth +1) and the undo takes exactly that step back.

## Test matrix

- normal path — add, add, remove, undo x3, redo: driven, PASS (transcript above).
- failure path — `rack.layer_zone_add` on a layer the track does not have is refused `invalid_args` and appends
  nothing; `rack.layer_zone_remove` of a missing zone is refused `not_found`: driven, PASS.
- exhaustion / one-step property — `control.undo_depth` grows by exactly 1 per add and returns: driven, PASS.
- reconfiguration — the layer-1 variant (`zone.chain != 0`, `rack.layer_remove` in between) could not be driven
  on this box: this build exposes no loadable instrument, so `rack.layer_add` (which needs a device id) cannot
  run. The same condition makes the existing in-tree layer tests `QSKIP`
  (`tests/src/core/InstrumentLayersCommandsTest.cpp:297`). The handler and the undo closure are the same code for
  any `chain` value (`src/core/ControlCommandsRackLayers.cpp:292-306` takes `zone.chain` from the args and never
  branches on it); the layer-remove sibling's inverse is cited above instead.
- audio thread — no product change, so nothing new runs anywhere; the undo closures are control-thread only
  (they resolve the track by id and edit the rack through `RackZones::edit`'s model-change guard).
- supported platforms — no product change; nothing to port.

I also started the same sequence as a temporary QtTest case in
`tests/src/core/InstrumentLayersCommandsTest.cpp`, built it and ran it; it failed on the fixture, not on the
product:

```
$ cmake --build build --target InstrumentLayersCommandsTest -j4 > <logs>/build-2-exp.log 2>&1
EXIT=0
$ cd build/tests && ./InstrumentLayersCommandsTest experimentZoneAddUndoAfterALaterMutation > <logs>/test-1-exp.log 2>&1
EXIT=1
FAIL!  : ...experimentZoneAddUndoAfterALaterMutation() '!device.isEmpty()' returned FALSE. (no loadable instrument)
```

That temporary case was reverted (`tests/src/core/InstrumentLayersCommandsTest.cpp` is back at HEAD), which is why
there is no test change in this commit: a test that pins an already-correct behaviour would pass with and without
any change, and the brief calls such a test a wrong test. The evidence for this verdict is the code above and the
product transcript.

## Self-check

- **The regression test FAILS with your product change reverted and PASSES with it.** No product change and no
  regression test: the verdict is not a fix. The behaviour the finding describes is disproved by the product
  transcript above (`EXIT=0`, every `ok` line) and by the code references.
- **The test is deterministic.** No test was added. The transcript driver is deterministic: it reads the state
  back after every command, and the only waits are the socket harness's bounded readiness/answer waits
  (`tests/control_socket_harness.py`), never a sleep in the assertions.
- **The fix is at the cause and complete: every caller and sibling checked.** There is no fix. I checked all five
  writers of a layer rack's zone list (`rack.layer_zone_add`, `layer_zone_remove`, `layer_zone_set`,
  `rack.layer_add`, `rack.layer_remove`) and both commands with the same append-and-count shape
  (`rack.zone_add`, `plugin.midi_part_add`); all use the same shape and all are consistent with the journal's
  one-step LIFO undo (`src/core/ProjectJournal.cpp:136-176`). Nothing was changed, so nothing can drift.
- **No collateral damage.** No file under `src/`, `include/` or `plugins/` changed; old projects load exactly as
  before (the `<zone>` persistence is untouched, `src/core/RackZones.cpp:208-226` unchanged), and no limit or check was
  added.
- **If your verdict is FALSE-POSITIVE: the code (file:line) or the intended contract that shows it.**
  `src/core/RackZones.cpp:114-124` (append only), `src/core/ControlCommandsRackLayers.cpp:298-306` (the count is
  taken before that append), `src/core/ProjectJournal.cpp:136-176` (undo pops one step, LIFO), and the exact
  inverses at `src/core/ControlCommandsRackLayers.cpp:355-359`, `:433-439`, `:175-183`, `:250-259`. The product
  transcript at `logs/drive-zone-undo.log` shows the finding's own sequence removing exactly the added zone.

## Other findings

- The step identifies its zone by *position*, not by identity. If a future path ever appended a layer zone
  without a journal step (no product path does today), the undo would drop the newest zone rather than the
  appended one, and if the list shrank the `zoneCount() > before` guard would make the undo a no-op. That is a
  property of the shared shape (`rack.zone_add`, `plugin.midi_part_add` too), not a defect reachable today, and a
  change to it here would alter no reachable behaviour, so it is reported rather than changed.
- This build has no loadable instrument, so every layer-1 case in
  `tests/src/core/InstrumentLayersCommandsTest.cpp` skips in this environment (pre-existing, unrelated).
