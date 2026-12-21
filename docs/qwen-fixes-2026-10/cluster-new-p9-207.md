FIXED

## Verdict

**REAL, fixed.** `ClipsSource::look()` in `src/gui/ItemListSurfaceSources.cpp` built a display signature that
includes the clip's raw address (`reinterpret_cast<quintptr>(clip)`, line 336), then returned early when that
signature matched the cached one (line 339 before this fix was `if (shown == m_shown) { return; }`, with
`m_clips = now` and `emit changed()` only after it). A clip deleted and recreated at the same address with the
same track name, clip name, start and length therefore reproduces the signature exactly, the early return kept
the old `QList<QPointer<Clip>> m_clips` (line 357) whose entry for the deleted clip had nulled, and every reader
served the dead row: `rowId` returned empty (line 238), `value` 0 (line 243), `text` empty (line 250),
`setValue`/`insertAfter`/`remove`/`selectedRows`/`select` likewise read `m_clips` (lines 257-307). The panel
reloads only on `changed()` (`src/gui/ItemListPanel.cpp:291`), so the suppressed signal also left an already
rendered blank row unrepaired until some unrelated displayed change.

## The fix

`src/gui/ItemListSurfaceSources.cpp:339` now returns early only when the signature matches **and** the cached
pointers are still the live clips:

```cpp
if (shown == m_shown && samePointers(now)) { return; }
```

`samePointers()` (lines 345-355, CCN 4) compares the stored `QPointer<Clip>`s' `data()` against the live
pointers. A recreated-at-same-address clip differs there (stored entry is null), so `look()` falls through,
refreshes `m_clips`, and emits `changed()` - the panel then reloads and shows the recreated clip instead of a
blank row. This covers every caller of `look()`: the 400 ms poll (line 221), `runAndLook()` after
setValue/insertAfter commands (lines 315-320), and `remove()`'s success/failure paths (lines 285-287).
`ShellSelection::changed` still forwards straight to `changed()` (line 223) without calling `look()`; that can
render the stale row first, but the next poll or edit now repairs it because the pointer mismatch is treated
as a change. The sibling sources `XySource` (line 57) and `CompSource` (line 109) are signal-driven with no
signature or pointer cache and are not affected; they are unchanged. No command, schema, undo step, saved data
or audio-path code changed: `m_clips`/`m_shown` are an ephemeral GUI-thread cache, never serialised.

## Regression tests

- `tests/src/gui/ItemListPanelTest.cpp:306` `aRecreatedClipAtTheSameAddressIsRefreshed` (helpers at lines 707
  and 718): creates a named target clip on the fixture track, opens the clips source, deletes the target and
  immediately creates its replacement with no allocation in between (`replaceClip`), so the new `MidiClip`
  reuses the freed chunk's address (verified in-test; a `QVERIFY2(reused, ...)` fails rather than skips if the
  allocator does not reuse it). It then forces `look()` synchronously with a no-op start edit of a different
  clip through `source->setValue(otherRow, 2, otherStart)` (which reaches `runAndLook()->look()`), captures
  `rowId`/`text`/`value` for the target row, cleans the recreated clip up, and asserts they describe the
  recreated clip. Without the fix the RED log shows `reused true` and
  `Actual (shownId): ""` vs `Expected (recreatedId): "clip-74"`.
- `tests/src/gui/ItemListButtonsTest.cpp:304` `theClipsListShowsARecreatedClipAtTheSameAddress` (real
  application): opens the clips list with the arranger toolbar's List button, deletes/recreates the target clip
  the same way, edits the other clip's Start cell through the panel's own table model back to its displayed
  text, waits (event-loop condition, `QTest::qWaitFor`) for the panel cell to show `Recreated`, then captures
  the list's own window through `window.screenshot` asserting the capture's width/height equal the panel's.
  Without the fix this slot fails with `'shown' returned FALSE (the clips list did not show the recreated clip)`.

Determinism: no sleeps, wall clock or `QSKIP`. The poll timer cannot fire between the delete and the recreate
because no event loop spins there; address reuse is made allocation-free between free and `new MidiClip` and
is asserted, not skipped. On this machine both tests reused the address on the first attempt (unit test logs
`original 94635206588000 recreated 94635206588000 reused true`).

## GUI evidence

- Screenshot: `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-207.r1/logs/gui/zene-clips-list-recreated-clip.png`,
  sha256 `b7aaad596494f9d6aad992faaf4909cd5f20a7837a125f290a57bb5291953b68` (identical to
  `build/tests/zene-clips-list-recreated-clip.png` written by the driver through `window.screenshot`).
  I opened the image: it is the clips list window (`List: Arrangement clips`) with header Track/Clip/Start/
  Length and three rows - row 3 reads `Default preset | Recreated | 3.1.1 | 0.2.0`, i.e. the recreated clip
  (start 384 ticks, length 96) shown with its name, where the unfixed product leaves that row blank.
- Driver command in the screenshot's `note` in `proof.json`; the GUI harness `tests/control-shell.py` also
  passes on the rebuilt `zene` (`logs/test-7-gui-harness.log`, EXIT=0, `PASS: shell control-surface driver`).

## Command ledger

All logs are in `/home/kruzzzzy/.config/kads/zene/state/runs/new-p9-207.r1/logs`. Builds used `-j4`; ctest ran
from `build/tests`. No command's exit code was taken through a pipe.

| Stage | Command | Exit |
|---|---|---:|
| Build unit test (RED, before fix) | `cmake --build build --target ItemListPanelTest -j4 > logs/build-1.log 2>&1` | 0 |
| Unit test before fix | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-1-red.log 2>&1` | 8 |
| Rebuild after fix | `cmake --build build --target ItemListPanelTest -j4 > logs/build-2.log 2>&1` | 0 |
| Unit test after fix | `ctest -R '^ItemListPanelTest$' --output-on-failure > logs/test-2-green.log 2>&1` | 0 |
| Build buttons test, first attempt (missing `Song.h` include) | `cmake --build build --target ItemListButtonsTest -j4 > logs/build-3.log 2>&1` | 2 |
| Rebuild buttons test | `cmake --build build --target ItemListButtonsTest -j4 > logs/build-4.log 2>&1` | 0 |
| Buttons test after fix | `ctest -R '^ItemListButtonsTest$' --output-on-failure > logs/test-3-buttons-green.log 2>&1` | 0 |
| Build both tests and `zene` | `cmake --build build --target ItemListPanelTest ItemListButtonsTest zene -j4 > logs/build-5-green.log 2>&1` | 0 |
| Both tests after fix | `ctest -R '^(ItemListPanelTest|ItemListButtonsTest)$' --output-on-failure > logs/test-4-green.log 2>&1` | 0 |
| Save product patch | `git diff -- src/gui/ItemListSurfaceSources.cpp > logs/fix.patch` | 0 |
| 4b: reverse-apply product patch | `git apply -R logs/fix.patch > logs/4b-1-revert.log 2>&1` | 0 |
| 4b: RED rebuild | `cmake --build build --target ItemListPanelTest ItemListButtonsTest -j4 > logs/build-6-red.log 2>&1` | 0 |
| 4b: run without fix (both new slots fail) | `ctest -R '^(ItemListPanelTest|ItemListButtonsTest)$' --output-on-failure > logs/test-5-red-4b.log 2>&1` | 8 |
| 4b: restore product patch | `git apply logs/fix.patch > logs/4b-2-restore.log 2>&1` | 0 |
| 4b: GREEN rebuild (tests and `zene`) | `cmake --build build --target ItemListPanelTest ItemListButtonsTest zene -j4 > logs/build-7-green.log 2>&1` | 0 |
| 4b: run with fix | `ctest -R '^(ItemListPanelTest|ItemListButtonsTest)$' --output-on-failure > logs/test-6-green-4b.log 2>&1` | 0 |
| Screenshot copy to log folder | `cp build/tests/zene-clips-list-recreated-clip.png logs/gui/zene-clips-list-recreated-clip.png` | 0 |
| GUI harness (real `zene`, from `tests/`) | `QT_QPA_PLATFORM=offscreen python3 control-shell.py ../build/zene logs/gui-harness > logs/test-7-gui-harness.log 2>&1` | 0 |
| Gates | `python3 /home/kruzzzzy/.local/share/zene-bunny-fix/qwen/feature_check.py <worktree> > logs/gates-1.log 2>&1` | 0 |

RED evidence (`logs/test-1-red.log`, EXIT=8; totals 27 passed, 1 failed - only the new slot):

```
QDEBUG : ItemListPanelTest::aRecreatedClipAtTheSameAddressIsRefreshed() new-p9-207 clip addresses: original 94635206588000 recreated 94635206588000 reused true
FAIL!  : ItemListPanelTest::aRecreatedClipAtTheSameAddressIsRefreshed() Compared values are not the same
   Actual   (shownId)    : ""
   Expected (recreatedId): "clip-74"
```

4b evidence (`logs/test-5-red-4b.log`, EXIT=8, both binaries fail only on the new slots; `logs/test-6-green-4b.log`, EXIT=0):

```
FAIL!  : ItemListButtonsTest::theClipsListShowsARecreatedClipAtTheSameAddress() 'shown' returned FALSE. (the clips list did not show the recreated clip)
```

## Test matrix

| Path | Case | Covered by |
|---|---|---|
| normal | Recreated clip at same address with identical properties: list row reads its id/name/start/length again, panel shows `Recreated` | both new tests |
| failure (regression) | Without the fix both new slots fail (empty `rowId`; panel cell never shows the name) | `logs/test-1-red.log`, `logs/test-5-red-4b.log` |
| exhaustion / allocator | Bounded immediate recreations (8 attempts); if none reuses the address the test fails loudly on `reused`, it never skips | `replaceClip` helpers + `QVERIFY2(reused, ...)` |
| reconfiguration | No-op edit of a *different* clip forces `runAndLook()->look()` synchronously; the 400 ms poll calls the same `look()` (line 221) | both new tests (edit path) |
| siblings | Existing clips-panel deletion test and XY/comp/notes list tests still pass; XY/comp sources have no cache and are untouched | `ItemListPanelTest`, `ItemListButtonsTest` green runs |
| audio thread | GUI-thread only (`QTimer` poll and UI calls); nothing on any render path allocates, locks, waits or logs | diff review |
| platforms | Only Qt APIs already used by these test files (`QTest::qWaitFor`, `QTRY` machinery) and stdlib; address reuse is asserted at runtime instead of assumed silently | build on this Qt 6.12 box |

## Self-check

- **Decision with evidence:** REAL. The signature including the raw address is at
  `src/gui/ItemListSurfaceSources.cpp:335-336`, the pre-fix early return skipped the `m_clips` refresh at old
  line 339, and the RED run (`logs/test-1-red.log`, EXIT=8) shows the reused address with an empty `rowId`
  where `clip-74` was expected.
- **Regression test fails without the fix and passes with it:** 4b removed only the product patch
  (`logs/4b-1-revert.log` EXIT=0, rebuilt `logs/build-6-red.log` EXIT=0) and both binaries failed
  (`logs/test-5-red-4b.log` EXIT=8); restoring it (`logs/4b-2-restore.log` EXIT=0, rebuilt
  `logs/build-7-green.log` EXIT=0) passes (`logs/test-6-green-4b.log` EXIT=0). No skip was added anywhere;
  address reuse is asserted with `QVERIFY2(reused, ...)`.
- **Deterministic, no wall-clock timing:** no sleeps or races in either test. The seam is that delete and
  recreate happen with no allocation and no event-loop spin between them (so the 400 ms poll cannot fire in
  between and the freed chunk is the next `MidiClip` allocation), address reuse is asserted rather than
  skipped, and `look()` is forced synchronously by a no-op cell edit through the list. The real-application
  driver's only wait is `QTest::qWaitFor` on the panel cell's text (an event-loop condition).
- **ALREADY-FIXED / FALSE-POSITIVE evidence:** not applicable - the verdict is FIXED (REAL). The pre-fix code
  at `src/gui/ItemListSurfaceSources.cpp` old line 339 returned before refreshing `m_clips`, and the RED runs
  (`logs/test-1-red.log` EXIT=8, `logs/test-5-red-4b.log` EXIT=8) show the bug reproducing on this branch.
- **Fix at the cause, complete:** the pointer comparison lives in `ClipsSource::look()` itself, the one funnel
  for the poll, `runAndLook()` and `remove()`; a pointer mismatch now refreshes `m_clips` and emits `changed()`
  (not a silent assignment), so the panel reloads. Siblings `XySource`/`CompSource` were checked and have no
  such cache.
- **No collateral damage:** no save/load, schema, command or undo behaviour changed; `m_clips`/`m_shown` are an
  ephemeral UI cache. All pre-existing tests in both binaries pass in the green runs.
- **Realtime/undo/commands:** nothing new on the audio thread; no control command added; undo steps unchanged
  (the fix only re-reads live clip pointers on the GUI thread).
- **Registration and gates:** `tests/upstream-modifications.txt` gained one entry per changed test file;
  `src/gui/ItemListSurfaceSources.cpp` is already registered in `tests/fork-sources.txt`. `feature_check.py`
  reports PASS on all eight gates (`logs/gates-1.log`, EXIT=0), including complexity and file-length.
- **GUI evidence:** the screenshot driver is the real-application slot at
  `tests/src/gui/ItemListButtonsTest.cpp:304` (arranger List button -> list's own cell edit ->
  `window.screenshot`); the captured image named above was opened this session and shows the `Recreated` row.
  The GUI harness `control-shell.py` passes (EXIT=0, `logs/test-7-gui-harness.log`).

## Other findings

- `ClipsSource::select()` (`src/gui/ItemListSurfaceSources.cpp:307`) indexes `m_clips.at(rows.first())` without
  a bounds check; the panel only passes valid rows, so this was left untouched as outside the finding.
