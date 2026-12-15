FIXED

# cluster new-p10-245-port: malformed clip step counts overflow clip-length arithmetic

## Verdict and evidence

REAL (residual part), ported from `5995d322ab` (cluster new-p10-245, not an ancestor of this
branch: `git merge-base --is-ancestor 5995d322ab HEAD` EXIT=1). The project-load half was
already fixed on this branch, but the length arithmetic and the two growth slots were not:

- Already fixed (load): `src/tracks/MidiClip.cpp:609-611` reads `steps` with `toLongLong()`
  and accepts only `[1, INT_MAX / (2 * ticksPerBar())]`, falling back to `stepsPerBar()`
  otherwise. So 20,000,000 steps (bound 5,592,405 at the default 192 ticks/bar) and negative
  counts already load as the default. Existing tests pin this
  (`aMalformedStepCountDoesNotSurviveALoad`, `aMultiBarStepCountSurvivesALoad` in
  `tests/src/core/ClipSerialisationTest.cpp`, both passing before and after).
- Still real (length + growth), pre-fix `src/tracks/MidiClip.cpp`:
  - `:187` `beatClipLength()` evaluated `m_steps * TimePos::ticksPerBar()` in `int`;
  - `:685` `addSteps()` did `m_steps += stepsPerBar()` with no bound;
  - `:768` `cloneSteps()` did `m_steps *= 2` with no bound.
  The loader bound explicitly leaves room for exactly one doubling, so a clip loaded at the
  bound could be cloned a second time past `INT_MAX / ticksPerBar`, where the
  `beatClipLength` product overflows `int` into a wrong length.

## Fix (src/tracks/MidiClip.cpp only; no header, no GUI, no new commands)

- `:48-63` new file-local `stepsProductLimit()` = `INT_MAX / ticksPerBar`, the largest step
  count whose product with ticksPerBar fits in `int`/`tick_t`.
- `:202-218` `beatClipLength()` now computes in `qint64` and clamps to
  `INT_MAX - (ticksPerBar - 1)`, the largest length whose round-up to a whole bar
  (`nextFullBar()`, `:220`) still fits in `tick_t`. A non-positive `m_steps` (unreachable
  after load, kept total) keeps the note-derived length instead of producing a negative one.
  Below the clamp the result is identical to before.
- `:713-723` `addSteps()` clamps growth to `stepsProductLimit()`.
- `:800-806` `cloneSteps()` returns without growing when `m_steps` is already past half the
  product limit (i.e. past the loader bound): one doubling from a loaded-at-the-bound clip
  still works exactly as the loader bound intends, a second one no longer crosses into
  overflow.

Siblings checked: the loader bound itself is untouched (`:609-611`), so saved projects load
byte-for-byte as before and legitimate multi-bar patterns (256/1024 steps, and cloning below
the bound) are unaffected. `removeSteps()` only decreases. `resizeToFirstTrack()` copies a
peer clip already subject to the same invariant. `TimePos::stepPosition`
(`include/TimePos.h:153`) evaluates the same product in `int`; it is now fed only step indices
below the maintained `steps * ticksPerBar <= INT_MAX` invariant at the current ticksPerBar,
and the sole writer of `s_ticksPerBar` (`Song::setTimeSignature`) emits `timeSignatureChanged`,
which `MidiClip::init` (`src/tracks/MidiClip.cpp:131`) connects to `changeTimeSignature()`
recomputing `m_steps` from note positions (`:851-865`). `beatClipLength` is additionally
wide-checked, so even a ticksPerBar change after load cannot overflow the length calculation.
No audio-thread code is touched: `beatClipLength` runs from `updateLength()` on load/edit
paths, and the helper is pure arithmetic (no allocation, lock, logging or waiting). No
journal/undo behaviour changes below the bound; the new early return at the bound adds no
checkpoint and changes nothing.

## Regression test

`MidiClipStepMenuTest::cloneStepsPastTheLoadBoundDoesNotOverflowTheClipLength`
(`tests/src/gui/MidiClipStepMenuTest.cpp:494`), pattern-store clip (so `updateLength()` takes
the `beatClipLength()` path). The slot lives in `MidiClipStepMenuTest`, not
`ClipSerialisationTest`, because the latter sits at 495 code lines and any addition pushes it
past the 500-line file-length gate (see gates-1.log below); `MidiClipStepMenuTest` has ~90
code lines of headroom.

- normal path: a clip loaded at the loader bound survives (`steps` == bound), and the first
  `cloneSteps()` doubling the bound allows for still happens;
- exhaustion/failure: a second `cloneSteps()` and an `addSteps()` at the bound must not grow
  `m_steps`, and `clip->length()` must equal the wide-computed bar-rounded length for the
  doubled count;
- deterministic: literal attribute values derived from `INT_MAX / (2 * ticksPerBar())`; no
  clock, sleep, thread or timing input.

## Commands (logs in /home/kruzzzzy/.config/kads/zene/state/runs/new-p10-245-port.r2/logs)

- `cmake --build build --target MidiClipStepMenuTest -j4` (build-8.log) EXIT=0, then
  `ctest -R '^MidiClipStepMenuTest$' --output-on-failure` (test-7.log) EXIT=8 RED:
  `Actual (savedSteps(clip)): 22369620 Expected (2 * loadBound): 11184810` at
  MidiClipStepMenuTest.cpp:514 (9 passed, 1 failed).
- `cmake --build build --target zene MidiClipStepMenuTest ClipSerialisationTest -j4`
  (build-10.log) EXIT=0; `ctest -R '^(MidiClipStepMenuTest|ClipSerialisationTest)$'`
  (test-8.log) EXIT=0 GREEN (2 passed).
- Proof the test catches the bug (procedure 4b):
  - `git diff -- src/tracks/MidiClip.cpp > logs/fix.patch` EXIT=0 and
    `git apply -R logs/fix.patch` EXIT=0; rebuild (build-11.log) EXIT=0;
    `ctest -R '^MidiClipStepMenuTest$'` (test-9.log) EXIT=8 (same FAIL: actual 22369620,
    expected 11184810);
  - `git apply logs/fix.patch` EXIT=0; rebuild (build-12.log) EXIT=0;
    `ctest -R '^MidiClipStepMenuTest$'` (test-10.log) EXIT=0.
- Neighbours: `cmake --build build --target ClipSerialisationTest MidiExportTest -j4`
  (build-13.log) EXIT=0; `ctest -R '^(ClipSerialisationTest|MidiExportTest)$'` (test-11.log)
  EXIT=0 (2 passed).
- Gates: `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>`
  (gates-2.log) EXIT=0, RESULT: PASS (all 8 gates PASS; no new complexity/file-length items).
  An earlier run (gates-1.log) EXIT=1 RESULT: FAIL on `file-length` only, because
  `ClipSerialisationTest.cpp` was at 495 code lines and the new slot pushed it to 531; the
  slot was moved to `MidiClipStepMenuTest.cpp` (495 -> 531 avoided, file stays under 500),
  after which gates-2.log is EXIT=0 PASS.

## Self-check

- Red/green: test-7.log EXIT=8 and test-9.log EXIT=8 without the product change (actual steps
  22369620 vs expected 11184810 at MidiClipStepMenuTest.cpp:514), test-8.log/test-10.log
  EXIT=0 with it. Evidence in logs/test-7.log, test-9.log, test-8.log, test-10.log.
- Deterministic: no wall-clock, sleep, race or random input; the bound and the expected
  length are computed from `TimePos::ticksPerBar()` in the test itself.
- Cause and siblings: fix is in `beatClipLength` (the named arithmetic) plus the two unbounded
  growth slots feeding it; loader, removeSteps, resizeToFirstTrack and changeTimeSignature
  inspected as described above.
- Collateral: load bound and fallback unchanged; multi-bar loads (256/1024) and below-bound
  add/clone behave exactly as before (wide arithmetic, clamp inactive);
  ClipSerialisationTest and MidiExportTest pass (test-8.log, test-11.log EXIT=0).
- Realtime/undo/commands: no audio-thread allocation/lock/log added (pure arithmetic on
  edit/load paths); no control commands added; no journal change below the bound.
- Registration: no new product file; `src/tracks/MidiClip.cpp` already in
  tests/upstream-modifications.txt and both test files already in tests/fork-sources.txt;
  feature_check fork-sources/all-sources gates PASS (gates-2.log EXIT=0).

## Other findings

- `TimePos::stepPosition(step)` (`include/TimePos.h:153`) still multiplies in `int`. Safe under
  the invariant now maintained by the MidiClip growth slots and the Song time-signature signal
  path, but a caller passing an arbitrary large `step` directly (not via a clip bound) can
  still overflow it. Left unchanged: outside this finding's file, and no product path reaches
  it with an out-of-bound step after this fix.
- `MidiClip::loadSettings` also reads `len` with `toInt()` unbounded (`src/tracks/MidiClip.cpp`
  `int len` at loadSettings). A huge-but-positive `len` is representable in `tick_t` and is a
  separate patrol item; not changed here.
