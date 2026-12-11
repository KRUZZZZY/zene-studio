FALSE-POSITIVE

# cluster new-p21-3 — clip frame trim treats a missing start as tick 0

Branch `bugs/qwen-new-p21-3`, worktree
`/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-new-p21-3`.
Logs: `~/.config/kads/zene/state/runs/new-p21-3.r1/logs`.

## Verdict

FALSE-POSITIVE. The expression the finding quotes
(`src/core/ControlCommandsClipFrames.cpp:106-107`) *does* read `start` through
`args.value(...)`, which converts a missing key to 0, but that reading cannot happen:
`start` is a **required** argument of `clip.trim` and `dispatch()` validates the argument
schema before the handler runs, so a call with only `end`/`end_frames` is refused as
`InvalidArgs` and never reaches `trimFrames()`.

The harm the finding reports — an end-only trim of a clip that starts after tick 0 also
moves the start — does not happen either. The reachable end-only trim (the clip menu's
"Trim end to playhead") sends the clip's own start, `hasHead` stays false, and the start,
the source window and the lead are untouched. The two probe tests below pass on the
unmodified product code; a controlled counterfactual shows the finding's *proposed*
`hasHead` would break exactly that call.

`start` has been required since `clip.trim` was first registered, and
`ControlCommandsClipFrames.cpp` has compared the start's *value* since its first commit,
so the presence-only form the finding describes never existed on this branch.

## Evidence (file:line, this worktree at HEAD)

- `src/core/ControlCommandsClipFrames.cpp:106-107` — the quoted code:
  `frames.hasHead = args.contains("start_frames") || static_cast<tick_t>(args.value("start").toDouble()) != clip->startPosition().getTicks();`
  It compares the value of `start` with the clip's start, deliberately: the head moves
  only when the caller asked for a different start or for `start_frames`.
- `src/core/ControlCommandsClipTrim.cpp:173,178` — `start` is declared
  `integerProperty(0, MaxSongLength)` and is in the required set
  `{QStringLiteral("clip"), QStringLiteral("start")}`. `wanted()`'s frame path is entered
  only from this handler (`:202`), the only call of `clipframes::trim` in the tree.
- `src/core/ControlRegistry.cpp:255` — `dispatch()` runs
  `validateArgs(cmd->argsSchema, args)` before it takes the handler.
- `src/core/ControlSchema.cpp:154-159` — a missing required property is refused:
  `"%1: missing required property '%2'"`, returned as `InvalidArgs`.
- `src/gui/ClipEditsMenu.cpp:175` — the reachable end-only trim sends the clip's own
  start: `{{"start", start}, {"end", playhead}}`, so `hasHead` is false.
- `src/gui/WorkflowRun.cpp:160` — stored workflow steps replay through
  `ControlRegistry::instance()->invoke(...)`, i.e. the same validation. The in-process GUI
  uses the same `invoke` (`src/gui/ClipEditsMenu.cpp:77`). `control.undo` restores a
  journal checkpoint, it does not re-run `clip.trim`.
- History: `git show 1c699a5934:src/core/ControlCommandsClipTrim.cpp` already ends its
  args schema with `}, {QStringLiteral("clip"), QStringLiteral("start")});`;
  `git show 009f591b27:src/core/ControlCommandsClipFrames.cpp` already has the value
  comparison. There is no earlier revision where `start` was optional.

## Tests added (contract pins, not a regression test — there is no defect to fix)

In the existing file for the area, `tests/src/core/ArrangingCatchUpTest.cpp`:

- `anEndOnlyFrameTrimWithoutAStartIsRefused` — a clip moved to tick 12, then
  `clip.trim {end: 40, end_frames: 0, zero_crossing: false}` with no `start`. The call is
  refused (`InvalidArgs`, the message names `start`) and the clip keeps tick 12, its
  length and `source_in == 0`. This is the finding's trigger, and it is unreachable.
- `anEndOnlyFrameTrimKeepsTheStartAndItsLead` — a head trim puts the clip at tick 10 with
  a sub-tick lead, then an end-only trim passes that same start: the call succeeds, the
  start, `source_in` and the lead are unchanged, only the end moves. This is the behaviour
  the finding calls broken.

Both are deterministic: no sleeps, no wall clock, no threads — the frame path is driven
through `ControlRegistry::invoke` with literal arguments and the two-second tone fixture.

### Counterfactual: the finding's proposed fix breaks the reachable path

The finding proposes making `hasHead` depend on `args.contains("start")`. Since `start`
is required, that makes `hasHead` always true. I applied exactly that temporarily,
rebuilt, and ran the two tests (`test-4-counterfactual.log`):

```
FAIL!  : ArrangingCatchUpTest::anEndOnlyFrameTrimKeepsTheStartAndItsLead() Compared values are not the same
   Actual   (clip->sampleWindow().sourceIn): 3937
   Expected (sourceIn)                     : 3988
Totals: 3 passed, 1 failed
```

i.e. the end-only trim re-applied the head and undid 51 frames of the lead. The product
file was then restored byte-for-byte (`git diff -- src/` empty, `git status` shows only
the test file), rebuilt, and both tests passed again (`test-5-restored.log`).

## Commands and exit codes

All builds and tests from the worktree; logs as named. No command below is piped.

| # | Command | Log | Exit |
|---|---------|-----|------|
| 1 | `cmake --build build --target zene ArrangingCatchUpTest -j4` | `build-1.log` | 0 |
| 2 | `cd build/tests && ctest -R '^ArrangingCatchUpTest$' --output-on-failure` | `test-1.log` | 8 (13 passed, 2 failed, 1 skipped; both new tests PASS) |
| 3 | `cmake --build build --target ArrangingCatchUpTest -j4` (comment line-number fix) | `build-2.log` | 0 |
| 4 | `cmake --build build --target ArrangingCatchUpTest -j4` (second test strengthened) | `build-3.log` | 0 |
| 5 | `cd build/tests && ctest -R '^ArrangingCatchUpTest$' --output-on-failure` | `test-2.log` | 8 (13 passed, 2 failed, 1 skipped; both new tests PASS) |
| 6 | `cd build/tests && ./ArrangingCatchUpTest anEndOnlyFrameTrimWithoutAStartIsRefused anEndOnlyFrameTrimKeepsTheStartAndItsLead` | `test-3.log` | 0 (4 passed, 0 failed) |
| 7 | `cmake --build build --target zene ArrangingCatchUpTest -j4` (counterfactual `hasHead`) | `build-4-counterfactual.log` | 0 |
| 8 | `cd build/tests && ./ArrangingCatchUpTest anEndOnlyFrameTrimWithoutAStartIsRefused anEndOnlyFrameTrimKeepsTheStartAndItsLead` (counterfactual) | `test-4-counterfactual.log` | 1 (FAIL as quoted above) |
| 9 | `cmake --build build --target zene ArrangingCatchUpTest -j4` (restored) | `build-5-restored.log` | 0 |
| 10 | `cd build/tests && ./ArrangingCatchUpTest anEndOnlyFrameTrimWithoutAStartIsRefused anEndOnlyFrameTrimKeepsTheStartAndItsLead` (restored) | `test-5-restored.log` | 0 (4 passed, 0 failed) |
| 11 | `cd build/tests && ctest -R '^ArrangingCatchUpTest$' --output-on-failure` (final family run) | `test-6-family.log` | 8 (13 passed, 2 failed, 1 skipped) |
| 12 | `cd build/tests && ./ArrangingCatchUpTest newDocumentsCarryTheirTypesTemplate queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` | `test-7-isolation.log` | 2 (both fail with none of my tests running) |
| 13 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | `gates-1.log` | 0 (`RESULT: PASS`, every row PASS) |
| 14 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` (committed state) | `gates-2.log` | 0 (`RESULT: PASS`, every row PASS) |
| 15 | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/submit_check.py <worktree> new-p21-3` | `submit-check-1.log` | 0 (`RESULT: PASS - submit`; no FAIL, the five ASK items are answered below) |

The two failures in the family run are environmental and pre-exist this work; they also
fail in isolation (row 12), with none of the added tests present in the run:

- `newDocumentsCarryTheirTypesTemplate` — "the mastering template could not be written to
  /home/kruzzzzy/.cache/ArrangingCatchUpTest/document-templates/mastering.mpt";
  `mkdir /home/kruzzzzy/.cache/probe-n21-3` answers
  `Read-only file system` in this sandbox.
- `queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` — this build has no
  `tripleoscillator` plugin (`"Plugin not found."`), the same pre-existing failure
  recorded in the message of `fa3858b280`.
- `copyDevicesNamesExactlyOneSource` SKIPs because the binary finds no built-in effect
  plug-ins; that skip is pre-existing, not added here.

## Self-check

**ASK: The regression test FAILS with your product change reverted and PASSES with it
(exit codes).** There is no product change and no defect to revert: the verdict is
FALSE-POSITIVE. The two added tests are contract pins and pass on unmodified product
code (`test-5-restored.log`, EXIT=0). They are not toothless: applying the finding's own
proposed `hasHead` makes `anEndOnlyFrameTrimKeepsTheStartAndItsLead` fail with
`source_in 3988 -> 3937` (`test-4-counterfactual.log`, EXIT=1). The other test pins the
schema by observation (the refusal message names `start`, EXIT=0 above); that it would
fail if `start` left the required set is reasoning, not a run, since removing that
requirement is a product change this verdict says is wrong.

**ASK: The test is deterministic: no wall-clock timing, sleeps or races.** Yes — no
sleeps, timers or threads; `ControlRegistry::invoke` is called with literal JSON
arguments, and the fixture is a two-second 440 Hz WAV written to a `QTemporaryDir`. The
only environment input is the engine's sample rate, which both the test and the product
read through `Engine::audioEngine()->outputSampleRate()`.

**ASK: The fix is at the cause and complete: every caller and sibling checked.** No fix
was made. Callers checked, all of which validate before the handler:
`ControlCommandsClipTrim.cpp:202` is the only caller of `clipframes::trim`; the agent and
GUI paths reach it through `ControlRegistry::dispatch` (`ControlRegistry.cpp:255`); the
in-process clip menu uses `invoke` (`ClipEditsMenu.cpp:77`); workflow replay uses `invoke`
per step (`WorkflowRun.cpp:160`); `control.undo` replays journal checkpoints instead of
re-running the command. The sibling tick path (`planTrim`,
`ControlCommandsClipTrim.cpp:116-150`) has the same required `start`, so it cannot read a
default either; `clip.split` requires `position` (`ControlCommandsClip.cpp:300,303`) and
uses it unconditionally, so it has no equivalent defect.

**ASK: No collateral damage.** No product file changed (`git status`: only
`tests/src/core/ArrangingCatchUpTest.cpp`), so no saved data, load path or limit changed.
The tests create their own track in the test-only song and assert only on the clip they
created; they do not depend on, or alter, any other slot's fixtures.

**ASK: If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the
intended contract that shows it.** See Evidence above: the required `start`
(`ControlCommandsClipTrim.cpp:173,178`), the pre-handler validation
(`ControlRegistry.cpp:255`, `ControlSchema.cpp:154-159`), the intention stated in the
code (`ControlCommandsClipFrames.cpp:80-82`: the start moves "only when it was asked
to"), and the history showing no earlier revision differed.

**ASK: undo stays one honest step.** No behaviour changed; the existing test
`aTrimMovesTheStartToAFrameAndUndoesWholly` still passes and still asserts one
`control.undo` restores the start, `source_in` and the lead.

**ASK: realtime.** Nothing was added to any render or process path.

## Other findings

- `ArrangingCatchUpTest::newDocumentsCarryTheirTypesTemplate` cannot pass in this sandbox
  because `~/.cache` is mounted read-only (evidence above). Not fixed here.
- `ArrangingCatchUpTest::queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` needs
  the `tripleoscillator` plugin, absent from this build (pre-existing, recorded in
  `fa3858b280`'s message).
- Adjacent, not reported as a bug and not changed: `clip.trim` with a `start` equal to the
  clip's own start and `zero_crossing: true` does not snap the head (nothing was asked to
  move). If the owner wants an explicit "snap the head where it is" request, that is a
  separate design decision.
