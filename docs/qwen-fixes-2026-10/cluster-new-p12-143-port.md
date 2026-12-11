FIXED

# Cluster new-p12-143-port: a malformed sidechain mode loads as a real mode (port)

## Finding and decision

The patrol reported (title): "Port: A malformed sidechain mode loads as PreFx".

Decision: **REAL**, ported from commit `3b58af8d6a` ("fix(mixer): reject a malformed
sidechain mode on load (cluster new-p12-143)"), which exists on branch
`bugs/qwen-new-p12-143` but is NOT an ancestor of this branch
(`git merge-base --is-ancestor 3b58af8d6a HEAD` -> exit 1; `git branch --contains
3b58af8d6a` -> only `bugs/qwen-new-p12-143`). This worktree's HEAD is `be86a89e2f`
("Merge commit 'c5a51b7...' into 050/m0-train-68", branch
`bugs/qwen-new-p12-143-port-port`).

One correction to the patrol symptom, same as the original fix: the tap point a
non-numeric mode lands on is **PostFader**, not PreFx, because 0 is the enum's first
value:

- `include/Mixer.h:70-76` — `enum class SidechainTapPoint : int { PostFader = 0, PreFx = 1,
  PreFader = 2, PostFaderNoGain = 3 };`
- `src/core/Mixer.cpp:3179-3183` before this change (in this worktree):
  ```cpp
  const int mode = chDataItem.attribute( "mode" ).toInt();
  const SidechainTapPoint tap =
      ( mode >= 0 && mode <= 3 )
          ? static_cast<SidechainTapPoint>( mode )
          : SidechainTapPoint::PreFader;
  ```
- `QString::toInt()` returns 0 and reports failure through its optional `bool*`. Without
  that argument a failed conversion is indistinguishable from the number 0, which passes
  `mode >= 0 && mode <= 3` and is a valid mode. So `mode="bad"` loaded as PostFader
  instead of taking the PreFader fallback the same line applies to an out-of-range
  number, silently moving the route's tap point.
- The element is written by `Mixer::saveSettings` (`src/core/Mixer.cpp:2904`:
  `scDom.setAttribute("mode", static_cast<int>(send->mode()));`), so the value is a
  project-file input like any other and must be validated on load.
- The other path into the same function is clean and was checked: the command path
  resolves a tap point by name, not by number
  (`src/core/ControlMixerSupport.cpp:109-120 sidechainTapPointFromName`, used by
  `src/core/ControlCommandsMixerRoutes.cpp:193-202 resolveTapPoint`), and command
  arguments are schema-validated before the handler, so it is untouched. The wider type
  `SidechainTapPoint` is an `int`-backed enum with exactly four enumerators, so `0..3`
  is the whole valid range; `createSidechainSend` (`include/Mixer.h:728-730`,
  default `PostFader`) stores the value it is given, and no other layer re-maps it.
  `grep` for `parseSidechainTapPoint` / `aMalformedSidechainMode` on this branch before
  the fix returned 0 matches, confirming the fix was absent.

## Test matrix (step 3)

| Path | Case | Expected | Covered by |
|---|---|---|---|
| normal load | `mode="1"` (PreFx), `mode="3"` (PostFaderNoGain) | stated mode honoured | new slot, cases 5 and 6 |
| normal load, legacy shape | no `mode` attribute (element written before the attribute existed) | PostFader — the enum's first value and `createSidechainSend()`'s default (`include/Mixer.h:728-730`) | new slot, case 7 |
| failure: conversion | `mode="bad"`, `mode="2x"`, `mode=""` | PreFader fallback | new slot, cases 0-2 |
| failure: range | `mode="9"`, `mode="-1"` | PreFader fallback (unchanged) | new slot, cases 3-4 |
| exhaustion | no resource is involved: one scalar attribute read before `createSidechainSend()`; there is no exhaustion path to exercise | n/a | — |
| reconfiguration | `loadSettings` starts with `clear()`; a reload re-reads the same attributes. The existing slots `phaseDProjectRoundTripsThroughSaveLoad`, `aDeferredSidechainRouteSurvivesSaveLoadAsDeferred` and `aNonDefaultMasterSurvivesReload` reload into the same mixer and still pass | unchanged | family run, `test-5.log` |
| audio-thread constraints | the fix is in the loader (control thread), before `createSidechainSend()` takes `requestChangeInModel()`. No render-path code, allocation, lock or log was added; `writeSidechainTaps()` and the route's `mode()` read are untouched | no change on the audio thread | code review; no per-period code touched |
| platforms | `QString::toInt(bool*)`, `QDomElement::hasAttribute` and a file-local free function; nothing Qt-6-only, nothing platform-specific | builds wherever the loader does | full `zene` + test build |

Prerequisites confirmed before editing: `Mixer::loadSettings` exists at
`src/core/Mixer.cpp:2962`; the test target `MixerRoutingBackwardCompatTest` is registered in
`tests/CMakeLists.txt` and already built in `build/tests`; the shared harness
`tests/src/core/PhaseDMixerTestSupport.h` provides `initEngine()`, `destroyEngine()` and
`periodFrames()`; `Mixer::channelSidechainSend()` and `MixerSidechainRoute::mode()` are
public (`include/Mixer.h:735-736`, `include/Mixer.h:552-555`).

## Fix (cause, not symptom)

`src/core/Mixer.cpp`: a file-local helper beside the other project-value parsers
(`parseProjectChannelIndex`, `parseProjectTrackId`), `parseSidechainTapPoint()`
(`src/core/Mixer.cpp:162-175`):

```cpp
SidechainTapPoint parseSidechainTapPoint(const QDomElement& element)
{
	if (!element.hasAttribute(QStringLiteral("mode")))
	{
		return SidechainTapPoint::PostFader;
	}
	bool ok = false;
	const int mode = element.attribute(QStringLiteral("mode")).toInt(&ok);
	if (!ok || mode < 0 || mode > 3)
	{
		return SidechainTapPoint::PreFader;
	}
	return static_cast<SidechainTapPoint>(mode);
}
```

and the loop body in `Mixer::loadSettings` now reads
(`src/core/Mixer.cpp:3203`):

```cpp
allocateChannelsTo( sendTo, describedChannels );
const SidechainTapPoint tap = parseSidechainTapPoint( chDataItem );
```

Why this shape:

- The conversion success and the enum range are checked in one place, which is what the
  finding asks for.
- An **absent** attribute keeps PostFader, unchanged, so an element written before the
  attribute existed loads exactly as before (the saver always writes `mode`, so this is
  the hand-written/older-file shape).
- The **invalid** value keeps the fallback the code already used for an out-of-range
  number (PreFader). Nothing else about the load changes.
- The helper keeps `Mixer::loadSettings`'s own complexity where it was: no branch was
  added to that function, so the complexity gate reports no new item (`gate-1.log`).

Callers and siblings checked:

- `mode` is parsed from a project file in exactly one place: the `<sidechain-send>` branch
  of `Mixer::loadSettings`. `grep` for `attribute( "mode" )` / `setAttribute("mode"` over
  `src/` finds only that parse and the writer at `src/core/Mixer.cpp:2904`.
- The command path resolves a tap point by name, not by number
  (`sidechainTapPointFromName`, `resolveTapPoint`), and command arguments are
  schema-validated before the handler, so it is untouched.
- The wider type: `SidechainTapPoint` is an `int`-backed enum with exactly four
  enumerators, so `0..3` is the full valid set; `createSidechainSend` stores the value
  it is given, so no other layer re-maps or re-validates it.
- `Mixer::saveSettings` and the saved file format are unchanged, so a save/load round trip
  is byte-identical for every route this fix accepts.

## Regression test

`tests/src/core/MixerRoutingBackwardCompatTest.cpp`, new slot
`aMalformedSidechainModeFallsBackInsteadOfBecomingPostFader()` (line 852). It builds one
`<mixer>` element whose channel 1 carries eight `<sidechain-send>` children, one per case
above, each to its own receiver channel, loads it through `Mixer::loadSettings`, and
asserts `channelSidechainSend(1, receiver)->mode()` for each. The failing case reports
`mode loaded as 0, expected 2` with the offending attribute text.

Determinism: the fixture is a string; the assertion reads the parsed route. No timers, no
sleeps, no threads, no wall clock, no schedules — the only input is the project XML text,
so the result cannot depend on when it runs. No skip was added (`0 skipped` in both logs).

No file was added: the file is already in `tests/CMakeLists.txt` and `tests/all-sources.txt`
(the `fork-sources` and `all-sources-reproduce` gates pass). `src/core/Mixer.cpp` is an
inherited file, so its change is registered in `tests/upstream-modifications.txt` line 6518
in the same commit.

## Verification evidence

Worktree `/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-143-port`,
branch `bugs/qwen-new-p12-143-port-port`, base `be86a89e2f`. Builds ran with `-j4`.
Logs: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p12-143-port.r2/logs`.

| # | Step | Exact command (from the worktree root unless stated) | EXIT | Result |
|---|---|---|---:|---|
| 1 | Build test, pre-fix | `cmake --build build --target MixerRoutingBackwardCompatTest -j4 > .../logs/build-1.log 2>&1` | 0 | Built |
| 2 | **RED** (pre-fix, test added, product unchanged) | `cd build/tests && ctest -R '^MixerRoutingBackwardCompatTest$' --output-on-failure > .../logs/test-1.log 2>&1` | **8** | `FAIL! : ...aMalformedSidechainModeFallsBackInsteadOfBecomingPostFader() 'loaded == expected' returned FALSE. (send 1->2, attribute 'mode="bad"' (a word is not a mode): mode loaded as 0, expected 2)`; `Totals: 20 passed, 1 failed` |
| 3 | Build fix | `cmake --build build --target zene MixerRoutingBackwardCompatTest -j4 > .../logs/build-2.log 2>&1` | 0 | Built |
| 4 | GREEN | `cd build/tests && ctest -R '^MixerRoutingBackwardCompatTest$' --output-on-failure > .../logs/test-2.log 2>&1` | **0** | 100% passed out of 1 |
| 5 | Negative control: save fix | `git diff -- src/core/Mixer.cpp > .../logs/fix.patch` | 0 | patch saved |
| 6 | Negative control: revert fix | `git apply -R .../logs/fix.patch` | 0 | `git diff --stat`: only the test file (+74) |
| 7 | Rebuild without fix | `cmake --build build --target zene MixerRoutingBackwardCompatTest -j4 > .../logs/build-3.log 2>&1` | 0 | Built |
| 8 | **RED** without fix (procedure 4b proof) | `cd build/tests && ctest -R '^MixerRoutingBackwardCompatTest$' -V > .../logs/test-3.log 2>&1` | **8** | `FAIL! ... mode loaded as 0, expected 2`; `Totals: 20 passed, 1 failed` |
| 9 | Re-apply fix | `git apply .../logs/fix.patch` | 0 | `git diff --stat`: `src/core/Mixer.cpp` +30/-5, test +74 |
| 10 | Rebuild with fix | `cmake --build build --target zene MixerRoutingBackwardCompatTest -j4 > .../logs/build-4.log 2>&1` | 0 | Built |
| 11 | **GREEN** with fix (4b proof) | `cd build/tests && ctest -R '^MixerRoutingBackwardCompatTest$' -V > .../logs/test-4.log 2>&1` | **0** | `PASS : ...aMalformedSidechainModeFallsBackInsteadOfBecomingPostFader()`; `Totals: 21 passed, 0 failed` |
| 12 | Family build | `cmake --build build --target MixerAbRegressionTest MixerChannelPanTest MixerConcurrencyTest MixerListenTest MixerStripTest MixerModesTest MixingRoutingTest PdcMixerTest PhaseDSidechainTest SidechainInputsTest ProjectOpenIntegrityTest ProjectStateTest W3EngineTest -j4 > .../logs/build-5.log 2>&1` | 0 | Built |
| 13 | Family run | `cd build/tests && ctest -R '^(MixerRoutingBackwardCompatTest\|MixerAbRegressionTest\|MixerChannelPanTest\|MixerConcurrencyTest\|MixerListenTest\|MixerStripTest\|MixerModesTest\|MixingRoutingTest\|PdcMixerTest\|PhaseDSidechainTest\|SidechainInputsTest\|ProjectOpenIntegrityTest\|ProjectStateTest\|W3EngineTest)$' --output-on-failure > .../logs/test-5.log 2>&1` | **0** | 100% tests passed out of 14 |
| 14 | Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py /home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p12-143-port > .../logs/gate-1.log 2>&1` | **0** | `RESULT: PASS`, 8/8 PASS (see gate table below) |

### Gate table (gate-1.log)

| Gate | Result |
|---|---|
| fork-sources | PASS, exit 0 |
| all-sources-reproduce | PASS, exit 0 |
| no-upstream-regression | PASS, exit 0 |
| check-namespace | PASS, exit 0 |
| no-tautology | PASS, exit 0 |
| doc-figures | PASS, exit 0 |
| complexity | PASS — no new item in your files |
| file-length | PASS — no new item in your files |

## Files committed

- `src/core/Mixer.cpp` — `parseSidechainTapPoint()` and its use in `Mixer::loadSettings`
- `tests/src/core/MixerRoutingBackwardCompatTest.cpp` — the regression slot
- `tests/upstream-modifications.txt` — reason for the inherited `Mixer.cpp` change (line 6518)
- `docs/qwen-fixes-2026-10/cluster-new-p12-143-port.md` — this report

## Self-check

Every ASK item, with the evidence from this session:

1. **The regression test FAILS with the product change reverted and PASSES with it.**
   Reverted (`git apply -R fix.patch`, exit 0, step 6), rebuilt (`build-3.log`, exit 0),
   ctest `test-3.log` **exit 8** with
   `FAIL! ... mode loaded as 0, expected 2` and `Totals: 20 passed, 1 failed`.
   Re-applied (exit 0, step 9), rebuilt (`build-4.log`, exit 0), ctest `test-4.log`
   **exit 0** with `PASS : ...aMalformedSidechainModeFallsBackInsteadOfBecomingPostFader()`
   and `Totals: 21 passed, 0 failed`. The same pair was seen before the fix existed at all
   (`test-1.log`, exit 8) and after it (`test-2.log`, exit 0).
2. **The test is deterministic.** Its only input is the fixture XML string passed to
   `Mixer::loadSettings`; the assertions read `mixer->channelSidechainSend(1, n)->mode()`
   right after the load. No clock, no sleep, no thread, no timer, no schedule, no
   randomness, no dependence on another test's state (the fixture loads into the engine
   mixer through `loadSettings`, which clears first). No skip was added; both ctest logs
   report `0 skipped`.
3. **The fix is at the cause and complete.** The cause is a failed conversion becoming 0,
   which the range check cannot see. The conversion success and the range are now checked
   together in `parseSidechainTapPoint()` (`src/core/Mixer.cpp:162-175`). Callers and
   siblings: the only project-file parse of `mode` is the one changed; the command path
   (`sidechainTapPointFromName` at `src/core/ControlMixerSupport.cpp:109-120`,
   `resolveTapPoint` at `src/core/ControlCommandsMixerRoutes.cpp:193-202`) resolves names
   and is untouched; `Mixer::saveSettings` (`src/core/Mixer.cpp:2904`) and
   `MixerSidechainRoute::setMode` are untouched; the wider type `SidechainTapPoint` has
   exactly four enumerators, so `0..3` is the full valid set.
   `Mixer::loadSettings` gained no branch (its CCN is unchanged); the complexity gate
   reports no new item (`gate-1.log`).
4. **No collateral damage.** An element with no `mode` attribute still loads PostFader
   (case 7 of the new test, and the legacy slots in the same binary still pass); a valid
   1 and 3 are still honoured (cases 5 and 6); an out-of-range or negative number still
   falls back to PreFader (cases 3 and 4). The only behaviour that changed is the reported
   one: a stated value that cannot be converted now takes the PreFader fallback instead of
   masquerading as PostFader. Nothing was added that could reject a legitimate value: every
   `int` in `0..3` is still accepted, and everything else was already rejected. Saved data
   is unaffected — the writer and the attribute format did not change, and
   `phaseDProjectRoundTripsThroughSaveLoad` still passes in the same binary and in the
   14-test family run (`test-5.log`, exit 0).
5. **Not an ALREADY-FIXED or FALSE-POSITIVE verdict**, so this item does not apply. The
   pre-fix evidence is above: `src/core/Mixer.cpp:3179-3183` (base `be86a89e2f`) read
   `mode` with a bare `toInt()`, the original fix commit `3b58af8d6a` is not an ancestor
   of HEAD (verified with `git merge-base --is-ancestor`, exit 1, and
   `git branch --contains`), and the RED runs `test-1.log` and `test-3.log` demonstrate
   the behaviour on the real loader.

Realtime note: `Mixer::loadSettings` is control-thread code. The helper allocates nothing
(QString attribute read plus an int conversion, both before `createSidechainSend` takes
the change-mutex), and no per-period code was touched, so nothing was added to the audio
thread. Local TSan does not run on this box; no new concurrency was introduced, so this is
a design statement, not a measured one.

No control commands were added, so the ControlCommandsSnapshot canary is untouched; no
gate limit or baseline was changed; no existing test assertion was weakened.

## Other findings

- Not fixed here, same family, separate jobs (carried over from the original
  `3b58af8d6a` report): `Mixer::loadSettings` reads several other project attributes with
  a bare `toInt()` where a failed conversion silently becomes 0 — `prefader`, `feedback`,
  `off`, `deferred`, and the VCA `id` and `parent` attributes. For the booleans, 0 is also
  what an absent attribute means, so a malformed value is indistinguishable from absence;
  for `<vcagroup parent="bad">`, 0 is a real group id, which is the same defect class as
  this bug and deserves its own report.
