ALREADY-FIXED
new-p16-85: ALREADY-FIXED

# Cluster new-p16-85 - Project data may route MIDI parts outside the 16-channel range

## Verdict

`new-p16-85: ALREADY-FIXED` - the defect the finding describes was real before commit `b49dac66a7` and cannot
occur on this branch. A project `<zone chain="16">` (or any chain outside 0..15) is discarded while the parts
load, so `InstrumentMidiParts::noteOnChannel` can never return a channel the engine cannot address. The finding's
own precondition - "if the generic zone loader accepts a project `<zone>` with `chain="16"` or higher" - is false
here: the loader is handed the parts' channel count and refuses it.

I changed no product code. The only change is a regression test that pins the loader contract, plus its
registration (`tests/fork-sources.txt`).

## Code evidence (read this session)

Current tree:

- `src/core/InstrumentMidiParts.cpp:107` - `m_zones.loadSettings(parent.firstChildElement(QStringLiteral("midiparts")), Channels);`
  The parts load their zone list with `Channels` (16) as the chain count, not the default 64.
- `include/InstrumentMidiParts.h:63` - `static constexpr int Channels = 16;`
- `src/core/RackZones.cpp:255` - `if (!isValidRackZone(zone, chainCount)) { continue; }` inside
  `RackZones::loadSettings`: a zone naming a chain the owner does not have is discarded, never stored.
- `src/core/RackZones.cpp:74-75` - `isValidRackZone`: `if (zone.chain < 0) { return false; } return zone.chain < chainCount;`
- `src/core/InstrumentMidiParts.cpp:54-68` - `noteOnChannel` still returns a stored `part->chain` with no range
  filter (the asymmetry the finding names). It is unreachable: every writer of the parts' zone list is validated
  (below), so no out-of-range chain can be in the list.
- `src/core/InstrumentMidiParts.cpp:80-89` - `channelMask()` keeps its own `channel >= 0 && channel < Channels`
  filter for the channel-wide path (unchanged).

Every writer of `midiParts().zones()`, and why it cannot store an out-of-range chain:

- `src/core/InstrumentMidiParts.cpp:104-108` (project/preset load) - `Channels` (16), so `chain >= 16` is discarded.
- `src/core/ControlCommandsPluginParts.cpp:169-174` (`plugin.midi_part_add`) - `isValidRackZone(zone, InstrumentMidiParts::Channels)`;
  the argument schema also bounds `midi_channel` to 1..16 (`:213`).
- `src/core/ControlCommandsPluginParts.cpp:313-321` (`plugin.midi_part_set`) - same validator; schema at `:350`.
- `src/core/ControlCommandsPluginParts.cpp:234-243` (`plugin.midi_part_remove`) - only drops; its undo re-inserts
  the captured zone, which was validated when it entered.
- `src/core/ControlCommandsPluginParts.cpp:185-190` (add), `:239-243` (remove), `:324-328` (set) - the undo/redo
  closures replay those same validated zones (`addZone`/`insertZone`/`replacePart`).

Before `b49dac66a7` the same loader had no chain check at all, so the defect was real then:

- `git show b49dac66a7^:src/core/RackZones.cpp` (lines 228, 255-260) - the signature was
  `RackZones::loadSettings(const QDomElement&)` - no chain count - and the only checks were the key and velocity
  ranges (`isValidRange`); `zone.chain` was read at `:254` and never compared with anything.
- `git show b49dac66a7 -- src/core/InstrumentMidiParts.cpp` - the fix is exactly one line:
  `m_zones.loadSettings(parent.firstChildElement(QStringLiteral("midiparts")))` ->
  `..., Channels)`.
- `git merge-base --is-ancestor b49dac66a7 HEAD` -> `ANCESTOR_EXIT=0`: the fix is in this branch's history.

Sibling owners of the same list pass their own count, so the shared loader is consistent:
`src/core/Rack.cpp:434` (`chainCount()`), `src/core/InstrumentLayers.cpp:378` (`layerCount() + 1`).

## The test that pins it

`tests/src/core/InstrumentRoutingTestParts2.h:41` - `InstrumentRoutingTest::midiPartsRefuseChannelsOutsideTheRange`
(declared `tests/src/core/InstrumentRoutingTest.cpp:253-255`, included at `:282`; registered in
`tests/fork-sources.txt:820` and, as the whole-tree scope requires, `tests/all-sources.txt:3074`).

It loads a project document with four `<zone>` elements - `chain="16"` (keys 0..127, first), `chain="-1"`
(keys 0..127, second), `chain="15"` (keys 30..40) and `chain="0"` (keys 50..60) - then asserts:

- `zoneCount() == 2`, and the first stored zone is `chain == 15` (`:51-52`): both out-of-range zones are gone,
  the order of the rest is unchanged.
- `noteOnChannel(35, 100, 7) == 15` (`:53`): had the first zone been stored, first-match-wins would have sent
  this note to channel 16 - the defect.
- `noteOnChannel(55, 100, 7) == 0` and `noteOnChannel(90, 100, 7) == 7` (`:54-55`): a claimed key routes, an
  unclaimed key keeps the track's own channel.
- A second document with one `chain="3"` zone replaces the list (`zoneCount() == 1`,
  `noteOnChannel(35, 100, 7) == 3`, `:57-62`): a reload replaces, never accumulates.

Test matrix: normal path (valid parts route - the new slot's 15/0/3 zones and the existing `midiPartsPickChannels`
round trip), failure (chain 16 and -1 discarded), boundary (chain 15 accepted, chain 16 refused), exhaustion
(there is no capacity limit on load; the parts limit `kMaxParts` is a command-side limit and out of this bug's
scope - `InstrumentLayerZonePublishTest` covers it and passes, log 19), reconfiguration (reload with a new list).
Realtime: no product change; the slot calls `noteOnChannel` on the test thread only. Platforms: plain `QDom`
(`setContent(const QString&)` exists in Qt 5 and Qt 6), no new API, no platform-specific path.

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p16-85.r1/logs`. Builds ran from the worktree,
test binaries and ctest from `build/tests`.

- `git merge-base --is-ancestor b49dac66a7 HEAD` -> `ANCESTOR_EXIT=0`
- `git diff b49dac66a7^ b49dac66a7 -- src/core/InstrumentMidiParts.cpp > logs/fix.patch` -> `PATCH_EXIT=0`
  (one-line patch: the `Channels` argument of the parts' `loadSettings` call)
- `cmake --build build --target InstrumentRoutingTest -j4 > 13-build-green-final-layout.log 2>&1` -> `BUILD_EXIT=0`
- `./InstrumentRoutingTest midiPartsRefuseChannelsOutsideTheRange > 14-test-green-final-layout.log 2>&1`
  -> `TEST_EXIT=0` (baseline: the test passes on the current tree)
- `git apply -R --check logs/fix.patch` -> `CHECK_R_EXIT=0`; `git apply -R logs/fix.patch` -> `APPLY_R_EXIT=0`
  (the already-committed product change is removed, nothing else)
- `cmake --build build --target InstrumentRoutingTest -j4 > 15-build-red-final-layout.log 2>&1` -> `BUILD_EXIT=0`
- `./InstrumentRoutingTest midiPartsRefuseChannelsOutsideTheRange > 16-test-red-final-layout.log 2>&1`
  -> `TEST_EXIT=1`: `FAIL!  : InstrumentRoutingTest::midiPartsRefuseChannelsOutsideTheRange() Compared values are
  not the same / Actual (loaded.zones().zoneCount()): 3 / Expected (2): 2 / Loc: [../../tests/src/core/InstrumentRoutingTestParts2.h(51)]`
- `git apply logs/fix.patch` -> `REAPPLY_EXIT=0`; `cmake --build build --target zene InstrumentRoutingTest -j4 > 17-build-green2-final-layout.log 2>&1`
  -> `BUILD_EXIT=0`
- `./InstrumentRoutingTest midiPartsRefuseChannelsOutsideTheRange > 18-test-green2-final-layout.log 2>&1`
  -> `TEST_EXIT=0`
- `ctest -R '^InstrumentRoutingTest$|^RackZonesTest$|^InstrumentLayerZonePublishTest$' --output-on-failure > 19-test-family-final-layout.log 2>&1`
  -> `CTEST_EXIT=0` (3/3 passed)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > 20-gates-final-layout.log 2>&1`
  -> `GATES_EXIT=0`, `RESULT: PASS` (fork-sources, all-sources-reproduce, no-upstream-regression, check-namespace,
  no-tautology, doc-figures, complexity, file-length all PASS)
- `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p16-85 > 21-submit-check.log 2>&1`
  -> `SUBMIT_EXIT=1`: one FAIL, `gates (feature_check.py) - FAIL fork-sources exit 1 | FAIL all-sources-reproduce exit 1`.
  The new header was untracked when log 20 ran, so the recipe could not derive it; after the commit it was derived
  and `tests/all-sources.txt` was missing the entry the recipe emits.
- `tests/all-sources.txt:3074` - the derived entry added in the recipe's own order (after
  `InstrumentRoutingTestParts1.h`); `python3 .../feature_check.py <worktree> > 22-gates-after-all-sources.log 2>&1`
  -> `GATES_EXIT=0`, `RESULT: PASS` (all eight rows PASS).
- `python3 .../submit_check.py <worktree> new-p16-85 > 24-submit-check-after-doc-commit.log 2>&1`
  -> `SUBMIT_EXIT=0`, `RESULT: PASS - submit` (five checks PASS; the same run before the registration fix,
  log 21, was `SUBMIT_EXIT=1`, and log 23 is the run after it).

Logs 01-12 are the same cycle before the test moved: the first version of the slot lived inside
`tests/src/core/InstrumentRoutingTestParts1.h`, and `12-gates.log` shows that file crossing the 500-code-line
ratchet (`FAIL  file-length  NEW: new file over 500 lines: tests/src/core/InstrumentRoutingTestParts1.h (513)`).
`tests/file-length-baseline.tsv` was not touched; the slot moved to the new `InstrumentRoutingTestParts2.h`
(the `RackMacrosTestParts1.h` / `RackMacrosTestParts2.h` split already used in this area) and
`tests/fork-sources.txt:820` registers it. The red/green cycle above (logs 13-19) was re-run on that final layout.

## Self-check

### The regression test FAILS with your product change reverted and PASSES with it (exit codes)

No product file is changed in this job; the product change under test is the already-committed `b49dac66a7`.
`logs/fix.patch` is that commit's only product hunk (`git diff b49dac66a7^ b49dac66a7 -- src/core/InstrumentMidiParts.cpp`).
Reversed (`git apply -R`, `APPLY_R_EXIT=0`), rebuilt (`BUILD_EXIT=0`, log 15) and run: `TEST_EXIT=1` (log 16,
`zoneCount` 3 vs 2 at `InstrumentRoutingTestParts2.h(51)`). Re-applied (`REAPPLY_EXIT=0`), rebuilt (`BUILD_EXIT=0`,
log 17) and run: `TEST_EXIT=0` (log 18). The same pair was observed twice: logs 04/06 for the first layout and
logs 16/18 for the final one.

### The test is deterministic: no wall-clock timing, sleeps or races

Two fixed XML strings, injected chain values `16`, `-1`, `15`, `0`, `3`, direct reads of `zoneCount()`,
`zone(0)->chain` and `noteOnChannel(key, velocity, fallback)`. No thread, no clock, no file, no event loop
dependency; the fixture is the existing `QTEST_GUILESS_MAIN` one that already ran the parts slots.

### The fix is at the cause and complete: every caller and sibling checked

The cause was the loader, and it is guarded for all three owners of this zone list: `Rack.cpp:434`
(`chainCount()`), `InstrumentLayers.cpp:378` (`layerCount() + 1`), `InstrumentMidiParts.cpp:107` (`Channels`).
For the parts specifically, every writer was checked (load, `plugin.midi_part_add`, `plugin.midi_part_set`,
`plugin.midi_part_remove` and the three undo/redo closures) and each either validates through
`isValidRackZone(zone, InstrumentMidiParts::Channels)` or replays a zone that was validated when it entered.
The note path's missing filter is therefore unreachable; adding one would be an observable no-op and no test
could fail without it, so this job does not add it. `channelMask()` keeps its filter for the channel-wide path.

### No collateral damage: old projects and saved data still load as before

Valid parts (chain 0..15, including the boundary 15) load with the same order and the same first-match-wins
routing; the only zones now refused are chains outside 0..15, which could never be sent on a MIDI channel.
No product file was modified, so no other caller or limit can be affected. The existing slots
`midiPartsPickChannels` (save/load round trip, clear) and `midiPartsForgetChannelAfterClear` still pass in the
same binary, and the family run `RackZonesTest`, `InstrumentRoutingTest`, `InstrumentLayerZonePublishTest` is
3/3 passed (`CTEST_EXIT=0`, log 19). Undo, commands, `ControlCommandsSnapshot` and the audio thread are untouched.

### If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code that shows it

`src/core/InstrumentMidiParts.cpp:107` passes `Channels` to `RackZones::loadSettings`; `src/core/RackZones.cpp:255`
discards a zone through `isValidRackZone`, whose chain rule is `src/core/RackZones.cpp:74-75`. The pre-fix code is
shown by `git show b49dac66a7^:src/core/RackZones.cpp` (no chain count, range checks only) and the fix is an
ancestor of `HEAD` (`git merge-base --is-ancestor b49dac66a7 HEAD` -> `0`).

### Sibling commands in the command files you changed

None: this job changes no command file, so there are no sibling commands to reconcile. `plugin.midi_parts`,
`plugin.midi_part_add`, `plugin.midi_part_remove` and `plugin.midi_part_set` were read, not changed.

### Other completion-check items

- Registration: `tests/src/core/InstrumentRoutingTestParts2.h` is in `tests/fork-sources.txt` (line 820) and in
  `tests/all-sources.txt` (line 3074), both in the order their header recipes emit and both files still end with a
  newline; no product file and no upstream-inherited file changed, so `tests/upstream-modifications.txt` is
  unchanged. `fork-sources` and `all-sources-reproduce` gates PASS (`GATES_EXIT=0`, log 22).
- Undo: nothing added; the parts' three commands keep their recorded steps. No new control command, so
  `ControlCommandsSnapshot` does not move.
- Realtime: no product change, and the test's `noteOnChannel` calls run on the test thread; nothing added to the
  audio path allocates, locks, waits or logs.
- Not run, stated: the whole test suite (no product code changed) and TSan (does not run on this box).

## Other findings

- `src/core/InstrumentMidiParts.cpp:65` returns a zone's `chain` unfiltered while `channelMask()`
  (`:80-89`) filters. No reachable producer exists today (the load and both mutating writers validate; the
  removal only drops), so it is a latent robustness gap, not a defect. Listed here, not fixed: a filter there
  cannot be covered by a test that fails without it unless a caller bypasses validation, which would be a
  different finding.
- `InstrumentLayerZonePublishTest` needs a loadable instrument plugin. It was Not Run in this build tree until
  `cmake --build build --target audiofileprocessor` (`BUILD_EXIT=0`, log 10); with the plugin built it passes
  (log 19). Environment prerequisite, not a code defect.
- `tests/src/core/InstrumentRoutingTestParts1.h` is close enough to the ratchet that this one slot, inserted
  there, was reported over it (`log 12`: 513 code lines). Not a defect; a note that the next fixture method in
  this area belongs in `InstrumentRoutingTestParts2.h`.
