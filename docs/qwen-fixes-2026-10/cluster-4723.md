ALREADY-FIXED

# Cluster 4723: chain preset reader ignores its declared device count

Finding (`src/core/ControlChainPresetSupport.cpp:235`, historical): the writer records a
`devices` count but the reader never checks it against the `<device>` elements it parsed, so a
document that declares `devices="2"` but carries one device is accepted and applied as a
one-device chain.

## Verdict: ALREADY-FIXED on this branch

- The count is written at `src/core/ControlChainPresetSupport.cpp:264`
  (`root.setAttribute("devices", devices.size())`) and is enforced when reading:
  `controlReadChainPreset` (`:284`) calls `checkDeclaredDeviceCount` at `:310`, before it
  walks any `<device>` element.
- `checkDeclaredDeviceCount` (`src/core/ControlChainPresetSupport.cpp:89-113`) refuses a
  missing / non-numeric / negative attribute (`:93-98`) and a count that differs from the
  number of `<device>` children (`:105-111`), typed `ControlErrorKind::InvalidArgs`. The
  message is `"%1 declares %2 devices but contains %3"`, i.e. the exact case in the finding.
  The count loop (`:99-104`) uses the same `firstChildElement("device")` /
  `nextSiblingElement("device")` traversal the reader uses (`:321-322`), so "declared" and
  "parsed" cannot diverge by construction.
- One reader, four callers, all of them gated: `chain.list` path
  `src/core/ControlCommandsChain.cpp:225`, `chain.apply` path `:97`,
  `chain.rename` path `src/core/ControlCommandsChainEdit.cpp:265` and `:79`. There is no
  second parser of the `.zcp` document (`fff grep` for `zenechainpreset`, `.zcp`,
  `chainpresets` finds only this file, its header, the command files that call it, and the
  tests).
- History: the validation landed in `9c7a95196e` and was split into the helper by
  `09ca261883` to keep `controlReadChainPreset` inside the CCN-10 ratchet.
  `git merge-base --is-ancestor 9c7a95196e HEAD` and
  `git merge-base --is-ancestor 09ca261883 HEAD` both exit 0, so both are on this branch.
  The earlier closure is recorded in
  `docs/bunny-fixes-2026-10-05/presets/takeover.md:60` ("Verdict: FIXED (repair landed in
  `9c7a95196`; its gate-compliance half is `09ca26188`)").
- The regression already exists and covers the finding's own numbers:
  `tests/src/core/ControlChainPresetTest.cpp:400-427`,
  `aPresetRefusesADamagedDeviceCount`, data rows `2`, `0`, `-1`, `invalid`, `missing`. Row
  `2` builds a one-device document with `controlChainPresetDocument` and rewrites the
  attribute to `devices="2"` (`:414-417`), then requires `controlReadChainPreset` to fail
  with `InvalidArgs` (`:425-426`) - the finding's "declares devices=2 but contains one
  device" scenario exactly.

No product code was changed by this job: `git diff` is empty, and the branch's only new
content is this report.

## Red/green proof that the guard is load-bearing

There is no product diff to reverse (the fix landed earlier), so step 4b was run in the
reverse direction, the way `cluster-new-p16-134` did it: the guard was disabled in place,
the test rebuilt and run (RED), then the line restored and the test rebuilt and run (GREEN).

- Disabled line: `if (!checkDeclaredDeviceCount(root, path, error)) { return false; }` at
  `src/core/ControlChainPresetSupport.cpp:310` became
  `if (false && !checkDeclaredDeviceCount(root, path, error)) { return false; }`
  (`git diff --stat` showed 1 file, 1 insertion, 1 deletion).
- RED: `test-2-red-guard-removed.log` EXIT=8 - all five rows fail at
  `ControlChainPresetTest.cpp:425` with `FAIL! : ...(2) '!read' returned FALSE`,
  `...(0)`, `...(-1)`, `...(invalid)`, `...(missing)`; totals `17 passed, 5 failed, 4
  skipped`.
- Restored: the edit was reversed by hand, `git diff --stat` printed nothing (clean tree).
- GREEN: `test-3-green-restored.log` EXIT=0, `100% tests passed out of 1`.

So the test fails without the guard and passes with it, on this exact tree.

## Test matrix

| Case | Covered by | Result this session |
|---|---|---|
| Normal path: count equals the devices present, order and state preserved | `aPresetKeepsEveryDeviceInOrderWithItsOwnIdentity` (`test-1-green-baseline.log`, `test-3-green-restored.log`, both EXIT=0) | PASS |
| Failure: declared count differs from the elements parsed (`2` vs 1) | `aPresetRefusesADamagedDeviceCount(2)` (`test-2-red-guard-removed.log` line 18) | PASS with the guard, FAIL (reads the one-device document) without it |
| Failure: declared `0` / `-1` / `invalid` / attribute missing | `aPresetRefusesADamagedDeviceCount(0, -1, invalid, missing)` (same log, lines 20-28) | PASS with the guard, FAIL without it |
| Exhaustion: oversized document refused before parsing | `fileReaderRefusesOversizedFiles` (`test-1-green-baseline.log`) | PASS |
| Empty document: `devices="0"` with no devices is still a valid empty preset | `aVersionlessEmptyPresetCannotClearAChain` (`ControlChainPresetTest.cpp:466-486`) | PASS |
| Reconfiguration: no configuration, clock or generation value is involved; the reader is a pure file-to-struct function | `controlReadChainPreset` has no state beyond its arguments (`src/core/ControlChainPresetSupport.cpp:284-347`) | Not applicable |
| Audio thread: `controlReadChainPreset` runs in the control-command handler, never in `process`/`play`; this job added no code there | the `chain.*` handlers in `src/core/ControlCommandsChain.cpp` / `ControlCommandsChainEdit.cpp` | No product change, nothing added |
| Supported platforms: no new code this session; the existing helper is plain `QDomDocument`/`QString` (Qt 5.15 and Qt 6), no POSIX path assumption | `build-1.log`, `build-4-family.log` (GCC, Qt 6.12, Linux) | Builds clean |

## Commands and exit codes

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/4723.r1/logs/`.

| Step | Command | EXIT |
|---|---|---|
| Build the test (baseline tree) | `cmake --build build --target ControlChainPresetTest -j4 > .../build-1.log 2>&1; echo EXIT=$?` | 0 |
| GREEN baseline, whole test binary | `cd build/tests && ctest -R '^ControlChainPresetTest$' --output-on-failure > .../test-1-green-baseline.log 2>&1` | 0 (`100% tests passed out of 1`) |
| Disable the guard at `:310` (edit, saved line kept for restore) | `git diff --stat` | 1 file changed, 1 insertion(+), 1 deletion(-) |
| Rebuild with the guard disabled | `cmake --build build --target ControlChainPresetTest -j4 > .../build-2-mutant.log 2>&1; echo EXIT=$?` | 0 |
| RED: test with the guard disabled | `cd build/tests && ctest -R '^ControlChainPresetTest$' --output-on-failure > .../test-2-red-guard-removed.log 2>&1` | 8 (5 rows of `aPresetRefusesADamagedDeviceCount` FAIL at `ControlChainPresetTest.cpp:425`) |
| Restore the guard line | `git diff --stat` | empty (tree clean) |
| Rebuild after restore | `cmake --build build --target ControlChainPresetTest -j4 > .../build-3-restored.log 2>&1; echo EXIT=$?` | 0 |
| GREEN after restore | `cd build/tests && ctest -R '^ControlChainPresetTest$' --output-on-failure > .../test-3-green-restored.log 2>&1` | 0 |
| Family build (`zene`, the GUI chain menu test, the chain preset test) | `cmake --build build --target zene ChainPresetMenuTest ControlChainPresetTest -j4 > .../build-4-family.log 2>&1` | 0 |
| Family ctest, all three registered chain-preset tests | `cd build/tests && ctest -R '^(ControlChainPresetTest|ChainPresetMenuTest|ControlChainPresets)$' --output-on-failure > .../test-4-family.log 2>&1` | 8 (2 of 3 passed; `ControlChainPresets` fails on this build's missing LADSPA host, see Other findings) |
| Family ctest, the two in-process tests | `cd build/tests && ctest -R '^(ControlChainPresetTest|ChainPresetMenuTest)$' --output-on-failure > .../test-5-family-production.log 2>&1` | 0 (`100% tests passed out of 2`) |
| Registered chain-preset tests present | `cd build/tests && ctest -N -R 'ChainPreset\|ChainPresets' > .../ctest-list-chain.log 2>&1` | 0 (`ControlChainPresetTest`, `ChainPresetMenuTest`, `ControlChainPresets`) |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > .../gates-1.log 2>&1; echo EXIT=$?` | 0, `RESULT: PASS` (all 8 rows PASS; `complexity`/`file-length` report "no new item in your files") |

## Self-check

The five ASKs `submit_check.py 4723` prints (`submit-1.log`, EXIT=0, `RESULT: PASS`), quoted and
answered:

1. ASK: *"The regression test FAILS with your product change reverted and PASSES with it (exit
   codes)."* There is no product change in this commit to revert, so the guard itself was
   disabled at `:310` (`if (false && !checkDeclaredDeviceCount(...))`, `git diff --stat` 1
   insertion / 1 deletion). RED `test-2-red-guard-removed.log` EXIT=8, five rows fail at
   `ControlChainPresetTest.cpp:425`; GREEN `test-3-green-restored.log` EXIT=0 after the line
   was restored (`git diff --stat` empty). The same test also passes on the untouched tree
   (`test-1-green-baseline.log`, EXIT=0).
2. ASK: *"The test is deterministic: no wall-clock timing, sleeps or races (name the seam or
   injected values it uses)."* It has no clock, sleep, thread, socket or audio engine. The seam
   is the document itself: a fixed `QDomDocument` built by `controlChainPresetDocument`, one
   attribute injected (`setAttribute("devices", "2")` at `ControlChainPresetTest.cpp:417`),
   written to the user preset dir, read back synchronously and removed (`:413-425`). The result
   is a pure function of those bytes.
3. ASK: *"The fix is at the cause and complete: every caller and sibling of what you changed
   was checked and stays consistent."* The cause is the reader ignoring `devices`; the guard
   sits in the single reader (`:310`), and all four call sites reach it through
   `controlReadChainPreset` (`ControlCommandsChain.cpp:97,225`,
   `ControlCommandsChainEdit.cpp:79,265`). Siblings checked: the writer's count is
   `devices.size()` at `:264`, and the devices it writes are validated by
   `controlChainPresetIdentity` in `captureDevices` (`ControlCommandsChain.cpp:112-113`)
   before the document is built, so a preset this build saves always satisfies the guard;
   `chain.rename` re-reads the renamed file through the same reader (`:265`) and inherits the
   check. This job changed no product code, so nothing else can have drifted.
4. ASK: *"No collateral damage: old projects and saved data still load as before, and any limit
   or check you added does not hit other callers that legitimately exceed it."* No product file
   is touched by this commit (`git diff` empty). Every preset this build writes declares
   exactly the number of `<device>` elements it contains, and empty presets (`devices="0"`)
   remain valid (`aVersionlessEmptyPresetCannotClearAChain`, `:466-486`, PASS in
   `test-1-green-baseline.log`). No limit or check was added, so no other caller can newly
   exceed one.
5. ASK: *"If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
   intended contract that shows it."* `src/core/ControlChainPresetSupport.cpp:89-113` (the
   guard), `:310` (its call in `controlReadChainPreset`), `:264` (the writer's attribute),
   `tests/src/core/ControlChainPresetTest.cpp:400-427` (the regression),
   `docs/bunny-fixes-2026-10-05/presets/takeover.md:60` (the earlier recorded closure), and
   `git merge-base --is-ancestor 9c7a95196e HEAD` / `09ca261883 HEAD`, both EXIT=0.

Additional checks beyond the ASKs:

- **Audio thread, undo and commands.** The diff contains no product code, so no allocation,
  lock, wait or log was added anywhere; no undo step was introduced (`chain.*` commands keep
  their one recorded step); `tools/mcp-zene-control/zene_control/commands_snapshot.json` is
  unchanged, so the ControlCommandsSnapshot canary is untouched.
- **Family tests.** `ControlChainPresetTest` and `ChainPresetMenuTest` pass together
  (`test-5-family-production.log`, EXIT=0). `ControlChainPresets` fails on this machine for a
  missing LADSPA host plugin - see Other findings.

## Other findings

- `ControlChainPresets` (the Python socket test, `tests/control-chain-presets.py`) fails on
  this machine with `FAIL: this build loaded only 0 effect(s), the proof needs 2`
  (`test-4-family.log` line 7) and `the LADSPA host plugin 'ladspaeffect' is not in this
  build`. It is an environment gap (the LADSPA host plugin is not built in this build tree),
  not a chain-preset regression: it fails identically on the untouched tree, and the same
  failure is documented in `docs/qwen-fixes-2026-10/cluster-5615.md:76`.
- `ControlChainPresetTest` contains four pre-existing `QSKIP`s (`:491`, `:535`, `:589`,
  `:692`) that fire when the build exposes no loadable built-in instrument; that is why the
  totals show `4 skipped`. They were not added or touched by this job.
- Observation, not fixed here: `controlChainPresetDocument` (`:257-282`) skips a device whose
  state does not parse (`continue` at `:274`) while still declaring `devices.size()` at
  `:264`, so a caller that hands it an unparseable state would write a document its own
  reader now refuses. It is unreachable from `chain.save` because `captureDevices` validates
  each device first, so it is left alone.
- Observation, not fixed here: `chain.rename` (`src/core/ControlCommandsChainEdit.cpp:247-265`)
  renames the file before reading it back, so a preset that the reader refuses is left renamed
  when the command reports the read error. Pre-existing and unrelated to the declared-count
  contract.
