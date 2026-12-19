FIXED

# Cluster new-p17-26-port: remaining-time reporting returned negative time for an unready volume

## Verdict: REAL

One finding: "Remaining-time reporting can return negative time for an unready volume".

`record.remaining` (the command behind the header's Rec-left readout and the
agent/socket surface) measured each armed take's volume in `groupByVolume`
(`src/core/ControlCommandsRecordTools.cpp`). It refused only `!storage.isValid()`
and then stored `storage.bytesAvailable()` unchecked into the budget. Qt's
contract (official docs, `qstorageinfo.html`):

- `isValid()`: "true if the QStorageInfo specified by rootPath exists and is mounted correctly" — a mounted-but-unready volume (e.g. CD volume not inserted) is still valid.
- `isReady()`: "false is returned if the CD volume is not inserted" and "bytesTotal(), bytesFree(), and bytesAvailable() will return invalid data until the volume is ready".
- `bytesAvailable()`: "Returns -1 if QStorageInfo object is not valid" — and invalid data (the -1 sentinel) while unready.

So a valid-but-unready volume flowed `-1` into `remaining()`'s
`seconds = freeBytes / (rate * 3 * routes)` and the command answered a
negative `seconds` (and `free_bytes: -1`). The GUI label happens to mask
negatives as `"-"` (`src/gui/shell/TransportReadouts.cpp:336-339`), but the
socket/agent reply carries the raw negative number, and the handler's own
contract is "refused rather than dropped" for an unmeasurable volume
(`ControlCommandsRecordTools.cpp:201-208`).

## Fix (at the cause, in the one consumer)

`src/core/ControlCommandsRecordTools.cpp:184` (`groupByVolume`): the refusal
condition is now `!isValid() || !isReady() || availableBytes < 0`, so an
unready volume takes the existing honest refusal
(`cannot measure the volume holding '<dir>'`, `ControlErrorKind::Refused`) —
the same answer an invalid volume already got. The byte count is read once
into `availableBytes` and stored from that variable.

Siblings checked — this is the only `bytesAvailable()` consumer in `src/`
(grep: one hit) and the only `QStorageInfo` construction outside
`FileDialog` (which already checks `isValid() && isReady()` at
`src/gui/modals/FileDialog.cpp:97`). Legitimate callers are unaffected: a
ready volume with a genuinely full disk has `bytesAvailable() == 0`, which
is not `< 0`, so the "0m / spent budget" answer is unchanged (the existing
zero-estimate case in `RecordRemainingTest` still passes).

### Test seam

A deterministic unready volume cannot be manufactured on this box without
removable media, so — following the existing precedent
(`control::setRecoveredTakeFailsForTest`, declared
`include/ControlRecordingSupport.h:189`, defined
`src/core/ControlCommandsRecordingPlace.cpp:163`) — a seam was added in the
same pattern:

- `include/ControlRecordingSupport.h:191-194`: `setRecordVolumeUnreadyForTest(bool)`.
- `src/core/ControlCommandsRecordTools.cpp:65-69,180-181,291-295`: while the
  atomic flag is set, `groupByVolume` measures every volume with
  `availableBytes == -1` (valid, unready — exactly Qt's state). A production
  path never sets it; the flag is reset by `qScopeGuard` in the test before
  any assertion reads state, and the test arms a real route on a real temp
  volume first so the refusal can only come from the seam.

No audio-thread code is touched (this is a control-thread command handler);
no new control command; no undo/serialization change; `zene` rebuilds clean.

## Regression test (RED → GREEN, procedure 4b)

New case `RecordToolsTest::anUnreadyVolumeRefusesTheRemainingTime`
(slots declared `tests/src/core/RecordToolsTest.cpp`; body in
`tests/src/core/RecordToolsTestParts1.h`). It arms route 0 in a
`QTemporaryDir`, sets the seam, invokes `record.remaining`, and asserts a
typed `Refused` naming the unmeasurable volume. No sleeping, no wall clock:
the seam is synchronous. CCN of the new test/fix additions is within the
gate (feature gates below: complexity PASS, "no new item in your files").

Commands and exits (logs in the run log folder):

| Step | Command | EXIT |
|---|---|---|
| Build test targets (first build) | `cmake --build build --target RecordToolsTest -j4 > logs/build-1.log 2>&1` | 0 |
| RED setup (fix condition removed, seam+test kept) | edit `ControlCommandsRecordTools.cpp` condition back to `!isValid()` only | — |
| Build RED | `cmake --build build --target RecordToolsTest RecordRemainingTest -j4 > logs/build-7-red4b.log 2>&1` | 0 |
| RED run | `./RecordToolsTest anUnreadyVolumeRefusesTheRemainingTime > logs/test-7-red4b.log 2>&1` | 1 |
| RED output | `FAIL! : RecordToolsTest::anUnreadyVolumeRefusesTheRemainingTime() '!left.ok' returned FALSE. (an unready volume answered seconds=-7.55858e-06, free_bytes=-1)` | — |
| Patch capture | `git diff -- src/core/ControlCommandsRecordTools.cpp include/ControlRecordingSupport.h > logs/fix.patch` (then the fix condition re-applied) | 0 |
| Build GREEN (incl. `zene`) | `cmake --build build --target RecordToolsTest RecordToolsNoEngineTest RecordRemainingTest zene -j4 > logs/build-8-green.log 2>&1` | 0 |
| GREEN single | `./RecordToolsTest anUnreadyVolumeRefusesTheRemainingTime > logs/test-9-green4b.log 2>&1` | 0 |
| Family GREEN | `ctest -R '^(RecordToolsTest\|RecordToolsNoEngineTest)$' --output-on-failure > logs/test-10-green-family.log 2>&1` (from `build/tests`) | 0 — 100% (2/2) |

`logs/fix.patch` is the product diff (77 lines pre-condition-removal state;
the shipped diff is in git). The full 4b reverse/apply was exercised as:
seam+test present, fix condition absent → FAIL (exit 1, negative seconds);
fix condition restored → PASS (exit 0). (The literal `git apply -R fix.patch`
removes the seam definition too and fails to link — `logs/build-6-red4b.log`
exit 2, undefined reference to `setRecordVolumeUnreadyForTest` — so the
condition-only state was used, which is the state that actually exercises
the bug.)

### RecordRemainingTest (pre-existing environmental failure, unchanged)

`ctest -R '^RecordRemainingTest$'` exits 8 with exactly one failing case,
`theReadoutShowsTheCommandTheAgentsAreShown`, both with the fix
(`logs/test-11-remaining-green.log`) and without it
(`logs/test-8-red4b-remaining.log`): `'live.ok' returned FALSE. (cannot
measure the volume holding '/home/kruzzzzy/Documents/Zene Studio')`. That
directory does not exist on this box (`ls` → No such file or directory), so
the volume is invalid and the pre-existing `!isValid()` refusal fires —
identical before and after this change; the same failure is recorded in
earlier clusters (`cluster-gui-1129-session-b-…md:142`,
`cluster-gui-1201-…md:93`). 6 of 7 cases pass, including the zero-estimate
("0m") and unavailable ("-") label cases. Not fixed here (see Other findings).

## Gates

`python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree`
> `logs/gates-1.log`, EXIT=0:

```
  PASS  fork-sources            exit 0
  PASS  all-sources-reproduce   exit 0
  PASS  no-upstream-regression  exit 0
  PASS  check-namespace         exit 0
  PASS  no-tautology            exit 0
  PASS  doc-figures             exit 0
  PASS  complexity              no new item in your files
  PASS  file-length             no new item in your files
RESULT: PASS
```

Both changed product files were already in `tests/fork-sources.txt`
(`ControlCommandsRecordTools.cpp`, `ControlRecordingSupport.cpp`) and the
header in `fork-sources.txt:1172`; the list ends with a newline (verified
with `od`). No new product files; no gate limits touched.

## Files changed

- `src/core/ControlCommandsRecordTools.cpp` — refusal condition (`:184`), seam flag/definition.
- `include/ControlRecordingSupport.h` — seam declaration (`:191-194`).
- `tests/src/core/RecordToolsTest.cpp` — slot declaration.
- `tests/src/core/RecordToolsTestParts1.h` — `anUnreadyVolumeRefusesTheRemainingTime` body.
- `docs/qwen-fixes-2026-10/cluster-new-p17-26-port.md` — this report.

## Self-check

Answers to the six `?` items from `submit_check.py` (run after the commit;
section itself added in the follow-up commit on this branch):

1. **The regression test FAILS with the product change reverted and PASSES
   with it (exit codes).** Yes. Seam+test present, fix condition absent:
   `./RecordToolsTest anUnreadyVolumeRefusesTheRemainingTime` → EXIT=1,
   `FAIL! ... (an unready volume answered seconds=-7.55858e-06, free_bytes=-1)`
   (`logs/test-7-red4b.log`). Fix condition restored: same command → EXIT=0
   (`logs/test-9-green4b.log`), and the family
   `ctest -R '^(RecordToolsTest|RecordToolsNoEngineTest)$'` → EXIT=0, 100%
   (`logs/test-10-green-family.log`).
2. **Deterministic: no wall-clock, sleeps or races.** Yes. The test never
   sleeps and reads no clock; it arms a route in a `QTemporaryDir` and sets
   the synchronous seam `control::setRecordVolumeUnreadyForTest(true)`
   (atomic flag, reset by `qScopeGuard` before assertions that read the
   result are evaluated), which makes `groupByVolume` measure
   `bytesAvailable() == -1` — Qt's unready state — on every run. Same
   pattern as the existing `setRecoveredTakeFailsForTest` seam.
3. **Fix at the cause and complete; every caller/sibling checked.** Yes.
   The cause is `groupByVolume` storing an unchecked `bytesAvailable()`
   (`src/core/ControlCommandsRecordTools.cpp:185` before the fix); the
   refusal now happens there (`:184`). It is the only `bytesAvailable()`
   consumer in `src/` and the only `QStorageInfo` read besides
   `FileDialog` (already `isValid() && isReady()` at
   `src/gui/modals/FileDialog.cpp:97`). `remaining()` needs no change. The
   GUI label (`TransportReadouts.cpp:336-339`) already treats negatives as
   unavailable and now simply receives the intended refusal.
4. **No collateral damage.** Old projects/saved data: nothing serialized
   changed; `record.remaining` is a read-only, non-mutating command. The
   added check (`availableBytes < 0` / `!isReady()`) cannot hit legitimate
   callers: a ready, full volume reports `0`, which still answers
   `seconds=0` (spent budget, "0m") exactly as before — verified by the
   passing zero-estimate case in `RecordRemainingTest` and by the family
   tests. `RecordRemainingTest`'s one failing case fails identically with
   and without the fix (missing `~/Documents/Zene Studio` on this host;
   `logs/test-8-red4b-remaining.log` vs `logs/test-11-remaining-green.log`).
5. **ALREADY-FIXED / FALSE-POSITIVE evidence.** Not applicable — verdict is
   FIXED (REAL bug, reproduced in RED above).
6. **Sibling commands, each checked.**
   - `record.arm_track`, `record.disarm_track`, `record.get_state`,
     `record.disarm_all`: route state only; they never measure volume
     capacity. Unaffected — the seam flag lives in `groupByVolume`, called
     solely by `record.remaining`.
   - `record.input_get_state`, `record.input_set`: input-path state; no
     storage reads. Unaffected.
   - `record.journal_begin/update/finish`, `record.midi_capture_commit/status`,
     `record.recovery_*` (discard/get_state/place/restore): take-file
     journaling and recovery placement; no `QStorageInfo`/free-space reads.
     Unaffected.
   The only command whose behaviour changes is `record.remaining` itself,
   and only in the previously-broken unready case (honest `Refused`
   instead of negative seconds/free_bytes).

## Other findings

- `RecordRemainingTest::theReadoutShowsTheCommandTheAgentsAreShown` fails on
  any host without a `~/Documents/Zene Studio` directory (the default
  recovery dir is invalid → `record.remaining` refuses). Pre-existing and
  environmental; observed identically with and without this fix. A future
  lane could point the test's working dir at a `QTemporaryDir` (as
  `RecordToolsTest::theRemainingRecordTime` does) instead of the host default.
