ALREADY-FIXED

# Cluster 5382 — Invalid time-signature exponents can silently become different meters

## Verdict

ALREADY-FIXED on `bugs/qwen-5382`. The finding's line 215 was, before the fix,
`candidate.denominator = 1 << (payload[1] & 0x1F);` in `readMetaEvent()`
(`git show f64f025a08^:src/core/SmfInterchangeReader.cpp`, line 215). Commit
`f64f025a08` ("fix(midi): a meter the engine cannot hold is refused, not re-read
as another") replaced the mask with an explicit bound before the shift, and it
is an ancestor of this branch's HEAD (`git merge-base --is-ancestor f64f025a08
HEAD` printed `YES_ANCESTOR`).

The current code is `src/core/SmfInterchangeReader.cpp:185-207`:

- `:197` `if (payload[1] > SmfMaxTimeSignatureExponent)` refuses an exponent
  wider than the engine holds, with a `time signature` reason and no candidate
  pushed, before any shift.
- `:206` `candidate->denominator = 1 << payload[1];` shifts only a value already
  checked to be `0..5`, so neither the mask rewrite nor the shift-by-31
  undefined behaviour from the finding remains.
- `include/SmfInterchange.h:128` `constexpr int SmfMaxTimeSignatureExponent = 5;`
  with the comment naming `TempoMapLargestDenominator`; the engine bound is
  `include/TempoMap.h:52` `TempoMapLargestDenominator = 32` (2^5).

The bound is not narrower than the engine: `TempoMap::validEvent`
(`src/core/TempoMap.cpp:97-104`, cited in `docs/qwen-fixes-2026-10/cluster-new-p9-434-port.md:19-21`)
accepts powers of two up to 32, i.e. exactly dd 0..5.

Callers checked: both conductor commands go through the one reader —
`interchange.smf_read` at `src/core/ControlCommandsInterchange.cpp:329` and
`interchange.smf_import` at `:405`, both calling
`interchange::readConductorTrack` (`src/core/SmfInterchangeReader.cpp:635`),
which reaches the check through `readMetaEvent` (`:303`) at the FF 58 arm
(`:252-259`). No second SMF conductor reader exists in `src/` (grep for
`SmfMetaTimeSignature` matches only the reader and docs), and the notes-only
reader (`src/core/SmfNoteRead.cpp:340`) parses no time signature.
Sibling writer `timeSignaturePayload()` (`src/core/SmfInterchange.cpp:124-133`)
encodes dd from a tempo-map denominator bounded by the same
`TempoMapLargestDenominator`, so it cannot emit dd > 5.

## Regression test (already on the branch, re-run here)

`tests/src/core/SmfInterchangeRoundTripTest.cpp:425`
`aMeterExponentTheEngineCannotHoldIsRefused()` writes a valid SMF through
`plainFile()` and rewrites only the dd byte, then checks:

- dd 32, 6 and 31: `interchange.smf_read` fails with
  `ControlErrorKind::InvalidArgs` and a message containing `time signature`;
  `interchange.smf_import` fails and leaves the tempo map digest empty;
- the control, dd 2: `interchange.smf_import` succeeds and the map reports
  denominator 4.

Deterministic: the bytes are written to a `QTemporaryDir` file and the commands
are driven synchronously; there is no wall-clock wait, sleep, timer or race.

## Red/green proof run in this session

All logs are under
`/home/kruzzzzy/.config/kads/zene/state/runs/5382.r1/logs/`.

| Step | Exact command | Exit |
| --- | --- | --- |
| Build test target (fixed tree) | `cmake --build build --target SmfInterchangeRoundTripTest -j4 > .../logs/build-1.log 2>&1` | 0 (`build-1.log`) |
| Green before proof | `cd build/tests && ctest -R '^SmfInterchangeRoundTripTest$' --output-on-failure > .../logs/test-2.log 2>&1` | 0 (`test-2.log`) |
| Mutation: restore pre-fix reader | edit `src/core/SmfInterchangeReader.cpp` to drop the range check and use `1 << (payload[1] & 0x1F)`; `git diff -- src/core/SmfInterchangeReader.cpp > .../logs/mutation.patch` | 0 (`mutation.patch`) |
| Build mutated tree | `cmake --build build --target SmfInterchangeRoundTripTest -j4 > .../logs/build-2-mutated.log 2>&1` | 0 (`build-2-mutated.log`) |
| RED | `cd build/tests && ctest -R '^SmfInterchangeRoundTripTest$' --output-on-failure > .../logs/test-3-mutated.log 2>&1` | **8** — `FAIL! : aMeterExponentTheEngineCannotHoldIsRefused() '!read.ok' returned FALSE. (dd 32 was accepted)` at `SmfInterchangeRoundTripTest.cpp(443)`; 17 passed, 1 failed |
| Restore the fix | `git apply -R .../logs/mutation.patch` | 0 (`git diff --stat -- src include` empty afterwards) |
| Rebuild restored tree | `cmake --build build --target SmfInterchangeRoundTripTest SmfInterchangeTest -j4 > .../logs/build-3-restored.log 2>&1` | 0 (`build-3-restored.log`) |
| GREEN family | `cd build/tests && ctest -R '^SmfInterchange' --output-on-failure > .../logs/test-4-restored.log 2>&1` | 0 — 2/2 passed (`SmfInterchangeTest`, `SmfInterchangeRoundTripTest`) |

One intermediate run is recorded honestly: `ctest -R '^SmfInterchange'` first
returned 8 with both tests `Not Run` (`test-1.log`) because this build tree had
never built those test executables; it was not a code failure, and the target
was built before the run above.

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py
/home/kruzzzzy/Documents/AI_KOS_PROJECT/projects/zene-studio-program/kads-5382
> .../logs/gates-1.log 2>&1` — **EXIT=0**, every row PASS (fork-sources,
all-sources-reproduce, no-upstream-regression, check-namespace, no-tautology,
doc-figures, complexity, file-length); the table is in `gates-1.log`.

## Collateral damage

Only the foreign-file read path changes, and it changed in `f64f025a08`, not in
this session: a file naming a denominator above 32 is refused with a reason and
imports nothing, while dd 0..5 reads as before (the test's dd 2 control pins it
and the round-trip tests still pass). Project and session data are not touched:
the tempo map is written and read by the same map API, and no saved format
changed. Nothing on the audio thread is involved — the reader runs in the
control handler.

## Self-check

1. **The regression test FAILS with the product change reverted and PASSES with
   it (exit codes).** RED `EXIT=8` (`test-3-mutated.log`), assertion `dd 32 was
   accepted` at `SmfInterchangeRoundTripTest.cpp(443)`; with the fix restored,
   `EXIT=0`, 2/2 tests (`test-4-restored.log`). The reverted product code is
   byte-for-byte the pre-fix expression from `f64f025a08^` line 215, held in
   `logs/mutation.patch`; it was applied for the red run and reverse-applied
   afterwards (`git diff --stat -- src include` empty).
2. **Deterministic.** The test injects the exact SMF bytes (a `QTemporaryDir`
   file whose dd byte is rewritten) and drives `interchange.smf_read` /
   `interchange.smf_import` synchronously. No sleeps, timers, wall-clock
   checks or threads.
3. **Fix at the cause and complete.** One validation point,
   `readTimeSignaturePayload`, reached from both conductor entry points
   (`ControlCommandsInterchange.cpp:329` read, `:405` import) through
   `readConductorTrack`; the shift at `SmfInterchangeReader.cpp:206` is
   unreachable for dd > 5. The notes reader does not parse metres, and the
   writer's dd comes from the same 1..32 bound, so it stays consistent.
4. **No collateral damage.** dd 0..5 (all the engine can hold, per
   `TempoMap.h:52`) still imports; the test's dd 2 control proves it. The
   refusal applies only to files naming a denominator above 32, which the
   engine cannot represent. No project-loading, save or command path changed in
   this session.
5. **ALREADY-FIXED evidence.** `src/core/SmfInterchangeReader.cpp:197` (bound),
   `:206` (unmasked shift after the bound), `include/SmfInterchange.h:128`
   (documented constant), fix commit `f64f025a08` is an ancestor of HEAD.

## Other findings

- The vendored portsmf plugin has the same unchecked-exponent shape:
  `plugins/MidiImport/portsmf/src/mfmidi.cpp:371` hands a raw `FF 58` dd byte to
  `Mf_timesig()`, and `plugins/MidiImport/portsmf/src/allegrosmfrd.cpp:398`
  evaluates `1 << i2` on it with no range check. It is third-party plugin code
  outside this cluster's file, so it was not changed here.
