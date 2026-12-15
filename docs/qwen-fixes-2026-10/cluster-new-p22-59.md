# cluster new-p22-59 — BUG 4: "reference.copy_clips accepts fractional clip indices by truncation"

**Verdict: FALSE-POSITIVE**

The finding says `chosen()` converts an untyped array entry with `QJsonValue::toInt()`, so `clips: [1.5]`
"becomes clip 1" and the wrong clip is copied (`src/core/ControlCommandsReference.cpp:79`). It does not:
`toInt` answers its *default* for a non-integral double, so the entry becomes `-1` and the range check one
line later refuses it before any clip is copied. No product file is changed by this commit.

## Evidence (code)

- `src/core/ControlCommandsReference.cpp:79` — `const int index = value.toInt(-1);`. The default is `-1`,
  not `0`, precisely so a value that is not a whole number cannot alias clip 0.
- `src/core/ControlCommandsReference.cpp:80` — `if (index < 0 || index >= list.size())` sets the error and
  returns false. `copyClips` returns that error at `:168` before it resolves the target, checkpoints or
  places anything (`placeClips` at `:154` is only reached after every entry is accepted): a refused call
  leaves the project untouched and adds no undo step.
- `src/core/ControlSchema.cpp:50` — `"integer"` scalars (`track`, `channel`, `position`) are already refused
  unless `std::floor(value.toDouble()) == value.toDouble()`, so only the array entries reach the handler
  untyped, exactly as the finding describes — and they are handled by the line above.
- `src/gui/ReferenceProjectPanel.cpp:263-268` — the panel's own caller builds each entry from
  `QTreeWidgetItem::data(0, IndexRole).toInt()`, an `int`, so the GUI never sends a fraction.

Qt's contract, not this repository's guess (`https://doc.qt.io/qt-6/qjsonvalue.html#toInt`):

> `int QJsonValue::toInt(int defaultValue = 0) const` — If type() is not Double **or the value is not a
> whole number**, the defaultValue will be returned.

## Evidence (measured on this box)

Qt 6.12.0 (`build/CMakeCache.txt`: `Qt6Core_DIR:PATH=/usr/lib/cmake/Qt6Core`;
`/usr/lib/cmake/Qt6Core/Qt6CoreConfigVersionImpl.cmake`: `PACKAGE_VERSION "6.12.0"`). A standalone probe
(`logs/probe-qjson-toint-build.log` EXIT 0, `logs/probe-qjson-toint-run.log` EXIT 0) printed:

```
type=2 double=1.5 toInt(-1)=-1 toInt(0)=0
type=2 double=1 toInt(-1)=1 toInt(0)=1
type=2 double=2 toInt(-1)=2 toInt(0)=2
type=3 double=0 toInt(-1)=-1 toInt(0)=0
type=2 double=-0.5 toInt(-1)=-1 toInt(0)=0
```

`1.5` yields `-1`, never `1`. The same conclusion holds on Qt 5: the whole-number rule is in Qt 5's
`toInt` documentation too, and the same pattern was already closed as FALSE-POSITIVE for
`project.import_tracks` (`docs/qwen-fixes-2026-10/cluster-new-p12-21.md`).

## Pinning test added (no product change)

`tests/src/core/ArrangingSpacerReferenceTest.cpp` (already registered; no new file):

- `aFractionalClipIndexCopiesNothing()` — a reference project with tracks "Lead" and "Vox", Vox holding two
  clips at 192 and 480. `reference.copy_clips` with `clips: [1.5]` must not be ok, must be
  `ControlErrorKind::NotFound`, and the target track must stay empty; then `clips: [1]` on the same track
  must copy exactly one clip, at 480 — so index 1 is a real clip and the refusal above is the conversion's,
  not a missing clip.
- `aFractionalTrackOrDeviceIndexIsRefused()` — the two commands that share `chosen()`:
  `reference.copy_tracks` with `tracks: [1.5]` and `reference.copy_devices` with `devices: [1.5]` are refused
  the same way, the song's track count and the master chain are unchanged.

On the unmodified branch both slots **pass** (that is the FALSE-POSITIVE result), so there is no RED of the
usual kind. Teeth were proven by replacing the conversion with the truncating one the finding assumes —
`static_cast<int>(value.toDouble(-1))` — in `ControlCommandsReference.cpp:79` and, for the sibling path,
in `ControlCommandsImportTracks.cpp:155`. Both pins then failed at their own first assertion, and both files
were restored before the commit (`git diff --stat -- src/ include/` empty; `git status --porcelain` lists only
the test file — `logs/revert-check.log`).

Known gap, stated plainly: the `reference.copy_devices` assertion pins consistency but has no teeth against
that sabotage, because a saved reference project in this test binary has too few effects on channel 0 for
index 1 to exist (the effect-requiring test next door skips for the same reason). No skip was added anywhere.

## Commands and EXIT codes (all run from the worktree unless noted)

| Step | Command | Log | EXIT |
|---|---|---|---:|
| Probe build | `g++ -std=c++20 -fPIC $TMPDIR/json-probe/probe.cpp -o probe $(pkg-config --cflags --libs Qt6Core)` | probe-qjson-toint-build.log | 0 |
| Probe run | `$TMPDIR/json-probe/probe` | probe-qjson-toint-run.log | 0 |
| Build pins (unmodified product) | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target ArrangingSpacerReferenceTest -j4` | build-1.log | 0 |
| ctest family (unmodified product) | `cd build/tests && ctest -R ArrangingSpacerReferenceTest --output-on-failure` | test-1.log | 0 (1/1 passed) |
| New slots (unmodified product) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangingSpacerReferenceTest aFractionalClipIndexCopiesNothing aFractionalTrackOrDeviceIndexIsRefused` | test-2-direct.log | 0 (4 passed, 0 failed) |
| Sabotage `ControlCommandsReference.cpp:79` | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target ArrangingSpacerReferenceTest -j4` | build-2-sabotage.log | 0 |
| Teeth, reported command | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangingSpacerReferenceTest aFractionalClipIndexCopiesNothing aFractionalTrackOrDeviceIndexIsRefused` | test-3-sabotage.log | **1** (FAIL at ArrangingSpacerReferenceTest.cpp(250), `'!refused.ok' returned FALSE`) |
| Sabotage both `chosen()` | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target ArrangingSpacerReferenceTest -j4` | build-3-sabotage-both.log | 0 |
| Teeth, both pins | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangingSpacerReferenceTest aFractionalClipIndexCopiesNothing aFractionalTrackOrDeviceIndexIsRefused` | test-4-sabotage-both.log | **2** (FAIL at :250 and :270) |
| Restore check | `git diff --stat -- src/ include/` (empty output) and `git status --porcelain` | revert-check.log | 0 |
| Rebuild restored | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target zene ArrangingSpacerReferenceTest -j4` | build-4-restored.log | 0 |
| ctest family (restored) | `cd build/tests && ctest -R ArrangingSpacerReferenceTest --output-on-failure` | test-5-restored.log | 0 (1/1 passed) |
| Whole binary (restored) | `cd build/tests && QT_QPA_PLATFORM=offscreen ./ArrangingSpacerReferenceTest` | test-6-restored-all.log | 0 (14 passed, 0 failed, 1 pre-existing skip) |
| Build wider family | `CCACHE_TEMPDIR=$TMPDIR/ccache cmake --build build --target ArrangingCatchUpTest LibraryProjectsTest -j4` | build-5-family.log | 0 |
| Wider family | `cd build/tests && ctest -R "Arranging\|LibraryProjects" --output-on-failure` | test-8-family.log | 8 — see below |
| Gates | `python3 ~/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree>` | gate-1.log | 0 (all PASS) |

`test-8-family.log`: `LibraryProjectsTest` Passed, `ArrangingSpacerReferenceTest` Passed,
`ArrangingCatchUpTest` Failed on two environmental slots in a different binary
(`ArrangingCatchUpTest.cpp:283` cannot write `/home/kruzzzzy/.cache/ArrangingCatchUpTest/...`, and
`queuedInstrumentHandlesAreRemovedBeforeTheirTrackCanDie` cannot find `tripleoscillator` because
`LMMS_PLUGIN_DIR` is deliberately unset in this session). Neither slot touches a file this cluster edits.

## Self-check

- **ASK 1 — "The regression test FAILS with your product change reverted and PASSES with it (exit codes)."**
  There is no product change to revert: the verdict is FALSE-POSITIVE. The equivalent proof: with
  `ControlCommandsReference.cpp:79` replaced by the truncating conversion the finding assumes,
  `aFractionalClipIndexCopiesNothing` fails (exit 1, test-3-sabotage.log; exit 2 together with the sibling
  sabotage, test-4-sabotage-both.log), and with the branch's code it passes (exit 0, test-2-direct.log and
  test-5-restored.log). The pin passing on the unmodified branch is the finding's refutation, not a gap:
  `1.5` is refused and nothing is copied.
- **ASK 2 — "The test is deterministic: no wall-clock timing, sleeps or races (name the seam or injected
  values it uses)."** No timing, sleeps or races. The slot injects fixed values only: `QJsonArray{1.5}` and
  `QJsonArray{1}` against a project saved to a `QTemporaryDir`, clips at ticks 192 and 480, and asserts on
  the synchronous `ControlResult` and the clip list; no audio, no threads.
- **ASK 3 — "The fix is at the cause and complete: every caller and sibling of what you changed was checked
  and stays consistent."** Nothing is changed in the product. The rejection is the `-1` default plus the
  `index < 0` guard (`ControlCommandsReference.cpp:79-84`). Every caller of `chosen()` was checked:
  `copyClips` (`:168`), `copyDevices` (`:226`) and `copy_tracks` through
  `transplant::importTrackElements` (`ControlCommandsImportTracks.cpp:155`, the same `toInt(-1)` +
  range-check shape), plus the GUI caller (`ReferenceProjectPanel.cpp:249-281`, which sends `int`s). The
  two siblings get their own pin.
- **ASK 4 — "No collateral damage: old projects and saved data still load as before, and any limit or check
  you added does not hit other callers that legitimately exceed it."** No product, header, schema or
  snapshot file is modified; saved projects load exactly as before; the new assertions only observe.
  Nothing was added to the audio path, to undo, or to the command registry — the ControlCommandsSnapshot
  canary is untouched. The whole `ArrangingSpacerReferenceTest` binary still passes (14 passed, 0 failed,
  1 pre-existing plugin skip, test-6-restored-all.log).
- **ASK 5 — "If your verdict is ALREADY-FIXED or FALSE-POSITIVE: the code (file:line) or the intended
  contract that shows it."** `src/core/ControlCommandsReference.cpp:79-84` (the `-1` default and the range
  check), `src/core/ControlSchema.cpp:50` (scalar `integer` args are already whole-number only), the Qt 6
  `toInt` contract quoted above (`https://doc.qt.io/qt-6/qjsonvalue.html#toInt`), and the measured
  `toInt(-1) == -1` for `1.5` on this box's Qt 6.12.0 (probe-qjson-toint-run.log).

## Other findings (not fixed here)

- `chosen()` reports a fractional entry as `NotFound` with the index `-1` in the message ("the reference has
  no clips -1"), which names an index the caller never sent. Cosmetic, outside this finding, left alone.
- `ArrangingCatchUpTest` fails in this session for environmental reasons (see above): `~/.cache` is not
  writable and `LMMS_PLUGIN_DIR` is deliberately unset.
